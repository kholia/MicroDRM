//! Modulate a synthetic DecDRM frame to real RF before ADC quantization.
use crate::{
    demod::{Decoder, WIDE_OFFSET_HZ},
    mw_ddc,
};
use decdrm_embedded_core::{
    fac::{ChannelParams, Fac, MscMode, SdcMode, ServiceParams},
    fec::mlc::MscProtection,
    mux::sdc::{
        AudioInfo, EntityBody, MultiplexDescription, SdcEntity, StreamLengths, encode_sdc_data,
    },
    params::RobustnessMode,
    tx::{Transmitter, TxConfig},
};
use mw_ddc::{Ddc, Plan};

#[test]
fn mode_a_locks_after_real_sampling_in_both_nyquist_zones() {
    let config = TxConfig {
        mode: RobustnessMode::A,
        ..TxConfig::default()
    };
    for hz in [810_000, 1_701_000] {
        check_rf(
            hz,
            config,
            Decoder::new(true, |_, _| true),
            Plan::rated(hz, 48_000, WIDE_OFFSET_HZ).unwrap(),
            1550.0,
            RobustnessMode::A,
        );
    }
}

#[test]
fn mode_b_locks_with_integer_and_fractional_adc_dividers() {
    // Match the channel in DecDRM/examples/station-tx-hack-rf-am.toml.
    let config = TxConfig {
        msc_mode: MscMode::Qam16Sm,
        sdc_mode: SdcMode::Qam4,
        protection: MscProtection {
            part_a: 0,
            part_b: 0,
            hierarchical: 0,
        },
        ..TxConfig::default()
    };
    // 62 ADC counts of peak amplitude correspond to about 100 mVpp at 3.3 V full scale.
    for (hz, adc_rate) in [(1_000_000, 480_000), (960_000, 288_000)] {
        let decoder = Decoder::new(false, |_, _| true);
        let plan = Plan::rated(hz, 24_000, 0).unwrap();
        assert_eq!(plan.adc_rate, adc_rate);
        check_rf(hz, config, decoder, plan, 62.0, RobustnessMode::B);
    }
}

// Portable reference for the firmware's Q15 HfInput half-band filter.
#[derive(Default)]
struct HalfBand {
    even: [(i16, i16); 16],
    odd: [(i16, i16); 32],
    head: usize,
}

impl HalfBand {
    fn filter_pair(&mut self, a: (i16, i16), b: (i16, i16)) -> (i32, i32) {
        const TAPS: [i32; 16] = [
            -4, 12, -24, 44, -73, 113, -169, 244, -344, 477, -656, 908, -1287, 1937, -3385, 10400,
        ];
        let head = self.head;
        self.even[head & 15] = a;
        self.odd[head] = b;
        self.head = (head + 1) & 31;
        let (i, q) = self.even[self.head & 15];
        let (mut i, mut q) = (16384 * i32::from(i), 16384 * i32::from(q));
        for (step, tap) in TAPS.into_iter().enumerate() {
            let left = self.odd[(self.head + step) & 31];
            let right = self.odd[head.wrapping_sub(step) & 31];
            i += tap * (i32::from(left.0) + i32::from(right.0));
            q += tap * (i32::from(left.1) + i32::from(right.1));
        }
        (i, q)
    }
}

