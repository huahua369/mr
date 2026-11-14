// sample/editor/asset_bridge.cpp — E07 Asset 浏览器与多源装载（实现见头文件）

#include "asset_bridge.h"

#include "core/log.h"
#include "gpu/ledger.h"

#include <vgui/editor/asset_browser.h>
#include <vgui/editor/command_stack.h>
#include <vgui/editor/console_view.h>
#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/editor_types.h>
#include <vgui/editor/outliner_view.h>
#include <vgui/editor/viewport_view.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <set>

namespace {

namespace kit = vgui_editor_kit;

// world 目录条目的 item id 编码：1001 + sourceId（0 号源 → 1001）。
constexpr vgui_item_id kSourceIdBase = 1001;

std::string fileNameOf(const std::string& path)
{
    return std::filesystem::path(path).filename().string();
}

bool hasExtension(const std::string& file, std::initializer_list<const char*> exts)
{
    const std::string lower = [&file]
    {
        std::string out = file;
        std::transform(out.begin(), out.end(), out.begin(), ::tolower);
        return out;
    }();
    return std::any_of(exts.begin(), exts.end(), [&](const char* ext)
    { return lower.size() >= std::strlen(ext)
        && lower.compare(lower.size() - std::strlen(ext), std::strlen(ext), ext) == 0; });
}

} // namespace

// -------------------------------------------------------------------------

asset_bridge::asset_bridge(mr::Renderer& renderer, kit::editor_shell& shell,
    kit::editor_context& context, vgui_context* ui, std::string assetRoot)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , ui_(ui)
    , assetRoot_(std::move(assetRoot))
{
}

void asset_bridge::report(const std::string& message, bool error)
{
    vgui_toast_options options;
    vgui_toast_options_default(&options);
    options.level = error ? VGUI_TOAST_ERROR : VGUI_TOAST_INFO;
    options.duration = 3.5f;
    vgui_toast_show(ui_, message.c_str(), &options);
    shell_.set_status("assets: " + message);
    shell_.console().append(
        error ? kit::console_view::level::warning : kit::console_view::level::info,
        message, "assets");
    if (error)
        mr::logWarn("assets: %s", message.c_str());
    else
        mr::logInfo("assets: %s", message.c_str());
}

// ---- 跨代节点追踪 ------------------------------------------------------

asset_bridge::tracked_node asset_bridge::trackNode(std::uint64_t id) const
{
    tracked_node track;
    if (id == 0)
        return track;
    const std::size_t node = std::size_t(id - 1);
    if (node >= renderer_.entityCount()
        || !renderer_.scene().nodes[node].inScene)
        return track;
    const std::vector<mr::asset::SceneSource>& sources = renderer_.scene().sources;
    if (sources.empty())
    {
        track.sourceId = 0; // 单源装载：id 0 隐式覆盖整表
        track.offset = std::uint32_t(node);
        track.valid = true;
        return track;
    }
    for (const mr::asset::SceneSource& source : sources)
        if (node >= source.firstNode
            && node < source.firstNode + source.nodeCount)
        {
            track.sourceId = source.id;
            track.offset = std::uint32_t(node - source.firstNode);
            track.valid = true;
            return track;
        }
    return track;
}

std::uint64_t asset_bridge::resolveTracked(const tracked_node& track) const
{
    if (!track.valid)
        return 0;
    const std::vector<mr::asset::SceneSource>& sources = renderer_.scene().sources;
    if (sources.empty())
    {
        if (track.sourceId != 0 || track.offset >= renderer_.entityCount())
            return 0;
        const std::size_t node = track.offset;
        return renderer_.scene().nodes[node].inScene ? node + 1 : 0;
    }
    for (const mr::asset::SceneSource& source : sources)
        if (source.id == track.sourceId)
        {
            const std::size_t node = source.firstNode + track.offset;
            if (track.offset >= source.nodeCount || node >= renderer_.entityCount()
                || !renderer_.scene().nodes[node].inScene)
                return 0;
            return node + 1;
        }
    return 0; // 源被卸载：挂载退化为挂根由调用方处理
}

