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
#include "twin.hpp"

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
plugin_info_t Plugin_info={META_INTERFACE_VERSION,"SPARTA Hitboxes MM","0.8.0-rc12d-dev",
    "2026-12-14","SPARTA","https://github.com/vipclient/SPARTA-Hitboxes-Next",
    "SPARTA_HB",PT_STARTUP,PT_NEVER};

namespace {
using namespace sparta_mm;
constexpr int Models=512;
constexpr size_t MaxCache=128*1024*1024;
constexpr int BulletTrace=1<<16, KnifeTrace=1<<18; // ReGameDLL_CS common/const.h, REGAMEDLL_ADD.
constexpr int IgnoreGlass=0x100;

struct Counters {
    unsigned line{}, hull{}, changed{}, passed{}, invalid{}, retry{}, gate{}, stop{},
        packets{}, historical{}, rejected{}, models{}, badmodel{}, shots{}, fallback{}, overridden{},
        nativeSupercede{}, nativeSupercedeChanged{}, singlePkt{}, coarseRej{}, aabbRej{},
        cacheHits{}, retraceSkip{}, builds{}, motionPairs{}, engineLoads{}, fileLoads{},
        queries{}, modern{}, legacyYaw{}, cs16{}, unknown{}, foreignTrace{}, collisionVeto{};
    unsigned seen{};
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
cvar_t gaitMode={"sparta_hb_gait_mode","0",FCVAR_SERVER,0,nullptr};
cvar_t *enabledVar{}, *rewindVar{}, *nativeSupercedeVar{}, *gaitVar{};
cvar_t *unlag{}, *maxunlag{}, *unlagpush{}, *clienttrace{};
cvar_t *unified{}, *legacy{}, *hitboxFixer{};
bool active{};
size_t modelBytes{};
struct Cache { std::unique_ptr<Model> model; bool tried{}; };
std::array<Cache,Models> models;

std::unique_ptr<std::array<Observer,Clients>> observersPtr;
Observer &observer(int i) { return (*observersPtr)[size_t(i)]; }
std::unique_ptr<std::array<Twin,Clients>> twinsPtr;
Twin &twinOf(int i) { return (*twinsPtr)[size_t(i)]; }
std::array<ProfileQuery,Clients> profiles;
std::array<InterpolationQuery,Clients> interps;
Spawn spawns[Clients];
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
    unsigned obsHead{}, drawn{};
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
    bool noInterp{};
    std::array<unsigned char,4> ctrl{};
    std::array<unsigned char,2> blend{};
    bool wasHistorical{}, wasSeen{};
    Geometry geom;

