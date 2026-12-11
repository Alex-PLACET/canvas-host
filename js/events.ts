/**
 * DOM input capture and normalized event posting for one canvas instance.
 */

namespace CanvasHostRuntime {
    export function postEvent(instance: CanvasHostInstance, message: Record<string, unknown>): void {
        if (instance.eventPort) {
            instance.eventPort.postMessage(message);
        } else {
            instance.events.postMessage(message);
        }
    }

    export function attachInput(instance: CanvasHostInstance): void {
        const { id, canvas, abort } = instance;
        const signal = abort.signal;

        const post = (message: Record<string, unknown>): void => postEvent(instance, message);

        const begin = (type: string): Record<string, unknown> => ({
            target: id,
            type,
            eventTime: performance.timeOrigin + performance.now()
        });

        const addModifiers = (
            message: Record<string, unknown>,
            event: KeyboardEvent | MouseEvent | PointerEvent | WheelEvent
        ): Record<string, unknown> => {
            message.ctrl = event.ctrlKey;
            message.shift = event.shiftKey;
            message.alt = event.altKey;
            message.meta = event.metaKey;
            return message;
        };

        const addPosition = (
            message: Record<string, unknown>,
            event: MouseEvent | PointerEvent | WheelEvent
        ): Record<string, unknown> => {
            const rect = canvas.getBoundingClientRect();
            const cssWidth = Math.max(1, rect.width);
            const cssHeight = Math.max(1, rect.height);
            const { pixelWidth, pixelHeight } = instance;
            const x = event.clientX - rect.left;
            const y = event.clientY - rect.top;
            message.x = x;
            message.y = y;
            message.deviceX = x * (pixelWidth / cssWidth);
            message.deviceY = y * (pixelHeight / cssHeight);
            message.cssWidth = cssWidth;
            message.cssHeight = cssHeight;
            message.pixelWidth = pixelWidth;
            message.pixelHeight = pixelHeight;
            message.dpr = instance.dpr;
            return message;
        };

        const pointerData = (
            type: string,
            event: PointerEvent
        ): Record<string, unknown> => {
            const message = addPosition(begin(type), event);
            message.button = event.button;
            message.buttons = event.buttons;
            message.pointerId = event.pointerId;
            return addModifiers(message, event);
        };

        const keyData = (
            type: string,
            event: KeyboardEvent
        ): Record<string, unknown> => {
            const message = begin(type);
            message.key = event.key;
            message.code = event.code;
            message.keyCode = event.keyCode;
            message.repeat = event.repeat;
            return addModifiers(message, event);
        };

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
                post(pointerData(type, pointer));
                if (type === "pointerdown" || type === "pointerup") {
                    pointer.preventDefault();
                }
            }, { signal });
        }

        canvas.addEventListener("wheel", event => {
            const message = addPosition(begin("wheel"), event);
            message.dx = event.deltaX;
            message.dy = event.deltaY;
            message.deltaMode = event.deltaMode;
            post(addModifiers(message, event));
            event.preventDefault();
        }, { passive: false, signal });

        canvas.addEventListener("keydown", event => {
            post(keyData("keydown", event));
            if (PREVENT_DEFAULT_KEYS.has(event.key)) {
                event.preventDefault();
            }
            event.stopPropagation();
        }, { signal });

        const textEvents = ["keyup", "keypress"] as const satisfies readonly string[];
        for (const type of textEvents) {
            canvas.addEventListener(type, event => {
                const keyboard = event as KeyboardEvent;
                const message = keyData(type, keyboard);
                if (type === "keypress") {
                    message.charCode = keyboard.charCode;
                }
                post(message);
                event.stopPropagation();
            }, { signal });
        }

        canvas.addEventListener("focus", () => post(begin("focus")), { signal });
        canvas.addEventListener("blur", () => post(begin("blur")), { signal });
        canvas.addEventListener("contextmenu", event => event.preventDefault(), { signal });
    }
}
