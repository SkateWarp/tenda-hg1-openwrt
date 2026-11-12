/* app.js — the generic engine. You normally don't edit this; you edit pages.js.
 * It builds the whole UI from window.ONT_NAV / window.ONT_PAGES descriptors and
 * talks to the backend over /api. CSP-safe: no inline handlers, no eval. */
'use strict';

const state = { csrf: null, role: 'user', pollTimer: null, page: null, pon: 'gpon',
                railTimer: null, railFn: null, pollFn: null, pollInterval: 0,
                pollNextAt: 0, railNextAt: 0, pollPaused: false, refreshClock: null,
                losTimer: null, losFn: null, losInterval: 0, rebootPending: false,
                advanced: false, onboardingPending: false, onboardingWaiting: false,
                zrvLegacy: false, zrvboot: null };
try { state.pollPaused = sessionStorage.getItem('ont-refresh-paused') === '1'; } catch (e) {}
try { state.advanced = localStorage.getItem('ont-advanced-mode') === '1'; } catch (e) {}

/* Pause ALL polling while the tab is hidden — a backgrounded dashboard cost ~0.5-1 req/s
 * (each request = parse + AES on the no-FPU core). Re-arm + refresh immediately on return. */
document.addEventListener('visibilitychange', () => {
  if (document.hidden) {
    if (state.pollTimer) { clearInterval(state.pollTimer); state.pollTimer = null; }
    if (state.railTimer) { clearInterval(state.railTimer); state.railTimer = null; }
    state.pollNextAt = 0; state.railNextAt = 0; updateRefreshStatus();
    if (state.losTimer) { clearInterval(state.losTimer); state.losTimer = null; }
  } else {
    syncStatusRail(state.page);
    if (!state.pollPaused && state.pollFn && state.pollInterval && !state.pollTimer) {
      state.pollFn(); armPagePoll();
    }
    if (state.losFn && !state.losTimer) {
      state.losFn(); state.losTimer = setInterval(state.losFn, state.losInterval || 4000);
    }
  }
});
const $ = (id) => document.getElementById(id);
const fmt = (text, values) => {
  const source = String(text == null ? '' : text);
  if (window.ONT_I18N) return window.ONT_I18N.t(source, values);
  if (!values) return source;
  return source.replace(/\{([A-Za-z0-9_]+)\}/g, (match, key) =>
    Object.prototype.hasOwnProperty.call(values, key) ? String(values[key]) : match);
};
function setRebootPending(pending) {
  state.rebootPending = !!pending;
  const chip = $('reboot-pending');
  if (chip) chip.hidden = !state.rebootPending;
}

/* ---- tiny hyperscript (textContent only — never innerHTML for data) ---- */
function h(tag, props, ...kids) {
  const e = document.createElement(tag);
  if (props) for (const k in props) {
    const v = props[k];
    if (v == null || v === false) continue;   /* absent / false boolean attr → omit (else disabled:false still disables) */
    if (k === 'class') e.className = v;
    else if (k === 'text') e.textContent = fmt(v);
    else if (k.slice(0, 2) === 'on') e.addEventListener(k.slice(2).toLowerCase(), v);
    else if (k === 'dataset') Object.assign(e.dataset, v);
    else if (k === 'title' || k === 'aria-label' || k === 'placeholder') e.setAttribute(k, fmt(v));
    else if (v === true) e.setAttribute(k, '');   /* true boolean attr → present with empty value */
    else e.setAttribute(k, v);
  }
  for (const kid of kids.flat()) {
    if (kid == null || kid === false) continue;
    e.append(kid.nodeType ? kid : document.createTextNode(fmt(String(kid))));
  }
  return e;
}

let lockedTooltipSeq = 0;
function closeLockedTooltip(label) {
  if (!label) return;
  label.classList.remove('tooltip-open');
  const trigger = label.querySelector('.locked-tooltip-trigger');
  if (trigger) {
    trigger.setAttribute('aria-expanded', 'false');
    if (document.activeElement === trigger) trigger.blur();
  }
}
function setLockedTooltipOpen(label, open) {
  document.querySelectorAll('label.locked-tooltip.tooltip-open').forEach((node) => {
    if (node !== label) closeLockedTooltip(node);
  });
  label.classList.toggle('tooltip-open', !!open);
  const trigger = label.querySelector('.locked-tooltip-trigger');
  if (trigger) trigger.setAttribute('aria-expanded', open ? 'true' : 'false');
}
function lockedTooltipParts(label) {
  let trigger = label.querySelector('.locked-tooltip-trigger');
  let popover = label.querySelector('.locked-tooltip-popover');
  if (trigger && popover) return { trigger, popover };

  const id = 'locked-tooltip-' + (++lockedTooltipSeq);
  trigger = h('span', {
    class: 'locked-tooltip-trigger', role: 'button', tabindex: '0',
    'aria-label': 'Why this setting is unavailable', 'aria-expanded': 'false',
    'aria-controls': id
  });
  popover = h('span', { class: 'locked-tooltip-popover', role: 'tooltip', id });
  const labelText = label.firstElementChild;
  if (labelText && labelText.tagName === 'SPAN') labelText.append(trigger);
  else label.prepend(trigger);
  label.append(popover);

  let pointerWasOpen = null;
  const toggle = (event) => {
    event.preventDefault();
    event.stopPropagation();
    const open = pointerWasOpen == null
      ? !label.classList.contains('tooltip-open')
      : !pointerWasOpen;
    pointerWasOpen = null;
    setLockedTooltipOpen(label, open);
  };
  trigger.addEventListener('pointerdown', (event) => {
    event.stopPropagation();
    pointerWasOpen = label.classList.contains('tooltip-open');
  });
  trigger.addEventListener('pointercancel', () => { pointerWasOpen = null; });
  trigger.addEventListener('focus', () => setLockedTooltipOpen(label, true));
  trigger.addEventListener('click', toggle);
  trigger.addEventListener('keydown', (event) => {
    if (event.key === 'Enter' || event.key === ' ') toggle(event);
    else if (event.key === 'Escape') { event.preventDefault(); closeLockedTooltip(label); }
  });
  return { trigger, popover };
}
function setLockedTooltip(label, locked, text) {
  if (!locked && !label.querySelector('.locked-tooltip-trigger')) {
    label.classList.remove('locked-tooltip');
    return;
  }
  const parts = lockedTooltipParts(label);
  label.classList.toggle('locked-tooltip', !!locked);
  parts.trigger.hidden = !locked;
  parts.popover.hidden = !locked;
  parts.popover.textContent = locked ? fmt(String(text || 'This setting is currently unavailable.')) : '';
  if (!locked) closeLockedTooltip(label);
}
document.addEventListener('pointerdown', (event) => {
  if (!event.target.closest || !event.target.closest('label.locked-tooltip'))
    document.querySelectorAll('label.locked-tooltip.tooltip-open').forEach(closeLockedTooltip);
});
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape')
    document.querySelectorAll('label.locked-tooltip.tooltip-open').forEach(closeLockedTooltip);
});

/* ---- API client ---- */
async function _apiFetch(path, method, body, signal) {
  const opt = { method, credentials: 'same-origin', headers: {} };
  if (signal) opt.signal = signal;
  if (body != null) { opt.headers['Content-Type'] = 'application/json'; opt.body = JSON.stringify(body); }
  if (method !== 'GET' && state.csrf) opt.headers['X-CSRF-Token'] = state.csrf;
  /* Flash-backed actions can briefly overlap configd/xmlconfig. The server deliberately
   * answers 503 instead of blocking Mongoose's single event loop; absorb that normal,
   * short contention window here so a user's Save does not fail at random. */
  for (let attempt = 0; ; attempt++) {
    const r = await fetch(path, opt);
    if (r.status === 401) {
      /* During the deliberate onboarding restart, the listener can return
       * before its persisted session has been restored. Keep the verification
       * page polling instead of turning that short race into a visible logout. */
      if (state.onboardingWaiting && path.lastIndexOf('/api/status/', 0) === 0)
        throw new Error('onboarding session is resuming');
      /* A rejected login must stay on the form (especially after "Continue to login" at LOS).
       * An expired app session may return to the normal LOS-aware entry selection. */
      if (path === '/api/login' || losLoginOverride) showLogin(); else showEntryScreen();
      throw new Error('unauthorized');
    }
    const data = await r.json().catch(() => ({}));
    if (r.status === 503 && method !== 'GET' && attempt < 5) {
      await new Promise(resolve => setTimeout(resolve, 250 * (attempt + 1)));
      continue;
    }
    if (!r.ok) throw new Error(data.error || ('HTTP ' + r.status));
    if (Object.prototype.hasOwnProperty.call(data, 'reboot_pending'))
      setRebootPending(data.reboot_pending);
    return data;
  }
}
/* Coalesce identical GET /api/status/* issued within one render cycle: when several cards
 * on a page request the same group in the same tick (e.g. System+LAN both read `system`,
 * PON+OMCI both read `omci`), they share ONE round-trip instead of hammering the box twice.
 * TTL 1s << the 5s page poll, so it never serves cross-poll-stale data. Read-only callers. */
const _stCoal = new Map();
function api(path, method = 'GET', body = null) {
  const coalesce = method === 'GET' && path.lastIndexOf('/api/status/', 0) === 0;
  if (coalesce) { const hit = _stCoal.get(path); if (hit && Date.now() - hit.t < 1000) return hit.p; }
  const p = _apiFetch(path, method, body);
  if (coalesce) { _stCoal.set(path, { t: Date.now(), p }); p.catch(() => { const e = _stCoal.get(path); if (e && e.p === p) _stCoal.delete(path); }); }
  return p;
}

/* ---- helpers ---- */
const getPath = (o, p) => String(p).split('.').reduce((x, k) => (x == null ? undefined : x[k]), o);
function setNote(node, msg, bad) { if (node) { node.textContent = fmt(msg); node.style.color = bad ? 'var(--bad)' : 'var(--muted)'; } }

/* In-page confirmation used for every management action. Native confirm() has
 * inconsistent browser wording/styling, and on mobile it escapes the visual
 * context of the page. This dialog follows the same overlay language as reboot,
 * staged changes, clock sync, and firmware upgrade. */
let confirmDialogSeq = 0;
function askConfirm(message, options) {
  const opts = options || {};
  return new Promise((resolve) => {
    const titleId = 'confirm-title-' + (++confirmDialogSeq);
    let settled = false;
    const finish = (answer) => {
      if (settled) return;
      settled = true;
      document.removeEventListener('keydown', onKey);
      overlay.remove();
      resolve(answer);
    };
    const cancel = h('button', { class: 'ghost', type: 'button', text: opts.cancelLabel || 'Cancel',
      onClick: () => finish(false) });
    const accept = h('button', { class: opts.danger ? 'danger' : '', type: 'button',
      text: opts.confirmLabel || 'Continue', onClick: () => finish(true) });
    const box = h('div', { class: 'reboot-box confirm-box', role: 'dialog', 'aria-modal': 'true',
      'aria-labelledby': titleId },
      h('h3', { id: titleId, text: opts.title || 'Confirm action' }),
      h('p', { class: 'confirm-message', text: message }),
      h('div', { class: 'review-actions' }, cancel, accept));
    const overlay = h('div', { class: 'reboot-overlay confirm-overlay' }, box);
    const onKey = (event) => {
      if (event.key === 'Escape') { event.preventDefault(); finish(false); }
    };
    overlay.addEventListener('click', (event) => { if (event.target === overlay) finish(false); });
    document.addEventListener('keydown', onKey);
    document.body.append(overlay);
    setTimeout(() => cancel.focus(), 0);
  });
}

/* ---- reboot / factory-reset UX: a full-screen overlay with a spinner that polls our own
 * origin until the box answers again, then reloads. The action's HTTP reply never arrives
 * (the server is killed mid-reboot), so we fire-and-forget it and watch for the box to come
 * back instead of treating the dropped connection as a failure. ---- */
function rebootWait(label) {
  const msg = h('p', { class: 'reboot-msg', text: 'Sending restart…' });
  document.body.append(h('div', { class: 'reboot-overlay' },
    h('div', { class: 'reboot-box' }, h('div', { class: 'spinner' }),
      h('h3', { text: fmt('{action} — device is restarting', { action: fmt(label || 'Reboot') }) }), msg)));
  let n = 0, streak = 0, sawDown = false;
  const probe = () => fetch(location.origin + '/?_=' + Date.now(), { cache: 'no-store', credentials: 'same-origin' });
  const tick = async () => {
    n++;
    let up = false;
    try { const r = await probe(); up = !!(r && r.ok); } catch (e) { up = false; }   /* r.ok = real 2xx, not a 5xx/partial */
    /* Phase 1 — wait until the box actually goes DOWN. Reloading while it's still answering (the dying
     * pre-reboot instance, or a half-up boot) is what threw "address couldn't be found". If we never
     * catch the down window (very fast reboot / it never rebooted), proceed after ~15s — it's up, so safe. */
    if (!sawDown) {
      if (!up) { sawDown = true; msg.textContent = fmt('Device is down — waiting for it to come back…'); }
      else if (n < 10) { msg.textContent = fmt('Restarting…'); setTimeout(tick, 1500); return; }
      else sawDown = true;
    }
    /* Phase 2 — only reload once it answers TWO probes in a row (stably serving), so a single flaky
     * early response can't bounce us into a failed navigation. */
    if (up) {
      if (++streak >= 2) {
        msg.textContent = fmt('Back online — reloading…');
        setTimeout(() => location.replace(location.pathname + '?_reboot=' + Date.now()), 900);
        return;
      }
      msg.textContent = fmt('Coming back up — confirming…');
      setTimeout(tick, 1200);
    } else {
      streak = 0;
      msg.textContent = fmt(n < 45 ? 'Waiting for the ONT to come back…'
        : 'Still waiting — this is taking a while; you may need to restart the console on the device.') + ' (' + n + ')';
      setTimeout(tick, 3000);
    }
  };
  setTimeout(tick, 3000);   /* start soon; Phase 1 handles the "still up" window */
}

function zrvbootRecoveryWait() {
  const target = 'http://' + location.hostname + '/';
  const msg = h('p', { class: 'reboot-msg', text: 'Waiting for ZRVBoot recovery…' });
  document.body.append(h('div', { class: 'reboot-overlay' },
    h('div', { class: 'reboot-box' }, h('div', { class: 'spinner' }),
      h('h3', { text: 'Restarting into ZRVBoot' }), msg)));
  const sameOrigin = target === location.origin + '/';
  if (!sameOrigin) {
    msg.textContent = fmt('Opening the recovery page at 192.168.1.1…');
    setTimeout(() => location.assign(target), 5000);
    return;
  }
  let attempts = 0;
  const tick = async () => {
    attempts++;
    try {
      const response = await fetch(target, { cache: 'no-store', credentials: 'omit' });
      const body = response.ok ? await response.text() : '';
      if (body.includes('<title>ZRVBoot recovery</title>')) {
        msg.textContent = fmt('ZRVBoot recovery is ready — opening…');
        setTimeout(() => location.replace(target), 500);
        return;
      }
    } catch (e) {}
    msg.textContent = fmt(attempts < 30
      ? 'Waiting for the bootloader recovery page…'
      : 'Still waiting for ZRVBoot; the ONT can be restarted without changing either firmware bank.') +
      ' (' + attempts + ')';
    setTimeout(tick, attempts < 12 ? 1500 : 3000);
  };
  setTimeout(tick, 1800);
}

const FMT = {
  uptime: (s) => { s = Number(s) || 0; const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60); return (d ? d + 'd ' : '') + h + 'h ' + m + 'm'; },
  uptimeShort: (s) => { s = Number(s) || 0; const d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60); return d ? d + 'd' : h ? h + 'h ' + m + 'm' : m + 'm'; },
  kb:    (v) => v == null ? '—' : Number(v).toLocaleString() + ' KB',
  dbm:   (v) => v == null ? '—' : Number(v).toFixed(1) + ' dBm',
  bool:  (v) => (v == null ? '—' : fmt(v ? 'Yes' : 'No')),
  onoff: (v) => fmt(v === 'on' || v === true || v === 1 ? 'Enabled' : 'Disabled'),
  mac:   (v) => v || '—',
  vlan:  (v) => (v == null || v === 0 ? '—' : String(v)),
  pct:   (v) => v == null ? '—' : v + '%',
  num:   (v) => v == null ? '—' : Number(v).toLocaleString(),
  fixed1:(v) => v == null ? '—' : Number(v).toFixed(1),
  fixed2:(v) => v == null ? '—' : Number(v).toFixed(2),
  epoch: (v) => v == null ? '—' : new Date(Number(v) * 1000).toLocaleString(),
  iso8601: (v) => {
    const date = new Date(Number(v) * 1000);
    return v == null || !Number.isFinite(date.getTime())
      ? '—' : date.toISOString().replace('.000Z', 'Z');
  },
  zrvbootResult: (v) => {
    const results = {
      'valid-bank0': 'Bank A verified',
      'valid-bank1': 'Bank B verified',
      'legacy-mode': 'Legacy firmware allowed',
      'recovery': 'Recovery mode started',
      'recovery-bank0': 'Bank A recovery',
      'recovery-bank1': 'Bank B recovery'
    };
    if (v == null || v === '') return '—';
    return fmt(results[String(v)] || String(v).replace(/-/g, ' '));
  },
  link:  (v) => (v == null ? '—' : fmt(v === 'up' ? 'Connected' : v === 'down' ? 'Disconnected' : String(v))),
};
const applyFmt = (name, v) => {
  return (name && FMT[name]) ? FMT[name](v) : (v == null || v === '' ? '—' : v);
};

/* Boa stores a fixed timezone-table index rather than an IANA timezone. Match the browser's
 * current UTC offset exactly; do not guess a nearby zone because the selected date also controls
 * the rotating administrator password. The IANA name is display-only. */
const ONT_TZ_OFFSETS = [
  -720, -660, -600, -570, -540, -480, -420, -360, -300, -240,
  -210, -180, -120,  -60,    0,   60,  120,  180,  210,  240,
   270,  300,  330,  345,  360,  390,  420,  480,  525,  540,
   570,  600,  630,  660,  720,  765,  780,  840
];
const ONT_TZ_NAMES = [
  'Eniwetok Island', 'Samoa', 'Hawaii', 'Marquesas Islands', 'Alaska',
  'San Francisco', 'Denver', 'Chicago/Winnipeg', 'New York/Ottawa', 'Chile',
  'St Johns', 'Miquelon/Brazil', 'Mid-Atlantic', 'Azores', 'Greenwich Mean Time',
  'Germany/France/Belgium', 'Kaliningrad', 'Moscow/St.Petersburg', 'Tehran',
  'Oman/Mauritania/Reunion', 'Kabul', 'Pakistan/Maldives',
  'Chennai/Kolkata/Mumbai/New Delhi', 'Kathmandu', 'Colombo', 'Yangon',
  'Bangkok/Jakarta', 'Beijing/Hong Kong/Taipei', 'Eucla', 'Tokyo/Pyongyang',
  'Adelaide', 'Sydney/Guam', 'Lord Howe Island', 'Norfolk', 'Wellington',
  'Chatham', 'Apia', 'Christmas Island'
];
function formatUtcOffset(minutes) {
  const value = Number(minutes);
  if (!Number.isFinite(value)) return 'UTC';
  const absolute = Math.abs(value);
  return 'UTC' + (value < 0 ? '-' : '+') +
    String(Math.floor(absolute / 60)).padStart(2, '0') + ':' +
    String(absolute % 60).padStart(2, '0');
}
const ONT_TZ_OPTIONS = ONT_TZ_OFFSETS.map((offset, index) =>
  [String(index), ONT_TZ_NAMES[index] + ' (' + formatUtcOffset(offset) + ')']);
function detectBrowserTimezone() {
  const offset = -new Date().getTimezoneOffset();
  const index = ONT_TZ_OFFSETS.indexOf(offset);
  if (index < 0) return null;
  let zone = '';
  try { zone = Intl.DateTimeFormat().resolvedOptions().timeZone || ''; } catch (e) { /* optional API */ }
  const utc = formatUtcOffset(offset);
  return { index, offset, zone, label: zone ? zone + ' (' + utc + ')' : utc };
}

function makeInput(f) {
  let inp;
  if (f.type === 'select') {
    inp = h('select');
    for (const o of (f.options || [])) { const [v, l] = Array.isArray(o) ? o : [o, o]; inp.append(h('option', { value: v, text: l })); }
    if (f.default != null) inp.value = f.default;
  } else if (f.type === 'checkbox') {
    inp = h('input', { type: 'checkbox', class: 'toggle', role: 'switch' });
    if (f.default === '1' || f.default === 1 || f.default === true) inp.checked = true;
  } else {
    inp = h('input', { type: f.type || 'text', class: 'mono' });
    if (f.default != null) inp.value = f.default;
    if (f.placeholder) inp.placeholder = f.placeholder;
    if (f.min != null) inp.min = f.min;
    if (f.max != null) inp.max = f.max;
    const maxLength = f.maxLength != null ? f.maxLength : f.maxlength;
    if (maxLength != null) inp.maxLength = maxLength;
    if (f.step != null) inp.step = f.step;
  }
  if (f.required) inp.required = true;
  if (f.name) inp.dataset.name = f.name;
  return inp;
}
const fieldVal = (f, inp) => (f.type === 'checkbox' ? (inp.checked ? 1 : 0) : inp.value);

