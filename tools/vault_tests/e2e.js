// End to end: the desktop app's secureChannel.js against the firmware's serial
// protocol and vault (devsim). Only the USB port is faked.
//   node e2e.js <electron-dir> [devsim]
const path = require('path'), fs = require('fs'), os = require('os');
const { spawn } = require('child_process');
const Module = require('module');
const { EventEmitter } = require('events');

const electron = path.resolve(process.argv[2]);
const devsim = path.resolve(process.argv[3] || path.join(__dirname, 'out/devsim'));
const sd = fs.mkdtempSync(path.join(os.tmpdir(), 'svsd-'));
const failFlag = path.join(sd, 'fail-writes');
let child, code = null;

function boot() {
  return new Promise((resolve) => {
    child = spawn(devsim, [sd, '2580'], { env: { ...process.env, VT_FAIL_FLAG: failFlag } });
    child.stderr.on('data', (d) => { const m = /CODE (\d+)/.exec(d); if (m) { code = m[1]; resolve(); } });
  });
}
class SerialPort extends EventEmitter {
  static async list() { return [{ path: 'SIM', vendorId: '303a' }]; }
  get isOpen() { return !!this._open; }
  open(cb) { this._open = true; child.stdout.on('data', (d) => this.emit('data', d)); cb(); }
  write(b, cb) { child.stdin.write(b); if (cb) cb(); return true; }
  drain(cb) { if (cb) cb(); }
  flush(cb) { if (cb) cb(); }
  close(cb) { this._open = false; if (cb) cb(); }
}
const load = Module._load;
Module._load = function (req, ...rest) { return req === 'serialport' ? { SerialPort } : load.call(this, req, ...rest); };
const log = console.log; console.log = console.warn = () => {};
const sc = require(path.join(electron, 'secureChannel.js'));

let passed = 0, failed = 0;
const check = (c, what) => { if (c) passed++; else { failed++; log('FAIL:', what); } };
const entry = (i, pass) => ({ site: 'site-' + String(i).padStart(2, '0'), user: 'someone.with.a.long.address' + i + '@example.com',
  pass, totp: '', type: 0, fav: 0, del: 0, notes: 'a note long enough to fill the sixty character preview of this row', url: 'https://example.com', folder: 'Work' });

async function connect() { await boot(); await sc.handshake(code, 'SIM'); }

(async () => {
  await connect();
  for (let i = 0; i < 90; i++) { const r = await sc.addEntry(entry(i, 'p' + i)); if (!r.ok) { check(false, 'add ' + i + ': ' + r.error); break; } }
  let rows = await sc.listEntries();
  check(rows.length === 90, '90-entry import is listed completely (got ' + rows.length + ')');
  check(rows.every((r, i) => r.index === i && r.site === entry(i, '').site), 'pages join in order');

  let ok = 0;
  for (let i = 0; i < 20; i++) { const r = await sc.updateEntry(40, entry(40, 'new-' + i)); if (r.ok) ok++; else log(r.error); }
  check(ok === 20, '20 password updates in a row (' + ok + ')');
  check((await sc.getEntry(40)).pass === 'new-19', 'last password is stored');

  fs.writeFileSync(failFlag, '');
  let r = await sc.updateEntry(40, entry(40, 'must-not-stick'));
  check(r.ok === false && typeof r.error === 'string' && r.error.length > 0, 'failed save reports the device error');
  r = await sc.addEntry(entry(99, 'x'));
  check(r.ok === false, 'failed add reports failure');
  r = await sc.deleteEntry(0);
  check(r.ok === false, 'failed delete reports failure');
  fs.unlinkSync(failFlag);
  check((await sc.getEntry(40)).pass === 'new-19', 'failed update is not visible');
  check((await sc.listEntries()).length === 90, 'failed add/delete changed nothing');
  r = await sc.getEntry(500);
  check(r.ok === false && /out of range/.test(r.error), 'errors are JSON with a message');

  await sc.lockSession();
  child.kill();
  await connect();                                   // "reboot"
  rows = await sc.listEntries();
  check(rows.length === 90, 'all entries survive a restart');
  check((await sc.getEntry(40)).pass === 'new-19', 'updated password survives a restart');
  await sc.lockSession();
  child.kill();
  fs.rmSync(sd, { recursive: true, force: true });
  log(`e2e: ${passed} passed, ${failed} failed`);
  process.exit(failed ? 1 : 0);
})().catch((e) => { log('FAIL:', e.message); if (child) child.kill(); process.exit(1); });
