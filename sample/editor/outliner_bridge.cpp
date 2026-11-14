// sample/editor/outliner_bridge.cpp — E03 Outliner 与选择同步（实现见头文件）

#include "outliner_bridge.h"

#include "core/log.h"
#include "render/renderer.h"

#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/outliner_view.h>
#include <vgui/editor/viewport_camera.h>
#include <vgui/editor/viewport_selection.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <string>

namespace {

using vgui_editor_kit::camera_state;
using vgui_editor_kit::camera_vec3;
using vgui_editor_kit::invalid_object;
using vgui_editor_kit::object_id;
using vgui_editor_kit::outliner_view;

glm::vec3 toGlm(camera_vec3 v)
{
    return glm::vec3(v.x, v.y, v.z);
}

// ---- 程序生成 16x16 类型图标（立方体 / 灯 / 纯节点），无外部资源 ---------

constexpr int kIconSize = 16;

struct icon_pixels
{
    std::uint8_t rgba[kIconSize * kIconSize * 4] = {};
};

void plotPixel(icon_pixels& px, int x, int y, std::uint8_t r, std::uint8_t g,
    std::uint8_t b)
{
    if (x < 0 || y < 0 || x >= kIconSize || y >= kIconSize)
        return;
    std::uint8_t* p = px.rgba + (y * kIconSize + x) * 4;
    p[0] = r;
    p[1] = g;
    p[2] = b;
    p[3] = 255;
}

void plotLine(icon_pixels& px, float x0, float y0, float x1, float y1,
    std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    const int steps = int(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)) * 2.0f) + 1;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = float(i) / float(steps);
        plotPixel(px, int(std::lround(x0 + (x1 - x0) * t)),
            int(std::lround(y0 + (y1 - y0) * t)), r, g, b);
    }
}

void plotCircle(icon_pixels& px, float cx, float cy, float radius,
    std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    const int steps = 64;
    for (int i = 0; i < steps; ++i)
    {
        const float a = float(i) * 6.2831853f / float(steps);
        plotPixel(px, int(std::lround(cx + std::cos(a) * radius)),
            int(std::lround(cy + std::sin(a) * radius)), r, g, b);
    }
}

vgui_texture* uploadIcon(vgui_context* ui, const icon_pixels& px)
{
    vgui_texture_desc desc = {};
    desc.width = kIconSize;
    desc.height = kIconSize;
    desc.format = VGUI_TEXTURE_FORMAT_RGBA8;
    desc.pixels = px.rgba;
    return vgui_texture_create(ui, &desc);
}

icon_pixels makeCubeIcon()
{
    // 等距立方体轮廓 + 三条内棱。
    icon_pixels px;
    const std::uint8_t r = 96, g = 215, b = 200;
    const int t[2] = { 8, 2 }, ur[2] = { 13, 5 }, ul[2] = { 3, 5 };
    const int lr[2] = { 13, 12 }, ll[2] = { 3, 12 };
    const int c[2] = { 8, 9 }, bo[2] = { 8, 15 };
    plotLine(px, float(t[0]), float(t[1]), float(ur[0]), float(ur[1]), r, g, b);
    plotLine(px, float(ur[0]), float(ur[1]), float(lr[0]), float(lr[1]), r, g, b);
    plotLine(px, float(lr[0]), float(lr[1]), float(bo[0]), float(bo[1]), r, g, b);
    plotLine(px, float(bo[0]), float(bo[1]), float(ll[0]), float(ll[1]), r, g, b);
    plotLine(px, float(ll[0]), float(ll[1]), float(ul[0]), float(ul[1]), r, g, b);
    plotLine(px, float(ul[0]), float(ul[1]), float(t[0]), float(t[1]), r, g, b);
    plotLine(px, float(ul[0]), float(ul[1]), float(c[0]), float(c[1]), r, g, b);
    plotLine(px, float(c[0]), float(c[1]), float(ur[0]), float(ur[1]), r, g, b);
    plotLine(px, float(c[0]), float(c[1]), float(bo[0]), float(bo[1]), r, g, b);
    return px;
}

icon_pixels makeLightIcon()
{
    icon_pixels px;
    const std::uint8_t r = 245, g = 205, b = 90;
    plotCircle(px, 8.0f, 6.5f, 4.0f, r, g, b);
    plotLine(px, 6.0f, 12.0f, 10.0f, 12.0f, r, g, b);
    plotLine(px, 7.0f, 14.0f, 9.0f, 14.0f, r, g, b);
    return px;
}

