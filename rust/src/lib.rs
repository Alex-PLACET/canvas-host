//! Rust bindings for [canvas-host](https://github.com/Alex-PLACET/canvas-host).
//!
//! canvas-host lives in the host program, here an Emscripten kernel that links
//! `canvas-host-static`; this crate links nothing. The `extern "C"` functions in [`ffi`]
//! are resolved when the final module is linked, or at load time in a side module, so
//! check [`is_available`] before the first call when the kernel may not have canvas-host.
//!
//! [`Canvas`] wraps the worker-hosted OffscreenCanvas path: attach, wait until the browser
//! has handed the canvas to the worker, create a WebGL2 context, read input events.

use std::borrow::Cow;
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::fmt;
use std::num::NonZeroI32;
use std::ptr::NonNull;

pub mod ffi {
    //! Declarations from `canvas_host/canvas_host.h`. Pointers returned as `const char*`
    //! stay valid until the next call that can change them; see the header.
    use std::ffi::{c_char, c_int, c_void};

    #[repr(C)]
    pub struct canvas_host_canvas {
        _private: [u8; 0],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct canvas_host_worker_config {
        pub width: c_int,
        pub height: c_int,
        pub hidpi: c_int,
        pub canvas_id: *const c_char,
        pub global_name: *const c_char,
        pub status_text: *const c_char,
        pub hidden: c_int,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct canvas_host_main_config {
        pub width: c_int,
        pub height: c_int,
        pub canvas_id: *const c_char,
        pub script: *const c_char,
        pub factory: *const c_char,
        pub start: *const c_char,
        pub start_args: *const *const c_char,
        pub start_args_count: usize,
        pub start_arg_types: *const *const c_char,
        pub start_arg_types_count: usize,
        pub start_return_type: *const c_char,
        pub control_handler: *const c_char,
        pub on_start: *const c_char,
        pub app_global: *const c_char,
        pub options_json: *const c_char,
        pub status_text: *const c_char,
        pub hidden: c_int,
        pub hidpi: c_int,
    }

    extern "C" {
        pub fn canvas_host_worker_config_default() -> canvas_host_worker_config;
        pub fn canvas_host_main_config_default() -> canvas_host_main_config;
        pub fn canvas_host_attach_worker(config: *const canvas_host_worker_config) -> *mut canvas_host_canvas;
        pub fn canvas_host_attach_main(config: *const canvas_host_main_config) -> *mut canvas_host_canvas;
        pub fn canvas_host_destroy(canvas: *mut canvas_host_canvas);
        pub fn canvas_host_last_error() -> *const c_char;
        pub fn canvas_host_id(canvas: *const canvas_host_canvas) -> *const c_char;
        pub fn canvas_host_global_name(canvas: *const canvas_host_canvas) -> *const c_char;
        pub fn canvas_host_width(canvas: *const canvas_host_canvas) -> c_int;
        pub fn canvas_host_height(canvas: *const canvas_host_canvas) -> c_int;
        pub fn canvas_host_pixel_width(canvas: *const canvas_host_canvas) -> c_int;
        pub fn canvas_host_pixel_height(canvas: *const canvas_host_canvas) -> c_int;
        pub fn canvas_host_device_pixel_ratio(canvas: *const canvas_host_canvas) -> f64;
        pub fn canvas_host_ready(canvas: *const canvas_host_canvas) -> c_int;
        pub fn canvas_host_has_error(canvas: *const canvas_host_canvas) -> c_int;
        pub fn canvas_host_error(canvas: *const canvas_host_canvas) -> *const c_char;
        pub fn canvas_host_selector(canvas: *const canvas_host_canvas) -> *const c_char;
        pub fn canvas_host_start_frame_loop(
            canvas: *mut canvas_host_canvas,
            frame: Option<extern "C" fn(user: *mut c_void) -> c_int>,
            user: *mut c_void,
        ) -> c_int;
        pub fn canvas_host_stop_frame_loop(canvas: *mut canvas_host_canvas);
        pub fn canvas_host_register_canvas(canvas: *mut canvas_host_canvas) -> c_int;
        pub fn canvas_host_create_webgl2_context(
            canvas: *mut canvas_host_canvas,
            alpha: c_int,
            depth: c_int,
            stencil: c_int,
            antialias: c_int,
            preserve_drawing_buffer: c_int,
        ) -> c_int;
        pub fn canvas_host_destroy_webgl2_context(canvas: *mut canvas_host_canvas, handle: c_int);
        pub fn canvas_host_start_events(canvas: *mut canvas_host_canvas) -> c_int;
        pub fn canvas_host_poll_event(canvas: *mut canvas_host_canvas, buffer: *mut c_char, size: usize) -> c_int;
        pub fn canvas_host_send_json(canvas: *mut canvas_host_canvas, json: *const c_char) -> c_int;
        pub fn canvas_host_send_binary(
            canvas: *mut canvas_host_canvas,
            metadata: *const c_char,
            data: *const c_void,
            size: usize,
        ) -> c_int;
        pub fn canvas_host_try_send_binary(
            canvas: *mut canvas_host_canvas,
            metadata: *const c_char,
            data: *const c_void,
            size: usize,
        ) -> c_int;
        pub fn canvas_host_stop(canvas: *mut canvas_host_canvas);
    }
}

extern "C" {
    fn dlsym(handle: *mut c_void, name: *const c_char) -> *mut c_void;
}

/// Whether the running program provides canvas-host. A side module (a Python extension
/// loaded by xeus-python, say) can be imported by a kernel without it, because Emscripten
/// binds missing functions to stubs that fail only when called.
pub fn is_available() -> bool {
    !unsafe { dlsym(std::ptr::null_mut(), c"canvas_host_attach_worker".as_ptr()) }.is_null()
}

/// An error message reported by canvas-host.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Error(pub String);

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        self.0.fmt(f)
    }
}

