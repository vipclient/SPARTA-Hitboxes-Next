// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone C++17 regression tests for SPARTA Hitboxes MM.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

using byte = unsigned char;
using int32 = int32_t;
#include "../twin.hpp"

namespace fs = std::filesystem;
using namespace sparta_mm;

namespace {

int g_failures = 0;

void check(bool cond, const char *msg, const char *detail = nullptr) {
    if (!cond) {
        ++g_failures;
        if (detail) std::printf("FAIL: %s (%s)\n", msg, detail);
        else std::printf("FAIL: %s\n", msg);
    }
}

Bytes loadFile(const fs::path &p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const auto sz = in.tellg();
    if (sz <= 0) return {};
    Bytes out(static_cast<size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char *>(out.data()), sz)) return {};
    return out;
}

// Reference two-pass single-frame RLE decompressor (from 0.8.0-rc3) for bit-exactness checks.
bool refChannel(const Bytes &raw, size_t row, uint16_t offset, int frame, float &out) {
    out = 0.0f;
    if (!offset) return true;
    size_t at = row + offset;
    while (at + 2 <= raw.size()) {
        const int valid = raw[at], total = raw[at + 1];
        if (!valid || valid > total || size_t(valid) > (raw.size() - at - 2) / 2) return false;
        if (frame < total) {
            int16_t sample{};
            if (!read(raw, at + size_t(std::min(frame + 1, valid)) * 2, sample)) return false;
            out = float(sample);
            return true;
        }
        frame -= total;
        at += size_t(valid + 1) * 2;
    }
    return false;
}

// Compute brute-force trace without AABB pre-cull for zero-false-reject proof.
bool bruteTrace(const Model &m, const Geometry &g, const Vec &start, const Vec &end,
                const Vec &ext, Hit &hit) {
    bool used = false;
    for (const auto &box : m.boxes) {
        if (g.skipShield && box.group == ShieldGroup) continue;
        if (clipBox(g.xform[size_t(box.bone)], start, end, xyz(box.bbmin), xyz(box.bbmax), ext, hit)) {
            hit.group = box.group;
            used = true;
        }
    }
    return used;
}

bool bruteHull(const Model &m, const Geometry &g, const Vec &start, const Vec &end,
               const Vec &ext, Hit &hit) {
    bool used = false;
    for (const auto &box : m.boxes) {
        if (g.skipShield && box.group == ShieldGroup) continue;
        if (sweepBox(g.xform[size_t(box.bone)], start, end, xyz(box.bbmin), xyz(box.bbmax), ext, hit)) {
            hit.group = box.group;
            used = true;
        }
    }
    return used;
}

Vec headCenter(const Model &m, const Geometry &g) {
    for (const auto &box : m.boxes) {
        if (box.group == 1) { // HITGROUP_HEAD
            const auto &xm = g.xform[size_t(box.bone)];
            const Vec mid = lerp(xyz(box.bbmin), xyz(box.bbmax), 0.5f);
            return {xm.t[0] + dot(xm.r[0], mid), xm.t[1] + dot(xm.r[1], mid), xm.t[2] + dot(xm.r[2], mid)};
        }
    }
    return {};
}

Vec legCenter(const Model &m, const Geometry &g) {
    for (const auto &box : m.boxes) {
        if (box.group == 6 || box.group == 7) { // HITGROUP_LEFTLEG / RIGHTLEG
            const auto &xm = g.xform[size_t(box.bone)];
            const Vec mid = lerp(xyz(box.bbmin), xyz(box.bbmax), 0.5f);
            return {xm.t[0] + dot(xm.r[0], mid), xm.t[1] + dot(xm.r[1], mid), xm.t[2] + dot(xm.r[2], mid)};
        }
    }
    return {};
}

void testSpawnYaw() {
    constexpr int id=Clients-1;
    const Vec spawnAt{352,2464,-87};
    const Spawn spawn{41,10.0,spawnAt,255};
    const float stale=-35.315f;
    Frame prev{};
    prev.time=9.95;
    auto &old=prev.state[id];
    old.present=true;
    old.userid=41;
    old.pose.model=108;
    old.origin={397.809f,2380.031f,-91.968f};

    auto at=[&](double t) {return spawnYaw(spawn,41,spawnAt,t,stale,108,&prev,id);};
    check(std::fabs(at(10.04)+61.39f)<0.05f,"recent corpse supplies back-facing direction");
    check(spawnYaw(spawn,41,spawnAt,10.04,stale,108)==-105.0f,"first spectator command cannot seed gait");
    check(spawnYaw(spawn,42,spawnAt,10.04,stale,108,&prev,id)==stale,"respawn token cannot follow slot reuse");
    check(spawnYaw(spawn,41,spawnAt,10.04,stale,109,&prev,id)==-105.0f,"corpse model mismatch");
    check(spawnYaw(spawn,41,spawnAt,10.04,stale,108,&prev,-1)==-105.0f,"negative player index");
    check(spawnYaw(spawn,41,spawnAt,10.04,stale,108,&prev,Clients)==-105.0f,"high player index");
    check(at(9.9)==stale && at(10.251)==stale,"reject clock reversal and old spawn");
    check(at(std::numeric_limits<double>::quiet_NaN())==stale,"invalid clock");
    check(spawnYaw(spawn,41,{352.5f,2464,-92},10.04,stale,108,&prev,id)==stale,"first movement takes priority");
    check(spawnYaw(spawn,41,{352,2464,-92},10.04,stale,108)==-105.0f,"spawn drop does not count as a step");
    old.alive=true;
    check(at(10.04)==-105.0f,"live player does not supply death reference");
    old.alive=false;
    old.noInterp=true;
    check(at(10.04)==-105.0f,"ignore discontinuous corpse position");
    old.noInterp=false;
    old.userid=39;
    check(at(10.04)==-105.0f,"ignore other player's corpse");
    old.userid=41;
    prev.time=9.5;
    check(at(10.04)==-105.0f,"ignore old reference");
    prev.time=9.95;
    old.origin=spawnAt;
    check(at(10.04)==-105.0f,"same spawn position");
    old.origin={448,2464,-92};
    check(at(10.04)==-105.0f,"a lateral jump is not a strafe");
    old.origin[0]=std::numeric_limits<float>::infinity();
    check(at(10.04)==-105.0f,"invalid old position");
    old.origin={352,2200,-91};
    check(at(10.04)==-105.0f,"ignore long teleport from previous life");
    check(spawnYaw(spawn,41,{352,2464,55},10.04,stale,108)==stale,"ignore vertical teleport");
    old.origin={0,0,0};
    const Spawn rotated{42,11.0,{-128,0,0},360};
    prev.time=10.9;
    old.userid=42;
    check(spawnYaw(rotated,42,rotated.origin,11.04,120,108,&prev,id)==0,"reverse yaw wraps at zero");
}

void testClientGait() {
    using namespace sparta_pose;
    constexpr const char *old="1.1.2.7/Stdio,48,8684";
    constexpr const char *recent="1.1.2.7/Stdio,48,10970";
    check(clientGait(old)==GaitProfile::Legacy && clientGait(recent)==GaitProfile::Modern,
          "protocol 48 build format");
    check(clientGait("1.1.2.7,48,9799")==GaitProfile::Legacy &&
          clientGait("1.1.2.7,48,9800")==GaitProfile::Modern,"gait profile boundary");
    for (auto *s:{"","Bad CVAR request","1.1.2.7,48,","1.1.2.7,48,-8684","1.1.2.7,48,8684x",
                  "1.1.2.7,48,0000","1.1.2.7,48,9999999999","1.1.2.7,47,8684",
                  "1.1.2.7,48,8684,10970","8684","x,48,8684","1..2.7,48,8684",
                  "1.1.2.7/,48,8684","1.1.2.7/a/b,48,8684","1.1.2.,48,8684"})
        check(clientGait(s)==GaitProfile::Unknown,"malformed version rejected",s);
    check(clientGait(nullptr)==GaitProfile::Unknown &&
          clientGait(std::string(64,'a').c_str())==GaitProfile::Unknown,"bounded cvar response");
    check(cs16Build("4096") && cs16Build("10000") && !cs16Build(nullptr) &&
          !cs16Build("") && !cs16Build("0") && !cs16Build("0123") && !cs16Build("999999") &&
          !cs16Build("1a23") && !cs16Build("4096 "), "CS16Client build hint bounds");
    ProfileQuery q{77,38,2.0,GaitProfile::Unknown,true};
    check(!q.accept(78,38,"sv_version",old,2.1) && !q.accept(77,39,"sv_version",old,2.1) &&
          !q.accept(77,38,"ex_interp",old,2.1) && q.pending,"ignore another request or player");
    check(q.accept(77,38,"sv_version",recent,2.1) && !q.accept(77,38,"sv_version",old,2.2) &&
          q.result==GaitProfile::Modern,"consume response once");
    for (double t:{1.9,7.01,std::numeric_limits<double>::quiet_NaN()}) {
        ProfileQuery stale{77,38,2.0,GaitProfile::Unknown,true};
        check(!stale.accept(77,38,"sv_version",old,t) && stale.result==GaitProfile::Unknown,
              "late or invalid clock cannot change gait");
    }
    const float xyz0[3]={};
    for (bool legacy:{false,true}) for (int side:{-1,1}) {
        for (float angle:{1.f,10.f,40.f,70.f}) {
            GaitState g{};
            stepGait(g,0,xyz0,0,1,10,30,0,true,1,0,legacy);
            g.yawModifier=FastTurnRate;
            stepGait(g,0.01,xyz0,angle*side,1,10,30,0,false,1,0,legacy);
            const double expected=angle<2 || (legacy && angle<20) ? 0 : angle*side*0.035;
            check(std::fabs(g.gaitYaw-expected)<1e-5,"preserve accepted fractional yaw");
        }
        Pair p{};
        auto &a=p.older;
        a.model=1; a.gait=1; a.hasGaitYaw=a.hasGaitFrame=true;
        a.yawModifier=FastTurnRate; a.angles[1]=side*10.f; a.legacyYaw=legacy;
        p.newer=a; p.hasTravel=true; p.newerTime=0.02; p.fraction=0.5f;
        GaitState snapshot{};
        stepGait(snapshot,0,xyz0,0,1,10,30,0,true,1,0,legacy);
        snapshot.yawModifier=FastTurnRate;
        stepGait(snapshot,p.newerTime,xyz0,a.angles[1],1,10,30,0,false,1,0,legacy);
        p.newer.gaitYaw=snapshot.gaitYaw;
        Pose out{};
        check(sparta_pose::select(p,1,10,true,out,10,30,10,30,0) &&
              std::fabs(out.gaitYaw-(legacy ? 0 : side*0.35))<1e-5,"fractional replay uses observer profile");
        p.travel[2]=std::numeric_limits<float>::quiet_NaN();
        check(!sparta_pose::select(p,1,10,true,out,10,30,10,30,0),"reject invalid stationary travel");
        p.travel[2]=0;
        p.newer.legacyYaw=!legacy;
        check(!sparta_pose::select(p,1,10,true,out,10,30,10,30,0),"reject mixed gait profiles");
    }
}

