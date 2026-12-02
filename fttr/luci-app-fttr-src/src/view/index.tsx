// SPDX-License-Identifier: Apache-2.0

import { isPageHidden } from "../visibility";
import {
	getBusinessBadgeSpec,
	getCwmpBadgeSpec,
	getProvisioningBadgeSpec,
	getRegistrationBadgeSpec,
	getWifiSyncBadgeSpec,
	updateBadge,
} from "./components/badge";
import badgeCss from "./components/badge.css?inline";
import {
	formatBytes,
	formatFirmware,
	formatLinkSpeed,
	formatPackets,
	formatPower,
	formatSubGatewayRxWarning,
	isSubGatewayRxHigh,
	text,
} from "./components/formatters";
import { showOnuDetails } from "./components/onu-details";
import { confirmOnuPin } from "./components/onu-pin";
import { createOpticalControl } from "./components/optical-control";
import { ViewStyle } from "./components/view-style";
import type { PlatformInfoReply } from "./contracts/api";
import { getNetworkDevices, getPlatformInfo, getStatus } from "./contracts/api";
import type { FttrStatus, NetworkDevices, SubGateway, SwitchPortStatus } from "./contracts/status";
import indexCss from "./index.css?inline";
import tokensCss from "./styles/tokens.css?inline";

const view = L.view;
const poll = L.Poll;

interface PortCard {
	element: HTMLElement;
	update(status: FttrStatus, devices: NetworkDevices): void;
}

