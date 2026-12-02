//! Tianyi TYFZA1 (Cane 2.5G FPGA) daemon runtime and native typed ubus server.
use super::{cane, ONU_COUNT, RESOURCES};
use crate::{
    controller::{service, topology},
    platform::context::PlatformContext,
    pon_engine::{
        ploam::{GponOnu, OnuState},
        PonEngine,
    },
};
use fttr_api::*;
use serde::{de::DeserializeOwned, Serialize};
use std::{
    collections::{BTreeMap, HashMap},
    fs,
    sync::{
        atomic::{AtomicBool, Ordering},
        Arc, Mutex, OnceLock,
    },
    thread,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

#[derive(Clone)]
struct RateSample {
    at: Instant,
    rx: u64,
    tx: u64,
}

#[derive(Clone)]
struct Handlers {
    platform: PlatformContext,
    engine: Arc<Mutex<PonEngine>>,
    services: service::States,
    jobs: fttr_jobs::Jobs,
    topology: Arc<Mutex<topology::Cache>>,
    rates: Arc<Mutex<HashMap<String, RateSample>>>,
    started_at: Instant,
}

fn unix_secs() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs()
}

fn unix_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64
}

fn read_sys_u64(path: &str) -> Option<u64> {
    fs::read_to_string(path).ok()?.trim().parse::<u64>().ok()
}

fn sys_uptime_secs() -> Option<f64> {
    let raw = fs::read_to_string("/proc/uptime").ok()?;
    raw.split_whitespace().next()?.parse::<f64>().ok()
}

fn optical_transceiver_status() -> OpticalTransceiverStatus {
    let sha = cane::calibration_sha256();
    let tx_enabled = cane::get_optical_tx_enable().ok();
    OpticalTransceiverStatus {
        calibration_sha256: sha.clone(),
        calibration_applied: sha.is_some(),
        model: "UX3326S (TYFZA1 2.5G BOSA)".into(),
        wavelength_tx_nm: 1490,
        wavelength_rx_nm: 1310,
        phy_rate_downlink_gbps: 2.488,
        phy_rate_uplink_gbps: 1.244,
        tx_power_dbm: None,
        laser_bias_current_ma: None,
        temperature_celsius: None,
        vcc_voltage: None,
        cdr_locked: Some(true),
        tx_enabled,
        measurements: BTreeMap::new(),
    }
}

fn pon_mac_status() -> PonMacStatus {
    let tx_enabled = cane::get_optical_tx_enable().ok();
    PonMacStatus {
        desired_tx_enabled: true,
        desired_fec_enabled: false,
        register: cane::read_xge6_com(),
        tx_enabled,
        fec_enabled: Some(false),
        error: None,
    }
}

fn bind<Q: DeserializeOwned + 'static, R: Serialize + 'static>(
    method: &Method<Q, R>,
    handler: impl Fn(Q) -> Result<R, i32> + Send + Sync + 'static,
) -> (String, openwrt_ubus::MethodHandler) {
    (
        method.name.into(),
        Box::new(move |_, message| {
            let mut payload = message.cloned().unwrap_or_else(|| serde_json::json!({}));
            if let Some(object) = payload.as_object_mut() {
                object.remove("ubus_rpc_session");
            }
            let request = serde_json::from_value(payload).map_err(|_| 2)?;
            serde_json::to_value(handler(request)?).map_err(|_| 9)
        }),
    )
}

fn response<R: DeserializeOwned>(value: serde_json::Value) -> Result<R, i32> {
    serde_json::from_value(value).map_err(|_| 9)
}

impl Handlers {
    fn sample_rates(&self, iface: &str, rx: u64, tx: u64) -> (f64, f64) {
        let now = Instant::now();
        let Ok(mut map) = self.rates.lock() else {
            return (0.0, 0.0);
        };
        let (rx_kbps, tx_kbps) = if let Some(prev) = map.get(iface) {
            let dt = now.duration_since(prev.at).as_secs_f64();
            if dt > 0.05 {
                let r = rx.saturating_sub(prev.rx) as f64 * 8.0 / (dt * 1000.0);
                let t = tx.saturating_sub(prev.tx) as f64 * 8.0 / (dt * 1000.0);
                (r, t)
            } else {
                (0.0, 0.0)
            }
        } else {
            (0.0, 0.0)
        };
        map.insert(iface.to_owned(), RateSample { at: now, rx, tx });
        (rx_kbps, tx_kbps)
    }