void testTurnReplay() {
    using namespace sparta_pose;
    unsigned samples=0, errors=0;
    double worst=0;
    for (bool legacy : {false,true}) for (int side : {-1,1}) for (float start : {0.f,179.f,-179.f})
    for (float angle : {0.f,5.f,10.f,60.f,89.f,91.f,119.f}) for (double dt : {0.01,0.04,0.1,0.25})
    for (float shift : {0.f,0.01f}) {
        const float zero[3]={}, end[3]={shift,0,0};
        GaitState g{};
        stepGait(g,0,zero,start,1,4,30,0,true,1,0,legacy);
        Pair pair{};
        pair.hasTravel=true;
        pair.travel={shift,0,0};
        pair.newerTime=dt;
        auto &a=pair.older;
        a.model=a.sequence=a.gait=1;
        a.framerate=1;
        a.legacyYaw=legacy;
        a.hasGaitYaw=a.hasGaitFrame=true;
        a.gaitYaw=start;
        a.gaitFrame=g.gaitFrame=3.75f;
        a.angles[1]=start;
        auto &b=pair.newer;
        b=a;
        b.angles[1]=wrap180(start+angle*side);
        stepGait(g,dt,end,b.angles[1],1,4,30,0,false,1,0,legacy);
        b.gaitYaw=g.gaitYaw;
        b.gaitFrame=g.gaitFrame;
        b.yawModifier=g.yawModifier;
        for (int i=0; i<=32; ++i) {
            const float t=pair.fraction=i/32.f;
            Pose result{};
            const double target=start+wrap180d(double(g.gaitYaw)-start)*t;
            const double frame=std::fmod(3.75+30*dt*t,4.0);
            const bool ok=select(pair,1,2,true,result,4,30,4,30,0);
            const double delta=std::fabs(wrap180d(result.gaitYaw-target));
            worst=std::max(worst,delta);
            if (!ok || delta>0.00005 || std::fabs(std::remainder(result.gaitFrame-frame,4.0))>1e-5)
                ++errors;
            ++samples;
        }
    }
    std::printf("    Turn replay: samples=%u errors=%u max_yaw=%.6f degrees\n",samples,errors,worst);
    check(!errors,"stationary turn follows accepted yaw across packet and angle boundaries");
}

void testCS16Turn() {
    using namespace sparta_pose;
    double worst=0;
    unsigned cases=0;
    for (float start : {0.f,175.f,-175.f}) for (int side : {-1,1})
    for (double hz : {60.,100.}) for (int ms : {10,20,40,60}) {
        const float pos[3]{};
        GaitState g{};
        stepGait(g,0,pos,start,1,61,15,0,true,1,0,false,true);
        const float target=wrap180(start+side*90.f);
        // Independent discrete render recurrence over one second.
        double reference=90;
        for(int k=0;k<int(hz);++k) reference*=1-4/hz;
        for(int k=ms;k<1000;k+=ms)
            stepGait(g,k*.001,pos,target,1,61,15,0,false,1,0,false,true);
        stepGait(g,1,pos,target,1,61,15,0,false,1,0,false,true);
        const double err=std::fabs(std::fabs(wrap180d(double(g.gaitYaw)-target))-reference);
        worst=std::max(worst,err);
        ++cases;
        stepGait(g,1.01,pos,45,1,61,15,0,true,1,0,false,true);
        check(g.gaitYaw==45 && g.stopWeight==0,"profile resets on respawn");
    }
    std::printf("    CS16Client turn: cases=%u max_endpoint_error=%.6f degrees\n",cases,worst);
    check(worst<0.25,"CS16Client stationary endpoint at 60 and 100 fps");
    Pair p{};
    p.older.model=p.newer.model=1;
    p.newer.cs16Client=true;
    p.fraction=.5f;
    Pose out{};
    check(!select(p,1,2,true,out),"do not interpolate different turn profiles");
}

void testStrafeStop() {
    // Exact 90, former half-step boundary, both sides, both client cutoffs.
    double peak=0;
    unsigned samples=0;
    for (bool legacy : {false,true}) for (int side : {-1,1}) for (int ms : {10,20,40}) {
        double prev=0;
        for (int k=-1000;k<=1000;++k) {
            const double radians=(90.0+k*0.001)*sparta_pose::Pi/180.0;
            const float a[3]{}, b[3]={float(8*std::cos(radians)),float(side*8*std::sin(radians)),0};
            sparta_pose::GaitState g{};
            sparta_pose::stepGait(g,0,a,0,1,10,30,80,true,1,0,legacy);
            sparta_pose::stepGait(g,0.04,b,0,1,10,30,80,false,3,0,legacy);
            const double before=g.gaitYaw;
            sparta_pose::stepGait(g,0.04+ms*0.001,b,0,1,10,30,0,false,1,0,legacy);
            const double turn=std::fabs(before-g.gaitYaw);
            if (k>-1000) peak=std::max(peak,std::fabs(turn-prev));
            if (k==0) check(std::fabs(turn-ms*0.315)<0.0001,"perpendicular stop response");
            prev=turn;
            ++samples;
        }
    }
    std::printf("    Stop sweep: samples=%u max_step=%.6f degrees\n",samples,peak);
    check(peak<0.03,"no abrupt turn across blend boundary");
    using namespace sparta_pose;
    for (int side : {-1,1}) {
        for (float drift : {-0.0005f,0.0f,0.0005f}) {
            GaitState state{};
            const float start[3]={0,0,0}, next[3]={drift,3.0f*side,0};
            stepGait(state,0,start,0,1,10,30,80,true,1);
            stepGait(state,0.04,next,0,1,10,30,80,false,3);
            check(std::fabs(state.gaitYaw-side*90.0f)<0.02f,"strafe angle retained while moving");
            stepGait(state,0.08,next,0,1,10,30,0,false,1);
            check(std::fabs(state.gaitYaw)<80.0f,"symmetric recenter on strafe stop");
            for (int i=3;i<45;++i) stepGait(state,i*0.04,next,0,1,10,30,0,false,1);
            check(std::fabs(state.gaitYaw)<5.0f,"strafe stop converges");
        }
    }
}

// What RC12c takes: the per packet gait state, blended between the packets around the rewound time.
float wantedPair(const Observer &obs,const Model &m,int id,int user,int index,double wanted) {
    Pair pair;
    Vec origin=obs.frames[(obs.head-1)%History].state[id].origin;
    for (unsigned n=1;n<obs.count;++n) {        // the engine's own rewound place
        const auto &late=obs.frames[(obs.head-n)%History], &early=obs.frames[(obs.head-1-n)%History];
        if (early.time>=wanted) continue;
        origin=lerp(early.state[id].origin,late.state[id].origin,
                    std::clamp(float((wanted-early.time)/(late.time-early.time)),0.0f,1.0f));
        break;
    }
    const auto how=historyPair(obs,id,user,index,&m,origin,wanted,pair);
    if (how!=Replay::Bracket && how!=Replay::Single) return 1e9f;
    const auto &g=m.seq[size_t(pair.older.gait)], &q=m.seq[size_t(pair.older.sequence)];
    Pose out{};
    if (!sparta_pose::select(pair,index,int(m.seq.size()),(q.flags&STUDIO_LOOPING)!=0,out,q.numframes,q.fps,
                             g.numframes,g.fps,g.linearmovement[0])) return 0;
    return out.gaitYaw;
}

struct StopClip { int id,frames; float fps,stride; bool looping; };
// kind 0: a packet. kind 1: a command, where origin holds the yaw and phase of the
// lower body on the client's screen and seconds the latency the engine reported.
struct StopEvent {
    int kind;
    double now,seconds;
    float stamp,origin[3],angles[3];
    int sequence,gait;
    float frame,rate;
    int seed,msec,interp;
};
#include "stop_case.inc"

struct StopErrors { std::vector<double> yaw, phase, packetYaw; unsigned blends{}, blendsMissed{}; };
template <size_t N,size_t M>
StopErrors replayStop(const StopClip (&clips)[N],const StopEvent (&events)[M],GaitProfile profile,
                      float modifier) {
    constexpr int Id=4, User=77, Index=1;
    Model m;
    m.seq.resize(128);
    for (const auto &c:clips) {
        auto &q=m.seq[size_t(c.id)];
        q.numframes=c.frames; q.fps=c.fps; q.linearmovement[0]=c.stride;
        q.flags=c.looping ? STUDIO_LOOPING : 0;
    }
    auto obsPtr=std::make_unique<Observer>();
    auto twinPtr=std::make_unique<Twin>();
    auto &obs=*obsPtr;
    auto &twin=*twinPtr;
    const bool legacy=profile==GaitProfile::Legacy, cs16=profile==GaitProfile::CS16Client;
    double lag=0, began=-1;
    bool seeded=false;
    StopErrors out;
    for (const auto &e:events) {
        if (!e.kind) {
            auto &frame=obs.frames[obs.head%History];
            const auto *last=obs.count ? &obs.frames[(obs.head-1)%History].state[Id] : nullptr;
            frame.time=e.now;
            frame.serverTime=e.seconds;
            frame.state.fill({});
            auto &d=frame.state[Id];
            d.present=d.alive=d.drawn=true;
            d.userid=User;
            for (int i=0;i<3;++i) { d.origin[i]=e.origin[i]; d.pose.angles[i]=e.angles[i]; }
            d.stamp=clientStamp(e.stamp,e.seconds,cs16);
            d.entry=!last || newEntry(d.stamp,*last,User);
            auto &p=d.pose;
            p.legacyYaw=legacy; p.cs16Client=cs16;
            p.model=Index; p.sequence=e.sequence; p.gait=e.gait; p.frame=e.frame; p.framerate=e.rate;
            const auto &g=m.seq[size_t(p.gait)];
            auto &st=obs.gait[Id];
            sparta_pose::stepGait(st,e.now,e.origin,e.angles[1],p.framerate,g.numframes,g.fps,
                g.linearmovement[0],!obs.count,p.gait,0,legacy,cs16);
            p.gaitYaw=st.gaitYaw; p.gaitFrame=st.gaitFrame;
            p.yawModifier=st.yawModifier; p.stopWeight=st.stopWeight;
            p.hasGaitYaw=p.hasGaitFrame=true;
            ++obs.head;
            obs.count=std::min(obs.count+1,unsigned(History));
            continue;
        }
        if (!obs.count) continue;
        if (e.seconds>0) lag=e.seconds;
        commandStart(twin,obs,{e.seed,e.msec/1000.0,e.interp/1000.0,e.now-lag,e.now},profile,
            [&](int,const Pose &p) {
                const auto &g=m.seq[size_t(p.gait)], &q=m.seq[size_t(p.sequence)];
                return Clips{{g.numframes,g.fps,g.linearmovement[0]},{q.numframes,q.fps,0},
                             (q.flags&STUDIO_LOOPING)!=0};
            });
        auto &look=twin.looks[Id];
        if (!look.shown) continue;
        if (began<0) began=e.now;
        if (e.now<began+1.2) continue;      // the path delay needs its samples first
        const float packetYaw=wantedPair(obs,m,Id,User,Index,e.now-lag-e.interp/1000.0);
        if (!seeded) {      // the recording starts in the middle of a walk
            look.yaw=e.origin[0]; look.phase=e.origin[1]; look.modifier=modifier;
            seeded=true;
            continue;
        }
        Pair pair;
        if (!seenPose(twin,obs,Id,User,Index,&m,pair)) { check(false,"twin has a pose for every command"); break; }
        const double frames=m.seq[size_t(e.gait)].numframes;
        out.yaw.push_back(std::fabs(sparta_pose::wrap180d(double(pair.newer.gaitYaw)-e.origin[0])));
        out.phase.push_back(std::fabs(std::remainder(double(pair.newer.gaitFrame)-e.origin[1],frames))/frames);
        out.packetYaw.push_back(std::fabs(sparta_pose::wrap180d(double(packetYaw)-e.origin[0])));
        ++out.blends;
        if (pair.newer.sequence!=e.sequence) ++out.blendsMissed;
    }
    return out;
}

