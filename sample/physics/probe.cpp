// M10-00: the consumer for the optional Jolt build parameter. Nothing in the
// renderer uses physics yet -- registering a step system needs MrSystem, which
// is M8 surface -- so this probe proves the narrower claim that the switch is
// not decorative: the port links into this toolchain and a fixed step runs.
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr JPH::ObjectLayer kLayerStatic = 0;
constexpr JPH::ObjectLayer kLayerDynamic = 1;
constexpr float kStep = 1.0f / 60.0f;
constexpr float kGravity = 9.81f;
constexpr int kFreeFallSteps = 60;
constexpr float kDropY = 20.0f;
constexpr int kLandingSteps = 240;

// PhysicsSystem::Init keeps pointers to the three layer interfaces, so they
// have to outlive the system: members of one struct, declared before it.
struct Scenario {
    JPH::BroadPhaseLayerInterfaceTable layers { 2, 2 };
    JPH::ObjectVsBroadPhaseLayerFilter vs_broadphase;
    JPH::ObjectLayerPairFilter vs_object;
    JPH::PhysicsSystem system;
    JPH::BodyID box;

    Scenario()
    {
        layers.MapObjectToBroadPhaseLayer(kLayerStatic, JPH::BroadPhaseLayer(0));
        layers.MapObjectToBroadPhaseLayer(kLayerDynamic, JPH::BroadPhaseLayer(1));
        system.Init(64, 0, 64, 64, layers, vs_broadphase, vs_object);
        system.SetGravity(JPH::Vec3(0.0f, -kGravity, 0.0f));

        // A 500 m half-extent floor whose top surface is the y = 0 plane: the
        // free fall scenario never reaches it, the landing scenario rests on it.
        const JPH::Ref<JPH::BoxShape> ground_shape = new JPH::BoxShape(JPH::Vec3(500.0f, 0.5f, 500.0f));
        JPH::BodyCreationSettings ground(ground_shape.GetPtr(), JPH::RVec3(0.0f, -0.5f, 0.0f),
                                         JPH::Quat::sIdentity(), JPH::EMotionType::Static, kLayerStatic);
        JPH::BodyInterface &bodies = system.GetBodyInterfaceNoLock();
        bodies.CreateAndAddBody(ground, JPH::EActivation::DontActivate);

        const JPH::Ref<JPH::BoxShape> box_shape = new JPH::BoxShape(JPH::Vec3(0.5f, 0.5f, 0.5f));
        JPH::BodyCreationSettings box_settings(box_shape.GetPtr(), JPH::RVec3(0.0f, kDropY, 0.0f),
                                               JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic,
                                               kLayerDynamic);
        box_settings.mLinearDamping = 0.0f;
        box_settings.mAngularDamping = 0.0f;
        this->box = bodies.CreateAndAddBody(box_settings, JPH::EActivation::Activate);
    }

    void place(const float y)
    {
        system.GetBodyInterfaceNoLock().SetPosition(box, JPH::RVec3(0.0f, y, 0.0f),
                                                   JPH::EActivation::Activate);
        system.GetBodyInterfaceNoLock().SetLinearVelocity(box, JPH::Vec3::sZero());
        system.GetBodyInterfaceNoLock().SetAngularVelocity(box, JPH::Vec3::sZero());
    }

    double boxY() const
    {
        return static_cast<double>(system.GetBodyInterfaceNoLock().GetPosition(box).GetY());
    }
};

void step(Scenario &scenario, JPH::TempAllocatorImpl &allocator, JPH::JobSystemSingleThreaded &jobs,
          const int steps)
{
    for (int tick = 0; tick < steps; ++tick) {
        const JPH::EPhysicsUpdateError error = scenario.system.Update(kStep, 1, &allocator, &jobs);
        if (error != JPH::EPhysicsUpdateError::None) {
            std::printf("jolt probe: FAIL Update returned flags %d at step %d\n",
                        static_cast<int>(error), tick);
            std::fflush(stdout);
            std::exit(1);
        }
    }
}

} // namespace

