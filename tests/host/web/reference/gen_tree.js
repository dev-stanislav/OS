// Regenerates tests/host/web/data/tree.dat: every input of tree_inputs.txt is
// parsed by Chromium (DOMParser: the scripting flag is disabled, as in the
// engine) and dumped in the html5lib tree format.
//
//   node tests/host/web/reference/gen_tree.js
//
// Needs the playwright package with its Chromium; only used to refresh the
// stored reference, never by the test run.
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const dataDir = path.join(__dirname, '..', 'data');
const inputs = fs.readFileSync(path.join(dataDir, 'tree_inputs.txt'), 'utf8')
    .split(/^#data\n/m).slice(1).map(s => s.replace(/\n$/, ''));

function dumpInPage(html) {
    const doc = new DOMParser().parseFromString(html, 'text/html');
    let out = '';
    const walk = (node, indent) => {
        for (const n of node.childNodes) {
            const pad = '| ' + '  '.repeat(indent);
            if (n.nodeType === 1) {
                const ns = n.namespaceURI === 'http://www.w3.org/2000/svg' ? 'svg '
                    : n.namespaceURI === 'http://www.w3.org/1998/Math/MathML' ? 'math ' : '';
                out += pad + '<' + ns + n.localName + '>\n';
                const attrs = [...n.attributes].map(a => [a.name, a.value]);
                attrs.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0);
                for (const [name, value] of attrs) out += pad + '  ' + name + '="' + value + '"\n';
                walk(n, indent + 1);
            } else if (n.nodeType === 3) {
                out += pad + '"' + n.data + '"\n';
            } else if (n.nodeType === 8) {
                out += pad + '<!-- ' + n.data + ' -->\n';
            } else if (n.nodeType === 10) {
                out += pad + '<!DOCTYPE ' + n.name;
                if (n.publicId || n.systemId) out += ' "' + n.publicId + '" "' + n.systemId + '"';
                out += '>\n';
            }
        }
    };
    walk(doc, 0);
    return out;
}

(async () => {
    const browser = await chromium.launch();
    const page = await browser.newPage();
    let out = '';
    for (const input of inputs) {
        const tree = await page.evaluate(dumpInPage, input);
        out += '#data\n' + input + '\n#document\n' + tree + '\n';
    }
    fs.writeFileSync(path.join(dataDir, 'tree.dat'), out);
    await browser.close();
    console.log(inputs.length + ' trees');
})();
