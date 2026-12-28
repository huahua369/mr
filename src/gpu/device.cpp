#include "gpu/device.h"

#include "core/log.h"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_stdinc.h>

#include <cstdint>
#include <cstring>
#include <limits>
#include <string>

namespace mr::gpu {
namespace {

// Hand-mirrored VkPhysicalDeviceShaderDrawParametersFeatures: sType, pNext, one
// VkBool32. This repository carries no vulkan-headers, and adding the port would
// reopen the M4-06 license census for a three-field ABI struct.
struct DrawParametersFeatures
{
    std::uint32_t sType;
    const void* next;
    std::uint32_t shaderDrawParameters;
};

// VkPhysicalDeviceFeatures mirrored word for word: the 55 VkBool32 fields in the
// order SDL compiles against (src/video/khronos/vulkan/vulkan_core.h in the SDL3
// sources, robustBufferAccess .. inheritedQueries). SDL ORs whatever pointer it is
// handed as one contiguous run between those two fields (SDL_gpu_vulkan.c:11919),
// so the count and the order are load-bearing: a short mirror is read past the end
// and a reordered one flips the wrong feature.
constexpr std::size_t physicalDeviceFeatureCount = 55;
constexpr std::size_t storageImageReadWithoutFormat = 31;
constexpr std::size_t storageImageWriteWithoutFormat = 32;

SDL_GPUDevice* createDevice(SDL_GPUShaderFormat formats, bool debug, const char* driver)
{
    // Slang lowers SV_VertexID to gl_VertexIndex - gl_BaseVertex, so the vertex
    // modules declare SPIR-V Capability DrawParameters. The validation layer
    // rejects that unless the device enabled shaderDrawParameters, and SDL only
    // reads a feature chain from custom Vulkan options at API version 1.1 or
    // above. SDL_gpu_vulkan.c's device_extension_names list is a filter, not a
    // request, so naming VK_KHR_shader_draw_parameters here enables nothing.
    DrawParametersFeatures drawParameters{1000063000U, nullptr, 1U};
    // mip_filter's RWTexture2D destination is a scratch texture whose format follows
    // the source level (R16G16B16A16_FLOAT for sRGB, R8G8B8A8_UNORM otherwise,
    // src/render/mip.cpp:403), so one declared SPIR-V image format cannot cover both
    // and Slang keeps the image Unknown. That leaves the module declaring Capability
    // StorageImageRead/WriteWithoutFormat, which is only legal once the device has
    // enabled the matching features. A driver without them fails physical-device
    // selection here and the caller falls back to D3D12.
    std::uint32_t vk10Features[physicalDeviceFeatureCount]{};
    vk10Features[storageImageReadWithoutFormat] = 1U;
    vk10Features[storageImageWriteWithoutFormat] = 1U;
    SDL_GPUVulkanOptions options{};
    options.vulkan_api_version = 0x401000U;  // VK_MAKE_API_VERSION(0, 1, 1, 0)
    options.feature_list = &drawParameters;
    options.vulkan_10_physical_device_features = vk10Features;

    // Property-for-property what SDL_CreateGPUDevice does through
    // SDL_GPU_FillProperties (SDL_gpu.c:639-665), so only the Vulkan options
    // pointer is new and the D3D12 path keeps its exact defaults.
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    }
    if (formats & SDL_GPU_SHADERFORMAT_DXIL) {
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, true);
    }
    if (formats & SDL_GPU_SHADERFORMAT_MSL) {
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
    }
    if (formats & SDL_GPU_SHADERFORMAT_METALLIB) {
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_METALLIB_BOOLEAN, true);
    }
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug);
    if (driver && *driver) {
        SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, driver);
    }
    if (!driver || SDL_strcmp(driver, "vulkan") == 0) {
        SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &options);
    }
    SDL_GPUDevice* device = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return device;
}

std::string lastError(const char* context)
{
    std::string error(context);
    const char* sdlError = SDL_GetError();
    if (sdlError && *sdlError) {
        error.append(": ");
        error.append(sdlError);
    }
    return error;
}

