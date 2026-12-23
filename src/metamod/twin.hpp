// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "history.hpp"
#include <cstdlib>
#include <cstring>

namespace sparta_mm {

// The lower body of a CS 1.6 player is not in the packets. Every client keeps it
// by itself, one step per rendered frame. A twin repeats those steps for one
// observer: the frame length arrives with each command, the newest packet the
// client had is known from its acknowledgement, and the rest is client code.

// Same results as remainder and trunc, without the slow x87 path for usual values.
inline double turnOf(double degrees) {
    return degrees>-180 && degrees<180 ? degrees : sparta_pose::wrap180d(degrees);
}
inline float unit32(float x) {
    return std::fabs(x)<1e6f ? float(int(x*32.0f))/32.0f : std::trunc(x*32.0f)/32.0f;
}

// The client draws with ex_interp at once, but the value inside its commands starts at
// 100 ms after connecting and moves by one millisecond per command. Until both agree
// the answer of the client itself is used.
struct Interpolation {
    double asked{-1};       // ex_interp from the client, seconds
    double last{-1};        // value in the newest command
    bool settled{};

    void answer(double seconds) {
        if (std::isfinite(seconds) && seconds>=0 && seconds<=1) { asked=std::min(seconds,0.1); settled=false; }
    }
    // True when a settled value moves again, so that the client has to be asked once more.
    bool changed(double seconds) const { return settled && last>=0 && std::fabs(seconds-last)>0.0005; }
    double value(double seconds) {
        last=seconds;
        if (asked>=0 && !settled) settled=std::fabs(seconds-asked)<0.0015;
        return asked<0 || settled ? seconds : asked;
    }
};

// One ex_interp question per connection, and one more when the player changes the value.
struct InterpolationQuery {
    int userid{}, request{};
    double sentAt{}, seconds{-1};
    bool pending{}, again{};

    bool due(int uid,double now) const {
        return userid!=uid || (again && now-sentAt>5.0);
    }
    bool accept(int uid,int id,const char *name,const char *value,double now) {
        if (!pending || uid<=0 || userid!=uid || request!=id || !name || std::strcmp(name,"ex_interp"))
            return false;
        pending=false;
        if (!value || !std::isfinite(now) || now<sentAt || now-sentAt>5.0) return false;
        char *end=nullptr;
        const double got=std::strtod(value,&end);
        if (end==value || !std::isfinite(got) || got<0 || got>1) return false;
        seconds=got;
        return true;
    }
};

struct Command {
    int seed{};             // shared by both halves of a command longer than 50 ms
    double seconds{};       // client frame length
    double interp{};        // client interpolation, ex_interp
    double acknowledged{};  // send time of the newest packet the client had when sending
    double received{};
    double floor{};         // the frame before certainly had the packets up to this one
};

// An acknowledgement covers everything read before the command was sent, and a
// part of that arrived after the frame on the screen had been drawn. The frame was
// drawn right after the previous command left, so that command's arrival minus the
// path delay separates the two. The delay is a low quantile of the measured one.
struct PathDelay {
    static constexpr unsigned Size=64;
    std::array<float,Size> seen{};
    unsigned count{};

    void add(double delay) {
        if (delay>0 && delay<2) seen[count++%Size]=float(delay);
    }
    // interval is the usual spacing of packets, frame the client frame length, margin
    // the time between sending and reading: Xash3D reads at once.
    double value(double interval,double frame,double margin) const {
        const unsigned n=std::min(count,Size);
        if (!n) return -1;
        auto sorted=seen;
        const unsigned at=n/10;
        std::nth_element(sorted.begin(),sorted.begin()+at,sorted.begin()+n);
        // Long frames read the socket about 10 ms after drawing, not at the next command.
        const double idle=std::clamp(frame-0.0099,0.0,0.05);
        return std::max(0.0,sorted[at]-idle-interval*0.1-margin);
    }
};

// GoldSrc keeps cl.time near the time of the newest packet: whole milliseconds,
// at most 7.5 per frame. A gap above cl_clockreset snaps.
// Xash3D of CS16Client waits for a gap of 7.5 ms and takes it off at once. The renderer
// measures its step from `before`: a snap back leaves no step, a snap forward makes a long one.
struct ClientClock {
    bool ready{};
    double time{}, before{}, drift{};

