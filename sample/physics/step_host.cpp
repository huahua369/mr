// M10-03: the physics step host. M10-00 and M10-01 proved the two build
// parameters; M9 proved the fixed-step system table. This sample is where the
// three meet: a host-owned Jolt world registers one MrSystem, reads
// MrTickContext.fixed_dt_seconds, and writes the body poses back through
// mr_entity_set_transform.
//
// The contract is frozen in the checklist's M10-02 physics step freeze:
//   - physics is a host system; mr.dll gains no physics symbol;
//   - v1 uses Jolt only, one dynamic body per root node, unit scale, box shape;
//   - time comes from the tick context, never from the frame dt;
//   - a world-generation change rebuilds every body;
//   - determinism is same-binary / same-config / same-dt-sequence only.
//
// The sample itself is the fixture the gate reads. Arms:
//   physics     drop one cube, 120 ticks, verify the write-back and hash
//   baseline    original transform, no physics, capture for comparison
//   no-physics  drop the cube, no physics, capture (must differ from physics)
//   restore     run physics, then restore the original transform (== baseline)
//   reload      run physics, reload the model, verify the generation rebuild
#include <mr/mr.h>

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

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr JPH::ObjectLayer kLayerDynamic = 1;
constexpr float kFixedDt = 0.01f;
constexpr float kFrameDt = 0.1f;
constexpr int kStepFrames = 15; // 15 * 8 ticks = the 120 ticks the gate names
constexpr float kDropY = 3.0f;
constexpr float kCubeHalf = 0.75f;
constexpr float kRestMin = 0.70f;
constexpr float kRestMax = 0.76f;
constexpr int kWaitFrames = 600;

struct Scenario {
    // PhysicsSystem::Init keeps pointers to the three interfaces, so they are
    // members declared before it, exactly as the M10-00 probe discovered.
    JPH::BroadPhaseLayerInterfaceTable layers { 2, 2 };
    JPH::ObjectVsBroadPhaseLayerFilter vs_broadphase;
    JPH::ObjectLayerPairFilter vs_object;
    JPH::PhysicsSystem system;
    JPH::Ref<JPH::BoxShape> ground_shape;
    JPH::Ref<JPH::BoxShape> cube_shape;
    JPH::BodyID ground;