void testRecordedStop() {
    const auto high=[](std::vector<double> v) {
        if (v.empty()) return 1e9;
        std::sort(v.begin(),v.end());
        return v[(v.size()-1)*95/100];
    };
    const auto one=[&](const char *name,const StopErrors &e,int backwards) {
        const auto wrong=[](const std::vector<double> &v) {
            return int(std::count_if(v.begin(),v.end(),[](double x) { return x>45; }));
        };
        if (std::getenv("SPARTA_TEST_TRACE")) for (size_t i=0;i<e.yaw.size();++i)
            std::printf("      %zu packet=%.2f twin=%.2f phase=%.4f\n",i,e.packetYaw[i],e.yaw[i],e.phase[i]);
        std::printf("    Recorded stop %s: commands=%zu p95 yaw packet=%.2f twin=%.2f degrees, over 45 degrees "
                    "packet=%d twin=%d, phase twin=%.4f cycle, wrong sequence=%u\n",name,e.yaw.size(),
                    high(e.packetYaw),high(e.yaw),wrong(e.packetYaw),wrong(e.yaw),high(e.phase),e.blendsMissed);
        check(e.yaw.size()>=40,"recorded stop is long enough",name);
        check(wrong(e.packetYaw)>=backwards,"recorded stop shows the per packet error",name);
        check(high(e.yaw)<4 && !wrong(e.yaw),"twin repeats the recorded lower body turn",name);
        check(high(e.phase)<0.03,"twin repeats the recorded stride",name);
        check(e.blendsMissed<=2,"twin shows the recorded animation",name);
    };
    // The turn before the Steam stretch left the client in the fast mode.
    one("Steam",replayStop(steamClips,steamEvents,GaitProfile::Legacy,sparta_pose::FastTurnRate),20);
    one("CS16Client",replayStop(cs16Clips,cs16Events,GaitProfile::CS16Client,0.05f),1);
}

void testInterpolation() {
    InterpolationQuery q;
    check(q.due(7,1.0),"ask a new client");
    q={7,40,1.0,-1,true,false};
    check(!q.due(7,60.0) && q.due(8,1.1),"one question per connection");
    check(!q.accept(8,40,"ex_interp","0.01",1.1) && !q.accept(7,41,"ex_interp","0.01",1.1) &&
          !q.accept(7,40,"sv_version","0.01",1.1) && q.pending,"ignore another answer");
    check(q.accept(7,40,"ex_interp","0.010000",1.1) && std::fabs(q.seconds-0.01)<1e-9 &&
          !q.accept(7,40,"ex_interp","0.05",1.2),"accept the answer once");
    for (const char *bad:{"Bad CVAR request","","nan","-1","5",static_cast<const char *>(nullptr)}) {
        InterpolationQuery w{7,40,1.0,-1,true,false};
        check(!w.accept(7,40,"ex_interp",bad,1.1) && w.seconds<0 && !w.pending,"reject a broken answer");
    }
    InterpolationQuery late{7,40,1.0,-1,true,false};
    check(!late.accept(7,40,"ex_interp","0.01",6.1),"reject a late answer");
    q.again=true;
    check(!q.due(7,5.0) && q.due(7,6.5),"a changed value is asked again, but not often");

    Interpolation v;
    check(v.value(0.1)==0.1,"without an answer the command decides");
    v.answer(0.01);
    double seen=0;
    for (int ms=100;ms>=10;--ms) seen=std::max(seen,v.value(ms/1000.0));
    check(seen<0.0116 && v.settled,"the slow slide inside the commands is ignored");
    check(!v.changed(0.01) && v.changed(0.011),"a new slide is noticed");
    check(v.value(0.011)==0.011,"after both agreed the command decides");
}

void testTwinState() {
    auto obsPtr=std::make_unique<Observer>();
    auto twinPtr=std::make_unique<Twin>();
    auto &obs=*obsPtr;
    auto &twin=*twinPtr;
    const auto find=[](int,const Pose &) { return Clips{{30,30,60},{30,30,0},true}; };
    int seed=0;
    double now=1;
    const auto packet=[&](int user,float x,int sequence=1) {
        auto &f=obs.frames[obs.head%History];
        const Sample last=obs.count ? obs.frames[(obs.head-1)%History].state[0] : Sample{};
        f.time=f.serverTime=now;
        f.state.fill({});
        auto &d=f.state[0];
        d.present=d.alive=d.drawn=user>0;
        d.userid=user;
        d.origin={x,0,0};
        d.pose.model=1; d.pose.sequence=sequence; d.pose.gait=3; d.pose.framerate=1;
        d.stamp=clientStamp(float(now),now,false);
        d.entry=!obs.count || newEntry(d.stamp,last,user);
        ++obs.head;
        obs.count=std::min(obs.count+1,unsigned(History));
    };
    const auto command=[&](double seconds) {
        commandStart(twin,obs,{seed,seconds,0.01,now-0.001,now},GaitProfile::Modern,find);
    };
    for (int i=0;i<200;++i,now+=0.01) { packet(5,i*2.5f); ++seed; command(0.01); }
    const Look walked=twin.looks[0];
    check(walked.userid==5 && walked.shown && walked.phase>0,"twin follows a walking target");

    // Both halves of a long command belong to one drawn frame.
    const unsigned drawn=twin.drawn;
    ++seed; command(0.03); command(0.03);
    check(twin.drawn==drawn+1 && std::fabs(twin.next.seconds-0.06)<1e-9,"split command is one frame");

    // Another player in the slot starts from zeros, an empty slot shows nothing.
    now+=0.01; packet(0,0); ++seed; command(0.01);
    for (int i=0;i<4;++i) { now+=0.01; packet(0,0); ++seed; command(0.01); }
    check(!twin.looks[0].shown,"empty slot is not drawn");
    for (int i=0;i<4;++i) { now+=0.01; packet(9,900); ++seed; command(0.01); }
    check(twin.looks[0].userid==9 && twin.looks[0].before<0,"slot reuse drops the old look");
    Model m;
    m.seq.resize(4);
    for (auto &q:m.seq) { q.numframes=30; q.fps=30; }
    Pair pair;
    check(!seenPose(twin,obs,0,5,1,&m,pair),"old user of the slot has no pose");
    check(seenPose(twin,obs,0,9,1,&m,pair),"new user of the slot has a pose");
    check(!seenPose(twin,obs,0,9,2,&m,pair),"other model has no pose");
    check(!seenPose(twin,obs,0,9,1,nullptr,pair),"missing model has no pose");

    // A client silent for longer than the history must not read overwritten packets.
    for (int i=0;i<History*3;++i) { now+=0.01; packet(9,900); }
    ++seed; command(0.01); ++seed; command(0.01);
    check(obs.head-twin.read<=1 && seenPose(twin,obs,0,9,1,&m,pair),"twin recovers after a long silence");

    // Broken input changes nothing.
    const double time=twin.clock.time;
    for (const double bad:{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-1.0}) {
        ++seed;
        commandStart(twin,obs,{seed,bad,0.01,now,now},GaitProfile::Modern,find);
    }
    check(twin.clock.time==time,"broken command is ignored");

    // Snap back of the clock must not run the legs, a snap forward runs them for the gap.
    ClientClock clock;
    clock.packet(10);
    clock.advance(0.01,GaitProfile::Modern);
    clock.packet(9.5);
    check(clock.time==9.5 && clock.step()==0,"clock snap back has no step");
    clock.advance(0.01,GaitProfile::Modern);
    clock.packet(9.7);
    check(std::fabs(clock.step()-0.2)<1e-9,"clock snap forward has a long step");
}

void testSnapshotHistory() {
    check(sparta_pose::advanceFrame(255,1,(1.0-1e-7)/256.0,2,1,true)==0,
          "rounding to 256 at loop boundary wraps to zero");
    Observer obs{};
    obs.head = 1; // Data in slots 62, 63 and 0 after ring wrap.
    obs.count = 3;
    constexpr int id = Clients-1;
    auto sample = [=](Frame &frame, double t, float x) {
        frame.time = t;
        Sample &s = frame.state[id];
        s.present = s.alive = true;
        s.userid = 41;
        s.pose.model = 2;
        s.pose.sequence = 1;
        s.origin = {x,0,0};
    };
    auto &a = obs.frames[History-2], &b = obs.frames[History-1], &c = obs.frames[0];
    sample(a,10.0,-8);
    sample(b,10.125,0);
    sample(c,10.25,0);
    Pair pair{};
    auto replay = [&](double t, float x) {
        return historyPair(obs,id,41,2,nullptr,{x,0,0},t,pair);
    };
    {
        obs.lastAlive[id]=true;
        obs.lastAlive[0]=true;
        c.state[0]=c.state[id];
        resetSpawn(obs,-1);
        resetSpawn(obs,Clients);
        check(obs.lastAlive[id] && c.state[id].alive,"spawn rejects invalid slots");
        resetSpawn(obs,id);
        check(!obs.lastAlive[id] && !a.state[id].alive && !b.state[id].alive && !c.state[id].alive,
              "spawn clears saved poses across ring wrap");
        check(obs.lastAlive[0] && c.state[0].alive && obs.head==1 && obs.count==3,
              "spawn preserves other targets");
        check(replay(10.2,0)==Replay::Missing,"cannot rewind into previous life at same location");
        sample(c,10.25,96);
        check(replay(10.2,48)==Replay::Missing,"no interpolation between lives 96 units apart");
        check(replay(10.28,96)==Replay::Single,"first valid packet of new life is usable");
        sample(a,10.0,-8);
        sample(b,10.125,0);
        sample(c,10.25,0);
    }
    int errors=0;
    for (int axis=0; axis<3; ++axis) for (int sign : {-1,1}) {
        for (float distance : {0.0f, 64.0f, 64.125f, 96.0f, 127.875f, 128.0f, 128.125f, 129.0f}) {
            Vec v{};
            v[axis] = sign*distance;
            c.state[id].origin = v;
            for (int step=1; step<=7; ++step) {
                const float f = step/8.0f;
                Vec origin{};
                if (distance<=128) origin[axis] = f*v[axis];
                pair = {};
                const auto r = historyPair(obs,id,41,2,nullptr,origin,10.125+0.125*f,pair);
                if (distance>128 ? r!=Replay::Rejected :
                    r!=Replay::Bracket || pair.fraction!=f || pair.travel!=v) ++errors;
            }
        }
    }
    std::printf("    Rewind boundary: 336 cases, errors=%d\n",errors);
    check(errors==0, "match per-axis ReHLDS teleport boundary");
    const auto invalid=std::numeric_limits<float>::quiet_NaN();
    check(replay(10.2,invalid)==Replay::Missing && !pair.hasTravel, "invalid position clears prior motion");
    check(replay(invalid,0)==Replay::Missing, "invalid timestamp");
    for (int slot : {-1,Clients}) {
        check(historyPair(obs,slot,41,2,nullptr,{},10.2,pair)==Replay::Missing, "invalid player slot");
    }
    obs.count=0;
    check(replay(10.2,0)==Replay::Missing, "empty history");
    obs.count=History+1;
    check(replay(10.2,0)==Replay::Missing, "invalid history length");
    obs.count=3;
    c.state[id].origin={96,96,0};
    pair={};
    check(historyPair(obs,id,41,2,nullptr,{48,48,0},10.1875,pair)==Replay::Bracket,
          "diagonal crossing uses per-axis threshold");
    c.state[id].origin={16,0,0};
    check(replay(10.1875,8)==Replay::Bracket && pair.fraction==0.5f, "ring wrap selects correct pair");
    check(replay(10.125,0)==Replay::Bracket && pair.olderTime==10.0 && pair.fraction==1,
          "exact senttime uses strictly preceding snapshot");
    check(replay(10.25,16)==Replay::Bracket && pair.fraction==1, "latest endpoint");
    check(replay(10.30,16)==Replay::Single, "bounded lead on latest snapshot");
    check(replay(11.26,16)==Replay::Missing, "expired history");
    check(replay(10.1875,99)==Replay::Rejected, "inconsistent rewound origin");
    c.state[id].noInterp=true;
    check(replay(10.1875,8)==Replay::Rejected, "EF_NOINTERP");
    c.state[id].noInterp=false;
    c.state[id].userid=42;
    check(replay(10.1875,8)==Replay::Rejected, "slot reuse");
    c.state[id].userid=41;
    c.state[id].pose.model=3;
    check(replay(10.1875,8)==Replay::Rejected, "different skin");
    c.state[id].pose.model=2;
    c.state[id].alive=false;
    check(replay(10.1875,8)==Replay::Rejected, "death");
    c.state[id]={};
    check(replay(10.1875,0)==Replay::Single, "PVS exit keeps last valid sample, not earlier bracket");
    sample(c,10.25,16);
    a.state[id].pose.sequence=2;
    check(replay(10.1875,8)==Replay::Bracket && pair.previous.sequence==2 && pair.previousWeight>0,
          "previous sequence within transition");
    check(replay(10.34,16)==Replay::Single && !pair.hasTravel && pair.previousWeight==0,
          "single snapshot clears earlier travel and expired transition");
    a.state[id].pose.hull=1;
    check(replay(10.1875,8)==Replay::Bracket && pair.previousWeight==0,"no blend across hull change");
    a.state[id].noInterp=true;
    check(replay(10.125,0)==Replay::Rejected,"endpoint must respect earlier no-interp flag");
    a.state[id].noInterp=false;
    c.state[id].origin={0,0,0};
    check(replay(10.1875,0)==Replay::Bracket && pair.fraction==0.5f,"in-place animation uses time");
}

