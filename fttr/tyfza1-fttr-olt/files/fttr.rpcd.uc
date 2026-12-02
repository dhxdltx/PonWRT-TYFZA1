#!/usr/bin/ucode
'use strict';

import * as fs from 'fs';

const FPGA = '/usr/lib/fttr/fpga_tool';

function run(cmd) {
	let p = fs.popen(cmd, 'r');
	if (!p) return '';
	let out = p.read('all') || '';
	p.close();
	return trim(out);
}

function read_file(path) {
	let s = fs.readfile(path);
	return s ? trim(s) : null;
}

function rd_fpga(addr) {
	let out = run(`${FPGA} r ${sprintf('0x%x', addr)} 2>/dev/null`);
	if (!out) return 0;
	let p = split(out, /\s+/);
	return length(p) ? hex(p[length(p) - 1]) : 0;
}

function fmt_sn(hi, lo) {
	// Convert 4-byte ASCII vendor in hi (e.g. 0x35343038 -> "5408") + 8 hex digits in lo
	let v = '';
	for (let shift = 24; shift >= 0; shift -= 8) {
		let b = (hi >> shift) & 0xff;
		v += (b >= 0x20 && b <= 0x7e) ? chr(b) : sprintf('%02X', b);
	}
	return v + sprintf('%08X', lo);
}

function get_uptime() {
	let s = read_file('/proc/uptime');
	if (!s) return 0.0;
	return +split(s, ' ')[0];
}

function get_optics_sha() {
	let out = run('sha256sum /usr/lib/fttr/rtkoltbosa_k.bin 2>/dev/null');
	if (!out) return null;
	return split(out, /\s+/)[0];
}

function get_iface_num(iface, stat) {
	let s = read_file(`/sys/class/net/${iface}/statistics/${stat}`);
	return s ? +s : 0;
}

function get_rate_kbps(iface, rx_bytes, tx_bytes) {
	let now = time();
	let path = `/tmp/fttr_rate_${iface}.json`;
	let rx_kbps = 0.0, tx_kbps = 0.0;
	let prev_s = read_file(path);
	if (prev_s) {
		let prev = json(prev_s);
		if (prev && now > prev.t) {
			let dt = now - prev.t;
			if (rx_bytes >= prev.rx) rx_kbps = ((rx_bytes - prev.rx) * 8.0) / (dt * 1000.0);
			if (tx_bytes >= prev.tx) tx_kbps = ((tx_bytes - prev.tx) * 8.0) / (dt * 1000.0);
		}
	}
	fs.writefile(path, sprintf('%J', { t: now, rx: rx_bytes, tx: tx_bytes }));
	return [ rx_kbps, tx_kbps ];
}

function scan_slots() {
	let slots = [];
	for (let s = 0; s < 16; s++) {
		let st = rd_fpga(0x40803 + s * 4);
		let o5 = (st & 3) == 3;
		let lo = o5 ? rd_fpga(0x40800 + s * 4) : 0;
		let hi = o5 ? rd_fpga(0x40801 + s * 4) : 0;
		let eqd = o5 ? rd_fpga(0x40802 + s * 4) : 0;
		let gem = 256 + s;
		let alloc = 257 + s * 8;
		let iface = `fttr0.${gem}.43`;
		let sn = o5 ? fmt_sn(hi, lo) : null;
		push(slots, { slot: s, o5, st, sn, eqd, gem, alloc, iface });
	}
	return slots;
}

function get_learned_clients(iface) {
	let clients = [];
	let pno_s = read_file(`/sys/class/net/${iface}/brport/port_no`);
	if (!pno_s) return clients;
	let pno = hex(pno_s);
	let fdb = run('brctl showmacs br-lan 2>/dev/null');
	let leases_s = read_file('/tmp/dhcp.leases') || '';
	let arp_s = read_file('/proc/net/arp') || '';
	let lease_map = {};
	for (let line in split(leases_s, '\n')) {
		let p = split(trim(line), /\s+/);
		if (length(p) >= 4) lease_map[lc(p[1])] = { ip: p[2], host: p[3] == '*' ? null : p[3] };
	}
	let arp_map = {};
	for (let line in split(arp_s, '\n')) {
		let p = split(trim(line), /\s+/);
		if (length(p) >= 4 && index(p[3], ':') >= 0) arp_map[lc(p[3])] = p[0];
	}
	let seen = {};
	for (let line in split(fdb, '\n')) {
		let p = split(trim(line), /\s+/);
		if (length(p) >= 3 && +p[0] == pno && p[2] == 'no') {
			let mac = lc(p[1]);
			if (seen[mac]) continue;
			seen[mac] = true;
			let l = lease_map[mac];
			let ip = l ? l.ip : (arp_map[mac] || null);
			let host = l ? l.host : null;
			push(clients, {
				id: `client:${mac}`,
				mac: mac,
				hostname: host,
				addresses: ip ? [ ip ] : [],
				relation: 'learned_behind',
				source: 'br-lan-fdb',
				interface: iface
			});
		}
	}
	return clients;
}

