#include <mr/mr.h>

#include "asset/pack.h"

#include <SDL3/SDL_iostream.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <thread>

namespace {

// Only affect the caller, never the renderer's decoder thread.
thread_local int failAfter = -1;
thread_local std::size_t trackSize = 0;
thread_local void* trackedBuffer = nullptr;
thread_local bool freedBuffer = false;

SDL_malloc_func baseMalloc;
SDL_calloc_func baseCalloc;
SDL_realloc_func baseRealloc;
SDL_free_func baseFree;

void* SDLCALL countMalloc(std::size_t size)
{
    auto* ptr = baseMalloc(size);
    // SDL_LoadFile allocates the size of this file plus one NUL byte.
    if (ptr && size == trackSize) {
        trackedBuffer = ptr;
        trackSize = 0;
        failAfter = 0;
    }
    return ptr;
}

void SDLCALL countFree(void* ptr)
{
    if (ptr && ptr == trackedBuffer) {
        freedBuffer = true;
        trackedBuffer = nullptr;
    }
    baseFree(ptr);
}

void check(bool condition, const char* what)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        std::exit(1);
    }
}

namespace fs = std::filesystem;
struct FixtureDir
{
    fs::path path;
    ~FixtureDir() { fs::remove_all(path); }
};

std::string utf8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

constexpr std::uint32_t sentinel = 0xfeedbeefu;
constexpr char sceneEntry[] = "nested/asset/first-materialized-scene-entry.glb";

template<class Call>
bool outOfMemory(const char* entry, int after, Call call)
{
    MrResult result = MR_OK;
    bool escaped = false;
    failAfter = after;
    try {
        result = call();
    } catch (...) {
        escaped = true;
    }
    char message[512]{};
    char shortMessage = 'x';
    const bool diagnostics = result != MR_OK &&
        mr_get_last_error(message, sizeof(message)) == MR_OK &&
        std::strstr(message, entry) && std::strstr(message, "out of memory") &&
        mr_get_last_error(&shortMessage, 1) == MR_ERR_OUT_OF_MEMORY && shortMessage == '\0';
    failAfter = -1;
    if (escaped) {
        std::fprintf(stderr, "FAIL: exception escaped %s (allocation %d)\n", entry, after);
        std::exit(1);
    }
    if (result == MR_OK) {
        return false;
    }
    check(result == MR_ERR_OUT_OF_MEMORY, entry);
    check(diagnostics, entry);
    return true;
}

void guardFailures()
{
    std::uint32_t output = sentinel;
    MrPackEntryInfo info = MR_PACK_ENTRY_INFO_INIT;
    // The null-handle guard itself allocates diagnostic text. Keep throwing
    // in the catch path too, so a handler that uses std::string is not enough.
    const bool mount = outOfMemory("mr_pack_mount", 0,
        [&] { return mr_pack_mount(nullptr, "unused", &output); });
    const bool unmount = outOfMemory("mr_pack_unmount", 0,
        [&] { return mr_pack_unmount(nullptr, 1); });
    const bool count = outOfMemory("mr_pack_entry_count", 0,
        [&] { return mr_pack_entry_count(nullptr, 1, &output); });
    const bool entry = outOfMemory("mr_pack_entry_info", 0,
        [&] { return mr_pack_entry_info(nullptr, 1, 0, &info); });
    const bool add = outOfMemory("mr_pack_source_add", 0,
        [&] { return mr_pack_source_add(nullptr, 1, "unused", &output); });
    check(mount && unmount && count && entry && add, "all package guards contain exceptions");
    check(output == sentinel && info.type == 0, "a rejected guard wrote caller output");
    check(mr_pack_unmount(nullptr, 1) == MR_ERR_INVALID_ARGUMENT, "ordinary guard error changed");
    char message[512]{};
    check(mr_get_last_error(message, sizeof(message)) == MR_OK &&
        std::strstr(message, "renderer is null") && !std::strstr(message, "out of memory"),
        "ordinary error did not replace the exception diagnostic");
}

void readerFailure(const std::string& package, const fs::path& path)
{
    std::string error;
    {
        mr::asset::PackReader warm;
        check(warm.open(package, error), "warm SDL file path");
    }
    mr::asset::PackReader reader;
    trackSize = static_cast<std::size_t>(fs::file_size(path)) + 1;
    bool threw = false;
    try {
        reader.open(package, error);
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    failAfter = -1;
    check(threw && trackSize == 0, "injection did not reach the package buffer copy");
    check(freedBuffer, "PackReader leaked SDL_LoadFile storage when copying threw");
}

void setRuntimeTemp(const fs::path& temp)
{
    check(fs::create_directory(temp), "create private temp root");
    // Change only this test process, before starting SDL video or a worker.
#if defined(_WIN32)
    check(SetEnvironmentVariableW(L"TMP", temp.c_str()) != 0 &&
        SetEnvironmentVariableW(L"TEMP", temp.c_str()) != 0, "set private temp root");
#else
    check(SDL_setenv_unsafe("TMPDIR", temp.c_str(), 1) == 0, "set private temp root");
#endif
    check(fs::equivalent(fs::temp_directory_path(), temp), "wrong runtime temp root");
}

void pump(MrRenderer* renderer, bool initial)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < until) {
        check(mr_begin_frame(renderer, 1.0f / 60.0f) == MR_OK, "frame failed");
        std::uint32_t status = 0;
        check((initial ? mr_is_scene_ready : mr_is_pending_load)(renderer, &status) == MR_OK,
            "could not query load state");
        if (status == static_cast<std::uint32_t>(initial)) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    check(false, "load did not settle");
}

