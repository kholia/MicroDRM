/* FPGA I/Q over I2S -> two-channel USB Audio Class capture bridge. */
#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/pulse_cnt.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tusb.h"
#include "usb_composite.h"
#include "tune_protocol.h"

#define IQ_SAMPLE_RATE 48000
#define FPGA_BCLK_GPIO ((gpio_num_t)CONFIG_USB_IQ_FPGA_BCLK_GPIO)
#define FPGA_DATA_GPIO ((gpio_num_t)CONFIG_USB_IQ_FPGA_DATA_GPIO)
#define FPGA_WS_GPIO ((gpio_num_t)CONFIG_USB_IQ_FPGA_WS_GPIO)
#if CONFIG_USB_IQ_FPGA_RESET_N_GPIO >= 0
#define FPGA_RESET_N_GPIO ((gpio_num_t)CONFIG_USB_IQ_FPGA_RESET_N_GPIO)
#endif
#define FPGA_LOCK_GPIO ((gpio_num_t)CONFIG_USB_IQ_FPGA_LOCK_GPIO)
#define FPGA_TUNE_TX_GPIO ((gpio_num_t)CONFIG_USB_IQ_FPGA_TUNE_TX_GPIO)
#define FPGA_TUNE_UART UART_NUM_1
#define FPGA_TUNE_BAUD 1000000

static const char *TAG = "usb-iq-sdr";
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
static i2s_chan_handle_t s_i2s_rx;
static pcnt_unit_handle_t s_ws_counter;
static atomic_uint_fast32_t s_i2s_dma_eofs;
static atomic_uint_fast32_t s_i2s_queue_overflows;
static atomic_uint_fast32_t s_tune_frequency_hz = DREAM_TUNE_DEFAULT_HZ;
static atomic_uint_fast32_t s_tune_phase_word = UINT32_C(113387137);
static atomic_uint_fast32_t s_tune_commands;
static atomic_uint_fast32_t s_tune_errors;
static uint8_t s_tune_sequence;
static bool s_tune_uart_ready;
#endif
static atomic_uint_fast64_t s_source_bytes;
static atomic_uint_fast64_t s_usb_bytes;
static atomic_uint_fast32_t s_usb_short_writes;
static atomic_uint_fast32_t s_read_errors;
static atomic_uint_fast64_t s_iq_frames;
static atomic_uint_fast64_t s_nonzero_frames;
static atomic_int_fast64_t s_i_sum;
static atomic_int_fast64_t s_q_sum;
static atomic_uint_fast64_t s_i_square_sum;
static atomic_uint_fast64_t s_q_square_sum;
static atomic_uint_fast64_t s_clipped_frames;
static atomic_uint_fast32_t s_i_peak;
static atomic_uint_fast32_t s_q_peak;
static atomic_bool s_audio_streaming;
static uint8_t s_audio_packet[IQ_SAMPLE_RATE / 1000 * 2 * sizeof(int16_t)]
    __attribute__((aligned(4)));

/* RTC slow memory normally survives panic/software resets.  These values let
   a serial capture prove that repeated banners are real resets rather than
   USB re-enumeration. */
#define BOOT_COUNTER_MAGIC UINT32_C(0x44524d42)
static RTC_NOINIT_ATTR uint32_t s_boot_counter_magic;
static RTC_NOINIT_ATTR uint32_t s_boot_counter;
static RTC_NOINIT_ATTR uint32_t s_previous_stage;
static RTC_NOINIT_ATTR int32_t s_previous_error;
static bool s_usb_stack_started;
static uint32_t s_report_previous_stage;
static int32_t s_report_previous_error;
static esp_reset_reason_t s_report_reset_reason;
static bool s_cdc_boot_reported;

enum {
    BOOT_STAGE_NONE = 0,
    BOOT_STAGE_APP = 1,
    BOOT_STAGE_FPGA_I2S = 2,
    BOOT_STAGE_UAC_REGISTER = 3,
    BOOT_STAGE_USB_COMPOSITE = 4,
    BOOT_STAGE_RUNNING = 5,
};

static void set_boot_stage(uint32_t stage)
{
    s_previous_stage = stage;
    s_previous_error = ESP_OK;
}

