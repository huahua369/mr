// sample/editor/main.cpp — E03 Outliner 与选择同步
//
// 里程碑目标（E01 脚手架 + E02 视口嵌入之上）：
//   1. outliner 接 mr 场景树（outliner_bridge 的 virtual row source）
//   2. 视口左键 queryRay 点选 / 框选，选中集在 outliner 与视口间双向同步
//   3. vgui 轨道相机每帧写回 mr 主视口（拾取射线与渲染同相机）
//   4. 行内重命名（显示层）、可见/锁定切换、右键复制/删除/聚焦
//   5. 主循环 + 账本 0 live
//
// 关键约束：两个库共用一个 SDL_Window 与一个 SDL_GPUDevice。mr 只在
// Host 模式提交自己的 viewport 帧，swapchain 由 vgui 的 end_frame 独占。

#include "core/log.h"
#include "core/incident.h"
#include "gpu/device.h"
#include "gpu/ledger.h"
#include "platform/window.h"
#include "render/renderer.h"
#include "asset/animation.h"
#include "asset/gltf_write.h"
#include "asset/pack.h"

#include "outliner_bridge.h"
#include "inspector_bridge.h"
#include "gizmo_bridge.h"
#include "commands.h"
#include "asset_bridge.h"
#include "timeline_bridge.h"
#include "scene_document.h"
#include "physics_bridge.h"
#include "view_math.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_main.h>

#include <cmath>
#include <cstring>

#include <vgui/backend/vgui_multiwindow.h>
#include <vgui/backend/vgui_sdl3.h>
#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/viewport_view.h>
#include <vgui/file_dialog.h>
#include <vgui/vgui.h>

#include <glm/glm.hpp>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <nlohmann/json.hpp>

namespace {

std::string fileNameForLog(const std::string& path)
{
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// M20-02：把编辑态烘成自包含 .mrpkg——scene.gltf（scene 标记条目）+
// scene.bin + glTF 引用的每张图。条目名 = glTF 内部的相对 URI，解包即得
// 可直接打开的目录束。烘焙在 <pkg>.bake 临时目录完成后打包删除；图像的
// 相对 URI 可能带 ../（源资产在包外），先改写成平铺本地名 imgN.ext 再
// 入包——包名字规则禁 '..'，改写后 glTF 与包内名字保持一致。
bool exportPackage(const mr::asset::Scene& scene,
    const std::string& packagePath, std::string& error, std::string& report)
{
    namespace fs = std::filesystem;
    const fs::path bakeDir = fs::path(packagePath + ".bake");
    std::error_code ec;
    fs::remove_all(bakeDir, ec);
    fs::create_directories(bakeDir, ec);
    if (ec)
    {
        error = "create bake dir failed: " + ec.message();
        return false;
    }
    const std::string gltfPath = (bakeDir / "scene.gltf").generic_string();
    if (!mr::asset::writeGltf(scene, gltfPath, error))
        return false;

    // 解析烘焙产物，把图像相对 URI 平铺化（img0.ktx2 …），buffer 的
    // scene.bin 本就是本地名。重写 JSON 后再入包。
    nlohmann::json doc;
    {
        std::ifstream in(gltfPath, std::ios::binary);
        try
        {
            in >> doc;
        }
        catch (const std::exception& e)
        {
            error = std::string("parse baked gltf failed: ") + e.what();
            return false;
        }
    }
    struct Ref
    {
        std::string name;
        std::string source; // 解析回的真实文件（可能带 ../）
        mr::asset::PackEntryType type;
    };
    std::vector<Ref> refs;
    if (doc.contains("images"))
    {
        int index = 0;
        for (auto& image : doc["images"])
        {
            if (!image.contains("uri") || image["uri"].get<std::string>().empty())
                continue;
            const std::string uri = image["uri"].get<std::string>();
            const fs::path resolved = fs::weakly_canonical(
                fs::path(bakeDir) / fs::path(uri), ec);
            const std::size_t dot = uri.find_last_of('.');
            const std::string ext = dot == std::string::npos
                ? std::string() : uri.substr(dot);
            const std::string local = "img" + std::to_string(index++) + ext;
            image["uri"] = local;
            refs.push_back({local, resolved.generic_string(),
                ext == ".ktx2" ? mr::asset::PackEntryType::ktx2
                               : mr::asset::PackEntryType::other});
        }
        std::ofstream out(gltfPath, std::ios::binary);
        out << doc.dump();
    }
    if (doc.contains("buffers"))
    {
        for (const auto& buffer : doc["buffers"])
        {
            if (!buffer.contains("uri")
                || buffer["uri"].get<std::string>().empty())
                continue;
            const std::string uri = buffer["uri"].get<std::string>();
            refs.push_back({uri, (fs::path(bakeDir) / fs::path(uri))
                    .generic_string(),
                mr::asset::PackEntryType::other});
        }
    }

    mr::asset::PackWriter writer;
    const auto stage = [&writer](const std::string& name,
        const std::string& path, mr::asset::PackEntryType type,
        std::string& err) -> bool
    {
        std::size_t byteCount = 0;
        void* data = SDL_LoadFile(path.c_str(), &byteCount);
        if (!data)
        {
            err = "SDL_LoadFile failed for " + path + ": " + SDL_GetError();
            return false;
        }
        const bool ok = writer.addEntry(name, type,
            static_cast<const std::uint8_t*>(data), byteCount, err);
        SDL_free(data);
        return ok;
    };
    if (!stage("scene.gltf", gltfPath, mr::asset::PackEntryType::scene, error))
        return false;
    for (const Ref& ref : refs)
        if (!stage(ref.name, ref.source, ref.type, error))
            return false;
    if (!writer.write(packagePath, error))
        return false;
    fs::remove_all(bakeDir, ec);
    report = std::to_string(1 + refs.size()) + " entries, "
        + std::to_string(fs::file_size(fs::path(packagePath), ec)) + " bytes";
    return true;
}

struct Options
{
    int width = 1280;
    int height = 800;
    int frames = 0;       // 0 = run until Quit
    bool hidden = false;
    bool selftestPick = false;
    bool selftestStructure = false;
    bool selftestAsset = false;
    bool selftestTimeline = false;
    bool selftestFile = false;
    bool selftestPlay = false;
    bool selftestSerialize = false;
    bool selftestClips = false;
    bool selftestPhysics = false;
    bool selftestExport = false;
    bool selftestPack = false;
    std::string model;
    std::string assetRoot;
};

bool parseOptions(int argc, char** argv, Options& options)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string_view a = argv[i];
        if (a == "--width") { if (i + 1 < argc) options.width = std::stoi(argv[++i]); else return false; }
        else if (a == "--height") { if (i + 1 < argc) options.height = std::stoi(argv[++i]); else return false; }
        else if (a == "--frames") { if (i + 1 < argc) options.frames = std::stoi(argv[++i]); else return false; }
        else if (a == "--hidden") options.hidden = true;
        else if (a == "--selftest-pick") options.selftestPick = true;
        else if (a == "--selftest-structure") options.selftestStructure = true;
        else if (a == "--selftest-asset") options.selftestAsset = true;
        else if (a == "--selftest-timeline") options.selftestTimeline = true;
        else if (a == "--selftest-file") options.selftestFile = true;
        else if (a == "--selftest-play") options.selftestPlay = true;
        else if (a == "--selftest-serialize") options.selftestSerialize = true;
        else if (a == "--selftest-clips") options.selftestClips = true;
        else if (a == "--selftest-physics") options.selftestPhysics = true;
        else if (a == "--selftest-export") options.selftestExport = true;
        else if (a == "--selftest-pack") options.selftestPack = true;
        else if (a == "--model") { if (i + 1 < argc) options.model = argv[++i]; else return false; }
        else if (a == "--asset-root") { if (i + 1 < argc) options.assetRoot = argv[++i]; else return false; }
        else if (a == "--help" || a == "-?")
        {
            std::fputs(
                "mr_editor — E03 outliner + selection sync (mr host texture inside vgui editor shell)\n"
                "  --width N      window width (default 1280)\n"
                "  --height N     window height (default 800)\n"
                "  --frames N     exit after N frames (0 = run until Quit)\n"
                "  --hidden       create the window hidden\n"
                "  --selftest-pick fire one center-screen pick ray after load and log it\n"
                "  --selftest-structure run the add/move/duplicate/delete/undo headless gate\n"
                "  --selftest-asset  run the world-source mount/unmount headless gate\n"
                "  --selftest-timeline run the clip playback/scrub headless gate\n"
                "  --selftest-file     run the File-menu/layout headless gate\n"
                "  --selftest-play     run the Play-mode fixed-step headless gate\n"
                "  --selftest-serialize run the snapshot save/reload/apply headless gate\n"
                "  --selftest-pack     run the package bake/verify/roundtrip gate\n"
                "  --model PATH   glTF/GLB path (default: assets/models/pbr_showcase.glb)\n"
                "  --asset-root P asset root (default: exe directory)\n", stdout);
            return false;
        }
        else { std::fprintf(stderr, "unknown arg: %s\n", argv[i]); return false; }
    }
    return true;
}

