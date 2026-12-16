/**
 * Browser runtime tests using a minimal fake DOM and Node's test runner.
 */

import assert from "node:assert/strict";
import { after, test } from "node:test";
import { pathToFileURL } from "node:url";
import { resolve } from "node:path";

class FakeEventTarget {
    constructor() {
        this.listeners = new Map();
    }

    addEventListener(type, handler, options = {}) {
        const opts = typeof options === "object" && options !== null ? options : {};
        if (opts.signal?.aborted) {
            return;
        }
        const entry = { handler };
        const list = this.listeners.get(type) ?? [];
        list.push(entry);
        this.listeners.set(type, list);
        if (opts.signal) {
            opts.signal.addEventListener("abort", () => {
                this.removeEventListener(type, handler);
            }, { once: true });
        }
    }

    removeEventListener(type, handler) {
        const list = this.listeners.get(type);
        if (!list) {
            return;
        }
        const index = list.findIndex(entry => entry.handler === handler);
        if (index >= 0) {
            list.splice(index, 1);
        }
        if (list.length === 0) {
            this.listeners.delete(type);
        }
    }

    dispatchEvent(event) {
        event.target ??= this;
        const list = [...(this.listeners.get(event.type) ?? [])];
        for (const entry of list) {
            entry.handler.call(this, event);
        }
        return event;
    }
}

class FakeCanvas extends FakeEventTarget {
    constructor(id, cssWidth = 100, cssHeight = 50) {
        super();
        this.id = id;
        this.tagName = "CANVAS";
        this.style = {};
        this.width = 0;
        this.height = 0;
        this.tabIndex = 0;
        this.cssWidth = cssWidth;
        this.cssHeight = cssHeight;
        this.focused = false;
        this.captured = new Set();
        this.transferred = false;
    }

    focus() {
        this.focused = true;
    }

    getBoundingClientRect() {
        return {
            left: 10,
            top: 5,
            width: this.cssWidth,
            height: this.cssHeight
        };
    }

    setPointerCapture(pointerId) {
        this.captured.add(pointerId);
    }

    releasePointerCapture(pointerId) {
        this.captured.delete(pointerId);
    }

    transferControlToOffscreen() {
        if (this.transferred) {
            throw new Error("canvas has already been transferred");
        }
        this.transferred = true;
        return { width: 0, height: 0 };
    }
}

class FakeElement {
    constructor() {
        this.style = {};
        this.textContent = "";
    }
}

const elements = new Map();

function addCanvas(id, width = 100, height = 50) {
    const canvas = new FakeCanvas(id, width, height);
    elements.set(id, canvas);
    elements.set(`${id}-status`, new FakeElement());
    return canvas;
}

function statusText(id) {
    return elements.get(`${id}-status`)?.textContent;
}

globalThis.document = {
    getElementById: id => elements.get(id) ?? null
};
globalThis.devicePixelRatio = 2;

function pointerEvent(type, overrides = {}) {
    return {
        type,
        clientX: 0,
        clientY: 0,
        button: 0,
        buttons: 0,
        pointerId: 1,
        ctrlKey: false,
        shiftKey: false,
        altKey: false,
        metaKey: false,
        defaultPrevented: false,
        propagationStopped: false,
        preventDefault() {
            this.defaultPrevented = true;
        },
        stopPropagation() {
            this.propagationStopped = true;
        },
        ...overrides
    };
}

function keyboardEvent(type, overrides = {}) {
    return {
        type,
        key: "",
        code: "",
        keyCode: 0,
        charCode: 0,
        repeat: false,
        ctrlKey: false,
        shiftKey: false,
        altKey: false,
        metaKey: false,
        defaultPrevented: false,
        propagationStopped: false,
        preventDefault() {
            this.defaultPrevented = true;
        },
        stopPropagation() {
            this.propagationStopped = true;
        },
        ...overrides
    };
}

const delay = milliseconds => new Promise(resolve => setTimeout(resolve, milliseconds));

async function withSilencedErrors(callback) {
    const original = console.error;
    console.error = () => {};
    try {
        return await callback();
    } finally {
        console.error = original;
    }
}

