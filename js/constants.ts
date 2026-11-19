/**
 * Runtime constants, channel names, and global key prefixes.
 */

namespace CanvasHostRuntime {
    export const root = globalThis as Root;

    export const CONTROL_CHANNEL = "canvas-host-control";
    export const EVENT_CHANNEL = "canvas-host-events";
    export const STATUS_CHANNEL = "canvas-host-status";

    export const DEFAULT_APP_GLOBAL = "__canvas_host_app";
    export const STATUS_COLOR = "#8a8aa0";
    export const ERROR_COLOR = "#ff7070";

    export const PREVENT_DEFAULT_KEYS: ReadonlySet<string> = new Set([
        "ArrowLeft",
        "ArrowRight",
        "ArrowUp",
        "ArrowDown",
        " "
    ]);

    export const RESERVED_GLOBALS: ReadonlySet<string> = new Set([
        "__proto__",
        "constructor",
        "prototype",
        "CanvasHost",
        "storeAsGlobal",
        "__canvas_host_control"
    ]);
}
