#pragma once

#include <SDL3/SDL.h>

#include <string>
#include <string_view>

namespace mr {

struct WindowConfig
{
    int width = 1280;
    int height = 720;
    bool hidden = false;
    std::string title = "mr";
};

std::string joinPath(std::string_view base, std::string_view relative);

class Window
{
public:
    Window() = default;
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool create(const WindowConfig& config, std::string& error);
    void destroy();

    SDL_Window* handle() const { return window_; }
    void pixelSize(int& width, int& height) const;
    int pixelWidth() const;
    int pixelHeight() const;
    void toggleFullscreen();
    bool isFullscreen() const;

    static std::string basePath();

private:
    SDL_Window* window_ = nullptr;
};

}
