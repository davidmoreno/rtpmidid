const list = document.querySelector('#device-list');
const title = document.querySelector('#title');
const subtitle = document.querySelector('#subtitle');
const statusLine = document.querySelector('#status-line');
const panelTitle = document.querySelector('#panel-title');
const raw = document.querySelector('#raw-json');
const jsonToggle = document.querySelector('#json-toggle');
const versionLabel = document.querySelector('#version');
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
    return `<div class="device-share">LOCAL ${escapeHtml(local)}</div>`;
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
refresh(true);
setInterval(() => refresh(false), 10000);
