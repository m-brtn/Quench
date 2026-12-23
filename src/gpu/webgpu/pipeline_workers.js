// Linked before the program of a web build (quench_add_game). Safari builds the pipelines of a device one after
// another on one thread, those of create...PipelineAsync too, so the first visit of a page with a hundred of them takes
// most of a minute. It keeps what Metal compiled for every device of the browser, though: here a few workers build each
// pipeline first, on devices of their own, and the page's device then finds it compiled. Other browsers build in
// parallel by themselves, and nothing here runs in them.
(function () {
    if (typeof GPUDevice === 'undefined' || typeof Worker === 'undefined' || !/^Apple/.test(navigator.vendor)) return;
    const device = GPUDevice.prototype;
    const described = new WeakMap(); // what a layout or a module was created from
    let modules = 0;

    function describe(method, what) {
        const create = device[method];
        device[method] = function (descriptor) {
            const made = create.call(this, descriptor);
            described.set(made, what(descriptor));
            return made;
        };
    }
    describe('createBindGroupLayout', (d) => ({ entries: d.entries }));
    describe('createPipelineLayout', (d) => Array.from(d.bindGroupLayouts, (layout) => described.get(layout)));
    describe('createShaderModule', (d) => ({ id: modules++, code: d.code }));

    // Runs in a worker, as source text. Every message is answered: a pipeline that fails here fails on the page's
    // device too, which reports it.
    function build() {
        const modules = {};
        let device;
        self.onmessage = async (event) => {
            const job = event.data;
            if (job.limits) {
                device = navigator.gpu.requestAdapter({ powerPreference: 'high-performance' }).then((adapter) =>
                    adapter.requestDevice({ requiredFeatures: job.features, requiredLimits: job.limits }));
                device.catch(() => {});
                return;
            }
            try {
                const d = await device;
                const descriptor = job.descriptor;
                descriptor.layout = d.createPipelineLayout({
                    bindGroupLayouts: descriptor.layout.map((layout) => d.createBindGroupLayout(layout))
                });
                for (const stage of ['vertex', 'fragment', 'compute']) {
                    if (!descriptor[stage]) continue;
                    const { id, code } = descriptor[stage].module;
                    descriptor[stage].module = modules[id] ||= d.createShaderModule({ code });
                }
                await d[job.method](descriptor);
            } catch (error) {
            }
            self.postMessage(0);
        };
    }

    const phone = /iPhone|iPad|iPod/.test(navigator.userAgent) || navigator.maxTouchPoints > 1;
    const size = phone ? 3 : Math.min(8, navigator.hardwareConcurrency || 4);
    const queue = [];
    let workers = null; // started with the first pipeline
    let closing = 0;

    function start(from) {
        const url = URL.createObjectURL(new Blob(['(' + build + ')()'], { type: 'text/javascript' }));
        const limits = {};
        for (const name in GPUSupportedLimits.prototype) limits[name] = from.limits[name];
        workers = Array.from({ length: size }, () => {
            const worker = new Worker(url);
            const entry = { worker, known: new Set(), done: null };
            worker.onmessage = () => { finished(entry); };
            worker.onerror = () => { finished(entry); };
            worker.postMessage({ features: Array.from(from.features), limits });
            return entry;
        });
    }
    function finished(entry) {
        const done = entry.done;
        entry.done = null;
        if (done) done();
        next();
    }
    function next() {
        for (const entry of workers) {
            if (!queue.length) break;
            if (entry.done) continue;
            const { method, descriptor, done } = queue.shift();
            const copy = Object.assign({}, descriptor, { layout: described.get(descriptor.layout) });
            for (const stage of ['vertex', 'fragment', 'compute']) {
                if (!descriptor[stage]) continue;
                const { id, code } = described.get(descriptor[stage].module);
                copy[stage] = Object.assign({}, descriptor[stage],
                                            { module: entry.known.has(id) ? { id } : { id, code } });
                entry.known.add(id);
            }
            entry.done = done;
            entry.worker.postMessage({ method, descriptor: copy });
        }
        // The workers serve a program's start. Later pipelines come one at a time, which they would not speed up.
        clearTimeout(closing);
        closing = setTimeout(() => {
            if (queue.length || workers.some((entry) => entry.done)) return;
            for (const entry of workers) entry.worker.terminate();
            workers = [];
        }, 15000);
    }
    for (const method of ['createRenderPipelineAsync', 'createComputePipelineAsync']) {
        const create = device[method];
        device[method] = function (descriptor) {
            try {
                if (!workers) start(this);
            } catch (error) { // a page whose policy allows no workers
                workers = [];
            }
            if (!workers.length) return create.call(this, descriptor);
            return new Promise((done) => {
                queue.push({ method, descriptor, done });
                next();
            }).then(() => create.call(this, descriptor));
        };
    }
})();
