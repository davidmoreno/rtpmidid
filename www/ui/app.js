const list = document.querySelector('#device-list');
const title = document.querySelector('#title');
const subtitle = document.querySelector('#subtitle');
const statusLine = document.querySelector('#status-line');
const panelTitle = document.querySelector('#panel-title');
const raw = document.querySelector('#raw-json');
const jsonToggle = document.querySelector('#json-toggle');
const versionLabel = document.querySelector('#version');
const apiDocsLink = document.querySelector('#api-docs-link');
const manualImportForm = document.querySelector('#manual-import-form');
const manualImportAddress = document.querySelector('#manual-import-address');
const alsaModal = document.querySelector('#alsa-modal');
const alsaModalDevice = document.querySelector('#alsa-modal-device');
const alsaModalClose = document.querySelector('#alsa-modal-close');
const alsaModalStatus = document.querySelector('#alsa-modal-status');
const alsaPorts = document.querySelector('#alsa-ports');
let errorPanel = document.querySelector('#error-panel');
let errorStatus = document.querySelector('#error-status');
let errorDetail = document.querySelector('#error-detail');
let errorDismiss = document.querySelector('#error-dismiss');
if (!errorPanel) {
  errorPanel = document.createElement('section');
  errorPanel.id = 'error-panel';
  errorPanel.className = 'error-panel';
  errorPanel.setAttribute('role', 'alert');
  errorPanel.hidden = true;
  const head = document.createElement('div');
  head.className = 'error-head';
  errorStatus = document.createElement('div');
  errorStatus.id = 'error-status';
  errorStatus.className = 'error-status';
  errorDismiss = document.createElement('button');
  errorDismiss.id = 'error-dismiss';
  errorDismiss.className = 'error-dismiss';
  errorDismiss.type = 'button';
  errorDismiss.textContent = 'DISMISS';
  errorDetail = document.createElement('div');
  errorDetail.id = 'error-detail';
  errorDetail.className = 'error-detail';
  head.appendChild(errorStatus);
  head.appendChild(errorDismiss);
  errorPanel.appendChild(head);
  errorPanel.appendChild(errorDetail);
  document.body.appendChild(errorPanel);
}
let tab = 'export';
let devices = [];
let errorSource = null;
let alsaSource = null;
let alsaListing = null;
let alsaBusy = false;

function escapeHtml(value) {
  return String(value ?? '').replace(/[&<>"']/g, (c) => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#039;'
  }[c]));
}

function copyableText(value) {
  const text = String(value ?? '');
  return `<button type="button" class="copy-button" data-copy="${escapeHtml(text)}" title="Copy to clipboard">${escapeHtml(text)}</button>`;
}

async function copyToClipboard(text) {
  if (navigator.clipboard && navigator.clipboard.writeText) {
    try {
      await navigator.clipboard.writeText(text);
      return true;
    } catch (_) {
      // Fall through to the selection-based fallback.
    }
  }
  const area = document.createElement('textarea');
  area.value = text;
  area.setAttribute('readonly', '');
  area.style.position = 'fixed';
  area.style.opacity = '0';
  document.body.appendChild(area);
  area.select();
  let copied = false;
  try {
    copied = document.execCommand('copy');
  } catch (_) {
    copied = false;
  }
  area.remove();
  return copied;
}

async function runCopy(button) {
  const text = button.dataset.copy || '';
  if (!text)
    return;
  const copied = await copyToClipboard(text);
  if (copied) {
    clearError();
    statusLine.classList.remove('error');
    statusLine.textContent = `COPIED ${text}`;
  } else {
    statusLine.classList.add('error');
    statusLine.textContent = `ERROR: COULD NOT COPY ${text}`;
  }
}

function statusLabel(status, statusText) {
  if (status === 401) return 'AUTHENTICATION REQUIRED';
  if (status === 403) return 'ACCESS DENIED';
  if (status === 404) return 'NOT FOUND';
  if (status === 500) return 'SERVER ERROR';
  if (status === 503) return 'CONTROL UNAVAILABLE';
  if (status === 504) return 'CONTROL TIMEOUT';
  const label = (statusText || 'REQUEST FAILED').toUpperCase();
  return label || ('HTTP ' + status);
}

