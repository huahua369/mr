/* libmr SDL interop surface (M7-00 table 0 decision 3, landed by M8-01 batch E6).
 *
 * This is the only public header that names an SDL type, and it still includes
 * no SDL header: the handles cross the boundary as void*. A host that does not
 * include this file sees no trace of SDL in the ABI, which is what keeps mr.h
 * usable from a language binding with no SDL in its link closure.
 *
 * One runtime, not two. A handle only means something to the SDL copy that
 * created it, and the shared form of the library links SDL statically into
 * mr.dll, so a host that links the DLL owns a second SDL copy and a window it
 * created there is not an object the library's SDL can claim. The interop
 * surface is therefore for the static form -- the same facade and mr_core
 * linked into the host's image, so one SDL instance serves both -- and for a
 * host that already holds handles from that runtime. The census that keeps
 * mr.dll free of every SDL import is a promise about the DLL, not about this
 * header, and it is the reason the two forms differ here.
 *
 * Ownership follows the ABI rule (M7-00 table 2): whoever allocates frees. The
 * library claims the window for the GPU device and releases that claim on
 * mr_destroy, but it never destroys a window or a device the host handed over,
 * and it never claims a device it did not create.
 *
 * A host-supplied device has to have been created with what the shader
 * bytecode declares, or the first shader creation fails and mr_create reports
 * it: SPIR-V or DXIL for the platform, and on Vulkan both
 * VK_KHR_shader_draw_parameters (Slang lowers SV_VertexID through
 * gl_BaseVertex) and the storage image read/write without format features
 * (the mip chain writes a format that follows its source level). Those are
 * exactly the options src/gpu/device.cpp requests for its own device, so the
 * cheapest correct host device is one built the same way.
 *
 * Tested with SDL 3.4.14.
 */
#ifndef MR_MR_INTEROP_H
#define MR_MR_INTEROP_H

#include <stddef.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C"
{
#endif

    /* The optional tail descriptor of MrDesc (include/mr/mr.h). mr_create reads
     * the pointer only when MrDesc.size reaches MR_DESC_INTEROP_SIZE, and it
     * reads no field of this struct before checking the size this struct
     * declares for itself -- the same size-first rule, one level down, so a
     * later batch can append to this tail too. */
    typedef struct MrInteropDesc
    {
        uint32_t size;
        /* SDL_Window*, or NULL to let the library create its own convenience
         * window. The host keeps ownership: the window stays alive until after
         * mr_destroy, and the library destroys nothing it did not create.
         * MrDesc.width, MrDesc.height and MrDesc.hidden are ignored on this
         * path, because the host decides the window; the swapchain size comes
         * from SDL_GetWindowSizeInPixels, so a window created without
         * SDL_WINDOW_HIGH_PIXEL_DENSITY renders at its logical size. */
        void* sdl_window;
        /* SDL_GPUDevice*, or NULL to let the library create one against the
         * window above. When it is set, MrDesc.driver is ignored as well: the
         * host picked the driver when it created the device. */
        void* sdl_gpu_device;
    } MrInteropDesc;

    /* The byte span this layout covers: every field. A descriptor declaring
     * less is refused before anything is created. */
#define MR_INTEROP_V0_SIZE \
    ((uint32_t)(offsetof(MrInteropDesc, sdl_gpu_device) + sizeof(((MrInteropDesc*)0)->sdl_gpu_device)))

#define MR_INTEROP_INIT \
    { (uint32_t)sizeof(MrInteropDesc), 0, 0 }

#if defined(__cplusplus)
}
#endif

#endif /* MR_MR_INTEROP_H */
