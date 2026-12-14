// Split a staged Emscripten preload package for GitHub Pages. Leave the build tree intact.
import { createHash } from 'node:crypto';
import { readFileSync, statSync, unlinkSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const site = process.argv[2];
const data = join(site, 'quench-demo.data');
const index = join(site, 'index.html');
const limit = 80 * 1024 * 1024;
if (statSync(data).size <= limit) process.exit(0);

// Inlined into the published page. Emscripten's getPreloadedPackage is synchronous,
// so fill a single buffer first, then start the generated script.
async function startDemo(parts, size, version) {
    if (!navigator.gpu) return;
    try {
        let bytes = new Uint8Array(size);
        let received = 0;
        await Promise.all(parts.map(async ([file, offset, length]) => {
            const response = await fetch(file);
            if (!response.ok) throw new Error(file + ' HTTP ' + response.status);
            const end = offset + length;
            const reader = response.body.getReader();
            while (true) {
                const {done, value} = await reader.read();
                if (done) break;
                if (offset + value.length > end) throw new Error('Oversized ' + file);
                bytes.set(value, offset);
                offset += value.length;
                received += value.length;
                Module.setStatus('Loading… ' + Math.floor(100 * received / size) + '%');
            }
            if (offset !== end) throw new Error('Incomplete ' + file);
        }));
        Module.getPreloadedPackage = (name, expected) => {
            if (name !== 'quench-demo.data' || expected !== size) throw new Error('Unexpected package ' + name);
            const buffer = bytes.buffer;
            bytes = null;
            return buffer;
        };
        Module.locateFile = (name, prefix) => prefix + name + (name.endsWith('.wasm') ? '?v=' + version : '');
        const script = document.createElement('script');
        script.src = 'quench-demo.js?v=' + version;
        script.onerror = () => Module.onAbort('Could not load the demo script.');
        document.body.appendChild(script);
    } catch (error) {
        console.error(error);
        Module.onAbort(error.message);
    }
}

const html = readFileSync(index, 'utf8');
const tag = /<script async src=["']?quench-demo\.js["']?><\/script>/;
if (!tag.test(html)) throw new Error('Missing demo script in index.html');
const bytes = readFileSync(data);
const parts = [];
for (let offset = 0; offset < bytes.length; offset += limit) {
    const part = bytes.subarray(offset, offset + limit);
    const hash = createHash('sha256').update(part).digest('hex').slice(0, 16);
    const name = 'quench-demo.data.' + parts.length + '-' + hash;
    writeFileSync(join(site, name), part);
    parts.push([name, offset, part.length]);
}
const args = JSON.stringify([parts, bytes.length, process.argv[3]]);
writeFileSync(index, html.replace(tag, () => '<script>(' + startDemo + ')(...' + args + ')</script>'));
unlinkSync(data);
console.log('Split demo preload into ' + parts.length + ' files (' + bytes.length + ' bytes)');