function makeUiError(status, statusText, context, detail, isNetwork = false) {
  const error = new Error(detail || statusText || 'Request failed');
  error.status = status;
  error.statusText = statusText;
  error.context = context;
  error.detail = detail;
  error.isNetwork = isNetwork;
  return error;
}

async function requestJson(url, options, context) {
  let response;
  try {
    response = await fetch(url, options);
  } catch (error) {
    throw makeUiError('NETWORK', 'NETWORK ERROR', context,
                      error.message || 'Request failed', true);
  }
  const text = await response.text();
  let data = null;
  try {
    data = text ? JSON.parse(text) : null;
  } catch (_) {
    data = null;
  }
  if (!response.ok || (data && data.error)) {
    const detail = (data && data.error)
      ? data.error
      : (text.trim().slice(0, 300) || response.statusText || 'Request failed');
    throw makeUiError(response.status, response.statusText, context, detail);
  }
  return data;
}

function showError(error, source) {
  errorSource = source;
  errorPanel.hidden = false;
  if (error.isNetwork) {
    errorStatus.textContent = 'NETWORK ERROR';
  } else {
    errorStatus.textContent = 'HTTP ' + error.status + ' // ' +
      statusLabel(error.status, error.statusText);
  }
  errorDetail.textContent = error.context + ' // ' + (error.detail || error.message);
  statusLine.classList.add('error');
}

function clearError() {
  errorSource = null;
  errorPanel.hidden = true;
  statusLine.classList.remove('error');
}

async function loadVersion() {
  try {
    const data = await requestJson('/api/v1/health', {}, 'GET /api/v1/health');
    if (versionLabel && data && data.version)
      versionLabel.textContent = 'v' + data.version;
  } catch (_) {
    // Header version is informational; do not replace the device view error.
  }
}

async function loadApiDocsLink() {
  try {
    const data = await requestJson('/api/v1', {}, 'GET /api/v1');
    if (apiDocsLink && data && data.swagger)
      apiDocsLink.hidden = false;
  } catch (_) {
    // Keep the docs link hidden if discovery is unavailable.
  }
}

function exportActions(device) {
  if (device.type !== 'alsa-seq' && device.type !== 'rawmidi') return [];
  if (device.exported === true) return [{action: 'unexport', label: 'UNEXPORT'}];
  return [{action: 'export', label: 'EXPORT'}];
}

function importState(device) {
  let state;
  switch (device.status) {
    case 'connected':
      state = {badge: 'CONNECTED', badgeClass: 'yes', actions: [{action: 'unimport', label: 'UNIMPORT'}]};
      break;
    case 'available':
      state = {badge: 'AVAILABLE', badgeClass: 'available', actions: [{action: 'unimport', label: 'UNIMPORT'}]};
      break;
    case 'discovered':
    default:
      state = {badge: 'DISCOVERED', badgeClass: 'no', actions: [{action: 'import', label: 'IMPORT'}]};
      break;
  }
  const local = device.local || {};
  if (local.address || (local.client !== undefined && local.port !== undefined))
    state.actions.push({action: 'alsa', label: 'CONNECT ALSA...'});
  return state;
}

function numeric(value) {
  const n = Number(value);
  return Number.isFinite(n) ? n : null;
}

function ms(value, digits = 1) {
  const n = numeric(value);
  return n === null ? '-' : n.toFixed(digits) + 'ms';
}

function percent(value, digits = 1) {
  const n = numeric(value);
  return n === null ? '-' : n.toFixed(digits) + '%';
}

function count(value) {
  const n = numeric(value);
  return n === null ? '-' : String(n);
}

function peerStatusLabel(status) {
  const code = numeric(status);
  if (code === 0) return 'NOT CONNECTED';
  if (code === 1) return 'CONTROL CONNECTED';
  if (code === 2) return 'MIDI CONNECTED';
  if (code === 3) return 'CONNECTED';
  if (code !== null && code >= 128) return 'DISCONNECTED';
  return 'STATUS ' + status;
}