// Keeps the vgui_texture that borrows the mr viewport's SDL_GPUTexture in
// sync. mr rebuilds the colour target on resize, so the native pointer has
// to be re-registered at the same time; otherwise the old handle dangles.
struct host_texture_binding
{
    vgui_texture* texture = nullptr;
    SDL_GPUTexture* source = nullptr;
    int width = 0;
    int height = 0;

    void release()
    {
        if (texture) {
            vgui_texture_destroy(texture);
            texture = nullptr;
        }
        source = nullptr;
        width = 0;
        height = 0;
    }

    // 0 = ok, 1 = unchanged, negative = failure stage
    int sync(vgui_context* ui, vgpu_ctx_t* gpu, vgui_editor_kit::viewport_view& surface,
        SDL_GPUTexture* next, int nextWidth, int nextHeight)
    {
        if (!ui || !gpu || !next || nextWidth <= 0 || nextHeight <= 0)
            return -1;
        if (texture && source == next && width == nextWidth && height == nextHeight)
            return 1;

        if (!texture) {
            texture = vgui_sdl3_texture_create_native(ui, gpu, next,
                nextWidth, nextHeight, VGUI_TEXTURE_FORMAT_RGBA8);
            if (!texture)
                return -2;
            surface.set_texture(texture);
        } else if (!vgui_sdl3_texture_update_native(texture, gpu, next,
                       nextWidth, nextHeight, VGUI_TEXTURE_FORMAT_RGBA8)) {
            return -3;
        }
        source = next;
        width = nextWidth;
        height = nextHeight;
        return 0;
    }
};

} // namespace

// v1.6：视口颜色纹理 CPU 回读（interop host.c 的 saveTextureBmp 下载同形，
// 返回 RGBA8 像素字节；宽高 = 目标创建尺寸；失败返回空）。
std::vector<unsigned char> viewportReadback(
    SDL_GPUDevice* device, SDL_GPUTexture* texture, std::uint32_t width,
    std::uint32_t height)
{
    std::vector<unsigned char> pixels(static_cast<std::size_t>(width) * height * 4u);
    SDL_GPUTransferBufferCreateInfo tinfo{};
    tinfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tinfo.size = static_cast<Uint32>(pixels.size());
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &tinfo);
    if (!transfer)
        return {};
    SDL_GPUCommandBuffer* command = SDL_AcquireGPUCommandBuffer(device);
    if (!command)
    {
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return {};
    }
    if (SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(command))
    {
        SDL_GPUTextureRegion source{};
        source.texture = texture;
        source.w = static_cast<Uint32>(width);
        source.h = static_cast<Uint32>(height);
        source.d = 1;
        SDL_GPUTextureTransferInfo destination{};
        destination.transfer_buffer = transfer;
        destination.offset = 0;
        destination.pixels_per_row = static_cast<Uint32>(width);
        destination.rows_per_layer = static_cast<Uint32>(height);
        SDL_DownloadFromGPUTexture(pass, &source, &destination);
        SDL_EndGPUCopyPass(pass);
    }
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if (fence)
    {
        SDL_WaitForGPUFences(device, true, &fence, 1);
        SDL_ReleaseGPUFence(device, fence);
    }
    if (void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false))
    {
        std::memcpy(pixels.data(), mapped, pixels.size());
        SDL_UnmapGPUTransferBuffer(device, transfer);
    }
    else
    {
        pixels.clear();
    }
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return pixels;
}

#if defined(_WIN32)
// v1.6.2：fontconfig 探针需要 windows API（GetModuleFileNameA 等）。放在
// 全部头之后以避免宏泄漏进 kit 头；NOMINMAX 防 min/max 污染 main 体。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

