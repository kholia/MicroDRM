#!/usr/bin/env python3
"""Build the standalone RP2350 receiver and its embedded DecDRM dependency."""
import argparse
import hashlib
import io
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
RECEIVER = HERE / "receiver"
DECDRM = HERE / "decdrm-upstream"
BUILD = HERE / "build"
TARGET = "thumbv8m.main-none-eabihf"
USB_BOARDS = {"pizero": "PiZero", "fruit-jam": "Fruit Jam", "core2350b": "Core2350B2"}
SBR_LITE_BOARDS = {"fruit-jam", "core2350b"}
FAST_FLAGS = "-DFFMPEG_MCU_STREAMING_QMF=1"

def run(*command, **kwargs):
    return subprocess.run(command, check=True, **kwargs)

def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Lionel overlay anchor changed: {old[:80]}")
    return text.replace(old, new)

def stage_decdrm():
    revision = run("git", "-C", str(DECDRM), "rev-parse", "HEAD", capture_output=True).stdout.strip()
    expected = run("git", "-C", str(ROOT), "ls-files", "--stage",
                   str(DECDRM.relative_to(ROOT)), capture_output=True).stdout.split()
    if len(expected) < 3 or revision != expected[1]:
        raise ValueError("Run make setup-rp2350 to check out the pinned DecDRM revision")
    patch = RECEIVER / "decdrm-embedded.patch"
    manifest = RECEIVER / "decdrm-Cargo.toml"
    key = hashlib.sha256(revision + patch.read_bytes() + manifest.read_bytes()).hexdigest()
    destination = BUILD / "decdrm-embedded"
    stamp = destination / ".source-sha256"
    if stamp.is_file() and stamp.read_text() == key:
        return
    with tempfile.TemporaryDirectory(prefix="decdrm-stage-", dir=BUILD) as temp:
        staging = Path(temp)
        archive = run("git", "-C", str(DECDRM), "archive", revision.decode(),
                      "crates/decdrm-core/src", "LICENSE", capture_output=True).stdout
        with tarfile.open(fileobj=io.BytesIO(archive)) as source:
            source.extractall(staging, filter="data")
        package = staging / "crates/decdrm-core"
        run("patch", "-s", "-p1", "-i", str(patch), cwd=package)
        shutil.copyfile(manifest, package / "Cargo.toml")
        shutil.copyfile(staging / "LICENSE", package / "LICENSE")
        (package / ".source-sha256").write_text(key)
        if destination.exists():
            shutil.rmtree(destination)
        package.rename(destination)

def write_codec_overlay(build, source_name, source):
    staged = build / source_name
    staged.parent.mkdir(parents=True, exist_ok=True)
    if not staged.exists() or staged.read_text() != source:
        staged.write_text(source)


def stage_usac_output(ffmpeg, build, adaptive):
    source_name = Path("libavcodec/aac/aacdec_usac.c")
    source = (ffmpeg / source_name).read_text()
    # Build the modified translation unit through FFmpeg's normal make rules.
    for header in ("aacdec_usac.h", "aacdec_tab.h", "aacdec_lpd.h", "aacdec_ac.h", "aacdec_usac_mps212.h"):
        source = replace(source, f'#include "{header}"', f'#include "libavcodec/aac/{header}"')
    start = source.index("static int decode_usac_core_coder(")
    declaration = "extern int mw_usac_synthesis_divisor(const AVCodecContext *avctx);\n\n" if adaptive else ""
    divisor = "mw_usac_synthesis_divisor(ac->avctx)" if adaptive else "4"
    source = source[:start] + declaration + """/* Only the mono 4:1 USAC profile has reduced-rate output. */
static int mw_usac_output_divisor(const AACDecContext *ac)
{
    const OutputConfiguration *oc = &ac->oc[1];
    if (oc->usac.core_sbr_frame_len_idx == 4 &&
        oc->ch_layout.nb_channels == 1 && oc->usac.elems[0].type == ID_USAC_SCE)
        return """ + divisor + """;
    return 1;
}

""" + source[start:]
    source = replace(source, "    if (ac->oc[1].m4ac.sbr > 0) {",
                     "    if (ac->oc[1].m4ac.sbr > 0 && mw_usac_output_divisor(ac) != 4) {")
    source = replace(source, "    samples = (samples * ratio_mult) / ratio_dec;", """    int divisor = mw_usac_output_divisor(ac);
    samples = (samples * ratio_mult) / (ratio_dec * divisor);""")
    source = replace(source, "        avctx->sample_rate = ac->oc[1].m4ac.ext_sample_rate;",
                     "        avctx->sample_rate = ac->oc[1].m4ac.ext_sample_rate / divisor;")
    if adaptive:
        source = replace(source, "int ff_aac_usac_decode_spectrum(",
                         "FFMPEG_MCU_ITCM int ff_aac_usac_decode_spectrum(")
    write_codec_overlay(build, source_name, source)


