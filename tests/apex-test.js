#!/usr/bin/env node
// End-to-end test of MyFFB's Apex mode (docs/wheel-contract.md), no dependencies.
//
//   node tests/apex-test.js [path\to\MyFFB.exe]
//
// Env: MYFFB_EXE (exe path), IRTEST_EXE (fake iRacing: "irtest.exe serve <s>"; that part is skipped
// without it).
//
// Safety: every run uses a fresh folder under %TEMP% as --settings-dir (never build\ and never
// %APPDATA%\MyFFB). The test refuses to run if a wheel is plugged in (by name or wheel-maker USB
// vendor ID) or another MyFFB is running, unless APEXTEST_ALLOW_WHEEL=1. Forces can't become active anyway: a fresh settings dir is uncalibrated (dirSign 0) and
// `calibrate` is only sent when no force-feedback wheel is listed.
'use strict';
const { spawn, execFileSync } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const repo = path.resolve(__dirname, '..');
const exe = path.resolve(process.argv[2] || process.env.MYFFB_EXE || path.join(repo, 'build', 'MyFFB.exe'));
const irtest = process.env.IRTEST_EXE || '';

let passed = 0, failed = 0;
function check(ok, what, extra) {
  if (ok) passed++; else failed++;
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${extra !== undefined ? '  ' + extra : ''}`);
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// ---------------------------------------------------------------------------
// guards
// ---------------------------------------------------------------------------
function guards() {
  if (!fs.existsSync(exe)) { console.error(`no exe at ${exe}`); process.exit(2); }
  // A wheel doesn't always carry its brand in the device name (a MOZA R12 shows up only as
  // "HID-compliant game controller"), so also match the USB vendor IDs of wheel makers:
  // 346E MOZA, 0EB7 Fanatec, 046D Logitech, 044F Thrustmaster, 16D0 Simucube/Simagic,
  // 2433 Asetek, 3416 Cammus, 0483 Simagic (STM).
  const allow = process.env.APEXTEST_ALLOW_WHEEL === '1';
  const ps = execFileSync('powershell', ['-NoProfile', '-Command',
    "Get-PnpDevice -PresentOnly | Where-Object { $_.FriendlyName -match 'MOZA' -or " +
    "$_.InstanceId -match 'VID_(346E|0EB7|046D|044F|16D0|2433|3416|0483)&' } | " +
    "ForEach-Object { $_.FriendlyName + ' [' + $_.InstanceId + ']' }"], { encoding: 'utf8' }).trim();
  if (ps && !allow) {
    console.error('A wheel or other force-feedback-capable device looks plugged in:\n  ' + ps.split(/\r?\n/).join('\n  ') +
      '\nRefusing to run: a test instance could take the wheel from a running sim. Unplug it, or set' +
      ' APEXTEST_ALLOW_WHEEL=1 when nobody is driving.');
    process.exit(2);
  }
  console.log(ps ? 'guard: wheel present, allowed by APEXTEST_ALLOW_WHEEL=1' : 'guard: no wheel present');
  const tl = execFileSync('tasklist', ['/FI', 'IMAGENAME eq MyFFB.exe', '/NH'], { encoding: 'utf8' });
  if (/MyFFB\.exe/i.test(tl) && !allow) {
    console.error('Another MyFFB.exe is running (someone may be driving): refusing to run. Set APEXTEST_ALLOW_WHEEL=1 to override.');
    process.exit(2);
  }
  if (/MyFFB\.exe/i.test(tl)) {
    // Someone's MyFFB is open (it holds the single-instance mutex). Leave it alone: run these
    // instances under a test-only mutex name, and check the real clash against that one.
    otherRunning = true;
    instanceArgs = ['--instance-tag', 'apextest' + process.pid];
    console.log('note: another MyFFB.exe is running; tests use --instance-tag and check the real mutex clash against it');
  }
}
let otherRunning = false;
let instanceArgs = [];

const forbidden = [path.join(repo, 'build'), path.join(process.env.APPDATA || 'C:\\nonexistent', 'MyFFB')].map((p) => p.toLowerCase());
const tempDirs = [];
function tempDir() {
  const d = fs.mkdtempSync(path.join(os.tmpdir(), 'myffb-apex-test-'));
  if (forbidden.some((f) => path.resolve(d).toLowerCase().startsWith(f))) throw new Error('refusing settings dir ' + d);
  tempDirs.push(d);
  return d;
}

function readIni(file) {
  const b = fs.readFileSync(file);
  const text = b[0] === 0xff && b[1] === 0xfe ? b.slice(2).toString('utf16le') : b.toString('latin1');
  const o = {};
  for (const line of text.split(/\r?\n/)) { const m = /^([^=\[]+)=(.*)$/.exec(line); if (m) o[m[1].trim()] = m[2]; }
  return o;
}

// ---------------------------------------------------------------------------
// child process wrapper
// ---------------------------------------------------------------------------
class MyFFB {
  constructor(dir, extraArgs = instanceArgs) {
    this.events = [];
    this.badLines = [];
    this.stderr = '';
    this.exitCode = undefined;
    this.exitAt = 0;
    this.waiters = [];
    this.p = spawn(exe, ['--apex', '--settings-dir', dir, ...extraArgs], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
    let buf = '';
    this.p.stdout.on('data', (d) => {
      buf += d.toString('utf8');
      let i;
      while ((i = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, i); buf = buf.slice(i + 1);
        try { const ev = JSON.parse(line); ev._t = Date.now(); this.events.push(ev); } catch { this.badLines.push(line); }
      }
      this.poke();
    });
    this.p.stdout.on('error', () => {});
    this.p.stderr.on('data', (d) => { this.stderr += d.toString('utf8'); });
    this.p.stdin.on('error', () => {});
    this.p.on('exit', (code) => { this.exitCode = code; this.exitAt = Date.now(); this.poke(); });
  }
  poke() { for (const w of this.waiters.slice()) w(); }
  send(obj) { this.p.stdin.write((typeof obj === 'string' ? obj : JSON.stringify(obj)) + '\n'); }
  // first event after index `from` matching pred
  waitFor(pred, ms = 3000, from = 0) {
    return new Promise((resolve) => {
      const find = () => this.events.slice(from).find(pred);
      const hit = find();
      if (hit) return resolve(hit);
      const t = setTimeout(() => { this.waiters = this.waiters.filter((w) => w !== f); resolve(null); }, ms);
      const f = () => { const h = find(); if (h) { clearTimeout(t); this.waiters = this.waiters.filter((w) => w !== f); resolve(h); } };
      this.waiters.push(f);
    });
  }
  waitExit(ms = 3000) {
    return new Promise((resolve) => {
      if (this.exitCode !== undefined) return resolve(this.exitCode);
      const t = setTimeout(() => { this.waiters = this.waiters.filter((w) => w !== f); resolve(undefined); }, ms);
      const f = () => { if (this.exitCode !== undefined) { clearTimeout(t); resolve(this.exitCode); } };
      this.waiters.push(f);
    });
  }
  kill() { try { this.p.kill(); } catch {} }
}

// ---------------------------------------------------------------------------
// contract shapes
// ---------------------------------------------------------------------------
const SETTINGS_KEYS = {
  ffbGain: 'number', dynamicDamping: 'number', minimumDamper: 'number', damperGain: 'number', curbs: 'number', road: 'number',
  slips: 'number', abs: 'number', audio: 'number', refTorqueNm: 'number', refTorqueIrNm: 'number', smoothingMs: 'number',
  centerBoost: 'number', prediction: 'number', hsDamping: 'number', lowSpeedDamping: 'number', parkingForce: 'number',
  masterLimit: 'number', useGameFfb: 'boolean', invert: 'boolean', vjoyPassthrough: 'boolean', vjoyId: 'number',
  oversteerCue: 'number', understeer: 'number', lockups: 'number', wheelspin: 'number', surfaceFx: 'number', impacts: 'number',
  autoStrength: 'boolean', wobbleGuard: 'boolean', autoUndersteer: 'boolean', autoOversteer: 'boolean', autoRotation: 'boolean',
  baseRotation: 'number', rotGT: 'number', rotProto: 'number', softLock: 'number', dirSign: 'number', irTorqueSign: 'number',
  deviceGuid: 'string', deviceMatch: 'string',
};
const N = 'number', B = 'boolean', S = 'string';
const STATUS_SHAPE = {
  type: S, game: S, connected: B, onTrack: B, active: B, enabled: B, reason: S, calibrated: B,
  wheel: { open: B, name: S }, vjoy: { installed: B, open: B, text: S },
  car: S, carClass: S, rotationDeg: N, carLockDeg: N, steerDeg: N, gameSteerDeg: N, speedKmh: N, gear: N, rpm: N,
  output: N, baseNorm: N, clipPct: N, damper: N,
  effects: { road: N, curb: N, slip: N, abs: N, audio: N },
  feel: { surface: S, oversteer: N, understeer: N, lock: N, spin: N, impact: N, slideDirLearned: B, slideLearnPct: N },
  iracing: { torqueSignKnown: B, signLearnPct: N, torque360: B, shocks: B, surface: B },
  autotune: { refLearned: B, refNm: N, p98Nm: N, refLearnPct: N, usLearned: B, usOnsetDeg: N, osLearned: B, osDeadbandDeg: N, wobbleBoost: N, wobbleEvents: N },
  rates: { telemHz: N, torqueHz: N, loopHz: N },
  recordingLeft: N,
};
function shapeErrors(obj, shape, pre = '') {
  const errs = [];
  for (const [k, t] of Object.entries(shape)) {
    const v = obj ? obj[k] : undefined;
    if (typeof t === 'object') { if (!v || typeof v !== 'object') errs.push(pre + k); else errs.push(...shapeErrors(v, t, pre + k + '.')); }
    else if (typeof v !== t) errs.push(`${pre}${k}:${typeof v}`);
  }
  return errs;
}
const near = (a, b, eps = 1e-4) => typeof a === 'number' && Math.abs(a - b) < eps;

// ---------------------------------------------------------------------------
// tests
// ---------------------------------------------------------------------------
async function testMain() {
  console.log('\n--- fresh settings dir: hello, settings, status, set, malformed input, commands ---');
  const dir = tempDir();
  const m = new MyFFB(dir);
  const hello = await m.waitFor((e) => e.type === 'hello');
  check(hello && hello.ok === true && hello.protocol === 1 && typeof hello.version === 'string', 'hello ok, protocol 1', hello && JSON.stringify(hello));
  check(hello && hello.newUser === true, 'hello.newUser is true on an empty settings dir');
  const st = await m.waitFor((e) => e.type === 'settings');
  const s = st && st.settings;
  const missing = Object.keys(SETTINGS_KEYS).filter((k) => !s || typeof s[k] !== SETTINGS_KEYS[k]);
  check(s && missing.length === 0, `settings has all ${Object.keys(SETTINGS_KEYS).length} section-4 keys with the right types`, missing.length ? 'missing/wrong: ' + missing.join(',') : '');
  check(s && near(s.masterLimit, 0.3) && s.dirSign === 0 && s.deviceMatch === '' && s.deviceGuid === '' && s.invert === false && s.baseRotation === 900,
    'new-user defaults: masterLimit 0.30, dirSign 0, deviceMatch "", deviceGuid "", invert false, baseRotation 900');
  check(fs.existsSync(path.join(dir, 'myffb.ini')) && readIni(path.join(dir, 'myffb.ini')).dirModel === '2.0000', 'new user: myffb.ini written to the settings dir with dirModel=2');

  // status rate and shape
  await sleep(1200);
  const t0 = Date.now(), from = m.events.length;
  await sleep(3000);
  const sts = m.events.slice(from).filter((e) => e.type === 'status');
  const rate = sts.length / ((Date.now() - t0) / 1000);
  check(rate >= 8.5 && rate <= 11.5, 'status arrives ~10 times a second', `${rate.toFixed(2)}/s (${sts.length} in 3 s)`);
  const shapeBad = sts.map((e) => shapeErrors(e, STATUS_SHAPE)).filter((x) => x.length);
  check(sts.length > 0 && shapeBad.length === 0, 'every status has every section-5 field with the right type', shapeBad.length ? shapeBad[0].join(',') : '');
  check(m.badLines.length === 0, 'every stdout line is valid JSON', m.badLines.length ? JSON.stringify(m.badLines[0]) : '');
  const last = sts[sts.length - 1];
  check(last && last.calibrated === false && last.active === false && last.output === 0,
    'uncalibrated: no forces', last && `reason="${last.reason}" wheel.open=${last.wheel.open}`);
  check(last && last.vjoy.installed === false, 'vJoy reported not installed (expected on this PC)', last && `text="${last.vjoy.text}"`);
  // The loop aims at 1 kHz; under load this PC gives 600-1000 Hz (the old build shows the same), so only a sanity bound.
  check(last && last.rates.loopHz > 300 && last.rates.loopHz < 1100, 'FFB loop running (target 1 kHz)', last && `${last.rates.loopHz} Hz`);
  console.log(`      status sample: game=${last.game} wheel=${JSON.stringify(last.wheel)} reason="${last.reason}"`);

  // set round trip + debounced save
  let n = m.events.length;
  m.send({ type: 'set', key: 'ffbGain', value: 0.55 });
  let ev = await m.waitFor((e) => e.type === 'settings', 1000, n);
  check(ev && near(ev.settings.ffbGain, 0.55), 'set ffbGain 0.55 -> settings event with 0.55');
  n = m.events.length;
  m.send({ type: 'set', key: 'masterLimit', value: 5 });
  ev = await m.waitFor((e) => e.type === 'settings', 1000, n);
  check(ev && near(ev.settings.masterLimit, 1), 'set masterLimit 5 -> clamped to the slider range (1.0)');
  n = m.events.length;
  const tricky = 'Fanatec "CSL" \\ DD é ™ \u{1F3CE}';
  m.send({ type: 'set', key: 'deviceMatch', value: tricky });
  ev = await m.waitFor((e) => e.type === 'settings', 1000, n);
  check(ev && ev.settings.deviceMatch === tricky, 'string setting with quotes, backslash and UTF-8 round-trips', ev && JSON.stringify(ev.settings.deviceMatch));
  n = m.events.length;
  m.send({ type: 'set', key: 'invert', value: true });
  ev = await m.waitFor((e) => e.type === 'settings', 1000, n);
  check(ev && ev.settings.invert === true, 'set invert true');
  await sleep(1600);
  let ini = readIni(path.join(dir, 'myffb.ini'));
  check(ini.ffbGain === '0.5500' && ini.invert === '1.0000' && ini.masterLimit === '1.0000' && ini.deviceMatch === tricky,
    'saved to <settings-dir>\\myffb.ini ~1 s after the last set', `ffbGain=${ini.ffbGain} invert=${ini.invert} deviceMatch=${ini.deviceMatch}`);
  m.send({ type: 'set', key: 'ffbGain', value: 0.7 });
  await sleep(300);
  check(readIni(path.join(dir, 'myffb.ini')).ffbGain === '0.5500', 'not saved yet 0.3 s after a set (debounced)');
  await sleep(1300);
  check(readIni(path.join(dir, 'myffb.ini')).ffbGain === '0.7000', 'saved 1.6 s after the set');

  // bad sets
  n = m.events.length;
  m.send({ type: 'set', key: 'noSuchKey', value: 1 });
  m.send({ type: 'set', key: 'ffbGain', value: 'abc' });
  m.send({ type: 'set', key: 'dirSign', value: 5 });
  const warn = await m.waitFor((e) => e.type === 'log' && e.level === 'warn', 1000, n);
  check(!!warn, 'bad set -> log warn', warn && warn.msg);
  await sleep(300);
  const lastSettings = m.events.filter((e) => e.type === 'settings').pop();
  check(lastSettings && lastSettings.settings.dirSign === 0 && near(lastSettings.settings.ffbGain, 0.7), 'bad values not applied (dirSign stays 0, ffbGain stays 0.7)');

  // malformed lines
  for (const l of ['garbage', '{', '{"type":', '', '   ', '[1,2]', '{"type":"set","key":"ffbGain","value":{"x":1}}', 'x'.repeat(100000), '\u0000\u0001', '{"type":"noSuchCommand"}'])
    m.send(l);
  await sleep(500);
  n = m.events.length;
  m.send('{"type":"set","key":"ffbGain","value":0.61}\r');
  ev = await m.waitFor((e) => e.type === 'settings', 1000, n);
  check(m.exitCode === undefined && ev && near(ev.settings.ffbGain, 0.61), 'malformed / unknown lines ignored; next valid line (CRLF) still works');
  const after = m.events.length;
  await sleep(500);
  check(m.events.slice(after).filter((e) => e.type === 'status').length >= 4, 'status keeps flowing after the malformed input');

  // listWheels
  n = m.events.length;
  m.send({ type: 'listWheels' });
  const wheels = await m.waitFor((e) => e.type === 'wheels', 15000, n);
  check(wheels && Array.isArray(wheels.list) && wheels.list.every((w) => typeof w.name === 'string' && /^\{[0-9A-F-]{36}\}$/i.test(w.guid) &&
    /^\{[0-9A-F-]{36}\}$/i.test(w.product) && typeof w.selected === 'boolean'),
    'listWheels -> wheels {list:[{name,guid,product,selected}]}', wheels && JSON.stringify(wheels.list));

  // calibrate / test pulse with no wheel (only when nothing force-feedback is attached)
  if (wheels && wheels.list.length === 0) {
    n = m.events.length;
    m.send({ type: 'calibrate' });
    ev = await m.waitFor((e) => e.type === 'calibration', 2000, n);
    check(ev && ev.ok === false && ev.error === 'no-wheel', 'calibrate with no wheel -> calibration {ok:false, error:"no-wheel"}');
    n = m.events.length;
    m.send({ type: 'testPulse' });
    ev = await m.waitFor((e) => e.type === 'log', 1000, n);
    check(ev && /not calibrated/.test(ev.msg), 'testPulse while uncalibrated -> refused', ev && ev.msg);
  } else console.log('SKIP  calibrate/testPulse: a force-feedback device is attached');

  // enable / record / forgetCar / reconnect
  n = m.events.length;
  m.send({ type: 'enable', on: false });
  ev = await m.waitFor((e) => e.type === 'status' && e.enabled === false, 1000, n);
  check(ev && /unticked|enabled/i.test(ev.reason), 'enable false -> status.enabled false', ev && ev.reason);
  m.send({ type: 'enable', on: true });
  ev = await m.waitFor((e) => e.type === 'status' && e.enabled === true, 1000, m.events.length);
  check(!!ev, 'enable true -> status.enabled true');
  n = m.events.length;
  m.send({ type: 'record', seconds: 1 });
  const rec = await m.waitFor((e) => e.type === 'recorded', 4000, n);
  check(rec && rec.path.toLowerCase().startsWith(path.join(dir, 'logs').toLowerCase()) && fs.existsSync(rec.path),
    'record 1 s -> recorded {path} inside <settings-dir>\\logs', rec && rec.path);
  m.send({ type: 'forgetCar' });
  m.send({ type: 'reconnect' });
  await sleep(500);
  check(m.exitCode === undefined, 'forgetCar / reconnect accepted');

  // second instance
  console.log('\n--- single instance ---');
  const m2 = new MyFFB(tempDir());
  const h2 = await m2.waitFor((e) => e.type === 'hello', 3000);
  const code2 = await m2.waitExit(3000);
  check(h2 && h2.ok === false && h2.error === 'already-running', 'second instance: hello {ok:false, error:"already-running"}', h2 && JSON.stringify(h2));
  check(code2 === 3, 'second instance exits with code 3', `exit ${code2}`);
  if (otherRunning) {
    const m3 = new MyFFB(tempDir(), []);   // the real mutex name, held by the MyFFB that was already open
    const h3 = await m3.waitFor((e) => e.type === 'hello', 3000);
    const code3 = await m3.waitExit(3000);
    check(h3 && h3.error === 'already-running' && code3 === 3, 'real mutex: clashes with the MyFFB already open -> already-running, exit 3', `exit ${code3}`);
  }

  // stdin EOF
  console.log('\n--- stdin EOF ---');
  const tClose = Date.now();
  m.p.stdin.end();
  const code = await m.waitExit(3000);
  const ms = (m.exitAt || Date.now()) - tClose;
  check(code === 0 && ms <= 1000, 'closing stdin -> exit 0 within 1 s', `exit ${code} after ${ms} ms`);
  if (code === undefined) m.kill();
  return dir;
}

async function testRestart(dir) {
  console.log('\n--- restart on the same dir, then quit ---');
  const m = new MyFFB(dir);
  const hello = await m.waitFor((e) => e.type === 'hello');
  check(hello && hello.ok && hello.newUser === false, 'second run: newUser false');
  const st = await m.waitFor((e) => e.type === 'settings');
  check(st && near(st.settings.ffbGain, 0.61) && st.settings.invert === true && near(st.settings.masterLimit, 1), 'settings persisted across runs');
  const t = Date.now();
  m.send({ type: 'quit' });
  const code = await m.waitExit(3000);
  check(code === 0, 'quit -> exit 0', `exit ${code} after ${Date.now() - t} ms`);
  if (code === undefined) m.kill();
}

async function testLegacy() {
  console.log('\n--- legacy myffb.ini (Carl\'s direction values) is migrated ---');
  const dir = tempDir();
  fs.writeFileSync(path.join(dir, 'myffb.ini'), '[MyFFB]\r\nffbGain=0.6000\r\ninvert=1.0000\r\ndirSign=-1.0000\r\nmasterLimit=1.0000\r\nbaseRotation=720.0000\r\ndeviceMatch=MOZA\r\n', 'latin1');
  const m = new MyFFB(dir);
  const hello = await m.waitFor((e) => e.type === 'hello');
  const st = await m.waitFor((e) => e.type === 'settings');
  check(hello && hello.newUser === false, 'legacy ini: newUser false');
  check(st && st.settings.invert === false && st.settings.dirSign === -1 && near(st.settings.masterLimit, 1) && st.settings.baseRotation === 720 && st.settings.deviceMatch === 'MOZA',
    'invert=1 dirSign=-1 -> invert false, dirSign -1; other values kept', st && `invert=${st.settings.invert} dirSign=${st.settings.dirSign}`);
  const log = await m.waitFor((e) => e.type === 'log' && /migrated/.test(e.msg), 1000);
  check(!!log, 'log event tells Apex about the migration');
  const ini = readIni(path.join(dir, 'myffb.ini'));
  check(ini.dirModel === '2.0000' && ini.invert === '0.0000', 'ini now has dirModel=2 and invert=0');
  m.p.stdin.end();
  check((await m.waitExit(3000)) === 0, 'exit 0 on stdin EOF');
}

async function testBrokenStdout() {
  console.log('\n--- broken stdout pipe ---');
  const m = new MyFFB(tempDir());
  await m.waitFor((e) => e.type === 'hello');
  await sleep(300);
  const t = Date.now();
  m.p.stdout.destroy();   // Apex stopped reading / went away; stdin stays open
  const code = await m.waitExit(3000);
  check(code === 0 && Date.now() - t <= 1500, 'stdout closed -> exit 0 (next status write fails)', `exit ${code} after ${(m.exitAt || Date.now()) - t} ms`);
  if (code === undefined) m.kill();
}

async function testIRacing() {
  console.log('\n--- fake iRacing ---');
  if (!irtest || !fs.existsSync(irtest)) { console.log('SKIP  set IRTEST_EXE to irtest.exe to run this part'); return; }
  const ir = spawn(irtest, ['serve', '20'], { stdio: 'ignore', windowsHide: true });
  await sleep(500);
  const m = new MyFFB(tempDir());
  const st = await m.waitFor((e) => e.type === 'status' && e.game === 'iracing' && e.onTrack && e.car, 8000);
  check(!!st, 'status shows game "iracing", onTrack', st && `game=${st.game} connected=${st.connected} onTrack=${st.onTrack}`);
  if (st) {
    check(st.car === 'iRacing BMW M4 GT3' && st.carClass === 'GT3 Class', 'car and carClass from the session info', `car="${st.car}" carClass="${st.carClass}"`);
    check(Math.abs(st.speedKmh - 144) < 2, 'speedKmh ~144', st.speedKmh);
    check(st.active === false && st.calibrated === false && st.output === 0, 'uncalibrated on track: no forces', `active=${st.active} output=${st.output} reason="${st.reason}"`);
    check(shapeErrors(st, STATUS_SHAPE).length === 0, 'iRacing status has every section-5 field');
    await sleep(1500);
    const st2 = m.events.filter((e) => e.type === 'status').pop();
    check(st2 && st2.rates.telemHz > 50 && st2.rates.torqueHz > 200, 'telemetry rates reported (60 Hz frames, 360 Hz torque)', st2 && JSON.stringify(st2.rates));
    console.log(`      sample: gear=${st.gear} rpm=${st.rpm} carLockDeg=${st.carLockDeg} gameSteerDeg=${st.gameSteerDeg} rates=${JSON.stringify(st.rates)} iracing=${JSON.stringify(st.iracing)}`);
  }
  const t = Date.now();
  m.p.stdin.end();
  const code = await m.waitExit(3000);
  check(code === 0 && (m.exitAt - t) <= 1000, 'stdin EOF while connected to a game -> exit 0 within 1 s', `exit ${code} after ${(m.exitAt || Date.now()) - t} ms`);
  if (code === undefined) m.kill();
  ir.kill();
}

(async () => {
  console.log(`exe: ${exe}`);
  guards();
  let ok = false;
  try {
    const dir = await testMain();
    await testRestart(dir);
    await testLegacy();
    await testBrokenStdout();
    await testIRacing();
    ok = true;
  } catch (e) {
    console.error(e);
    failed++;
  } finally {
    for (const d of tempDirs) { try { fs.rmSync(d, { recursive: true, force: true }); } catch {} }
  }
  console.log(`\n${passed} passed, ${failed} failed`);
  process.exit(ok && failed === 0 ? 0 : 1);
})();
