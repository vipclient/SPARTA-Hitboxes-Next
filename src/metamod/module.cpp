// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(__linux__) && !defined(_vsnprintf)
#define _vsnprintf vsnprintf
#endif
#include <extdll.h>
#include <meta_api.h>
// Only the size of this unused return type is needed by the SDK declaration.
enum server_state_e : int;
using server_state_t=server_state_e;
#include <rehlds_api.h>
#include <regamedll_api.h>
#include <common_rehlds.h>
#include <entity_state.h>
#include <usercmd.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <utility>
#include "studio.hpp"

#ifndef _WIN32
#include <dlfcn.h>
#include <link.h>
#endif

// Layout from ReHLDS engine/delta_packet.h, handed out by the public packet hook.
struct packet_entities_s {
    int num_entities;
    unsigned char flags[32];
    entity_state_t *entities;
};
static_assert(sizeof(packet_entities_s)==40, "GoldSrc 32-bit packet ABI");

meta_globals_t *gpMetaGlobals{};
gamedll_funcs_t *gpGamedllFuncs{};
mutil_funcs_t *gpMetaUtilFuncs{};
globalvars_t *gpGlobals{};
enginefuncs_t g_engfuncs{};
plugin_info_t Plugin_info={META_INTERFACE_VERSION,"SPARTA Hitboxes MM","0.8.0-rc6",
    "2026-12-12","SPARTA","https://github.com/vipclient/SPARTA-Hitboxes-Next",
    "SPARTA_HB",PT_STARTUP,PT_NEVER};

