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
  check("B's do", !!bTap && Math.abs(Number(bTap.split(' ')[1]) - 809) <= 3 && Math.abs(Number(bTap.split(' ')[2]) - 1439) <= 3, bTap || 'none');

  // 5. B leaves holding the button: the button is let go.
  p = await pagePoint(b, 0.3, 0.6); await b.mouse.move(p.px, p.py); await b.mouse.down(); await sleep(300);
  before = appLines().length;
  await b.close(); await sleep(1500);
  check('a controller leaving mid-press releases the button', appLines().slice(before).some(l => l.startsWith('release')), appLines().slice(before).join(' | '));

  // 6. Everyone leaves: the pipeline stops; a new viewer starts it again.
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
