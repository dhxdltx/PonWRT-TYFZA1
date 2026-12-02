// SPDX-License-Identifier: Apache-2.0

import type { AcsWakeStatus } from "../api/generated/types";
import { isPageHidden } from "../visibility";
import badgeCss from "./components/badge.css?inline";
import { formatDate as date, formatAge, text } from "./components/formatters";
import { showOnuDetails } from "./components/onu-details";
import { capturePanelState } from "./components/panel-state";
import { ViewStyle } from "./components/view-style";
import { checkConfig, getStatus, getSync, type SyncAction, sync } from "./contracts/api";
import { requirePage } from "./contracts/capabilities";
import type { AcsBootstrap, ConfigCheck, DeviceSync, Lifecycle, SyncItem, SyncStatus } from "./contracts/provisioning";
import tokensCss from "./styles/tokens.css?inline";
import syncCss from "./sync.css?inline";

const STATE_I18N: Record<string, { label: string; type: "success" | "warning" | "danger" | "info" | "neutral" }> = {
	ready: { label: _("Ready"), type: "success" },
	verified: { label: _("Verified"), type: "success" },
	online: { label: _("Online"), type: "success" },
	completed: { label: _("Completed"), type: "success" },
	applied: { label: _("Applied"), type: "success" },
	waiting_inform: { label: _("Waiting Inform"), type: "warning" },
	waiting_transport: { label: _("Waiting transport"), type: "warning" },
	waiting_identity: { label: _("Waiting identity"), type: "warning" },
	offline_or_stale: { label: _("Offline or stale"), type: "warning" },
	manual_required: { label: _("Manual setup required"), type: "warning" },
	not_configured: { label: _("Not configured"), type: "warning" },
	not_required: { label: _("Not required"), type: "neutral" },
	waiting_acs: { label: _("Waiting ACS listener"), type: "warning" },
	reading: { label: _("Reading settings"), type: "info" },
	configuring: { label: _("Configuring settings"), type: "info" },
	verifying: { label: _("Verifying settings"), type: "info" },
	retry_wait: { label: _("Waiting to retry"), type: "warning" },
	discovering_management_wan: { label: _("Discovering management WAN"), type: "info" },
	configuring_management_wan: { label: _("Configuring management WAN"), type: "info" },
	verifying_management_wan: { label: _("Verifying management WAN"), type: "info" },
	pending: { label: _("Pending"), type: "warning" },
	awaiting_apply: { label: _("Awaiting Apply"), type: "warning" },
	syncing: { label: _("Syncing"), type: "info" },
	discovering: { label: _("Discovering"), type: "info" },
	recovering: { label: _("Recovering"), type: "info" },
	waiting_management: { label: _("Waiting Management"), type: "warning" },
	waiting_task: { label: _("Waiting Task"), type: "info" },
	reconcile_required: { label: _("Reconcile Required"), type: "warning" },
	not_started: { label: _("Not Started"), type: "neutral" },
	disabled: { label: _("Disabled"), type: "neutral" },
	enabled: { label: _("Enabled"), type: "success" },
	interrupted: { label: _("Interrupted"), type: "danger" },
	failed: { label: _("Failed"), type: "danger" },
	stale: { label: _("Stale"), type: "warning" },
	error: { label: _("Error"), type: "danger" },
	deleted: { label: _("Deleted"), type: "neutral" },
	active: { label: _("Active"), type: "success" },
	waiting: { label: _("Waiting"), type: "warning" },
	waiting_optical: { label: _("Waiting optical"), type: "warning" },
	waiting_evidence: { label: _("Waiting evidence"), type: "warning" },
	waiting_broker: { label: _("Waiting broker"), type: "warning" },
	local_nat: { label: _("Local NAT (direct)"), type: "neutral" },
	direct: { label: _("Direct"), type: "info" },
	direct_verified: { label: _("Direct (verified)"), type: "success" },
	trial: { label: _("Trial redirect (15s)"), type: "info" },
	trial_cooldown: { label: _("Trial cooldown"), type: "warning" },
	redirected: { label: _("Redirect installed"), type: "info" },
	cleanup_failed: { label: _("Cleanup failed"), type: "danger" },
	not_applicable: { label: _("Not applicable"), type: "neutral" },
	unavailable: { label: _("Unavailable"), type: "neutral" },
};

function renderStateBadge(value?: string, customTitle?: string): HTMLElement {
	if (!value) return <span class="fttr-badge fttr-badge-neutral">—</span>;
	const entry = STATE_I18N[value];
	const label = entry?.label || text(value);
	const badgeType = entry?.type || "neutral";
	return (
		<span class={`fttr-badge fttr-badge-${badgeType}`} title={customTitle || value}>
			{label}
		</span>
	);
}

function renderAcsWake(status: AcsWakeStatus | undefined): HTMLElement | null {
	if (!status) return null;
	const hints = {
		default_credentials_unavailable: _(
			"No verified default credentials. Turn off backend defaults and enter this device's existing Connection Request credentials.",
		),
		missing_credentials: _("Enter this device's Connection Request username and password in its CWMP settings."),
		authentication_rejected: _(
			"The device returned 401 after Digest authentication. Check its Connection Request username and password.",
		),
		digest_challenge_unavailable: _(
			"The device returned 401 without a usable Digest challenge. Check the Connection Request port and the device's Digest support.",
		),
		invalid_url: _("The device did not advertise a usable Connection Request URL matching its Inform source."),
		http_rejected: _("The device rejected the Connection Request."),
		unauthenticated: _("The device replied without Digest authentication. Active wake-up is unverified."),
		transport_error: _("Could not complete the Connection Request. Check the management network and port."),
		response_too_large: _("The Connection Request HTTP response exceeded the size limit."),
		requesting: _("Sending Connection Request…"),
		waiting_callback: _("HTTP request accepted; waiting for Event 6 Inform."),
		callback_not_observed: _(
			"HTTP request accepted, but no Event 6 Inform was observed. Periodic Inform may still be working.",
		),
		callback_observed: _("HTTP request accepted and Event 6 Inform observed."),
	};
	const warning = !["requesting", "waiting_callback", "callback_observed"].includes(status.state);
	const showSettings = ["default_credentials_unavailable", "missing_credentials", "authentication_rejected"].includes(
		status.state,
	);
	return (
		<p class={warning ? "alert-message warning" : "alert-message info"} role="status">
			<strong>{_("ACS Connection Request")}:</strong> {hints[status.state]}
			{status.http_status !== undefined &&
			status.state !== "authentication_rejected" &&
			status.state !== "digest_challenge_unavailable"
				? ` (HTTP ${status.http_status})`
				: null}
			{showSettings ? " " : null}
			{showSettings ? (
				<a href={L.url("admin", "network", "fttr", "config")}>{_("Open FTTR configuration")}</a>
			) : null}
		</p>
	);
}

function renderFreshness(currentRev?: boolean, mgmtFresh?: boolean): HTMLElement {
	return (
		<div style="display:flex;flex-direction:column;gap:3px;align-items:flex-start">
			{currentRev === true ? (
				<span class="fttr-badge fttr-badge-info" style="font-size:78%">
					{_("Current configuration")}
				</span>
			) : currentRev === false ? (
				<span class="fttr-badge fttr-badge-neutral" style="font-size:78%">
					{_("Previous configuration")}
				</span>
			) : (
				<span>—</span>
			)}
			{mgmtFresh === true ? (
				<span class="fttr-badge fttr-badge-success" style="font-size:78%">
					{_("Management fresh")}
				</span>
			) : mgmtFresh === false ? (
				<span class="fttr-badge fttr-badge-warning" style="font-size:78%">
					{_("Management stale")}
				</span>
			) : null}
		</div>
	);
}