namespace {
using namespace sparta_mm;
constexpr int Clients=32, Models=512, History=64;
constexpr size_t MaxModelFile=32*1024*1024, MaxCache=128*1024*1024;
constexpr int BulletTrace=1<<16, KnifeTrace=1<<18; // ReGameDLL_CS common/const.h, REGAMEDLL_ADD.
constexpr int IgnoreGlass=0x100;

struct Counters {
    unsigned line{}, hull{}, changed{}, passed{}, invalid{}, retry{}, gate{}, stop{},
        packets{}, historical{}, rejected{}, models{}, badmodel{}, shots{}, fallback{}, overridden{},
        nativeSupercede{}, nativeSupercedeChanged{}, singlePkt{}, coarseRej{}, aabbRej{},
        cacheHits{}, retraceSkip{}, builds{}, motionPairs{};
    uint64_t buildUs{};
} stats;
IRehldsApi *api{};
const RehldsFuncs_t *funcs{};
IRehldsServerData *world{};
NEW_DLL_FUNCTIONS *collisions{};
IReGameHookchains *gameHooks{};
cvar_t enabled={"sparta_hb_enable","1",FCVAR_SERVER,0,nullptr};
cvar_t rewindPose={"sparta_hb_rewind","1",FCVAR_SERVER,0,nullptr};
cvar_t nativeSupercedeMode={"sparta_hb_native_supercede","0",FCVAR_SERVER,0,nullptr};
cvar_t *enabledVar{}, *rewindVar{}, *nativeSupercedeVar{};
cvar_t *unlag{}, *maxunlag{}, *unlagpush{}, *clienttrace{};
cvar_t *unified{}, *legacy{};
bool active{};
size_t modelBytes{};
struct Cache { std::unique_ptr<Model> model; bool tried{}; };
std::array<Cache,Models> models;

struct Sample {
    Pose pose;
    Vec origin{};
    int userid{};
    bool present{};
    bool alive{};
    bool noInterp{};
};
struct Frame { double time{}; std::array<Sample,Clients> state; };
struct Observer {
    int userid{};
    unsigned head{}, count{};
    std::array<Frame,History> frames;
    sparta_pose::GaitState gait[Clients];
    Vec lastOrigin[Clients]{};
    int lastUser[Clients]{}, lastModel[Clients]{};
    bool lastAlive[Clients]{};
};
std::unique_ptr<std::array<Observer,Clients>> observersPtr;
Observer &observer(int i) { return (*observersPtr)[size_t(i)]; }
sparta_pose::GaitState liveGait[Clients];
Vec liveOrigins[Clients];
int liveUser[Clients]{}, liveModel[Clients]{};
bool liveAlive[Clients]{};
uint32_t liveTick{};

struct GeomCache {
    bool valid{};
    double serverTime{};
    uint32_t tick{};
    int hostSlot{};
    int hostUserid{};
    unsigned obsHead{};
    bool rewind{};
    int targetUserid{};
    int modelIndex{};
    Vec origin{};
    int sequence{};
    int gait{};
    float frame{};
    Vec angles{};
    int hull{};
    bool skipShield{};
    uint32_t ctrl{};
    uint16_t blend{};
    bool wasHistorical{};
    Geometry geom;
};
std::array<GeomCache,Clients> geomCache;

struct Scope { const TraceResult *out; edict_t *shooter; int flags; };
std::array<Scope,16> traces{};
unsigned depth{};
unsigned overflowDepth{};
bool checkingNativeTrace{};
struct Filter { edict_t *shooter{}; uint32_t bits{}; bool hit{}; } filter;

bool running() {
    return active && enabledVar && enabledVar->value!=0 && (!unified || unified->value==0) &&
        (!legacy || legacy->value==0);
}
bool rewindOn() { return rewindVar && rewindVar->value!=0; }
bool allowNativeSupercede() { return nativeSupercedeVar && nativeSupercedeVar->value==1.0f; }
bool teleported(const Vec &a,const Vec &b) {
    // Matches ReHLDS SV_UnlagCheckTeleport per-axis 64-unit threshold.
    return std::fabs(a[0]-b[0])>64.0f || std::fabs(a[1]-b[1])>64.0f || std::fabs(a[2]-b[2])>64.0f;
}
int slot(const edict_t *e) {
    if (!e || e->free) return -1;
    const int n=g_engfuncs.pfnIndexOfEdict(e)-1;
    return n>=0 && n<gpGlobals->maxClients && n<Clients ? n : -1;
}
bool player(const edict_t *e) {
    return e && !e->free && (e->v.flags&(FL_CLIENT|FL_FAKECLIENT)) &&
        !(e->v.flags&(FL_DORMANT|FL_PROXY|FL_KILLME|FL_SPECTATOR)) && e->v.deadflag==DEAD_NO &&
        e->v.health>0 && e->v.solid==SOLID_SLIDEBOX;
}
struct FireContext {
    edict_t *owner;
    Vec source, direction;
    float distance;
};
const FireContext *fireContext{};
struct FireScope {
    FireContext context{};
    const FireContext *prior=fireContext;
    FireScope(CBaseEntity *owner,entvars_t *attacker,const Vector &src,const Vector &dir,float distance) {
        fireContext=nullptr;
        if (!running() || !owner || !std::isfinite(distance) || distance<1) return;
        edict_t *e=attacker ? attacker->pContainingEntity : nullptr;
        if (slot(e)<0 || e->pvPrivateData!=owner) {
            e=nullptr;
            for (int i=1; i<=gpGlobals->maxClients && i<=Clients; ++i) {
                auto *candidate=g_engfuncs.pfnPEntityOfEntIndex(i);
                if (player(candidate) && candidate->pvPrivateData==owner) { e=candidate; break; }
            }
        }
        if (!player(e)) return;
        context={e,xyz(src),xyz(dir),distance};
        fireContext=&context;
        ++stats.shots;
    }
    ~FireScope() { fireContext=prior; }
};
Vector &fire3(IReGameHook_CBaseEntity_FireBullets3 *chain,CBaseEntity *owner,Vector &src,Vector &dir,
              float spread,float distance,int penetration,int bullet,int damage,float range,
              entvars_t *attacker,bool pistol,int seed) {
    const FireScope fire(owner,attacker,src,dir,distance);
    return chain->callNext(owner,src,dir,spread,distance,penetration,bullet,damage,range,attacker,pistol,seed);
}
void fireBullets(IReGameHook_CBaseEntity_FireBullets *chain,CBaseEntity *owner,ULONG shots,
                 Vector &src,Vector &dir,Vector &spread,float distance,int bullet,int tracer,
                 int damage,entvars_t *attacker) {
    const FireScope fire(owner,attacker,src,dir,distance);
    chain->callNext(owner,shots,src,dir,spread,distance,bullet,tracer,damage,attacker);
}
void fireBuckshots(IReGameHook_CBaseEntity_FireBuckshots *chain,CBaseEntity *owner,ULONG shots,
                   Vector &src,Vector &dir,Vector &spread,float distance,int tracer,
                   int damage,entvars_t *attacker) {
    const FireScope fire(owner,attacker,src,dir,distance);
    chain->callNext(owner,shots,src,dir,spread,distance,tracer,damage,attacker);
}
bool pathOK(const std::string &s) {
    if (s.size()<12 || s.size()>127 || s.compare(0,7,"models/") ||
        s.compare(s.size()-4,4,".mdl")) return false;
    const auto path=s.substr(7,s.size()-11);
    return !path.empty() && path.front()!='/' && path.back()!='/' &&
        path.find("//")==std::string::npos &&
        path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-/")==std::string::npos;
}
template<size_t N> std::string mdlPath(const char (&path)[N]) {
    const auto *end=static_cast<const char *>(std::memchr(path,'\0',N));
    return end ? std::string(path,end) : std::string{};
}
Bytes load(const std::string &name) {
    if (!pathOK(name)) return {};
    int count=0;
    auto f=g_engfuncs.pfnLoadFileForMe;
    // GoldSrc takes a mutable filename buffer.
    std::string copy=name;
    unsigned char *p=f(copy.data(),&count);
    struct Release { unsigned char *p; ~Release() { if (p) g_engfuncs.pfnFreeFile(p); } } guard{p};
    if (!p || count<=0 || size_t(count)>MaxModelFile) return {};
    return Bytes(p,p+count);
}
const Model *model(int index) {
    if (index<=0 || index>=Models) return nullptr;
    auto &entry=models[index];
    if (entry.tried) return entry.model.get();
    entry.tried=true;
    const auto *engineModel=world->GetModel(index);
    if (!engineModel || engineModel->type!=mod_studio) return nullptr;
    try {
        auto candidate=std::make_unique<Model>();
        if (!candidate->parse(load(mdlPath(engineModel->name)))) { ++stats.badmodel; return nullptr; }
        size_t bytes=candidate->data[0].size();
        for (size_t i=1; i<candidate->groups.size(); ++i) {
            Bytes group=load(mdlPath(candidate->groups[i].name));
            studioseqhdr_t hdr{};
            if (read(group,0,hdr) && hdr.id==0x51534449 && hdr.version==10 &&
                hdr.length>=0 && size_t(hdr.length)==group.size()) {
                bytes+=group.size();
                if (bytes>MaxCache-modelBytes) { ++stats.badmodel; return nullptr; }
                candidate->data[i]=std::move(group);
            }
        }
        if (bytes>MaxCache-modelBytes) { ++stats.badmodel; return nullptr; }
        if (candidate->groups.size()>1) candidate->finalizeBounds();
        modelBytes+=bytes;
        entry.model=std::move(candidate);
        ++stats.models;
        return entry.model.get();
    } catch (const std::exception &) {
        ++stats.badmodel;
        return nullptr;
    }
}
void gait(Pose &p,sparta_pose::GaitState &g,const Model *m,const Vec &origin,double t,bool reset) {
    const bool hasSeq=m && p.gait>0 && p.gait<int(m->seq.size());
    const int numframes=hasSeq ? m->seq[size_t(p.gait)].numframes : 0;
    const float fps=hasSeq ? m->seq[size_t(p.gait)].fps : 0.0f;
    const float linear=hasSeq ? m->seq[size_t(p.gait)].linearmovement[0] : 0.0f;
    const float pos[3]={origin[0],origin[1],origin[2]};
    sparta_pose::stepGait(g,t,pos,p.angles[1],p.framerate,numframes,fps,linear,reset,p.gait,p.hull);
    p.gaitYaw=g.gaitYaw;
    p.yawModifier=g.yawModifier;
    p.gaitFrame=hasSeq ? g.gaitFrame : 0.0f;
    p.hasGaitYaw=g.initialized;
    p.hasGaitFrame=hasSeq && g.initialized;
}
Pose current(const edict_t *e,int id,const Model *m) {
    Pose p;
    p.model=e->v.modelindex; p.sequence=e->v.sequence; p.gait=e->v.gaitsequence;
    p.frame=e->v.frame; p.framerate=e->v.framerate;
    p.hull=(e->v.flags&FL_DUCKING)!=0;
    for (int i=0; i<3; ++i) p.angles[i]=e->v.angles[i];
    std::copy_n(e->v.controller,4,p.controllers);
    std::copy_n(e->v.blending,2,p.blends);
    p.hasSkipShield=true;
    p.skipShield=e->v.gamestate==1;
    if (liveUser[id]==g_engfuncs.pfnGetPlayerUserId(const_cast<edict_t *>(e)) &&
        liveModel[id]==p.model && liveAlive[id] && !(e->v.effects&EF_NOINTERP) &&
        !teleported(xyz(e->v.origin),liveOrigins[id])) {
        const auto &g=liveGait[id];
        const bool hasSeq=m && p.gait>0 && p.gait<int(m->seq.size());
        p.gaitYaw=g.gaitYaw;
        p.gaitFrame=hasSeq && !(p.gait==6 && g.lastGaitSeq!=6) ? g.gaitFrame : 0.0f;
        p.hasGaitYaw=g.initialized;
        p.hasGaitFrame=hasSeq && g.initialized;
    }
    return p;
}

int packet(IRehldsHook_SV_CreatePacketEntities *chain,sv_delta_s type,IGameClient *client,
           packet_entities_s *packetState,sizebuf_t *message) {
    const int result=chain->callNext(type,client,packetState,message);
    if (!running() || !rewindOn() || !client || !client->IsActive() ||
        client->IsFakeClient() || client->IsProxy() || !message || (message->flags&SIZEBUF_OVERFLOWED) ||
        !packetState || !packetState->entities || packetState->num_entities<0 ||
        packetState->num_entities>256 || !result) return result;
    const int index=client->GetId();
    if (index<0 || index>=Clients) return result;
    auto &obs=observer(index);
    const int uid=client->GetUserID();
    if (uid<=0) return result;
    if (obs.userid!=uid) {
        obs.userid=uid;
        obs.head=obs.count=0;
        std::fill_n(obs.lastUser,Clients,0);
        std::fill_n(obs.lastModel,Clients,0);
        std::fill_n(obs.lastAlive,Clients,false);
    }
    auto &frame=obs.frames[obs.head%History];
    frame.time=funcs->GetRealTime();
    frame.state.fill({});
    bool seen[Clients]{};
    for (int n=0; n<packetState->num_entities; ++n) {
        const auto &s=packetState->entities[n];
        const int k=s.number-1;
        if (k<0 || k>=gpGlobals->maxClients || k>=Clients || k==index || s.spectator) continue;
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(k+1);
        auto &d=frame.state[k];
        d.present=true;
        d.origin=xyz(s.origin);
        d.noInterp=(s.effects&EF_NOINTERP)!=0;
        if (!player(target) || s.health<=0) {
            d.alive=false;
            obs.gait[k]={};
            obs.lastAlive[k]=false;
            continue;
        }
        seen[k]=true;
        d.userid=g_engfuncs.pfnGetPlayerUserId(target);
        d.alive=true;
        auto &p=d.pose;
        p.model=s.modelindex; p.sequence=s.sequence; p.gait=s.gaitsequence;
        p.frame=s.frame; p.framerate=s.framerate; p.hull=s.usehull;
        for (int i=0; i<3; ++i) p.angles[i]=s.angles[i];
        std::copy_n(s.controller,4,p.controllers);
        std::copy_n(s.blending,2,p.blends);
        p.hasSkipShield=true;
        p.skipShield=target->v.gamestate==1;
        const bool jumped=obs.lastAlive[k] && teleported(d.origin,obs.lastOrigin[k]);
        const bool reset=obs.lastUser[k]!=d.userid || obs.lastModel[k]!=p.model ||
            !obs.lastAlive[k] || d.noInterp || jumped;
        if (reset) obs.gait[k]={};
        gait(p,obs.gait[k],model(p.model),d.origin,frame.time,reset);
        obs.lastUser[k]=d.userid; obs.lastModel[k]=p.model;
        obs.lastOrigin[k]=d.origin; obs.lastAlive[k]=true;
    }
    for (int k=0; k<Clients; ++k) if (!seen[k]) obs.lastAlive[k]=false;
    ++obs.head;
    if (obs.count<History) ++obs.count;
    ++stats.packets;
    return result;
}

bool compatible(const Sample &s,int uid,int index) {
    return s.alive && s.userid==uid && s.pose.model==index && finite(s.origin);
}
bool historical(IGameClient *shooter,int id,int uid,int index,const Model *m,const Vec &origin,Pair &pair) {
    if (!shooter || !rewindOn() || !unlag || unlag->value==0 || shooter->IsFakeClient() ||
        !shooter->IsClientLagCompensation() || !shooter->IsClientPredictingWeapons()) return false;
    const int i=shooter->GetId();
    if (i<0 || i>=Clients) return false;
    const auto &obs=observer(i);
    if (obs.userid!=shooter->GetUserID() || obs.count<1 || !shooter->GetLastCmd()) return false;
    const double now=funcs->GetRealTime();
    const double limit=maxunlag && maxunlag->value>0 ? std::min(1.5,double(maxunlag->value)) : 1.5;
    const double latency=std::clamp(double(shooter->GetLatency()),0.0,limit);
    const double lerpTime=std::max(std::clamp(shooter->GetLastCmd()->lerp_msec/1000.0,0.0,0.1),
                                  shooter->GetNextMessageIntervalTime());
    const double wanted=std::min(now,now-latency-lerpTime+(unlagpush ? unlagpush->value : 0));
    if (!std::isfinite(wanted)) return false;

    // Locate the primary packet at or just before wanted (matches ReHLDS SV_SetupMove 1.0s window).
    unsigned d0=obs.count;
    for (unsigned d=0; d<obs.count; ++d) {
        const auto &f=obs.frames[(obs.head-1-d)%History];
        if (f.time<=wanted) { d0=d; break; }
    }
    if (d0>=obs.count) return false;
    const auto &primary=obs.frames[(obs.head-1-d0)%History];
    if (primary.time<=0 || wanted-primary.time>1.0 || !compatible(primary.state[id],uid,index))
        return false;

    // Exact ReHLDS SV_SetupMove deadflag check across intermediate packets [0..depth]:
    // if target died, had EF_NOINTERP, or teleported (>64u/axis) between now and targettime,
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
    if (blockedByDeadflag(d0)) { ++stats.rejected; return false; }

    // Search adjacent brackets around d0 and lock onto ReHLDS's exact rewound origin by segment
    // projection so sub-tick clock skew between packet() and client->frames[].senttime never causes
    // false rejections on fast-strafing targets.
    const unsigned minD=d0>1 ? d0-1 : 1;
    const unsigned maxD=d0==0 ? 0 : std::min(obs.count-1,d0+2);
    bool foundPair=false;
    unsigned bestD=0;
    float bestFrac=0.0f;
    double bestScore=1e30;
    bool hadCandidate=false;
    for (unsigned d=minD; d<=maxD && d<obs.count; ++d) {
        const auto &f=obs.frames[(obs.head-1-d)%History];
        const auto &newer=obs.frames[(obs.head-d)%History];
        if (f.time<=0 || newer.time<=f.time || (newer.time-f.time)>1.0 || std::fabs(wanted-f.time)>1.0)
            continue;
        const auto &a=f.state[id], &b=newer.state[id];
        if (!compatible(a,uid,index) || !compatible(b,uid,index)) continue;
        hadCandidate=true;
        if (d>d0 && blockedByDeadflag(d)) continue;
        const float tTime=std::clamp(float((wanted-f.time)/(newer.time-f.time)),0.0f,1.0f);
        float tUse=tTime;
        const Vec ab=sub(b.origin,a.origin);
        const float abSq=dot(ab,ab);
        if (abSq>0.25f) {
            const float tProj=std::clamp(dot(sub(origin,a.origin),ab)/abSq,0.0f,1.0f);
            const double tProjTime=f.time+(newer.time-f.time)*double(tProj);
            if (std::fabs(tProjTime-wanted)<=0.15) tUse=tProj;
        }
        const auto delta=sub(lerp(a.origin,b.origin,tUse),origin);
        const float errSq=dot(delta,delta);
        if (errSq>4.0f) continue;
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
        if (hadCandidate || d0>0) ++stats.rejected;
        return false;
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
            if (dot(pair.travel,pair.travel)>0.0f && pair.older.hasGaitFrame) ++stats.motionPairs;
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
        ++stats.singlePkt;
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
    ++stats.historical;
    return true;
}

void updateTraceGlobals(const TraceResult &tr) {
    gpGlobals->trace_allsolid=float(tr.fAllSolid);
    gpGlobals->trace_startsolid=float(tr.fStartSolid);
    gpGlobals->trace_inopen=float(tr.fInOpen);
    gpGlobals->trace_inwater=float(tr.fInWater);
    gpGlobals->trace_fraction=tr.flFraction;
    gpGlobals->trace_plane_dist=tr.flPlaneDist;
    gpGlobals->trace_ent=tr.pHit;
    gpGlobals->trace_hitgroup=tr.iHitgroup;
    for (int i=0; i<3; ++i) {
        gpGlobals->trace_endpos[i]=tr.vecEndPos[i];
        gpGlobals->trace_plane_normal[i]=tr.vecPlaneNormal[i];
    }
}
bool matchesTraceGlobals(const TraceResult &tr) {
    return tr.fAllSolid==gpGlobals->trace_allsolid && tr.fStartSolid==gpGlobals->trace_startsolid &&
        tr.fInOpen==gpGlobals->trace_inopen && tr.fInWater==gpGlobals->trace_inwater &&
        tr.flFraction==gpGlobals->trace_fraction && tr.flPlaneDist==gpGlobals->trace_plane_dist &&
        tr.pHit==gpGlobals->trace_ent && tr.iHitgroup==gpGlobals->trace_hitgroup &&
        xyz(tr.vecEndPos)==xyz(gpGlobals->trace_endpos) &&
        xyz(tr.vecPlaneNormal)==xyz(gpGlobals->trace_plane_normal);
}

bool matchesNativeWeaponTrace(const float *a,const float *b,int flags,const Scope &scope,
                              const TraceResult &result) {
    if (!allowNativeSupercede() || (scope.flags&FTRACE_SIMPLEBOX) ||
        (flags!=0 && flags!=IgnoreGlass) || !finite(xyz(a)) || !finite(xyz(b)) ||
        !matchesTraceGlobals(result)) return false;
    const bool bulletWeapon=(scope.flags&BulletTrace) && fireContext && fireContext->owner==scope.shooter;
    // Guard against AMXX Fun leaving FTRACE_KNIFE sticky across UpdateStatusBar (2048u):
    // real CS 1.6 knife traces (Swing=48u, Stab=32u, FindHullIntersection<=60u) never exceed 96u.
    const Vec diff=sub(xyz(b),xyz(a));
    const float lenSq=dot(diff,diff);
    const bool knifeWeapon=(scope.flags&KnifeTrace) && !(scope.flags&BulletTrace) &&
        player(scope.shooter) && std::isfinite(lenSq) && lenSq>0.00001f && lenSq<=96.0f*96.0f;
    if (!bulletWeapon && !knifeWeapon) return false;
    // Fun can call the real engine and still return MRES_SUPERCEDE. Its
    // hit-zone veto changes the output fraction without changing the globals.
    const int savedFlags=gpGlobals->trace_flags;
    TraceResult engine{};
    checkingNativeTrace=true;
    gpGlobals->trace_flags=scope.flags;
    g_engfuncs.pfnTraceLine(a,b,flags,scope.shooter,&engine);
    const bool identical=matchesTraceGlobals(result) && matchesTraceGlobals(engine);
    updateTraceGlobals(result);
    gpGlobals->trace_flags=savedFlags;
    checkingNativeTrace=false;
    return identical;
}
int shouldCollide(edict_t *other,edict_t *shooter) {
    if (filter.shooter && filter.shooter==shooter) {
        const int id=slot(other);
        if (id>=0 && (filter.bits&(uint32_t(1)<<id))) {
            filter.hit=true;
            ++stats.gate;
            RETURN_META_VALUE(MRES_SUPERCEDE,FALSE);
        }
    }
    RETURN_META_VALUE(MRES_IGNORED,TRUE);
}

bool mayContact(edict_t *shooter,edict_t *target,int flags,int traceFlags) {
    // GoldSrc SV_ClipToLinks applies groupinfo only when BOTH entities have non-zero groupinfo.
    if (target==shooter || !player(target) || (target->v.groupinfo && shooter->v.groupinfo) ||
        target->v.owner==shooter || shooter->v.owner==target ||
        ((flags&IgnoreGlass) && target->v.rendermode!=kRenderNormal && !(target->v.flags&FL_WORLDBRUSH)))
        return false;
    if (!collisions || !collisions->pfnShouldCollide) return true;
    const int saved=gpGlobals->trace_flags;
    // TraceLine clears this before post hooks. Preserve its original purpose
    // while asking other collision handlers (including bot movement rules).
    gpGlobals->trace_flags=traceFlags;
    const bool result=collisions->pfnShouldCollide(target,shooter)!=0;
    gpGlobals->trace_flags=saved;
    return result;
}

void correct(const float *a,const float *b,int flags,int hull,const Scope &scope,TraceResult &native) {
    if (flags!=0 && flags!=IgnoreGlass) { ++stats.passed; return; }
    if (hull>=0 && (hull!=head_hull || !(scope.flags&KnifeTrace))) { ++stats.passed; return; }
    if (gpGlobals->trace_flags&FTRACE_SIMPLEBOX || !player(scope.shooter) || !clienttrace ||
        clienttrace->value<=0 || (scope.flags&FTRACE_SIMPLEBOX)) { ++stats.passed; return; }
    const bool ray=hull<0;
    const Vec start=xyz(a),end=xyz(b),diff=sub(end,start);
    const float length=dot(diff,diff);
    if (!finite(start) || !finite(end) || !std::isfinite(length) || length<0.00001f ||
        !std::isfinite(native.flFraction) || native.flFraction<0 || native.flFraction>1) return;
    if (ray && (scope.flags&KnifeTrace) && !(scope.flags&BulletTrace) && length>96.0f*96.0f) {
        ++stats.passed;
        return;
    }
    const float rayHalf=std::clamp(clienttrace->value*0.5f,0.0f,16.0f);
    const Vec ext=ray ? Vec{rayHalf,rayHalf,rayHalf} : Vec{16,16,18};
    const float hullPad=ray ? (ext[0]+ext[1]+ext[2]) : std::sqrt(dot(ext,ext));
    auto *host=funcs->GetHostClient();
    if (!host || host->GetEdict()!=scope.shooter) host=nullptr;
    const int hostId=host ? host->GetId() : -1;
    const int hostSlot=host ? (hostId+1) : 0;
    const int hostUid=host ? host->GetUserID() : 0;
    const unsigned hostObsHead=(hostId>=0 && hostId<Clients) ? observer(hostId).head : 0;
    const bool rewind=rewindOn();
    const double serverTime=gpGlobals->time;
    uint32_t validated=0;
    Hit best;
    edict_t *targetHit=nullptr;
    for (int i=0; i<gpGlobals->maxClients && i<Clients; ++i) {
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!mayContact(scope.shooter,target,flags,scope.flags)) continue;
        const auto *m=model(target->v.modelindex);
        if (!m) { ++stats.invalid; continue; }
        const auto origin=xyz(target->v.origin);
        const float radius=m->radius+hullPad+2.0f;
        const float pos=std::clamp(dot(sub(origin,start),diff)/length,0.0f,1.0f);
        const Vec d=sub(origin,lerp(start,end,pos));
        if (target!=native.pHit && dot(d,d)>radius*radius) { ++stats.coarseRej; continue; }

        const int targetUid=g_engfuncs.pfnGetPlayerUserId(target);
        const int targetHull=(target->v.flags&FL_DUCKING)!=0;
        const bool skipShield=target->v.gamestate==1;
        const Vec targetAngles=xyz(target->v.angles);
        const uint32_t ctrl=(uint32_t(target->v.controller[0])) |
                            (uint32_t(target->v.controller[1])<<8) |
                            (uint32_t(target->v.controller[2])<<16) |
                            (uint32_t(target->v.controller[3])<<24);
        const uint16_t blend=uint16_t(target->v.blending[0]) | (uint16_t(target->v.blending[1])<<8);

        auto &cache=geomCache[i];
        const bool hitCache=cache.valid && cache.serverTime==serverTime && cache.tick==liveTick &&
            cache.hostSlot==hostSlot && cache.hostUserid==hostUid && cache.obsHead==hostObsHead &&
            cache.rewind==rewind && cache.targetUserid==targetUid &&
            cache.modelIndex==target->v.modelindex && cache.origin==origin &&
            cache.sequence==target->v.sequence && cache.gait==target->v.gaitsequence &&
            cache.frame==target->v.frame && cache.angles==targetAngles &&
            cache.hull==targetHull && cache.skipShield==skipShield &&
            cache.ctrl==ctrl && cache.blend==blend;

        if (hitCache) {
            ++stats.cacheHits;
            if (cache.wasHistorical) ++stats.historical;
        } else {
            Pair pair{};
            const bool hist=historical(host,i,targetUid,target->v.modelindex,m,origin,pair);
            if (!hist) pair.older=pair.newer=current(target,i,m);
            const auto t0=std::chrono::steady_clock::now();
            Geometry built;
            const bool ok=geometry(*m,pair,origin,built);
            const auto t1=std::chrono::steady_clock::now();
            if (!ok) { cache.valid=false; ++stats.invalid; continue; }
            ++stats.builds;
            stats.buildUs+=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(t1-t0).count());
            cache.valid=true;
            cache.serverTime=serverTime;
            cache.tick=liveTick;
            cache.hostSlot=hostSlot;
            cache.hostUserid=hostUid;
            cache.obsHead=hostObsHead;
            cache.rewind=rewind;
            cache.targetUserid=targetUid;
            cache.modelIndex=target->v.modelindex;
            cache.origin=origin;
            cache.sequence=target->v.sequence;
            cache.gait=target->v.gaitsequence;
            cache.frame=target->v.frame;
            cache.angles=targetAngles;
            cache.hull=targetHull;
            cache.skipShield=skipShield;
            cache.ctrl=ctrl;
            cache.blend=blend;
            cache.wasHistorical=hist;
            cache.geom=built;
        }

        validated|=uint32_t(1)<<i;
        bool aabbRej=false;
        const bool hitNow=ray ? trace(*m,cache.geom,start,end,ext,best,&aabbRej)
                              : traceHull(*m,cache.geom,start,end,ext,best,&aabbRej);
        if (aabbRej) ++stats.aabbRej;
        if (hitNow) targetHit=target;
    }
    const int old=slot(native.pHit);
    TraceResult background=native;
    const bool closerHit=targetHit && !native.fAllSolid && !native.fStartSolid && best.fraction<native.flFraction;
    if (old>=0 && (validated&(uint32_t(1)<<old))) {
        if (targetHit==native.pHit && best.group==native.iHitgroup &&
            std::fabs(best.fraction-native.flFraction)*std::sqrt(length)<TraceEpsilon) return;
        if (closerHit) {
            // Segment [0, native.flFraction) was already verified free of world/other entities by native trace.
            ++stats.retraceSkip;
        } else {
            ++stats.retry;
            filter={scope.shooter,validated,false};
            const int savedFlags=gpGlobals->trace_flags;
            gpGlobals->trace_flags=scope.flags;
            if (ray) g_engfuncs.pfnTraceLine(a,b,flags,scope.shooter,&background);
            else g_engfuncs.pfnTraceHull(a,b,flags,hull,scope.shooter,&background);
            gpGlobals->trace_flags=savedFlags;
            const bool hit=filter.hit;
            filter={};
            const int fallback=slot(background.pHit);
            if (!hit || (fallback>=0 && (validated&(uint32_t(1)<<fallback)))) {
                if (ray) updateTraceGlobals(native);
                ++stats.stop;
                return;
            }
        }
    } else if (native.fAllSolid || native.fStartSolid) {
        return;
    }
    if (targetHit && best.fraction<background.flFraction && !background.fAllSolid && !background.fStartSolid) {
        const Vec point=lerp(start,end,best.fraction);
        background.pHit=targetHit;
        background.flFraction=best.fraction;
        background.iHitgroup=best.group;
        background.fStartSolid=best.start;
        background.fAllSolid=best.start && best.end;
        background.flPlaneDist=dot(best.normal,point);
        for (int i=0; i<3; ++i) {
            background.vecEndPos[i]=point[i];
            background.vecPlaneNormal[i]=best.normal[i];
        }
    } else if (old<0 || !(validated&(uint32_t(1)<<old))) return;
    ++stats.changed;
    native=background;
    if (ray) updateTraceGlobals(native);
}

