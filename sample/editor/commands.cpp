// sample/editor/commands.cpp — E06 结构编辑（实现见头文件）

#include "commands.h"

#include "inspector_bridge.h"
#include "outliner_bridge.h"

#include "core/log.h"
#include "gpu/ledger.h"

#include <vgui/editor/command_stack.h>
#include <vgui/editor/console_view.h>
#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/outliner_view.h>

#include <algorithm>
#include <memory>
#include <unordered_map>

namespace {

using namespace vgui_editor_kit;

constexpr std::uint64_t kNoNode = 0; // object_id 0 = invalid

std::uint64_t nodeIdOf(std::uint64_t id)
{
    return id != 0 ? std::size_t(id - 1) : ~std::size_t(0);
}

bool addressable(const mr::Renderer& renderer, std::uint64_t id)
{
    const std::size_t node = nodeIdOf(id);
    return node < renderer.entityCount()
        && renderer.scene().nodes[node].inScene;
}

} // namespace

// -------------------------------------------------------------------------

structure_editor::structure_editor(mr::Renderer& renderer,
    vgui_editor_kit::editor_shell& shell,
    vgui_editor_kit::editor_context& context, outliner_bridge& outliner,
    vgui_context* ui)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , outliner_(outliner)
    , ui_(ui)
{
}

void structure_editor::reportRejection(const std::string& message)
{
    // 三层提示（asset_browser 形态）：toast + 状态栏 + console warning。
    vgui_toast_options options;
    vgui_toast_options_default(&options);
    options.level = VGUI_TOAST_ERROR;
    options.duration = 4.0f;
    vgui_toast_show(ui_, message.c_str(), &options);
    shell_.set_status("structure: " + message);
    shell_.console().append(console_view::level::warning, message, "structure");
    mr::logWarn("structure: %s", message.c_str());
}

void structure_editor::afterChange(const char* what)
{
    mr::logInfo("structure: %s | ledger %d live", what,
        mr::gpu::liveResourceCount(nullptr));
}

std::uint64_t structure_editor::resolveId(std::uint64_t id) const
{
    auto it = idRemap_.find(id);
    return it == idRemap_.end() ? id : it->second;
}

std::size_t structure_editor::inSceneCount() const
{
    std::size_t count = 0;
    for (const mr::asset::SceneNode& node : renderer_.scene().nodes)
        count += node.inScene ? 1 : 0;
    return count;
}

bool structure_editor::topMost(const std::vector<std::uint64_t>& ids,
    std::vector<std::uint64_t>* out) const
{
    out->clear();
    for (std::uint64_t id : ids)
    {
        if (!addressable(renderer_, id))
            continue;
        // 祖先已入队则整个子树会被带走，跳过该后代。
        bool ancestorQueued = false;
        std::size_t p = nodeIdOf(id);
        while (p < renderer_.entityCount())
        {
            const int parent = renderer_.scene().nodes[p].parent;
            if (parent < 0)
                break;
            const std::uint64_t parentId = std::uint64_t(parent) + 1;
            if (std::find(ids.begin(), ids.end(), parentId) != ids.end())
            {
                ancestorQueued = true;
                break;
            }
            p = std::size_t(parent);
        }
        if (!ancestorQueued)
            out->push_back(id);
    }
    return !out->empty();
}

void structure_editor::snapshotSubtree(std::uint64_t root,
    std::vector<node_snapshot>* out) const
{
    // Renderer::collectSubtreeNodes 是私有面——按 parent 链自走 BFS（父先子
    // 后），undo 重 add 依赖这个顺序解析父 id。
    std::vector<std::size_t> subtree{std::size_t(root - 1)};
    for (std::size_t index = 0; index < subtree.size(); ++index)
        for (std::size_t i = 0; i < renderer_.entityCount(); ++i)
            if (renderer_.scene().nodes[i].inScene
                && renderer_.scene().nodes[i].parent
                    == int(subtree[index]))
                subtree.push_back(i);
    for (std::size_t node : subtree)
    {
        node_snapshot entry;
        entry.id = std::uint64_t(node) + 1;
        const int parent = renderer_.scene().nodes[node].parent;
        entry.parent = parent >= 0 ? std::uint64_t(parent) + 1 : kNoNode;
        if (!readEditableTransform(renderer_, node, entry.trs))
            entry.trs = mr::EntityTransform{};
        entry.visible = renderer_.scene().nodes[node].visible;
        entry.name = outliner_.displayName(entry.id);
        out->push_back(entry);
    }
}