def stage_sbr_synthesis(ffmpeg, build, lite=False):
    kernel = "sbr_qmf_m33.h"
    write_codec_overlay(build, Path("libavcodec") / kernel, (HERE / kernel).read_text())
    # The tapped synthesis history is much hotter than the rest of the SBR
    # object. Keep it and the window in stack SRAM during the filter bank.
    for name, headers in (("aacsbr.c", ("aac.h", "sbr.h", "aacsbr.h", "aacsbrdata.h", "aacps.h", "sbrdsp.h")),
                          ("aacsbr_template.c", ("aac/aacdec.h", "avcodec.h"))):
        source_name = Path("libavcodec") / name
        source = (ffmpeg / source_name).read_text()
        for header in headers:
            source = replace(source, f'#include "{header}"', f'#include "libavcodec/{header}"')
        if name == "aacsbr_template.c":
            function = source.index("static av_always_inline void sbr_qmf_synthesis_window(")
            loop = source.index("\n    for (int n = 0; n < length; n += 4) {", function)
            end = source.index("\n}\n#endif", loop)
            comment = source.rindex("/* Accumulate four output samples", 0, function)
            source = (source[:comment] + source[function:loop]
                      + "    mw_qmf_window_m33(out, tap_data, window, length);" + source[end:])
            analysis = source.index("static FFMPEG_MCU_ITCM void sbr_qmf_analysis_16(")
            source = source[:analysis] + f'#include "{kernel}"\n\n' + source[analysis:]
            source = replace(source, "    float *state = data->analysis_filterbank_samples;\n    float windowed[32];",
                             """    DECLARE_ALIGNED(32, float, state)[160];
    float phasor[32][2];
    float rotation[16][2];
    memcpy(state, data->analysis_filterbank_samples, sizeof(state));
    memcpy(phasor, sbr_qmf16_phasor, sizeof(phasor));
    memcpy(rotation, sbr_qmf16_rotation, sizeof(rotation));
    float windowed[32];""")
            source = replace(source, "static void sbr_qmf_modulate_16(float out[64][2], const float in[32])",
                             """static void sbr_qmf_modulate_16(float out[64][2], const float in[32],
                                const float phasor[32][2], const float rotations[16][2])""")
            source = replace(source, "sbr_qmf16_phasor[sample]", "phasor[sample]")
            source = replace(source, "sbr_qmf16_phasor[j * twiddle_step]", "phasor[j * twiddle_step]")
            source = replace(source, "const float *rotation = sbr_qmf16_rotation[k];",
                             "const float *rotation = rotations[k];")
            source = replace(source, "sbr_qmf_modulate_16(data->W[buf_idx][slot], windowed);",
                             "sbr_qmf_modulate_16(data->W[buf_idx][slot], windowed, phasor, rotation);")
            source = replace(source, "    data->analysis_filterbank_pos_16 = state_pos;",
                             """    memcpy(data->analysis_filterbank_samples, state, sizeof(state));
    data->analysis_filterbank_pos_16 = state_pos;""")
            start = source.index("        for (int n = 0; n < 16; n++) {\n            float sum_1")
            end = source.index("\n\n        sbr_qmf_modulate_16(", start)
            source = source[:start] + """        mw_qmf_analysis_window_m33(windowed, state + input_1, window_1);
        mw_qmf_analysis_window_m33(windowed + 16, state + input_2, window_2);""" + source[end:]
            source = replace(source, 'void AAC_RENAME(ff_aac_sbr_apply)(', """extern int mw_usac_synthesis_divisor(const AVCodecContext *avctx);
extern int mw_usac_reset_synthesis(const AVCodecContext *avctx);

void AAC_RENAME(ff_aac_sbr_apply)(""")
            source = replace(source, "    int downsampled = ac->oc[1].m4ac.ext_sample_rate < sbr->sample_rate;",
                             """    int downsampled = ac->oc[1].m4ac.ext_sample_rate < sbr->sample_rate;
    if (sbr->usac && sbr->analysis_bands == 16) {
        downsampled |= mw_usac_synthesis_divisor(ac->avctx) == 2;
        if (mw_usac_reset_synthesis(ac->avctx)) {
            // The 32- and 64-band synthesis delay lines have different layouts.
            memset(sbr->data[0].synthesis_filterbank_samples, 0,
                   sizeof(sbr->data[0].synthesis_filterbank_samples));
            sbr->data[0].synthesis_filterbank_samples_offset = 0;
        }
    }""")
            source = replace(source, "    INTFLOAT *v0 = data->synthesis_filterbank_samples;", """    DECLARE_ALIGNED(32, INTFLOAT, v0)[SBR_SYNTHESIS_BUF_SIZE];
    DECLARE_ALIGNED(32, INTFLOAT, window_sram)[640];
    memcpy(v0, data->synthesis_filterbank_samples, sizeof(v0));""")
            source = replace(source, "    INTFLOAT (*scratch)[64] = sbr->qmf_filter_scratch;",
                             "    DECLARE_ALIGNED(32, INTFLOAT, scratch)[4][64];")
            source = replace(source, "    out += first * width;", """    memcpy(window_sram, window, 10 * width * sizeof(*window));
    out += first * width;""")
            for width in (32, 64):
                source = replace(source, f"sbr_qmf_synthesis_window(out, v0, window, v_off, {width})",
                                 f"sbr_qmf_synthesis_window(out, v0, window_sram, v_off, {width})")
            source = replace(source, "    data->synthesis_filterbank_samples_offset = v_off;",
                             """    memcpy(data->synthesis_filterbank_samples, v0, sizeof(v0));
    data->synthesis_filterbank_samples_offset = v_off;""")
            source = stage_qmf_dispatch(source)
            # The template declares this function separately for each QMF layout.
            if source.count("static int sbr_lf_gen(") != 2:
                raise ValueError("SBR low-band generation declarations changed")
            source = source.replace("static int sbr_lf_gen(", "static FFMPEG_MCU_ITCM int sbr_lf_gen(")
        if lite:
            source = stage_lite_sbr(source, name)
        write_codec_overlay(build, source_name, source)
    stage_sbr_hot_code(ffmpeg, build)