void begin(const float *a,const float *b,int mode,int hull,edict_t *e,TraceResult *out) {
    if (filter.shooter || checkingNativeTrace) return;
    if (depth==traces.size()) { ++overflowDepth; return; }
    int flags=gpGlobals->trace_flags;
    if (!flags && hull<0 && mode==0 && a && b && fireContext && e==fireContext->owner) {
        const Vec relative=sub(xyz(a),fireContext->source), ray=sub(xyz(b),xyz(a));
        const float length=dot(ray,ray), nominal=fireContext->distance;
        // Accept only the muzzle-to-range trace, not the helper rays a plugin
        // may run inside FireBullets3 or the later penetration rays.
        if (dot(relative,relative)<0.001f && length>=nominal*nominal*0.81f &&
            length<=nominal*nominal*1.21f && dot(ray,fireContext->direction)>=nominal*0.90f) {
            flags=BulletTrace;
            ++stats.fallback;
        }
    }
    traces[depth++]={out,e,flags};
}
void finish(const float *a,const float *b,int flags,int hull,edict_t *e,TraceResult *out) {
    if (filter.shooter || checkingNativeTrace) return;
    if (overflowDepth) { --overflowDepth; return; }
    if (!depth || traces[depth-1].out!=out) return;
    const auto scope=traces[--depth];
    if (!running() || !out || !a || !b || e!=scope.shooter ||
        !(scope.flags&(BulletTrace|KnifeTrace))) return;
    const auto metaResult=META_RESULT_STATUS;
    const bool superceded=metaResult==MRES_SUPERCEDE;
    if (metaResult>=MRES_OVERRIDE) {
        if (!superceded || hull>=0 || !matchesNativeWeaponTrace(a,b,flags,scope,*out)) {
            ++stats.overridden;
            return;
        }
        ++stats.nativeSupercede;
    }
    if (hull<0) ++stats.line; else ++stats.hull;
    const auto changed=stats.changed;
    correct(a,b,flags,hull,scope,*out);
    if (superceded && stats.changed!=changed) ++stats.nativeSupercedeChanged;
}
void linePre(const float *a,const float *b,int f,edict_t *e,TraceResult *out) {
    begin(a,b,f,-1,e,out); RETURN_META(MRES_IGNORED);
}
void hullPre(const float *a,const float *b,int f,int h,edict_t *e,TraceResult *out) {
    begin(a,b,f,h,e,out); RETURN_META(MRES_IGNORED);
}
void linePost(const float *a,const float *b,int f,edict_t *e,TraceResult *out) {
    finish(a,b,f,-1,e,out); RETURN_META(MRES_IGNORED);
}
void hullPost(const float *a,const float *b,int f,int h,edict_t *e,TraceResult *out) {
    finish(a,b,f,h,e,out); RETURN_META(MRES_IGNORED);
}
void frame() {
    ++liveTick;
    if (running()) for (int i=0; i<gpGlobals->maxClients && i<Clients; ++i) {
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!player(target)) { liveAlive[i]=false; continue; }
        const auto *m=model(target->v.modelindex);
        if (!m) { liveAlive[i]=false; continue; }
        const int uid=g_engfuncs.pfnGetPlayerUserId(target);
        auto p=current(target,i,m);
        const auto origin=xyz(target->v.origin);
        const bool noInterp=(target->v.effects&EF_NOINTERP)!=0;
        const bool reset=!liveAlive[i] || uid!=liveUser[i] || p.model!=liveModel[i] ||
            noInterp || teleported(origin,liveOrigins[i]);
        if (reset) liveGait[i]={};
        gait(p,liveGait[i],m,origin,gpGlobals->time,reset);
        liveUser[i]=uid; liveModel[i]=p.model; liveOrigins[i]=origin; liveAlive[i]=true;
    }
    RETURN_META(MRES_IGNORED);
}
void activate(edict_t *,int,int) {
    active=true;
    GET_HOOK_TABLES(PLID,nullptr,nullptr,&collisions);
    unlag=g_engfuncs.pfnCVarGetPointer("sv_unlag");
    maxunlag=g_engfuncs.pfnCVarGetPointer("sv_maxunlag");
    unlagpush=g_engfuncs.pfnCVarGetPointer("sv_unlagpush");
    clienttrace=g_engfuncs.pfnCVarGetPointer("sv_clienttrace");
    unified=g_engfuncs.pfnCVarGetPointer("sv_sparta_hitbox_rewind");
    legacy=g_engfuncs.pfnCVarGetPointer("sparta_hitboxes_mode");
    RETURN_META(MRES_IGNORED);
}
void deactivate() {
    active=false;
    for (auto &entry:models) entry={};
    if (observersPtr) for (auto &o:*observersPtr) {
        o.userid=0; o.head=o.count=0;
        std::fill_n(o.lastUser,Clients,0);
        std::fill_n(o.lastModel,Clients,0);
        std::fill_n(o.lastAlive,Clients,false);
    }
    for (auto &c:geomCache) c.valid=false;
    std::fill_n(liveAlive,Clients,false);
    liveTick=0; modelBytes=0; stats={}; depth=0; overflowDepth=0; filter={};
    RETURN_META(MRES_IGNORED);
}
void status() {
    if (g_engfuncs.pfnCmd_Argc()>=2 && std::strcmp(g_engfuncs.pfnCmd_Argv(1),"reset")==0) {
        stats={};
        g_engfuncs.pfnServerPrint("[SPARTA Hitboxes MM] counters reset\n");
        return;
    }
    const double avgUs=stats.builds ? double(stats.buildUs)/double(stats.builds) : 0.0;
    char msg[768]{};
    std::snprintf(msg,sizeof(msg),
        "[SPARTA Hitboxes MM] %s active=%d rewind=%d lines=%u hulls=%u changed=%u "
        "invalid=%u pass=%u retrace=%u gate=%u gate_fail=%u packets=%u historical=%u "
        "rejected=%u models=%u bad_models=%u shots=%u fallback=%u overridden=%u game_api=%d "
        "native_supercede=%d verified_supercede=%u changed_supercede=%u "
        "single_pkt=%u coarse_rej=%u aabb_rej=%u cache_hits=%u retrace_skip=%u "
        "builds=%u avg_build_us=%.2f motion_pairs=%u\n",
        Plugin_info.version,int(running()),int(rewindOn()),stats.line,stats.hull,stats.changed,
        stats.invalid,stats.passed,stats.retry,stats.gate,stats.stop,stats.packets,stats.historical,
        stats.rejected,stats.models,stats.badmodel,stats.shots,stats.fallback,stats.overridden,int(gameHooks!=nullptr),
        int(allowNativeSupercede()),stats.nativeSupercede,stats.nativeSupercedeChanged,
        stats.singlePkt,stats.coarseRej,stats.aabbRej,stats.cacheHits,stats.retraceSkip,
        stats.builds,avgUs,stats.motionPairs);
    g_engfuncs.pfnServerPrint(msg);
}