static void require_init_ok(esp_err_t error, const char *stage)
{
    if (error == ESP_OK) return;
    s_previous_error = error;
    ESP_EARLY_LOGE(TAG, "FATAL init stage '%s': %s (%d)",
                   stage, esp_err_to_name(error), (int)error);
    if (s_usb_stack_started) {
        /* If OTG already owns the PHY but the composite stack failed, reboot
           rather than remaining forever as neither CDC nor UAC. */
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    ESP_EARLY_LOGE(TAG, "serial console retained; halted");
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
/* One exact 1 kHz cycle at 48 ksps. Both channels carry the same PCM tone,
   making this directly audible through a normal microphone monitor. */
static const int16_t s_sine_1khz[48] = {
         0,  1566,  3106,  4592,  6000,  7305,  8485,  9518,
     10392, 11087, 11591, 11897, 12000, 11897, 11591, 11087,
     10392,  9518,  8485,  7305,  6000,  4592,  3106,  1566,
         0, -1566, -3106, -4592, -6000, -7305, -8485, -9518,
    -10392,-11087,-11591,-11897,-12000,-11897,-11591,-11087,
    -10392, -9518, -8485, -7305, -6000, -4592, -3106, -1566,
};
static uint32_t s_tone_phase;

static void fill_internal_tone(uint8_t *buffer, size_t length)
{
    const size_t frames = length / 4;
    for (size_t frame = 0; frame < frames; ++frame) {
        const int16_t sample = s_sine_1khz[s_tone_phase];
        memcpy(buffer + frame * 4, &sample, sizeof(sample));
        memcpy(buffer + frame * 4 + 2, &sample, sizeof(sample));
        if (++s_tone_phase == 48) s_tone_phase = 0;
    }
    if (frames * 4 < length)
        memset(buffer + frames * 4, 0, length - frames * 4);
}
#endif

static uint32_t abs_s16(int16_t value)
{
    return value < 0 ? (uint32_t)(-(int32_t)value) : (uint32_t)value;
}

static void atomic_max_u32(atomic_uint_fast32_t *target, uint32_t value)
{
    uint_fast32_t current = atomic_load(target);
    while (current < value &&
           !atomic_compare_exchange_weak(target, &current, value)) {
    }
}

static void inspect_iq_block(const uint8_t *buffer, size_t length)
{
    const size_t frames = length / (2 * sizeof(int16_t));
    uint64_t nonzero = 0;
    int64_t i_sum = 0;
    int64_t q_sum = 0;
    uint64_t i_square_sum = 0;
    uint64_t q_square_sum = 0;
    uint64_t clipped = 0;
    uint32_t i_peak = 0;
    uint32_t q_peak = 0;

    for (size_t frame = 0; frame < frames; ++frame) {
        int16_t i;
        int16_t q;
        memcpy(&i, buffer + frame * 4, sizeof(i));
        memcpy(&q, buffer + frame * 4 + 2, sizeof(q));
        const uint32_t i_abs = abs_s16(i);
        const uint32_t q_abs = abs_s16(q);
        i_sum += i;
        q_sum += q;
        i_square_sum += (uint64_t)((int64_t)i * i);
        q_square_sum += (uint64_t)((int64_t)q * q);
        if (i_abs > i_peak) i_peak = i_abs;
        if (q_abs > q_peak) q_peak = q_abs;
        if (i != 0 || q != 0) ++nonzero;
        if (i == INT16_MIN || i == INT16_MAX ||
            q == INT16_MIN || q == INT16_MAX) ++clipped;
    }

    atomic_fetch_add(&s_iq_frames, frames);
    atomic_fetch_add(&s_nonzero_frames, nonzero);
    atomic_fetch_add(&s_i_sum, i_sum);
    atomic_fetch_add(&s_q_sum, q_sum);
    atomic_fetch_add(&s_i_square_sum, i_square_sum);
    atomic_fetch_add(&s_q_square_sum, q_square_sum);
    atomic_fetch_add(&s_clipped_frames, clipped);
    atomic_max_u32(&s_i_peak, i_peak);
    atomic_max_u32(&s_q_peak, q_peak);
}

static void fill_iq_packet(uint8_t *buffer, size_t length)
{
    size_t total = 0;
#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
    fill_internal_tone(buffer, length);
    total = length;
#else
    while (total < length) {
        size_t got = 0;
        esp_err_t err = i2s_channel_read(s_i2s_rx, buffer + total,
                                         length - total, &got,
                                         portMAX_DELAY);
        if (err != ESP_OK || got == 0) {
            atomic_fetch_add(&s_read_errors, 1);
            memset(buffer + total, 0, length - total);
            total = length;
            break;
        }
        total += got;
    }
#endif
    inspect_iq_block(buffer, total);
    atomic_fetch_add(&s_source_bytes, total);
}

/* TinyUSB master is fed directly from a source-paced task.  At full speed one
   USB frame carries exactly 48 stereo S16LE frames (192 bytes). */
static void audio_source_task(void *unused)
{
    (void)unused;
#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
    TickType_t next_tone_frame = xTaskGetTickCount();
#endif

    for (;;) {
        if (!atomic_load(&s_audio_streaming) || !tud_audio_mounted()) {
            vTaskDelay(pdMS_TO_TICKS(1));
#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
            next_tone_frame = xTaskGetTickCount();
#endif
            continue;
        }
#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
        vTaskDelayUntil(&next_tone_frame, pdMS_TO_TICKS(1));
#endif
        fill_iq_packet(s_audio_packet, sizeof(s_audio_packet));
        tu_fifo_t *const fifo = tud_audio_get_ep_in_ff();
        if (fifo != NULL && tu_fifo_remaining(fifo) < sizeof(s_audio_packet))
            atomic_fetch_add(&s_usb_short_writes, 1);
        const uint16_t written =
            tud_audio_write(s_audio_packet, sizeof(s_audio_packet));
        atomic_fetch_add(&s_usb_bytes, written);
        if (written != sizeof(s_audio_packet))
            atomic_fetch_add(&s_usb_short_writes, 1);
    }
}

/* UAC2 clock entity 4: one fixed, valid 48 kHz sample clock. */
bool tud_audio_get_req_entity_cb(uint8_t rhport,
                                 tusb_control_request_t const *request)
{
    const uint8_t entity = TU_U16_HIGH(request->wIndex);
    const uint8_t selector = TU_U16_HIGH(request->wValue);
    if (entity != 4) return false;

    if (selector == AUDIO20_CS_CTRL_SAM_FREQ) {
        if (request->bRequest == AUDIO20_CS_REQ_CUR) {
            audio20_control_cur_4_t current = {
                .bCur = (int32_t)tu_htole32(IQ_SAMPLE_RATE),
            };
            return tud_audio_buffer_and_schedule_control_xfer(
                rhport, request, &current, sizeof(current));
        }
        if (request->bRequest == AUDIO20_CS_REQ_RANGE) {
            audio20_control_range_4_n_t(1) range = {
                .wNumSubRanges = tu_htole16(1),
                .subrange[0] = {
                    .bMin = (int32_t)tu_htole32(IQ_SAMPLE_RATE),
                    .bMax = (int32_t)tu_htole32(IQ_SAMPLE_RATE),
                    .bRes = 0,
                },
            };
            return tud_audio_buffer_and_schedule_control_xfer(
                rhport, request, &range, sizeof(range));
        }
    }
    if (selector == AUDIO20_CS_CTRL_CLK_VALID &&
        request->bRequest == AUDIO20_CS_REQ_CUR) {
        audio20_control_cur_1_t valid = {.bCur = 1};
        return tud_audio_buffer_and_schedule_control_xfer(
            rhport, request, &valid, sizeof(valid));
    }
    return false;
}

bool tud_audio_set_req_entity_cb(uint8_t rhport,
                                 tusb_control_request_t const *request,
                                 uint8_t *buffer)
{
    (void)rhport;
    const uint8_t entity = TU_U16_HIGH(request->wIndex);
    const uint8_t selector = TU_U16_HIGH(request->wValue);
    if (entity != 4 || selector != AUDIO20_CS_CTRL_SAM_FREQ ||
        request->bRequest != AUDIO20_CS_REQ_CUR ||
        request->wLength != sizeof(audio20_control_cur_4_t))
        return false;
    const uint32_t requested = tu_le32toh(
        (uint32_t)((const audio20_control_cur_4_t *)buffer)->bCur);
    return requested == IQ_SAMPLE_RATE;
}

bool tud_audio_set_itf_cb(uint8_t rhport,
                           tusb_control_request_t const *request)
{
    (void)rhport;
    const uint8_t interface = TU_U16_LOW(request->wIndex);
    const uint8_t alternate = TU_U16_LOW(request->wValue);
    if (interface == ITF_NUM_AUDIO_STREAMING_MIC)
        atomic_store(&s_audio_streaming, alternate != 0);
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport,
                                    tusb_control_request_t const *request)
{
    (void)rhport;
    if (TU_U16_LOW(request->wIndex) == ITF_NUM_AUDIO_STREAMING_MIC)
        atomic_store(&s_audio_streaming, false);
    return true;
}

#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
static bool i2s_rx_done_cb(i2s_chan_handle_t channel,
                           i2s_event_data_t *event, void *context)
{
    (void)channel;
    (void)event;
    (void)context;
    atomic_fetch_add(&s_i2s_dma_eofs, 1);
    return false;
}

static bool i2s_rx_overflow_cb(i2s_chan_handle_t channel,
                               i2s_event_data_t *event, void *context)
{
    (void)channel;
    (void)event;
    (void)context;
    /* An idle UAC host intentionally leaves RX DMA undrained.  Count only
       overflows that can damage an active capture, not harmless idle churn. */
    if (atomic_load(&s_audio_streaming))
        atomic_fetch_add(&s_i2s_queue_overflows, 1);
    return false;
}

static void configure_fpga_control(void)
{
#if CONFIG_USB_IQ_FPGA_RESET_N_GPIO >= 0
    gpio_config_t reset = {
        .pin_bit_mask = 1ULL << FPGA_RESET_N_GPIO,
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    require_init_ok(gpio_config(&reset), "FPGA reset GPIO config");
    require_init_ok(gpio_set_level(FPGA_RESET_N_GPIO, 0),
                    "FPGA reset assert");
#endif

    gpio_config_t lock = {
        .pin_bit_mask = 1ULL << FPGA_LOCK_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    require_init_ok(gpio_config(&lock), "FPGA lock GPIO config");

    const uart_config_t uart_config = {
        .baud_rate = FPGA_TUNE_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t error = uart_param_config(FPGA_TUNE_UART, &uart_config);
    if (error == ESP_OK) {
        error = uart_set_pin(FPGA_TUNE_UART, FPGA_TUNE_TX_GPIO,
                             UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE,
                             UART_PIN_NO_CHANGE);
    }
    if (error == ESP_OK) {
        /* ESP-IDF requires RX to exceed the hardware FIFO even for a
           TX-only link.  TX=0 deliberately uses the small blocking path;
           each protected tuning command is only nine bytes. */
        error = uart_driver_install(FPGA_TUNE_UART, 256, 0, 0, NULL, 0);
    }
    if (error == ESP_OK) {
        s_tune_uart_ready = true;
    } else {
        /* Tuning is optional.  Never suppress the UAC2 device because its
           control UART is unavailable; retain the 792-kHz FPGA default. */
        atomic_fetch_add(&s_tune_errors, 1);
        ESP_LOGE(TAG, "FPGA tuning disabled: %s (%d)",
                 esp_err_to_name(error), (int)error);
    }
}

static bool send_tune_frequency(uint32_t frequency_hz)
{
    if (!s_tune_uart_ready || frequency_hz < DREAM_TUNE_MIN_HZ ||
        frequency_hz > DREAM_TUNE_MAX_HZ) {
        atomic_fetch_add(&s_tune_errors, 1);
        return false;
    }
    const uint32_t word = dream_tune_phase_word(frequency_hz,
                                                DREAM_TUNE_ADC_HZ);
    uint8_t frame[DREAM_TUNE_FRAME_SIZE];
    dream_tune_build_frame(frame, ++s_tune_sequence, word);
    if (uart_write_bytes(FPGA_TUNE_UART, frame, sizeof(frame)) !=
        (int)sizeof(frame)) {
        atomic_fetch_add(&s_tune_errors, 1);
        return false;
    }
    atomic_store(&s_tune_frequency_hz, frequency_hz);
    atomic_store(&s_tune_phase_word, word);
    atomic_fetch_add(&s_tune_commands, 1);
    return true;
}

static void process_cdc_command(const char *line)
{
    while (*line == ' ' || *line == '\t') ++line;
    const char *argument = NULL;
    if (!strncasecmp(line, "FREQ ", 5)) argument = line + 5;
    else if ((line[0] == 'F' || line[0] == 'f') &&
             (line[1] == ' ' || line[1] == '\t')) argument = line + 2;
    if (argument) {
        char *end = NULL;
        const unsigned long long parsed = strtoull(argument, &end, 10);
        while (end && (*end == ' ' || *end == '\t')) ++end;
        if (end == argument || (end && *end) || parsed > UINT32_MAX ||
            !send_tune_frequency((uint32_t)parsed)) {
            usb_composite_cdc_printf(
                "ERR frequency must be %" PRIu32 "..%" PRIu32 " Hz\r\n",
                DREAM_TUNE_MIN_HZ, DREAM_TUNE_MAX_HZ);
            return;
        }
        usb_composite_cdc_printf(
            "OK FREQ=%" PRIu32 " PHASE=%" PRIuFAST32 " SEQ=%u\r\n",
            (uint32_t)parsed, atomic_load(&s_tune_phase_word),
            s_tune_sequence);
    } else if (!strcasecmp(line, "STATUS")) {
        usb_composite_cdc_printf(
            "TUNE FREQ=%" PRIuFAST32 " PHASE=%" PRIuFAST32
            " COMMANDS=%" PRIuFAST32 " ERRORS=%" PRIuFAST32 "\r\n",
            atomic_load(&s_tune_frequency_hz),
            atomic_load(&s_tune_phase_word),
            atomic_load(&s_tune_commands), atomic_load(&s_tune_errors));
    } else if (!strcasecmp(line, "HELP") || !strcmp(line, "?")) {
        usb_composite_cdc_printf(
            "Commands: FREQ <Hz> | F <Hz> | STATUS | HELP\r\n");
    } else if (*line) {
        atomic_fetch_add(&s_tune_errors, 1);
        usb_composite_cdc_printf("ERR unknown command; type HELP\r\n");
    }
}

static void cdc_rx_handler(const uint8_t *data, size_t length, void *context)
{
    (void)context;
    static char line[64];
    static size_t used;
    for (size_t i = 0; i < length; ++i) {
        const uint8_t byte = data[i];
        if (byte == '\r' || byte == '\n') {
            if (used) {
                line[used] = 0;
                process_cdc_command(line);
                used = 0;
            }
        } else if (byte >= 0x20 && byte < 0x7f) {
            if (used + 1 < sizeof(line)) line[used++] = (char)byte;
            else {
                used = 0;
                atomic_fetch_add(&s_tune_errors, 1);
            }
        }
    }
}

static void configure_i2s_slave(void)
{
    i2s_chan_config_t channel =
        I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
    /* One DMA EOF is exactly one full-speed USB audio frame.  Matching these
       boundaries avoids five-packet bursts into TinyUSB's small capture FIFO. */
    channel.dma_desc_num = 8;
    channel.dma_frame_num = IQ_SAMPLE_RATE / 1000;  /* 48 frames = 192 B. */
    require_init_ok(i2s_new_channel(&channel, NULL, &s_i2s_rx),
                    "I2S RX channel allocation");

    i2s_std_config_t standard = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(IQ_SAMPLE_RATE),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = FPGA_BCLK_GPIO,
            .ws = FPGA_WS_GPIO,
            .dout = I2S_GPIO_UNUSED,
            .din = FPGA_DATA_GPIO,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    require_init_ok(i2s_channel_init_std_mode(s_i2s_rx, &standard),
                    "I2S slave-mode initialization");

    const i2s_event_callbacks_t callbacks = {
        .on_recv = i2s_rx_done_cb,
        .on_recv_q_ovf = i2s_rx_overflow_cb,
    };
    require_init_ok(i2s_channel_register_event_callback(
                        s_i2s_rx, &callbacks, NULL),
                    "I2S RX diagnostic callbacks");

    /* Count WS rising edges independently of I2S.  A healthy 48 ksps source
       produces 96,000 edges in each two-second statistics interval. */
    const pcnt_unit_config_t unit_config = {
        .low_limit = -1,
        .high_limit = 30000,
        .flags.accum_count = true,
    };
    require_init_ok(pcnt_new_unit(&unit_config, &s_ws_counter),
                    "WS pulse-counter allocation");
    const pcnt_chan_config_t ws_channel_config = {
        .edge_gpio_num = FPGA_WS_GPIO,
        .level_gpio_num = -1,
        .flags.virt_level_io_level = 1,
    };
    pcnt_channel_handle_t ws_channel = NULL;
    require_init_ok(pcnt_new_channel(s_ws_counter, &ws_channel_config,
                                     &ws_channel),
                    "WS pulse-counter channel");
    require_init_ok(pcnt_channel_set_edge_action(
                        ws_channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                        PCNT_CHANNEL_EDGE_ACTION_HOLD),
                    "WS pulse-counter edge action");
    require_init_ok(pcnt_channel_set_level_action(
                        ws_channel, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                        PCNT_CHANNEL_LEVEL_ACTION_KEEP),
                    "WS pulse-counter level action");
    require_init_ok(pcnt_unit_add_watch_point(s_ws_counter, 30000),
                    "WS pulse-counter watch point");
    require_init_ok(pcnt_unit_enable(s_ws_counter),
                    "WS pulse-counter enable");
    require_init_ok(pcnt_unit_clear_count(s_ws_counter),
                    "WS pulse-counter clear");
    require_init_ok(pcnt_unit_start(s_ws_counter),
                    "WS pulse-counter start");
    require_init_ok(i2s_channel_enable(s_i2s_rx), "I2S RX enable");
}
#endif

static void stats_task(void *unused)
{
    (void)unused;
    uint64_t previous_bytes = 0;
    uint64_t previous_frames = 0;
    uint64_t previous_nonzero = 0;
    int64_t previous_i_sum = 0;
    int64_t previous_q_sum = 0;
    uint64_t previous_i_square_sum = 0;
    uint64_t previous_q_square_sum = 0;
    uint64_t previous_clipped_frames = 0;
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
    int previous_ws_edges = 0;
    uint32_t previous_dma_eofs = 0;
#endif
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        const uint64_t bytes = atomic_load(&s_source_bytes);
        const uint64_t frames = atomic_load(&s_iq_frames);
        const uint64_t nonzero = atomic_load(&s_nonzero_frames);
        const int64_t i_sum = atomic_load(&s_i_sum);
        const int64_t q_sum = atomic_load(&s_q_sum);
        const uint64_t i_square_sum = atomic_load(&s_i_square_sum);
        const uint64_t q_square_sum = atomic_load(&s_q_square_sum);
        const uint64_t clipped_frames = atomic_load(&s_clipped_frames);
        const uint64_t delta_frames = frames - previous_frames;
        const uint64_t delta_nonzero = nonzero - previous_nonzero;
        const int64_t i_mean = delta_frames ?
            (i_sum - previous_i_sum) / (int64_t)delta_frames : 0;
        const int64_t q_mean = delta_frames ?
            (q_sum - previous_q_sum) / (int64_t)delta_frames : 0;
        const uint64_t delta_i_square =
            i_square_sum - previous_i_square_sum;
        const uint64_t delta_q_square =
            q_square_sum - previous_q_square_sum;
        const uint64_t delta_clipped =
            clipped_frames - previous_clipped_frames;
        const double i_rms = delta_frames ?
            sqrt((double)delta_i_square / (double)delta_frames) : 0.0;
        const double q_rms = delta_frames ?
            sqrt((double)delta_q_square / (double)delta_frames) : 0.0;
        const double i_dbfs = i_rms > 0.0 ?
            20.0 * log10(i_rms / 32767.0) : -120.0;
        const double q_dbfs = q_rms > 0.0 ?
            20.0 * log10(q_rms / 32767.0) : -120.0;
        const uint32_t i_peak = atomic_exchange(&s_i_peak, 0);
        const uint32_t q_peak = atomic_exchange(&s_q_peak, 0);
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
        const int lock = gpio_get_level(FPGA_LOCK_GPIO);
        const char *source = "FPGA-I2S";
        int ws_edges = 0;
        if (pcnt_unit_get_count(s_ws_counter, &ws_edges) != ESP_OK)
            ws_edges = previous_ws_edges;
        const int ws_rate = (ws_edges - previous_ws_edges) / 2;
        const uint32_t dma_eofs = atomic_load(&s_i2s_dma_eofs);
        const uint32_t dma_eof_rate = (dma_eofs - previous_dma_eofs) / 2;
#else
        const int lock = -1;
        const char *source = "S3-TONE";
#endif
        if (usb_composite_cdc_connected() && !s_cdc_boot_reported) {
            usb_composite_cdc_printf(
                "\r\nDream CDC+UAC2 READY boot=%" PRIu32
                " reset-reason=%d previous-stage=%" PRIu32
                " previous-error=%" PRId32 " source=%s\r\n",
                s_boot_counter, (int)s_report_reset_reason,
                s_report_previous_stage, s_report_previous_error, source);
            s_cdc_boot_reported = true;
        }
        ESP_LOGI(TAG, "source=%s FPGA-lock=%d bytes=%" PRIu64 " (%" PRIu64
                      " B/s) USB=%" PRIu64 " B short=%" PRIuFAST32
                      " errors=%" PRIuFAST32 " active=%d"
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
                      " WS=%d/s DMA=%" PRIu32 "/s qovf=%" PRIuFAST32
                      " freq=%" PRIuFAST32 " tune=%" PRIuFAST32
                      " tuneerr=%" PRIuFAST32
#endif
                      " IQ=%" PRIu64 " nonzero=%" PRIu64
                      " peak=%" PRIu32 "/%" PRIu32
                      " mean=%" PRId64 "/%" PRId64
                      " rms=%.1f/%.1f dBFS=%.1f/%.1f clip=%" PRIu64,
                 source, lock, bytes,
                 (bytes - previous_bytes) / 2,
                 atomic_load(&s_usb_bytes),
                 atomic_load(&s_usb_short_writes),
                 atomic_load(&s_read_errors),
                 atomic_load(&s_audio_streaming),
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
                 ws_rate, dma_eof_rate,
                 atomic_load(&s_i2s_queue_overflows),
                 atomic_load(&s_tune_frequency_hz),
                 atomic_load(&s_tune_commands),
                 atomic_load(&s_tune_errors),
#endif
                 delta_frames, delta_nonzero, i_peak, q_peak,
                 i_mean, q_mean, i_rms, q_rms, i_dbfs, q_dbfs,
                 delta_clipped);
        usb_composite_cdc_printf(
            "source=%s FPGA-lock=%d bytes=%" PRIu64 " (%" PRIu64
            " B/s) USB=%" PRIu64 " B short=%" PRIuFAST32
            " errors=%" PRIuFAST32 " active=%d"
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
            " WS=%d/s DMA=%" PRIu32 "/s qovf=%" PRIuFAST32
            " freq=%" PRIuFAST32 " tune=%" PRIuFAST32
            " tuneerr=%" PRIuFAST32
#endif
            " IQ=%" PRIu64 " nonzero=%" PRIu64
            " peak=%" PRIu32 "/%" PRIu32
            " mean=%" PRId64 "/%" PRId64
            " rms=%.1f/%.1f dBFS=%.1f/%.1f clip=%" PRIu64 "\r\n",
            source, lock, bytes, (bytes - previous_bytes) / 2,
            atomic_load(&s_usb_bytes),
            atomic_load(&s_usb_short_writes),
            atomic_load(&s_read_errors),
            atomic_load(&s_audio_streaming),
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
            ws_rate, dma_eof_rate,
            atomic_load(&s_i2s_queue_overflows),
            atomic_load(&s_tune_frequency_hz),
            atomic_load(&s_tune_commands),
            atomic_load(&s_tune_errors),
#endif
            delta_frames, delta_nonzero, i_peak, q_peak, i_mean, q_mean,
            i_rms, q_rms, i_dbfs, q_dbfs, delta_clipped);
        previous_bytes = bytes;
        previous_frames = frames;
        previous_nonzero = nonzero;
        previous_i_sum = i_sum;
        previous_q_sum = q_sum;
        previous_i_square_sum = i_square_sum;
        previous_q_square_sum = q_square_sum;
        previous_clipped_frames = clipped_frames;
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
        previous_ws_edges = ws_edges;
        previous_dma_eofs = dma_eofs;
#endif
    }
}

void app_main(void)
{
    if (s_boot_counter_magic != BOOT_COUNTER_MAGIC) {
        s_boot_counter_magic = BOOT_COUNTER_MAGIC;
        s_boot_counter = 0;
        s_previous_stage = BOOT_STAGE_NONE;
        s_previous_error = ESP_OK;
    }
    s_report_previous_stage = s_previous_stage;
    s_report_previous_error = s_previous_error;
    ++s_boot_counter;
    s_report_reset_reason = esp_reset_reason();
#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
    const char *boot_source = "S3-TONE";
#else
    const char *boot_source = "FPGA-I2S";
#endif
    ESP_EARLY_LOGI(TAG, "EARLY BOOT count=%" PRIu32 " reset-reason=%d "
                        "previous-stage=%" PRIu32 " previous-error=%" PRId32
                        " source=%s",
                   s_boot_counter, (int)s_report_reset_reason,
                   s_report_previous_stage, s_report_previous_error,
                   boot_source);
    set_boot_stage(BOOT_STAGE_APP);
    ESP_LOGI(TAG, "init stage 1/4: application entered");

#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
    set_boot_stage(BOOT_STAGE_FPGA_I2S);
    ESP_LOGI(TAG, "init stage 2/4: configuring FPGA GPIO and I2S RX");
    configure_fpga_control();
    configure_i2s_slave();

    /* When wired, release the independently configured FPGA only after RX DMA
       is ready.  The direct AD9226 header profile deliberately omits reset. */
#if CONFIG_USB_IQ_FPGA_RESET_N_GPIO >= 0
    require_init_ok(gpio_set_level(FPGA_RESET_N_GPIO, 1),
                    "FPGA reset release");
#endif
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!gpio_get_level(FPGA_LOCK_GPIO))
        ESP_LOGW(TAG, "FPGA PLL lock is low; USB will carry zeros/stale data");
#endif

    set_boot_stage(BOOT_STAGE_UAC_REGISTER);
    ESP_LOGI(TAG, "init stage 3/4: native TinyUSB UAC2 producer configured");

    set_boot_stage(BOOT_STAGE_USB_COMPOSITE);
    ESP_LOGI(TAG, "init stage 4/4: starting TinyUSB CDC+UAC2 composite");
    s_usb_stack_started = true;
#if CONFIG_USB_IQ_SOURCE_FPGA_I2S
    usb_composite_set_cdc_rx_handler(cdc_rx_handler, NULL);
#endif
    require_init_ok(usb_composite_init(), "TinyUSB composite initialization");
    require_init_ok(
        xTaskCreate(audio_source_task, "uac_source", 4096, NULL,
                    CONFIG_USB_IQ_AUDIO_TASK_PRIORITY, NULL) == pdPASS
            ? ESP_OK : ESP_ERR_NO_MEM,
        "UAC2 source task");
    set_boot_stage(BOOT_STAGE_RUNNING);
#if CONFIG_USB_IQ_SOURCE_INTERNAL_TONE
    ESP_LOGI(TAG, "isolation gate 1: S3 tone -> composite UAC2 ready");
#else
    ESP_LOGI(TAG, "FPGA I2S -> composite UAC2 ready: 48 ksps S16LE stereo");
    ESP_LOGI(TAG, "FPGA link: BCLK=GPIO%d DATA=GPIO%d WS=GPIO%d "
                  "RESET_N=%d LOCK=GPIO%d TUNE_TX=GPIO%d@%d",
             FPGA_BCLK_GPIO, FPGA_DATA_GPIO, FPGA_WS_GPIO,
             CONFIG_USB_IQ_FPGA_RESET_N_GPIO, FPGA_LOCK_GPIO,
             FPGA_TUNE_TX_GPIO, FPGA_TUNE_BAUD);
#endif
    ESP_LOGI(TAG, "CDC and UAC2 now share native USB (GPIO19=D-, GPIO20=D+)");
    require_init_ok(
        xTaskCreate(stats_task, "iq_stats", 4096, NULL, 3, NULL) == pdPASS
            ? ESP_OK : ESP_ERR_NO_MEM,
        "CDC statistics task");
}