function metricRow(label, text, bad = false) {
  return `<div class="connection-metric${bad ? ' bad' : ''}"><span class="metric-label">${escapeHtml(label)}</span> ${escapeHtml(text)}</div>`;
}

function renderConnection(connection, index, total) {
  const remote = connection.remote || {};
  const local = connection.local || {};
  const latency = connection.latency_ms || {};
  const playout = connection.playout || {};
  const journal = connection.journal || {};
  const rtpOutput = connection.rtp_output || {};
  const rtpInput = connection.rtp_input || {};
  const remoteName = remote.name || connection.owner_name || connection.peer_type || 'connection';
  const remoteEndpoint = remote.hostname ? `${remote.hostname}:${remote.port ?? ''}` : '';
  const localEndpoint = local.hostname ? `${local.hostname}:${local.port ?? ''}` : '';
  const journalBad = (numeric(journal.losses) || 0) > 0 ||
    (numeric(journal.out_of_order) || 0) > 0 ||
    (numeric(journal.malformed) || 0) > 0 ||
    (numeric(journal.notes_unknown) || 0) > 0;
  const playoutBad = (numeric(playout.late_events) || 0) > 0 ||
    (numeric(playout.dropped_events) || 0) > 0;
  const lines = [
    metricRow('LATENCY',
      `last ${ms(latency.last)} // avg ${ms(latency.average)} // sd ${ms(latency.stddev)}`),
    metricRow('PLAYOUT',
      `${playout.strategy || '-'} // buffer ${ms(playout.buffer_ms, 2)} // offset ${ms(playout.offset_ms, 2)} // excess ${ms(playout.excess_delay_ms, 2)} // playout p95 ${ms(playout.playout_latency_p95_ms, 2)} // late ${count(playout.late_events)} (${percent(playout.late_pct)}) // dropped ${count(playout.dropped_events)}`,
      playoutBad),
    metricRow('JOURNAL',
      `${journal.enabled ? 'ON' : 'OFF'} // loss ${count(journal.losses)} // ooo ${count(journal.out_of_order)} // malformed ${count(journal.malformed)} // repairs N ${count(journal.notes_repaired_on)}/${count(journal.notes_repaired_off)} C ${count(journal.controllers_repaired)} W ${count(journal.pitch_bends_repaired)} P ${count(journal.program_changes_repaired)} // skipped ${count(journal.notes_skipped)} unknown ${count(journal.notes_unknown)} // journals ${count(journal.journals_received)}/${count(journal.journals_sent)} // guard ${count(journal.guard_packets)} // RS ${count(journal.feedback_sent)}/${count(journal.feedback_received)}`,
      journalBad),
    metricRow('RTP OUT',
      `forwarded ${count(rtpOutput.forwarded_events)} // clamps ${count(rtpOutput.monotonic_clamps)} // max delay ${ms(rtpOutput.max_forwarded_delay_ms, 2)}`),
    metricRow('RTP IN',
      `received ${count(rtpInput.received_events)} // clamps ${count(rtpInput.monotonic_clamps)} // max delay ${ms(rtpInput.max_playout_delay_ms, 2)}`)
  ];
  const endpoints = [];
  if (remoteEndpoint) endpoints.push('remote ' + remoteEndpoint);
  if (localEndpoint) endpoints.push('local ' + localEndpoint);
  return `<section class="connection">
    <div class="connection-head">
      <span class="connection-index">CONNECTION ${index + 1}/${total}</span>
      <span class="connection-status">${escapeHtml(peerStatusLabel(connection.status))}</span>
      <span class="connection-name">${escapeHtml(remoteName)}${endpoints.length ? ' // ' + escapeHtml(endpoints.join(' // ')) : ''}</span>
    </div>
    <div class="connection-metrics">${lines.join('')}</div>
  </section>`;
}