IRehldsApi *getApi() {
    CreateInterfaceFn factory=nullptr;
#ifdef _WIN32
    const auto engine=GetModuleHandleA("swds.dll");
    if (engine) factory=reinterpret_cast<CreateInterfaceFn>(GetProcAddress(engine,"CreateInterface"));
#else
    dl_iterate_phdr([](dl_phdr_info *info,size_t,void *out) {
        if (!info->dlpi_name || !*info->dlpi_name) return 0;
        const char *name=std::strrchr(info->dlpi_name,'/');
        name=name ? name+1 : info->dlpi_name;
        if (std::strcmp(name,"engine_i486.so") && std::strcmp(name,"engine_i686.so")) return 0;
        if (void *h=dlopen(info->dlpi_name,RTLD_NOW|RTLD_NOLOAD)) {
            *static_cast<CreateInterfaceFn *>(out)=reinterpret_cast<CreateInterfaceFn>(dlsym(h,"CreateInterface"));
            dlclose(h);
        }
        return 1;
    },&factory);
#endif
    auto *found=factory ? reinterpret_cast<IRehldsApi *>(factory(VREHLDS_HLDS_API_VERSION,nullptr)) : nullptr;
    return found && found->GetMajorVersion()==REHLDS_API_VERSION_MAJOR &&
        found->GetMinorVersion()>=REHLDS_API_VERSION_MINOR ? found : nullptr;
}
IReGameHookchains *getGameHooks(gamedll_funcs_t *dll) {
    const char *path=GET_GAME_INFO(PLID,GINFO_REALDLL_FULLPATH);
    if (!path || !*path) return nullptr;
    CreateInterfaceFn factory=nullptr;
#ifdef _WIN32
    HMODULE handle=GetModuleHandleA(path);
    if (!handle && dll && dll->dllapi_table)
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<const char *>(dll->dllapi_table->pfnSpawn),&handle);
    if (handle) factory=reinterpret_cast<CreateInterfaceFn>(GetProcAddress(handle,"CreateInterface"));