int main(int argc, char** argv)
{
    // v1.5：编辑器同样接入事故处理器（CLI 自 M4-06 起就有）——段错误产出
    // 离线可解码的模块+偏移栈。本轮子模块调试正靠它定位（vgui 0c36451 的
    // 属性网格 UAF，见台账「子模块更新尝试」节）。
    mr::installIncidentHandlers(argc, argv);

#if defined(_WIN32)
    // v1.6.2：fontconfig 在首次字体枚举时需要一个配置文件；vcpkg 端口不烙
    // 内置路径，缺失时报 "Cannot load default config file: (null)" 并降级为
    // 无系统字体。按 exe 相对路径探测；指定 FONTCONFIG_PATH 让 fonts.conf
    // 中的相对 include（conf.d）也在同一目录解析。保留宿主的环境配置。
    {
        char exePath[1024];
        const DWORD len = GetModuleFileNameA(nullptr, exePath,
            static_cast<DWORD>(sizeof(exePath)));
        if (len > 0 && len < sizeof(exePath)
            && !SDL_getenv("FONTCONFIG_FILE")
            && !SDL_getenv("FONTCONFIG_PATH"))
        {
            std::string exeDir(exePath, len);
            const std::size_t slash = exeDir.find_last_of("/\\");
            if (slash != std::string::npos)
            {
                const std::string prefix = exeDir.substr(0, slash);
                for (const char* candidate : { "..\\etc\\fonts", "etc\\fonts" })
                {
                    const std::string dir = prefix + "\\" + candidate;
                    const std::string full = dir + "\\fonts.conf";
                    if (GetFileAttributesA(full.c_str()) != INVALID_FILE_ATTRIBUTES)
                    {
                        _putenv_s("FONTCONFIG_PATH", dir.c_str());
                        _putenv_s("FONTCONFIG_FILE", full.c_str());
                        mr::logInfo("fontconfig config: %s", full.c_str());
                        break;
                    }
                }
            }
        }
    }
#endif

    Options options;
    if (!parseOptions(argc, argv, options))
        return (argc > 1 && std::string_view(argv[1]) == "--help") ? 0 : 1;

    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    mr::logInfo("mr_editor E02 | SDL %d.%d.%d (%s)",
        SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION, SDL_GetRevision());
#ifdef NDEBUG
    mr::logInfo("Runtime: Release | assertions off");
#else
    mr::logInfo("Runtime: Debug | assertions on");
#endif

    int exitCode = 0;
    std::string error;

    // ---- vgui 后端：窗口 + SDL_GPUDevice + UI 帧循环 ----
    app_mgr* backend = new app_mgr();
    font_familys_t* familys = new_font_family(backend->font_ctx,
        "Segoe UI,Microsoft YaHei,Tahoma,Arial", nullptr);
    ovg_ctx_cb* cb = new_ctx_cb();

    if (!backend->init_gpu(true))
    {
        mr::logError("vgui init_gpu failed");
        delete_font_family(familys);
        free_ctx_cb(cb);
        delete backend;
        SDL_Quit();
        return 1;
    }
    mr::logInfo("vgui GPU device: %s", SDL_GetGPUDeviceDriver(backend->device));

    os_window* form = backend->create("mr editor | E02 viewport",
        options.width, options.height, 0, true);
    if (!form)
    {
        mr::logError("vgui window creation failed");
        backend->shutdown();
        delete_font_family(familys);
        free_ctx_cb(cb);
        delete backend;
        SDL_Quit();
        return 1;
    }
    if (options.hidden)
        SDL_HideWindow(form->window);

    // ---- mr 接管同一个 GPU device ----
    mr::gpu::Device device;
    mr::gpu::DeviceConfig deviceConfig;
    deviceConfig.vsync = true;
    if (!device.adopt(backend->device, form->window, deviceConfig, error))
    {
        mr::logError("Device::adopt failed: %s", error.c_str());
        backend->shutdown();
        delete_font_family(familys);
        free_ctx_cb(cb);
        delete backend;
        SDL_Quit();
        return 1;
    }

    // ---- mr Renderer + Host 模式 + 离屏 viewport ----
    const std::string basePath = mr::Window::basePath();
    const std::string assetRoot = options.assetRoot.empty() ? basePath : options.assetRoot;
    const std::string shaderDir = mr::joinPath(basePath, "shaders");
    const std::string modelPath = options.model.empty()
        ? mr::joinPath(assetRoot, "assets/models/pbr_showcase.glb")
        : options.model;
    mr::logInfo("Shader dir: %s", shaderDir.c_str());
    mr::logInfo("Model: %s", modelPath.c_str());

    mr::RendererConfig rendererConfig;
    rendererConfig.shaderDir = shaderDir;
    rendererConfig.assetRoot = assetRoot;
    rendererConfig.modelPath = modelPath;
    // E03 拾取前提：保留 CPU 几何，queryRay/queryBox 才有路径可走。
    rendererConfig.retainGeometry = true;

    mr::Renderer renderer;
    if (!renderer.initialize(device, form->window, rendererConfig, error))
    {
        mr::logError("Renderer init failed: %s", error.c_str());
        device.destroy();
        backend->shutdown();
        delete_font_family(familys);
        free_ctx_cb(cb);
        delete backend;
        SDL_Quit();
        return 1;
    }
    renderer.setPresentMode(mr::PresentMode::Host);

    mr::Viewport* viewport = renderer.createViewport(options.width, options.height, error);
    if (!viewport)
    {
        mr::logError("createViewport failed: %s", error.c_str());
        renderer.shutdown();
        device.destroy();
        backend->shutdown();
        delete_font_family(familys);
        free_ctx_cb(cb);
        delete backend;
        SDL_Quit();
        return 1;
    }

    // v1.6 每视口姿态：主视口 = Scene 视口，Play 中渲染冻结的编辑姿态；
    // 预览视口 = Game 视口，渲染活模拟（运行期姿态层 + 活时钟）。
    viewport->editedPose = true;

    // 第二视口（shell 的 PREVIEW 面板）：不同机位，验证多视口共享一帧。
    mr::Viewport* previewViewport = renderer.createViewport(512, 288, error);
    if (!previewViewport)
        mr::logError("second viewport failed (preview panel stays empty): %s", error.c_str());

    // 初始相机：稍微抬高看向原点，场景装载完成后 mr 会按包围盒自动取景。
    mr::ViewportView view;
    view.enabled = true;
    view.projection = 0;
    view.fovY = glm::radians(45.0f);
    view.nearPlane = 0.1f;
    view.farPlane = 1000.0f;
    view.position = glm::vec3(0.0f, 3.0f, 8.0f);
    view.target = glm::vec3(0.0f);
    view.up = glm::vec3(0.0f, 1.0f, 0.0f);
    renderer.setViewportView(*viewport, view, error);

    if (previewViewport)
    {
        // 预览机位：从侧上方观察同一场景，一眼能看出是两个独立相机。
        mr::ViewportView previewView = view;
        previewView.position = glm::vec3(7.0f, 5.0f, 2.0f);
        previewView.target = glm::vec3(0.0f, 1.0f, 0.0f);
        renderer.setViewportView(*previewViewport, previewView, error);
    }

    // ---- vgui UI：editor_context + editor_shell ----
    vgui_context* ui = vgui_create(familys, 16.0f);
    if (!ui)
    {
        mr::logError("vgui_create failed");
        renderer.destroyViewport(viewport, error);
        renderer.shutdown();
        device.destroy();
        backend->shutdown();
        delete_font_family(familys);
        free_ctx_cb(cb);
        delete backend;
        SDL_Quit();
        return 1;
    }
    vgui_context_set_size(ui, options.width, options.height);

    form->sync_ui_scale(true);

    host_texture_binding binding;
    host_texture_binding previewBinding;
    FpsCounter fps;
    bool running = true;
    int frame = 0;
    {
        // UI objects live in this scope so they are destroyed before
        // vgui_destroy(ui). Their widgets belong to the vgui context.
        vgui_editor_kit::editor_context editor(ui);
        vgui_editor_kit::editor_shell shell(editor);
        shell.build();
        mr::logInfo("editor shell built | dock panels + orbit camera ready");

        // E03：outliner 数据源 + 视口拾取 + 相机写回。bridge 声明在 shell
        // 之后，析构先于 shell/vgui_destroy（它持有的回调捕获 this）。
        outliner_bridge bridge(renderer, shell, editor, ui);
        bridge.wire();

        // E04：Inspector 双向绑定（Transform/Material/Light/可见性 + 多选 +
        // 装载默认快照）。outliner 的重命名/可见性/结构编辑触发行值重拉。
        inspector_bridge inspector(renderer, shell, editor, bridge, ui);
        inspector.wire();
        bridge.set_mutation_hook([&inspector] { inspector.refreshGrid(); });

        // E05：gizmo（W/E/R 由 shell 命令注册，kit 画手柄）+ 选中 AABB 线框。
        // 拖拽 preview/commit/undo 都经 refresh hook 同步 Inspector。
        gizmo_bridge gizmo(renderer, shell, editor, ui);
        gizmo.wire();
        gizmo.set_refresh_hook([&inspector] { inspector.refreshGrid(); });
        // 计划钉的吸附默认：平移 1 m（旋转 15° / 缩放 0.1 是 kit 默认），
        // View 菜单 view.grid.* 可调；空格切换世界/局部空间。
        shell.snap().translate_step = 1.0f;
        shell.commands().set_shortcut("view.gizmo.local",
            vgui_editor_kit::command_shortcut::parse("Space"));

        // E06：结构编辑走 structure_editor（命令栈 + 拒绝三层提示）。
        structure_editor structure(renderer, shell, editor, bridge, ui);
        bridge.set_structure_facade(&structure);
        // vgui 0c36451（2026-11-22 子模块更新）：布局应用（apply_layout →
        // node_graph_view::apply_state）会触发 node_graph 的 notify_change，
        // 而编辑器不用节点图面板、从未设置它的回调——空 std::function 直接
        // 段错误。编辑器侧接一个空操作监听，让面板保持惰性。

        shell.commands().add("edit.add_empty", "Add Empty",
            [&structure, &editor] { structure.addEmpty(editor.selection()); });
        shell.commands().set_enabled("edit.add_empty", [&renderer] {
            return renderer.worldGeneration() != 0;
        });
        shell.refresh_commands();

        // E07：ASSETS 面板供数 + 多源装载/卸载 + 拖放挂载。
        asset_bridge assets(renderer, shell, editor, ui, assetRoot);
        assets.wire();

        // E08：时间轴（引擎唯一时钟，timeline 镜像 playhead）+ 只读关键帧标记。
        timeline_bridge timelineBridge(renderer, shell, editor, bridge);
        timelineBridge.wire();

        // v1.1：场景序列化（Save/Save As/Open 真实现，解除 E09 占位）。
        scene_document documents(renderer, shell, editor, bridge, ui);
        documents.set_default_source(modelPath);
        documents.set_selftest_path("mrscene-selftest.mrscene");
        documents.set_refresh_hook([&inspector] { inspector.refreshGrid(); });

        // E09：布局持久化（启动恢复 / 退出保存）+ File 菜单宿主动作。
        std::string layoutPath;
        {
            char* pref = SDL_GetPrefPath("mr", "mr_editor");
            if (pref)
            {
                layoutPath = std::string(pref) + "layout.json";
                SDL_free(pref);
            }
        }
        if (!layoutPath.empty())
        {
            std::string layoutError;
            if (shell.load_layout(layoutPath, &layoutError))
                mr::logInfo("layout: loaded %s", layoutPath.c_str());
            else
                mr::logInfo("layout: no usable file (%s) — using defaults",
                    layoutError.c_str());
        }

        // File 菜单宿主动作（v1.1）：Save/Save As = 场景快照 JSON 真实现；
        // New/Open 按当前文档分流（.mrscene 快照 / glTF 整世界重载）；Exit 走
        // 正常 teardown + 账本门禁。
        auto currentModel = std::make_shared<std::string>(modelPath);
        auto snapshotPath = std::make_shared<std::string>();
        auto snapshotActive = std::make_shared<bool>(false);
        auto exitRequested = std::make_shared<std::atomic_bool>(false);
        auto notify = [&shell, ui](const std::string& message, bool warn)
        {
            vgui_toast_options options;
            vgui_toast_options_default(&options);
            options.level = warn ? VGUI_TOAST_WARNING : VGUI_TOAST_INFO;
            options.duration = 3.0f;
            vgui_toast_show(ui, message.c_str(), &options);
            shell.set_status("file: " + message);
        };
        auto openModel = [&](const std::string& path)
        {
            *currentModel = path;
            *snapshotActive = false;
            documents.set_default_source(path);
            if (renderer.requestModelLoad(*currentModel, 0))
                notify("open: loading " + fileNameForLog(*currentModel), false);
            else
                notify("open: load request refused", true);
        };
        auto openSnapshot = [&](const std::string& path)
        {
            if (documents.open(path))
            {
                *snapshotPath = path;
                *snapshotActive = true;
            }
        };
        auto saveSnapshotAs = [&](const std::string& path)
        {
            if (documents.save(path))
            {
                *snapshotPath = path;
                *snapshotActive = true;
            }
        };
        vgui_editor_kit::document_handlers handlers;
        handlers.new_document = [&renderer, &shell, currentModel, snapshotActive,
            snapshotPath, &documents, notify]
        {
            if (*snapshotActive)
            {
                if (documents.open(*snapshotPath))
                    notify("new document: snapshot reapplied", false);
                return;
            }
            if (renderer.requestModelLoad(*currentModel, 0))
                notify("new document: reloading " + fileNameForLog(*currentModel), false);
            else
                notify("new document: reload request refused", true);
        };
        handlers.open_document = [&renderer, currentModel, snapshotActive,
            snapshotPath, &documents, openModel, openSnapshot, notify, ui]
        {
            if (!vgui::file_dialog_available())
            {
                notify("native file dialog unavailable — pass --model", true);
                return;
            }
            vgui::file_dialog_options options;
            options.title = "Open";
            options.filters = {{"mr scene snapshot", "*.mrscene"},
                {"glTF", "*.gltf;*.glb"}, {"All files", "*"}};
            vgui::open_file(options,
                [&](const vgui::file_dialog_result& result)
                {
                    if (result.cancelled())
                        return;
                    if (result.failed() || !result.ok())
                    {
                        notify("open failed: " + result.error, true);
                        return;
                    }
                    const std::string path = result.path();
                    if (path.size() > 8 && path.compare(path.size() - 8, 8,
                            ".mrscene") == 0)
                        openSnapshot(path);
                    else
                        openModel(path);
                });
        };
        auto saveAsDialog = [ui, saveSnapshotAs, notify]
        {
            if (!vgui::file_dialog_available())
            {
                notify("native file dialog unavailable", true);
                return;
            }
            vgui::file_dialog_options options;
            options.title = "Save Scene As";
            options.filters = {{"mr scene snapshot", "*.mrscene"}};
            vgui::save_file(options,
                [saveSnapshotAs, notify](const vgui::file_dialog_result& result)
                {
                    if (result.cancelled())
                        return;
                    if (result.failed() || !result.ok())
                    {
                        notify("save failed: " + result.error, true);
                        return;
                    }
                    saveSnapshotAs(result.path());
                });
        };
        handlers.save_document = [snapshotActive, snapshotPath, &documents,
            saveAsDialog, notify]
        {
            if (*snapshotActive && !snapshotPath->empty())
                documents.save(*snapshotPath);
            else
            {
                notify("no snapshot path yet — Save As first", false);
                saveAsDialog();
            }
        };
        handlers.save_document_as = [saveAsDialog] { saveAsDialog(); };
        handlers.exit_editor = [exitRequested]
        {
            *exitRequested = true;
            mr::logInfo("file: exit requested");
        };
        shell.set_document_handlers(std::move(handlers));

        int selftestFileStep = 0;
        std::uint64_t selftestFileBaseGen = 0;
        bool selftestFileDone = false;
        bool selftestPlayDone = false;
        int selftestPhysicsStep = 0;
        bool selftestPhysicsDone = false;
        int selftestPhysicsStartFrame = 0;
        int selftestPhysicsStopFrame = 0;
        float selftestPhysicsStartY = 0.0f;
        // v1.5：编辑层不变式的对照值（Play 前经 Save 同款取值路径抓一次）。
        bool selftestPhysicsEditedValid = false;
        mr::EntityTransform selftestPhysicsEdited;
        std::uint64_t selftestPhysicsBodyNode = 0;
        // v1.6：双视口回读基线与中间帧（冻结编辑姿态断言的对照面）。
        std::vector<unsigned char> selftestPoseBaselineMain;
        std::vector<unsigned char> selftestPoseBaselinePrev;
        int selftestExportStep = 0;
        bool selftestExportDone = false;
        std::string exportPathInUse;
        std::string selftestExportError;

        // M20-02：stage 10 pack 臂——烘包 → 校验/解包 → 重导入比对。
        int selftestPackStep = 0;
        bool selftestPackDone = false;
        std::string selftestPackError;
        std::string selftestPackReport;

        // 自检串行推进：异步 world-add（asset）与 requestModelLoad（file）
        // 共用一个请求槽，「新请求替换在途请求」——并发交错会让先发的装载被
        // 顶掉。按阶段链依次跑，上一阶段完成才放行下一阶段。
        int selftestStage = 0;
        auto selftestStageDone = [&](int stage)
        {
            switch (stage)
            {
            case 0: // pick（outliner + inspector + gizmo 三臂）
                return !options.selftestPick
                    || (bridge.selftestFinished() && inspector.selftestFinished()
                        && gizmo.selftestFinished());
            case 1:
                return !options.selftestStructure || structure.selftestFinished();
            case 2:
                return !options.selftestAsset || assets.selftestFinished();
            case 3:
                return !options.selftestTimeline || timelineBridge.selftestFinished();
            case 4:
                return !options.selftestPlay || selftestPlayDone;
            case 5:
                return !options.selftestFile || selftestFileDone;
            case 6:
                return !options.selftestSerialize || documents.selftestFinished();
            case 7:
                return !options.selftestClips || timelineBridge.clipsFinished();
            case 8:
                return !options.selftestPhysics || selftestPhysicsDone;
            case 9:
                return !options.selftestExport || selftestExportDone;
            case 10:
                return !options.selftestPack || selftestPackDone;
            default:
                return true;
            }
        };

        // v1.3：Play 模式的物理世界（MR_PHYSICS_JOLT=ON 构建才有真实世界；
        // OFF 为 stub，Play 退化为动画-only）。
        physics_bridge physics(renderer, shell, editor, bridge);

        // E10：Play 模式——Game 视口（PREVIEW 条带）+ 宿主侧固定步长 tick
        // （advanceAnimation + flushRuntimeWrites 逐 tick，即 C ABI
        // runFixedTicks 去掉系统注册；v0 无物理）。v1.5/v1.6：pose 级拆分
        // 达成——模拟写运行期姿态层，编辑 TRS 不动，Stop 按构造恢复；双视
        // 口按模式各画各的（Scene = 冻结编辑姿态、Game = 活模拟）。v1.6.1：
        // 编辑交互在 Play 中解锁——拾取/gizmo/Inspector 写入落编辑层（Stop
        // 后保留）；结构命令仍拒绝（节点索引是体/层的寻址键）。
        bool playing = false;
        float playAccumulator = 0.0f;
        constexpr float kPlayFixedDt = 1.0f / 60.0f;
        constexpr int kPlayMaxStepsPerFrame = 8;
        auto applyPlayState = [&]
        {
            // v1.6.1 补全：拾取/gizmo 在 Play 中保持可用——写入落编辑层（折叠
            // 前置见 outliner/gizmo bridge），模拟经运行期层无视这些写入；结构
            // 命令仍拒绝（set_play_locked）。此前的两行联锁从未真正删除——
            // v1.6.1 的验证合跑全部用无动画夹具、play 臂跳过，读数没被看过。
            renderer.setAnimationPaused(!playing);
            structure.set_play_locked(playing);
        };
        shell.commands().add("play.toggle", "Play",
            [&]
        {
            playing = !playing;
            if (playing)
                physics.playStart();
            else
                physics.playStop();
            applyPlayState();
            shell.set_status(playing
                ? "play mode: simulation running — Scene edits land in the edited layer"
                : "play mode: stopped (edited pose restored)");
            mr::logInfo("play: %s", playing ? "started" : "stopped");
        });
        shell.commands().set_checked("play.toggle", [&playing] { return playing; });
        shell.toolbar().add_command_button(shell.commands(), "play.toggle");
        // v1.4：glTF 回写导出（File 菜单为构建期绑定不入菜单——快捷键/注册表可达）。
        shell.commands().add("file.export_gltf", "Export glTF...",
            [&renderer, &shell, ui, currentModel]
        {
            if (renderer.worldGeneration() == 0)
            {
                shell.set_status("export: no scene loaded");
                return;
            }
            if (!vgui::file_dialog_available())
            {
                shell.set_status("export: native file dialog unavailable");
                return;
            }
            vgui::file_dialog_options options;
            options.title = "Export glTF";
            options.filters = {{"glTF", "*.gltf"}, {"All files", "*"}};
            vgui::save_file(options,
                [&renderer, &shell, ui, currentModel](
                    const vgui::file_dialog_result& result)
                {
                    if (result.cancelled())
                        return;
                    if (result.failed() || !result.ok())
                    {
                        shell.set_status("export failed: " + result.error);
                        return;
                    }
                    std::string exportError;
                    if (mr::asset::writeGltf(renderer.scene(), result.path(), exportError))
                        shell.set_status("export: wrote " + fileNameForLog(result.path()));
                    else
                        shell.set_status("export failed: " + exportError);
                });
        });
        shell.commands().set_shortcut("file.export_gltf",
            vgui_editor_kit::command_shortcut::parse("Ctrl+Shift+E"));
        // M20-02：烘焙导出 .mrpkg——场景 glTF + bin + 图像依赖自包含成包。
        const auto& packageCommand = shell.commands().add(
            "file.export_package", "Export Package...", [&renderer, &shell]
        {
            if (renderer.worldGeneration() == 0)
            {
                shell.set_status("export: no scene loaded");
                return;
            }
            if (!vgui::file_dialog_available())
            {
                shell.set_status("export: native file dialog unavailable");
                return;
            }
            vgui::file_dialog_options options;
            options.title = "Export Package";
            options.filters = {{"mr resource package", "*.mrpkg"},
                {"All files", "*"}};
            vgui::save_file(options,
                [&renderer, &shell](const vgui::file_dialog_result& result)
            {
                if (result.cancelled())
                    return;
                if (result.failed() || !result.ok())
                {
                    shell.set_status("export failed: " + result.error);
                    return;
                }
                std::string error;
                std::string report;
                if (exportPackage(renderer.scene(), result.path(), error,
                        report))
                    shell.set_status("package exported: "
                        + fileNameForLog(result.path()) + " (" + report + ")");
                else
                    shell.set_status("export failed: " + error);
            });
        });
        // The shell binds only its built-in File commands. Listen for the
        // package item's click without replacing the shell's activation handler.
        struct PackageMenuAction
        {
            vgui_editor_kit::editor_shell& shell;
            vgui_widget* menu = nullptr;
            vgui_item_id item = 0;

            ~PackageMenuAction()
            {
                if (menu)
                    vgui_widget_on_event(menu, nullptr, nullptr);
            }
        } packageMenuAction{shell};
        vgui_widget* bar = shell.menubar();
        for (int i = 0; bar && i < vgui_menubar_get_count(bar); ++i)
        {
            const auto heading = vgui_menubar_get_item_at(bar, i);
            const char* text = vgui_menubar_get_item_text(bar, heading);
            if (!text || std::strcmp(text, "File") != 0)
                continue;
            vgui_widget* menu = vgui_menubar_get_menu(bar, heading);
            packageMenuAction.item = vgui_menu_add_item(menu, packageCommand.title.c_str());
            if (packageMenuAction.item)
            {
                packageMenuAction.menu = menu;
                vgui_widget_on_event(menu, [](vgui_widget*, const vgui_event* event, void* user)
                {
                    if (event->type != VGUI_EVENT_CLICK)
                        return;
                    const auto& action = *static_cast<PackageMenuAction*>(user);
                    if (event->item == action.item)
                        action.shell.run_command("file.export_package");
                }, &packageMenuAction);
            }
            break;
        }
        if (!packageMenuAction.item)
            mr::logWarn("File menu: could not attach Export Package");
        shell.refresh_commands();

        int selftestPlayStep = 0;

        int selftestPlayStartLedger = 0;
        int selftestPlayStartFrame = 0;
        int selftestPlayStopFrame = 0;
        float selftestPlayFrozenTime = 0.0f;

        multiwindow_host frames(backend, cb);
        if (!frames.attach(form, ui))
        {
            mr::logError("multiwindow_host::attach failed");
            running = false;
        }

        // ---- 主循环 ----
        while (running)
        {
            const float delta = fps.tick();

            if (backend->get_event() < 0)
                running = false;
            if (exitRequested->load())
                running = false;
            if (form->pending_close)
                running = false;

            // vgui：同步像素尺寸 -> 清画布 -> 推进 UI 树
            frames.begin_frame(delta);

            // E03–v1.1：自检按阶段串行（见 selftestStageDone），非当前阶段
            // 的旗标不投递；多个旗标并存时互不抢异步装载槽。
            const bool pickStage = options.selftestPick && selftestStage == 0;
            const bool structureStage = options.selftestStructure && selftestStage == 1;
            const bool assetStage = options.selftestAsset && selftestStage == 2;
            const bool timelineStage = options.selftestTimeline && selftestStage == 3;
            const bool playStage = options.selftestPlay && selftestStage == 4;
            const bool serializeStage = options.selftestSerialize && selftestStage == 6;
            const bool clipsStage = options.selftestClips && selftestStage == 7;
            const bool physicsStage = options.selftestPhysics && selftestStage == 8;
            const bool exportStage = options.selftestExport && selftestStage == 9;
            const bool packStage = options.selftestPack && selftestStage == 10;

            // E03：换代轮询 + 轨道相机写回主视口（渲染前生效）。
            bridge.tick(*viewport, pickStage);
            // E04：装载快照换代轮询 + --selftest-pick 的 Inspector 闭环。
            inspector.tick(pickStage);
            // E05：选中 AABB 线框重建 + --selftest-pick 的 gizmo 闭环。
            gizmo.tick(pickStage);
            // E06：--selftest-structure 的 add/move/duplicate/delete/undo 闭环。
            structure.tick(structureStage);
            // E07：world 变更轮询 + --selftest-asset 的装载/卸载闭环。
            assets.tick(assetStage);
            // E08：引擎时钟推进 + playhead 镜像 + --selftest-timeline 闭环。
            // Play 模式下 delta 交 0（无操作），固定步长路径独占时钟。
            timelineBridge.tick(playing ? 0.0f : delta, timelineStage, clipsStage);
            while (selftestStage < 10 && selftestStageDone(selftestStage))
                ++selftestStage;

            // E10：Play 模式的宿主侧固定步长 tick（max 8 步/帧，余量丢弃——
            // 引擎 drop 语义）。
            if (playing)
            {
                playAccumulator += delta;
                int steps = 0;
                while (playAccumulator >= kPlayFixedDt
                    && steps < kPlayMaxStepsPerFrame)
                {
                    physics.playTick(kPlayFixedDt); // M9 顺序：系统 → 动画 → 折叠
                    renderer.advanceAnimation(kPlayFixedDt);
                    renderer.flushRuntimeWrites();
                    playAccumulator -= kPlayFixedDt;
                    ++steps;
                }
                if (steps == kPlayMaxStepsPerFrame)
                    playAccumulator = 0.0f;
            }

            // E10：Game 视口（PREVIEW 条带）机位跟随 preview 相机——kit GAME
            // VIEW 同口径，关闭 E02 的固定机位遗留。
            if (previewViewport)
            {
                const auto previewState = shell.preview_camera().get_state();
                mr::ViewportView previewLive;
                previewLive.enabled = true;
                previewLive.projection = 0;
                previewLive.fovY = glm::radians(previewState.fov_deg);
                previewLive.nearPlane = previewState.near_plane;
                previewLive.farPlane = previewState.far_plane;
                previewLive.position =
                    view_math::toGlm(shell.preview_camera().position());
                previewLive.target = view_math::toGlm(previewState.target);
                previewLive.up = glm::vec3(0.0f, 1.0f, 0.0f);
                std::string previewError;
                renderer.setViewportView(*previewViewport, previewLive,
                    previewError);
            }

            // v1.1：--selftest-serialize 的快照写/重装载/应用闭环（stage 6）。
            documents.tick(serializeStage);
            // v1.3：--selftest-physics 的落体/还原闭环（stage 8）。
            if (physicsStage && !selftestPhysicsDone)
            {
                switch (selftestPhysicsStep)
                {
                case 0:
                    if (renderer.worldGeneration() == 0)
                        break;
                    if (!physics.available())
                    {
                        mr::logInfo("selftest physics: built without MR_PHYSICS_JOLT — skipped");
                        selftestPhysicsDone = true;
                        break;
                    }
                    // v1.6：Play 前先各渲染一帧并回读双视口基线
                    // （主 = 编辑姿态冻结基准 A；预览 = 基线模拟 P0）。
                    renderer.renderViewport(*viewport, error);
                    renderer.renderViewport(*previewViewport, error);
                    renderer.waitViewport(error);
                    selftestPoseBaselineMain = viewportReadback(
                        device.handle(), viewport->color.get(),
                        static_cast<Uint32>(viewport->targetWidth),
                        static_cast<Uint32>(viewport->targetHeight));
                    selftestPoseBaselinePrev = viewportReadback(
                        device.handle(), previewViewport->color.get(),
                        static_cast<Uint32>(previewViewport->targetWidth),
                        static_cast<Uint32>(previewViewport->targetHeight));
                    shell.run_command("play.toggle");
                    selftestPhysicsStartFrame = frame;
                    {
                        const std::uint64_t bodyNode = physics.debugFirstBodyNode();
                        mr::NodeSnapshot snapshot;
                        if (bodyNode != 0
                            && renderer.nodeSnapshot(std::size_t(bodyNode - 1),
                                snapshot))
                            selftestPhysicsStartY = snapshot.world[3][1];
                        // v1.5：抓编辑层对照值（Save 的同款取值路径）。
                        selftestPhysicsBodyNode = bodyNode;
                        selftestPhysicsEditedValid =
                            bodyNode != 0
                            && readEditableTransform(renderer,
                                std::size_t(bodyNode - 1), selftestPhysicsEdited);
                        if (selftestPhysicsEditedValid)
                            mr::logInfo("selftest physics: edited TRS baseline at (%.3f, %.3f, %.3f)",
                                double(selftestPhysicsEdited.translation[0]),
                                double(selftestPhysicsEdited.translation[1]),
                                double(selftestPhysicsEdited.translation[2]));
                    }
                    selftestPhysicsStep = 1;
                    break;
                case 1:
                {
                    const std::uint64_t bodyNode = physics.debugFirstBodyNode();
                    if (bodyNode == 0)
                    {
                        // 无动态体有两种因：clip 驱动场景（合法——合跑用动画
                        // 夹具时物理臂即此形，优雅跳过）与无几何（真失败）。
                        const bool animated = !renderer.scene().animations.empty();
                        mr::logInfo("selftest physics: no dynamic body (%s) — %s",
                            animated ? "every root is clip-driven" : "no geometry",
                            animated ? "skipped" : "FAIL");
                        shell.run_command("play.toggle");
                        selftestPhysicsDone = true;
                        break;
                    }
                    if (frame - selftestPhysicsStartFrame < 120)
                        break;
                    mr::NodeSnapshot snapshot;
                    if (renderer.nodeSnapshot(std::size_t(bodyNode - 1), snapshot))
                        mr::logInfo("selftest physics: after 120 ticks body node %d y=%.3f (start %.3f, fell=%d)",
                            int(bodyNode - 1), double(snapshot.world[3][1]),
                            double(selftestPhysicsStartY),
                            int(snapshot.world[3][1] < selftestPhysicsStartY));
                    // v1.5 断言①③：模拟驱动 120 tick 后，编辑层（entityTransform
                    // 与 Save 的 readEditableTransform 同一存储）仍逐分量等于
                    // Play 前的对照值。
                    {
                        mr::EntityTransform now;
                        const bool readOk = readEditableTransform(renderer,
                            std::size_t(bodyNode - 1), now);
                        bool held = readOk && selftestPhysicsEditedValid
                            && now.translation == selftestPhysicsEdited.translation
                            && now.rotation == selftestPhysicsEdited.rotation
                            && now.scale == selftestPhysicsEdited.scale
                            && now.hasMatrix == selftestPhysicsEdited.hasMatrix;
                        mr::logInfo("selftest physics: edited TRS held through play = %d (runtime layer overrides=%u, active=%d)",
                            int(held),
                            unsigned(renderer.runtimePoseOverrideCount()),
                            int(renderer.runtimePoseActive()));
                        if (!held)
                            mr::logWarn("selftest physics: edited TRS DRIFTED during play — FAIL");
                    }
                    // v1.6 断言⑤⑥：主视口（编辑姿态）逐字节冻结在基线；预览
                    // 视口（活模拟）随落体变化。
                    renderer.renderViewport(*viewport, error);
                    renderer.renderViewport(*previewViewport, error);
                    renderer.waitViewport(error);
                    const auto midMain = viewportReadback(
                        device.handle(), viewport->color.get(),
                        static_cast<Uint32>(viewport->targetWidth),
                        static_cast<Uint32>(viewport->targetHeight));
                    const auto midPrev = viewportReadback(
                        device.handle(), previewViewport->color.get(),
                        static_cast<Uint32>(previewViewport->targetWidth),
                        static_cast<Uint32>(previewViewport->targetHeight));
                    const bool mainFrozen = midMain == selftestPoseBaselineMain
                        && !selftestPoseBaselineMain.empty();
                    const bool prevMoved = midPrev != selftestPoseBaselinePrev
                        && !selftestPoseBaselinePrev.empty();
                    mr::logInfo("selftest physics: scene viewport frozen = %d, game viewport moved = %d",
                        int(mainFrozen), int(prevMoved));
                    if (!mainFrozen || !prevMoved)
                        mr::logWarn("selftest physics: per-viewport pose assertions FAILED");
                    // v1.6.1 断言⑧：折叠编辑姿态后，从编辑位置上方打拾取射
                    // 线命中 body——Scene 视口的拾取打所见（编辑姿态），而非
                    // 模拟姿态（body 已落到 y≈0.07）。
                    renderer.foldEditedPose();
                    {
                        mr::NodeSnapshot editedSnap;
                        if (renderer.nodeSnapshot(std::size_t(selftestPhysicsBodyNode - 1),
                                editedSnap))
                        {
                            // 射线瞄准包围盒中心列（节点原点可能与几何偏移）。
                            const glm::vec3 center(
                                (editedSnap.boundsMin.x + editedSnap.boundsMax.x) * 0.5f,
                                editedSnap.boundsMax.y + 0.5f,
                                (editedSnap.boundsMin.z + editedSnap.boundsMax.z) * 0.5f);
                            glm::vec3 origin = center;
                            glm::vec3 direction(0.0f, -1.0f, 0.0f);
                            mr::RayHit hit;
                            const bool hitOk = renderer.queryRay(origin, direction, hit)
                                && hit.node >= 0;
                            mr::logInfo("selftest physics: edited-pose pick hit node %d (want %d) at y=%.3f = %d",
                                int(hitOk ? hit.node : -1),
                                int(selftestPhysicsBodyNode - 1),
                                hitOk ? double(hit.position.y) : -1.0, int(hitOk));
                            if (!hitOk)
                                mr::logWarn("selftest physics: edited-pose pick FAILED");
                        }
                    }
                    shell.run_command("play.toggle");
                    selftestPhysicsStopFrame = frame;
                    selftestPhysicsStep = 2;
                    break;
                }
                case 2:
                    if (frame - selftestPhysicsStopFrame >= 10)
                    {
                        mr::NodeSnapshot snapshot;
                        float restoredY = 0.0f;
                        const bool snapOk = selftestPhysicsBodyNode != 0
                            && renderer.nodeSnapshot(std::size_t(selftestPhysicsBodyNode - 1),
                                snapshot);
                        if (snapOk)
                            restoredY = snapshot.world[3][1];
                        mr::logInfo("selftest physics: stopped | bodies=%d | ledger %d live",
                            physics.debugBodyCount(),
                            mr::gpu::liveResourceCount(nullptr));
                        // v1.5 断言④：Stop 后层已清、姿态按构造回编辑值。
                        mr::logInfo("selftest physics: edited pose restored = %d (dy=%.5f, runtime layer active=%d)",
                            int(!renderer.runtimePoseActive() && snapOk
                                && std::fabs(restoredY - selftestPhysicsStartY) < 1.0e-4f),
                            double(restoredY - selftestPhysicsStartY),
                            int(renderer.runtimePoseActive()));
                        // v1.6 断言⑦：Stop 后主视口像素回编辑姿态（与基线逐字节同）。
                        renderer.renderViewport(*viewport, error);
                        renderer.renderViewport(*previewViewport, error);
                        renderer.waitViewport(error);
                        const auto postMain = viewportReadback(
                            device.handle(), viewport->color.get(),
                            static_cast<Uint32>(viewport->targetWidth),
                            static_cast<Uint32>(viewport->targetHeight));
                        const bool mainRestored = postMain == selftestPoseBaselineMain
                            && !selftestPoseBaselineMain.empty();
                        mr::logInfo("selftest physics: scene viewport restored to baseline = %d",
                            int(mainRestored));
                        if (!mainRestored)
                            mr::logWarn("selftest physics: scene viewport NOT restored — FAIL");
                        mr::logInfo("selftest physics: done");
                        selftestPhysicsDone = true;
                    }
                    break;
                }
            }

            // E10：--selftest-play 的 Play/Stop/固定步长/编辑锁/账本闭环。
            if (playStage && !selftestPlayDone)
            {
                switch (selftestPlayStep)
                {
                case 0:
                    if (renderer.worldGeneration() == 0)
                        break;
                    if (!renderer.hasAnimation())
                    {
                        mr::logInfo("selftest play: fixture has no animation — nothing to verify");
                        selftestPlayDone = true;
                        break;
                    }
                    shell.run_command("play.toggle");
                    selftestPlayStartLedger = mr::gpu::liveResourceCount(nullptr);
                    selftestPlayStartFrame = frame;
                    selftestPlayStep = 1;
                    break;
                case 1:
                    if (frame - selftestPlayStartFrame >= 30)
                    {
                        mr::logInfo("selftest play: after 30 frames time=%.3f paused=%d pickingEnabled=%d gizmoVisible=%d ledger=%d (start %d)",
                            double(renderer.animationTime()),
                            int(renderer.animationPaused()),
                            int(shell.picking().enabled()),
                            int(shell.gizmo().visible()),
                            mr::gpu::liveResourceCount(nullptr),
                            selftestPlayStartLedger);
                        shell.run_command("play.toggle");
                        selftestPlayFrozenTime = renderer.animationTime();
                        selftestPlayStopFrame = frame;
                        selftestPlayStep = 2;
                    }
                    break;
                case 2:
                    if (frame - selftestPlayStopFrame >= 10)
                    {
                        const int ledger = mr::gpu::liveResourceCount(nullptr);
                        mr::logInfo("selftest play: stopped frozen time=%.3f (expected %.3f) pickingEnabled=%d gizmoVisible=%d ledger=%d (stable=%d)",
                            double(renderer.animationTime()),
                            double(selftestPlayFrozenTime),
                            int(shell.picking().enabled()),
                            int(shell.gizmo().visible()),
                            ledger,
                            int(ledger == selftestPlayStartLedger));
                        mr::logInfo("selftest play: done");
                        selftestPlayDone = true;
                    }
                    break;
                }
            }

            // v1.4：--selftest-export 的导出/重导入/逐项验证闭环（stage 9）。
            if (exportStage && !selftestExportDone)
            {
                switch (selftestExportStep)
                {
                case 0:
                    if (renderer.worldGeneration() == 0)
                        break;
                    exportPathInUse = "gltf-export-selftest.gltf";
                    if (!mr::asset::writeGltf(renderer.scene(), exportPathInUse,
                            selftestExportError))
                    {
                        mr::logInfo("selftest export: write failed: %s",
                            selftestExportError.c_str());
                        selftestExportDone = true;
                        break;
                    }
                    selftestExportStep = 1;
                    break;
                case 1:
                {
                    // 重导入并逐项验证（headless loadGltf，无渲染器依赖）。
                    mr::asset::Scene reimported;
                    std::string loadError;
                    if (!mr::asset::loadGltf(exportPathInUse, -1, reimported, loadError))
                    {
                        mr::logInfo("selftest export: reimport failed: %s", loadError.c_str());
                        selftestExportDone = true;
                        break;
                    }
                    const std::size_t nodes = std::count_if(
                        renderer.scene().nodes.begin(), renderer.scene().nodes.end(),
                        [](const mr::asset::SceneNode& n) { return n.inScene; });
                    std::size_t vertices = 0, indices = 0;
                    for (const mr::asset::Primitive& primitive : renderer.scene().primitives)
                        if (primitive.enabled
                            && (primitive.lod < 0 || primitive.lodLevel == 0))
                        {
                            vertices += primitive.vertexCount;
                            indices += primitive.indexCount;
                        }
                    float metallic = 0.0f;
                    if (!renderer.scene().materials.empty())
                        metallic = renderer.scene().materials.front().metallicFactor;
                    const bool countOk = reimported.nodes.size() == nodes
                        && reimported.vertices.size() == vertices
                        && reimported.indices.size() == indices;
                    float reMetallic = -1.0f;
                    if (!reimported.materials.empty())
                        reMetallic = reimported.materials.front().metallicFactor;
                    mr::logInfo("selftest export: nodes %d->%d verts %d->%d indices %d->%d | metallic %.3f->%.3f | %s",
                        int(nodes), int(reimported.nodes.size()), int(vertices),
                        int(reimported.vertices.size()), int(indices),
                        int(reimported.indices.size()), double(metallic),
                        double(reMetallic),
                        countOk && std::fabs(reMetallic - metallic) < 1e-6f
                            ? "ROUND-TRIP OK" : "MISMATCH");
                    selftestExportDone = true;
                }
                break;
                }
            }

            // M20-02：--selftest-pack 的烘包/校验/解包/重导入闭环（stage 10）。
            if (packStage && !selftestPackDone)
            {
                switch (selftestPackStep)
                {
                case 0:
                    if (renderer.worldGeneration() == 0)
                        break;
                    if (!exportPackage(renderer.scene(),
                            "mrscene-selftest.mrpkg", selftestPackError,
                            selftestPackReport))
                    {
                        mr::logInfo("selftest pack: export failed: %s",
                            selftestPackError.c_str());
                        selftestPackDone = true;
                        break;
                    }
                    mr::logInfo("selftest pack: exported mrscene-selftest.mrpkg (%s)",
                        selftestPackReport.c_str());
                    selftestPackStep = 1;
                    break;
                case 1:
                {
                    mr::asset::PackReader reader;
                    if (!reader.open("mrscene-selftest.mrpkg", selftestPackError)
                        || !mr::asset::verifyPack(reader, selftestPackError))
                    {
                        mr::logInfo("selftest pack: verify failed: %s",
                            selftestPackError.c_str());
                        selftestPackDone = true;
                        break;
                    }
                    const std::filesystem::path roundtripDir =
                        std::filesystem::path("mrscene-pack-roundtrip");
                    std::error_code ec;
                    std::filesystem::remove_all(roundtripDir, ec);
                    for (std::uint32_t i = 0; i < reader.count(); ++i)
                    {
                        mr::asset::PackEntryDesc desc;
                        reader.info(i, desc);
                        std::vector<std::uint8_t> bytes;
                        if (!reader.entryBytes(i, bytes, selftestPackError))
                        {
                            mr::logInfo("selftest pack: entry %s read failed: %s",
                                desc.name.c_str(), selftestPackError.c_str());
                            selftestPackDone = true;
                            break;
                        }
                        const std::filesystem::path out =
                            roundtripDir / std::filesystem::path(desc.name);
                        std::filesystem::create_directories(out.parent_path(), ec);
                        std::ofstream out_file(out, std::ios::binary);
                        out_file.write(
                            reinterpret_cast<const char*>(bytes.data()),
                            static_cast<std::streamsize>(bytes.size()));
                    }
                    if (!selftestPackDone)
                        selftestPackStep = 2;
                    break;
                }
                case 2:
                {
                    mr::asset::Scene reimported;
                    std::string loadError;
                    if (!mr::asset::loadGltf(
                            "mrscene-pack-roundtrip/scene.gltf", -1, reimported,
                            loadError))
                    {
                        mr::logInfo("selftest pack: reimport failed: %s",
                            loadError.c_str());
                        selftestPackDone = true;
                        break;
                    }
                    const mr::asset::Scene& source = renderer.scene();
                    const std::size_t nodes = std::count_if(
                        source.nodes.begin(), source.nodes.end(),
                        [](const mr::asset::SceneNode& n) { return n.inScene; });
                    bool countsOk = reimported.nodes.size() == nodes
                        && reimported.animations.size() == source.animations.size();
                    std::size_t channelsA = 0, channelsB = 0;
                    for (const mr::asset::Animation& animation : source.animations)
                        channelsA += animation.channels.size();
                    for (const mr::asset::Animation& animation : reimported.animations)
                        channelsB += animation.channels.size();
                    countsOk = countsOk && channelsA == channelsB;
                    // 逐通道采样比对：写回是 float32 直出、重导入后同刻采样
                    // 应逐分量一致（1e-6 容差吸收读写路径的浮点重排）；
                    // weights 通道只对数（采样面不同）。
                    std::size_t sampled = 0;
                    bool poseOk = true;
                    for (std::size_t a = 0;
                        a < source.animations.size()
                        && a < reimported.animations.size(); ++a)
                    {
                        const mr::asset::Animation& animA = source.animations[a];
                        const mr::asset::Animation& animB =
                            reimported.animations[a];
                        if (animA.channels.size() != animB.channels.size())
                            poseOk = false;
                        for (std::size_t c = 0;
                            c < animA.channels.size()
                            && c < animB.channels.size(); ++c)
                        {
                            const mr::asset::AnimationChannel& chA =
                                animA.channels[c];
                            const mr::asset::AnimationChannel& chB =
                                animB.channels[c];
                            if (chA.path != chB.path
                                || chA.sampler.times.size()
                                    != chB.sampler.times.size())
                                poseOk = false;
                            if (chA.path == mr::asset::AnimationPath::Weights
                                || chA.sampler.times.empty()
                                || chB.sampler.times.empty())
                                continue;
                            const glm::vec4 valueA =
                                mr::asset::sampleAnimationChannel(chA, 0.5f);
                            const glm::vec4 valueB =
                                mr::asset::sampleAnimationChannel(chB, 0.5f);
                            const float diff =
                                std::fabs(valueA.x - valueB.x)
                                + std::fabs(valueA.y - valueB.y)
                                + std::fabs(valueA.z - valueB.z)
                                + std::fabs(valueA.w - valueB.w);
                            if (diff > 1.0e-6f)
                                poseOk = false;
                            ++sampled;
                        }
                    }
                    mr::logInfo("selftest pack: animations %d->%d channels %d->%d sampled %d | %s",
                        int(source.animations.size()),
                        int(reimported.animations.size()), int(channelsA),
                        int(channelsB), int(sampled),
                        countsOk && poseOk ? "PACK ROUND-TRIP OK" : "MISMATCH");
                    mr::logInfo("selftest pack: done");
                    selftestPackDone = true;
                    break;
                }
                }
            }

            // E09：--selftest-file 的占位/重装载/布局往返闭环（最后阶段）。
            if (options.selftestFile && selftestStage == 5 && !selftestFileDone)
            {
                switch (selftestFileStep)
                {
                case 0:
                    if (renderer.worldGeneration() != 0)
                    {
                        selftestFileBaseGen = renderer.worldGeneration();
                        shell.run_command("file.save");
                        shell.run_command("file.new");
                        selftestFileStep = 1;
                    }
                    break;
                case 1:
                    if (!renderer.worldRequestPending()
                        && renderer.worldGeneration() != selftestFileBaseGen)
                    {
                        mr::logInfo("selftest file: new reloaded -> generation %llu, sources %d",
                            (unsigned long long)renderer.worldGeneration(),
                            int(renderer.worldSourceCount()));
                        std::string roundTripError;
                        const bool saved = !layoutPath.empty()
                            && shell.save_layout(layoutPath, &roundTripError);
                        const bool loaded = saved
                            && shell.load_layout(layoutPath, &roundTripError);
                        mr::logInfo("selftest file: layout round trip saved=%d loaded=%d (%s)",
                            int(saved), int(loaded),
                            layoutPath.empty() ? "no pref path" : layoutPath.c_str());
                        selftestFileDone = true;
                    }
                    break;
                }
            }

            // 面板布局给出渲染尺寸后，mr 按它调整 viewport 并渲染一帧。
            auto& surface = shell.viewport();
            surface.poll_resize();
            int renderWidth = 0;
            int renderHeight = 0;
            surface.get_render_size(&renderWidth, &renderHeight);
            if (renderWidth > 0 && renderHeight > 0)
            {
                if (viewport->width != renderWidth || viewport->height != renderHeight)
                    renderer.resizeViewport(*viewport, renderWidth, renderHeight);

                if (!renderer.beginHostFrame(error))
                {
                    mr::logError("beginHostFrame failed: %s", error.c_str());
                    running = false;
                }
                else
                {
                    // 主视口 + 预览视口共用同一个 host frame（M11-06 E6）。
                    bool rendered = renderer.renderViewport(*viewport, error);

                    auto& previewSurface = shell.preview_viewport();
                    previewSurface.poll_resize();
                    int previewW = 0;
                    int previewH = 0;
                    previewSurface.get_render_size(&previewW, &previewH);
                    if (rendered && previewViewport && previewW > 0 && previewH > 0)
                    {
                        if (previewViewport->width != previewW
                            || previewViewport->height != previewH)
                            renderer.resizeViewport(*previewViewport, previewW, previewH);
                        rendered = renderer.renderViewport(*previewViewport, error);
                    }

                    if (!rendered || !renderer.waitViewport(error))
                    {
                        mr::logError("viewport render failed: %s", error.c_str());
                        running = false;
                    }
                    else
                    {
                        const int syncState = binding.sync(ui, backend->vgctx, surface,
                            viewport->color.get(), viewport->targetWidth, viewport->targetHeight);
                        if (syncState < 0)
                        {
                            mr::logError("host texture bridge failed: state=%d at %dx%d",
                                syncState, viewport->targetWidth, viewport->targetHeight);
                            running = false;
                        }

                        if (previewViewport && previewW > 0 && previewH > 0)
                        {
                            const int previewState = previewBinding.sync(ui, backend->vgctx,
                                previewSurface, previewViewport->color.get(),
                                previewViewport->targetWidth, previewViewport->targetHeight);
                            if (previewState < 0)
                                mr::logWarn("preview texture bridge failed: state=%d", previewState);
                        }
                    }
                }
            }

            // vgui：录制所有窗口 -> 单 command buffer 提交
            frames.draw_all();
            frames.end_frame();

            ++frame;
            if (options.frames > 0 && frame >= options.frames)
                running = false;
        }

        // E09：退出前保存布局（shell 仍存活；--frames 无头跑同样生效）。
        {
            std::string saveError;
            if (shell.save_layout(layoutPath, &saveError))
                mr::logInfo("layout: saved %s", layoutPath.c_str());
            else
                mr::logWarn("layout: save failed: %s",
                    layoutPath.empty() ? "no pref path" : saveError.c_str());
        }
    }
    mr::logInfo("teardown: ui scope destroyed");
    mr::logInfo("frames ran: %d | mr ledger: %d live", frame, device.liveResourceCount());

    // ---- 清理（顺序：UI 已在上面析构 -> 纹理桥 -> mr -> vgui）----
    mr::logInfo("teardown: bindings releasing");
    previewBinding.release();
    binding.release();
    mr::logInfo("teardown: bindings released");
    if (previewViewport)
        renderer.destroyViewport(previewViewport, error);
    renderer.destroyViewport(viewport, error);
    mr::logInfo("teardown: renderer shutting down");
    renderer.shutdown();
    mr::logInfo("teardown: renderer down");
    device.destroy();
    mr::logInfo("teardown: device destroyed");
    mr::logInfo("teardown: vgui destroying");
    vgui_destroy(ui);
    mr::logInfo("teardown: vgui destroyed");
    form->viewport->ui = nullptr;
    delete_font_family(familys);
    free_ctx_cb(cb);
    delete backend;

    SDL_Quit();

    const int live = mr::gpu::liveResourceCount(nullptr);
    if (live != 0)
    {
        mr::logError("leak: %d live resources after shutdown (expected 0)", live);
        exitCode = 1;
    }
    else
    {
        mr::logInfo("ledger ok: 0 live");
    }

    return exitCode;
}
