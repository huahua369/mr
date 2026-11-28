// sample/editor/gizmo_bridge.cpp — E05 Gizmo（实现见头文件）

#include "gizmo_bridge.h"

#include "inspector_bridge.h"
#include "view_math.h"

#include "core/log.h"

#include <vgui/editor/command_stack.h>
#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/viewport_camera.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

namespace {

using namespace vgui_editor_kit;

glm::vec3 worldPositionOf(const mr::NodeSnapshot& snapshot)
{
    return glm::vec3(snapshot.world[3]);
}

// 父/自身世界线性部分的旋转近似：列归一化后转四元数。非均匀父缩放下是
// 近似（与 vgui 样例 editor_transform 的「最近局部轴」口径一致）。
glm::quat linearQuatOf(const glm::mat4& world)
{
    const glm::vec3 colX(world[0]), colY(world[1]), colZ(world[2]);
    const float lx = glm::length(colX), ly = glm::length(colY),
        lz = glm::length(colZ);
    if (lx < 1e-8f || ly < 1e-8f || lz < 1e-8f)
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    return glm::quat_cast(glm::mat3(colX / lx, colY / ly, colZ / lz));
}

} // namespace

// -------------------------------------------------------------------------

gizmo_bridge::gizmo_bridge(mr::Renderer& renderer,
    vgui_editor_kit::editor_shell& shell,
    vgui_editor_kit::editor_context& context, vgui_context* ui)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , ui_(ui)
{
}

gizmo_bridge::~gizmo_bridge() = default;

void gizmo_bridge::wire()
{
    viewport_gizmo& gizmo = shell_.gizmo();
    gizmo.set_frame_provider([this] { return frameForSelection(); });
    gizmo.set_projection([this](const camera_vec3& world, float* x, float* y)
    {
        float width = 0, height = 0;
        shell_.viewport().get_content_rect(nullptr, nullptr, &width, &height);
        return view_math::projectPoint(shell_.camera(), width, height,
            view_math::toGlm(world), x, y);
    });
    gizmo.set_ray_provider([this](float x, float y, gizmo_ray* out)
    {
        if (!out)
            return false;
        float width = 0, height = 0;
        shell_.viewport().get_content_rect(nullptr, nullptr, &width, &height);
        glm::vec3 origin(0), direction(0);
        if (!view_math::screenRay(shell_.camera(), x, y, width, height,
                &origin, &direction))
            return false;
        out->origin = {origin.x, origin.y, origin.z};
        out->direction = {direction.x, direction.y, direction.z};
        return true;
    });
    gizmo.set_transform_handler([this](gizmo_phase phase,
        const gizmo_transform& transform) { onTransform(phase, transform); });
}

// ---- frame：枢轴 + 轴（按 gizmo 空间解析）------------------------------

glm::quat gizmo_bridge::worldQuatOf(std::size_t node) const
{
    mr::NodeSnapshot snapshot;
    if (!renderer_.nodeSnapshot(node, snapshot))
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    return linearQuatOf(snapshot.world);
}

glm::quat gizmo_bridge::linearQuat(const glm::mat4& world)
{
    return linearQuatOf(world);
}

