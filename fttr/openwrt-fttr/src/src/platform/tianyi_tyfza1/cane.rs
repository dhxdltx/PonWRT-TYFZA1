//! Cane 2.5G GPON FPGA (`/dev/fpga_mdio`) and RTL9617C Port 6 hardware access.
use std::fs::{self, OpenOptions};
use std::io;
use std::os::unix::io::AsRawFd;
use std::path::Path;
use std::process::Command;

const FPGA_DEV: &str = "/dev/fpga_mdio";
pub const CALIBRATION_PATH: &str = "/usr/lib/fttr/rtkoltbosa_k.bin";
pub const FACTORY_SOURCE_BIN: &str = "/usr/libexec/tyfza1-factory-source";

// Linux ioctl numbers for struct fpga_mdio_req { u32 addr; u32 data; } (8 bytes):
// _IOWR('F', 1, 8) = 0xC0084601
// _IOW('F', 2, 8)  = 0x40084602
const FPGA_IOC_READ: libc::c_ulong = 0xC008_4601;
const FPGA_IOC_WRITE: libc::c_ulong = 0x4008_4602;

#[repr(C)]
struct FpgaMdioReq {
    addr: u32,
    data: u32,
}

#[derive(Clone, Copy, Debug)]
pub struct SlotSnapshot {
    pub slot: u8,
    pub o5: bool,
    pub state_raw: u32,
    pub vendor: [u8; 4],
    pub serial: [u8; 4],
    pub eqd: u32,
}

pub fn read_reg(addr: u32) -> io::Result<u32> {
    let file = OpenOptions::new().read(true).write(true).open(FPGA_DEV)?;
    let mut req = FpgaMdioReq { addr, data: 0 };
    let rc = unsafe { libc::ioctl(file.as_raw_fd(), FPGA_IOC_READ as _, &mut req) };
    if rc < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(req.data)
}

pub fn write_reg(addr: u32, data: u32) -> io::Result<()> {
    let file = OpenOptions::new().read(true).write(true).open(FPGA_DEV)?;
    let mut req = FpgaMdioReq { addr, data };
    let rc = unsafe { libc::ioctl(file.as_raw_fd(), FPGA_IOC_WRITE as _, &mut req) };
    if rc < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

pub fn get_optical_tx_enable() -> io::Result<bool> {
    Ok((read_reg(0x20)? & 1) == 0)
}

pub fn set_optical_tx_enable(enabled: bool) -> io::Result<()> {
    write_reg(0x20, if enabled { 0 } else { 1 })
}

/// Control TYFZA1 downlink optical LED (FPGA 0x80 bits [20:18]):
/// 0 (0x00209249) = solid blue, 1 (0x00249249) = off.
pub fn set_downlink_led(o5_active: bool) -> io::Result<()> {
    write_reg(0x80, if o5_active { 0x0020_9249 } else { 0x0024_9249 })
}

pub fn firmware_version() -> String {
    match read_reg(0x0) {
        Ok(ver) => format!("ready (0x{ver:08x})"),
        Err(e) => format!("unavailable ({e})"),
    }
}

pub fn scan_slot(slot: u8) -> io::Result<SlotSnapshot> {
    let base = 0x40800u32 + u32::from(slot) * 4;
    let state_raw = read_reg(base + 3)?;
    let o5 = (state_raw & 3) == 3;
    let (lo, hi, eqd) = if o5 {
        (read_reg(base)?, read_reg(base + 1)?, read_reg(base + 2)?)
    } else {
        (0, 0, 0)
    };
    Ok(SlotSnapshot {
        slot,
        o5,
        state_raw,
        vendor: hi.to_be_bytes(),
        serial: lo.to_be_bytes(),
        eqd,
    })
}

pub fn configure_slot_dba(slot: u8, mgmt: u32, biz: u32) -> io::Result<()> {
    let base = 0x41000u32 + u32::from(slot) * 32;
    let _ = write_reg(0x40024, 0);
    write_reg(base, mgmt)?;
    let _ = write_reg(base + 1, 0);
    let _ = write_reg(base + 2, 0);
    write_reg(base + 4, biz)?;
    let _ = write_reg(base + 5, 0);
    let _ = write_reg(base + 6, 0);
    let _ = write_reg(0x40006, 5);
    Ok(())
}

/// Transmit a 12-byte ITU-T G.984.3 downstream PLOAM message via Cane FPGA TX registers.
pub fn send_ploam(bytes: &[u8]) -> io::Result<()> {
    if bytes.len() < 12 {
        return Err(io::Error::new(io::ErrorKind::InvalidInput, "short PLOAM frame"));
    }
    let a = u32::from_be_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
    let b = u32::from_be_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]);
    let c = u32::from_be_bytes([bytes[8], bytes[9], bytes[10], bytes[11]]);
    for _ in 0..300 {
        if (read_reg(0x40007)? & 2) == 0 {
            break;
        }
        std::thread::sleep(std::time::Duration::from_micros(50));
    }
    write_reg(0x40008, a)?;
    write_reg(0x40009, b)?;
    write_reg(0x4000a, c)?;
    write_reg(0x40007, 0)?;
    write_reg(0x40007, 1)?;
    for _ in 0..300 {
        if (read_reg(0x40007)? & 2) == 0 {
            break;
        }
        std::thread::sleep(std::time::Duration::from_micros(50));
    }
    write_reg(0x40007, 0)?;
    Ok(())
}

