// Bake NASA's 2K CGI Moon Kit into a north-up, orthographic near-side lookup.
// Run from the engine root with Node and FFmpeg. See src/render/stars/CREDITS.md.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';

const file = process.argv[2];
const digest = createHash('sha256').update(readFileSync(file)).digest('hex');
if (digest !== '13b797422e8c4b8607ff2b2623ac3a046a6da0132d567c2d272d92fad7052c4a')
    throw Error('Expected lroc_color_poles_2k.tif from NASA CGI Moon Kit (2019)');
const map = execFileSync('ffmpeg', ['-v', 'error', '-i', file, '-pix_fmt', 'gray', '-f', 'rawvideo', '-'],
    { maxBuffer: 2048 * 1024 * 2 });
if (map.length !== 2048 * 1024) throw Error('Unexpected lunar map dimensions');

const size = 96;
const samples = 12;
function albedo(x, y) {
    // Extend the limb instead of filtering in a black border.
    const r = Math.max(1, Math.hypot(x, y));
    const longitude = Math.atan2(x, Math.sqrt(Math.max(0, 1 - x * x - y * y)));
    const latitude = Math.asin(y / r);
    const u = Math.floor(1024 + longitude * 1024 / Math.PI);
    const v = Math.max(0, Math.min(1023, Math.floor(512 - latitude * 1024 / Math.PI)));
    return map[2048 * v + u];
}
let table = '// NASA CGI Moon Kit. See CREDITS.md and tools/lunar_albedo.mjs.\n';
for (let j = 0; j < size; ++j) {
    const row = [];
    for (let i = 0; i < size; ++i) {
        let sum = 0;
        for (let y = 0; y < samples; ++y)
            for (let x = 0; x < samples; ++x)
                sum += albedo(2 * (i + (x + .5) / samples) / size - 1, 1 - 2 * (j + (y + .5) / samples) / size);
        row.push(Math.round(sum / (samples * samples)));
    }
    for (let i = 0; i < size; i += 24) table += row.slice(i, i + 24).join(', ') + ',\n';
}
writeFileSync('src/render/stars/LunarAlbedo.inc', table);
