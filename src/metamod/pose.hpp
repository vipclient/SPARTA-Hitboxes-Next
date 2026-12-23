#pragma once

#include <array>
#include <cmath>

namespace sparta_pose {

constexpr double TransitionSeconds = 0.2;
constexpr double BackwardsYaw = 120.0;
constexpr float FastTurnRate = 3.5f;
constexpr double Pi = 3.14159265358979323846;

struct Pose {
    int model = 0;
    int sequence = 0;
    int gait = 0;
    float frame = 0.0f;
    float angles[3]{};
    unsigned char controllers[4]{};
    unsigned char blends[2]{};
    int hull = 0;
    float framerate = 0.0f;
    float gaitYaw = 0.0f;
    float gaitFrame = 0.0f;
    float yawModifier = 0.05f;
    float stopWeight = 0.0f;
    bool hasGaitYaw = false;
    bool hasGaitFrame = false;
    bool hasSkipShield = false;
    bool skipShield = true;
    bool legacyYaw = false;
    bool cs16Client = false;
};

struct Pair {
    Pose older{};
    Pose newer{};
    float fraction = 0.0f;
    Pose previous{};
    float previousWeight = 0.0f;
    double olderTime = 0.0;
    double newerTime = 0.0;
    double previousElapsed = 0.0;
    std::array<float,3> travel{};
    bool hasTravel = false;
};

struct GaitState {
    bool initialized = false;
    double lastTime = 0.0;
    float prevOrigin[3]{};
    float gaitYaw = 0.0f;
    float yawModifier = 0.05f;
    float stopWeight = 0.0f;
    float gaitFrame = 0.0f;
    int lastGaitSeq = 0;
    int lastHull = 0;
};

struct Bounds {
    float lo[3], hi[3];
};

struct Blend {
    int samples;
    int indices[4];
    float x, y;
};

inline float wrap180(float angle) {
    if (!std::isfinite(angle)) return 0.0f;
    float wrapped = std::remainder(angle, 360.0f);
    if (wrapped == -180.0f) wrapped = 180.0f;
    return wrapped;
}

inline double wrap180d(double angle) {
    if (!std::isfinite(angle)) return 0.0;
    double wrapped = std::remainder(angle, 360.0);
    if (wrapped == -180.0) wrapped = 180.0;
    return wrapped;
}

inline float transitionWeight(double targetTime, double changeTime) {
    const double elapsed = targetTime - changeTime;
    if (!std::isfinite(elapsed) || elapsed < 0.0 || elapsed >= TransitionSeconds) return 0.0f;
    return static_cast<float>(1.0 - elapsed / TransitionSeconds);
}

// ReGameDLL CBasePlayer::CalculateYawBlend mapping:
//   flYaw = wrap180(viewYaw - gaitYaw)
//   blending[0] = 255 - clamp((flYaw / 90) * 128 + 127, 0, 255)
inline unsigned char encodeYawBlend(float viewYaw, float gaitYaw) {
    const double flYaw = wrap180d(double(viewYaw) - double(gaitYaw));
    double raw = (flYaw / 90.0) * 128.0 + 127.0;
    if (raw < 0.0) raw = 0.0;
    else if (raw > 255.0) raw = 255.0;
    const double blend = 255.0 - raw;
    int value = static_cast<int>(blend);
    if (value < 0) value = 0;
    else if (value > 255) value = 255;
    return static_cast<unsigned char>(value);
}

// ReGameDLL CBasePlayer::StudioPlayerBlend / CalculatePitchBlend mapping.
inline unsigned char encodePitchBlend(float entityPitch) {
    if (!std::isfinite(entityPitch)) return 127;
    const double range = double(static_cast<long long>(double(entityPitch) * 3.0));
    if (range <= -45.0) return 255;
    if (range >= 45.0) return 0;
    int value = static_cast<int>((45.0 - range) * (255.0 / 90.0));
    if (value < 0) value = 0;
    else if (value > 255) value = 255;
    return static_cast<unsigned char>(value);
}

// Inverse of encodeYawBlend for untracked/synthetic packets so torso yaw never double-rotates.
inline float inferGaitYawFromBlend(float viewYaw, unsigned char blendYaw) {
    if (!std::isfinite(viewYaw)) return 0.0f;
    if (blendYaw == 127 || blendYaw == 128) return wrap180(viewYaw);
    const double flYaw = (128.0 - double(blendYaw)) * (90.0 / 128.0);
    return static_cast<float>(wrap180d(double(viewYaw) - flYaw));
}

inline float advanceGaitFrame(float frame, double elapsed, double movement, float framerate,
                              int numFrames, float fps, float linearMoveX) {
    if (numFrames <= 1 || !std::isfinite(fps) || !std::isfinite(linearMoveX)) return 0.0f;
    const double span = double(numFrames);
    const double delta = linearMoveX > 0.0f ? movement * span / double(linearMoveX)
                                           : double(framerate) * double(fps) * elapsed;
    double next = std::fmod(double(frame) + delta, span);
    if (next < 0.0) next += span;
    return std::isfinite(next) && float(next) < float(numFrames) ? float(next) : 0.0f;
}

inline bool turningInPlace(double dx, double dy, double dz, double dt) {
    const double minDistance = 5.0 * dt;
    return (dx == 0.0 && dy == 0.0) || dx * dx + dy * dy + dz * dz < minDistance * minDistance;
}

// Shared by packet capture, current entities and fractional movement replay.
inline void stepGait(GaitState& state, double time, const float (&origin)[3], float viewYaw,
                     float framerate, int gaitNumFrames, float gaitFps,
                     float gaitLinearMoveX, bool reset, int gaitSeq = 0, int hull = 0,
                     bool legacyYaw = false, bool cs16Client = false) {
    if (!std::isfinite(time) || !std::isfinite(viewYaw) || !std::isfinite(framerate) ||
        !std::isfinite(origin[0]) || !std::isfinite(origin[1]) || !std::isfinite(origin[2])) {
        state = GaitState{};
        return;
    }
    const double dt = state.initialized ? (time - state.lastTime) : 0.0;
    if (!state.initialized || reset || !std::isfinite(dt) || dt < 0.0 || dt > 1.0) {
        for (int i = 0; i < 3; ++i) state.prevOrigin[i] = origin[i];
        state.lastTime = time;
        state.stopWeight = 0;
        state.yawModifier = 0.05f;
        state.gaitYaw = wrap180(viewYaw);
        state.gaitFrame = 0.0f;
        state.lastGaitSeq = gaitSeq;
        state.lastHull = hull;
        state.initialized = true;
        return;
    }
    if (dt == 0.0) return;

    // CS 1.6 client.dll (StudioSetupBones): reset gaitframe to 0 upon entering ANIM_JUMP_SEQUENCE (6).
    if (gaitSeq == 6 && state.lastGaitSeq != 6)
        state.gaitFrame = 0.0f;
    state.lastGaitSeq = gaitSeq;

    const double dx = double(origin[0]) - double(state.prevOrigin[0]);
    const double dy = double(origin[1]) - double(state.prevOrigin[1]);
    // Changing hull moves the entity origin even on a flat floor. That height change
    // is already present in the rewound origin and must not be counted as a stride.
    const double dz = state.lastHull == hull ? double(origin[2]) - double(state.prevOrigin[2]) : 0.0;
    state.lastHull = hull;
    for (int i = 0; i < 3; ++i) state.prevOrigin[i] = origin[i];
    state.lastTime = time;

    double movement = 0.0;
    const bool stationary = turningInPlace(dx, dy, dz, dt);
    if (stationary && cs16Client) {
        // CS16Client StudioEstimateGait uses a proportional turn without
        // the Steam step cutoff. Integrate across a packet independently
        // of how the server subdivides it. Keep the long-frame fallback.
        const double diff = wrap180d(double(viewYaw) - double(state.gaitYaw));
        const double factor = dt < 0.25 ? -std::expm1(-4.0 * dt) : dt;
        state.gaitYaw = static_cast<float>(wrap180d(double(state.gaitYaw) + factor * diff));
        const double remaining = wrap180d(double(viewYaw) - double(state.gaitYaw));
        if (std::fabs(remaining) > BackwardsYaw)
            state.gaitYaw = static_cast<float>(wrap180d(double(state.gaitYaw) + 180.0));
        state.stopWeight = 0;
        state.yawModifier = 0.05f;
    } else if (stationary) {
        double yawDiff = wrap180d(double(viewYaw) - double(state.gaitYaw));
        if (yawDiff > -5.0 && yawDiff < 5.0) state.yawModifier = 0.05f;
        if (yawDiff < -90.0 || yawDiff > 90.0) state.yawModifier = FastTurnRate;
        // Blend the accepted steps, not the input to the client dead zone.
        // Otherwise the legacy 1 degree cutoff creates another discontinuity.
        if (state.stopWeight > 0 && state.yawModifier == 0.05f && std::fabs(yawDiff) >= 5)
            state.yawModifier += state.stopWeight * (FastTurnRate - 0.05f);
        state.stopWeight = 0;
        auto accepted = [&](double rate) {
            const double value = yawDiff * (dt < 0.25 ? dt * rate : dt);
            return std::fabs(value) < (legacyYaw ? 1.0 : 0.1) ? 0.0 : value;
        };
        const double weight = (state.yawModifier - 0.05f) / (FastTurnRate - 0.05f);
        const double slow = accepted(0.05f);
        const double step = slow + weight * (accepted(FastTurnRate) - slow);
        state.gaitYaw = static_cast<float>(wrap180d(double(state.gaitYaw) + step));
    } else {
        movement = std::sqrt(dx * dx + dy * dy + dz * dz);
        state.gaitYaw = static_cast<float>(std::atan2(dy, dx) * (180.0 / Pi));
        if (state.gaitYaw > 180.0f) state.gaitYaw = 180.0f;
        if (state.gaitYaw < -180.0f) state.gaitYaw = -180.0f;

        const double flYaw = wrap180d(double(viewYaw) - double(state.gaitYaw));
        // Use only the last moving sample. One blend unit spans 90/128 degrees.
        constexpr double width = 90.0 / 128.0;
        const double t = 1.0 - std::fabs(std::fabs(flYaw) - 90.0) / width;
        state.stopWeight = t > 0 ? float(t*t*(3-2*t)) : 0.0f;
        if (state.yawModifier < FastTurnRate) state.yawModifier = 0.05f;
        if (flYaw > BackwardsYaw) {
            state.gaitYaw = static_cast<float>(wrap180d(double(state.gaitYaw) - 180.0));
            movement = -movement;
        } else if (flYaw < -BackwardsYaw) {
            state.gaitYaw = static_cast<float>(wrap180d(double(state.gaitYaw) + 180.0));
            movement = -movement;
        }
    }

    state.gaitFrame = advanceGaitFrame(state.gaitFrame, dt, movement, framerate,
                                       gaitNumFrames, gaitFps, gaitLinearMoveX);
}

inline float interpolateCyclic(float a, float b, float period, float t) {
    if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(period) || period <= 0.0f)
        return 0.0f;
    const double p = double(period);
    double diff = std::fmod(double(b) - double(a), p);
    if (diff > p * 0.5) diff -= p;
    else if (diff < -p * 0.5) diff += p;
    double value = std::fmod(double(a) + diff * double(t), p);
    if (value < 0.0) value += p;
    float out = std::isfinite(value) ? static_cast<float>(value) : 0.0f;
    if (out >= period) out = 0.0f;
    return out;
}