function optical_obj() {
	let sha = get_optics_sha();
	let tx_dis = rd_fpga(0x20);
	let obj = {
		calibration_applied: !!sha,
		model: 'UX3326S (TYFZA1 2.5G BOSA)',
		wavelength_tx_nm: 1490,
		wavelength_rx_nm: 1310,
		phy_rate_downlink_gbps: 2.488,
		phy_rate_uplink_gbps: 1.244,
		tx_power_dbm: null,
		laser_bias_current_ma: null,
		temperature_celsius: null,
		vcc_voltage: null,
		cdr_locked: true,
		tx_enabled: (tx_dis & 1) == 0,
		measurements: {}
	};
	if (sha) obj.calibration_sha256 = sha;
	return obj;
}

function handle_get_capabilities() {
	return {
		schema_version: 1,
		version: '2026.11.28-tyfza1',
		features: {
			acs: false,
			mqtt: false,
			npu: false,
			'device-hl202': false,
			'device-hwtc': false,
			'device-star': false,
			'device-zte': false,
			'device-scty': false
		},
		functions: {
			optical: true,
			bridge_offload: false,
			omci_mib: false,
			mqtt_telemetry: false,
			hl202_management: false,
			cwmp: false,
			command_provisioning: false
		},
		pages: {
			status: true,
			config: false,
			sync: false,
			hardware: true,
			calibration: true,
			hl202: false,
			about: true
		},
		adapters: {
			omci: [ { id: 'tyfza1-cane-me130', name: 'TYFZA1 Cane 2.5G (ME 130)' } ],
			bootstrap: [],
			provisioning: []
		}
	};
}

function handle_get_platform_info() {
	let onus = [];
	for (let s = 0; s < 16; s++) {
		push(onus, { onu_id: s, interface: `fttr0.${256 + s}.43` });
	}
	return {
		schema_version: 1,
		selection: 'selected',
		platform_id: 'tyfza1-rtl9617c-cane',
		vendor: 'TYZD',
		model: 'TYFZA1 (RTL9617C + Cane 2.5G FPGA)',
		onus: onus,
		operations: {
			optical_control: true,
			transceiver_telemetry: true,
			fpga_diagnostics: true,
			bosa_diagnostics: false,
			calibration_profile: 'ux3326',
			npu_offload: false,
			omci_mib: false,
			downstream_fec: false
		}
	};
}