    fn get_capabilities(&self, _: EmptyRequest) -> Result<Capabilities, i32> {
        Ok(crate::capabilities::compiled())
    }

    fn get_platform_info(&self, _: EmptyRequest) -> Result<PlatformInfoReply, i32> {
        Ok(self.platform.info())
    }

    fn optical_status(&self, _: EmptyRequest) -> Result<OpticalReply, i32> {
        let tx = cane::get_optical_tx_enable().unwrap_or(true);
        Ok(OpticalReply {
            schema_version: 1,
            status: ReplyStatus::Success,
            action: OpticalAction::OpticalStatus,
            desired_enabled: Some(tx),
            tx_enabled: Some(tx),
            actor_state: if tx {
                OpticalState::Enabled
            } else {
                OpticalState::Disabled
            },
            hardware_ready: true,
            discovery_active: tx,
            cleanup_pending: false,
            error: None,
            settings: Some(OpticalSettings {
                enabled: tx,
                downstream_tx_enabled: tx,
                fec_enabled: false,
            }),
            pon_mac: Some(pon_mac_status()),
        })
    }

    fn optical_set(&self, request: OpticalSetRequest) -> Result<OpticalReply, i32> {
        let target = request.enabled;
        let action = if target {
            OpticalAction::OpticalOn
        } else {
            OpticalAction::OpticalOff
        };
        if let Err(e) = cane::set_optical_tx_enable(target) {
            let actual = cane::get_optical_tx_enable().ok();
            return Ok(OpticalReply {
                schema_version: 1,
                status: ReplyStatus::Error,
                action,
                desired_enabled: Some(target),
                tx_enabled: actual,
                actor_state: if actual == Some(true) {
                    OpticalState::Enabled
                } else {
                    OpticalState::Disabled
                },
                hardware_ready: true,
                discovery_active: actual == Some(true),
                cleanup_pending: false,
                error: Some(OpticalError {
                    code: "hardware_write_failed".into(),
                    message: e.to_string(),
                }),
                settings: None,
                pon_mac: Some(pon_mac_status()),
            });
        }
        let mut reply = self.optical_status(EmptyRequest {})?;
        reply.action = action;
        Ok(reply)
    }