async function waitFor(predicate, timeout = 2000) {
    const start = Date.now();
    while (!predicate()) {
        if (Date.now() - start > timeout) {
            throw new Error("timed out waiting for condition");
        }
        await delay(5);
    }
}

const runtimePath = resolve(
    process.env.CANVAS_HOST_JS ??
        new URL("../build/canvas-host.js", import.meta.url).pathname
);
await import(pathToFileURL(runtimePath).href);

const CanvasHost = globalThis.CanvasHost;
assert.ok(CanvasHost, "canvas-host runtime did not install globalThis.CanvasHost");

after(async () => {
    for (const id of CanvasHost.list()) {
        try {
            CanvasHost.stop(id);
        } catch (error) {
            // The instance may already be closing.
        }
    }
    await delay(25);
});

test("worker attach stores the canvas and normalizes pointer events", async () => {
    const id = "worker-events";
    const canvas = addCanvas(id);
    let stored;

    globalThis.storeAsGlobal = async (value, name) => {
        stored = { value, name };
        globalThis[name] = value;
    };

    const status = new BroadcastChannel("canvas-host-status");
    const readyPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("ready was not posted")), 2000);
        status.onmessage = event => {
            if (event.data?.target === id && event.data?.type === "ready") {
                clearTimeout(timer);
                resolve(event.data);
            }
        };
        status.start?.();
    });

    const events = new BroadcastChannel("canvas-host-events");
    const eventPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("event was not posted")), 2000);
        events.onmessage = event => {
            if (event.data?.target === id) {
                clearTimeout(timer);
                resolve(event.data);
            }
        };
    });

    await CanvasHost.attach({
        mode: "worker",
        id,
        globalName: "__test_worker_canvas",
        width: 100,
        height: 50,
        hidpi: true,
        statusText: "Worker ready"
    });

    const ready = await readyPromise;
    assert.equal(ready.width, 200);
    assert.equal(ready.height, 100);
    assert.equal(ready.dpr, 2);
    status.close();

    assert.equal(stored.name, "__test_worker_canvas");
    assert.equal(stored.value.width, 200);
    assert.equal(stored.value.height, 100);
    assert.equal(globalThis.__test_worker_canvas, stored.value);
    assert.equal(statusText(id), "Worker ready");

    canvas.dispatchEvent(pointerEvent("pointerdown", {
        clientX: 30,
        clientY: 20,
        button: 0,
        buttons: 1,
        pointerId: 7
    }));

    const data = await eventPromise;
    assert.equal(data.type, "pointerdown");
    assert.equal(data.x, 20);
    assert.equal(data.y, 15);
    assert.equal(data.deviceX, 40);
    assert.equal(data.deviceY, 30);
    assert.equal(data.cssWidth, 100);
    assert.equal(data.cssHeight, 50);
    assert.equal(data.pixelWidth, 200);
    assert.equal(data.pixelHeight, 100);
    assert.equal(data.dpr, 2);
    assert.equal(data.pointerId, 7);

    canvas.dispatchEvent(pointerEvent("pointercancel", { pointerId: 7 }));
    assert.equal(canvas.captured.size, 0);

    events.close();
    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});

test("worker resize updates the displayed size and pointer coordinates", async () => {
    const id = "worker-resize";
    const canvas = addCanvas(id);
    globalThis.storeAsGlobal = async (value, name) => { globalThis[name] = value; };
    await CanvasHost.attach({
        mode: "worker", id, globalName: "__test_resize_canvas", width: 100, height: 50
    });

    const control = new BroadcastChannel("canvas-host-control");
    const events = new BroadcastChannel("canvas-host-events");
    control.postMessage({ type: "resize", target: id, width: 321, height: 181, dpr: 2 });
    await waitFor(() => canvas.style.width === "160.5px" && canvas.style.height === "90.5px");
    canvas.cssWidth = 160.5;
    canvas.cssHeight = 90.5;

    const eventPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("pointer event was not posted")), 2000);
        events.onmessage = event => {
            if (event.data?.target === id && event.data?.type === "pointermove") {
                clearTimeout(timer);
                resolve(event.data);
            }
        };
    });
    canvas.dispatchEvent(pointerEvent("pointermove", { clientX: 90.25, clientY: 50.25 }));
    const event = await eventPromise;
    assert.deepEqual(
        [event.deviceX, event.deviceY, event.pixelWidth, event.pixelHeight, event.dpr],
        [160.5, 90.5, 321, 181, 2]
    );

    control.close();
    events.close();
    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});

