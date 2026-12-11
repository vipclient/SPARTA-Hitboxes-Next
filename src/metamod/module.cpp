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
plugin_info_t Plugin_info={META_INTERFACE_VERSION,"SPARTA Hitboxes MM","0.8.0-rc3",
    "2026-12-11","SPARTA","https://github.com/vipclient/SPARTA-Hitboxes-Next",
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
        nativeSupercede{}, nativeSupercedeChanged{};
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
    bool alive{};
};
struct Frame { double time{}; std::array<Sample,Clients> state; };
struct Observer {
    int userid{};
    unsigned head{}, count{};
    std::array<Frame,History> frames;
    sparta_pose::GaitState gait[Clients];
    int lastUser[Clients]{}, lastModel[Clients]{};
    bool lastAlive[Clients]{};
};
std::array<Observer,Clients> observers;
sparta_pose::GaitState liveGait[Clients];
Vec liveOrigins[Clients];
int liveUser[Clients]{}, liveModel[Clients]{};
bool liveAlive[Clients]{};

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
int slot(const edict_t *e) {
    if (!e || e->free) return -1;
    const int n=g_engfuncs.pfnIndexOfEdict(e)-1;
    return n>=0 && n<gpGlobals->maxClients && n<Clients ? n : -1;
}
bool player(const edict_t *e) {
    return e && !e->free && (e->v.flags&(FL_CLIENT|FL_FAKECLIENT)) &&
        !(e->v.flags&(FL_DORMANT|FL_PROXY)) && e->v.deadflag==DEAD_NO && e->v.health>0 &&
        e->v.solid==SOLID_SLIDEBOX;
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
    if (!m || p.gait<=0 || p.gait>=int(m->seq.size())) return;
    const auto &seq=m->seq[p.gait];
    const float pos[3]={origin[0],origin[1],origin[2]};
    sparta_pose::stepGait(g,t,pos,p.angles[1],p.framerate,seq.numframes,
                         seq.fps,seq.linearmovement[0],reset);
    p.gaitYaw=g.gaitYaw;
    p.gaitFrame=g.gaitFrame;
    p.hasGaitFrame=p.hasGaitYaw=g.initialized;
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
        liveModel[id]==p.model && liveAlive[id]) {
        const auto &g=liveGait[id];
        p.gaitYaw=g.gaitYaw; p.gaitFrame=g.gaitFrame;
        p.hasGaitFrame=p.hasGaitYaw=g.initialized && p.gait>0 && p.gait<int(m->seq.size());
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
    auto &obs=observers[index];
    const int uid=client->GetUserID();
    if (uid<=0) return result;
    if (obs.userid!=uid) {
        obs.userid=uid;
        obs.head=obs.count=0;
        std::fill_n(obs.lastUser,Clients,0);
    }
    auto &frame=obs.frames[obs.head%History];
    frame.time=funcs->GetRealTime();
    frame.state.fill({});
    for (int n=0; n<packetState->num_entities; ++n) {
        const auto &s=packetState->entities[n];
        const int k=s.number-1;
        if (k<0 || k>=gpGlobals->maxClients || k>=Clients || k==index) continue;
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(k+1);
        if (!player(target)) continue;
        auto &d=frame.state[k];
        d.origin=xyz(s.origin);
        d.userid=g_engfuncs.pfnGetPlayerUserId(target);
        d.alive=s.health>0;
        auto &p=d.pose;
        p.model=s.modelindex; p.sequence=s.sequence; p.gait=s.gaitsequence;
        p.frame=s.frame; p.framerate=s.framerate; p.hull=s.usehull;
        for (int i=0; i<3; ++i) p.angles[i]=s.angles[i];
        std::copy_n(s.controller,4,p.controllers);
        std::copy_n(s.blending,2,p.blends);
        p.hasSkipShield=true;
        p.skipShield=target->v.gamestate==1;
        const bool reset=obs.lastUser[k]!=d.userid || obs.lastModel[k]!=p.model ||
            !obs.lastAlive[k] || !d.alive;
        if (reset) obs.gait[k]={};
        if (d.alive) gait(p,obs.gait[k],model(p.model),d.origin,frame.time,reset);
        obs.lastUser[k]=d.userid; obs.lastModel[k]=p.model;
        obs.lastAlive[k]=d.alive;
    }
    ++obs.head;
    if (obs.count<History) ++obs.count;
    ++stats.packets;
    return result;
}