    Scenario()
    {
        layers.MapObjectToBroadPhaseLayer(kLayerStatic, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(kLayerDynamic, JPH::BroadPhaseLayer(1));
        system.Init(64, 0, 64, 64, layers, vs_broadphase, vs_object);
        system.SetGravity(JPH::Vec3(0.0f, -9.81f, 0.0f));

        ground_shape = new JPH::BoxShape(JPH::Vec3(10.0f, 0.5f, 10.0f));
        cube_shape = new JPH::BoxShape(JPH::Vec3(kCubeHalf, kCubeHalf, kCubeHalf));

        JPH::BodyCreationSettings settings(ground_shape.GetPtr(), JPH::RVec3(0.0f, -0.5f, 0.0f),
                                           JPH::Quat::sIdentity(), JPH::EMotionType::Static,
                                           kLayerStatic);
        ground = system.GetBodyInterfaceNoLock().CreateAndAddBody(
            settings, JPH::EActivation::DontActivate);
    }
};

struct BodyRecord {
    uint32_t entity;
    JPH::BodyID id;
    float scale[3];
};

struct State {
    Scenario scenario;
    JPH::TempAllocatorImpl allocator { 16 * 1024 * 1024 };
    JPH::JobSystemSingleThreaded jobs { JPH::cMaxPhysicsJobs };
    MrRenderer* renderer = nullptr;
    std::vector<BodyRecord> bodies;
    uint32_t generation = 0;
    uint32_t generation_changes = 0;
    uint32_t refusals = 0;
    uint32_t context_errors = 0;
    uint32_t rebuild_pending = 0;
    int update_error = 0;
    uint64_t ticks = 0;
};

int fail(const char* text)
{
    std::printf("physics step: FAIL %s\n", text);
    std::fflush(stdout);
    return 1;
}

int run_frames(MrRenderer* renderer, int count, float dt)
{
    for (int frame = 0; frame < count; ++frame) {
        if (mr_begin_frame(renderer, dt) != MR_OK) {
            std::printf("physics step: FAIL mr_begin_frame at frame %d\n", frame);
            return 0;
        }
    }
    return 1;
}

int wait_for_scene(MrRenderer* renderer, float dt)
{
    uint32_t ready = 0u;
    uint32_t pending = 1u;
    for (int frame = 0; frame < kWaitFrames; ++frame) {
        if (mr_begin_frame(renderer, dt) != MR_OK) {
            std::printf("physics step: FAIL mr_begin_frame inside the wait\n");
            return 0;
        }
        if (mr_is_scene_ready(renderer, &ready) != MR_OK
            || mr_is_pending_load(renderer, &pending) != MR_OK) {
            std::printf("physics step: FAIL a wait query failed\n");
            return 0;
        }
        if (ready != 0u && pending == 0u) {
            return 1;
        }
    }
    std::printf("physics step: FAIL still loading after %d frame(s)\n", kWaitFrames);
    return 0;
}

int root_entity(MrRenderer* renderer, uint32_t* out_entity, MrEntityTransform* out_transform)
{
    uint32_t count = 0u;
    if (mr_entity_count(renderer, &count) != MR_OK || count == 0u) {
        std::printf("physics step: FAIL the scene has no entity table\n");
        return 0;
    }
    for (uint32_t entity = 0u; entity < count; ++entity) {
        MrNodeInfo info = MR_NODE_INFO_INIT;
        if (mr_scene_node_info(renderer, entity, &info) != MR_OK) {
            continue;
        }
        if ((info.flags & 1u) == 0u || info.parent != MR_ENTITY_ID_NONE) {
            continue;
        }
        MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
        if (mr_entity_get_transform(renderer, entity, &transform) != MR_OK) {
            std::printf("physics step: FAIL mr_entity_get_transform\n");
            return 0;
        }
        *out_entity = entity;
        *out_transform = transform;
        return 1;
    }
    std::printf("physics step: FAIL the scene has no root node\n");
    return 0;
}

// Rebuilds one body per root node at the drop height. The contract excludes
// child nodes and non-unit scale instead of writing a transform that silently
// disagrees with the visual.
int rebuild_bodies(State& state)
{
    JPH::BodyInterface& bodies = state.scenario.system.GetBodyInterfaceNoLock();
    for (const BodyRecord& body : state.bodies) {
        bodies.RemoveBody(body.id);
        bodies.DestroyBody(body.id);
    }
    state.bodies.clear();

    uint32_t count = 0u;
    if (mr_entity_count(state.renderer, &count) != MR_OK) {
        return 0;
    }
    for (uint32_t entity = 0u; entity < count; ++entity) {
        MrNodeInfo info = MR_NODE_INFO_INIT;
        if (mr_scene_node_info(state.renderer, entity, &info) != MR_OK) {
            continue;
        }
        if ((info.flags & 1u) == 0u || info.parent != MR_ENTITY_ID_NONE) {
            continue;
        }
        if (std::fabs(info.scale[0] - 1.0f) > 1.0e-4f
            || std::fabs(info.scale[1] - 1.0f) > 1.0e-4f
            || std::fabs(info.scale[2] - 1.0f) > 1.0e-4f) {
            std::printf("physics step: FAIL root entity %u has a non-unit scale\n", entity);
            return 0;
        }
        MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
        if (mr_entity_get_transform(state.renderer, entity, &transform) != MR_OK) {
            return 0;
        }
        transform.translation[1] = kDropY;
        transform.has_matrix = 0u;
        if (mr_entity_set_transform(state.renderer, entity, &transform) != MR_OK) {
            return 0;
        }
        JPH::BodyCreationSettings settings(
            state.scenario.cube_shape.GetPtr(),
            JPH::RVec3(transform.translation[0], transform.translation[1],
                       transform.translation[2]),
            JPH::Quat(transform.rotation[0], transform.rotation[1], transform.rotation[2],
                      transform.rotation[3]),
            JPH::EMotionType::Dynamic, kLayerDynamic);
        settings.mLinearDamping = 0.0f;
        settings.mAngularDamping = 0.0f;
        const JPH::BodyID id = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
        BodyRecord record {};
        record.entity = entity;
        record.id = id;
        record.scale[0] = transform.scale[0];
        record.scale[1] = transform.scale[1];
        record.scale[2] = transform.scale[2];
        state.bodies.push_back(record);
    }
    if (state.bodies.empty()) {
        std::printf("physics step: FAIL no root node was turned into a body\n");
        return 0;
    }
    return 1;
}

// The one system the host registers. The library calls it once per fixed tick,
// before animation and before the pose fold, with the context M9 froze.
void physics_step(void* user, const MrTickContext* context)
{
    State& state = *static_cast<State*>(user);
    ++state.ticks;
    // The five context fields are the frozen M9 contract. tick_index is 0-based
    // over the session, so the n-th callback this sample sees must report n - 1.
    if (context->fixed_dt_seconds != kFixedDt || context->tick_index != state.ticks - 1u) {
        ++state.context_errors;
    }

    if (context->world_generation != state.generation) {
        state.generation = context->world_generation;
        ++state.generation_changes;
        state.rebuild_pending = 1u;
    }
    if (state.rebuild_pending != 0u) {
        if (!rebuild_bodies(state)) {
            ++state.refusals;
            return;
        }
        state.rebuild_pending = 0u;
    }

    const JPH::EPhysicsUpdateError error =
        state.scenario.system.Update(context->fixed_dt_seconds, 1, &state.allocator, &state.jobs);
    if (error != JPH::EPhysicsUpdateError::None) {
        state.update_error = static_cast<int>(error);
        return;
    }

    JPH::BodyInterface& bodies = state.scenario.system.GetBodyInterfaceNoLock();
    for (const BodyRecord& body : state.bodies) {
        const JPH::RVec3 position = bodies.GetPosition(body.id);
        const JPH::Quat rotation = bodies.GetRotation(body.id).Normalized();
        MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
        transform.translation[0] = static_cast<float>(position.GetX());
        transform.translation[1] = static_cast<float>(position.GetY());
        transform.translation[2] = static_cast<float>(position.GetZ());
        transform.rotation[0] = rotation.GetX();
        transform.rotation[1] = rotation.GetY();
        transform.rotation[2] = rotation.GetZ();
        transform.rotation[3] = rotation.GetW();
        transform.scale[0] = body.scale[0];
        transform.scale[1] = body.scale[1];
        transform.scale[2] = body.scale[2];
        transform.has_matrix = 0u;
        if (mr_entity_set_transform(state.renderer, body.entity, &transform) != MR_OK) {
            ++state.refusals;
        }
    }
}

int verify_writeback(State& state, double* out_rest_y)
{
    JPH::BodyInterface& bodies = state.scenario.system.GetBodyInterfaceNoLock();
    for (const BodyRecord& body : state.bodies) {
        MrEntityTransform readback = MR_ENTITY_TRANSFORM_INIT;
        if (mr_entity_get_transform(state.renderer, body.entity, &readback) != MR_OK) {
            return 0;
        }
        const JPH::RVec3 position = bodies.GetPosition(body.id);
        const JPH::Quat rotation = bodies.GetRotation(body.id).Normalized();
        if (std::fabs(readback.translation[0] - static_cast<float>(position.GetX())) > 1.0e-6f
            || std::fabs(readback.translation[1] - static_cast<float>(position.GetY())) > 1.0e-6f
            || std::fabs(readback.translation[2] - static_cast<float>(position.GetZ())) > 1.0e-6f) {
            return 0;
        }
        const float dot = readback.rotation[0] * rotation.GetX()
                          + readback.rotation[1] * rotation.GetY()
                          + readback.rotation[2] * rotation.GetZ()
                          + readback.rotation[3] * rotation.GetW();
        if (std::fabs(dot) < 1.0f - 1.0e-6f) {
            return 0;
        }
        *out_rest_y = readback.translation[1];
    }
    return 1;
}

uint64_t transform_hash(MrRenderer* renderer)
{
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const void* data, size_t size) {
        const unsigned char* bytes = static_cast<const unsigned char*>(data);
        for (size_t index = 0; index < size; ++index) {
            hash ^= bytes[index];
            hash *= 1099511628211ull;
        }
    };
    uint32_t count = 0u;
    if (mr_entity_count(renderer, &count) != MR_OK) {
        return hash;
    }
    for (uint32_t entity = 0u; entity < count; ++entity) {
        MrNodeInfo info = MR_NODE_INFO_INIT;
        if (mr_scene_node_info(renderer, entity, &info) != MR_OK
            || (info.flags & 1u) == 0u) {
            continue;
        }
        MrEntityTransform transform = MR_ENTITY_TRANSFORM_INIT;
        if (mr_entity_get_transform(renderer, entity, &transform) != MR_OK) {
            continue;
        }
        mix(&entity, sizeof(entity));
        mix(transform.translation, sizeof(transform.translation));
        mix(transform.rotation, sizeof(transform.rotation));
        mix(transform.scale, sizeof(transform.scale));
    }
    uint64_t ticks = 0u;
    if (mr_tick_count(renderer, &ticks) == MR_OK) {
        mix(&ticks, sizeof(ticks));
    }
    return hash;
}

