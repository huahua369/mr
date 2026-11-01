/* libmr public C ABI (M7-00 spike). C11: no SDL types, no C++ types, no
 * C++ exceptions cross this boundary.
 *
 * Frozen contract rules (docs/implementation-checklist.md, M7-00 table 2):
 *   - Types are Mr*, functions mr_*, macros and enumerators MR_*.
 *   - Every struct the host passes begins with uint32_t size; the library
 *     rejects a size smaller than the version it was built against and never
 *     reads fields that an older struct could not have had.
 *   - Handles are opaque. Never take the address of an internal object and
 *     never free a handle yourself: mr_destroy is the only release.
 *   - Whoever allocates frees. Desc structs live on the host stack, handles
 *     are allocated by the library, and error text is copied into host storage.
 *   - All mr_* calls run on one thread. The asset loader's worker never touches
 *     the GPU, and the library never calls back into the host.
 *   - Pipeline variants are created synchronously by the driver, so the set of
 *     drawable variants changes only while loading, never inside a frame.
 */
#ifndef MR_MR_H
#define MR_MR_H

#include <stdint.h>

#include <mr/mr_version.h>

#if defined(_WIN32)
/* Exporting is the only decoration the library needs: a host that links the
 * static form gets plain names, and a host that links mr.lib resolves them
 * through the import library's call thunk. */
#if defined(MR_BUILD_SHARED)
#define MR_API __declspec(dllexport)
#else
#define MR_API
#endif
#elif defined(MR_BUILD_SHARED)
#define MR_API __attribute__((visibility("default")))
#else
#define MR_API
#endif

#if defined(__cplusplus)
extern "C"
{
#endif

    typedef enum MrResult
    {
        MR_OK = 0,
        MR_ERR_INVALID_ARGUMENT = 1,
        /* mr_get_last_error: the buffer was too small, the text was truncated. */
        MR_ERR_OUT_OF_MEMORY = 2,
        MR_ERR_DEVICE_LOST = 3,
        MR_ERR_ASSET = 4,
        MR_ERR_INTERNAL = 5
    } MrResult;

    /* Opaque renderer instance. Created by mr_create, released by mr_destroy. */
    typedef struct MrRenderer MrRenderer;

    typedef struct MrDesc
    {
        uint32_t size;
        /* glTF model to load, or NULL for assets/models/pbr_showcase.glb under
         * asset_root. The library copies it during the call. */
        const char* model_path;
        /* Directory containing assets/, or NULL for the executable directory. */
        const char* asset_root;
        /* SDL_GPU driver name, e.g. "direct3d12" or "vulkan"; NULL keeps the
         * platform default order. */
        const char* driver;
        uint32_t width;
        uint32_t height;
        /* Sample count 1, 2, 4 or 8; 0 keeps the library default. */
        uint32_t msaa;
        /* glTF scene index; negative picks the default scene. */
        int32_t scene_index;
        /* Non-zero creates the convenience window hidden. */
        uint32_t hidden;
    } MrDesc;

#define MR_DESC_INIT                     \
    {                                    \
        (uint32_t)sizeof(MrDesc), 0, 0,  \
        0, 0, 0, 0, -1, 0                \
    }

    /* Creates a renderer with a library-owned convenience window and loads the
     * scene. The host owns the window and the event loop in the attached path,
     * which is not part of this spike. Returns NULL on failure, with the reason
     * available from mr_get_last_error and already on the log. */
    MR_API MrRenderer* mr_create(const MrDesc* desc);

    /* Advances exactly one frame: time step, draw and present. dt_seconds is
     * clamped to 0.1 by the library. MR_OK also covers a frame skipped because
     * the scene is still arriving or the window has no drawable size. */
    MR_API MrResult mr_begin_frame(MrRenderer* renderer, float dt_seconds);

    /* Releases the renderer and everything it owns. NULL is allowed. */
    MR_API void mr_destroy(MrRenderer* renderer);

    /* Copies the last error of this thread's most recent failed call, always
     * NUL-terminating. MR_OK means the whole message fit; a message shorter
     * than the buffer is padded, an empty error string is a valid MR_OK copy. */
    MR_API MrResult mr_get_last_error(char* out, uint32_t capacity);

#if defined(__cplusplus)
}
#endif

#endif