void testControllerSeam(Model &m) {
    if (m.controls.size() >= MAXSTUDIOCONTROLLERS || m.bones.empty()) return;
    const int old = m.bones[0].bonecontroller[5];
    mstudiobonecontroller_t ctl{};
    ctl.type=STUDIO_ZR|STUDIO_RLOOP;
    ctl.index=0;
    m.bones[0].bonecontroller[5]=int(m.controls.size());
    m.controls.push_back(ctl);
    Pair p{};
    p.older.model=1;
    p.older.sequence=1;
    p.older.controllers[0]=252;
    p.newer=p.older;
    p.newer.controllers[0]=4;
    p.fraction=0.5f;
    const Vec zero{};
    auto verify=[&](unsigned char expected, const char *label) {
        Pair ref{};
        ref.older=p.older;
        ref.older.controllers[0]=expected;
        ref.newer=ref.older;
        Geometry a{},b{};
        bool ok=geometry(m,p,zero,a) && geometry(m,ref,zero,b);
        if (ok) for (int j=0; j<3; ++j) for (int k=0; k<3; ++k)
            ok &= std::fabs(a.xform[0].r[j][k]-b.xform[0].r[j][k]) < 0.00001f;
        check(ok,label);
    };
    verify(0,"cyclic controller 252 -> 4");
    std::swap(p.older,p.newer);
    verify(0,"cyclic controller 4 -> 252");
    p.fraction=0.25f;
    verify(2,"cyclic controller fraction");
    p.newer.hull=1;
    verify(4,"no controller interpolation across hull change");
    p.newer.hull=0;
    p.fraction=0.5f;
    m.controls.back().type=STUDIO_ZR;
    m.controls.back().end=180;
    verify(128,"linear controller unchanged");
    m.controls.pop_back();
    m.bones[0].bonecontroller[5]=old;
}

void testClipBoxPrecisionAndStartSolid() {
    std::printf("[1] Testing double-precision clipBox (8000u AWP ray) & startsolid normal...\n");
    const Quat q = quat(std::array<float, 3>{0.3f, -0.5f, 0.7f}.data());
    const Matrix rotM = matrix(q, {0.0f, 0.0f, 0.0f});
    const Matrix idM = matrix({0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f});
    const Vec lo = {-10.0f, -10.0f, -10.0f};
    const Vec hi = {10.0f, 10.0f, 10.0f};
    const Vec ext = {0.5f, 0.5f, 0.5f};

    // 8000u long shot along +X into [-10.5, 10.5]
    Hit h{};
    const bool hitLong = clipBox(idM, {-4000.0f, 0.0f, 0.0f}, {4000.0f, 0.0f, 0.0f}, lo, hi, ext, h);
    check(hitLong, "8000u clipBox hits");
    const double hitX = -4000.0 + 8000.0 * double(h.fraction);
    check(std::fabs(hitX - (-10.5)) < 0.001, "8000u hit position accurate within 0.001u");
    check(std::fabs(h.normal[0] + 1.0f) < 1e-5f && std::fabs(h.normal[1]) < 1e-5f && std::fabs(h.normal[2]) < 1e-5f,
          "8000u hit normal is (-1, 0, 0)");
    check(!h.start && !h.end, "8000u ray not startsolid/endsolid");

    // Distinct surfaces can round to the same 32-bit fraction on a long ray.
    Matrix farther=idM;
    farther.t[0]=0.00005f;
    const Vec from={-4000,0,0},to={4000,0,0};
    Hit ordered{},reverse{},swept{};
    check(clipBox(farther,from,to,lo,hi,ext,ordered) && clipBox(idM,from,to,lo,hi,ext,ordered),
          "closer surface wins below one float ULP");
    check(clipBox(idM,from,to,lo,hi,ext,reverse) && !clipBox(farther,from,to,lo,hi,ext,reverse),
          "farther surface cannot replace nearer");
    check(sweepBox(farther,from,to,lo,hi,ext,swept) && sweepBox(idM,from,to,lo,hi,ext,swept),
          "swept contact before float rounding");

    // Start inside box: must NEVER produce {0,0,0} normal!
    Hit hs{};
    const bool hitStart = clipBox(rotM, {0.0f, 0.0f, 0.0f}, {50.0f, 0.0f, 0.0f}, lo, hi, ext, hs);
    check(hitStart && hs.start && hs.fraction == 0.0f, "startsolid clipBox hits at fraction 0");
    const float nLen = std::sqrt(dot(hs.normal, hs.normal));
    check(std::fabs(nLen - 1.0f) < 1e-4f, "startsolid clipBox returns unit-length normal (never 0,0,0)");

    // Start inside swept hull box: must also return unit-length normal!
    Hit hsh{};
    const bool hitSweepStart = sweepBox(rotM, {0.0f, 0.0f, 0.0f}, {0.0f, 50.0f, 0.0f}, lo, hi, {16, 16, 18}, hsh);
    check(hitSweepStart && hsh.start && hsh.fraction == 0.0f, "startsolid sweepBox hits at fraction 0");
    const float snLen = std::sqrt(dot(hsh.normal, hsh.normal));
    check(std::fabs(snLen - 1.0f) < 1e-4f, "startsolid sweepBox returns unit-length normal");

    // Worst-case orthonormal matrix 25/9 AABB expansion check:
    // U = [[2/3, 2/3, -1/3], [2/3, -1/3, 2/3], [-1/3, 2/3, 2/3]]
    Matrix worst{};
    worst.r[0] = {2.0f / 3.0f, 2.0f / 3.0f, -1.0f / 3.0f};
    worst.r[1] = {2.0f / 3.0f, -1.0f / 3.0f, 2.0f / 3.0f};
    worst.r[2] = {-1.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f};
    worst.t = {0.0f, 0.0f, 0.0f};
    const Vec bigExt = {4.0f, 4.0f, 4.0f};
    // Expanded corner along world +X reaches ~sum|u_i,x|*e_i = (25/9)*4 = 11.111u beyond unexpanded AABB!
    const float mArr[3][4] = {
        {worst.r[0][0], worst.r[0][1], worst.r[0][2], 0},
        {worst.r[1][0], worst.r[1][1], worst.r[1][2], 0},
        {worst.r[2][0], worst.r[2][1], worst.r[2][2], 0},
    };
    sparta_pose::Bounds wb{};
    const float loArr[3] = {lo[0], lo[1], lo[2]};
    const float hiArr[3] = {hi[0], hi[1], hi[2]};
    check(sparta_pose::transformedBounds(mArr, loArr, hiArr, wb), "transformedBounds valid");
    // Expanded corner is at (27.778, -5.556, -5.556). Old sqrt(3)*4 + 0.5 = 7.428 capped hi[0] at 24.095 < 26.5!
    const float newMargin = bigExt[0] + bigExt[1] + bigExt[2] + 0.125f;
    const float boxLo[3] = {wb.lo[0] - newMargin, wb.lo[1] - newMargin, wb.lo[2] - newMargin};
    const float boxHi[3] = {wb.hi[0] + newMargin, wb.hi[1] + newMargin, wb.hi[2] + newMargin};
    const Vec rStart = {26.5f, -5.5556f, -40.0f}, rEnd = {26.5f, -5.5556f, 40.0f};
    Hit hCorner{};
    const bool clipCorner = clipBox(worst, rStart, rEnd, lo, hi, bigExt, hCorner);
    const bool aabbCorner = sparta_pose::segmentIntersectsBounds(rStart.data(), rEnd.data(), boxLo, boxHi);
    check(clipCorner && aabbCorner, "Cauchy-Schwarz margin (ext0+ext1+ext2) accepts worst-case rotated corner");

    // Startsolid overlap tie-breaking: Head center at (0,0,0), Neck center at (0,0,-8), start at (0,0,1).
    // Even if Neck is tested first, Head (closer center to start) MUST win!
    const Matrix mHead = matrix({0, 0, 0, 1}, {0.0f, 0.0f, 0.0f});
    const Matrix mNeck = matrix({0, 0, 0, 1}, {0.0f, 0.0f, -8.0f});
    Hit hTie{};
    const Vec sIn = {0.0f, 0.0f, 1.0f}, eIn = {50.0f, 0.0f, 1.0f};
    if (clipBox(mNeck, sIn, eIn, lo, hi, ext, hTie)) hTie.group = 2;
    if (clipBox(mHead, sIn, eIn, lo, hi, ext, hTie)) hTie.group = 1;
    check(hTie.start && hTie.group == 1, "startsolid overlap tie-break prefers hitbox whose center is closest to start");
}