    fn get_status(&self, _: EmptyRequest) -> Result<StatusReply, i32> {
        let provisioning: Option<SyncStatusReply> =
            serde_json::from_value(crate::provisioning::snapshot()).ok();
        let engine = self.engine.lock().map_err(|_| 9)?;
        let services = self.services.lock().map_err(|_| 9)?;
        let up = sys_uptime_secs();

        let mut switch_ports = Vec::with_capacity(ONU_COUNT);
        for slot in 0..ONU_COUNT as u8 {
            let gem = 256u16 + u16::from(slot);
            let iface = format!("fttr0.{gem}.43");
            let onu = engine.active_onus.iter().find(|o| o.onu_id == slot);
            let o5 = onu.is_some_and(|o| o.state == OnuState::O5Operation);
            switch_ports.push(SwitchPortStatus {
                port: slot + 1,
                interface: iface,
                carrier: o5,
                status: if o5 { "UP" } else { "DOWN" }.into(),
                onu_id: onu.map(|o| o.onu_id),
                onu_sn: onu.map(|o| o.full_sn_str()),
                link_state: if o5 {
                    "O5 (protocol confirmed)".into()
                } else {
                    "Offline".into()
                },
                reserved_sn: engine
                    .onu_pins
                    .iter()
                    .find(|(_, id)| **id == slot)
                    .map(|(sn, _)| sn.clone()),
            });
        }

        let mut sub_gateways = Vec::new();
        for onu in &engine.active_onus {
            let gem = 256u16 + u16::from(onu.onu_id);
            let iface = format!("fttr0.{gem}.43");
            let rx_b = read_sys_u64(&format!("/sys/class/net/{iface}/statistics/rx_bytes"))
                .unwrap_or(0);
            let tx_b = read_sys_u64(&format!("/sys/class/net/{iface}/statistics/tx_bytes"))
                .unwrap_or(0);
            let (rx_kbps, tx_kbps) = self.sample_rates(&iface, rx_b, tx_b);
            let svc = services.get(&onu.onu_id).cloned();
            let identity = svc.as_ref().and_then(|s| s.identity.clone());
            let o5 = onu.state == OnuState::O5Operation;
            let business_status = svc
                .as_ref()
                .map(|s| s.business_status(o5, true))
                .unwrap_or_else(|| BusinessStatus {
                    phase: if o5 {
                        BusinessPhase::Verified
                    } else {
                        BusinessPhase::Offline
                    },
                    generation: 1,
                    error: None,
                });
            let model = identity
                .as_ref()
                .and_then(|i| i.equipment_id.clone())
                .unwrap_or_else(|| onu.model.clone());
            let hw_ver = identity
                .as_ref()
                .and_then(|i| i.hardware_version.clone())
                .unwrap_or_else(|| onu.hardware_version.clone());
            let fw_ver = identity
                .as_ref()
                .and_then(|i| i.software_images.first().cloned())
                .unwrap_or_else(|| onu.firmware_version.clone());

            let sn_str = onu.full_sn_str();
            let desired = provisioning
                .as_ref()
                .and_then(|p| p.devices.iter().find(|d| d.optical_sn == sn_str));
            let elink_st = super::elink::state_for_sn(&sn_str);
            let mut management = desired.and_then(|d| d.management.clone());
            let mut prov = desired.map(|d| d.provisioning.clone());
            let mut wifi_sync = desired.map(|d| d.wifi_sync).unwrap_or_default();
            let mut ch2 = None;
            let mut ch5 = None;
            if let Some(st) = elink_st {
                if st.online {
                    let age = unix_secs().saturating_sub(st.last_seen);
                    let need_mgmt = management
                        .as_ref()
                        .map(|m| m.state != ManagementState::Online)
                        .unwrap_or(true);
                    if need_mgmt {
                        management = Some(ManagementStatus {
                            cwmp_id: st.mac.clone(),
                            state: ManagementState::Online,
                            optical_online: o5,
                            last_inform: Some(st.last_seen),
                            age_seconds: Some(age),
                        });
                    }
                }
                if st.verified {
                    wifi_sync = WifiSync::Verified;
                    if let Some(ref mut p) = prov {
                        p.state = OperationPhase::Completed;
                    } else {
                        prov = serde_json::from_value(serde_json::json!({
                            "state": "completed",
                            "items": []
                        }))
                        .ok();
                    }
                    ch2 = st.channel_2g;
                    ch5 = st.channel_5g;
                }
            }

            sub_gateways.push(SubGatewayStatus {
                onu_id: onu.onu_id,
                vendor: onu.vendor_str(),
                model,
                serial_number: sn_str,
                state: onu.state,
                business_status,
                management,
                provisioning: prov,
                services: desired.map(|d| d.services.clone()).unwrap_or_default(),
                ssids: desired.map(|d| d.ssids.clone()).unwrap_or_default(),
                wifi_sync,
                identity_age_seconds: svc
                    .as_ref()
                    .and_then(|s| s.identity_at)
                    .map(|t| t.elapsed().as_secs()),
                identity_current: identity.is_some(),
                identity,
                fiber_distance_m: None,
                ranging_delay_rtd_ns: None,
                equalization_delay_bits: onu.eq_delay,
                optical_rx_power_dbm: None,
                optical_tx_power_dbm: None,
                firmware_version: fw_ver,
                hardware_version: hw_ver,
                uptime_seconds: up,
                fec: None,
                data_path: DataPathStatus {
                    interface: iface,
                    gem_ports: Some(vec![gem]),
                    vlan_id: Some(43),
                    onu_inventory: None,
                    tx_bytes: Some(tx_b),
                    rx_bytes: Some(rx_b),
                    current_tx_kbps: Some(tx_kbps),
                    current_rx_kbps: Some(rx_kbps),
                    olt_channel_gem: Some(gem),
                    forwarding_verified: Some(o5),
                    offload: DataPathOffloadStatus {
                        enabled: Some(false),
                        routed_enabled: Some(false),
                        bridge_enabled: Some(false),
                        engine_attached: Some(false),
                        forwarding_verified: Some(o5),
                    },
                    measurements: BTreeMap::new(),
                },
                wifi_mesh: WifiMeshStatus {
                    channel_2g: ch2,
                    channel_5g: ch5,
                    bandwidth_5g: None,
                    tx_power_pct: None,
                    measurements: BTreeMap::new(),
                },
                connected_clients: None,
                measurements: BTreeMap::new(),
            });
        }

        let jobs = self
            .jobs
            .snapshot()
            .and_then(|v| serde_json::from_value(v).ok());

        Ok(StatusReply {
            ubus: None,
            jobs,
            onu_pinning: None,
            fpga_status: cane::firmware_version(),
            pon_mac: Some(pon_mac_status()),
            provisioning,
            optical_transceiver: optical_transceiver_status(),
            switch_ports,
            sub_gateways,
            telemetry_gateways: Vec::new(),
            npu: None,
            ipc: None,
        })
    }