#else
    (void)dll;
    if (void *handle=dlopen(path,RTLD_NOW|RTLD_NOLOAD)) {
        factory=reinterpret_cast<CreateInterfaceFn>(dlsym(handle,"CreateInterface"));
        dlclose(handle);
    }
#endif
    auto *game=factory ? reinterpret_cast<IReGameApi *>(factory(VRE_GAMEDLL_API_VERSION,nullptr)) : nullptr;
    return game && game->GetMajorVersion()==REGAMEDLL_API_VERSION_MAJOR && game->GetMinorVersion()>=24 ?
        game->GetHookchains() : nullptr;
}
int dllTable(DLL_FUNCTIONS *t,int *v) {
    if (!t || !v || *v!=INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnServerDeactivate=deactivate; return TRUE;
}
int dllPost(DLL_FUNCTIONS *t,int *v) {
    if (!t || !v || *v!=INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnServerActivate=activate; t->pfnStartFrame=frame; return TRUE;
}
int newTable(NEW_DLL_FUNCTIONS *t,int *v) {
    if (!t || !v || *v!=NEW_DLL_FUNCTIONS_VERSION) return FALSE;
    *t={}; t->pfnShouldCollide=shouldCollide; return TRUE;
}
int engineTable(enginefuncs_t *t,int *v) {
    if (!t || !v || *v!=ENGINE_INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnTraceLine=linePre; t->pfnTraceHull=hullPre; return TRUE;
}
int enginePost(enginefuncs_t *t,int *v) {
    if (!t || !v || *v!=ENGINE_INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnTraceLine=linePost; t->pfnTraceHull=hullPost; return TRUE;
}
} // namespace

C_DLLEXPORT void WINAPI GiveFnptrsToDll(enginefuncs_t *e,globalvars_t *g) {
    if (e) g_engfuncs=*e;
    gpGlobals=g;
}
C_DLLEXPORT int Meta_Query(char *version,plugin_info_t **info,mutil_funcs_t *util) {
    int major=0,minor=0;
    if (!version || !info || !util || std::sscanf(version,"%d:%d",&major,&minor)!=2 ||
        major!=5 || minor<13) return FALSE;
    *info=&Plugin_info;
    gpMetaUtilFuncs=util;
    return TRUE;
}
C_DLLEXPORT int Meta_Attach(PLUG_LOADTIME,META_FUNCTIONS *functions,meta_globals_t *globals,gamedll_funcs_t *dll) {
    if (!functions || !globals || !dll || !gpGlobals || !(api=getApi())) return FALSE;
    funcs=api->GetFuncs(); world=api->GetServerData();
    if (!funcs || !world) return FALSE;
    try { observersPtr=std::make_unique<std::array<Observer,Clients>>(); }
    catch (const std::exception &) { return FALSE; }
    gpMetaGlobals=globals;
    gpGamedllFuncs=dll;
    *functions={nullptr,nullptr,dllTable,dllPost,newTable,nullptr,engineTable,enginePost};
    g_engfuncs.pfnCVarRegister(&enabled);
    g_engfuncs.pfnCVarRegister(&rewindPose);
    g_engfuncs.pfnCVarRegister(&nativeSupercedeMode);
    enabledVar=g_engfuncs.pfnCVarGetPointer(enabled.name);
    rewindVar=g_engfuncs.pfnCVarGetPointer(rewindPose.name);
    nativeSupercedeVar=g_engfuncs.pfnCVarGetPointer(nativeSupercedeMode.name);
    g_engfuncs.pfnAddServerCommand("sparta_hb_status",status);
    api->GetHookchains()->SV_CreatePacketEntities()->registerHook(packet,HC_PRIORITY_LOW);
    gameHooks=getGameHooks(dll);
    if (gameHooks) {
        gameHooks->CBaseEntity_FireBullets3()->registerHook(fire3,HC_PRIORITY_LOW);
        gameHooks->CBaseEntity_FireBullets()->registerHook(fireBullets,HC_PRIORITY_LOW);
        gameHooks->CBaseEntity_FireBuckshots()->registerHook(fireBuckshots,HC_PRIORITY_LOW);
    }
    return TRUE;
}
C_DLLEXPORT int Meta_Detach(PLUG_LOADTIME,PL_UNLOAD_REASON) {
    // The engine holds registered cvars and command handlers for its lifetime.
    return FALSE;
}