function renderConnections(connections) {
  if (!Array.isArray(connections) || !connections.length) return '';
  return `<div class="device-connections">${connections.map((connection, index) => renderConnection(connection, index, connections.length)).join('')}</div>`;
}

function renderAlsaLinks(device) {
  if (tab !== 'import') return '';
  const local = device.local || {};
  const links = Array.isArray(local.alsa_connections)
    ? local.alsa_connections
    : [];
  if (!local.address || !links.length)
    return '';
  const rows = links.map((link) => {
    const address = typeof link === 'string' ? link : (link && link.address) || '';
    if (!address)
      return '';
    const name = (link && typeof link === 'object' && link.name) ? link.name : '';
    return `<div class="device-alsa-row">
      <div class="device-alsa-name">
        <span>${escapeHtml(name || address)}</span>
        ${name ? `<span class="device-alsa-address">${escapeHtml(address)}</span>` : ''}
      </div>
      <div class="device-alsa-action">
        <button class="action-button" data-alsa-disconnect-from="${escapeHtml(local.address)}" data-alsa-disconnect-to="${escapeHtml(address)}">DISCONNECT</button>
      </div>
    </div>`;
  }).join('');
  if (!rows)
    return '';
  return `<section class="device-alsa-links">
    <div class="device-alsa-title">ALSA SEQUENCER CONNECTIONS // ${escapeHtml(local.address)}</div>
    <div class="device-alsa-row header"><span>NAME</span><span>ACTION</span></div>
    ${rows}
  </section>`;
}

function remoteEndpoint(device) {
  const config = device.config || {};
  if (!config.hostname)
    return '';
  const port = config.port;
  if (port === undefined || port === null || String(port) === '')
    return String(config.hostname);
  return `${config.hostname}:${port}`;
}

function localIdentity(device) {
  if (tab === 'export') {
    const config = device.config || {};
    if (device.type === 'alsa-seq') {
      if (config.client !== undefined && config.port !== undefined)
        return `alsa-seq ${config.client}:${config.port}`;
      return '';
    }
    if (device.type === 'rawmidi' && config.device)
      return `rawmidi ${config.device}`;
    return device.type || '';
  }
  const local = device.local || {};
  if (local.address) {
    const type = local.type || 'alsa-seq';
    return `${type} ${local.address}`;
  }
  if (local.device) {
    const type = local.type || 'rawmidi';
    return `${type} ${local.device}`;
  }
  return '';
}

function localShareLine(device) {
  const local = localIdentity(device);
  if (!local)
    return '';
  return `<div class="device-share local">LOCAL ${escapeHtml(local)}</div>`;
}

function shareLine(device) {
  if (tab === 'export') {
    let html = localShareLine(device);
    if (device.share && Array.isArray(device.share.addresses) &&
        device.share.addresses.length) {
      const endpoints = device.share.addresses
        .map((address) => copyableText(`${address}:${device.share.port}`))
        .join(' // ');
      html += `<div class="device-share">SHARE rtpmidi ${endpoints}</div>`;
    } else if (device.type === 'rawmidi' && device.config &&
               device.config.hostname) {
      const port = device.config.remote_udp_port || device.config.port || '';
      const remote = device.config.hostname + (port ? ':' + port : '');
      html += `<div class="device-share">REMOTE rtpmidi ${copyableText(remote)}</div>`;
    }
    return html;
  }
  const remote = remoteEndpoint(device);
  const remoteHtml = remote
    ? `<div class="device-share">REMOTE rtpmidi ${copyableText(remote)}</div>`
    : '';
  return remoteHtml + localShareLine(device);
}

