//! SimpleCAT receiver commands and the MicroDRM tuning/status extensions.
use core::fmt::{self, Write};
use heapless::{String, Vec};

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Command {
    Frequency,
    SetFrequency(u32),
    Mode,
    Analog,
    Ptt,
    Receive,
    Version,
    Drm,
    SetDrm { wide: bool, hz: u32 },
    Stats,
    Adc,
}

fn frequency(text: &str) -> Option<u32> {
    if text.is_empty() || !text.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    text.parse().ok()
}

fn parse(line: &[u8]) -> Option<Command> {
    let mut fields = core::str::from_utf8(line).ok()?.split_ascii_whitespace();
    let word = fields.next()?;
    let arg = fields.next();
    let value = fields.next();
    if fields.next().is_some() {
        return None;
    }
    Some(match (word, arg, value) {
        ("FREQ", None, None) => Command::Frequency,
        ("FREQ", Some(hz), None) => Command::SetFrequency(frequency(hz)?),
        ("MODE", None, None) => Command::Mode,
        ("MODE", Some("AM"), None) => Command::Analog,
        ("PTT", None, None) => Command::Ptt,
        ("TX", Some("OFF"), None) => Command::Receive,
        ("VERSION", None, None) => Command::Version,
        ("DRM", None, None) => Command::Drm,
        ("DRM", Some("OFF"), None) => Command::Analog,
        ("DRM", Some("A" | "B"), Some(hz)) => Command::SetDrm {
            wide: arg == Some("A"),
            hz: frequency(hz)?,
        },
        ("STATS", None, None) => Command::Stats,
        ("ADC", None, None) => Command::Adc,
        _ => return None,
    })
}

/// Assemble bounded CR-terminated commands across USB packets.
#[derive(Default)]
pub struct Parser {
    line: Vec<u8, 64>,
    overflow: bool,
}

impl Parser {
    pub fn clear(&mut self) {
        self.line.clear();
        self.overflow = false;
    }

    pub fn push(&mut self, byte: u8) -> Option<Option<Command>> {
        if matches!(byte, b'\r' | b'\n') {
            if self.line.is_empty() && !self.overflow {
                return None;
            }
            let command = if self.overflow {
                None
            } else {
                parse(&self.line)
            };
            self.clear();
            return Some(command);
        }
        if self.line.push(byte.to_ascii_uppercase()).is_err() {
            self.overflow = true;
        }
        None
    }
}

pub type Reply = String<64>;

pub fn reply(args: fmt::Arguments<'_>) -> Reply {
    let mut line = Reply::new();
    if line.write_fmt(args).is_err() || line.push_str("\r\n").is_err() {
        return Reply::try_from("ERR response length\r\n").unwrap();
    }
    line
}

#[cfg(test)]
mod tests {
    use super::*;

    fn command(parser: &mut Parser, wire: &[u8]) -> Option<Option<Command>> {
        wire.iter().filter_map(|&byte| parser.push(byte)).next()
    }

    #[test]
    fn accepts_simplecat_wire_format_and_our_drm_extension() {
        let mut parser = Parser::default();
        assert_eq!(command(&mut parser, b"FRE"), None);
        assert_eq!(
            command(&mut parser, b"Q 1000000\r\n"),
            Some(Some(Command::SetFrequency(1_000_000)))
        );
        assert_eq!(
            command(&mut parser, b"mode am\r"),
            Some(Some(Command::Analog))
        );
        assert_eq!(
            command(&mut parser, b"TX OFF\r"),
            Some(Some(Command::Receive))
        );
        assert_eq!(command(&mut parser, b"TX ON\r"), Some(None));
        assert_eq!(
            command(&mut parser, b"DRM B 1000000\r"),
            Some(Some(Command::SetDrm {
                wide: false,
                hz: 1_000_000
            }))
        );
        assert_eq!(
            reply(format_args!("FREQ {}", 792_000)).as_str(),
            "FREQ 792000\r\n"
        );
    }

    #[test]
    fn rejects_incomplete_or_oversized_commands_and_recovers() {
        let mut parser = Parser::default();
        assert_eq!(command(&mut parser, b"FREQ -1\r"), Some(None));
        assert_eq!(command(&mut parser, b"FREQ 1000 OTHER\r"), Some(None));
        assert_eq!(command(&mut parser, &[b'X'; 65]), None);
        assert_eq!(command(&mut parser, b"\r"), Some(None));
        assert_eq!(
            command(&mut parser, b"FREQ\r"),
            Some(Some(Command::Frequency))
        );
    }
}