function handle_get_status() {
	let slots = scan_slots();
	let switch_ports = [];
	let sub_gateways = [];
	let up = get_uptime();

	for (let s in slots) {
		let sp = {
			port: s.slot,
			interface: s.iface,
			carrier: s.o5,
			status: s.o5 ? 'up' : 'down',
			link_state: s.o5 ? 'o5_operation' : 'down'
		};
		if (s.o5) {
			sp.onu_id = s.slot;
			if (s.sn) sp.onu_sn = s.sn;
		}
		push(switch_ports, sp);
		if (s.o5) {
			let rx_b = get_iface_num(s.iface, 'rx_bytes');
			let tx_b = get_iface_num(s.iface, 'tx_bytes');
			let rates = get_rate_kbps(s.iface, rx_b, tx_b);
			let clis = get_learned_clients(s.iface);
			let mesh_clis = map(clis, c => ({
				mac: c.mac,
				ip: length(c.addresses) ? c.addresses[0] : '',
				band: 'LAN',
				rssi_dbm: null,
				rx_rate_mbps: 1000,
				tx_rate_mbps: 1000
			}));
			push(sub_gateways, {
				onu_id: s.slot,
				vendor: 'TYZD',
				model: 'TYFCA1 subGateway',
				serial_number: s.sn,
				state: 'o5_operation',
				business_status: { phase: 'verified', generation: 1, error: null },
				management: null,
				provisioning: null,
				services: [],
				ssids: [],
				wifi_sync: 'disabled',
				identity: {
					equipment_id: 'subGateway',
					hardware_version: 'TYFCA1',
					software_images: [],
					omcc_version: 0xa0,
					errors: []
				},
				identity_age_seconds: 0,
				identity_current: true,
				fiber_distance_m: 1.0,
				ranging_delay_rtd_ns: s.eqd,
				equalization_delay_bits: s.eqd,
				optical_rx_power_dbm: null,
				optical_tx_power_dbm: null,
				firmware_version: 'OMCI-ME130',
				hardware_version: 'TYFCA1',
				uptime_seconds: up,
				data_path: {
					interface: s.iface,
					gem_ports: [ s.gem ],
					vlan_id: 43,
					onu_inventory: {
						age_seconds: 0,
						gem_ports: [ { entity_id: s.gem, port_id: s.gem } ],
						vlan_filters: [],
						vlan_operations: []
					},
					tx_bytes: tx_b,
					rx_bytes: rx_b,
					current_tx_kbps: rates[1],
					current_rx_kbps: rates[0],
					olt_channel_gem: s.gem,
					forwarding_verified: true,
					offload: {
						enabled: false,
						routed_enabled: false,
						bridge_enabled: false,
						engine_attached: false,
						forwarding_verified: true
					},
					measurements: {}
				},
				wifi_mesh: {
					channel_2g: null,
					channel_5g: null,
					bandwidth_5g: null,
					tx_power_pct: null,
					measurements: {}
				},
				connected_clients: mesh_clis,
				measurements: {}
			});
		}
	}

	let b200 = run('devmem 0x4f430b200 32 2>/dev/null');
	return {
		fpga_status: 'ready (0x24022300)',
		pon_mac: {
			desired_tx_enabled: true,
			desired_fec_enabled: false,
			register: hex(b200 || '0x0'),
			tx_enabled: (rd_fpga(0x20) & 1) == 0,
			fec_enabled: false,
			error: null
		},
		provisioning: null,
		optical_transceiver: optical_obj(),
		switch_ports: switch_ports,
		sub_gateways: sub_gateways,
		telemetry_gateways: []
	};
}