def stage_sbr_hot_code(ffmpeg, build):
    source_name = Path("libavcodec/aac/aacdec_ac.c")
    source = (ffmpeg / source_name).read_text()
    source = replace(source, '#include "aacdec_ac.h"',
                     '#include "libavutil/mcu_profile.h"\n#include "libavcodec/aac/aacdec_ac.h"')
    for signature in ("uint32_t ff_aac_ac_get_context(", "uint32_t ff_aac_ac_get_pk(",
                      "void ff_aac_ac_update_context(", "uint16_t ff_aac_ac_decode("):
        source = replace(source, signature, "FFMPEG_MCU_ITCM " + signature)
    write_codec_overlay(build, source_name, source)

    source_name = Path("libavcodec/sbrdsp.c")
    source = (ffmpeg / source_name).read_text()
    for header in ("aac.h", "sbrdsp.h", "sbrdsp_template.c"):
        source = replace(source, f'#include "{header}"', f'#include "libavcodec/{header}"')
    source = replace(source, "static float sbr_sum_square_c(",
                     "static FFMPEG_MCU_ITCM float sbr_sum_square_c(")
    write_codec_overlay(build, source_name, source)

    source_name = Path("libavutil/tx_template.c")
    source = (ffmpeg / source_name).read_text()
    for header in ("attributes_internal.h", "mem.h", "mcu_profile.h"):
        source = replace(source, f'#include "{header}"', f'#include "libavutil/{header}"')
    source = replace(source, "static inline void TX_NAME(ff_tx_fft_sr_combine)(",
                     "static av_always_inline void TX_NAME(ff_tx_fft_sr_combine)(")
    source = replace(source, "static av_cold int TX_NAME(ff_tx_fft_sr_codelet_init)(",
                     """/* The length-32 FFT is called for every QMF synthesis slot. */
static FFMPEG_MCU_ITCM av_noinline void TX_NAME(ff_tx_fft32_combine)(
    TXComplex *z, const TXSample *cos)
{
    TX_NAME(ff_tx_fft_sr_combine)(z, cos, 4);
}

static av_cold int TX_NAME(ff_tx_fft_sr_codelet_init)(""")
    source = replace(source, "    TX_NAME(ff_tx_fft_sr_combine)(dst, cos, n4 >> 1);",
                     "    if (n == 32)                                                        \\\n"
                     "        TX_NAME(ff_tx_fft32_combine)(dst, cos);                         \\\n"
                     "    else                                                                \\\n"
                     "        TX_NAME(ff_tx_fft_sr_combine)(dst, cos, n4 >> 1);")
    write_codec_overlay(build, source_name, source)
    source_name = Path("libavutil/tx_float.c")
    source = replace((ffmpeg / source_name).read_text(), '#include "tx_priv.h"',
                     '#include "libavutil/tx_priv.h"')
    write_codec_overlay(build, source_name, source)


