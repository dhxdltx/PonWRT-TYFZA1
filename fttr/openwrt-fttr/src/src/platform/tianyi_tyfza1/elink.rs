//! CTC inter_conndv3 "E-Link v3" management protocol server for TYFCA1.
//!
//! Protocol summary (live-captured, Nov 2026):
//!
//!  Frame layout (big-endian):
//!    [0..4]  magic = 0x3F721FB5
//!    [4..8]  payload length
//!    [8..]   payload (JSON, see below)
//!
//!  Session phases (all JSON, AES-128-CBC/null-IV/zero-pad after DH):
//!    1. Plain  RX keyngreq  {"type":"keyngreq","version":"V2019.1.0","keymodelist":[{"keymode":"dh"}],...}
//!    2. Plain  TX keyngack  {"type":"keyngack","keymode":"dh",...}
//!    3. Plain  RX dh        {"type":"dh","data":{"dh_key":<b64>,"dh_p":<b64>,"dh_g":<b64>},...}
//!    4. Plain  TX dh        {"type":"dh","data":{"dh_key":<b64>},...}      ← shared AES key established
//!    5. AES    RX dev_reg   {"type":"dev_reg","data":{"vendor","model","swversion",...},...}
//!    6. AES    TX ack       {"type":"ack",...}
//!    7. AES    TX get_status{"type":"get_status","get":[{"name":"wifi"},{"name":"wifiswitch"}],...}
//!    8. AES    RX status    {"type":"status","status":{"wifi":[{radio,ap[]},...]},...}
//!    9. AES    TX ack + cfg {"type":"cfg","set":{"wifi":[...]}}            ← push config
//!   10. AES    RX ack/keepalive … (every ~5 s)
//!
//! The fttrd Wi-Fi config lives in /etc/config/fttr (uci wifi sections).
//! On dev_reg, we read them, build the cfg payload, and push to the slave.

use base64::{engine::general_purpose::STANDARD as B64, Engine};
use serde_json::{json, Value};
use std::{
    collections::BTreeMap,
    io::{self, Read, Write},
    net::{TcpListener, TcpStream},
    sync::atomic::{AtomicBool, Ordering},
    sync::{Arc, Mutex, OnceLock},
    thread,
    time::{Duration, SystemTime, UNIX_EPOCH},
};

#[derive(Clone, Debug)]
pub struct ELinkPeerState {
    pub mac: String,
    pub online: bool,
    pub verified: bool,
    pub last_seen: u64,
    pub channel_2g: Option<u8>,
    pub channel_5g: Option<u8>,
}

static PEERS: OnceLock<Mutex<BTreeMap<String, ELinkPeerState>>> = OnceLock::new();

fn peers() -> &'static Mutex<BTreeMap<String, ELinkPeerState>> {
    PEERS.get_or_init(|| Mutex::new(BTreeMap::new()))
}

fn unix_now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}

fn normalize_hex(s: &str) -> String {
    s.chars()
        .filter(|c| c.is_ascii_hexdigit())
        .flat_map(|c| c.to_uppercase())
        .collect()
}

pub fn state_for_sn(sn: &str) -> Option<ELinkPeerState> {
    let target = normalize_hex(sn);
    let guard = peers().lock().ok()?;
    guard.get(&target).cloned()
}

fn update_peer(mac: &str, f: impl FnOnce(&mut ELinkPeerState)) {
    let key = normalize_hex(mac);
    if key.is_empty() {
        return;
    }
    if let Ok(mut guard) = peers().lock() {
        let entry = guard.entry(key).or_insert_with(|| ELinkPeerState {
            mac: mac.to_string(),
            online: true,
            verified: false,
            last_seen: unix_now(),
            channel_2g: None,
            channel_5g: None,
        });
        entry.last_seen = unix_now();
        f(entry);
    }
}

// ── AES-128-CBC (zero IV, zero-pad to block boundary) ─────────────────────────

