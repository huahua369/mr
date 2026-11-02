// M10-01: the consumer for the second optional physics build parameter. Like
// the Jolt probe this is a CPU-only tool -- registering a step system needs
// MrSystem, which is M8 surface -- so what it proves is narrower: decision 6's
// other backend, a self-authored minimal narrow phase over AABB/sphere/capsule,
// compiles warning-free, runs, and its contact maths is asserted. It links
// nothing but the build-options interface, which is why its ON arm needs no
// vcpkg feature and no isolated install root.
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

constexpr float kStep = 1.0f / 60.0f;
constexpr float kGravity = 9.81f;
constexpr float kSphereR = 0.5f;
constexpr float kCapsuleR = 0.5f;
constexpr float kCapsuleA = 0.5f; // the segment half-height, along world Y
constexpr float kGroundTopY = 0.0f;
constexpr float kSphereRestY = kGroundTopY + kSphereR;
constexpr float kCapsuleRestY = kGroundTopY + kCapsuleA + kCapsuleR;
constexpr float kDropY = 20.0f;
constexpr int kFreeFallSteps = 60;
constexpr int kLandingSteps = 240;

struct Vec3 {
    float x;
    float y;
    float z;
};

struct Aabb {
    Vec3 center;
    Vec3 half;
};

// A contact is active when the shape has to travel by `depth` along `normal`
// (pointing from the box towards the shape) to stop overlapping.
struct Contact {
    Vec3 normal;
    float depth;
};

struct Body {
    Vec3 pos;
    Vec3 vel;
};

// The ground: a 1000 m slab whose top surface is the y = 0 plane.
constexpr Aabb kGround {{0.0f, -0.5f, 0.0f}, {500.0f, 0.5f, 500.0f}};
// A cube for the corner and the fully-inside arms.
constexpr Aabb kCube {{0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}};
// A wall for the lateral capsule arm: tall enough that the capsule's Y interval
// always overlaps it, which pins the contact normal to the XZ plane.
constexpr Aabb kWall {{0.0f, 0.0f, 0.0f}, {1.0f, 500.0f, 1.0f}};

