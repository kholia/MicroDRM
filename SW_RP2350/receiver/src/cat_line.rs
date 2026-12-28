//! Observe CAT line coding and DTR without consuming CDC class requests.
use embassy_usb::{
    Handler,
    control::{OutResponse, Recipient, Request, RequestType},
};

pub struct CatLineObserver {
    interface: u8,
    dtr: bool,
}

impl CatLineObserver {
    pub const fn new(interface: u8) -> Self {
        Self {
            interface,
            dtr: false,
        }
    }
}

impl Handler for CatLineObserver {
    fn reset(&mut self) {
        self.dtr = false;
        // Reset must wake a CAT write even if the host never asserted DTR.
        crate::end_cat_session();
    }

    fn configured(&mut self, configured: bool) {
        if !configured {
            self.dtr = false;
            crate::end_cat_session();
        }
    }

    fn enabled(&mut self, enabled: bool) {
        if !enabled {
            self.dtr = false;
            crate::end_cat_session();
        }
    }

    fn control_out(&mut self, request: Request, data: &[u8]) -> Option<OutResponse> {
        if request.request_type != RequestType::Class
            || request.recipient != Recipient::Interface
            || request.index != u16::from(self.interface)
        {
            return None;
        }
        match request.request {
            0x20 if request.value == 0 && request.length == 7 && data.len() == 7 => {
                // stty can change the baud rate while the port is open.
                if data[..4] == 1200u32.to_le_bytes() {
                    crate::request_usb_boot();
                }
            }
            0x22 if request.length == 0 && data.is_empty() => {
                let dtr = request.value & 1 != 0;
                // A reader can already be waiting when the host opens the
                // port. Only a close invalidates its pending CAT work.
                if self.dtr && !dtr {
                    crate::end_cat_session();
                }
                self.dtr = dtr;
            }
            _ => {}
        }
        // The CDC handler still owns validation and acknowledgement.
        None
    }
}