inline float advanceFrame(float frame, float framerate, double elapsed, int numFrames, float fps, bool looping) {
    if (!std::isfinite(frame) || frame < 0.0f || frame >= 256.0f) return 0.0f;
    if (!std::isfinite(framerate) || !std::isfinite(elapsed) || elapsed <= 0.0 ||
        framerate <= 0.0f || numFrames <= 1 || !std::isfinite(fps) || fps <= 0.0f)
        return frame;
    const double rate = 256.0 * double(fps) / double(numFrames - 1);
    double next = double(frame) + elapsed * rate * double(framerate);
    if (!std::isfinite(next)) return frame;
    if (looping) {
        next = std::fmod(next, 256.0);
        if (next < 0.0) next += 256.0;
        if (next >= 256.0) next = 0.0;
    } else {
        if (next > 255.0) next = 255.0;
        if (next < 0.0) next = 0.0;
    }
    const float rounded = static_cast<float>(next);
    return looping && rounded >= 256.0f ? 0.0f : rounded;
}

inline bool transformedBounds(const float (&matrix)[3][4], const float (&lo)[3], const float (&hi)[3], Bounds& out) {
    float center[3], extent[3];
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(lo[axis]) || !std::isfinite(hi[axis]) || lo[axis] > hi[axis]) return false;
        center[axis] = lo[axis] * 0.5f + hi[axis] * 0.5f;
        extent[axis] = hi[axis] * 0.5f - lo[axis] * 0.5f;
    }
    for (int axis = 0; axis < 3; ++axis) {
        float c = matrix[axis][3], e = 0.0f;
        for (int local = 0; local < 3; ++local) {
            const float m = matrix[axis][local];
            if (!std::isfinite(m)) return false;
            c += m * center[local];
            e += std::fabs(m) * extent[local];
        }
        out.lo[axis] = c - e;
        out.hi[axis] = c + e;
        if (!std::isfinite(out.lo[axis]) || !std::isfinite(out.hi[axis])) return false;
    }
    return true;
}