icon_pixels makeEmptyIcon()
{
    icon_pixels px;
    plotCircle(px, 8.0f, 8.0f, 3.0f, 150, 160, 175);
    plotPixel(px, 8, 8, 150, 160, 175);
    return px;
}

// 视口坐标 → 射线。约定与 mr 渲染一致（lookAtRH + perspectiveRH_ZO，
// fov 为垂直视场角），相机状态来自 shell 的轨道相机。
bool screenRay(const vgui_editor_kit::viewport_camera& camera, float x, float y,
    float width, float height, glm::vec3* origin, glm::vec3* direction)
{
    if (width <= 0 || height <= 0 || !origin || !direction)
        return false;
    const camera_state state = camera.get_state();
    const float nx = (x / float(width)) * 2.0f - 1.0f;
    const float ny = 1.0f - (y / float(height)) * 2.0f;
    const float tanHalf = std::tan(glm::radians(state.fov_deg) * 0.5f);
    const float aspect = float(width) / float(height);
    *origin = toGlm(camera.position());
    *direction = glm::normalize(toGlm(camera.forward())
        + toGlm(camera.right()) * (nx * tanHalf * aspect)
        + toGlm(camera.up()) * (ny * tanHalf));
    return true;
}

// 世界 AABB（8 角）投影成 content 局部屏幕矩形 {minX, minY, maxX, maxY}。
// 任一角在相机平面后方即放弃（近似投影不可靠），与 vgui 样例同一策略。
bool projectBounds(const vgui_editor_kit::viewport_camera& camera,
    float width, float height, const glm::vec3& bmin, const glm::vec3& bmax,
    glm::vec4* out)
{
    if (width <= 0 || height <= 0 || !out)
        return false;
    const camera_state state = camera.get_state();
    const glm::mat4 view = glm::lookAtRH(toGlm(camera.position()),
        toGlm(state.target), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 projection = glm::perspectiveRH_ZO(
        glm::radians(state.fov_deg), float(width) / float(height),
        state.near_plane, state.far_plane);
    const glm::mat4 vp = projection * view;

    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (int i = 0; i < 8; ++i)
    {
        const glm::vec3 corner(i & 1 ? bmax.x : bmin.x,
            i & 2 ? bmax.y : bmin.y, i & 4 ? bmax.z : bmin.z);
        const glm::vec4 clip = vp * glm::vec4(corner, 1.0f);
        if (clip.w <= 1e-4f)
            return false;
        const float sx = ((clip.x / clip.w) * 0.5f + 0.5f) * width;
        const float sy = (1.0f - ((clip.y / clip.w) * 0.5f + 0.5f)) * height;
        if (!std::isfinite(sx) || !std::isfinite(sy))
            return false;
        minX = std::min(minX, sx);
        maxX = std::max(maxX, sx);
        minY = std::min(minY, sy);
        maxY = std::max(maxY, sy);
    }
    *out = glm::vec4(minX, minY, maxX, maxY);
    return true;
}

// 隐藏行的灰显色（对称 RGB，字节序无关）；0 = 默认色。
constexpr vgui_color kDimmedTextColor = 0xFF9A9A9Au;

} // namespace

// -------------------------------------------------------------------------

outliner_bridge::outliner_bridge(mr::Renderer& renderer,
    vgui_editor_kit::editor_shell& shell,
    vgui_editor_kit::editor_context& context, vgui_context* ui)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , ui_(ui)
{
}

outliner_bridge::~outliner_bridge()
{
    destroyIcons();
}

void outliner_bridge::buildIcons()
{
    if (!ui_ || iconCube_)
        return;
    iconCube_ = uploadIcon(ui_, makeCubeIcon());
    iconLight_ = uploadIcon(ui_, makeLightIcon());
    iconEmpty_ = uploadIcon(ui_, makeEmptyIcon());
}

void outliner_bridge::destroyIcons()
{
    if (iconCube_) { vgui_texture_destroy(iconCube_); iconCube_ = nullptr; }
    if (iconLight_) { vgui_texture_destroy(iconLight_); iconLight_ = nullptr; }
    if (iconEmpty_) { vgui_texture_destroy(iconEmpty_); iconEmpty_ = nullptr; }
}