float clampTo(const float v, const float lo, const float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

float dot(const Vec3 a, const Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Least-penetration escape, shared by both shapes. When the sample point sits
// inside the box the closest-point normal is undefined (0/0), so the contact
// normal is taken from the face that costs the least to leave. Six candidates,
// deterministic (the lowest index wins a tie), no history. `sweepHalfY` is the
// capsule's segment half-height, zero for a sphere: leaving through a Y face
// has to clear both the sweep and the radius, leaving through an XZ face only
// the radius, because the axis is pinned to Y.
Contact escapeAcross(const Aabb &box, const Vec3 p, const float radius, const float sweepHalfY)
{
    const Vec3 lo {box.center.x - box.half.x, box.center.y - box.half.y, box.center.z - box.half.z};
    const Vec3 hi {box.center.x + box.half.x, box.center.y + box.half.y, box.center.z + box.half.z};
    const float pen[6] = {hi.x - p.x + radius, p.x - lo.x + radius,
                          hi.y - p.y + sweepHalfY + radius, p.y - lo.y + sweepHalfY + radius,
                          hi.z - p.z + radius, p.z - lo.z + radius};
    int best = 0;
    for (int i = 1; i < 6; ++i) {
        if (pen[i] < pen[best]) {
            best = i;
        }
    }
    const float sign = (best % 2) == 0 ? 1.0f : -1.0f;
    Vec3 normal {0.0f, 0.0f, 0.0f};
    if (best / 2 == 0) {
        normal.x = sign;
    }
    else if (best / 2 == 1) {
        normal.y = sign;
    }
    else {
        normal.z = sign;
    }
    return {normal, pen[best]};
}

Contact sphereVsAabb(const Aabb &box, const Vec3 center, const float radius)
{
    const Vec3 lo {box.center.x - box.half.x, box.center.y - box.half.y, box.center.z - box.half.z};
    const Vec3 hi {box.center.x + box.half.x, box.center.y + box.half.y, box.center.z + box.half.z};
    const Vec3 closest {clampTo(center.x, lo.x, hi.x), clampTo(center.y, lo.y, hi.y),
                        clampTo(center.z, lo.z, hi.z)};
    const Vec3 delta {center.x - closest.x, center.y - closest.y, center.z - closest.z};
    const float dist2 = dot(delta, delta);
    if (dist2 <= 0.0f) {
        return escapeAcross(box, center, radius, 0.0f);
    }
    const float dist = std::sqrt(dist2);
    return {{delta.x / dist, delta.y / dist, delta.z / dist}, radius - dist};
}

// The capsule is a world-Y segment [cy - a, cy + a] swept by a sphere of radius
// r, so its distance to an axis-aligned box splits into an independent Y term
// (the gap between two intervals) and an XZ term (the distance from a point to
// a rectangle). That closed form is the whole reason the axis is pinned: any
// orientation would need a real segment-AABB closest-pair solver.
Contact capsuleVsAabb(const Aabb &box, const Vec3 center, const float halfHeight, const float radius)
{
    const Vec3 lo {box.center.x - box.half.x, box.center.y - box.half.y, box.center.z - box.half.z};
    const Vec3 hi {box.center.x + box.half.x, box.center.y + box.half.y, box.center.z + box.half.z};
    const float segLo = center.y - halfHeight;
    const float segHi = center.y + halfHeight;
    float gapY = 0.0f;
    float signY = 0.0f;
    if (segHi < lo.y) {
        gapY = lo.y - segHi;
        signY = -1.0f;
    }
    else if (segLo > hi.y) {
        gapY = segLo - hi.y;
        signY = 1.0f;
    }

    const float qx = clampTo(center.x, lo.x, hi.x);
    const float qz = clampTo(center.z, lo.z, hi.z);
    const float dx = center.x - qx;
    const float dz = center.z - qz;
    const float planar2 = dx * dx + dz * dz;

    if (planar2 <= 0.0f && gapY <= 0.0f) {
        return escapeAcross(box, center, radius, halfHeight);
    }
    if (planar2 <= 0.0f) {
        return {{0.0f, signY, 0.0f}, radius - gapY};
    }

    const float planar = std::sqrt(planar2);
    Vec3 normal {dx / planar, 0.0f, dz / planar};
    float dist = planar;
    if (gapY > 0.0f) {
        dist = std::sqrt(planar * planar + gapY * gapY);
        normal = {normal.x * planar / dist, signY * gapY / dist, normal.z * planar / dist};
    }
    return {normal, radius - dist};
}

void integrate(Body &body, const float gravity)
{
    // Velocity first, then position: the same ordering Jolt documents, which is
    // what makes the two probes' free-fall figures comparable rather than two
    // unrelated numbers.
    body.vel.y -= gravity * kStep;
    body.pos.x += body.vel.x * kStep;
    body.pos.y += body.vel.y * kStep;
    body.pos.z += body.vel.z * kStep;
}

// Restitution 0, no friction: the normal component of velocity goes, the
// tangential component stays, and the body is moved out to the exact contact
// distance. On an axis-aligned face the correction is y += (r - y), and for
// y in [r/2, r] the subtraction is exact (Sterbenz) with a representable sum,
// so the resting value is bit-identical to the geometric one rather than
// "close to" it -- which is the difference against Jolt's 2 cm contact skin.
void resolve(Body &body, const Contact contact)
{
    if (contact.depth <= 0.0f) {
        return;
    }
    body.pos.x += contact.normal.x * contact.depth;
    body.pos.y += contact.normal.y * contact.depth;
    body.pos.z += contact.normal.z * contact.depth;
    const float vn = dot(body.vel, contact.normal);
    body.vel.x -= contact.normal.x * vn;
    body.vel.y -= contact.normal.y * vn;
    body.vel.z -= contact.normal.z * vn;
}

Body stepSphere(Body body, const Aabb &box, const int steps)
{
    for (int tick = 0; tick < steps; ++tick) {
        integrate(body, kGravity);
        resolve(body, sphereVsAabb(box, body.pos, kSphereR));
    }
    return body;
}

Body stepCapsule(Body body, const Aabb &box, const int steps)
{
    for (int tick = 0; tick < steps; ++tick) {
        integrate(body, kGravity);
        resolve(body, capsuleVsAabb(box, body.pos, kCapsuleA, kCapsuleR));
    }
    return body;
}

bool near(const float actual, const float expected, const float tolerance)
{
    return std::fabs(actual - expected) <= tolerance;
}

bool exact(const float actual, const float expected)
{
    return std::memcmp(&actual, &expected, sizeof actual) == 0;
}

bool freeFall()
{
    const Body end = stepSphere({{0.0f, kDropY, 0.0f}, {}}, kGround, kFreeFallSteps);
    const double closed = kDropY - kGravity * kStep * kStep * (kFreeFallSteps * (kFreeFallSteps + 1)) / 2.0;
    const double continuous = kDropY - 0.5 * kGravity * (kFreeFallSteps * kStep) * (kFreeFallSteps * kStep);
    std::printf("narrow probe: free fall %d steps y = %.6f (velocity-then-position %.6f, continuous %.6f)\n",
                kFreeFallSteps, static_cast<double>(end.pos.y), closed, continuous);
    if (!near(end.pos.y, static_cast<float>(closed), 0.002f)) {
        std::printf("narrow probe: FAIL free fall differs from the velocity-then-position closed form\n");
        return false;
    }
    return true;
}

bool landing()
{
    const Body rest = stepSphere({{0.0f, 3.0f, 0.0f}, {}}, kGround, kLandingSteps);
    std::printf("narrow probe: landing after %d steps y = %.6f (geometric contact %.6f; "
                "the jolt arm parks its box at 0.480000)\n",
                kLandingSteps, static_cast<double>(rest.pos.y), static_cast<double>(kSphereRestY));
    if (!exact(rest.pos.y, kSphereRestY)) {
        std::printf("narrow probe: FAIL the resting sphere is not at the exact contact distance\n");
        return false;
    }
    // Sleeping is not implemented, so holding still has to come out of the
    // arithmetic: gravity re-enters every step and the correction removes it.
    const Body held = stepSphere(rest, kGround, 60);
    if (!exact(held.pos.y, kSphereRestY) || !exact(held.vel.y, 0.0f)) {
        std::printf("narrow probe: FAIL the resting sphere drifted over 60 more steps\n");
        return false;
    }
    std::printf("narrow probe: rest held for 60 more steps, no sleep, no drift\n");
    return true;
}

bool penetratingFace()
{
    // Already 0.3 m inside the slab: one step, one correction, out to contact.
    const Body out = stepSphere({{0.0f, 0.2f, 0.0f}, {}}, kGround, 1);
    std::printf("narrow probe: face penetration from y = 0.200000 resolved in 1 step y = %.6f\n",
                static_cast<double>(out.pos.y));
    if (!exact(out.pos.y, kSphereRestY)) {
        std::printf("narrow probe: FAIL the face correction did not reach the exact contact distance\n");
        return false;
    }
    return true;
}

bool centreInsideBox()
{
    const Contact c = sphereVsAabb(kCube, {0.2f, 0.3f, 0.1f}, kSphereR);
    const Vec3 escaped {0.2f + c.normal.x * c.depth, 0.3f + c.normal.y * c.depth, 0.1f + c.normal.z * c.depth};
    std::printf("narrow probe: centre inside cube escapes +Y (normal %.6f %.6f %.6f depth %.6f) -> y = %.6f\n",
                static_cast<double>(c.normal.x), static_cast<double>(c.normal.y), static_cast<double>(c.normal.z),
                static_cast<double>(c.depth), static_cast<double>(escaped.y));
    if (!exact(c.normal.y, 1.0f) || !exact(c.normal.x, 0.0f) || !near(escaped.y, 1.5f, 1e-6f)) {
        std::printf("narrow probe: FAIL the least-penetration escape chose the wrong face\n");
        return false;
    }
    return true;
}

bool capsuleInsideBox()
{
    // The capsule's own degenerate branch, and the tie-break rule with it: all
    // four XZ faces cost 1.5 to leave and the two Y faces cost 2.0 (the segment
    // has to clear the slab *and* the radius), so the lowest index -- +X -- wins.
    const Contact c = capsuleVsAabb(kCube, {0.0f, 0.0f, 0.0f}, kCapsuleA, kCapsuleR);
    const Vec3 escaped {c.normal.x * c.depth, c.normal.y * c.depth, c.normal.z * c.depth};
    const Contact again = capsuleVsAabb(kCube, escaped, kCapsuleA, kCapsuleR);
    std::printf("narrow probe: capsule axis inside cube escapes (normal %.6f %.6f %.6f depth %.6f) -> x = %.6f, "
                "re-query depth %.6f\n", static_cast<double>(c.normal.x), static_cast<double>(c.normal.y),
                static_cast<double>(c.normal.z), static_cast<double>(c.depth), static_cast<double>(escaped.x),
                static_cast<double>(again.depth));
    if (!exact(c.normal.x, 1.0f) || !exact(c.normal.y, 0.0f) || !near(escaped.x, 1.5f, 1e-6f)
        || again.depth > 0.0f) {
        std::printf("narrow probe: FAIL the capsule escape did not land on the contact surface\n");
        return false;
    }
    return true;
}

bool cornerContact()
{
    // The diagonal case the axis-aligned shortcuts would miss: the closest
    // point is the cube corner (1,1,1), so the normal is (1,1,1)/sqrt(3).
    const float d = 1.0f / std::sqrt(3.0f);
    const Vec3 at {1.0f + 0.4f * d, 1.0f + 0.4f * d, 1.0f + 0.4f * d};
    const Contact c = sphereVsAabb(kCube, at, kSphereR);
    const Vec3 out {at.x + c.normal.x * c.depth, at.y + c.normal.y * c.depth, at.z + c.normal.z * c.depth};
    const float offCorner = std::sqrt((out.x - 1.0f) * (out.x - 1.0f) + (out.y - 1.0f) * (out.y - 1.0f)
                                      + (out.z - 1.0f) * (out.z - 1.0f));
    std::printf("narrow probe: corner normal %.6f depth %.6f (want %.6f and 0.100000) -> %.9f off the corner\n",
                static_cast<double>(c.normal.x), static_cast<double>(c.depth), static_cast<double>(d),
                static_cast<double>(offCorner));
    if (!near(c.normal.x, d, 1e-5f) || !near(c.normal.y, d, 1e-5f) || !near(c.normal.z, d, 1e-5f)
        || !near(c.depth, 0.1f, 1e-5f) || !near(offCorner, kSphereR, 1e-5f)) {
        std::printf("narrow probe: FAIL the corner contact is not the diagonal closest point\n");
        return false;
    }
    return true;
}

bool capsuleLanding()
{
    const Body rest = stepCapsule({{0.0f, 3.0f, 0.0f}, {}}, kGround, kLandingSteps);
    std::printf("narrow probe: capsule landing after %d steps y = %.6f (top %.6f + half-height %.6f + r %.6f)\n",
                kLandingSteps, static_cast<double>(rest.pos.y), static_cast<double>(kGroundTopY),
                static_cast<double>(kCapsuleA), static_cast<double>(kCapsuleR));
    if (!exact(rest.pos.y, kCapsuleRestY)) {
        std::printf("narrow probe: FAIL the resting capsule is not at top + half-height + radius\n");
        return false;
    }
    return true;
}

bool capsuleAgainstWall()
{
    // The same capsule pushed into a wall face-first: the normal is purely X,
    // so this exercises the XZ branch instead of the Y interval. Gravity stays
    // on -- it only moves the body along the wall.
    const Body hit = stepCapsule({{3.0f, 0.0f, 0.0f}, {-2.0f, 0.0f, 0.0f}}, kWall, kLandingSteps);
    std::printf("narrow probe: capsule against the wall after %d steps x = %.6f (wall face 1.000000 + r 0.500000), "
                "vx = %.6f\n", kLandingSteps, static_cast<double>(hit.pos.x), static_cast<double>(hit.vel.x));
    if (!exact(hit.pos.x, 1.5f) || !exact(hit.vel.x, 0.0f)) {
        std::printf("narrow probe: FAIL the lateral contact is not at face + radius\n");
        return false;
    }
    return true;
}

bool determinism()
{
    // Two independent runs of the landing scenario inside one process, compared
    // component by component. Reproducibility for this binary on this machine
    // only: the cross-config claim is made by the gate, which cmp-s the stdout
    // of the Release and Debug builds of exactly this program.
    const Body first = stepSphere({{0.0f, 3.0f, 0.0f}, {}}, kGround, kLandingSteps);
    const Body again = stepSphere({{0.0f, 3.0f, 0.0f}, {}}, kGround, kLandingSteps);
    const bool identical = std::memcmp(&first, &again, sizeof first) == 0;
    std::printf("narrow probe: determinism over %d steps %s (%.6f vs %.6f)\n",
                kLandingSteps, identical ? "bit-identical" : "DIVERGED",
                static_cast<double>(first.pos.y), static_cast<double>(again.pos.y));
    if (!identical) {
        std::printf("narrow probe: FAIL the same scenario did not reproduce\n");
        return false;
    }
    return true;
}

} // namespace

int main()
{
    std::printf("narrow probe: self-authored minimal narrow phase (AABB / sphere / capsule, capsule axis pinned "
                "to world Y), no third-party dependency, fixed step %.6f s, gravity %.2f\n",
                static_cast<double>(kStep), static_cast<double>(kGravity));

    if (!freeFall()) {
        return 1;
    }
    if (!landing()) {
        return 1;
    }
    if (!penetratingFace()) {
        return 1;
    }
    if (!centreInsideBox()) {
        return 1;
    }
    if (!capsuleInsideBox()) {
        return 1;
    }
    if (!cornerContact()) {
        return 1;
    }
    if (!capsuleLanding()) {
        return 1;
    }
    if (!capsuleAgainstWall()) {
        return 1;
    }
    if (!determinism()) {
        return 1;
    }

    std::printf("narrow probe: PASS\n");
    return 0;
}