impl std::error::Error for Error {}

impl From<std::ffi::NulError> for Error {
    fn from(err: std::ffi::NulError) -> Self {
        Error(format!("string contains a NUL byte: {err}"))
    }
}

fn text(ptr: *const c_char) -> String {
    if ptr.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned()
}

/// Settings for [`Canvas::attach_worker`]. A `None` field keeps canvas-host's default
/// (900x600 CSS pixels, HiDPI, shown, generated ID).
#[derive(Debug, Clone, Default)]
pub struct WorkerConfig {
    /// Canvas CSS width.
    pub width: Option<i32>,
    /// Canvas CSS height.
    pub height: Option<i32>,
    /// Size the backing store with `devicePixelRatio`.
    pub hidpi: Option<bool>,
    pub canvas_id: Option<String>,
    /// Worker global that receives the OffscreenCanvas.
    pub global_name: Option<String>,
    /// Text shown below the canvas.
    pub status_text: Option<String>,
    /// Skip displaying the canvas.
    pub hidden: Option<bool>,
}

/// WebGL2 context attributes for [`Canvas::create_webgl2_context`].
#[derive(Debug, Clone, Copy, Default)]
pub struct WebGl2Attributes {
    pub alpha: bool,
    pub depth: bool,
    pub stencil: bool,
    pub antialias: bool,
    pub preserve_drawing_buffer: bool,
}

/// A WebGL2 context made current by [`Canvas::create_webgl2_context`]. Pass it to
/// [`Canvas::destroy_webgl2_context`] when done; it does not destroy itself.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WebGl2Context(NonZeroI32);

/// A canvas-host canvas. Dropping it stops the canvas and closes its channels.
///
/// Not `Send`: the canvas belongs to the thread that created it.
#[derive(Debug)]
pub struct Canvas(NonNull<ffi::canvas_host_canvas>);

impl Drop for Canvas {
    fn drop(&mut self) {
        unsafe { ffi::canvas_host_destroy(self.0.as_ptr()) };
    }
}

/// The canvas's error, else canvas-host's last global error, else `what` failed.
fn failure(canvas: &Canvas, what: &str) -> Error {
    let message = canvas
        .error()
        .unwrap_or_else(|| text(unsafe { ffi::canvas_host_last_error() }));
    Error(if message.is_empty() {
        format!("{what} failed")
    } else {
        message
    })
}

impl Canvas {
    /// Attach an OffscreenCanvas hosted by the kernel worker and show it in the cell output.
    ///
    /// The browser hands the canvas to the worker only after the running cell returns;
    /// poll [`Canvas::ready`] before drawing.
    pub fn attach_worker(config: &WorkerConfig) -> Result<Self, Error> {
        let canvas_id = config.canvas_id.as_deref().map(CString::new).transpose()?;
        let global_name = config.global_name.as_deref().map(CString::new).transpose()?;
        let status_text = config.status_text.as_deref().map(CString::new).transpose()?;
        let ptr = |s: &Option<CString>| s.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());

        let mut raw = unsafe { ffi::canvas_host_worker_config_default() };
        raw.width = config.width.unwrap_or(raw.width);
        raw.height = config.height.unwrap_or(raw.height);
        raw.hidpi = config.hidpi.map_or(raw.hidpi, c_int::from);
        raw.hidden = config.hidden.map_or(raw.hidden, c_int::from);
        raw.canvas_id = ptr(&canvas_id);
        raw.global_name = ptr(&global_name);
        raw.status_text = ptr(&status_text);