test("direct controls transfer an owner-specific port or fall back to broadcasts", async () => {
    const saved = globalThis.storeAsGlobal;
    for (const supported of [true, false]) {
        const id = `port-${supported}`;
        addCanvas(id);
        const { port1, port2 } = new MessageChannel();
        const status = new BroadcastChannel(`canvas-host-status-${id}`);
        const control = new BroadcastChannel(`canvas-host-control-${id}`);
        let kernelPort;
        let received;
        const ready = new Promise(resolve => {
            status.onmessage = ({ data }) => {
                if (data.type === "ready") resolve(data);
            };
        });
        globalThis.storeAsGlobal = async (value, key) => {
            if (!supported) throw new Error("unsupported transfer");
            assert.equal(key, `__canvas_host_direct_${id}`);
            kernelPort = structuredClone(value, { transfer: [value] });
        };
        globalThis.__port_factory = () => ({
            directControl: { type: "plot", port: port1, recycle: true, limits: { poolBuffers: 0 } },
            handleCanvasMessage(message) { received = message; }
        });
        try {
            await CanvasHost.attach({ mode: "main", id, owner: id, width: 10, height: 10,
                                      factory: "__port_factory" });
            const statusMessage = await ready;
            assert.equal(statusMessage.directType, supported ? "plot" : undefined);
            assert.equal(statusMessage.recycle, supported);
            assert.deepEqual(statusMessage.limits, supported ? { poolBuffers: 0 } : undefined);
            port2.onmessage = ({ data }) => { received = data; };
            const data = new Uint8Array([0, 255, 0]);
            if (supported) {
                kernelPort.postMessage({ type: "plot", data }, [data.buffer]);
                assert.equal(data.byteLength, 0);
            } else {
                control.postMessage({ type: "plot", data });
            }
            await waitFor(() => received !== undefined);
            assert.deepEqual([...received.data], [0, 255, 0]);
        } finally {
            CanvasHost.stop(id);
            kernelPort?.close();
            port2.close();
            status.close();
            control.close();
            globalThis.storeAsGlobal = saved;
            delete globalThis.__port_factory;
        }
    }
});

test("main attach resolves nested start args and stops the app", async () => {
    const id = "main-args";
    addCanvas(id);

    let started;
    let stopped = false;
    globalThis.__test_factory = options => ({
        options,
        start(...args) {
            started = args;
        },
        stop() {
            stopped = true;
        },
        handleCanvasMessage() {}
    });

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 320,
        height: 200,
        hidpi: false,
        factory: "__test_factory",
        start: "start",
        startArgs: ["${canvasId}", { size: "${width}x${height}" }],
        startArgTypes: ["string", "object"],
        appGlobal: "__test_app",
        options: { theme: "dark", width: 999 },
        statusText: "App ready"
    });

    assert.deepEqual(started, [id, { size: "320x200" }]);
    assert.equal(globalThis.__test_app, CanvasHost.get(id).app);
    assert.equal(CanvasHost.get(id).app.options.width, 320);
    assert.equal(CanvasHost.get(id).app.options.theme, "dark");
    assert.equal(statusText(id), "App ready");

    CanvasHost.stop(id);
    await waitFor(() => stopped && CanvasHost.get(id) === undefined);
    assert.equal(globalThis.__test_app, undefined);
});

test("reattaching stops the previous app and removes old listeners", async () => {
    const id = "main-reattach";
    const canvas = addCanvas(id);
    let stops = 0;

    globalThis.__test_factory = () => ({
        stop() {
            stops += 1;
        }
    });

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        appGlobal: "__test_reattach_a"
    });
    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        appGlobal: "__test_reattach_b"
    });

    assert.equal(stops, 1);
    assert.equal(globalThis.__test_reattach_a, undefined);
    assert.doesNotThrow(() => canvas.dispatchEvent(pointerEvent("pointermove")));

    CanvasHost.stop(id);
    await waitFor(() => stops === 2 && CanvasHost.get(id) === undefined);
});