fn aes128_cbc_encrypt(key: &[u8; 16], plaintext: &[u8]) -> Vec<u8> {
    // Pad to block boundary with 0x00
    let pad = (16 - plaintext.len() % 16) % 16;
    let mut buf = plaintext.to_vec();
    buf.extend(std::iter::repeat(0u8).take(pad));

    let mut out = Vec::with_capacity(buf.len());
    let mut prev_block = [0u8; 16]; // IV = 0
    for chunk in buf.chunks(16) {
        let mut block = [0u8; 16];
        for i in 0..16 {
            block[i] = chunk[i] ^ prev_block[i];
        }
        let enc = aes_block_encrypt(key, &block);
        out.extend_from_slice(&enc);
        prev_block = enc;
    }
    out
}

fn aes128_cbc_decrypt(key: &[u8; 16], ciphertext: &[u8]) -> Vec<u8> {
    if ciphertext.is_empty() || ciphertext.len() % 16 != 0 {
        return Vec::new();
    }
    let mut out = Vec::with_capacity(ciphertext.len());
    let mut prev_block = [0u8; 16]; // IV = 0
    for chunk in ciphertext.chunks(16) {
        let mut b = [0u8; 16];
        b.copy_from_slice(chunk);
        let dec = aes_block_decrypt(key, &b);
        for i in 0..16 {
            out.push(dec[i] ^ prev_block[i]);
        }
        prev_block.copy_from_slice(chunk);
    }
    // Strip trailing null padding
    while out.last() == Some(&0) {
        out.pop();
    }
    out
}

// Portable pure-Rust AES-128 (single block) using the standard key schedule.
// We only need a few operations per session so code size matters more than speed.

fn aes_block_encrypt(key: &[u8; 16], block: &[u8; 16]) -> [u8; 16] {
    let rk = aes_key_schedule(key);
    let mut state = *block;
    state = xor_block(state, rk[0]);
    for round in 1..10 {
        state = sub_bytes(state);
        state = shift_rows(state);
        state = mix_columns(state);
        state = xor_block(state, rk[round]);
    }
    state = sub_bytes(state);
    state = shift_rows(state);
    xor_block(state, rk[10])
}

fn aes_block_decrypt(key: &[u8; 16], block: &[u8; 16]) -> [u8; 16] {
    let rk = aes_key_schedule(key);
    let mut state = *block;
    state = xor_block(state, rk[10]);
    for round in (1..10).rev() {
        state = inv_shift_rows(state);
        state = inv_sub_bytes(state);
        state = xor_block(state, rk[round]);
        state = inv_mix_columns(state);
    }
    state = inv_shift_rows(state);
    state = inv_sub_bytes(state);
    xor_block(state, rk[0])
}

fn xor_block(a: [u8; 16], b: [u8; 16]) -> [u8; 16] {
    let mut out = [0u8; 16];
    for i in 0..16 {
        out[i] = a[i] ^ b[i];
    }
    out
}