def stage_lite_sbr(source, name):
    if name == "aacsbr.c":
        source = replace(source, "SBRData *ch_data, const int e_a[2])\n{\n    int e, k, m;",
                         "SBRData *ch_data, const int e_a[2], int band_end)\n{\n    int e, k, m;")
        original = "m < sbr->f_tablelim[k + 1] - sbr->kx[1]"
        if source.count(original) != 5:
            raise ValueError("SBR gain limiter loops changed")
        source = source.replace(original, "m < end")
        source = replace(source, "        for (k = 0; k < sbr->n_lim; k++) {",
                         """        for (k = 0; k < sbr->n_lim && sbr->f_tablelim[k] < band_end; k++) {
            const int end = FFMIN(sbr->f_tablelim[k + 1], band_end) - sbr->kx[1];""")
        source = replace(source, "const int e_a[2])\n{\n    int e, i, j, m;\n    const int h_SL = 4 * !sbr->bs_smoothing_mode;",
                         """const int e_a[2], int band_limit)
{
    int e, i, j, m;
    const int lite = band_limit < 64;
    const int h_SL = 4 * !(lite || sbr->bs_smoothing_mode);""")
        source = replace(source, "    const int m_max = sbr->m[1];",
                         "    const int m_max = av_clip(band_limit - kx, 0, sbr->m[1]);")
        return replace(source, "indexnoise = (indexnoise + m_max) & 0x1ff;",
                       "indexnoise = (indexnoise + sbr->m[1]) & 0x1ff;")

    source = replace(source, "static FFMPEG_MCU_ITCM void sbr_qmf_synthesis_mono(",
                     """static int mw_sbr_band_limit(const SpectralBandReplication *sbr, int half_rate)
{
    /* 28 of 32 QMF bands cover approximately 10.5 kHz at 24 kHz PCM. */
    return half_rate && sbr->usac && sbr->analysis_bands == 16 ? 28 : 64;
}

static FFMPEG_MCU_ITCM void sbr_qmf_synthesis_mono(""")
    source = replace(source, "const int high_end = FFMIN(width, low_end + sbr->m[band_set]);",
                     "const int high_end = FFMIN(FFMIN(width, mw_sbr_band_limit(sbr, div)), low_end + sbr->m[band_set]);")
    source = replace(source, "int bs_num_env)\n{\n    int j, x;",
                     "int bs_num_env, int band_limit)\n{\n    int j, x;")
    source = replace(source, """    int k = sbr->kx[1];
    for (j = 0; j < sbr->num_patches; j++) {
        for (x = 0; x < sbr->patch_num_subbands[j]; x++, k++) {
            const int p = sbr->patch_start_subband[j] + x;""", """    int k = sbr->kx[1];
    const int end = FFMIN(band_limit, k + sbr->m[1]);
    const int first_slot = FFMIN(78, sbr->time_step * t_env[0] + ENVELOPE_ADJUSTMENT_OFFSET);
    const int end_slot = av_clip(sbr->time_step * t_env[bs_num_env] +
                                 ENVELOPE_ADJUSTMENT_OFFSET, first_slot, 78);
    for (j = 0; j < sbr->num_patches && k < end; j++) {
        for (x = 0; x < sbr->patch_num_subbands[j] && k < end; x++, k++) {
            const int p = sbr->patch_start_subband[j] + x;
            if (band_limit < 64) {
                memcpy(X_high[k] + first_slot, X_low[p] + first_slot,
                       (end_slot - first_slot) * sizeof(*X_high[k]));
                continue;
            }""")
    source = replace(source, """    if (k < sbr->m[1] + sbr->kx[1])
        memset(X_high + k, 0, (sbr->m[1] + sbr->kx[1] - k) * sizeof(*X_high));""",
                     """    if (k < end)
        memset(X_high + k, 0, (end - k) * sizeof(*X_high));""")
    source = replace(source, "SpectralBandReplication *sbr, SBRData *ch_data)\n{\n    int e, m;",
                     "SpectralBandReplication *sbr, SBRData *ch_data, int band_end)\n{\n    int e, m;")
    start = source.index("static void sbr_env_estimate(")
    end = source.index("static void sbr_apply(", start)
    estimate = source[start:end].replace("m < sbr->m[1]", "m < band_end - kx1")
    estimate = estimate.replace("p < sbr->n[ch_data->bs_freq_res[e + 1]];",
                                "p < sbr->n[ch_data->bs_freq_res[e + 1]] && table[p] < band_end;")
    estimate = estimate.replace("table[p + 1]", "FFMIN(table[p + 1], band_end)")
    source = source[:start] + estimate + source[end:]
    source = replace(source, """        if (sbr->start) {
            sbr->c.sbr_hf_inverse_filter(""", """        if (sbr->start) {
            const int band_limit = mw_sbr_band_limit(sbr, downsampled);
            const int band_end = FFMIN(band_limit, sbr->kx[1] + sbr->m[1]);
            if (band_limit == 64)
                sbr->c.sbr_hf_inverse_filter(""")
    source = replace(source, "                       sbr->data[ch].bs_num_env);",
                     "                       sbr->data[ch].bs_num_env, band_limit);")
    source = replace(source, """                sbr_env_estimate(sbr->e_curr, sbr->X_high, sbr, &sbr->data[ch]);
                sbr_gain_calc(sbr, &sbr->data[ch], sbr->data[ch].e_a);
                sbr->c.sbr_hf_assemble(""", """                sbr_env_estimate(sbr->e_curr, sbr->X_high, sbr, &sbr->data[ch], band_end);
                sbr_gain_calc(sbr, &sbr->data[ch], sbr->data[ch].e_a, band_end);
                sbr_hf_assemble(""")
    source = replace(source, "                                sbr->data[ch].e_a);",
                     "                                sbr->data[ch].e_a, band_limit);")
    return replace(source, "    c->sbr_hf_assemble       = sbr_hf_assemble;\n", "")


