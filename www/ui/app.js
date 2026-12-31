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

function render() {
  raw.textContent = JSON.stringify(devices, null, 2);
  if (!devices.length) {
    list.innerHTML = '<p class="muted">No devices found for this view.</p>';
    return;
  }
  list.innerHTML = devices.map((device) => {
    const active = tab === 'export' ? device.exported === true : device.imported === true;
    const label = tab === 'export' ? (active ? 'EXPORTED' : 'AVAILABLE') : (active ? 'IMPORTED' : 'AVAILABLE');
    const config = Object.entries(device.config || {}).map(([key, value]) => `${key}=${value}`).join(' ');
    return `<article class="device">
      <div><div class="device-name">${escapeHtml(device.name)}</div><div class="device-id">${escapeHtml(device.id)}</div></div>
      <div class="device-type">${escapeHtml(device.type)}<br><span class="muted">${escapeHtml(device.location)}</span></div>
      <div class="device-config">${escapeHtml(config)}</div>
      <span class="badge ${active ? 'yes' : 'no'}">${label}</span>
    </article>`;
  }).join('');
}

async function refresh() {
  const location = tab === 'export' ? 'local' : 'network';
  title.textContent = tab === 'export' ? 'LOCAL DEVICES' : 'NETWORK DEVICES';
  subtitle.textContent = tab === 'export'
    ? 'Local devices exported through an RTP-MIDI peer are marked EXPORTED.'
    : 'Network endpoints discovered by mDNS or configured explicitly can be imported.';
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