void testClientParityGaitAndBlends() {
    std::printf("[2b] Testing CS 1.6 client.dll blendPlan & jump gaitFrame=0 reset...\n");
    sparta_pose::Blend bp{};
    check(sparta_pose::blendPlan(9, 128, 128, bp), "blendPlan 9-way at 128");
    check(std::fabs(bp.x - 2.0f / 255.0f) < 1e-6f && std::fabs(bp.y - 2.0f / 255.0f) < 1e-6f,
          "client.dll exact 9-way blend at 128 == 2/255");
    check(sparta_pose::blendPlan(9, 255, 255, bp) && bp.x == 1.0f && bp.y == 1.0f,
          "client.dll exact 9-way blend at 255 clamps to 1.0");

    // Step gait on run (seq 4) until gaitFrame > 10, then enter jump (seq 6): gaitFrame must reset from 0!
    sparta_pose::GaitState gs{};
    float pos[3] = {0.0f, 0.0f, 0.0f};
    sparta_pose::stepGait(gs, 1.0, pos, 0.0f, 1.0f, 37, 60.0f, 0.0f, true, 4);
    for (int step = 1; step <= 10; ++step) {
        pos[0] += 5.0f;
        sparta_pose::stepGait(gs, 1.0 + step * 0.02, pos, 0.0f, 1.0f, 37, 60.0f, 0.0f, false, 4);
    }
    check(gs.gaitFrame > 10.0f, "run gaitFrame advanced > 10 before jump");
    pos[0] += 5.0f;
    sparta_pose::stepGait(gs, 1.22, pos, 0.0f, 1.0f, 61, 30.0f, 0.0f, false, 6);
    std::printf("    Jump entry gaitFrame (expected ~0.60, not >10): %.2f\n", gs.gaitFrame);
    check(gs.gaitFrame >= 0.0f && gs.gaitFrame < 1.5f, "ANIM_JUMP_SEQUENCE (6) resets gaitFrame to 0 on entry");
}

void testSingleFrameGait() {
    using namespace sparta_pose;
    Pair pair{};
    auto &a=pair.older;
    a.model=1; a.sequence=2; a.gait=3; a.framerate=1;
    a.hasGaitYaw=a.hasGaitFrame=true;
    pair.olderTime=1; pair.newerTime=1.05; pair.hasTravel=true;
    int errors=0;
    for (int side : {-1,1}) {
        a.gaitYaw=-90.0f*side;
        pair.newer=a;
        pair.newer.gaitYaw=90.0f*side;
        pair.travel={0,10.0f*side,0};
        for (int k=0;k<=8;++k) {
            pair.fraction=float(k)/8;
            Pose pose{};
            const float expected=k ? pair.newer.gaitYaw : a.gaitYaw;
            if (!sparta_pose::select(pair,1,4,true,pose,20,30,1,30,0) ||
                pose.gaitYaw!=expected || pose.gaitFrame!=0) ++errors;
        }
    }
    std::printf("    Single-frame gait reversal: 18 cases, errors=%d\n",errors);
    check(!errors,"one-frame gait keeps motion direction on strafe reversal");
}

void testMotionBoundaries() {
    using namespace sparta_pose;
    GaitState state{};
    float xyz[3]{};
    stepGait(state, 1.0, xyz, 0, 1, 37, 60, 150, true, 4, 0);
    xyz[0] = 3; xyz[2] = -18;
    stepGait(state, 1.05, xyz, 0, 1, 31, 30, 75, false, 5, 1);
    check(std::fabs(state.gaitFrame - 3*31.0f/75) < 1e-5f, "duck height excluded from captured stride");
    xyz[2] = 0;
    stepGait(state, 1.1, xyz, 0, 1, 37, 60, 150, false, 4, 0);
    check(std::fabs(state.gaitFrame - 3*31.0f/75) < 1e-5f, "standing up in place adds no steps");
    stepGait(state, 2.2, xyz, 71, 1, 37, 60, 150, false, 4);
    check(state.gaitFrame == 0 && state.gaitYaw == 71, "gap >1s discards stale movement");
    check(advanceGaitFrame(4, 0.1, 0, 1, 61, 30, 0) == 7, "single packet jump advances by time");
    check(advanceGaitFrame(4, 0.1, 0, 1, 37, 60, 150) == 4, "single packet never predicts stride distance");

    Pair pair{};
    pair.older.model = 1;
    pair.older.sequence = 11;
    pair.older.frame = 64;
    pair.older.framerate = 1;
    pair.older.controllers[0] = 12;
    pair.newer = pair.older;
    pair.newer.frame = 0;
    pair.newer.controllers[0] = 212;
    pair.olderTime = 4; pair.newerTime = 4.125; pair.fraction = 0.5f;
    Pose out{};
    check(sparta_pose::select(pair,1,16,false,out,5,16) && out.frame == 128 && out.controllers[0] == 12,
          "restarted clip advances without using future controls");
    pair.newer.hull = 1;
    pair.newer.sequence = 10;
    pair.fraction = 0;
    check(sparta_pose::select(pair,1,16,false,out) && out.sequence == 11 && !out.hull, "older hull endpoint");
    pair.fraction = 1;
    check(sparta_pose::select(pair,1,16,false,out) && out.sequence == 10 && out.hull, "newer hull endpoint");
    pair.newer = pair.older;
    pair.fraction = 0.5f;
    pair.newerTime = 4.25;
    check(sparta_pose::select(pair,1,16,true,out,5,16) && out.frame == 192, "one hidden cycle");
    check(sparta_pose::select(pair,1,16,false,out,5,16) && out.frame == 64, "nonlooping hold");
    pair.newer.framerate = 0;
    check(sparta_pose::select(pair,1,16,true,out,5,16) && out.frame == 64, "changed rate");
    pair.newer.framerate = 1;
    pair.newer.frame = 74;
    check(sparta_pose::select(pair,1,16,true,out,5,16) && out.frame == 69, "phase disagrees with clock");
    pair.newer.frame = 65;
    check(sparta_pose::select(pair,1,16,true,out,5,16) && out.frame == 192.5f, "quantized phase");
    pair.newerTime = 6;
    check(sparta_pose::select(pair,1,16,true,out,5,16) && out.frame == 64.5f, "stale clock");
    pair.newer.model = 2;
    check(!sparta_pose::select(pair,1,16,false,out), "no pose from a different model");
}

void testPlayerBlend2() {
    std::printf("[2] Testing 2-blend R_StudioPlayerBlend mapping (BUG 1B)...\n");
    mstudioseqdesc_t seq{};
    seq.numblends = 2;
    seq.blendstart[0] = -45.0f;
    seq.blendend[0] = 45.0f;

    int b = -1;
    float p = 0.0f;
    playerBlend2(seq, b, p);
    check(b == 127 && std::fabs(p) < 1e-5f, "2-blend pitch=0 -> blend=127, leftover=0");

    p = 15.0f; // 15 * 3 = 45 -> blendend
    playerBlend2(seq, b, p);
    check(b == 255 && std::fabs(p) < 1e-5f, "2-blend pitch=+15 -> blend=255, leftover=0");

    p = 25.0f; // 25 * 3 = 75 > 45 -> blend=255, leftover = 25 - 15 = +10
    playerBlend2(seq, b, p);
    check(b == 255 && std::fabs(p - 10.0f) < 1e-4f, "2-blend pitch=+25 -> blend=255, leftover=+10");

    p = -25.0f; // -75 < -45 -> blend=0, leftover = -25 - (-15) = -10
    playerBlend2(seq, b, p);
    check(b == 0 && std::fabs(p + 10.0f) < 1e-4f, "2-blend pitch=-25 -> blend=0, leftover=-10");
}

void testModelPaths() {
    for (const auto *path:{"models/player/urban/urban.mdl","models/player/zombie_v1.2/zombie_v1.2.mdl",
                          "models/player/CT-1.3/CT-1.301.mdl"})
        check(pathOK(path),"valid model name",path);
    for (const auto *path:{"","models/.mdl","models/.name.mdl","models/../file.mdl","models/foo/./file.mdl",
                          "models/x../file.mdl","models/a//b.mdl","models/.hidden/a.mdl","models/a./b.mdl",
                          "models/a..mdl","models/a.b/..","models:/a.mdl","/models/x.mdl","models/x.mdl.bak",
                          "models/dir\\x.mdl","models/dir/%2e%2e/x.mdl","models/x:y.mdl"})
        check(!pathOK(path),"unsafe model name",path);
    check(!pathOK("models/"+std::string(117,'x')+".mdl"),"long model name");
    check(!pathOK(std::string_view("models/x\0y.mdl",14)),"embedded nul");
}