function createPortCard(number: number): PortCard {
	const ifnameNode = <span />;
	const speedNode = (
		<span style="display:inline-block;max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-size:90%">
			{_("Unknown")}
		</span>
	);
	const iconNode = <img src="/luci-static/resources/icons/port_down.svg" alt="" aria-hidden="true" />;
	const linkBarNode = <div style="flex:1;height:3px;opacity:0.25;background-color:rgb(240, 144, 144)" />;
	const portStateNode = <span />;
	const onuNode = <span />;
	const macNode = <span />;
	const txSummaryNode = <span />;
	const rxSummaryNode = <span />;
	const rxBytesNode = <span />;
	const rxPacketsNode = <span />;
	const rxMulticastNode = <span />;
	const rxErrorsNode = <span />;
	const rxDroppedNode = <span />;
	const txBytesNode = <span />;
	const txPacketsNode = <span />;
	const txErrorsNode = <span />;
	const txDroppedNode = <span />;

	const element = (
		<div
			class="ifacebox fttr-port-card"
			data-fttr-port={String(number)}
			style="box-sizing:border-box;margin:0;cursor:pointer"
		>
			<div class="ifacebox-head fttr-port-name" style="font-weight:bold">
				{ifnameNode}
			</div>
			<div class="ifacebox-body fttr-port-identity">
				{iconNode}
				{speedNode}
			</div>
			<div class="ifacebox-head cbi-tooltip-container" style="display:flex">
				{linkBarNode}
				<span class="cbi-tooltip left">
					<strong>{_("Port status")}: </strong>
					{portStateNode}
					<br />
					<strong>{_("ONU")}: </strong>
					{onuNode}
					<br />
					<strong>{_("MAC address")}: </strong>
					{macNode}
				</span>
			</div>
			<div class="ifacebox-body">
				<div
					class="cbi-tooltip-container fttr-port-stats"
					style="display:flex;flex-direction:column;align-items:center;font-size:80%;line-height:1.4;cursor:pointer;width:100%"
				>
					<div style="display:flex;flex-direction:column;align-items:center">
						<div style="white-space:nowrap">▲ {txSummaryNode}</div>
						<div style="white-space:nowrap">▼ {rxSummaryNode}</div>
					</div>
					<span class="cbi-tooltip">
						<span>
							<span class="nowrap">
								<strong>{_("Received bytes")}: </strong>
								{rxBytesNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Received packets")}: </strong>
								{rxPacketsNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Received multicast")}: </strong>
								{rxMulticastNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Receive errors")}: </strong>
								{rxErrorsNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Receive dropped")}: </strong>
								{rxDroppedNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Transmitted bytes")}: </strong>
								{txBytesNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Transmitted packets")}: </strong>
								{txPacketsNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Transmit errors")}: </strong>
								{txErrorsNode}
							</span>
							<br />
							<span class="nowrap">
								<strong>{_("Transmit dropped")}: </strong>
								{txDroppedNode}
							</span>
						</span>
					</span>
				</div>
			</div>
		</div>
	);

	element.addEventListener("mouseenter", () => {
		const currentOnuId = element.getAttribute("data-active-onu-id");
		if (currentOnuId) {
			const targetRow = document.querySelector(`[data-fttr-onu-id="${currentOnuId}"]`);
			targetRow?.classList.add("fttr-row-highlight");
		}
	});

	element.addEventListener("mouseleave", () => {
		document.querySelectorAll(".fttr-row-highlight").forEach((el) => {
			el.classList.remove("fttr-row-highlight");
		});
	});

	element.addEventListener("click", () => {
		const currentOnuId = element.getAttribute("data-active-onu-id");
		if (currentOnuId) {
			const targetRow = document.querySelector(`[data-fttr-onu-id="${currentOnuId}"]`);
			if (targetRow) {
				targetRow.scrollIntoView({ behavior: "smooth", block: "nearest" });
				targetRow.classList.add("fttr-row-highlight");
				window.setTimeout(() => targetRow.classList.remove("fttr-row-highlight"), 1500);
			}
		}
	});

	return {
		element,
		update(status, devices) {
			const port = (status.switch_ports ?? []).find((item) => item.port === number);
			const ifname = port?.interface;
			const device = ifname ? devices[ifname] : undefined;
			const stats = device?.stats;
			const carrier = port?.carrier ?? device?.carrier ?? (device?.link?.speed !== undefined ? true : undefined);
			const onu = (status.sub_gateways ?? []).find((item) => item.onu_id === port?.onu_id);
			const connected = carrier === true;
			const rxBytes = stats?.rx_bytes;
			const txBytes = stats?.tx_bytes;

			if (port?.onu_id !== undefined) {
				element.setAttribute("data-active-onu-id", String(port.onu_id));
			} else {
				element.removeAttribute("data-active-onu-id");
			}

			if (connected) {
				element.classList.add("port-up");
				element.classList.remove("port-down");
			} else {
				element.classList.add("port-down");
				element.classList.remove("port-up");
			}

			ifnameNode.textContent = text(ifname);
			iconNode.setAttribute("src", `/luci-static/resources/icons/${connected ? "port_up.svg" : "port_down.svg"}`);
			speedNode.textContent = connected
				? device?.link?.speed !== undefined
					? formatLinkSpeed(device.link.speed)
					: _("Connected")
				: carrier === false
					? _("Disconnected")
					: _("Unknown");
			speedNode.setAttribute(
				"title",
				_("速度：%s Mbit/s，双工：%s").format(text(device?.link?.speed), text(device?.link?.duplex)),
			);
			linkBarNode.style.opacity = connected ? "1" : "0.25";
			linkBarNode.style.backgroundColor = connected ? "rgb(46, 204, 113)" : "rgba(200, 200, 200, 0.4)";
			portStateNode.textContent = text(
				(port?.reserved_sn && port.onu_id === undefined ? _("Reserved (offline)") : port?.link_state) ??
					port?.status ??
					(device ? (carrier ? _("Link up") : _("Link down")) : _("Unavailable")),
			);
			if (port?.reserved_sn && port.onu_id !== undefined)
				portStateNode.textContent += ` · ${_("Fixed interface")}`;
			const downstream = status.downstream?.ports.find((item) => item.number === number);
			if (downstream) {
				const membership = downstream.master
					? `${downstream.interface} → ${downstream.master}${downstream.managed ? "" : ` (${_("External")})`}`
					: downstream.selected
						? _("Bridge pending")
						: _("Not selected for bridging");
				portStateNode.textContent += ` · ${membership}${downstream.error ? ` · ${downstream.error}` : ""}`;
			}
			onuNode.textContent = text(port?.onu_sn ?? onu?.serial_number ?? port?.reserved_sn ?? port?.onu_id);
			element.title = port?.reserved_sn ? `${_("Reserved")}: ${port.reserved_sn}` : "";
			macNode.textContent = text(device?.mac);

			txSummaryNode.textContent = !connected && !txBytes ? "—" : formatBytes(txBytes);
			rxSummaryNode.textContent = !connected && !rxBytes ? "—" : formatBytes(rxBytes);
			rxBytesNode.textContent = formatBytes(rxBytes);
			rxPacketsNode.textContent = formatPackets(stats?.rx_packets);
			rxMulticastNode.textContent = formatPackets(stats?.rx_multicast ?? stats?.multicast);
			rxErrorsNode.textContent = formatPackets(stats?.rx_errors);
			rxDroppedNode.textContent = formatPackets(stats?.rx_dropped);
			txBytesNode.textContent = formatBytes(txBytes);
			txPacketsNode.textContent = formatPackets(stats?.tx_packets);
			txErrorsNode.textContent = formatPackets(stats?.tx_errors);
			txDroppedNode.textContent = formatPackets(stats?.tx_dropped);
		},
	};
}

interface OnuRow {
	element: HTMLElement;
	update(onu: SubGateway, pinning: FttrStatus["onu_pinning"], switchPorts: SwitchPortStatus[]): void;
}

function createOnuRow(onu: SubGateway, platform: PlatformInfoReply, onSaved: (status: FttrStatus) => void): OnuRow {
	let current = onu;
	let currentPinning: FttrStatus["onu_pinning"];
	let currentPorts: SwitchPortStatus[] = [];
	const pinButton = (
		<button
			type="button"
			class="cbi-button cbi-button-neutral"
			style="padding:0 .4em;min-height:1.5em;font-size:85%;margin-left:.5em"
			onclick={() => confirmOnuPin(current, currentPinning, platform, onSaved)}
		/>
	) as HTMLButtonElement;
	const onuIdNode = <span />;
	const vendorNode = <span />;
	const modelNode = <span />;
	const serialNode = <code style="font-size:90%" />;
	const registrationNode = <span class="fttr-badge" />;
	const businessNode = <span class="fttr-badge" />;
	const firmwareNode = <span style="font-size:90%" />;
	const dataInterfaceNode = <code style="font-size:90%" />;
	const ponModeNode = <div style="font-size:85%" />;
	const cwmpNode = <span class="fttr-badge" />;
	const provisioningNode = <span class="fttr-badge" />;
	const wifiSyncNode = <span class="fttr-badge" />;

	const element = (
		<tr data-fttr-onu-id={String(onu.onu_id)}>
			<td>
				{onuIdNode}
				{pinButton}
			</td>
			<td>{vendorNode}</td>
			<td>{modelNode}</td>
			<td>{serialNode}</td>
			<td>{registrationNode}</td>
			<td>{businessNode}</td>
			<td>{firmwareNode}</td>
			<td>
				{dataInterfaceNode}
				{ponModeNode}
			</td>
			<td>{cwmpNode}</td>
			<td>{provisioningNode}</td>
			<td>{wifiSyncNode}</td>
			<td style="text-align:right">
				<button type="button" class="cbi-button cbi-button-neutral" onclick={() => showOnuDetails(current)}>
					{_("Details")}
				</button>
			</td>
		</tr>
	);

	element.addEventListener("mouseenter", () => {
		const ifname = current.data_path?.interface;
		const port = currentPorts.find((item) => item.interface === ifname);
		if (port) document.querySelector(`[data-fttr-port="${port.port}"]`)?.classList.add("fttr-port-highlight");
	});

	element.addEventListener("mouseleave", () => {
		document.querySelectorAll(".fttr-port-highlight").forEach((el) => {
			el.classList.remove("fttr-port-highlight");
		});
	});

	const row: OnuRow = {
		element,
		update(value, pinning, switchPorts) {
			current = value;
			currentPinning = pinning;
			currentPorts = switchPorts;
			const serial = value.serial_number.toUpperCase();
			const desired = pinning?.desired[serial];
			pinButton.textContent = desired !== undefined ? _("Unpin") : _("Pin");
			pinButton.hidden = !pinning;
			pinButton.disabled = !L.hasViewPermission();
			pinButton.title =
				desired !== pinning?.active[serial]
					? _("Pending restart")
					: desired !== undefined
						? _("Fixed interface")
						: _("Pin interface");
			element.setAttribute("data-fttr-onu-id", String(value.onu_id));
			onuIdNode.textContent = String(value.onu_id);
			vendorNode.textContent = text(value.vendor);
			modelNode.textContent = text(value.identity?.equipment_id ?? value.model);
			serialNode.textContent = text(value.serial_number);

			const regSpec = getRegistrationBadgeSpec(value.state);
			updateBadge(registrationNode, regSpec.tone, regSpec.label, regSpec.title);

			const busSpec = getBusinessBadgeSpec(value.business_status);
			updateBadge(businessNode, busSpec.tone, busSpec.label, busSpec.title);

			const fw = formatFirmware(value.firmware_version || value.identity?.software_images?.join("; "));
			firmwareNode.textContent = fw.display;
			if (fw.full) {
				firmwareNode.setAttribute("title", fw.full);
			} else {
				firmwareNode.removeAttribute("title");
			}

			dataInterfaceNode.textContent = text(value.data_path?.interface);
			const ponParts: string[] = [];
			if (value.pon_mode) ponParts.push(value.pon_mode);
			if (value.upstream_phy_rate_gbps != null) {
				ponParts.push(`↑ ${value.upstream_phy_rate_gbps.toFixed(3)} Gbps`);
			}
			ponModeNode.textContent = ponParts.join(" · ");

			const cwmpSpec = getCwmpBadgeSpec(value.management);
			updateBadge(cwmpNode, cwmpSpec.tone, cwmpSpec.label, cwmpSpec.title);

			const provSpec = getProvisioningBadgeSpec(value.provisioning);
			updateBadge(provisioningNode, provSpec.tone, provSpec.label, provSpec.title);

			const wifiSpec = getWifiSyncBadgeSpec(value.wifi_sync);
			updateBadge(wifiSyncNode, wifiSpec.tone, wifiSpec.label, wifiSpec.title);
		},
	};
	row.update(onu, undefined, []);
	return row;
}

interface OnuTable {
	element: HTMLElement;
	update(onus: SubGateway[], pinning: FttrStatus["onu_pinning"], switchPorts: SwitchPortStatus[]): void;
}

function createOnuTable(
	onus: SubGateway[],
	platform: PlatformInfoReply,
	onSaved: (status: FttrStatus) => void,
): OnuTable {
	const rows = new Map<number, OnuRow>();
	for (const onu of onus) rows.set(onu.onu_id, createOnuRow(onu, platform, onSaved));
	const emptyRow = (
		<tr>
			<td colSpan={12}>{_("No registered sub-gateways.")}</td>
		</tr>
	);
	let showingEmpty = onus.length === 0;
	const body = <tbody>{showingEmpty ? emptyRow : [...rows.values()].map((row) => row.element)}</tbody>;
	const element = (
		<div class="table-wrapper">
			<table class="table">
				<thead>
					<tr>
						<th>{_("ONU ID")}</th>
						<th>{_("Vendor")}</th>
						<th>{_("Model")}</th>
						<th>{_("Optical serial")}</th>
						<th>{_("Registration")}</th>
						<th>{_("Business")}</th>
						<th>{_("Firmware")}</th>
						<th>{_("Data interface")}</th>
						<th>{_("CWMP")}</th>
						<th>{_("Synchronization")}</th>
						<th>{_("Wi-Fi sync")}</th>
						<th style="text-align:right">{_("Details")}</th>
					</tr>
				</thead>
				{body}
			</table>
		</div>
	);

	return {
		element,
		update(nextOnus, pinning, switchPorts) {
			const nextIds = new Set(nextOnus.map((onu) => onu.onu_id));
			for (const [onuId, row] of rows) {
				if (!nextIds.has(onuId)) {
					row.element.remove();
					rows.delete(onuId);
				}
			}

			if (nextOnus.length === 0) {
				if (!showingEmpty) body.append(emptyRow);
				showingEmpty = true;
				return;
			}

			if (showingEmpty) {
				emptyRow.remove();
				showingEmpty = false;
			}

			for (const [index, onu] of nextOnus.entries()) {
				let row = rows.get(onu.onu_id);
				if (!row) {
					row = createOnuRow(onu, platform, onSaved);
					rows.set(onu.onu_id, row);
				}
				row.update(onu, pinning, switchPorts);
				const current = body.children.item(index);
				if (current !== row.element) body.insertBefore(row.element, current);
			}
		},
	};
}

interface StatusView {
	element: HTMLElement;
	update(status: FttrStatus, devices: NetworkDevices): void;
	setStale(stale: boolean): void;
}

function createStatusView(
	initialStatus: FttrStatus,
	initialDevices: NetworkDevices,
	platform: PlatformInfoReply,
): StatusView {
	const initialOptical = initialStatus.optical_transceiver ?? {};
	let currentDevices = initialDevices;
	const onuTable = createOnuTable(initialStatus.sub_gateways ?? [], platform, (status) =>
		update(status, currentDevices),
	);
	const ports = new Map<number, PortCard>();
	const portsGrid = <div class="fttr-ports-grid" />;
	const noPortsNode = <p>{_("No downstream ports are reported by the selected platform.")}</p>;

	const fpgaNode = <span class="fttr-badge" />;
	const opticalNode = <span>{text(initialOptical.model)}</span>;
	const temperatureNode = <span />;
	const voltageNode = <span />;
	const biasNode = <span />;
	const txPowerNode = <span />;
	const pinningNode = <p role="status" />;
	const staleNotice = (
		<p class="alert-message warning" role="status" hidden>
			{_("Live status is unavailable. The displayed data may be stale.")}
		</p>
	);
	const rxWarningNotice = <p class="alert-message warning" role="status" hidden />;
	const opticalControl = createOpticalControl(platform.platform_id);
	poll.add(async () => {
		if (!isPageHidden() && opticalControl.element.isConnected) await opticalControl.refresh();
	}, 2);

	const element = (
		<div class="cbi-map fttr-overview">
			<ViewStyle styles={[tokensCss, badgeCss, indexCss]} />
			<h2>{_("FTTR overview")}</h2>
			{staleNotice}
			{opticalControl.element}
			{pinningNode}
			<div class="cbi-section">
				<h3>{_("Controller")}</h3>
				<table class="table">
					<tbody>
						<tr>
							<th style="width:15%">{_("Controller status")}</th>
							<td style="width:35%">{fpgaNode}</td>
							<th style="width:15%">{_("Optical module")}</th>
							<td style="width:35%">{opticalNode}</td>
						</tr>
						<tr>
							<th>{_("Temperature")}</th>
							<td>{temperatureNode}</td>
							<th>{_("Voltage")}</th>
							<td>{voltageNode}</td>
						</tr>
						<tr>
							<th>{_("Bias current")}</th>
							<td>{biasNode}</td>
							<th>{_("TX power")}</th>
							<td>{txPowerNode}</td>
						</tr>
					</tbody>
				</table>
			</div>
			<div class="cbi-section">
				<h3>{_("Sub-gateways")}</h3>
				{rxWarningNotice}
				{onuTable.element}
			</div>
			<div class="cbi-section">
				<h3>{_("Downstream ports")}</h3>
				{noPortsNode}
				{portsGrid}
			</div>
		</div>
	);

	const update = (status: FttrStatus, devices: NetworkDevices) => {
		currentDevices = devices;
		const optical = status.optical_transceiver;
		const pinning = status.onu_pinning;
		pinningNode.textContent = pinning
			? [
					pinning.allocation_blocked ? _("ONU allocation blocked by invalid startup configuration.") : "",
					pinning.pending_restart ? _("Fixed interface changes pending FTTR restart.") : "",
					pinning.startup_error || pinning.config_error || "",
				]
					.filter(Boolean)
					.join(" ")
			: "";
		pinningNode.hidden = !pinningNode.textContent;

		if (status.fpga_status === "ready") {
			updateBadge(fpgaNode, "success", _("Ready"));
		} else if (status.fpga_status) {
			updateBadge(fpgaNode, "neutral", text(status.fpga_status));
		} else {
			updateBadge(fpgaNode, "none", "—");
		}

		opticalNode.textContent = text(optical.model);

		temperatureNode.textContent =
			optical.temperature_celsius == null ? "—" : `${optical.temperature_celsius.toFixed(2)} °C`;
		voltageNode.textContent = optical.vcc_voltage == null ? "—" : `${optical.vcc_voltage.toFixed(4)} V`;
		biasNode.textContent =
			optical.laser_bias_current_ma == null ? "—" : `${optical.laser_bias_current_ma.toFixed(3)} mA`;
		txPowerNode.textContent = formatPower(optical.tx_power_dbm);

		const highRxDevices = (status.sub_gateways ?? [])
			.filter((onu) => isSubGatewayRxHigh(onu.optical_rx_power_dbm))
			.map((onu) => ({
				label: `${_("ONU")} ${onu.onu_id} (${onu.serial_number})`,
				rxPower: onu.optical_rx_power_dbm as number,
			}));
		const rxWarning = formatSubGatewayRxWarning(highRxDevices);
		rxWarningNotice.textContent = rxWarning ?? "";
		rxWarningNotice.hidden = !rxWarning;

		onuTable.update(status.sub_gateways ?? [], status.onu_pinning, status.switch_ports ?? []);
		const currentPorts = new Set<number>();
		for (const [index, portStatus] of (status.switch_ports ?? []).entries()) {
			if (currentPorts.has(portStatus.port)) continue;
			currentPorts.add(portStatus.port);
			let port = ports.get(portStatus.port);
			if (!port) {
				port = createPortCard(portStatus.port);
				ports.set(portStatus.port, port);
			}
			port.update(status, devices);
			const current = portsGrid.children.item(index);
			if (current !== port.element) portsGrid.insertBefore(port.element, current);
		}
		for (const [portNumber, port] of ports) {
			if (!currentPorts.has(portNumber)) {
				port.element.remove();
				ports.delete(portNumber);
			}
		}
		noPortsNode.hidden = currentPorts.size > 0;
	};

	update(initialStatus, initialDevices);
	return {
		element,
		update,
		setStale: (stale) => {
			staleNotice.hidden = !stale;
		},
	};
}

let pageRoot: HTMLElement | null = null;
let pageView: StatusView | null = null;
let refreshing = false;
let lastSuccess = Date.now();

export const main = view.extend({
	async load(): Promise<{ status: FttrStatus; devices: NetworkDevices; platform: PlatformInfoReply }> {
		const [status, deviceResult, platform] = await Promise.all([
			getStatus(),
			getNetworkDevices().catch((error) => {
				console.warn("Failed to load network device details", error);
				return {};
			}),
			getPlatformInfo(),
		]);
		return { status, devices: deviceResult, platform };
	},
	render(data: { status: FttrStatus; devices: NetworkDevices; platform: PlatformInfoReply }): HTMLElement {
		pageView = createStatusView(data.status, data.devices, data.platform);
		pageRoot = pageView.element;
		poll.add(async () => {
			if (refreshing || isPageHidden() || !pageRoot?.isConnected || !pageView) return;
			const activeView = pageView;
			refreshing = true;
			try {
				const [status, devices] = await Promise.all([getStatus(), getNetworkDevices().catch(() => ({}))]);
				if (pageView === activeView && activeView.element.isConnected) activeView.update(status, devices);
				lastSuccess = Date.now();
				activeView.setStale(false);
			} catch (error) {
				console.error("Failed to refresh FTTR status", error);
				activeView.setStale(Date.now() - lastSuccess > 30000);
			} finally {
				refreshing = false;
			}
		}, 10);
		return pageRoot;
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,
});
