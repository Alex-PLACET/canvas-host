# Rerun example

Runs the [Rerun](https://github.com/rerun-io/rerun) web viewer in a notebook cell. The C++ cell calls
`canvas_host::attach_main()`, which loads `files/rerun_host.js` in the page. Its `createRerunViewer`
factory transfers the canvas to a dedicated web worker (`files/rerun_worker.js`) that starts the
viewer on an `OffscreenCanvas`. canvas-host keeps capturing input on the canvas element and delivers
it to the worker through `CanvasHost.setEventPort`; the worker translates it into eframe's offscreen
messages.

The viewer opens `cube.rrd`, the twisting color cube of Rerun's
[notebook example](https://github.com/rerun-io/rerun/tree/main/examples/notebook), which
`gen_cube.py` records at build time.

It needs:

- the eframe branch with OffscreenCanvas support (egui `offscreen_canva`);
- a Rerun checkout whose `Cargo.toml` patches the egui crates to that branch, and whose
  `re_viewer::WebHandle` has `start_offscreen()` and `on_worker_message()` (Rerun branch
  `offscreen_canvas`).

Copy/paste and IME composition (dead keys, CJK input) are not supported in eframe's worker mode yet.

## Build and serve

The example reuses the xeus-cpp kernel of the WebGL example, so run `../webgl/build_kernel.sh`
first. Then, from an environment with `jupyterlite-xeus`, Rust's `wasm32-unknown-unknown` target,
and the `wasm-bindgen` CLI version locked in Rerun's `Cargo.lock`:

```bash
RERUN_DIR=/path/to/rerun \
RERUN_PYTHON=/path/to/python-with-rerun-sdk-and-numpy \
./build.sh
python3 -m http.server 8042 --directory dist
```

`RERUN_DIR` defaults to `../../../../rerun` and `RERUN_PYTHON` to `python3`. Open
`http://127.0.0.1:8042/lab/index.html?path=rerun.ipynb` and run the cells in order.
