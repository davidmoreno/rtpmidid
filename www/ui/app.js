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

function escapeHtml(value) {
  return String(value ?? '').replace(/[&<>"']/g, (c) => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#039;'
  }[c]));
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
  switch (device.status) {
    case 'connected':
      return {badge: 'CONNECTED', badgeClass: 'yes', actions: [{action: 'disconnect', label: 'DISCONNECT'}]};
    case 'available':
      return {badge: 'AVAILABLE', badgeClass: 'available', actions: [{action: 'unimport', label: 'UNIMPORT'}]};
    case 'discovered':
    default:
      return {badge: 'DISCOVERED', badgeClass: 'no', actions: [{action: 'import', label: 'IMPORT'}]};
  }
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
      `forwarded ${count(rtpOutput.forwarded_events)} // clamps ${count(rtpOutput.monotonic_clamps)} // max delay ${ms(rtpOutput.max_forwarded_delay_ms, 2)}`)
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

function shareLine(device) {
  if (tab === 'export') {
    if (device.share && Array.isArray(device.share.addresses) &&
        device.share.addresses.length) {
      const endpoints = device.share.addresses
        .map((address) => `${address}:${device.share.port}`)
        .join(' // ');
      return `<div class="device-share">SHARE ${escapeHtml(endpoints)}</div>`;
    }
    if (device.type === 'rawmidi' && device.config && device.config.hostname) {
      const port = device.config.remote_udp_port || device.config.port || '';
      const remote = device.config.hostname + (port ? ':' + port : '');
      return `<div class="device-share">REMOTE ${escapeHtml(remote)}</div>`;
    }
    return '';
  }
  if (device.local && device.local.address) {
    let local = device.local.name
      ? `${device.local.name} // ${device.local.address}`
      : device.local.address;
    if (device.local.connected_name)
      local += ` // ${device.local.connected_name}`;
    let html = `<div class="device-share">LOCAL ${escapeHtml(local)}</div>`;
    const lp = device.local.playout;
    if (lp && typeof lp === 'object') {
      html += `<div class="device-share">ALSA SINK exec ${count(lp.executed_events)} // missed ${count(lp.missed_deadlines)} // p95 ${ms(lp.execute_lateness_p95_ms, 2)} // dropped ${count(lp.dropped_events)}</div>`;
    }
    return html;
  }
  if (device.local && device.local.device)
    return `<div class="device-share">LOCAL ${escapeHtml(device.local.device)}</div>`;
  return '';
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
    const config = Object.entries(device.config || {}).map(([key, value]) => `${key}=${value}`).join(' ');
    const details = shareLine(device);
    const connections = renderConnections(device.connections);
    const actions = state.actions.map((item) =>
      `<button class="action-button" data-action="${item.action}" data-id="${escapeHtml(device.id)}">${item.label}</button>`
    ).join('');
    return `<article class="device">
      <div><div class="device-name">${escapeHtml(device.name)}</div><div class="device-id">${escapeHtml(device.id)}</div></div>
      <div class="device-type">${escapeHtml(device.type)}<br><span class="muted">${escapeHtml(device.location)}</span></div>
      <div class="device-config">${escapeHtml(config)}${details}</div>
      <div class="device-actions">
        <span class="badge ${state.badgeClass}">${state.badge}</span>
        ${actions}
      </div>
      ${connections}
    </article>`;
  }).join('');
}

async function refresh(manual = false) {
  const location = tab === 'export' ? 'local' : 'network';
  const url = '/api/v1/list?location=' + location;
  title.textContent = tab === 'export' ? 'LOCAL DEVICES' : 'NETWORK DEVICES';
  subtitle.textContent = tab === 'export'
    ? 'Local ALSA and rawmidi devices. Click EXPORT to connect them to the Network Export peer, or UNEXPORT to remove the export.'
    : 'Network endpoints: DISCOVERED has no local peer, AVAILABLE can be connected locally, CONNECTED is routed through a local client.';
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
  const button = event.target.closest('button[data-action]');
  if (button)
    runAction(button);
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