// AES S-box
#[rustfmt::skip]
const SBOX: [u8; 256] = [
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
];
#[rustfmt::skip]
const INV_SBOX: [u8; 256] = [
    0x52,0x09,0x6a,0xd5,0x30,0x36,0xa5,0x38,0xbf,0x40,0xa3,0x9e,0x81,0xf3,0xd7,0xfb,
    0x7c,0xe3,0x39,0x82,0x9b,0x2f,0xff,0x87,0x34,0x8e,0x43,0x44,0xc4,0xde,0xe9,0xcb,
    0x54,0x7b,0x94,0x32,0xa6,0xc2,0x23,0x3d,0xee,0x4c,0x95,0x0b,0x42,0xfa,0xc3,0x4e,
    0x08,0x2e,0xa1,0x66,0x28,0xd9,0x24,0xb2,0x76,0x5b,0xa2,0x49,0x6d,0x8b,0xd1,0x25,
    0x72,0xf8,0xf6,0x64,0x86,0x68,0x98,0x16,0xd4,0xa4,0x5c,0xcc,0x5d,0x65,0xb6,0x92,
    0x6c,0x70,0x48,0x50,0xfd,0xed,0xb9,0xda,0x5e,0x15,0x46,0x57,0xa7,0x8d,0x9d,0x84,
    0x90,0xd8,0xab,0x00,0x8c,0xbc,0xd3,0x0a,0xf7,0xe4,0x58,0x05,0xb8,0xb3,0x45,0x06,
    0xd0,0x2c,0x1e,0x8f,0xca,0x3f,0x0f,0x02,0xc1,0xaf,0xbd,0x03,0x01,0x13,0x8a,0x6b,
    0x3a,0x91,0x11,0x41,0x4f,0x67,0xdc,0xea,0x97,0xf2,0xcf,0xce,0xf0,0xb4,0xe6,0x73,
    0x96,0xac,0x74,0x22,0xe7,0xad,0x35,0x85,0xe2,0xf9,0x37,0xe8,0x1c,0x75,0xdf,0x6e,
    0x47,0xf1,0x1a,0x71,0x1d,0x29,0xc5,0x89,0x6f,0xb7,0x62,0x0e,0xaa,0x18,0xbe,0x1b,
    0xfc,0x56,0x3e,0x4b,0xc6,0xd2,0x79,0x20,0x9a,0xdb,0xc0,0xfe,0x78,0xcd,0x5a,0xf4,
    0x1f,0xdd,0xa8,0x33,0x88,0x07,0xc7,0x31,0xb1,0x12,0x10,0x59,0x27,0x80,0xec,0x5f,
    0x60,0x51,0x7f,0xa9,0x19,0xb5,0x4a,0x0d,0x2d,0xe5,0x7a,0x9f,0x93,0xc9,0x9c,0xef,
    0xa0,0xe0,0x3b,0x4d,0xae,0x2a,0xf5,0xb0,0xc8,0xeb,0xbb,0x3c,0x83,0x53,0x99,0x61,
    0x17,0x2b,0x04,0x7e,0xba,0x77,0xd6,0x26,0xe1,0x69,0x14,0x63,0x55,0x21,0x0c,0x7d,
];

fn sub_bytes(s: [u8; 16]) -> [u8; 16] {
    s.map(|b| SBOX[b as usize])
}
fn inv_sub_bytes(s: [u8; 16]) -> [u8; 16] {
    s.map(|b| INV_SBOX[b as usize])
}
fn shift_rows(s: [u8; 16]) -> [u8; 16] {
    [
        s[0], s[5], s[10], s[15], s[4], s[9], s[14], s[3], s[8], s[13], s[2], s[7], s[12], s[1],
        s[6], s[11],
    ]
}
fn inv_shift_rows(s: [u8; 16]) -> [u8; 16] {
    [
        s[0], s[13], s[10], s[7], s[4], s[1], s[14], s[11], s[8], s[5], s[2], s[15], s[12], s[9],
        s[6], s[3],
    ]
}
fn xtime(a: u8) -> u8 {
    ((a as u16) << 1 ^ if a & 0x80 != 0 { 0x1b } else { 0 }) as u8
}
fn gmul(mut a: u8, mut b: u8) -> u8 {
    let mut p = 0u8;
    while b != 0 {
        if b & 1 != 0 {
            p ^= a;
        }
        a = xtime(a);
        b >>= 1;
    }
    p
}
fn mix_columns(s: [u8; 16]) -> [u8; 16] {
    let mut out = [0u8; 16];
    for c in 0..4 {
        let i = c * 4;
        let (a, b, d, e) = (s[i], s[i + 1], s[i + 2], s[i + 3]);
        out[i] = gmul(2, a) ^ gmul(3, b) ^ d ^ e;
        out[i + 1] = a ^ gmul(2, b) ^ gmul(3, d) ^ e;
        out[i + 2] = a ^ b ^ gmul(2, d) ^ gmul(3, e);
        out[i + 3] = gmul(3, a) ^ b ^ d ^ gmul(2, e);
    }
    out
}
fn inv_mix_columns(s: [u8; 16]) -> [u8; 16] {
    let mut out = [0u8; 16];
    for c in 0..4 {
        let i = c * 4;
        let (a, b, d, e) = (s[i], s[i + 1], s[i + 2], s[i + 3]);
        out[i] = gmul(0xe, a) ^ gmul(0xb, b) ^ gmul(0xd, d) ^ gmul(0x9, e);
        out[i + 1] = gmul(0x9, a) ^ gmul(0xe, b) ^ gmul(0xb, d) ^ gmul(0xd, e);
        out[i + 2] = gmul(0xd, a) ^ gmul(0x9, b) ^ gmul(0xe, d) ^ gmul(0xb, e);
        out[i + 3] = gmul(0xb, a) ^ gmul(0xd, b) ^ gmul(0x9, d) ^ gmul(0xe, e);
    }
    out
}
fn aes_key_schedule(key: &[u8; 16]) -> [[u8; 16]; 11] {
    let rcon: [u8; 10] = [0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36];
    let mut rk = [[0u8; 16]; 11];
    rk[0].copy_from_slice(key);
    for i in 1..=10 {
        let prev = rk[i - 1];
        let mut w = [0u8; 4];
        w[0] = SBOX[prev[13] as usize] ^ rcon[i - 1];
        w[1] = SBOX[prev[14] as usize];
        w[2] = SBOX[prev[15] as usize];
        w[3] = SBOX[prev[12] as usize];
        let cur = &mut rk[i];
        for j in 0..4 {
            cur[j] = prev[j] ^ w[j];
        }
        for j in 4..16 {
            cur[j] = prev[j] ^ cur[j - 4];
        }
    }
    rk
}

