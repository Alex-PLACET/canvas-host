// Worker side of the Rerun example: runs the Rerun viewer on the transferred
// OffscreenCanvas and translates canvas-host input events into eframe's
// offscreen messages.
const isMac = /Mac|iPhone|iPad/.test(navigator.userAgent);
let handle = null;
let tablesOpen = false;
const pending = [];

const deliver = (message) => {
  if (handle) {
    handle.on_worker_message(message);
  } else {
    pending.push(message);
  }
};

// A `rerun` message from a kernel without a Rerun SDK (the `rerun` package of the
// rerun-python example), applied with the viewer's SDK-less `WebHandle` methods.
const applyRerun = (m) => {
  try {
    switch (m.op) {
      case "arrow":
        handle.log_arrow(m.application_id, m.recording_id, m.entity_path,
          JSON.stringify(m.time), m.data);
        break;
      case "table":
        if (!tablesOpen) {
          handle.open_channel("tables", "Notebook tables");
          tablesOpen = true;
        }
        handle.send_table_to_channel("tables", m.data);
        break;
      case "log":
        handle.log_json(m.kind, m.application_id, m.recording_id,
          JSON.stringify(m.time), JSON.stringify(m.entities));
        break;
      case "activate_blueprint":
        handle.activate_blueprint(m.application_id, m.blueprint_id, m.make_active, m.make_default);
        break;
      case "active_recording":
        handle.set_active_recording(m.application_id, m.recording_id);
        break;
      case "time_ctrl":
        handle.set_time_ctrl(m.timeline ?? undefined,
          m.sequence == null ? undefined : BigInt(m.sequence), m.play);
        break;
      case "panels":
        for (const [panel, state] of Object.entries(m.states)) {
          handle.override_panel_state(panel, state ?? undefined);
        }
        handle.toggle_panel_overrides(true);
        break;
      default:
        console.error("unknown rerun message", m);
    }
  } catch (error) {
    console.error(`rerun ${m.op} failed:`, error);
  }
};

const modifiers = (e) => ({ alt: e.alt, ctrl: e.ctrl, shift: e.shift, meta: e.meta, isMac });

const POINTER_KINDS = { pointerdown: "down", pointerup: "up", pointermove: "move", pointercancel: "cancel" };

const translate = (e) => {
  const kind = POINTER_KINDS[e.type];
  if (kind) {
    return { type: "pointer", kind, x: e.x, y: e.y, button: e.button, ...modifiers(e) };
  }
  switch (e.type) {
    case "wheel":
      return { type: "wheel", dx: e.dx, dy: e.dy, mode: e.deltaMode, ...modifiers(e) };
    case "keydown":
    case "keyup":
      return { type: "key", kind: e.type === "keydown" ? "down" : "up", key: e.key, code: e.code, ...modifiers(e) };
    case "focus":
      return { type: "focus", focused: true };
    case "blur":
      return { type: "focus", focused: false };
    default:
      return null;
  }
};

// System commands can overtake data on the viewer's log channels. Keep subsequent
// messages in order until a frame has ingested the preceding recordings.
const waiting = [];
const consumed = [];
let controls;

const returnBuffers = () => {
  if (!consumed.length || handle.has_pending_logs()) return;
  for (const buffer of consumed) controls.postMessage(buffer, [buffer]);
  consumed.length = 0;
};
const needsLogs = (m) =>
  (m.op === "active_recording" || m.op === "time_ctrl") && handle.has_pending_logs();

const receiveRerun = (data) => {
  if (waiting.length || needsLogs(data)) waiting.push(data);
  else applyRerun(data);
};

self.onmessage = async ({ data }) => {
  if (data.type === "rerun") {
    receiveRerun(data);
    return;
  }
  if (data.type !== "init") {
    deliver(data);
    if (data.type === "frame" && waiting.length) {
      let i = 0;
      while (i < waiting.length && !needsLogs(waiting[i])) applyRerun(waiting[i++]);
      waiting.splice(0, i);
    }
    if (data.type === "frame" && !waiting.length) returnBuffers();
    return;
  }
  data.events.onmessage = ({ data: event }) => {
    const message = translate(event);
    if (message) deliver(message);
  };
  try {
    importScripts(data.glue);
    await wasm_bindgen({ module_or_path: data.wasm });
    const viewer = new wasm_bindgen.WebHandle(data.options);
    await viewer.start_offscreen(data.canvas);
    handle = viewer;
  } catch (error) {
    self.postMessage({ type: "error", message: String(error?.message ?? error) });
    return;
  }
  for (const message of pending.splice(0)) {
    handle.on_worker_message(message);
  }
  controls = data.controls;
  controls.onmessage = ({ data }) => {
    receiveRerun(data);
    if (data.data instanceof Uint8Array) consumed.push(data.data.buffer);
    if (!waiting.length) returnBuffers();
  };
  self.postMessage({ type: "started" });
};