std::vector<std::uint64_t> asset_bridge::sourceRoots(std::uint32_t sourceId) const
{
    std::vector<std::uint64_t> out;
    std::uint32_t firstNode = 0, nodeCount = 0;
    if (!renderer_.worldSourceInfo(sourceId, firstNode, nodeCount))
        return out;
    for (std::uint32_t i = 0; i < nodeCount; ++i)
    {
        const std::size_t node = firstNode + i;
        if (node >= renderer_.entityCount()
            || !renderer_.scene().nodes[node].inScene)
            continue;
        const int parent = renderer_.scene().nodes[node].parent;
        if (parent < 0 || std::uint32_t(parent) < firstNode)
            out.push_back(node + 1); // 父在切片外 = 该源自己的根
    }
    return out;
}

// ---- 浏览器供数 --------------------------------------------------------

bool asset_bridge::navigate(const std::string& pathId, kit::asset_browser::asset_directory* out) const
{
    if (!out)
        return false;
    if (pathId == "world")
    {
        out->path = {{"World", "world"}};
        out->empty_text = "no world sources";
        if (renderer_.worldGeneration() == 0)
            return true;
        if (renderer_.scene().sources.empty())
        {
            kit::asset_info info;
            info.name = fileNameOf(renderer_.modelName()) + " (#0)";
            info.type = "Source";
            info.id = kSourceIdBase;
            out->items.push_back(std::move(info));
            return true;
        }
        for (const mr::asset::SceneSource& source : renderer_.scene().sources)
        {
            kit::asset_info info;
            info.name = fileNameOf(source.path) + " (#"
                + std::to_string(source.id) + ")";
            info.type = "Source";
            info.id = kSourceIdBase + source.id;
            out->items.push_back(std::move(info));
        }
        return true;
    }
    if (pathId == "models" || pathId == "textures")
    {
        const std::string dir = assetRoot_ + "/assets/" + pathId;
        out->path = {{"World", "world"},
            {pathId == "models" ? "Models" : "Textures", pathId}};
        std::set<std::string> names;
        std::error_code ec;
        for (const std::filesystem::directory_entry& entry :
            std::filesystem::directory_iterator(dir, ec))
            if (entry.is_regular_file())
                names.insert(entry.path().filename().string());
        for (const std::string& name : names)
        {
            const bool model = hasExtension(name, {".glb", ".gltf"});
            const bool texture = hasExtension(name, {".png", ".jpg", ".jpeg", ".ktx2", ".basis"});
            if (pathId == "models" ? !model : !texture)
                continue;
            kit::asset_info info;
            info.name = name;
            info.type = pathId == "models" ? "Model" : "Texture";
            out->items.push_back(std::move(info));
        }
        return true;
    }
    return false;
}

std::string asset_bridge::pathForAsset(const std::string& name) const
{
    const auto it = modelPaths_.find(name);
    return it != modelPaths_.end() ? it->second : std::string();
}

// ---- 装载 --------------------------------------------------------------

bool asset_bridge::mountSource(const std::string& path, tracked_node parent)
{
    if (renderer_.worldGeneration() == 0)
    {
        report("mount refused: no scene loaded", true);
        return false;
    }
    if (renderer_.worldSourceCount() >= 64)
    {
        report("mount refused: the world already holds 64 sources", true);
        return false;
    }
    std::uint32_t sourceId = 0;
    if (!renderer_.addWorldSource(path, sourceId))
    {
        // C++ 面不带错误串（C ABI 同判据）：容量满 / 场景未就绪 / 装载在途。
        report("mount refused (scene not ready, load pending, or 64-source cap)",
            true);
        return false;
    }
    mountState_ = mount_state::waiting;
    mountPath_ = path;
    mountParent_ = parent;
    mountSourceId_ = sourceId;
    requestGeneration_ = renderer_.worldGeneration();
    report("loading source #" + std::to_string(sourceId) + ": "
        + fileNameOf(path), false);
    return true;
}