// Conservative double-precision 3D ray-segment vs AABB slab test (fails open on non-finite input).
inline bool segmentIntersectsBounds(const float start[3], const float end[3],
                                    const float lo[3], const float hi[3]) {
    double tmin = 0.0;
    double tmax = 1.0;
    constexpr double pad = 0.0625; // > DIST_EPSILON (0.03125) to guarantee zero boundary false rejects.
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(start[axis]) || !std::isfinite(end[axis]) ||
            !std::isfinite(lo[axis]) || !std::isfinite(hi[axis]) || lo[axis] > hi[axis])
            return true;
        const double s = double(start[axis]);
        const double d = double(end[axis]) - s;
        const double bmin = double(lo[axis]) - pad;
        const double bmax = double(hi[axis]) + pad;
        if (std::fabs(d) <= 1e-12) {
            if (s < bmin || s > bmax) return false;
        } else {
            const double inv = 1.0 / d;
            double t1 = (bmin - s) * inv;
            double t2 = (bmax - s) * inv;
            if (t1 > t2) {
                const double tmp = t1;
                t1 = t2;
                t2 = tmp;
            }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
    }
    return true;
}

// Conservative Minkowski-difference 3D swept-box vs AABB slab test for TraceHull (knife / FTRACE_SIMPLEBOX).
inline bool segmentIntersectsExpandedBounds(const float start[3], const float end[3],
                                            const float lo[3], const float hi[3],
                                            const float mins[3], const float maxs[3]) {
    float expLo[3], expHi[3];
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(lo[axis]) || !std::isfinite(hi[axis]) ||
            !std::isfinite(mins[axis]) || !std::isfinite(maxs[axis]) ||
            lo[axis] > hi[axis] || mins[axis] > maxs[axis])
            return true;
        expLo[axis] = lo[axis] - maxs[axis];
        expHi[axis] = hi[axis] - mins[axis];
    }
    return segmentIntersectsBounds(start, end, expLo, expHi);
}