test("stopping during attach cancels the pending app", async () => {
    await withSilencedErrors(async () => {
        const id = "main-cancel";
        addCanvas(id);
        let resolveFactory;
        let stopped = false;

        globalThis.__test_factory = () => new Promise(resolve => {
            resolveFactory = resolve;
        });

        const attaching = CanvasHost.attach({
            mode: "main",
            id,
            width: 100,
            height: 50,
            factory: "__test_factory",
            appGlobal: "__test_cancel"
        });

        await waitFor(() => typeof resolveFactory === "function");
        CanvasHost.stop(id);
        await waitFor(() => CanvasHost.get(id) === undefined);

        resolveFactory({
            stop() {
                stopped = true;
            }
        });

        await assert.rejects(attaching, /cancelled/);
        assert.equal(stopped, true);
    });
});

test("worker canvases reject duplicate global names", async () => {
    const first = "duplicate-global-a";
    const second = "duplicate-global-b";
    addCanvas(first);
    addCanvas(second);
    globalThis.storeAsGlobal = async (value, name) => {
        globalThis[name] = value;
    };

    await CanvasHost.attach({
        mode: "worker",
        id: first,
        globalName: "__duplicate_global",
        width: 10,
        height: 10
    });

    await assert.rejects(
        CanvasHost.attach({
            mode: "worker",
            id: second,
            globalName: "__duplicate_global",
            width: 10,
            height: 10
        }),
        /already in use/
    );

    CanvasHost.stop(first);
    await waitFor(() => CanvasHost.get(first) === undefined);
});

test("main attach rejects a factory that returns no app", async () => {
    await withSilencedErrors(async () => {
        const id = "main-null-app";
        addCanvas(id);
        globalThis.__test_factory = () => null;

        await assert.rejects(
            CanvasHost.attach({
                mode: "main",
                id,
                width: 10,
                height: 10,
                factory: "__test_factory"
            }),
            /must return an object/
        );
        assert.equal(CanvasHost.get(id), undefined);
    });
});

test("attach validates configuration and reports failures", async () => {
    await withSilencedErrors(async () => {
    await assert.rejects(
        CanvasHost.attach({ mode: "worker", id: "", width: 1, height: 1 }),
        /canvas id/
    );
    await assert.rejects(
        CanvasHost.attach({ mode: "worker", id: "bad-width", width: 0, height: 1 }),
        /width/
    );
    await assert.rejects(
        CanvasHost.attach({ mode: "worker", id: "missing-canvas", width: 1, height: 1, globalName: "g" }),
        /not found/
    );
    await assert.rejects(
        CanvasHost.attach({ mode: "main", id: "missing-factory", width: 1, height: 1 }),
        /factory/
    );
    await assert.rejects(
        CanvasHost.attach({
            mode: "main",
            id: "reserved-global",
            width: 1,
            height: 1,
            factory: "__test_factory",
            appGlobal: "__proto__"
        }),
        /appGlobal/
    );
    await assert.rejects(
        CanvasHost.attach({
            mode: "main",
            id: "missing-types",
            width: 1,
            height: 1,
            factory: "__test_factory",
            start: "start",
            startArgs: ["x"]
        }),
        /startArgTypes/
    );
    await assert.rejects(
        CanvasHost.attach({
            mode: "worker",
            id: "reserved-worker-global",
            width: 1,
            height: 1,
            globalName: "CanvasHost"
        }),
        /globalName/
    );

    const id = "no-store";
    addCanvas(id);
    const saved = globalThis.storeAsGlobal;
    delete globalThis.storeAsGlobal;
    await assert.rejects(
        CanvasHost.attach({ mode: "worker", id, width: 1, height: 1, globalName: "__no_store" }),
        /storeAsGlobal/
    );
    globalThis.storeAsGlobal = saved;
    assert.equal(CanvasHost.get(id), undefined);
    assert.match(statusText(id), /Canvas failed/);
    });
});