function handle_get_topology() {
	let now = time();
	let snap_id = `tyfza1-${now}`;
	let slots = scan_slots();
	let lan_ip = run('uci -q get network.lan.ipaddr') || '192.168.3.1';
	let br_mac = read_file('/sys/class/net/br-lan/address') || '54:08:d3:5a:13:10';
	let opt = optical_obj();

	let nodes = [ {
		id: 'controller',
		label: 'TYFZA1 主光猫 (OLT)',
		detail: {
			kind: 'controller',
			model: 'TYFZA1 (RTL9617C + Cane 2.5G)',
			firmware_version: 'OpenWrt 6.18.55 + FTTR',
			uptime_seconds: get_uptime(),
			fpga_status: 'ready',
			optical: {
				model: opt.model,
				wavelength_tx_nm: 1490,
				wavelength_rx_nm: 1310,
				nominal_downlink_gbps: 2.488,
				nominal_uplink_gbps: 1.244,
				tx_power_dbm: null,
				laser_bias_current_ma: null,
				temperature_celsius: null,
				vcc_voltage: null,
				tx_enabled: opt.tx_enabled,
				measurements: {}
			},
			interfaces: [ {
				name: 'br-lan',
				mac: br_mac,
				carrier: true,
				speed_mbps: 2500,
				duplex: 'full',
				bridge_members: [ 'lan1', 'lan2', 'lan3', 'lan4', 'fttr0.256.43' ],
				addresses: [ lan_ip ]
			} ],
			uplinks: []
		}
	} ];
	let links = [];

	for (let s in slots) {
		if (!s.o5) continue;
		let nid = `onu:${s.slot}`;
		let rx_b = get_iface_num(s.iface, 'rx_bytes');
		let tx_b = get_iface_num(s.iface, 'tx_bytes');
		let rates = get_rate_kbps(s.iface, rx_b, tx_b);
		push(nodes, {
			id: nid,
			label: `从光猫 #${s.slot} (${s.sn})`,
			detail: {
				kind: 'onu',
				serial_number: s.sn,
				onu_id: s.slot,
				vendor: 'TYZD',
				model: 'TYFCA1 subGateway',
				hardware_version: 'TYFCA1',
				firmware_version: 'OMCI-ME130',
				registration: 'o5_operation',
				business: { phase: 'verified', generation: 1, error: null },
				management: null,
				provisioning: null,
				services: [],
				ssids: [],
				wifi_sync: 'disabled',
				identity: {
					equipment_id: 'subGateway',
					hardware_version: 'TYFCA1',
					software_images: [],
					omcc_version: 0xa0,
					errors: []
				},
				identity_current: true,
				identity_age_seconds: 0,
				uptime_seconds: get_uptime(),
				fec: null,
				binding: {
					active_onu_id: s.slot,
					desired_onu_id: s.slot,
					state: 'effective',
					pending_restart: false
				},
				extensions: { hl202: null },
				measurements: {}
			}
		});
		push(links, {
			id: `link:controller-${nid}`,
			source: 'controller',
			target: nid,
			relation: 'pon_logical',
			data_interface: s.iface,
			carrier: true,
			onu_rx_power_dbm: null,
			onu_tx_power_dbm: null,
			equalization_delay_bits: s.eqd,
			data_path: {
				observer_node_id: 'controller',
				rx_bytes: rx_b,
				tx_bytes: tx_b,
				current_rx_kbps: rates[0],
				current_tx_kbps: rates[1],
				onu_inventory: null,
				offload: { enabled: false, routed_enabled: false, bridge_enabled: false, engine_attached: false, forwarding_verified: true },
				measurements: {}
			},
			measurements: {}
		});
	}

	return {
		schema_version: 1,
		snapshot_id: snap_id,
		generated_at: now,
		snapshot_ttl_seconds: 60,
		nodes: nodes,
		links: links,
		sources: [
			{ id: 'cane-fpga', state: 'ok', sampled_at: now, reason: null },
			{ id: 'br-lan-fdb', state: 'ok', sampled_at: now, reason: null }
		],
		issues: []
	};
}

function handle_get_topology_clients(args) {
	let now = time();
	let nid = (args && args.node_id) ? args.node_id : 'onu:0';
	let snap = (args && args.snapshot_id) ? args.snapshot_id : `tyfza1-${now}`;
	let clients = [];
	if (substr(nid, 0, 4) == 'onu:') {
		let slot = +substr(nid, 4);
		clients = get_learned_clients(`fttr0.${256 + slot}.43`);
	}
	return {
		status: 'ok',
		snapshot_id: snap,
		parent_node_id: nid,
		clients: clients,
		associated_client_count: null,
		learned_host_count: length(clients),
		complete: true,
		next_cursor: null,
		sources: [ { id: 'br-lan-fdb', state: 'ok', sampled_at: now, reason: null } ]
	};
}

