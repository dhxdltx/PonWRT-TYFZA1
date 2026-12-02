//! Cane 2.5G FPGA OMCI transport over `molt_omci` (Ethertype 0x8888, 64-byte mode).
use super::cane;
use crate::platform::context::{ChannelGuard, ManagementLease};
use crate::platform::openwrt::packet::PacketSocket;
use crate::pon_engine::omci::{session::OmciTransport, wire::BaselineFrame};
use std::io;

const OMCI_DA: [u8; 6] = [0x00, 0x11, 0x11, 0x11, 0x11, 0x11];

pub struct CaneOmciTransport {
    id: u8,
    sa: [u8; 6],
    socket: PacketSocket,
}

impl CaneOmciTransport {
    pub fn open(id: u8) -> io::Result<Self> {
        // Ensure Cane FPGA OMCI framing is in 64-byte mode (16B header + 48B BaselineFrame).
        let _ = cane::write_reg(0x30005, 0x13);
        let hi = cane::read_reg(0x30001).unwrap_or(0);
        let lo = cane::read_reg(0x30000).unwrap_or(0);
        let sa = [
            ((hi >> 8) & 0xff) as u8,
            (hi & 0xff) as u8,
            ((lo >> 24) & 0xff) as u8,
            ((lo >> 16) & 0xff) as u8,
            ((lo >> 8) & 0xff) as u8,
            (lo & 0xff) as u8,
        ];
        let socket = PacketSocket::open("molt_omci")?;
        Ok(Self { id, sa, socket })
    }
}

impl OmciTransport for CaneOmciTransport {
    fn send(&mut self, frame: &BaselineFrame) -> io::Result<()> {
        let mut wire = [0u8; 64];
        wire[0..6].copy_from_slice(&OMCI_DA);
        wire[6..12].copy_from_slice(&self.sa);
        wire[12] = 0x88;
        wire[13] = 0x88;
        wire[14] = 0x00;
        wire[15] = self.id;
        wire[16..64].copy_from_slice(&frame.to_bytes());
        self.socket.transmit(&wire)
    }

    fn receive(&mut self) -> io::Result<Option<BaselineFrame>> {
        let mut buf = [0u8; 256];
        match self.socket.receive_into(&mut buf)? {
            Some((bytes, kind, _)) => {
                // Skip PACKET_OUTGOING (4) and frames that don't match 0x8888 + ONU ID.
                if kind == 4 || bytes.len() < 64 {
                    return Ok(None);
                }
                if bytes[12] != 0x88 || bytes[13] != 0x88 {
                    return Ok(None);
                }
                let rx_onu = u16::from_be_bytes([bytes[14], bytes[15]]);
                if rx_onu != u16::from(self.id) {
                    return Ok(None);
                }
                Ok(BaselineFrame::from_bytes(&bytes[16..64]).ok())
            }
            None => Ok(None),
        }
    }
}

pub struct CaneManagementLease {
    id: u8,
}

impl CaneManagementLease {
    pub fn open(id: u8) -> io::Result<Self> {
        let _ = cane::configure_slot_dba(id, 0x003c_003c, 0x0000_4bf0);
        Ok(Self { id })
    }
}

impl ManagementLease for CaneManagementLease {
    fn set_business_grant_floor(&mut self, _bytes: u16) -> io::Result<()> {
        // Cane 2.5G FPGA uses fixed 0x00004bf0 business grant for reliable upstream burst.
        cane::write_reg(0x41004 + u32::from(self.id) * 32, 0x0000_4bf0)
    }

    fn set_management_grant_floor(&mut self, _bytes: u16) -> io::Result<()> {
        cane::write_reg(0x41000 + u32::from(self.id) * 32, 0x003c_003c)
    }

    fn disarm(&mut self) {}
}

pub struct CaneChannelGuard;
impl ChannelGuard for CaneChannelGuard {}