test("control messages are delivered directly and queued before start", async () => {
    const id = "control";
    addCanvas(id);
    let resolveFactory;
    const messages = [];

    globalThis.__test_factory = () => new Promise(resolve => {
        resolveFactory = () => resolve({
            handleCanvasMessage(message) {
                messages.push(message);
            }
        });
    });

    const attaching = CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    await waitFor(() => typeof resolveFactory === "function");
    CanvasHost.send(id, { type: "early" });
    resolveFactory();
    await attaching;

    CanvasHost.send(id, { type: "late" });
    await waitFor(() => messages.length === 2);
    assert.equal(messages[0].type, "early");
    assert.equal(messages[1].type, "late");

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});

test("keyboard handling leaves Tab available for focus navigation", async () => {
    const id = "keyboard";
    const canvas = addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    const tab = keyboardEvent("keydown", { key: "Tab", code: "Tab" });
    canvas.dispatchEvent(tab);
    assert.equal(tab.defaultPrevented, false);
    assert.equal(tab.propagationStopped, true);

    const arrow = keyboardEvent("keydown", { key: "ArrowLeft", code: "ArrowLeft" });
    canvas.dispatchEvent(arrow);
    assert.equal(arrow.defaultPrevented, true);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});

test("worker status messages update the status line and stop with the instance", async () => {
    const id = "worker-status";
    addCanvas(id);

    globalThis.storeAsGlobal = async (value, name) => {
        globalThis[name] = value;
    };

    await CanvasHost.attach({
        mode: "worker",
        id,
        globalName: "__test_worker_status_canvas",
        width: 100,
        height: 50,
        statusText: "Transferred"
    });

    const status = new BroadcastChannel("canvas-host-status");
    status.postMessage({ target: id, type: "status", text: "Runner running" });
    await waitFor(() => statusText(id) === "Runner running");

    status.postMessage({ target: id, type: "error", message: "boom" });
    await waitFor(() => statusText(id) === "Canvas failed: boom");

    status.postMessage({ target: "someone-else", type: "status", text: "Wrong" });
    await delay(20);
    assert.equal(statusText(id), "Canvas failed: boom");

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);

    status.postMessage({ target: id, type: "status", text: "Late" });
    await delay(20);
    assert.notEqual(statusText(id), "Late");
    status.close();
});

test("main canvases route input to a MessagePort", async () => {
    const id = "main-event-port";
    addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    const channel = new MessageChannel();
    CanvasHost.setEventPort(id, channel.port1);
    const eventPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("port event was not delivered")), 2000);
        channel.port2.onmessage = event => {
            clearTimeout(timer);
            resolve(event.data);
        };
        channel.port2.start();
    });

    document.getElementById(id).dispatchEvent(pointerEvent("pointerdown", {
        clientX: 12,
        clientY: 8,
        pointerId: 5
    }));

    const data = await eventPromise;
    assert.equal(data.target, id);
    assert.equal(data.type, "pointerdown");
    assert.equal(data.pointerId, 5);
    assert.equal(data.cssWidth, 100);
    assert.equal(data.pixelWidth, 200);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
    channel.port2.close();
});

test("canvas metrics update input normalization after transfer", async () => {
    const id = "main-metrics";
    addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    const status = new BroadcastChannel("canvas-host-status");
    const metricsPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("metrics were not posted")), 2000);
        status.onmessage = event => {
            if (event.data?.target === id && event.data?.type === "metrics") {
                clearTimeout(timer);
                resolve(event.data);
            }
        };
        status.start?.();
    });

    CanvasHost.setCanvasMetrics(id, 300, 200, 3);
    const metrics = await metricsPromise;
    assert.equal(metrics.width, 300);
    assert.equal(metrics.height, 200);
    assert.equal(metrics.dpr, 3);
    status.close();

    const channel = new MessageChannel();
    CanvasHost.setEventPort(id, channel.port1);
    const eventPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("metrics event was not delivered")), 2000);
        channel.port2.onmessage = event => {
            clearTimeout(timer);
            resolve(event.data);
        };
        channel.port2.start();
    });

    document.getElementById(id).dispatchEvent(pointerEvent("pointermove", {
        clientX: 20,
        clientY: 10
    }));

    const data = await eventPromise;
    assert.equal(data.pixelWidth, 300);
    assert.equal(data.pixelHeight, 200);
    assert.equal(data.dpr, 3);
    assert.equal(data.deviceX, 30);
    assert.equal(data.deviceY, 20);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
    channel.port2.close();
});