type ItemRow = Partial<Omit<SyncItem, "kind">> & Lifecycle & { id: string; kind: string };
function formatItemType(serviceType: string, kind: string): string {
	switch (serviceType) {
		case "wifi":
			return "Wi-Fi";
		case "wan":
			return "WAN";
		case "internet":
			return "Internet";
		case "iptv":
			return "IPTV";
		case "tr069":
			return "TR-069";
		default:
			return kind === "port_binding" ? _("Binding") : text(serviceType || kind);
	}
}
function itemTable(items: ItemRow[]): HTMLElement {
	return (
		<div class="table-wrapper">
			<table class="table">
				<thead>
					<tr>
						<th>{_("Configuration item")}</th>
						<th>{_("Type")}</th>
						<th>{_("State")}</th>
						<th>{_("Evidence freshness")}</th>
						<th>{_("Last update / task")}</th>
						<th>{_("Reason / desired changes")}</th>
					</tr>
				</thead>
				<tbody>
					{items.length ? (
						items.map((item) => (
							<tr>
								<td>
									<strong>{text(item.name || item.id)}</strong>
								</td>
								<td>
									<span class="fttr-badge fttr-badge-info" style="font-size:80%">
										{formatItemType(item.service_type ?? "", item.kind)}
									</span>
								</td>
								<td>{renderStateBadge(item.state)}</td>
								<td>{renderFreshness(item.current_revision, item.management_fresh)}</td>
								<td>
									<div>{date(item.updated_at)}</div>
									{item.task_id !== undefined && item.task_id !== null ? (
										<span
											class="fttr-badge fttr-badge-neutral"
											style="font-size:75%;margin-top:2px"
										>
											{_("Task")} #{item.task_id}
										</span>
									) : null}
								</td>
								<td>
									{item.reason ? (
										<div style="margin-bottom:3px;color:#555;overflow-wrap:anywhere">
											{item.reason}
										</div>
									) : null}
									{(item.changes ?? []).length ? (
										<div style="font-size:85%">
											{(item.changes ?? []).map((change) => (
												<div style="overflow-wrap:anywhere;margin-top:2px">
													<code>{change.name}</code> = <code>{change.desired}</code>
												</div>
											))}
										</div>
									) : (
										!item.reason && "—"
									)}
								</td>
							</tr>
						))
					) : (
						<tr>
							<td colSpan={6} style="text-align:center;color:#888;padding:1em">
								{_("No desired items configured.")}
							</td>
						</tr>
					)}
				</tbody>
			</table>
		</div>
	);
}

function renderOriginLabel(origin?: string): string {
	switch (origin) {
		case "local":
			return _("Master LAN DHCP (NAT)");
		case "upstream":
			return _("Upstream DHCP (Bridge)");
		default:
			return _("Unknown");
	}
}

