// Behavioral tests for the actual inline UI script. No board or tag is written.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const html = fs.readFileSync(path.join(__dirname, '../web/index.html'), 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const sample = () => ({ version: '1.4.0', uptime_ms: 123456, wifi_persisted: true, wifi_source: 'stored', ip: '192.0.2.1', wifi_rssi: -60, system: { temperature_c: 42, temperature_age_ms: 2000, chip: 'ESP32-C3', cpu_mhz: 160, free_heap_bytes: 120000, min_free_heap_bytes: 100000, status_requests: 1 }, pn532: { ready: true, firmware: '1.6', sda_pin: 4, scl_pin: 5, retry_interval_ms: 30000, init_attempts: 1, scan: {} }, tag: { present: true, writable: true, uid: 'AA:BB', family: 'MIFARE', data_kind: 'text', data: 'sample' }, operation: { message: 'Ready' } });
const flush = () => new Promise(resolve => setImmediate(resolve));
function harness(fetcher = async () => ({ ok: true, json: async () => sample() })) {
  const nodes = {};
  for (const [, id] of html.matchAll(/\bid="([^"]+)"/g)) nodes[id] = { id, textContent: '', value: '', disabled: false, className: '', handlers: {}, addEventListener(type, fn) { this.handlers[type] = fn; }, showModal() { this.open = true; }, close() { this.open = false; } };
  nodes.interval.value = '10000'; nodes.kind.value = 'text';
  let serial = 0;
  const timers = new Map(), events = {}, requests = [];
  const document = { hidden: false, querySelectorAll: () => Object.values(nodes), addEventListener: (type, fn) => { events[type] = fn; } };
  const context = vm.createContext({ document, TextEncoder, AbortController, console, setTimeout: (fn, ms) => { timers.set(++serial, { fn, ms }); return serial; }, clearTimeout: id => timers.delete(id), fetch: async (...args) => { requests.push(args); return fetcher(...args); } });
  vm.runInContext(script, context);
  return { nodes, context, document, events, timers, requests, run: code => vm.runInContext(code, context), delays: () => Array.from(timers.values(), x => x.ms) };
}
(async () => {
  const h = harness(); await flush();
  assert.equal(h.nodes.temperature.textContent, '42.0 °C / 107.6 °F');
  assert.deepEqual(h.delays(), [10000]);
  assert.equal(h.requests.length, 1);
  h.document.hidden = true; h.events.visibilitychange(); await flush();
  assert.equal(h.timers.size, 0); await h.run('poll()'); assert.equal(h.requests.length, 1);
  h.document.hidden = false; h.events.visibilitychange(); await flush();
  assert.equal(h.requests.length, 2);
  h.nodes.interval.value = '0'; h.nodes.interval.handlers.change(); assert.equal(h.timers.size, 0);
  await h.nodes.refresh.handlers.click(); assert.equal(h.timers.size, 0);
  const bad = sample(); bad.system.temperature_c = null; h.context.fixture = bad; h.run('render(fixture)');
  assert.equal(h.nodes.temperature.textContent, 'Unavailable');
  console.log('PASS temperature/null handling, 10s default, manual refresh and hidden-tab pause');

  let failing = true;
  const f = harness(async () => { if (failing) throw Error('offline'); return { ok: true, json: async () => sample() }; });
  await flush(); assert.deepEqual(f.delays(), [20000]);
  await f.run('poll()'); assert.deepEqual(f.delays(), [40000]);
  await f.run('poll()'); assert.deepEqual(f.delays(), [60000]);
  assert.equal(f.nodes.updated.textContent, 'Values are stale'); assert.equal(f.nodes.write.disabled, true);
  failing = false; await f.run('poll()'); assert.deepEqual(f.delays(), [10000]);
  console.log('PASS failure backoff, stale state and recovery');

  const pending = harness((_url, options) => new Promise((_resolve, reject) => options.signal.addEventListener('abort', () => reject(Object.assign(Error('aborted'), { name: 'AbortError' })))));
  await pending.run('poll()'); assert.equal(pending.requests.length, 1);
  pending.document.hidden = true; pending.events.visibilitychange(); await flush();
  assert.equal(pending.timers.size, 0); assert.equal(pending.run('state.failures'), 0);
  console.log('PASS no overlapping requests and abort when hidden');

  // The device queues writes; the page follows /api/status until the job ends.
  const fire = async (h, ms) => {
    for (const [id, timer] of Array.from(h.timers)) if (timer.ms === ms) { h.timers.delete(id); timer.fn(); }
    for (let i = 0; i < 6; ++i) await flush();
  };
  let post, job = { write_id: 0, write_state: 'idle', message: 'Ready' };
  const w = harness(async (url, options) => {
    if (url === '/api/write') {
      post = JSON.parse(options.body); job = { write_id: 7, write_state: 'queued', message: 'Write queued' };
      return { ok: true, status: 202, json: async () => ({ ok: true, write_id: 7, message: 'Write queued' }) };
    }
    const s = sample(); s.operation = { ...job }; return { ok: true, json: async () => s };
  });
  await flush();
  w.nodes.value.value = '🙂'.repeat(10); w.nodes.value.handlers.input();
  assert.equal(w.nodes.bytes.textContent, '40 / 36 bytes'); assert.equal(w.nodes.write.disabled, true);
  w.nodes.value.value = 'original'; w.nodes.value.handlers.input(); w.nodes.write.handlers.click();
  assert.equal(w.nodes['confirm-uid'].textContent, 'AA:BB');
  w.nodes.value.value = 'changed after review';
  const changed = sample(); changed.tag.uid = 'CC:DD'; w.context.fixture = changed; w.run('render(fixture)');
  assert.equal(w.nodes.commit.disabled, true); await w.nodes.commit.handlers.click(); assert.equal(post, undefined);
  w.context.fixture = sample(); w.run('render(fixture)');
  const writing = w.nodes.commit.handlers.click(); await flush(); await flush();
  assert.deepEqual(post, { uid: 'AA:BB', kind: 'text', value: 'original', confirm: true });
  assert.equal(w.run('state.busy'), true);
  await fire(w, 400);  // Still queued: keep following.
  assert.equal(w.nodes.confirm.open, true); assert.equal(w.run('state.busy'), true);
  job = { write_id: 7, write_state: 'done', ok: true, message: 'Verified test fixture' };
  await fire(w, 400); await writing;
  assert.equal(w.nodes.confirm.open, false); assert.equal(w.run('state.busy'), false);
  assert.equal(w.nodes.message.textContent, 'Verified test fixture'); assert.notEqual(w.nodes.message.className, 'error');
  console.log('PASS UTF-8 limit, changed-tag lockout, immutable confirmed UID/content, and background write follow-up');

  job = { write_id: 0, write_state: 'idle', message: 'Ready' };
  const x = harness(async (url, options) => {
    if (url === '/api/write') { job = { write_id: 8, write_state: 'running', message: 'Writing' }; return { ok: true, status: 202, json: async () => ({ ok: true, write_id: 8 }) }; }
    const s = sample(); s.operation = { ...job }; return { ok: true, json: async () => s };
  });
  await flush();
  x.nodes.value.value = 'keep'; x.nodes.value.handlers.input(); x.nodes.write.handlers.click();
  const rejected = x.nodes.commit.handlers.click(); await flush(); await flush();
  job = { write_id: 8, write_state: 'failed', ok: false, message: 'Write verification failed; the original user blocks were restored.' };
  await fire(x, 400); await rejected;
  assert.equal(x.nodes.confirm.open, true); assert.equal(x.nodes.message.className, 'error');
  assert.equal(x.nodes.message.textContent, 'Write verification failed; the original user blocks were restored.');
  assert.equal(x.run('state.busy'), false);
  console.log('PASS failed background write keeps the confirmation open and shows the device reason');

  // A deployed reader (link key set) hides tag details and cannot write
  // until the gateway opens a maintenance window.
  const lockedStatus = () => { const s = sample(); s.admin = { locked: true, controller_mode: true, maintenance_ms: 0 }; s.tag.uid = ''; s.tag.writable = false; return s; };
  const l = harness(async () => ({ ok: true, json: async () => lockedStatus() }));
  await flush();
  assert.equal(l.nodes.access.textContent, 'Locked');
  assert.equal(l.nodes.tag.textContent, 'Present / hidden');
  l.nodes.value.value = 'anything'; l.nodes.value.handlers.input();
  assert.equal(l.nodes.write.disabled, true); assert.equal(l.nodes['write-hint'].textContent, 'Locked');
  const open = sample(); open.admin = { locked: false, controller_mode: true, maintenance_ms: 9.5 * 60000 };
  l.context.fixture = open; l.run('render(fixture)');
  assert.equal(l.nodes.access.textContent, 'Maintenance / 10 min');
  assert.equal(l.nodes.tag.textContent, 'Present / AA:BB'); assert.equal(l.nodes.write.disabled, false);
  const bench = sample(); bench.admin = { locked: false, controller_mode: false };
  l.context.fixture = bench; l.run('render(fixture)');
  assert.equal(l.nodes.access.textContent, 'Workbench');
  console.log('PASS locked deployed reader hides the UID and disables writing; maintenance and workbench unlock');

  // Reader faults and device diagnostics.
  const d = harness(); await flush();
  const faulty = sample();
  faulty.pn532 = { ...faulty.pn532, ready: false, fault: 'scl_held_low', needs_power_cycle: true };
  faulty.device = { board: 'big', hostname: 'nfc-reader', reset_reason: 'task_watchdog', boot_count: 12, ota: { slot: 'app1', pending_verify: true }, last_crash: { task: 'nfc-poll', pc: 0x400d1234, boot: 9 } };
  d.context.fixture = faulty; d.run('render(fixture)');
  assert.equal(d.nodes.reader.textContent, 'Power-cycle needed'); assert.equal(d.nodes.reader.className, 'error');
  assert.equal(d.nodes.board.textContent, 'big / nfc-reader');
  assert.equal(d.nodes.reset.textContent, 'task watchdog / boot 12');
  assert.equal(d.nodes.slot.textContent, 'app1 / pending check');
  assert.equal(d.nodes.crash.textContent, 'nfc-poll / 0x400d1234 / boot 9');
  faulty.pn532.fault = 'no_response'; faulty.pn532.needs_power_cycle = false; d.run('render(fixture)');
  assert.equal(d.nodes.reader.textContent, 'No response'); assert.equal(d.nodes.reader.className, 'warn');
  assert.equal(d.nodes['reset-pin'].textContent, 'Not wired');
  faulty.pn532 = { ...faulty.pn532, reset_pin: true, reset_gpio: 4, hard_resets: 2, reset_test: { passed: true } }; d.run('render(fixture)');
  assert.equal(d.nodes['reset-pin'].textContent, 'GPIO 4 / 2 resets / test passed');
  assert.equal(d.nodes['wire-check'].textContent, '—');
  faulty.pn532 = { ...faulty.pn532, fault: 'scl_open', recoveries: 5, disconnects: 3, wiring: { sda_pullup: true, scl_pullup: false, rst_pullup: true, trusted: true } }; d.run('render(fixture)');
  assert.equal(d.nodes.reader.textContent, 'SCL wire open');
  assert.equal(d.nodes['wire-check'].textContent, 'SDA ok / SCL open / RST ok');
  assert.equal(d.nodes.disconnects.textContent, '5 recovered / 3 lost');
  faulty.pn532 = { ...faulty.pn532, ready: true, recovering: true, fault: 'recovering' }; d.run('render(fixture)');
  assert.equal(d.nodes.reader.textContent, 'Recovering'); assert.equal(d.nodes.reader.className, 'warn');
  faulty.pn532 = { ...faulty.pn532, ready: false, recovering: false, fault: 'scl_open' };
  faulty.pn532.wiring = { sda_pullup: false, scl_pullup: false, trusted: false }; d.run('render(fixture)');
  assert.equal(d.nodes['wire-check'].textContent, 'Unavailable');
  console.log('PASS reader fault labels and reset/crash/slot diagnostics');
})().catch(error => { console.error(error); process.exitCode = 1; });