std::size_t asset_bridge::inSceneCount() const
{
    std::size_t count = 0;
    for (const mr::asset::SceneNode& node : renderer_.scene().nodes)
        count += node.inScene ? 1 : 0;
    return count;
}

// ---- 每帧 --------------------------------------------------------------

void asset_bridge::tick(bool selftestAsset)
{
    selftestPending_ = selftestPending_ || selftestAsset;

    const std::uint64_t generation = renderer_.worldGeneration();
    if (generation != seenGeneration_)
    {
        seenGeneration_ = generation;
        // world 变更：E06 的结构命令与显示名 override 全部作废（引擎语义：
        // 不跨 world 变更存活）。
        if (context_.commands().can_undo() || context_.commands().can_redo())
        {
            context_.commands().clear();
            mr::logInfo("assets: command stack cleared on world change (generation %llu)",
                (unsigned long long)generation);
        }
        shell_.assets().reload();
    }

    if (mountState_ == mount_state::waiting && !renderer_.worldRequestPending())
    {
        mountState_ = mount_state::idle;
        if (renderer_.worldGeneration() == requestGeneration_)
        {
            report("world load failed or was discarded: " + mountPath_, true);
        }
        else
        {
            std::uint32_t firstNode = 0, nodeCount = 0;
            renderer_.worldSourceInfo(mountSourceId_, firstNode, nodeCount);
            const std::uint64_t parent = resolveTracked(mountParent_);
            std::vector<std::uint64_t> roots = sourceRoots(mountSourceId_);
            std::string error;
            int reparented = 0;
            if (parent != 0)
                for (std::uint64_t root : roots)
                    if (renderer_.reparentEntityNode(std::size_t(root - 1),
                            int(parent - 1), error))
                        ++reparented;
            context_.set_selection(parent != 0 ? parent
                : roots.empty() ? 0 : roots.front());
            mr::logInfo("assets: source #%d landed [%d, %d) roots=%d parent=%d reparented=%d | ledger %d live",
                int(mountSourceId_), int(firstNode), int(firstNode + nodeCount),
                int(roots.size()), int(parent), reparented,
                mr::gpu::liveResourceCount(nullptr));
        }
    }

    if (selftestPending_ && !selftestDone_)
        runSelftest();
}

// ---- 接线 --------------------------------------------------------------

void asset_bridge::wire()
{
    seenGeneration_ = renderer_.worldGeneration();

    kit::asset_browser& browser = shell_.assets();
    browser.set_navigate_handler(
        [this](const std::string& pathId, kit::asset_browser::asset_directory* out)
        { return navigate(pathId, out); });
    browser.set_type_options({"Source", "Model", "Texture"});
    browser.set_operation_handler(
        [this](const kit::asset_browser::operation_request& request,
            kit::asset_browser::operation_result* result) -> bool
    {
        if (!result)
            return false;
        if (request.kind != kit::asset_browser::operation::remove
            || request.items.empty())
        {
            result->error = kit::asset_browser::operation_error::unsupported;
            result->message = "v0 supports unloading world sources only";
            return false;
        }
        const vgui_item_id itemId = request.items.front();
        if (itemId < kSourceIdBase)
        {
            result->error = kit::asset_browser::operation_error::read_only;
            result->message = "filesystem entries are read-only in v0";
            return false;
        }
        const std::uint32_t sourceId = std::uint32_t(itemId - kSourceIdBase);
        std::string error;
        if (!renderer_.removeWorldSource(sourceId))
        {
            result->error = kit::asset_browser::operation_error::unsupported;
            result->message = "unload failed (the last source cannot be removed)";
            return false;
        }
        report("unloading source #" + std::to_string(sourceId), false);
        return true;
    });
    browser.set_import_handler(
        [this](const std::vector<std::string>& files,
            const std::string& pathId) -> bool
    {
        (void)pathId;
        bool any = false;
        for (const std::string& file : files)
        {
            if (hasExtension(file, {".glb", ".gltf"}))
                any = mountSource(file, tracked_node{}) || any;
            else
                report("import skipped (not a glTF): " + fileNameOf(file), true);
        }
        return any;
    });
    browser.navigate_to("world");

    // Outliner：资产行拖到某行 = 以该行为父挂载（空区 = 挂根）。
    shell_.scene().set_asset_drop_handler(
        [this](const std::string& asset, std::uint64_t parent, std::size_t index)
            -> bool
    {
        (void)index; // 源根落场景根后整体 reparent，兄弟序不适用
        const std::string path = pathForAsset(asset);
        if (path.empty())
        {
            report("no glTF behind asset '" + asset + "'", true);
            return false;
        }
        const tracked_node track = parent != 0 ? trackNode(parent) : tracked_node{};
        return mountSource(path, track);
    });

    // 视口：浏览器行拖入 = 挂根装载（OS 文件走 ASSETS 面板根导入）。
    shell_.viewport().set_drop_listener(
        [this](const kit::drag_payload& payload, float x, float y) -> bool
    {
        (void)x;
        (void)y;
        if (payload.kind == kit::drag_payload_kind::files)
        {
            report("drop glTF files on the ASSETS panel to import them", true);
            return false;
        }
        if (payload.kind != kit::drag_payload_kind::asset)
            return false;
        const std::string path = pathForAsset(payload.id);
        if (path.empty())
        {
            report("no glTF behind asset '" + payload.id + "'", true);
            return false;
        }
        return mountSource(path, tracked_node{});
    });
}