inline bool blendPlan(int count, unsigned char x, unsigned char y, Blend& result) {
    constexpr float last = 255.0f;
    if (count == 1 || count == 2 || count == 4) {
        result = {count, {0, 1, 2, 3}, x / last, y / last};
        return true;
    }
    if (count != 9) return false;
    const int a = x > 127;
    const int b = y > 127;
    const int start = a + 3 * b;
    // Exact CS 1.6 client.dll 9-way blend scaling: s<=127 ? 2*s/255 : clamp(2*(s-127)/255, 0, 1).
    const float fx = float(a ? 2 * (int(x) - 127) : 2 * int(x)) / last;
    const float fy = float(b ? 2 * (int(y) - 127) : 2 * int(y)) / last;
    result = {4, {start, start + 1, start + 3, start + 4},
              fx > 1.0f ? 1.0f : fx,
              fy > 1.0f ? 1.0f : fy};
    return true;
}

inline bool valid(const Pose& pose, int model, int sequences) {
    if (model <= 0 || pose.model != model || pose.sequence < 0 || pose.sequence >= sequences ||
        pose.gait < 0 || pose.gait >= sequences || pose.hull < 0 || pose.hull > 1 || !std::isfinite(pose.frame) ||
        pose.frame < 0.0f || pose.frame >= 256.0f || !std::isfinite(pose.framerate)) return false;
    for (float angle : pose.angles) if (!std::isfinite(angle) || std::fabs(angle) > 3600.0f) return false;
    if (pose.hasGaitYaw && (!std::isfinite(pose.gaitYaw) || std::fabs(pose.gaitYaw) > 3600.0f)) return false;
    if (pose.hasGaitFrame && (!std::isfinite(pose.gaitFrame) || pose.gaitFrame < 0.0f)) return false;
    return true;
}

