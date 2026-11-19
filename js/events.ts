/**
 * DOM input capture and normalized event posting for one canvas instance.
 */

namespace CanvasHostRuntime {
    export function attachInput(instance: CanvasHostInstance): void {
        const { id, canvas, events, abort } = instance;
        const signal = abort.signal;

        const post = (
            type: string,
            data: Record<string, unknown> = {}
        ): void => {
            const message = {
                target: id,
                type,
                eventTime: performance.timeOrigin + performance.now(),
                ...data
            };
            if (instance.eventPort) {
                instance.eventPort.postMessage(message);
            } else {
                events.postMessage(message);
            }
        };

        const position = (
            event: MouseEvent | PointerEvent | WheelEvent
        ): Record<string, number> => {
            const rect = canvas.getBoundingClientRect();
            const cssWidth = Math.max(1, rect.width);
            const cssHeight = Math.max(1, rect.height);
            const pixelWidth = instance.pixelWidth || canvas.width;
            const pixelHeight = instance.pixelHeight || canvas.height;
            const x = event.clientX - rect.left;
            const y = event.clientY - rect.top;
            return {
                x,
                y,
                deviceX: x * (pixelWidth / cssWidth),
                deviceY: y * (pixelHeight / cssHeight),
                cssWidth,
                cssHeight,
                pixelWidth,
                pixelHeight,
                dpr: pixelWidth / cssWidth
            };
        };

        const modifiers = (
            event: KeyboardEvent | MouseEvent | PointerEvent | WheelEvent
        ): Record<string, boolean> => ({
            ctrl: event.ctrlKey,
            shift: event.shiftKey,
            alt: event.altKey,
            meta: event.metaKey
        });

        const pointerData = (event: PointerEvent): Record<string, unknown> => ({
            ...position(event),
            button: event.button,
            buttons: event.buttons,
            pointerId: event.pointerId,
            ...modifiers(event)
        });

        const keyData = (event: KeyboardEvent): Record<string, unknown> => ({
            key: event.key,
            code: event.code,
            keyCode: event.keyCode,
            repeat: event.repeat,
            ...modifiers(event)
        });

        const pointerEvents = [
            "pointerdown",
            "pointermove",
            "pointerup",
            "pointercancel"
        ] as const satisfies readonly string[];
        for (const type of pointerEvents) {
            canvas.addEventListener(type, event => {
                const pointer = event as PointerEvent;
                if (type === "pointerdown") {
                    canvas.focus();
                    try {
                        canvas.setPointerCapture(pointer.pointerId);
                    } catch (ignored) {}
                } else if (type === "pointerup" || type === "pointercancel") {
                    try {
                        canvas.releasePointerCapture(pointer.pointerId);
                    } catch (ignored) {}
                }
                post(type, pointerData(pointer));
                if (type === "pointerdown" || type === "pointerup") {
                    pointer.preventDefault();
                }
            }, { signal });
        }

        canvas.addEventListener("wheel", event => {
            post("wheel", {
                ...position(event),
                dx: event.deltaX,
                dy: event.deltaY,
                deltaMode: event.deltaMode,
                ...modifiers(event)
            });
            event.preventDefault();
        }, { passive: false, signal });

        canvas.addEventListener("keydown", event => {
            post("keydown", keyData(event));
            if (PREVENT_DEFAULT_KEYS.has(event.key)) {
                event.preventDefault();
            }
            event.stopPropagation();
        }, { signal });

        const textEvents = ["keyup", "keypress"] as const satisfies readonly string[];
        for (const type of textEvents) {
            canvas.addEventListener(type, event => {
                const keyboard = event as KeyboardEvent;
                post(type, type === "keypress"
                    ? { ...keyData(keyboard), charCode: keyboard.charCode }
                    : keyData(keyboard));
                event.stopPropagation();
            }, { signal });
        }

        canvas.addEventListener("focus", () => post("focus"), { signal });
        canvas.addEventListener("blur", () => post("blur"), { signal });
        canvas.addEventListener("contextmenu", event => event.preventDefault(), { signal });
    }
}