bool outliner_bridge::hasNode(std::uint64_t id) const
{
    const std::size_t node = nodeFromId(id);
    return id != 0 && node < renderer_.entityCount()
        && renderer_.scene().nodes[node].inScene;
}

bool outliner_bridge::nodeVisible(std::size_t node) const
{
    return node < renderer_.entityCount()
        && renderer_.scene().nodes[node].visible;
}

bool outliner_bridge::nodeEffectiveVisible(std::size_t node) const
{
    bool out = false;
    return renderer_.entityVisible(node, out) && out;
}

bool outliner_bridge::nodeLocked(std::size_t node) const
{
    return locked_.count(node) != 0;
}

bool outliner_bridge::nodeHasGeometry(std::size_t node) const
{
    mr::NodeSnapshot snapshot;
    if (!renderer_.nodeSnapshot(node, snapshot))
        return false;
    const glm::vec3 extent = snapshot.boundsMax - snapshot.boundsMin;
    return glm::dot(extent, extent) > 1e-12f;
}

void outliner_bridge::notifyMutation()
{
    if (mutationHook_)
        mutationHook_();
}

std::string outliner_bridge::displayName(std::uint64_t id) const
{
    const auto overrideIt = nameOverrides_.find(id);
    if (overrideIt != nameOverrides_.end())
        return overrideIt->second;
    const std::size_t node = nodeFromId(id);
    if (node < renderer_.entityCount())
    {
        const std::string& name = renderer_.scene().nodes[node].name;
        if (!name.empty())
            return name;
        return "Node " + std::to_string(node);
    }
    return {};
}

void outliner_bridge::refreshTree()
{
    roots_.clear();
    children_.clear();
    lightNodes_.clear();

    const mr::asset::Scene& scene = renderer_.scene();
    const std::size_t count = scene.nodes.size();
    for (std::size_t i = 0; i < count; ++i)
    {
        const mr::asset::SceneNode& node = scene.nodes[i];
        if (!node.inScene)
            continue; // M17-01 tombstone：不进树
        if (node.parent < 0)
            roots_.push_back(i);
        else
            children_[std::size_t(node.parent)].push_back(i);
    }
    for (const mr::asset::PunctualLight& light : scene.lights)
        if (light.node >= 0 && std::size_t(light.node) < count)
            lightNodes_.insert(std::size_t(light.node));
}

void outliner_bridge::syncVisibilityFlags()
{
    outliner_view& outliner = shell_.scene();
    const mr::asset::Scene& scene = renderer_.scene();
    for (std::size_t i = 0; i < scene.nodes.size(); ++i)
        if (scene.nodes[i].inScene && !scene.nodes[i].visible)
            outliner.set_object_visibility(idFromNode(i), false);
}

void outliner_bridge::onGenerationChanged()
{
    // 上一代的所有 id 作废：显示层重命名、锁定状态与选中集一并清空。
    nameOverrides_.clear();
    locked_.clear();
    context_.clear_selection();

    refreshTree();
    shell_.scene().scene_changed();
    syncVisibilityFlags();

    if (generation_ != 0)
    {
        std::size_t inScene = 0;
        for (const mr::asset::SceneNode& node : renderer_.scene().nodes)
            inScene += node.inScene ? 1 : 0;
        mr::logInfo("outliner: %d root(s) / %d in-scene node(s) (generation %llu)",
            int(roots_.size()), int(inScene), (unsigned long long)generation_);

        // mr 的自动取景被每帧相机写回覆盖，装载后把轨道相机对到场景包围盒。
        const mr::asset::Scene& scene = renderer_.scene();
        const glm::vec3 extent = scene.boundsMax - scene.boundsMin;
        if (glm::dot(extent, extent) > 1e-12f)
        {
            camera_state state = shell_.camera().get_state();
            state.target = camera_vec3{ (scene.boundsMin.x + scene.boundsMax.x) * 0.5f,
                (scene.boundsMin.y + scene.boundsMax.y) * 0.5f,
                (scene.boundsMin.z + scene.boundsMax.z) * 0.5f };
            const float radius = std::max(glm::length(extent) * 0.5f, 0.5f);
            state.distance = std::max(radius * 2.4f, state.near_plane * 10.0f);
            shell_.camera().set_state(state);
        }
    }
}

