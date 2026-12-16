/**
 * Instance registry, status/error reporting, control messages, readiness, and cleanup.
 */

namespace CanvasHostRuntime {
    export const instances = new Map<string, CanvasHostInstance>();

    const statusElement = (id: string): HTMLElement | null =>
        document.getElementById(`${id}-status`);

    export function setStatus(id: string, text: string, isError = false): void {
        const element = statusElement(id);
        if (!element) {
            return;
        }
        element.textContent = text;
        element.style.color = isError ? ERROR_COLOR : STATUS_COLOR;
    }

    export function reportError(id: string, error: unknown, owner?: string): void {
        const message = String(error);
        console.error("[canvas-host]", message);
        if (!id) {
            return;
        }
        const channel = new BroadcastChannel(channelName(STATUS_CHANNEL, owner));
        channel.postMessage({ target: id, type: "error", message });
        setTimeout(() => channel.close(), 100);
        setStatus(id, `Canvas failed: ${message}`, true);
    }

    export function setError(instance: CanvasHostInstance, error: unknown): void {
        if (!instance.closed) {
            reportError(instance.id, error, instance.owner);
        }
    }

    const postStatus = (
        instance: CanvasHostInstance,
        type: string,
        data: Record<string, unknown> = {}
    ): void => {
        if (!instance.closed) {
            instance.status.postMessage({ target: instance.id, type, ...data });
        }
    };

    export function closeInstance(instance: CanvasHostInstance): void {
        if (instance.closed) {
            return;
        }
        instance.closed = true;
        setResizable(instance, false);
        instance.abort.abort();
        instance.eventPort?.close();
        instance.eventPort = null;
        for (const channel of [instance.events, instance.status, instance.control]) {
            channel?.close();
        }
        // One pass over the registry: globals may be shared with another live
        // canvas, and deleting one would pull the canvas out from under it.
        let sharedGlobal = false;
        let sharedApp = false;
        for (const other of instances.values()) {
            if (other === instance) {
                continue;
            }
            if (instance.globalName && other.globalName === instance.globalName) {
                sharedGlobal = true;
            }
            if (instance.appGlobal && other.appGlobal === instance.appGlobal) {
                sharedApp = true;
            }
        }
        if (instance.globalName && !sharedGlobal) {
            deleteGlobal(instance.globalName);
        }
        if (instance.appGlobal && !sharedApp) {
            deleteGlobal(instance.appGlobal);
        }
        instance.pending.length = 0;
        if (instances.get(instance.id) === instance) {
            instances.delete(instance.id);
        }
    }

    function postResize(instance: CanvasHostInstance): void {
        postEvent(instance, {
            target: instance.id,
            type: "resize",
            width: instance.pixelWidth,
            height: instance.pixelHeight,
            eventTime: performance.timeOrigin + performance.now()
        });
    }

    function setResizable(instance: CanvasHostInstance, enabled: boolean): void {
        if (!enabled) {
            instance.resizeObserver?.disconnect();
            instance.resizeObserver = null;
            if (instance.resizeContainer) {
                instance.resizeContainer.style.resize = "none";
                instance.resizeContainer.tabIndex = -1;
            }
            return;
        }
        if (instance.resizeObserver) {
            return;
        }
        let container = instance.resizeContainer;
        if (!container) {
            const canvas = instance.canvas;
            if (!canvas.parentNode) {
                return;
            }
            container = document.createElement("div");
            container.className = "canvas-host-resizable";
            container.setAttribute("role", "group");
            container.setAttribute("aria-label", "Resize viewer with the arrow keys");
            container.title = "Drag the bottom-right corner or use the arrow keys to resize";
            Object.assign(container.style, {
                display: "inline-block",
                verticalAlign: "top",
                boxSizing: "content-box",
                overflow: "hidden",
                padding: "0 16px 16px 0",
                width: `${instance.pixelWidth / instance.dpr}px`,
                height: `${instance.pixelHeight / instance.dpr}px`
            });
            canvas.before(container);
            container.appendChild(canvas);
            Object.assign(canvas.style, { display: "block", width: "100%", height: "100%" });
            instance.resizeContainer = container;
            const resizeTarget = container;
            resizeTarget.addEventListener("keydown", event => {
                if (event.target !== resizeTarget || resizeTarget.style.resize !== "both") {
                    return;
                }
                const dx = event.key === "ArrowRight" ? 10 : event.key === "ArrowLeft" ? -10 : 0;
                const dy = event.key === "ArrowDown" ? 10 : event.key === "ArrowUp" ? -10 : 0;
                if (!dx && !dy) {
                    return;
                }
                const rect = canvas.getBoundingClientRect();
                if (dx) resizeTarget.style.width = `${Math.max(1, rect.width + dx)}px`;
                if (dy) resizeTarget.style.height = `${Math.max(1, rect.height + dy)}px`;
                event.preventDefault();
                event.stopPropagation();
            }, { signal: instance.abort.signal });
        }
        container.style.resize = "both";
        container.tabIndex = 0;
        const observer = new ResizeObserver(entries => {
            if (instance.closed || instance.resizeObserver !== observer) {
                return;
            }
            const { width, height } = entries[0].contentRect;
            const pixelWidth = Math.max(1, Math.round(width * instance.dpr));
            const pixelHeight = Math.max(1, Math.round(height * instance.dpr));
            if (pixelWidth !== instance.pixelWidth || pixelHeight !== instance.pixelHeight) {
                setCanvasMetrics(instance.id, pixelWidth, pixelHeight, instance.dpr);
                postResize(instance);
            }
        });
        instance.resizeObserver = observer;
        observer.observe(container);
    }