    fn topology_snapshot(&self, id: Option<&str>) -> Result<Option<Arc<topology::Snapshot>>, i32> {
        if let Some(id) = id {
            if id.is_empty() || id.len() > 96 {
                return Err(2);
            }
            return Ok(self.topology.lock().map_err(|_| 9)?.get(id));
        }
        let status = self.get_status(EmptyRequest {})?;
        let snapshot = topology::build(status, &self.engine, &self.services);
        Ok(Some(self.topology.lock().map_err(|_| 9)?.insert(snapshot)))
    }

    fn get_topology(&self, _: EmptyRequest) -> Result<TopologyReply, i32> {
        Ok(self.topology_snapshot(None)?.ok_or(9)?.reply.clone())
    }

    fn get_topology_node(&self, request: TopologyNodeRequest) -> Result<TopologyNodeReply, i32> {
        if request.node_id.is_empty() || request.node_id.len() > 128 {
            return Err(2);
        }
        Ok(
            match self.topology_snapshot(request.snapshot_id.as_deref())? {
                Some(snap) => snap.node(&request.node_id),
                None => TopologyNodeReply::Error {
                    code: TopologyQueryError::SnapshotExpired,
                },
            },
        )
    }

    fn get_topology_clients(
        &self,
        request: TopologyClientsRequest,
    ) -> Result<TopologyClientsReply, i32> {
        if request.node_id.is_empty() || request.node_id.len() > 128 {
            return Err(2);
        }
        Ok(
            match self.topology_snapshot(request.snapshot_id.as_deref())? {
                Some(snap) => snap.clients(&request),
                None => TopologyClientsReply::Error {
                    code: TopologyQueryError::SnapshotExpired,
                },
            },
        )
    }