const char* formatName(SDL_GPUShaderFormat format)
{
    switch (format) {
    case SDL_GPU_SHADERFORMAT_DXBC: return "DXBC";
    case SDL_GPU_SHADERFORMAT_DXIL: return "DXIL";
    case SDL_GPU_SHADERFORMAT_MSL: return "MSL";
    case SDL_GPU_SHADERFORMAT_METALLIB: return "METALLIB";
    case SDL_GPU_SHADERFORMAT_SPIRV: return "SPIR-V";
    default: return "unknown";
    }
}

const char* textureFormatName(SDL_GPUTextureFormat format)
{
    switch (format) {
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT: return "R16G16B16A16_FLOAT";
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT: return "D32_FLOAT";
    default: return "other";
    }
}

std::size_t mipByteSize(const Device::TextureMipData& mip)
{
    return mip.byteSize != 0
        ? mip.byteSize
        : static_cast<std::size_t>(mip.width) * mip.height * 4;
}

// SDL compares the requested backend against its own names -- "direct3d12" and
// "vulkan" on this platform -- verbatim, and reports a mismatch as "driver
// unsupported" before it ever tries a device. The short spelling is what hosts
// and command lines usually type, so accept it instead of failing at create.
const char* normalizedDriverName(const char* name)
{
    if (name && SDL_strcasecmp(name, "d3d12") == 0) {
        return "direct3d12";
    }
    return name;
}

}

Device::~Device()
{
    destroy();
}

bool Device::create(SDL_Window* window, const DeviceConfig& config, std::string& error)
{
    destroy();
    window_ = window;

#if defined(__APPLE__)
    // Apple builds books only metallib products; asking for MSL as well would
    // let the selection chain pick .msl files this build never emits (M4-03).
    const SDL_GPUShaderFormat requestedFormats = SDL_GPU_SHADERFORMAT_METALLIB;
#else
    const SDL_GPUShaderFormat requestedFormats =
        SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV;
#endif

    bool debug = config.debug;
    for (int attempt = 0; attempt < 2 && !device_; ++attempt) {
        if (config.driver) {
            const char* requestedDriver = normalizedDriverName(config.driver);
            if (requestedDriver != config.driver) {
                logInfo("Driver alias '%s' mapped to '%s'", config.driver, requestedDriver);
            }
            device_ = createDevice(requestedFormats, debug, requestedDriver);
            if (!device_) {
                logWarn("GPU device creation failed for driver '%s': %s", requestedDriver, SDL_GetError());
            }
        } else {
#ifdef _WIN32
            device_ = createDevice(requestedFormats, debug, "vulkan");
            if (!device_) {
                logWarn("Vulkan device creation failed: %s", SDL_GetError());
                device_ = createDevice(requestedFormats, debug, "direct3d12");
                if (!device_) {
                    logWarn("D3D12 device creation failed: %s", SDL_GetError());
                }
            }
#else
            device_ = createDevice(requestedFormats, debug, nullptr);
#endif
        }

        if (device_) {
            break;
        }

        if (debug) {
            logWarn("Retrying GPU device creation without the debug layer.");
            debug = false;
        }
    }

    if (!device_) {
#if defined(_WIN32)
        error = "Could not create a GPU device. Update the graphics driver, install the D3D12 Graphics Tools optional feature, or try again outside a remote desktop session.";
#elif defined(__APPLE__)
        error = "Could not create a GPU device. Update macOS, use a machine with Metal support, or run again outside a virtual machine.";
#else
        error = "Could not create a GPU device. Update the Vulkan runtime and graphics driver, or point VK_ICD_FILENAMES at a working Vulkan ICD.";
#endif
        return false;
    }
    deviceOwned_ = true;

    return configure(window, config, error);
}

bool Device::adopt(
    SDL_GPUDevice* device,
    SDL_Window* window,
    const DeviceConfig& config,
    std::string& error)
{
    destroy();
    if (!device || !window) {
        // The claim needs both halves: a device with no window to present to is
        // not a renderer, and a window with no device is create()'s own path.
        error = "Could not adopt the host's GPU device: a window and a device are both required.";
        return false;
    }
    device_ = device;
    // Ownership stays with the host, so destroy() releases the swapchain claim
    // and the ledger but never calls SDL_DestroyGPUDevice.
    deviceOwned_ = false;
    logInfo("GPU device adopted from host: %s", SDL_GetGPUDeviceDriver(device_));

    return configure(window, config, error);
}