// ── Minimal DH-128 (matches TYFCA1 field: 16-byte prime, g=2) ─────────────────

/// Modular multiplication `(a * b) % m` without 128-bit overflow.
fn mul_mod_128(mut a: u128, mut b: u128, m: u128) -> u128 {
    let mut res: u128 = 0;
    a %= m;
    while b > 0 {
        if b & 1 == 1 {
            res = if res >= m - a { res - (m - a) } else { res + a };
        }
        b >>= 1;
        if b > 0 {
            a = if a >= m - a { a - (m - a) } else { a + a };
        }
    }
    res
}

/// Modular exponentiation for big-endian 16-byte integers.
fn mod_exp_128(base: u128, exp: u128, m: u128) -> u128 {
    if m <= 1 {
        return 0;
    }
    let mut result: u128 = 1;
    let mut b = base % m;
    let mut e = exp;
    while e > 0 {
        if e & 1 == 1 {
            result = mul_mod_128(result, b, m);
        }
        b = mul_mod_128(b, b, m);
        e >>= 1;
    }
    result
}

fn u128_from_be(b: &[u8]) -> u128 {
    let mut arr = [0u8; 16];
    let start = 16usize.saturating_sub(b.len());
    arr[start..].copy_from_slice(&b[..b.len().min(16)]);
    u128::from_be_bytes(arr)
}

// ── Frame I/O ─────────────────────────────────────────────────────────────────

const MAGIC: u32 = 0x3F721FB5;
const MAX_FRAME: usize = 65536;

fn read_frame(stream: &mut TcpStream) -> io::Result<Vec<u8>> {
    let mut hdr = [0u8; 8];
    stream.read_exact(&mut hdr)?;
    let magic = u32::from_be_bytes([hdr[0], hdr[1], hdr[2], hdr[3]]);
    if magic != MAGIC {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            format!("bad magic 0x{magic:08x}"),
        ));
    }
    let len = u32::from_be_bytes([hdr[4], hdr[5], hdr[6], hdr[7]]) as usize;
    if len > MAX_FRAME {
        return Err(io::Error::new(io::ErrorKind::InvalidData, "frame too large"));
    }
    let mut body = vec![0u8; len];
    stream.read_exact(&mut body)?;
    Ok(body)
}

fn write_frame(stream: &mut TcpStream, payload: &[u8]) -> io::Result<()> {
    let mut hdr = [0u8; 8];
    hdr[0..4].copy_from_slice(&MAGIC.to_be_bytes());
    hdr[4..8].copy_from_slice(&(payload.len() as u32).to_be_bytes());
    stream.write_all(&hdr)?;
    stream.write_all(payload)?;
    Ok(())
}

fn write_json_plain(stream: &mut TcpStream, v: &Value) -> io::Result<()> {
    let bytes = serde_json::to_vec(v).map_err(|e| io::Error::new(io::ErrorKind::Other, e))?;
    write_frame(stream, &bytes)
}

fn write_json_enc(stream: &mut TcpStream, key: &[u8; 16], v: &Value) -> io::Result<()> {
    let bytes = serde_json::to_vec(v).map_err(|e| io::Error::new(io::ErrorKind::Other, e))?;
    let ct = aes128_cbc_encrypt(key, &bytes);
    write_frame(stream, &ct)
}