test("stop messages from a superseded kernel canvas are ignored", async () => {
    const id = "owner-stop";
    addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        owner: "new-owner"
    });

    // A superseded kernel canvas that reuses the id would broadcast on its own
    // owner-scoped channel; the owner field also guards a message delivered on
    // the live channel.
    const control = new BroadcastChannel("canvas-host-control-new-owner");
    control.postMessage({ target: id, type: "stop", owner: "old-owner" });
    await delay(20);
    assert.ok(CanvasHost.get(id));

    control.postMessage({ target: id, type: "stop", owner: "new-owner" });
    await waitFor(() => CanvasHost.get(id) === undefined);
    control.close();
});

test("owners isolate the broadcast channels", async () => {
    const first = "owner-a";
    const second = "owner-b";
    addCanvas(first);
    addCanvas(second);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id: first,
        width: 100,
        height: 50,
        factory: "__test_factory",
        owner: "o-a"
    });
    await CanvasHost.attach({
        mode: "main",
        id: second,
        width: 100,
        height: 50,
        factory: "__test_factory",
        owner: "o-b"
    });

    const a = CanvasHost.get(first);
    const b = CanvasHost.get(second);
    assert.equal(a.events.name, "canvas-host-events-o-a");
    assert.equal(a.status.name, "canvas-host-status-o-a");
    assert.equal(a.control.name, "canvas-host-control-o-a");
    assert.equal(b.events.name, "canvas-host-events-o-b");
    assert.equal(b.status.name, "canvas-host-status-o-b");
    assert.equal(b.control.name, "canvas-host-control-o-b");

    CanvasHost.stop(first);
    CanvasHost.stop(second);
    await waitFor(() => CanvasHost.get(first) === undefined && CanvasHost.get(second) === undefined);
});

test("main control messages wait until start finishes", async () => {
    const id = "control-start";
    addCanvas(id);
    let releaseStart;
    const messages = [];

    globalThis.__test_factory = () => ({
        start() {
            return new Promise(resolve => {
                releaseStart = resolve;
            });
        },
        handleCanvasMessage(message) {
            messages.push(message.type);
        }
    });

    const attaching = CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        start: "start"
    });

    await waitFor(() => typeof releaseStart === "function");
    CanvasHost.send(id, { type: "during-start" });
    await delay(20);
    assert.deepEqual(messages, []);

    releaseStart();
    await attaching;
    await waitFor(() => messages.length === 1);
    assert.deepEqual(messages, ["during-start"]);
    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});

test("replacing a pending attach cancels it without reporting an error", async () => {
    await withSilencedErrors(async () => {
        const id = "replace-pending";
        addCanvas(id);
        const errors = [];
        const status = new BroadcastChannel("canvas-host-status");
        status.onmessage = event => {
            if (event.data?.target === id && event.data?.type === "error") {
                errors.push(event.data);
            }
        };
        status.start?.();

        let resolveFirst;
        globalThis.__test_factory_pending = () => new Promise(resolve => {
            resolveFirst = resolve;
        });
        globalThis.__test_factory = () => ({});

        const first = CanvasHost.attach({
            mode: "main",
            id,
            width: 100,
            height: 50,
            factory: "__test_factory_pending",
            appGlobal: "__test_pending_a"
        });

        await waitFor(() => typeof resolveFirst === "function");
        await CanvasHost.attach({
            mode: "main",
            id,
            width: 100,
            height: 50,
            factory: "__test_factory",
            appGlobal: "__test_pending_b",
            statusText: "Second ready"
        });

        resolveFirst({});
        await assert.rejects(first, /cancelled/);
        await delay(20);
        assert.deepEqual(errors, []);
        assert.equal(statusText(id), "Second ready");

        status.close();
        CanvasHost.stop(id);
        await waitFor(() => CanvasHost.get(id) === undefined);
    });
});

test("CanvasHost.send always targets the named canvas", async () => {
    const id = "send-target";
    addCanvas(id);
    const messages = [];
    globalThis.__test_factory = () => ({
        handleCanvasMessage(message) {
            messages.push(message);
        }
    });

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    CanvasHost.send(id, { type: "x", target: "other" });
    await waitFor(() => messages.length === 1);
    assert.equal(messages[0].target, id);
    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});