function mqttBridgeDeviceCard(bridge: DeviceSync["mqtt_bridge"]): HTMLElement | null {
	if (!bridge) return null;
	return (
		<div style="margin-top:1em">
			<div style="display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:8px;margin-bottom:0.5em">
				<h4 style="margin:0">{_("Bridge-mode MQTT access")}</h4>
				<div style="display:flex;align-items:center;gap:6px;flex-wrap:wrap">
					{renderStateBadge(bridge.state)}
					<span class={`fttr-badge ${bridge.rule_installed ? "fttr-badge-info" : "fttr-badge-neutral"}`}>
						{bridge.rule_installed ? _("Rule installed") : _("No redirect rule")}
					</span>
					<span
						class={`fttr-badge ${bridge.telemetry_verified ? "fttr-badge-success" : "fttr-badge-warning"}`}
					>
						{bridge.telemetry_verified ? _("Telemetry verified") : _("Telemetry unverified")}
					</span>
				</div>
			</div>
			<div class="fttr-card">
				<div class="fttr-grid-3">
					<div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Address origin")}</span>
							<span>{renderOriginLabel(bridge.address_origin)}</span>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Access mode")}</span>
							<code>{text(bridge.mode)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Optical port")}</span>
							<code>{text(bridge.interface)}</code>
						</div>
					</div>
					<div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Client MAC")}</span>
							<code>{text(bridge.client_mac)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Client IPv4")}</span>
							<code>{text(bridge.client_ip)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Target broker")}</span>
							<code style="font-size:80%">{text(bridge.target_broker)}</code>
						</div>
					</div>
					<div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Identity source")}</span>
							<code>{text(bridge.binding_source)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Address evidence")}</span>
							<code>{text(bridge.evidence_source)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Evidence / Telemetry")}</span>
							<span style="font-size:85%">
								{date(bridge.evidence_updated_at)} / {date(bridge.mqtt_last_seen)}
							</span>
						</div>
					</div>
				</div>
				{bridge.reason ? (
					<div style="font-size:85%;color:#666;margin-top:6px;border-top:1px dashed rgba(127,140,141,0.15);padding-top:6px;overflow-wrap:anywhere">
						{bridge.reason}
					</div>
				) : null}
			</div>
		</div>
	);
}

function mqttBridgeGlobalCard(
	mb: NonNullable<SyncStatus["mqtt_bridge"]>,
	devices: DeviceSync[],
	rawRulesOpen = false,
): HTMLElement {
	const rules = mb.rules ?? [];
	const deviceNameFor = (rule: (typeof rules)[number]): string => {
		const matched = devices.find(
			(d) => (rule.device && d.device === rule.device) || (rule.optical_sn && d.optical_sn === rule.optical_sn),
		);
		return matched?.name || rule.device || rule.optical_sn || "—";
	};
	return (
		<div>
			<div style="display:flex;align-items:center;flex-wrap:wrap;gap:12px;margin-bottom:8px">
				<span>
					<span class="fttr-pill-label">{_("Switch")}:</span>{" "}
					<span class={`fttr-badge ${mb.enabled ? "fttr-badge-success" : "fttr-badge-neutral"}`}>
						{mb.enabled ? _("Enabled") : _("Disabled")}
					</span>
				</span>
				<span>
					<span class="fttr-pill-label">{_("State")}:</span> {renderStateBadge(mb.state)}
				</span>
				<span>
					<span class="fttr-pill-label">{_("LAN origin")}:</span>{" "}
					<span>{renderOriginLabel(mb.lan_origin)}</span>
				</span>
				<span>
					<span class="fttr-pill-label">{_("Active rules")}:</span> <strong>{mb.active_rules}</strong>
				</span>
				<span>
					<span class="fttr-pill-label">{_("Broker")}:</span> <code>{text(mb.broker_listen)}</code>
				</span>
				{mb.upstream_gateway ? (
					<span>
						<span class="fttr-pill-label">{_("Upstream gateway")}:</span> <code>{mb.upstream_gateway}</code>
					</span>
				) : null}
			</div>
			{mb.error ? (
				<div class="alert-message danger" style="margin-top:6px;overflow-wrap:anywhere">
					{mb.error}
				</div>
			) : mb.reason ? (
				<div style="font-size:85%;color:#666;overflow-wrap:anywhere">{mb.reason}</div>
			) : null}
			{rules.length ? (
				<div style="margin-top:10px">
					<div class="table-wrapper">
						<table class="table" style="font-size:85%">
							<thead>
								<tr>
									<th>{_("Device")}</th>
									<th>{_("Optical port")}</th>
									<th>{_("Client")}</th>
									<th>{_("Redirect target")}</th>
									<th>{_("State")}</th>
								</tr>
							</thead>
							<tbody>
								{rules.map((rule) => {
									const name = deviceNameFor(rule);
									return (
										<tr>
											<td>
												<strong>{name}</strong>
												{rule.optical_sn && rule.optical_sn !== name ? (
													<div style="font-size:85%;color:#888">
														<code>{rule.optical_sn}</code>
													</div>
												) : null}
											</td>
											<td>
												<code>{rule.interface}</code>
											</td>
											<td>
												<div>
													<code>{rule.client_ip}</code>
												</div>
												<div style="font-size:85%;color:#888">
													<code>{rule.client_mac}</code>
												</div>
											</td>
											<td>
												<div>
													<code>{`${rule.target_gw}:1883 -> ${rule.broker_ip}:1883`}</code>
												</div>
												<div style="font-size:85%;color:#888">
													<span>{_("Bridge MAC")}: </span>
													<code>{rule.bridge_mac}</code>
												</div>
											</td>
											<td>
												<div>{renderStateBadge(rule.state ?? undefined)}</div>
												{rule.binding_source || rule.evidence_source ? (
													<div style="font-size:85%;color:#888;margin-top:2px">
														<code>
															{[rule.binding_source, rule.evidence_source]
																.filter(Boolean)
																.join(" / ")}
														</code>
													</div>
												) : null}
											</td>
										</tr>
									);
								})}
							</tbody>
						</table>
					</div>
					<details open={rawRulesOpen} style="margin-top:8px">
						<summary style="cursor:pointer;user-select:none;font-size:85%;color:#666">
							{_("nftables redirect rules")}
						</summary>
						<pre style="white-space:pre-wrap;overflow-wrap:anywhere;font-size:80%;max-height:220px;overflow-y:auto;background:rgba(0,0,0,0.03);padding:8px;border-radius:4px;margin-top:6px">
							{`table bridge fttr_mqtt_redirect\n${rules.map((r) => `  ${r.bridge_rule}`).join("\n")}\n\ntable ip fttr_mqtt_redirect\n${rules.map((r) => `  ${r.ip_rule}`).join("\n")}`}
						</pre>
					</details>
				</div>
			) : null}
		</div>
	);
}

function renderAcsPathModeBadge(pathMode: string): HTMLElement {
	if (pathMode === "wildcard") {
		return <span class="fttr-badge fttr-badge-info">{_("Wildcard (any valid path)")}</span>;
	}
	if (pathMode === "exact") {
		return <span class="fttr-badge fttr-badge-success">{_("Exact path only")}</span>;
	}
	return <span class="fttr-badge fttr-badge-neutral">{_("Default only")}</span>;
}

function renderAcsScopeLabel(scope: string): string {
	if (scope === "management") return _("TR069 management (br-tr069)");
	if (scope === "both") return _("Both (fttrN + br-tr069)");
	return _("Bridge / LAN (fttrN port)");
}

function acsBridgeGlobalCard(
	ab: NonNullable<SyncStatus["acs_bridge"]>,
	devices: DeviceSync[],
	rawRulesOpen = false,
): HTMLElement {
	const rules = ab.rules ?? [];
	const bridgeLines = rules.flatMap((r) => r.bridge_rules ?? []);
	const ipLines = rules.flatMap((r) => r.ip_rules ?? []);
	const deviceNameFor = (rule: (typeof rules)[number]): string | null => {
		if (!rule.device && !rule.optical_sn) return null;
		const matched = devices.find(
			(d) => (rule.device && d.device === rule.device) || (rule.optical_sn && d.optical_sn === rule.optical_sn),
		);
		return matched?.name || rule.device || rule.optical_sn || null;
	};
	return (
		<div>
			<div style="display:flex;align-items:center;flex-wrap:wrap;gap:12px;margin-bottom:8px">
				<span>
					<span class="fttr-pill-label">{_("Switch")}:</span>{" "}
					<span class={`fttr-badge ${ab.enabled ? "fttr-badge-success" : "fttr-badge-neutral"}`}>
						{ab.enabled ? _("Enabled") : _("Disabled")}
					</span>
				</span>
				<span>
					<span class="fttr-pill-label">{_("State")}:</span> {renderStateBadge(ab.state)}
				</span>
				<span>
					<span class="fttr-pill-label">{_("LAN origin")}:</span>{" "}
					<span>{renderOriginLabel(ab.lan_origin)}</span>
				</span>
				<span>
					<span class="fttr-pill-label">{_("CWMP path matching")}:</span>{" "}
					{renderAcsPathModeBadge(ab.path_mode)}
				</span>
				<span>
					<span class="fttr-pill-label">{_("Management gateway (Option 3)")}:</span>{" "}
					<span class={`fttr-badge ${ab.management_gateway ? "fttr-badge-success" : "fttr-badge-neutral"}`}>
						{ab.management_gateway ? _("Enabled") : _("Disabled")}
					</span>
				</span>
				<span>
					<span class="fttr-pill-label">{_("Active rules")}:</span> <strong>{ab.active_rules}</strong>
				</span>
				{ab.lan_listen ? (
					<span>
						<span class="fttr-pill-label">{_("LAN ACS listener")}:</span> <code>{ab.lan_listen}</code>
					</span>
				) : null}
				{ab.management_listen ? (
					<span>
						<span class="fttr-pill-label">{_("Management ACS listener")}:</span>{" "}
						<code>{ab.management_listen}</code>
					</span>
				) : null}
			</div>
			{(ab.accepted_paths ?? []).length ? (
				<div style="font-size:85%;color:#666;margin-bottom:6px">
					<span class="fttr-pill-label">{_("Accepted CWMP POST paths")}:</span>{" "}
					<code>{ab.accepted_paths.join(", ")}</code>
				</div>
			) : null}
			{ab.error ? (
				<div class="alert-message danger" style="margin-top:6px;overflow-wrap:anywhere">
					{ab.error}
				</div>
			) : ab.reason ? (
				<div style="font-size:85%;color:#666;overflow-wrap:anywhere">{ab.reason}</div>
			) : null}
			{rules.length ? (
				<div style="margin-top:10px">
					<div class="table-wrapper">
						<table class="table" style="font-size:85%">
							<thead>
								<tr>
									<th>{_("Rule")}</th>
									<th>{_("Scope & FTTR ONUs")}</th>
									<th>{_("Original ACS target")}</th>
									<th>{_("CWMP path matching")}</th>
									<th>{_("Redirect ACS target")}</th>
									<th>{_("State")}</th>
								</tr>
							</thead>
							<tbody>
								{rules.map((rule) => {
									const devLabel = deviceNameFor(rule);
									const ifaces = rule.interfaces ?? [];
									return (
										<tr>
											<td>
												<strong>{rule.name || rule.id}</strong>
												{rule.name ? (
													<div style="font-size:85%;color:#888">
														<code>{rule.id}</code>
													</div>
												) : null}
											</td>
											<td>
												<div>{renderAcsScopeLabel(rule.scope)}</div>
												<div style="font-size:85%;color:#666;margin-top:2px">
													{devLabel ? (
														<span>
															{devLabel}
															{rule.optical_sn && rule.optical_sn !== devLabel
																? ` (${rule.optical_sn})`
																: ""}
														</span>
													) : (
														<span>{_("All online FTTR ONUs (fttrN / br-tr069)")}</span>
													)}
												</div>
												{ifaces.length ? (
													<div style="font-size:85%;color:#888;margin-top:2px">
														<code>{ifaces.join(", ")}</code>
													</div>
												) : null}
											</td>
											<td>
												<code>{`${rule.target_ip}:${rule.target_port}`}</code>
											</td>
											<td>
												{rule.path_mode === "wildcard" ? (
													<span class="fttr-badge fttr-badge-info">{_("Wildcard (*)")}</span>
												) : (
													<span>
														<span class="fttr-badge fttr-badge-success">{_("Exact")}</span>{" "}
														<code>{text(rule.path)}</code>
													</span>
												)}
											</td>
											<td>
												<code>{text(rule.acs_target)}</code>
											</td>
											<td>
												<div>{renderStateBadge(rule.state)}</div>
												{rule.reason ? (
													<div style="font-size:85%;color:#888;margin-top:2px">
														{rule.reason}
													</div>
												) : null}
											</td>
										</tr>
									);
								})}
							</tbody>
						</table>
					</div>
					{bridgeLines.length || ipLines.length ? (
						<details open={rawRulesOpen} style="margin-top:8px">
							<summary style="cursor:pointer;user-select:none;font-size:85%;color:#666">
								{_("nftables redirect rules")}
							</summary>
							<pre style="white-space:pre-wrap;overflow-wrap:anywhere;font-size:80%;max-height:220px;overflow-y:auto;background:rgba(0,0,0,0.03);padding:8px;border-radius:4px;margin-top:6px">
								{[
									bridgeLines.length
										? `table bridge fttr_acs_redirect\n${bridgeLines.map((l) => `  ${l}`).join("\n")}`
										: "",
									ipLines.length
										? `table ip fttr_acs_redirect\n${ipLines.map((l) => `  ${l}`).join("\n")}`
										: "",
								]
									.filter(Boolean)
									.join("\n\n")}
							</pre>
						</details>
					) : null}
				</div>
			) : null}
		</div>
	);
}

function bootstrapCard(
	bootstrap: AcsBootstrap | undefined,
	applyManagement: () => Promise<void>,
	managementApplyDisabled: boolean,
): HTMLElement | null {
	if (!bootstrap) return null;
	if (!("inflight" in bootstrap)) {
		return (
			<div class="fttr-card">
				<h4>{_("ACS bootstrap")}</h4>
				{renderStateBadge(bootstrap.state)}
				<p>{bootstrap.reason}</p>
			</div>
		);
	}
	return (
		<div style="margin-top:1.2em">
			<div style="display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:8px;margin-bottom:0.5em">
				<h4 style="margin:0">{_("ACS bootstrap")}</h4>
				<div style="display:flex;align-items:center;gap:6px">
					{renderStateBadge(bootstrap.state)}
					{bootstrap.inflight ? (
						<span class="fttr-badge fttr-badge-info">{_("Command in progress")}</span>
					) : null}
				</div>
			</div>

			<div class="fttr-card">
				<div class="fttr-grid-3">
					<div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Method")}</span>
							<code>{text(bootstrap.method)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Attempts")}</span>
							<span>{text(bootstrap.attempts)}</span>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Identity source")}</span>
							<span>{text(bootstrap.binding_source)}</span>
						</div>
					</div>
					<div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Management VLAN")}</span>
							<span>
								{bootstrap.desired?.vlan !== undefined
									? `VLAN ${bootstrap.desired.vlan} (Prio ${bootstrap.desired.priority ?? 0})`
									: "—"}
							</span>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("ACS URL")}</span>
							<code style="font-size:80%">{text(bootstrap.desired?.acs_url)}</code>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Local ACS listener")}</span>
							<code style="font-size:80%">
								{bootstrap.listener?.listen
									? `${bootstrap.listener.listen}${bootstrap.listener.path || ""}`
									: "—"}
							</code>
						</div>
					</div>
					<div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Last telemetry")}</span>
							<span style="font-size:85%">{date(bootstrap.mqtt_last_seen)}</span>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Last Inform")}</span>
							<span style="font-size:85%">{date(bootstrap.last_inform)}</span>
						</div>
						<div class="fttr-kv-row">
							<span class="fttr-kv-label">{_("Settings verified")}</span>
							<span style="font-size:85%">{date(bootstrap.settings_verified_at)}</span>
						</div>
					</div>
				</div>

				{bootstrap.mqtt_target ? (
					<div style="font-size:85%;color:#666;margin-top:6px;border-top:1px dashed rgba(127,140,141,0.15);padding-top:6px">
						<span style="color:#888">{_("MQTT target")}:</span> <code>{bootstrap.mqtt_target}</code>
					</div>
				) : null}

				{bootstrap.reason ? (
					<div style="font-size:85%;color:#d35400;margin-top:6px;overflow-wrap:anywhere">
						{bootstrap.reason}
					</div>
				) : null}

				{bootstrap.state === "awaiting_apply" ? (
					<div style="margin-top:10px;padding:8px;background:rgba(243,156,18,0.1);border-radius:4px;border:1px solid rgba(243,156,18,0.3)">
						<button
							type="button"
							class="cbi-button cbi-button-positive"
							disabled={managementApplyDisabled}
							onclick={applyManagement}
						>
							{_("Authorize and apply management settings")}
						</button>{" "}
						<span style="font-size:85%;color:#666">
							{_(
								"Authorizes recovery of the child ACS settings after management drift or service restart. Business synchronization uses its own transport readiness.",
							)}
						</span>
					</div>
				) : null}
			</div>

			{[
				bootstrap.last_error,
				bootstrap.link_identity_error,
				bootstrap.persistence_error,
				bootstrap.listener?.error,
				bootstrap.endpoint_notice,
			]
				.filter(Boolean)
				.map((message) => (
					<div class="alert-message warning" style="overflow-wrap:anywhere;margin-top:8px">
						{message}
					</div>
				))}

			{bootstrap.manual_steps?.length ? (
				<details style="margin-top:8px">
					<summary style="cursor:pointer;user-select:none;font-weight:600">
						{_("Management setup / reachability guidance")}
					</summary>
					<div style="padding:6px 0">
						{bootstrap.manual_steps.map((step, index) => (
							<p style="margin:4px 0;font-size:90%">
								{index + 1}. {step}
							</p>
						))}
					</div>
				</details>
			) : null}
		</div>
	);
}

function deviceCard(
	device: DeviceSync,
	opened: boolean,
	reset: (device: DeviceSync) => Promise<void>,
	applyDevice: (device: DeviceSync) => Promise<void>,
	showMib: (device: DeviceSync) => Promise<void>,
	applyManagement: () => Promise<void>,
	managementApplyDisabled: boolean,
	provisioningEnabled: boolean,
	busy: boolean,
): HTMLElement {
	const op = device.provisioning;
	const businessEnabled = device.provisioning_adapter !== "none";
	const operationActive = !["completed", "not_started", "interrupted", "disabled"].includes(op.state);
	const lifecycle = [
		...Object.entries(op.wan_lifecycle ?? {}).map(([id, item]) => ({
			...item,
			id: `WAN ${id}`,
			kind: "wan_activation",
			service_type: "wan",
		})),
		...Object.entries(op.wifi_lifecycle ?? {}).map(([id, item]) => ({
			...item,
			id: `WLAN ${id}`,
			kind: "ssid",
			service_type: "wifi",
		})),
	];
	const recovery: Array<[string, HTMLElement | string]> = [];
	if (op.phase) recovery.push([_("Phase"), text(op.phase)]);
	if (op.outcome) recovery.push([_("Outcome"), renderStateBadge(op.outcome)]);
	if (op.recovery_state) recovery.push([_("Recovery"), renderStateBadge(op.recovery_state)]);
	if (op.error_stage) recovery.push([_("Failed stage"), text(op.error_stage)]);
	if (op.manual_action) recovery.push([_("Manual action"), text(op.manual_action)]);
	if (op.publication_state) recovery.push([_("Publication"), renderStateBadge(op.publication_state)]);
	if (op.remote_execution_state) {
		recovery.push([_("Remote execution"), renderStateBadge(op.remote_execution_state)]);
	}
	if (op.automatic_write_admission) {
		recovery.push([_("Automatic writes"), text(op.automatic_write_admission)]);
	}
	const writeFlags: Array<[string, boolean | undefined]> = [
		[_("Write attempted"), op.write_attempted],
		[_("Write verified"), op.write_verified],
		[_("Readback verified"), op.readback_verified],
		[_("Terminal reply"), op.terminal_received],
	];
	for (const [label, value] of writeFlags) {
		if (value != null) recovery.push([label, value ? _("Yes") : _("No")]);
	}
	if (op.affected_items?.length) {
		recovery.push([_("Affected items"), op.affected_items.join(", ")]);
	}
	if (op.last_verified_at) recovery.push([_("Last verified"), date(op.last_verified_at)]);
	if (op.verified_revision) recovery.push([_("Verified revision"), op.verified_revision]);

	const confirmReset = () => {
		const label = device.name || device.optical_sn;
		L.ui.showModal(
			_("Reset synchronization state"),
			<div>
				{[
					<p>{_("Are you sure you want to reset the synchronization state for %s?").format(label)}</p>,
					<p>
						{_(
							"Clear old tasks and managed-object records after a device factory reset. The next preview or apply reads the device again.",
						)}
					</p>,
					<div class="right">
						<button type="button" class="cbi-button" onclick={() => L.ui.hideModal()}>
							{_("Cancel")}
						</button>{" "}
						<button
							type="button"
							class="cbi-button cbi-button-negative"
							onclick={() => {
								L.ui.hideModal();
								return reset(device);
							}}
						>
							{_("Confirm")}
						</button>
					</div>,
				]}
			</div>,
		);
	};

	return (
		<div class="cbi-section fttr-device-card">
			<div class="fttr-card-header">
				<div class="fttr-card-title-group">
					<h3 style="margin:0">{device.name || device.optical_sn}</h3>
					<div class="fttr-card-meta-tags">
						{device.group_name ? (
							<span class="fttr-badge fttr-badge-neutral" title={_("Group")}>
								{device.group_name}
							</span>
						) : null}
						{device.template_name ? (
							<span class="fttr-badge fttr-badge-neutral" title={_("Template")}>
								{device.template_name}
							</span>
						) : null}
						<span class="fttr-badge fttr-badge-neutral" title={_("OMCI adapter")}>
							OMCI: {device.omci_adapter}
						</span>
						<span class="fttr-badge fttr-badge-neutral" title={_("ACS bootstrap")}>
							ACS bootstrap: {device.bootstrap_adapter}
						</span>
						<span class="fttr-badge fttr-badge-neutral" title={_("Business provisioning")}>
							Provisioning: {device.provisioning_adapter}
						</span>
					</div>
				</div>
				{L.hasViewPermission() ? (
					<div class="fttr-card-actions">
						<button type="button" class="cbi-button cbi-button-action" onclick={() => showMib(device)}>
							{_("View OMCI / MIB details")}
						</button>
						<button
							type="button"
							class="cbi-button cbi-button-positive"
							disabled={busy || operationActive || !provisioningEnabled || !businessEnabled}
							title={
								!provisioningEnabled || !businessEnabled
									? _("Provisioning is disabled")
									: operationActive
										? _("This device already has an active synchronization operation")
										: _("Start configuration delivery for this device")
							}
							onclick={() => applyDevice(device)}
						>
							{_("Sync now")}
						</button>
						<button
							type="button"
							class="cbi-button cbi-button-positive"
							disabled={busy}
							title={_(
								"Clear old tasks and managed-object records after a device factory reset. The next preview or apply reads the device again.",
							)}
							onclick={confirmReset}
						>
							{_("Reset synchronization state")}
						</button>
					</div>
				) : null}
			</div>

			<section class="fttr-device-status-strip" aria-label={_("Transport observations")}>
				<div class="fttr-status-pill-group">
					<span>
						<span class="fttr-pill-label">CWMP:</span>{" "}
						{renderStateBadge(
							device.management?.state,
							device.management?.state !== "disabled" && device.management?.last_inform
								? `${_("Last Inform: %s").format(date(device.management.last_inform))}${
										device.management.age_seconds != null
											? ` (${formatAge(device.management.age_seconds)})`
											: ""
									}`
								: undefined,
						)}
					</span>
					<span>
						<span class="fttr-pill-label">MQTT:</span> {renderStateBadge(device.mqtt?.state)}
					</span>
				</div>
				{renderAcsWake(device.management?.acs_wake)}
			</section>

			<section aria-label={_("ACS bootstrap")}>
				{bootstrapCard(device.acs_bootstrap, applyManagement, managementApplyDisabled)}
				{device.bootstrap_adapter === "omci-acs" ? (
					<p>
						{_("OMCI ACS association")}: {renderStateBadge(device.omci_management?.state)}{" "}
						{device.omci_management?.reason}
					</p>
				) : null}
			</section>

			<section aria-label={_("Business provisioning")}>
				<h4 style="margin-top:1.2em">{_("Business provisioning")}</h4>
				<div class="fttr-device-status-strip">
					<div class="fttr-status-pill-group">
						<span>
							<span class="fttr-pill-label">{_("Synchronization")}:</span> {renderStateBadge(op.state)}
						</span>
						<span>
							<span class="fttr-pill-label">Wi-Fi:</span> {renderStateBadge(device.wifi_sync)}
						</span>
					</div>
					<div class="fttr-status-op-info">
						<span>
							{_("Operation")}: <strong>{text(op.operation_id)}</strong> ({text(op.mode)})
						</span>
						<span>·</span>
						<span>
							{_("Started")}: {date(op.started_at)}
						</span>
						<span>·</span>
						<span>
							{_("Revision")}: <code>{text(op.revision)}</code>
						</span>
						{op.attempts ? (
							<>
								<span>·</span>
								<span style="color:#e67e22">
									{_("Attempts")}: <strong>{op.attempts}</strong>
								</span>
							</>
						) : null}
						{op.next_retry_at && op.next_retry_at > Math.floor(Date.now() / 1000) ? (
							<>
								<span>·</span>
								<span style="color:#d35400">
									{_("Next self-healing retry in %d seconds").format(
										op.next_retry_at - Math.floor(Date.now() / 1000),
									)}
								</span>
							</>
						) : null}
					</div>
				</div>

				{op.reconcile_reason ? (
					<div class="alert-message info" style="margin:8px 0;font-size:85%">
						{op.reconcile_reason}
					</div>
				) : null}

				{recovery.length ? (
					<div class="fttr-card" style="margin:8px 0">
						<div style="display:flex;flex-wrap:wrap;gap:12px;font-size:90%">
							{recovery.map(([label, value]) => (
								<span>
									<span style="color:#888">{label}:</span> {value}
								</span>
							))}
						</div>
					</div>
				) : null}

				{itemTable(op.items ?? [])}

				{op.cwmp_contract ? (
					<div style="margin-top:1.2em">
						<h4 style="margin-bottom:0.5em">{_("CWMP contract")}</h4>
						<div class="fttr-card">
							<div style="display:flex;justify-content:space-between;flex-wrap:wrap;gap:8px;margin-bottom:8px">
								<div>
									<span>{text(op.cwmp_contract.requested)}</span> →{" "}
									<code>{text(op.cwmp_contract.contract)}</code>
								</div>
								<div>{renderStateBadge(op.cwmp_contract.state)}</div>
							</div>
							<div style="display:flex;flex-wrap:wrap;gap:12px;margin-bottom:6px;font-size:90%">
								<span>
									<span style="color:#888">WAN:</span>{" "}
									{renderStateBadge(op.cwmp_contract.capabilities?.wan)}
								</span>
								<span>
									<span style="color:#888">WLAN:</span>{" "}
									{renderStateBadge(op.cwmp_contract.capabilities?.wlan)}
								</span>
								<span>
									<span style="color:#888">{_("Bindings")}:</span>{" "}
									{renderStateBadge(op.cwmp_contract.capabilities?.binding)}
								</span>
								<span>
									<span style="color:#888">{_("Cache")}:</span>{" "}
									<span class="fttr-badge fttr-badge-info" style="font-size:80%">
										{op.cwmp_contract.cache_hit ? _("Matched") : _("Fresh discovery")}
									</span>
								</span>
							</div>
							{op.cwmp_contract.schema ? (
								<div style="font-size:85%;color:#666">
									{_("Schema")}: <code>{op.cwmp_contract.schema}</code>
								</div>
							) : null}
							{op.cwmp_contract.reason ? (
								<div style="font-size:85%;margin-top:4px;color:#e67e22">{op.cwmp_contract.reason}</div>
							) : null}
						</div>
					</div>
				) : null}

				{lifecycle.length ? (
					<div style="margin-top:1.2em">
						<h4 style="margin-bottom:0.5em">{_("WAN / WLAN lifecycle results")}</h4>
						{itemTable(lifecycle)}
					</div>
				) : null}

				<details data-device={device.device} open={opened} style="margin-top:1em">
					<summary style="cursor:pointer;user-select:none;font-weight:600">
						{_("Managed objects and lifecycle intent")}
					</summary>
					<div style="padding:8px 0">
						<div style="display:flex;gap:16px;flex-wrap:wrap;font-size:90%;margin-bottom:6px">
							<span>
								<span style="color:#888">{_("Wi-Fi cleanup policy")}:</span> {text(op.wifi_cleanup)}
							</span>
							<span>
								<span style="color:#888">{_("Wi-Fi stage")}:</span> {text(op.wifi_stage)}
							</span>
						</div>
						<pre style="white-space:pre-wrap;overflow-wrap:anywhere;font-size:85%;background:rgba(0,0,0,0.03);padding:8px;border-radius:4px;max-height:240px;overflow-y:auto">
							{JSON.stringify(
								{ wan_objects: op.wan_objects ?? {}, wifi_objects: op.wifi_objects ?? {} },
								null,
								2,
							)}
						</pre>
					</div>
				</details>
			</section>

			{device.mqtt_bridge ? (
				<section aria-label={_("Bridge-mode MQTT access")}>{mqttBridgeDeviceCard(device.mqtt_bridge)}</section>
			) : null}
		</div>
	);
}

const main = L.view.extend({
	async load(): Promise<[SyncStatus, ConfigCheck]> {
		await requirePage("sync");
		return Promise.all([getSync(), checkConfig()]);
	},
	render([initial, initialCheck]: [SyncStatus, ConfigCheck]): HTMLElement {
		const heading = <div />;
		const error = <p class="alert-message warning" hidden aria-live="polite" />;
		const result = <div class="fttr-sync-result" aria-live="polite" style="margin:10px 0" />;
		const target = (
			<select class="cbi-input-select">
				<option value="all">{_("All devices")}</option>
				{(initial.devices ?? [])
					.filter((d) => d.provisioning_adapter !== "none")
					.map((d) => (
						<option value={d.device}>{d.name || d.device}</option>
					))}
			</select>
		) as HTMLSelectElement;
		const content = <div />;
		const managementContent = <div />;
		const mqttBridgeContent = <div />;
		const acsBridgeContent = <div />;
		let current = initial;
		let committed = initialCheck;
		let busy = false;
		let refreshing = false;
		const buttons: HTMLButtonElement[] = [];

		const reset = async (device: DeviceSync) => {
			if (busy) return;
			busy = true;
			update(current);
			try {
				await sync("reset_state", device.device);
				result.replaceChildren(
					<div class="alert-message info">
						{_(
							"Synchronization state reset for %s. Preview differences to read the current device state.",
						).format(device.name || device.optical_sn)}
					</div>,
				);
				update(await getSync());
			} catch (failure) {
				result.replaceChildren(<div class="alert-message danger">{String(failure)}</div>);
			} finally {
				busy = false;
				update(current);
			}
		};

		const applyDevice = async (device: DeviceSync) => {
			if (busy) return;
			busy = true;
			update(current);
			try {
				const reply = await sync("apply", device.device);
				const operationIds = "operation_ids" in reply ? reply.operation_ids.join(", ") : "—";
				result.replaceChildren(
					<div class="alert-message info">
						{_("Configuration delivery started for %s. Operation IDs: %s").format(
							device.name || device.optical_sn,
							operationIds || "—",
						)}
					</div>,
				);
				update(await getSync());
			} catch (failure) {
				result.replaceChildren(<div class="alert-message danger">{String(failure)}</div>);
			} finally {
				busy = false;
				update(current);
			}
		};

		const showMib = async (device: DeviceSync) => {
			try {
				const status = await getStatus();
				const onu = status.sub_gateways.find((item) => item.serial_number === device.optical_sn);
				if (!onu) throw new Error(_("Device is offline or no longer registered; refresh status and retry."));
				showOnuDetails(onu, "mib");
			} catch (failure) {
				result.replaceChildren(<div class="alert-message danger">{String(failure)}</div>);
			}
		};

		const run = async (action: SyncAction) => {
			if (busy) return;
			busy = true;
			for (const button of buttons) button.disabled = true;
			update(current);
			try {
				const reply = await sync(action, target.value);
				const msg = action.startsWith("management_")
					? _("Management operation started; status is refreshed below.")
					: _("Started: %s").format("operation_ids" in reply ? reply.operation_ids.join(", ") : "—");
				result.replaceChildren(<div class="alert-message info">{msg}</div>);
				update(await getSync());
			} catch (failure) {
				result.replaceChildren(<div class="alert-message danger">{String(failure)}</div>);
			} finally {
				busy = false;
				update(current);
			}
		};

		const plan = (
			<button type="button" class="cbi-button cbi-button-action" onclick={() => run("plan")}>
				{_("Preview differences (read-only)")}
			</button>
		) as HTMLButtonElement;
		const apply = (
			<button type="button" class="cbi-button cbi-button-positive" onclick={() => run("apply")}>
				{_("Apply differences")}
			</button>
		) as HTMLButtonElement;
		const reconcile = (
			<button
				type="button"
				class="cbi-button cbi-button-action"
				title={_("Read current device parameters and auto-verify matching settings without writing to device")}
				onclick={() => run("reconcile")}
			>
				{_("Reconcile (read-only)")}
			</button>
		) as HTMLButtonElement;
		const retry = (
			<button
				type="button"
				class="cbi-button cbi-button-positive"
				title={_("Clear backoff delays and retry safe difference synchronization")}
				onclick={() => run("retry")}
			>
				{_("Self-heal / retry")}
			</button>
		) as HTMLButtonElement;
		buttons.push(plan, apply, reconcile, retry);

		const managementPlan = (
			<button type="button" class="cbi-button cbi-button-action" onclick={() => run("management_plan")}>
				{_("Check management differences (read-only)")}
			</button>
		) as HTMLButtonElement;
		const managementApply = (
			<button type="button" class="cbi-button cbi-button-positive" onclick={() => run("management_apply")}>
				{_("Apply management configuration")}
			</button>
		) as HTMLButtonElement;
		buttons.push(managementPlan, managementApply);

		const managementPanel = (
			<div class="cbi-section">
				<h3>{_("Isolated TR069 management network")}</h3>
				{managementContent}
				<p style="margin-top:10px">
					{managementPlan} {managementApply}
				</p>
			</div>
		);

		const mqttBridgePanel = (
			<div class="cbi-section">
				<h3>{_("Bridge-mode MQTT access")}</h3>
				{mqttBridgeContent}
			</div>
		);

		const acsBridgePanel = (
			<div class="cbi-section">
				<h3>{_("Arbitrary-IP ACS hijack & redirect")}</h3>
				{acsBridgeContent}
			</div>
		);

		const manual = (
			<div class="cbi-section">
				<h3>{_("Manual synchronization")}</h3>
				<div style="display:flex;align-items:center;flex-wrap:wrap;gap:12px">
					{/* biome-ignore lint/a11y/noLabelWithoutControl: The select node is inserted inside this label. */}
					<label style="display:flex;align-items:center;gap:8px">
						<span>{_("Target")}:</span>
						{target}
					</label>
					<div style="display:flex;gap:8px;flex-wrap:wrap">
						{plan}
						{apply}
						{reconcile}
						{retry}
					</div>
				</div>
			</div>
		);

		const root = (
			<div class="cbi-map fttr-sync">
				<ViewStyle styles={[tokensCss, badgeCss, syncCss]} />
				<h2>{_("FTTR synchronization")}</h2>
				{heading}
				{error}
				{mqttBridgePanel}
				{acsBridgePanel}
				{managementPanel}
				{manual}
				{result}
				{content}
			</div>
		);

		function update(status: SyncStatus): void {
			current = status;
			heading.replaceChildren(
				<div
					data-provisioning-summary="true"
					style="display:flex;align-items:center;flex-wrap:wrap;gap:0.75em;margin-top:.25em;margin-bottom:1.2em;font-size:92%"
				>
					<span>
						<strong style="margin-right:.4em">{_("Provisioning")}:</strong>
						<span class={`fttr-badge ${status.enabled ? "fttr-badge-success" : "fttr-badge-neutral"}`}>
							{status.enabled ? _("Enabled") : _("Disabled")}
						</span>
					</span>
					<span>
						<span style="color:#888;margin-right:.3em">{_("Mode")}:</span>
						<span class="fttr-badge fttr-badge-info">{text(status.mode)}</span>
					</span>
					<span>
						<span style="color:#888;margin-right:.3em">{_("Revision")}:</span>
						<code>{text(status.revision)}</code>
					</span>
					{status.config_load ? (
						<span>
							{status.config_load.state === "waiting"
								? _("Saved; waiting to load automatically")
								: _("Configuration loaded; device synchronization is tracked below")}
							{status.config_load.state === "waiting" ? (
								<span>
									{" "}
									<code>{status.config_load.requested_revision}</code>
									{status.config_load.blocking_operations.map((op) => (
										<span style="margin-left:.5em">
											{`${op.device} #${op.operation_id}: ${text(op.state)} (${formatAge(Math.max(0, Date.now() / 1000 - op.started_at))})`}
										</span>
									))}
									{status.config_load.reset_pending ? _("Waiting for device reset recovery") : null}
								</span>
							) : null}
						</span>
					) : null}
					{(status.triggers ?? []).length ? (
						<span>
							<span style="color:#888;margin-right:.3em">{_("Triggers")}:</span>
							<code>{(status.triggers ?? []).join(", ")}</code>
						</span>
					) : null}
					{status.interval_minutes ? (
						<span>
							<span style="color:#888;margin-right:.3em">{_("Interval (minutes)")}:</span>
							<span>{status.interval_minutes}</span>
						</span>
					) : null}
				</div>,
			);

			const messages = [
				status.error,
				status.config_error,
				"error" in committed
					? _("Committed configuration is invalid: %s").format(committed.error)
					: committed.revision &&
							committed.revision !== status.revision &&
							!(
								status.config_load?.state === "waiting" &&
								status.config_load.requested_revision === committed.revision
							)
						? _(
								"Committed configuration has not been requested for loading. Apply the configuration to load it.",
							)
						: "",
			].filter(Boolean);
			error.hidden = !messages.length;
			error.textContent = messages.join(" — ");

			const businessDevices = (status.devices ?? []).filter((d) => d.provisioning_adapter !== "none");
			const names = [
				"all",
				...Array.from(new Set(businessDevices.map((d) => d.group).filter(Boolean))).map((g) => `group:${g}`),
				...businessDevices.map((d) => d.device),
			];
			if (
				Array.from(target.options)
					.map((o) => o.value)
					.join("\n") !== names.join("\n")
			) {
				const selected = target.value;
				target.replaceChildren(
					...names.map((name) => (
						<option value={name}>
							{name === "all"
								? _("All devices")
								: name.startsWith("group:")
									? (status.devices ?? []).find((d) => `group:${d.group}` === name)?.group_name ||
										name
									: (status.devices ?? []).find((d) => d.device === name)?.name || name}
						</option>
					)),
				);
				target.value = names.includes(selected) ? selected : "all";
			}

			manual.hidden = status.mode !== "manual" || !L.hasViewPermission();
			const active = businessDevices
				.filter(
					(d) => target.value === "all" || d.device === target.value || `group:${d.group}` === target.value,
				)
				.some(
					(d) =>
						!["completed", "not_started", "interrupted", "disabled"].includes(
							d.provisioning.state ?? "not_started",
						),
				);
			plan.disabled =
				busy ||
				active ||
				status.config_load?.state === "waiting" ||
				"error" in committed ||
				(!!committed.revision && committed.revision !== status.revision) ||
				!businessDevices.length;
			apply.disabled = plan.disabled || !status.enabled;

			const mb = status.mqtt_bridge;
			mqttBridgePanel.hidden = !mb;
			if (mb) {
				const rawRulesOpen = Boolean(mqttBridgeContent.querySelector("details[open]"));
				mqttBridgeContent.replaceChildren(mqttBridgeGlobalCard(mb, status.devices ?? [], rawRulesOpen));
			}

			const ab = status.acs_bridge;
			acsBridgePanel.hidden = !ab;
			if (ab) {
				const rawRulesOpen = Boolean(acsBridgeContent.querySelector("details[open]"));
				acsBridgeContent.replaceChildren(acsBridgeGlobalCard(ab, status.devices ?? [], rawRulesOpen));
			}

			const host = status.management_network;
			managementPlan.disabled =
				busy ||
				status.config_load?.state === "waiting" ||
				!!host?.inflight ||
				"error" in committed ||
				!L.hasViewPermission();
			managementApply.disabled = managementPlan.disabled;

			const configuration = host.desired ?? host.applied;
			const planChanges = host?.plan ?? [];
			const isSync =
				Boolean(host?.applied_version) &&
				Boolean(host?.desired_version) &&
				host?.applied_version === host?.desired_version;

			managementContent.replaceChildren(
				<div>
					<div style="display:flex;align-items:center;flex-wrap:wrap;gap:12px;margin-bottom:10px">
						<span>
							<span class="fttr-pill-label">{_("State")}:</span> {renderStateBadge(host?.state)}
						</span>
						<span>
							<span class="fttr-pill-label">{_("Desired version")}:</span>{" "}
							<code>{text(host?.desired_version)}</code>
						</span>
						<span>
							<span class="fttr-pill-label">{_("Applied version")}:</span>{" "}
							<code>{text(host?.applied_version)}</code>
						</span>
						{host?.desired_version || host?.applied_version ? (
							<span>
								{isSync ? (
									<span class="fttr-badge fttr-badge-success">{_("Synchronized")}</span>
								) : (
									<span class="fttr-badge fttr-badge-warning">{_("Pending apply")}</span>
								)}
							</span>
						) : null}
						{host?.next_retry_at ? (
							<span>
								<span class="fttr-pill-label">{_("Next retry")}:</span> {date(host.next_retry_at)}
							</span>
						) : null}
					</div>

					<div class="fttr-grid-3">
						<div class="fttr-card">
							<div class="fttr-kv-row">
								<span class="fttr-kv-label">{_("Management interface")}</span>
								<strong>—</strong>
							</div>
							<div class="fttr-kv-row">
								<span class="fttr-kv-label">{_("Management VLAN")}</span>
								<span>
									VLAN {text(configuration?.vlan.join(", "))} (Prio {text(configuration?.priority)})
								</span>
							</div>
						</div>
						<div class="fttr-card">
							<div class="fttr-kv-row">
								<span class="fttr-kv-label">{_("Service IP / Netmask")}</span>
								<code>{text(configuration?.address)}</code>
							</div>
							<div class="fttr-kv-row">
								<span class="fttr-kv-label">{_("DHCP service")}</span>
								<span>
									{configuration === null ? (
										"—"
									) : configuration.dhcp_enabled ? (
										<span class="fttr-badge fttr-badge-success">{_("Enabled")}</span>
									) : (
										<span class="fttr-badge fttr-badge-neutral">{_("Disabled")}</span>
									)}
								</span>
							</div>
						</div>
						<div class="fttr-card">
							<div class="fttr-kv-row">
								<span class="fttr-kv-label">{_("ACS URL")}</span>
								<code style="font-size:80%">{text(configuration?.acs_url)}</code>
							</div>
							<div class="fttr-kv-row">
								<span class="fttr-kv-label">{_("Mode")}</span>
								<span>{text(configuration?.mode)}</span>
							</div>
						</div>
					</div>

					{planChanges.length ? (
						<div style="margin-top:10px">
							<h5 style="margin-bottom:4px;font-size:90%">{_("Pending configuration changes")}</h5>
							<div class="table-wrapper">
								<table class="table" style="font-size:85%">
									<thead>
										<tr>
											<th>{_("Operation")}</th>
											<th>{_("Configuration item")}</th>
											<th>{_("Reason / desired changes")}</th>
										</tr>
									</thead>
									<tbody>
										{planChanges.map((p) => (
											<tr>
												<td>
													<span class="fttr-badge fttr-badge-info">{p.operation}</span>
												</td>
												<td>
													<code>{p.key}</code>
												</td>
												<td>
													<code>{(p.value ?? []).join(", ")}</code>
												</td>
											</tr>
										))}
									</tbody>
								</table>
							</div>
						</div>
					) : null}

					{host?.error ? (
						<div class="alert-message warning" style="margin-top:8px">
							{host.error}
						</div>
					) : null}

					<p style="font-size:85%;color:#888;margin-top:8px;margin-bottom:8px">
						{_(
							"Saving in manual mode does not create interfaces, change firewall rules or configure child devices. Apply explicitly to authorize the current management configuration.",
						)}
					</p>

					<details style="margin-top:6px;margin-bottom:10px">
						<summary style="cursor:pointer;user-select:none;font-size:85%;color:#666">
							{_("Advanced diagnostics / Raw configuration (JSON)")}
						</summary>
						<pre style="white-space:pre-wrap;overflow-wrap:anywhere;font-size:80%;max-height:200px;overflow-y:auto;background:rgba(0,0,0,0.03);padding:8px;border-radius:4px">
							{JSON.stringify(
								{ desired: host?.desired, applied: host?.applied, plan: host?.plan ?? [] },
								null,
								2,
							)}
						</pre>
					</details>
				</div>,
			);

			const opened = new Set(
				Array.from(content.querySelectorAll("details[open]")).map((d) => d.getAttribute("data-device")),
			);
			const restore = capturePanelState(content);
			content.replaceChildren(
				...(status.devices ?? []).map((d) =>
					deviceCard(
						d,
						opened.has(d.device),
						reset,
						applyDevice,
						showMib,
						() => run("management_apply"),
						managementApply.disabled,
						status.enabled,
						busy,
					),
				),
			);
			restore();
		}

		target.addEventListener("change", () => update(current));
		update(initial);

		L.Poll.add(async () => {
			if (!root.isConnected || isPageHidden() || refreshing) return;
			refreshing = true;
			try {
				const [status, check] = await Promise.all([getSync(), checkConfig()]);
				committed = check;
				update(status);
			} catch (failure) {
				error.hidden = false;
				error.textContent = _("Status refresh failed: %s").format(String(failure));
			} finally {
				refreshing = false;
			}
		}, 5);

		return root;
	},
	handleSave: null,
	handleSaveApply: null,
	handleReset: null,
});

export { acsBridgeGlobalCard, deviceCard, main, mqttBridgeGlobalCard };
