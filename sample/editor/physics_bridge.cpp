// sample/editor/physics_bridge.cpp — v1.3 物理接入（实现见头文件）
//
// 双形态：MR_EDITOR_PHYSICS=1（MR_PHYSICS_JOLT=ON 配置）时 Impl 持有真实
// Jolt 世界；否则全 stub。参照 sample/physics/step_host.cpp 的 M10-03 形状
// （Jolt v5.6.0 三件套、2 层、Update(dt,1)、逐体写回、restore 臂）。

#include "physics_bridge.h"

#include "inspector_bridge.h"   // readEditableTransform / materializeEntityTransform
#include "outliner_bridge.h"

#include "core/log.h"

#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

#ifdef MR_EDITOR_PHYSICS
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#endif

// -------------------------------------------------------------------------

#ifdef MR_EDITOR_PHYSICS
namespace {

constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr JPH::ObjectLayer kLayerDynamic = 1;

} // namespace
#endif

struct physics_bridge::Impl
{
#ifdef MR_EDITOR_PHYSICS
    Impl(mr::Renderer& rendererRef, vgui_editor_kit::editor_shell& shellRef,
        vgui_editor_kit::editor_context& contextRef, outliner_bridge& outlinerRef)
        : renderer(rendererRef)
        , shell(shellRef)
        , context(contextRef)
        , outliner(outlinerRef)
    {
        // PhysicsSystem::Init 保存三个接口的指针——成员声明必须先于 system
        //（M10-00 的生命周期教训，与样例 Scenario 同形）。
        layers.MapObjectToBroadPhaseLayer(kLayerStatic, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(kLayerDynamic, JPH::BroadPhaseLayer(1));
        system.Init(256, 0, 256, 256, layers, vs_broadphase, vs_object);
        system.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));
    }

    mr::Renderer& renderer;
    vgui_editor_kit::editor_shell& shell;
    vgui_editor_kit::editor_context& context;
    outliner_bridge& outliner;

    JPH::BroadPhaseLayerInterfaceTable layers { 2, 2 };
    JPH::ObjectVsBroadPhaseLayerFilter vs_broadphase;
    JPH::ObjectLayerPairFilter vs_object;
    JPH::PhysicsSystem system;
    JPH::TempAllocatorImpl allocator { 16 * 1024 * 1024 };
    JPH::JobSystemSingleThreaded jobs { JPH::cMaxPhysicsJobs };

    struct Body
    {
        std::uint64_t node = 0;   // object_id（节点索引 + 1）
        JPH::BodyID id;
        mr::EntityTransform baseline;
        JPH::RVec3 startPosition { 0.0, 0.0, 0.0 };
        bool dynamic = false;
    };
    std::vector<Body> bodies;
    JPH::BodyID ground;
    std::uint32_t ticks = 0;
    std::uint32_t updateErrors = 0;
    std::uint32_t writeRefusals = 0;
#else
    mr::Renderer& renderer;
    vgui_editor_kit::editor_shell& shell;
    vgui_editor_kit::editor_context& context;
    outliner_bridge& outliner;
#endif
};

#ifdef MR_EDITOR_PHYSICS
namespace {

// Jolt 全局三件套只做一次（进程内单编辑器实例）。
void ensureJoltGlobals()
{
    static bool done = false;
    if (done)
        return;
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();
    done = true;
}

} // namespace
#endif

physics_bridge::physics_bridge(mr::Renderer& renderer,
    vgui_editor_kit::editor_shell& shell,
    vgui_editor_kit::editor_context& context, outliner_bridge& outliner)
{
    (void)renderer;
    (void)shell;
    (void)context;
    (void)outliner;
#ifdef MR_EDITOR_PHYSICS
    ensureJoltGlobals();
    impl_ = new Impl(renderer, shell, context, outliner);
#endif
}