bool Device::configure(SDL_Window* window, const DeviceConfig& config, std::string& error)
{
    window_ = window;

    const SDL_GPUShaderFormat availableFormats = SDL_GetGPUShaderFormats(device_);
#if defined(__APPLE__)
    // METALLIB wins over MSL so a device advertising both cannot select the
    // .msl extension this build has no files for (M4-03).
    if (availableFormats & SDL_GPU_SHADERFORMAT_METALLIB) {
        shaderFormat_ = SDL_GPU_SHADERFORMAT_METALLIB;
    } else if (availableFormats & SDL_GPU_SHADERFORMAT_MSL) {
        shaderFormat_ = SDL_GPU_SHADERFORMAT_MSL;
    } else {
        error = "The GPU device does not support the metallib shader format this build provides.";
        destroy();
        return false;
    }
#else
    if (availableFormats & SDL_GPU_SHADERFORMAT_DXIL) {
        shaderFormat_ = SDL_GPU_SHADERFORMAT_DXIL;
    } else if (availableFormats & SDL_GPU_SHADERFORMAT_SPIRV) {
        shaderFormat_ = SDL_GPU_SHADERFORMAT_SPIRV;
    } else if (availableFormats & SDL_GPU_SHADERFORMAT_MSL) {
        shaderFormat_ = SDL_GPU_SHADERFORMAT_MSL;
    } else if (availableFormats & SDL_GPU_SHADERFORMAT_METALLIB) {
        shaderFormat_ = SDL_GPU_SHADERFORMAT_METALLIB;
    } else {
        error = "The GPU device does not support any shader format this build can provide (DXIL or SPIR-V).";
        destroy();
        return false;
    }
#endif

    // Apple Silicon has no BC formats; the KTX2 decoder is forced to RGBA8 and
    // the reason has to be visible so it is not mistaken for --no-ktx2 (M4-03).
    supportsBc7_ = SDL_GPUTextureSupportsFormat(
        device_,
        SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM,
        SDL_GPU_TEXTURETYPE_2D,
        SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!supportsBc7_) {
        logWarn("KTX2: BC7 is not supported on this device; decoding to RGBA8.");
    }
#if defined(__APPLE__)
    else {
        // Apple's paravirtual Metal driver can report BC7 support even though
        // physical Apple Silicon GPUs do not; make the probed branch visible.
        logInfo("KTX2: BC7 supported on this device; native BC7 path.");
    }
#endif

    if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
        error = lastError("SDL_ClaimWindowForGPUDevice failed");
        destroy();
        return false;
    }
    windowClaimed_ = true;

    SDL_GPUPresentMode presentMode = config.vsync
        ? SDL_GPU_PRESENTMODE_VSYNC
        : SDL_GPU_PRESENTMODE_IMMEDIATE;
    if (!SDL_WindowSupportsGPUPresentMode(device_, window_, presentMode)) {
        logWarn("Present mode %s is not supported; falling back to VSync.",
            config.vsync ? "VSYNC" : "IMMEDIATE");
        presentMode = SDL_GPU_PRESENTMODE_VSYNC;
    }

    if (!SDL_SetGPUSwapchainParameters(
            device_,
            window_,
            SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
            presentMode)) {
        error = lastError("SDL_SetGPUSwapchainParameters failed");
        destroy();
        return false;
    }

    swapchainFormat_ = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    if (swapchainFormat_ == SDL_GPU_TEXTUREFORMAT_INVALID) {
        error = lastError("Could not query the swapchain texture format");
        destroy();
        return false;
    }

    if (!SDL_SetGPUAllowedFramesInFlight(device_, 2)) {
        logWarn("Could not limit frames in flight to 2: %s", SDL_GetError());
    }

    logInfo("GPU driver: %s", SDL_GetGPUDeviceDriver(device_));
    const SDL_PropertiesID properties = SDL_GetGPUDeviceProperties(device_);
    if (properties) {
        const char* deviceName = SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_NAME_STRING, "unknown");
        const char* driverVersion = SDL_GetStringProperty(properties, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, "unknown");
        logInfo("GPU: %s (driver version %s)", deviceName, driverVersion);
    }
    logInfo("Shader format: %s (available mask 0x%x)", formatName(shaderFormat_), static_cast<unsigned>(availableFormats));
    logInfo("Swapchain format: %s, composition SDR, present mode %s",
        textureFormatName(swapchainFormat_),
        presentMode == SDL_GPU_PRESENTMODE_VSYNC ? "VSYNC" : "IMMEDIATE");
    return true;
}