function render() {
  raw.textContent = JSON.stringify(devices, null, 2);
  if (!devices.length) {
    list.innerHTML = '<p class="muted">No devices found for this view.</p>';
    return;
  }
  list.innerHTML = devices.map((device) => {
    const state = tab === 'export'
      ? {
          badge: device.exported === true ? 'EXPORTED' : 'AVAILABLE',
          badgeClass: device.exported === true ? 'yes' : 'no',
          actions: exportActions(device)
        }
      : importState(device);
    const config = Object.entries(device.config || {})
      .filter(([key]) => {
        if (tab === 'import')
          return key !== 'hostname' && key !== 'port';
        if (device.type === 'alsa-seq')
          return key !== 'client' && key !== 'port';
        if (device.type === 'rawmidi')
          return key !== 'device';
        return true;
      })
      .map(([key, value]) => `${key}=${value}`)
      .join(' ');
    const details = shareLine(device);
    const connections = renderConnections(device.connections);
    const alsaLinks = renderAlsaLinks(device);
    const actions = state.actions.map((item) =>
      `<button class="action-button" data-action="${item.action}" data-id="${escapeHtml(device.id)}">${item.label}</button>`
    ).join('');
    return `<article class="device">
      <div class="device-head">
        <div class="device-name">${escapeHtml(device.name)}</div>
        <span class="badge ${state.badgeClass}">${state.badge}</span>
      </div>
      <div class="device-config">${escapeHtml(config)}${details}</div>
      <div class="device-actions">
        ${actions}
      </div>
      ${connections}
      ${alsaLinks}
    </article>`;
  }).join('');
}


function setAlsaStatus(text, kind = '') {
  alsaModalStatus.textContent = text;
  alsaModalStatus.classList.toggle('error', kind === 'error');
  alsaModalStatus.classList.toggle('warning', kind === 'warning');
}

function findAlsaPort(listing, address) {
  for (const client of (listing && listing.clients) || []) {
    for (const port of client.ports || []) {
      if (port.address === address)
        return {client, port};
    }
  }
  return null;
}

