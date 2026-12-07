// End-to-end: browsers watch the test X app through rammpui_stream.py, take control, and drive it.
// Prints one line per check, "ok"/"FAIL", and exits non-zero on any failure.
const { chromium } = require('playwright');
const fs = require('fs');
const URL = process.env.URL || 'http://127.0.0.1:8099/';
const APPLOG = process.env.APPLOG, STREAMLOG = process.env.STREAMLOG;
let failed = 0;
const check = (name, cond, extra = '') => { console.log(`${cond ? 'ok  ' : 'FAIL'} ${name}${extra ? ' -- ' + extra : ''}`); if (!cond) failed++; };
const sleep = (ms) => new Promise(r => setTimeout(r, ms));
const appLines = () => fs.readFileSync(APPLOG, 'utf8').trim().split('\n');

async function viewer(browser, w, h) {
  const page = await browser.newPage({ viewport: { width: w, height: h } });
  page.on('console', m => { if (m.type() === 'error') console.log('  [page]', m.text()); });
  await page.goto(URL);
  await page.waitForFunction(() => { const v = document.getElementById('video'); return v.readyState >= 2 && v.videoWidth > 0 && !v.paused; }, null, { timeout: 20000 });
  return page;
}
// The colour the viewer sees at x, y (0..1 of the picture).
const colourAt = (page, x, y) => page.evaluate(([x, y]) => {
  const v = document.getElementById('video'), c = document.createElement('canvas');
  c.width = v.videoWidth; c.height = v.videoHeight;
  const g = c.getContext('2d'); g.drawImage(v, 0, 0);
  return Array.from(g.getImageData(Math.round(x * (c.width - 1)), Math.round(y * (c.height - 1)), 1, 1).data.slice(0, 3));
}, [x, y]);
// Where on the page x, y (0..1 of the picture) is, inside the letterboxed video element.
const pagePoint = (page, x, y) => page.evaluate(([x, y]) => {
  const v = document.getElementById('video'), r = v.getBoundingClientRect();
  const s = Math.min(r.width / v.videoWidth, r.height / v.videoHeight), w = v.videoWidth * s, h = v.videoHeight * s;
  return { px: r.left + (r.width - w) / 2 + x * w, py: r.top + (r.height - h) / 2 + y * h };
}, [x, y]);
const near = (a, b, tol = 40) => a.every((v, i) => Math.abs(v - b[i]) <= tol);
const status = (page) => page.textContent('#status');