def stage_qmf_dispatch(source):
    # Allocate the filter history on Core 0's stack even if Core 1 renders it.
    source = replace(source, "int band_set, unsigned div)\n{",
                     "int band_set, unsigned div, INTFLOAT *v0, INTFLOAT *window_sram)\n{")
    source = replace(source, """    DECLARE_ALIGNED(32, INTFLOAT, v0)[SBR_SYNTHESIS_BUF_SIZE];
    DECLARE_ALIGNED(32, INTFLOAT, window_sram)[640];
    memcpy(v0, data->synthesis_filterbank_samples, sizeof(v0));""",
                     "    memcpy(v0, data->synthesis_filterbank_samples, sizeof(data->synthesis_filterbank_samples));")
    source = replace(source, "memcpy(data->synthesis_filterbank_samples, v0, sizeof(v0));",
                     "memcpy(data->synthesis_filterbank_samples, v0, sizeof(data->synthesis_filterbank_samples));")
    source = replace(source, "#elif !defined(sbr_qmf_synthesis)", """
typedef struct {
    SpectralBandReplication *sbr;
    INTFLOAT *out;
    INTFLOAT *history;
    INTFLOAT *window;
    int first, end, hf_offset, band_set;
    unsigned div;
} MwQmfJob;

extern int mw_qmf_try_run(void (*run)(void *), void *context) __attribute__((weak));

static FFMPEG_MCU_ITCM void mw_render_qmf(void *context)
{
    const MwQmfJob *job = context;
    sbr_qmf_synthesis_mono(job->sbr, job->out, job->first, job->end,
                           job->hf_offset, job->band_set, job->div,
                           job->history, job->window);
}

static void mw_synthesize(SpectralBandReplication *sbr, INTFLOAT *out,
                          int first, int end, int hf_offset, int band_set,
                          unsigned div, int allow_remote)
{
    if (first == end)
        return;

    DECLARE_ALIGNED(32, INTFLOAT, history)[SBR_SYNTHESIS_BUF_SIZE];
    DECLARE_ALIGNED(32, INTFLOAT, window)[640];
    MwQmfJob job = {sbr, out, history, window, first, end, hf_offset, band_set, div};
    if (!allow_remote || !mw_qmf_try_run || !mw_qmf_try_run(mw_render_qmf, &job))
        mw_render_qmf(&job);
}
#elif !defined(sbr_qmf_synthesis)""")
    source = replace(source, "sbr_qmf_synthesis_mono(sbr, L, 0, carry, slots, 0, downsampled);",
                     "mw_synthesize(sbr, L, 0, carry, slots, 0, downsampled, 0);")
    return replace(source, "sbr_qmf_synthesis_mono(sbr, L, carry, slots, 0, 1, downsampled);",
                   "mw_synthesize(sbr, L, carry, slots, 0, 1, downsampled, 1);")


