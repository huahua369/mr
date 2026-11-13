// sample/editor/main.cpp — E01 脚手架：mr + vgui + SDL3 三合一启动骨架
//
// 本轮目标只有一个：三个组件能共存、能启动、能正确退出、账本 0 live。
// mr 只走到 SDL 初始化（和 sample/app 共享 SDL3 运行时），还没创建 Device /
// Renderer —— 真渲染集成在 E02。vgui 用 headless context（无 backend），
// 避免在同一个 SDL_Window 上再开一套 SDL_GPU device 跟 mr 冲突。

#include "core/log.h"
#include "gpu/ledger.h"
#include "platform/window.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <vgui/vgui.h>
#include <vgui/editor/vgui_editor_kit.h>

#include <cstdio>
#include <string>

namespace {

struct Options
{
    int width = 1280;
    int height = 720;
    int frames = 0;      // 0 = run until Quit
    bool hidden = false;
};

bool parseOptions(int argc, char** argv, Options& options)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string_view a = argv[i];
        auto take = [&](auto& dest) {
            if (i + 1 >= argc) return false;
            dest = std::stoi(argv[++i]);
            return true;
        };
        if (a == "--width") { if (!take(options.width)) return false; }
        else if (a == "--height") { if (!take(options.height)) return false; }
        else if (a == "--frames") { if (!take(options.frames)) return false; }
        else if (a == "--hidden") { options.hidden = true; }
        else if (a == "--help" || a == "-?") {
            std::fputs(
                "mr_editor — E01 scaffold\n"
                "  --width N   window width (default 1280)\n"
                "  --height N  window height (default 720)\n"
                "  --frames N  exit after N frames (0 = run until Quit)\n"
                "  --hidden    start hidden\n", stdout);
            return false;
        }
        else {
            std::fprintf(stderr, "unknown arg: %s\n", argv[i]);
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    Options options;
    if (!parseOptions(argc, argv, options))
        return (argc > 1 && std::string_view(argv[1]) == "--help") ? 0 : 1;

    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    mr::logInfo("mr_editor E01 | SDL %d.%d.%d (%s)",
        SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION, SDL_GetRevision());
#ifdef NDEBUG
    mr::logInfo("Runtime: Release | assertions off");
#else
    mr::logInfo("Runtime: Debug | assertions on");
#endif

    int exitCode = 0;
    {
        // ---- SDL_Window（宿主拥有，跟 sample/app 同一条创建路径）----
        mr::Window window;
        std::string error;
        mr::WindowConfig wc;
        wc.width = options.width;
        wc.height = options.height;
        wc.hidden = options.hidden;
        wc.title = "mr editor | E01 scaffold";
        if (!window.create(wc, error))
        {
            mr::logError("Window creation failed: %s", error.c_str());
            SDL_Quit();
            return 1;
        }

        // ---- vgui headless context（无 SDL3 backend，纯 C API）----
        // font_family = NULL 表示用内置默认字体（DejaVuSans，vgui 自带）。
        vgui_context* ui = vgui_create(nullptr, 16.0f);
        if (!ui)
        {
            mr::logError("vgui_create failed");
            SDL_Quit();
            return 1;
        }
        vgui_context_set_size(ui, options.width, options.height);

        // editor_context is a C++ class in namespace vgui_editor_kit.
        vgui_editor_kit::editor_context editor(ui);
        mr::logInfo("vgui headless context + editor kit ready");

        // ---- 主循环：100 帧或等 Quit ----
        bool running = true;
        int frame = 0;
        while (running)
        {
            SDL_Event event;
            while (SDL_PollEvent(&event))
            {
                if (event.type == SDL_EVENT_QUIT)
                    running = false;
                else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED
                         && event.window.windowID == SDL_GetWindowID(window.handle()))
                    running = false;
            }

            // vgui 每帧更新（无 backend，vgui 会在 headless 模式下跳过绘制）。
            // 第 1 帧强制 size 刷新，后续帧跳过（vgui 内部做了脏检查）。
            vgui_update(ui, 0.016f);
            frame++;

            if (options.frames > 0 && frame >= options.frames)
                running = false;

            // 释放 CPU，不是 tick-driven 所以固定 16ms。
            if (running)
                SDL_Delay(16);
        }
        mr::logInfo("frames ran: %d", frame);

        // ---- 清理（editor_context 栈析构；vgui_context C API 显式释放）----
        vgui_destroy(ui);
    }

    SDL_Quit();

    // ---- 账本：mr_core 的 liveResourceCount 按 device 绑定（E01 还没创建
    // Device，所以 nullptr 桶应该是空的；vgui 的资源由 vgui 内部释放）。----
    if (mr::gpu::liveResourceCount(nullptr) != 0)
    {
        mr::logError("leak: live resources = %d (expected 0)", mr::gpu::liveResourceCount(nullptr));
        exitCode = 1;
    }
    else
    {
        mr::logInfo("ledger ok: 0 live");
    }

    return exitCode;
}
