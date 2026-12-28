//! DRM30 receiver and service selection over the embedded DecDRM core.
use core::fmt::Write;
use decdrm_embedded_core::{
    fac::MscMode,
    fec::{BitMetric, qam::MetricKind},
    mux::{AudioDeframer, AudioParams, Ensemble, demultiplex},
    params::RobustnessMode,
    rx::{
        InputFormat, MscConfig, MscFrame, Receiver, ReceiverConfig, ReceiverEvent, RxState,
        SampleRate,
    },
};
use heapless::String;

pub const WIDE_OFFSET_HZ: u32 = 5_000;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Status {
    pub counts: [u32; 3],
    pub locked: bool,
    pub mode: Option<RobustnessMode>,
    pub label: String<24>,
}

pub struct Decoder {
    receiver: Receiver,
    ensemble: Ensemble,
    config: Option<MscConfig>,
    program: Option<(u8, AudioParams, usize, usize, AudioDeframer)>,
    counts: [u32; 3],
    wide: bool,
}

impl Decoder {
    pub fn new(wide: bool, guard: fn(usize, u32) -> bool) -> Self {
        let mut config = ReceiverConfig {
            input: InputFormat::Iq { swap: false },
            channels: 2,
            complete_msc_only: true,
            quantized_msc: true,
            msc_iterations: 0,
            sample_rate: SampleRate::Hz12000,
            msc_refinement_guard: Some(guard),
            ..ReceiverConfig::default()
        };
        if wide {
            config.sample_rate = SampleRate::Hz24000;
            config.initial_mode = RobustnessMode::A;
            config.metric = MetricKind::DreamLinear;
            config.msc_refinement_guard = None;
        }
        Self {
            receiver: Receiver::new(config),
            ensemble: Ensemble::default(),
            config: None,
            program: None,
            counts: [0; 3],
            wide,
        }
    }

    fn push_msc(
        &mut self,
        frame: &MscFrame,
        mut audio: impl FnMut(u8, &AudioParams, &[u8], Option<u8>),
    ) {
        self.counts[2] = self.counts[2].saturating_add(1);
        if !cfg!(feature = "audio") {
            return;
        }
        let Some(multiplex) = self.ensemble.multiplex() else {
            return;
        };
        let Some(service) = self.ensemble.services().find(|s| s.audio.is_some()) else {
            return;
        };
        let Some(params) = service.audio.as_ref() else {
            return;
        };
        let stream = usize::from(params.stream_id);
        let lengths = self.ensemble.stream_lengths();
        let Some(length) = lengths.get(stream).copied() else {
            return;
        };
        let mut streams = demultiplex(frame, multiplex);
        let Some(logical) = streams.get_mut(stream).and_then(Option::take) else {
            return;
        };
        if !self.program.as_ref().is_some_and(|(id, old, a, b, _)| {
            *id == service.short_id && old == params && *a == length.part_a && *b == length.part_b
        }) {
            self.program = AudioDeframer::new(params, length).ok().map(|deframer| {
                (
                    service.short_id,
                    params.clone(),
                    length.part_a,
                    length.part_b,
                    deframer,
                )
            });
        }
        if let Some((_, _, _, _, deframer)) = self.program.as_mut() {
            for unit in deframer.push_frame(&logical).frames {
                if unit.crc_ok != Some(false) && !unit.data.is_empty() {
                    audio(service.short_id, params, &unit.data, unit.crc_byte);
                }
            }
        }
    }

    pub fn push(
        &mut self,
        iq: &[f32],
        metrics: Option<&mut [BitMetric]>,
        refine: bool,
        mut audio: impl FnMut(u8, &AudioParams, &[u8], Option<u8>),
    ) {
        let mode = self.receiver.status().mode;
        let mapping = self.ensemble.channel().map(|channel| channel.msc_mode);
        let iterations = match (refine, self.wide, mode, mapping) {
            (true, true, Some(RobustnessMode::A), Some(MscMode::Qam16Sm)) => 1,
            (true, false, Some(RobustnessMode::B), Some(MscMode::Qam16Sm | MscMode::Qam64Sm)) => 8,
            _ => 0,
        };
        self.receiver.set_msc_iterations(iterations);
        for event in self.receiver.push_with_metrics(iq, metrics) {
            match event {
                ReceiverEvent::Fac(fac) => {
                    self.ensemble.update_fac(&fac);
                    self.counts[0] = self.counts[0].saturating_add(1);
                }
                ReceiverEvent::Sdc(sdc) if sdc.crc_ok => {
                    self.ensemble.update_sdc(&sdc.data);
                    self.counts[1] = self.counts[1].saturating_add(1);
                }
                ReceiverEvent::Restarted => {
                    self.ensemble.reset();
                    self.program = None;
                    self.counts = [0; 3];
                }
                ReceiverEvent::Resynchronising => self.program = None,
                ReceiverEvent::Msc(frame) if frame.complete => self.push_msc(&frame, &mut audio),
                _ => {}
            }
            let config = self.ensemble.msc_config();
            if self.config != config {
                self.config = config;
                self.receiver.set_msc_config(config);
            }
        }
    }

    pub fn counts(&self) -> [u32; 3] {
        self.counts
    }

    pub fn status(&self) -> Status {
        let locked = self.receiver.status().state == RxState::Locked;
        let mut label = String::new();
        if let Some(service) = self
            .ensemble
            .services()
            .find(|s| s.audio.is_some())
            .or_else(|| self.ensemble.services().next())
        {
            if let Some(name) = &service.label {
                for ch in name.chars() {
                    if label
                        .push(if ch.is_ascii_graphic() && !matches!(ch, ',' | ';') {
                            ch
                        } else {
                            ' '
                        })
                        .is_err()
                    {
                        break;
                    }
                }
            }
            if label.is_empty() {
                let _ = write!(label, "Service {}", service.short_id + 1);
            }
        }
        Status {
            counts: self.counts,
            locked,
            mode: self.receiver.status().mode,
            label,
        }
    }
}

/// Defer the costly refinements only as the capture backlog builds.
pub fn refinement_allowed(queued: u32, pass: usize, sign_errors_per_mille: u32) -> bool {
    const FRAME: u32 = 150;
    let fade = (queued >= 2 * FRAME && sign_errors_per_mille >= 70)
        || (queued >= 5 * FRAME && sign_errors_per_mille > 45);
    if pass > 1 && fade {
        return false;
    }
    let margin = if pass <= 4 { 1 } else { pass.min(8) as u32 };
    queued < 9 * FRAME - (FRAME / 2) * margin
}
