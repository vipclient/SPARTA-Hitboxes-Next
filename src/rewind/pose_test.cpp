#undef NDEBUG
#include <cassert>
#include <cmath>
#include <limits>
#include "sparta_pose.h"

static sparta_pose::Pose makePose(int model, int sequence, float frame, float yaw) {
    sparta_pose::Pose p{};
    p.model = model;
    p.sequence = sequence;
    p.gait = 1;
    p.frame = frame;
    p.angles[1] = yaw;
    p.controllers[0] = 0;
    p.controllers[1] = 20;
    p.controllers[2] = 40;
    p.controllers[3] = 60;
    p.blends[0] = 32;
    p.blends[1] = 192;
    p.framerate = 1.0f;
    return p;
}

int main() {
    using sparta_pose::select;
    using sparta_pose::transitionWeight;
    assert(transitionWeight(0.99, 1.0) == 0.0f);
    assert(transitionWeight(1.0, 1.0) == 1.0f);
    assert(std::fabs(transitionWeight(1.05, 1.0) - 0.75f) < 0.0001f);
    assert(transitionWeight(1.21, 1.0) == 0.0f);
    assert(transitionWeight(std::numeric_limits<double>::quiet_NaN(), 1.0) == 0.0f);

    // Transformed bounds
    const float matrix[3][4] = {{0, -1, 0, 10}, {1, 0, 0, 20}, {0, 0, 1, 30}};
    const float lo[3] = {-1, -2, -3}, hi[3] = {2, 4, 7};
    sparta_pose::Bounds bounds{};
    assert(sparta_pose::transformedBounds(matrix, lo, hi, bounds));
    assert(bounds.lo[0] == 6 && bounds.lo[1] == 19 && bounds.lo[2] == 27);
    assert(bounds.hi[0] == 12 && bounds.hi[1] == 22 && bounds.hi[2] == 37);
    assert(!sparta_pose::transformedBounds(matrix, hi, lo, bounds));

    // 3D ray-segment vs AABB slab test (including diagonal rays that fail AABB-vs-AABB culling!)
    {
        const float boxLo[3] = {90.0f, 90.0f, -10.0f};
        const float boxHi[3] = {110.0f, 110.0f, 10.0f};
        const float hitStart[3] = {0.0f, 0.0f, 0.0f}, hitEnd[3] = {200.0f, 200.0f, 0.0f};
        const float missDiagStart[3] = {0.0f, 200.0f, 0.0f}, missDiagEnd[3] = {200.0f, 400.0f, 0.0f};
        const float missDiag2Start[3] = {0.0f, 0.0f, 0.0f}, missDiag2End[3] = {1000.0f, 200.0f, 0.0f};
        const float shortStart[3] = {0.0f, 0.0f, 0.0f}, shortEnd[3] = {50.0f, 50.0f, 0.0f};
        const float grazeStart[3] = {0.0f, 90.0f, 0.0f}, grazeEnd[3] = {200.0f, 90.0f, 0.0f};
        const float nanStart[3] = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
        assert(sparta_pose::segmentIntersectsBounds(hitStart, hitEnd, boxLo, boxHi));
        assert(!sparta_pose::segmentIntersectsBounds(missDiagStart, missDiagEnd, boxLo, boxHi));
        // Diagonal ray whose AABB [0..1000, 0..200] encloses [90..110, 90..110], but the line passes at y=20!
        assert(!sparta_pose::segmentIntersectsBounds(missDiag2Start, missDiag2End, boxLo, boxHi));
        assert(!sparta_pose::segmentIntersectsBounds(shortStart, shortEnd, boxLo, boxHi));
        assert(sparta_pose::segmentIntersectsBounds(grazeStart, grazeEnd, boxLo, boxHi));
        assert(sparta_pose::segmentIntersectsBounds(nanStart, hitEnd, boxLo, boxHi)); // fail-open on NaN
        // Swept-box (TraceHull / knife head_hull) Minkowski-difference slab test
        const float hMin[3] = {-16.0f, -16.0f, -18.0f}, hMax[3] = {16.0f, 16.0f, 18.0f};
        const float nearStart[3] = {0.0f, 120.0f, 0.0f}, nearEnd[3] = {200.0f, 120.0f, 0.0f};
        const float farStart[3] = {0.0f, 140.0f, 0.0f}, farEnd[3] = {200.0f, 140.0f, 0.0f};
        assert(sparta_pose::segmentIntersectsExpandedBounds(nearStart, nearEnd, boxLo, boxHi, hMin, hMax));
        assert(!sparta_pose::segmentIntersectsExpandedBounds(farStart, farEnd, boxLo, boxHi, hMin, hMax));
    }

    // Yaw blend <-> gaitYaw inverse consistency (no double rotation!)
    {
        assert(sparta_pose::encodeYawBlend(0.0f, 0.0f) == 128);
        assert(sparta_pose::encodeYawBlend(0.0f, -90.0f) == 0);
        assert(sparta_pose::encodeYawBlend(0.0f, 90.0f) == 255);
        assert(sparta_pose::inferGaitYawFromBlend(0.0f, 127) == 0.0f);
        assert(sparta_pose::inferGaitYawFromBlend(0.0f, 128) == 0.0f);
        assert(std::fabs(sparta_pose::inferGaitYawFromBlend(0.0f, 0) - (-90.0f)) < 0.01f);
        assert(std::fabs(sparta_pose::inferGaitYawFromBlend(0.0f, 255) - 89.296875f) < 0.05f);
        // Round-trip across angles
        for (int view = -180; view <= 180; view += 45) {
            for (int delta = -80; delta <= 80; delta += 20) {
                const float gait = sparta_pose::wrap180(float(view - delta));
                const unsigned char b = sparta_pose::encodeYawBlend(float(view), gait);
                const float recovered = sparta_pose::inferGaitYawFromBlend(float(view), b);
                assert(std::fabs(sparta_pose::wrap180(recovered - gait)) < 1.5f);
            }
        }
    }

    // Pitch blend mapping (CS 1.6 StudioPlayerBlend)
    {
        assert(sparta_pose::encodePitchBlend(0.0f) == 127);
        assert(sparta_pose::encodePitchBlend(15.0f) == 0);
        assert(sparta_pose::encodePitchBlend(-15.0f) == 255);
        assert(sparta_pose::encodePitchBlend(30.0f) == 0);
        assert(sparta_pose::encodePitchBlend(-30.0f) == 255);
    }

    // CS 1.6 GaitState simulation: forward strafe, backward walk 120-deg flip, gaitframe stride, stationary turn
    {
        sparta_pose::GaitState gs{};
        const float p0[3] = {0.0f, 0.0f, 0.0f};
        sparta_pose::stepGait(gs, 1.0, p0, 0.0f, 1.0f, 20, 30.0f, 135.0f, false);
        assert(gs.initialized && gs.gaitYaw == 0.0f && gs.gaitFrame == 0.0f);

        // Strafe right (moving -Y while looking +X): legs align to -90 deg, gaitframe advances by dist/135 * 20
        const float p1[3] = {0.0f, -27.0f, 0.0f};
        sparta_pose::stepGait(gs, 1.1, p1, 0.0f, 1.0f, 20, 30.0f, 135.0f, false);
        assert(std::fabs(gs.gaitYaw - (-90.0f)) < 0.01f);
        assert(std::fabs(gs.gaitFrame - 4.0f) < 0.01f);
        assert(sparta_pose::encodeYawBlend(0.0f, gs.gaitYaw) == 0);

        // Run backwards (-X while looking +X): |flYaw|=180 > 120 flips gaitYaw to 0 deg and reverses gaitframe!
        const float p2[3] = {-27.0f, -27.0f, 0.0f};
        sparta_pose::stepGait(gs, 1.2, p2, 0.0f, 1.0f, 20, 30.0f, 135.0f, false);
        assert(std::fabs(gs.gaitYaw) < 0.01f);
        assert(std::fabs(gs.gaitFrame - 0.0f) < 0.01f);

        // Stationary turn: legs gradually follow viewYaw
        sparta_pose::stepGait(gs, 1.3, p2, 110.0f, 1.0f, 20, 30.0f, 0.0f, false);
        assert(gs.gaitYaw > 20.0f && gs.gaitYaw < 60.0f);
        assert(gs.gaitFrame > 2.5f && gs.gaitFrame < 3.5f); // time-driven: 30fps * 0.1s = 3.0 frames
    }

    // Cyclic gaitFrame interpolation (both forward wrap and backward wrap!)
    {
        assert(std::fabs(sparta_pose::interpolateCyclic(18.0f, 2.0f, 20.0f, 0.5f) - 0.0f) < 0.01f);
        assert(std::fabs(sparta_pose::interpolateCyclic(1.0f, 19.0f, 20.0f, 0.5f) - 0.0f) < 0.01f);
        assert(std::fabs(sparta_pose::interpolateCyclic(4.0f, 8.0f, 20.0f, 0.25f) - 5.0f) < 0.01f);
    }

    // Previous sequence frame advance across transition interval
    {
        assert(sparta_pose::advanceFrame(100.0f, 0.0f, 0.1, 20, 30.0f, true) == 100.0f);
        const float adv = sparta_pose::advanceFrame(240.0f, 1.0f, 0.1, 20, 30.0f, true);
        assert(adv < 50.0f); // wrapped past 256
        const float clamped = sparta_pose::advanceFrame(240.0f, 1.0f, 0.5, 20, 30.0f, false);
        assert(clamped == 255.0f);
    }

    // Blend plans
    sparta_pose::Blend blend{};
    assert(sparta_pose::blendPlan(9, 255, 255, blend));
    assert(blend.samples == 4 && blend.indices[0] == 4 && blend.indices[3] == 8 && blend.x == 1.0f && blend.y == 1.0f);
    assert(sparta_pose::blendPlan(9, 0, 0, blend) && blend.indices[0] == 0 && blend.x == 0.0f && blend.y == 0.0f);
    assert(sparta_pose::blendPlan(9, 127, 128, blend) && blend.indices[0] == 3 && blend.x > 0.99f && blend.y < 0.01f);
    assert(!sparta_pose::blendPlan(3, 0, 0, blend));

    // Pose selection & regression checks
    sparta_pose::Pose out{};
    sparta_pose::Pair pair{makePose(7, 12, 16.0f, 179.0f), makePose(7, 12, 64.0f, -177.0f), 0.5f};
    pair.newer.controllers[0] = 200;
    pair.newer.blends[0] = 64;
    assert(select(pair, 7, 113, false, out) && out.frame == 40.0f && out.angles[1] == -179.0f);
    assert(out.controllers[0] == 100 && out.blends[0] == 48);
    assert(!select(pair, 8, 113, false, out));
    assert(!select(pair, 7, 12, false, out));
    pair.newer.model = 8;
    assert(!select(pair, 7, 113, false, out));
    pair.newer.model = 7;
    pair.newer.sequence = 13;
    // Angles still interpolate smoothly across sequence change; frame advances if timestamps exist, else holds.
    assert(select(pair, 7, 113, false, out) && out.frame == 16.0f && out.sequence == 12 && out.angles[1] == -179.0f);
    pair.olderTime = 1.0;
    pair.newerTime = 1.1;
    assert(select(pair, 7, 113, false, out, 20, 30.0f, 20) && out.frame > 16.0f && out.sequence == 12);
    pair.olderTime = pair.newerTime = 0.0;
    pair.fraction = 1.0f;
    assert(select(pair, 7, 113, false, out) && out.frame == 64.0f && out.sequence == 13);
    pair.fraction = 0.5f;
    pair.newer.sequence = 12;
    pair.newer.gait = 2;
    // Upper-body frame MUST continue interpolating when only lower-body gait changes!
    assert(select(pair, 7, 113, true, out) && out.gait == 1 && out.frame == 40.0f);
    pair.newer.gait = 1;
    pair.newer.hull = 1;
    assert(select(pair, 7, 113, false, out) && out.hull == 0 && out.frame == 16.0f);
    pair.fraction = 1.0f;
    assert(select(pair, 7, 113, false, out) && out.hull == 1 && out.frame == 64.0f);
    pair.newer.hull = 2;
    assert(!select(pair, 7, 113, false, out));
    pair.newer.hull = 0;
    pair.fraction = 0.5f;
    pair.older.frame = 250.0f;
    pair.newer.frame = 14.0f;
    assert(select(pair, 7, 113, true, out) && out.frame == 4.0f);
    assert(select(pair, 7, 113, false, out) && out.frame == 250.0f);
    pair.newer.frame = 230.0f;
    assert(select(pair, 7, 113, true, out) && out.frame == 250.0f);

    // Rate-aware looping wrap when delta >= -128 (e.g., packet loss across fast looping animation)
    pair.older.frame = 200.0f;
    pair.newer.frame = 100.0f; // delta = -100 (NOT < -128), wrappedDelta = 156
    pair.olderTime = 10.0;
    pair.newerTime = 10.285; // 30 fps / 15 frames -> 256 * 30 / 14 * 0.285 = 156.3
    assert(select(pair, 7, 113, true, out, 15, 30.0f, 20) && std::fabs(out.frame - 22.0f) < 0.01f);

    // Tracked gaitYaw and gaitFrame interpolation
    pair.older.frame = 16.0f;
    pair.newer.frame = 64.0f;
    pair.older.hasGaitYaw = pair.newer.hasGaitYaw = true;
    pair.older.gaitYaw = 170.0f;
    pair.newer.gaitYaw = -170.0f;
    pair.older.hasGaitFrame = pair.newer.hasGaitFrame = true;
    pair.older.gaitFrame = 18.0f;
    pair.newer.gaitFrame = 2.0f;
    assert(select(pair, 7, 113, true, out, 20, 30.0f, 20));
    assert(std::fabs(std::fabs(out.gaitYaw) - 180.0f) < 0.01f);
    assert(std::fabs(out.gaitFrame - 0.0f) < 0.01f);

    // NaN/Inf rejection
    pair.fraction = std::numeric_limits<float>::quiet_NaN();
    assert(!select(pair, 7, 113, false, out));
    pair.fraction = 0.5f;
    pair.newer.frame = std::numeric_limits<float>::infinity();
    assert(!select(pair, 7, 113, false, out));
    pair.newer.frame = 20.0f;
    pair.newer.angles[0] = std::numeric_limits<float>::quiet_NaN();
    assert(!select(pair, 7, 113, false, out));
    return 0;
}