void Device::destroy()
{
    if (device_) {
        SDL_WaitForGPUIdle(device_);
        if (windowClaimed_ && window_) {
            SDL_ReleaseWindowFromGPUDevice(device_, window_);
        }
        logResourceLedger(device_);
        forgetResourceLedger(device_);
        if (deviceOwned_) {
            SDL_DestroyGPUDevice(device_);
        }
    }
    device_ = nullptr;
    window_ = nullptr;
    windowClaimed_ = false;
    deviceOwned_ = false;
    shaderFormat_ = SDL_GPU_SHADERFORMAT_INVALID;
    swapchainFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    supportsBc7_ = false;
}

int Device::liveResourceCount() const
{
    return device_ ? ::mr::gpu::liveResourceCount(device_) : 0;
}

const char* Device::shaderExtension() const
{
    switch (shaderFormat_) {
    case SDL_GPU_SHADERFORMAT_DXIL: return "dxil";
    case SDL_GPU_SHADERFORMAT_SPIRV: return "spv";
    case SDL_GPU_SHADERFORMAT_MSL: return "msl";
    case SDL_GPU_SHADERFORMAT_METALLIB: return "metallib";
    default: return "";
    }
}

const char* Device::shaderFormatName() const
{
    return formatName(shaderFormat_);
}

bool Device::acquireSwapchain(
    SDL_GPUCommandBuffer* commandBuffer,
    SDL_GPUTexture** texture,
    Uint32* width,
    Uint32* height) const
{
    return SDL_AcquireGPUSwapchainTexture(commandBuffer, window_, texture, width, height);
}

bool Device::createShader(
    const std::string& path,
    SDL_GPUShaderStage stage,
    const char* entrypoint,
    Uint32 numSamplers,
    Uint32 numUniformBuffers,
    Shader& shader,
    std::string& error,
    Uint32 numStorageBuffers) const
{
    if (!device_) {
        error = "Cannot create a shader without a GPU device.";
        return false;
    }

    size_t fileSize = 0;
    void* fileData = SDL_LoadFile(path.c_str(), &fileSize);
    if (!fileData) {
        error = lastError(("SDL_LoadFile failed for " + path).c_str());
        return false;
    }

    SDL_GPUShaderCreateInfo createInfo{};
    createInfo.code_size = fileSize;
    createInfo.code = static_cast<const Uint8*>(fileData);
    createInfo.entrypoint = entrypoint;
    createInfo.format = shaderFormat_;
    createInfo.stage = stage;
    createInfo.num_samplers = numSamplers;
    createInfo.num_uniform_buffers = numUniformBuffers;
    createInfo.num_storage_buffers = numStorageBuffers;

    SDL_GPUShader* handle = SDL_CreateGPUShader(device_, &createInfo);
    SDL_free(fileData);

    if (!handle) {
        error = lastError(("SDL_CreateGPUShader failed for " + path).c_str());
        return false;
    }

    shader = Shader(device_, handle);
    return true;
}

bool Device::createComputePipeline(
    const std::string& path,
    const char* entrypoint,
    Uint32 numSamplers,
    Uint32 numUniformBuffers,
    Uint32 numReadwriteStorageTextures,
    Uint32 numReadonlyStorageBuffers,
    Uint32 numReadwriteStorageBuffers,
    Uint32 threadcountX,
    Uint32 threadcountY,
    Uint32 threadcountZ,
    ComputePipeline& pipeline,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot create a compute pipeline without a GPU device.";
        return false;
    }

    size_t fileSize = 0;
    void* fileData = SDL_LoadFile(path.c_str(), &fileSize);
    if (!fileData) {
        error = lastError(("SDL_LoadFile failed for " + path).c_str());
        return false;
    }

    SDL_GPUComputePipelineCreateInfo createInfo{};
    createInfo.code_size = fileSize;
    createInfo.code = static_cast<const Uint8*>(fileData);
    createInfo.entrypoint = entrypoint;
    createInfo.format = shaderFormat_;
    createInfo.num_samplers = numSamplers;
    createInfo.num_uniform_buffers = numUniformBuffers;
    createInfo.num_readwrite_storage_textures = numReadwriteStorageTextures;
    createInfo.num_readonly_storage_buffers = numReadonlyStorageBuffers;
    createInfo.num_readwrite_storage_buffers = numReadwriteStorageBuffers;
    createInfo.threadcount_x = threadcountX;
    createInfo.threadcount_y = threadcountY;
    createInfo.threadcount_z = threadcountZ;

    SDL_GPUComputePipeline* handle = SDL_CreateGPUComputePipeline(device_, &createInfo);
    SDL_free(fileData);

    if (!handle) {
        error = lastError(("SDL_CreateGPUComputePipeline failed for " + path).c_str());
        return false;
    }

    pipeline = ComputePipeline(device_, handle);
    return true;
}

