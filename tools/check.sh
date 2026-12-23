#!/usr/bin/env bash
# The engine's gates (AGENTS.md, "Build and test"). Every app run is offscreen: no window on the screen, no input from
# real devices (docs/app.md, "Offscreen runs"); the tests that need a window on the screen are never run from here.
#
#   tools/check.sh quick [--preset NAME] [--base REF] [LABEL...]
#       A small change: format the changed C and C++ files (check only), an incremental build of the preset
#       (default: release, where the captures are compared), and ctest of the labels the changed files map to
#       (or of the LABELs given): core physics assets audio animation navigation weather particles water ecs net
#       assistant cook gpu app render hello demo, without the variants on Vulkan through MoltenVK (label vulkan; full and
#       release run them). The changed files are those that differ from HEAD (from REF with --base) and the untracked ones. A
#       change to a shared foundation (core, gpu, app, the build) is reported: it needs the full gate; so is a change
#       to other CMake files: it needs the step xcode, and one to a headless module: it needs the step wasm.
#   tools/check.sh step skill   check the game skill, release API coverage and any configured downstream copy
#   tools/check.sh full         the steps skill format debug release asan tsan wasm ios xcode new-game: the gate at the end
#                               of a stage and for a change to a shared foundation
#   tools/check.sh release      full, then the step package (tools/package_demo.sh, macOS): before a release
#   tools/check.sh step NAME... single steps, in the order given: format, debug, release, asan and tsan (build and
#                               ctest of the preset), wasm (wasm-node), ios (host-tools, ios-sim-release,
#                               ios-sim-tests), xcode (host-tools, then the ios-xcode preset generated into
#                               build/ios-xcode-check: no build, no signing, no team), new-game (tools/new_game.py
#                               into a temporary directory), package, web (not a part of full: host-tools and
#                               release for the tools, the web preset, then the sample's and the demo's scripted
#                               checks in headless Chrome through tools/web_check.mjs, the demo's captures against
#                               the Metal golden images, hello's deferred assets fetched (and one that fails), the
#                               demo's music fetched on demand, played and crossed (and one track that fails), hello's
#                               HTTP requests through quench::net (GET, POST, chunks, 404, cancel), a recording
#                               through the microphone's getUserMedia path with Chrome's fake device, the
#                               user files kept in IndexedDB across loads of the demo; needs Homebrew's emscripten, Node.js and Google Chrome)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
# The window tests (tests/gpu/WindowTests.cpp) show a window on the screen: they run only on explicit request.
unset QUENCH_WINDOW_TESTS

now() { perl -MTime::HiRes=time -e 'printf "%.1f", time'; }
START="$(now)"
step() { printf '\n=== %s\n' "$*"; }
fail() {
    echo "FAIL: $*" >&2
    exit 1
}
elapsed() { perl -e "printf '%.1f', $(now) - $1"; }

configure() { [[ -f "build/$1/CMakeCache.txt" ]] || cmake --preset "$1" >/dev/null; }
build_and_test() {
    local preset=$1 jobs=${2:-8} t
    t="$(now)"
    step "$preset: build"
    configure "$preset"
    cmake --build --preset "$preset"
    step "$preset: ctest"
    ctest --preset "$preset" -j"$jobs" --output-on-failure
    echo "$preset: $(elapsed "$t") s"
}

check_game_skill() {
    if [[ ${SKILL_CHECKED:-0} == 1 ]]; then return; fi
    step "quench-game skill and release API coverage"
    local -a args=(--release)
    if [[ -n ${QUENCH_SKILL_COPY:-} ]]; then
        args+=(--copy "$QUENCH_SKILL_COPY")
    elif [[ -f ../cruiser/CMakeLists.txt ]] && grep -qi '^project(Cruiser ' ../cruiser/CMakeLists.txt; then
        args+=(--copy ../cruiser/.agents/skills/quench-game)
    fi
    python3 tools/check_skill.py "${args[@]}" || fail "update the quench-game skill before release"
    SKILL_CHECKED=1
}