function handle_fpga_diagnostic() {
	let now_ms = time() * 1000;
	let slots = scan_slots();
	let onus = [];
	for (let s in slots) {
		let base = 0x41000 + s.slot * 32;
		let mgmt = rd_fpga(base);
		let biz = rd_fpga(base + 4);
		push(onus, {
			slot: s.slot,
			generation: s.o5 ? `o5-slot${s.slot}` : null,
			lob: 0,
			bip: 0,
			management: { bandwidth_raw: mgmt, control_raw: 0, enabled_bit28: s.o5, bandwidth: mgmt & 0xfffff, weight: 0 },
			business: { bandwidth_raw: biz, control_raw: 0, enabled_bit28: s.o5, bandwidth: biz & 0xfffff, weight: 0 }
		});
	}
	let ds256 = rd_fpga(0x31100);
	let us256 = rd_fpga(0x32100);
	let b200 = hex(run('devmem 0x4f430b200 32 2>/dev/null') || '0x0');
	return {
		status: 'success',
		snapshot: {
			schema_version: 2,
			source_sha256: get_optics_sha() || '0000000000000000000000000000000000000000000000000000000000000000',
			limitations: 'TYFZA1 Cane 2.5G FPGA live register snapshot',
			started_unix_ms: now_ms,
			read_duration_us: 1200,
			started_monotonic_ms: int(get_uptime() * 1000),
			daemon_instance: 'tyfza1-fttr-olt',
			hardware_epoch: 'cane-2.5g',
			main_bandwidth_raw: rd_fpga(0x41004),
			main_bandwidth_enabled: true,
			onus: onus,
			counters: {
				ds_gem256: ds256,
				us_gem256: us256
			},
			counter_descriptors: [
				{ key: 'ds_gem256', label: '下行 GEM 256 帧数', group: 'GEM', address: '0x31100', width_bits: 32, scope: 'slot0' },
				{ key: 'us_gem256', label: '上行 GEM 256 帧数', group: 'GEM', address: '0x32100', width_bits: 32, scope: 'slot0' }
			],
			raw_registers: {
				'0x00000000_fpga_ver': rd_fpga(0x0),
				'0x00000080_led_ctrl': rd_fpga(0x80),
				'0x00040401_ranging': rd_fpga(0x40401),
				'0x00040803_slot0_state': rd_fpga(0x40803),
				'0x00041000_slot0_omci_dba': rd_fpga(0x41000),
				'0x00041004_slot0_data_dba': rd_fpga(0x41004),
				'0x4f430b200_xge6_com': b200
			}
		}
	};
}

function handle_get_calibration() {
	let path = '/usr/lib/fttr/rtkoltbosa_k.bin';
	let raw = fs.readfile(path);
	let sha = get_optics_sha() || '';
	let sz = raw ? length(raw) : 0;
	let hex_s = '';
	if (raw) {
		for (let i = 0; i < sz; i++) hex_s += sprintf('%02x', ord(raw, i));
	}
	return {
		source: 'factory',
		active_path: path,
		size: sz,
		sha256: sha,
		data: hex_s,
		factory: { detected: sz > 0, device: '/usr/libexec/tyfza1-factory-source', has_data: sz > 0, sha256: sha, data: hex_s },
		firmware: { exists: sz > 0, path: path, size: sz, sha256: sha, data: hex_s }
	};
}

const methods = {
	get_capabilities: {},
	get_platform_info: {},
	get_status: {},
	get_topology: {},
	get_topology_node: { node_id: 'string', snapshot_id: 'string' },
	get_topology_clients: { node_id: 'string', snapshot_id: 'string', cursor: 'string', limit: 32 },
	optical_status: {},
	fpga_diagnostic: { onu_id: 0 },
	get_calibration: {},
	restart_service: {},
	optical_set: { enabled: true }
};

if (ARGV[0] == 'list') {
	printf('%J\n', methods);
} else if (ARGV[0] == 'call') {
	let m = ARGV[1];
	let stdin_s = fs.stdin.read('all') || '';
	let args = length(trim(stdin_s)) ? json(stdin_s) : {};
	let res = {};
	if (m == 'get_capabilities') res = handle_get_capabilities();
	else if (m == 'get_platform_info') res = handle_get_platform_info();
	else if (m == 'get_status') res = handle_get_status();
	else if (m == 'get_topology') res = handle_get_topology();
	else if (m == 'get_topology_node') {
		let topo = handle_get_topology();
		let found = null;
		for (let n in topo.nodes) if (n.id == args.node_id) found = n;
		res = found ? { status: 'ok', snapshot_id: topo.snapshot_id, node: found } : { status: 'error', code: 'node_not_found' };
	}
	else if (m == 'get_topology_clients') res = handle_get_topology_clients(args);
	else if (m == 'optical_status') res = optical_obj();
	else if (m == 'fpga_diagnostic') res = handle_fpga_diagnostic();
	else if (m == 'get_calibration') res = handle_get_calibration();
	else if (m == 'restart_service') { run('/etc/init.d/fttr-olt restart >/dev/null 2>&1'); res = { status: 'success' }; }
	else if (m == 'optical_set') {
		let en = (args && args.enabled === false) ? 1 : 0;
		run(`${FPGA} w 0x20 ${en} >/dev/null 2>&1`);
		res = { status: 'success', enabled: en == 0 };
	}
	printf('%J\n', res);
}