physics_bridge::~physics_bridge()
{
#ifdef MR_EDITOR_PHYSICS
    playStop();
    delete impl_;
#endif
    impl_ = nullptr;
}

bool physics_bridge::available() const
{
#ifdef MR_EDITOR_PHYSICS
    return impl_ != nullptr;
#else
    return false;
#endif
}

// ---- Play 模式边界 ------------------------------------------------------

bool physics_bridge::playStart()
{
#ifdef MR_EDITOR_PHYSICS
    if (!impl_)
        return false;
    Impl& impl = *impl_;
    playStop(); // 清掉上一次 Play 的残留

    // clip 驱动节点集：全局 clip + 各槽 clip 的通道目标（M10-02 行 7——
    // 物理只允许写不被 clip 驱动的节点）。
    std::set<std::size_t> driven;
    const auto markClip = [&](const mr::asset::Animation& clip)
    {
        for (const mr::asset::AnimationChannel& channel : clip.channels)
            if (channel.node >= 0
                && impl.renderer.scene().nodes[std::size_t(channel.node)].inScene)
                driven.insert(std::size_t(channel.node));
    };
    if (impl.renderer.hasAnimation())
        markClip(impl.renderer.scene().animations[std::size_t(impl.renderer.animationIndex())]);
    for (std::size_t slotIndex = 0; slotIndex < impl.renderer.entityClipSlotCount();
        ++slotIndex)
    {
        mr::Renderer::AnimationSlot slot;
        if (impl.renderer.entitySlotAt(slotIndex, slot)
            && slot.clip < impl.renderer.scene().animations.size())
            markClip(impl.renderer.scene().animations[slot.clip]);
    }

    // 场景包围盒 → 地面（顶面 = 包围盒 minY）。
    const mr::asset::Scene& scene = impl.renderer.scene();
    const float groundY = scene.boundsMin.y;
    const float extentX = std::max(scene.boundsMax.x - scene.boundsMin.x, 4.0f);
    const float extentZ = std::max(scene.boundsMax.z - scene.boundsMin.z, 4.0f);
    JPH::BodyInterface& bodies = impl.system.GetBodyInterfaceNoLock();
    JPH::Ref<JPH::BoxShape> groundShape = new JPH::BoxShape(
        JPH::Vec3(extentX * 0.6f + 2.0f, 0.5f, extentZ * 0.6f + 2.0f));
    JPH::BodyCreationSettings groundSettings(groundShape.GetPtr(),
        JPH::RVec3((scene.boundsMin.x + scene.boundsMax.x) * 0.5f,
            groundY - 0.5f,
            (scene.boundsMin.z + scene.boundsMax.z) * 0.5f),
        JPH::Quat::sIdentity(), JPH::EMotionType::Static, kLayerStatic);
    impl.ground = bodies.CreateAndAddBody(groundSettings,
        JPH::EActivation::DontActivate);

    // 动态体：根节点 + 单位缩放 + 子树包围盒非退化 + 子树无 clip 驱动节点。
    for (std::size_t i = 0; i < impl.renderer.entityCount(); ++i)
    {
        const mr::asset::SceneNode& node = impl.renderer.scene().nodes[i];
        if (!node.inScene || node.parent >= 0)
            continue; // 一体一节点：只挂根
        mr::EntityTransform baseline;
        if (!readEditableTransform(impl.renderer, i, baseline))
            continue;
        bool unitScale = true;
        for (int k = 0; k < 3; ++k)
            if (std::fabs(baseline.scale[k] - 1.0f) > 1.0e-4f)
                unitScale = false;
        if (!unitScale)
            continue; // 冻结口径：非单位缩放拒绝（v1 不做缩放编码）

        // 子树展开（本体 + 后代）；任一成员被 clip 驱动则整个根不建体。
        std::vector<std::size_t> subtree{i};
        for (std::size_t scan = 0; scan < subtree.size(); ++scan)
            for (std::size_t j = 0; j < impl.renderer.entityCount(); ++j)
                if (impl.renderer.scene().nodes[j].inScene
                    && impl.renderer.scene().nodes[j].parent == int(subtree[scan]))
                    subtree.push_back(j);
        bool clipDriven = false;
        for (std::size_t member : subtree)
            if (driven.count(member) != 0)
                clipDriven = true;
        if (clipDriven)
            continue;

        mr::NodeSnapshot snapshot;
        if (!impl.renderer.nodeSnapshot(i, snapshot))
            continue;
        const glm::vec3 extent = snapshot.boundsMax - snapshot.boundsMin;
        if (glm::dot(extent, extent) <= 1e-12f)
            continue; // 无几何的根没有可模拟的体

        const glm::vec3 half = glm::max(extent * 0.5f, glm::vec3(0.05f));
        const glm::vec3 center = (snapshot.boundsMin + snapshot.boundsMax) * 0.5f;
        JPH::Ref<JPH::BoxShape> shape = new JPH::BoxShape(
            JPH::Vec3(half.x, half.y, half.z));

        // 贴地根（包围盒底贴着场景最低面）= 环境静态体；其余为动态体并
        // 抬升 1.2 m 落下（M10-03 样例的 drop 形态）。
        const bool floorLevel = snapshot.boundsMin.y <= scene.boundsMin.y + 0.1f;
        const JPH::EMotionType motion = floorLevel ? JPH::EMotionType::Static
                                                   : JPH::EMotionType::Dynamic;
        JPH::BodyCreationSettings settings(shape.GetPtr(),
            JPH::RVec3(center.x, center.y, center.z),
            JPH::Quat::sIdentity(), motion,
            floorLevel ? kLayerStatic : kLayerDynamic);
        if (!floorLevel)
        {
            settings.mLinearDamping = 0.0f;
            settings.mAngularDamping = 0.0f;
        }
        const JPH::BodyID id = bodies.CreateAndAddBody(settings,
            floorLevel ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);

        Impl::Body record;
        record.node = i + 1;
        record.id = id;
        record.baseline = baseline;
        record.dynamic = !floorLevel;
        float startCenterY = center.y;
        if (!floorLevel)
        {
            const float lift = (groundY + half.y + 1.2f) - center.y;
            if (lift > 0.0f)
            {
                startCenterY = center.y + lift;
                bodies.SetPosition(id,
                    JPH::RVec3(center.x, startCenterY, center.z),
                    JPH::EActivation::Activate);
            }
        }
        record.startPosition = JPH::RVec3(center.x, startCenterY, center.z);
        impl.bodies.push_back(std::move(record));
    }

    impl.ticks = 0;
    impl.updateErrors = 0;
    impl.writeRefusals = 0;
    // v1.5：运行期姿态层接管模拟写回——编辑 TRS 从此不进 Play 的作用域。
    std::string poseError;
    if (!impl.renderer.beginRuntimePose(poseError))
    {
        mr::logWarn("physics: runtime pose layer refused: %s", poseError.c_str());
        return false;
    }
    mr::logInfo("physics: world built | %d dynamic body(s), ground y=%.2f",
        int(impl.bodies.size()), double(groundY));
    return !impl.bodies.empty();
#else
    (void)0;
    return false;
#endif
}

