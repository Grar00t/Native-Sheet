// Client for the local JSON command API. Every request carries the session
// token from the address the server printed (kept in localStorage after the
// first visit, and removed from the address bar).

const KEY = 'native-sheet-token';
let token = '';

export function initToken() {
  const m = /token=([0-9a-f]{64})/.exec(location.hash);
  if (m) {
    token = m[1];
    try { localStorage.setItem(KEY, token); } catch (e) { /* storage may be blocked */ }
    history.replaceState(null, '', location.pathname);
  } else {
    try { token = localStorage.getItem(KEY) || ''; } catch (e) { token = ''; }
  }
  return !!token;
}

export class ApiError extends Error {
  constructor(message, status, data) {
    super(message);
    this.status = status;
    this.data = data;
  }
}

export async function api(cmd, body = {}) {
  let r;
  try {
    r = await fetch('/api/' + cmd, {
      method: 'POST',
      headers: { 'X-NS-Token': token, 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    });
  } catch (e) {
    throw new ApiError('The Native Sheet server is not running.', 0, null);
  }
  let j;
  try { j = await r.json(); } catch (e) { throw new ApiError('Unexpected response from the server.', r.status, null); }
  if (!j.ok) throw new ApiError(j.error || 'Request failed', r.status, j);
  return j;
}

export async function upload(file) {
  const r = await fetch('/api/upload?name=' + encodeURIComponent(file.name), {
    method: 'POST',
    headers: { 'X-NS-Token': token, 'Content-Type': 'application/octet-stream' },
    body: file,
  });
  const j = await r.json();
  if (!j.ok) throw new ApiError(j.error, r.status, j);
  return j;
}

export async function downloadFile(format) {
  const r = await fetch('/api/download?format=' + encodeURIComponent(format), { method: 'POST', headers: { 'X-NS-Token': token } });
  if (!r.ok) {
    let msg = 'Download failed';
    try { msg = (await r.json()).error; } catch (e) { /* binary */ }
    throw new ApiError(msg, r.status, null);
  }
  const disp = r.headers.get('Content-Disposition') || '';
  const m = /filename="([^"]+)"/.exec(disp);
  return { blob: await r.blob(), name: m ? m[1] : 'Book1.' + format };
}

export async function quit() {
  await fetch('/api/quit', { method: 'POST', headers: { 'X-NS-Token': token } });
}

export function sessionLink() {
  return location.origin + '/#token=' + token;
}
