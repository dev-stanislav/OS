// Render HTML files to PNG with Chromium:  node shot.js page.html out.png [width height scale]
const path = require('path');
let playwright;
try { playwright = require('playwright'); }
catch { playwright = require(require('child_process').execSync('npm root -g').toString().trim() + '/playwright'); }
(async () => {
    const [page_, out, w = 1280, h = 800, scale = 1] = process.argv.slice(2);
    const browser = await playwright.chromium.launch();
    const page = await browser.newPage({ viewport: { width: +w, height: +h }, deviceScaleFactor: +scale });
    page.on('console', m => console.log(m.text()));
    page.on('requestfailed', r => console.log('missing', r.url()));
    const [file, query] = page_.split('?');
    await page.goto('file://' + path.resolve(file) + (query ? '?' + query : ''));
    await page.evaluate(() => document.fonts.ready);
    await page.screenshot({ path: out });
    await browser.close();
})().catch(e => { console.error(e); process.exit(1); });