inline unsigned char mixByte(unsigned char a, unsigned char b, float t) {
    return static_cast<unsigned char>(static_cast<int>(a + (int(b) - int(a)) * t + 0.5f));
}

inline bool sameClip(const Pair& pair, bool looping) {
    const auto& a = pair.older;
    const auto& b = pair.newer;
    return a.hull == b.hull && a.sequence == b.sequence && (looping || b.frame >= a.frame);
}

inline bool select(const Pair& pair, int currentModel, int sequenceCount, bool looping, Pose& result,
                   int seqNumFrames = 0, float seqFps = 0.0f, int gaitNumFrames = 0,
                   float gaitFps = 0.0f, float gaitLinearMoveX = 0.0f) {
    const auto& a = pair.older;
    const auto& b = pair.newer;
    const float t = pair.fraction;
    if (!std::isfinite(t) || t < 0.0f || t > 1.0f || a.legacyYaw!=b.legacyYaw || a.cs16Client!=b.cs16Client ||
        !valid(a, currentModel, sequenceCount) || !valid(b, currentModel, sequenceCount)) return false;
    if (t == 1.0f) {
        result = b;
        return true;
    }
    result = a;
    if (t == 0.0f) return true;

    const double dt = pair.newerTime - pair.olderTime;
    for (int i = 0; i < 3; ++i) {
        const float offset = std::remainder(b.angles[i] - a.angles[i], 360.0f);
        result.angles[i] = std::remainder(a.angles[i] + offset * t, 360.0f);
    }
    const bool replay = pair.hasTravel && a.hasGaitYaw && a.hasGaitFrame && a.gait > 0 &&
                        gaitNumFrames > 0 && dt > 0.0 && dt <= 1.0;
    if (replay) {
        for (float d : pair.travel) if (!std::isfinite(d)) return false;
    }
    // Packet capture already applied the turn thresholds. Retesting a partial
    // interval can jump at 90 degrees or switch rate just before the next packet.
    const bool turn = replay && b.hasGaitYaw && turningInPlace(pair.travel[0], pair.travel[1],
                      a.hull == b.hull ? pair.travel[2] : 0.0, dt);
    if (replay && !turn) {
        // Even a single-frame gait follows the segment direction. A yaw lerp would
        // invent a turn on a strafe reversal. Wrapped endpoints also lose the
        // sign of a stride longer than half a cycle, especially after a gap.
        GaitState state{};
        state.initialized = true;
        state.lastGaitSeq = a.gait;
        state.lastHull = a.hull;
        state.gaitYaw = a.gaitYaw;
        state.gaitFrame = a.gaitFrame;
        state.yawModifier = a.yawModifier;
        state.stopWeight = a.stopWeight;
        const float moved[3] = {pair.travel[0]*t, pair.travel[1]*t, pair.travel[2]*t};
        stepGait(state, dt*double(t), moved, result.angles[1], a.framerate, gaitNumFrames,
                 gaitFps, gaitLinearMoveX, false, a.gait, b.hull, a.legacyYaw, a.cs16Client);
        if (!state.initialized) return false;
        result.gaitYaw = state.gaitYaw;
        result.gaitFrame = state.gaitFrame;
        result.yawModifier = state.yawModifier;
        result.stopWeight = state.stopWeight;
    } else if (a.hasGaitYaw && b.hasGaitYaw) {
        const float offset = std::remainder(b.gaitYaw - a.gaitYaw, 360.0f);
        result.gaitYaw = wrap180(a.gaitYaw + offset * t);
        if (turn) {
            result.gaitFrame = advanceGaitFrame(a.gaitFrame, dt * t, 0.0, a.framerate,
                                                gaitNumFrames, gaitFps, gaitLinearMoveX);
        } else if (a.gait == b.gait && a.gait > 0 && a.hasGaitFrame && b.hasGaitFrame && gaitNumFrames > 1) {
            result.gaitFrame = interpolateCyclic(a.gaitFrame, b.gaitFrame, float(gaitNumFrames), t);
        }
    } else {
        result.hasGaitYaw = false;
    }

    // A different hull, sequence or restart is discrete. Advance the old clip up
    // to the boundary without borrowing controls from the new animation.
    if (!sameClip(pair, looping)) {
        result.frame = advanceFrame(a.frame, a.framerate, dt*double(t), seqNumFrames, seqFps, looping);
        return true;
    }
    // Bone controller interpolation depends on each MDL channel and is done in sample().
    for (int i = 0; i < 2; ++i) result.blends[i] = mixByte(a.blends[i], b.blends[i], t);

    const float delta = b.frame - a.frame;
    // Two transmitted phases can hide complete turns. Use the clock only
    // for a stable rate and allow one quantization unit at each endpoint.
    if (looping && dt > 0.0 && dt <= 1.0 && seqNumFrames > 1 &&
        seqFps > 0.0f && std::isfinite(seqFps) && a.framerate > 0.0f && a.framerate == b.framerate) {
        constexpr double cycle = 256.0;
        const double expected = dt * double(a.framerate) * seqFps * cycle / (seqNumFrames - 1);
        if (expected >= cycle - 2.0 && expected <= cycle * cycle) {
            const double turns = std::round((expected - delta) / cycle);
            const double travel = delta + turns * cycle;
            if (turns >= 1 && std::fabs(expected - travel) <= 2.0) {
                result.frame = float(std::fmod(double(a.frame) + travel * t, cycle));
                if (result.frame >= 256.0f) result.frame = 0.0f;
                return true;
            }
        }
    }
    bool wrapLoop = false;
    if (looping && delta < 0.0f) {
        if (delta < -128.0f) {
            wrapLoop = true;
        } else if (seqNumFrames > 1 && std::isfinite(seqFps) && seqFps > 0.0f && a.framerate > 0.0f &&
                   std::isfinite(pair.olderTime) && std::isfinite(pair.newerTime) && pair.newerTime > pair.olderTime) {
            const double expected = (pair.newerTime - pair.olderTime) * double(a.framerate) *
                                    double(seqFps) * 256.0 / double(seqNumFrames - 1);
            const double wrappedDelta = double(delta) + 256.0;
            if (expected > 64.0 && std::fabs(expected - wrappedDelta) < 48.0)
                wrapLoop = true;
        }
    }
    // A backward step in a non-looping animation is a restart, not a reverse interpolation.
    if (delta >= 0.0f || wrapLoop) {
        const float frame = a.frame + (wrapLoop ? delta + 256.0f : delta) * t;
        result.frame = frame >= 256.0f ? frame - 256.0f : frame;
    }
    return true;
}

} // namespace sparta_pose