// ---- Add Empty ---------------------------------------------------------

bool structure_editor::addEmpty(std::uint64_t parent)
{
    if (playLocked_)
    {
        reportRejection("add empty: structure editing is locked during Play");
        return false;
    }
    if (renderer_.worldGeneration() == 0)
    {
        reportRejection("add empty: no scene loaded");
        return false;
    }
    if (parent != kNoNode && !addressable(renderer_, parent))
    {
        reportRejection("add empty: parent is not addressable");
        return false;
    }

    const int parentIndex = parent != kNoNode ? int(parent - 1) : -1;
    std::uint32_t created = 0;
    std::string error;
    if (!renderer_.addEntityNode(parentIndex, created, error))
    {
        reportRejection("add empty failed: " + error);
        return false;
    }
    const std::uint64_t id = std::uint64_t(created) + 1;
    outliner_.setDisplayName(id, "Empty");
    context_.set_selection(id);

    // undo = 删当前节点；redo = 重新 add（id 会变）+ 重挂显示名。
    auto current = std::make_shared<std::uint64_t>(id);
    const std::uint64_t parentSnapshot = parent;
    context_.commands().push(std::make_unique<function_command>("Add Empty",
        [this, current, parentSnapshot]
        {
            std::uint32_t created2 = 0;
            std::string error;
            const int p = parentSnapshot != kNoNode ? int(parentSnapshot - 1) : -1;
            if (!renderer_.addEntityNode(p, created2, error))
            {
                reportRejection("add empty (redo) failed: " + error);
                return;
            }
            *current = std::uint64_t(created2) + 1;
            outliner_.setDisplayName(*current, "Empty");
            afterChange("add empty (redo)");
        },
        [this, current]
        {
            if (*current == kNoNode)
                return;
            std::string error;
            if (!renderer_.removeEntityNode(std::size_t(*current - 1), error))
            {
                reportRejection("add empty (undo) failed: " + error);
                return;
            }
            *current = kNoNode;
            context_.clear_selection();
            afterChange("add empty (undo)");
        }));
    afterChange("add empty");
    return true;
}

// ---- Duplicate ---------------------------------------------------------

bool structure_editor::duplicate(const std::vector<std::uint64_t>& ids)
{
    if (playLocked_)
    {
        reportRejection("duplicate: structure editing is locked during Play");
        return false;
    }
    if (renderer_.worldGeneration() == 0)
    {
        reportRejection("duplicate: no scene loaded");
        return false;
    }
    std::vector<std::uint64_t> tops;
    if (!topMost(ids, &tops))
    {
        reportRejection("duplicate: nothing addressable");
        return false;
    }

    // 顶层逐个复制；蒙皮 / morph 子树在这里被 M17-01 拒绝（节点不创建）。
    std::vector<std::uint64_t> copies;
    for (std::uint64_t id : tops)
    {
        std::uint32_t copy = 0;
        std::string error;
        if (!renderer_.duplicateEntityNode(std::size_t(id - 1), copy, error))
        {
            reportRejection("duplicate node " + std::to_string(id - 1)
                + " failed: " + error);
            continue;
        }
        copies.push_back(std::uint64_t(copy) + 1);
    }
    if (copies.empty())
        return false;

    auto sources = std::make_shared<std::vector<std::uint64_t>>(tops);
    auto current = std::make_shared<std::vector<std::uint64_t>>(copies);
    context_.commands().push(std::make_unique<function_command>("Duplicate Nodes",
        [this, sources, current]
        {
            current->clear();
            for (std::uint64_t source : *sources)
            {
                std::uint32_t copy = 0;
                std::string error;
                if (!renderer_.duplicateEntityNode(std::size_t(source - 1), copy,
                        error))
                {
                    reportRejection("duplicate (redo) node "
                        + std::to_string(source - 1) + " failed: " + error);
                    continue;
                }
                current->push_back(std::uint64_t(copy) + 1);
            }
            if (!current->empty())
                context_.set_selection(current->back());
            afterChange("duplicate (redo)");
        },
        [this, current]
        {
            std::string error;
            for (std::uint64_t id : *current)
            {
                // Delete 的 undo 可能已把这份复制重建到新 id——先解析再删。
                const std::uint64_t live = resolveId(id);
                if (!addressable(renderer_, live))
                    continue; // 已随更晚的 undo/redo 墓碑，无需再删
                if (!renderer_.removeEntityNode(std::size_t(live - 1), error))
                    reportRejection("duplicate (undo) failed: " + error);
            }
            current->clear();
            context_.clear_selection();
            afterChange("duplicate (undo)");
        }));
    context_.set_selection(copies.back());
    afterChange("duplicate");
    return true;
}