(async () => {
  const browser = await chromium.launch({ args: ['--autoplay-policy=no-user-gesture-required'] });

  // 1. A viewer sees the app: its size and its four quadrants.
  const a = await viewer(browser, 600, 900);
  const dims = await a.evaluate(() => [document.getElementById('video').videoWidth, document.getElementById('video').videoHeight]);
  check(`viewer A receives a ${process.env.EXPW || 1080}x${process.env.EXPH || 1920} stream`, dims[0] === +(process.env.EXPW || 1080) && dims[1] === +(process.env.EXPH || 1920), dims.join('x'));
  const t0 = await a.evaluate(() => document.getElementById('video').currentTime); await sleep(1500);
  const t1 = await a.evaluate(() => document.getElementById('video').currentTime);
  check('the video keeps playing', t1 - t0 > 1.0, `${(t1 - t0).toFixed(2)} s in 1.5 s`);
  const quads = [[0.25, 0.25, [208, 0, 0]], [0.75, 0.25, [0, 176, 0]], [0.25, 0.75, [0, 0, 208]], [0.75, 0.75, [224, 224, 0]]];
  for (const [x, y, want] of quads) { const got = await colourAt(a, x, y); check(`colour at ${x},${y}`, near(got, want), got.join(',')); }
  check('status says live', (await status(a)).startsWith('Live'), await status(a));

  // 2. Without control, a click does nothing.
  let before = appLines().length;
  let p = await pagePoint(a, 0.25, 0.25); await a.mouse.click(p.px, p.py); await sleep(800);
  check('a click without control reaches nothing', appLines().length === before);

  // 3. With control, a tap lands where it was made, and the stream shows it.
  await a.click('#control');
  await a.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'true', null, { timeout: 5000 });
  check('A takes control', (await status(a)).includes('you have control'), await status(a));
  before = appLines().length;
  p = await pagePoint(a, 0.25, 0.25); await a.mouse.click(p.px, p.py); await sleep(800);
  const tap = appLines().slice(before);
  const press = tap.find(l => l.startsWith('press'));
  const [, px, py] = press ? press.split(' ').map(Number) : [0, -1, -1];
  check('the tap reaches the app as press + release', !!press && tap.some(l => l.startsWith('release')), tap.join(' | '));
  check('at the right place', Math.abs(px - 270) <= 3 && Math.abs(py - 480) <= 3, `${px},${py} (want 270,480)`);
  await sleep(700);
  check('the stream shows the app reacting', near(await colourAt(a, 0.25, 0.25), [255, 255, 255]), (await colourAt(a, 0.25, 0.25)).join(','));

  // A drag: press, moves, release.
  before = appLines().length;
  const from = await pagePoint(a, 0.6, 0.6), to = await pagePoint(a, 0.8, 0.7);
  await a.mouse.move(from.px, from.py); await a.mouse.down();
  for (let i = 1; i <= 8; i++) { await a.mouse.move(from.px + (to.px - from.px) * i / 8, from.py + (to.py - from.py) * i / 8); await sleep(30); }
  await a.mouse.up(); await sleep(800);
  const drag = appLines().slice(before);
  const lastDrag = drag.filter(l => l.startsWith('drag')).pop();
  check('a drag arrives as press, drags, release', drag[0]?.startsWith('press') && drag.filter(l => l.startsWith('drag')).length >= 3 && drag[drag.length - 1].startsWith('release'), `${drag.length} events`);
  const [, dx, dy] = lastDrag ? lastDrag.split(' ').map(Number) : [0, -1, -1];
  check('and ends where the drag ended', Math.abs(dx - 863) <= 4 && Math.abs(dy - 1343) <= 4, `${dx},${dy} (want 863,1343)`);

  // The mouse wheel over the picture scrolls, at the pointer: 3 notches down, then 1 up.
  before = appLines().length;
  p = await pagePoint(a, 0.4, 0.4); await a.mouse.move(p.px, p.py);
  await a.mouse.wheel(0, 300); await sleep(500); await a.mouse.wheel(0, -100); await sleep(800);
  const wheel = appLines().slice(before).filter(l => l.startsWith('wheel'));
  check('the mouse wheel scrolls: 3 steps down, 1 up', wheel.filter(l => l.startsWith('wheel-down')).length === 3 &&
    wheel.filter(l => l.startsWith('wheel-up')).length === 1, wheel.join(' | ') || 'nothing');
  const [, wx, wy] = wheel.length ? wheel[0].split(' ').map(Number) : [0, -1, -1];
  check('at the pointer, without a press', Math.abs(wx - 432) <= 3 && Math.abs(wy - 768) <= 3 &&
    !appLines().slice(before).some(l => l.startsWith('press')), `${wx},${wy} (want 432,768)`);
  // A scroll bigger than the streamer takes in one message (20 steps) arrives whole, as several.
  before = appLines().length;
  await a.mouse.wheel(0, 2500); await sleep(1200);
  const big = appLines().slice(before).filter(l => l.startsWith('wheel-down')).length;
  check('a 25-step scroll arrives whole', big === 25, `${big} steps`);
  // Ctrl + wheel is a trackpad's pinch: not sent as scrolling.
  before = appLines().length;
  await a.keyboard.down('Control'); await a.mouse.wheel(0, 300); await a.keyboard.up('Control'); await sleep(800);
  check('a pinch (Ctrl + wheel) does not scroll', !appLines().slice(before).some(l => l.startsWith('wheel')), appLines().slice(before).join(' | '));

  // The page losing pointer capture mid-drag, with no pointerup: the button is let go.
  p = await pagePoint(a, 0.6, 0.6); await a.mouse.move(p.px, p.py); await a.mouse.down(); await a.mouse.move(p.px + 3, p.py + 3); await sleep(300);
  before = appLines().length;
  await a.evaluate(() => { const v = document.getElementById('video'); for (const id of [1, 0]) if (v.hasPointerCapture(id)) v.releasePointerCapture(id); });
  await a.mouse.move(p.px + 5, p.py + 5);  // the browser delivers lostpointercapture before the next pointer event
  await sleep(800);
  check('losing pointer capture mid-drag lets go of the button', appLines().slice(before).some(l => l.startsWith('release')), appLines().slice(before).join(' | ') || 'nothing');
  await a.mouse.up(); await sleep(300);

  // 4. A second viewer: both watch; B takes control from A.
  const b = await viewer(browser, 400, 400);
  check('viewer B receives the stream too', near(await colourAt(b, 0.75, 0.25), [0, 176, 0]));
  await sleep(500);
  check('A is told about B', (await status(a)).includes('1 other viewer'), await status(a));
  await b.click('#control');
  await b.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'true', null, { timeout: 5000 });
  await a.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'false', null, { timeout: 5000 });
  check('B takes control from A, and A is told', (await status(a)).includes('another viewer took control'), await status(a));
  before = appLines().length;
  p = await pagePoint(a, 0.75, 0.25); await a.mouse.click(p.px, p.py); await sleep(600);
  check("A's clicks no longer reach the app", appLines().length === before);
  p = await pagePoint(b, 0.75, 0.75); await b.mouse.click(p.px, p.py); await sleep(800);
  const bTap = appLines().slice(before).find(l => l.startsWith('press'));
  // /status, for the app on this device: both viewers, connected, B with control.
  const st = await (await fetch(new (require('url').URL)('/status', URL))).json();
  const vs = st.viewers || [];
  check('/status lists both viewers, B with control', vs.length === 2 && vs.every(v => v.connected && v.address === '127.0.0.1') &&
    vs.filter(v => v.controlling).length === 1 && st.streaming === true && st.width === +(process.env.EXPW || 1080), JSON.stringify(st).slice(0, 300));
  const lan = Object.values(require('os').networkInterfaces()).flat().find(i => i.family === 'IPv4' && !i.internal);
  if (lan) {
    const r = await fetch(`http://${lan.address}:${new (require('url').URL)(URL).port}/status`).catch(() => null);
    check('and is refused to anyone but this device', r && r.status === 403, r ? String(r.status) : 'no answer');
  } else console.log('  (no LAN address here: the /status refusal is not checked)');
  check("B's do", !!bTap && Math.abs(Number(bTap.split(' ')[1]) - 809) <= 3 && Math.abs(Number(bTap.split(' ')[2]) - 1439) <= 3, bTap || 'none');

  // 5. B leaves holding the button: the button is let go.
  p = await pagePoint(b, 0.3, 0.6); await b.mouse.move(p.px, p.py); await b.mouse.down(); await sleep(300);
  before = appLines().length;
  await b.close(); await sleep(1500);
  check('a controller leaving mid-press releases the button', appLines().slice(before).some(l => l.startsWith('release')), appLines().slice(before).join(' | '));

  // 6. A controller whose video connection drops, while its signalling socket stays, lets go of the
  //    button at once and loses control -- and only it: another viewer watches on.
  const e = await viewer(browser, 400, 700);
  p = await pagePoint(a, 0.4, 0.4); await a.mouse.move(p.px, p.py);
  await a.click('#control');
  await a.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'true', null, { timeout: 5000 });
  p = await pagePoint(a, 0.4, 0.4); await a.mouse.move(p.px, p.py); await a.mouse.down(); await sleep(400);
  before = appLines().length;
  await a.evaluate(() => { window.__pc0 = pc; pc.close(); });
  let revoked = false;
  for (let i = 0; i < 90 && !revoked; i++) { await sleep(500); revoked = (await status(a)).includes('video connection dropped') || (await a.$eval('#control', e => e.getAttribute('aria-pressed'))) === 'false'; }
  check('a controller whose video drops loses control', revoked, await status(a));
  check('and its held button is let go', appLines().slice(before).some(l => l.startsWith('release')), appLines().slice(before).join(' | ') || 'nothing');
  await a.mouse.up();
  const e0 = await e.evaluate(() => document.getElementById('video').currentTime); await sleep(1500);
  const e1 = await e.evaluate(() => document.getElementById('video').currentTime);
  check('another viewer keeps watching through it', e1 - e0 > 1.0 && (await status(e)).startsWith('Live'), `${(e1 - e0).toFixed(2)} s, ${await status(e)}`);
  // A new connection, not the old one's last frame still on screen.
  const back = await a.waitForFunction(() => pc && pc !== window.__pc0 && pc.connectionState === 'connected' &&
    document.getElementById('status').textContent.startsWith('Live'), null, { timeout: 20000 }).then(() => true, () => false);
  check('and the dropped viewer reconnects', back, await status(a));
  await e.close();

  // 6b. The input channel closing by itself (the video and the socket still up) mid-drag: let go,
  //     lose control, and the page reconnects with a working channel.
  await a.waitForFunction(() => document.getElementById('status').textContent.startsWith('Live'), null, { timeout: 20000 });
  await a.click('#control');
  await a.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'true', null, { timeout: 5000 });
  await a.waitForFunction(() => channel && channel.readyState === 'open', null, { timeout: 10000 });
  p = await pagePoint(a, 0.6, 0.3); await a.mouse.move(p.px, p.py); await a.mouse.down(); await sleep(400);
  before = appLines().length;
  await a.evaluate(() => channel.close());
  let let_go = false;
  for (let i = 0; i < 40 && !let_go; i++) { await sleep(250); let_go = appLines().slice(before).some(l => l.startsWith('release')); }
  check('an input channel closing mid-drag lets go of the button', let_go, appLines().slice(before).join(' | ') || 'nothing');
  await a.mouse.up();
  await a.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'false', null, { timeout: 10000 });
  await a.waitForFunction(() => document.getElementById('status').textContent.startsWith('Live') && channel && channel.readyState === 'open', null, { timeout: 20000 });
  check('control is dropped and the page comes back with a working channel', true);

  // 7. The signalling socket: only this server's own page may open it, and a message cannot grow
  //    without end through fragments.
  const http = require('http'), net = require('net');
  const u = new (require('url').URL)(URL);
  const upgrade = (origin) => new Promise(res => {
    const req = http.request({ host: u.hostname, port: u.port, path: '/ws' + u.search, headers: Object.assign(
      { Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ==', 'Sec-WebSocket-Version': '13' },
      origin ? { Origin: origin } : {}) });
    req.on('upgrade', (_r, sock) => { sock.destroy(); res(101); });
    req.on('response', r => { res(r.statusCode); r.resume(); });
    req.on('error', () => res(0));
    req.end();
  });
  check('a WebSocket from another origin is refused', (await upgrade('http://evil.example')) === 403);
  check('one from this page\'s origin is accepted', (await upgrade(`http://${u.host}`)) === 101);
  const cut = await new Promise(res => {
    const sock = net.connect(+u.port, u.hostname, () => {
      sock.write(`GET /ws${u.search} HTTP/1.1\r\nHost: ${u.host}\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n` +
        'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n');
      const frame = (op, n) => { const h = Buffer.from([op, 0x80 | 126, n >> 8, n & 255, 0, 0, 0, 0]); return Buffer.concat([h, Buffer.alloc(n, 0x61)]); };
      let sent = 0;
      const pump = () => { if (sock.destroyed) return; sock.write(frame(sent ? 0x00 : 0x01, 60000)); if (++sent < 200) setTimeout(pump, 5); else res(false); };
      setTimeout(pump, 200);
    });
    sock.on('close', () => res(true)); sock.on('error', () => res(true));
    setTimeout(() => res(false), 15000);
  });
  check('an endless fragmented message is cut off', cut);

  // A socket that never answers its offer is dropped after --connect-timeout (5 s in run.sh).
  const t0s = Date.now();
  const dropped = await new Promise(res => {
    const req = http.request({ host: u.hostname, port: u.port, path: '/ws' + u.search, headers: {
      Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ==', 'Sec-WebSocket-Version': '13' } });
    req.on('upgrade', (_r, sock) => { sock.on('close', () => res(true)); sock.on('data', () => {}); setTimeout(() => { sock.destroy(); res(false); }, 15000); });
    req.on('response', r => { res(false); r.resume(); }); req.on('error', () => res(false)); req.end();
  });
  check('a viewer that never answers is dropped', dropped, `after ${((Date.now() - t0s) / 1000).toFixed(1)} s`);
  const why = await new Promise(res => {
    const msgs = [];
    const req = http.request({ host: u.hostname, port: u.port, path: '/ws' + u.search, headers: {
      Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ==', 'Sec-WebSocket-Version': '13' } });
    req.on('upgrade', (_r, sock) => { let buf = Buffer.alloc(0);
      sock.on('data', d => { buf = Buffer.concat([buf, d]);
        while (buf.length >= 2) { let n = buf[1] & 127, o = 2; if (n === 126) { if (buf.length < 4) break; n = buf.readUInt16BE(2); o = 4; } if (buf.length < o + n) break;
          if ((buf[0] & 15) === 1) msgs.push(JSON.parse(buf.slice(o, o + n).toString()).type); buf = buf.slice(o + n); } });
      sock.on('close', () => res(msgs)); });
    req.on('error', () => res(msgs)); req.end();
  });
  check('and is told why before its socket closes', why.includes('error'), why.join(','));

  // A viewer that keeps asking but never reads what it is sent is dropped, not buffered for -- and
  // promptly, freeing its slot -- while a viewer already watching is not disturbed by it.
  await a.evaluate(() => { window.__ws0 = ws; });
  const tf = Date.now();
  const flooded = await new Promise(res => {
    const sock = net.connect(+u.port, u.hostname, () => {
      sock.write(`GET /ws${u.search} HTTP/1.1\r\nHost: ${u.host}\r\nConnection: Upgrade\r\nUpgrade: websocket\r\n` +
        'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n');
      sock.pause();  // never read a byte
      // Taking and giving up control in turn: each one changes the state every viewer is told about.
      const frame = (want) => { const ask = Buffer.from(JSON.stringify({ type: 'control', want })); return Buffer.concat([Buffer.from([0x81, 0x80 | ask.length, 0, 0, 0, 0]), ask]); };
      const burst = Buffer.concat(Array.from({ length: 200 }, (_, i) => frame(i % 2 === 0)));
      let n = 0;
      const pump = () => { if (sock.destroyed) return; sock.write(burst); if (++n < 400) setTimeout(pump, 5); };
      setTimeout(pump, 100);
    });
    sock.on('close', () => res(true)); sock.on('error', () => res(true));
    setTimeout(() => { sock.destroy(); res(false); }, 25000);
  });
  check('a viewer that never reads is dropped', flooded, `after ${((Date.now() - tf) / 1000).toFixed(1)} s`);
  await sleep(1000);
  check('a watching viewer stays connected through it', await a.evaluate(() => ws === window.__ws0 && ws.readyState === 1 && pc.connectionState === 'connected'));
  check('and is told the flooder has gone', !(await status(a)).includes('other viewer'), await status(a));

  // A full stream: a page that cannot join says so, and keeps saying so while it retries.
  const max = 4, held = [];
  const nViewers = async () => { const t = await status(a); const m = t.match(/(\d+) other viewer/); return 1 + (m ? +m[1] : 0); };
  for (let i = (await nViewers()); i < max; i++) held.push(await new Promise(res => {
    const req = http.request({ host: u.hostname, port: u.port, path: '/ws' + u.search, headers: {
      Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ==', 'Sec-WebSocket-Version': '13' } });
    req.on('upgrade', (_r, sock) => { sock.on('data', () => {}); sock.on('error', () => {}); res(sock); }); req.end();
  }));
  const f = await browser.newPage(); await f.goto(URL);
  const full = await f.waitForFunction(() => /full/.test(document.getElementById('status').textContent) &&
    /retrying/.test(document.getElementById('status').textContent), null, { timeout: 3000 }).then(() => true, () => false);
  check('a page that finds the stream full says so while it retries', full, await status(f));
  held.forEach(s => s.destroy()); await f.close();

  // DNS rebinding and framing: a name this machine does not answer to is refused, page and socket
  // alike, even with a matching Origin; the page may not be framed.
  const get = (headers) => new Promise(res => {
    const req = http.request({ host: u.hostname, port: u.port, path: '/' + u.search, headers }, r => { res(r); r.resume(); });
    req.on('error', () => res(null)); req.end();
  });
  const rebound = await get({ Host: `evil.example:${u.port}` });
  check('a page asked for under another host name is refused', rebound && rebound.statusCode === 403);
  const sockRebound = await new Promise(res => {
    const req = http.request({ host: u.hostname, port: u.port, path: '/ws' + u.search, headers: { Host: `evil.example:${u.port}`,
      Origin: `http://evil.example:${u.port}`, Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ==', 'Sec-WebSocket-Version': '13' } });
    req.on('upgrade', (_r, sock) => { sock.destroy(); res(101); }); req.on('response', r => { res(r.statusCode); r.resume(); }); req.on('error', () => res(0)); req.end();
  });
  check('and so is its socket, even with a matching origin', sockRebound === 403, String(sockRebound));
  const page = await get({});
  check('the page cannot be framed', page && /frame-ancestors 'none'/.test(page.headers['content-security-policy'] || '') && page.headers['x-frame-options'] === 'DENY');

  // A browser that blocks WebRTC's direct UDP (as Vivaldi's and Brave's privacy settings can) is
  // told why the video can't connect, and the message stays while the page retries.
  const blocked = await chromium.launch({ args: ['--autoplay-policy=no-user-gesture-required', '--force-webrtc-ip-handling-policy=disable_non_proxied_udp'] });
  const g = await blocked.newPage(); await g.goto(URL);
  const told = await g.waitForFunction(() => /could not connect/.test(document.getElementById('status').textContent) &&
    /WebRTC/.test(document.getElementById('note').textContent), null, { timeout: 40000 }).then(() => true, () => false);
  check('a browser that blocks WebRTC UDP is told why the video cannot connect', told, await g.textContent('#status'));
  await sleep(2500);
  check('and still is while it retries', /could not connect/.test(await g.textContent('#status')), await g.textContent('#status'));
  await blocked.close();

  // Touch, from a phone or tablet. Where the streamer takes fingers (hello's "touch": RammpUI's own
  // frames, RammpUI saying it takes touches), they go as fingers, applied as touches as on the device:
  // one finger dragging a list scrolls it there. Otherwise (--source x, or an older RammpUI) two
  // fingers dragging up scroll down, without a press, and one finger taps and drags as the mouse.
  {
    const ctx = await browser.newContext({ hasTouch: true, viewport: { width: 400, height: 720 } });
    const t = await ctx.newPage(); await t.goto(URL);
    await t.waitForFunction(() => { const v = document.getElementById('video'); return v.readyState >= 2 && v.videoWidth > 0; }, null, { timeout: 20000 });
    await t.click('#control');
    await t.waitForFunction(() => document.getElementById('control').getAttribute('aria-pressed') === 'true' && channel && channel.readyState === 'open', null, { timeout: 10000 });
    const cdp = await ctx.newCDPSession(t);
    const touch = (type, pts) => cdp.send('Input.dispatchTouchEvent', { type, touchPoints: pts.map(([x, y], id) => ({ x, y, id })) });
    const q = await pagePoint(t, 0.5, 0.6), q2 = await pagePoint(t, 0.6, 0.6);
    const r = await pagePoint(t, 0.25, 0.75);
    const fingerTouch = await t.evaluate(() => fingerTouch);
    const asFingers = fingerTouch && !(process.env.FAKEUI_ARGS || '').includes('--no-touch');
    const expectFingers = (process.env.SOURCE || 'x') === 'rammpui';
    check(expectFingers ? 'the page sends fingers as fingers to RammpUI' : 'the page keeps fingers as the mouse for the X display', fingerTouch === expectFingers, String(fingerTouch));
    const at = (l) => l.split(' ').slice(-2).map(Number);  // a log line's pixel x, y
    if (asFingers) {
      before = appLines().length;
      await touch('touchStart', [[q.px, q.py]]);
      for (let i = 1; i <= 10; i++) { await touch('touchMove', [[q.px, q.py - 20 * i]]); await sleep(30); }
      await touch('touchEnd', []); await sleep(800);
      let got = appLines().slice(before);
      check('one finger dragging is a touch: down, moves, up, as on the device',
        got[0]?.startsWith('touch-down 0') && got.filter(l => l.startsWith('touch-move 0')).length >= 4 && got[got.length - 1]?.startsWith('touch-up 0')
        && !got.some(l => /^(press|drag|release|wheel)/.test(l)), got.join(' | ') || 'nothing');
      const moves = got.filter(l => l.startsWith('touch-move 0')).map(at);
      check('moving up with the finger', moves.length > 1 && moves[moves.length - 1][1] < moves[0][1] - 100 && Math.abs(moves[0][0] - 540) <= 3, JSON.stringify(moves.slice(0, 2)));
      before = appLines().length;
      await touch('touchStart', [[r.px, r.py]]); await sleep(40); await touch('touchEnd', []); await sleep(800);
      got = appLines().slice(before);
      const [tx, ty] = got[0] ? at(got[0]) : [-1, -1];
      check('a tap is a touch down and up, at the right place, at once (no wait)',
        got.length === 2 && got[0].startsWith('touch-down 0') && got[1].startsWith('touch-up 0') && Math.abs(tx - 270) <= 3 && Math.abs(ty - 1439) <= 3, got.join(' | ') || 'nothing');
      // Two fingers: two touches, numbered 0 and 1 (a pinch, on the device).
      before = appLines().length;
      await touch('touchStart', [[q.px, q.py], [q2.px, q2.py]]);
      for (let i = 1; i <= 6; i++) { await touch('touchMove', [[q.px - 10 * i, q.py], [q2.px + 10 * i, q2.py]]); await sleep(30); }
      await touch('touchEnd', []); await sleep(800);
      got = appLines().slice(before);
      check('two fingers are two touches, each moving and lifted',
        [0, 1].every(f => got.some(l => l.startsWith(`touch-down ${f}`)) && got.some(l => l.startsWith(`touch-move ${f}`)) && got.some(l => l.startsWith(`touch-up ${f}`)))
        && !got.some(l => /^(press|wheel)/.test(l)), got.join(' | ') || 'nothing');
      // A touch the browser cancels is lifted, never left down.
      before = appLines().length;
      await touch('touchStart', [[r.px, r.py]]); await sleep(20); await touch('touchCancel', []); await sleep(800);
      got = appLines().slice(before);
      check('a cancelled touch is lifted', got.length === 2 && got[1].startsWith('touch-up 0'), got.join(' | '));
      // A finger already down elsewhere on the page (here the status line) is not the UI's: the finger
      // on the picture is the UI's first.
      const sb = await t.locator('#status').boundingBox();
      const sp = [sb.x + sb.width / 2, sb.y + sb.height / 2];
      const g2 = await pagePoint(t, 0.75, 0.3);
      before = appLines().length;
      await touch('touchStart', [sp]); await sleep(50);
      await touch('touchStart', [sp, [g2.px, g2.py]]); await sleep(200);
      await touch('touchEnd', [sp]); await sleep(100); await touch('touchEnd', []); await sleep(800);
      got = appLines().slice(before);
      check('a second finger on the picture is the UI\'s finger 0, and lifts', got[0]?.startsWith('touch-down 0') && got[got.length - 1]?.startsWith('touch-up 0'), got.join(' | ') || 'nothing');
      // Giving up control with a finger down lifts it.
      before = appLines().length;
      await touch('touchStart', [[q.px, q.py]]); await sleep(300);
      await t.evaluate(() => signal({ type: 'control', want: false }));
      await sleep(800); await touch('touchEnd', []); await sleep(300);
      got = appLines().slice(before);
      check('giving up control with a finger down lifts it', got[0]?.startsWith('touch-down 0') && got[got.length - 1]?.startsWith('touch-up 0'), got.join(' | ') || 'nothing');
    } else {
      before = appLines().length;
      await touch('touchStart', [[q.px, q.py], [q2.px, q2.py]]);
      for (let i = 1; i <= 10; i++) { await touch('touchMove', [[q.px, q.py - 20 * i], [q2.px, q2.py - 20 * i]]); await sleep(30); }
      await touch('touchEnd', []); await sleep(800);
      let got = appLines().slice(before);
      if (!fingerTouch) {
        check('two fingers dragging up scroll down', got.filter(l => l.startsWith('wheel-down')).length >= 4 && !got.some(l => l.startsWith('wheel-up')), got.join(' | ') || 'nothing');
        check('without pressing anything', !got.some(l => /^(press|drag|release)/.test(l)), got.join(' | '));
      } else {
        // An older RammpUI: the first finger is the mouse, the second is dropped.
        check('to an older RammpUI, the first of two fingers is the mouse', got[0]?.startsWith('press') && got[got.length - 1]?.startsWith('release') && !got.some(l => l.startsWith('wheel')), got.join(' | ') || 'nothing');
      }
      before = appLines().length;
      await touch('touchStart', [[r.px, r.py]]); await sleep(40); await touch('touchEnd', []); await sleep(800);
      got = appLines().slice(before);
      const tp = got.find(l => l.startsWith('press'));
      const [, tx, ty] = tp ? tp.split(' ').map(Number) : [0, -1, -1];
      check('one finger still taps, at the right place', !!tp && got.some(l => l.startsWith('release')) && Math.abs(tx - 270) <= 3 && Math.abs(ty - 1439) <= 3, got.join(' | ') || 'nothing');
      before = appLines().length;
      await touch('touchStart', [[q.px, q.py]]);
      for (let i = 1; i <= 8; i++) { await touch('touchMove', [[q.px + 10 * i, q.py]]); await sleep(30); }
      await touch('touchEnd', []); await sleep(800);
      got = appLines().slice(before);
      check('and drags', got[0]?.startsWith('press') && got.filter(l => l.startsWith('drag')).length >= 3 && got[got.length - 1]?.startsWith('release') && !got.some(l => l.startsWith('wheel')), `${got.length} events`);
      if (!fingerTouch) {
        // A touch the browser cancels before it pressed (within the wait) clicks nothing.
        before = appLines().length;
        await touch('touchStart', [[r.px, r.py]]); await sleep(20); await touch('touchCancel', []); await sleep(800);
        got = appLines().slice(before);
        check('a touch cancelled before it pressed clicks nothing', got.length === 0, got.join(' | '));
      }
      // A finger already down elsewhere on the page (here the status line) makes the finger on the
      // picture a non-primary pointer: its tap still presses and lets go.
      const sb = await t.locator('#status').boundingBox();
      const sp = [sb.x + sb.width / 2, sb.y + sb.height / 2];
      const g2 = await pagePoint(t, 0.75, 0.3);  // away from the quadrant step 8 samples
      before = appLines().length;
      await touch('touchStart', [sp]); await sleep(50);
      await touch('touchStart', [sp, [g2.px, g2.py]]); await sleep(200);
      await touch('touchEnd', [sp]); await sleep(100); await touch('touchEnd', []); await sleep(800);
      got = appLines().slice(before);
      check('a second finger on the picture taps and lets go', got.some(l => l.startsWith('press')) && got[got.length - 1]?.startsWith('release'), got.join(' | ') || 'nothing');
    }
    await ctx.close();
  }

  // 8. Everyone leaves: the pipeline stops; a new viewer starts it again.
  await a.close(); await sleep(7000);
  const slog = fs.readFileSync(STREAMLOG, 'utf8');
  check('the pipeline stops when nobody watches', slog.includes('pipeline stopped'));
  const c = await viewer(browser, 500, 800);
  check('and starts again for the next viewer', near(await colourAt(c, 0.25, 0.75), [0, 0, 208]));
  await c.close();
  await browser.close();
  console.log(failed ? `${failed} FAILED` : 'ALL PASSED');
  process.exit(failed ? 1 : 0);
})().catch(e => { console.log('FAIL exception', e); process.exit(2); });