bool Device::createBufferWithData(
    SDL_GPUBufferUsageFlags usage,
    const void* data,
    Uint32 size,
    Buffer& buffer,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot create a buffer without a GPU device.";
        return false;
    }

    SDL_GPUBufferCreateInfo bufferInfo{};
    bufferInfo.usage = usage;
    bufferInfo.size = size;
    SDL_GPUBuffer* bufferHandle = SDL_CreateGPUBuffer(device_, &bufferInfo);
    if (!bufferHandle) {
        error = lastError("SDL_CreateGPUBuffer failed");
        return false;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = size;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transferInfo);
    if (!transfer) {
        SDL_ReleaseGPUBuffer(device_, bufferHandle);
        error = lastError("SDL_CreateGPUTransferBuffer failed");
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUBuffer(device_, bufferHandle);
        error = lastError("SDL_MapGPUTransferBuffer failed");
        return false;
    }
    std::memcpy(mapped, data, size);
    SDL_UnmapGPUTransferBuffer(device_, transfer);

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUBuffer(device_, bufferHandle);
        error = lastError("SDL_AcquireGPUCommandBuffer failed");
        return false;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    const SDL_GPUTransferBufferLocation source{ transfer, 0 };
    const SDL_GPUBufferRegion destination{ bufferHandle, 0, size };
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUBuffer(device_, bufferHandle);
        error = lastError("SDL_SubmitGPUCommandBufferAndAcquireFence failed");
        return false;
    }
    const bool waited = SDL_WaitForGPUFences(device_, true, &fence, 1);
    SDL_ReleaseGPUFence(device_, fence);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);

    if (!waited) {
        SDL_ReleaseGPUBuffer(device_, bufferHandle);
        error = lastError("SDL_WaitForGPUFences failed");
        return false;
    }

    buffer = Buffer(device_, bufferHandle);
    return true;
}

bool Device::createTextureWithPixels(
    SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage,
    Uint32 width,
    Uint32 height,
    const void* rgbaPixels,
    Texture& texture,
    std::string& error) const
{
    const TextureMipData mip{ rgbaPixels, width, height };
    return createTextureWithRgba8Mips(format, usage, &mip, 1, texture, error);
}