    export async function handleControlMessage(
        instance: CanvasHostInstance,
        message: ControlMessage
    ): Promise<void> {
        if (instance.closed) {
            return;
        }
        if (message.type === "stop") {
            // Claim the instance before awaiting the stop callback, so a second
            // stop message cannot run it again.
            const app = instance.app;
            closeInstance(instance);
            try {
                await app?.stop?.();
                setStatus(instance.id, "Stopped");
            } catch (error) {
                reportError(instance.id, error, instance.owner);
            }
            return;
        }
        if (instance.mode === "worker" && message.type === "set-resizable") {
            if (typeof message.enabled !== "boolean") {
                throw new Error("canvas-host: set-resizable requires a boolean enabled value");
            }
            setResizable(instance, message.enabled);
            return;
        }
        if (instance.mode === "worker" && message.type === "resize") {
            const { width, height, dpr } = message;
            if (typeof width !== "number" || typeof height !== "number" ||
                typeof dpr !== "number") {
                throw new Error("canvas-host: resize requires numeric width, height, and dpr");
            }
            setCanvasMetrics(instance.id, width, height, dpr);
            const element = instance.resizeContainer || instance.canvas;
            element.style.width = `${instance.pixelWidth / dpr}px`;
            element.style.height = `${instance.pixelHeight / dpr}px`;
            if (instance.resizeObserver) {
                postResize(instance);
            }
            return;
        }
        if (typeof instance.controlHandler === "function") {
            await instance.controlHandler(instance.app, message);
        } else {
            await instance.app?.handleCanvasMessage?.(message);
        }
    }

    function dispatchControl(
        instance: CanvasHostInstance,
        message: ControlMessage
    ): void {
        if (instance.closed) {
            return;
        }
        if (message.target && message.target !== instance.id) {
            return;
        }
        if (message.type === "stop" && message.owner !== undefined &&
            message.owner !== instance.owner) {
            return;
        }
        if (instance.mode === "main" && !instance.started && message.type !== "stop") {
            instance.pending.push(message);
            return;
        }
        void handleControlMessage(instance, message).catch(error => {
            setError(instance, error);
        });
    }

    export function setupControl(instance: CanvasHostInstance): void {
        if (instance.closed) {
            return;
        }
        const control = new BroadcastChannel(channelName(CONTROL_CHANNEL, instance.owner));
        instance.control = control;
        control.onmessage = event => {
            if (isRecord(event.data)) {
                dispatchControl(instance, event.data as ControlMessage);
            }
        };

        // Worker-side runtimes can report status and errors on the same
        // channel used by Canvas::install_status_listener() in the kernel.
        instance.status.onmessage = event => {
            if (instance.closed) {
                return;
            }
            const data = (event.data || {}) as Record<string, unknown>;
            if (data.target && data.target !== instance.id) {
                return;
            }
            if (data.type === "status") {
                setStatus(instance.id, String(data.text ?? ""));
            } else if (data.type === "error") {
                setStatus(
                    instance.id,
                    `Canvas failed: ${String(data.message ?? "unknown error")}`,
                    true
                );
            }
        };
    }

    export function markReady(
        instance: CanvasHostInstance,
        width: number,
        height: number,
        dpr: number,
        statusText: string,
        directType?: string
    ): void {
        if (instance.closed) {
            return;
        }
        const recycle = !!directType && instance.app?.directControl?.recycle === true;
        const limits = recycle ? instance.app?.directControl?.limits : undefined;
        postStatus(instance, "ready", { width, height, dpr, directType, recycle, limits });
        setStatus(instance.id, statusText);
    }

    function openInstance(id: string): CanvasHostInstance {
        const instance = instances.get(id);
        if (!instance) {
            throw new Error(`unknown canvas: ${id}`);
        }
        return instance;
    }

    export function send(id: string, message: ControlMessage): void {
        const instance = openInstance(id);
        if (!isRecord(message)) {
            throw new Error("canvas-host: control message must be an object");
        }
        dispatchControl(instance, { ...message, target: id });
    }

    export function setEventPort(id: string, port: MessagePort | null): void {
        const instance = openInstance(id);
        if (instance.eventPort && instance.eventPort !== port) {
            instance.eventPort.close();
        }
        instance.eventPort = port;
        port?.start();
    }

    export function setCanvasMetrics(
        id: string,
        pixelWidth: number,
        pixelHeight: number,
        dpr: number
    ): void {
        const instance = openInstance(id);
        validateDimension(pixelWidth, "pixelWidth");
        validateDimension(pixelHeight, "pixelHeight");
        validateDimension(dpr, "dpr");
        instance.pixelWidth = Math.max(1, Math.round(pixelWidth));
        instance.pixelHeight = Math.max(1, Math.round(pixelHeight));
        instance.dpr = dpr;
        postStatus(instance, "metrics", {
            width: instance.pixelWidth,
            height: instance.pixelHeight,
            dpr
        });
    }
}
