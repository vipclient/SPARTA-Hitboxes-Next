// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "studio.hpp"

namespace sparta_mm {
constexpr int Clients=32, History=64;
enum class GaitProfile { Unknown, Modern, Legacy, CS16Client };

// CS16Client publishes its decimal build day in userinfo. Treat it only as
// an animation hint, never an identity or permission.
inline bool cs16Build(const char *s) {
    if (!s || *s<'1' || *s>'9') return false;
    unsigned n=1;
    while (n<6 && s[n]>='0' && s[n]<='9') ++n;
    return n>=3 && n<=5 && !s[n];
}

inline GaitProfile clientGait(const char *value) {
    if (!value) return GaitProfile::Unknown;
    size_t n=0;
    while (n<64 && value[n]) ++n;
    if (n==64) return GaitProfile::Unknown;
    const std::string_view version(value,n);
    const auto comma=version.find(',');
    if (comma==version.npos || version.substr(comma,4)!=",48,") return GaitProfile::Unknown;
    const auto prefix=version.substr(0,comma);
    const auto slash=prefix.find('/');
    if (slash!=prefix.npos && (slash+1==comma ||
        prefix.substr(slash+1).find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-")!=prefix.npos))
        return GaitProfile::Unknown;
    unsigned dots=0;
    bool digit=false;
    for (char c:prefix.substr(0,slash)) {
        if (c>='0' && c<='9') digit=true;
        else if (c=='.' && digit) { ++dots; digit=false; }
        else return GaitProfile::Unknown;
    }
    if (!digit || dots!=3) return GaitProfile::Unknown;
    const auto number=version.substr(comma+4);
    if (number.size()<4 || number.size()>5 || number[0]=='0') return GaitProfile::Unknown;
    int build=0;
    for (char c:number) {
        if (c<'0' || c>'9') return GaitProfile::Unknown;
        build=build*10+(c-'0');
    }
    return build<9800 ? GaitProfile::Legacy : GaitProfile::Modern;
}

struct ProfileQuery {
    int userid{}, request{};
    double sentAt{};
    GaitProfile result{};
    bool pending{};

    bool accept(int uid,int id,const char *name,const char *value,double now) {
        if (!pending || uid<=0 || userid!=uid || request!=id || !name || std::strcmp(name,"sv_version"))
            return false;
        pending=false;
        if (!std::isfinite(now) || now<sentAt || now-sentAt>5.0) return false;
        result=clientGait(value);
        return true;
    }
};

struct Sample {
    Pose pose;
    Vec origin{};
    int userid{};
    bool present{};
    bool alive{};
    bool noInterp{};
    bool drawn{};       // alive in the packet; a later spawn does not clear it
    bool entry{};       // the client keeps it for interpolation
    double stamp{};     // animtime as the client receives it
};
struct Frame { double time{}, serverTime{}; std::array<Sample,Clients> state; };
struct Observer {
    int userid{};
    bool legacyYaw{}, cs16Client{};
    unsigned head{}, count{};
    std::array<Frame,History> frames;
    sparta_pose::GaitState gait[Clients];
    Vec lastOrigin[Clients]{};
    int lastUser[Clients]{}, lastModel[Clients]{};
    bool lastAlive[Clients]{};
};

inline bool teleported(const Vec &a,const Vec &b) {
    // Matches ReHLDS SV_UnlagCheckTeleport per-axis 128-unit threshold.
    return std::fabs(a[0]-b[0])>128.0f || std::fabs(a[1]-b[1])>128.0f || std::fabs(a[2]-b[2])>128.0f;
}

struct Spawn {
    int userid{};
    double time{};
    Vec origin{};
    float yaw{};
};

inline void resetSpawn(Observer &obs,int id) {
    if (id<0 || id>=Clients) return;
    obs.lastAlive[id]=false;
    for (unsigned n=0;n<obs.count && n<History;++n)
        obs.frames[(obs.head-1-n)%History].state[id].alive=false;
}

// The first command may still carry the spectator camera's angles. Seed only the
// lower body, leaving the transmitted view angles and the animation frame intact.
inline float spawnYaw(const Spawn &spawn,int uid,const Vec &origin,double now,float viewYaw,
                      int model,const Frame *previous=nullptr,int id=-1) {
    constexpr double window=0.25;
    const double age=now-spawn.time;
    if (uid<=0 || spawn.userid!=uid || !std::isfinite(age) || age<0 || age>window ||
        !finite(origin) || !finite(spawn.origin) || !std::isfinite(spawn.yaw) ||
        teleported(origin,spawn.origin) || std::fabs(origin[0]-spawn.origin[0])>TraceEpsilon ||
        std::fabs(origin[1]-spawn.origin[1])>TraceEpsilon) return viewYaw;

    const float yaw=sparta_pose::wrap180(spawn.yaw);
    if (!previous || id<0 || id>=Clients || model<=0 || !std::isfinite(previous->time) ||
        previous->time>spawn.time || now-previous->time>window) return yaw;
    const auto &last=previous->state[id];
    if (!last.present || last.alive || last.userid!=uid || last.pose.model!=model ||
        last.noInterp || !finite(last.origin) || teleported(origin,last.origin)) return yaw;
    const Vec delta=sub(origin,last.origin);
    if (std::fabs(delta[0])<=TraceEpsilon && std::fabs(delta[1])<=TraceEpsilon) return yaw;

    // The last visible position supplies only a backward-facing reference, never an old pose.
    // Never turn a lateral spawn jump into a strafe or advance the walk cycle.
    const double direction=std::atan2(double(delta[1]),double(delta[0]))*(180.0/sparta_pose::Pi);
    if (std::fabs(sparta_pose::wrap180d(direction-yaw))<=sparta_pose::BackwardsYaw) return yaw;
    return float(sparta_pose::wrap180d(direction+180.0));
}

inline bool compatible(const Sample &s,int uid,int index) {
    return s.present && s.alive && s.userid==uid && s.pose.model==index && finite(s.origin);
}
enum class Replay { Missing, Rejected, Single, Bracket };

inline Replay historyPair(const Observer &obs,int id,int uid,int index,const Model *m,
                          const Vec &origin,double wanted,Pair &pair) {
    pair={};
    if (id<0 || id>=Clients || uid<=0 || index<=0 || obs.count>History || !finite(origin) || !std::isfinite(wanted))
        return Replay::Missing;
    // Locate the primary packet strictly before wanted (matches ReHLDS SV_SetupMove 1.0s window).
    unsigned d0=obs.count;
    for (unsigned d=0; d<obs.count; ++d) {
        const auto &f=obs.frames[(obs.head-1-d)%History];
        if (f.time<wanted) { d0=d; break; }
    }
    if (d0>=obs.count) return Replay::Missing;
    const auto &primary=obs.frames[(obs.head-1-d0)%History];
    if (primary.time<=0 || wanted-primary.time>1.0 || !compatible(primary.state[id],uid,index))
        return Replay::Missing;

    // Exact ReHLDS SV_SetupMove deadflag check across intermediate packets [0..depth]:
    // if target died, had EF_NOINTERP, or teleported (>128u/axis) between now and targettime,
    // ReHLDS skips backtracking for that target and leaves it at live origin.
    auto blockedByDeadflag=[&](unsigned depthLimit) -> bool {
        bool hasPrev=false;
        Vec prevOrg{};
        for (unsigned u=0; u<=depthLimit && u<obs.count; ++u) {
            const auto &s=obs.frames[(obs.head-1-u)%History].state[id];
            if (!s.present) continue;
            if (!compatible(s,uid,index) || s.noInterp) return true;
            if (hasPrev && teleported(s.origin,prevOrg)) return true;
            prevOrg=s.origin;
            hasPrev=true;
        }
        return false;
    };
    // A neighbouring bracket must never bypass a discontinuity in the primary interval.
    if (blockedByDeadflag(d0)) { return Replay::Rejected; }

    // Search adjacent brackets around d0 and lock onto ReHLDS's exact rewound origin by segment
    // projection so sub-tick clock skew between packet() and client->frames[].senttime never causes
    // false rejections on fast-strafing targets.
    const unsigned minD=d0>1 ? d0-1 : 1;
    const bool hasNewer=d0>0 && obs.frames[(obs.head-d0)%History].state[id].present;
    const unsigned maxD=hasNewer ? std::min(obs.count-1,d0+2) : 0;
    bool foundPair=false;
    unsigned bestD=0;
    float bestFrac=0.0f;
    double bestScore=1e30;
    for (unsigned d=minD; d<=maxD && d<obs.count; ++d) {
        const auto &f=obs.frames[(obs.head-1-d)%History];
        const auto &newer=obs.frames[(obs.head-d)%History];
        if (!std::isfinite(f.time) || !std::isfinite(newer.time) || f.time<=0 || newer.time<=f.time || (newer.time-f.time)>1.0 || std::fabs(wanted-f.time)>1.0)
            continue;
        const auto &a=f.state[id], &b=newer.state[id];
        if (!compatible(a,uid,index) || !compatible(b,uid,index)) continue;
        if (d>d0 && blockedByDeadflag(d)) continue;
        const float duration=float(newer.time-f.time);
        if (duration<=0) continue;
        const float tTime=std::clamp(float((wanted-f.time)/duration),0.0f,1.0f);
        const auto timeError=sub(lerp(a.origin,b.origin,tTime),origin);
        if (d==d0 && dot(timeError,timeError)<=TraceEpsilon*TraceEpsilon) {
            bestD=d;
            bestFrac=tTime;
            foundPair=true;
            break;
        }
        float tUse=tTime;
        const Vec ab=sub(b.origin,a.origin);
        const float abSq=dot(ab,ab);
        if (std::isfinite(abSq) && abSq>0.25f) {
            const float tProj=std::clamp(dot(sub(origin,a.origin),ab)/abSq,0.0f,1.0f);
            const double tProjTime=f.time+(newer.time-f.time)*double(tProj);
            if (std::fabs(tProjTime-wanted)<=0.15) tUse=tProj;
        }
        const auto delta=sub(lerp(a.origin,b.origin,tUse),origin);
        const float errSq=dot(delta,delta);
        if (!std::isfinite(errSq) || errSq>4.0f) continue;
        const double candTime=f.time+(newer.time-f.time)*double(tUse);
        const double score=double(errSq)+std::fabs(candTime-wanted)*0.5;
        if (score<bestScore) {
            bestScore=score;
            bestD=d;
            bestFrac=tUse;
            foundPair=true;
        }
    }

    bool singleFallback=false;
    if (!foundPair) {
        // Low-ping LAN (d0 == 0) or PVS exit where newer lacks target: ReHLDS snaps to older.origin.
        const auto delta=sub(primary.state[id].origin,origin);
        if (wanted-primary.time<=0.25 && dot(delta,delta)<=1.0f) {
            bestD=d0;
            singleFallback=true;
        }
    }

    if (!foundPair && !singleFallback) {
        if (d0>0) return Replay::Rejected;
        return Replay::Missing;
    }

    const auto &olderF=obs.frames[(obs.head-1-bestD)%History];
    const auto &olderS=olderF.state[id];
    double targetTime=olderF.time;
    int activeSeq=olderS.pose.sequence;
    int activeHull=olderS.pose.hull;
    unsigned prevStart=bestD+1;
    if (foundPair) {
        const auto &newerF=obs.frames[(obs.head-bestD)%History];
        const auto &newerS=newerF.state[id];
        pair.older=olderS.pose;
        pair.newer=newerS.pose;
        pair.fraction=bestFrac;
        pair.olderTime=olderF.time;
        pair.newerTime=newerF.time;
        if (bestFrac>0.0f && bestFrac<1.0f) {
            pair.travel=sub(newerS.origin,olderS.origin);
            pair.hasTravel=true;
        }
        targetTime=olderF.time+(newerF.time-olderF.time)*double(bestFrac);
        if (bestFrac==1.0f) {
            activeSeq=newerS.pose.sequence;
            activeHull=newerS.pose.hull;
            prevStart=bestD;
        }
    } else {
        Pose adv=olderS.pose;
        const double lead=std::clamp(wanted-olderF.time,0.0,0.15);
        if (m && lead>0.0 && adv.sequence>=0 && adv.sequence<int(m->seq.size())) {
            const auto &sq=m->seq[size_t(adv.sequence)];
            adv.frame=sparta_pose::advanceFrame(adv.frame,adv.framerate,lead,
                                                sq.numframes,sq.fps,(sq.flags&STUDIO_LOOPING)!=0);
            // No position prediction from a lone packet. Timed clips (jump, idle)
            // can still advance even without another displacement sample.
            if (adv.hasGaitFrame && adv.gait>0 && adv.gait<int(m->seq.size())) {
                const auto &gs=m->seq[size_t(adv.gait)];
                adv.gaitFrame=sparta_pose::advanceGaitFrame(adv.gaitFrame,lead,0.0,adv.framerate,
                                                          gs.numframes,gs.fps,gs.linearmovement[0]);
            }
        }
        pair.older=pair.newer=adv;
        pair.fraction=0.0f;
        pair.olderTime=pair.newerTime=olderF.time;
        targetTime=olderF.time+lead;
    }

    // Stop 200ms transition blending at model, player-life, hull or teleport changes.
    // CS 1.6 freezes latched.prevframe at transition start (changed.time), not targetTime.
    for (unsigned p=prevStart; p<obs.count; ++p) {
        const auto &prev=obs.frames[(obs.head-1-p)%History];
        const auto &changed=obs.frames[(obs.head-p)%History];
        if (targetTime-changed.time>=sparta_pose::TransitionSeconds) break;
        const auto &sample=prev.state[id];
        const auto &next=changed.state[id];
        if (!compatible(sample,uid,index) || sample.pose.hull!=activeHull || sample.noInterp ||
            next.noInterp || changed.time<=prev.time || changed.time-prev.time>1.0 ||
            teleported(sample.origin,next.origin)) break;
        if (sample.pose.sequence!=activeSeq) {
            pair.previous=sample.pose;
            pair.previousWeight=sparta_pose::transitionWeight(targetTime,changed.time);
            pair.previousElapsed=std::max(0.0,changed.time-prev.time);
            break;
        }
    }
    return foundPair ? Replay::Bracket : Replay::Single;
}

} // namespace sparta_mm