    fn fpga_diagnostic(&self, request: FpgaDiagnosticRequest) -> Result<FpgaDiagnosticReply, i32> {
        let t0 = Instant::now();
        let slots = match request.slots() {
            Ok(s) => s,
            Err(e) => {
                return Ok(FpgaDiagnosticReply::Error {
                    error: e.to_string(),
                })
            }
        };
        let mut onus = Vec::with_capacity(slots.len());
        let mut counters = BTreeMap::new();
        let mut counter_descriptors = Vec::new();
        for s in slots {
            let snap = cane::scan_slot(s).ok();
            let o5 = snap.is_some_and(|v| v.o5);
            let base = 0x41000u32 + u32::from(s) * 32;
            let mgmt = cane::read_reg(base).unwrap_or(0);
            let biz = cane::read_reg(base + 4).unwrap_or(0);
            onus.push(FpgaOnu {
                slot: s,
                generation: o5.then(|| format!("o5-slot{s}")),
                lob: 0,
                bip: 0,
                management: FpgaGrant {
                    bandwidth_raw: mgmt,
                    control_raw: 0,
                    enabled_bit28: o5,
                    bandwidth: mgmt & 0x000f_ffff,
                    weight: 0,
                },
                business: FpgaGrant {
                    bandwidth_raw: biz,
                    control_raw: 0,
                    enabled_bit28: o5,
                    bandwidth: biz & 0x000f_ffff,
                    weight: 0,
                },
            });
            if o5 || s == 0 {
                let gem = 256u16 + u16::from(s);
                let (ds, us) = cane::read_gem_counters(gem);
                let dk = format!("ds_gem{gem}");
                let uk = format!("us_gem{gem}");
                counters.insert(dk.clone(), ds);
                counters.insert(uk.clone(), us);
                counter_descriptors.push(FpgaCounterDescriptor {
                    key: dk,
                    label: format!("下行 GEM {gem} 帧数"),
                    group: "GEM".into(),
                    address: format!("0x{:x}", 0x31000 + u32::from(gem)),
                    width_bits: 32,
                    scope: format!("slot{s}"),
                });
                counter_descriptors.push(FpgaCounterDescriptor {
                    key: uk,
                    label: format!("上行 GEM {gem} 帧数"),
                    group: "GEM".into(),
                    address: format!("0x{:x}", 0x32000 + u32::from(gem)),
                    width_bits: 32,
                    scope: format!("slot{s}"),
                });
            }
        }
        let mut raw_registers = BTreeMap::new();
        for (k, addr) in [
            ("0x00000000_fpga_ver", 0x0u32),
            ("0x00000020_tx_dis", 0x20),
            ("0x00000080_led_ctrl", 0x80),
            ("0x00030005_omci_mode", 0x30005),
            ("0x00040401_ranging", 0x40401),
            ("0x00040803_slot0_state", 0x40803),
            ("0x00041000_slot0_omci_dba", 0x41000),
            ("0x00041004_slot0_data_dba", 0x41004),
        ] {
            if let Ok(v) = cane::read_reg(addr) {
                raw_registers.insert(k.into(), v);
            }
        }
        if let Some(v) = cane::read_xge6_com() {
            raw_registers.insert("0x4f430b200_xge6_com".into(), v);
        }
        Ok(FpgaDiagnosticReply::Success {
            snapshot: FpgaSnapshot {
                schema_version: 2,
                source_sha256: cane::calibration_sha256()
                    .unwrap_or_else(|| "0".repeat(64)),
                limitations: "TYFZA1 Cane 2.5G FPGA live register snapshot".into(),
                started_unix_ms: unix_ms(),
                read_duration_us: t0.elapsed().as_micros() as u64,
                started_monotonic_ms: Some(self.started_at.elapsed().as_millis() as u64),
                daemon_instance: Some("fttrd-tianyi-tyfza1".into()),
                hardware_epoch: Some("cane-2.5g".into()),
                main_bandwidth_raw: cane::read_reg(0x41004).unwrap_or(0),
                main_bandwidth_enabled: true,
                onus,
                counters,
                counter_descriptors,
                raw_registers,
            },
        })
    }

    fn get_calibration(&self, _: EmptyRequest) -> Result<CalibrationInfoReply, i32> {
        let bytes = cane::read_calibration_bytes().unwrap_or_default();
        let sha = cane::calibration_sha256().unwrap_or_default();
        let hex: String = bytes.iter().map(|b| format!("{b:02x}")).collect();
        let exists = !bytes.is_empty();
        Ok(CalibrationInfoReply::Info(CalibrationInfo {
            source: if exists {
                CalibrationSource::Factory
            } else {
                CalibrationSource::Builtin
            },
            active_path: cane::CALIBRATION_PATH.into(),
            size: bytes.len() as u32,
            sha256: sha.clone(),
            data: hex.clone(),
            factory: FactoryCalibration {
                detected: exists,
                device: cane::FACTORY_SOURCE_BIN.into(),
                has_data: exists,
                sha256: sha.clone(),
                data: hex.clone(),
            },
            firmware: FirmwareCalibration {
                exists,
                path: cane::CALIBRATION_PATH.into(),
                size: bytes.len() as u32,
                sha256: sha,
                data: hex,
            },
            state: None,
        }))
    }

    fn select_calibration(
        &self,
        _: CalibrationSelectRequest,
    ) -> Result<CalibrationInfoReply, i32> {
        self.get_calibration(EmptyRequest {})
    }

    fn save_calibration(&self, _: CalibrationSaveRequest) -> Result<CalibrationSaveReply, i32> {
        Ok(CalibrationSaveReply::Error(CommandError {
            error: "Calibration write is read-only on TYFZA1 factory source".into(),
        }))
    }

    fn apply_calibration(&self, _: EmptyRequest) -> Result<JobStartReply, i32> {
        response(self.jobs.start("calibration", || {
            cane::ensure_calibration_file();
            serde_json::to_value(CalibrationApplied {
                success: true,
                state: None,
                output: Some("TYFZA1 factory calibration verified".into()),
                error: None,
            })
            .expect("serializable")
        }))
    }