void testRealModelSemantics(const fs::path &urbanPath) {
    std::printf("[3] Testing BUG 1A/1C/1D, RLE bit-exactness, bone pruning & Monte Carlo AABB on %s...\n",
                urbanPath.string().c_str());
    Model m;
    if (!m.parse(loadFile(urbanPath))) {
        check(false, "urban.mdl parsed");
        return;
    }
    std::printf("    urban.mdl: bones=%zu activeBones=%d boxes=%zu seq=%zu radius=%.2f\n",
                m.bones.size(), m.activeCount, m.boxes.size(), m.seq.size(), m.radius);
    check(m.activeCount > 0 && m.activeCount < int(m.bones.size()), "hitbox-chain bone pruning reduced bone count");
    check(m.radius > 40.0f && m.radius < 400.0f, "tight RLE radius under 400u (was ~2560u)");

    testControllerSeam(m);
    {
        Model bad;
        Bytes raw=m.data[0];
        check(!bad.parseEngine(nullptr,raw.size()) && !bad.parseEngine(raw.data(),sizeof(studiohdr_t)-1) &&
              !bad.parseEngine(raw.data(),raw.size()-1) && !bad.parseEngine(raw.data(),MaxModelFile+1),
              "cached model needs a matching bounded resource");
        studiohdr_t h{};
        std::memcpy(&h,raw.data(),sizeof(h));
        h.textureindex=int(sizeof(h));
        for (int end:{-1,0,int(sizeof(h))-1,h.length+1}) {
            h.texturedataindex=end;
            std::memcpy(raw.data(),&h,sizeof(h));
            check(!bad.parseEngine(raw.data(),raw.size()),"invalid cached texture boundary");
        }
    }
    {
        Bytes damaged=m.data[0];
        studiohdr_t header{};
        std::memcpy(&header,damaged.data(),sizeof(header));
        auto descriptor=m.seq[0];
        descriptor.numblends=2;
        descriptor.blendend[0]=std::numeric_limits<float>::quiet_NaN();
        std::memcpy(damaged.data()+header.seqindex,&descriptor,sizeof(descriptor));
        Model invalid;
        check(!invalid.parse(std::move(damaged)),"nonfinite pitch range rejected");
    }

    // 3a. Bit-exact channelPair vs refChannel across ALL sequences, blends, activeBones, frames!
    size_t channelsChecked = 0;
    bool rleExact = true;
    for (size_t sIdx = 0; sIdx < m.seq.size() && rleExact; ++sIdx) {
        const auto &s = m.seq[sIdx];
        const auto &raw = m.data[s.seqgroup];
        const size_t n = m.bones.size(), off = size_t(s.animindex);
        for (int bl = 0; bl < s.numblends && rleExact; ++bl) {
            for (int c = 0; c < m.activeCount && rleExact; ++c) {
                const int bi = m.activeBones[c];
                const size_t row = off + (size_t(bl) * n + size_t(bi)) * sizeof(mstudioanim_t);
                mstudioanim_t anim{};
                if (!read(raw, row, anim)) { rleExact = false; break; }
                for (int k = 0; k < 6 && rleExact; ++k) {
                    const int step = std::max(1, s.numframes / 8);
                    for (int f = 0; f < s.numframes; f += step) {
                        const int f2 = std::min(f + 1, s.numframes - 1);
                        float pa = 0, pb = 0, ra = 0, rb = 0;
                        const bool ok1 = channelPair(raw, row, anim.offset[k], f, f2, pa, pb);
                        const bool ok2 = refChannel(raw, row, anim.offset[k], f, ra) &&
                                         refChannel(raw, row, anim.offset[k], f2, rb);
                        if (!ok1 || !ok2 || pa != ra || pb != rb) {
                            rleExact = false;
                            break;
                        }
                        ++channelsChecked;
                    }
                }
            }
        }
    }
    std::printf("    RLE bit-exactness checked %zu frame-pairs: %s\n", channelsChecked, rleExact ? "EXACT" : "MISMATCH");
    check(rleExact && channelsChecked > 50000, "channelPair is 100% bit-exact vs reference two-pass RLE");

    // Find a 9-blend standing rifle sequence, a standing gait (idle/walk/run), and a crouch gait
    int seqAim = -1, seqAim2 = -1, gaitRun = -1, gaitCrouch = -1;
    for (size_t i = 0; i < m.seq.size(); ++i) {
        if (m.seq[i].numblends == 9 && i < 101 && i != 8 && i != 9) {
            if (seqAim < 0) seqAim = int(i);
            else if (seqAim2 < 0) seqAim2 = int(i);
        }
        if (std::strcmp(m.seq[i].label, "run") == 0) gaitRun = int(i);
        if (std::strcmp(m.seq[i].label, "crouch_run") == 0 || std::strcmp(m.seq[i].label, "crouch_idle") == 0)
            gaitCrouch = int(i);
    }
    check(seqAim >= 0 && seqAim2 >= 0 && gaitRun > 0 && gaitCrouch > 0, "found standard CS sequences in urban.mdl");

    // 3b. BUG 1A: untracked {0,0} blends must match neutral yaw (blend[0]=128), NOT -90 deg!
    {
        Pose pNeutral{};
        pNeutral.model = 1; pNeutral.sequence = seqAim; pNeutral.gait = gaitRun;
        pNeutral.angles[0] = 0.0f; pNeutral.angles[1] = 45.0f; pNeutral.angles[2] = 0.0f;
        pNeutral.hasGaitYaw = true; pNeutral.gaitYaw = 45.0f;
        pNeutral.hasGaitFrame = false;

        Pose pZeroBlend = pNeutral;
        pZeroBlend.hasGaitYaw = false;
        pZeroBlend.blends[0] = 0; pZeroBlend.blends[1] = 0;

        Pair pairN{}, pairZ{};
        pairN.older = pairN.newer = pNeutral;
        pairZ.older = pairZ.newer = pZeroBlend;
        Geometry gN{}, gZ{};
        check(geometry(m, pairN, {0, 0, 0}, gN), "geometry neutral");
        check(geometry(m, pairZ, {0, 0, 0}, gZ), "geometry zero-blend");
        const Vec hN = headCenter(m, gN), hZ = headCenter(m, gZ);
        const Vec d = sub(hN, hZ);
        const float headErr = std::sqrt(dot(d, d));
        std::printf("    BUG 1A head delta (zero-blend vs neutral gaitYaw): %.4f u\n", headErr);
        check(headErr < 0.25f, "BUG 1A fixed: zero-initialized {0,0} blends match neutral forward pose");
    }

    // 3c. BUG 1D: lower-body gait MUST be applied even when hasGaitFrame == false!
    {
        Pose pRun{}, pCrouch{};
        pRun.model = 1; pRun.sequence = seqAim; pRun.gait = gaitRun;
        pRun.hasGaitYaw = true; pRun.gaitYaw = 0.0f; pRun.hasGaitFrame = false;
        pCrouch = pRun; pCrouch.gait = gaitCrouch;
        Pair pairR{}, pairC{};
        pairR.older = pairR.newer = pRun;
        pairC.older = pairC.newer = pCrouch;
        Geometry gR{}, gC{};
        check(geometry(m, pairR, {0, 0, 0}, gR) && geometry(m, pairC, {0, 0, 0}, gC), "geometry gait fallback");
        const Vec lR = legCenter(m, gR), lC = legCenter(m, gC);
        const Vec d = sub(lR, lC);
        const float legDiff = std::sqrt(dot(d, d));
        std::printf("    BUG 1D leg delta (run vs crouch gait with !hasGaitFrame): %.2f u\n", legDiff);
        check(legDiff > 3.0f, "BUG 1D fixed: lower-body gait applied even when hasGaitFrame == false");
    }

    // 3d. BUG 1C: 200ms transition uses pair.previous.gaitYaw, not current yaw
    {
        Pose pCur{};
        pCur.model = 1; pCur.sequence = seqAim; pCur.gait = gaitRun;
        pCur.angles[1] = 0.0f; pCur.hasGaitYaw = true; pCur.gaitYaw = 0.0f; pCur.hasGaitFrame = true;

        Pose pPrevA = pCur;
        pPrevA.sequence = seqAim2; pPrevA.angles[1] = 60.0f; pPrevA.gaitYaw = 60.0f; // aligned torso
        Pose pPrevB = pPrevA;
        pPrevB.gaitYaw = -20.0f; // twisted 80 deg torso

        Pair pairA{}, pairB{};
        pairA.older = pairA.newer = pCur; pairA.previous = pPrevA; pairA.previousWeight = 0.8f;
        pairB.older = pairB.newer = pCur; pairB.previous = pPrevB; pairB.previousWeight = 0.8f;
        Geometry gA{}, gB{};
        check(geometry(m, pairA, {0, 0, 0}, gA) && geometry(m, pairB, {0, 0, 0}, gB), "geometry transition");
        const Vec hA = headCenter(m, gA), hB = headCenter(m, gB);
        const Vec d = sub(hA, hB);
        const float diff = std::sqrt(dot(d, d));
        std::printf("    BUG 1C transition head delta when previous.gaitYaw differs: %.2f u\n", diff);
        check(diff > 0.5f, "BUG 1C fixed: previous.gaitYaw affects transition pose blend");
    }

    // 3d-2. CS 1.6 client.dll walk (-26 yaw blend offset) & 1-blend reload lower-body gait!
    {
        int gaitWalk = 3, seqReloadAk = -1;
        for (size_t i = 0; i < m.seq.size(); ++i) {
            if (std::strcmp(m.seq[i].label, "ref_reload_ak47") == 0) seqReloadAk = int(i);
        }
        check(seqReloadAk > 0 && m.seq[size_t(seqReloadAk)].numblends == 1, "found 1-blend ref_reload_ak47");

        // Compare Shift-walk (seq 3) vs run (seq 4) upper-body head offset due to client.dll -26 yaw blend!
        Pose pWalk{}, pRun{};
        pWalk.model = 1; pWalk.sequence = seqAim; pWalk.gait = gaitWalk;
        pWalk.angles[1] = 0.0f; pWalk.hasGaitYaw = true; pWalk.gaitYaw = 0.0f; pWalk.hasGaitFrame = true;
        pRun = pWalk; pRun.gait = gaitRun;
        Pair pairW{}, pairR{};
        pairW.older = pairW.newer = pWalk;
        pairR.older = pairR.newer = pRun;
        Geometry gW{}, gR{};
        check(geometry(m, pairW, {0, 0, 0}, gW) && geometry(m, pairR, {0, 0, 0}, gR), "geometry walk vs run");
        const Vec hd = sub(headCenter(m, gW), headCenter(m, gR));
        const float walkHeadShift = std::sqrt(dot(hd, hd));
        std::printf("    CS 1.6 walk (-26 blend) head delta vs run: %.2f u\n", walkHeadShift);
        check(walkHeadShift > 0.5f, "Shift-walk (seq 3) applies CS 1.6 client.dll -26 yaw blend offset");

        // Compare 1-blend reload with run gait vs crouchrun gait (previously BOTH skipped gait -> 0.0u delta!)
        Pose pRelRun{}, pRelCrouch{};
        pRelRun.model = 1; pRelRun.sequence = seqReloadAk; pRelRun.gait = gaitRun;
        pRelRun.hasGaitYaw = true; pRelRun.gaitYaw = 0.0f; pRelRun.hasGaitFrame = true; pRelRun.gaitFrame = 8.0f;
        pRelCrouch = pRelRun; pRelCrouch.gait = gaitCrouch;
        Pair pairRR{}, pairRC{};
        pairRR.older = pairRR.newer = pRelRun;
        pairRC.older = pairRC.newer = pRelCrouch;
        Geometry gRR{}, gRC{};
        check(geometry(m, pairRR, {0, 0, 0}, gRR) && geometry(m, pairRC, {0, 0, 0}, gRC), "geometry 1-blend reload gait");
        const Vec ld = sub(legCenter(m, gRR), legCenter(m, gRC));
        const float reloadLegDelta = std::sqrt(dot(ld, ld));
        std::printf("    CS 1.6 1-blend reload leg delta (run vs crouch gait): %.2f u\n", reloadLegDelta);
        check(reloadLegDelta > 5.0f, "1-blend reload applies lower-body gait matching client.dll");
    }

    // 3e. Monte Carlo zero-false-reject proof across 6,000 rays + 2,000 hulls across varied poses & ext!
    {
        std::mt19937 rng(20261212u);
        std::uniform_real_distribution<float> uPos(-100.0f, 100.0f);
        std::uniform_real_distribution<float> uAngle(-180.0f, 180.0f);
        std::uniform_real_distribution<float> uPitch(-30.0f, 30.0f);
        std::uniform_real_distribution<float> uFrame(0.0f, 255.0f);
        const Vec rayExts[3] = {{0.5f, 0.5f, 0.5f}, {2.0f, 2.0f, 2.0f}, {16.0f, 16.0f, 16.0f}};
        int rayFalseRej = 0, rayAabbRej = 0, rayHits = 0;
        int hullFalseRej = 0, hullAabbRej = 0, hullHits = 0;
        int radiusViolations = 0;

        for (int pIdx = 0; pIdx < 40; ++pIdx) {
            Pose p{};
            p.model = 1;
            p.sequence = int(rng() % m.seq.size());
            p.gait = (pIdx % 2 == 0) ? gaitRun : gaitCrouch;
            p.frame = uFrame(rng);
            p.angles[0] = uPitch(rng);
            p.angles[1] = uAngle(rng);
            p.angles[2] = (pIdx % 5 == 0) ? 15.0f : 0.0f;
            p.hasGaitYaw = true;
            p.gaitYaw = uAngle(rng);
            p.hasGaitFrame = true;
            p.gaitFrame = float(rng() % 20);
            Pair pair{}; pair.older = pair.newer = p;
            Geometry g{};
            if (!geometry(m, pair, {0, 0, 0}, g)) continue;

            // Check every active hitbox corner is strictly within m.radius!
            for (const auto &box : m.boxes) {
                const auto &xm = g.xform[size_t(box.bone)];
                for (int mask = 0; mask < 8; ++mask) {
                    const Vec c = {
                        (mask & 1) ? box.bbmax[0] : box.bbmin[0],
                        (mask & 2) ? box.bbmax[1] : box.bbmin[1],
                        (mask & 4) ? box.bbmax[2] : box.bbmin[2],
                    };
                    const Vec w = {xm.t[0] + dot(xm.r[0], c), xm.t[1] + dot(xm.r[1], c), xm.t[2] + dot(xm.r[2], c)};
                    if (std::sqrt(dot(w, w)) > m.radius) ++radiusViolations;
                }
            }

            // 150 rays per pose = 6,000 rays total
            for (int r = 0; r < 150; ++r) {
                const Vec s = {uPos(rng), uPos(rng), uPos(rng)};
                const Vec e = {uPos(rng), uPos(rng), uPos(rng)};
                const Vec ext = rayExts[r % 3];
                Hit hFast{}, hBrute{};
                bool rej = false;
                const bool okFast = trace(m, g, s, e, ext, hFast, &rej);
                const bool okBrute = bruteTrace(m, g, s, e, ext, hBrute);
                if (rej) ++rayAabbRej;
                if (okFast) ++rayHits;
                if (okFast != okBrute || (okFast && (hFast.group != hBrute.group || hFast.fraction != hBrute.fraction)))
                    ++rayFalseRej;
            }
            // 50 hulls per pose = 2,000 hulls total
            for (int r = 0; r < 50; ++r) {
                const Vec s = {uPos(rng), uPos(rng), uPos(rng)};
                const Vec e = {uPos(rng), uPos(rng), uPos(rng)};
                const Vec ext = {16.0f, 16.0f, 18.0f};
                Hit hFast{}, hBrute{};
                bool rej = false;
                const bool okFast = traceHull(m, g, s, e, ext, hFast, &rej);
                const bool okBrute = bruteHull(m, g, s, e, ext, hBrute);
                if (rej) ++hullAabbRej;
                if (okFast) ++hullHits;
                if (okFast != okBrute || (okFast && (hFast.group != hBrute.group || hFast.fraction != hBrute.fraction)))
                    ++hullFalseRej;
            }
        }
        std::printf("    Monte Carlo: rays=6000 (hits=%d aabb_rej=%d false_rej=%d) hulls=2000 (hits=%d aabb_rej=%d false_rej=%d) radius_viol=%d\n",
                    rayHits, rayAabbRej, rayFalseRej, hullHits, hullAabbRej, hullFalseRej, radiusViolations);
        check(rayFalseRej == 0, "0 false AABB rejects across 6000 randomized rays");
        check(hullFalseRej == 0, "0 false AABB rejects across 2000 randomized hulls");
        check(radiusViolations == 0, "0 coarse radius violations across 40 randomized poses");
    }

    // 3f. Microbenchmark: 5,000 geometry() + trace() iterations
    {
        Pose p{};
        p.model = 1; p.sequence = seqAim; p.gait = gaitRun;
        p.frame = 64.5f; p.angles[0] = -10.0f; p.angles[1] = 35.0f;
        p.hasGaitYaw = true; p.gaitYaw = 15.0f; p.hasGaitFrame = true; p.gaitFrame = 7.3f;
        Pair pair{}; pair.older = pair.newer = p;
        Geometry g{};
        const auto t0 = std::chrono::steady_clock::now();
        int hits = 0;
        for (int i = 0; i < 5000; ++i) {
            p.frame = float((i * 7) % 250) + 0.37f;
            pair.older = pair.newer = p;
            if (geometry(m, pair, {0, 0, 0}, g)) {
                Hit h{};
                if (trace(m, g, {-200, 0, 18}, {200, 0, 18}, {0.5f, 0.5f, 0.5f}, h)) ++hits;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double us = double(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count()) / 5000.0;
        std::printf("    Benchmark urban.mdl (5000 iters): %.2f us/build+trace (hits=%d)\n", us, hits);
        check(hits > 0, "benchmark hit sanity");
    }
}

struct FaceReport {
    int inside{}, outside{}, errors{}, first{}, mismatches{};
};

// Construct known edge hits and misses in bone space, independently of clipBox.
// The full model can have a nearer box on the ray, so compare it separately.
void testBoxFaces(const Model &m,const Geometry &g,const mstudiobbox_t &box,FaceReport *groups) {
    const auto &x=g.xform[size_t(box.bone)];
    const Vec lo=xyz(box.bbmin), hi=xyz(box.bbmax), mid=lerp(lo,hi,0.5f);
    const Vec ext={0.5f,0.5f,0.5f};
    auto &stats=groups[box.group];
    Vec half{};
    for (int i=0;i<3;++i) {
        const float pad=0.5f*(std::fabs(x.r[0][i])+std::fabs(x.r[1][i])+std::fabs(x.r[2][i]));
        half[i]=0.5f*(hi[i]-lo[i])+pad;
    }
    for (int axis=0;axis<3;++axis) for (int side : {-1,1}) {
        const Vec normal={x.r[0][axis]*side,x.r[1][axis]*side,x.r[2][axis]*side};
        auto cast=[&](const Vec &local,bool expected) {
            Vec start{},end{};
            for (int i=0;i<3;++i) {
                const double center=double(x.t[i])+dot(x.r[i],local);
                start[i]=float(center+4096.0*normal[i]);
                end[i]=float(center-4096.0*normal[i]);
            }
            Hit isolated{},full{},direct{};
            const bool touch=clipBox(x,start,end,lo,hi,ext,isolated);
            if (expected) ++stats.inside; else ++stats.outside;
            if (touch!=expected || (touch && (isolated.start ||
                std::fabs((0.5-isolated.fraction)*8192.0-half[axis])>TraceEpsilon ||
                dot(isolated.normal,normal)<0.9999f))) ++stats.errors;
            const bool found=trace(m,g,start,end,ext,full);
            const bool all=bruteTrace(m,g,start,end,ext,direct);
            if (found) ++groups[full.group].first;
            if ((expected && !found) || found!=all || full.group!=direct.group ||
                full.fraction!=direct.fraction) ++stats.mismatches;
        };
        cast(mid,true);
        for (int edge=0;edge<3;++edge) if (edge!=axis) {
            for (int sign : {-1,1}) for (int offset : {-1,1}) {
                Vec local=mid;
                local[edge]+=sign*(half[edge]+offset*TraceEpsilon);
                cast(local,offset<0);
            }
        }
        for (int u : {-1,1}) for (int v : {-1,1}) {
            Vec corner=mid;
            const int a=(axis+1)%3, b=(axis+2)%3;
            corner[a]+=u*(half[a]-TraceEpsilon);
            corner[b]+=v*(half[b]-TraceEpsilon);
            cast(corner,true);
        }
    }
}

struct MotionReport {
    FaceReport groups[ShieldGroup+1]{};
    int poses = 0, errors = 0, rays = 0, mismatches = 0;
    float head = 0, legs = 0;
    int turns = 0, turnErrors = 0;
    float maxHeadJump = 0, maxLegJump = 0, turnError = 0;
};

// Compare the same model one microsecond either side of the fast-turn threshold.
void testTurnContinuity(const Model &m, MotionReport &report) {
    for (int side : {-1,1}) for (int gait : {1,2,6}) for (double dt : {0.04,0.1,0.25}) {
        Pair pair{};
        auto &a=pair.older;
        a.model=1; a.sequence=gait==2 ? 10 : 13; a.gait=gait; a.hull=gait==2;
        a.hasGaitYaw=a.hasGaitFrame=true;
        pair.hasTravel=true;
        pair.newerTime=dt;
        pair.newer=a;
        pair.newer.angles[1]=side*120.f;
        pair.newer.gaitYaw=float(side*120*dt*(dt<0.25 ? sparta_pose::FastTurnRate : 1));
        // Freeze both clips. MDL blend bytes can legitimately change by one
        // unit across the boundary, so compare to a directly sampled pose.
        auto sampleAt=[&](float t, Geometry &actual) {
            pair.fraction=t;
            Pair direct{};
            direct.older=a;
            direct.older.angles[1]=pair.newer.angles[1]*t;
            direct.older.gaitYaw=pair.newer.gaitYaw*t;
            direct.newer=direct.older;
            Geometry expected{};
            if (!geometry(m,pair,{},actual) || !geometry(m,direct,{},expected)) return false;
            const Vec h=sub(headCenter(m,actual),headCenter(m,expected));
            const Vec l=sub(legCenter(m,actual),legCenter(m,expected));
            const float error=std::sqrt(std::max(dot(h,h),dot(l,l)));
            report.turnError=std::max(report.turnError,error);
            return error<=0.001f;
        };
        Geometry before{}, after{};
        const bool left=sampleAt(float(0.75-1e-6/dt),before);
        const bool right=sampleAt(float(0.75+1e-6/dt),after);
        ++report.turns;
        if (!left || !right) ++report.turnErrors;
        const Vec h=sub(headCenter(m,after),headCenter(m,before));
        const Vec l=sub(legCenter(m,after),legCenter(m,before));
        const float head=std::sqrt(dot(h,h)), leg=std::sqrt(dot(l,l));
        report.maxHeadJump=std::max(report.maxHeadJump,head);
        report.maxLegJump=std::max(report.maxLegJump,leg);
    }
}

// Expected direction and signed distance are specified independently of stepGait/select.
// Compare a bracketed pose to direct sampling at the known phase on the same MDL.
void testMovement(const Model &m, const Model &cached, MotionReport &report) {
    if (m.seq.size() <= 15 || std::strncmp(m.seq[4].label, "run", 4) != 0 ||
        std::strncmp(m.seq[5].label, "crouchrun", 10) != 0) return;
    testTurnContinuity(m,report);
    struct Segment {
        int gait, sequence;
        float yawBefore, yawDuring, dx, dy, dz;
        double seconds;
        int nextGait;
    };
    const Segment segments[] = {
        {4, 13, -90, 90, 0, 12, 0, 0.05, 4},
        {5, 10, 90, -90, 0, -4, 0, 0.05, 5},
        {4, 15, 90, 45, 8, 8, 0, 0.05, 4},
        {3, 13, 0, 0, 44, 0, 0, 0.4, 3},
        {5, 12, 0, 0, -48, 0, 0, 0.6, 5},
        {6, 13, -90, 90, 0, 10, 8, 0.05, 6},
        {6, 13, 90, 90, 0, 10, -8, 0.05, 4},
        {4, 13, -90, -90, 0, -10, 0, 0.05, 6},
        {4, 13, -90, -90, 0, -6, -18, 0.05, 5},
        {5, 10, 90, 90, 0, 4, 18, 0.05, 4}
    };
    for (const auto &s : segments) {
        const auto &gait = m.seq[size_t(s.gait)];
        const bool duck = s.gait == 5, nextDuck = s.nextGait == 5;
        const float z = duck == nextDuck ? s.dz : 0.0f;
        const double distance = std::sqrt(double(s.dx*s.dx + s.dy*s.dy + z*z));
        const double advance = gait.linearmovement[0] > 0
            ? (s.dx < 0 ? -distance : distance) * gait.numframes / gait.linearmovement[0]
            : gait.fps * s.seconds;
        auto phase = [&](float t) {
            double f = std::fmod(gait.numframes - 1.5 + advance*t, double(gait.numframes));
            return float(f < 0 ? f + gait.numframes : f);
        };
        Pair pair{};
        Pose &a = pair.older, &b = pair.newer;
        a.model = 1; a.sequence = s.sequence; a.gait = s.gait; a.hull = duck;
        a.angles[0] = 12; a.framerate = 1; a.hasGaitYaw = a.hasGaitFrame = true;
        a.gaitYaw = s.yawBefore; a.gaitFrame = phase(0);
        b = a; b.gait = s.nextGait; b.hull = nextDuck;
        if (duck != nextDuck) b.sequence = nextDuck ? 10 : 13;
        b.gaitYaw = s.yawDuring; b.gaitFrame = a.gait == b.gait ? phase(1) : 0;
        pair.olderTime = 10; pair.newerTime = 10 + s.seconds;
        pair.travel = {s.dx, s.dy, s.dz}; pair.hasTravel = true;
        for (int step = 1; step < 8; ++step) {
            const float t = pair.fraction = step / 8.0f;
            Pose expected = a;
            expected.gaitYaw = s.yawDuring;
            expected.gaitFrame = phase(t);
            if (a.sequence != b.sequence) {
                const auto &sq = m.seq[size_t(a.sequence)];
                expected.frame = sparta_pose::advanceFrame(0, 1, t*s.seconds, sq.numframes, sq.fps,
                                                           (sq.flags & STUDIO_LOOPING) != 0);
            }
            Pair direct{};
            direct.older = direct.newer = expected;
            Geometry reference{}, actual{};
            const Vec pos = {17 + s.dx*t, -33 + s.dy*t, 24 + s.dz*t};
            ++report.poses;
            Geometry engine{};
            if (!geometry(m, direct, pos, reference) || !geometry(m, pair, pos, actual) ||
                !geometry(cached, pair, pos, engine)) {
                ++report.errors;
                continue;
            }
            bool bad = false;
            for (const auto &box : m.boxes) {
                const auto &x=actual.xform[size_t(box.bone)], &y=engine.xform[size_t(box.bone)];
                if (x.t!=y.t || x.r[0]!=y.r[0] || x.r[1]!=y.r[1] || x.r[2]!=y.r[2]) bad=true;
                if (box.group == ShieldGroup) continue;
                testBoxFaces(m,actual,box,report.groups);
                const Vec mid = lerp(xyz(box.bbmin), xyz(box.bbmax), 0.5f);
                auto center = [&](const Geometry &g) {
                    const auto &x = g.xform[size_t(box.bone)];
                    return Vec{x.t[0]+dot(x.r[0],mid), x.t[1]+dot(x.r[1],mid), x.t[2]+dot(x.r[2],mid)};
                };
                const Vec c = center(reference), d = sub(c, center(actual));
                const float error = std::sqrt(dot(d,d));
                if (box.group == 1) report.head = std::max(report.head, error);
                if (box.group == 6 || box.group == 7) report.legs = std::max(report.legs, error);
                if (!std::isfinite(error) || error > 0.001f) bad = true;
                Vec start = c, end = c;
                start[0] -= 96; end[0] += 96;
                Hit lhs{}, rhs{};
                const Vec ext = {0.5f,0.5f,0.5f};
                const bool l = trace(m,reference,start,end,ext,lhs);
                const bool r = trace(m,actual,start,end,ext,rhs);
                ++report.rays;
                if (!l || !r || lhs.group != rhs.group) ++report.mismatches;
            }
            if (bad) ++report.errors;
        }
    }
}

void testLoopGap(const Model &m, const std::string &name) {
    if (name != "gign" && name != "urban" && name != "sparta_daenerys_3") return;
    for (int seq : {49,52}) {
        if (int(m.seq.size()) <= seq) continue;
        const auto &s = m.seq[size_t(seq)];
        if (!(s.flags & STUDIO_LOOPING) || s.numframes != 6 || s.fps != 30) continue;
        int poses = 0, wrong = 0, rays = 0, falseHits = 0, lost = 0, groups = 0;
        for (int ticks : {1, 5, 6, 10}) {
            Pair p{};
            Pose &a = p.older;
            a.model = 1; a.sequence = seq; a.gait = seq == 49 ? 2 : 1;
            a.hull = seq == 49; a.framerate = 1; a.frame = 32;
            a.hasGaitYaw = true;
            p.newer = a;
            p.newer.frame = 32 + (ticks % 5)*51.2f;
            p.olderTime = 10;
            p.newerTime = 10 + ticks/30.0;
            for (int k = 1; k < 8; ++k) {
                p.fraction = k/8.0f;
                Pair direct{};
                direct.older = a;
                direct.older.frame = float(std::fmod(32.0 + ticks*k*6.4, 256.0));
                direct.newer = direct.older;
                Pose reconstructed{};
                ++poses;
                if (!sparta_pose::select(p,1,int(m.seq.size()),true,reconstructed,6,30) ||
                    std::fabs(std::remainder(reconstructed.frame-direct.older.frame,256.0f)) > 0.001f)
                    ++wrong;
                Geometry ref{}, got{};
                if (!geometry(m,direct,{},ref) || !geometry(m,p,{},got)) {
                    check(false,"loop geometry"); return;
                }
                for (int x = -24; x <= 24; ++x) for (int z = -18; z <= 42; ++z) {
                    const Vec from = {x+0.25f,-96,z+0.25f}, to = {from[0],96,from[2]};
                    Hit l{},r{};
                    const Vec ext = {0.5f,0.5f,0.5f};
                    const bool actual = trace(m,got,from,to,ext,l);
                    const bool expected = trace(m,ref,from,to,ext,r);
                    ++rays;
                    falseHits += actual && !expected;
                    lost += !actual && expected;
                    groups += actual && expected && l.group != r.group;
                }
            }
        }
        std::printf("Loop %s seq=%d poses=%d wrong=%d rays=%d extra=%d lost=%d groups=%d\n",
                    name.c_str(),seq,poses,wrong,rays,falseHits,lost,groups);
        check(!wrong && !falseHits && !lost && !groups,"loop gap reconstruction",name.c_str());
    }
}

void testAllPlayerModels(const fs::path &playerDir) {
    if (!fs::exists(playerDir)) return;
    std::printf("[4] Scanning ALL player MDLs under %s...\n", playerDir.string().c_str());
    int parsed = 0, skippedTex = 0, radiusViol = 0;
    MotionReport motion;
    float maxRadius = 0.0f;
    for (const auto &entry : fs::recursive_directory_iterator(playerDir)) {
        if (!entry.is_regular_file()) continue;
        const auto p = entry.path();
        if (p.extension() != ".mdl") continue;
        const auto stem = p.stem().string();
        Bytes raw = loadFile(p);
        studiohdr_t hdr{};
        if (!read(raw, 0, hdr) || hdr.numbones == 0 || hdr.numhitboxes == 0) {
            ++skippedTex; // T.mdl external texture file
            continue;
        }
        Model m,cached;
        const bool cacheOK=cached.parseEngine(raw.data(),raw.size());
        check(cacheOK,"engine model prefix",p.filename().string().c_str());
        if (!cacheOK) continue;
        const bool ok = m.parse(std::move(raw));
        check(ok, "player MDL parse", p.filename().string().c_str());
        if (!ok) continue;
        ++parsed;
        check(m.radius==cached.radius,"cached model radius",p.filename().string().c_str());
        testMovement(m, cached, motion);
        testLoopGap(m, stem);
        if (m.radius > maxRadius) maxRadius = m.radius;
        // Verify 5 sequences on each model stay inside m.radius
        for (int s = 0; s < int(m.seq.size()) && s < 5; ++s) {
            Pose pose{};
            pose.model = 1; pose.sequence = s; pose.frame = 32.5f;
            pose.hasGaitYaw = true; pose.gaitYaw = 0.0f;
            Pair pair{}; pair.older = pair.newer = pose;
            Geometry g{};
            if (!geometry(m, pair, {0, 0, 0}, g)) continue;
            for (const auto &box : m.boxes) {
                const auto &xm = g.xform[size_t(box.bone)];
                for (int mask = 0; mask < 8; ++mask) {
                    const Vec c = {
                        (mask & 1) ? box.bbmax[0] : box.bbmin[0],
                        (mask & 2) ? box.bbmax[1] : box.bbmin[1],
                        (mask & 4) ? box.bbmax[2] : box.bbmin[2],
                    };
                    const Vec w = {xm.t[0] + dot(xm.r[0], c), xm.t[1] + dot(xm.r[1], c), xm.t[2] + dot(xm.r[2], c)};
                    if (std::sqrt(dot(w, w)) > m.radius) ++radiusViol;
                }
            }
        }
    }
    std::printf("    Scanned %d player MDLs (+%d texture-only T.mdl skipped): maxRadius=%.2f u, radiusViolations=%d\n",
                parsed, skippedTex, maxRadius, radiusViol);
    check(parsed > 0, "at least one real player MDL was tested");
    check(radiusViol == 0, "0 radius violations across all real player MDLs");
    std::printf("    Turn threshold: pairs=%d errors=%d max_head=%.6f max_leg=%.6f max_vs_direct=%.6f\n",
                motion.turns,motion.turnErrors,motion.maxHeadJump,motion.maxLegJump,motion.turnError);
    check(motion.turns>0 && motion.turnErrors==0,"head and leg positions agree with direct poses through 90 degrees");
    std::printf("    Motion: poses=%d errors=%d max_head=%.6f max_legs=%.6f rays=%d mismatches=%d\n",
                motion.poses, motion.errors, motion.head, motion.legs, motion.rays, motion.mismatches);
    for (int i=0;i<ShieldGroup;++i) {
        const auto &group=motion.groups[i];
        if (!group.inside && !group.first) continue;
        std::printf("    Hitgroup %d: inside=%d outside=%d errors=%d first=%d mismatches=%d\n",
                    i,group.inside,group.outside,group.errors,group.first,group.mismatches);
        check(group.errors==0 && group.mismatches==0,"oriented faces, edges and corners");
    }
    check(motion.poses > 0 && motion.errors == 0, "motion reconstruction, center error <= 0.001u");
    check(motion.rays > 0 && motion.mismatches == 0, "motion reconstruction, same first hitgroup");
}

} // namespace

int main(int argc, char **argv) {
    testModelPaths();
    testClipBoxPrecisionAndStartSolid();
    testPlayerBlend2();
    testClientParityGaitAndBlends();
    testSingleFrameGait();
    testMotionBoundaries();
    testSpawnYaw();
    testClientGait();
    testStrafeStop();
    testCS16Turn();
    testTurnReplay();
    testRecordedStop();
    testInterpolation();
    testTwinState();
    testSnapshotHistory();
    const fs::path playerDir = (argc >= 2) ? fs::path(argv[1]) : fs::path("C:/CS16Server/cstrike/models/player");
    const fs::path urban = playerDir / "urban" / "urban.mdl";
    if (fs::exists(urban)) {
        testRealModelSemantics(urban);
        testAllPlayerModels(playerDir);
    } else if (argc >= 2) {
        check(false, "missing required reference model", urban.string().c_str());
    } else {
        std::printf("NOTE: %s not found, skipped real MDL checks.\n", urban.string().c_str());
    }
    std::printf("\n=== SUMMARY: %s (%d failures) ===\n", g_failures == 0 ? "ALL PASSED" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