    void advance(double seconds,GaitProfile profile) {
        const double gap=std::fabs(drift)*1000.0;
        const double part=profile==GaitProfile::CS16Client ? (gap>7.5 ? 0.0075 : 0.0) :
            std::min(7.5,std::floor(gap+1e-6))/1000.0;
        if (part>0) {
            const double fix=std::copysign(part,drift);
            time-=fix;
            drift-=fix;
        }
        before=time;
        time+=seconds;
    }
    void packet(double serverTime) {
        const double gap=time-serverTime;
        if (!ready || std::fabs(gap)>0.1) {
            if (!ready || before>serverTime) before=serverTime;
            time=serverTime;
            drift=0;
            ready=true;
        } else drift=gap;
    }
    double step() const { return std::clamp(time-before,0.0,1.0); }
};

struct GaitClip { int frames{}; float fps{}, stride{}; };
struct Clips { GaitClip gait, body; bool looping{}; };

// The frame last drawn outside a blend. Worked out only when a blend needs it.
struct Drawn {
    float frame{}, rate{}, fps{};
    double elapsed{};
    int frames{};
    bool looping{};
    float value() const { return sparta_pose::advanceFrame(frame,rate,elapsed,frames,fps,looping); }
};

struct Look {
    int userid{};
    bool shown{}, began{};
    Vec origin{}, angles{}, walked{};
    float yaw{}, modifier{0.05f};
    double phase{};
    int gait{};
    int sequence{-1}, before{-1};   // current and previous animation
    double changed{};               // animtime of the packet that brought it
    Drawn last;
    float frozen{};                 // its 0..256 value, kept for the whole blend
};

struct Twin {
    bool cold{};            // the client was already drawing when the module started to follow it
    unsigned drawn{};       // frames repeated so far, part of the geometry cache key
    ClientClock clock;
    unsigned read{};        // packets the client has read, on the Observer::head scale
    bool begun{}, waiting{};
    Command next;
    PathDelay delay;
    Interpolation interp;
    double lag{};
    std::array<Look,Clients> looks;
};

struct ClientView { Vec origin{}, angles{}; };

// CL_PureOrigin: two entries around cl.time-interp, extrapolated up to 1.2 when
// the next packet is late. Players are stamped with animtime on a 10 ms grid.
// delta.lst sends player animtime in 1/100 s and origin in 1/32 unit, both cut toward zero.
// Valve's engine puts the 1/100 s value on its own grid, Xash3D counts it back from the packet time.
inline double clientStamp(float animtime,double serverTime,bool cs16Client) {
    const double grid=std::trunc(double(animtime)*100.0);
    return cs16Client ? serverTime-(std::trunc(serverTime*100.0)-grid)/100.0 : grid/100.0;
}
// Both engines store a packet for interpolation and notice a new animation only
// when its time stamp is more than a millisecond ahead of the packet before.
inline bool newEntry(double stamp,const Sample &last,int userid) {
    return !last.present || last.userid!=userid || int(float(stamp)*1000.0f)-int(float(last.stamp)*1000.0f)>1;
}
inline Vec clientOrigin(const Vec &v) {
    Vec out=v;
    for (float &x:out) x=unit32(x);
    return out;
}
inline bool clientView(const Observer &obs,unsigned newest,int id,double time,ClientView &view) {
    const auto at=[&](unsigned back)->const Sample * {
        if (back>newest || obs.head-(newest-back)>obs.count) return nullptr;
        const auto &s=obs.frames[(newest-back)%History].state[id];
        return s.present ? &s : nullptr;
    };
    const Sample *late=at(0);
    if (!late) return false;
    const Sample *early=nullptr;
    bool stored=late->entry;
    for (unsigned n=1;n<28;++n) {
        const auto *s=at(n);
        if (!s || s->userid!=late->userid || teleported(s->origin,late->origin)) break;
        if (!stored) { late=s; stored=s->entry; continue; }
        if (!s->entry) continue;
        early=s;
        if (s->stamp<time) break;
        late=s;
        early=nullptr;
    }
    if (!early) {
        view={clientOrigin(late->origin),{late->pose.angles[0],late->pose.angles[1],late->pose.angles[2]}};
        return true;
    }
    const double span=late->stamp-early->stamp;
    const double t=span>0 ? std::clamp((time-early->stamp)/span,0.0,1.2) : 1.0;
    const Vec from=clientOrigin(early->origin),to=clientOrigin(late->origin);
    for (int i=0;i<3;++i) {
        view.origin[i]=float(from[i]+(double(to[i])-from[i])*t);
        view.angles[i]=float(turnOf(early->pose.angles[i]+
            turnOf(double(late->pose.angles[i])-early->pose.angles[i])*t));
    }
    return true;
}

// StudioProcessGait of the Steam, GoldClient and CS16Client client.dll.
inline void strideFrame(Look &look,const ClientView &view,const Pose &pose,const GaitClip &clip,double dt,
                        GaitProfile profile) {
    if (dt<=0) return;
    const Vec step=sub(view.origin,look.walked);
    double moved=std::sqrt(double(step[0])*step[0]+double(step[1])*step[1]+double(step[2])*step[2]);
    const double yaw=view.angles[1];
    // Valve's client.dll restarts the jump. CS16Client does not.
    if (pose.gait==6 && look.gait!=6 && profile!=GaitProfile::CS16Client) look.phase=0;
    look.gait=pose.gait;
    look.walked=view.origin;
    if (moved/dt<5 || (step[0]==0 && step[1]==0)) {
        moved=0;
        double diff=turnOf(yaw-look.yaw);
        if (profile==GaitProfile::CS16Client) {
            look.yaw=float(turnOf(look.yaw+diff*(dt<0.25 ? dt*4 : dt)));
            diff=turnOf(yaw-look.yaw);
            if (std::fabs(diff)>sparta_pose::BackwardsYaw) look.yaw=float(turnOf(look.yaw+180.0));
        } else {
            if (std::fabs(diff)<5) look.modifier=0.05f;
            if (std::fabs(diff)>90) look.modifier=sparta_pose::FastTurnRate;
            const double turn=diff*(dt<0.25 ? dt*look.modifier : dt);
            if (std::fabs(turn)>=(profile==GaitProfile::Legacy ? 1.0 : 0.1))
                look.yaw=float(turnOf(look.yaw+turn));
        }
    } else {
        look.yaw=float(std::atan2(double(step[1]),double(step[0]))*(180.0/sparta_pose::Pi));
        const double diff=turnOf(yaw-look.yaw);
        if (std::fabs(diff)>sparta_pose::BackwardsYaw) {
            look.yaw=float(turnOf(look.yaw+180.0));
            moved=-moved;
        }
    }
    if (clip.frames<1 || !std::isfinite(clip.fps) || !std::isfinite(clip.stride)) { look.phase=0; return; }
    look.phase+=clip.stride>0 ? moved/clip.stride*clip.frames : double(clip.fps)*dt*pose.framerate;
    if (std::fabs(look.phase)>=clip.frames) look.phase=std::fmod(look.phase,double(clip.frames));
    if (look.phase<0) look.phase+=clip.frames;
    if (!(look.phase>=0 && look.phase<clip.frames)) look.phase=0;
}

// One rendered frame. The clip is asked for only when a target is drawn.
template <class Find>
inline void renderFrame(Twin &twin,const Observer &obs,const Command &cmd,GaitProfile profile,Find find) {
    twin.clock.advance(cmd.seconds,profile);
    // The engine drops the packets it has already read, so only move forward.
    if (obs.head-twin.read>obs.count) twin.read=obs.head-obs.count;
    for (;twin.read<obs.head;++twin.read) {
        const auto &f=obs.frames[twin.read%History];
        if (f.time>cmd.acknowledged+0.0005) break;
        twin.clock.packet(f.serverTime);
        twin.begun=true;
        for (int id=0;id<Clients;++id) {
            const auto &s=f.state[id];
            if (!s.present || !s.drawn) continue;
            auto &look=twin.looks[id];
            if (look.userid!=s.userid) { look={}; look.userid=s.userid; }
            if (look.sequence==s.pose.sequence) continue;
            if (look.sequence>=0 && s.entry) {      // otherwise it switches without a blend
                look.before=look.sequence;
                look.changed=s.stamp;
                look.frozen=look.last.value();
            }
            look.sequence=s.pose.sequence;
        }
    }
    ++twin.drawn;
    if (!twin.begun || !twin.read || obs.head-(twin.read-1)>obs.count) return;
    const unsigned newest=twin.read-1;
    const auto &frame=obs.frames[newest%History];
    for (int id=0;id<Clients;++id) {
        auto &look=twin.looks[id];
        const auto &s=frame.state[id];
        look.shown=false;
        if (!s.present || !s.drawn) continue;
        if (look.userid!=s.userid) continue;
        const bool first=!look.began;
        look.began=true;
        ClientView view;
        if (!clientView(obs,newest,id,twin.clock.time-cmd.interp,view)) continue;
        look.origin=view.origin;
        look.angles=view.angles;
        look.shown=true;
        // A new client starts from zeros. For a running one the direction of view
        // is the best guess until the target moves.
        if (first && twin.cold) { look.walked=view.origin; look.yaw=view.angles[1]; }
        const Clips clips=find(id,s.pose);
        if (s.pose.gait>0) strideFrame(look,view,s.pose,clips.gait,twin.clock.step(),profile);
        else look.gait=0;
        // While a blend runs the client keeps the frame it froze at the start.
        if (look.before<0 || twin.clock.time>=look.changed+sparta_pose::TransitionSeconds)
            look.last={s.pose.frame,s.pose.framerate,clips.body.fps,twin.clock.time-s.stamp,
                       clips.body.frames,clips.looping};
    }
    twin.cold=false;
}

// A command is created before its own frame is drawn. The shooter therefore
// aimed at the frame before it, and that is the state kept while it runs.
template <class Find>
inline void commandStart(Twin &twin,const Observer &obs,Command cmd,GaitProfile profile,Find find) {
    cmd.floor=cmd.acknowledged;
    if (!std::isfinite(cmd.seconds) || cmd.seconds<0 || !std::isfinite(cmd.acknowledged) || !std::isfinite(cmd.interp)) return;
    if (twin.waiting && twin.next.seed==cmd.seed) { twin.next.seconds+=cmd.seconds; return; }
    if (twin.waiting) {
        // The client sends before it reads, so the frame before may use packets
        // that only this command acknowledges.
        // Two commands of one network packet share its acknowledgement: the first
        // was made one frame earlier and proves nothing newer than the packet before.
        const bool together=cmd.received-twin.next.received<0.0005;
        const double known=together && cmd.acknowledged-twin.next.acknowledged<0.0005 ?
            twin.next.floor : twin.next.acknowledged;
        const double sent=twin.next.received-(together ? cmd.seconds : 0.0);
        cmd.floor=known;
        twin.next.acknowledged=std::max(known,cmd.acknowledged);
        const unsigned n=std::min(obs.count,32u);
        const double delay=n>1 ? twin.delay.value((obs.frames[(obs.head-1)%History].time-
            obs.frames[(obs.head-n)%History].time)/(n-1),cmd.seconds,
            profile==GaitProfile::CS16Client ? 0.0 : 0.001) : -1;
        if (delay>=0) twin.next.acknowledged=std::clamp(sent-delay,known,twin.next.acknowledged);
        renderFrame(twin,obs,twin.next,profile,find);
    }
    twin.delay.add(cmd.received-cmd.acknowledged);
    twin.next=cmd;
    twin.waiting=true;
}

// Replace the packet estimate with the frame the shooter saw. The rewound origin
// stays with the engine.
inline bool seenPose(const Twin &twin,const Observer &obs,int id,int uid,int index,const Model *m,Pair &pair) {
    if (!m || !twin.begun || !twin.read || obs.head-(twin.read-1)>obs.count) return false;
    const unsigned newest=twin.read-1;
    const auto &look=twin.looks[id];
    const auto &s=obs.frames[newest%History].state[id];
    if (!look.shown || look.userid!=uid || !compatible(s,uid,index)) return false;
    Pose p=s.pose;
    if (p.sequence<0 || p.sequence>=int(m->seq.size()) || p.gait<=0 || p.gait>=int(m->seq.size())) return false;
    const auto &sq=m->seq[size_t(p.sequence)];
    p.frame=sparta_pose::advanceFrame(p.frame,p.framerate,twin.clock.time-s.stamp,sq.numframes,sq.fps,
                                      (sq.flags&STUDIO_LOOPING)!=0);
    for (int i=0;i<3;++i) p.angles[i]=look.angles[i];
    p.gaitYaw=look.yaw;
    p.gaitFrame=float(look.phase);
    if (p.gaitFrame>=m->seq[size_t(p.gait)].numframes) p.gaitFrame=0;
    p.hasGaitYaw=p.hasGaitFrame=true;
    pair={};
    pair.older=pair.newer=p;
    pair.olderTime=pair.newerTime=obs.frames[newest%History].time;
    const double age=twin.clock.time-look.changed;
    if (look.before>=0 && look.before<int(m->seq.size()) && age<sparta_pose::TransitionSeconds) {
        // The old animation borrows everything but its frame from the current pose.
        pair.previous=p;
        pair.previous.sequence=look.before;
        pair.previous.frame=look.frozen;
        pair.previousWeight=float(std::clamp(1.0-age/sparta_pose::TransitionSeconds,0.0,1.0));
    }
    return true;
}

} // namespace sparta_mm