bool compatible(const Sample &s,int uid,int index) {
    return s.alive && s.userid==uid && s.pose.model==index && finite(s.origin);
}
bool historical(IGameClient *shooter,int id,int uid,int index,const Vec &origin,Pair &pair) {
    if (!shooter || !rewindOn() || !unlag || unlag->value==0 || shooter->IsFakeClient() ||
        !shooter->IsClientLagCompensation() || !shooter->IsClientPredictingWeapons()) return false;
    const int i=shooter->GetId();
    if (i<0 || i>=Clients) return false;
    const auto &obs=observers[i];
    if (obs.userid!=shooter->GetUserID() || obs.count<2 || !shooter->GetLastCmd()) return false;
    const double now=funcs->GetRealTime();
    const double limit=maxunlag && maxunlag->value>0 ? std::min(1.5,double(maxunlag->value)) : 1.5;
    const double latency=std::clamp(double(shooter->GetLatency()),0.0,limit);
    const double lerpTime=std::max(std::clamp(shooter->GetLastCmd()->lerp_msec/1000.0,0.0,0.1),
                                  shooter->GetNextMessageIntervalTime());
    const double wanted=std::min(now,now-latency-lerpTime+(unlagpush ? unlagpush->value : 0));
    if (!std::isfinite(wanted)) return false;
    const Frame *newer=nullptr;
    for (unsigned d=0; d<obs.count; ++d) {
        const auto &f=obs.frames[(obs.head-1-d)%History];
        if (f.time>wanted) { newer=&f; continue; }
        if (!newer || f.time<=0 || newer->time<=f.time || wanted-f.time>0.20) return false;
        const auto &a=f.state[id], &b=newer->state[id];
        if (!compatible(a,uid,index) || !compatible(b,uid,index)) { ++stats.rejected; return false; }
        const float t=float((wanted-f.time)/(newer->time-f.time));
        const auto delta=sub(lerp(a.origin,b.origin,t),origin);
        if (dot(delta,delta)>4.0f) { ++stats.rejected; return false; }
        pair.older=a.pose;
        pair.newer=b.pose;
        pair.fraction=t;
        pair.olderTime=f.time;
        pair.newerTime=newer->time;
        // Stop transition blending at model, player-life or hull changes.
        for (unsigned p=d+1; p<obs.count; ++p) {
            const auto &prev=obs.frames[(obs.head-1-p)%History];
            if (f.time-prev.time>sparta_pose::TransitionSeconds) break;
            const auto &sample=prev.state[id];
            if (!compatible(sample,uid,index) || sample.pose.hull!=a.pose.hull) break;
            if (sample.pose.sequence!=a.pose.sequence) {
                const auto &changed=obs.frames[(obs.head-p)%History];
                pair.previous=sample.pose;
                pair.previousWeight=sparta_pose::transitionWeight(wanted,changed.time);
                pair.previousElapsed=wanted-prev.time;
                break;
            }
        }
        ++stats.historical;
        return true;
    }
    return false;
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
    if (!allowNativeSupercede() || !fireContext || fireContext->owner!=scope.shooter ||
        !(scope.flags&BulletTrace) || (scope.flags&FTRACE_SIMPLEBOX) ||
        (flags!=0 && flags!=IgnoreGlass) || !finite(xyz(a)) || !finite(xyz(b)) ||
        !matchesTraceGlobals(result)) return false;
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
    if (target==shooter || !player(target) || target->v.groupinfo || shooter->v.groupinfo ||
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
    const float rayHalf=std::clamp(clienttrace->value*0.5f,0.0f,16.0f);
    const Vec ext=ray ? Vec{rayHalf,rayHalf,rayHalf} : Vec{16,16,18};
    auto *host=funcs->GetHostClient();
    if (!host || host->GetEdict()!=scope.shooter) host=nullptr;
    uint32_t validated=0;
    Hit best;
    edict_t *targetHit=nullptr;
    for (int i=0; i<gpGlobals->maxClients && i<Clients; ++i) {
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!mayContact(scope.shooter,target,flags,scope.flags)) continue;
        const auto *m=model(target->v.modelindex);
        if (!m) { ++stats.invalid; continue; }
        const auto origin=xyz(target->v.origin);
        const float radius=m->radius+30.0f;
        const float pos=std::clamp(dot(sub(origin,start),diff)/length,0.0f,1.0f);
        const Vec d=sub(origin,lerp(start,end,pos));
        if (target!=native.pHit && dot(d,d)>radius*radius) continue;
        Pair pair{};
        if (!historical(host,i,g_engfuncs.pfnGetPlayerUserId(target),target->v.modelindex,origin,pair)) {
            pair.older=pair.newer=current(target,i,m);
        }
        Geometry g;
        if (!geometry(*m,pair,origin,g)) { ++stats.invalid; continue; }
        validated|=uint32_t(1)<<i;
        if (ray ? trace(*m,g,start,end,ext,best) : traceHull(*m,g,start,end,ext,best)) targetHit=target;
    }
    const int old=slot(native.pHit);
    TraceResult background=native;
    if (old>=0 && (validated&(uint32_t(1)<<old))) {
        if (targetHit==native.pHit && best.group==native.iHitgroup &&
            std::fabs(best.fraction-native.flFraction)*std::sqrt(length)<TraceEpsilon) return;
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
    if (running()) for (int i=0; i<gpGlobals->maxClients && i<Clients; ++i) {
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!player(target)) { liveAlive[i]=false; continue; }
        const auto *m=model(target->v.modelindex);
        if (!m) { liveAlive[i]=false; continue; }
        const int uid=g_engfuncs.pfnGetPlayerUserId(target);
        auto p=current(target,i,m);
        const auto origin=xyz(target->v.origin);
        const auto delta=sub(origin,liveOrigins[i]);
        const bool reset=!liveAlive[i] || uid!=liveUser[i] || p.model!=liveModel[i] || dot(delta,delta)>128*128;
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
    for (auto &o:observers) { o.userid=0; o.head=o.count=0; }
    std::fill_n(liveAlive,Clients,false);
    modelBytes=0; stats={}; depth=0; overflowDepth=0; filter={};
    RETURN_META(MRES_IGNORED);
}
void status() {
    char msg[512]{};
    std::snprintf(msg,sizeof(msg),
        "[SPARTA Hitboxes MM] %s active=%d rewind=%d lines=%u hulls=%u changed=%u "
        "invalid=%u pass=%u retrace=%u gate=%u gate_fail=%u packets=%u historical=%u "
        "rejected=%u models=%u bad_models=%u shots=%u fallback=%u overridden=%u game_api=%d "
        "native_supercede=%d verified_supercede=%u changed_supercede=%u\n",
        Plugin_info.version,int(running()),int(rewindOn()),stats.line,stats.hull,stats.changed,
        stats.invalid,stats.passed,stats.retry,stats.gate,stats.stop,stats.packets,stats.historical,
        stats.rejected,stats.models,stats.badmodel,stats.shots,stats.fallback,stats.overridden,int(gameHooks!=nullptr),
        int(allowNativeSupercede()),stats.nativeSupercede,stats.nativeSupercedeChanged);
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