void runtimeFailures(const std::string& package, const fs::path& temp,
    const char* model, const char* shaders)
{
    setRuntimeTemp(temp);
    MrDesc desc = MR_DESC_INIT;
    desc.hidden = 1;
    desc.width = desc.height = 128;
    desc.model_path = model;
    desc.shader_dir = shaders;
    std::unique_ptr<MrRenderer, decltype(&mr_destroy)> handle(mr_create(&desc), mr_destroy);
    check(handle != nullptr, "mr_create");
    auto* renderer = handle.get();
    pump(renderer, true);

    std::uint32_t id = sentinel;
    check(outOfMemory("mr_pack_mount", 0, [&] { return mr_pack_mount(renderer, package.c_str(), &id); })
        && id == sentinel, "failed mount published an id");
    check(mr_pack_mount(renderer, package.c_str(), &id) == MR_OK && id == 1,
        "failed mount consumed a handle");
    char message = 'x';
    check(mr_get_last_error(&message, 1) == MR_OK && message == '\0',
        "successful mount did not clear the exception diagnostic");

    auto info = MrPackEntryInfo MR_PACK_ENTRY_INFO_INIT;
    check(outOfMemory("mr_pack_entry_info", 0, [&] {
        return mr_pack_entry_info(renderer, id, 0, &info);
    }) && info.type == 0 && info.size_bytes == 0 && info.hash == 0 && !info.name[0],
        "failed entry query published fields");
    check(mr_pack_entry_info(renderer, id, 0, &info) == MR_OK
        && std::strcmp(info.name, sceneEntry) == 0, "entry query retry");

    std::uint32_t sourceId = sentinel;
    int failAt = 0;
    for (; failAt < 256; ++failAt) {
        if (!outOfMemory("mr_pack_source_add", failAt, [&] {
                return mr_pack_source_add(renderer, id, sceneEntry, &sourceId);
            })) {
            break;
        }
        std::uint32_t pending = 1, count = 0;
        std::uint64_t generation = 0;
        check(sourceId == sentinel &&
            mr_is_pending_load(renderer, &pending) == MR_OK && pending == 0 &&
            mr_world_source_count(renderer, &count) == MR_OK && count == 1 &&
            mr_world_generation(renderer, &generation) == MR_OK && generation == 1,
            "failed source add published an id, queued work or changed the world");
        if (!fs::is_empty(temp)) {
            std::fprintf(stderr, "FAIL: a failed add kept a temporary directory (allocation %d)\n", failAt);
            std::exit(1);
        }
    }
    check(failAt > 0 && failAt < 256 && sourceId == 1, "source add retry did not succeed");
    check(mr_pack_unmount(renderer, id) == MR_OK, "unmount before worker commits");
    pump(renderer, false);
    std::uint32_t count = 0;
    check(mr_world_source_count(renderer, &count) == MR_OK && count == 2, "retry did not install");
    handle.reset();
    check(fs::is_empty(temp), "destroy did not clean the installed source");
    std::printf("package runtime sustained allocation failures: %d checked\n", failAt);
}

}

void* operator new(std::size_t size)
{
    if (failAfter == 0) {
        throw std::bad_alloc();
    }
    if (failAfter > 0) {
        --failAfter;
    }
    if (void* ptr = std::malloc(size ? size : 1)) {
        return ptr;
    }
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

int main(int argc, char** argv)
{
    std::set_terminate([] {
        std::fputs("FAIL: exception escaped an ABI entry or noexcept cleanup\n", stderr);
        std::_Exit(1);
    });
    // Install before SDL uses any of the allocator hooks.
    SDL_GetOriginalMemoryFunctions(&baseMalloc, &baseCalloc, &baseRealloc, &baseFree);
    check(SDL_SetMemoryFunctions(countMalloc, baseCalloc, baseRealloc, countFree),
        "install SDL test allocator");
    check(argc == 1 || argc == 3 || (argc == 2 && std::strcmp(argv[1], "--reader") == 0),
        "usage: mr_pack_failure_tests [--reader | MODEL SHADER_DIR]");
    std::random_device random;
    FixtureDir fixture{fs::temp_directory_path() / ("mr-test-pack-" + std::to_string(random()))};
    check(fs::create_directory(fixture.path), "create fixture directory");
    const auto path = fixture.path / "fixture.mrpkg";
    const std::string package = utf8(path);
    const std::uint8_t dummy[]{1, 2, 3};
    void* asset = nullptr;
    std::size_t size = sizeof(dummy);
    if (argc == 3) {
        asset = SDL_LoadFile(argv[1], &size);
        check(asset != nullptr, "open test model");
    }
    std::string error;
    mr::asset::PackWriter writer;
    check(writer.addEntry(sceneEntry, mr::asset::PackEntryType::scene,
        asset ? static_cast<const std::uint8_t*>(asset) : dummy, size, error), "build pack fixture");
    SDL_free(asset);
    check(writer.addEntry("nested/asset/sidecar.bin", mr::asset::PackEntryType::other,
        dummy, sizeof(dummy), error) &&
        writer.addEntry("nested/other/nested-sidecar.bin", mr::asset::PackEntryType::other,
            dummy, sizeof(dummy), error), "build nested sidecars");
    check(writer.write(package, error), "write pack fixture");
    if (argc == 1) {
        guardFailures();
    }
    readerFailure(package, path);
    if (argc == 3) {
        runtimeFailures(package, fixture.path / "extract", argv[1], argv[2]);
    }
    std::puts("package exception tests: PASS");
}