SKILL_CHECKED=0
run_step() {
    case "$1" in
    skill) check_game_skill ;;
    format)
        step "format"
        tools/format.sh --check
        ;;
    release) check_game_skill; build_and_test "$1" ;;
    debug | asan | tsan) build_and_test "$1" ;;
    wasm)
        local t
        t="$(now)"
        step "wasm-node (headless tests as WebAssembly under Node.js)"
        [[ -f build/host-tools/CMakeCache.txt ]] || cmake --preset host-tools >/dev/null
        cmake --build --preset host-tools
        [[ -f build/wasm-node/CMakeCache.txt ]] || emcmake cmake --preset wasm-node >/dev/null
        cmake --build --preset wasm-node
        ctest --preset wasm-node -j8 --output-on-failure
        echo "wasm-node: $(elapsed "$t") s"
        ;;
    web)
        local t
        t="$(now)"
        step "web: the examples as WebAssembly on WebGPU, their scripted checks in headless Chrome (no window)"
        configure host-tools
        cmake --build --preset host-tools
        configure release
        cmake --build --preset release --target quench_image_compare
        [[ -f build/web/CMakeCache.txt ]] || emcmake cmake --preset web >/dev/null
        cmake --build --preset web
        local hello_log=build/web/check_hello.log demo_log=build/web/check_demo.log
        node tools/web_check.mjs --page examples/hello/hello.html --out build/web/check/hello --timeout 300 -- \
            --window 640x360 --frame-size 1280x720 --script /repo/examples/hello/scenarios/check.txt \
            >"$hello_log" 2>&1 || {
            tail -40 "$hello_log"
            fail "web: hello (log: $hello_log)"
        }
        grep -E "scenario: [^ ]*check.txt: |web_check: (passed|[0-9]+ failed)" "$hello_log"
        # Deferred assets: hello's two files in hello.assets/ beside the page, not in its package; one arrives and is
        # read through quench::fs, the other is answered with 404 and ends failed after its second try.
        local deferred_log=build/web/check_deferred.log
        [[ -f build/web/examples/hello/hello.assets/deferred/greeting.txt ]] ||
            fail "web: hello's deferred assets are not beside its page"
        ! grep -qa "A deferred asset" build/web/examples/hello/hello.data ||
            fail "web: hello's deferred assets are in its package"
        node tools/web_check.mjs --page examples/hello/hello.html --out build/web/check/deferred --timeout 120 \
            --not-found examples/hello/hello.assets/deferred/unserved.txt -- \
            --window 320x180 --script /repo/examples/hello/scenarios/deferred_web.txt >"$deferred_log" 2>&1 || {
            tail -40 "$deferred_log"
            fail "web: deferred assets (log: $deferred_log)"
        }
        grep -q "web_check: 2 requests answered with 404" "$deferred_log" ||
            fail "web: the failed deferred asset was not tried twice (log: $deferred_log)"
        grep -E "assets: |deferred_web.txt: |web_check: ([0-9]+ requests|passed|[0-9]+ failed)" "$deferred_log"
        # A page as tools/package_web.py packs it for a website, its files cut into parts: it starts, and the loading
        # screen goes with the first frame.
        local packed_log=build/web/check_packed.log
        python3 tools/package_web.py --build build/web/examples/hello --name hello --page index.html --part-mib 1 \
            --out build/web/packed >"$packed_log"
        [[ -f build/web/packed/hello.code.1 ]] || fail "web: the packed page has no second part"
        node tools/web_check.mjs --build build/web/packed --page index.html --out build/web/check/packed \
            --timeout 120 --onscreen -- --quit-after 2 >>"$packed_log" 2>&1 || {
            tail -40 "$packed_log"
            fail "web: the packed page (log: $packed_log)"
        }
        grep -E "page ready after [1-9][0-9]* pipelines" "$packed_log" ||
            fail "web: the loading screen did not go (log: $packed_log)"
        # HTTP requests through quench::net's fetch backend: a GET, a POST with its body echoed, a chunked body that
        # arrives over 0.75 s, a 404 and a cancel in the middle, against the paths of web_check.mjs's server.
        local net_log=build/web/check_net.log
        node tools/web_check.mjs --page examples/hello/hello.html --out build/web/check/net --timeout 120 -- \
            --window 320x180 --script /repo/examples/hello/scenarios/net_web.txt >"$net_log" 2>&1 || {
            tail -40 "$net_log"
            fail "web: quench::net (log: $net_log)"
        }
        grep -E "net: |net_web.txt: |web_check: ([0-9]+ requests|passed|[0-9]+ failed)" "$net_log"
        # The microphone's device path (getUserMedia, the AudioContext, the resampling to 16 kHz, the limit) with
        # Chrome's fake media device and fake prompt: no real input opens and nothing is shown.
        local mic_log=build/web/check_mic.log
        node tools/web_check.mjs --page examples/hello/hello.html --out build/web/check/mic --timeout 120 \
            --fake-microphone -- --window 320x180 --microphone device \
            --script /repo/examples/hello/scenarios/mic_web.txt >"$mic_log" 2>&1 || {
            tail -40 "$mic_log"
            fail "web: the microphone (log: $mic_log)"
        }
        grep -E "audio: microphone|mic_web.txt: |mic_take|web_check: (passed|[0-9]+ failed)" "$mic_log"
        # Check the full meshes against Metal. The simplified meshes have
        # different triangles after meshoptimizer on wasm and arm64.
        # The 1.5 px view keeps its own WebGPU reference and the same tolerances.
        node tools/web_check.mjs --page examples/demo/quench-demo.html --out build/web/check/demo \
            --golden tests/golden/metal/apple-m4-pro --compare build/release/tests/quench_image_compare \
            --reference tests/golden/webgpu/apple-m4-pro/demo_clusters.png -- \
            --window 960x540 --hdr-headroom 4 --script /repo/examples/demo/scenarios/batch.txt \
            >"$demo_log" 2>&1 || {
            grep -E "FAIL|ERROR: gpu|web_check:" "$demo_log" | tail -60
            fail "web: the demo (log: $demo_log)"
        }
        grep -E "scenario: [^ ]*batch.txt: |web_check: ([0-9]+ captures compared|passed|[0-9]+ failed)" "$demo_log"
        # Music on demand: the demo's three tracks in quench-demo.assets/ beside the page, named in the package's
        # list of deferred files and not among the package's own. On a fresh page a track goes from the server
        # through its download to playing; the one answered with 404 ends failed after its second try.
        local music_log=build/web/check_music.log track
        for track in intro orbital_echoes post_human_silence; do
            [[ -f build/web/examples/demo/quench-demo.assets/music/$track.mp3 ]] ||
                fail "web: the demo's track $track.mp3 is not beside its page"
            grep -qa " music/$track.mp3\$" build/web/examples/demo/quench-demo.data ||
                fail "web: the demo's package does not list $track.mp3 as a deferred file"
            ! grep -q "/assets/music/$track.mp3" build/web/examples/demo/quench-demo.js ||
                fail "web: the demo's track $track.mp3 is in its package"
        done
        node tools/web_check.mjs --page examples/demo/quench-demo.html --out build/web/check/music --timeout 300 \
            --not-found examples/demo/quench-demo.assets/music/post_human_silence.mp3 -- \
            --window 960x540 --script /repo/examples/demo/scenarios/music_web.txt >"$music_log" 2>&1 || {
            grep -E "FAIL|ERROR: gpu|assets: |web_check:" "$music_log" | tail -40
            fail "web: the demo's music on demand (log: $music_log)"
        }
        grep -q "web_check: 2 requests answered with 404" "$music_log" ||
            fail "web: the failed track was not tried twice (log: $music_log)"
        grep -E "assets: |music_web.txt: |web_check: ([0-9]+ requests|passed|[0-9]+ failed)" "$music_log"
        # The user files in IndexedDB: three loads of the demo in one browser profile. A run with --user-dir writes
        # its settings and leaves no database; a run in the default user directory starts without them (none left
        # behind) and writes them; the next load reads them back (settings_load.txt's expectations).
        local files_log=build/web/check_user_files.log
        local settings=(--window 640x360 --settings-file web_check_settings.json --script)
        node tools/web_check.mjs --page examples/demo/quench-demo.html --out build/web/check/user_files --timeout 300 \
            --system-user-dir --databases 0,1,1 -- \
            "${settings[@]}" /repo/examples/demo/scenarios/settings_save.txt --user-dir /user -- \
            "${settings[@]}" /repo/examples/demo/scenarios/settings_save.txt -- \
            "${settings[@]}" /repo/examples/demo/scenarios/settings_load.txt >"$files_log" 2>&1 || {
            grep -E "FAIL|user files|web_check:" "$files_log" | tail -40
            fail "web: the user files in IndexedDB (log: $files_log)"
        }
        grep -E "fs: user files|settings_(save|load).txt: |web_check: (after load|passed|[0-9]+ failed)" "$files_log"
        # As on a page a person opened (the canvas fills the page, frames at the display's rate, the sound output):
        # the start, a few seconds of frames without a WebGPU error and the end. The weather section reads the
        # rain's cover back every other frame.
        local screen_log=build/web/check_onscreen.log
        {
            node tools/web_check.mjs --page examples/hello/hello.html --out build/web/check/hello_onscreen \
                --timeout 120 --onscreen -- --quit-after 2 &&
                node tools/web_check.mjs --page examples/demo/quench-demo.html --out build/web/check/demo_onscreen \
                    --timeout 120 --onscreen -- --section weather --quit-after 4
        } >"$screen_log" 2>&1 || {
            tail -40 "$screen_log"
            fail "web: the pages on the screen's path (log: $screen_log)"
        }
        grep -E "audio: output|quit after|web_check: (passed|[0-9]+ failed)" "$screen_log"
        echo "web: $(elapsed "$t") s"
        ;;
    ios)
        local t booted=0
        t="$(now)"
        step "iOS: host-tools, ios-sim-release, ios-sim-tests (iOS Simulator, booted without its app window)"
        configure host-tools
        cmake --build --preset host-tools
        configure ios-sim-release
        cmake --build --preset ios-sim-release
        if ! xcrun simctl list devices booted | grep -q Booted; then
            xcrun simctl boot "iPhone 18 Pro Max"
            booted=1
        fi
        configure ios-sim-tests
        cmake --build --preset ios-sim-tests
        local status=0
        ctest --preset ios-sim-tests -j4 --output-on-failure || status=$?
        [[ $booted -eq 0 ]] || xcrun simctl shutdown "iPhone 18 Pro Max"
        [[ $status -eq 0 ]] || fail "ios-sim-tests"
        echo "ios: $(elapsed "$t") s"
        ;;
    xcode)
        # The Xcode generator refuses what Ninja accepts (a custom command's output shared by two targets, 0.10.0's
        # package): generating the project catches it without a build, a signing identity or the user's team.
        local t dir=build/ios-xcode-check status=0
        t="$(now)"
        step "ios-xcode: generate the Xcode project into $dir (no build, no signing, no team)"
        configure host-tools
        cmake --build --preset host-tools
        mkdir -p "$dir"
        cmake --preset ios-xcode -B "$dir" -DQUENCH_IOS_TEAM= >"$dir/configure.log" 2>&1 || status=$?
        if [[ $status -ne 0 ]]; then
            if grep -q "CMake Error" "$dir/configure.log"; then
                grep -A12 "CMake Error" "$dir/configure.log" | head -80 || true
            else
                tail -40 "$dir/configure.log"
            fi
            fail "ios-xcode generation (log: $dir/configure.log)"
        fi
        grep -E "^-- (Configuring|Generating) done" "$dir/configure.log" || true
        echo "xcode: $(elapsed "$t") s"
        ;;
    new-game)
        local t dir
        t="$(now)"
        step "new game from templates/game, built against this checkout and started once; the quench-game skill"
        check_game_skill
        dir="$(mktemp -d -t quench_new_game)"
        local status=0 copied=0
        python3 tools/new_game.py "Check Game" "$dir/check-game" || status=$?
        diff -r .agents/skills/quench-game "$dir/check-game/.agents/skills/quench-game" || copied=$?
        rm -rf "$dir"
        [[ $status -eq 0 ]] || fail "new_game.py"
        [[ $copied -eq 0 ]] || fail "the new game's copy of .agents/skills/quench-game"
        echo "new-game: $(elapsed "$t") s"
        ;;
    package)
        step "demo package (macOS)"
        # After the release step the demo's checks have passed on this build.
        if [[ " ${STEPS[*]} " == *" release "* ]]; then
            tools/package_demo.sh --no-checks
        else
            tools/package_demo.sh
        fi
        ;;
    *) fail "unknown step: $1 (skill, format, debug, release, asan, tsan, wasm, ios, xcode, new-game, package, web)" ;;
    esac
}