bool Device::createTextureWithRgba8Mips(
    SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage,
    const TextureMipData* mips,
    Uint32 mipCount,
    Texture& texture,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot create a texture without a GPU device.";
        return false;
    }
    if (!mips || mipCount == 0 || mips[0].width == 0 || mips[0].height == 0) {
        error = "Texture upload requires at least one non-empty mip level.";
        return false;
    }

    std::size_t totalBytes = 0;
    for (Uint32 level = 0; level < mipCount; ++level) {
        if (!mips[level].pixels || mips[level].width == 0 || mips[level].height == 0) {
            error = "Texture mip level " + std::to_string(level) + " is empty.";
            return false;
        }
        totalBytes += mipByteSize(mips[level]);
    }
    if (totalBytes > std::numeric_limits<Uint32>::max()) {
        error = "Texture upload exceeds the maximum transfer buffer size.";
        return false;
    }

    SDL_GPUTextureCreateInfo textureInfo{};
    textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
    textureInfo.format = format;
    textureInfo.usage = usage;
    textureInfo.width = mips[0].width;
    textureInfo.height = mips[0].height;
    textureInfo.layer_count_or_depth = 1;
    textureInfo.num_levels = mipCount;
    textureInfo.sample_count = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture* textureHandle = SDL_CreateGPUTexture(device_, &textureInfo);
    if (!textureHandle) {
        error = lastError("SDL_CreateGPUTexture failed");
        return false;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = static_cast<Uint32>(totalBytes);
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transferInfo);
    if (!transfer) {
        SDL_ReleaseGPUTexture(device_, textureHandle);
        error = lastError("SDL_CreateGPUTransferBuffer failed");
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTexture(device_, textureHandle);
        error = lastError("SDL_MapGPUTransferBuffer failed");
        return false;
    }

    auto* destinationBytes = static_cast<std::uint8_t*>(mapped);
    std::size_t offset = 0;
    for (Uint32 level = 0; level < mipCount; ++level) {
        const std::size_t levelBytes = mipByteSize(mips[level]);
        std::memcpy(destinationBytes + offset, mips[level].pixels, levelBytes);
        offset += levelBytes;
    }
    SDL_UnmapGPUTransferBuffer(device_, transfer);

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTexture(device_, textureHandle);
        error = lastError("SDL_AcquireGPUCommandBuffer failed");
        return false;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    offset = 0;
    for (Uint32 level = 0; level < mipCount; ++level) {
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer;
        source.offset = static_cast<Uint32>(offset);
        // Zero means "tightly packed", which is the layout above. An explicit
        // width is illegal for the tail of a block-compressed chain on Vulkan:
        // a 2- or 1-texel BC7 level is not a multiple of the block extent
        // (VUID-vkCmdCopyBufferToImage-bufferRowLength-09106, and -09107 for the
        // height). D3D12 substitutes the region extent itself, so its pitch math
        // is exactly what it computed from these two numbers before
        // (SDL_gpu_d3d12.c:6015-6021).
        source.pixels_per_row = 0;
        source.rows_per_layer = 0;

        SDL_GPUTextureRegion destination{};
        destination.texture = textureHandle;
        destination.mip_level = level;
        destination.layer = 0;
        destination.x = 0;
        destination.y = 0;
        destination.z = 0;
        destination.w = mips[level].width;
        destination.h = mips[level].height;
        destination.d = 1;

        SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
        offset += mipByteSize(mips[level]);
    }
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        SDL_ReleaseGPUTexture(device_, textureHandle);
        error = lastError("SDL_SubmitGPUCommandBufferAndAcquireFence failed");
        return false;
    }
    const bool waited = SDL_WaitForGPUFences(device_, true, &fence, 1);
    SDL_ReleaseGPUFence(device_, fence);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);

    if (!waited) {
        SDL_ReleaseGPUTexture(device_, textureHandle);
        error = lastError("SDL_WaitForGPUFences failed");
        return false;
    }

    texture = Texture(device_, textureHandle);
    return true;
}

bool Device::createBuffer(
    SDL_GPUBufferUsageFlags usage,
    Uint32 size,
    Buffer& buffer,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot create a buffer without a GPU device.";
        return false;
    }
    if (size == 0) {
        error = "Cannot create a zero-sized buffer.";
        return false;
    }

    SDL_GPUBufferCreateInfo bufferInfo{};
    bufferInfo.usage = usage;
    bufferInfo.size = size;
    SDL_GPUBuffer* bufferHandle = SDL_CreateGPUBuffer(device_, &bufferInfo);
    if (!bufferHandle) {
        error = lastError("SDL_CreateGPUBuffer failed");
        return false;
    }

    buffer = Buffer(device_, bufferHandle);
    return true;
}

bool Device::uploadBufferRange(
    const Buffer& buffer,
    Uint32 destinationOffset,
    const void* data,
    Uint32 size,
    PendingUpload& upload,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot upload without a GPU device.";
        return false;
    }
    if (!buffer.get()) {
        error = "Cannot upload into a buffer that does not exist.";
        return false;
    }
    if (!data || size == 0) {
        error = "Buffer range upload requires data and a non-zero size.";
        return false;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = size;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transferInfo);
    if (!transfer) {
        error = lastError("SDL_CreateGPUTransferBuffer failed");
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_MapGPUTransferBuffer failed");
        return false;
    }
    std::memcpy(mapped, data, size);
    SDL_UnmapGPUTransferBuffer(device_, transfer);

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_AcquireGPUCommandBuffer failed");
        return false;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    const SDL_GPUTransferBufferLocation source{ transfer, 0 };
    const SDL_GPUBufferRegion destination{ buffer.get(), destinationOffset, size };
    SDL_UploadToGPUBuffer(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_SubmitGPUCommandBufferAndAcquireFence failed");
        return false;
    }

    // Deliberately not waited on: the queue already orders this copy ahead of
    // any draw submitted afterwards, so only the staging buffer needs a fence.
    upload = PendingUpload{ TransferBuffer(device_, transfer), Fence(device_, fence), size };
    return true;
}

