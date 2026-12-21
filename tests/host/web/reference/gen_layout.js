// Regenerates tests/host/web/data/layout/*.json: every page of
// tests/host/web/layout is opened in Chromium (800x600 unless the file name
// ends in -<width>) with the MiniOS fonts, and the bounding client rectangle of
// every element that has an id is stored.
//
//   node tests/host/web/reference/gen_layout.js [name...]
//
// With --shots DIR it also writes a screenshot of every page.
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const root = path.join(__dirname, '..', '..', '..', '..');
const pages = path.join(__dirname, '..', 'layout');
const out = path.join(__dirname, '..', 'data', 'layout');
const fonts = path.join(root, 'assets', 'dist', 'Fonts');

function fontCss() {
    const face = (family, file, weight) => {
        const data = fs.readFileSync(path.join(fonts, file)).toString('base64');
        return `@font-face { font-family: "${family}"; font-weight: ${weight}; ` +
            `src: url(data:font/ttf;base64,${data}) format("truetype"); }\n`;
    };
    return face('Inter', 'Inter-Regular.ttf', 400) + face('Inter', 'Inter-Medium.ttf', 500) +
        face('Inter', 'Inter-SemiBold.ttf', 600) + face('Inter', 'Inter-Bold.ttf', 700) +
        face('JetBrains Mono', 'JetBrainsMono-Regular.ttf', 400) +
        face('JetBrains Mono', 'JetBrainsMono-Bold.ttf', 700);
}

(async () => {
    const args = process.argv.slice(2);
    let shots = null;
    const only = [];
    for (let i = 0; i < args.length; i++) {
        if (args[i] === '--shots') shots = args[++i];
        else only.push(args[i]);
    }
    const css = fontCss();
    const browser = await chromium.launch();
    const names = fs.readdirSync(pages).filter(f => f.endsWith('.html')).map(f => f.slice(0, -5)).sort();
    for (const name of names) {
        if (only.length && !only.includes(name)) continue;
        const m = /-(\d+)$/.exec(name);
        const width = m ? parseInt(m[1], 10) : 800;
        const page = await browser.newPage({ viewport: { width, height: 600 } });
        await page.goto('file://' + path.join(pages, name + '.html'));
        await page.addStyleTag({ content: css });
        await page.evaluate(async () => {
            await Promise.all([...document.fonts].map(f => f.load()));
            await document.fonts.ready;
        });
        const result = await page.evaluate(() => {
            const rects = {};
            for (const e of document.querySelectorAll('[id]')) {
                const r = e.getBoundingClientRect();
                const round = v => Math.round(v * 100) / 100;
                rects[e.id] = [round(r.x + scrollX), round(r.y + scrollY), round(r.width), round(r.height)];
            }
            return { rects, height: document.documentElement.scrollHeight };
        });
        result.width = width;
        fs.writeFileSync(path.join(out, name + '.json'), JSON.stringify(result, null, 1) + '\n');
        if (shots) await page.screenshot({ path: path.join(shots, name + '.png'), fullPage: true });
        await page.close();
        console.log(name, Object.keys(result.rects).length);
    }
    await browser.close();
})();