function parseIPv4(text) {
  if (!/^\d{1,3}(?:\.\d{1,3}){3}$/.test(text)) return null;
  const octets = text.split('.').map(Number);
  return octets.every((part) => part >= 0 && part <= 255) ? octets : null;
}
function validIPv4Mask(text) {
  const octets = parseIPv4(text); if (!octets) return false;
  const bits = octets.map((part) => part.toString(2).padStart(8, '0')).join('');
  return !bits.includes('01');
}
function validIPv6(text) {
  if (!text || text.includes('%') || !/^[0-9a-fA-F:.]+$/.test(text)) return false;
  const halves = text.split('::'); if (halves.length > 2) return false;
  const units = (part) => {
    if (!part) return [];
    const tokens = part.split(':'); const out = [];
    for (let i = 0; i < tokens.length; i++) {
      const token = tokens[i];
      if (!token) return null;
      if (token.includes('.')) {
        if (i !== tokens.length - 1 || !parseIPv4(token)) return null;
        out.push('v4-high', 'v4-low');
      } else {
        if (!/^[0-9a-fA-F]{1,4}$/.test(token)) return null;
        out.push(token);
      }
    }
    return out;
  };
  const left = units(halves[0]), right = units(halves[1] || '');
  if (!left || !right) return false;
  const total = left.length + right.length;
  return halves.length === 2 ? total < 8 : total === 8;
}
function validHostname(text) {
  if (!text || text.length > 253) return false;
  const value = text.endsWith('.') ? text.slice(0, -1) : text;
  if (!value) return false;
  return value.split('.').every((label) => label.length >= 1 && label.length <= 63 &&
    /^[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?$/.test(label));
}
function validHostOrIP(text) {
  if (text.includes(':')) return validIPv6(text);
  if (/^[0-9.]+$/.test(text)) return !!parseIPv4(text);
  return validHostname(text);
}
const FIELD_VALIDATORS = {
  ipv4: (value) => !!parseIPv4(value),
  'ipv4-unicast': (value) => {
    const ip = parseIPv4(value);
    return !!ip && ip[0] !== 0 && ip[0] !== 127 && ip[0] < 224 && ip.some(Boolean);
  },
  'ipv4-mask': validIPv4Mask,
  ipv6: validIPv6,
  hostname: validHostname,
  'host-or-ip': validHostOrIP,
  mac: (value) => /^[0-9a-fA-F]{2}(?::[0-9a-fA-F]{2}){5}$/.test(value),
  path: (value) => value.length < 96 && value.startsWith('/') && !/\s/.test(value)
};
const VALIDATION_LABELS = {
  ipv4: 'a valid IPv4 address', 'ipv4-unicast': 'a usable unicast IPv4 address',
  'ipv4-mask': 'a contiguous IPv4 subnet mask', ipv6: 'a valid IPv6 address',
  hostname: 'a valid hostname', 'host-or-ip': 'a valid hostname or IP address',
  mac: 'a MAC address in xx:xx:xx:xx:xx:xx format', path: 'a path beginning with / and containing no spaces'
};
function inputConstraintError(inputs, report) {
  for (const { f, inp, lab } of inputs) {
    if (inp.disabled || (lab && lab.hidden)) continue;
    const name = f.label || f.name || f.key || 'Value';
    const value = String(inp.value == null ? '' : inp.value);
    let message = '';
    if (f.required && !value) message = fmt('{name} is required.', { name: fmt(name) });
    else if (value && f.type === 'number' && !/^\d+$/.test(value))
      message = fmt('{name} must be a whole number.', { name: fmt(name) });
    else if (value && f.validate && FIELD_VALIDATORS[f.validate] && !FIELD_VALIDATORS[f.validate](value))
      message = fmt('{name} must be {constraint}.', {
        name: fmt(name), constraint: fmt(f.validationLabel || VALIDATION_LABELS[f.validate] || 'valid')
      });
    else if (typeof inp.checkValidity === 'function' && !inp.checkValidity()) {
      if (inp.validity.rangeUnderflow || inp.validity.rangeOverflow)
        message = fmt('{name} must be between {min} and {max}.', { name: fmt(name), min: inp.min, max: inp.max });
      else if (inp.validity.tooLong) message = fmt('{name} is too long.', { name: fmt(name) });
      else if (inp.validity.badInput) message = fmt('{name} must be a number.', { name: fmt(name) });
      else message = fmt('{name} is invalid.', { name: fmt(name) });
    }
    if (!message) continue;
    if (report && typeof inp.reportValidity === 'function') {
      inp.setCustomValidity(message); inp.reportValidity(); inp.setCustomValidity('');
    }
    return message;
  }
  return null;
}
const sameFieldValues = (values, baseline) => !!baseline &&
  Object.keys(values).every((key) => String(values[key]) === String(baseline[key]));
/* How a value reads in the review: show what the control says, while preserving the value sent
 * to the API. This keeps internal WAN IDs and enum numbers out of the user-facing summary. */
function sumVal(f, v, inp) {
  if (f.type === 'password' && String(v).length) return '•'.repeat(Math.min(String(v).length, 8));
  if (f.type === 'checkbox') return String(v) === '1' || v === true ? 'Enabled' : 'Disabled';
  if (f.type === 'select' && inp) {
    const option = Array.from(inp.options || []).find((item) => String(item.value) === String(v));
    if (option) return option.textContent;
  }
  return String(v);
}
function reviewWarningFor(spec, values) {
  const rule = spec && spec.reviewWarning;
  if (!rule) return '';
  const actual = getPath(values, rule.field);
  const matches = Array.isArray(rule.value)
    ? rule.value.map(String).includes(String(actual))
    : String(actual) === String(rule.value);
  return matches ? String(rule.text || '') : '';
}
/* set an input from a loaded value (inverse of fieldVal) — used by actionform preload */
function setInputVal(inp, f, v) {
  if (f.type === 'checkbox') inp.checked = (v === 1 || v === '1' || v === true || v === 'on' || v === 'yes');
  else if (v != null) inp.value = String(v);
  /* a <select> whose loaded value isn't one of its options goes blank and would then submit empty
   * (e.g. the live OMCC 0x02 placeholder vs the real-version list) — fall back to the first option so
   * it always holds a valid, submittable value. */
  if (f.type === 'select' && inp.selectedIndex < 0 && f.optionsSource && v != null) {
    inp.append(h('option', { value: String(v), text: f.currentLabel || 'Current WAN interface' }));
    inp.value = String(v);
  }
  if (f.type === 'select' && inp.selectedIndex < 0 && inp.options.length) inp.selectedIndex = 0;
}

const labelFor = (text, inp, narrow) => h('label', {
  class: 'field' + (inp.type === 'checkbox' ? ' toggle-field' : '') + (narrow ? ' narrow' : ''),
}, h('span', { text }), inp);
function syncToggleDividers(inputs) {
  const toggles = inputs.filter(({ f, lab }) => f.type === 'checkbox' && !lab.hidden);
  for (const { lab } of inputs) lab.classList.remove('toggle-row-divider');
  toggles.forEach(({ lab }, index) => lab.classList.toggle('toggle-row-divider', index >= 2));
}
/* Keep binary choices visually distinct from value entry. This also gives every data-driven
 * form the same compact switch strip without changing its field order or submitted payload. */
function groupedFields(fields, normalClass, options) {
  options = options || {};
  const values = h('div', { class: normalClass || 'form-grid' });
  const toggleCount = fields.filter((f) => f.type === 'checkbox').length;
  const valueCount = fields.length - toggleCount;
  const switches = h('div', { class: 'toggle-grid' +
    (toggleCount === 1 ? ' single-toggle-grid' : toggleCount > 1 ? ' divided-toggle-grid' : '') });
  const inputs = fields.map((f) => {
    const inp = makeInput(f), lab = labelFor(f.label, inp);
    (f.type === 'checkbox' ? switches : values).append(lab);
    return { f, inp, lab };
  });
  const detachToggle = !!options.detachSingleToggle && toggleCount === 1;
  const toggleNode = toggleCount && !detachToggle ? switches : null;
  const valueNode = valueCount ? values : null;
  const last = !!options.togglesLast;
  syncToggleDividers(inputs);
  return {
    inputs,
    detachedToggle: detachToggle ? switches : null,
    node: h('div', { class: 'control-groups' + (toggleNode && valueCount ? ' mixed-controls' : '') +
      (last ? ' toggles-last' : '') }, last ? valueNode : toggleNode, last ? toggleNode : valueNode),
  };
}
async function loadOptionSources(inputs) {
  const groups = {};
  for (const { f } of inputs) {
    const source = f.optionsSource;
    if (!source || !source.group || groups[source.group]) continue;
    try { groups[source.group] = await api('/api/status/' + source.group); }
    catch (e) { groups[source.group] = {}; }
  }
  for (const { f, inp } of inputs) {
    const source = f.optionsSource;
    if (!source || inp.tagName !== 'SELECT') continue;
    const selected = inp.value;
    const options = Array.isArray(source.prepend) ? source.prepend.slice() : [];
    const rows = getPath(groups[source.group], source.path) || [];
    for (const row of rows) {
      const idx = Number(row.idx) || 0;
      const modeKey = String(row.mode || '').toLowerCase();
      const mode = modeKey === 'pppoe' ? 'PPPoE' : modeKey === 'ipoe' ? 'IPoE' : modeKey === 'bridge' ? 'Bridge' : 'WAN';
      const iface = modeKey === 'pppoe' ? 'ppp' + idx : 'nas0_' + idx;
      const vlan = row.vlan === false ? 'untagged' : Number(row.vid) > 0 ? 'VLAN ' + row.vid : 'untagged';
      let value = getPath(row, source.value || 'itf_id');
      if (source.valueMode === 'low16') value = Number(value) & 0xffff;
      else if (source.valueMode === 'ifname') value = iface;
      if (value == null || value === '') continue;
      options.push([String(value), 'PON ' + (idx + 1) + ' · ' + mode + ' · ' + vlan]);
    }
    inp.textContent = '';
    const seen = new Set();
    for (const option of options) {
      const value = String(option[0]);
      if (seen.has(value)) continue;
      seen.add(value);
      inp.append(h('option', { value, text: option[1] }));
    }
    if (selected && seen.has(selected)) inp.value = selected;
    else if (f.default != null && seen.has(String(f.default))) inp.value = String(f.default);
  }
}
function cardHeading(title, actions) {
  if (!title) return null;
  const buttons = (actions || []).filter(Boolean);
  if (!buttons.length) return h('h2', { text: title });
  const actionBox = h('span', { class: 'card-heading-actions' });
  for (const button of buttons) actionBox.append(button);
  return h('h2', { class: 'card-heading' }, h('span', { text: title }), actionBox);
}
function sectionIntro(sec) {
  const nodes = [];
  if (sec.hint) nodes.push(h('p', { class: 'note', text: sec.hint }));
  if (sec.details) nodes.push(h('details', { class: 'tech-details' },
    h('summary', { text: sec.detailsLabel || 'Technical details' }),
    h('p', { class: 'note', text: sec.details })));
  return nodes;
}
/* Build the same compact command set for a standalone action strip or for actions attached to
 * a status/table heading. Keeping commands with the data they affect avoids empty companion cards. */
function actionControls(sec, after) {
  const buttons = [];
  const dynamic = [];
  const note = h('span', { class: 'note', role: 'status' });
  const result = h('div', { class: 'actions action-result' }, note); result.hidden = true;
  for (const b of (sec.buttons || [])) {
    if (b.role === 'admin' && state.role !== 'admin') continue;
    const stateful = !!b.statePath;
    const rec = { active: false, action: b.action || b.inactiveAction, label: b.label || b.inactiveLabel || '' };
    const button = h('button', { class: (b.danger ? 'danger' : 'ghost') + ' small',
      text: stateful ? (b.inactiveLabel || b.label || 'Start') : b.label, onClick: async () => {
      const action = rec.action, label = rec.label || button.textContent;
      if (b.confirm && !await askConfirm(b.confirm, {
        title: b.confirmTitle || b.label || 'Confirm action',
        confirmLabel: b.confirmLabel || b.label || 'Continue', danger: !!b.danger
      })) return;
      if (b.reboots) {
        api('/api/action', 'POST', Object.assign({ action }, b.args || {})).catch(() => {});
        rebootWait(label);
        return;
      }
      button.disabled = true;
      try {
        await api('/api/action', 'POST', Object.assign({ action }, b.args || {}));
        setNote(note, fmt('OK: {label}', { label: fmt(label) })); result.hidden = false;
        if (after) after();
      } catch (e) {
        setNote(note, fmt('{label} failed: {message}', {
          label: fmt(label), message: fmt(e.message)
        }), true);
        result.hidden = false;
      }
      finally { button.disabled = false; }
    } });
    rec.button = button;
    if (stateful) dynamic.push({ b, rec });
    buttons.push(button);
  }
  return { buttons, result, update(data) {
    for (const { b, rec } of dynamic) {
      rec.active = !!getPath(data, b.statePath);
      rec.action = rec.active ? b.activeAction : b.inactiveAction;
      rec.label = rec.active ? (b.activeLabel || 'Stop') : (b.inactiveLabel || 'Start');
      rec.button.textContent = fmt(rec.label);
      rec.button.className = ((b.dangerWhenActive && rec.active) || b.danger ? 'danger' : 'ghost') + ' small';
      rec.button.setAttribute('aria-label', fmt('{action} telemetry', { action: fmt(rec.label) }));
    }
  } };
}
function filePicker() {
  const input = h('input', { type: 'file', class: 'file-input', tabindex: '-1' });
  const name = h('span', { class: 'file-name', text: 'No file selected' });
  const choose = h('button', { type: 'button', class: 'ghost', text: 'Choose file', onClick: () => input.click() });
  input.addEventListener('change', () => {
    name.textContent = input.files && input.files[0] ? input.files[0].name : fmt('No file selected');
  });
  return { input, node: h('div', { class: 'file-picker' }, input, choose, name) };
}
/* show/hide fields by f.showIf:{name:value,...} (all conditions AND'd). Shared by form + actionform. */
function wireShowIf(inputs) {
  if (!inputs.some((x) => x.f.showIf)) return;
  const apply = () => {
    for (const { f, lab } of inputs) {
      if (!f.showIf) continue;
      let show = true;
      for (const k in f.showIf) {
        const ctl = inputs.find((x) => x.f.name === k); const want = f.showIf[k];
        const v = ctl ? String(fieldVal(ctl.f, ctl.inp)) : null;
        const ok = ctl && (Array.isArray(want) ? want.map(String).includes(v) : String(want) === v);
        if (!ok) show = false;
      }
      lab.hidden = !show;
    }
    syncToggleDividers(inputs);
  };
  for (const { inp } of inputs) inp.addEventListener('change', () => {
    apply();                                        /* show/hide fields changes the card height -> */
    if (state.grid) { layoutMasonry(state.grid); requestAnimationFrame(() => layoutMasonry(state.grid)); }
  });                                               /* recompute masonry NOW, not on the next poll */
  apply();
  return apply;
}

const _textAssets = new Map();
function loadTextAsset(url) {
  if (!_textAssets.has(url)) {
    _textAssets.set(url, fetch(url, { cache: 'force-cache' }).then((r) => {
      if (!r.ok) throw new Error('HTTP ' + r.status);
      return r.text();
    }));
  }
  return _textAssets.get(url);
}

function mountInlineSvg(host, url, fallbackText) {
  loadTextAsset(url).then((source) => {
    const parsed = new DOMParser().parseFromString(source, 'image/svg+xml');
    if (parsed.querySelector('parsererror') || parsed.documentElement.localName !== 'svg')
      throw new Error('Invalid SVG');
    const svg = document.importNode(parsed.documentElement, true);
    svg.setAttribute('aria-hidden', 'true');
    svg.setAttribute('focusable', 'false');
    host.replaceChildren(svg);
  }).catch(() => {
    host.replaceChildren(h('span', { class: 'about-foundation-logo-fallback', text: fallbackText }));
  });
}

/* ---- section renderers: each returns { node, refresh? } ---- */
const renderers = {
  status(sec) {
    /* sec.groups (array) merges several status groups into ONE card — used to fold a sparse card into
     * a fuller neighbour (e.g. OMCI/PON link status + OMCI identity) so cards stay equal-height AND
     * full. sec.wide lays the pairs out in two columns (good for a merged full-width card). */
    const groups = sec.groups || [sec.group];
    const dl = h('dl', { class: 'kv' + (sec.wide ? ' ddm' : '') });
    let refresh;
    const controls = actionControls(sec, () => refresh && refresh());
    const card = h('section', { class: 'card kvfill' + (sec.span2 ? ' span2' : '') },
      cardHeading(sec.title, controls.buttons), sectionIntro(sec), dl, controls.result);
    refresh = async () => {
      let d = {}, loading = false;
      for (const g of groups) {
        try { const part = await api('/api/status/' + g); loading = loading || !!part.loading; Object.assign(d, part); }
        catch (e) { /* skip this group */ }
      }   /* sequential: don't burst the single core */
      if (controls.update) controls.update(d);
      dl.textContent = '';
      for (const f of sec.fields) {
        const v = getPath(d, f.path);
        let val;
        if (f.tag) {
          const cls = f.tag === true ? (v ? 'ok' : 'bad') : (f.tag[String(v)] || '');
          val = h('span', { class: 'tag ' + cls, text: applyFmt(f.fmt, v) });
        } else val = document.createTextNode(applyFmt(f.fmt, v));
        dl.append(h('dt', { text: f.label }), h('dd', { class: 'mono' }, val));
      }
      return !loading;   /* a cold opticald snapshot is not a completed long-poll sample */
    };
    return { node: card, refresh };
  },

  deviceMap(sec) {
    const stage = h('div', { class: 'device-map-stage' },
      h('span', { class: 'device-map-loading', text: 'Loading device view...' }));
    const drawer = h('div', { class: 'device-map-details', hidden: true });
    const openIds = new Set();

    const entries = (sec.callouts || []).map((item) => {
      const cells = [];
      const dl = h('dl', { class: 'device-map-kv' });
      for (const field of (item.fields || [])) {
        const value = h('dd', { class: 'mono', text: '—' });
        cells.push({ field, value });
        dl.append(h('dt', { text: field.label }), value);
      }
      const panel = h('section', {
        class: 'device-map-panel',
        id: 'device-map-panel-' + item.id,
        hidden: true,
        'aria-labelledby': 'device-map-panel-title-' + item.id
      }, h('h3', { id: 'device-map-panel-title-' + item.id, text: item.title }), dl);
      drawer.append(panel);
      return { item, cells, panel, data: {}, last: 0, loading: true, error: false };
    });

    const allPanelIds = entries.map((entry) => 'device-map-panel-' + entry.item.id).join(' ');
    const expandAll = h('button', {
      class: 'ghost small', text: 'Expand all', 'aria-controls': allPanelIds,
      onClick: () => setAll(true)
    });
    const collapseAll = h('button', {
      class: 'ghost small', text: 'Collapse all', 'aria-controls': allPanelIds,
      onClick: () => setAll(false)
    });

    function syncPanelDividers() {
      const visible = entries.filter((entry) => !entry.panel.hidden);
      for (const entry of entries) entry.panel.classList.remove('has-column-divider');
      for (let i = 1; i < visible.length; i++) {
        if (Math.abs(visible[i].panel.offsetTop - visible[i - 1].panel.offsetTop) <= 1)
          visible[i].panel.classList.add('has-column-divider');
      }
    }

    function syncOpenState() {
      drawer.hidden = openIds.size === 0;
      for (const entry of entries) entry.panel.hidden = !openIds.has(entry.item.id);
      stage.querySelectorAll('[data-callout]').forEach((node) => {
        const open = openIds.has(node.getAttribute('data-callout'));
        node.classList.toggle('active', open);
        node.setAttribute('aria-expanded', open ? 'true' : 'false');
      });
      expandAll.disabled = openIds.size === entries.length;
      collapseAll.disabled = openIds.size === 0;
      requestAnimationFrame(() => {
        syncPanelDividers();
        if (state.grid) layoutMasonry(state.grid);
      });
    }

    function setOpen(id) {
      if (openIds.has(id)) openIds.delete(id); else openIds.add(id);
      syncOpenState();
    }

    function setAll(open) {
      openIds.clear();
      if (open) for (const entry of entries) openIds.add(entry.item.id);
      syncOpenState();
    }

    function summaryParts(entry) {
      const parts = [];
      for (const field of (entry.item.summary || [])) {
        const raw = getPath(entry.data, field.path);
        if (raw == null || raw === '') continue;
        const value = applyFmt(field.fmt, raw);
        if (!value || value === '—') continue;
        parts.push((field.prefix || '') + value + (field.unit ? ' ' + field.unit : ''));
      }
      if (parts.length) return parts;
      return [fmt(entry.error || (!entry.loading && entry.last) ? 'Unavailable' : 'Loading...')];
    }

    function summaryText(entry) {
      return summaryParts(entry).join(' · ');
    }

    function healthClass(entry) {
      const health = entry.item.health;
      if (!health) return '';
      const raw = getPath(entry.data, health.path);
      if (health.present) return raw == null || raw === '' ? '' : 'is-good';
      if (raw == null || raw === '') return '';
      const key = String(raw).toLowerCase();
      if ((health.good || []).map(String).map((v) => v.toLowerCase()).includes(key)) return 'is-good';
      if ((health.bad || []).map(String).map((v) => v.toLowerCase()).includes(key)) return 'is-bad';
      return '';
    }

    function updateEntry(entry) {
      for (const { field, value } of entry.cells) {
        const raw = getPath(entry.data, field.path);
        value.textContent = '';
        if (field.tag) {
          const cls = field.tag === true ? (raw ? 'ok' : 'bad') : (field.tag[String(raw)] || '');
          value.append(h('span', { class: 'tag ' + cls, text: applyFmt(field.fmt, raw) }));
        } else {
          value.textContent = applyFmt(field.fmt, raw);
        }
      }
      const summary = summaryText(entry);
      const parts = summaryParts(entry);
      stage.querySelectorAll('[data-summary="' + entry.item.id + '"]').forEach((node) => {
        node.textContent = summary;
      });
      stage.querySelectorAll('[data-summary-item="' + entry.item.id + '"]').forEach((node) => {
        const index = Number(node.getAttribute('data-summary-index')) || 0;
        node.textContent = parts[index] || '';
      });
      const health = healthClass(entry);
      stage.querySelectorAll('.device-callout[data-callout="' + entry.item.id + '"]').forEach((node) => {
        node.classList.remove('is-good', 'is-bad');
        if (health) node.classList.add(health);
      });
    }

    function bindSvg(svg) {
      const syncLayout = () => {
        const mobile = window.innerWidth <= 600;
        svg.setAttribute('viewBox', mobile ? '0 0 900 1180' : '0 0 1600 900');
        svg.classList.toggle('is-mobile', mobile);
        const chassis = svg.querySelector('.device-chassis');
        if (chassis) {
          if (mobile) chassis.setAttribute('transform', 'translate(-110 300) scale(.7)');
          else chassis.removeAttribute('transform');
        }
      };
      syncLayout();
      const onResize = () => {
        if (!svg.isConnected) { window.removeEventListener('resize', onResize); return; }
        syncLayout();
        requestAnimationFrame(syncPanelDividers);
      };
      window.addEventListener('resize', onResize, { passive: true });
      svg.querySelectorAll('.device-callout').forEach((node) => {
        const id = node.getAttribute('data-callout');
        node.setAttribute('aria-controls', 'device-map-panel-' + id);
        node.addEventListener('click', () => setOpen(id));
        node.addEventListener('keydown', (event) => {
          if (event.key === 'Enter' || event.key === ' ') {
            event.preventDefault();
            setOpen(id);
          }
        });
      });
      for (const entry of entries) updateEntry(entry);
      syncOpenState();
    }

    loadTextAsset(sec.asset).then((text) => {
      const doc = new DOMParser().parseFromString(text, 'image/svg+xml');
      const svg = doc.documentElement;
      if (!svg || svg.localName !== 'svg' || doc.querySelector('parsererror')) throw new Error('invalid SVG');
      const imported = document.importNode(svg, true);
      if (window.ONT_I18N) window.ONT_I18N.translateStatic(imported);
      stage.replaceChildren(imported);
      bindSvg(imported);
    }).catch(() => {
      const fallback = h('div', { class: 'device-map-fallback' },
        h('p', { class: 'note err', text: 'Device diagram unavailable.' }),
        entries.map((entry) => h('button', {
          class: 'ghost', 'data-callout': entry.item.id,
          text: entry.item.title,
          'aria-controls': 'device-map-panel-' + entry.item.id,
          'aria-expanded': 'false',
          onClick: () => setOpen(entry.item.id)
        })));
      stage.replaceChildren(fallback);
      syncOpenState();
    });

    async function refreshEntry(entry) {
      let data = {}, got = false, loading = false;
      for (const group of (entry.item.groups || [])) {
        try {
          const part = await api('/api/status/' + group);
          Object.assign(data, part);
          loading = loading || !!part.loading;
          got = true;
        } catch (e) { /* preserve the previous sample for a partial failure */ }
      }
      entry.error = !got;
      entry.loading = got && loading;
      if (got) entry.data = Object.assign({}, entry.data, data);
      if (!entry.loading) entry.last = Date.now();
      updateEntry(entry);
    }

    const refresh = async () => {
      const now = Date.now();
      const due = entries.filter((entry) => entry.loading || !entry.last ||
        now - entry.last >= (entry.item.poll || sec.poll || 5000));
      await runQueued(due.map((entry) => () => refreshEntry(entry)), 2);
      return !entries.some((entry) => entry.loading);
    };

    const toolbar = h('div', {
      class: 'device-map-toolbar',
      role: 'group',
      'aria-label': 'Device view controls'
    }, expandAll, collapseAll);
    const card = h('section', { class: 'card span2 device-map-card' },
      toolbar, stage, drawer);
    syncOpenState();
    return { node: card, refresh };
  },

  /* paired TX/RX counters as a tidy "Counter | Sent | Received" table (half the height of a flat
   * 15-row list, and the sent/received symmetry lines up), with any single-value counters below.
   * sec.pairs = [{label, tx, rx}], sec.singles = [{label, path, fmt}]. Reads sec.group. */
  statpairs(sec) {
    const head = h('tr', {}, h('th', { text: sec.rowLabel || '' }),
      h('th', { text: sec.txLabel || 'Sent' }), h('th', { text: sec.rxLabel || 'Received' }));
    const tbody = h('tbody');
    const cell = {};
    for (const p of (sec.pairs || [])) {
      const tx = h('td', { class: 'mono num', text: '—' }), rx = h('td', { class: 'mono num', text: '—' });
      cell[p.tx] = tx; cell[p.rx] = rx;
      tbody.append(h('tr', {}, h('td', { text: p.label }), tx, rx));
    }
    /* the single-value counters render as a MATCHING mini-table (with an empty header row) so their
     * row separator lines + baselines line up with the pair table on the left — a <dl> here had no
     * lines, which read as an inconsistent, "unlined" second column. */
    const singleDD = {};
    const stbody = h('tbody');
    for (const s of (sec.singles || [])) {
      const val = h('td', { class: 'mono num', text: '—' }); singleDD[s.path] = val;
      stbody.append(h('tr', {}, h('td', { text: s.label }), val));
    }
    const singlesTbl = h('table', { class: 'pairtable singles' },
      h('thead', {}, h('tr', {}, h('th', { text: sec.singlesLabel || '' }), h('th', { text: sec.singlesValLabel || 'Count' }))), stbody);
    /* full-width card; the pair table sits left, the single-value counters fill the space to its
     * right (side-by-side on wide, stacked on narrow) so nothing clips and no dead space is left. */
    const body = h('div', { class: 'statpairs-body' },
      h('div', { class: 'table-wrap' }, h('table', { class: 'pairtable' }, h('thead', {}, head), tbody)),
      (sec.singles && sec.singles.length) ? h('div', { class: 'statpairs-side' }, singlesTbl) : null);
    const card = h('section', { class: 'card span2' }, sec.title && h('h2', { text: sec.title }), body);
    const refresh = async () => {
      let d = {}; try { d = await api('/api/status/' + sec.group); } catch (e) { return; }
      if (d.loading) return false;
      for (const k in cell) cell[k].textContent = applyFmt(sec.fmt || 'num', getPath(d, k));
      for (const s of (sec.singles || [])) singleDD[s.path].textContent = applyFmt(s.fmt || sec.fmt || 'num', getPath(d, s.path));
      return true;
    };
    return { node: card, refresh };
  },

  signal(sec) {
    const metrics = (sec.primary || sec.dual || []).map((item) => {
      const value = h('strong', { class: 'signal-value mono', text: '—' });
      const stateLabel = h('span', { class: 'signal-state', text: 'Waiting for data' });
      const node = h('div', { class: 'signal-metric' },
        h('span', { class: 'signal-label', text: item.label }),
        h('div', { class: 'signal-reading' }, value,
          item.unit && h('span', { class: 'signal-unit', text: item.unit })),
        item.context && h('span', { class: 'signal-context', text: item.context }),
        stateLabel);
      return { item, value, stateLabel, node };
    });

    const details = (sec.extra || []).map((item) => {
      const value = h('dd', { class: 'mono', text: '—' });
      return { item, value, node: h('div', { class: 'signal-detail' }, h('dt', { text: item.label }), value) };
    });
    const detailPanel = h('details', { class: 'signal-disclosure' },
      h('summary', {}, h('span', { text: sec.extraLabel || 'Module details' }),
        h('span', { class: 'signal-summary-hint', text: sec.extraHint || 'Vendor, laser bias and supply voltage' })),
      h('dl', { class: 'signal-detail-grid' }, details.map((entry) => entry.node)));

    const references = (sec.reference || []).map((item) => {
      const current = h('td', { class: 'mono', text: '—' });
      const row = h('tr', {}, h('td', { text: item.label }), current,
        h('td', { class: 'mono', text: item.rangeLabel || '—' }));
      return { item, current, row };
    });
    const referencePanel = h('details', { class: 'signal-disclosure signal-reference' },
      h('summary', {}, h('span', { text: 'Reference ranges' }),
        h('span', { class: 'signal-summary-hint', text: 'Compare current readings with expected operation' })),
      sec.referenceNote && h('p', { class: 'note', text: sec.referenceNote }),
      h('div', { class: 'table-wrap' }, h('table', { class: 'signal-reference-table' },
        h('thead', {}, h('tr', {}, h('th', { text: 'Measurement' }), h('th', { text: 'Current value' }),
          h('th', { text: 'Reference range' }))),
        h('tbody', {}, references.map((entry) => entry.row)))));

    const metricClass = 'signal-metrics metrics-' + metrics.length;
    const card = h('section', { class: 'card span2 signal-card' }, sec.title && h('h2', { text: sec.title }),
      sectionIntro(sec), h('div', { class: metricClass, 'aria-label': sec.ariaLabel || 'Current optical readings' },
        metrics.map((entry) => entry.node)),
      h('div', { class: 'signal-disclosures' }, detailPanel, referencePanel));
    const refresh = async () => {
      let d = {}, loading = false;
      const groups = sec.groups || [sec.group];
      for (const group of groups) {
        try { const part = await api('/api/status/' + group); loading = loading || !!part.loading; Object.assign(d, part); }
        catch (e) { /* keep the other group */ }
      }
      for (const { item, value, stateLabel, node } of metrics) {
        const raw = getPath(d, item.path);
        value.textContent = applyFmt(item.fmt, raw);
        const numeric = raw == null || raw === '' ? NaN : Number(raw);
        node.classList.remove('good', 'bad', 'unavailable');
        if (!Number.isFinite(numeric)) {
          node.classList.add('unavailable'); stateLabel.textContent = fmt('Unavailable');
        } else if (item.range && numeric < item.range[0]) {
          node.classList.add('bad'); stateLabel.textContent = fmt(item.lowLabel || 'Below reference');
        } else if (item.range && numeric > item.range[1]) {
          node.classList.add('bad'); stateLabel.textContent = fmt(item.highLabel || 'Above reference');
        } else {
          node.classList.add('good'); stateLabel.textContent = fmt(item.okLabel || 'Within reference');
        }
      }
      for (const { item, value } of details) {
        const raw = getPath(d, item.path);
        const unit = raw == null || raw === '' ? '' : (item.unit ? ' ' + item.unit : '');
        value.textContent = applyFmt(item.fmt, raw) + unit;
      }
      for (const { item, current, row } of references) {
        const raw = getPath(d, item.path);
        const unit = raw == null || raw === '' ? '' : (item.unit ? ' ' + item.unit : '');
        const numeric = raw == null || raw === '' ? NaN : Number(raw);
        current.textContent = applyFmt(item.fmt, raw) + unit;
        const outside = Number.isFinite(numeric) && item.range && (numeric < item.range[0] || numeric > item.range[1]);
        row.classList.toggle('outside', !!outside);
      }
      return !loading;
    };
    return { node: card, refresh };
  },

  form(sec, sid) {
    const controls = groupedFields(sec.fields, null, { togglesLast: sec.togglePosition === 'bottom' });
    const inputs = controls.inputs;
    wireShowIf(inputs);
    const note = h('span', { class: 'note', role: 'status' });
    const card = h('section', { class: 'card fillcard' + (sec.span2 === false ? '' : ' span2') }, sec.title && h('h2', { text: sec.title }), sectionIntro(sec), controls.node, h('div', { class: 'actions formnote' }, note));
    let baseline = null;
    function capture() {
      const summary = [], values = {}, kv = [];
      for (const { f, inp, lab } of inputs) {
        const raw = String(fieldVal(f, inp));
        const v = lab.hidden && baseline && f.key in baseline ? baseline[f.key] : raw;
        values[f.key] = v; kv.push([f.key, v]);
        if (!lab.hidden) summary.push([f.label || f.key, sumVal(f, v, inp)]);
      }
      const error = inputConstraintError(inputs, false);
      return { label: sec.title || 'settings', reboot: !!sec.reboot, summary, error, values,
        base: baseline ? Object.assign({}, baseline) : null,
        warning: reviewWarningFor(sec, values),
        commit: async () => { try { for (const [k, v] of kv) await api('/api/cfg', 'POST', { key: k, val: v });
          await api('/api/commit', 'POST', {}); return { ok: true }; } catch (e) { return { ok: false, error: e.message }; } } };
    }
    const mark = () => {
      const staged = capture(), dirty = !sameFieldValues(staged.values, baseline);
      card.classList.toggle('dirty', dirty); stageSet(sid, dirty ? staged : null);
    };
    for (const { inp } of inputs) { inp.addEventListener('input', mark); inp.addEventListener('change', mark); }
    async function load() {
      await loadOptionSources(inputs);
      const st = stageGet(sid);
      if (st && st.values) {
        baseline = st.base || null;
        for (const { f, inp } of inputs) if (f.key in st.values) setInputVal(inp, f, st.values[f.key]);
        card.classList.add('dirty'); return;
      }
      for (const { f, inp } of inputs) { if (stageGet(sid)) return;   /* user staged an edit mid-load — keep it */
        try { const d = await api('/api/cfg?key=' + encodeURIComponent(f.key)); setInputVal(inp, f, d.val ?? ''); } catch (e) { /* leave */ } }
      baseline = {}; for (const { f, inp } of inputs) baseline[f.key] = String(fieldVal(f, inp));
      card.classList.remove('dirty');
    }
    load();
    return { node: card };
  },

  actionform(sec, sid) {
    const controls = groupedFields(sec.fields, null, {
      detachSingleToggle: sec.togglePosition === 'heading'
    });
    const inputs = controls.inputs;
    const reShow = wireShowIf(inputs);
    const note = h('span', { class: 'note', role: 'status' });
    const headingToggle = controls.detachedToggle && controls.detachedToggle.querySelector('label.toggle-field');
    if (headingToggle) headingToggle.classList.add('compact-toggle-control');
    const browserTz = sec.browserTimezone ? detectBrowserTimezone() : null;
    const browserTzButton = sec.browserTimezone ? h('button', {
      class: 'ghost small', type: 'button', text: 'Use browser time zone',
      disabled: !browserTz,
      title: browserTz ? fmt('Select {label}', { label: browserTz.label })
        : 'This browser offset is not in the device timezone table'
    }) : null;
    const card = h('section', { class: 'card short fillcard' + (sec.span2 ? ' span2' : '') },
      cardHeading(sec.title, [headingToggle, browserTzButton]), sectionIntro(sec), controls.node,
      h('div', { class: 'actions formnote' }, note));
    let baseline = null;
    /* capture the current field values as a DATA-driven staged change (survives navigation) */
    function capture() {
      const args = { action: sec.action }; const summary = []; const values = {};
      for (const { f, inp, lab } of inputs) {
        const raw = fieldVal(f, inp);
        const v = lab.hidden && baseline && f.name in baseline ? baseline[f.name] : raw;
        args[f.name] = v; values[f.name] = v;
        if (!lab.hidden && !/^confirm$/i.test(f.name)) summary.push([f.label || f.name, sumVal(f, v, inp)]);
      }
      let error = inputConstraintError(inputs, false);
      if (!error && 'confirm' in args) {   // a "confirm" field must equal the new-value field (password forms)
        const t = args.new !== undefined ? args.new : args.newpass !== undefined ? args.newpass : args.password;
        if (args.confirm !== t) error = 'entries do not match';
        delete args.confirm;     // client-side only; not a backend field
      }
      return { label: sec.title || sec.action, reboot: !!sec.reboot, summary, error, values,
        base: baseline ? Object.assign({}, baseline) : null,
        warning: reviewWarningFor(sec, values),
        commit: async () => { if (error) return { ok: false, error };
          try { await api('/api/action', 'POST', args);
            /* optional post-save follow-up (e.g. OMCC "re-register to apply on the OLT now?"): a data-driven
             * confirm that fires a second action. Fire-and-forget — the re-register bounces the link, so the
             * page briefly drops then reconnects; the confirm text warns about that. */
            if (sec.applyLive && state.role === 'admin' && await askConfirm(sec.applyLive.confirm, {
              title: sec.applyLive.confirmTitle || 'Apply saved setting now?',
              confirmLabel: sec.applyLive.confirmLabel || 'Apply now'
            }))
              api('/api/action', 'POST', { action: sec.applyLive.action }).catch(() => {});
            return { ok: true }; }
          catch (e) { return { ok: false, error: e.message }; } } };
    }
    const mark = () => {
      const staged = capture(), dirty = !sameFieldValues(staged.values, baseline);
      card.classList.toggle('dirty', dirty); stageSet(sid, dirty ? staged : null);
    };
    if (browserTzButton && browserTz) browserTzButton.addEventListener('click', () => {
      const timezone = inputs.find(({ f }) => f.name === 'tz_index');
      if (!timezone) return;
      setInputVal(timezone.inp, timezone.f, browserTz.index);
      mark();
      setNote(note, 'Selected ' + browserTz.label + '. Save to apply.');
    });
    for (const { inp } of inputs) { inp.addEventListener('input', mark); inp.addEventListener('change', mark); }
    /* Preload: a pending staged edit (returning to this page) wins over the device values, so
     * unsaved work is never lost on navigation; else preload current values so a no-op Save does
     * NOT clobber un-edited fields (boa's initPage() pre-fills every field). */
    async function load() {
      await loadOptionSources(inputs);
      const st = stageGet(sid);
      if (st && st.values) {
        baseline = st.base || null;
        for (const { f, inp } of inputs) if (f.name in st.values) setInputVal(inp, f, st.values[f.name]);
        if (reShow) reShow(); card.classList.add('dirty'); return;
      }
      if (!sec.load || !sec.load.group) {
        baseline = {}; for (const { f, inp } of inputs) baseline[f.name] = fieldVal(f, inp);
        if (reShow) reShow(); return;
      }
      let d = {}; try { d = await api('/api/status/' + sec.load.group); } catch (e) { return; }
      if (stageGet(sid)) return;   /* user staged an edit while the (slow, e.g. omci_info) fetch was in flight — keep it, don't revert */
      for (const { f, inp } of inputs) { const v = getPath(d, f.loadKey || f.name); if (v !== undefined) setInputVal(inp, f, v); }
      if (reShow) reShow();
      baseline = {}; for (const { f, inp } of inputs) baseline[f.name] = fieldVal(f, inp);
      card.classList.remove('dirty');
    }
    load();
    return { node: card };
  },

  /* Several independent actions can share one task-oriented panel without becoming nested cards.
   * Each block keeps its own load/action/reboot contract and staged-change key, so grouping changes
   * presentation only; permissions and backend behavior remain identical to actionform. */
  actionset(sec, sid) {
    const cols = sec.columns === 3 ? 3 : 2;
    const wrap = h('div', { class: 'settings-grid settings-cols-' + cols +
      (sec.layout ? ' settings-' + sec.layout : '') });
    const isAdmin = state.role === 'admin';
    (sec.items || []).forEach((item, index) => {
      if (state.zrvLegacy && item.hideInLegacy) return;
      if (!isAdmin && (item.role === 'admin' || !item.userWrite)) return;
      const itemSid = sid + ':' + index;
      const controls = groupedFields(item.fields, null, { togglesLast: item.togglePosition === 'bottom' });
      const inputs = controls.inputs;
      const reShow = wireShowIf(inputs);
      const lockNote = h('p', { class: 'setting-lock-note' }); lockNote.hidden = true;
      const block = h('section', { class: 'setting-block' + (item.wide ? ' wide' : '') },
        h('h3', { text: item.title }), sectionIntro(item), lockNote, controls.node);
      let baseline = null;

      function capture() {
        const args = { action: item.action }; const summary = []; const values = {};
        for (const { f, inp, lab } of inputs) {
          const raw = fieldVal(f, inp);
          const v = lab.hidden && baseline && f.name in baseline ? baseline[f.name] : raw;
          args[f.name] = v; values[f.name] = v;
          if (!lab.hidden && !/^confirm$/i.test(f.name)) summary.push([f.label || f.name, sumVal(f, v, inp)]);
        }
        let error = inputConstraintError(inputs, false);
        if (!error && 'confirm' in args) {
          const target = args.new !== undefined ? args.new : args.newpass !== undefined ? args.newpass : args.password;
          if (args.confirm !== target) error = 'entries do not match';
          delete args.confirm;
        }
        return { label: item.title || item.action, reboot: !!item.reboot, summary, error, values,
          base: baseline ? Object.assign({}, baseline) : null,
          warning: reviewWarningFor(item, values),
          commit: async () => {
            if (error) return { ok: false, error };
            try {
              await api('/api/action', 'POST', args);
              if (item.applyLive && state.role === 'admin' && await askConfirm(item.applyLive.confirm, {
                title: item.applyLive.confirmTitle || 'Apply saved setting now?',
                confirmLabel: item.applyLive.confirmLabel || 'Apply now'
              }))
                api('/api/action', 'POST', { action: item.applyLive.action }).catch(() => {});
              return { ok: true };
            } catch (e) { return { ok: false, error: e.message }; }
          } };
      }

      const mark = () => {
        const staged = capture(), dirty = !sameFieldValues(staged.values, baseline);
        block.classList.toggle('dirty', dirty); stageSet(itemSid, dirty ? staged : null);
      };
      for (const { inp } of inputs) {
        inp.addEventListener('input', mark); inp.addEventListener('change', mark);
      }
      function applyLock(data) {
        const rule = item.lockWhen;
        const actual = rule ? getPath(data, rule.path) : false;
        const locked = !!rule && (rule.value === undefined
          ? !!actual
          : String(actual) === String(rule.value));
        const lockText = locked ? String(rule.text || 'This setting is managed by another active option.') : '';
        const asTooltip = !!(rule && rule.tooltip);
        for (const { inp, lab } of inputs) {
          inp.disabled = locked;
          inp.title = '';
          lab.title = '';
          setLockedTooltip(lab, locked && asTooltip, lockText);
        }
        lockNote.hidden = !locked || asTooltip;
        lockNote.textContent = fmt(lockText);
        block.classList.toggle('locked', locked);
      }
      async function load() {
        await loadOptionSources(inputs);
        let data = {};
        if (item.load && item.load.group) {
          try { data = await api('/api/status/' + item.load.group); } catch (e) { data = {}; }
        }
        const staged = stageGet(itemSid);
        if (staged && staged.values) {
          baseline = staged.base || null;
          for (const { f, inp } of inputs)
            if (f.name in staged.values) setInputVal(inp, f, staged.values[f.name]);
          block.classList.add('dirty');
        } else {
          for (const { f, inp } of inputs) {
            const v = getPath(data, f.loadKey || f.name);
            if (v !== undefined) setInputVal(inp, f, v);
          }
          baseline = {}; for (const { f, inp } of inputs) baseline[f.name] = fieldVal(f, inp);
          block.classList.remove('dirty');
        }
        applyLock(data);
        if (reShow) reShow();
      }
      wrap.append(block); load();
    });
    return { node: h('section', { class: 'card span2 settings-card' },
      sec.title && h('h2', { text: sec.title }), sectionIntro(sec), wrap) };
  },

  table(sec) {
    const head = h('tr', {}, sec.columns.map((c) => h('th', { text: c.label })), (sec.del || sec.rowToggle) && h('th'));
    const tbody = h('tbody');
    const empty = h('div', { class: 'empty', text: 'No data.' }); empty.hidden = true;
    const note = h('span', { class: 'note', role: 'status' });
    const gateNote = h('div', { class: 'gate-note' }); gateNote.hidden = true;
    gateNote.append(fmt('Writes are blocked (gate). On the device run: '),
      h('code', { text: '> ' + (sec.gateFile || '/var/config/ont_wan_ok') }),
      fmt(' (creates the gate file; busybox has no touch)'));
    let writable = !sec.gate;
    let editing = null;
    const userProtected = (row) => {
      if (state.role === 'admin' || !Array.isArray(sec.userProtectedTcpPorts)) return false;
      let proto = String(row.proto || '').toLowerCase(), port = Number(row.port);
      if (row.service === 'ssh') { proto = 'tcp'; port = 22; }
      else if (row.service === 'web') { proto = 'tcp'; port = 80; }
      return proto === 'tcp' && sec.userProtectedTcpPorts.map(Number).includes(port);
    };
    const addBtn = h('button', { class: 'small', text: (sec.add && sec.add.label) || 'Add', onClick: () => doAdd() });
    const cancelBtn = h('button', { class: 'ghost small', text: 'Cancel', onClick: () => cancelEdit() }); cancelBtn.hidden = true;

    let addRow = null, addInputs = [], headingToggle = null;
    if (sec.add) {
      const controls = groupedFields(sec.add.fields, 'row table-add-fields', {
        togglesLast: sec.add.togglePosition === 'bottom',
        detachSingleToggle: sec.add.togglePosition === 'actions' || sec.add.togglePosition === 'heading'
      });
      addInputs = controls.inputs;
      if (sec.add.togglePosition === 'heading' && controls.detachedToggle) {
        headingToggle = controls.detachedToggle.querySelector('label.toggle-field');
        if (headingToggle) headingToggle.classList.add('compact-toggle-control');
      }
      for (const { f, inp, lab } of addInputs) {
        if (f.showIf) lab.dataset.showif = JSON.stringify(f.showIf);
        if (f.showIf) inp.dataset.ctl = '';
      }
      // re-evaluate showIf when any controlling input changes
      for (const { inp } of addInputs) inp.addEventListener('change', applyShowIf);
      addRow = h('div', { class: 'table-add' }, controls.node,
        h('div', { class: 'table-add-actions' }, h('span', { class: 'spacer' }),
          sec.add.togglePosition === 'actions' ? controls.detachedToggle : null, cancelBtn, addBtn));
    }
    const card = h('section', { class: 'card span2' }, cardHeading(sec.title, [headingToggle]), sectionIntro(sec),
      addRow, gateNote,
      h('div', { class: 'table-wrap' }, h('table', { class: 'data-table' }, h('thead', {}, head), tbody)), empty,
      sec.add || sec.del ? h('div', { class: 'actions' }, note) : null);

    function applyShowIf() {
      for (const { f, lab } of addInputs) {
        if (!f.showIf) continue;
        let show = true;
        for (const k in f.showIf) {
          const ctl = addInputs.find((x) => x.f.name === k); const want = f.showIf[k];
          const v = ctl ? String(fieldVal(ctl.f, ctl.inp)) : null;
          const ok = ctl && (Array.isArray(want) ? want.map(String).includes(v) : String(want) === v);
          if (!ok) show = false;
        }
        lab.hidden = !show;
      }
      syncToggleDividers(addInputs);
    }
    const refresh = async () => {
      let d = {}; try { d = await api('/api/status/' + sec.group); } catch (e) { return; }
      await loadOptionSources(addInputs);
      const list = getPath(d, sec.listPath) || [];
      if (sec.gate) { writable = d[sec.gate] !== false; gateNote.hidden = writable; }
      tbody.textContent = '';
      for (const row of list) {
        const protectedRow = userProtected(row);
        const rowNode = h('tr', {}, sec.columns.map((c) => {
          const v = getPath(row, c.path);
          if (c.tag) {
            const cls = c.tag === true ? (v ? 'ok' : '') : (c.tag[v] || '');
            return h('td', { dataset: { label: c.label } }, h('span', { class: 'tag ' + cls, text: applyFmt(c.fmt, v) }));
          }
          let shown = applyFmt(c.fmt, v);
          if (!c.fmt) {
            const matchingSelect = addInputs.find(({ f, inp }) =>
              f.name === c.path && inp.tagName === 'SELECT');
            if (matchingSelect) {
              const option = Array.from(matchingSelect.inp.options).find((item) =>
                String(item.value) === String(v));
              if (option) shown = option.textContent;
            }
          }
          return h('td', { class: 'mono', text: shown, dataset: { label: c.label } });
        }));
        if (sec.del || sec.rowToggle) {
          const cell = h('td', { class: 'table-actions', dataset: { label: 'Actions' } });
          if (sec.rowToggle) {
            const on = !!getPath(row, sec.rowToggle.field);
            const tb = h('button', { class: 'ghost small', text: on ? 'Disable' : 'Enable', onClick: () => doToggle(row, on) }); tb.disabled = !writable; cell.append(tb, ' ');
          }
          if (sec.add && sec.del && sec.editable !== false) { const eb = h('button', { class: 'ghost small', text: 'Edit', title: protectedRow ? 'TCP 22 and 80 require an administrator' : '', onClick: () => startEdit(row) }); eb.disabled = !writable || protectedRow; cell.append(eb, ' '); }
          if (sec.del) { const b = h('button', { class: 'danger small', text: 'Delete', title: protectedRow ? 'TCP 22 and 80 require an administrator' : '', onClick: () => doDel(row) }); b.disabled = !writable || protectedRow; cell.append(b); }
          rowNode.append(cell);
        }
        tbody.append(rowNode);
      }
      empty.hidden = list.length > 0;
      applyShowIf();
    };
    function setFieldVal(f, inp, v) {
      setInputVal(inp, f, v);
    }
    function startEdit(row) {            /* load an existing row into the form, switch to Update */
      editing = row;
      for (const { f, inp } of addInputs) if (row[f.name] != null) setFieldVal(f, inp, row[f.name]);
      addBtn.textContent = fmt('Update'); cancelBtn.hidden = false; applyShowIf();
      addBtn.scrollIntoView({ block: 'nearest' });
    }
    function cancelEdit() {
      editing = null; addBtn.textContent = fmt((sec.add && sec.add.label) || 'Add');
      cancelBtn.hidden = true; setNote(note, '');
    }
    async function doAdd() {
      const invalid = inputConstraintError(addInputs, true);
      if (invalid) { setNote(note, invalid, true); return; }
      const args = { action: sec.add.action };
      for (const { f, inp } of addInputs) args[f.name] = fieldVal(f, inp);
      if (userProtected(args)) { setNote(note, 'TCP ports 22 and 80 require an administrator.', true); return; }
      try {
        if (editing && sec.editAction) {
          /* in-place edit: ONE atomic backend call (idx + fields). No add-then-delete pair, so a
           * failed second call can't leave a duplicate. Backend patches the existing row in place. */
          args.action = sec.editAction;
          args[sec.rowKey] = editing[sec.rowKey];
          await api('/api/action', 'POST', args);
          setNote(note, 'updated'); cancelEdit(); refresh(); return;
        }
        /* edit = replace, done NON-destructively: add the new entry FIRST so a failed
         * add can't lose the original (the old entry is only removed once add succeeds). */
        await api('/api/action', 'POST', args);
        if (editing && sec.del) {
          try { await api('/api/action', 'POST', { action: sec.del.action, [sec.del.argName]: editing[sec.rowKey] }); }
          catch (e) { setNote(note, 'added new, but could not remove the old copy — delete it manually', true); cancelEdit(); refresh(); return; }
        }
        setNote(note, editing ? 'updated' : 'added'); cancelEdit(); refresh();
      } catch (e) {
        setNote(note, fmt('failed (original kept): {message}', { message: fmt(e.message) }), true);
      }
    }
    async function doDel(row) {
      if (sec.del.confirm && !await askConfirm(sec.del.confirm, {
        title: sec.del.confirmTitle || 'Delete entry?', confirmLabel: sec.del.confirmLabel || 'Delete', danger: true
      })) return;
      try { await api('/api/action', 'POST', { action: sec.del.action, [sec.del.argName]: row[sec.rowKey] }); refresh(); }
      catch (e) { setNote(note, fmt('failed: {message}', { message: fmt(e.message) }), true); }
    }
    async function doToggle(row, on) {                /* per-row enable/disable (sec.rowToggle) */
      const t = sec.rowToggle;
      try { await api('/api/action', 'POST', { action: on ? t.offAction : t.onAction, [t.argName]: row[t.argKey || sec.rowKey] }); refresh(); }
      catch (e) { setNote(note, fmt('failed: {message}', { message: fmt(e.message) }), true); }
    }
    return { node: card, refresh };
  },

  toggles(sec, sid) {
    const compact = sec.items.length === 1;
    const headerCompact = compact && !!sec.title;
    const wrap = h('div', { class: 'toggle-grid' +
      (compact ? ' single-toggle-grid' : ' divided-toggle-grid') });
    const intros = sectionIntro(sec);
    let card;
    function capture() {
      const changed = items.filter((r) => (r.cb.checked ? 1 : 0) !== r.loaded);
      if (!changed.length) return null;
      const summary = changed.map((r) => [r.it.label, r.cb.checked ? 'on' : 'off']);
      const cmds = changed.map((r) => ({ action: r.it.action, argName: r.it.argName, v: r.cb.checked ? 1 : 0, label: r.it.label }));
      const desired = {}, base = {};
      for (const r of items) { desired[r.it.action] = r.cb.checked; base[r.it.action] = r.loaded; }
      return { label: sec.title || 'toggles', reboot: !!sec.reboot, summary, error: null, desired, base,
        commit: async () => { const errs = [];
          for (const c of cmds) { try { await api('/api/action', 'POST', { action: c.action, [c.argName]: c.v }); } catch (e) { errs.push((c.label || 'toggle') + ': ' + e.message); } }
          return errs.length ? { ok: false, error: errs.join('; ') } : { ok: true }; } };
    }
    const recompute = () => { const dirty = items.some((r) => (r.cb.checked ? 1 : 0) !== r.loaded); card.classList.toggle('dirty', dirty); stageSet(sid, dirty ? capture() : null); };
    const items = sec.items.map((it) => {
      const cb = h('input', { type: 'checkbox', class: 'toggle', role: 'switch' });
      const rec = { it, cb, loaded: 0 };
      cb.addEventListener('change', recompute);   /* stage only — no auto-apply */
      rec.label = h('label', { class: 'field toggle-field' +
        (headerCompact ? ' compact-toggle-control' : '') }, h('span', { text: it.label }), cb);
      wrap.append(rec.label);
      return rec;
    });
    card = h('section', { class: 'card short toggle-card' +
      (headerCompact ? ' compact-toggle-card' : ' fillcard') +
      (intros.length ? ' has-intro' : '') + (sec.span2 ? ' span2' : '') },
      headerCompact ? cardHeading(sec.title, [items[0].label]) : sec.title && h('h2', { text: sec.title }),
      intros, headerCompact ? null : wrap);
    /* restore a staged edit for this toggle card (returning to the page) — desired state + baseline */
    { const st = stageGet(sid); if (st && st.desired) for (const r of items) if (r.it.action in st.desired) { r.cb.checked = !!st.desired[r.it.action]; r.loaded = st.base[r.it.action]; } }
    const refresh = async () => {
      /* each item reads from it.group (falling back to sec.group), so one card can hold
       * toggles backed by different status groups (e.g. multicast proxy + snooping). */
      const groups = {}, wanted = [];
      for (const { it } of items) {
        const stateGroup = it.group || sec.group;
        const lockGroup = it.lockWhenEmpty && (it.lockWhenEmpty.group || stateGroup);
        if (stateGroup) wanted.push(stateGroup);
        if (lockGroup) wanted.push(lockGroup);
      }
      for (const g of [...new Set(wanted)]) {
        try { groups[g] = await api('/api/status/' + g); } catch (e) { /* skip this group */ }
      }
      for (const rec of items) {
        const d = groups[rec.it.group || sec.group]; if (!d) continue;
        const lock = rec.it.lockWhenEmpty;
        const lockData = lock && groups[lock.group || rec.it.group || sec.group];
        const paths = lock && (Array.isArray(lock.paths) ? lock.paths : [lock.path || 'rules']);
        const entryCount = lockData && paths.reduce((sum, path) => {
          const rows = getPath(lockData, path);
          return sum + (Array.isArray(rows) ? rows.length : 0);
        }, 0);
        const locked = !!(lockData && entryCount === 0);
        rec.cb.disabled = locked;
        if (locked) {
          const why = lock.text || 'Add at least one entry before enabling this feature.';
          rec.label.title = '';
          setLockedTooltip(rec.label, true, why);
          rec.label.setAttribute('aria-disabled', 'true');
          rec.cb.checked = false;
          rec.loaded = 0;
          continue;
        }
        rec.label.title = '';
        setLockedTooltip(rec.label, false, '');
        rec.label.removeAttribute('aria-disabled');
        if (document.activeElement === rec.cb) continue;                 /* user editing */
        if ((rec.cb.checked ? 1 : 0) !== rec.loaded) continue;           /* staged change pending — keep it */
        const cur = !!getPath(d, rec.it.path); rec.cb.checked = cur; rec.loaded = cur ? 1 : 0;
      }
      recompute();
      return !Object.values(groups).some((d) => d && d.loading);
    };
    return { node: card, refresh };
  },

  actions(sec) {
    const controls = actionControls(sec);
    const intros = sectionIntro(sec);
    return { node: h('section', { class: 'card command-card' + (intros.length ? ' has-intro' : '') + (sec.span2 ? ' span2' : '') },
      cardHeading(sec.title, controls.buttons), intros, controls.result) };
  },

  /* Service port control. SSH exposes Start/Restart/Stop; the web server only exposes Restart
   * after a port edit so the active management UI cannot disable itself. */
  service(sec) {
    const isSsh = sec.group === 'ssh';
    const stat = h('span', { class: 'note', role: 'status' });
    const note = h('span', { class: 'note', role: 'status' });
    const port = h('input', { type: 'number', min: '1', max: '65535', step: '1' });
    let loadedPort = null;
    let running = false;
    let busy = false;

    function parsedPort() {
      const rawPort = String(port.value);
      const p = Number(rawPort);
      return /^\d+$/.test(rawPort) && Number.isInteger(p) && p >= 1 && p <= 65535 ? p : null;
    }
    function portChanged() {
      const p = parsedPort();
      return p != null && loadedPort != null && p !== loadedPort;
    }
    function syncAction() {
      const valid = parsedPort() != null;
      const changed = portChanged();
      if (isSsh) {
        apply.textContent = fmt(running ? (changed ? 'Restart' : 'Stop') : 'Start');
        apply.className = running && !changed ? 'danger small' : 'ghost small';
        apply.disabled = busy || (!running || changed) && !valid;
      } else {
        apply.textContent = fmt('Restart');
        apply.className = 'ghost small';
        apply.disabled = busy || !valid || !changed;
      }
    }
    async function applyService() {
      const p = parsedPort();
      const changed = portChanged();
      if (p == null) {
        setNote(note, fmt('Port must be a whole number from 1 to 65535.'), true); return;
      }
      const enable = isSsh ? (!running || changed) : true;
      if (isSsh && !enable && sec.warn && !await askConfirm(sec.warn, {
        title: 'Stop SSH?', confirmLabel: 'Stop SSH', danger: true
      })) return;
      const verb = isSsh ? (enable ? (running ? 'restarting' : 'starting') : 'stopping') : 'restarting';
      busy = true; syncAction(); setNote(note, fmt(verb) + '\u2026');
      try {
        await api('/api/action', 'POST', { action: sec.action, enabled: enable ? 1 : 0, port: p });
        loadedPort = p;
        if (isSsh) {
          running = enable;
          setNote(note, enable ? (changed ? 'SSH restarted.' : 'SSH started.') : 'SSH stopped.');
        } else {
          setNote(note, fmt('Web server restarting on port {port}…', { port: p }));
          setTimeout(() => { location.port = p === 80 ? '' : String(p); }, 1500);
        }
      } catch (e) { setNote(note, fmt('failed: {message}', { message: fmt(e.message) }), true); }
      busy = false; syncAction();
    }
    const apply = h('button', { class: 'ghost small', text: isSsh ? 'Start' : 'Restart', onClick: applyService });
    port.addEventListener('input', syncAction);
    port.addEventListener('change', syncAction);
    const refresh = async () => {
      try {
        const d = await api('/api/status/' + sec.group);
        const edited = loadedPort != null && String(port.value) !== String(loadedPort);
        if (!edited && document.activeElement !== port) {
          port.value = d.port || '';
          loadedPort = d.port || null;
        }
        running = isSsh ? !!d.running : !!d.enabled;
        setNote(stat, running || !isSsh
          ? fmt('Running on port {port}', { port: d.port })
          : 'Stopped');
        syncAction();
      } catch (e) { /* keep */ }
    };
    syncAction();
    refresh();
    return { node: h('section', { class: 'card' + (sec.span2 === false ? '' : ' span2') },
      cardHeading(sec.title, [apply]), sectionIntro(sec),
      h('div', { class: 'form-grid service-fields' }, labelFor(sec.portLabel || 'Port', port)),
      h('div', { class: 'actions formnote service-status' }, stat, note)), refresh };
  },

  diag(sec) {
    const tool = makeInput({ type: 'select', options: [['ping', 'ping'], ['traceroute', 'traceroute'], ['ping6', 'ping6'], ['traceroute6', 'traceroute6']] });
    const target = h('input', { class: 'mono', placeholder: '8.8.8.8 or host' });
    const out = h('pre', { class: 'diag-out' }); out.hidden = true;
    const run = h('button', { text: 'Run', onClick: async () => {
      const t = target.value.trim(); out.hidden = false;
      if (!t) { out.textContent = fmt('Enter a target.'); return; }
      if (!validHostOrIP(t)) { out.textContent = fmt('Enter a valid hostname or IP address.'); return; }
      out.textContent = fmt('Running {tool} {target}…', { tool: tool.value, target: t }); run.disabled = true;
      try {
        await api('/api/diag', 'POST', { tool: tool.value, target: t });
        /* server runs the tool DETACHED (never blocks the daemon); poll for output until it finishes
         * (~30s hard cap). Output streams in as replies arrive. */
        let last = '';
        for (let i = 0; i < 40; i++) {
          await new Promise((r) => setTimeout(r, 1000));
          const d = await api('/api/diag_progress');
          if (d.output) { last = d.output; out.textContent = last; }
          if (!d.running) break;
        }
        if (!last) out.textContent = fmt('(no output)');
      } catch (e) { out.textContent = fmt('error: {message}', { message: fmt(e.message) }); } finally { run.disabled = false; }
    } });
    const row = h('div', { class: 'row' }, labelFor('Tool', tool, true), labelFor('Target', target), run);
    return { node: h('section', { class: 'card' + (sec.span2 === false ? '' : ' span2') }, sec.title && h('h2', { text: sec.title }), row, out) };
  },

  backup(sec) {
    const note = h('span', { class: 'note', role: 'status' });
    const dl = h('button', { class: 'ghost', text: 'Download backup', onClick: () => {
      const a = document.createElement('a'); a.href = '/api/backup'; a.download = 'ont-config.bin';
      document.body.appendChild(a); a.click(); a.remove();
    } });
    const picker = filePicker(), file = picker.input;
    const up = h('button', { class: 'danger', text: 'Restore + reboot', onClick: async () => {
      if (!file.files || !file.files[0]) { setNote(note, 'choose a backup file', true); return; }
      if (!await askConfirm('Current settings will be replaced and the device will restart.', {
        title: 'Restore configuration?', confirmLabel: 'Restore and reboot', danger: true
      })) return;
      try {
        const buf = await file.files[0].arrayBuffer();
        const r = await fetch('/api/restore', { method: 'POST', credentials: 'same-origin',
          headers: { 'X-CSRF-Token': state.csrf, 'Content-Type': 'application/octet-stream' }, body: buf });
        const d = await r.json().catch(() => ({}));
        if (r.ok) {
          setNote(note, 'restored — device rebooting');
          rebootWait('Configuration restore');
        }
        else setNote(note, d.error || ('HTTP ' + r.status), true);
      } catch (e) { setNote(note, fmt('failed: {message}', { message: fmt(e.message) }), true); }
    } });
    const actions = state.zrvLegacy ? [dl] : [dl, up];
    const restoreRow = state.zrvLegacy ? null
      : h('div', { class: 'row' },
          h('label', { class: 'field' }, h('span', { text: 'Restore from file' }), picker.node));
    return { node: h('section', { class: 'card' + (sec.span2 === false ? '' : ' span2') },
      cardHeading(sec.title, actions),
      h('p', { class: 'note', text: state.zrvLegacy
        ? 'Download is available. Restoring configuration is disabled in Legacy mode.'
        : 'Download the current configuration or restore a saved copy.' }),
      restoreRow, note) };
  },

  fwupgrade(sec) {
    const note = h('span', { class: 'note', role: 'status' });
    const picker = filePicker(), file = picker.input;

    /* Inspect the small outer tar in the browser before the upload tears down services on the
     * RAM-tight ONT. This is only a compatibility hint; the device still performs the authoritative
     * version/checksum validation. Reading at most the accepted 6 MiB here is cheap on the client. */
    async function matchesInstalledFirmware(f) {
      const bytes = new Uint8Array(await f.arrayBuffer());
      const text = (start, length) => {
        let end = start;
        while (end < start + length && bytes[end] !== 0) end++;
        return new TextDecoder('ascii').decode(bytes.subarray(start, end)).trim();
      };
      let offset = 0;
      while (offset + 512 <= bytes.length) {
        let empty = true;
        for (let i = offset; i < offset + 512; i++) if (bytes[i] !== 0) { empty = false; break; }
        if (empty) break;
        const name = text(offset, 100);
        const prefix = text(offset + 345, 155);
        const rawSize = text(offset + 124, 12).replace(/\s/g, '');
        if (!name || !/^[0-7]+$/.test(rawSize)) return false;
        const size = parseInt(rawSize, 8);
        if (!Number.isSafeInteger(size) || size < 0) return false;
        const path = (prefix ? prefix + '/' : '') + name;
        if (path.replace(/^\.\//, '').split('/').pop() === 'zrv1.meta') return true;
        offset += 512 + Math.ceil(size / 512) * 512;
      }
      return false;
    }

    /* Step 2: upload + flash + auto-reboot, shown in a progress overlay (same look as Apply/Reboot). */
    function runUpgrade(f, allowForeign) {
      const msg  = h('p', { class: 'reboot-msg', text: 'Step 1 of 2 · Uploading… 0%' });
      const fill = h('div', { class: 'progbar-fill' });
      const bar  = h('div', { class: 'progbar', role: 'progressbar', 'aria-valuemin': '0', 'aria-valuemax': '100', 'aria-valuenow': '0' }, fill);
      const box  = h('div', { class: 'reboot-box' }, h('h3', { text: 'Upgrading firmware' }), msg, bar);
      const ov   = h('div', { class: 'reboot-overlay' }, box);
      document.body.append(ov);
      let shown = 0, barFrame = 0;
      /* Browsers batch upload-progress events and the ONT is intentionally polled rather than
       * streamed while flashing. Interpolate only up to the latest CONFIRMED value: this removes
       * visual jumps without predicting progress or letting a stalled write appear to advance. */
      const setProgress = (target, onFrame, duration) => {
        target = Math.max(0, Math.min(100, Number(target) || 0));
        cancelAnimationFrame(barFrame);
        const start = shown, delta = target - start, began = performance.now();
        const ms = duration == null ? Math.min(1000, Math.max(500, Math.abs(delta) * 22)) : duration;
        const draw = (now) => {
          const t = ms <= 0 ? 1 : Math.min(1, (now - began) / ms);
          shown = start + delta * t;
          fill.style.width = shown.toFixed(2) + '%';
          bar.setAttribute('aria-valuenow', String(Math.round(shown)));
          if (onFrame) onFrame(Math.round(shown));
          if (t < 1) barFrame = requestAnimationFrame(draw);
        };
        barFrame = requestAnimationFrame(draw);
      };
      const fail = (m) => { msg.textContent = fmt(m); msg.style.color = 'var(--bad)'; fill.style.background = 'var(--bad)';
        box.append(h('div', { class: 'review-actions' }, h('button', { text: 'Close', onClick: () => ov.remove() }))); };
      const pollFlash = () => {
        setProgress(0, null, 0);
        msg.textContent = fmt('Step 2 of 2 · Flashing firmware — do not power off…');
        let finished = false, polling = false;   /* never stack status reads on the RAM-tight device */
        const iv = setInterval(async () => {
          if (finished) { clearInterval(iv); return; }
          if (polling) return;
          polling = true;
          /* The streamed upload uses a manually drained HTTP connection. The server closes it
           * after replying, but also time out a stale/reused socket here so one hung read cannot
           * hold `polling` forever and freeze the bar at 0%. */
          const controller = new AbortController();
          const timeout = setTimeout(() => controller.abort(), 3000);
          let p;
          try {
            p = await _apiFetch('/api/fw_progress?_=' + Date.now(), 'GET', null, controller.signal);
          } catch (e) {
            return;                                  /* next interval retries on a fresh connection */
          } finally {
            clearTimeout(timeout);
            polling = false;
          }
          if (finished) return;                  /* another tick reached done/failed while we awaited */
          setProgress(p.percent || 0);
          if (p.state === 'done') {
            finished = true; clearInterval(iv);
            setProgress(100, null, 300); fill.style.background = 'var(--good)';
            msg.textContent = fmt('Flashed to the inactive bank — rebooting to apply…');
            /* auto-reboot into the newly-flashed bank, then hand off to the reboot-wait screen */
            setTimeout(() => { api('/api/action', 'POST', { action: 'reboot' }).catch(() => {}); ov.remove(); rebootWait('Firmware upgrade'); }, 1000);
          } else if (p.state === 'failed') {
            finished = true; clearInterval(iv);
            fail(fmt('Firmware flash failed — active bank left intact. Try again.'));
          } else {
            msg.textContent = fmt('Step 2 of 2 · {phase}…{eta}', {
              phase: fmt(p.phase || 'Flashing'),
              eta: p.eta ? fmt('  ~{seconds}s left', { seconds: p.eta }) : ''
            });
          }
        }, 750);
      };
      const xhr = new XMLHttpRequest();
      xhr.open('POST', '/api/fw_upgrade');
      xhr.setRequestHeader('X-CSRF-Token', state.csrf);
      xhr.setRequestHeader('Content-Type', 'application/octet-stream');
      if (allowForeign) xhr.setRequestHeader('X-ZRV1-Allow-Foreign', '1');
      xhr.withCredentials = true;
      xhr.upload.onprogress = (e) => { if (e.lengthComputable) { const p = Math.round(e.loaded * 100 / e.total);
        setProgress(p, (shownPct) => {
          msg.textContent = fmt('Step 1 of 2 · Uploading… {percent}%', { percent: shownPct });
        }); } };
      xhr.onload = () => { let d = {}; try { d = JSON.parse(xhr.responseText || '{}'); } catch (e) {}
        if (xhr.status >= 200 && xhr.status < 300 && d.flashing) {
          setProgress(100, (shownPct) => {
            msg.textContent = fmt('Step 1 of 2 · Uploading… {percent}%', { percent: shownPct });
          }, 600);
          setTimeout(pollFlash, 700);
        }
        else fail(d.error || ('Upload rejected (HTTP ' + xhr.status + ')')); };
      xhr.onerror = () => fail('Upload failed (connection lost)');
      xhr.send(f);
    }

    /* Step 1: locked mode refuses a foreign image before upload. Legacy mode
     * deliberately uses the same ordinary confirmation as a signed update. */
    function confirmUpgrade(f, compatible) {
      if (!compatible && !state.zrvLegacy) {
        const blocked = h('div', { class: 'reboot-overlay' },
          h('div', { class: 'reboot-box', role: 'dialog', 'aria-modal': 'true' },
            h('h3', { text: 'Firmware cannot be flashed' }),
            h('p', { class: 'reboot-msg',
              text: 'ZRVBoot is locked and this is not a signed ZRV1 firmware package. The file will not be uploaded or written.' }),
            h('div', { class: 'review-actions' },
              h('button', { text: 'Close', onClick: () => blocked.remove() }))));
        document.body.append(blocked);
        return;
      }
      const ov = h('div', { class: 'reboot-overlay' },
        h('div', { class: 'reboot-box' },
          h('h3', { text: 'Upgrade firmware' }),
          h('p', { class: 'reboot-msg', text: 'The device will reboot automatically after flashing to apply the new firmware. The image is written to the INACTIVE bank first, so the current firmware stays as a failsafe. Do not power off during flashing.' }),
          h('div', { class: 'review-actions' },
            h('button', { class: 'ghost', text: 'Cancel', onClick: () => ov.remove() }),
            h('button', { class: 'danger', text: 'Proceed', onClick: () => {
              ov.remove(); runUpgrade(f, !compatible && state.zrvLegacy);
            } }))));
      document.body.append(ov);
    }

    const btn = h('button', { class: 'danger', text: 'Upload & flash firmware', onClick: async () => {
      if (!file.files || !file.files[0]) { setNote(note, 'choose a firmware image', true); return; }
      btn.disabled = true; setNote(note, 'checking firmware image…');
      try {
        const compatible = await matchesInstalledFirmware(file.files[0]);
        note.textContent = '';
        confirmUpgrade(file.files[0], compatible);
      } catch (e) {
        setNote(note, 'could not inspect image: ' + e.message, true);
      } finally { btn.disabled = false; }
    } });

    return { node: h('section', { class: 'card' + (sec.span2 === false ? '' : ' span2') }, cardHeading(sec.title, [btn]),
      h('p', { class: 'note', text: 'Flash a validated image to the inactive bank. The device restarts automatically when complete.' }),
      h('details', { class: 'tech-details' }, h('summary', { text: 'Technical details' }),
        h('p', { class: 'note', text: 'The image version and checksum are verified before the inactive kernel/rootfs pair is written. The active bank remains available as the fallback.' })),
      h('div', { class: 'row' }, h('label', { class: 'field' }, h('span', { text: 'Firmware image' }), picker.node)), note) };
  },

  bootsecurity(sec) {
    const value = (label) => h('dd', { class: 'bootsecurity-value', text: label || '—' });
    const version = value();
    const built = value();
    const device = value();
    const enforcement = value();
    const ticketId = value();
    const ticketRow = h('div', {}, h('dt', { text: 'Legacy authorization' }), ticketId);
    const stateTag = h('span', { class: 'tag', text: 'Loading…' });
    const summary = h('div', { class: 'bootsecurity-summary' },
      h('div', { class: 'bootsecurity-state' },
        h('span', { class: 'bootsecurity-label', text: 'Current mode' }),
        stateTag),
      h('dl', { class: 'bootsecurity-facts' },
        h('div', {}, h('dt', { text: 'ZRVBoot' }), version),
        h('div', {}, h('dt', { text: 'Bootloader built' }), built),
        h('div', {}, h('dt', { text: 'Device MAC' }), device),
        h('div', {}, h('dt', { text: 'Boot protection' }), enforcement),
        ticketRow));
    const ticket = h('textarea', {
      class: 'mono bootsecurity-ticket', rows: 3, spellcheck: 'false',
      autocomplete: 'off', autocapitalize: 'none',
      placeholder: 'Paste the device-bound Legacy mode ticket'
    });
    const ticketField = h('label', { class: 'field bootsecurity-ticket-field' },
      h('span', { text: 'Legacy mode ticket' }), ticket);
    const note = h('span', { class: 'note', role: 'status' });
    const action = h('button', { class: 'danger small', text: 'Enter Legacy mode' });
    let current = null;
    let busy = false;

    function syncAction() {
      const legacy = current && current.zrvboot_mode === 'legacy';
      action.textContent = fmt(legacy ? 'Relock ZRVBoot' : 'Enter Legacy mode');
      action.className = legacy ? 'small' : 'danger small';
      action.disabled = busy || !current || !current.zrvboot_valid ||
        !current.zrvboot_legacy_supported;
      ticketField.hidden = !!legacy;
    }

    async function changeMode() {
      if (!current || busy) return;
      const legacy = current.zrvboot_mode === 'legacy';
      if (!legacy && !ticket.value.trim()) {
        setNote(note, 'Paste the ticket issued for this device.', true);
        ticket.focus();
        return;
      }
      const confirmed = await askConfirm(legacy
        ? 'ZRVBoot will verify a complete signed ZRV1 firmware bank, remove the Legacy mode ticket from both boot environments, and restart the device.'
        : 'Entering Legacy mode erases the current configuration and restores factory defaults. Identity and cloning changes will be disabled, SSH will become read-only, and the ONT will restart. The device-bound Legacy ticket remains active until you relock ZRVBoot.', {
        title: legacy ? 'Relock ZRVBoot?' : 'Enter Legacy mode?',
        confirmLabel: legacy ? 'Verify and relock' : 'Reset and enter Legacy mode',
        danger: !legacy
      });
      if (!confirmed) return;
      busy = true;
      syncAction();
      setNote(note, legacy ? 'Verifying signed firmware bank…' : 'Validating device ticket…');
      try {
        await api(legacy ? '/api/zrvboot/relock' : '/api/zrvboot/legacy',
          'POST', legacy ? {} : { ticket: ticket.value.trim() });
        ticket.value = '';
        setNote(note, legacy ? 'Relocked. Restarting…'
          : 'Legacy mode enabled. Restoring factory defaults and restarting…');
        rebootWait('Boot security');
      } catch (e) {
        setNote(note, e.message, true);
        busy = false;
        syncAction();
      }
    }
    action.addEventListener('click', changeMode);

    const refresh = async () => {
      try {
        const data = await api('/api/status/zrvboot');
        current = data;
        const legacy = data.zrvboot_mode === 'legacy';
        stateTag.textContent = fmt(data.zrvboot_status || 'Unknown');
        stateTag.className = 'tag ' +
          (legacy ? 'warn' : data.zrvboot_status === 'Locked' ? 'ok' : 'bad');
        version.textContent = data.zrvboot_version || '—';
        built.textContent = FMT.iso8601(data.zrvboot_build_epoch);
        device.textContent = data.zrvboot_device_mac || '—';
        enforcement.textContent = data.zrvboot_enforcement === 'mandatory-stage2'
          ? fmt('Signed ZRV1 firmware only')
          : data.zrvboot_enforcement === 'legacy-ticket'
            ? fmt('Legacy firmware allowed')
            : fmt(data.zrvboot_enforcement || 'Unknown');
        ticketId.textContent = data.zrvboot_ticket_id || '—';
        ticketRow.hidden = !legacy;
        if (!data.zrvboot_legacy_supported)
          setNote(note, 'Legacy mode requires ZRVBoot 1.3 or newer.', true);
        else if (data.zrvboot_legacy_state === 'environment-mismatch')
          setNote(note, 'Boot environments disagree. ZRVBoot will remain locked.', true);
        else
          setNote(note, legacy
            ? 'Legacy firmware is allowed. Identity settings are reset and locked; SSH is read-only.'
            : 'Only complete firmware banks signed for ZRV1 can boot.');
        syncAction();
      } catch (e) {
        current = null;
        setNote(note, e.message, true);
        syncAction();
      }
    };
    syncAction();
    refresh();
    return { node: h('section', {
      class: 'card bootsecurity-card' + (sec.span2 === false ? '' : ' span2')
    }, cardHeading(sec.title, [action]),
      h('p', { class: 'note', text: 'Control the boot policy without making the bootloader partition writable.' }),
      summary, ticketField,
      h('details', { class: 'tech-details' },
        h('summary', { text: 'How Legacy mode works' }),
        h('p', { class: 'note', text: 'A signed ticket is bound to this device MAC and must match in both redundant U-Boot environments. Relocking is allowed only after a complete signed firmware bank passes signature and content verification.' })),
      h('div', { class: 'actions formnote' }, note)), refresh };
  },

  /* read-only table: fetch sec.group, render the array at sec.path as rows of sec.columns */
  rowtable(sec) {
    const head = h('tr', {}, sec.columns.map((c) => h('th', { text: c.label })));
    const tbody = h('tbody');
    const empty = h('div', { class: 'empty', text: 'No entries.' }); empty.hidden = true;
    let refresh;
    const controls = actionControls(sec, () => refresh && refresh());
    const card = h('section', { class: 'card span2' }, cardHeading(sec.title, controls.buttons),
      sectionIntro(sec),
      h('div', { class: 'table-wrap' }, h('table', { class: 'data-table' }, h('thead', {}, head), tbody)), empty, controls.result);
    refresh = async () => {
      let d = {}; try { d = await api('/api/status/' + sec.group); } catch (e) { return; }
      if (d.loading) {
        tbody.textContent = ''; empty.textContent = fmt('Loading…'); empty.hidden = false;
        return false;
      }
      const excludes = Array.isArray(sec.excludeRows) ? sec.excludeRows : [];
      const rows = (getPath(d, sec.path) || []).filter((row) => !excludes.some((rule) => {
        const values = Array.isArray(rule.values) ? rule.values : [rule.value];
        return values.filter((value) => value != null).map(String).includes(String(getPath(row, rule.path)));
      }));
      tbody.textContent = ''; empty.textContent = fmt('No entries.'); empty.hidden = rows.length > 0;
      for (const r of rows) {
        tbody.append(h('tr', {}, sec.columns.map((c) => {
          const v = applyFmt(c.fmt, getPath(r, c.path));
          return h('td', { class: c.mono === false ? '' : 'mono', dataset: { label: c.label } }, document.createTextNode(v == null ? '—' : v));
        })));
      }
      return true;
    };
    return { node: card, refresh };
  },

  telemetrydelivery(sec, sid) {
    const transportKey = 'telemetry.transport';
    const shared = (sec.sharedFields || []).map(fieldRecord);
    const http = (sec.httpFields || []).map(fieldRecord);
    const mqtt = (sec.mqttFields || []).map(fieldRecord);
    const retain = fieldRecord(sec.mqttRetain || {
      label: 'Retain latest snapshot', key: 'telemetry.mqtt_retain', type: 'checkbox', default: '1'
    });
    const topicMode = fieldRecord(sec.topicMode || {
      label: 'Topic layout', key: 'telemetry.topic_mode', type: 'select',
      options: [['separate', 'Separate topics'], ['single', 'Single template']], default: 'separate'
    });
    const topics = (sec.topics || []).map((topic, index) => {
      const input = h('input', {
        type: 'text', class: 'mono', maxlength: '127', value: topic.default || '',
        'aria-label': topic.label + ' topic template'
      });
      const enabled = h('input', {
        type: 'checkbox', class: 'toggle', role: 'switch',
        'aria-label': 'Publish ' + topic.label
      });
      const preview = h('code', { class: 'mono' });
      const field = h('div', { class: 'telemetry-topic-template' }, input,
        h('div', { class: 'telemetry-topic-preview' },
          h('span', { text: 'Preview' }), preview));
      const row = h('div', { class: 'telemetry-topic-row' },
        h('div', { class: 'telemetry-topic-copy' },
          h('strong', { text: topic.label }),
          topic.description && h('span', { text: topic.description })),
        h('label', { class: 'telemetry-stream-toggle' },
          h('span', { class: 'sr-only', text: 'Publish ' + topic.label }), enabled),
        field);
      return { topic, index, input, enabled, preview, field, row };
    });
    const singleDef = sec.singleTopic || {
      label: 'All streams', key: 'telemetry.topic_single',
      kind: 'telemetry', default: 'openpon/{station_id}/{kind}'
    };
    const singleInput = h('input', {
      type: 'text', class: 'mono', maxlength: '127', value: singleDef.default,
      'aria-label': 'Shared topic template'
    });
    const singlePreview = h('code', { class: 'mono' });
    const singleRow = h('div', { class: 'telemetry-topic-row telemetry-single-topic' },
      h('div', { class: 'telemetry-topic-copy' },
        h('strong', { text: singleDef.label || 'All streams' }),
        h('span', { text: 'The {kind} variable identifies each stream' })),
      h('div', { class: 'telemetry-topic-template' }, singleInput,
        h('div', { class: 'telemetry-topic-preview' },
          h('span', { text: 'Preview' }), singlePreview)));
    const streamMapKey = sec.streamMapKey || 'telemetry.streammap';
    const defaultStreamMap = String(sec.defaultStreamMap || '').padEnd(topics.length, '1').slice(0, topics.length);
    const transportButtons = {};
    const transportControl = h('span', {
      class: 'telemetry-transport-control', role: 'group', 'aria-label': 'Delivery transport'
    });
    for (const value of ['http', 'mqtt']) {
      const button = h('button', {
        type: 'button', class: 'telemetry-transport-option',
        text: value.toUpperCase(), 'aria-pressed': 'false'
      });
      transportButtons[value] = button;
      transportControl.append(button);
    }

    function fieldRecord(field) {
      const f = Object.assign({}, field);
      const inp = makeInput(f);
      const lab = labelFor(f.label, inp);
      if (f.type === 'password') inp.setAttribute('autocomplete', 'new-password');
      return { f, inp, lab };
    }
    function fieldGrid(records, extraClass) {
      return h('div', { class: 'form-grid telemetry-field-grid' + (extraClass ? ' ' + extraClass : '') },
        records.map(({ lab }) => lab));
    }
    function subsection(title, hint, action, content) {
      return h('section', { class: 'telemetry-config-section' },
        h('div', { class: 'telemetry-section-heading' },
          h('div', {}, h('h3', { text: title }), hint && h('p', { text: hint })),
          action || null),
        content);
    }

    retain.lab.classList.add('compact-toggle-control', 'telemetry-retain-control');
    topicMode.lab.classList.add('telemetry-topic-mode');
    const httpPanel = subsection('HTTP endpoint', 'Push JSON to one IPv4 collector.', null, fieldGrid(http));
    const mqttPanel = subsection('MQTT broker', 'Publish the same JSON payload to one broker.',
      retain.lab, h('div', { class: 'telemetry-mqtt-fields' },
        fieldGrid(mqtt.slice(0, 3), 'telemetry-mqtt-endpoint-grid'),
        fieldGrid(mqtt.slice(3), 'telemetry-mqtt-auth-grid')));
    const sharedPanel = subsection('Identity and schedule', 'Shared by either delivery transport.',
      null, fieldGrid(shared));
    const topicsList = h('div', { class: 'telemetry-topic-list' }, topics.map(({ row }) => row));
    const topicPanel = subsection('MQTT topics',
      sec.topicHint || 'Use {station_id}, {hostname}, and {kind} in topic templates.',
      topicMode.lab,
      h('div', { class: 'telemetry-topic-editor' }, singleRow, topicsList));
    const unavailable = h('p', {
      class: 'telemetry-capability-note note',
      text: 'MQTT is not available in this firmware build.'
    });
    unavailable.hidden = true;

    const card = h('section', { class: 'card span2 telemetry-delivery-card', 'aria-busy': 'true' },
      cardHeading(sec.title, [transportControl]), ...sectionIntro(sec), unavailable,
      httpPanel, mqttPanel, sharedPanel, topicPanel);
    let baseline = null;
    let ready = false;
    let mqttCapable = false;
    let selectedTransport = 'http';

    const normalRecords = [...shared, ...http, ...mqtt, retain, topicMode];
    const allInputs = [
      ...normalRecords.map(({ inp }) => inp),
      singleInput,
      ...topics.flatMap(({ input, enabled }) => [input, enabled])
    ];
    const existingKeys = new Set([...shared, ...http].map(({ f }) => f.key));

    function defaultValues() {
      const values = { [transportKey]: 'http' };
      for (const { f } of normalRecords)
        values[f.key] = f.type === 'checkbox'
          ? (f.default === '1' || f.default === 1 || f.default === true ? '1' : '0')
          : String(f.default == null ? '' : f.default);
      values[streamMapKey] = defaultStreamMap;
      values[singleDef.key] = String(singleDef.default || '');
      for (const { topic } of topics) values[topic.key] = String(topic.default || '');
      return values;
    }
    function normalized(values) {
      const out = defaultValues();
      for (const key in out) if (values && values[key] != null) out[key] = String(values[key]);
      if (out[transportKey] !== 'mqtt') out[transportKey] = 'http';
      if (out[topicMode.f.key] !== 'single') out[topicMode.f.key] = 'separate';
      out[retain.f.key] = out[retain.f.key] === '1' ? '1' : '0';
      out[streamMapKey] = String(out[streamMapKey]).padEnd(topics.length, '0').slice(0, topics.length)
        .replace(/[^01]/g, '0');
      return out;
    }
    function valuesNow() {
      const values = { [transportKey]: selectedTransport };
      for (const { f, inp } of normalRecords) values[f.key] = String(fieldVal(f, inp));
      values[streamMapKey] = topics.map(({ enabled }) => enabled.checked ? '1' : '0').join('');
      values[singleDef.key] = singleInput.value;
      for (const { topic, input } of topics) values[topic.key] = input.value;
      return values;
    }
    function setValues(values) {
      const current = normalized(values);
      for (const record of normalRecords) setInputVal(record.inp, record.f, current[record.f.key]);
      const map = current[streamMapKey];
      topics.forEach(({ topic, input, enabled }, index) => {
        input.value = current[topic.key];
        enabled.checked = map[index] === '1';
      });
      singleInput.value = current[singleDef.key];
      selectTransport(current[transportKey], false);
    }
    function stationId() {
      const record = shared.find(({ f }) => f.key === 'telemetry.sn');
      return (record && record.inp.value.trim()) || 'ZRV100000001';
    }
    function expandedTopic(template, kind) {
      return String(template)
        .replace(/\{station_id\}/g, stationId())
        .replace(/\{hostname\}/g, sec.sampleHostname || 'ZRV1')
        .replace(/\{kind\}/g, kind);
    }
    function topicError(template, kind) {
      const raw = String(template);
      if (!raw) return 'MQTT topic templates cannot be empty';
      if (raw.length > 127) return 'MQTT topic templates cannot exceed 127 characters';
      if (/[\x00-\x1f\x7f+#]/.test(raw)) return 'MQTT topics cannot contain control characters, +, or #';
      const unresolved = raw.replace(/\{(?:station_id|hostname|kind)\}/g, '');
      if (/[{}]/.test(unresolved)) return 'MQTT topic templates contain an unknown variable';
      const expanded = expandedTopic(raw, kind);
      if (!expanded || expanded.length > 127 || /[\x00-\x1f\x7f+#]/.test(expanded))
        return 'An expanded MQTT topic is empty, too long, or contains an invalid character';
      return null;
    }
    function updateTopicPreview() {
      const single = topicMode.inp.value === 'single';
      card.classList.toggle('telemetry-single-topic-mode', single);
      singleRow.hidden = !single;
      topics.forEach(({ topic, input, enabled, preview, field }) => {
        field.hidden = single;
        input.disabled = !ready || selectedTransport !== 'mqtt' || single || !enabled.checked;
        preview.textContent = expandedTopic(input.value, topic.kind);
      });
      singleInput.disabled = !ready || selectedTransport !== 'mqtt' || !single;
      singlePreview.textContent = expandedTopic(singleInput.value, 'telemetry');
    }
    function applyVisibility() {
      const mqttSelected = selectedTransport === 'mqtt';
      httpPanel.hidden = mqttSelected;
      mqttPanel.hidden = !mqttSelected;
      topicPanel.hidden = !mqttSelected;
      unavailable.hidden = mqttCapable || !ready;
      for (const { inp } of shared) inp.disabled = !ready;
      for (const { inp } of http) inp.disabled = !ready || mqttSelected;
      for (const { inp } of mqtt) inp.disabled = !ready || !mqttSelected;
      retain.inp.disabled = !ready || !mqttSelected;
      topicMode.inp.disabled = !ready || !mqttSelected;
      topics.forEach(({ enabled }) => { enabled.disabled = !ready || !mqttSelected; });
      transportButtons.http.disabled = !ready;
      transportButtons.mqtt.disabled = !ready || !mqttCapable;
      transportButtons.mqtt.title = mqttCapable ? 'Use MQTT delivery' : 'MQTT is not available in this firmware build';
      updateTopicPreview();
      if (state.grid) requestAnimationFrame(() => layoutMasonry(state.grid));
    }
    function selectTransport(value, userChange) {
      if (value === 'mqtt' && !mqttCapable) value = 'http';
      selectedTransport = value === 'mqtt' ? 'mqtt' : 'http';
      for (const key of ['http', 'mqtt']) {
        const active = key === selectedTransport;
        transportButtons[key].classList.toggle('active', active);
        transportButtons[key].setAttribute('aria-pressed', active ? 'true' : 'false');
      }
      applyVisibility();
      if (userChange) mark();
    }
    function constraintsIncludingDisabled(records) {
      const disabled = records.map(({ inp }) => inp.disabled);
      records.forEach(({ inp }) => { inp.disabled = false; });
      const error = inputConstraintError(records, false);
      records.forEach(({ inp }, index) => { inp.disabled = disabled[index]; });
      return error;
    }
    function capture() {
      const values = valuesNow();
      const persistedRecords = [...shared, ...http];
      if (mqttCapable) persistedRecords.push(...mqtt, retain, topicMode);
      let error = constraintsIncludingDisabled(persistedRecords);
      if (!error && mqttCapable) {
        if (!topics.some(({ enabled }) => enabled.checked)) error = 'Enable at least one MQTT stream';
        const single = topicMode.inp.value === 'single';
        if (!error && single) error = topicError(singleInput.value, singleDef.kind || 'telemetry');
        if (!error && !single) {
          for (const { topic, input, enabled } of topics) {
            if (!enabled.checked) continue;
            error = topicError(input.value, topic.kind);
            if (error) break;
          }
        }
      }
      const endpoint = selectedTransport === 'mqtt'
        ? mqtt.find(({ f }) => f.key === 'telemetry.mqtt_host').inp.value + ':' +
          mqtt.find(({ f }) => f.key === 'telemetry.mqtt_port').inp.value
        : 'http://' + http.find(({ f }) => f.key === 'telemetry.host').inp.value + ':' +
          http.find(({ f }) => f.key === 'telemetry.port').inp.value +
          http.find(({ f }) => f.key === 'telemetry.path').inp.value;
      const poll = shared.find(({ f }) => f.key === 'telemetry.poll').inp.value;
      const heartbeat = shared.find(({ f }) => f.key === 'telemetry.heartbeat').inp.value;
      const enabledStreams = topics.filter(({ enabled }) => enabled.checked).length;
      const summary = [
        ['Transport', selectedTransport.toUpperCase()],
        ['Destination', endpoint],
        ['Sample / heartbeat', poll + 's / ' + heartbeat + 's']
      ];
      if (selectedTransport === 'mqtt') {
        summary.push(['Topic layout', topicMode.inp.options[topicMode.inp.selectedIndex].textContent]);
        summary.push(['Published streams', String(enabledStreams)]);
      }
      return {
        label: sec.title || 'Telemetry delivery', reboot: false, error, values,
        base: baseline ? Object.assign({}, baseline) : null,
        summary,
        commit: async () => {
          if (error) return { ok: false, error };
          try {
            if (mqttCapable) {
              await api('/api/telemetry_delivery', 'POST', {
                transport: values[transportKey],
                host: values['telemetry.host'],
                port: values['telemetry.port'],
                path: values['telemetry.path'],
                station_id: values['telemetry.sn'],
                poll: values['telemetry.poll'],
                heartbeat: values['telemetry.heartbeat'],
                mqtt_host: values['telemetry.mqtt_host'],
                mqtt_port: values['telemetry.mqtt_port'],
                mqtt_client: values['telemetry.mqtt_client'],
                mqtt_user: values['telemetry.mqtt_user'],
                mqtt_pass: values['telemetry.mqtt_pass'],
                mqtt_qos: values['telemetry.mqtt_qos'],
                mqtt_keepalive: values['telemetry.mqtt_keepalive'],
                mqtt_retain: values['telemetry.mqtt_retain'],
                topic_mode: values['telemetry.topic_mode'],
                stream_map: values[streamMapKey],
                topic_single: values[singleDef.key],
                topic_snapshot: values['telemetry.topic_snapshot'],
                topic_alarm_state: values['telemetry.topic_alarm_state'],
                topic_alarm_event: values['telemetry.topic_alarm_event'],
                topic_availability: values['telemetry.topic_availability'],
                topic_inventory: values['telemetry.topic_inventory']
              });
            } else {
              for (const key of existingKeys)
                await api('/api/cfg', 'POST', { key, val: String(values[key]) });
            }
            return { ok: true };
          } catch (e) { return { ok: false, error: e.message }; }
        }
      };
    }
    function mark() {
      updateTopicPreview();
      if (!ready || !baseline) return;
      const staged = capture();
      const dirty = !sameFieldValues(staged.values, baseline);
      card.classList.toggle('dirty', dirty);
      stageSet(sid, dirty ? staged : null);
    }

    transportButtons.http.addEventListener('click', () => selectTransport('http', true));
    transportButtons.mqtt.addEventListener('click', () => selectTransport('mqtt', true));
    for (const input of allInputs) {
      input.addEventListener('input', mark);
      input.addEventListener('change', mark);
    }

    async function load() {
      const saved = defaultValues();
      try {
        const response = await api('/api/cfg?key=' + encodeURIComponent(transportKey));
        saved[transportKey] = response.val;
        mqttCapable = true;
      } catch (e) {
        mqttCapable = false;
        saved[transportKey] = 'http';
      }
      const optionalKeys = new Set([
        transportKey, ...mqtt.map(({ f }) => f.key), retain.f.key, topicMode.f.key,
        streamMapKey, singleDef.key, ...topics.map(({ topic }) => topic.key)
      ]);
      const keys = Object.keys(saved).filter((key) => mqttCapable || !optionalKeys.has(key));
      await runQueued(keys.filter((key) => key !== transportKey).map((key) => async () => {
        try {
          const response = await api('/api/cfg?key=' + encodeURIComponent(key));
          saved[key] = response.val;
        } catch (e) { /* descriptor default */ }
      }), 2);
      const staged = stageGet(sid);
      baseline = normalized(staged && staged.base ? staged.base : saved);
      ready = true;
      setValues(staged && staged.values ? staged.values : baseline);
      card.setAttribute('aria-busy', 'false');
      applyVisibility();
      const dirty = !!(staged && staged.values) && !sameFieldValues(valuesNow(), baseline);
      card.classList.toggle('dirty', dirty);
      stageSet(sid, dirty ? capture() : null);
    }
    applyVisibility();
    load();
    return { node: card };
  },

  payloadmap(sec, sid) {
    const defs = (sec.categories || []).flatMap((category) => category.fields || []);
    const defaultMap = String(sec.defaultMap || '').padEnd(defs.length, '0').slice(0, defs.length);
    const jsonGroups = sec.jsonGroups || [
      { label: 'JSON group 1', key: 'telemetry.group1', value: 'optical' },
      { label: 'JSON group 2', key: 'telemetry.group2', value: 'system' },
      { label: 'JSON group 3', key: 'telemetry.group3', value: 'pon' }
    ];
    const groupInputs = jsonGroups.map((group) => {
      const input = h('input', { type: 'text', class: 'mono', maxlength: '24', value: group.value });
      return { group, input, label: labelFor(group.label, input) };
    });
    const selectors = [];
    const categories = h('div', { class: 'payload-categories' });
    for (const category of (sec.categories || [])) {
      const rows = h('div', { class: 'payload-field-grid' });
      for (const field of (category.fields || [])) {
        const select = h('select', { 'aria-label': field.label + ' destination' });
        select.append(h('option', { value: '0', text: 'Do not send' }),
          h('option', { value: '1', text: 'Top level' }),
          h('option', { value: '2' }), h('option', { value: '3' }), h('option', { value: '4' }));
        selectors.push({ field, select });
        rows.append(h('label', { class: 'payload-field' }, h('span', { text: field.label }), select));
      }
      categories.append(h('section', { class: 'payload-category' + (category.wide ? ' wide' : '') },
        h('h3', { text: category.title }), category.hint && h('p', { class: 'note', text: category.hint }), rows));
    }
    const preview = h('pre', { class: 'code-sample payload-preview' });
    const card = h('section', { class: 'card span2 payload-card' });
    let baseline = null;

    function groupNames() { return groupInputs.map(({ input }) => input.value.trim()); }
    function updateDestinationLabels() {
      const names = groupNames();
      for (const { select } of selectors)
        for (let i = 0; i < 3; i++) select.options[i + 2].textContent =
          names[i] || fmt('JSON group {number}', { number: i + 1 });
    }
    function currentMap() { return selectors.map(({ select }) => select.value).join(''); }
    function renderPreview() {
      updateDestinationLabels();
      const names = groupNames();
      const value = { sn: sec.sampleSn || 'ZRV100000001', ts: sec.sampleTs || 1783891200 };
      selectors.forEach(({ field, select }) => {
        const slot = Number(select.value);
        if (slot === 1) value[field.key] = field.sample;
        else if (slot >= 2 && slot <= 4) {
          const key = names[slot - 2] || ('group' + (slot - 1));
          if (!value[key] || typeof value[key] !== 'object') value[key] = {};
          value[key][field.key] = field.sample;
        }
      });
      preview.textContent = JSON.stringify(value, null, 2);
    }
    function valuesNow() {
      const names = groupNames();
      return { fieldmap: currentMap(), group1: names[0], group2: names[1], group3: names[2] };
    }
    function normalizeValues(values) {
      const map = String(values.fieldmap || defaultMap).padEnd(selectors.length, '0').slice(0, selectors.length);
      return {
        fieldmap: [...map].map((slot) => /^[0-4]$/.test(slot) ? slot : '0').join(''),
        group1: String(values.group1 || jsonGroups[0].value).trim(),
        group2: String(values.group2 || jsonGroups[1].value).trim(),
        group3: String(values.group3 || jsonGroups[2].value).trim(),
      };
    }
    function capture() {
      const values = valuesNow(), names = [values.group1, values.group2, values.group3];
      let error = null;
      if (names.some((name) => !/^[A-Za-z_][A-Za-z0-9_-]{0,23}$/.test(name)))
        error = 'JSON group names must start with a letter or underscore and use only letters, numbers, _ or -';
      else if (new Set(names).size !== names.length) error = 'JSON group names must be unique';
      const included = [...values.fieldmap].filter((slot) => slot !== '0').length;
      const grouped = new Set([...values.fieldmap].filter((slot) => slot >= '2' && slot <= '4')).size;
      return { label: sec.title || 'Telemetry payload', reboot: false, error, values,
        summary: [['Fields included', String(included)], ['JSON groups used', String(grouped)],
          ['Group names', names.join(', ')]],
        commit: async () => {
          if (error) return { ok: false, error };
          try {
            await api('/api/telemetry_payload', 'POST', values);
            return { ok: true };
          } catch (e) { return { ok: false, error: e.message }; }
        } };
    }
    const mark = () => {
      renderPreview();
      const staged = capture(), dirty = !sameFieldValues(staged.values, baseline);
      card.classList.toggle('dirty', dirty);
      stageSet(sid, dirty ? staged : null);
    };
    for (const { input } of groupInputs) input.addEventListener('input', mark);
    for (const { select } of selectors) select.addEventListener('change', mark);

    const restore = h('button', { class: 'ghost small', text: 'Restore default', onClick: () => {
      groupInputs.forEach(({ group, input }) => { input.value = group.value; });
      selectors.forEach(({ select }, i) => { select.value = defaultMap[i] || '0'; });
      mark();
    } });
    card.append(cardHeading(sec.title, [restore]), ...sectionIntro(sec),
      h('div', { class: 'payload-required' }, h('strong', { text: 'Always sent' }),
        h('span', { class: 'mono', text: 'sn, ts' })),
      h('div', { class: 'form-grid payload-group-fields' }, groupInputs.map(({ label }) => label)),
      categories,
      h('section', { class: 'payload-category wide payload-example' }, h('h3', { text: 'Payload preview' }), preview));

    async function load() {
      const staged = stageGet(sid);
      const saved = {};
      for (const key of ['group1', 'group2', 'group3', 'fieldmap']) {
        try { const d = await api('/api/cfg?key=' + encodeURIComponent('telemetry.' + key)); saved[key] = d.val; }
        catch (e) { /* use descriptor default */ }
      }
      baseline = normalizeValues(saved);
      const values = normalizeValues(staged && staged.values ? staged.values : baseline);
      groupInputs.forEach(({ group, input }, i) => { input.value = values['group' + (i + 1)] || group.value; });
      updateDestinationLabels();
      const map = String(values.fieldmap || defaultMap).padEnd(selectors.length, '0');
      selectors.forEach(({ select }, i) => { select.value = /^[0-4]$/.test(map[i] || '') ? map[i] : '0'; });
      renderPreview();
      const dirty = !sameFieldValues(valuesNow(), baseline);
      card.classList.toggle('dirty', dirty);
      stageSet(sid, dirty ? capture() : null);
    }
    load();
    return { node: card };
  },
  code(sec) {
    const value = typeof sec.value === 'string' ? sec.value : JSON.stringify(sec.value, null, 2);
    return { node: h('section', { class: 'card span2' },
      sec.title && h('h2', { text: sec.title }), sectionIntro(sec),
      h('pre', { class: 'code-sample', text: value })) };
  },

  about(sec) {
    const facts = h('dl', { class: 'about-facts' });
    for (const fact of (sec.facts || [])) {
      const value = fact.href
        ? h('a', { class: 'about-fact-link', href: fact.href, target: '_blank', rel: 'noopener noreferrer', text: fact.value })
        : document.createTextNode(fact.value);
      facts.append(h('div', {}, h('dt', { text: fact.label }), h('dd', {}, value)));
    }
    const foundationAlt = sec.foundation && (sec.foundation.alt || sec.foundation.title || 'Foundation');
    const foundationLogo = sec.foundation && sec.foundation.logo && h('div', {
      class: 'about-foundation-logo', role: 'img', 'aria-label': foundationAlt
    });
    if (foundationLogo) mountInlineSvg(foundationLogo, sec.foundation.logo, foundationAlt);
    const foundation = sec.foundation && h('div', { class: 'about-foundation' },
      foundationLogo,
      h('div', { class: 'about-foundation-copy' },
        h('strong', { text: sec.foundation.title }),
        sec.foundation.body && h('p', { text: sec.foundation.body })));
    const isAdmin = state.role === 'admin';
    const unlockedText = 'Advanced mode unlocked. Open Admin > Advanced to edit low-level identity parameters.';
    const alreadyUnlockedText = 'Advanced mode is already unlocked.';
    const unlockStatus = h('p', { class: 'about-unlock', role: 'status', text: unlockedText });
    unlockStatus.hidden = true;
    let mark;
    if (isAdmin) {
      let taps = 0, tapTimer = null;
      mark = h('button', { class: 'about-mark', type: 'button', 'aria-label': 'Dog',
        onClick: () => {
          clearTimeout(tapTimer);
          taps++;
          if (taps < 7) { tapTimer = setTimeout(() => { taps = 0; }, 3000); return; }
          taps = 0;
          if (state.advanced) {
            unlockStatus.textContent = fmt(alreadyUnlockedText);
          } else {
            state.advanced = true;
            try { localStorage.setItem('ont-advanced-mode', '1'); } catch (e) {}
            unlockStatus.textContent = fmt(unlockedText);
          }
          unlockStatus.hidden = false;
        }, text: sec.mark || 'Z' });
    } else {
      mark = h('span', { class: 'about-mark about-mark-static', 'aria-hidden': 'true', text: sec.mark || 'Z' });
    }
    return { node: h('section', { class: 'card span2 about-card' },
      cardHeading(sec.title),
      h('div', { class: 'about-profile' },
        mark,
        h('div', {}, h('p', { class: 'about-lead', text: sec.lead }),
          sec.body && h('p', { class: 'about-copy', text: sec.body }))),
      facts, unlockStatus,
      foundation,
      sec.note && h('p', { class: 'about-note', text: sec.note })) };
  },
  advancedmode(sec) {
    const enabled = h('input', { type: 'checkbox', class: 'toggle', role: 'switch', checked: true });
    const control = h('label', { class: 'field toggle-field compact-toggle-control' },
      h('span', { text: 'Enabled' }), enabled);
    const recoveryNote = h('p', { class: 'note', role: 'status',
      text: 'Checking bootloader recovery support…' });
    const recoveryButton = h('button', { class: 'ghost small', type: 'button',
      text: 'Restart to ZRVBoot', disabled: true });
    let recoveryBusy = false;
    let recoverySupported = false;

    const syncRecovery = () => {
      recoveryButton.disabled = recoveryBusy || !recoverySupported;
    };
    recoveryButton.addEventListener('click', async () => {
      if (!recoverySupported || recoveryBusy) return;
      const confirmed = await askConfirm(
        'The ONT will restart into ZRVBoot recovery at 192.168.1.1. Entering recovery does not write firmware. A signed upload writes and verifies the standby bank first, then the configured bank.', {
          title: 'Restart to ZRVBoot?', confirmLabel: 'Restart to ZRVBoot'
        });
      if (!confirmed) return;
      recoveryBusy = true;
      syncRecovery();
      recoveryNote.textContent = fmt('Arming one-time recovery startup…');
      try {
        await api('/api/action', 'POST', { action: 'zrvboot_recovery' });
        zrvbootRecoveryWait();
      } catch (e) {
        recoveryNote.textContent = fmt(e.message);
        recoveryNote.classList.add('err');
        recoveryBusy = false;
        syncRecovery();
      }
    });
    enabled.addEventListener('change', () => {
      if (enabled.checked) return;
      state.advanced = false;
      try { localStorage.removeItem('ont-advanced-mode'); } catch (e) {}
      /* A hidden editor must not retain an invisible draft. Applied device values are untouched. */
      for (const id of [...G_STAGE.keys()]) {
        if (String(id).lastIndexOf('admin-advanced#', 0) === 0) G_STAGE.delete(id);
      }
      updateSaveBtn();
      selectCat('admin');
    });
    const refresh = async () => {
      try {
        const data = await api('/api/status/zrvboot');
        recoverySupported = data.zrvboot_mode === 'locked' &&
          data.zrvboot_manual_recovery === true;
        recoveryNote.textContent = fmt(recoverySupported
          ? 'Restart into the isolated recovery page. No firmware is written until a signed package is uploaded.'
          : 'This ZRVBoot version does not support manual recovery entry.');
        recoveryNote.classList.remove('err');
      } catch (e) {
        recoverySupported = false;
        recoveryNote.textContent = fmt(e.message);
        recoveryNote.classList.add('err');
      }
      syncRecovery();
    };
    refresh();
    return { node: h('section', { class: 'card compact-toggle-card advanced-mode-card span2' },
      cardHeading(sec.title || 'Advanced mode', [control]),
      h('div', { class: 'advanced-recovery-row' },
        h('div', {}, h('strong', { text: 'ZRVBoot recovery' }), recoveryNote),
        recoveryButton)), refresh };
  },
  _unknown(sec) { return { node: h('section', { class: 'card' }, h('h2', { text: 'Unknown section' }),
    h('p', { class: 'note', text: fmt('kind: {kind}', { kind: sec.kind }) })) }; },
};

/* ---- nav + router ---- */
/* A limited user sees pure-VIEW cards and cards they may edit (sec.userWrite / page.userWrite); every
 * admin-only WRITE card (and sec.role:"admin") is HIDDEN outright — the user never sees a card they
 * can't use. A user page with no visible cards left (e.g. an all-admin ACL/WAN page) drops from the nav. */
const USER_VIEW_KINDS = new Set(['status', 'signal', 'deviceMap', 'statpairs', 'rowtable', 'diag', 'about']);
function secVisibleForUser(sec, page) {
  if (state.zrvLegacy && sec.hideInLegacy) return false;
  if (sec.role === 'admin') return false;
  if (sec.kind === 'actionset')
    return (sec.items || []).some((item) =>
      !(state.zrvLegacy && item.hideInLegacy) &&
      item.role !== 'admin' && item.userWrite);
  return !!(sec.userWrite || page.userWrite) || USER_VIEW_KINDS.has(sec.kind);
}
/* visible = allowed for this role AND (no pon requirement, or it matches the device's PON mode) */
const visiblePages = () => ONT_PAGES.filter((p) => {
  if (!(state.role === 'admin' || (p.role || 'admin') === 'user')) return false;
  if (state.role === 'admin' && p.userOnly) return false;
  if (state.zrvLegacy && p.hideInLegacy) return false;
  if (p.advanced && !(state.role === 'admin' && state.advanced)) return false;
  if (p.pon && p.pon !== state.pon) return false;
  if (state.role !== 'admin' && !(p.sections || []).some((s) => secVisibleForUser(s, p))) return false;
  return true;
});
/* A page may carry a titleUser/descUser shown to limited users (e.g. "Device Info" vs "Device Info / Cloning"). */
const pageTitle = (p) => state.zrvLegacy && p.titleLegacy ? p.titleLegacy
  : (state.role !== 'admin' && p.titleUser) ? p.titleUser : p.title;
const pageDesc  = (p) => state.zrvLegacy && p.descLegacy ? p.descLegacy
  : (state.role !== 'admin' && p.descUser) ? p.descUser : p.desc;
function updateRefreshStatus() {
  const button = $('refresh-status'), prefix = $('refresh-prefix'), count = $('refresh-count');
  if (!button || !prefix || !count) return;
  button.classList.toggle('paused', state.pollPaused);
  button.setAttribute('aria-pressed', state.pollPaused ? 'true' : 'false');
  if (state.pollPaused) {
    prefix.textContent = fmt('Refresh'); count.textContent = fmt('paused');
    button.title = fmt('Resume automatic refresh'); return;
  }
  const now = Date.now();
  const due = [state.pollNextAt, state.railNextAt].filter((value) => value > now);
  if (!due.length) {
    prefix.textContent = fmt('Auto-refresh'); count.textContent = fmt('idle');
    button.title = fmt('Pause automatic refresh'); return;
  }
  const seconds = Math.max(0, Math.ceil((Math.min(...due) - now) / 1000));
  prefix.textContent = fmt('Refreshing in'); count.textContent = seconds + 's';
  button.title = fmt('Pause automatic refresh');
}
function armPagePoll() {
  if (state.pollTimer) clearInterval(state.pollTimer);
  state.pollTimer = null; state.pollNextAt = 0;
  if (!state.pollPaused && !document.hidden && state.pollFn && state.pollInterval) {
    const tick = () => {
      state.pollNextAt = Date.now() + state.pollInterval; updateRefreshStatus(); state.pollFn();
    };
    state.pollNextAt = Date.now() + state.pollInterval;
    state.pollTimer = setInterval(tick, state.pollInterval);
  }
  updateRefreshStatus();
}
function setRefreshPaused(paused) {
  state.pollPaused = !!paused;
  try { sessionStorage.setItem('ont-refresh-paused', state.pollPaused ? '1' : '0'); } catch (e) {}
  if (state.pollPaused) {
    if (state.pollTimer) clearInterval(state.pollTimer);
    if (state.railTimer) clearInterval(state.railTimer);
    state.pollTimer = null; state.railTimer = null; state.pollNextAt = 0; state.railNextAt = 0;
  } else if (!document.hidden) {
    if (state.pollFn) state.pollFn();
    armPagePoll(); syncStatusRail(state.page);
  }
  updateRefreshStatus();
}
function stopPoll() {
  if (state.pollTimer) clearInterval(state.pollTimer);
  state.pollTimer = null; state.pollFn = null; state.pollInterval = 0; state.pollNextAt = 0;
  updateRefreshStatus();
}

function syncStatusRail(page) {
  const rail = $('statusrail');
  const layout = document.querySelector('.layout');
  const hidden = !!(page && page.hideStatusRail);
  if (layout) layout.classList.toggle('without-statusrail', hidden);
  if (!rail) return;
  rail.hidden = hidden;
  if (hidden || rail.offsetParent === null) {
    if (state.railTimer) clearInterval(state.railTimer);
    state.railTimer = null; state.railNextAt = 0; updateRefreshStatus();
    return;
  }
  if (state.railFn && !state.railTimer && !document.hidden && !state.pollPaused) {
    state.railFn();
    state.railNextAt = Date.now() + 8000;
    state.railTimer = setInterval(() => {
      state.railNextAt = Date.now() + 8000; updateRefreshStatus(); state.railFn();
    }, 8000);
  }
  updateRefreshStatus();
}

function buildNav() {
  const nav = $('nav'); nav.textContent = '';
  const cats = ONT_NAV.filter((c) => visiblePages().some((p) => p.cat === c.cat));
  for (const c of cats) nav.append(h('button', {
    text: c.label, dataset: { cat: c.cat }, onClick: () => selectCat(c.cat)
  }));
  if (cats.length) selectCat(cats[0].cat);
}
function selectCat(cat) {
  const nav = $('nav'); const cats = ONT_NAV.filter((c) => visiblePages().some((p) => p.cat === c.cat));
  [...nav.children].forEach((b, i) => b.classList.toggle('active', cats[i] && cats[i].cat === cat));
  const pages = visiblePages().filter((p) => p.cat === cat);
  const sub = $('subnav'); sub.textContent = '';
  for (const p of pages) sub.append(h('button', {
    text: pageTitle(p), dataset: { pageId: p.id || p.title }, onClick: () => selectPage(p)
  }));
  if (pages.length) selectPage(pages[0]);
}
function selectPage(page) {
  state.page = page;
  const sub = $('subnav');
  [...sub.children].forEach((b) =>
    b.classList.toggle('active', b.dataset.pageId === String(page.id || page.title)));
  renderPage(page);
}
/* JS masonry with greedy column balancing: measure each card (CSS rows are 1px) + 24px gap, then
 * place every narrow card into the currently-SHORTEST column (explicit grid-row), and let .span2
 * cards span all columns as full-width breaks. Keeps source order, never overlaps, and evens the
 * column bottoms as much as the card heights allow — fixes the ragged/imbalanced columns. */
/* The grid is now a plain equal-height CSS grid (see style.css .grid) — no JS packing needed. This
 * stays as a cheap no-op that just clears any stale inline grid styles, so every existing caller
 * (renderPage, resize, showIf) keeps working. Bonus: with no relayout collapsing the page height,
 * the old "scroll jumps to top on every poll" bug can't happen at all. */
function layoutMasonry(grid) {
  if (!grid || !grid.isConnected) return;
  for (const c of grid.children) {
    if (!c.style) continue;
    c.style.gridColumn = ''; c.style.gridColumnStart = ''; c.style.gridRowStart = ''; c.style.gridRowEnd = '';
  }
}
/* ---- page-level Save: forms / actionforms / toggles register a "stager" instead of each
 * carrying its own button. ONE Save bar per page commits every dirty stager; after a successful
 * save, if any committed section is flagged sec.reboot we offer a reboot (user decides). ---- */
function showRebootPrompt(n) {
  if (document.querySelector('.reboot-prompt')) return;
  setRebootPending(true);
  const p = h('div', { class: 'reboot-prompt' },
    h('span', { text: fmt(n === 1 ? 'A saved change needs a reboot to take effect.'
      : '{count} saved changes need a reboot to take effect.', { count: n }) }),
    h('button', { class: 'ghost small', text: 'Later', onClick: () => p.remove() }),
    h('button', { class: 'small', text: 'Reboot now', onClick: requestRebootNow }));
  document.body.append(p);
}
function requestRebootNow() {
  api('/api/action', 'POST', { action: 'reboot' }).catch(() => {});
  document.querySelectorAll('.reboot-prompt, .reboot-pending-overlay').forEach((node) => node.remove());
  rebootWait('Reboot');
}
function openRebootPendingDialog() {
  if (!state.rebootPending || document.querySelector('.reboot-pending-overlay')) return;
  const ov = h('div', { class: 'reboot-overlay reboot-pending-overlay' },
    h('div', { class: 'reboot-box reboot-choice-box' },
      h('h3', { text: 'Reboot pending' }),
      h('p', { class: 'reboot-msg', text: 'Saved settings are active, but a reboot is still needed to complete the hardware or forwarding transition.' }),
      h('div', { class: 'review-actions' },
        h('button', { class: 'ghost', text: 'Later', onClick: () => ov.remove() }),
        h('button', { text: 'Reboot now', onClick: requestRebootNow }))));
  document.body.append(ov);
}
/* ================= GLOBAL staged-changes store (survives page navigation) =====================
 * Edits on ANY page capture their data here under a stable id and persist until the user reviews +
 * applies them. A viewport-fixed bottom toolbar shows the count; "Review & apply" opens a summary dialog;
 * applying runs a progress dialog ("Applying setting X of N") that commits each change in turn.
 * Each entry: { label, reboot, summary:[[k,v]...], error, values, commit:async()=>({ok,error}) }.
 * commit() is DATA-driven (captured on edit) so it works even after the originating page unmounts. */
const G_STAGE = new Map();
let _saveBtn = null;
function updateSaveBtn() {
  if (!_saveBtn) {
    _saveBtn = h('div', { class: 'global-save' },
      h('span', { class: 'gs-text' }),
      h('button', { class: 'ghost small', text: 'Discard all', onClick: discardStaged }),
      h('button', { class: 'small', text: 'Review & apply', onClick: openReview }));
    _saveBtn.hidden = true;
  }
  if (_saveBtn.parentNode !== document.body) document.body.append(_saveBtn);
  const n = G_STAGE.size, err = [...G_STAGE.values()].some((e) => e.error);
  _saveBtn.hidden = !n;
  document.body.classList.toggle('has-global-save', !!n);
  _saveBtn.querySelector('.gs-text').textContent = fmt(
    n === 1 ? '{count} unsaved change{error}' : '{count} unsaved changes{error}',
    { count: n, error: err ? fmt(' — needs fixing') : '' });
  _saveBtn.classList.toggle('has-error', err);
}
/* set (or, with a null entry, clear) the staged change for a section id */
function stageSet(id, e) { if (e) G_STAGE.set(id, e); else G_STAGE.delete(id); updateSaveBtn(); }
function stageGet(id) { return G_STAGE.get(id); }
function discardStaged() {
  if (!G_STAGE.size) return;
  G_STAGE.clear(); updateSaveBtn();
  const ov = document.querySelector('.review-overlay'); if (ov) ov.remove();
  if (state.page) renderPage(state.page);   /* reset the visible forms to device values */
}
function openReview() {
  if (!G_STAGE.size || document.querySelector('.review-overlay')) return;
  const entries = [...G_STAGE.entries()];
  const anyErr = entries.some(([, e]) => e.error);
  const list = h('div', { class: 'review-list' });
  for (const [, e] of entries) {
    const item = h('div', { class: 'review-item' + (e.error ? ' bad' : '') },
      h('div', { class: 'review-title' }, fmt(e.label) + (e.reboot ? fmt('  · needs reboot') : ''),
        e.error ? h('span', { class: 'rerr', text: '  — ' + fmt(e.error) }) : null));
    for (const [k, v] of (e.summary || []))
      item.append(h('div', { class: 'review-row' }, h('span', { class: 'rk', text: k }),
        h('span', { class: 'rv mono', text: v === '' ? '(empty)' : v })));
    if (e.warning) item.append(h('div', { class: 'review-warning', text: e.warning }));
    list.append(item);
  }
  const ov = h('div', { class: 'reboot-overlay review-overlay' },
    h('div', { class: 'reboot-box review-box' },
      h('h3', { text: fmt(entries.length === 1 ? 'Review {count} change' : 'Review {count} changes',
        { count: entries.length }) }),
      list,
      h('div', { class: 'review-actions' },
        h('button', { class: 'ghost', text: 'Cancel', onClick: () => ov.remove() }),
        h('button', { class: 'ghost', text: 'Discard all', onClick: discardStaged }),
        h('button', { text: anyErr ? 'Fix errors first' : 'Apply all', disabled: anyErr,
          onClick: () => { ov.remove(); applyStaged(); } }))));
  document.body.append(ov);
}
async function applyStaged() {
  const entries = [...G_STAGE.entries()];
  if (!entries.length) return;
  const total = entries.length;
  const label = h('p', { class: 'reboot-msg', text: 'Starting…' });
  const fill = h('div', { class: 'progbar-fill' });
  const box = h('div', { class: 'reboot-box' }, h('h3', { text: 'Applying changes' }), label,
    h('div', { class: 'progbar' }, fill));
  const ov = h('div', { class: 'reboot-overlay' }, box);
  document.body.append(ov);
  let done = 0, reboots = 0; const fail = [];
  for (const [id, e] of entries) {
    label.textContent = fmt('Applying setting {current} of {total}: {label}', {
      current: done + 1, total, label: fmt(e.label)
    });
    let r; try { r = await e.commit(); } catch (ex) { r = { ok: false, error: ex.message }; }
    done++; fill.style.width = Math.round((done / total) * 100) + '%';
    if (r && r.ok) { G_STAGE.delete(id); if (e.reboot) reboots++; }
    else fail.push(e.label + ': ' + ((r && r.error) || 'failed'));
    await new Promise((res) => setTimeout(res, 140));   /* let the bar paint + not hammer apmib */
  }
  updateSaveBtn();
  if (fail.length) {
    label.textContent = fmt('Applied {done} of {total} — some failed:', {
      done: total - fail.length, total
    });
    box.append(h('div', { class: 'review-fail' }, ...fail.map((f) => h('div', { text: '✕ ' + f }))),
      h('div', { class: 'review-actions' }, h('button', { text: 'Close', onClick: () => ov.remove() })));
  } else {
    label.textContent = fmt(total === 1 ? 'All {count} change applied' : 'All {count} changes applied',
      { count: total });
    setTimeout(() => {
      ov.remove();
      if (state.page) renderPage(state.page);
      if (state.rebootPending) showRebootPrompt(Math.max(reboots, 1));
    }, 750);
  }
}
/* ============================================================================================== */
/* Per-section refresh throttle. A section descriptor may carry its own `poll` (ms); if it's SLOWER
 * than the page poll, that section only re-fetches on its own cadence — so a static/heavy card (e.g.
 * OMCI/OLT identity: OLT vendor, OMCC, equipment id — none of which change second-to-second) refreshes
 * every 30s instead of every page poll, while the live cards (RX/TX, PON state) stay fast. The first
 * call always runs so the card fills on open. */
function sectionRefresher(fn, secPoll, pagePoll) {
  const iv = secPoll | 0;
  let last = -1, pending = true;
  const wrapped = (force) => {
    const now = Date.now();
    if (force || !iv || iv <= (pagePoll | 0) || last < 0 || now - last >= iv) {
      return Promise.resolve(fn()).then((ready) => {
        pending = ready === false;
        if (!pending) last = Date.now();
        return ready;
      });
    }
    return Promise.resolve();   /* not due yet — skip the fetch this cycle */
  };
  wrapped.pending = () => pending;
  wrapped.retryPending = () => pending ? wrapped(true) : Promise.resolve();
  return wrapped;
}

/* Run refreshers with LIMITED concurrency, not all-at-once. On this single-core box, firing every card's
 * status GET simultaneously (+ opticald cold-reading OMCI + configd + the daemons ps-poll) saturates the
 * CPU to 100% on login/render, so the normally-4ms reads contend into 400ms and the UI feels janky. A
 * small window (2) pipelines the work — one always in flight — so the page fills smoothly without spiking
 * the core. Every fn is caught so one failure never stalls the queue. */
function runQueued(fns, limit) {
  return new Promise((resolve) => {
    const total = fns.length; if (!total) return resolve();
    let i = 0, active = 0, done = 0;
    const pump = () => {
      while (active < limit && i < total) {
        const fn = fns[i++]; active++;
        Promise.resolve().then(fn).catch(() => {}).then(() => { active--; if (++done >= total) resolve(); else pump(); });
      }
    };
    pump();
  });
}

function renderPage(page) {
  stopPoll();
  state.page = page;
  syncStatusRail(page);
  const maxColumns = Number(page.maxColumns) || 0;
  const grid = h('div', { class: 'grid' + (maxColumns === 2 ? ' grid-cols-2' : '') });
  state.grid = grid;
  const refreshers = [];
  /* Role model within a page: a limited user gets pure-view cards + cards flagged userWrite; every
   * admin-only write card is hidden (see secVisibleForUser). Admins see everything. */
  const isAdmin = state.role === 'admin';
  page.sections.forEach((sec, i) => {
    if (state.zrvLegacy && sec.hideInLegacy) return;
    if (state.zrvLegacy && sec.kind === 'actionset' &&
        !(sec.items || []).some((item) => !item.hideInLegacy &&
          (isAdmin || (item.role !== 'admin' && item.userWrite)))) return;
    if (!isAdmin && !secVisibleForUser(sec, page)) return;
    /* stable per-section id so a staged edit survives leaving + returning to the page */
    const sid = (page.id || page.title) + '#' + i;
    const r = (renderers[sec.kind] || renderers._unknown)(sec, sid);
    grid.append(r.node); if (r.refresh) refreshers.push(sectionRefresher(r.refresh, sec.poll, page.poll));
  });
  const content = $('content'); content.textContent = '';
  content.append(h('div', { class: 'page-head' }, h('h1', { text: pageTitle(page) }), pageDesc(page) && h('p', { text: pageDesc(page) })), grid);
  updateSaveBtn();   /* global save bar reflects changes staged on any page */
  const relayout = () => layoutMasonry(grid);
  runQueued(refreshers, 2).then(relayout).catch(relayout);   /* throttle the initial burst (was Promise.all) */
  relayout(); setTimeout(relayout, 130);   /* immediate + after async content settles */
  if (page.poll && refreshers.length) {
    state.pollFn = () => runQueued(refreshers, 2).then(relayout).catch(relayout);
    state.pollInterval = page.poll;
    armPagePoll();
    /* Heavy cards can explicitly report `loading` while opticald respawns. Retry ONLY those unresolved
     * cards: a cold pair of OMCI groups is intentionally serialized over two 3s daemon cycles, so 2.2s
     * and 6.2s cover both without re-polling every cheap card or starting the section's long interval. */
    if (!document.hidden) {
      const pg = page;
      const retryPending = () => {
        if (state.page !== pg || state.pollPaused || document.hidden) return;
        const pending = refreshers.filter((fn) => fn.pending && fn.pending()).map((fn) => fn.retryPending);
        runQueued(pending, 2).then(relayout).catch(relayout);
      };
      setTimeout(retryPending, 2200); setTimeout(retryPending, 6200);
    }
  } else { state.pollFn = null; state.pollInterval = 0; updateRefreshStatus(); }
}
/* re-pack when the viewport (column count) changes */
let _masonryT = null;
window.addEventListener('resize', () => {
  clearTimeout(_masonryT);
  _masonryT = setTimeout(() => { layoutMasonry(state.grid); syncStatusRail(state.page); }, 130);
});

/* ---- auth + chrome ---- */
const LOS_POLL_MS = 4000;
let losLoginOverride = false;
let losClearSamples = 0;
let entryGeneration = 0;

function stopLosPoll() {
  if (state.losTimer) clearInterval(state.losTimer);
  state.losTimer = null;
  state.losFn = null;
  state.losInterval = 0;
}
function stopLoginClock() {
  if (devClockTimer) clearInterval(devClockTimer);
  devClockTimer = null;
}
function hideAppForEntry() {
  stopPoll();
  if (state.railTimer) clearInterval(state.railTimer);
  state.railTimer = null; state.railFn = null; state.railNextAt = 0; updateRefreshStatus();
  const rail = $('statusrail'); if (rail) rail.textContent = '';
  $('app').hidden = true;
  const setup = $('onboarding'); if (setup) setup.hidden = true;
}
async function fetchLosStatus() {
  const ctrl = typeof AbortController === 'function' ? new AbortController() : null;
  const timeout = ctrl ? setTimeout(() => ctrl.abort(), 2500) : null;
  try {
    const r = await fetch('/api/los-status', { credentials: 'same-origin', cache: 'no-store',
      signal: ctrl ? ctrl.signal : undefined });
    const d = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error(d.error || ('HTTP ' + r.status));
    return d;
  } finally { if (timeout) clearTimeout(timeout); }
}
function losMetric(value, digits, unit, missing) {
  if (value == null || value === '') return missing;
  const n = Number(value);
  return Number.isFinite(n) ? n.toFixed(digits) + ' ' + unit : missing;
}
let losReferenceEntries = null;
function renderLosReference(optical, loading) {
  if (losReferenceEntries == null) {
    const page = (window.ONT_PAGES || []).find((item) => item.id === 'status-pon');
    const section = page && (page.sections || []).find((item) => item.kind === 'signal');
    const body = $('los-reference-body');
    losReferenceEntries = [];
    if (body && section) {
      for (const item of (section.reference || [])) {
        const current = h('td', { class: 'mono', text: '—' });
        const row = h('tr', {}, h('td', { text: item.label }), current,
          h('td', { class: 'mono', text: item.rangeLabel || '—' }));
        body.append(row);
        losReferenceEntries.push({ item, current, row });
      }
    }
  }
  for (const { item, current, row } of losReferenceEntries) {
    const raw = getPath(optical, item.path);
    const numeric = raw == null || raw === '' ? NaN : Number(raw);
    const unit = Number.isFinite(numeric) && item.unit ? ' ' + item.unit : '';
    current.textContent = loading ? fmt('Reading...') : applyFmt(item.fmt, raw) + unit;
    row.classList.toggle('outside', !loading && Number.isFinite(numeric) && item.range &&
      (numeric < item.range[0] || numeric > item.range[1]));
  }
}
function renderLosStatus(d) {
  const optical = d.optical || {};
  const loading = optical.loading === true;
  const rx = loading ? fmt('Reading...') : losMetric(optical.rx_dbm, 1, 'dBm', fmt('No signal'));
  const tx = loading ? fmt('Reading...') : losMetric(optical.tx_dbm, 1, 'dBm', fmt('Unavailable'));
  $('los-rx').textContent = rx;
  $('los-rx').className = 'los-reading mono' + (!loading && optical.rx_dbm == null ? ' bad' : '');
  $('los-tx').textContent = tx;
  $('los-state').textContent = fmt(d.state || 'Unknown');
  $('los-mode').textContent = fmt(d.pon_mode || 'Unknown');
  $('los-temp').textContent = loading ? fmt('Reading...') : losMetric(optical.temp_c, 1, '°C', fmt('Unavailable'));
  $('los-bias').textContent = loading ? fmt('Reading...') : losMetric(optical.bias_ma, 2, 'mA', fmt('Unavailable'));
  $('los-volt').textContent = loading ? fmt('Reading...') : losMetric(optical.volt, 2, 'V', fmt('Unavailable'));
  $('los-vendor').textContent = loading ? fmt('Reading...') : (optical.vendor || fmt('Unavailable'));
  renderLosReference(optical, loading);
  const status = $('los-status');
  status.className = 'los-status';
  const now = new Date();
  const checked = [now.getHours(), now.getMinutes(), now.getSeconds()].map(n => String(n).padStart(2, '0')).join(':');
  const age = Number(d.optical_age_s);
  status.textContent = loading ? fmt('Reading transceiver diagnostics...')
    : fmt('LOS checked {time}.{age}{activity}', {
      time: checked,
      age: Number.isFinite(age) && age >= 0 ? fmt(' Optical sample age: {seconds} s.', { seconds: age }) : '',
      activity: Number.isFinite(age) && age > 8
        ? fmt(' Refreshing the optical sample.') : fmt(' Monitoring for signal recovery.')
    });
}
function showLosPage(d, generation) {
  stopLoginClock(); hideAppForEntry(); stopLosPoll();
  $('login').hidden = true; $('los-page').hidden = false;
  losClearSamples = 0; renderLosStatus(d);
  const refresh = async () => {
    if (generation !== entryGeneration || $('los-page').hidden) return;
    try {
      const next = await fetchLosStatus();
      if (generation !== entryGeneration || $('los-page').hidden) return;
      renderLosStatus(next);
      if (next.los_known === true && next.los === false) {
        losClearSamples++;
        $('los-status').textContent = losClearSamples < 2
          ? fmt('Optical signal detected. Confirming that the link is stable...')
          : fmt('Optical signal restored. Opening login...');
        if (losClearSamples >= 2) showLogin();
      } else {
        losClearSamples = 0;
        if (next.los_known === false) {
          $('los-status').className = 'los-status err';
          $('los-status').textContent = fmt('The LOS sensor could not be read. Keeping diagnostics open.');
        }
      }
    } catch (e) {
      if (generation !== entryGeneration || $('los-page').hidden) return;
      $('los-status').className = 'los-status err';
      $('los-status').textContent = fmt('Could not refresh diagnostics. Retrying automatically...');
    }
  };
  state.losFn = refresh;
  state.losInterval = LOS_POLL_MS;
  if (!document.hidden) state.losTimer = setInterval(refresh, LOS_POLL_MS);
  setTimeout(refresh, 1500);  /* fill a cold opticald DDM cache sooner than the regular poll */
  $('los-login').focus();
}
async function showEntryScreen() {
  if (losLoginOverride) { showLogin(); return; }
  const generation = ++entryGeneration;
  state.csrf = null; stopLosPoll(); stopLoginClock(); hideAppForEntry();
  $('login').hidden = true; $('los-page').hidden = true;
  try {
    const d = await fetchLosStatus();
    if (generation !== entryGeneration) return;
    if (d.los_known === true && d.los === true) { showLosPage(d, generation); return; }
  } catch (e) { /* diagnostics must never block access to the normal login */ }
  if (generation === entryGeneration) showLogin();
}

/* Keep an already-open normal login truthful if fiber is unplugged later. This
 * polls only the cheap LOS/state query; the backend wakes opticald only after LOS. */
function watchLosFromLogin(generation) {
  const check = async () => {
    if (generation !== entryGeneration || $('login').hidden || losLoginOverride) return;
    try {
      const d = await fetchLosStatus();
      if (generation === entryGeneration && !$('login').hidden &&
          d.los_known === true && d.los === true) showLosPage(d, generation);
    } catch (e) { /* a diagnostic probe failure must not disturb login */ }
  };
  state.losFn = check;
  state.losInterval = 8000;
  if (!document.hidden) state.losTimer = setInterval(check, state.losInterval);
}

/* login-page banner: device wall-clock (ISO8601, ticking) + U-Boot MAC — unauthenticated.
 * The device time is a LOCAL wall-clock string; we treat it as TZ-free for arithmetic so
 * the browser's timezone never shifts what's shown. */
let devClockTimer = null;
const isoToEpoch = (s) => { const m = /^(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2}):(\d{2})/.exec(s || ''); return m ? Date.UTC(+m[1], +m[2] - 1, +m[3], +m[4], +m[5], +m[6]) / 1000 : null; };
/* human-readable but keeps YYYY-MM-DD + 24H: "2026-06-23 14:30:00" (space, not "T") */
const epochToIso = (secs) => new Date(secs * 1000).toISOString().slice(0, 19).replace('T', ' ');
async function loadDevInfo() {
  const el = $('login-meta'); if (!el) return;
  if (devClockTimer) { clearInterval(devClockTimer); devClockTimer = null; }
  try {
    const r = await fetch('/api/devinfo'); const d = await r.json();
    const mac = (d.mac || '').replace(/:/g, '').toUpperCase();   /* "C83A353F12E8" */
    let secs = isoToEpoch(d.time);
    const fallback = (d.time || '').replace('T', ' ');
    const render = () => { el.textContent = (secs != null ? epochToIso(secs) : fallback) + (mac ? '  ·  ' + mac : ''); };
    render();
    if (secs != null) devClockTimer = setInterval(() => { secs += 1; render(); }, 1000);
    maybeOfferTimeSync(d.epoch);
  } catch (e) { /* leave blank */ }
}

/* ---- browser time-sync (no RTC: the ONT boots at 1970; the dynamic admin password can't be
 * computed until the date is right). Compare in UTC so timezones never false-trigger. A plausible
 * clock is corrected silently, like a browser-backed NTP source; an unset or day-scale mismatch
 * still requires confirmation so a badly configured client cannot make a large silent jump. ---- */
const TS_AUTO_THRESHOLD = 60;         /* ignore sub-minute browser/device jitter */
const TS_CONFIRM_THRESHOLD = 86400;   /* a day-scale jump requires explicit confirmation */
const TS_UNSET_BEFORE = 1577836800;   /* before 2020 -> clock is effectively unset */
const TS_SOURCE_MIN = 1704067200;     /* backend accepts browser sources from 2024 through 2035 */
const TS_SOURCE_MAX = 2051222400;
let timeSyncAttempted = false;
let timeSyncInFlight = false;
async function requestTimeSync() {
  const res = await fetch('/api/synctime', { method: 'POST', credentials: 'same-origin',
    headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ epoch: String(Math.floor(Date.now() / 1000)) }) });
  if (!res.ok) throw new Error('sync');
}
async function autoSyncDeviceClock() {
  if (timeSyncAttempted || timeSyncInFlight) return;
  timeSyncAttempted = true; timeSyncInFlight = true;
  try {
    await requestTimeSync();
    /* Refresh the login clock after `date` has completed; the sync itself stays intentionally silent. */
    setTimeout(() => { if (!$('login').hidden) loadDevInfo(); }, 250);
  } catch (e) { /* retry on the next full page load, without interrupting login */ }
  finally { timeSyncInFlight = false; }
}
function maybeOfferTimeSync(deviceEpoch) {
  deviceEpoch = Number(deviceEpoch);
  if (!deviceEpoch || timeSyncAttempted || document.querySelector('.timesync-overlay')) return;
  const browser = Math.floor(Date.now() / 1000);
  if (browser < TS_SOURCE_MIN || browser > TS_SOURCE_MAX) return;
  const drift = Math.abs(browser - deviceEpoch);
  const unset = deviceEpoch < TS_UNSET_BEFORE;
  if (unset || drift >= TS_CONFIRM_THRESHOLD) { showTimeSync(deviceEpoch, unset); return; }
  if (drift >= TS_AUTO_THRESHOLD) autoSyncDeviceClock();
}
function showTimeSync(deviceEpoch, unset) {
  const now = Math.floor(Date.now() / 1000);
  const p2 = (n) => String(n).padStart(2, '0');
  /* fixed YYYY-MM-DD HH:MM:SS (local, matches the console's clock style) — mono-friendly, locale-proof */
  const fmtClock = (e) => { const d = new Date(e * 1000);
    return d.getFullYear() + '-' + p2(d.getMonth() + 1) + '-' + p2(d.getDate()) + ' ' + p2(d.getHours()) + ':' + p2(d.getMinutes()) + ':' + p2(d.getSeconds()); };
  const human = (s) => { const direction = s < 0 ? 'ahead' : 'behind'; s = Math.abs(s); const y = Math.floor(s / 31536000), d = Math.floor(s / 86400), hh = Math.floor(s / 3600), m = Math.floor(s / 60);
    const u = (n, w) => fmt(n === 1 ? '{count} ' + w + ' {direction}' : '{count} ' + w + 's {direction}',
      { count: n, direction: fmt(direction) });
    return y >= 1 ? u(y, 'year') : d >= 1 ? u(d, 'day') : hh >= 1 ? u(hh, 'hour') : u(Math.max(1, m), 'minute'); };
  const ontVal = h('span', { class: 'ts-val mono', text: fmtClock(deviceEpoch) });
  const ontRow = h('div', { class: 'ts-row bad' }, h('span', { class: 'ts-tag', text: 'ONT' }), ontVal);
  const delta  = h('div', { class: 'ts-delta', text: human(now - Number(deviceEpoch)) });
  const status = h('p', { class: 'ts-status', role: 'status' });
  const upd = h('button', { text: 'Proceed' });
  const actions = h('div', { class: 'ts-actions' }, upd);
  const overlay = h('div', { class: 'reboot-overlay timesync-overlay' },
    h('div', { class: 'reboot-box timesync-box' },
      h('h3', { text: 'Device clock out of sync' }),
      h('p', { class: 'ts-lead', text: unset
        ? 'This ONT has no battery-backed clock, so its time resets to 1970 after a cold boot. Signing in needs the correct date; continue to set it from this device.'
        : 'The ONT clock differs substantially from this device. Continue to use this device as the time source.' }),
      h('div', { class: 'ts-compare' }, ontRow,
        h('div', { class: 'ts-row' }, h('span', { class: 'ts-tag', text: 'This device' }), h('span', { class: 'ts-val mono', text: fmtClock(now) }))),
      delta, status, actions));
  const setStatus = (t, kind) => { status.textContent = fmt(t); status.className = 'ts-status' + (kind ? ' ' + kind : ''); };
  upd.addEventListener('click', async () => {
    upd.disabled = true; setStatus('Updating device time…');
    try {
      await requestTimeSync();
      ontRow.classList.remove('bad'); ontVal.textContent = fmtClock(Math.floor(Date.now() / 1000)); delta.remove();
      setStatus('Device time set — you can sign in now.', 'ok');
      timeSyncAttempted = true;
      setTimeout(() => { overlay.remove(); if (!$('login').hidden) loadDevInfo(); }, 1100);
    } catch (e) { setStatus('Update failed — try again.', 'err'); upd.disabled = false; }
  });
  document.body.append(overlay);
}
async function checkDeviceClock() {
  try { const r = await fetch('/api/devinfo'); const d = await r.json(); maybeOfferTimeSync(d.epoch); } catch (e) { /* ignore */ }
}
function showLogin() {
  entryGeneration++; state.csrf = null; stopLosPoll(); hideAppForEntry();
  $('los-page').hidden = true; $('login').hidden = false;
  $('u').focus(); loadDevInfo();
  if (!losLoginOverride) watchLosFromLogin(entryGeneration);
}

/* ---- SUSER-only factory-reset onboarding ------------------------------ */
const setupState = {
  generation: 0, step: 1, maxVisited: 1, data: null, form: null,
  error: '', timer: null, progress: null, ispDialog: null
};

const SETUP_ISP_PROFILES = {
  none: { label: 'None', ponMode: 0, requireGponIdentity: false, forceDeviceMode: '' },
  as6400: { label: 'AS6400', ponMode: 1, requireGponIdentity: true, forceDeviceMode: 'hybrid' }
};

function setupProfile() {
  return SETUP_ISP_PROFILES[setupState.form && setupState.form.isp] || SETUP_ISP_PROFILES.none;
}

function setupPonLabel(mode) {
  return Number(mode) === 2 ? 'EPON' : Number(mode) === 3 ? 'P2P Ethernet' : 'GPON';
}

function stopOnboardingProgress() {
  if (setupState.timer) clearTimeout(setupState.timer);
  setupState.timer = null;
}

function setupTopChrome(root) {
  const dark = document.documentElement.getAttribute('data-theme') === 'dark';
  const brand = (window.ONT_BRAND && window.ONT_BRAND.name) || 'ZRV1';
  const language = window.ONT_I18N ? window.ONT_I18N.createMenu('setup-language') : null;
  const theme = h('button', { id: 'setup-theme-toggle', class: 'icon-btn theme-toggle', type: 'button',
    title: dark ? 'Use light theme' : 'Use dark theme', 'aria-label': dark ? 'Use light theme' : 'Use dark theme',
    'aria-pressed': dark ? 'true' : 'false', text: '\u25d0' });
  theme.addEventListener('click', toggleTheme);
  const signout = h('button', { class: 'ghost small setup-signout', type: 'button', text: 'Sign out' });
  signout.addEventListener('click', async () => {
    dismissSetupIspRequirements();
    stopOnboardingProgress();
    try { await api('/api/logout', 'POST', {}); } catch (e) { /* session may already be gone */ }
    state.onboardingPending = false; state.onboardingWaiting = false;
    losLoginOverride = false; showEntryScreen();
  });
  root.append(h('header', { class: 'setup-bar' },
    h('div', { class: 'setup-brand' }, h('span', { class: 'dot' }), h('span', { class: 'brand-name', text: brand })),
    h('div', { class: 'setup-bar-actions' }, h('span', { class: 'setup-user', text: 'OpenPON administrator' }),
      language, theme, signout)));
}

function setupPageHead(stepText) {
  return h('div', { class: 'setup-page-head' },
    h('div', {}, h('h1', { text: 'Initial setup' }),
      h('p', { text: 'Review the detected configuration before using the management interface.' })),
    h('span', { class: 'setup-progress-copy', text: stepText || '' }));
}

function setupContentHead(step, title, description) {
  return h('header', { class: 'setup-content-head' },
    h('p', { class: 'setup-kicker', text: fmt('Step {step} of 4', { step }) }),
    h('h2', { text: title }), h('p', { text: description }));
}

function setupSection(title, hint, ...children) {
  const copy = h('div', {}, h('h3', { text: title }));
  if (hint) copy.append(h('p', { text: hint }));
  return h('section', { class: 'setup-section' }, h('div', { class: 'setup-section-head' }, copy), ...children);
}

function setupSummary(items) {
  const dl = h('dl', { class: 'setup-summary' });
  items.forEach((item) => dl.append(h('div', {}, h('dt', { text: item[0] }),
    h('dd', { class: item[2] || '', text: item[1] == null || item[1] === '' ? '-' : String(item[1]) }))));
  return dl;
}

function setupStatusRow(label, value, kind) {
  return h('div', { class: 'setup-status-row' }, h('span', { class: 'setup-status-dot ' + (kind || '') }),
    h('span', { class: 'setup-status-label', text: label }),
    h('span', { class: 'setup-status-value', text: value == null || value === '' ? '-' : String(value) }));
}

function clearSetupError() {
  setupState.error = '';
  const error = document.querySelector('#onboarding .setup-error');
  if (error) error.textContent = '';
}

function dismissSetupIspRequirements() {
  const dialog = setupState.ispDialog;
  if (dialog) dialog.finish(null);
}

function showSetupIspRequirements(form, previous) {
  dismissSetupIspRequirements();
  const generation = setupState.generation;
  const titleId = 'setup-isp-requirements-' + (++confirmDialogSeq);
  let settled = false;
  let overlay;
  const finish = (accepted) => {
    if (settled) return;
    settled = true;
    document.removeEventListener('keydown', onKey);
    if (overlay) overlay.remove();
    if (setupState.ispDialog && setupState.ispDialog.finish === finish)
      setupState.ispDialog = null;
    if (accepted == null || setupState.generation !== generation || setupState.form !== form) return;
    if (!accepted) Object.assign(form, previous);
    renderSetupWizard(3);
    if (accepted) requestAnimationFrame(() => {
      const vendor = document.querySelector('#onboarding [name="ponVendor"]');
      if (vendor) vendor.focus();
    });
  };
  const onKey = (event) => {
    if (event.key === 'Escape') { event.preventDefault(); finish(false); }
  };
  const requirements = [
    ['Vendor ID', 'Exactly 4 printable characters'],
    ['ONU model', 'Up to 20 characters'],
    ['GPON serial number', 'Exactly 12 characters; starts with Vendor ID'],
    ['PLOAM password', 'Up to 10 printable characters']
  ];
  const list = h('div', { class: 'isp-required-list' });
  requirements.forEach((item) => list.append(h('div', { class: 'isp-required-row' },
    h('strong', { text: item[0] }), h('span', { class: 'isp-required-rule', text: item[1] }))));
  const cancel = h('button', { class: 'ghost', type: 'button', text: 'Cancel',
    onClick: () => finish(false) });
  const accept = h('button', { type: 'button', text: 'Continue', onClick: () => finish(true) });
  const box = h('div', { class: 'reboot-box isp-requirements-box', role: 'dialog', 'aria-modal': 'true',
    'aria-labelledby': titleId },
    h('h3', { id: titleId, text: 'Complete the AS6400 profile' }),
    h('p', { class: 'confirm-message',
      text: 'Enter all four identity values before continuing with the initial setup.' }),
    list,
    h('div', { class: 'isp-pinned-note' }, h('strong', { text: 'Applied automatically' }),
      h('span', { text: 'GPON and Hybrid mode will be selected and pinned while this profile is active.' })),
    h('div', { class: 'review-actions' }, cancel, accept));
  overlay = h('div', { class: 'reboot-overlay isp-requirements-overlay' }, box);
  overlay.addEventListener('click', (event) => { if (event.target === overlay) finish(false); });
  document.addEventListener('keydown', onKey);
  setupState.ispDialog = { finish };
  document.body.append(overlay);
  setTimeout(() => cancel.focus(), 0);
}

function setupField(label, key, options) {
  options = options || {};
  const title = h('span', {}, label);
  if (options.required) title.append(h('span', { class: 'setup-required', text: ' *' }));
  let input;
  if (options.options) {
    input = h('select', { name: key, disabled: options.disabled });
    options.options.forEach((item) => input.append(h('option', {
      value: item[0], text: item[1], disabled: !!item[2]
    })));
    input.value = setupState.form[key];
  } else {
    input = h('input', { name: key, type: options.type || 'text', maxlength: options.maxLength,
      placeholder: options.placeholder, disabled: options.disabled, class: options.mono ? 'mono' : '' });
    input.value = setupState.form[key] || '';
  }
  const eventName = options.options ? 'change' : 'input';
  input.addEventListener(eventName, () => {
    if (key === 'isp') {
      const form = setupState.form;
      const nextIsp = input.value;
      if (!form || nextIsp === form.isp) return;
      const previous = {
        isp: form.isp,
        ponMode: form.ponMode,
        ponModeLabel: form.ponModeLabel,
        deviceMode: form.deviceMode,
        ponVendor: form.ponVendor,
        model: form.model,
        gponSn: form.gponSn,
        ploam: form.ploam
      };
      form.isp = nextIsp;
      clearSetupError();
      const profile = setupProfile();
      if (profile.ponMode) {
        form.ponMode = profile.ponMode;
        form.ponModeLabel = setupPonLabel(profile.ponMode);
      }
      if (profile.forceDeviceMode) form.deviceMode = profile.forceDeviceMode;
      if (nextIsp === 'as6400') {
        form.ponVendor = '';
        form.model = '';
        form.gponSn = '';
        form.ploam = '';
      }
      renderSetupWizard(3);
      if (nextIsp === 'as6400') showSetupIspRequirements(form, previous);
      return;
    }
    if (key === 'tzIndex') {
      const form = setupState.form;
      const selected = Number(input.value);
      const browserTz = detectBrowserTimezone();
      form.tzIndex = selected;
      form.timezoneDetected = !!browserTz && browserTz.index === selected;
      form.timezoneLabel = form.timezoneDetected
        ? browserTz.label : (ONT_TZ_OPTIONS[selected] || ['', formatUtcOffset(ONT_TZ_OFFSETS[selected])])[1];
      clearSetupError();
      return;
    }
    setupState.form[key] = input.value;
    clearSetupError();
  });
  return h('label', { class: 'field' + (options.wide ? ' wide' : '') }, title, input);
}

function setupReviewRow(label, value, tag, ok) {
  return h('div', { class: 'setup-review-row' }, h('dt', { text: label }), h('dd', { text: value }),
    h('span', { class: 'tag' + (ok ? ' ok' : ''), text: tag }));
}

async function loadSetupData() {
  const groups = ['system', 'deviceinfo', 'optical', 'omci', 'ssh', 'accounts',
    'omci_clone', 'ispcfg', 'gpon_ploam', 'omci_info', 'epon', 'epon_auth', 'time'];
  const values = await Promise.all(groups.map((group) =>
    api('/api/status/' + group).catch(() => ({}))));
  const data = {};
  groups.forEach((group, index) => { data[group] = values[index] || {}; });
  return data;
}

function setupFormFromData(data) {
  const device = data.deviceinfo || {}, clone = data.omci_clone || {}, eponAuth = data.epon_auth || {};
  const currentMode = String(device.mode || '').toLowerCase();
  const ponMode = [1, 2, 3].includes(Number(device.pon_mode)) ? Number(device.pon_mode) : 1;
  const currentIsp = data.ispcfg && data.ispcfg.isp === 'as6400' && ponMode === 1 ? 'as6400' : 'none';
  const browserTz = detectBrowserTimezone();
  const configuredTz = Number(data.time && data.time.tz_index);
  const tzIndex = browserTz ? browserTz.index
    : Number.isInteger(configuredTz) && configuredTz >= 0 && configuredTz < ONT_TZ_OFFSETS.length ? configuredTz : 9;
  return {
    authMode: data.accounts && data.accounts.admin_auth_static ? 'static' : 'dynamic',
    adminPassword: '', confirmPassword: '',
    sshEnabled: !(data.ssh && data.ssh.enabled === false),
    sshPort: String((data.ssh && data.ssh.port) || 22),
    isp: currentIsp,
    ponMode,
    ponModeLabel: String(device.pon_mode_label || setupPonLabel(ponMode)),
    deviceMode: currentIsp === 'as6400' ? 'hybrid'
      : ['sfu', 'hgu', 'hybrid'].includes(currentMode) ? currentMode : 'hybrid',
    ponVendor: String(device.pon_vendor || device.vendor || '').slice(0, 4),
    model: String(clone.model || ''),
    gponSn: String(device.gpon_sn || ''),
    ploam: String((data.gpon_ploam && data.gpon_ploam.password) || ''),
    eponMac: String(device.elan_mac || ''),
    eponLoid: String(eponAuth.loid || ''),
    eponLoidPassword: String(eponAuth.password || ''),
    tzIndex,
    timezoneDetected: !!browserTz,
    timezoneLabel: browserTz ? browserTz.label : ONT_TZ_OPTIONS[tzIndex][1]
  };
}

async function reloadOnboardingWizard(step) {
  dismissSetupIspRequirements();
  stopOnboardingProgress();
  const data = await loadSetupData();
  const ponMode = Number(data.deviceinfo && data.deviceinfo.pon_mode);
  if (![1, 2, 3].includes(ponMode))
    throw new Error('Could not read the current PON configuration. Try again when the device is ready.');
  const target = Math.max(1, Math.min(3, Number(step) || 1));
  setupState.data = data;
  setupState.form = setupFormFromData(data);
  setupState.error = '';
  setupState.step = target;
  setupState.maxVisited = target;
  state.onboardingWaiting = false;
  renderSetupWizard(target);
}

async function continueWithoutOnboardingVerification() {
  if (!await askConfirm('The saved PON configuration will be kept, but optical registration will not be verified. You can check PON status later from the management interface.', {
    title: 'Continue without PON verification?', confirmLabel: 'Continue'
  })) return false;
  await api('/api/action', 'POST', { action: 'onboarding_skip', args: {} });
  state.onboardingPending = false;
  state.onboardingWaiting = false;
  showApp();
  return true;
}

function setupScreen(step) {
  const data = setupState.data || {}, form = setupState.form;
  const pane = h('div', { class: 'setup-pane' });
  if (step === 1) {
    const sys = data.system || {}, dev = data.deviceinfo || {}, omci = data.omci || {};
    const optical = data.optical || {}, info = data.omci_info || {};
    const link = sys.lan_link === 'up'
      ? [sys.lan_speed, sys.lan_duplex].filter(Boolean).join(', ') || 'Connected'
      : sys.lan_link === 'down' ? 'Link down' : 'Management link available';
    const isGpon = Number(form.ponMode) === 1;
    const o5 = isGpon && omci.state === 'O5';
    const ponState = isGpon ? (omci.state || 'Reading...')
      : fmt('{protocol} configured', { protocol: form.ponModeLabel });
    const rx = optical.rx_dbm == null ? 'Reading unavailable' : Number(optical.rx_dbm).toFixed(2) + ' dBm';
    const identityLabel = isGpon ? 'GPON SERIAL' : 'ELAN MAC';
    const identityValue = isGpon ? dev.gpon_sn : dev.elan_mac;
    const protocolStatus = isGpon
      ? setupStatusRow('Configured OMCC', info.omcc_cfg || '0x80', 'ok')
      : setupStatusRow('Registration mode', form.ponModeLabel, 'ok');
    pane.append(
      setupSection('Hardware', 'Identity retained by the device.', setupSummary([
        ['MODEL', sys.model || sys.device_name || 'RTL9602C ONT'],
        [identityLabel, identityValue || '-', 'mono'],
        ['FIRMWARE', sys.fw || sys.sw || dev.fw_version || '-']
      ])),
      setupSection('Connection checks', 'Setup can continue while the optical link is offline.',
        h('div', { class: 'setup-status-list' },
          setupStatusRow('Ethernet', link, sys.lan_link === 'down' ? 'warn' : 'ok'),
          setupStatusRow('Time zone', form.timezoneLabel,
            form.timezoneDetected ? 'ok' : 'warn'),
          setupStatusRow('PON link', ponState, isGpon ? (o5 ? 'ok' : 'warn') : ''),
          setupStatusRow('Receive power', rx, optical.rx_dbm == null ? 'warn' : 'ok'),
          protocolStatus)));
    return h('section', { class: 'setup-screen' },
      setupContentHead(1, 'Check the device', 'These values are read from the ONT. Nothing is changed during this check.'), pane);
  }

  if (step === 2) {
    const method = setupField('Password method', 'authMode', { wide: true, options: [
      ['dynamic', 'Daily device password'], ['static', 'Static password']
    ] });
    const passwordFields = h('div', { class: 'setup-form' }, method);
    if (form.authMode === 'static') {
      passwordFields.append(setupField('New password', 'adminPassword', { type: 'password', maxLength: 30, required: true }),
        setupField('Confirm password', 'confirmPassword', { type: 'password', maxLength: 30, required: true }));
    }
    const authNote = form.authMode === 'static'
      ? 'The static password is stored in protected device configuration and applies to the web interface and SSH.'
      : 'The daily password is derived from the device and current date. No fixed password is accepted.';
    const sshPort = h('input', { class: 'port-field', type: 'number', min: '1', max: '65535', value: form.sshPort,
      disabled: !form.sshEnabled, 'aria-label': 'SSH port' });
    sshPort.addEventListener('input', () => { form.sshPort = sshPort.value; clearSetupError(); });
    const sshToggle = h('input', { class: 'toggle', type: 'checkbox', checked: form.sshEnabled, 'aria-label': 'Enable SSH' });
    sshToggle.checked = !!form.sshEnabled;
    sshToggle.addEventListener('change', () => { form.sshEnabled = sshToggle.checked; renderSetupWizard(2); });
    pane.append(
      setupSection('Administrator password', '', passwordFields, h('p', { class: 'setup-form-note', text: authNote })),
      setupSection('Management service', 'SSH is available from the management LAN.',
        h('div', { class: 'setup-toggle-list' }, h('label', { class: 'setup-toggle-row' },
          h('span', { class: 'setup-toggle-copy' }, h('strong', { text: 'Secure Shell (SSH)' }),
            h('span', { text: 'Encrypted command-line and file-transfer access' })), sshPort, sshToggle))),
      setupSection('Device time', 'The browser selects the initial time zone. You can change it before applying.',
        h('div', { class: 'setup-form' }, setupField('Time zone', 'tzIndex', {
          wide: true, options: ONT_TZ_OPTIONS
        }))));
    return h('section', { class: 'setup-screen' },
      setupContentHead(2, 'Administrator access', 'Choose how the OpenPON administrator password works and whether SSH remains available.'), pane);
  }

  if (step === 3) {
    const profile = setupProfile();
    const isGpon = Number(form.ponMode) === 1;
    const required = isGpon && profile.requireGponIdentity;
    const modePinned = !!profile.forceDeviceMode;
    const modeDisabled = modePinned || !isGpon;
    const protocolText = profile.ponMode
      ? fmt('{protocol} (pinned by {profile})', {
          protocol: setupPonLabel(profile.ponMode), profile: profile.label
        })
      : fmt('{protocol} (configured)', { protocol: form.ponModeLabel });
    const protocol = h('label', { class: 'field' }, h('span', { text: 'PON protocol' }),
      h('select', { disabled: true }, h('option', { text: protocolText })));
    const ispField = setupField('ISP special configuration', 'isp', { disabled: !isGpon, options: [
      ['none', 'None'], ['as6400', 'AS6400', !isGpon]
    ] });
    const modeField = setupField('Device mode', 'deviceMode', { disabled: modeDisabled, options: [
      ['sfu', 'SFU'], ['hgu', 'HGU'], ['hybrid', 'Hybrid']
    ] });
    const operating = h('div', { class: 'setup-form' }, ispField, protocol, modeField);
    const pinText = !isGpon
      ? fmt('SFU, HGU, and Hybrid are GPON/OMCI modes. The current value is preserved for {protocol}.',
          { protocol: form.ponModeLabel })
      : modePinned
      ? 'AS6400 requires GPON and Hybrid mode. Both selectors stay pinned while this profile is selected.'
      : 'Hybrid is the factory default and supports both bridge and routed provisioning.';
    operating.append(h('p', { class: 'setup-form-note wide' + (modePinned ? ' pin' : ''), text: pinText }));
    pane.append(setupSection('PON operation', isGpon
      ? 'Select the provider-specific behavior before setting the identity.'
      : Number(form.ponMode) === 2
      ? 'The detected protocol is preserved; EPON authentication can be updated below.'
      : 'The detected protocol and its link settings are preserved.', operating));
    if (isGpon) {
      const identitySummary = setupSummary([
        ['VENDOR ID', form.ponVendor || '-'], ['GPON SERIAL', form.gponSn || '-', 'mono'],
        ['OMCC VERSION', '0x80', 'mono']
      ]);
      const identity = h('div', { class: 'setup-form' },
        setupField('Vendor ID', 'ponVendor', { maxLength: 4, required, mono: true }),
        setupField('ONU model', 'model', { maxLength: 20, required }),
        setupField('GPON serial number', 'gponSn', { maxLength: 12, required, mono: true }),
        setupField('PLOAM password', 'ploam', { type: 'password', maxLength: 10, required, mono: true }));
      const vendorInput = identity.querySelector('[name="ponVendor"]');
      const snInput = identity.querySelector('[name="gponSn"]');
      const summaryValues = identitySummary.querySelectorAll('dd');
      const refreshIdentitySummary = () => {
        summaryValues[0].textContent = form.ponVendor || '-';
        summaryValues[1].textContent = form.gponSn || '-';
      };
      vendorInput.addEventListener('input', () => {
        form.ponVendor = vendorInput.value.toUpperCase(); vendorInput.value = form.ponVendor;
        if (form.ponVendor.length === 4 && form.gponSn.length === 12) {
          form.gponSn = form.ponVendor + form.gponSn.slice(4);
          snInput.value = form.gponSn;
        }
        refreshIdentitySummary();
      });
      snInput.addEventListener('input', () => {
        form.gponSn = snInput.value;
        refreshIdentitySummary();
      });
      pane.append(setupSection('GPON identity', required
        ? 'All identity fields are required by the AS6400 profile.'
        : 'Keep the detected values unless your OLT requires a different identity.',
        identitySummary, h('div', { style: 'height:12px' }), identity));
    } else if (Number(form.ponMode) === 2) {
      const eponSummary = setupSummary([
        ['PROTOCOL', 'EPON'], ['ELAN MAC', form.eponMac || '-', 'mono'],
        ['LOID', form.eponLoid || 'Not configured', 'mono']
      ]);
      const eponIdentity = h('div', { class: 'setup-form' },
        setupField('ELAN MAC address', 'eponMac', { maxLength: 17, required: true, mono: true,
          placeholder: '00:11:22:33:44:55' }),
        setupField('LOID', 'eponLoid', { maxLength: 24, mono: true }),
        setupField('LOID password', 'eponLoidPassword', { type: 'password', maxLength: 12, mono: true }));
      const macInput = eponIdentity.querySelector('[name="eponMac"]');
      const loidInput = eponIdentity.querySelector('[name="eponLoid"]');
      const summaryValues = eponSummary.querySelectorAll('dd');
      macInput.addEventListener('input', () => {
        form.eponMac = macInput.value.toLowerCase(); macInput.value = form.eponMac;
        summaryValues[1].textContent = form.eponMac || '-';
      });
      const summaryLoid = summaryValues[2];
      loidInput.addEventListener('input', () => {
        summaryLoid.textContent = form.eponLoid || fmt('Not configured');
      });
      pane.append(setupSection('EPON identity',
        'Set the MAC address and CTC OAM credentials presented during EPON registration. A password requires a LOID.',
        eponSummary, h('div', { style: 'height:12px' }), eponIdentity));
    } else {
      pane.append(setupSection('P2P Ethernet identity',
        'P2P Ethernet does not use GPON identity, PLOAM, LOID, OMCC, or OMCI provisioning.',
        setupSummary([['PROTOCOL', form.ponModeLabel], ['ELAN MAC', (data.deviceinfo && data.deviceinfo.elan_mac) || '-', 'mono']])));
    }
    return h('section', { class: 'setup-screen' },
      setupContentHead(3, 'PON configuration', isGpon
        ? 'Configure mode, provider profile, and the identity presented during registration.'
        : Number(form.ponMode) === 2
        ? 'Configure the CTC OAM identity used for EPON registration.'
        : 'Review the detected protocol. GPON-specific settings remain untouched.'), pane);
  }

  const profileInfo = setupProfile();
  const profile = profileInfo.label;
  const isGpon = Number(form.ponMode) === 1;
  const isEpon = Number(form.ponMode) === 2;
  const auth = form.authMode === 'static' ? 'Static password' : 'Daily device password';
  const identityText = [form.ponVendor, form.model, form.gponSn].filter(Boolean).join(' / ') || 'Keep current identity';
  const eponIdentityText = fmt('ELAN MAC {mac} / LOID {loid}', {
    mac: form.eponMac || '-', loid: form.eponLoid || fmt('not configured')
  });
  const review = h('dl', { class: 'setup-review' },
    setupReviewRow('Administrator', fmt('OpenPON, {method}', { method: fmt(auth) }), 'Persistent', true),
    setupReviewRow('Limited user', 'admin / admin', 'Factory default', true),
    setupReviewRow('Time zone', form.timezoneLabel,
      form.timezoneDetected ? 'Browser detected' : 'Current setting', true),
    setupReviewRow('SSH', form.sshEnabled
      ? fmt('Enabled on TCP port {port}', { port: form.sshPort }) : 'Disabled', 'Live', true),
    setupReviewRow('PON mode', fmt('{protocol}{mode}', {
      protocol: form.ponModeLabel, mode: isGpon ? ' / ' + form.deviceMode.toUpperCase() : ''
    }), form.isp === 'as6400' ? 'Pinned' : 'Persistent', true),
    setupReviewRow('ISP configuration', profile, profile === 'AS6400' ? 'ME 280 override' : 'Stock', profile === 'AS6400'),
    setupReviewRow('PON identity', isGpon ? identityText : isEpon ? eponIdentityText : 'P2P Ethernet / ELAN MAC retained',
      isGpon || isEpon ? 'Live + saved' : 'Persistent', true));
  if (isGpon) review.append(setupReviewRow('OMCC version', '0x80', 'Persistent', true));
  pane.append(setupSection('Configuration summary', '', review,
    h('div', { class: 'setup-notice', text: isGpon
      ? 'Apply saves the configuration, briefly reprovisions OMCI, and then verifies O5, ME 84, and ME 131. WAN rows are not changed.'
      : isEpon
      ? 'Apply saves the EPON MAC and LOID credentials and applies both live through EPON OAM. GPON and OMCI checks are not run.'
      : 'Apply saves the configuration while preserving P2P Ethernet settings. GPON and OMCI checks are not run.' })));
  return h('section', { class: 'setup-screen' },
    setupContentHead(4, 'Review and apply', isGpon
      ? 'Check the values below. GPON registration briefly restarts after the save.'
      : isEpon
      ? 'Check the values below. The EPON identity is applied without starting GPON or OMCI.'
      : 'Check the values below. P2P Ethernet settings are preserved.'), pane);
}

function validateSetupStep(step) {
  const f = setupState.form;
  if (step === 2) {
    if (f.authMode === 'static') {
      if (!f.adminPassword || f.adminPassword.length > 30 || /[\s"'`$;|&<>\\]/.test(f.adminPassword))
        return 'Enter a static password of up to 30 printable characters without spaces or shell punctuation.';
      if (f.adminPassword !== f.confirmPassword) return 'The administrator passwords do not match.';
    }
    const port = Number(f.sshPort);
    if (!Number.isInteger(port) || port < 1 || port > 65535) return 'Enter a valid SSH port from 1 to 65535.';
  }
  if (step === 3) {
    const profile = setupProfile();
    const isGpon = Number(f.ponMode) === 1;
    const required = isGpon && profile.requireGponIdentity;
    if (profile.ponMode && profile.ponMode !== Number(f.ponMode))
      return fmt('{profile} is only available when GPON is configured.', { profile: profile.label });
    if (required && (!f.ponVendor || !f.model || !f.gponSn || !f.ploam))
      return 'AS6400 requires Vendor ID, ONU model, GPON serial number, and PLOAM password.';
    if (Number(f.ponMode) === 2) {
      const unsafe = /[\x00-\x1f\x7f"'`$;|&<>\\]/;
      if (!/^[0-9a-fA-F]{2}(?::[0-9a-fA-F]{2}){5}$/.test(f.eponMac || ''))
        return 'Enter the EPON MAC address in xx:xx:xx:xx:xx:xx format.';
      const macBytes = f.eponMac.split(':').map((part) => parseInt(part, 16));
      if ((macBytes[0] & 1) || !macBytes.some(Boolean))
        return 'EPON MAC address must be a non-zero unicast address.';
      if (f.eponLoidPassword && !f.eponLoid) return 'Enter an EPON LOID when a LOID password is configured.';
      if (f.eponLoid && (f.eponLoid.length > 24 || !/^[\x20-\x7e]+$/.test(f.eponLoid) || unsafe.test(f.eponLoid)))
        return 'EPON LOID must be 24 printable characters or fewer without shell punctuation.';
      if (f.eponLoidPassword && (f.eponLoidPassword.length > 12 || !/^[\x20-\x7e]+$/.test(f.eponLoidPassword) || unsafe.test(f.eponLoidPassword)))
        return 'EPON LOID password must be 12 printable characters or fewer without shell punctuation.';
      if (f.eponLoidPassword && f.eponLoid.length === 24)
        return 'Use up to 23 LOID characters when a LOID password is configured.';
      return '';
    }
    if (!isGpon) return '';
    if (f.ponVendor && !/^[\x20-\x7e]{4}$/.test(f.ponVendor)) return 'Vendor ID must contain exactly four printable characters.';
    if (f.model && (f.model.length > 20 || /[<>&"]/.test(f.model))) return 'ONU model must be 20 characters or fewer.';
    if (f.gponSn && (f.gponSn.length !== 12 || !/^[\x20-\x7e]+$/.test(f.gponSn) || /[<>&"]/.test(f.gponSn)))
      return 'GPON serial number must contain exactly 12 printable characters.';
    if (f.ponVendor && f.gponSn && f.gponSn.slice(0, 4) !== f.ponVendor)
      return 'The GPON serial prefix must match the Vendor ID.';
    if (f.ploam && (f.ploam.length > 10 || /[<>&"]/.test(f.ploam))) return 'PLOAM password must be 10 printable characters or fewer.';
    if (profile.forceDeviceMode) f.deviceMode = profile.forceDeviceMode;
  }
  return '';
}

function setupPayload() {
  const f = setupState.form;
  return {
    auth_mode: f.authMode, admin_password: f.authMode === 'static' ? f.adminPassword : '',
    ssh_enabled: !!f.sshEnabled, ssh_port: Number(f.sshPort),
    isp: f.isp, device_mode: setupProfile().forceDeviceMode || f.deviceMode,
    pon_mode: Number(f.ponMode),
    pon_vendor: Number(f.ponMode) === 1 ? f.ponVendor : '',
    model: Number(f.ponMode) === 1 ? f.model : '',
    gpon_sn: Number(f.ponMode) === 1 ? f.gponSn : '',
    ploam: Number(f.ponMode) === 1 ? f.ploam : '',
    epon_mac: Number(f.ponMode) === 2 ? f.eponMac : '',
    epon_loid: Number(f.ponMode) === 2 ? f.eponLoid : '',
    epon_loid_password: Number(f.ponMode) === 2 ? f.eponLoidPassword : '',
    tz_index: Number(f.tzIndex)
  };
}

function renderSetupWizard(step) {
  stopOnboardingProgress();
  setupState.step = Math.max(1, Math.min(4, Number(step) || setupState.step));
  setupState.maxVisited = Math.max(setupState.maxVisited, setupState.step);
  const root = $('onboarding'); root.textContent = ''; setupTopChrome(root);
  const main = h('main', { class: 'setup-main' },
    setupPageHead(fmt('Step {step} of 4', { step: setupState.step })));
  const steps = [
    ['Device check', 'Detected state'], ['Access', 'Password and SSH'],
    ['PON configuration', 'Mode and identity'], ['Review', 'Apply once']
  ];
  const nav = h('nav', { class: 'setup-steps', 'aria-label': 'Setup steps' });
  steps.forEach((item, index) => {
    const number = index + 1;
    const button = h('button', { class: 'setup-step' + (number < setupState.step ? ' is-complete' : ''),
      type: 'button', 'aria-current': number === setupState.step ? 'step' : null },
      h('span', { class: 'setup-step-number', text: number < setupState.step ? '\u2713' : String(number) }),
      h('span', {}, h('span', { class: 'setup-step-label', text: item[0] }), h('span', { class: 'setup-step-meta', text: item[1] })));
    button.disabled = number > setupState.maxVisited;
    button.addEventListener('click', () => { if (number <= setupState.maxVisited) { setupState.error = ''; renderSetupWizard(number); } });
    nav.append(button);
  });
  const mobile = h('div', { class: 'setup-mobile-progress', 'aria-hidden': 'true' });
  for (let i = 1; i <= 4; i++) mobile.append(h('span', { class: i < setupState.step ? 'is-complete' : i === setupState.step ? 'is-current' : '' }));
  const screenHost = h('div', { class: 'setup-screen-host' }, setupScreen(setupState.step));
  const error = h('p', { class: 'setup-error', role: 'alert', text: setupState.error });
  const skip = h('button', { class: 'setup-skip ghost', type: 'button', text: 'Skip setup' });
  const back = h('button', { class: 'ghost', type: 'button', text: 'Back', disabled: setupState.step === 1 });
  const next = h('button', { type: 'button', text: setupState.step === 4 ? 'Apply setup' : 'Continue' });
  skip.addEventListener('click', async () => {
    if (!await askConfirm('Current device configuration will be kept. You can configure these settings later.', {
      title: 'Skip initial setup?', confirmLabel: 'Skip setup'
    })) return;
    skip.disabled = true;
    try {
      await api('/api/action', 'POST', { action: 'onboarding_skip', args: {} });
      state.onboardingPending = false; state.onboardingWaiting = false; showApp();
    } catch (e) { setupState.error = e.message || 'Could not skip setup.'; renderSetupWizard(setupState.step); }
  });
  back.addEventListener('click', () => { setupState.error = ''; renderSetupWizard(setupState.step - 1); });
  next.addEventListener('click', async () => {
    const problem = validateSetupStep(setupState.step);
    if (problem) { setupState.error = problem; renderSetupWizard(setupState.step); return; }
    if (setupState.step < 4) { setupState.error = ''; renderSetupWizard(setupState.step + 1); return; }
    next.disabled = true; back.disabled = true; skip.disabled = true;
    setupState.error = '';
    try {
      await api('/api/action', 'POST', { action: 'onboarding_apply', args: setupPayload() });
      state.onboardingWaiting = Number(setupState.form.ponMode) === 1;
      renderOnboardingProgress();
    } catch (e) {
      /* Never label an interrupted request as saved. The reboot build delays
       * restart until after this response, so losing it means the commit was not
       * confirmed and the user must remain on the review step. */
      if (Number(setupState.form.ponMode) === 1 &&
          /networkerror|failed to fetch|load failed/i.test(String(e && e.message || e))) {
        setupState.error = 'The device did not confirm the configuration save. Wait for the interface to respond, then apply it again.';
        renderSetupWizard(4);
        return;
      }
      setupState.error = e.message || 'Setup could not be applied.';
      renderSetupWizard(4);
    }
  });
  const workspace = h('div', { class: 'setup-workspace' }, mobile, screenHost, error,
    h('footer', { class: 'setup-footer' }, skip, back, next));
  main.append(h('section', { class: 'setup-frame', 'aria-label': 'Initial setup wizard' }, nav, workspace));
  root.append(main);
}

function setSetupProgress(row, stateName, value) {
  if (!row) return;
  row.node.className = 'setup-progress-row ' + stateName;
  row.value.textContent = fmt(value || (stateName === 'done' ? 'Ready' : stateName === 'active' ? 'Waiting' : 'Pending'));
}

function usableSetupOltVendor(value) {
  const text = String(value || '').trim();
  if (!text || text === '-' || text === '\u2014') return '';
  const raw = text.split('(', 1)[0].trim().replace(/[\s:._-]/g, '');
  if (/^(?:0x)?0+$/i.test(raw)) return '';
  return text;
}

function setupProgressProblem(message) {
  stopOnboardingProgress();
  const progress = setupState.progress;
  if (!progress) return;
  progress.notice.className = 'setup-problem';
  progress.notice.textContent = fmt(message);
  progress.notice.hidden = false;
  progress.actions.textContent = '';
  const retry = h('button', { type: 'button', text: 'Check again' });
  const restart = h('button', { class: 'ghost', type: 'button', text: 'Start over' });
  const continueButton = h('button', { class: 'ghost', type: 'button', text: 'Continue without verification' });
  retry.addEventListener('click', async () => {
    retry.disabled = true; restart.disabled = true; continueButton.disabled = true;
    try {
      if (progress.reprovisionFailed)
        await api('/api/action', 'POST', { action: 'omci_reprovision' });
      progress.reprovisionFailed = false;
      progress.notice.hidden = true;
      retry.disabled = false; restart.disabled = false; continueButton.disabled = false;
      startOnboardingProgress(true);
    } catch (e) {
      retry.disabled = false; restart.disabled = false; continueButton.disabled = false;
      progress.notice.textContent = fmt('OMCI could not be restarted. Review the PON configuration and try again.');
    }
  });
  restart.addEventListener('click', async () => {
    retry.disabled = true; restart.disabled = true; continueButton.disabled = true;
    progress.notice.textContent = fmt('Reading the current configuration...');
    try {
      await reloadOnboardingWizard(1);
    } catch (e) {
      retry.disabled = false; restart.disabled = false; continueButton.disabled = false;
      progress.notice.textContent = fmt(e.message || 'Could not reload the current configuration.');
    }
  });
  continueButton.addEventListener('click', async () => {
    retry.disabled = true; restart.disabled = true; continueButton.disabled = true;
    try {
      if (!await continueWithoutOnboardingVerification()) {
        retry.disabled = false; restart.disabled = false; continueButton.disabled = false;
      }
    } catch (e) {
      retry.disabled = false; restart.disabled = false; continueButton.disabled = false;
      progress.notice.textContent = fmt(e.message || 'Could not finish initial setup.');
    }
  });
  progress.actions.append(restart, continueButton, retry);
}

async function setupProgressSuccess() {
  stopOnboardingProgress();
  const progress = setupState.progress;
  if (!progress) return;
  try {
    await api('/api/action', 'POST', { action: 'onboarding_complete', args: {} });
    state.onboardingPending = false; state.onboardingWaiting = false;
    progress.notice.className = 'setup-problem setup-success';
    progress.notice.textContent = fmt(progress.ponMode === 1
      ? 'Registration checks passed. The management interface is ready.'
      : progress.ponMode === 2
      ? 'EPON identity settings were applied. The management interface is ready.'
      : 'P2P Ethernet settings were preserved. The management interface is ready.');
    progress.notice.hidden = false;
    progress.actions.textContent = '';
    const open = h('button', { type: 'button', text: 'Open management interface' });
    open.addEventListener('click', showApp);
    progress.actions.append(open);
  } catch (e) {
    setupProgressProblem(progress.ponMode === 1
      ? 'The PON checks passed, but the first-run state could not be finalized. Check again.'
      : 'The configuration was saved, but the first-run state could not be finalized. Check again.');
  }
}

function startOnboardingProgress(reset) {
  stopOnboardingProgress();
  const p = setupState.progress;
  if (!p) return;
  if (reset || !p.started) {
    p.started = Date.now(); p.o5At = 0; p.sawNonO5 = false; p.lastVlan = 0;
    p.vendor = ''; p.me84 = false; p.finished = false; p.reprovisionFailed = false;
    setSetupProgress(p.rows.reprovision, 'active', 'Restarting');
    setSetupProgress(p.rows.o5, '', 'Pending');
    setSetupProgress(p.rows.me84, '', 'Pending');
    setSetupProgress(p.rows.me131, '', 'Pending');
  }
  const poll = async () => {
    if (!setupState.progress || p.finished || $('onboarding').hidden) return;
    if (document.hidden) { setupState.timer = setTimeout(poll, 2500); return; }
    const now = Date.now(), elapsed = now - p.started;
    try {
      const omci = await api('/api/status/omci');
      const raw = Number(omci.state_raw);
      const o5 = raw === 5 || omci.state === 'O5';
      if (omci.reprovision === 'failed') {
        p.reprovisionFailed = true;
        setSetupProgress(p.rows.reprovision, 'bad', 'Restart failed');
        setupProgressProblem('The OMCI service did not restart cleanly. Review the saved PON settings or try the reprovisioning step again.');
        return;
      }
      if (!o5 && !omci.loading) p.sawNonO5 = true;
      if (omci.reprovision === 'registering' || p.sawNonO5 || elapsed >= 6000)
        setSetupProgress(p.rows.reprovision, 'done', 'Reprovisioned');
      if (o5 && (p.sawNonO5 || elapsed >= 6000)) {
        if (!p.o5At) p.o5At = now;
        setSetupProgress(p.rows.o5, 'done', 'O5');
      } else {
        setSetupProgress(p.rows.o5, 'active', omci.loading ? 'Reading state' : (omci.state || 'Registering'));
      }

      if (p.o5At && (!p.lastVlan || now - p.lastVlan >= 7500)) {
        p.lastVlan = now;
        const vlan = await api('/api/status/omci_vlan');
        if (!vlan.loading) {
          p.vendor = usableSetupOltVendor(vlan.olt_vendor);
          p.me84 = Array.isArray(vlan.vlan_filter) && vlan.vlan_filter.length > 0;
        }
      }
      if (p.o5At) {
        setSetupProgress(p.rows.me84, p.me84 ? 'done' : 'active', p.me84 ? 'Populated' : 'Waiting for entries');
        setSetupProgress(p.rows.me131, p.vendor ? 'done' : 'active', p.vendor || 'Waiting for OLT vendor');
      }
      if (p.o5At && p.me84 && p.vendor) {
        p.finished = true; await setupProgressSuccess(); return;
      }
      const sinceO5 = p.o5At ? now - p.o5At : 0;
      if (p.o5At && sinceO5 >= 60000 && !p.me84 && !p.vendor) {
        setSetupProgress(p.rows.me84, 'bad', 'No entries');
        setSetupProgress(p.rows.me131, 'bad', 'OLT vendor unavailable');
        setupProgressProblem('O5 was reached, but ME 84 is empty and ME 131 did not provide an OLT vendor. Review the PON identity and ISP configuration, then check again.');
        return;
      }
      if (elapsed >= 180000) {
        if (!p.o5At) setSetupProgress(p.rows.o5, 'bad', 'O5 not reached');
        if (!p.me84) setSetupProgress(p.rows.me84, 'bad', 'No entries');
        if (!p.vendor) setSetupProgress(p.rows.me131, 'bad', 'OLT vendor unavailable');
        setupProgressProblem('Provisioning did not complete within three minutes. Review the PON configuration and try the checks again.');
        return;
      }
    } catch (e) {
      /* The temporary reboot-based reprovision build deliberately takes the
       * HTTP service down. Keep this page and its timer alive until it returns. */
      setSetupProgress(p.rows.reprovision, 'active', 'Restarting device');
      setSetupProgress(p.rows.o5, 'active', 'Waiting for device');
    }
    setupState.timer = setTimeout(poll, 2500);
  };
  poll();
}

function renderOnboardingProgress() {
  const ponMode = setupState.form ? Number(setupState.form.ponMode) : 1;
  const isGpon = ponMode === 1;
  const root = $('onboarding'); root.textContent = ''; setupTopChrome(root);
  const main = h('main', { class: 'setup-main' }, setupPageHead(isGpon ? 'Verifying' : 'Finishing'));
  const nav = h('nav', { class: 'setup-steps', 'aria-label': 'Completed setup steps' });
  [['Device check', 'Detected state'], ['Access', 'Password and SSH'], ['PON configuration', 'Mode and identity'], ['Review', 'Applied']]
    .forEach((item) => nav.append(h('button', { class: 'setup-step is-complete', type: 'button', disabled: true },
      h('span', { class: 'setup-step-number', text: '\u2713' }),
      h('span', {}, h('span', { class: 'setup-step-label', text: item[0] }), h('span', { class: 'setup-step-meta', text: item[1] })) )));
  const mobile = h('div', { class: 'setup-mobile-progress', 'aria-hidden': 'true' });
  for (let i = 0; i < 4; i++) mobile.append(h('span', { class: 'is-complete' }));
  const list = h('div', { class: 'setup-progress-list' });
  const rows = {};
  const add = (key, label, stateName, value) => {
    const valueNode = h('span', { class: 'setup-progress-value', text: value });
    const node = h('div', { class: 'setup-progress-row ' + stateName }, h('span', { class: 'setup-progress-mark' }),
      h('span', { class: 'setup-progress-label', text: label }), valueNode);
    rows[key] = { node, value: valueNode }; list.append(node);
  };
  add('saved', 'Configuration saved', 'done', 'Persistent');
  if (isGpon) {
    add('reprovision', 'Restart and reprovision OMCI', 'active', 'Restarting device');
    add('o5', 'Wait for PON operational state', '', 'Pending');
    add('me84', 'Wait for ME 84 VLAN data', '', 'Pending');
    add('me131', 'Wait for ME 131 OLT vendor', '', 'Pending');
  } else if (ponMode === 2) {
    add('protocol', 'Apply EPON MAC and LOID credentials', 'done', 'Configured');
    add('omci', 'GPON and OMCI checks', 'done', 'Not applicable');
  } else {
    add('protocol', fmt('Preserve {protocol} registration data', {
      protocol: setupPonLabel(ponMode)
    }), 'done', 'Unchanged');
    add('omci', 'GPON and OMCI checks', 'done', 'Not applicable');
  }
  const notice = h('div', { class: 'setup-problem', hidden: true });
  const actions = h('div', { class: 'setup-progress-actions' });
  const restart = h('button', { class: 'ghost', type: 'button', text: 'Start over' });
  const continueButton = h('button', { class: 'ghost', type: 'button', text: 'Continue without verification' });
  restart.addEventListener('click', async () => {
    restart.disabled = true; continueButton.disabled = true;
    notice.className = 'setup-problem';
    notice.textContent = fmt('Reading the current configuration...');
    notice.hidden = false;
    try {
      await reloadOnboardingWizard(1);
    } catch (e) {
      restart.disabled = false; continueButton.disabled = false;
      notice.textContent = fmt(e.message || 'Could not reload the current configuration.');
    }
  });
  continueButton.addEventListener('click', async () => {
    restart.disabled = true; continueButton.disabled = true;
    stopOnboardingProgress();
    try {
      if (!await continueWithoutOnboardingVerification()) {
        restart.disabled = false; continueButton.disabled = false;
        startOnboardingProgress(false);
      }
    } catch (e) {
      restart.disabled = false; continueButton.disabled = false;
      notice.className = 'setup-problem';
      notice.textContent = fmt(e.message || 'Could not finish initial setup.');
      notice.hidden = false;
      startOnboardingProgress(false);
    }
  });
  actions.append(restart, continueButton);
  const pane = h('section', { class: 'setup-progress-pane' }, h('h2', { text: 'Applying PON configuration' }),
    h('p', { text: isGpon
      ? 'The ONT will reboot to apply the new identity. Keep this page open; verification resumes automatically after startup.'
      : ponMode === 2
      ? 'The EPON MAC and authentication credentials were applied through OAM. GPON and OMCI verification is not applicable.'
      : fmt('{protocol} does not use the GPON/OMCI verification sequence.',
          { protocol: setupPonLabel(ponMode) }) }),
    list, notice, actions);
  const workspace = h('div', { class: 'setup-workspace' }, mobile, pane);
  main.append(h('section', { class: 'setup-frame', 'aria-label': 'Setup verification' }, nav, workspace));
  root.append(main);
  setupState.progress = { rows, notice, actions, started: 0, o5At: 0, sawNonO5: false,
    lastVlan: 0, vendor: '', me84: false, finished: false, ponMode };
  if (isGpon) startOnboardingProgress(true);
  else setupState.timer = setTimeout(setupProgressSuccess, 250);
}

async function showOnboarding(waiting, keepForm) {
  dismissSetupIspRequirements();
  const generation = ++setupState.generation;
  stopOnboardingProgress(); entryGeneration++; stopLosPoll(); stopLoginClock(); hideAppForEntry();
  $('login').hidden = true; $('los-page').hidden = true;
  const root = $('onboarding'); root.hidden = false; root.textContent = ''; setupTopChrome(root);
  const loadingMain = h('main', { class: 'setup-main' }, setupPageHead(waiting ? 'Verifying' : 'Reading device'));
  loadingMain.append(h('section', { class: 'setup-frame' }, h('div', { class: 'setup-loading', style: 'grid-column:1/-1' },
    h('div', {}, h('span', { class: 'spinner' }), h('span', { text: waiting ? 'Resuming registration checks...' : 'Reading current configuration...' })) )));
  root.append(loadingMain);
  if (waiting) { renderOnboardingProgress(); return; }
  if (!keepForm || !setupState.form) {
    const data = await loadSetupData();
    if (generation !== setupState.generation || root.hidden) return;
    setupState.data = data; setupState.form = setupFormFromData(data);
    setupState.step = 1; setupState.maxVisited = 1;
  }
  renderSetupWizard(keepForm ? 3 : 1);
}

function showPostLogin(response) {
  state.onboardingPending = state.role === 'admin' && !!response.onboarding_pending;
  state.onboardingWaiting = state.onboardingPending && !!response.onboarding_waiting;
  if (state.onboardingPending) return showOnboarding(state.onboardingWaiting, false);
  return showApp();
}

async function showApp() {
  dismissSetupIspRequirements();
  stopOnboardingProgress();
  entryGeneration++; stopLosPoll(); stopLoginClock();
  $('los-page').hidden = true; $('login').hidden = true; $('onboarding').hidden = true;
  $('app').hidden = false; $('dev-role').textContent = fmt(
    state.role === 'admin' ? 'Administrator' : state.role === 'user' ? 'User' : state.role);
  /* Boot mode is a presentation and authorization boundary. Resolve it before
   * constructing navigation so Legacy-only hiding never flashes clone controls. */
  try {
    state.zrvboot = await api('/api/status/zrvboot');
    state.zrvLegacy = state.zrvboot && state.zrvboot.zrvboot_mode === 'legacy';
  } catch (e) {
    state.zrvboot = null;
    state.zrvLegacy = true;  /* fail closed: never expose identity editors without boot-policy state */
  }
  /* Probe the configured optical stack so mode-specific pages follow Boa after reboot. */
  try { const e = await api('/api/status/epon'); const m = String((e && e.pon_mode) || '').toLowerCase();
    state.pon = m.includes('epon') ? 'epon' : m.includes('p2p') ? 'p2p' : 'gpon'; }
  catch (e) { state.pon = 'gpon'; }
  buildNav(); buildStatusRail(); checkDeviceClock();
  /* Cheap live status groups (optical/omci) are pre-warmed server-side the instant login
   * succeeds (do_login -> ont_status_json), so opticald is already reading during this login->dashboard
   * hop. OMCI identity stays demand-driven through runQueued so login alone cannot trigger its cold dump.
   * No fire-and-forget prefetch here — it bypassed the render throttle and only
   * duplicated the landing card + rail reads; the per-page ~2.2s heavy-card re-poll fills them. */
}
/* ---- right-side live-status rail: a compact always-on summary shown ONLY when the viewport is
 * wide enough (CSS hides #statusrail below 1400px). Persists across page navigation and polls the
 * cheap status groups every 8 s; it skips the fetch entirely while hidden so a narrow screen adds
 * zero device load. ---- */
function buildStatusRail() {
  const rail = $('statusrail'); if (!rail) return;
  const rows = {};
  const kv = h('dl', { class: 'kv' });
  const add = (k, label) => { const dd = h('dd', { class: 'mono', text: '—' }); kv.append(h('dt', { text: label }), dd); rows[k] = dd; };
  add('mode', 'Mode'); add('state', 'PON state'); add('rx', 'RX'); add('tx', 'TX');
  add('temp', 'Temp'); add('up', 'Uptime'); add('cpu', 'CPU'); add('ram', 'Free RAM');
  const dot = h('span', { class: 'rail-dot' });
  rail.textContent = '';
  rail.append(h('section', { class: 'card' }, h('h2', {}, dot, ' Live status'), kv));
  const set = (k, v) => { if (rows[k]) rows[k].textContent = (v == null || v === '') ? '—' : v; };
  async function refresh() {
    if (rail.offsetParent === null) return;            /* hidden (narrow screen) -> no polling */
    try { const s = await api('/api/status/system');
      set('mode', s.mode); set('up', FMT.uptime(s.uptime_s));
      set('cpu', s.cpu_pct == null ? '—' : s.cpu_pct + '%');
      set('ram', s.mem_free_kb == null ? '—' : Number(s.mem_free_kb).toLocaleString() + ' KB'); } catch (e) {}
    try { const o = await api('/api/status/omci');
      set('state', o.state); dot.className = 'rail-dot' + (o.los ? ' bad' : (o.state === 'O5' ? ' ok' : '')); } catch (e) {}
    try { const p = await api('/api/status/optical');
      set('rx', p.rx_dbm == null ? '—' : Number(p.rx_dbm).toFixed(1) + ' dBm');
      set('tx', p.tx_dbm == null ? '—' : Number(p.tx_dbm).toFixed(1) + ' dBm');
      set('temp', p.temp_c == null ? '—' : p.temp_c + ' °C'); } catch (e) {}
  }
  state.railFn = refresh;
  if (state.railTimer) clearInterval(state.railTimer);
  state.railTimer = null; state.railNextAt = 0;
  syncStatusRail(state.page);
}

$('login-form').addEventListener('submit', async (ev) => {
  ev.preventDefault(); const err = $('login-err'); err.hidden = true;
  try {
    const d = await api('/api/login', 'POST', { user: $('u').value, pass: $('p').value });
    state.csrf = d.csrf; state.role = d.role || 'user'; $('p').value = ''; showPostLogin(d);
  } catch (e) { err.textContent = fmt(e.message || 'Invalid credentials'); err.hidden = false; }
});
$('los-login').addEventListener('click', () => { losLoginOverride = true; showLogin(); });
$('los-refresh').addEventListener('click', async () => {
  const button = $('los-refresh'); button.disabled = true; button.textContent = fmt('Checking...');
  try {
    const d = await fetchLosStatus();
    if (d.los_known === true && d.los === false) { showLogin(); return; }
    renderLosStatus(d);
  } catch (e) {
    $('los-status').className = 'los-status err';
    $('los-status').textContent = fmt('Could not refresh diagnostics. Retrying automatically...');
  } finally { button.disabled = false; button.textContent = fmt('Check signal'); }
});
$('logout').addEventListener('click', async () => {
  try { await api('/api/logout', 'POST', {}); } catch (e) { /* ignore */ }
  losLoginOverride = false; showEntryScreen();
});
$('reboot-pending').addEventListener('click', openRebootPendingDialog);
$('refresh-status').addEventListener('click', () => setRefreshPaused(!state.pollPaused));
state.refreshClock = setInterval(updateRefreshStatus, 500);
updateRefreshStatus();

/* ---- theme ---- */
const THEME_BUTTON_IDS = ['theme-toggle', 'login-theme-toggle', 'los-theme-toggle', 'setup-theme-toggle'];
function applyTheme(t) {
  const dark = t === 'dark';
  if (dark) document.documentElement.setAttribute('data-theme', 'dark');
  else document.documentElement.removeAttribute('data-theme');
  for (const id of THEME_BUTTON_IDS) {
    const button = $(id);
    if (!button) continue;
    button.setAttribute('aria-pressed', dark ? 'true' : 'false');
    button.title = fmt(dark ? 'Use light theme' : 'Use dark theme');
    button.setAttribute('aria-label', button.title);
  }
}
function toggleTheme() {
  const dark = document.documentElement.getAttribute('data-theme') === 'dark';
  const next = dark ? 'light' : 'dark'; applyTheme(next);
  try { localStorage.setItem('ont-theme', next); } catch (e) { /* private mode */ }
}
for (const id of THEME_BUTTON_IDS) {
  const button = $(id);
  if (button) button.addEventListener('click', toggleTheme);
}
(function initTheme() { let t = null; try { t = localStorage.getItem('ont-theme'); } catch (e) {} applyTheme(t || 'light'); })();

/* ---- branding (applies window.ONT_BRAND from branding.js) ---- */
function applyBranding() {
  const b = window.ONT_BRAND || {};
  if (b.name) document.title = b.name;
  document.querySelectorAll('.brand-name').forEach((el) => {
    if (b.logoImg) {
      const img = document.createElement('img');
      img.src = b.logoImg; img.alt = b.name || 'logo'; img.className = 'brand-img';
      const dot = el.parentNode && el.parentNode.querySelector('.dot'); if (dot) dot.remove();
      el.replaceWith(img);
    } else if (b.name) {
      el.textContent = b.name;
    }
  });
  if (b.loginNote) {
    const brand = document.querySelector('.login-card .brand');
    if (brand) { const n = document.createElement('div'); n.className = 'note'; n.style.marginTop = '6px'; n.textContent = b.loginNote; brand.after(n); }
  }
  if (b.accent || b.accentDark) {
    let css = '';
    if (b.accent) css += ':root{--accent:' + b.accent + ';--accent-weak:' + b.accent + '22;}';
    if (b.accentDark) css += '[data-theme="dark"]{--accent:' + b.accentDark + ';--accent-weak:' + b.accentDark + '22;}';
    const st = document.createElement('style'); st.textContent = css; document.head.appendChild(st);
  }
  if (b.bgImg) {
    /* full-page background image with a theme-aware scrim for legibility; cards stay opaque */
    const f = (b.bgFade == null ? 0.86 : b.bgFade);
    const url = 'url("' + b.bgImg + '")';
    let css = 'body{background-image:linear-gradient(rgba(244,246,251,' + f + '),rgba(244,246,251,' + f + ')),' + url +
              ';background-size:cover;background-position:center;background-attachment:fixed;}';
    css += '[data-theme="dark"] body{background-image:linear-gradient(rgba(16,20,20,' + f + '),rgba(16,20,20,' + f + ')),' + url + ';}';
    const st = document.createElement('style'); st.textContent = css; document.head.appendChild(st);
  }
}
applyBranding();

/* Resume an existing session on load: the ONTSID cookie survives a refresh, so re-fetch
 * the csrf from it and go straight to the app instead of forcing a re-login. Falls back
 * to the login screen if the cookie is missing/expired. */
(async function boot() {
  try {
    const r = await fetch('/api/session', { credentials: 'same-origin' });
    if (r.ok) {
      const d = await r.json();
      if (d && d.ok) {
        state.csrf = d.csrf; state.role = d.role || 'user';
        setRebootPending(d.reboot_pending);
        showPostLogin(d); return;
      }
    }
  } catch (e) { /* fall through to login */ }
  showEntryScreen();
})();
