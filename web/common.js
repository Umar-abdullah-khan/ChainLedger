async function api(path, body) {
  const opt = body ? { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: new URLSearchParams(body).toString() } : {};
  const r = await fetch(path, opt);
  return r.json();
}
function esc(s) { return String(s).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c])); }
function short(h, n) { n = n || 10; return h && h.length > 2 * n + 3 ? h.slice(0, n) + '...' + h.slice(-4) : h; }
function when(ts) { return new Date(ts * 1000).toLocaleString(); }
function fmtRate(h) { if (h >= 1e6) return (h / 1e6).toFixed(2) + ' MH/s'; if (h >= 1e3) return (h / 1e3).toFixed(1) + ' kH/s'; return Math.round(h) + ' H/s'; }
function fmtTime(s) { const m = Math.floor(s / 60); return m >= 60 ? Math.floor(m / 60) + 'h ' + (m % 60) + 'm' : m + 'm ' + (s % 60) + 's'; }
function header(active) {
  const links = [['dashboard', 'Dashboard', '/dashboard'], ['wallet', 'Wallet', '/wallet'], ['explorer', 'Block explorer', '/explorer']];
  document.getElementById('hdr').innerHTML = '<div class="bar"><div class="logo">Chain<span>Ledger</span></div><nav>' +
    links.map(l => '<a href="' + l[2] + '" class="' + (l[0] === active ? 'on' : '') + '">' + l[1] + '</a>').join('') +
    '</nav><div class="node" id="nodeinfo"></div></div>';
  api('/api/status').then(s => { document.getElementById('nodeinfo').textContent = 'node p2p :' + s.port + ' | web :' + s.http; });
}