void physics_bridge::playStop()
{
#ifdef MR_EDITOR_PHYSICS
    if (!impl_)
        return;
    Impl& impl = *impl_;
    const bool hadWorld = !impl.bodies.empty() || !impl.ground.IsInvalid();
    JPH::BodyInterface& bodies = impl.system.GetBodyInterfaceNoLock();
    for (const Impl::Body& body : impl.bodies)
    {
        bodies.RemoveBody(body.id);
        bodies.DestroyBody(body.id);
    }
    if (!impl.ground.IsInvalid())
    {
        bodies.RemoveBody(impl.ground);
        bodies.DestroyBody(impl.ground);
        impl.ground = JPH::BodyID();
    }
    // v1.5：清运行期姿态层即还原——编辑 TRS 在 Play 中从未被写过，引擎按
    // 构造把绘制姿态带回编辑值，无需任何基线回写。
    impl.renderer.endRuntimePose();
    if (!impl.bodies.empty())
        impl.outliner.refreshAfterStructureChange(); // 姿态回编辑值后的行值重拉
    if (hadWorld)
        mr::logInfo("physics: world torn down | ticks=%u errors=%u/%u",
            impl.ticks, impl.updateErrors, impl.writeRefusals);
    impl.bodies.clear();
#endif
}

void physics_bridge::playTick(float fixedDt)
{
#ifdef MR_EDITOR_PHYSICS
    if (!impl_)
        return;
    Impl& impl = *impl_;
    if (impl.bodies.empty())
        return;
    ++impl.ticks;
    const JPH::EPhysicsUpdateError error =
        impl.system.Update(fixedDt, 1, &impl.allocator, &impl.jobs);
    if (error != JPH::EPhysicsUpdateError::None)
    {
        ++impl.updateErrors;
        return; // 冻结行 11：跳过该 tick 的整个写回
    }
    JPH::BodyInterface& bodies = impl.system.GetBodyInterfaceNoLock();
    for (const Impl::Body& body : impl.bodies)
    {
        if (!body.dynamic)
            continue;
        const JPH::RVec3 position = bodies.GetPosition(body.id);
        const JPH::Quat rotation = bodies.GetRotation(body.id).Normalized();
        mr::EntityTransform transform = body.baseline;
        // 平移 = 基线 + 体位移（体中心与根原点的初始偏移在 delta 里抵消）；
        // 旋转直接取体旋转；缩放保留。v1.5：写进运行期姿态层，编辑 TRS 不动。
        transform.translation[0] = body.baseline.translation[0]
            + float(position.GetX() - body.startPosition.GetX());
        transform.translation[1] = body.baseline.translation[1]
            + float(position.GetY() - body.startPosition.GetY());
        transform.translation[2] = body.baseline.translation[2]
            + float(position.GetZ() - body.startPosition.GetZ());
        transform.rotation[0] = rotation.GetX();
        transform.rotation[1] = rotation.GetY();
        transform.rotation[2] = rotation.GetZ();
        transform.rotation[3] = rotation.GetW();
        transform.hasMatrix = false;
        if (!impl.renderer.setEntityRuntimeTransform(std::size_t(body.node - 1), transform))
            ++impl.writeRefusals;
    }
#else
    (void)fixedDt;
#endif
}

// ---- 自检/诊断 ----------------------------------------------------------

int physics_bridge::debugBodyCount() const
{
#ifdef MR_EDITOR_PHYSICS
    return impl_ ? int(impl_->bodies.size()) : 0;
#else
    return 0;
#endif
}

std::uint64_t physics_bridge::debugFirstBodyNode() const
{
#ifdef MR_EDITOR_PHYSICS
    if (!impl_)
        return 0;
    for (const Impl::Body& body : impl_->bodies)
        if (body.dynamic)
            return body.node;
    return 0;
#else
    return 0;
#endif
}

std::string physics_bridge::debugLine() const
{
#ifdef MR_EDITOR_PHYSICS
    if (!impl_)
        return "physics: not constructed";
    int dynamic = 0;
    for (const Impl::Body& body : impl_->bodies)
        dynamic += body.dynamic ? 1 : 0;
    return "bodies=" + std::to_string(impl_->bodies.size())
        + " dynamic=" + std::to_string(dynamic)
        + " ticks=" + std::to_string(impl_->ticks)
        + " errors=" + std::to_string(impl_->updateErrors)
        + "/" + std::to_string(impl_->writeRefusals);
#else
    return "physics: built without MR_PHYSICS_JOLT";
#endif
}
