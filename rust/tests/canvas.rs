//! Tests `Canvas` against a mock of the C ABI. The mock is linked into this test binary,
//! so the safe wrapper runs on the host without a kernel.

use std::collections::VecDeque;
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::sync::{LazyLock, Mutex, MutexGuard};

use canvas_host::{ffi, Canvas, WebGl2Attributes, WorkerConfig};

#[derive(Default)]
struct Mock {
    attach_fails: bool,
    destroyed: u32,
    canvas_error: Option<CString>,
    last_error: Option<CString>,
    events: VecDeque<CString>,
    send_status: c_int,
    /// Fields of the last `canvas_host_worker_config` passed to attach.
    attached: Option<(c_int, c_int, c_int, Option<String>, c_int)>,
    webgl_handle: c_int,
    webgl_args: Vec<c_int>,
    sent: Vec<(String, Vec<u8>)>,
}

static MOCK: LazyLock<Mutex<Mock>> = LazyLock::new(Default::default);
/// The mock is global: tests take this lock first and reset it.
static SERIAL: Mutex<()> = Mutex::new(());

fn mock() -> MutexGuard<'static, Mock> {
    MOCK.lock().unwrap_or_else(|e| e.into_inner())
}

fn start() -> MutexGuard<'static, ()> {
    let guard = SERIAL.lock().unwrap_or_else(|e| e.into_inner());
    *mock() = Mock {
        send_status: 1,
        ..Default::default()
    };
    guard
}

static CANVAS: u8 = 0;

fn text(ptr: *const c_char) -> Option<String> {
    (!ptr.is_null()).then(|| unsafe { CStr::from_ptr(ptr) }.to_string_lossy().into_owned())
}

#[no_mangle]
extern "C" fn canvas_host_worker_config_default() -> ffi::canvas_host_worker_config {
    ffi::canvas_host_worker_config {
        width: 900,
        height: 600,
        hidpi: 1,
        canvas_id: std::ptr::null(),
        global_name: std::ptr::null(),
        status_text: std::ptr::null(),
        hidden: 0,
    }
}

#[no_mangle]
extern "C" fn canvas_host_attach_worker(config: *const ffi::canvas_host_worker_config) -> *mut ffi::canvas_host_canvas {
    let config = unsafe { &*config };
    let mut mock = mock();
    if mock.attach_fails {
        return std::ptr::null_mut();
    }
    mock.attached = Some((
        config.width,
        config.height,
        config.hidpi,
        text(config.status_text),
        config.hidden,
    ));
    std::ptr::addr_of!(CANVAS).cast_mut().cast()
}

#[no_mangle]
extern "C" fn canvas_host_destroy(_: *mut ffi::canvas_host_canvas) {
    mock().destroyed += 1;
}

#[no_mangle]
extern "C" fn canvas_host_last_error() -> *const c_char {
    mock().last_error.as_ref().map_or(c"".as_ptr(), |e| e.as_ptr())
}

#[no_mangle]
extern "C" fn canvas_host_ready(_: *const ffi::canvas_host_canvas) -> c_int {
    1
}

#[no_mangle]
extern "C" fn canvas_host_has_error(_: *const ffi::canvas_host_canvas) -> c_int {
    mock().canvas_error.is_some().into()
}

#[no_mangle]
extern "C" fn canvas_host_error(_: *const ffi::canvas_host_canvas) -> *const c_char {
    mock().canvas_error.as_ref().map_or(std::ptr::null(), |e| e.as_ptr())
}

#[no_mangle]
extern "C" fn canvas_host_pixel_width(_: *const ffi::canvas_host_canvas) -> c_int {
    1280
}

#[no_mangle]
extern "C" fn canvas_host_pixel_height(_: *const ffi::canvas_host_canvas) -> c_int {
    840
}

#[no_mangle]
extern "C" fn canvas_host_device_pixel_ratio(_: *const ffi::canvas_host_canvas) -> f64 {
    2.0
}

#[no_mangle]
extern "C" fn canvas_host_create_webgl2_context(
    _: *mut ffi::canvas_host_canvas,
    alpha: c_int,
    depth: c_int,
    stencil: c_int,
    antialias: c_int,
    preserve: c_int,
) -> c_int {
    let mut mock = mock();
    mock.webgl_args = vec![alpha, depth, stencil, antialias, preserve];
    mock.webgl_handle
}

#[no_mangle]
extern "C" fn canvas_host_destroy_webgl2_context(_: *mut ffi::canvas_host_canvas, _: c_int) {}

#[no_mangle]
extern "C" fn canvas_host_start_events(_: *mut ffi::canvas_host_canvas) -> c_int {
    1
}

#[no_mangle]
extern "C" fn canvas_host_poll_event(_: *mut ffi::canvas_host_canvas, buffer: *mut c_char, size: usize) -> c_int {
    let mut mock = mock();
    let Some(event) = mock.events.front() else {
        return 0;
    };
    let bytes = event.as_bytes_with_nul();
    if bytes.len() > size {
        return -1; // too small: the event stays queued
    }
    unsafe { std::ptr::copy_nonoverlapping(bytes.as_ptr().cast(), buffer, bytes.len()) };
    mock.events.pop_front();
    1
}