test("concurrent attaches with one id keep a single instance", async () => {
    const id = "concurrent";
    const canvas = addCanvas(id);
    let stops = 0;
    const errors = [];
    const status = new BroadcastChannel("canvas-host-status");
    status.onmessage = event => {
        if (event.data?.target === id && event.data?.type === "error") {
            errors.push(event.data);
        }
    };
    status.start?.();

    globalThis.__test_factory_slowstop = () => ({
        stop: () => delay(10).then(() => {
            stops += 1;
        })
    });
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory_slowstop"
    });

    const a = CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        appGlobal: "__test_conc_a"
    });
    const b = CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        appGlobal: "__test_conc_b"
    });

    // Attach the rejection handler before awaiting, so A's rejection is never
    // an unhandled one while B is still attaching.
    const aRejected = assert.rejects(a, /cancelled/);
    await b;
    await aRejected;
    assert.equal(CanvasHost.list().filter(x => x === id).length, 1);
    assert.equal((canvas.listeners.get("pointerdown") ?? []).length, 1);
    assert.equal(stops, 1);
    assert.doesNotMatch(statusText(id), /Canvas failed/);
    assert.deepEqual(errors, []);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
    status.close();
});

test("stop during start stops the app once", async () => {
    const id = "stop-during-start";
    addCanvas(id);
    let releaseStart;
    let stops = 0;

    globalThis.__test_factory = () => ({
        start() {
            return new Promise(resolve => {
                releaseStart = resolve;
            });
        },
        stop() {
            stops += 1;
        }
    });

    const attaching = CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory",
        start: "start"
    });

    await waitFor(() => typeof releaseStart === "function");
    CanvasHost.stop(id);
    releaseStart();

    await assert.rejects(attaching, /cancelled/);
    await waitFor(() => CanvasHost.get(id) === undefined);
    assert.equal(stops, 1);
});

test("overlapping stops stop the app once", async () => {
    const id = "double-stop";
    addCanvas(id);
    let stops = 0;

    globalThis.__test_factory = () => ({
        stop: () => delay(10).then(() => {
            stops += 1;
        })
    });

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    CanvasHost.send(id, { type: "stop" });
    assert.throws(() => CanvasHost.send(id, { type: "stop" }), /unknown canvas/);
    await waitFor(() => stops === 1);
    await delay(20);
    assert.equal(stops, 1);
});

test("attach to a missing canvas reports the error to the kernel", async () => {
    await withSilencedErrors(async () => {
        const id = "missing-element-reported";
        const errors = [];
        const status = new BroadcastChannel("canvas-host-status-o-x");
        status.onmessage = event => {
            if (event.data?.type === "error") {
                errors.push(event.data);
            }
        };
        status.start?.();

        await assert.rejects(
            CanvasHost.attach({ mode: "main", id, width: 10, height: 10, factory: "f", owner: "o-x" }),
            /not found/
        );
        await waitFor(() => errors.length === 1);
        assert.equal(errors[0].target, id);
        assert.match(errors[0].message, /not found/);
        status.close();
    });
});

test("non-object control messages are ignored", async () => {
    const id = "non-object-control";
    addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    const control = new BroadcastChannel("canvas-host-control");
    control.postMessage("stop");
    await delay(20);
    assert.ok(CanvasHost.get(id));

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
    control.close();
});

test("a failing queued message does not abort attach", async () => {
    await withSilencedErrors(async () => {
        const id = "queued-failure";
        addCanvas(id);
        let resolveFactory;
        let handled = 0;
        const errors = [];
        const status = new BroadcastChannel("canvas-host-status");
        status.onmessage = event => {
            if (event.data?.target === id && event.data?.type === "error") {
                errors.push(event.data);
            }
        };
        status.start?.();

        globalThis.__test_factory = () => new Promise(resolve => {
            resolveFactory = () => resolve({
                handleCanvasMessage() {
                    handled += 1;
                    throw new Error("handler exploded");
                }
            });
        });

        const attaching = CanvasHost.attach({
            mode: "main",
            id,
            width: 100,
            height: 50,
            factory: "__test_factory"
        });

        await waitFor(() => typeof resolveFactory === "function");
        CanvasHost.send(id, { type: "bad" });
        resolveFactory();

        await attaching;
        assert.equal(handled, 1);
        assert.equal(CanvasHost.get(id).started, true);
        await waitFor(() => errors.length === 1);
        assert.match(errors[0].message, /handler exploded/);

        CanvasHost.stop(id);
        await waitFor(() => CanvasHost.get(id) === undefined);
        status.close();
    });
});