// ---- --selftest-asset --------------------------------------------------

void asset_bridge::runSelftest()
{
    switch (selftestStep_)
    {
    case 0:
        if (renderer_.worldGeneration() == 0)
            return;
        {
            // 选中 node 1 并跨代追踪；morph_showcase 作为第二源挂到它下面。
            context_.set_selection(1);
            selftestTrack_ = trackNode(1);
            mr::logInfo("selftest asset: tracked node 1 as (source %u, offset %u)",
                selftestTrack_.sourceId, selftestTrack_.offset);
            const std::string morphPath =
                assetRoot_ + "/assets/models/morph_showcase.glb";
            if (!mountSource(morphPath, selftestTrack_))
            {
                selftestDone_ = true;
                return;
            }
            selftestSourceId_ = mountSourceId_;
            selftestStep_ = 1;
        }
        break;
    case 1:
        if (mountState_ != mount_state::idle)
            return; // 装载状态机还在途
        if (renderer_.worldSourceCount() != 2)
        {
            mr::logInfo("selftest asset: mount did not land (sources=%d) — FAIL",
                int(renderer_.worldSourceCount()));
            selftestDone_ = true;
            return;
        }
        {
            std::uint32_t firstNode = 0, nodeCount = 0;
            renderer_.worldSourceInfo(selftestSourceId_, firstNode, nodeCount);
            const std::uint64_t parent = resolveTracked(selftestTrack_);
            const std::vector<std::uint64_t> roots = sourceRoots(selftestSourceId_);
            int underParent = 0;
            for (std::uint64_t root : roots)
                if (parent != 0 && renderer_.scene().nodes[root - 1].parent
                    == int(parent - 1))
                    ++underParent;
            mr::logInfo("selftest asset: source #%d landed [%u, %u) roots=%d trackedParent=%d underParent=%d/%d inScene=%d",
                int(selftestSourceId_), firstNode, firstNode + nodeCount,
                int(roots.size()), int(parent), underParent, int(roots.size()),
                int(inSceneCount()));
            std::string error;
            if (renderer_.removeWorldSource(selftestSourceId_))
            {
                mr::logInfo("selftest asset: removeWorldSource(#%d) accepted",
                    int(selftestSourceId_));
                selftestStep_ = 2;
            }
            else
            {
                mr::logInfo("selftest asset: removeWorldSource failed");
                selftestDone_ = true;
            }
        }
        break;
    case 2:
        if (renderer_.worldSourceCount() != 1)
            return; // 等卸载重合并落地
        mr::logInfo("selftest asset: source count back to 1 | ledger %d live",
            mr::gpu::liveResourceCount(nullptr));
        mr::logInfo("selftest asset: done");
        selftestDone_ = true;
        break;
    }
}