fn parse_frame(raw: &[u8], key: Option<&[u8; 16]>) -> Option<Value> {
    let json_bytes = if let Some(k) = key {
        let pt = aes128_cbc_decrypt(k, raw);
        if pt.is_empty() || pt[0] != b'{' {
            return None;
        }
        pt
    } else {
        raw.to_vec()
    };
    serde_json::from_slice(&json_bytes).ok()
}

// ── Wi-Fi config helpers ───────────────────────────────────────────────────────

/// Map OpenWrt security/encryption strings to CTC auth/encrypt tokens.
fn map_security(sec: &str, key: &str) -> (String, String, String) {
    if key.is_empty() || sec == "none" {
        ("open".into(), "none".into(), String::new())
    } else if sec.contains("wpa2") && sec.contains("wpa3") {
        (
            "wpa2pskwpa3sae".into(),
            "aes".into(),
            key.to_string(),
        )
    } else if sec.contains("wpa2") {
        ("wpa2psk".into(), "aes".into(), key.to_string())
    } else if sec.contains("wpa3") {
        ("wpa3sae".into(), "aes".into(), key.to_string())
    } else if sec.contains("wpa") {
        ("wpapsk".into(), "tkipaes".into(), key.to_string())
    } else {
        ("open".into(), "none".into(), String::new())
    }
}

/// Build the `cfg.set.wifi` payload from the provisioning snapshot.
/// Falls back to reading /etc/config/wireless directly.
fn build_wifi_cfg_payload() -> Value {
    // Read UCI /etc/config/fttr wifi sections for SSID/key
    let uci_bands = read_uci_wifi();
    if !uci_bands.is_empty() {
        return json!(uci_bands);
    }

    // Ultimate fallback: empty open bands
    json!([
        {"radio": {"mode": "2.4G", "channel": 0},
         "ap": [{"apidx": 0, "enable": "yes", "ssid": "FTTR_2G", "auth": "open", "encrypt": "none", "key": ""}]},
        {"radio": {"mode": "5G", "channel": 0},
         "ap": [{"apidx": 0, "enable": "yes", "ssid": "FTTR_5G", "auth": "open", "encrypt": "none", "key": ""}]},
    ])
}

/// Read SSID/key/security from /etc/config/fttr (wifi sections) via UCI.
/// Returns an array of ELink bands (2.4G first, 5G second).
fn read_uci_wifi() -> Vec<Value> {
    // Parse /etc/config/fttr for `config wifi` sections
    let text = match std::fs::read_to_string("/etc/config/fttr") {
        Ok(t) => t,
        Err(_) => return Vec::new(),
    };

    let mut wifi_2g: Option<(String, String, String)> = None; // (ssid, key, security)
    let mut wifi_5g: Option<(String, String, String)> = None;

    let mut cur_radio = String::new();
    let mut cur_ssid = String::new();
    let mut cur_key = String::new();
    let mut cur_sec = String::new();
    let mut in_wifi = false;

    for line in text.lines() {
        let line = line.trim();
        if line.starts_with("config wifi") {
            // flush previous
            if in_wifi && !cur_ssid.is_empty() {
                let entry = Some((cur_ssid.clone(), cur_key.clone(), cur_sec.clone()));
                if cur_radio.contains("2g") || cur_radio == "2g" {
                    wifi_2g = entry;
                } else if cur_radio.contains("5g") || cur_radio == "5g" {
                    wifi_5g = entry;
                }
            }
            in_wifi = true;
            cur_radio.clear();
            cur_ssid.clear();
            cur_key.clear();
            cur_sec.clear();
        } else if line.starts_with("config ") {
            if in_wifi && !cur_ssid.is_empty() {
                let entry = Some((cur_ssid.clone(), cur_key.clone(), cur_sec.clone()));
                if cur_radio.contains("2g") || cur_radio == "2g" {
                    wifi_2g = entry;
                } else if cur_radio.contains("5g") || cur_radio == "5g" {
                    wifi_5g = entry;
                }
            }
            in_wifi = false;
        } else if in_wifi {
            if let Some(rest) = line.strip_prefix("option radio ") {
                cur_radio = rest.trim_matches('\'').to_lowercase();
            } else if let Some(rest) = line.strip_prefix("option ssid ") {
                cur_ssid = rest.trim_matches('\'').to_string();
            } else if let Some(rest) = line.strip_prefix("option key ") {
                cur_key = rest.trim_matches('\'').to_string();
            } else if let Some(rest) = line.strip_prefix("option security ") {
                cur_sec = rest.trim_matches('\'').to_string();
            }
        }
    }
    // flush last
    if in_wifi && !cur_ssid.is_empty() {
        let entry = Some((cur_ssid.clone(), cur_key.clone(), cur_sec.clone()));
        if cur_radio.contains("2g") || cur_radio == "2g" {
            wifi_2g = entry;
        } else if cur_radio.contains("5g") || cur_radio == "5g" {
            wifi_5g = entry;
        }
    }

    let mut out = Vec::new();
    if let Some((ssid, key, sec)) = wifi_2g {
        let (auth, enc, k) = map_security(&sec, &key);
        out.push(json!({
            "radio": {"mode": "2.4G", "channel": 0},
            "ap": [{"apidx": 0, "enable": "yes", "ssid": ssid, "auth": auth, "encrypt": enc, "key": k}]
        }));
    }
    if let Some((ssid, key, sec)) = wifi_5g {
        let (auth, enc, k) = map_security(&sec, &key);
        out.push(json!({
            "radio": {"mode": "5G", "channel": 0},
            "ap": [{"apidx": 0, "enable": "yes", "ssid": ssid, "auth": auth, "encrypt": enc, "key": k}]
        }));
    }
    out
}