bool Device::createTextureWithMipLevels(
    SDL_GPUTextureFormat format,
    SDL_GPUTextureUsageFlags usage,
    Uint32 width,
    Uint32 height,
    Uint32 mipCount,
    Texture& texture,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot create a texture without a GPU device.";
        return false;
    }
    if (width == 0 || height == 0 || mipCount == 0) {
        error = "Texture creation needs a size and at least one mip level.";
        return false;
    }

    SDL_GPUTextureCreateInfo textureInfo{};
    textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
    textureInfo.format = format;
    textureInfo.usage = usage;
    textureInfo.width = width;
    textureInfo.height = height;
    textureInfo.layer_count_or_depth = 1;
    textureInfo.num_levels = mipCount;
    textureInfo.sample_count = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture* textureHandle = SDL_CreateGPUTexture(device_, &textureInfo);
    if (!textureHandle) {
        error = lastError("SDL_CreateGPUTexture failed");
        return false;
    }

    texture = Texture(device_, textureHandle);
    return true;
}

bool Device::uploadTextureMipLevels(
    const Texture& texture,
    const TextureMipData* mips,
    Uint32 firstMip,
    Uint32 mipCount,
    PendingUpload& upload,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot upload without a GPU device.";
        return false;
    }
    if (!texture.get()) {
        error = "Cannot upload into a texture that does not exist.";
        return false;
    }
    if (!mips || mipCount == 0) {
        error = "Texture mip upload needs at least one level.";
        return false;
    }

    std::size_t totalBytes = 0;
    for (Uint32 level = 0; level < mipCount; ++level) {
        const TextureMipData& mip = mips[level];
        if (!mip.pixels || mip.width == 0 || mip.height == 0) {
            error = "Texture mip level " + std::to_string(firstMip + level) + " is empty.";
            return false;
        }
        totalBytes += mipByteSize(mip);
    }
    if (totalBytes > std::numeric_limits<Uint32>::max()) {
        error = "Texture mip upload exceeds the maximum transfer buffer size.";
        return false;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = static_cast<Uint32>(totalBytes);
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transferInfo);
    if (!transfer) {
        error = lastError("SDL_CreateGPUTransferBuffer failed");
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_MapGPUTransferBuffer failed");
        return false;
    }

    auto* destinationBytes = static_cast<std::uint8_t*>(mapped);
    std::size_t offset = 0;
    for (Uint32 level = 0; level < mipCount; ++level) {
        const TextureMipData& mip = mips[level];
        const std::size_t levelBytes = mipByteSize(mip);
        std::memcpy(destinationBytes + offset, mip.pixels, levelBytes);
        offset += levelBytes;
    }
    SDL_UnmapGPUTransferBuffer(device_, transfer);

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_AcquireGPUCommandBuffer failed");
        return false;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    offset = 0;
    for (Uint32 level = 0; level < mipCount; ++level) {
        const TextureMipData& mip = mips[level];
        const std::size_t levelBytes = mipByteSize(mip);

        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer;
        source.offset = static_cast<Uint32>(offset);
        // Tightly packed, as in createTextureWithRgba8Mips: the levels were
        // memcpy'd back to back, and a block-compressed tail must not describe a
        // row length that is not a multiple of its block extent.
        source.pixels_per_row = 0;
        source.rows_per_layer = 0;

        SDL_GPUTextureRegion destination{};
        destination.texture = texture.get();
        destination.mip_level = firstMip + level;
        destination.layer = 0;
        destination.x = 0;
        destination.y = 0;
        destination.z = 0;
        destination.w = mip.width;
        destination.h = mip.height;
        destination.d = 1;

        SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
        offset += levelBytes;
    }
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_SubmitGPUCommandBufferAndAcquireFence failed");
        return false;
    }

    upload = PendingUpload{ TransferBuffer(device_, transfer), Fence(device_, fence),
        static_cast<Uint32>(totalBytes) };
    return true;
}

