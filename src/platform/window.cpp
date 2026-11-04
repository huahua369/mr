#include "platform/window.h"

#include "core/log.h"

#include <SDL3/SDL_video.h>

#include <utility>

namespace mr {

std::string joinPath(std::string_view base, std::string_view relative)
{
    if (base.empty()) {
        return std::string(relative);
    }

    std::string result(base);
    if (result.back() != '/' && result.back() != '\\') {
        result.push_back('/');
    }
    if (!relative.empty() && (relative.front() == '/' || relative.front() == '\\')) {
        relative.remove_prefix(1);
    }
    result.append(relative);
    return result;
}

Window::~Window()
{
    destroy();
}

bool Window::create(const WindowConfig& config, std::string& error)
{
    destroy();

    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (config.hidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }

    window_ = SDL_CreateWindow(config.title.c_str(), config.width, config.height, flags);
    if (!window_) {
        error = SDL_GetError();
        return false;
    }
    owned_ = true;

    SDL_SetWindowMinimumSize(window_, 320, 240);
    logInfo("Window created: %dx%d (pixel size %dx%d), flags 0x%llx",
        config.width,
        config.height,
        pixelWidth(),
        pixelHeight(),
        static_cast<unsigned long long>(flags));
    return true;
}

void Window::adopt(SDL_Window* window)
{
    destroy();
    window_ = window;
    if (window_) {
        owned_ = false;
        logInfo("Window adopted from host: %dx%d, ownership stays with the host.",
            pixelWidth(),
            pixelHeight());
    }
}

void Window::destroy()
{
    if (window_) {
        if (owned_) {
            SDL_DestroyWindow(window_);
        }
        window_ = nullptr;
        owned_ = false;
    }
}

void Window::pixelSize(int& width, int& height) const
{
    width = 0;
    height = 0;
    if (window_) {
        SDL_GetWindowSizeInPixels(window_, &width, &height);
    }
}

int Window::pixelWidth() const
{
    int width = 0;
    int height = 0;
    pixelSize(width, height);
    return width;
}

int Window::pixelHeight() const
{
    int width = 0;
    int height = 0;
    pixelSize(width, height);
    return height;
}

void Window::toggleFullscreen()
{
    if (!window_) {
        return;
    }

    const bool fullscreen = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    if (!SDL_SetWindowFullscreen(window_, !fullscreen)) {
        logWarn("Fullscreen toggle failed: %s", SDL_GetError());
    }
}

bool Window::isFullscreen() const
{
    return window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
}

std::string Window::basePath()
{
    // SDL caches the base path internally and frees it during SDL_Quit.
    const char* path = SDL_GetBasePath();
    if (!path) {
        logWarn("SDL_GetBasePath failed: %s", SDL_GetError());
        return {};
    }

    return std::string(path);
}

}