function renderAlsaPorts() {
  if (!alsaListing || !alsaSource)
    return;
  const sourceEntry = findAlsaPort(alsaListing, alsaSource.address);
  if (!sourceEntry) {
    alsaPorts.innerHTML = '<p class="muted">The selected ALSA port is no longer present.</p>';
    setAlsaStatus('ERROR // SELECTED ALSA PORT NOT FOUND', 'error');
    return;
  }
  const sourcePort = sourceEntry.port;
  const sourceTo = new Set((sourcePort.connections && sourcePort.connections.to) || []);
  const sourceFrom = new Set((sourcePort.connections && sourcePort.connections.from) || []);
  const sourceTargets = Array.from(new Set([...sourceTo, ...sourceFrom]));
  const allPorts = new Map();
  for (const client of alsaListing.clients || []) {
    for (const port of client.ports || [])
      allPorts.set(port.address, {client, port});
  }
  const formatConnections = (list) => {
    if (!Array.isArray(list) || !list.length)
      return '';
    return list.map((address) => {
      const entry = allPorts.get(address);
      return entry
        ? `${address} (${entry.client.name}/${entry.port.name})`
        : address;
    }).join(', ');
  };
  const html = (alsaListing.clients || []).map((client) => {
    const ports = (client.ports || []).map((port) => {
      const isSource = port.address === alsaSource.address;
      const outgoing = sourceTo.has(port.address);
      const incoming = sourceFrom.has(port.address);
      const caps = port.capabilities || {};
      const capBadges = [
        (caps.subs_read || caps.read)
          ? '<span class="alsa-cap out" title="can be read from (source/output)">OUT</span>'
          : '',
        (caps.subs_write || caps.write)
          ? '<span class="alsa-cap in" title="can be written to (destination/input)">IN</span>'
          : ''
      ].join('');
      const roleBadges = [];
      if (port.daemon)
        roleBadges.push(`<span class="alsa-role daemon">${escapeHtml(String(port.role || 'daemon').replaceAll('_', ' ').toUpperCase())}</span>`);
      if (isSource)
        roleBadges.push('<span class="alsa-role selected">THIS DEVICE</span>');
      const dirBadges = [];
      if (outgoing)
        dirBadges.push('<span class="alsa-dir out">SRC &rarr; TARGET</span>');
      if (incoming)
        dirBadges.push('<span class="alsa-dir in">TARGET &rarr; SRC</span>');
      let action = '';
      if (isSource) {
        action = sourceTargets.map((target) => {
          const escaped = escapeHtml(target);
          return `<button class="action-button" data-alsa-action="disconnect" data-target="${escaped}">DISCONNECT ${escaped}</button>`;
        }).join('');
      } else {
        const target = escapeHtml(port.address);
        if (outgoing && incoming) {
          action = `<button class="action-button" data-alsa-action="disconnect" data-target="${target}">DISCONNECT</button>`;
        } else if (outgoing || incoming) {
          action = `<button class="action-button" data-alsa-action="connect" data-target="${target}">CONNECT</button>` +
            `<button class="action-button" data-alsa-action="disconnect" data-target="${target}">DISCONNECT</button>`;
        } else {
          action = `<button class="action-button" data-alsa-action="connect" data-target="${target}">CONNECT</button>`;
        }
      }
      const connLines = [];
      const to = formatConnections(port.connections && port.connections.to);
      const from = formatConnections(port.connections && port.connections.from);
      if (to)
        connLines.push(`<div class="alsa-conn-line">TO ${escapeHtml(to)}</div>`);
      if (from)
        connLines.push(`<div class="alsa-conn-line">FROM ${escapeHtml(from)}</div>`);
      const roleName = port.role_name && port.role && port.role !== 'internal'
        ? ' // ' + port.role_name
        : '';
      return `<div class="alsa-port${isSource ? ' source' : ''}${(outgoing && incoming) ? ' linked' : ''}">
        <div class="alsa-port-address">${escapeHtml(port.address)}${capBadges}${roleBadges.join('')}</div>
        <div class="alsa-port-name">${escapeHtml(port.name)}${escapeHtml(roleName)}</div>
        <div class="alsa-port-conns">${connLines.join('')}</div>
        <div class="alsa-port-dirs">${dirBadges.join('')}</div>
        <div class="alsa-port-action">${action}</div>
      </div>`;
    }).join('');
    if (!ports)
      return '';
    const daemonBadge = client.daemon ? ' [DAEMON]' : '';
    return `<section class="alsa-client">
      <div class="alsa-client-head">CLIENT ${escapeHtml(client.id)}: '${escapeHtml(client.name)}' (${escapeHtml(client.type || '')})${daemonBadge}</div>
      ${ports}
    </section>`;
  }).join('');
  alsaPorts.innerHTML = html || '<p class="muted">No ALSA sequencer ports found.</p>';
}

async function loadAlsaPorts() {
  if (!alsaSource)
    return;
  setAlsaStatus('FETCHING /api/v1/alsa/list ...');
  try {
    alsaListing = await requestJson('/api/v1/alsa/list', {cache: 'no-store'}, 'GET /api/v1/alsa/list');
    renderAlsaPorts();
    let portCount = 0;
    for (const client of alsaListing.clients || [])
      portCount += (client.ports || []).length;
    setAlsaStatus(`${(alsaListing.clients || []).length} CLIENT(S) // ${portCount} PORT(S) // CLICK CONNECT TO MAKE BIDIRECTIONAL SUBSCRIPTIONS`);
  } catch (error) {
    alsaListing = null;
    alsaPorts.innerHTML = '<p class="muted">Could not load ALSA sequencer ports.</p>';
    setAlsaStatus(`ERROR // ${error.context || 'GET /api/v1/alsa/list'} // ${error.detail || error.message}`, 'error');
  }
}

async function openAlsaModal(device) {
  const local = device.local || {};
  let address = local.address;
  if (!address && local.client !== undefined && local.port !== undefined)
    address = `${local.client}:${local.port}`;
  if (!address)
    return;
  alsaSource = {
    address,
    name: device.name || local.name || device.id
  };
  const connectedName = local.connected_name ? ` // ${local.connected_name}` : '';
  alsaModalDevice.textContent = `${alsaSource.name} // ${alsaSource.address}${connectedName}`;
  alsaModal.hidden = false;
  alsaModal.setAttribute('aria-hidden', 'false');
  alsaPorts.innerHTML = '<p class="muted">Loading ALSA sequencer ports...</p>';
  setAlsaStatus('FETCHING /api/v1/alsa/list ...');
  alsaModalClose.focus();
  await loadAlsaPorts();
}

