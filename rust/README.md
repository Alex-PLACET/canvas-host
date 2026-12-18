# canvas-host

Rust bindings for [canvas-host](https://github.com/Alex-PLACET/canvas-host), which gives Emscripten kernels in JupyterLite
notebooks a canvas in the cell output.

canvas-host runs in the kernel, so this crate links nothing: the `extern "C"` functions resolve
against the kernel's `canvas-host-static` at link or load time. It builds for any target but is
only useful on `wasm32-unknown-emscripten`.

- `canvas_host::ffi` declares the whole C ABI of `canvas_host/canvas_host.h`.
- `canvas_host::Canvas` wraps the worker-hosted OffscreenCanvas path: attach, wait for `ready()`,
  `create_webgl2_context`, `start_events` and `poll_event`, `send_json`, `send_binary`. Dropping it
  stops the canvas.
- `canvas_host::is_available()` tells whether the kernel provides canvas-host. A Python extension
  built against this crate imports fine in a kernel without it; its calls fail.

```rust
use canvas_host::{Canvas, WebGl2Attributes, WorkerConfig};

let canvas = Canvas::attach_worker(&WorkerConfig {
    width: Some(640),
    height: Some(400),
    ..Default::default()
})?;
// Return to the event loop; the browser hands the canvas to the worker after the cell ends.
while !canvas.ready() { /* next animation frame */ }
let gl = canvas.create_webgl2_context(WebGl2Attributes { alpha: true, ..Default::default() })?;
canvas.start_events()?;
let mut buffer = [0u8; 4096];
while let Some(line) = canvas.poll_event(&mut buffer) {
    println!("{line}"); // {"type":"pointermove","x":10,"y":20,...}
}
canvas.destroy_webgl2_context(gl);
```

The kernel needs `-sOFFSCREENCANVAS_SUPPORT=1 -sMAX_WEBGL_VERSION=2` for WebGL2, and
`-sGL_ENABLE_GET_PROC_ADDRESS=1` for loaders such as `glow`. The root README lists the event
format and limits.

## Development

`cargo test` runs the tests on the host: they link a mock of the C ABI into the test binary, so
`Canvas` is exercised without a kernel. CI also checks formatting, clippy, the minimum Rust version
(1.82) and `cargo check --target wasm32-unknown-emscripten`.