void outliner_bridge::wire()
{
    outliner_view& outliner = shell_.scene();
    outliner.set_command_stack(&context_.commands());

    // ---- virtual row source：mr 场景树 → outliner 行 -------------------
    outliner_view::scene_source source;
    source.root_count = [this]() { return roots_.size(); };
    source.root_at = [this](std::size_t index) -> object_id
    {
        return index < roots_.size() ? idFromNode(roots_[index]) : invalid_object;
    };
    source.child_count = [this](object_id id) -> std::size_t
    {
        const auto it = children_.find(nodeFromId(id));
        return it == children_.end() ? 0 : it->second.size();
    };
    source.child_at = [this](object_id id, std::size_t index) -> object_id
    {
        const auto it = children_.find(nodeFromId(id));
        return it == children_.end() || index >= it->second.size()
            ? invalid_object
            : idFromNode(it->second[index]);
    };
    source.name = [this](object_id id) { return displayName(id); };
    source.parent_of = [this](object_id id) -> object_id
    {
        const std::size_t node = nodeFromId(id);
        if (!hasNode(id) || node >= renderer_.entityCount())
            return invalid_object;
        const int parent = renderer_.scene().nodes[node].parent;
        return parent >= 0 ? idFromNode(std::size_t(parent)) : invalid_object;
    };
    source.icon = [this](object_id id) -> vgui_texture*
    {
        if (!hasNode(id))
            return nullptr;
        const std::size_t node = nodeFromId(id);
        if (lightNodes_.count(node))
            return iconLight_;
        return nodeHasGeometry(node) ? iconCube_ : iconEmpty_;
    };
    // 锁定不禁用行：锁定只影响视口拾取，outliner 里仍可选中/编辑。
    source.enabled = [](object_id) { return 1; };
    source.text_color = [this](object_id id) -> vgui_color
    {
        const std::size_t node = nodeFromId(id);
        if (!hasNode(id) || !nodeVisible(node))
            return kDimmedTextColor;
        return 0; // 默认色
    };
    outliner.set_scene_source(std::move(source));
    refreshTree();
    outliner.scene_changed();

    // ---- 显示层重命名（mr 无 mr_entity_rename，库符号冻结）--------------
    outliner.set_rename_handler([this](object_id id, const std::string& name)
    {
        if (name.empty() || name.size() > 64 || !hasNode(id))
            return false;
        nameOverrides_[id] = name;
        shell_.scene().scene_row_changed(id);
        notifyMutation(); // Inspector 的 Name 行跟着刷
        return true;
    });

    // ---- 右键菜单 / 快捷键：复制、删除、聚焦真实现，Add Empty 留给 E06 --
    outliner.set_action_handler(
        [this](outliner_view::action kind, const std::vector<object_id>& nodes)
    {
        switch (kind)
        {
        case outliner_view::action::duplicate:
        {
            // 只复制集合里最顶层的节点；后代随子树一起复制。
            bool any = false;
            std::uint64_t lastCreated = invalid_object;
            for (object_id id : nodes)
            {
                const std::size_t node = nodeFromId(id);
                if (!hasNode(id))
                    continue;
                bool ancestorQueued = false;
                for (object_id other : nodes)
                {
                    if (other == id)
                        continue;
                    // 沿 parent 链上溯；other 是 id 的祖先则 id 随子树复制，
                    // 单独复制它会产生重复副本。
                    std::size_t p = node;
                    while (p < renderer_.entityCount())
                    {
                        const int parent = renderer_.scene().nodes[p].parent;
                        if (parent < 0)
                            break;
                        if (other == idFromNode(std::size_t(parent)))
                        {
                            ancestorQueued = true;
                            break;
                        }
                        p = std::size_t(parent);
                    }
                    if (ancestorQueued)
                        break;
                }
                if (ancestorQueued)
                    continue;
                std::uint32_t created = 0;
                std::string error;
                if (!renderer_.duplicateEntityNode(node, created, error))
                {
                    mr::logWarn("duplicate node %d failed: %s", int(node),
                        error.c_str());
                    continue;
                }
                any = true;
                lastCreated = idFromNode(created);
                mr::logInfo("duplicated node %d -> %d", int(node), int(created));
            }
            if (any)
            {
                refreshTree();
                shell_.scene().scene_changed();
                if (lastCreated != invalid_object)
                    context_.set_selection(lastCreated);
                shell_.set_status("duplicated " + std::to_string(nodes.size())
                    + " node(s)");
                notifyMutation();
            }
            return any;
        }
        case outliner_view::action::remove:
        {
            bool any = false;
            for (object_id id : nodes)
            {
                const std::size_t node = nodeFromId(id);
                if (!hasNode(id))
                    continue; // 已随祖先整棵移除
                std::string error;
                if (!renderer_.removeEntityNode(node, error))
                {
                    mr::logWarn("remove node %d failed: %s", int(node),
                        error.c_str());
                    continue;
                }
                any = true;
                mr::logInfo("removed node %d", int(node));
            }
            if (any)
            {
                refreshTree();
                shell_.scene().scene_changed();
                context_.clear_selection();
                shell_.set_status("deleted " + std::to_string(nodes.size())
                    + " node(s)");
                notifyMutation();
            }
            return any;
        }
        case outliner_view::action::focus:
            return shell_.camera().focus_selection();
        case outliner_view::action::new_child:
            return false; // E06 结构化编辑
        default:
            return true; // rename / 可见性 / 锁定由 outliner 内部处理
        }
    });

    // ---- 行按钮：眼睛写 mr 可见性，锁定是宿主侧状态 ---------------------
    outliner.set_visibility_listener([this](object_id id, bool state)
    {
        const std::size_t node = nodeFromId(id);
        if (hasNode(id))
        {
            renderer_.setEntityVisible(node, state);
            notifyMutation(); // Inspector 的 Visibility 行跟着刷
        }
    });
    outliner.set_lock_listener([this](object_id id, bool locked)
    {
        const std::size_t node = nodeFromId(id);
        if (!hasNode(id))
            return;
        if (locked)
            locked_.insert(node);
        else
            locked_.erase(node);
    });

    // ---- 视口拾取：点选 / 框选 / 选中高亮 -------------------------------
    shell_.picking().set_point_picker(
        [this](const vgui_editor_kit::selection_point_query& query) -> object_id
    {
        if (!renderer_.geometryRetained())
            return invalid_object; // retainGeometry 未开，射线通路不存在
        glm::vec3 origin(0.0f), direction(0.0f);
        if (!screenRay(shell_.camera(), query.x, query.y, float(query.width),
                float(query.height), &origin, &direction))
            return invalid_object;
        mr::RayHit hit;
        if (!renderer_.queryRay(origin, direction, hit))
            return invalid_object;
        if (nodeLocked(hit.node) || !nodeEffectiveVisible(hit.node))
            return invalid_object; // 隐藏/锁定的实体不可拾取
        return idFromNode(hit.node);
    });

    shell_.picking().set_box_picker(
        [this](const vgui_editor_kit::selection_box_query& query)
            -> std::vector<object_id>
    {
        std::vector<object_id> out;
        // 框选只命中直接拥有图元的节点（与射线拾取同一粒度）；测试用该节点
        // 的子树包围盒投影。Marquee 矩形先规范化。
        const float rx0 = std::min(query.x0, query.x1);
        const float rx1 = std::max(query.x0, query.x1);
        const float ry0 = std::min(query.y0, query.y1);
        const float ry1 = std::max(query.y0, query.y1);

        // 直接拥有图元的节点集合
        std::unordered_set<std::size_t> owners;
        for (const mr::asset::Primitive& primitive : renderer_.scene().primitives)
            if (primitive.node >= 0 && primitive.indexCount > 0)
                owners.insert(std::size_t(primitive.node));

        for (std::size_t node : owners)
        {
            if (nodeLocked(node) || !nodeEffectiveVisible(node))
                continue;
            mr::NodeSnapshot snapshot;
            if (!renderer_.nodeSnapshot(node, snapshot))
                continue;
            glm::vec4 rect(0.0f);
            if (!projectBounds(shell_.camera(), float(query.width),
                    float(query.height), snapshot.boundsMin, snapshot.boundsMax,
                    &rect))
                continue;
            if (rect.x >= rx1 || rect.z <= rx0 || rect.y >= ry1 || rect.w <= ry0)
                continue;
            out.push_back(idFromNode(node));
        }
        return out;
    });

    shell_.picking().set_highlight_provider(
        [this](const std::vector<object_id>& ids)
            -> std::vector<vgui_editor_kit::selection_box>
    {
        std::vector<vgui_editor_kit::selection_box> out;
        float width = 0.0f, height = 0.0f;
        shell_.viewport().get_content_rect(nullptr, nullptr, &width, &height);
        for (object_id id : ids)
        {
            const std::size_t node = nodeFromId(id);
            if (!hasNode(id) || !nodeEffectiveVisible(node))
                continue;
            mr::NodeSnapshot snapshot;
            if (!renderer_.nodeSnapshot(node, snapshot))
                continue;
            glm::vec4 rect(0.0f);
            if (!projectBounds(shell_.camera(), width, height,
                    snapshot.boundsMin, snapshot.boundsMax, &rect))
                continue;
            vgui_editor_kit::selection_box item;
            item.id = id;
            item.x = rect.x;
            item.y = rect.y;
            item.width = rect.z - rect.x;
            item.height = rect.w - rect.y;
            out.push_back(item);
        }
        return out;
    });

    // ---- F 取景：选中集包围盒（无选中 = 场景包围盒）---------------------
    shell_.camera().set_focus_provider([this](vgui_editor_kit::camera_focus* out)
    {
        if (!out)
            return false;
        glm::vec3 mn(1e30f), mx(-1e30f);
        bool any = false;
        for (object_id id : context_.selection_ids())
        {
            const std::size_t node = nodeFromId(id);
            if (!hasNode(id))
                continue;
            mr::NodeSnapshot snapshot;
            if (!renderer_.nodeSnapshot(node, snapshot))
                continue;
            mn = glm::min(mn, snapshot.boundsMin);
            mx = glm::max(mx, snapshot.boundsMax);
            any = true;
        }
        if (!any)
        {
            const mr::asset::Scene& scene = renderer_.scene();
            const glm::vec3 extent = scene.boundsMax - scene.boundsMin;
            if (glm::dot(extent, extent) <= 1e-12f)
                return false;
            mn = scene.boundsMin;
            mx = scene.boundsMax;
            any = true;
        }
        out->center = camera_vec3{ (mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f,
            (mn.z + mx.z) * 0.5f };
        out->radius = std::max(glm::length(mx - mn) * 0.5f, 0.5f);
        return any;
    });

    buildIcons();
}

void outliner_bridge::tick(mr::Viewport& mainViewport, bool selftestPick)
{
    selftestPending_ = selftestPending_ || selftestPick;

    // 装载换代检测：glTF 重载后所有节点 id 作废。
    const std::uint64_t generation = renderer_.worldGeneration();
    if (generation != generation_)
    {
        generation_ = generation;
        onGenerationChanged();
    }

    // 轨道相机写回主视口：拾取射线与渲染画面共用同一套相机状态。
    const vgui_editor_kit::viewport_camera& camera = shell_.camera();
    const camera_state state = camera.get_state();
    mr::ViewportView view;
    view.enabled = true;
    view.projection = 0;
    view.fovY = glm::radians(state.fov_deg);
    view.nearPlane = state.near_plane;
    view.farPlane = state.far_plane;
    view.position = toGlm(camera.position());
    view.target = toGlm(state.target);
    view.up = glm::vec3(0.0f, 1.0f, 0.0f);
    std::string error;
    if (!renderer_.setViewportView(mainViewport, view, error))
        mr::logWarn("viewport view sync failed: %s", error.c_str());

    if (selftestPending_ && !selftestDone_ && generation_ != 0)
    {
        float ox = 0.0f, oy = 0.0f, w = 0.0f, h = 0.0f;
        shell_.viewport().get_content_rect(&ox, &oy, &w, &h);
        if (w <= 1.0f || h <= 1.0f)
            return; // 面板还没拿到布局尺寸，等下一帧

        selftestDone_ = true;
        glm::vec3 origin(0.0f), direction(0.0f);
        if (screenRay(camera, (w - 1.0f) * 0.5f, (h - 1.0f) * 0.5f, w, h,
                &origin, &direction))
        {
            mr::RayHit hit;
            if (renderer_.queryRay(origin, direction, hit))
            {
                mr::logInfo("selftest pick: center ray -> node %d \"%s\"",
                    int(hit.node),
                    displayName(idFromNode(hit.node)).c_str());
                context_.set_selection(idFromNode(hit.node));
                const std::vector<object_id> selected =
                    shell_.scene().selection_objects();
                mr::logInfo("selftest pick: outliner selection %d -> %s",
                    int(selected.size()),
                    !selected.empty()
                        ? displayName(selected.front()).c_str()
                        : "(empty)");
            }
            else
            {
                mr::logInfo("selftest pick: center ray -> (no hit)");
            }
        }
        else
        {
            mr::logInfo("selftest pick: screen ray unavailable");
        }
    }
}