gizmo_frame gizmo_bridge::frameForSelection()
{
    renderer_.foldEditedPose(); // v1.6.1：pivot 读编辑姿态（Scene 视口所见）
    const std::vector<std::uint64_t> ids = context_.selection_ids();
    gizmo_frame frame;
    if (ids.empty())
        return frame;

    // 枢轴 = 选中集子树包围盒并集中心（E03 取景同逻辑）；全无几何退化时
    // 退回世界位置均值。
    glm::vec3 boundsMin(1e30f), boundsMax(-1e30f);
    bool anyBounds = false;
    glm::vec3 positionSum(0.0f);
    std::size_t validCount = 0;
    for (std::uint64_t id : ids)
    {
        const std::size_t node = id != 0 ? std::size_t(id - 1) : ~std::size_t(0);
        mr::NodeSnapshot snapshot;
        if (node >= renderer_.entityCount()
            || !renderer_.scene().nodes[node].inScene
            || !renderer_.nodeSnapshot(node, snapshot))
            continue;
        boundsMin = glm::min(boundsMin, snapshot.boundsMin);
        boundsMax = glm::max(boundsMax, snapshot.boundsMax);
        positionSum += worldPositionOf(snapshot);
        ++validCount;
        anyBounds = true;
    }
    if (validCount == 0)
        return frame;

    glm::vec3 pivot;
    if (anyBounds && glm::dot(boundsMax - boundsMin, boundsMax - boundsMin) > 1e-12f)
        pivot = (boundsMin + boundsMax) * 0.5f;
    else
        pivot = positionSum / float(validCount);

    frame.valid = true;
    frame.origin = {pivot.x, pivot.y, pivot.z};
    frame.screen_length = 0.0f; // 用 kit 默认手柄长度

    const gizmo_space space = shell_.gizmo().space();
    if (space == gizmo_space::screen)
    {
        // 环面向相机；axis[2] 取视线反向，保持右手系（vgui 样例同口径）。
        const viewport_camera& camera = shell_.camera();
        const glm::vec3 right = view_math::toGlm(camera.right());
        const glm::vec3 up = view_math::toGlm(camera.up());
        const glm::vec3 back = -view_math::toGlm(camera.forward());
        frame.axis[0] = {right.x, right.y, right.z};
        frame.axis[1] = {up.x, up.y, up.z};
        frame.axis[2] = {back.x, back.y, back.z};
        return frame;
    }

    glm::quat orientation(1.0f, 0.0f, 0.0f, 0.0f);
    const std::uint64_t primary = context_.selection();
    const std::size_t primaryNode = primary != 0 ? std::size_t(primary - 1) : ~std::size_t(0);
    if (space == gizmo_space::local && primaryNode < renderer_.entityCount())
    {
        orientation = worldQuatOf(primaryNode);
    }
    else if (space == gizmo_space::parent && primaryNode < renderer_.entityCount())
    {
        const int parent = renderer_.scene().nodes[primaryNode].parent;
        orientation = parent >= 0 ? worldQuatOf(std::size_t(parent))
            : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    const glm::mat3 basis = glm::mat3_cast(orientation);
    for (int i = 0; i < 3; ++i)
    {
        const glm::vec3 axis = basis[i];
        frame.axis[i] = {axis.x, axis.y, axis.z};
    }
    return frame;
}

// ---- 拖拽生命周期 ------------------------------------------------------

void gizmo_bridge::onTransform(gizmo_phase phase, const gizmo_transform& transform)
{
    switch (phase)
    {
    case gizmo_phase::begin:
        beginCapture();
        break;
    case gizmo_phase::preview:
        if (applyGizmo(transform) && refreshHook_)
            refreshHook_();
        break;
    case gizmo_phase::commit:
        applyGizmo(transform);
        pushCommand(transform);
        if (refreshHook_)
            refreshHook_();
        break;
    case gizmo_phase::cancel:
        restoreBegin();
        shell_.set_status("gizmo cancelled");
        if (refreshHook_)
            refreshHook_();
        break;
    }
}

void gizmo_bridge::beginCapture()
{
    renderer_.foldEditedPose(); // v1.6.1：拖拽基读编辑姿态（与 Scene 视口一致）
    begin_.clear();
    for (std::uint64_t id : context_.selection_ids())
    {
        const std::size_t node = id != 0 ? std::size_t(id - 1) : ~std::size_t(0);
        if (node >= renderer_.entityCount()
            || !renderer_.scene().nodes[node].inScene)
            continue;
        // matrix 编辑的节点先转 TRS，之后局部 TRS 读写与画面一致。
        materializeEntityTransform(renderer_, node);

        node_trs entry;
        if (!readEditableTransform(renderer_, node, entry.local))
            continue;
        const int parent = renderer_.scene().nodes[node].parent;
        if (parent >= 0)
        {
            mr::NodeSnapshot parentSnapshot;
            if (renderer_.nodeSnapshot(std::size_t(parent), parentSnapshot))
                entry.parentWorld = parentSnapshot.world;
        }
        mr::NodeSnapshot snapshot;
        if (renderer_.nodeSnapshot(node, snapshot))
        {
            entry.worldPos = worldPositionOf(snapshot);
            entry.worldRot = linearQuatOf(snapshot.world);
        }
        begin_.emplace(id, entry);
    }
}

bool gizmo_bridge::applyGizmo(const gizmo_transform& transform)
{
    if (begin_.empty() || !changed(transform))
        return false;

    switch (transform.mode)
    {
    case gizmo_mode::translate:
    {
        const glm::vec3 delta = view_math::toGlm(transform.translation);
        for (const auto& [id, entry] : begin_)
        {
            mr::EntityTransform local = entry.local;
            local.translation += glm::mat3(glm::inverse(entry.parentWorld)) * delta;
            renderer_.setEntityTransform(std::size_t(id - 1), local);
        }
        return true;
    }
    case gizmo_mode::rotate:
    {
        const glm::vec3 axisAngle = view_math::toGlm(transform.rotation);
        const float angle = glm::length(axisAngle);
        if (angle < 1e-6f)
            return false;
        const glm::quat worldRotation = glm::angleAxis(angle, axisAngle / angle);
        const glm::vec3 pivot = view_math::toGlm(transform.origin);
        for (const auto& [id, entry] : begin_)
        {
            mr::EntityTransform local = entry.local;
            const glm::vec3 offset = entry.worldPos - pivot;
            const glm::vec3 worldDelta = worldRotation * offset - offset;
            local.translation
                += glm::mat3(glm::inverse(entry.parentWorld)) * worldDelta;
            const glm::quat parentQuat = linearQuat(entry.parentWorld);
            local.rotation = glm::normalize(
                glm::inverse(parentQuat) * worldRotation * parentQuat
                * entry.local.rotation);
            renderer_.setEntityTransform(std::size_t(id - 1), local);
        }
        return true;
    }
    case gizmo_mode::scale:
    {
        const glm::vec3 pivot = view_math::toGlm(transform.origin);
        const glm::vec3 axes[3] = {view_math::toGlm(transform.axis[0]),
            view_math::toGlm(transform.axis[1]),
            view_math::toGlm(transform.axis[2])};
        const float factors[3] = {transform.scale.x, transform.scale.y,
            transform.scale.z};
        for (const auto& [id, entry] : begin_)
        {
            mr::EntityTransform local = entry.local;
            // 位置沿帧轴向枢轴收放。
            const glm::vec3 offset = entry.worldPos - pivot;
            glm::vec3 worldDelta(0.0f);
            for (int i = 0; i < 3; ++i)
                worldDelta += axes[i] * (glm::dot(offset, axes[i]) * (factors[i] - 1.0f));
            local.translation
                += glm::mat3(glm::inverse(entry.parentWorld)) * worldDelta;
            // 帧轴因子映射到节点最近的局部轴（世界旋转的列）。
            const glm::mat3 worldAxes = glm::mat3_cast(entry.worldRot);
            glm::vec3 localFactors(1.0f);
            for (int i = 0; i < 3; ++i)
            {
                int best = 0;
                float bestDot = -1.0f;
                for (int j = 0; j < 3; ++j)
                {
                    const float d = std::fabs(glm::dot(axes[i], worldAxes[j]));
                    if (d > bestDot)
                    {
                        bestDot = d;
                        best = j;
                    }
                }
                localFactors[best] *= factors[i];
            }
            local.scale = entry.local.scale * localFactors;
            renderer_.setEntityTransform(std::size_t(id - 1), local);
        }
        return true;
    }
    }
    return false;
}

bool gizmo_bridge::changed(const gizmo_transform& transform) const
{
    const glm::vec3 translation = view_math::toGlm(transform.translation);
    const glm::vec3 rotation = view_math::toGlm(transform.rotation);
    const glm::vec3 scale = view_math::toGlm(transform.scale);
    return glm::dot(translation, translation) > 1e-12f
        || glm::dot(rotation, rotation) > 1e-12f
        || std::fabs(scale.x - 1.0f) > 1e-5f
        || std::fabs(scale.y - 1.0f) > 1e-5f
        || std::fabs(scale.z - 1.0f) > 1e-5f;
}

void gizmo_bridge::writeTrs(const trs_map& snapshots)
{
    for (const auto& [id, entry] : snapshots)
        renderer_.setEntityTransform(std::size_t(id - 1), entry.local);
}

void gizmo_bridge::restoreBegin()
{
    writeTrs(begin_);
}

void gizmo_bridge::pushCommand(const gizmo_transform& transform)
{
    if (begin_.empty() || !changed(transform))
        return;

    // after = 重放后的现值；before = begin 快照。undo/redo 各整段还原。
    trs_map after;
    for (const auto& [id, entry] : begin_)
    {
        node_trs current = entry;
        if (readEditableTransform(renderer_, std::size_t(id - 1), current.local))
            after.emplace(id, current);
    }

    const char* name = transform.mode == gizmo_mode::translate ? "Translate"
        : transform.mode == gizmo_mode::rotate ? "Rotate"
        : "Scale";
    context_.commands().push(std::make_unique<function_command>(name,
        [this, after] { writeTrs(after); if (refreshHook_) refreshHook_(); },
        [this, before = begin_] { writeTrs(before); if (refreshHook_) refreshHook_(); }));
    shell_.refresh_commands();

    char text[128] = {};
    if (transform.mode == gizmo_mode::translate)
    {
        const glm::vec3 d = view_math::toGlm(transform.translation);
        std::snprintf(text, sizeof(text), "translated %.2f %.2f %.2f", d.x, d.y, d.z);
    }
    else if (transform.mode == gizmo_mode::rotate)
    {
        const glm::vec3 axisAngle = view_math::toGlm(transform.rotation);
        std::snprintf(text, sizeof(text), "rotated %.1f deg",
            double(glm::degrees(glm::length(axisAngle))));
    }
    else
    {
        const glm::vec3 s = view_math::toGlm(transform.scale);
        std::snprintf(text, sizeof(text), "scaled %.3f %.3f %.3f", s.x, s.y, s.z);
    }
    shell_.set_status(text);
    mr::logInfo("gizmo: %s (%d node(s))", name, int(begin_.size()));
}

// ---- AABB 线框 ---------------------------------------------------------

void gizmo_bridge::rebuildHostLines()
{
    const std::vector<std::uint64_t> ids = context_.selection_ids();
    if (ids.empty())
    {
        if (hadLines_)
        {
            renderer_.clearHostLines();
            hadLines_ = false;
        }
        return;
    }

    // 每个选中节点 12 条棱 + 8 个角点的内向刻线（「顶点点」用线段表达）。
    std::vector<mr::LineVertex> verts;
    verts.reserve(ids.size() * (24 + 48));
    const glm::vec4 color(1.35f, 0.9f, 0.25f, 1.0f); // HDR 橙黄，tonemap 后不过曝
    for (std::uint64_t id : ids)
    {
        const std::size_t node = id != 0 ? std::size_t(id - 1) : ~std::size_t(0);
        mr::NodeSnapshot snapshot;
        if (node >= renderer_.entityCount()
            || !renderer_.scene().nodes[node].inScene
            || !renderer_.nodeSnapshot(node, snapshot))
            continue;
        const glm::vec3 bmin = snapshot.boundsMin;
        const glm::vec3 bmax = snapshot.boundsMax;
        if (glm::dot(bmax - bmin, bmax - bmin) <= 1e-12f)
            continue; // 纯节点：没有可见包围盒
        const float tickLength = std::max(glm::length(bmax - bmin) * 0.02f, 0.01f);

        auto addSegment = [&](const glm::vec3& a, const glm::vec3& b)
        {
            verts.push_back({glm::vec4(a, 1.0f), color});
            verts.push_back({glm::vec4(b, 1.0f), color});
        };
        glm::vec3 corner[8];
        for (int i = 0; i < 8; ++i)
            corner[i] = glm::vec3(i & 1 ? bmax.x : bmin.x,
                i & 2 ? bmax.y : bmin.y, i & 4 ? bmax.z : bmin.z);
        // 位编码下相差恰好一位的角点对即一条棱。
        for (int i = 0; i < 8; ++i)
            for (int bit = 0; bit < 3; ++bit)
            {
                const int j = i ^ (1 << bit);
                if (j > i)
                    addSegment(corner[i], corner[j]);
            }
        // 角点刻线：从角点沿盒内方向画三小段。
        for (int i = 0; i < 8; ++i)
        {
            const glm::vec3 inward((i & 1) ? -1.0f : 1.0f,
                (i & 2) ? -1.0f : 1.0f, (i & 4) ? -1.0f : 1.0f);
            for (int bit = 0; bit < 3; ++bit)
            {
                glm::vec3 dir(0.0f);
                dir[bit] = inward[bit] * tickLength;
                addSegment(corner[i], corner[i] + dir);
            }
        }
    }

    if (verts.empty())
    {
        if (hadLines_)
        {
            renderer_.clearHostLines();
            hadLines_ = false;
        }
        return;
    }
    renderer_.setHostLines(verts.data(), std::uint32_t(verts.size()));
    hadLines_ = true;
}

// ---- 每帧 + 自测 -------------------------------------------------------

void gizmo_bridge::tick(bool selftestPick)
{
    // v1.6.1：AABB 线框读编辑姿态（Scene 视口所见；Play 中模拟姿态在
    // 预览视口，线框若读它会飘离可见物体）。
    renderer_.foldEditedPose();
    selftestPending_ = selftestPending_ || selftestPick;
    rebuildHostLines();

    if (selftestPending_ && !selftestDone_ && renderer_.worldGeneration() != 0
        && context_.selection() != 0)
    {
        selftestDone_ = true;
        runSelftest();
    }
}

void gizmo_bridge::runSelftest()
{
    mr::logInfo("selftest gizmo: %d host line vertices on selection",
        renderer_.hostLineCount());

    // 程序化走同一条拖拽路径：begin → preview(+0.25,0,0) → commit → undo。
    const gizmo_frame frame = frameForSelection();
    gizmo_transform delta;
    delta.mode = gizmo_mode::translate;
    delta.handle = gizmo_handle::axis_x;
    delta.origin = frame.origin;
    for (int i = 0; i < 3; ++i)
        delta.axis[i] = frame.axis[i];
    delta.translation = {0.25f, 0.0f, 0.0f};

    const std::uint64_t id = context_.selection();
    const std::size_t node = std::size_t(id - 1);
    mr::EntityTransform before;
    const float startX = readEditableTransform(renderer_, node, before)
        ? before.translation.x : 0.0f;
    onTransform(gizmo_phase::begin, delta);
    onTransform(gizmo_phase::preview, delta);
    onTransform(gizmo_phase::commit, delta);

    mr::EntityTransform t;
    float afterX = 0;
    if (readEditableTransform(renderer_, node, t))
        afterX = t.translation.x;
    mr::logInfo("selftest gizmo: translate commit -> readback x=%.5g (expected %.5g)",
        double(afterX), double(startX + 0.25f));

    context_.commands().undo();
    mr::EntityTransform r;
    const float restoredX = readEditableTransform(renderer_, node, r)
        ? r.translation.x : 0.0f;
    mr::logInfo("selftest gizmo: undo -> readback x=%.5g (expected %.5g)",
        double(restoredX), double(startX));
}