test("missing control handler fails the attach", async () => {
    await withSilencedErrors(async () => {
        const id = "missing-control-handler";
        addCanvas(id);
        globalThis.__test_factory = () => ({});

        await assert.rejects(
            CanvasHost.attach({
                mode: "main",
                id,
                width: 100,
                height: 50,
                factory: "__test_factory",
                controlHandler: "__nope"
            }),
            /control handler not found/
        );
        assert.equal(CanvasHost.get(id), undefined);
    });
});

test("events report the dpr from setCanvasMetrics", async () => {
    const id = "event-dpr";
    addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    const channel = new MessageChannel();
    CanvasHost.setEventPort(id, channel.port1);
    const eventPromise = new Promise((resolve, reject) => {
        const timer = setTimeout(() => reject(new Error("event was not delivered")), 2000);
        channel.port2.onmessage = event => {
            clearTimeout(timer);
            resolve(event.data);
        };
        channel.port2.start();
    });

    CanvasHost.setCanvasMetrics(id, 300, 200, 2);
    document.getElementById(id).dispatchEvent(pointerEvent("pointermove", {
        clientX: 20,
        clientY: 10
    }));

    const data = await eventPromise;
    assert.equal(data.dpr, 2);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
    channel.port2.close();
});

test("wheel, keypress, and focus payloads keep their fields", async () => {
    const id = "payload-shape";
    const canvas = addCanvas(id);
    globalThis.__test_factory = () => ({});

    await CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });

    const channel = new MessageChannel();
    CanvasHost.setEventPort(id, channel.port1);
    const received = [];
    channel.port2.onmessage = event => received.push(event.data);
    channel.port2.start();

    canvas.dispatchEvent(pointerEvent("wheel", {
        clientX: 20,
        clientY: 10,
        deltaX: 1.5,
        deltaY: -2.5,
        deltaMode: 1,
        ctrlKey: true
    }));
    canvas.dispatchEvent(keyboardEvent("keypress", {
        key: "a",
        code: "KeyA",
        keyCode: 97,
        charCode: 97,
        shiftKey: true
    }));
    canvas.dispatchEvent({ type: "focus" });

    await waitFor(() => received.length === 3);
    const [wheel, keypress, focus] = received;
    assert.deepEqual(
        [wheel.type, wheel.dx, wheel.dy, wheel.deltaMode, wheel.ctrl, wheel.x, wheel.deviceX],
        ["wheel", 1.5, -2.5, 1, true, 10, 20]
    );
    assert.deepEqual(
        [keypress.type, keypress.key, keypress.code, keypress.keyCode, keypress.charCode,
         keypress.shift, keypress.repeat],
        ["keypress", "a", "KeyA", 97, 97, true, false]
    );
    assert.deepEqual([focus.type, focus.target], ["focus", id]);
    assert.ok(focus.eventTime > 0);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
    channel.port2.close();
});

test("messages queued by a draining handler run before start completes", async () => {
    const id = "queued-during-drain";
    addCanvas(id);
    let resolveFactory;
    const seen = [];

    globalThis.__test_factory = () => new Promise(resolve => {
        resolveFactory = () => resolve({
            handleCanvasMessage(message) {
                seen.push(message.type);
                if (message.type === "first") {
                    CanvasHost.send(id, { type: "chained" });
                }
            }
        });
    });

    const attaching = CanvasHost.attach({
        mode: "main",
        id,
        width: 100,
        height: 50,
        factory: "__test_factory"
    });
    await waitFor(() => typeof resolveFactory === "function");
    CanvasHost.send(id, { type: "first" });
    resolveFactory();
    await attaching;

    assert.deepEqual(seen, ["first", "chained"]);
    assert.equal(CanvasHost.get(id).started, true);

    CanvasHost.stop(id);
    await waitFor(() => CanvasHost.get(id) === undefined);
});
