#!/usr/bin/env python3
"""Packs a web build for a website (docs/app.md, "Publishing").

    python3 tools/package_web.py --build build/web --name my_game --out dist/web [--page index.html] [--part-mib 80]

Reads <name>.html, .js, .wasm and, where the game has them, .data and <name>.assets/. Writes the page, the script and two
gzip files that the page unpacks itself: <name>.code (the WebAssembly) and <name>.pack (the assets). Static hosts seldom
compress either, and the page can show one honest progress for both. A file above --part-mib is cut into <name>.pack.0,
.1 and so on, for hosts with a limit per file. All are asked for with the build's hash, so a browser never mixes two
versions. The licence texts of what the game ships are the game's to add.
"""
import argparse
import gzip
import hashlib
import json
import pathlib
import re
import shutil
import sys

# In the page in place of Emscripten's script tag. Emscripten asks for the assets synchronously, so both files
# are unpacked before the program's script is added.
LOADER = """<script>
(async function (code, pack, total, version, program) {
    if (!navigator.gpu) return;
    var done = 0;
    async function load(names) {
        // One part after the other: over HTTP/2 the parts that nobody reads yet fill the connection's window, and the
        // one that is being read stops for good.
        var next = 0, reader = null;
        var packed = new ReadableStream({ pull: async function (out) {
            for (;;) {
                if (!reader) {
                    if (next === names.length) return out.close();
                    var response = await fetch(names[next++] + '?v=' + version);
                    if (!response.ok) throw new Error(names[next - 1] + ' HTTP ' + response.status);
                    reader = response.body.getReader();
                }
                var chunk = await reader.read();
                if (!chunk.done) {
                    done += chunk.value.byteLength;
                    Module.setStatus('Loading (' + done + '/' + total + ')');
                    return out.enqueue(chunk.value);
                }
                reader = null;
            }
        } });
        return new Response(packed.pipeThrough(new DecompressionStream('gzip'))).arrayBuffer();
    }
    Module.setStatus('Loading (0/' + total + ')');
    try {
        var files = await Promise.all([load(code), pack.length ? load(pack) : null]);
        if (files[1]) Module.getPreloadedPackage = function () { return files[1]; };
        Module.instantiateWasm = function (imports, receive) {
            WebAssembly.instantiate(files[0], imports).then(function (result) {
                receive(result.instance, result.module);
            }).catch(Module.onAbort);
            return {};
        };
        var script = document.createElement('script');
        script.src = program + '?v=' + version;
        script.onerror = function () { Module.quenchStopped('download', program); };
        document.body.appendChild(script);
    } catch (error) {
        console.error(error);
        Module.quenchStopped('download', error.message);
    }
})(@ARGUMENTS@);
</script>"""


def main() -> None:
    parser = argparse.ArgumentParser(description="Packs a web build for a website.")
    parser.add_argument("--build", type=pathlib.Path, default=pathlib.Path("build/web"), help="the folder of the page")
    parser.add_argument("--name", required=True, help="the game's OUTPUT_NAME")
    parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("dist/web"))
    parser.add_argument("--page", help="the page's file name there (default: <name>.html)")
    parser.add_argument("--part-mib", type=int, default=80)
    args = parser.parse_args()
    name = args.name
    page = (args.build / f"{name}.html").read_text()
    tag = re.compile(r"<script[^>]*\bsrc=[\"']?" + re.escape(name) + r"\.js[\"']?[^>]*></script>")
    if len(tag.findall(page)) != 1:
        sys.exit(f"package_web: {name}.html does not have the program's script exactly once")

    args.out.mkdir(parents=True, exist_ok=True)
    script = (args.build / f"{name}.js").read_bytes()
    digest = hashlib.sha256(script)
    total = 0
    limit = args.part_mib << 20
    files = {"code": [], "pack": []}
    for source, kind in ((f"{name}.wasm", "code"), (f"{name}.data", "pack")):
        for old in args.out.glob(f"{name}.{kind}*"):
            old.unlink()
        if kind == "pack" and not (args.build / source).exists():
            continue
        raw = (args.build / source).read_bytes()
        packed = gzip.compress(raw, 9, mtime=0)
        digest.update(raw)
        total += len(packed)
        parts = [packed[at : at + limit] for at in range(0, len(packed), limit)]
        for index, part in enumerate(parts):
            files[kind].append(f"{name}.{kind}" + (f".{index}" if len(parts) > 1 else ""))
            (args.out / files[kind][-1]).write_bytes(part)
        print(f"{', '.join(files[kind])}: {len(raw) / 2**20:.1f} MiB -> {len(packed) / 2**20:.1f} MiB")
    (args.out / f"{name}.js").write_bytes(script)
    version = digest.hexdigest()[:12]
    arguments = ", ".join(json.dumps(x) for x in (files["code"], files["pack"], total, version, f"{name}.js"))
    loader = LOADER.replace("@ARGUMENTS@", arguments)
    (args.out / (args.page or f"{name}.html")).write_text(tag.sub(lambda _: loader, page))
    assets = args.build / f"{name}.assets"
    if assets.is_dir():
        shutil.copytree(assets, args.out / assets.name, dirs_exist_ok=True)
    print(f"Download: {(total + len(script)) / 1e6:.1f} MB")


main()
