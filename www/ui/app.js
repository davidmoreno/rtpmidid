const list = document.querySelector('#device-list');
const title = document.querySelector('#title');
const subtitle = document.querySelector('#subtitle');
const statusLine = document.querySelector('#status-line');
const panelTitle = document.querySelector('#panel-title');
const raw = document.querySelector('#raw-json');
const jsonToggle = document.querySelector('#json-toggle');
let tab = 'export';
let devices = [];

function escapeHtml(value) {
  return String(value ?? '').replace(/[&<>"']/g, (c) => ({
    '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#039;'
  }[c]));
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
    const actions = state.actions.map((item) =>
      `<button class="action-button" data-action="${item.action}" data-id="${escapeHtml(device.id)}">${item.label}</button>`
    ).join('');
    return `<article class="device">
      <div><div class="device-name">${escapeHtml(device.name)}</div><div class="device-id">${escapeHtml(device.id)}</div></div>
      <div class="device-type">${escapeHtml(device.type)}<br><span class="muted">${escapeHtml(device.location)}</span></div>
      <div class="device-config">${escapeHtml(config)}</div>
      <div class="device-actions">
        <span class="badge ${state.badgeClass}">${state.badge}</span>
        ${actions}
      </div>
    </article>`;
  }).join('');
}

async function refresh() {
  const location = tab === 'export' ? 'local' : 'network';
  title.textContent = tab === 'export' ? 'LOCAL DEVICES' : 'NETWORK DEVICES';
  subtitle.textContent = tab === 'export'
    ? 'Local ALSA and rawmidi devices. Click EXPORT to connect them to the Network Export peer, or UNEXPORT to remove the export.'
    : 'Network endpoints: DISCOVERED has no local peer, AVAILABLE can be connected locally, CONNECTED is routed through a local client.';
  panelTitle.textContent = tab === 'export' ? 'EXPORT CANDIDATES' : 'IMPORT CANDIDATES';
  statusLine.textContent = 'FETCHING /api/v1/list?location=' + location + ' ...';
  try {
    const response = await fetch('/api/v1/list?location=' + location, {cache: 'no-store'});
    if (!response.ok) throw new Error('HTTP ' + response.status);
    devices = await response.json();
    statusLine.textContent = devices.length + ' DEVICE(S) // ' + new Date().toLocaleTimeString();
    render();
  } catch (error) {
    statusLine.textContent = 'ERROR: ' + error.message;
    list.innerHTML = '<p class="muted">Could not load devices.</p>';
  }
}

async function runAction(button) {
  const id = button.dataset.id;
  const action = button.dataset.action;
  button.disabled = true;
  statusLine.textContent = action.toUpperCase() + ' ' + id + ' ...';
  try {
    const response = await fetch('/api/v1/device/' + action, {
      method: 'POST',
      credentials: 'same-origin',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({id})
    });
    const result = await response.json().catch(() => ({}));
    if (!response.ok || result.error)
      throw new Error(result.error || ('HTTP ' + response.status));
    statusLine.textContent = action.toUpperCase() + ' ' + id + ' OK';
    await refresh();
  } catch (error) {
    statusLine.textContent = 'ERROR: ' + error.message;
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
    refresh();
  });
});
document.querySelector('#refresh').addEventListener('click', refresh);
jsonToggle.addEventListener('click', () => {
  raw.hidden = !raw.hidden;
  jsonToggle.textContent = raw.hidden ? 'RAW JSON' : 'HIDE JSON';
});
refresh();
setInterval(refresh, 10000);
