mod mw_ddc;

use mw_ddc::{AdcClock, Ddc, MAX_HZ, MIN_HZ, Plan};
use std::f64::consts::TAU;

fn correlate(carrier: u32, rate: u32, offset: i32, probe: i32) -> f64 {
    let plan = Plan::new(carrier, rate, 0).unwrap();
    correlate_plan(plan, carrier, rate, offset, probe)
}

fn correlate_plan(plan: Plan, carrier: u32, rate: u32, offset: i32, probe: i32) -> f64 {
    assert_eq!(
        plan.samples_per_output * rate as usize,
        plan.adc_rate as usize
    );
    let mut ddc = Ddc::new(plan);
    let mut n = 0;
    let mut i = 0.0;
    let mut q = 0.0;
    let count = rate / 10;
    let clock = f64::from(plan.adc_clock.frequency());
    for sample in 0..plan.adc_rate / 10 {
        let cycles = (u64::from(sample) * u64::from(plan.adc_period_q8)) >> 8;
        let phase = TAU * cycles as f64 * f64::from(carrier as i32 + offset) / clock;
        let raw = (2048.0 + 700.0 * phase.cos()).round() as u16;
        if let Some((re, im)) = ddc.push(raw) {
            if n >= 256 {
                let phase = TAU
                    * f64::from(n)
                    * plan.samples_per_output as f64
                    * f64::from(plan.adc_period_q8)
                    * f64::from(probe)
                    / (256.0 * clock);
                i += f64::from(re) * phase.cos() + f64::from(im) * phase.sin();
                q += f64::from(im) * phase.cos() - f64::from(re) * phase.sin();
            }
            n += 1;
        }
    }
    assert_eq!(n, count);
    i.hypot(q) / f64::from(n - 256)
}

#[test]
fn preserves_spectral_orientation_and_rejects_aliases() {
    for carrier in [520_000, 810_000, 1_395_000, 1_401_000, 1_710_000] {
        for rate in [24_000, 48_000] {
            for offset in [-3_000, 3_000] {
                let wanted = correlate(carrier, rate, offset, offset);
                let image = correlate(carrier, rate, offset, -offset);
                assert!(wanted > 5000.0, "{carrier} {rate}: {wanted}");
                assert!(image < wanted * 0.005, "{carrier} {rate}: {image}");
            }
            let desired = correlate(carrier, rate, 3_000, 3_000);
            let folded = correlate(carrier, rate, rate as i32 + 3_000, 3_000);
            assert!(folded < desired * 0.003, "{carrier} {rate}: {folded}");
        }
    }
}

#[test]
fn rejects_unsupported_rates_and_bands() {
    assert!(Plan::new(519_000, 24_000, 0).is_none());
    assert!(Plan::new(1_711_000, 24_000, 0).is_none());
    assert!(Plan::new(810_000, 240_000, 0).is_none());
    assert_eq!(
        Plan::new(810_000, 24_000, 0).unwrap().adc_period_q8,
        100 << 8
    );
    assert_eq!(
        Plan::new(1_701_000, 48_000, 0).unwrap().adc_period_q8,
        120 << 8
    );
}

#[test]
fn rated_profiles_cover_medium_wave_without_nearby_folds() {
    for hz in MIN_HZ..=MAX_HZ {
        let plan = Plan::rated(hz, 48_000, 5_000).unwrap();
        let half_rate = plan.adc_rate / 2;
        let alias = hz % half_rate;
        assert!(alias.min(half_rate - alias) >= 24_000, "{hz}");
        assert_eq!(plan.adc_clock, AdcClock::Usb);
        assert_eq!(plan.samples_per_output * 48_000, plan.adc_rate as usize);
    }
    for hz in [792_000, 1_000_000] {
        let plan = Plan::rated(hz, 24_000, 0).unwrap();
        assert_eq!(plan.adc_rate, 480_000);
        assert_eq!(plan.adc_period_q8, 100 << 8);
    }
}

#[test]
fn fractional_288_ksps_profile_preserves_iq_orientation() {
    let plan = Plan::rated(960_000, 24_000, 0).unwrap();
    assert_eq!(plan.adc_rate, 288_000);
    assert_eq!(plan.adc_period_q8, 42_667);
    let wanted = correlate_plan(plan, 960_000, 24_000, 3_000, 3_000);
    let image = correlate_plan(plan, 960_000, 24_000, 3_000, -3_000);
    assert!(wanted > 5000.0, "wanted: {wanted}");
    assert!(image < wanted * 0.005, "wanted: {wanted}, image: {image}");
}

#[test]
fn rated_decimation_rejects_images_and_fir_aliases() {
    for carrier in [699_000, 792_000, 960_000, 1_000_000] {
        for rate in [24_000, 48_000] {
            let plan = Plan::rated(carrier, rate, 0).unwrap();
            let wanted = correlate_plan(plan, carrier, rate, 3_000, 3_000);
            let image = correlate_plan(plan, carrier, rate, 3_000, -3_000);
            let aliased = correlate_plan(plan, carrier, rate, rate as i32 + 3_000, 3_000);
            assert!(wanted > 5000.0, "{carrier} {rate}: wanted {wanted}");
            assert!(image < wanted * 0.005, "{carrier} {rate}: image {image}");
            assert!(
                aliased < wanted * 0.003,
                "{carrier} {rate}: alias {aliased}"
            );
        }
    }
}