int main()
{
    JPH::RegisterDefaultAllocator();
    JPH::Factory::sInstance = new JPH::Factory();
    JPH::RegisterTypes();

    JPH::TempAllocatorImpl allocator(16 * 1024 * 1024);
    JPH::JobSystemSingleThreaded jobs(JPH::cMaxPhysicsJobs);
    std::printf("jolt probe: header %d.%d.%d, library agrees %d, single-threaded job system, fixed step %.6f s\n",
                JPH_VERSION_MAJOR, JPH_VERSION_MINOR, JPH_VERSION_PATCH,
                JPH::VerifyJoltVersionID() ? 1 : 0, static_cast<double>(kStep));
    if (!JPH::VerifyJoltVersionID()) {
        std::printf("jolt probe: FAIL the headers and Jolt.lib disagree on the ABI version\n");
        return 1;
    }

    Scenario scenario;

    // 1) Free fall with nothing to collide with. Jolt integrates velocity
    //    before position, so the closed form is y0 - g*h^2*n*(n+1)/2, not the
    //    continuous 1/2*g*t^2; the printed pair says which one the build does.
    //    BodyCreationSettings::mLinearDamping defaults to 0.05, which withholds
    //    8.5 cm over these 60 steps -- the scenario zeroes it so the assertion
    //    tests arithmetic rather than a damping model.
    scenario.place(kDropY);
    step(scenario, allocator, jobs, kFreeFallSteps);
    const double measured = scenario.boxY();
    const double expected = kDropY - kGravity * kStep * kStep * (kFreeFallSteps * (kFreeFallSteps + 1)) / 2.0;
    const double continuous = kDropY - 0.5 * kGravity * (kFreeFallSteps * kStep) * (kFreeFallSteps * kStep);
    std::printf("jolt probe: free fall %d steps y = %.6f (velocity-then-position %.6f, continuous %.6f)\n",
                kFreeFallSteps, measured, expected, continuous);
    if (std::fabs(measured - expected) > 0.002) {
        std::printf("jolt probe: FAIL free fall differs from %.6f by more than 0.002 m\n", expected);
        return 1;
    }

    // 2) The same box dropped onto the floor comes to rest on top of it: that is
    //    the contact pipeline, not just integration. The solver parks the box
    //    about 2 cm inside the surface (its contact skin depth), so the test is
    //    "on the floor plane" with a 5 cm window rather than an exact 0.5.
    scenario.place(3.0f);
    step(scenario, allocator, jobs, kLandingSteps);
    const double rest = scenario.boxY();
    std::printf("jolt probe: landing after %d steps y = %.6f (floor top 0.0 + half extent 0.5)\n",
                kLandingSteps, rest);
    if (std::fabs(rest - 0.5) > 0.05) {
        std::printf("jolt probe: FAIL resting box is not on the floor plane\n");
        return 1;
    }

    // 3) Rebuild from scratch and ask for the same bits. This is reproducibility
    //    for one binary on one machine, not a cross-platform claim: the port
    //    hard-codes CROSS_PLATFORM_DETERMINISTIC=OFF. The comparison is
    //    per-component because RVec3 has an unused fourth SIMD lane whose
    //    residue differs between the two histories.
    const JPH::RVec3 first = scenario.system.GetBodyInterfaceNoLock().GetPosition(scenario.box);
    Scenario again;
    again.place(3.0f);
    step(again, allocator, jobs, kLandingSteps);
    const JPH::RVec3 second = again.system.GetBodyInterfaceNoLock().GetPosition(again.box);
    const auto f_x = first.GetX(), f_y = first.GetY(), f_z = first.GetZ();
    const auto s_x = second.GetX(), s_y = second.GetY(), s_z = second.GetZ();
    const bool identical = std::memcmp(&f_x, &s_x, sizeof f_x) == 0
                           && std::memcmp(&f_y, &s_y, sizeof f_y) == 0
                           && std::memcmp(&f_z, &s_z, sizeof f_z) == 0;
    std::printf("jolt probe: determinism over %d steps %s (%.6f vs %.6f)\n",
                kLandingSteps, identical ? "bit-identical" : "DIVERGED",
                static_cast<double>(first.GetY()), static_cast<double>(second.GetY()));
    if (!identical) {
        std::printf("jolt probe: FAIL the same scenario did not reproduce\n");
        return 1;
    }

    std::printf("jolt probe: PASS\n");
    JPH::UnregisterTypes();
    delete JPH::Factory::sInstance;
    JPH::Factory::sInstance = nullptr;
    return 0;
}
