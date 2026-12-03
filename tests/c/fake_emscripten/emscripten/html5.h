#ifndef CANVAS_HOST_TEST_EMSCRIPTEN_HTML5_H
#define CANVAS_HOST_TEST_EMSCRIPTEN_HTML5_H

// Minimal host-side WebGL declarations. The definitions live in fakes.cpp.

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

typedef int EMSCRIPTEN_RESULT;
#define EMSCRIPTEN_RESULT_SUCCESS 0

typedef uintptr_t EMSCRIPTEN_WEBGL_CONTEXT_HANDLE;

typedef struct EmscriptenWebGLContextAttributes
{
    bool alpha;
    bool depth;
    bool stencil;
    bool antialias;
    bool premultipliedAlpha;
    bool preserveDrawingBuffer;
    int majorVersion;
    int minorVersion;
} EmscriptenWebGLContextAttributes;

void emscripten_webgl_init_context_attributes(EmscriptenWebGLContextAttributes* attributes);
EMSCRIPTEN_WEBGL_CONTEXT_HANDLE emscripten_webgl_create_context(
    const char* target, const EmscriptenWebGLContextAttributes* attributes);
EMSCRIPTEN_RESULT emscripten_webgl_make_context_current(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context);
EMSCRIPTEN_RESULT emscripten_webgl_destroy_context(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context);

void emscripten_request_animation_frame_loop(bool (*cb)(double time, void* userData),
                                             void* userData);

#ifdef __cplusplus
}
#endif

#endif /* CANVAS_HOST_TEST_EMSCRIPTEN_HTML5_H */