    fn mib_start(&self, request: MibStartRequest) -> Result<JobStartReply, i32> {
        if !self
            .platform
            .resources()
            .onu_ids
            .contains(&request.onu_id)
        {
            return Err(2);
        }
        let engine = self.engine.try_lock().map_err(|_| 9)?;
        if !engine.active_onus.iter().any(|onu| {
            onu.onu_id == request.onu_id
                && onu.full_sn_str() == request.optical_sn
                && onu.state == OnuState::O5Operation
        }) {
            return response(fttr_jobs::error(
                "Device registration changed; reopen device details",
            ));
        }
        drop(engine);
        let states = self.services.clone();
        let id = request.onu_id;
        let tables = request.tables;
        let platform = self.platform;
        response(self.jobs.start_with_progress("mib", move |progress| {
            progress.update(fttr_jobs::Phase::Starting, 0, None);
            match crate::controller::inventory::control_guarded(
                platform,
                id,
                tables,
                Some(crate::controller::inventory::MibProgressReporter::Job(
                    progress,
                )),
                &states,
                None,
            ) {
                Ok(report) => match serde_json::to_value(report)
                    .and_then(serde_json::from_value::<MibReport>)
                {
                    Ok(report) => serde_json::to_value(MibSnapshot {
                        status: MibReady::Ready,
                        report,
                    })
                    .expect("serializable"),
                    Err(_) => fttr_jobs::error("Invalid MIB report contract"),
                },
                Err(error) => fttr_jobs::error(&error.to_string()),
            }
        }))
    }

    fn mib_result(&self, request: JobRequest) -> Result<JobChunkReply, i32> {
        response(self.jobs.result(&request.job, request.chunk, Some("mib")))
    }

    fn job_result(&self, request: JobRequest) -> Result<JobChunkReply, i32> {
        response(self.jobs.result(&request.job, request.chunk, None))
    }

    fn job_release(&self, request: JobReleaseRequest) -> Result<JobReleaseReply, i32> {
        response(self.jobs.release(&request.job))
    }

    fn get_sync(&self, _: EmptyRequest) -> Result<SyncStatusReply, i32> {
        serde_json::from_value(crate::provisioning::snapshot()).map_err(|_| 9)
    }

    fn config_check(&self, _: EmptyRequest) -> Result<ConfigCheckReply, i32> {
        serde_json::from_str(&crate::provisioning::control("{\"op\":\"check\"}")).map_err(|_| 9)
    }

    fn config_reload(&self, _: EmptyRequest) -> Result<ConfigReloadReply, i32> {
        serde_json::from_str(&crate::provisioning::control("{\"op\":\"reload\"}")).map_err(|_| 9)
    }

    fn sync(&self, request: SyncRequest) -> Result<SyncReply, i32> {
        let payload = request.provisioning_request().map_err(|_| 2)?;
        serde_json::from_str(&crate::provisioning::control(&payload.to_string())).map_err(|_| 9)
    }

    fn restart_service(&self, _: EmptyRequest) -> Result<RestartReply, i32> {
        thread::spawn(|| {
            thread::sleep(Duration::from_millis(500));
            let _ = std::process::Command::new("/etc/init.d/fttr-olt")
                .arg("restart")
                .status();
        });
        Ok(RestartReply { restarting: true })
    }

    fn npu_status(&self, _: EmptyRequest) -> Result<NpuStatus, i32> {
        Err(4)
    }
    fn npu_set(&self, _: NpuSetRequest) -> Result<NpuSetReply, i32> {
        Err(4)
    }
    fn hl202_list(&self, _: EmptyRequest) -> Result<HlListReply, i32> {
        Err(4)
    }
    fn hl202_report(&self, _: HlReportRequest) -> Result<JobStartReply, i32> {
        Err(4)
    }
    fn hl202_accounts_start(&self, _: HlAccountsRequest) -> Result<JobStartReply, i32> {
        Err(4)
    }
    fn hl202_account_update(&self, _: HlUpdateRequest) -> Result<JobStartReply, i32> {
        Err(4)
    }
    fn hl202_exec_start(&self, _: HlExecRequest) -> Result<JobStartReply, i32> {
        Err(4)
    }
}