bool Device::uploadComplete(const PendingUpload& upload) const
{
    if (!upload.fence) {
        return true;
    }
    return SDL_QueryGPUFence(device_, upload.fence.get());
}

bool Device::releaseUpload(PendingUpload& upload, std::string& error) const
{
    if (!upload.fence) {
        upload = PendingUpload{};
        return true;
    }

    SDL_GPUFence* raw = upload.fence.get();
    const bool waited = SDL_WaitForGPUFences(device_, true, &raw, 1);
    upload = PendingUpload{};
    if (!waited) {
        error = lastError("SDL_WaitForGPUFences failed");
        return false;
    }
    return true;
}

bool Device::downloadTextureLevel(
    const Texture& texture,
    Uint32 mipLevel,
    Uint32 width,
    Uint32 height,
    std::vector<std::uint8_t>& pixels,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot download without a GPU device.";
        return false;
    }
    if (!texture.get() || width == 0 || height == 0) {
        error = "Texture download needs an existing texture and a size.";
        return false;
    }

    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    if (bytes > std::numeric_limits<Uint32>::max()) {
        error = "Texture download exceeds the maximum transfer buffer size.";
        return false;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = static_cast<Uint32>(bytes);
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transferInfo);
    if (!transfer) {
        error = lastError("SDL_CreateGPUTransferBuffer failed");
        return false;
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_AcquireGPUCommandBuffer failed");
        return false;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    SDL_GPUTextureRegion source{};
    source.texture = texture.get();
    source.mip_level = mipLevel;
    source.layer = 0;
    source.x = 0;
    source.y = 0;
    source.z = 0;
    source.w = width;
    source.h = height;
    source.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer;
    destination.offset = 0;
    destination.pixels_per_row = width;
    destination.rows_per_layer = height;
    SDL_DownloadFromGPUTexture(copyPass, &source, &destination);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_SubmitGPUCommandBufferAndAcquireFence failed");
        return false;
    }
    const bool waited = SDL_WaitForGPUFences(device_, true, &fence, 1);
    SDL_ReleaseGPUFence(device_, fence);
    if (!waited) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_WaitForGPUFences failed");
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_MapGPUTransferBuffer failed");
        return false;
    }
    pixels.resize(bytes);
    std::memcpy(pixels.data(), mapped, bytes);
    SDL_UnmapGPUTransferBuffer(device_, transfer);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);
    return true;
}

// Blocking buffer readback for --cull-probe; mirrors downloadTextureLevel's
// transfer + fence + map + release sequence.
bool Device::downloadBufferRange(
    const Buffer& buffer,
    Uint32 offset,
    Uint32 size,
    std::vector<std::uint8_t>& bytes,
    std::string& error) const
{
    if (!device_) {
        error = "Cannot download without a GPU device.";
        return false;
    }
    if (!buffer.get() || size == 0) {
        error = "Buffer download needs an existing buffer and a byte count.";
        return false;
    }

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = size;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device_, &transferInfo);
    if (!transfer) {
        error = lastError("SDL_CreateGPUTransferBuffer failed");
        return false;
    }

    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device_);
    if (!command) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_AcquireGPUCommandBuffer failed");
        return false;
    }

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(command);
    SDL_GPUBufferRegion source{};
    source.buffer = buffer.get();
    source.offset = offset;
    source.size = size;
    SDL_GPUTransferBufferLocation destination{};
    destination.transfer_buffer = transfer;
    destination.offset = 0;
    SDL_DownloadFromGPUBuffer(copyPass, &source, &destination);
    SDL_EndGPUCopyPass(copyPass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_SubmitGPUCommandBufferAndAcquireFence failed");
        return false;
    }
    const bool waited = SDL_WaitForGPUFences(device_, true, &fence, 1);
    SDL_ReleaseGPUFence(device_, fence);
    if (!waited) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_WaitForGPUFences failed");
        return false;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device_, transfer, false);
    if (!mapped) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
        error = lastError("SDL_MapGPUTransferBuffer failed");
        return false;
    }
    bytes.resize(size);
    std::memcpy(bytes.data(), mapped, size);
    SDL_UnmapGPUTransferBuffer(device_, transfer);
    SDL_ReleaseGPUTransferBuffer(device_, transfer);
    return true;
}

}