// ---- Delete ------------------------------------------------------------

bool structure_editor::remove(const std::vector<std::uint64_t>& ids)
{
    if (playLocked_)
    {
        reportRejection("delete: structure editing is locked during Play");
        return false;
    }
    if (renderer_.worldGeneration() == 0)
    {
        reportRejection("delete: no scene loaded");
        return false;
    }
    std::vector<std::uint64_t> tops;
    if (!topMost(ids, &tops))
    {
        reportRejection("delete: nothing addressable");
        return false;
    }

    // 先快照整棵墓碑子树（父先子后），remove 不可逆——undo 靠它重建。
    struct remove_state
    {
        std::vector<node_snapshot> nodes;
        std::vector<std::uint64_t> roots;
        std::unordered_map<std::uint64_t, std::uint64_t> current;
    };
    auto state = std::make_shared<remove_state>();
    state->roots = tops;
    for (std::uint64_t root : tops)
        snapshotSubtree(root, &state->nodes);
    for (std::uint64_t id : tops)
        state->current[id] = id;

    std::string error;
    bool any = false;
    for (std::uint64_t root : tops)
        if (renderer_.removeEntityNode(std::size_t(root - 1), error))
            any = true;
        else
            reportRejection("delete node " + std::to_string(root - 1)
                + " failed: " + error);
    if (!any)
        return false;
    context_.clear_selection();

    context_.commands().push(std::make_unique<function_command>("Delete Nodes",
        // redo：删当前映射根（逆创建序，整棵子树随之墓碑）。
        [this, state]
        {
            for (auto it = state->roots.rbegin(); it != state->roots.rend(); ++it)
            {
                const auto found = state->current.find(*it);
                if (found == state->current.end() || found->second == kNoNode)
                    continue;
                std::string error;
                if (!renderer_.removeEntityNode(std::size_t(found->second - 1),
                        error))
                    reportRejection("delete (redo) failed: " + error);
            }
            state->current.clear();
            context_.clear_selection();
            afterChange("delete (redo)");
        },
        // undo：按快照重 add（父 id 走 old→current 映射），恢复 TRS/可见/显示名。
        // 新 id 写进全栈共享 idRemap_，栈里更早的命令据此解析「同一子树现在的
        // id」。
        [this, state]
        {
            state->current.clear();
            std::vector<std::uint64_t> restoredRoots;
            for (const node_snapshot& entry : state->nodes)
            {
                std::uint64_t parentId = entry.parent;
                if (parentId != kNoNode)
                    parentId = resolveId(parentId);
                std::uint32_t created = 0;
                std::string error;
                const int p = parentId != kNoNode ? int(parentId - 1) : -1;
                if (!renderer_.addEntityNode(p, created, error))
                {
                    reportRejection("delete (undo) failed: " + error);
                    continue;
                }
                const std::uint64_t newId = std::uint64_t(created) + 1;
                state->current[entry.id] = newId;
                idRemap_[entry.id] = newId;
                renderer_.setEntityTransform(std::size_t(created), entry.trs);
                renderer_.setEntityVisible(std::size_t(created), entry.visible);
                if (!entry.visible)
                    shell_.scene().set_object_visibility(newId, false);
                if (!entry.name.empty())
                    outliner_.setDisplayName(newId, entry.name);
                if (std::find(state->roots.begin(), state->roots.end(), entry.id)
                    != state->roots.end())
                    restoredRoots.push_back(newId);
            }
            if (!restoredRoots.empty())
                context_.set_selection(restoredRoots);
            afterChange("delete (undo)");
        }));
    afterChange("delete");
    return true;
}

