//! Tianyi TYFZA1 implementation of `PlatformBackend` and `PlatformDiagnostics`.
use super::{cane, omci, runtime, Tyfza1, RESOURCES};
use crate::{
    platform::{
        adapter::{PlatformAdapter, PlatformDescriptor},
        backend::{PlatformBackend, PlatformDiagnostics},
        context::{ChannelGuard, ManagementLease, PlatformContext},
        resources::Resources,
        runtime::SelectionError,
    },
    pon_engine::{omci::session::OmciTransport, ploam::PloamFrame},
};
use std::io;

impl PlatformBackend for Tyfza1 {
    fn descriptor(&self) -> PlatformDescriptor {
        Self::DESCRIPTOR
    }

    fn resources(&self) -> &'static Resources {
        &RESOURCES
    }

    fn operations(&self) -> fttr_api::PlatformOperations {
        fttr_api::PlatformOperations {
            optical_control: true,
            transceiver_telemetry: true,
            fpga_diagnostics: true,
            bosa_diagnostics: false,
            calibration_profile: Some(fttr_api::PlatformCalibrationProfile::Ux3326),
            npu_offload: false,
            omci_mib: true,
            downstream_fec: false,
        }
    }

    fn transport(&self, id: u8) -> io::Result<Box<dyn OmciTransport>> {
        Ok(Box::new(omci::CaneOmciTransport::open(id)?))
    }

    fn management_lease(&self, id: u8) -> io::Result<Box<dyn ManagementLease>> {
        Ok(Box::new(omci::CaneManagementLease::open(id)?))
    }

    fn channel(&self, _id: u8, _channel: u16) -> io::Result<Box<dyn ChannelGuard>> {
        Ok(Box::new(omci::CaneChannelGuard))
    }

    fn exchange_channel(&self, id: u8, _channel: u16) -> io::Result<u16> {
        Ok(256 + u16::from(id))
    }

    fn send_ploam(&self, frame: &PloamFrame) -> io::Result<()> {
        cane::send_ploam(&frame.to_bytes())
    }

    fn revoke_business(&self, _id: u8) -> io::Result<()> {
        Ok(())
    }

    fn watch(
        &self,
        platform: PlatformContext,
        id: u8,
        cancellation: std::sync::Arc<std::sync::atomic::AtomicBool>,
        _vendor: [u8; 4],
        requests: &std::sync::mpsc::Receiver<crate::controller::inventory::WorkerRequest>,
        _wake: std::sync::Arc<crate::platform::openwrt::wake::Wake>,
    ) -> io::Result<()> {
        use crate::controller::{attribute_probe, fec, inventory};
        use std::sync::atomic::Ordering;
        use std::time::{Duration, Instant};
        println!("[+] TYFZA1 slot {id}: OMCI verified; entering steady-state monitor");
        while !cancellation.load(Ordering::Acquire) {
            if let Ok(snap) = cane::scan_slot(id) {
                if !snap.o5 {
                    return Err(io::Error::new(
                        io::ErrorKind::NotConnected,
                        "ONU left O5 operation",
                    ));
                }
            }
            match requests.recv_timeout(Duration::from_millis(1000)) {
                Ok(inventory::WorkerRequest::Mib(req)) => {
                    let result = if Instant::now() >= req.deadline {
                        Err(io::Error::new(
                            io::ErrorKind::TimedOut,
                            "MIB request expired before monitor became ready",
                        ))
                    } else {
                        inventory::read_owned(
                            platform,
                            id,
                            req.tables,
                            Some(cancellation.clone()),
                            req.deadline,
                            req.progress,
                            req.registration,
                        )
                    };
                    let _ = req.reply.send(result);
                }
                Ok(inventory::WorkerRequest::Attribute(req)) => {
                    let result = attribute_probe::run(platform, &req, Some(cancellation.clone()));
                    let _ = req.reply.send(result);
                }
                Ok(inventory::WorkerRequest::Fec(req)) => {
                    let result = fec::run(platform, &req, Some(cancellation.clone()));
                    let _ = req.reply.send(result);
                }
                Err(std::sync::mpsc::RecvTimeoutError::Timeout) => {}
                Err(std::sync::mpsc::RecvTimeoutError::Disconnected) => break,
            }
        }
        Ok(())
    }

    fn run(&self, platform: PlatformContext) -> Result<(), SelectionError> {
        runtime::run(platform);
        Ok(())
    }

    fn diagnostics(&self) -> Option<&dyn PlatformDiagnostics> {
        Some(self)
    }
}

impl PlatformDiagnostics for Tyfza1 {
    fn read_fpga_reg(&self, address: u32) -> io::Result<u32> {
        cane::read_reg(address)
    }

    fn write_fpga_reg(&self, address: u32, value: u32) -> io::Result<()> {
        cane::write_reg(address, value)
    }

    fn firmware_status(&self) -> String {
        cane::firmware_version()
    }

    fn set_optical_tx_enable(&self, enabled: bool) -> io::Result<()> {
        cane::set_optical_tx_enable(enabled)
    }

    fn get_optical_tx_enable(&self) -> io::Result<bool> {
        cane::get_optical_tx_enable()
    }
}