fn check_rf(
    hz: u32,
    config: TxConfig,
    mut receiver: Decoder,
    plan: Plan,
    adc_peak: f32,
    expected_mode: RobustnessMode,
) {
    let mut tx = Transmitter::new(config).unwrap();
    let fac = Fac {
        channel: ChannelParams {
            enhancement: false,
            frame_index: 0,
            afs_valid: true,
            occupancy: config.occupancy,
            interleaving: config.interleaving,
            msc_mode: config.msc_mode,
            sdc_mode: config.sdc_mode,
            num_audio: 1,
            num_data: 0,
            reconfiguration_index: 0,
            toggle: false,
        },
        service: ServiceParams {
            service_id: 1,
            short_id: 0,
            audio_ca: false,
            language: 0,
            is_data: false,
            descriptor: 0,
            data_ca: false,
        },
    };
    let capacity = tx.msc_capacity().total_bits();
    let bits = vec![0; capacity];
    let mux = MultiplexDescription::new(
        0,
        config.protection.part_b as u8,
        &[StreamLengths {
            part_a: 0,
            part_b: capacity / 8,
        }],
    );
    let sdc = encode_sdc_data(
        &[
            SdcEntity {
                version: false,
                body: EntityBody::Multiplex(mux),
            },
            SdcEntity {
                version: false,
                body: EntityBody::Audio(AudioInfo {
                    coding: 3,
                    sample_rate: 7,
                    codec_config: vec![0xe0, 0, 0],
                    ..AudioInfo::default()
                }),
            },
        ],
        tx.sdc_capacity_bytes(),
    )
    .unwrap();
    assert!(sdc.skipped.is_empty());
    let frames: Vec<_> = (0..12)
        .flat_map(|index| {
            tx.transmit_frame(&fac, &bits, (index % 3 == 0).then_some(sdc.data.as_slice()))
                .unwrap()
        })
        .collect();
    let peak = frames
        .iter()
        .map(|sample| sample.norm())
        .fold(0.0, f32::max);
    let rate = plan.adc_rate / plan.samples_per_output as u32;
    let adc_clock = u64::from(plan.adc_clock.frequency());
    let step = (plan.adc_rate / 48_000) as usize; // TX produces 48 ksps.
    let mut ddc = Ddc::new(plan);
    let mut frontend = HalfBand::default();
    let mut pending = None;
    let mut block = [0.0f32; 256];
    let mut used = 0;
    for n in 0..(frames.len() - 1) * step {
        let cycles = n as u64 * u64::from(plan.adc_period_q8) >> 8;
        let tx_position = cycles * 48_000;
        let sample_index = (tx_position / adc_clock) as usize;
        let Some(pair) = frames.get(sample_index..sample_index + 2) else {
            break;
        };
        let fraction = (tx_position % adc_clock) as f32 / adc_clock as f32;
        let sample = pair[0] * (1.0 - fraction) + pair[1] * fraction;
        let phase = (cycles * u64::from(hz)) % adc_clock;
        let (sin, cos) = (std::f32::consts::TAU * phase as f32 / adc_clock as f32).sin_cos();
        let raw = (2048.0 + (sample.re * cos - sample.im * sin) * (adc_peak / peak))
            .round()
            .clamp(0.0, 4095.0) as u16;
        let Some(sample) = ddc.push(raw) else {
            continue;
        };
        let Some(previous) = pending.take() else {
            pending = Some(sample);
            continue;
        };
        let (i, q) = frontend.filter_pair(previous, sample);
        let to_float = |sample: i32| {
            if rate == 48_000 {
                // The wide path packs the half-band output into i16 I/Q blocks.
                (sample >> 15).clamp(i16::MIN as i32, i16::MAX as i32) as f32 / 32768.0
            } else {
                sample as f32 / (1 << 30) as f32
            }
        };
        block[used] = to_float(i);
        block[used + 1] = to_float(q);
        used += 2;
        if used == block.len() {
            receiver.push(&block, None, true, |_, _, _, _| {});
            used = 0;
        }
    }
    receiver.push(&block[..used], None, true, |_, _, _, _| {});
    let status = receiver.status();
    let [fac, sdc, msc] = status.counts;
    eprintln!(
        "{hz} Hz: mode={:?} FAC={fac} SDC={sdc} MSC={msc}",
        status.mode
    );
    assert!(status.locked);
    assert_eq!(status.mode, Some(expected_mode));
    assert!(fac > 0 && sdc > 0 && msc > 0);
}