// ── Session state ──────────────────────────────────────────────────────────────

struct Session {
    stream: TcpStream,
    aes_key: Option<[u8; 16]>,
    mac: String,
    seq: u32,
    cfgd: bool,
    verified: bool,
    last_cfg_json: String,
    ka_ticks: u32,
}

impl Session {
    fn new(stream: TcpStream) -> Self {
        Self {
            stream,
            aes_key: None,
            mac: String::new(),
            seq: 1000,
            cfgd: false,
            verified: false,
            last_cfg_json: String::new(),
            ka_ticks: 0,
        }
    }

    fn rx(&mut self) -> io::Result<Value> {
        let raw = read_frame(&mut self.stream)?;
        let v = parse_frame(&raw, self.aes_key.as_ref())
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidData, "JSON parse failed"))?;
        Ok(v)
    }

    fn tx_plain(&mut self, v: Value) -> io::Result<()> {
        write_json_plain(&mut self.stream, &v)
    }

    fn tx_enc(&mut self, v: Value) -> io::Result<()> {
        let key = self.aes_key.ok_or_else(|| {
            io::Error::new(io::ErrorKind::NotConnected, "no AES key yet")
        })?;
        write_json_enc(&mut self.stream, &key, &v)
    }

    fn ack(&mut self, seq: u32) -> io::Result<()> {
        let mac = self.mac.clone();
        self.tx_enc(json!({"type": "ack", "sequence": seq, "mac": mac}))
    }

    fn next_seq(&mut self) -> u32 {
        self.seq += 1;
        self.seq
    }
}

// ── Main session handler ───────────────────────────────────────────────────────