pub fn read_gem_counters(gem: u16) -> (u32, u32) {
    let ds = read_reg(0x31000 + u32::from(gem)).unwrap_or(0);
    let us = read_reg(0x32000 + u32::from(gem)).unwrap_or(0);
    (ds, us)
}

pub fn read_xge6_com() -> Option<u32> {
    let out = Command::new("devmem")
        .args(["0x4f430b200", "32"])
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    let s = String::from_utf8_lossy(&out.stdout);
    let trimmed = s.trim().trim_start_matches("0x").trim_start_matches("0X");
    u32::from_str_radix(trimmed, 16).ok()
}

/// Clear NI_HV_XGE_MAC_CFG_COM bits [1:0] (rpr_mode / stack_en) to prevent 4-byte RX truncation.
pub fn ensure_port6_rx_clean() {
    if read_xge6_com() != Some(0x0000_000C) {
        let _ = Command::new("devmem")
            .args(["0x4f430b200", "32", "0x0000000C"])
            .status();
    }
}

pub fn ensure_slot_bridge(slot: u8) {
    let gem = 256u16 + u16::from(slot);
    let outer = format!("fttr0.{gem}");
    let inner = format!("fttr0.{gem}.43");
    let _ = Command::new("ip").args(["link", "set", "fttr0", "up"]).status();
    let _ = Command::new("ip")
        .args(["link", "set", "molt_omci", "up"])
        .status();
    if !Path::new(&format!("/sys/class/net/{outer}")).exists() {
        let _ = Command::new("ip")
            .args([
                "link",
                "add",
                "link",
                "fttr0",
                "name",
                &outer,
                "type",
                "vlan",
                "id",
                &gem.to_string(),
            ])
            .status();
    }
    let _ = Command::new("ip").args(["link", "set", &outer, "up"]).status();
    if !Path::new(&format!("/sys/class/net/{inner}")).exists() {
        let _ = Command::new("ip")
            .args([
                "link",
                "add",
                "link",
                &outer,
                "name",
                &inner,
                "type",
                "vlan",
                "id",
                "43",
            ])
            .status();
    }
    let _ = Command::new("ip").args(["link", "set", &inner, "up"]).status();
    if !Path::new(&format!("/sys/class/net/{inner}/master")).exists() {
        let _ = Command::new("brctl")
            .args(["addif", "br-lan", &inner])
            .stderr(std::process::Stdio::null())
            .status();
    }
}

pub fn ensure_slot_management_bridge(slot: u8) {
    // Native traffic on the GEM VLAN carries ONU management.
    // Business traffic retains inner VLAN 43.
    let gem = 256u16 + u16::from(slot);
    let interface = format!("fttr0.{gem}");
    let netdev = format!("/sys/class/net/{interface}");
    let netdev = Path::new(&netdev);
    if Path::new("/sys/class/net/br-tr069/bridge").is_dir()
        && netdev.is_dir()
        && !netdev.join("master").exists()
    {
        let _ = Command::new("brctl")
            .args(["addif", "br-tr069", &interface])
            .status();
    }
}

pub fn ensure_calibration_file() {
    if Path::new(CALIBRATION_PATH).is_file() {
        return;
    }
    if Path::new(FACTORY_SOURCE_BIN).is_file() {
        let _ = Command::new(FACTORY_SOURCE_BIN)
            .args(["extract", CALIBRATION_PATH])
            .status();
    }
}

pub fn read_calibration_bytes() -> Option<Vec<u8>> {
    fs::read(CALIBRATION_PATH).ok()
}

pub fn calibration_sha256() -> Option<String> {
    use sha2::{Digest, Sha256};
    let bytes = read_calibration_bytes()?;
    let mut h = Sha256::new();
    h.update(&bytes);
    Some(format!("{:x}", h.finalize()))
}
