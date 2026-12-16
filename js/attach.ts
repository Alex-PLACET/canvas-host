/**
 * Configuration validation, worker/main attachment, and shared attach lifecycle.
 */

namespace CanvasHostRuntime {
    /**
     * Per-id attach attempt numbers. A newer attach wins by start order, so an
     * older still-running attach gives up instead of registering a stale canvas.
     */
    const attempts = new Map<string, number>();

    function ensureLatest(id: string, attempt: number): void {
        if (attempts.get(id) !== attempt) {
            throw new Error("canvas-host: attach cancelled");
        }
    }

    function validateConfig(config: CanvasHostConfig): void {
        const { id } = config;
        if (typeof id !== "string" || id.length === 0) {
            throw new Error("canvas-host: canvas id must not be empty");
        }
        if (config.mode !== "worker" && config.mode !== "main") {
            throw new Error(`unknown canvas-host mode: ${config.mode}`);
        }
        validateDimension(config.width, "width");
        validateDimension(config.height, "height");
        if (config.options !== undefined && !isRecord(config.options)) {
            throw new Error("canvas-host: options must be an object");
        }
        if (config.mode === "worker" && !config.globalName) {
            throw new Error("canvas-host: worker mode requires a globalName");
        }
        if (config.globalName) {
            validateGlobalName(config.globalName, "globalName");
        }
        if (config.appGlobal) {
            validateGlobalName(config.appGlobal, "appGlobal");
        }
        if (config.mode === "main" && !config.factory) {
            throw new Error("canvas-host: main-thread mode requires a factory name");
        }
        if (config.factory) {
            validateGlobalName(config.factory, "factory");
        }
        if (config.controlHandler) {
            validateGlobalName(config.controlHandler, "controlHandler");
        }
        if (config.onStart) {
            validateGlobalName(config.onStart, "onStart");
        }
        if (config.startArgTypes &&
            config.startArgTypes.length !== (config.startArgs?.length ?? 0)) {
            throw new Error("canvas-host: startArgs and startArgTypes must have the same length");
        }
        if (!config.startArgTypes &&
            (config.startArgs?.length ?? 0) > 0) {
            throw new Error("canvas-host: startArgs require startArgTypes");
        }
    }

    function ensureOpen(instance: CanvasHostInstance): void {
        if (instance.closed) {
            throw new Error("canvas-host: attach cancelled");
        }
    }

    async function attachWorker(
        instance: CanvasHostInstance,
        config: CanvasHostConfig,
        pixelWidth: number,
        pixelHeight: number,
        dpr: number
    ): Promise<CanvasHostHandle> {
        const { id, canvas } = instance;
        ensureOpen(instance);
        const globalName = config.globalName!;
        const storeAsGlobal = root.storeAsGlobal;
        if (typeof storeAsGlobal !== "function") {
            throw new Error(
                "worker mode requires globalThis.storeAsGlobal; " +
                "use JupyterLite/xeus-lite or switch to main-thread mode"
            );
        }
        if (typeof canvas.transferControlToOffscreen !== "function") {
            throw new Error(
                "worker mode requires HTMLCanvasElement.transferControlToOffscreen"
            );
        }
        const offscreen = canvas.transferControlToOffscreen();
        offscreen.width = pixelWidth;
        offscreen.height = pixelHeight;
        await storeAsGlobal(offscreen, globalName);
        ensureOpen(instance);
        markReady(instance, pixelWidth, pixelHeight, dpr,
                  config.statusText || "Canvas transferred to the kernel worker");
        return { id, mode: "worker" };
    }