def place_codec_sections(source, output, *, tables=False, hot_code=False):
    if output.exists() and source.stat().st_mtime_ns <= output.stat().st_mtime_ns:
        return
    rename = []
    if tables:
        sections = run("arm-none-eabi-objdump", "-h", str(source), capture_output=True,
                       text=True).stdout
        names = sorted({row.split()[1] for row in sections.splitlines()
                        if len(row.split()) > 2 and row.split()[1].startswith(".bss.")
                        and int(row.split()[2], 16) != 0})
        rename.extend(f"--rename-section={name}=.mw_codec_psram.{name[5:]}" for name in names)
    if hot_code:
        # Startup copies .data.* to SRAM, where the decoder and ADC can run
        # these marked QMF/transform kernels without contending for QSPI fetches.
        rename.append("--rename-section=.load.ffmpeg=.data.ram_func.ffmpeg")
    run("arm-none-eabi-objcopy", *rename, str(source), str(output))

FLASH_START = 0x10000000
SETTINGS_START = FLASH_START + 16 * 1024 * 1024 - 8192
RP2350_ARM_S_FAMILY = 0xE48BFF59
RECEIVER_STACK_TOP = 0x20082000


def validate_uf2(data):
    """Reject malformed/wrong-family blocks, overlapping writes and settings erasure."""
    if not data or len(data) % 512:
        raise ValueError("UF2 length is not a nonempty multiple of 512")
    total = len(data) // 512
    numbers = set()
    intervals = []
    for index in range(total):
        block = data[index * 512:(index + 1) * 512]
        magic0, magic1, flags, address, size, number, declared, family = struct.unpack_from("<8I", block)
        if (magic0, magic1, struct.unpack_from("<I", block, 508)[0]) != (0x0A324655, 0x9E5D5157, 0x0AB16F30):
            raise ValueError(f"UF2 block {index} has an invalid magic value")
        if flags & 1 or not flags & 0x2000 or family != RP2350_ARM_S_FAMILY:
            raise ValueError(f"UF2 block {index} is not RP2350 secure ARM flash data")
        if not 0 < size <= 476 or declared != total or number >= total or number in numbers:
            raise ValueError(f"UF2 block {index} has an invalid length or sequence number")
        if address < FLASH_START or address + size > SETTINGS_START:
            raise ValueError(f"UF2 block {index} is outside code flash or overlaps settings")
        if address == FLASH_START and (size < 4 or struct.unpack_from("<I", block, 32)[0] != RECEIVER_STACK_TOP):
            raise ValueError("UF2 initial stack pointer is outside the RP2350 receiver RAM layout")
        numbers.add(number)
        intervals.append((address, address + size))
    intervals.sort()
    if intervals[0][0] != FLASH_START or any(a[1] > b[0] for a, b in zip(intervals, intervals[1:])):
        raise ValueError("UF2 does not start at flash base or has overlapping writes")
    return {"blocks": total, "flash_first": hex(intervals[0][0]),
            "flash_end_exclusive": hex(max(end for _, end in intervals)),
            "settings_first": hex(SETTINGS_START), "family_id": hex(RP2350_ARM_S_FAMILY),
            "initial_stack": hex(RECEIVER_STACK_TOP)}


def uf2(image, filename):
    if not image or len(image) > 16 * 1024 * 1024 - 8192:
        raise ValueError("Invalid firmware image length")
    count = (len(image) + 255) // 256
    with filename.open("wb") as output:
        for index in range(count):
            addr = index * 256
            header = struct.pack("<8I", 0x0A324655, 0x9E5D5157, 0x2000,
                                 0x10000000 + addr, 256, index, count, 0xE48BFF59)
            output.write(header + image[addr:addr+256].ljust(476, b"\0")
                         + struct.pack("<I", 0x0AB16F30))


def validate_receiver_vectors(elf, binary):
    # RP2350 peripheral IRQs follow the 16 Cortex-M exception vectors.
    irqs = {"USBCTRL_IRQ": 14, "SWI_IRQ_0": 47, "SWI_IRQ_1": 48}
    output = run("arm-none-eabi-nm", "-g", "--defined-only", "-P", str(elf),
                 capture_output=True, text=True).stdout
    symbols = {}
    for line in output.splitlines():
        name, _, address, *_ = line.split()
        if name in irqs or name == "DefaultHandler":
            symbols[name] = int(address, 16)
    for name, irq in irqs.items():
        handler = symbols.get(name)
        vector, = struct.unpack_from("<I", binary, (16 + irq) * 4)
        if handler is None or handler == symbols["DefaultHandler"] or vector != (handler | 1):
            raise ValueError(f"Receiver IRQ {name} has no bound handler (vector {vector:#010x})")