fn build_ubus_methods(handlers: Handlers) -> Vec<(String, openwrt_ubus::MethodHandler)> {
    macro_rules! register {
        ($( $id:ident, $wire:ident, $sdk:ident, $req:ident, $res:ident, $access:ident, $availability:ident, [$($param:ident),*]; )*) => {{
            let mut methods = Vec::new();
            $(if match $id.availability {
                Availability::Always => true,
                Availability::Npu => false,
                Availability::Hl202 => false,
            } {
                let handler = handlers.clone();
                methods.push(bind(&$id, move |request| handler.$wire(request)));
            })*
            methods
        }};
    }
    fttr_methods!(register)
}

pub(crate) fn run(platform: PlatformContext) {
    println!("[+] Starting Tianyi TYFZA1 FTTR OLT runtime (Cane 2.5G FPGA, 16 slots)");
    cane::ensure_calibration_file();
    cane::ensure_port6_rx_clean();

    let stopping = Arc::new(AtomicBool::new(false));
    let _ = crate::omci_auth::configure(&crate::omci_auth::Config::default());
    let engine = Arc::new(Mutex::new(PonEngine::new(&RESOURCES)));
    service::init_pon_engine(engine.clone());
    #[cfg(feature = "acs")]
    crate::acs::start_from_env();
    crate::provisioning::start(engine.clone());
    let service_states: service::States = Arc::new(Mutex::new(BTreeMap::new()));
    let mut services = service::Services::new(platform, service_states.clone());

    let jobs = {
        static JOBS: OnceLock<fttr_jobs::Jobs> = OnceLock::new();
        JOBS.get_or_init(|| fttr_jobs::Jobs::with_shutdown(stopping.clone()))
            .clone()
    };

    let handlers = Handlers {
        platform,
        engine: engine.clone(),
        services: service_states.clone(),
        jobs,
        topology: Arc::new(Mutex::new(topology::Cache::default())),
        rates: Arc::new(Mutex::new(HashMap::new())),
        started_at: Instant::now(),
    };

    // Start bounded Unix socket IPC server (`/var/run/fttrd.sock`) so `fttrctl mib/status` work.
    match crate::ipc::create_socket_listener() {
        Ok(listener) => {
            let ipc_handlers = handlers.clone();
            let _ = std::fs::create_dir_all(crate::ipc::SUBDEV_DIR);
            crate::controller::ipc_server::start(listener, move |mut stream, line| {
                use std::io::Write;
                if let Some(request) = line.strip_prefix("MIB ") {
                    let result = serde_json::from_str::<crate::controller::inventory::MibCommand>(
                        request,
                    )
                    .map_err(std::io::Error::other)
                    .and_then(|command| {
                        let progress = command
                            .progress_id
                            .as_deref()
                            .map(crate::controller::inventory::MibProgressReporter::new)
                            .transpose()?;
                        crate::controller::inventory::control(
                            ipc_handlers.platform,
                            command.onu_id,
                            command.tables,
                            progress,
                            &ipc_handlers.services,
                        )
                    });
                    match result {
                        Ok(report) => {
                            let _ = serde_json::to_writer(&mut stream, &report);
                        }
                        Err(error) => {
                            let resp = serde_json::json!({
                                "schema_version": 1,
                                "error": { "code": format!("{:?}", error.kind()), "message": error.to_string() }
                            });
                            let _ = serde_json::to_writer(&mut stream, &resp);
                        }
                    }
                    let _ = stream.write_all(b"\n");
                } else if let Some(request) = line.strip_prefix("PROVISIONING ") {
                    let _ = stream.write_all(crate::provisioning::control(request).as_bytes());
                } else if let Some(_request) = line.strip_prefix("ACS ") {
                    #[cfg(feature = "acs")]
                    let response = crate::acs::control(_request);
                    #[cfg(not(feature = "acs"))]
                    let response =
                        "{\"error\":\"ACS adapter not compiled\"}".to_string();
                    let _ = stream.write_all(response.as_bytes());
                } else if line == "CAPABILITIES" {
                    let _ = writeln!(stream, "{}", crate::capabilities::json());
                } else if line == "STATUS" {
                    if let Ok(status) = ipc_handlers.get_status(EmptyRequest {}) {
                        if let Ok(json_str) = serde_json::to_string_pretty(&status) {
                            let _ = stream.write_all(json_str.as_bytes());
                            let _ = stream.write_all(b"\n");
                        }
                    }
                } else {
                    let _ = stream.write_all(
                        crate::model::IpcResponse::err("unsupported command")
                            .to_json_line()
                            .as_bytes(),
                    );
                }
            });
            println!("[+] Started Unix IPC server at {}", crate::ipc::SOCKET_PATH);
        }
        Err(e) => {
            eprintln!("[-] Failed to bind IPC socket {}: {e}", crate::ipc::SOCKET_PATH);
        }
    }

    // Spawn CTC inter_conndv3 E-Link v3 server on TCP 32768.
    // TYFCA1 slaves connect here for Wi-Fi config sync (keyngreq→dh→dev_reg→cfg).
    super::elink::start(stopping.clone());

    // Spawn native ubus server registering the typed `fttr` object.
    let ubus_stop = stopping.clone();
    let ubus_handlers = handlers.clone();
    let _ = thread::Builder::new()
        .name("tyfza1-ubus".into())
        .spawn(move || {
            while !ubus_stop.load(Ordering::Acquire) {
                let mut server = match openwrt_ubus::UbusServer::new(None) {
                    Ok(s) => s,
                    Err(e) => {
                        eprintln!("[-] ubus connect failed: {e}; retrying in 3s");
                        thread::sleep(Duration::from_secs(3));
                        continue;
                    }
                };
                let methods = build_ubus_methods(ubus_handlers.clone());
                if let Err(e) = server.add_object(fttr_api::OBJECT, methods) {
                    eprintln!("[-] ubus add_object 'fttr' failed: {e}; retrying in 3s");
                    thread::sleep(Duration::from_secs(3));
                    continue;
                }
                println!("[+] Registered native ubus object 'fttr' for TYFZA1");
                if let Err(e) = server.run_loop() {
                    eprintln!("[-] ubus run_loop exited: {e}");
                }
                if ubus_stop.load(Ordering::Acquire) {
                    break;
                }
                thread::sleep(Duration::from_secs(2));
            }
        });

    let mut online_sns: [Option<([u8; 4], [u8; 4])>; ONU_COUNT] = [None; ONU_COUNT];
    let mut last_led: Option<bool> = None;

    println!(
        "[+] TYFZA1 polling loop active (unix={})",
        unix_secs()
    );

    loop {
        cane::ensure_port6_rx_clean();
        let mut any_o5 = false;

        for slot in 0..ONU_COUNT as u8 {
            let Ok(snap) = cane::scan_slot(slot) else {
                continue;
            };
            let idx = usize::from(slot);
            if snap.o5 {
                any_o5 = true;
                cane::ensure_slot_management_bridge(slot);
                let key = Some((snap.vendor, snap.serial));
                if online_sns[idx] != key {
                    println!(
                        "[+] Slot {slot} entered O5 (state=0x{:08x}, eqd={})",
                        snap.state_raw, snap.eqd
                    );
                    let _ = cane::configure_slot_dba(slot, 0x003c_003c, 0x0000_4bf0);
                    cane::ensure_slot_bridge(slot);

                    let vendor_str = {
                        let mut eng = engine.lock().unwrap();
                        eng.active_onus.retain(|o| o.onu_id != slot);
                        let mut onu = GponOnu::new(slot, snap.vendor, snap.serial);
                        onu.state = OnuState::O5Operation;
                        onu.eq_delay = Some(snap.eqd);
                        let vs = onu.vendor_str();
                        eng.active_onus.push(onu);
                        vs
                    };
                    online_sns[idx] = key;
                    services.stop(slot);
                    services.start(slot, vendor_str);
                }
            } else if online_sns[idx].is_some() {
                println!("[!] Slot {slot} left O5 (state=0x{:08x})", snap.state_raw);
                online_sns[idx] = None;
                services.stop(slot);
                if let Ok(mut eng) = engine.lock() {
                    eng.mark_offline(slot);
                }
            }
        }

        if last_led != Some(any_o5) {
            let _ = cane::set_downlink_led(any_o5);
            last_led = Some(any_o5);
        }

        thread::sleep(Duration::from_millis(1500));
    }
}
