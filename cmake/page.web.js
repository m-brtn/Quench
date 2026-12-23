// The page's side of a web build: the program's Module, its log for automated checks and what the page can show
// while it loads. quench_add_game() puts it in place of QUENCH_WEB_SCRIPT in the page, cmake/shell.web.html or a
// game's own (WEB_PAGE). The page says before it how that looks, every member optional (docs/app.md, "The loading
// screen"):
//   var quenchPage = {
//       pipelines: 120,                                 // about how many come before the first frame
//       loading: function (stage, done, total) {},      // 'download' (bytes), 'shaders' (pipelines), then 'start'
//       ready: function () {},                          // the first frame is there
//       stopped: function (reason, detail) {}           // 'webgpu', 'download', 'error', 'ended' (the exit code)
//   };
// quenchLog has the program's output and the browser's warnings and errors (WebGPU validation among them), and
// quenchExit the exit code at the end.
var quenchLog = [];
var Module = (function () {
    var page = window.quenchPage || {}, over = false, built = 0, expected = page.pipelines || 0;
    function keepLog(kind, text) {
        if (quenchLog.length < 20000) quenchLog.push(kind + ' ' + text);
    }
    ['warn', 'error'].forEach(function (kind) {
        var original = console[kind].bind(console);
        console[kind] = function () {
            keepLog(kind, Array.prototype.join.call(arguments, ' '));
            original.apply(null, arguments);
        };
    });
    function loading(stage, done, total) {
        if (!over && page.loading) page.loading(stage, done, total);
    }
    function stopped(reason, detail) {
        over = true;
        if (page.stopped) page.stopped(reason, detail);
    }
    var canvas = document.getElementById('canvas');
    canvas.addEventListener('pointerdown', function () { window.focus(); canvas.focus(); });
    window.addEventListener('error', function (event) { stopped('error', event.message); });
    if (!navigator.gpu) stopped('webgpu', '');
    return {
        canvas: canvas,
        arguments: location.search.length > 1 ? location.search.substring(1).split('&').map(decodeURIComponent) : [],
        print: function (text) { keepLog('out', text); console.log(text); },
        printErr: function (text) { keepLog('log', text); console.info(text); },
        // Emscripten reports a download as "Downloading data... (done/total)", steps of its own with small numbers,
        // and nothing left to do as ''.
        setStatus: function (text) {
            var part = text.match(/\((\d+(?:\.\d+)?)\/(\d+)\)/);
            if (part && +part[2] > 1e5) loading('download', +part[1], +part[2]);
            else if (!text && !built) loading('shaders', 0, expected);
        },
        // Called by the engine with the pipelines the browser has built and those it was asked for.
        quenchPipelines: function (done, asked) {
            if (done <= built) return;
            built = done;
            expected = Math.max(expected, asked);
            loading(built < expected ? 'shaders' : 'start', built, expected);
        },
        // Called by the engine after the first frame that the game does not hold back (App::setLoading).
        quenchReady: function () {
            if (over) return;
            over = true;
            keepLog('page', 'ready after ' + built + ' pipelines');
            if (page.ready) page.ready();
            canvas.focus();
        },
        quenchStopped: stopped,
        onAbort: function (what) { stopped('error', String(what)); },
        // The end of the program, called by quench_main (the runtime stays alive, so Emscripten's onExit is not).
        quenchEnded: function (code) {
            window.quenchExit = code;
            canvas.style.display = 'none';
            stopped('ended', code);
        }
    };
})();