    async function attachMain(
        instance: CanvasHostInstance,
        config: CanvasHostConfig,
        pixelWidth: number,
        pixelHeight: number,
        dpr: number
    ): Promise<CanvasHostHandle> {
        const { id, canvas } = instance;
        const { width, height } = config;
        const factoryName = config.factory!;
        if (config.script && typeof root[factoryName] === "undefined") {
            await loadScript(config.script);
            ensureOpen(instance);
        }
        const factory = root[factoryName];
        if (typeof factory !== "function") {
            throw new Error(`application factory not found: ${factoryName}`);
        }

        const info = { canvas, canvasId: id, width, height, dpr };
        const app = await (factory as AppFactory)({
            ...(config.options ?? {}),
            ...info
        });
        if (app === null || (typeof app !== "object" && typeof app !== "function")) {
            throw new Error("application factory must return an object");
        }
        if (instance.closed) {
            // The closer ran while the factory was pending, so it could not
            // stop this app itself.
            await app.stop?.();
            throw new Error("canvas-host: attach cancelled");
        }
        instance.app = app;
        instance.appGlobal = config.appGlobal || DEFAULT_APP_GLOBAL;
        setGlobal(instance.appGlobal, instance.app);

        if (config.controlHandler) {
            const handler = root[config.controlHandler];
            if (typeof handler !== "function") {
                throw new Error(`control handler not found: ${config.controlHandler}`);
            }
            instance.controlHandler = handler as ControlHandler;
        }

        if (config.start) {
            const args = (config.startArgs ?? []).map(value =>
                resolveArg(value, { canvasId: id, width, height, dpr })
            );
            if (typeof instance.app?.ccall === "function") {
                instance.app.ccall(
                    config.start,
                    config.startReturnType || "number",
                    config.startArgTypes ?? [],
                    args
                );
            } else {
                const start = instance.app?.[config.start];
                if (typeof start === "function") {
                    await (start as (...values: unknown[]) => unknown)(...args);
                } else {
                    throw new Error(`start function not found: ${config.start}`);
                }
            }
            ensureOpen(instance);
        }

        if (config.onStart) {
            const onStart = root[config.onStart];
            if (typeof onStart !== "function") {
                throw new Error(`start callback not found: ${config.onStart}`);
            }
            await (onStart as StartCallback)(instance.app, info);
            ensureOpen(instance);
        }

        // xeus transfers the port to the kernel. Publish readiness only after the
        // transfer, so a sender never switches routes midway through a replay.
        let directType: string | undefined;
        const direct = app.directControl;
        if (direct) {
            if (direct.limits) {
                for (const [name, value] of Object.entries(direct.limits)) {
                    const minimum = name === "poolBuffers" || name === "poolBytes" ? 0 : 1;
                    if (!Number.isSafeInteger(value) || value < minimum) {
                        throw new Error(`canvas-host: invalid direct control limit ${name}`);
                    }
                }
            }
            if (instance.owner && !instance.controlHandler && typeof root.storeAsGlobal === "function") {
                try {
                    await root.storeAsGlobal(direct.port, `__canvas_host_direct_${instance.owner}`);
                    directType = direct.type;
                } catch {
                    // Older hosts can transfer canvases but not ports.
                    direct.port.close();
                }
                ensureOpen(instance);
            } else {
                direct.port.close();
            }
        }

        // Drain by index to avoid shifting the remaining queue after each message.
        for (let index = 0; index < instance.pending.length; index += 1) {
            ensureOpen(instance);
            try {
                await handleControlMessage(instance, instance.pending[index]);
            } catch (error) {
                setError(instance, error);
            }
        }
        instance.pending.length = 0;

        ensureOpen(instance);
        instance.started = true;
        markReady(instance, pixelWidth, pixelHeight, dpr,
                  config.statusText || "Application running", directType);
        return { id, mode: "main" };
    }

    export async function attach(config: CanvasHostConfig): Promise<CanvasHostHandle> {
        const id = typeof config?.id === "string" ? config.id : "";
        let canvas: HTMLCanvasElement;
        try {
            validateConfig(config);
            const element = document.getElementById(id);
            if (!element || element.tagName?.toUpperCase() !== "CANVAS") {
                throw new Error(`canvas element not found: ${id}`);
            }
            canvas = element as HTMLCanvasElement;
        } catch (error) {
            reportError(id, error, config?.owner);
            throw error;
        }
        const attempt = (attempts.get(id) ?? 0) + 1;
        attempts.set(id, attempt);

        const dpr = config.hidpi === false
            ? 1
            : (root.devicePixelRatio || 1);
        const { width, height } = config;
        const pixelWidth = Math.round(width * dpr);
        const pixelHeight = Math.round(height * dpr);

        let instance: CanvasHostInstance | undefined;
        try {
            // Closing first claims the instance, so a concurrent attach cannot
            // stop the same application twice.
            for (let previous = instances.get(id); previous; previous = instances.get(id)) {
                ensureLatest(id, attempt);
                closeInstance(previous);
                try {
                    await previous.app?.stop?.();
                } catch (error) {
                    reportError(previous.id, error, previous.owner);
                }
            }
            ensureLatest(id, attempt);

            Object.assign(canvas.style, {
                width: `${width}px`,
                height: `${height}px`,
                maxWidth: "none"
            });
            canvas.width = pixelWidth;
            canvas.height = pixelHeight;
            canvas.tabIndex = 0;

            if (config.mode === "worker" && config.globalName) {
                for (const other of instances.values()) {
                    if (other.globalName === config.globalName) {
                        throw new Error(
                            `canvas-host: globalName already in use: ${config.globalName}`
                        );
                    }
                }
            }

            instance = {
                id,
                canvas,
                pixelWidth,
                pixelHeight,
                dpr,
                globalName: config.globalName,
                mode: config.mode,
                owner: config.owner,
                started: false,
                app: null,
                appGlobal: null,
                controlHandler: null,
                events: new BroadcastChannel(channelName(EVENT_CHANNEL, config.owner)),
                status: new BroadcastChannel(channelName(STATUS_CHANNEL, config.owner)),
                control: null,
                pending: [],
                abort: new AbortController(),
                closed: false
            };
            instances.set(id, instance);

            attachInput(instance);
            setupControl(instance);
            setStatus(id, config.statusText || "Canvas ready");

            if (config.mode === "worker") {
                return await attachWorker(instance, config, pixelWidth, pixelHeight, dpr);
            }
            return await attachMain(instance, config, pixelWidth, pixelHeight, dpr);
        } catch (error) {
            // Closed: the closer already stopped the app. Attempt changed: a
            // newer attach replaced this one.
            if (instance?.closed || attempts.get(id) !== attempt) {
                throw error;
            }
            if (instance) {
                closeInstance(instance);
                try {
                    await instance.app?.stop?.();
                } catch (ignored) {}
            }
            reportError(id, error, config.owner);
            throw error;
        }
    }
}