def build_uf2(cargo, env, name, executable, features):
    target_features = "receiver" if executable == "receiver" else "device"
    if features:
        target_features += f",{features}"
    run("cargo", "rustc", "--locked", "--release", "--bin", executable, "--target", TARGET, "--features", target_features, "--",
        "-C", f"link-arg=-Map={BUILD / (name + '.map')}", cwd=RECEIVER, env=env)
    elf = BUILD / (name + ".elf")
    shutil.copy2(cargo / TARGET / "release" / executable, elf)
    binary = BUILD / (name + ".bin")
    run("arm-none-eabi-objcopy", "-O", "binary", str(elf), str(binary))
    data = binary.read_bytes()
    if executable == "receiver":
        validate_receiver_vectors(elf, data)
    image = BUILD / (name + ".uf2")
    uf2(data, image)
    print(image, validate_uf2(image.read_bytes()))

def build(args):
    stage_decdrm()
    env = dict(os.environ, MW_CLOCK_MHZ=args.psram_clock if args.psram_test else args.clock,
               MW_USB_BOARD=USB_BOARDS[args.board], MW_RP2350_CORE_MV=args.core_mv,
               MW_RP2350_QMI_PROFILE=args.qmi_profile, RUSTUP_TOOLCHAIN=args.toolchain)
    voltage_suffix = "-1300mv" if args.core_mv == "1300" else ""
    memory_suffix = "-qmi-trial" if args.qmi_profile == "trial" else ""
    cargo = BUILD / "cargo-receiver"
    env["CARGO_TARGET_DIR"] = str(cargo)
    if args.stage_only:
        return
    if args.usb_recovery:
        env["MW_CLOCK_MHZ"] = "150"
        build_uf2(cargo, env, f"{args.board}-usb-recovery", "receiver", "usb-recovery")
        return
    if args.psram_test:
        name = f"{args.board}-psram"
        if args.psram_clock != "150":
            name += f"-{args.psram_clock}"
        build_uf2(cargo, env, name + voltage_suffix + memory_suffix, "psram-test", "")
        return
    clock_suffix = ("" if args.clock == "288" else f"-{args.clock}") + voltage_suffix + memory_suffix
    if args.codec == "none":
        build_uf2(cargo, env, f"{args.board}-mw-no-codec{clock_suffix}", "receiver", "")
        return
    fdk = BUILD / "fdk"
    source = ROOT / "SW_CH32H417/fdk-aac"
    toolchain = RECEIVER / "scripts/drm-fdk-cortex-m33.cmake"
    run("cmake", "-S", str(source), "-B", str(fdk),
        f"-DCMAKE_TOOLCHAIN_FILE={toolchain}",
        "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=OFF")
    run("cmake", "--build", str(fdk), "--target", "fdk-aac", "-j", args.jobs)
    env.update(MW_FDK_SOURCE=str(source), MW_FDK_BUILD=str(fdk))
    use_ffmpeg = args.codec in ("fast", "sbr")
    if use_ffmpeg:
        ffmpeg = ROOT / "FFmpeg"
        codec_build = "ffmpeg-sbr" if args.codec == "sbr" else "ffmpeg"
        ffmpeg_build = BUILD / (codec_build + ("-lite" if args.sbr_lite else ""))
        ffmpeg_build.mkdir(exist_ok=True)
        configure = ROOT / "SW_CH32H417/mcu-pilot/ch32h417/ffmpeg/configure-ch32h417.sh"
        flags = "-mcpu=cortex-m33 -mthumb -mfloat-abi=hard -mfpu=fpv5-sp-d16"
        revision = run("git", "-C", str(ffmpeg), "rev-parse", "HEAD", capture_output=True).stdout
        compiler = run("arm-none-eabi-gcc", "--version", capture_output=True).stdout
        # Only the audio task calls FFmpeg, and FFmpeg's worker threads are
        # disabled. Use its single-threaded atomics since allocations can
        # spill into PSRAM, outside the RP2350 hardware exclusive monitor.
        atomics = ffmpeg / "compat/atomics"
        hot_code = args.codec == "sbr"
        profile = [FAST_FLAGS, "-DFFMPEG_MCU_ITCM_CODEC=1"] if hot_code else [FAST_FLAGS]
        codec_flags = shlex.join([*profile, f"-I{atomics}", f"-I{atomics / 'dummy'}"])
        key = hashlib.sha256(configure.read_bytes() + revision + compiler +
                             (flags + codec_flags).encode()).hexdigest()
        stamp = ffmpeg_build / "configure.sha256"
        if not stamp.exists() or stamp.read_text() != key or not (ffmpeg_build / "config.h").exists():
            run("sh", str(configure), str(ffmpeg), str(ffmpeg_build), "arm-none-eabi-", "-O3",
                flags, env=dict(env, FFMPEG_MCU_ARCH="arm", FFMPEG_CH32_EXTRA_CFLAGS=codec_flags))
            stamp.write_text(key)
        stage_usac_output(ffmpeg, ffmpeg_build, adaptive=hot_code)
        if hot_code:
            stage_sbr_synthesis(ffmpeg, ffmpeg_build, lite=args.sbr_lite)
        run("make", "-C", str(ffmpeg_build), "-j", args.jobs, "libavcodec/libavcodec.a",
            "libavutil/libavutil.a")
        for library in ("avcodec", "avutil"):
            directory = ffmpeg_build / f"lib{library}"
            place_codec_sections(directory / f"lib{library}.a", directory / f"lib{library}-mw.a",
                                 tables=library == "avcodec", hot_code=hot_code)
        env.update(MW_FFMPEG_SOURCE=str(ffmpeg), MW_FFMPEG_BUILD=str(ffmpeg_build))
    codec_suffix = "" if args.codec == "fast" else f"-{args.codec}"
    if args.split_sbr:
        codec_suffix += "-split"
    if args.sbr_lite:
        codec_suffix += "-lite"
    if args.usb_audio_24k:
        codec_suffix += "-usb24"
    name = f"{args.board}-mw{codec_suffix}{clock_suffix}"
    features = [("sbr" if args.codec == "sbr" else "ffmpeg") if use_ffmpeg else "audio"]
    if args.split_sbr:
        features.append("split-sbr")
    if args.sbr_lite:
        features.append("sbr-lite")
    if args.usb_audio_24k:
        features.append("usb-audio-24k")
    build_uf2(cargo, env, name, "receiver", ",".join(features))

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain", default="1.95.0", help="Rust toolchain version")
    parser.add_argument("--stage-only", action="store_true")
    parser.add_argument("--codec", choices=["fast", "sbr", "fdk", "none"], default="fast",
                        help="DRM audio backend (sbr enables full-band FFmpeg and 48 kHz USB)")
    parser.add_argument("--board", choices=USB_BOARDS, default="fruit-jam")
    parser.add_argument("--clock", choices=["150", "240", "288", "336", "384"], default="288",
                        help="Receiver system clock in MHz")
    parser.add_argument("--core-mv", choices=["1200", "1300"], default="1200",
                        help="Experimental core regulator setting (1300 only at 384 MHz)")
    parser.add_argument("--qmi-profile", choices=["standard", "trial"], default="standard",
                        help="Try faster flash and PSRAM timing at 384 MHz")
    image = parser.add_mutually_exclusive_group()
    image.add_argument("--psram-test", action="store_true", help="Build the standalone PSRAM tester")
    image.add_argument("--usb-recovery", action="store_true", help="Build a stock-clock USB recovery image")
    parser.add_argument("--split-sbr", action="store_true", help="Try QMF synthesis on the idle DRM core")
    parser.add_argument("--sbr-lite", action="store_true", help="Use reduced-bandwidth SBR on Fruit Jam or Core2350B2")
    parser.add_argument("--usb-audio-24k", action="store_true", help="Send native 24 kHz USB audio with SBR Lite")
    parser.add_argument("--psram-clock", choices=["150", "288", "336", "384"], default="150",
                        help="Tester system clock in MHz")
    parser.add_argument("--jobs", default="8")
    args = parser.parse_args()
    if args.split_sbr and (args.codec != "sbr" or args.psram_test or args.usb_recovery):
        parser.error("--split-sbr requires the --codec sbr receiver build")
    if args.sbr_lite and (not args.split_sbr or args.board not in SBR_LITE_BOARDS):
        parser.error("--sbr-lite requires --split-sbr and --board fruit-jam or core2350b")
    if args.usb_audio_24k and not args.sbr_lite:
        parser.error("--usb-audio-24k requires --sbr-lite")
    clock = args.psram_clock if args.psram_test else args.clock
    if clock in ("336", "384") and args.board not in SBR_LITE_BOARDS:
        parser.error(f"the {clock} MHz profile requires --board fruit-jam or core2350b")
    if args.core_mv == "1300" and clock != "384":
        parser.error("--core-mv 1300 requires a 384 MHz Fruit Jam or Core2350B2 profile")
    if args.qmi_profile == "trial" and clock != "384":
        parser.error("--qmi-profile trial requires a 384 MHz Fruit Jam or Core2350B2 profile")
    if os.name == "posix":
        import fcntl
        # Board and codec targets share staged sources and codec build caches.
        BUILD.mkdir(parents=True, exist_ok=True)
        with (BUILD / ".build.lock").open("a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            build(args)
    else:
        build(args)

if __name__ == "__main__":
    main()