function closeAlsaModal() {
  alsaModal.hidden = true;
  alsaModal.setAttribute('aria-hidden', 'true');
  alsaSource = null;
  alsaListing = null;
  alsaPorts.innerHTML = '';
  setAlsaStatus('');
}

async function runAlsaAction(action, target, button) {
  if (!alsaSource || alsaBusy)
    return;
  const source = alsaSource.address;
  const url = '/api/v1/alsa/' + action;
  const context = `POST ${url} // ${source} <-> ${target}`;
  alsaBusy = true;
  if (button)
    button.disabled = true;
  setAlsaStatus(`${action.toUpperCase()} ${source} <-> ${target} ...`);
  try {
    const data = await requestJson(url, {
      method: 'POST',
      credentials: 'same-origin',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({from: source, to: target, bidirectional: true})
    }, context);
    const warnings = Array.isArray(data.warnings) ? data.warnings : [];
    clearError();
    await refresh(true);
    await loadAlsaPorts();
    if (warnings.length)
      setAlsaStatus(`WARNING // ${warnings.join(' // ')}`, 'warning');
    else
      setAlsaStatus(`${action.toUpperCase()} ${source} <-> ${target} OK`);
  } catch (error) {
    setAlsaStatus(`ERROR // ${error.context || context} // ${error.detail || error.message}`, 'error');
    if (button)
      button.disabled = false;
  } finally {
    alsaBusy = false;
  }
}

async function runListAlsaDisconnect(from, to, button) {
  const context = `POST /api/v1/alsa/disconnect // ${from} <-> ${to}`;
  if (button)
    button.disabled = true;
  statusLine.classList.remove('error');
  statusLine.textContent = `DISCONNECT ${from} <-> ${to} ...`;
  try {
    const data = await requestJson('/api/v1/alsa/disconnect', {
      method: 'POST',
      credentials: 'same-origin',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({from, to, bidirectional: true})
    }, context);
    const warnings = Array.isArray(data.warnings) ? data.warnings : [];
    clearError();
    await refresh(true);
    if (warnings.length)
      statusLine.textContent = `WARNING // ${warnings.join(' // ')}`;
    else
      statusLine.textContent = `DISCONNECT ${from} <-> ${to} OK`;
  } catch (error) {
    showError(error, 'action');
    statusLine.textContent = 'ERROR: ' + (error.status === 'NETWORK' ? 'NETWORK' : ('HTTP ' + error.status)) +
      ' // ' + (error.detail || error.message);
    if (button)
      button.disabled = false;
  }
}

async function refresh(manual = false) {
  const location = tab === 'export' ? 'local' : 'network';
  const url = '/api/v1/list?location=' + location;
  title.textContent = tab === 'export' ? 'LOCAL DEVICES' : 'NETWORK DEVICES';
  subtitle.textContent = tab === 'export'
    ? 'Local ALSA and rawmidi devices. EXPORT shares a device through the Network Export peer, or UNEXPORT to remove the export.'
    : 'Network endpoints: DISCOVERED has no local peer, AVAILABLE can be connected locally, CONNECTED is routed through a local client. CONNECT ALSA... patches an imported local ALSA port to other sequencer ports.';
  panelTitle.textContent = tab === 'export' ? 'EXPORT CANDIDATES' : 'IMPORT CANDIDATES';
  manualImportForm.hidden = tab !== 'import';
  statusLine.classList.remove('error');
  statusLine.textContent = 'FETCHING ' + url + ' ...';
  try {
    devices = await requestJson(url, {cache: 'no-store'}, 'GET ' + url);
    if (manual || errorSource === 'refresh')
      clearError();
    statusLine.textContent = devices.length + ' DEVICE(S) // ' + new Date().toLocaleTimeString();
    render();
  } catch (error) {
    showError(error, 'refresh');
    statusLine.textContent = 'ERROR: ' + (error.message || 'request failed');
    list.innerHTML = '<p class="muted">Could not load devices.</p>';
  }
}