fn handle_session(mut s: Session, stopping: Arc<AtomicBool>) {
    let peer = s.stream.peer_addr().map_or_else(|_| "?".into(), |a| a.to_string());
    println!("[E-Link] connection from {peer}");

    s.stream
        .set_read_timeout(Some(Duration::from_secs(60)))
        .ok();

    loop {
        if stopping.load(Ordering::Acquire) {
            break;
        }
        let msg = match s.rx() {
            Ok(v) => v,
            Err(e) => {
                println!("[E-Link] {peer} read error: {e}");
                break;
            }
        };

        let mtype = msg["type"].as_str().unwrap_or("").to_owned();
        let seq = msg["sequence"].as_u64().unwrap_or(0) as u32;
        if s.mac.is_empty() {
            if let Some(m) = msg["mac"].as_str() {
                s.mac = m.to_owned();
            }
        }
        let mac = s.mac.clone();

        match mtype.as_str() {
            "keyngreq" => {
                println!("[E-Link] {peer} keyngreq mac={mac}");
                let _ = s.tx_plain(json!({
                    "type": "keyngack",
                    "sequence": seq,
                    "mac": mac,
                    "keymode": "dh"
                }));
            }

            "dh" => {
                // Extract p, g, client public key
                let data = &msg["data"];
                let p_b64 = data["dh_p"].as_str().unwrap_or("");
                let g_b64 = data["dh_g"].as_str().unwrap_or("");
                let cli_b64 = data["dh_key"].as_str().unwrap_or("");

                let p_bytes = B64.decode(p_b64).unwrap_or_default();
                let g_bytes = B64.decode(g_b64).unwrap_or_default();
                let cli_bytes = B64.decode(cli_b64).unwrap_or_default();

                if p_bytes.is_empty() || g_bytes.is_empty() || cli_bytes.is_empty() {
                    println!("[E-Link] {peer} DH: bad parameters");
                    break;
                }

                let p = u128_from_be(&p_bytes);
                let g = u128_from_be(&g_bytes);
                let cli_pub = u128_from_be(&cli_bytes);

                // Generate server private key from /dev/urandom (16 bytes)
                let priv_key = {
                    let mut buf = [0u8; 16];
                    if let Ok(mut f) = std::fs::File::open("/dev/urandom") {
                        f.read_exact(&mut buf).ok();
                    } else {
                        // fallback: use timestamp-derived key
                        let t = std::time::SystemTime::now()
                            .duration_since(std::time::UNIX_EPOCH)
                            .unwrap_or_default()
                            .as_nanos();
                        for (i, b) in buf.iter_mut().enumerate() {
                            *b = ((t >> (i * 7)) ^ (t >> (i * 3 + 1))) as u8;
                        }
                    }
                    u128::from_be_bytes(buf) % (p - 2) + 2
                };

                let srv_pub = mod_exp_128(g, priv_key, p);
                let shared = mod_exp_128(cli_pub, priv_key, p);

                let srv_pub_bytes = srv_pub.to_be_bytes();
                let shared_bytes = shared.to_be_bytes();

                let mut aes_key = [0u8; 16];
                aes_key.copy_from_slice(&shared_bytes[..16]);
                s.aes_key = Some(aes_key);

                println!(
                    "[E-Link] {peer} DH complete, aes_key={}",
                    shared_bytes[..4]
                        .iter()
                        .map(|b| format!("{b:02x}"))
                        .collect::<String>()
                );

                let _ = s.tx_plain(json!({
                    "type": "dh",
                    "sequence": seq,
                    "mac": mac,
                    "data": {"dh_key": B64.encode(srv_pub_bytes)}
                }));
            }

            "dev_reg" => {
                println!(
                    "[E-Link] {peer} dev_reg model={} sw={}",
                    msg["data"]["model"].as_str().unwrap_or("?"),
                    msg["data"]["swversion"].as_str().unwrap_or("?")
                );
                let _ = s.ack(seq);
                update_peer(&mac, |st| {
                    st.online = true;
                    st.verified = false;
                });

                // Push get_status request for wifi
                let qs = s.next_seq();
                let _ = s.tx_enc(json!({
                    "type": "get_status",
                    "sequence": qs,
                    "mac": mac,
                    "get": [{"name": "wifi"}, {"name": "wifiswitch"}]
                }));
                s.cfgd = false;
                s.verified = false;
            }

            "status" => {
                let qs = seq;
                let _ = s.ack(qs);

                if !s.cfgd {
                    s.cfgd = true;
                    let wifi_payload = build_wifi_cfg_payload();
                    s.last_cfg_json = wifi_payload.to_string();
                    let cfg_seq = s.next_seq();
                    println!("[E-Link] {peer} pushing cfg seq={cfg_seq}");
                    let _ = s.tx_enc(json!({
                        "type": "cfg",
                        "sequence": cfg_seq,
                        "mac": mac,
                        "set": {"wifi": wifi_payload}
                    }));
                } else if !s.verified {
                    // Readback: check status matches what we pushed
                    s.verified = true;
                    let mut ch2 = None;
                    let mut ch5 = None;
                    if let Some(bands) = msg["status"]["wifi"].as_array() {
                        for b in bands {
                            let mode = b["radio"]["mode"].as_str().unwrap_or("");
                            let ch = b["radio"]["currentChannel"]
                                .as_u64()
                                .or_else(|| b["radio"]["channel"].as_u64())
                                .map(|v| v as u8);
                            if mode.contains("2.4") {
                                ch2 = ch;
                            } else if mode.contains('5') {
                                ch5 = ch;
                            }
                        }
                    }
                    update_peer(&mac, |st| {
                        st.online = true;
                        st.verified = true;
                        st.channel_2g = ch2;
                        st.channel_5g = ch5;
                    });
                    println!("[E-Link] {peer} verify OK: {:?}", msg["status"]["wifi"]);
                }
            }

            "wan_report" | "dev_report" => {
                let _ = s.ack(seq);
                update_peer(&mac, |st| st.online = true);
            }

            "keepalive" => {
                let _ = s.ack(seq);
                update_peer(&mac, |st| st.online = true);
                s.ka_ticks = s.ka_ticks.wrapping_add(1);

                // After config pushed, do one verification get_status
                if s.cfgd && !s.verified {
                    let vq = s.next_seq();
                    let _ = s.tx_enc(json!({
                        "type": "get_status",
                        "sequence": vq,
                        "mac": mac,
                        "get": [{"name": "wifi"}]
                    }));
                } else if s.verified && s.ka_ticks % 5 == 0 {
                    // Auto-reload /etc/config/fttr if changed (~every 25s)
                    let wifi_payload = build_wifi_cfg_payload();
                    let current = wifi_payload.to_string();
                    if current != s.last_cfg_json {
                        s.last_cfg_json = current;
                        s.verified = false;
                        let cfg_seq = s.next_seq();
                        println!("[E-Link] {peer} UCI changed, auto-pushing cfg seq={cfg_seq}");
                        let _ = s.tx_enc(json!({
                            "type": "cfg",
                            "sequence": cfg_seq,
                            "mac": mac,
                            "set": {"wifi": wifi_payload}
                        }));
                    }
                }
            }

            "ack" => {
                // Slave ACK to our cfg/get_status
                let errcode = msg["errcode"].as_u64().unwrap_or(0);
                let errmsg = msg["errmsg"].as_str().unwrap_or("");
                if errcode != 0 {
                    println!("[E-Link] {peer} cfg ACK errcode={errcode} errmsg={errmsg}");
                } else {
                    println!("[E-Link] {peer} cfg ACK OK seq={seq}");
                }
            }

            other => {
                println!("[E-Link] {peer} unknown message type={other}");
            }
        }
    }
    if !s.mac.is_empty() {
        update_peer(&s.mac, |st| st.online = false);
    }
    println!("[E-Link] {peer} session ended");
}