    // Recheck the same pose after external collision hooks as on a cache lookup.
    bool matches(const entvars_t &v) const {
        return valid && modelIndex==v.modelindex && origin==xyz(v.origin) &&
            sequence==v.sequence && gait==v.gaitsequence && frame==v.frame &&
            angles==xyz(v.angles) && hull==int((v.flags&FL_DUCKING)!=0) &&
            skipShield==(v.gamestate==1) && noInterp==((v.effects&EF_NOINTERP)!=0) &&
            std::equal(ctrl.begin(),ctrl.end(),v.controller) &&
            std::equal(blend.begin(),blend.end(),v.blending);
    }
};
std::array<GeomCache,Clients> geomCache;

struct Scope { const TraceResult *out; edict_t *shooter; int flags; };
std::array<Scope,16> traces{};
unsigned depth{};
unsigned overflowDepth{};
bool checkingNativeTrace{};
struct Filter { edict_t *shooter{}; uint32_t bits{}; bool hit{}; unsigned nested{}; } filter;

const cvar_t *conflict() {
    if (hitboxFixer && hitboxFixer->value!=0) return hitboxFixer;
    if (unified && unified->value!=0) return unified;
    if (legacy && legacy->value!=0) return legacy;
    return nullptr;
}
bool running() {
    return active && enabledVar && enabledVar->value!=0 && !conflict();
}
int gaitModeValue() {
    if (gaitVar && gaitVar->value==0) return 0;
    if (gaitVar && gaitVar->value==3) return 3;
    return gaitVar && gaitVar->value==2 ? 2 : 1;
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
bool loadModel(Model &dst,int index,edict_t *entity,const std::string &path) {
    if (!pathOK(path)) return false;
    if (entity && !entity->free && entity->v.modelindex==index && g_engfuncs.pfnGetModelPtr) {
        // Mod_Extradata does not expose a byte count. Check the matching precache
        // entry before copying studio data, once per model index per map.
        const int count=world->GetResourcesNum();
        for (int i=0;i<count;++i) {
            const auto *r=world->GetResource(i);
            if (!r || r->type!=t_model || r->nIndex!=index || mdlPath(r->szFileName)!=path) continue;
            const int size=r->nDownloadSize;
            if (size<=0) break;
            if (size_t(size)>MaxModelFile) return false;
            const void *ptr=g_engfuncs.pfnGetModelPtr(entity);
            if (!ptr) break;
            ++stats.engineLoads;
            return dst.parseEngine(ptr,size_t(size));
        }
    }
    ++stats.fileLoads;
    return dst.parse(load(path));
}
const Model *model(int index,edict_t *entity) {
    if (index<=0 || index>=Models) return nullptr;
    auto &entry=models[index];
    if (entry.tried) return entry.model.get();
    entry.tried=true;
    const auto *engineModel=world->GetModel(index);
    if (!engineModel || engineModel->type!=mod_studio) return nullptr;
    try {
        auto candidate=std::make_unique<Model>();
        if (!loadModel(*candidate,index,entity,mdlPath(engineModel->name))) { ++stats.badmodel; return nullptr; }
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
void gait(Pose &p,sparta_pose::GaitState &g,const Model *m,const Vec &origin,double t,bool reset,float yaw) {
    const bool hasSeq=m && p.gait>0 && p.gait<int(m->seq.size());
    const int numframes=hasSeq ? m->seq[size_t(p.gait)].numframes : 0;
    const float fps=hasSeq ? m->seq[size_t(p.gait)].fps : 0.0f;
    const float linear=hasSeq ? m->seq[size_t(p.gait)].linearmovement[0] : 0.0f;
    const float pos[3]={origin[0],origin[1],origin[2]};
    sparta_pose::stepGait(g,t,pos,yaw,p.framerate,numframes,fps,linear,reset,p.gait,p.hull,p.legacyYaw,p.cs16Client);
    p.gaitYaw=g.gaitYaw;
    p.yawModifier=g.yawModifier;
    p.stopWeight=g.stopWeight;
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

void clientVersion(const edict_t *ent,int request,const char *name,const char *value) {
    const int i=slot(ent);
    if (active && i>=0 && interps[i].pending && twinsPtr) {
        auto &q=interps[i];
        if (q.accept(g_engfuncs.pfnGetPlayerUserId(const_cast<edict_t *>(ent)),request,name,value,funcs->GetRealTime()))
            twinOf(i).interp.answer(q.seconds);
    }
    if (active && i>=0 && profiles[i].pending) {
        auto &q=profiles[i];
        const int uid=g_engfuncs.pfnGetPlayerUserId(const_cast<edict_t *>(ent));
        if (q.accept(uid,request,name,value,funcs->GetRealTime())) {
            if (q.result==GaitProfile::Modern) ++stats.modern;
            else if (q.result==GaitProfile::Legacy) ++stats.legacyYaw;
            else ++stats.unknown;
        }
    }
    RETURN_META(MRES_IGNORED);
}
// Returns the request id, or zero when the question cannot be sent now.
int ask(IGameClient *client,const char *name) {
    if (!g_engfuncs.pfnQueryClientCvarValue2 || !gpMetaUtilFuncs->pfnMakeRequestId) return 0;
    auto *channel=client->GetNetChan();
    const auto *buf=channel ? channel->GetMessageBuf() : nullptr;
    // QueryClientCvarValue2 writes an opcode, request id and terminated name.
    const int bytes=1+4+int(std::strlen(name))+1;
    if (!buf || !buf->data || (buf->flags&SIZEBUF_OVERFLOWED) ||
        buf->cursize<0 || buf->maxsize<bytes || buf->cursize>buf->maxsize-bytes) return 0;
    return MAKE_REQUESTID(PLID);
}
void askInterpolation(IGameClient *client,int index,int uid,double now) {
    auto &q=interps[index];
    if (!q.due(uid,now)) return;
    auto *ent=client->GetEdict();
    if (!client->IsSpawned() || slot(ent)!=index) return;
    const int request=ask(client,"ex_interp");
    if (!request) return;
    q={uid,request,now,-1,true,false};
    g_engfuncs.pfnQueryClientCvarValue2(ent,"ex_interp",request);
}
GaitProfile profileFor(IGameClient *client,int index,int uid,double now) {
    const int mode=gaitModeValue();
    if (mode) return mode==3 ? GaitProfile::CS16Client :
        mode==2 ? GaitProfile::Legacy : GaitProfile::Modern;
    auto &q=profiles[index];
    if (q.userid==uid) return q.result;
    auto *ent=client->GetEdict();
    if (!client->IsSpawned() || !std::isfinite(now) || slot(ent)!=index) return GaitProfile::Unknown;
    if (g_engfuncs.pfnGetInfoKeyBuffer && g_engfuncs.pfnInfoKeyValue) {
        auto *info=g_engfuncs.pfnGetInfoKeyBuffer(ent);
        if (info && cs16Build(g_engfuncs.pfnInfoKeyValue(info,"cscl_ver"))) {
            q={uid,0,now,GaitProfile::CS16Client,false};
            ++stats.cs16;
            return q.result;
        }
    }
    const int request=ask(client,"sv_version");
    if (!request) return GaitProfile::Unknown;
    q={uid,request,now,GaitProfile::Unknown,true};
    ++stats.queries;
    g_engfuncs.pfnQueryClientCvarValue2(ent,"sv_version",q.request);
    return q.result;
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
    const double now=funcs->GetRealTime();
    if (!std::isfinite(now)) return result;
    const auto profile=profileFor(client,index,uid,now);
    askInterpolation(client,index,uid,now);
    const bool legacyYaw=profile==GaitProfile::Legacy;
    const bool cs16Client=profile==GaitProfile::CS16Client;
    if (obs.userid!=uid || obs.legacyYaw!=legacyYaw || obs.cs16Client!=cs16Client) {
        if (obs.legacyYaw!=legacyYaw || obs.cs16Client!=cs16Client)
            for (auto &c:geomCache) if (c.hostSlot==index+1) c.valid=false;
        // A late profile answer does not restart what the client has already drawn.
        if (obs.userid!=uid) {
            const bool cold=!obs.userid && twinOf(index).cold;    // the next player of a slot starts from zeros
            twinOf(index)={};
            twinOf(index).cold=cold;
            obs.head=0;
        }
        obs.userid=uid;
        obs.legacyYaw=legacyYaw;
        obs.cs16Client=cs16Client;
        obs.count=0;
        std::fill_n(obs.lastUser,Clients,0);
        std::fill_n(obs.lastModel,Clients,0);
        std::fill_n(obs.lastAlive,Clients,false);
    }
    auto &frame=obs.frames[obs.head%History];
    frame.time=now;
    frame.serverTime=world->GetTime();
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
        d.stamp=clientStamp(s.animtime,frame.serverTime,cs16Client);
        if (!player(target) || s.health<=0) {
            if (target && !target->free && target->v.deadflag!=DEAD_NO && s.health<=0 &&
                !(s.effects&(EF_NOINTERP|EF_NODRAW)) && s.modelindex>0) {
                d.userid=g_engfuncs.pfnGetPlayerUserId(target);
                d.pose.model=s.modelindex;
            }
            obs.gait[k]={};
            obs.lastAlive[k]=false;
            continue;
        }
        seen[k]=true;
        d.userid=g_engfuncs.pfnGetPlayerUserId(target);
        d.alive=d.drawn=true;
        d.entry=!obs.count || newEntry(d.stamp,obs.frames[(obs.head-1)%History].state[k],d.userid);
        auto &p=d.pose;
        p.legacyYaw=obs.legacyYaw;
        p.cs16Client=obs.cs16Client;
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
        const Frame *prev=obs.count && !d.noInterp ? &obs.frames[(obs.head-1)%History] : nullptr;
        const float yaw=reset ? spawnYaw(spawns[k],d.userid,d.origin,frame.time,p.angles[1],p.model,prev,k)
                              : p.angles[1];
        gait(p,obs.gait[k],model(p.model,target),d.origin,frame.time,reset,yaw);
        obs.lastUser[k]=d.userid; obs.lastModel[k]=p.model;
        obs.lastOrigin[k]=d.origin; obs.lastAlive[k]=true;
    }
    for (int k=0; k<Clients; ++k) if (!seen[k]) obs.lastAlive[k]=false;
    ++obs.head;
    if (obs.count<History) ++obs.count;
    ++stats.packets;
    return result;
}

bool historical(IGameClient *shooter,int id,int uid,int index,const Model *m,const Vec &origin,Pair &pair) {
    const int i=shooter->GetId();
    if (i<0 || i>=Clients) return false;
    const auto &obs=observer(i);
    if (obs.userid!=shooter->GetUserID() || obs.count<1 || !shooter->GetLastCmd()) return false;
    const double now=funcs->GetRealTime();
    const double limit=maxunlag && maxunlag->value>0 ? std::min(1.5,double(maxunlag->value)) : 1.5;
    const double latency=std::clamp(double(shooter->GetLatency()),0.0,limit);
    const float interval=float(shooter->GetNextMessageIntervalTime());
    const float push=unlagpush ? unlagpush->value : 0;
    if (!std::isfinite(now) || !std::isfinite(latency) || !std::isfinite(interval) || !std::isfinite(push))
        return false;
    const float lerpTime=std::max(std::clamp(shooter->GetLastCmd()->lerp_msec/1000.0f,0.0f,0.1f),interval);
    const double wanted=std::min(now,now-latency-lerpTime+push);

    const auto replay=historyPair(obs,id,uid,index,m,origin,wanted,pair);
    if (replay==Replay::Missing) return false;
    if (replay==Replay::Rejected) { ++stats.rejected; return false; }
    if (replay==Replay::Single) ++stats.singlePkt;
    if (pair.hasTravel && dot(pair.travel,pair.travel)>0 && pair.older.hasGaitFrame) ++stats.motionPairs;
    if (seenPose(twinOf(i),obs,id,uid,index,m,pair)) ++stats.seen;
    ++stats.historical;
    return true;
}
// Repeat the frames the client drew before this command. No allocation, no I/O.
void command(const edict_t *ent,const usercmd_s *cmd,unsigned seed) {
    const int i=slot(ent);
    auto *client=i>=0 && cmd && running() && rewindOn() ? funcs->GetHostClient() : nullptr;
    if (!client || client->GetId()!=i || client->GetEdict()!=ent || client->IsFakeClient() || client->IsProxy())
        RETURN_META(MRES_IGNORED);
    const auto &obs=observer(i);
    if (!obs.count || obs.userid!=client->GetUserID()) RETURN_META(MRES_IGNORED);
    auto &twin=twinOf(i);
    const double now=funcs->GetRealTime();
    // The engine reports zero while the connection settles or the ping jumps.
    if (const double lag=client->GetLatency(); std::isfinite(lag) && lag>0) twin.lag=std::min(lag,2.0);
    const double lerp=std::clamp(cmd->lerp_msec/1000.0,0.0,0.1);
    auto &answer=interps[i];
    if (answer.userid==obs.userid) {
        if (twin.interp.asked<0 && answer.seconds>=0) twin.interp.answer(answer.seconds);
        if (twin.interp.changed(lerp)) answer.again=true;
    }
    const Command next{int(seed),cmd->msec/1000.0,twin.interp.value(lerp),now-twin.lag,now};
    const auto profile=obs.cs16Client ? GaitProfile::CS16Client : obs.legacyYaw ? GaitProfile::Legacy : GaitProfile::Modern;
    commandStart(twin,obs,next,profile,[](int id,const Pose &pose) {
        Clips clips;
        const auto *m=model(pose.model,g_engfuncs.pfnPEntityOfEntIndex(id+1));
        if (!m) return clips;
        if (pose.gait>0 && pose.gait<int(m->seq.size())) {
            const auto &q=m->seq[size_t(pose.gait)];
            clips.gait={q.numframes,q.fps,q.linearmovement[0]};
        }
        if (pose.sequence>=0 && pose.sequence<int(m->seq.size())) {
            const auto &q=m->seq[size_t(pose.sequence)];
            clips.body={q.numframes,q.fps,0};
            clips.looping=(q.flags&STUDIO_LOOPING)!=0;
        }
        return clips;
    });
    RETURN_META(MRES_IGNORED);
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
    if (filter.shooter && !filter.nested && filter.shooter==shooter) {
        const int id=slot(other);
        if (id>=0 && (filter.bits&(uint32_t(1)<<id))) {
            filter.hit=true;
            ++stats.gate;
            RETURN_META_VALUE(MRES_SUPERCEDE,FALSE);
        }
    }
    RETURN_META_VALUE(MRES_IGNORED,TRUE);
}

bool eligible(edict_t *shooter,edict_t *target,int flags) {
    // GoldSrc SV_ClipToLinks applies groupinfo only when BOTH entities have non-zero groupinfo.
    if (target==shooter || !player(target) || (target->v.groupinfo && shooter->v.groupinfo) ||
        target->v.owner==shooter || shooter->v.owner==target || (shooter->v.size[0] && !target->v.size[0]) ||
        ((flags&IgnoreGlass) && target->v.rendermode!=kRenderNormal && !(target->v.flags&FL_WORLDBRUSH)))
        return false;
    return true;
}
bool mayContact(edict_t *shooter,edict_t *target,int traceFlags) {
    if (!collisions || !collisions->pfnShouldCollide) return true;
    const int saved=gpGlobals->trace_flags;
    // TraceLine clears this before post hooks. Preserve its original purpose
    // while asking other collision handlers (including bot movement rules).
    checkingNativeTrace=true;
    gpGlobals->trace_flags=traceFlags;
    const bool result=collisions->pfnShouldCollide(target,shooter)!=0;
    gpGlobals->trace_flags=saved;
    checkingNativeTrace=false;
    return result;
}

void correct(const float *a,const float *b,int flags,int hull,const Scope &scope,TraceResult &native) {
    if (flags!=0 && flags!=IgnoreGlass) { ++stats.passed; return; }
    if (hull>=0 && (hull!=head_hull || !(scope.flags&KnifeTrace))) { ++stats.passed; return; }
    if (gpGlobals->trace_flags&FTRACE_SIMPLEBOX || !player(scope.shooter) || !clienttrace ||
        !std::isfinite(clienttrace->value) || clienttrace->value<=0 || (scope.flags&FTRACE_SIMPLEBOX)) { ++stats.passed; return; }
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
    const bool hostKnown=hostId>=0 && hostId<Clients;
    const unsigned hostObsHead=hostKnown ? observer(hostId).head : 0;
    const unsigned hostDrawn=hostKnown ? twinOf(hostId).drawn : 0;
    const bool rewind=rewindOn() && unlag && unlag->value!=0 && host && !host->IsFakeClient() &&
        host->IsClientLagCompensation() && host->IsClientPredictingWeapons();
    const double serverTime=gpGlobals->time;
    const int old=slot(native.pHit);
    if (old<0 && (native.fAllSolid || native.fStartSolid)) return;
    uint32_t validated=0;
    Hit best;
    edict_t *targetHit=nullptr;
    for (int i=0; i<gpGlobals->maxClients && i<Clients; ++i) {
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!eligible(scope.shooter,target,flags)) continue;
        const auto *m=model(target->v.modelindex,target);
        if (!m) { ++stats.invalid; continue; }
        const auto origin=xyz(target->v.origin);
        const float radius=m->radius+hullPad+2.0f;
        const float pos=std::clamp(dot(sub(origin,start),diff)/length,0.0f,1.0f);
        const Vec d=sub(origin,lerp(start,end,pos));
        if (target!=native.pHit && dot(d,d)>radius*radius) { ++stats.coarseRej; continue; }

        const int targetUid=g_engfuncs.pfnGetPlayerUserId(target);
        const bool noInterp=(target->v.effects&EF_NOINTERP)!=0;
        auto &cache=geomCache[i];
        const bool hitCache=cache.serverTime==serverTime && cache.tick==liveTick &&
            cache.hostSlot==hostSlot && cache.hostUserid==hostUid && cache.obsHead==hostObsHead && cache.drawn==hostDrawn &&
            cache.rewind==rewind && cache.targetUserid==targetUid && cache.matches(target->v);

        if (hitCache) {
            ++stats.cacheHits;
            if (cache.wasHistorical) ++stats.historical;
            if (cache.wasSeen) ++stats.seen;
        } else {
            Pair pair{};
            const unsigned seen=stats.seen;
            const bool hist=rewind && !noInterp && historical(host,i,targetUid,target->v.modelindex,m,origin,pair);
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
            cache.drawn=hostDrawn;
            cache.rewind=rewind;
            cache.targetUserid=targetUid;
            cache.modelIndex=target->v.modelindex;
            cache.origin=origin;
            cache.sequence=target->v.sequence;
            cache.gait=target->v.gaitsequence;
            cache.frame=target->v.frame;
            cache.angles=xyz(target->v.angles);
            cache.hull=(target->v.flags&FL_DUCKING)!=0;
            cache.skipShield=target->v.gamestate==1;
            cache.noInterp=noInterp;
            std::copy_n(target->v.controller,cache.ctrl.size(),cache.ctrl.begin());
            std::copy_n(target->v.blending,cache.blend.size(),cache.blend.begin());
            cache.wasHistorical=hist;
            cache.wasSeen=stats.seen!=seen;
            cache.geom=built;
        }

        bool aabbRej=false;
        Hit candidate=best;
        const bool hitNow=ray ? trace(*m,cache.geom,start,end,ext,candidate,&aabbRej)
                              : traceHull(*m,cache.geom,start,end,ext,candidate,&aabbRej);
        if (aabbRej) ++stats.aabbRej;
        if (old<0 && hitNow && candidate.fraction>=native.flFraction) continue;
        // The native hit already passed ShouldCollide. Ask again only for a
        // new hit, before committing it, so a veto cannot displace the best one.
        if (hitNow && target!=native.pHit) {
            const int shooterUid=g_engfuncs.pfnGetPlayerUserId(scope.shooter);
            const bool allowed=mayContact(scope.shooter,target,scope.flags);
            if (ray && !matchesTraceGlobals(native)) updateTraceGlobals(native);
            if (!player(scope.shooter) || g_engfuncs.pfnGetPlayerUserId(scope.shooter)!=shooterUid ||
                !eligible(scope.shooter,target,flags) || g_engfuncs.pfnGetPlayerUserId(target)!=targetUid ||
                !cache.matches(target->v) || !running()) {
                ++stats.passed;
                return;
            }
            if (!allowed) { ++stats.collisionVeto; continue; }
        }
        validated|=uint32_t(1)<<i;
        if (hitNow) { best=candidate; targetHit=target; }
    }
    TraceResult background=native;
    const float firstFraction=float(best.fraction);
    const bool closerHit=targetHit && !native.fAllSolid && !native.fStartSolid && firstFraction<native.flFraction;
    if (old>=0 && (validated&(uint32_t(1)<<old))) {
        if (targetHit==native.pHit && best.group==native.iHitgroup &&
            std::fabs(firstFraction-native.flFraction)*std::sqrt(length)<TraceEpsilon) return;
        if (closerHit) {
            // Segment [0, native.flFraction) was already verified free of world/other entities by native trace.
            ++stats.retraceSkip;
        } else {
            ++stats.retry;
            filter={scope.shooter,validated,false,0};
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
    if (targetHit && firstFraction<background.flFraction && !background.fAllSolid && !background.fStartSolid) {
        const int id=slot(targetHit);
        if (id<0 || !eligible(scope.shooter,targetHit,flags) ||
            g_engfuncs.pfnGetPlayerUserId(targetHit)!=geomCache[id].targetUserid ||
            !geomCache[id].matches(targetHit->v) || !running()) {
            if (ray) updateTraceGlobals(native);
            ++stats.passed;
            return;
        }
        const Vec point=lerp(start,end,firstFraction);
        background.pHit=targetHit;
        background.flFraction=firstFraction;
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
    // A plugin can run a separate trace from ShouldCollide. The background
    // filter belongs only to our direct engine call, never to nested hooks.
    if (filter.shooter) { ++filter.nested; return; }
    if (checkingNativeTrace) return;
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
    if (filter.shooter) { if (filter.nested) --filter.nested; return; }
    if (checkingNativeTrace) return;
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
    } else if (hull<0 && !matchesTraceGlobals(*out)) {
        // A previous post hook can edit TraceResult without MRES_OVERRIDE.
        // ReHLDS TraceLine copies the globals, TraceHull does not.
        ++stats.foreignTrace;
        return;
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
void spawnPlayer(IReGameHook_CBasePlayer_Spawn *chain,CBasePlayer *owner) {
    chain->callNext(owner);
    if (!owner || !running() || !observersPtr) return;
    for (int i=0;i<gpGlobals->maxClients && i<Clients;++i) {
        auto *e=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!e || e->free || e->pvPrivateData!=owner) continue;
        spawns[i]={g_engfuncs.pfnGetPlayerUserId(e),funcs->GetRealTime(),xyz(e->v.origin),e->v.angles[1]};
        liveAlive[i]=false;
        geomCache[i].valid=false;
        for (auto &obs:*observersPtr) resetSpawn(obs,i);
        break;
    }
}
// Only a client that is already in the game has drawn frames the module did not see.
void restartTwins(bool all) {
    if (!twinsPtr) return;
    for (int i=0;i<Clients;++i) {
        auto &twin=twinOf(i);
        if (all) twin={};
        auto *client=api && active && i<gpGlobals->maxClients ? api->GetServerStatic()->GetClient(i) : nullptr;
        twin.cold=client && client->IsActive();
    }
}
void clearPoses() {
    std::fill_n(spawns,Clients,Spawn{});
    if (observersPtr) for (auto &o:*observersPtr) {
        o.userid=0;
        o.head=o.count=0;
    }
    restartTwins(true);
    for (auto &c:geomCache) c.valid=false;
    std::fill_n(liveAlive,Clients,false);
}
void frame() {
    ++liveTick;
    const bool enabled=running();
    const bool replay=enabled && rewindOn();
    static bool wasEnabled=false, wasReplaying=false;
    static int wasMode=-1;
    const int mode=gaitModeValue();
    if ((wasEnabled && !enabled) || (wasReplaying && !replay)) clearPoses();
    if (wasMode!=mode) clearPoses();
    wasMode=mode;
    if (!replay) restartTwins(false);
    wasEnabled=enabled;
    wasReplaying=replay;
    if (enabled) for (int i=0; i<gpGlobals->maxClients && i<Clients; ++i) {
        auto *target=g_engfuncs.pfnPEntityOfEntIndex(i+1);
        if (!player(target)) { liveAlive[i]=false; continue; }
        const auto *m=model(target->v.modelindex,target);
        if (!m) { liveAlive[i]=false; continue; }
        const int uid=g_engfuncs.pfnGetPlayerUserId(target);
        auto p=current(target,i,m);
        p.legacyYaw=mode==2;
        p.cs16Client=mode==3;
        const auto origin=xyz(target->v.origin);
        const bool noInterp=(target->v.effects&EF_NOINTERP)!=0;
        const bool reset=!liveAlive[i] || uid!=liveUser[i] || p.model!=liveModel[i] ||
            noInterp || teleported(origin,liveOrigins[i]);
        const float yaw=reset ? spawnYaw(spawns[i],uid,origin,funcs->GetRealTime(),p.angles[1],p.model)
                              : p.angles[1];
        gait(p,liveGait[i],m,origin,gpGlobals->time,reset,yaw);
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
    hitboxFixer=g_engfuncs.pfnCVarGetPointer("hbf_enabled");
    RETURN_META(MRES_IGNORED);
}
void deactivate() {
    active=false;
    profiles.fill({});
    interps.fill({});
    for (auto &entry:models) entry={};
    clearPoses();
    if (twinsPtr) for (auto &w:*twinsPtr) w.cold=false;     // a new map starts every client from zeros
    liveTick=0; modelBytes=0; stats={}; depth=0; overflowDepth=0; filter={};
    RETURN_META(MRES_IGNORED);
}
// Explicit local QA export. Never send pose data to connected clients.
void exportBoxes() {
    auto print=g_engfuncs.pfnServerPrint;
    if (!running() || g_engfuncs.pfnCVarGetFloat("sv_lan")!=1 ||
        g_engfuncs.pfnCVarGetFloat("sv_cheats")!=1 || g_engfuncs.pfnCmd_Argc()!=2) {
        print("sparta_hb_export <target slot> requires sv_lan 1 and sv_cheats 1\n"); return;
    }
    const char *arg=g_engfuncs.pfnCmd_Argv(1);
    int id=0;
    for (; *arg; ++arg) {
        if (*arg<'0' || *arg>'9' || id>3) return;
        id=id*10+(*arg-'0');
    }
    if (id<1 || id>Clients || id>gpGlobals->maxClients) return;
    const auto &c=geomCache[id-1];
    auto validUser=[](int slotId,int uid) {
        if (slotId<1 || slotId>gpGlobals->maxClients || uid<=0) return false;
        auto *e=g_engfuncs.pfnPEntityOfEntIndex(slotId);
        return e && !e->free && e->v.deadflag==DEAD_NO && e->v.health>0 &&
            g_engfuncs.pfnGetPlayerUserId(e)==uid;
    };
    const double age=gpGlobals->time-c.serverTime;
    if (!c.valid || age<0 || age>2 || !validUser(id,c.targetUserid) ||
        !validUser(c.hostSlot,c.hostUserid) || c.modelIndex<=0 || c.modelIndex>=Models ||
        !models[c.modelIndex].model || g_engfuncs.pfnPEntityOfEntIndex(id)->v.modelindex!=c.modelIndex) {
        print("No fresh observer trace for target\n"); return;
    }
    auto *f=std::fopen("sparta_obb.csv","w");
    if (!f) { print("OBB open failed\n"); return; }
    std::fprintf(f,"SPARTA12,%.6f,%d,%d,%d,%d,%d,%d,%d\n",c.serverTime,c.hostSlot,id,
        c.hostUserid,c.targetUserid,c.modelIndex,int(c.wasHistorical),int(c.rewind));
    for (const auto &b:models[c.modelIndex].model->boxes) {
        const auto &m=c.geom.xform[size_t(b.bone)];
        std::fprintf(f,"%d,%d",b.bone,b.group);
        for (int j=0;j<3;++j) std::fprintf(f,",%.9g,%.9g",b.bbmin[j],b.bbmax[j]);
        for (int j=0;j<3;++j) std::fprintf(f,",%.9g,%.9g,%.9g,%.9g",m.r[j][0],m.r[j][1],m.r[j][2],m.t[j]);
        std::fputc('\n',f);
    }
    const bool failed=std::ferror(f)!=0;
    print(std::fclose(f)==0 && !failed ? "OBB saved sparta_obb.csv\n" : "OBB write failed\n");
}
void status() {
    if (g_engfuncs.pfnCmd_Argc()==2 && !std::strcmp(g_engfuncs.pfnCmd_Argv(1),"profiles")) {
        if (!active || !observersPtr) return;
        for (int i=0;i<gpGlobals->maxClients && i<Clients;++i) {
            const auto &obs=observer(i);
            if (!obs.userid || !obs.count) continue;
            auto *ent=g_engfuncs.pfnPEntityOfEntIndex(i+1);
            if (slot(ent)!=i || g_engfuncs.pfnGetPlayerUserId(ent)!=obs.userid) continue;
            const auto &q=profiles[i];
            const bool fallback=!gaitModeValue() && (q.userid!=obs.userid || q.result==GaitProfile::Unknown);
            char line[128];
            std::snprintf(line,sizeof(line),"[SPARTA] slot=%d profile=%s source=%s\n",i+1,
                obs.cs16Client ? "CS16Client" : obs.legacyYaw ? "Legacy" : "Modern",
                gaitModeValue() ? "manual" : fallback ? "fallback" : obs.cs16Client ? "cscl_ver" : "sv_version");
            g_engfuncs.pfnServerPrint(line);
        }
        return;
    }
    if (g_engfuncs.pfnCmd_Argc()>=2 && std::strcmp(g_engfuncs.pfnCmd_Argv(1),"reset")==0) {
        stats={};
        g_engfuncs.pfnServerPrint("[SPARTA Hitboxes MM] counters reset\n");
        return;
    }
    const double avgUs=stats.builds ? double(stats.buildUs)/double(stats.builds) : 0.0;
    const auto *other=conflict();
    char msg[1024]{};
    std::snprintf(msg,sizeof(msg),
        "[SPARTA Hitboxes MM] %s active=%d rewind=%d lines=%u hulls=%u changed=%u "
        "invalid=%u pass=%u retrace=%u gate=%u gate_fail=%u packets=%u historical=%u "
        "rejected=%u models=%u bad_models=%u shots=%u fallback=%u overridden=%u game_api=%d "
        "native_supercede=%d verified_supercede=%u changed_supercede=%u "
        "single_pkt=%u coarse_rej=%u aabb_rej=%u cache_hits=%u retrace_skip=%u "
        "builds=%u avg_build_us=%.2f motion_pairs=%u engine_loads=%u file_loads=%u cache_bytes=%u "
        "gait_mode=%d version_queries=%u modern=%u legacy_yaw=%u cs16=%u unknown=%u "
        "foreign_trace=%u collision_veto=%u seen=%u conflict=%s\n",
        Plugin_info.version,int(running()),int(rewindOn()),stats.line,stats.hull,stats.changed,
        stats.invalid,stats.passed,stats.retry,stats.gate,stats.stop,stats.packets,stats.historical,
        stats.rejected,stats.models,stats.badmodel,stats.shots,stats.fallback,stats.overridden,int(gameHooks!=nullptr),
        int(allowNativeSupercede()),stats.nativeSupercede,stats.nativeSupercedeChanged,
        stats.singlePkt,stats.coarseRej,stats.aabbRej,stats.cacheHits,stats.retraceSkip,
        stats.builds,avgUs,stats.motionPairs,stats.engineLoads,stats.fileLoads,unsigned(modelBytes),
        gaitModeValue(),stats.queries,stats.modern,stats.legacyYaw,stats.cs16,stats.unknown,
        stats.foreignTrace,stats.collisionVeto,stats.seen,other ? other->name : "none");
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
    *t={}; t->pfnServerDeactivate=deactivate; t->pfnCmdStart=command; return TRUE;
}
int dllPost(DLL_FUNCTIONS *t,int *v) {
    if (!t || !v || *v!=INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnServerActivate=activate; t->pfnStartFrame=frame; return TRUE;
}
int newTable(NEW_DLL_FUNCTIONS *t,int *v) {
    if (!t || !v || *v!=NEW_DLL_FUNCTIONS_VERSION) return FALSE;
    *t={}; t->pfnShouldCollide=shouldCollide; t->pfnCvarValue2=clientVersion; return TRUE;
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
    try {
        observersPtr=std::make_unique<std::array<Observer,Clients>>();
        twinsPtr=std::make_unique<std::array<Twin,Clients>>();
    }
    catch (const std::exception &) { return FALSE; }
    gpMetaGlobals=globals;
    gpGamedllFuncs=dll;
    *functions={nullptr,nullptr,dllTable,dllPost,newTable,nullptr,engineTable,enginePost};
    g_engfuncs.pfnCVarRegister(&enabled);
    g_engfuncs.pfnCVarRegister(&rewindPose);
    g_engfuncs.pfnCVarRegister(&nativeSupercedeMode);
    g_engfuncs.pfnCVarRegister(&gaitMode);
    enabledVar=g_engfuncs.pfnCVarGetPointer(enabled.name);
    rewindVar=g_engfuncs.pfnCVarGetPointer(rewindPose.name);
    nativeSupercedeVar=g_engfuncs.pfnCVarGetPointer(nativeSupercedeMode.name);
    gaitVar=g_engfuncs.pfnCVarGetPointer(gaitMode.name);
    g_engfuncs.pfnAddServerCommand("sparta_hb_status",status);
    g_engfuncs.pfnAddServerCommand("sparta_hb_export",exportBoxes);
    api->GetHookchains()->SV_CreatePacketEntities()->registerHook(packet,HC_PRIORITY_LOW);
    gameHooks=getGameHooks(dll);
    if (gameHooks) {
        gameHooks->CBasePlayer_Spawn()->registerHook(spawnPlayer,HC_PRIORITY_LOW);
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