async function runAction(button) {
  const id = button.dataset.id;
  const action = button.dataset.action;
  const context = 'POST /api/v1/device/' + action + ' // ' + id;
  button.disabled = true;
  statusLine.classList.remove('error');
  statusLine.textContent = action.toUpperCase() + ' ' + id + ' ...';
  try {
    await requestJson('/api/v1/device/' + action, {
      method: 'POST',
      credentials: 'same-origin',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({id})
    }, context);
    clearError();
    statusLine.textContent = action.toUpperCase() + ' ' + id + ' OK';
    await refresh(true);
  } catch (error) {
    showError(error, 'action');
    statusLine.textContent = 'ERROR: ' + (error.status === 'NETWORK' ? 'NETWORK' : ('HTTP ' + error.status)) +
      ' // ' + (error.detail || error.message);
    button.disabled = false;
  }
}

list.addEventListener('click', (event) => {
  const copyButton = event.target.closest('button[data-copy]');
  if (copyButton) {
    runCopy(copyButton);
    return;
  }
  const linkButton = event.target.closest('button[data-alsa-disconnect-from]');
  if (linkButton) {
    runListAlsaDisconnect(linkButton.dataset.alsaDisconnectFrom,
                          linkButton.dataset.alsaDisconnectTo, linkButton);
    return;
  }
  const button = event.target.closest('button[data-action]');
  if (!button)
    return;
  if (button.dataset.action === 'alsa') {
    const device = devices.find((item) => item.id === button.dataset.id);
    if (device)
      openAlsaModal(device);
    return;
  }
  runAction(button);
});
alsaPorts.addEventListener('click', (event) => {
  const button = event.target.closest('button[data-alsa-action]');
  if (button)
    runAlsaAction(button.dataset.alsaAction, button.dataset.target, button);
});
alsaModalClose.addEventListener('click', closeAlsaModal);
alsaModal.addEventListener('click', (event) => {
  if (event.target === alsaModal)
    closeAlsaModal();
});
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && !alsaModal.hidden)
    closeAlsaModal();
});
manualImportForm.addEventListener('submit', async (event) => {
  event.preventDefault();
  const address = manualImportAddress.value.trim();
  if (!address)
    return;
  const button = manualImportForm.querySelector('button[type="submit"]');
  const context = 'POST /api/v1/connect // ' + address;
  button.disabled = true;
  statusLine.classList.remove('error');
  statusLine.textContent = 'IMPORT ' + address + ' ...';
  try {
    await requestJson('/api/v1/connect', {
      method: 'POST',
      credentials: 'same-origin',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({address})
    }, context);
    clearError();
    manualImportAddress.value = '';
    statusLine.textContent = 'IMPORT ' + address + ' OK';
    await refresh(true);
  } catch (error) {
    showError(error, 'action');
    statusLine.textContent = 'ERROR: ' + (error.status === 'NETWORK' ? 'NETWORK' : ('HTTP ' + error.status)) +
      ' // ' + (error.detail || error.message);
  } finally {
    button.disabled = false;
  }
});
document.querySelectorAll('.nav-button').forEach((button) => {
  button.addEventListener('click', () => {
    document.querySelectorAll('.nav-button').forEach((b) => b.classList.remove('active'));
    button.classList.add('active');
    tab = button.dataset.tab;
    refresh(true);
  });
});
document.querySelector('#refresh').addEventListener('click', () => refresh(true));
errorDismiss.addEventListener('click', clearError);
jsonToggle.addEventListener('click', () => {
  raw.hidden = !raw.hidden;
  jsonToggle.textContent = raw.hidden ? 'RAW JSON' : 'HIDE JSON';
});
loadVersion();
loadApiDocsLink();
refresh(true);
setInterval(() => refresh(false), 10000);