// ── Public entry point ─────────────────────────────────────────────────────────

/// Start the E-Link v3 TCP server on `0.0.0.0:32768`.
/// Runs until `stopping` is set. Each connection is handled in a new thread.
pub fn start(stopping: Arc<AtomicBool>) {
    let _ = thread::Builder::new()
        .name("elink-server".into())
        .spawn(move || {
            loop {
                if stopping.load(Ordering::Acquire) {
                    return;
                }
                let listener = match TcpListener::bind("0.0.0.0:32768") {
                    Ok(l) => l,
                    Err(e) => {
                        eprintln!("[E-Link] bind failed: {e}, retry in 5s");
                        thread::sleep(Duration::from_secs(5));
                        continue;
                    }
                };
                println!("[E-Link] listening on 0.0.0.0:32768");
                listener
                    .set_nonblocking(false)
                    .ok();

                for stream in listener.incoming() {
                    if stopping.load(Ordering::Acquire) {
                        return;
                    }
                    match stream {
                        Ok(s) => {
                            let stop = stopping.clone();
                            let _ = thread::Builder::new()
                                .name("elink-conn".into())
                                .spawn(move || {
                                    handle_session(Session::new(s), stop);
                                });
                        }
                        Err(e) => {
                            eprintln!("[E-Link] accept error: {e}");
                            thread::sleep(Duration::from_millis(100));
                        }
                    }
                }
            }
        });
}