# Labels of the tests a changed file can affect; "shared" marks the foundations that need the full gate.
labels_for() {
    case "$1" in
    src/core/* | include/quench/core/* | tests/core/*) echo "core shared" ;;
    src/physics/WindDrag.cpp | include/quench/physics/WindDrag.h) echo "physics demo" ;;
    src/physics/* | include/quench/physics/* | tests/physics/*) echo "physics" ;;
    src/assets/* | include/quench/assets/* | tests/assets/*) echo "assets" ;;
    src/audio/WeatherAudio.cpp | include/quench/audio/WeatherAudio.h | tools/assets/make_weather_sounds.py)
        echo "audio demo"
        ;;
    src/audio/* | include/quench/audio/* | tests/audio/*) echo "audio" ;;
    src/animation/* | include/quench/animation/* | tests/animation/*) echo "animation" ;;
    src/navigation/* | include/quench/navigation/* | tests/navigation/*) echo "navigation" ;;
    src/weather/* | include/quench/weather/* | tests/weather/* | shaders/quench/WeatherField.h)
        echo "weather render demo"
        ;;
    src/particles/* | include/quench/particles/* | tests/particles/* | shaders/quench/ParticleField.h)
        echo "particles render demo"
        ;;
    src/water/* | include/quench/water/* | tests/water/* | shaders/quench/WaterField.h)
        echo "water render demo"
        ;;
    src/ecs/* | include/quench/ecs/* | tests/ecs/*) echo "ecs demo" ;;
    src/ui/* | include/quench/ui/*) echo "demo" ;;
    src/net/* | include/quench/net/* | tests/net/*) echo "net assistant" ;;
    src/assistant/* | include/quench/assistant/* | tests/assistant/* | examples/assistant_check/*) echo "assistant" ;;
    cmake/QuenchCook.cmake) echo "cook hello demo" ;;
    tools/cook/* | tests/cook/* | tests/CookCli.cmake | cmake/CookToolchain.cmake) echo "cook" ;;
    src/gpu/* | include/quench/gpu/* | tests/gpu/*) echo "gpu render shared" ;;
    src/app/* | include/quench/app/* | tests/app/* | tests/harness/*) echo "app hello demo shared" ;;
    src/render/* | include/quench/render/* | tests/render/* | shaders/*) echo "render demo" ;;
    examples/demo/* | tools/assets/* | tests/golden/*/demo_* | tests/DemoUserFiles.cmake) echo "demo" ;;
    examples/hello/* | tests/golden/*/hello*) echo "hello" ;;
    examples/squall/*) echo "squall" ;;
    tests/RunBatch.cmake | tests/CheckPart.cmake | tools/imagecompare/*) echo "hello demo" ;;
    CMakeLists.txt | CMakePresets.json | cmake/* | tests/CMakeLists.txt | tests/DiscoverTests.cmake | tools/shaderc/*)
        echo "shared"
        ;;
    *) echo "" ;;
    esac
}

quick() {
    local preset=release base=HEAD
    local -a given=()
    while [[ $# -gt 0 ]]; do
        case "$1" in
        --preset) preset="${2:?--preset NAME}"; shift ;;
        --base) base="${2:?--base REF}"; shift ;;
        -*) fail "unknown option: $1" ;;
        *) given+=("$1") ;;
        esac
        shift
    done

    local -a changed=()
    while IFS= read -r f; do [[ -n "$f" ]] && changed+=("$f"); done < <(
        git diff --name-only "$base" --
        git ls-files --others --exclude-standard
    )
    echo "changed files (against $base): ${#changed[@]}"

    local labels="" shared=0 cmake=0 f l
    for f in ${changed[@]+"${changed[@]}"}; do
        [[ $f == *CMakeLists.txt || $f == *.cmake || $f == CMakePresets.json || $f == cmake/* ]] && cmake=1
        for l in $(labels_for "$f"); do
            if [[ $l == shared ]]; then
                shared=1
            elif [[ " $labels " != *" $l "* ]]; then
                labels="$labels $l"
            fi
        done
    done
    if [[ ${#given[@]} -gt 0 ]]; then labels=" ${given[*]}"; fi

    step "format (changed files)"
    local -a sources=()
    for f in ${changed[@]+"${changed[@]}"}; do
        [[ -f "$f" && "$f" =~ \.(h|hpp|c|cpp|m|mm)$ ]] && sources+=("$f")
    done
    if [[ ${#sources[@]} -gt 0 ]]; then
        if command -v clang-format >/dev/null 2>&1; then
            clang-format --dry-run --Werror "${sources[@]}"
        else
            xcrun clang-format --dry-run --Werror "${sources[@]}"
        fi
        echo "${#sources[@]} files formatted"
    else
        echo "no C or C++ files changed"
    fi

    if [[ -z "$labels" ]]; then
        echo "no tests map to the changed files"
    else
        step "$preset: build"
        configure "$preset"
        cmake --build --preset "$preset"
        local regex
        regex="^($(echo $labels | tr ' ' '|'))\$"
        step "$preset: ctest -L '$regex' -LE '^vulkan\$'"
        ctest --preset "$preset" -L "$regex" -LE '^vulkan$' -j8 --output-on-failure
    fi
    if [[ $shared -eq 1 ]]; then
        echo
        echo "NOTE: the change touches a shared foundation (core, gpu, app or the build): run tools/check.sh full"
        echo "before committing it."
    elif [[ $cmake -eq 1 ]]; then
        echo
        echo "NOTE: the change touches CMake files: run tools/check.sh step xcode (it generates the ios-xcode project,"
        echo "which refuses some things Ninja accepts) before committing it."
    fi
    if [[ $shared -eq 0 && " $labels " =~ \ (physics|assets|audio|animation|navigation|weather|particles|water|ecs|net|assistant)\  ]]; then
        echo
        echo "NOTE: the change touches a headless module: run tools/check.sh step wasm (its tests as WebAssembly under"
        echo "Node.js) before committing it."
    fi
}

usage() { sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'; }
STEPS=()
case "${1:-}" in
-h | --help) usage; exit 0 ;;
quick) shift; quick "$@" ;;
full | release)
    [[ $# -eq 1 ]] || fail "$1 takes no arguments"
    STEPS=(skill format debug release asan tsan wasm ios xcode new-game)
    [[ $1 == full ]] || STEPS+=(package)
    ;;
step)
    shift
    [[ $# -gt 0 ]] || fail "step: name at least one step"
    STEPS=("$@")
    ;;
*) usage >&2; exit 2 ;;
esac
for s in ${STEPS[@]+"${STEPS[@]}"}; do run_step "$s"; done
echo
echo "passed: $(elapsed "$START") s"
