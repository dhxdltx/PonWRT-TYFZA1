// Copyright 2026 Lazuli Kao / openwrt-fttr contributors
// SPDX-License-Identifier: Apache-2.0

//! Tianyi TYFZA1 (RTL9617C + Cane 2.5G GPON FPGA) OLT platform backend.

use super::adapter::{
    IdentificationStatus, PlatformAdapter, PlatformDescriptor, PlatformId, PlatformImplementation,
};

#[derive(Debug)]
pub struct Tyfza1;

#[cfg(feature = "platform-tianyi-tyfza1")]
mod backend;
#[cfg(feature = "platform-tianyi-tyfza1")]
pub mod cane;
#[cfg(feature = "platform-tianyi-tyfza1")]
pub(crate) mod elink;
#[cfg(feature = "platform-tianyi-tyfza1")]
pub(crate) mod omci;
#[cfg(feature = "platform-tianyi-tyfza1")]
pub(crate) mod runtime;

#[cfg(feature = "platform-tianyi-tyfza1")]
pub const ONU_COUNT: usize = 16;

#[cfg(feature = "platform-tianyi-tyfza1")]
const ONU_IDS: [u8; ONU_COUNT] = {
    let mut ids = [0; ONU_COUNT];
    let mut index = 0;
    while index < ONU_COUNT {
        ids[index] = index as u8;
        index += 1;
    }
    ids
};

#[cfg(feature = "platform-tianyi-tyfza1")]
const DOWNSTREAM_INTERFACES: [&str; ONU_COUNT] = [
    "fttr0.256.43",
    "fttr0.257.43",
    "fttr0.258.43",
    "fttr0.259.43",
    "fttr0.260.43",
    "fttr0.261.43",
    "fttr0.262.43",
    "fttr0.263.43",
    "fttr0.264.43",
    "fttr0.265.43",
    "fttr0.266.43",
    "fttr0.267.43",
    "fttr0.268.43",
    "fttr0.269.43",
    "fttr0.270.43",
    "fttr0.271.43",
];

#[cfg(feature = "platform-tianyi-tyfza1")]
pub const RESOURCES: super::resources::Resources = super::resources::Resources {
    onu_ids: &ONU_IDS,
    management_interfaces: &["molt_omci", "fttr0"],
    capture_interface: Some("fttr0"),
    downstream_interfaces: &DOWNSTREAM_INTERFACES,
    allocations: &allocations(),
};

#[cfg(feature = "platform-tianyi-tyfza1")]
const fn allocations() -> [super::resources::OnuResources; ONU_COUNT] {
    let mut entries = [super::resources::OnuResources {
        onu_id: 0,
        alloc_id: 0,
        gem_id: 0,
        interface: None,
    }; ONU_COUNT];
    let mut index = 0;
    while index < entries.len() {
        // Cane 2.5G FPGA: GEM = 256 + slot, business Alloc-ID = ((slot + 32) << 3) + 1 = 257 + slot*8
        entries[index] = super::resources::OnuResources {
            onu_id: index as u8,
            alloc_id: 257 + (index as u16) * 8,
            gem_id: 256 + index as u16,
            interface: Some(DOWNSTREAM_INTERFACES[index]),
        };
        index += 1;
    }
    entries
}

impl PlatformAdapter for Tyfza1 {
    const DESCRIPTOR: PlatformDescriptor = PlatformDescriptor {
        id: PlatformId::TianyiTyfza1,
        vendor: "Tianyi",
        model: "TYFZA1",
        device_tree_compatibles: &["tianyi,tyfza1"],
        board_names: &["tianyi,tyfza1"],
        identification: IdentificationStatus::Verified,
        implementation: if cfg!(feature = "platform-tianyi-tyfza1") {
            PlatformImplementation::Runtime
        } else {
            PlatformImplementation::CompileableStub
        },
    };
}