// ---- --selftest-structure ----------------------------------------------

void structure_editor::tick(bool selftestStructure)
{
    selftestPending_ = selftestPending_ || selftestStructure;
    if (selftestPending_ && !selftestDone_ && renderer_.worldGeneration() != 0)
    {
        selftestDone_ = true;
        runSelftest();
    }
}

void structure_editor::runSelftest()
{
    // 计数用 in-scene 口径：entityCount 是 append-only 上界（含墓碑），
    // 结构增删只有 in-scene 数会升降。
    const std::size_t base = inSceneCount();
    mr::logInfo("selftest structure: base %d in-scene node(s) | ledger %d live",
        int(base), mr::gpu::liveResourceCount(nullptr));

    // morph 夹具定位（M17-01 拒绝臂的目标）：nodeMorphWeights 有区间的节点。
    std::uint64_t morphNode = kNoNode;
    for (std::size_t i = 0; i < renderer_.entityCount(); ++i)
        if (i < renderer_.scene().nodeMorphWeights.size()
            && renderer_.scene().nodeMorphWeights[i].valid())
        {
            morphNode = std::uint64_t(i) + 1;
            break;
        }

    // 1. Add Empty（挂根）→ 计数 +1、选中新节点。
    const bool added = addEmpty(kNoNode);
    const std::uint64_t emptyId = context_.selection();
    mr::logInfo("selftest structure: add empty -> ok=%d count=%d (expected %d) selected=%d",
        int(added), int(inSceneCount()), int(base + 1),
        int(emptyId == (added ? base + 1 : 0)));

    // 2. Reparent：把新节点挪到首个根下（走 kit move_node → move_handler）。
    std::uint64_t firstRoot = kNoNode;
    for (std::size_t i = 0; i < renderer_.entityCount(); ++i)
        if (renderer_.scene().nodes[i].inScene && renderer_.scene().nodes[i].parent < 0
            && std::uint64_t(i) + 1 != emptyId)
        {
            firstRoot = std::uint64_t(i) + 1;
            break;
        }
    bool moved = false;
    if (firstRoot != kNoNode)
        moved = shell_.scene().move_node(emptyId, firstRoot, 0);
    const int emptyParent = addressable(renderer_, emptyId)
        ? renderer_.scene().nodes[std::size_t(emptyId - 1)].parent : -2;
    mr::logInfo("selftest structure: move under root %d -> ok=%d parent=%d (expected %d)",
        int(firstRoot - 1), int(moved), emptyParent,
        firstRoot != kNoNode ? int(firstRoot - 1) : -2);

    // 3. Duplicate：morph 夹具下预期拒绝（MR_ERR_UNAVAILABLE），否则预期成功。
    const std::uint64_t duplicateTarget = morphNode != kNoNode ? morphNode : firstRoot;
    const bool duplicated = duplicateTarget != kNoNode
        ? duplicate({duplicateTarget}) : false;
    const std::uint64_t copyId = context_.selection();
    mr::logInfo("selftest structure: duplicate node %d -> ok=%d (expected %s) count=%d",
        int(duplicateTarget - 1), int(duplicated),
        morphNode != kNoNode ? "refused" : "copied", int(inSceneCount()));

    // 4. Delete 复制根 → 计数回落（复制子树整棵离开 in-scene）。
    if (duplicated)
    {
        const bool removed = remove({copyId});
        mr::logInfo("selftest structure: delete copy -> ok=%d count=%d (expected %d)",
            int(removed), int(inSceneCount()), int(base + 1));
    }

    // 5. Undo 全链路：in-scene 计数一路回到 base（Add Empty 是最后一个 undo）。
    int undos = 0;
    while (context_.commands().can_undo() && inSceneCount() > base)
    {
        context_.commands().undo();
        ++undos;
    }
    mr::logInfo("selftest structure: undo chain %d step(s) -> count=%d (expected %d) | ledger %d live",
        undos, int(inSceneCount()), int(base),
        mr::gpu::liveResourceCount(nullptr));
}