        let canvas = unsafe { ffi::canvas_host_attach_worker(&raw) };
        match NonNull::new(canvas) {
            Some(canvas) => Ok(Self(canvas)),
            None => Err(Error(text(unsafe { ffi::canvas_host_last_error() }))),
        }
    }

    fn raw(&self) -> *mut ffi::canvas_host_canvas {
        self.0.as_ptr()
    }

    /// Whether the worker owns the OffscreenCanvas.
    pub fn ready(&self) -> bool {
        unsafe { ffi::canvas_host_ready(self.raw()) != 0 }
    }

    /// The canvas's error message, if it failed.
    pub fn error(&self) -> Option<String> {
        (unsafe { ffi::canvas_host_has_error(self.raw()) } != 0)
            .then(|| text(unsafe { ffi::canvas_host_error(self.raw()) }))
    }

    /// Backing-store size in pixels.
    pub fn pixel_size(&self) -> (i32, i32) {
        unsafe {
            (
                ffi::canvas_host_pixel_width(self.raw()),
                ffi::canvas_host_pixel_height(self.raw()),
            )
        }
    }

    pub fn device_pixel_ratio(&self) -> f64 {
        unsafe { ffi::canvas_host_device_pixel_ratio(self.raw()) }
    }

    /// Create a WebGL2 context on the canvas and make it current. Needs a kernel linked
    /// with `-sOFFSCREENCANVAS_SUPPORT=1 -sMAX_WEBGL_VERSION=2`.
    pub fn create_webgl2_context(&self, attributes: WebGl2Attributes) -> Result<WebGl2Context, Error> {
        let handle = unsafe {
            ffi::canvas_host_create_webgl2_context(
                self.raw(),
                attributes.alpha.into(),
                attributes.depth.into(),
                attributes.stencil.into(),
                attributes.antialias.into(),
                attributes.preserve_drawing_buffer.into(),
            )
        };
        match NonZeroI32::new(handle) {
            Some(handle) => Ok(WebGl2Context(handle)),
            None => Err(failure(self, "creating the WebGL2 context")),
        }
    }

    pub fn destroy_webgl2_context(&self, context: WebGl2Context) {
        unsafe { ffi::canvas_host_destroy_webgl2_context(self.raw(), context.0.get()) };
    }

    /// Start forwarding browser input as JSON lines for [`Canvas::poll_event`].
    pub fn start_events(&self) -> Result<(), Error> {
        match unsafe { ffi::canvas_host_start_events(self.raw()) } {
            0 => Err(failure(self, "starting events")),
            _ => Ok(()),
        }
    }

    /// Read one event line into `buffer`. `None` when the queue is empty, or when the event
    /// does not fit: it stays queued, so use a buffer of a few KiB.
    pub fn poll_event<'a>(&self, buffer: &'a mut [u8]) -> Option<Cow<'a, str>> {
        let status = unsafe { ffi::canvas_host_poll_event(self.raw(), buffer.as_mut_ptr().cast(), buffer.len()) };
        if status != 1 {
            return None;
        }
        Some(CStr::from_bytes_until_nul(buffer).ok()?.to_string_lossy())
    }

    /// Send a JSON object to the page; see the canvas-host README for the channel.
    pub fn send_json(&self, json: &str) -> Result<(), Error> {
        let json = CString::new(json)?;
        match unsafe { ffi::canvas_host_send_json(self.raw(), json.as_ptr()) } {
            0 => Err(failure(self, "sending JSON")),
            _ => Ok(()),
        }
    }

    /// Send `data` with a JSON `metadata` object to the page. The receiver gets it as
    /// `message.data`, a `Uint8Array`; `metadata` must not contain `data`.
    pub fn send_binary(&self, metadata: &str, data: &[u8]) -> Result<(), Error> {
        let metadata = CString::new(metadata)?;
        let status =
            unsafe { ffi::canvas_host_send_binary(self.raw(), metadata.as_ptr(), data.as_ptr().cast(), data.len()) };
        match status {
            0 => Err(failure(self, "sending binary data")),
            _ => Ok(()),
        }
    }

    /// Like [`Canvas::send_binary`], but returns `Ok(false)` without sending when the
    /// recycling window is full. Yield to the event loop before retrying.
    pub fn try_send_binary(&self, metadata: &str, data: &[u8]) -> Result<bool, Error> {
        let metadata = CString::new(metadata)?;
        let status = unsafe {
            ffi::canvas_host_try_send_binary(self.raw(), metadata.as_ptr(), data.as_ptr().cast(), data.len())
        };
        match status {
            0 => Err(failure(self, "sending binary data")),
            -1 => Ok(false),
            _ => Ok(true),
        }
    }
}