#[no_mangle]
extern "C" fn canvas_host_send_json(_: *mut ffi::canvas_host_canvas, _: *const c_char) -> c_int {
    mock().send_status
}

fn record(metadata: *const c_char, data: *const c_void, size: usize) -> c_int {
    let data = unsafe { std::slice::from_raw_parts(data.cast::<u8>(), size) }.to_vec();
    let mut mock = mock();
    mock.sent.push((text(metadata).unwrap(), data));
    mock.send_status
}

#[no_mangle]
extern "C" fn canvas_host_send_binary(
    _: *mut ffi::canvas_host_canvas,
    metadata: *const c_char,
    data: *const c_void,
    size: usize,
) -> c_int {
    record(metadata, data, size)
}

#[no_mangle]
extern "C" fn canvas_host_try_send_binary(
    _: *mut ffi::canvas_host_canvas,
    metadata: *const c_char,
    data: *const c_void,
    size: usize,
) -> c_int {
    record(metadata, data, size)
}

fn attach() -> Canvas {
    Canvas::attach_worker(&WorkerConfig::default()).unwrap()
}

#[test]
fn unset_config_fields_keep_the_c_defaults() {
    let _guard = start();
    let config = WorkerConfig {
        width: Some(640),
        status_text: Some("demo".into()),
        hidden: Some(true),
        ..Default::default()
    };
    let _canvas = Canvas::attach_worker(&config).unwrap();
    assert_eq!(mock().attached, Some((640, 600, 1, Some("demo".into()), 1)));
}

#[test]
fn attach_failure_reports_the_last_error() {
    let _guard = start();
    {
        let mut mock = mock();
        mock.attach_fails = true;
        mock.last_error = Some(CString::new("no worker").unwrap());
    }
    assert_eq!(
        Canvas::attach_worker(&WorkerConfig::default()).unwrap_err().to_string(),
        "no worker"
    );
}

#[test]
fn dropping_the_canvas_destroys_it_once() {
    let _guard = start();
    drop(attach());
    assert_eq!(mock().destroyed, 1);
}

#[test]
fn accessors_read_the_canvas() {
    let _guard = start();
    let canvas = attach();
    assert!(canvas.ready());
    assert_eq!(canvas.pixel_size(), (1280, 840));
    assert_eq!(canvas.device_pixel_ratio(), 2.0);
    assert_eq!(canvas.error(), None);
    mock().canvas_error = Some(CString::new("lost context").unwrap());
    assert_eq!(canvas.error().as_deref(), Some("lost context"));
}

#[test]
fn poll_event_drains_the_queue_and_keeps_events_that_do_not_fit() {
    let _guard = start();
    let canvas = attach();
    mock().events.extend([
        CString::new(r#"{"type":"a"}"#).unwrap(),
        CString::new("x".repeat(64)).unwrap(),
    ]);

    let mut buffer = [0u8; 16];
    assert_eq!(canvas.poll_event(&mut buffer).as_deref(), Some(r#"{"type":"a"}"#));
    assert_eq!(canvas.poll_event(&mut buffer), None); // 64 bytes do not fit in 16
    assert_eq!(mock().events.len(), 1);
    let mut buffer = [0u8; 128];
    assert_eq!(canvas.poll_event(&mut buffer).as_deref().map(str::len), Some(64));
    assert_eq!(canvas.poll_event(&mut buffer), None);
}

#[test]
fn webgl2_context_passes_attributes_and_reports_failure() {
    let _guard = start();
    let canvas = attach();
    let attributes = WebGl2Attributes {
        alpha: true,
        stencil: true,
        preserve_drawing_buffer: true,
        ..Default::default()
    };

    mock().canvas_error = Some(CString::new("webgl2 unsupported").unwrap());
    assert_eq!(
        canvas.create_webgl2_context(attributes).unwrap_err().to_string(),
        "webgl2 unsupported"
    );
    assert_eq!(mock().webgl_args, [1, 0, 1, 0, 1]);

    {
        let mut mock = mock();
        mock.canvas_error = None;
        mock.webgl_handle = 7;
    }
    let context = canvas.create_webgl2_context(attributes).unwrap();
    canvas.destroy_webgl2_context(context);
}

#[test]
fn try_send_binary_distinguishes_full_from_failed() {
    let _guard = start();
    let canvas = attach();
    assert_eq!(canvas.try_send_binary(r#"{"kind":"frame"}"#, &[1, 2, 3]), Ok(true));
    assert_eq!(mock().sent, [(r#"{"kind":"frame"}"#.to_owned(), vec![1, 2, 3])]);

    mock().send_status = -1;
    assert_eq!(canvas.try_send_binary("{}", &[]), Ok(false));

    {
        let mut mock = mock();
        mock.send_status = 0;
        mock.last_error = Some(CString::new("channel closed").unwrap());
    }
    assert_eq!(
        canvas.try_send_binary("{}", &[]).unwrap_err().to_string(),
        "channel closed"
    );
    assert!(canvas.send_binary("{}", &[9]).is_err());
}

#[test]
fn strings_with_nul_bytes_are_rejected_before_the_call() {
    let _guard = start();
    let canvas = attach();
    assert!(canvas.send_json("{\0}").is_err());
    assert!(Canvas::attach_worker(&WorkerConfig {
        canvas_id: Some("a\0b".into()),
        ..Default::default()
    })
    .is_err());
}