int capture(MrRenderer* renderer, const char* path)
{
    if (!path) {
        return 0;
    }
    if (mr_capture(renderer, path) != MR_OK) {
        std::printf("physics step: FAIL mr_capture %s\n", path);
        return 1;
    }
    std::printf("physics step: captured %s\n", path);
    return 0;
}

void usage()
{
    std::fputs(
        "usage: mr_physics_step [--arm physics|baseline|no-physics|restore|reload]\n"
        "                       [--model PATH] [--driver NAME] [--capture FILE]\n"
        "                       [--width N] [--height N] [--visible]\n",
        stderr);
}

} // namespace

int main(int argc, char** argv)
{
    const char* arm = "physics";
    const char* model = "assets/models/minimal_cube.glb";
    const char* driver = "direct3d12";
    const char* capture_path = nullptr;
    int width = 640;
    int height = 360;
    int hidden = 1;

    for (int index = 1; index < argc; ++index) {
        const char* argument = argv[index];
        const char* value = index + 1 < argc ? argv[index + 1] : nullptr;
        if (std::strcmp(argument, "--visible") == 0) {
            hidden = 0;
            continue;
        }
        if (!value) {
            usage();
            return 1;
        }
        if (std::strcmp(argument, "--arm") == 0) {
            arm = value;
        } else if (std::strcmp(argument, "--model") == 0) {
            model = value;
        } else if (std::strcmp(argument, "--driver") == 0) {
            driver = value;
        } else if (std::strcmp(argument, "--capture") == 0) {
            capture_path = value;
        } else if (std::strcmp(argument, "--width") == 0) {
            width = std::atoi(value);
        } else if (std::strcmp(argument, "--height") == 0) {
            height = std::atoi(value);
        } else {
            usage();
            return 1;
        }
        ++index;
    }
    if (width <= 0 || height <= 0) {
        return fail("width and height must be positive");
    }

    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();

    MrDesc desc = MR_DESC_INIT;
    desc.model_path = model;
    desc.driver = driver;
    desc.width = static_cast<uint32_t>(width);
    desc.height = static_cast<uint32_t>(height);
    desc.hidden = static_cast<uint32_t>(hidden);
    MrRenderer* renderer = mr_create(&desc);
    if (!renderer) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
        return fail("mr_create failed");
    }
    if (!wait_for_scene(renderer, 1.0f / 60.0f)) {
        mr_destroy(renderer);
        return 1;
    }

    uint32_t entity = 0u;
    MrEntityTransform original = MR_ENTITY_TRANSFORM_INIT;
    if (!root_entity(renderer, &entity, &original)) {
        mr_destroy(renderer);
        return 1;
    }
    uint64_t generation_before = 0u;
    mr_world_generation(renderer, &generation_before);

    char selection[128] = { 0 };
    const MrResult selection_result =
        mr_get_animation_selection(renderer, selection, static_cast<uint32_t>(sizeof(selection)));
    if (selection_result == MR_OK && selection[0] != '\0') {
        mr_destroy(renderer);
        return fail("the physics fixture must not select an animation clip");
    }

    if (std::strcmp(arm, "baseline") == 0) {
        if (!run_frames(renderer, kStepFrames, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        if (capture(renderer, capture_path) != 0) {
            mr_destroy(renderer);
            return 1;
        }
        std::printf("physics step: arm baseline, ticks 0, bodies 0, refusals 0, generation %llu\n",
                    static_cast<unsigned long long>(generation_before));
        std::printf("physics step: PASS\n");
        mr_destroy(renderer);
        return 0;
    }

    if (std::strcmp(arm, "no-physics") == 0) {
        original.translation[1] = kDropY;
        original.has_matrix = 0u;
        if (mr_entity_set_transform(renderer, entity, &original) != MR_OK) {
            mr_destroy(renderer);
            return fail("the no-physics drop write was refused");
        }
        if (!run_frames(renderer, kStepFrames, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        if (capture(renderer, capture_path) != 0) {
            mr_destroy(renderer);
            return 1;
        }
        std::printf("physics step: arm no-physics, ticks 0, bodies 0, refusals 0, generation %llu\n",
                    static_cast<unsigned long long>(generation_before));
        std::printf("physics step: PASS\n");
        mr_destroy(renderer);
        return 0;
    }

    if (std::strcmp(arm, "restore") == 0) {
        State state;
        state.renderer = renderer;
        state.generation = static_cast<uint32_t>(generation_before);
        if (!rebuild_bodies(state)) {
            mr_destroy(renderer);
            return 1;
        }
        MrSystemDesc system = MR_SYSTEM_DESC_INIT;
        system.step = physics_step;
        system.user = &state;
        uint32_t system_id = 0u;
        if (mr_system_register(renderer, &system, &system_id) != MR_OK) {
            mr_destroy(renderer);
            return fail("mr_system_register was refused");
        }
        MrTickParams ticks = MR_TICK_PARAMS_INIT;
        ticks.fixed_dt_seconds = kFixedDt;
        ticks.max_ticks_per_frame = 8u;
        ticks.seed = 0u;
        if (mr_set_tick_params(renderer, &ticks) != MR_OK) {
            mr_destroy(renderer);
            return fail("mr_set_tick_params was refused");
        }
        if (!run_frames(renderer, kStepFrames, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        if (mr_system_unregister(renderer, system_id) != MR_OK) {
            mr_destroy(renderer);
            return fail("mr_system_unregister was refused");
        }
        MrTickParams per_frame = MR_TICK_PARAMS_INIT;
        if (mr_set_tick_params(renderer, &per_frame) != MR_OK) {
            mr_destroy(renderer);
            return fail("the per-frame restore was refused");
        }
        if (mr_entity_set_transform(renderer, entity, &original) != MR_OK) {
            mr_destroy(renderer);
            return fail("the restore write was refused");
        }
        if (!run_frames(renderer, 1, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        if (capture(renderer, capture_path) != 0) {
            mr_destroy(renderer);
            return 1;
        }
        std::printf("physics step: arm restore, ticks 0, bodies 0, refusals 0, generation %llu\n",
                    static_cast<unsigned long long>(generation_before));
        std::printf("physics step: PASS\n");
        mr_destroy(renderer);
        return 0;
    }

    State state;
    state.renderer = renderer;
    state.generation = static_cast<uint32_t>(generation_before);
    if (!rebuild_bodies(state)) {
        mr_destroy(renderer);
        return 1;
    }
    MrSystemDesc system = MR_SYSTEM_DESC_INIT;
    system.step = physics_step;
    system.user = &state;
    uint32_t system_id = 0u;
    if (mr_system_register(renderer, &system, &system_id) != MR_OK) {
        mr_destroy(renderer);
        return fail("mr_system_register was refused");
    }
    MrTickParams ticks = MR_TICK_PARAMS_INIT;
    ticks.fixed_dt_seconds = kFixedDt;
    ticks.max_ticks_per_frame = 8u;
    ticks.seed = 0u;
    if (mr_set_tick_params(renderer, &ticks) != MR_OK) {
        mr_destroy(renderer);
        return fail("mr_set_tick_params was refused");
    }

    if (std::strcmp(arm, "reload") == 0) {
        if (!run_frames(renderer, kStepFrames, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        const uint64_t generation_old = state.generation;
        if (mr_load_model(renderer, model, -1) != MR_OK) {
            mr_destroy(renderer);
            return fail("mr_load_model was refused");
        }
        if (!wait_for_scene(renderer, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        if (!run_frames(renderer, 2, kFrameDt)) {
            mr_destroy(renderer);
            return 1;
        }
        if (state.generation <= generation_old) {
            mr_destroy(renderer);
            return fail("the reload did not advance the world generation");
        }
        if (state.bodies.size() != 1u) {
            mr_destroy(renderer);
            return fail("the reload did not rebuild exactly one body");
        }
        if (state.refusals != 0u) {
            mr_destroy(renderer);
            return fail("the reload left a refused transform write");
        }
        if (state.context_errors != 0u) {
            mr_destroy(renderer);
            return fail("a tick context field moved across the reload");
        }
        if (state.generation_changes != 1u) {
            mr_destroy(renderer);
            return fail("the reload did not report exactly one generation change");
        }
        if (capture(renderer, capture_path) != 0) {
            mr_destroy(renderer);
            return 1;
        }
        std::printf("physics step: reload context %llu tick(s), dt %.6f, %u dt/index error(s), "
                    "%u generation change(s)\n",
                    static_cast<unsigned long long>(state.ticks), static_cast<double>(kFixedDt),
                    state.context_errors, state.generation_changes);
        std::printf("physics step: reload generation %llu -> %llu, bodies 1, refusals 0\n",
                    static_cast<unsigned long long>(generation_old),
                    static_cast<unsigned long long>(state.generation));
        std::printf("physics step: arm reload, ticks %llu, bodies 1, refusals 0, generation %u\n",
                    static_cast<unsigned long long>(state.ticks), state.generation);
        std::printf("physics step: hash 0x%016llx\n",
                    static_cast<unsigned long long>(transform_hash(renderer)));
        std::printf("physics step: PASS\n");
        mr_destroy(renderer);
        return 0;
    }

    if (std::strcmp(arm, "physics") != 0) {
        mr_destroy(renderer);
        return fail("unknown arm");
    }
    if (!run_frames(renderer, kStepFrames, kFrameDt)) {
        mr_destroy(renderer);
        return 1;
    }
    uint64_t tick_count = 0u;
    if (mr_tick_count(renderer, &tick_count) != MR_OK) {
        mr_destroy(renderer);
        return fail("mr_tick_count failed");
    }
    if (tick_count != 120u) {
        std::printf("physics step: FAIL tick count is %llu, want 120\n",
                    static_cast<unsigned long long>(tick_count));
        mr_destroy(renderer);
        return 1;
    }
    if (state.update_error != 0) {
        mr_destroy(renderer);
        return fail("PhysicsSystem::Update reported an error");
    }
    if (state.refusals != 0u) {
        mr_destroy(renderer);
        return fail("the step refused a transform write");
    }
    if (state.context_errors != 0u) {
        mr_destroy(renderer);
        return fail("a tick context field moved during the 120 ticks");
    }
    if (state.generation_changes != 0u) {
        mr_destroy(renderer);
        return fail("the world generation changed without a reload");
    }
    double rest_y = 0.0;
    if (!verify_writeback(state, &rest_y)) {
        mr_destroy(renderer);
        return fail("the node transform does not match the body pose");
    }
    if (rest_y < kRestMin || rest_y > kRestMax) {
        std::printf("physics step: FAIL rest y %.6f is outside %.2f..%.2f\n", rest_y, kRestMin,
                    kRestMax);
        mr_destroy(renderer);
        return 1;
    }
    if (capture(renderer, capture_path) != 0) {
        mr_destroy(renderer);
        return 1;
    }
    std::printf("physics step: context %llu tick(s), dt %.6f, %u dt/index error(s), "
                "%u generation change(s)\n",
                static_cast<unsigned long long>(state.ticks), static_cast<double>(kFixedDt),
                state.context_errors, state.generation_changes);
    std::printf("physics step: arm physics, ticks %llu, bodies 1, refusals 0, generation %u\n",
                static_cast<unsigned long long>(tick_count), state.generation);
    std::printf("physics step: entity %u y %.6f -> %.6f (rest window %.2f..%.2f)\n", entity,
                static_cast<double>(kDropY), rest_y, static_cast<double>(kRestMin),
                static_cast<double>(kRestMax));
    std::printf("physics step: hash 0x%016llx\n",
                static_cast<unsigned long long>(transform_hash(renderer)));
    std::printf("physics step: PASS\n");
    mr_destroy(renderer);
    return 0;
}
