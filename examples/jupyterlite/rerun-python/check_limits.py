"""Run in the JupyterLite kernel to check the recording and viewer limits."""

import json
import warnings

import pyarrow as pa
import rerun as rr
from rerun.notebook import Viewer


def expect_full(fn, *args):
    try:
        fn(*args)
    except BufferError:
        return
    raise AssertionError('Expected BufferError')


def check_limits():
    for invalid in ({"history_bytes": 0}, {"pool_buffers": -1}, {"inflight_buffers": True},
                    {"pending_messages": 1.5}, {"inflight_bytes": 2**53}):
        try:
            rr.Limits(**invalid)
        except ValueError:
            continue
        raise AssertionError(invalid)

    limits = rr.Limits(history_messages=1, pending_messages=1, pool_buffers=0)
    rec = rr.RecordingStream('custom', send_properties=False, limits=limits)
    rec._emit({'index': 1})
    with warnings.catch_warnings():
        warnings.simplefilter('ignore', RuntimeWarning)
        rec._emit({'index': 2})
    viewer = Viewer(recording=rec)
    assert [json.loads(p.metadata)['index'] for p in viewer._pending] == [2]
    expect_full(viewer.update_panels)
    other = Viewer(recording=rec, limits=rr.Limits(pending_messages=2))
    other.update_panels(time='hidden')
    assert len(other._pending) == 2

    rec = rr.RecordingStream('history', send_properties=False)
    with warnings.catch_warnings(record=True) as caught:
        warnings.simplefilter('always')
        for i in range(1026):
            rec._emit({'op': 'test', 'index': i})
        assert len(caught) == 1
    viewer = Viewer(recording=rec)
    assert [json.loads(p.metadata)['index'] for p in viewer._pending] == list(range(2, 1026))
    for _ in range(1024):
        viewer.update_panels(time='hidden')
    other = Viewer(recording=rec)
    expect_full(rec._emit, {'op': 'test', 'index': 1026})
    assert len(other._pending) == 1024
    assert json.loads(Viewer(recording=rec)._pending[-1].metadata)['index'] == 1025

    # Reuse one buffer so the byte-limit check doesn't allocate 64 MiB.
    rec = rr.RecordingStream('bytes', send_properties=False)
    viewer = Viewer(recording=rec)
    packet = {'op': 'test', 'data': pa.allocate_buffer(1024 * 1024)}
    with warnings.catch_warnings():
        warnings.simplefilter('ignore', RuntimeWarning)
        for _ in range(63):
            rec._emit(packet)
    assert len(Viewer(recording=rec)._pending) == 31  # metadata counts too
    expect_full(rec._emit, packet)
    assert len(viewer._pending) == 63
    assert viewer._pending_bytes == sum(p.size for p in viewer._pending)


if __name__ == '__main__':
    check_limits()
