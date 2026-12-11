// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#pragma push_macro("vec3_t")
#undef vec3_t
#define vec3_t sparta_mdl_vec3_t
using sparta_mdl_vec3_t=float[3];
#include <studio.h>
#pragma pop_macro("vec3_t")
#include "pose.hpp"

namespace sparta_mm {
using Vec = std::array<float, 3>;
using Quat = std::array<float, 4>;
using Bytes = std::vector<unsigned char>;
using sparta_pose::Pose;
using sparta_pose::Pair;

constexpr int ModelBoxes = 128;
constexpr int ShieldGroup = 8;
constexpr float TraceEpsilon = 1.0f / 32.0f;

inline float dot(const Vec &a, const Vec &b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}
inline Vec sub(const Vec &a, const Vec &b) {
    return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
}
inline Vec cross(const Vec &a,const Vec &b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
inline Vec lerp(const Vec &a, const Vec &b, float t) {
    return {a[0]+(b[0]-a[0])*t, a[1]+(b[1]-a[1])*t, a[2]+(b[2]-a[2])*t};
}
inline bool finite(const Vec &v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}
template<class T> Vec xyz(const T &v) { return {v[0], v[1], v[2]}; }

inline Quat quat(const float *r) {
    const float sx=std::sin(r[0]*0.5f), cx=std::cos(r[0]*0.5f);
    const float sy=std::sin(r[1]*0.5f), cy=std::cos(r[1]*0.5f);
    const float sz=std::sin(r[2]*0.5f), cz=std::cos(r[2]*0.5f);
    return {sx*cy*cz-cx*sy*sz, cx*sy*cz+sx*cy*sz,
            cx*cy*sz-sx*sy*cz, cx*cy*cz+sx*sy*sz};
}
inline Quat slerp(const Quat &a, const Quat &b, float t) {
    float d=0;
    for (int i=0; i<4; ++i) d+=a[i]*b[i];
    const bool flip=d<0;
    d=std::clamp(std::fabs(d), 0.0f, 1.0f);
    float p=1-t, q=t;
    if (d<0.9995f) {
        const float theta=std::acos(d), sinTheta=std::sin(theta);
        p=std::sin((1-t)*theta)/sinTheta;
        q=std::sin(t*theta)/sinTheta;
    }
    if (flip) q=-q;
    Quat out{};
    float n=0;
    for (int i=0; i<4; ++i) { out[i]=p*a[i]+q*b[i]; n+=out[i]*out[i]; }
    if (n>0) for (auto &v:out) v/=std::sqrt(n);
    return out;
}

struct Matrix { Vec r[3], t; };
inline Matrix matrix(const Quat &q, const Vec &t) {
    const float x=q[0], y=q[1], z=q[2], w=q[3];
    return {{{1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)},
             {2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)},
             {2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)}}, t};
}
inline Matrix concat(const Matrix &a, const Matrix &b) {
    Matrix r{};
    for (int i=0; i<3; ++i) {
        for (int j=0; j<3; ++j)
            r.r[i][j]=a.r[i][0]*b.r[0][j]+a.r[i][1]*b.r[1][j]+a.r[i][2]*b.r[2][j];
        r.t[i]=dot(a.r[i],b.t)+a.t[i];
    }
    return r;
}

template<class T> bool read(const Bytes &raw, size_t offset, T &out) {
    if (offset>raw.size() || sizeof(T)>raw.size()-offset) return false;
    std::memcpy(&out, raw.data()+offset, sizeof(T));
    return true;
}
template<class T> bool table(const Bytes &raw, int off, int count, int limit, std::vector<T> &out) {
    if (count<0 || count>limit || off<0 || size_t(off)>raw.size() ||
        size_t(count)>(raw.size()-off)/sizeof(T)) return false;
    if (count && size_t(off)<sizeof(studiohdr_t)) return false;
    out.resize(count);
    if (count) std::memcpy(out.data(), raw.data()+off, count*sizeof(T));
    return true;
}

struct Model {
    Bytes data[MAXSTUDIOGROUPS];
    std::vector<mstudiobone_t> bones;
    std::vector<mstudiobonecontroller_t> controls;
    std::vector<mstudiobbox_t> boxes;
    std::vector<mstudioseqdesc_t> seq;
    std::vector<mstudioseqgroup_t> groups;
    bool lower[MAXSTUDIOBONES]{};
    float radius{};

    bool parse(Bytes raw) {
        static_assert(sizeof(studiohdr_t)==244 && sizeof(mstudiobone_t)==112 &&
            sizeof(mstudioseqdesc_t)==176 && sizeof(mstudiobbox_t)==32, "GoldSrc MDL layout");
        studiohdr_t h{};
        if (!read(raw,0,h) || h.id!=0x54534449 || h.version!=10 ||
            h.length<0 || size_t(h.length)!=raw.size() || h.numbones<1 ||
            h.numhitboxes<1 || h.numseq<1 || h.numseqgroups<1 ||
            !table(raw,h.boneindex,h.numbones,MAXSTUDIOBONES,bones) ||
            !table(raw,h.bonecontrollerindex,h.numbonecontrollers,MAXSTUDIOCONTROLLERS,controls) ||
            !table(raw,h.hitboxindex,h.numhitboxes,ModelBoxes,boxes) ||
            !table(raw,h.seqindex,h.numseq,MAXSTUDIOSEQUENCES,seq) ||
            !table(raw,h.seqgroupindex,h.numseqgroups,MAXSTUDIOGROUPS,groups)) return false;
        float controlMax[MAXSTUDIOCONTROLLERS]{};
        for (size_t i=0; i<controls.size(); ++i) {
            const auto &c=controls[i];
            if (c.index<0 || c.index>4 || !std::isfinite(c.start) || !std::isfinite(c.end) ||
                std::fabs(c.start)>4096 || std::fabs(c.end)>4096) return false;
            controlMax[i]=std::max(std::fabs(c.start),std::fabs(c.end))+
                ((c.type&STUDIO_RLOOP) ? 360.0f : 0.0f);
        }
        float reach[MAXSTUDIOBONES]{};
        for (size_t i=0; i<bones.size(); ++i) {
            const auto &b=bones[i];
            if (b.parent < -1 || b.parent >= int(i)) return false;
            Vec bound{};
            for (int axis=0; axis<6; ++axis) {
                const int c=b.bonecontroller[axis];
                if (c < -1 || c>=int(controls.size()) || !std::isfinite(b.value[axis]) ||
                    !std::isfinite(b.scale[axis]) || std::fabs(b.value[axis])>8192 ||
                    std::fabs(b.scale[axis])>8) return false;
                if (axis<3) bound[axis]=std::fabs(b.value[axis])+32768.0f*std::fabs(b.scale[axis])+
                    (c>=0 ? controlMax[c] : 0.0f);
            }
            reach[i]=std::sqrt(dot(bound,bound))+(b.parent<0 ? 0.0f : reach[b.parent]);
        }
        // CS gait replaces lower-body branches, not the spine subtree.
        const char spine[]="Bip01 Spine";
        const char pelvis[]="Bip01 Pelvis";
        bool foundSpine=false;
        bool gaitBranch=true;
        for (size_t i=0; i<bones.size(); ++i) {
            const int parent=bones[i].parent;
            if (!std::strncmp(bones[i].name,spine,sizeof(spine))) { foundSpine=true; gaitBranch=false; }
            else if (parent>=0 && !std::strncmp(bones[parent].name,pelvis,sizeof(pelvis))) gaitBranch=true;
            lower[i]=gaitBranch;
        }
        if (!foundSpine) std::fill_n(lower,bones.size(),false);
        for (const auto &box:boxes) {
            if (box.bone<0 || box.bone>=int(bones.size()) || box.group<0 || box.group>ShieldGroup ||
                !finite(xyz(box.bbmin)) || !finite(xyz(box.bbmax))) return false;
            Vec rad{};
            for (int j=0; j<3; ++j) {
                if (box.bbmin[j]>box.bbmax[j]) return false;
                rad[j]=std::max(std::fabs(box.bbmin[j]),std::fabs(box.bbmax[j]));
                if (rad[j]>4096) return false;
            }
            radius=std::max(radius,reach[box.bone]+std::sqrt(dot(rad,rad)));
        }
        data[0]=std::move(raw);
        return true;
    }
};

// Parse only the channels needed at the requested frame. No pointer is derived
// from an MDL offset until its full record fits in the loaded file.
inline bool channel(const Bytes &raw, size_t row, uint16_t offset, int frame, float &value) {
    value=0;
    if (!offset) return true;
    size_t at=row+offset;
    while (at+2<=raw.size()) {
        int valid=raw[at], total=raw[at+1];
        if (!valid || valid>total || size_t(valid)>(raw.size()-at-2)/2) return false;
        if (frame<total) {
            int16_t sample{};
            if (!read(raw,at+size_t(std::min(frame+1,valid))*2,sample)) return false;
            value=sample;
            return true;
        }
        frame-=total;
        at+=size_t(valid+1)*2;
    }
    return false;
}

struct BonePose { Quat rot; Vec pos; };
using Skeleton=std::array<BonePose,MAXSTUDIOBONES>;
inline void mix(Skeleton &a,const Skeleton &b,int n,float t) {
    for (int i=0; i<n; ++i) {
        a[i].pos=lerp(a[i].pos,b[i].pos,t);
        a[i].rot=slerp(a[i].rot,b[i].rot,t);
    }
}
inline bool sample(const Model &m,const mstudioseqdesc_t &s,float frame,
                   const Pose &pose,const unsigned char blend[2],Skeleton &out) {
    if (s.numframes<1 || s.numframes>65535 || s.seqgroup<0 || s.seqgroup>=int(m.groups.size()) ||
        s.animindex<0 || !std::isfinite(frame)) return false;
    const auto &raw=m.data[s.seqgroup];
    const size_t n=m.bones.size(), off=size_t(s.animindex);
    sparta_pose::Blend plan{};
    if (!sparta_pose::blendPlan(s.numblends,blend[0],blend[1],plan) ||
        off<(s.seqgroup ? sizeof(studioseqhdr_t) : sizeof(studiohdr_t)) || off>raw.size() ||
        n*size_t(s.numblends)>(raw.size()-off)/sizeof(mstudioanim_t)) return false;
    const float f=std::clamp(frame,0.0f,float(s.numframes-1));
    const int a=int(f), b=std::min(a+1,s.numframes-1);
    const float frac=f-float(a);
    float adjust[MAXSTUDIOCONTROLLERS]{};
    for (size_t i=0; i<m.controls.size(); ++i) {
        const auto &c=m.controls[i];
        const float byte=c.index<4 ? pose.controllers[c.index] : 0;
        float d=(c.type&STUDIO_RLOOP) ? c.start+byte*(360.0f/256.0f)
                                     : c.start+(c.end-c.start)*(byte/255.0f);
        if (c.type&(STUDIO_XR|STUDIO_YR|STUDIO_ZR)) d*=float(sparta_pose::Pi/180);
        adjust[i]=d;
    }
    Skeleton results[4];
    for (int j=0; j<plan.samples; ++j) for (size_t i=0; i<n; ++i) {
        const size_t row=off+(size_t(plan.indices[j])*n+i)*sizeof(mstudioanim_t);
        mstudioanim_t anim{};
        if (!read(raw,row,anim)) return false;
        const auto &bone=m.bones[i];
        float va[6],vb[6];
        for (int k=0; k<6; ++k) {
            float v=0,w=0;
            if (!channel(raw,row,anim.offset[k],a,v)) return false;
            if (b==a || frac==0) w=v;
            else if (!channel(raw,row,anim.offset[k],b,w)) return false;
            const float d=bone.bonecontroller[k]>=0 ? adjust[bone.bonecontroller[k]] : 0;
            va[k]=bone.value[k]+v*bone.scale[k]+d;
            vb[k]=bone.value[k]+w*bone.scale[k]+d;
        }
        auto &dst=results[j][i];
        dst.rot=slerp(quat(va+3),quat(vb+3),frac);
        dst.pos=lerp({va[0],va[1],va[2]},{vb[0],vb[1],vb[2]},frac);
        if (s.motionbone==int(i)) for (int k=0; k<3; ++k)
            if (s.motiontype&(1<<k)) dst.pos[k]=0;
    }
    if (plan.samples>1) mix(results[0],results[1],int(n),plan.x);
    if (plan.samples==4) {
        mix(results[2],results[3],int(n),plan.x);
        mix(results[0],results[2],int(n),plan.y);
    }
    std::copy_n(results[0].begin(),n,out.begin());
    return true;
}

struct Geometry { std::array<Matrix,MAXSTUDIOBONES> xform; bool skipShield; };
inline bool geometry(const Model &m,const Pair &pair,const Vec &origin,Geometry &g) {
    if (!sparta_pose::valid(pair.older,pair.older.model,int(m.seq.size())) || !finite(origin)) return false;
    const auto &older=m.seq[pair.older.sequence];
    const int gaitFrames=pair.older.gait>0 && pair.older.gait<int(m.seq.size()) ?
        m.seq[pair.older.gait].numframes : 0;
    Pose pose;
    if (!sparta_pose::select(pair,pair.older.model,int(m.seq.size()),(older.flags&STUDIO_LOOPING)!=0,
                            pose,older.numframes,older.fps,gaitFrames)) return false;
    const auto &s=m.seq[pose.sequence];
    const bool gait=s.numblends==9 && pose.gait>0 && pose.gait<int(m.seq.size()) &&
                    pose.sequence<101 && pose.sequence!=8 && pose.sequence!=9;
    const float yaw=gait ? (pose.hasGaitYaw ? pose.gaitYaw :
        sparta_pose::inferGaitYawFromBlend(pose.angles[1],pose.blends[0])) : pose.angles[1];
    auto blendFor=[&](const Pose &p,const mstudioseqdesc_t &sq) {
        std::array<unsigned char,2> ret{p.blends[0],p.blends[1]};
        if (sq.numblends==9) {
            ret[0]=gait ? sparta_pose::encodeYawBlend(p.angles[1],yaw) : 128;
            ret[1]=sparta_pose::encodePitchBlend(p.angles[0]);
        }
        return ret;
    };
    auto blend=blendFor(pose,s);
    Skeleton bones;
    if (!sample(m,s,pose.frame*float(std::max(0,s.numframes-1))/256.0f,pose,blend.data(),bones))
        return false;
    if (pair.previousWeight>0 && pair.previousWeight<=1 &&
        pair.previous.hull==pose.hull && pair.previous.sequence!=pose.sequence &&
        sparta_pose::valid(pair.previous,pose.model,int(m.seq.size()))) {
        const auto &prev=m.seq[pair.previous.sequence];
        const auto pblend=blendFor(pair.previous,prev);
        const float pframe=sparta_pose::advanceFrame(pair.previous.frame,pair.previous.framerate,
            pair.previousElapsed,prev.numframes,prev.fps,(prev.flags&STUDIO_LOOPING)!=0);
        Skeleton prior;
        if (sample(m,prev,pframe*float(std::max(0,prev.numframes-1))/256.0f,
                   pair.previous,pblend.data(),prior))
            mix(bones,prior,int(m.bones.size()),pair.previousWeight);
    }
    if (gait && pose.hasGaitFrame) {
        const auto &gs=m.seq[pose.gait];
        const unsigned char neutral[2]={0,0};
        Skeleton legs;
        if (sample(m,gs,pose.gaitFrame,pose,neutral,legs))
            for (size_t i=0; i<m.bones.size(); ++i) if (m.lower[i]) bones[i]=legs[i];
    }
    constexpr float radians=float(sparta_pose::Pi/180);
    const float rootAngles[3]={pose.angles[2]*radians,0,yaw*radians};
    const Matrix root=matrix(quat(rootAngles),origin);
    for (size_t i=0; i<m.bones.size(); ++i) {
        const auto parent=m.bones[i].parent;
        g.xform[i]=concat(parent<0 ? root : g.xform[parent],matrix(bones[i].rot,bones[i].pos));
    }
    g.skipShield=pose.skipShield;
    return true;
}

struct Hit { float fraction=1; Vec normal{}; int group=0; bool start=false, end=false; };
inline bool clipBox(const Matrix &m, const Vec &start,const Vec &end,
                    const Vec &lo,const Vec &hi,const Vec &ext,Hit &hit) {
    const auto a=sub(start,m.t), b=sub(end,m.t);
    float enter=0, leave=1;
    bool inside=true,insideEnd=true;
    Vec normal{};
    for (int i=0; i<3; ++i) {
        const Vec axis={m.r[0][i],m.r[1][i],m.r[2][i]};
        const float x=dot(a,axis), y=dot(b,axis), d=y-x;
        const float e=std::fabs(axis[0])*ext[0]+std::fabs(axis[1])*ext[1]+std::fabs(axis[2])*ext[2];
        const float l=lo[i]-e, h=hi[i]+e;
        inside&=x>=l && x<=h;
        insideEnd&=y>=l && y<=h;
        if (std::fabs(d)<1e-8f) {
            if (x<l || x>h) return false;
            continue;
        }
        const float hitEntry=(d>0 ? l-x : h-x)/d, hitExit=(d>0 ? h-x : l-x)/d;
        if (hitEntry>enter) {
            enter=hitEntry;
            for (int j=0; j<3; ++j) normal[j]=d>0 ? -axis[j] : axis[j];
        }
        leave=std::min(leave,hitExit);
        if (enter>leave) return false;
    }
    if (enter>=hit.fraction) return false;
    hit.fraction=enter;
    hit.normal=normal;
    hit.start=inside;
    hit.end=insideEnd;
    return true;
}
inline bool trace(const Model &m,const Geometry &g,const Vec &start,const Vec &end,
                  const Vec &ext,Hit &hit) {
    bool used=false;
    for (const auto &box:m.boxes) {
        if (g.skipShield && box.group==ShieldGroup) continue;
        if (clipBox(g.xform[box.bone],start,end,xyz(box.bbmin),xyz(box.bbmax),ext,hit)) {
            hit.group=box.group;
            used=true;
        }
    }
    return used;
}

// Swept AABB vs OBB uses the same 15 separating axes as a static box test.
// Expanding only the OBB faces would accept empty regions at rotated corners.
inline bool sweepBox(const Matrix &m,const Vec &start,const Vec &end,const Vec &lo,
                     const Vec &hi,const Vec &ext,Hit &hit) {
    const Vec axes[3]={{m.r[0][0],m.r[1][0],m.r[2][0]},
                       {m.r[0][1],m.r[1][1],m.r[2][1]},
                       {m.r[0][2],m.r[1][2],m.r[2][2]}};
    const Vec basis[3]={{1,0,0},{0,1,0},{0,0,1}};
    const auto mid=lerp(lo,hi,0.5f);
    const auto half=sub(hi,mid);
    const Vec box={m.t[0]+dot(m.r[0],mid),m.t[1]+dot(m.r[1],mid),m.t[2]+dot(m.r[2],mid)};
    const auto from=sub(start,box), motion=sub(end,start);
    float enter=0, exit=1;
    bool inside=true,insideEnd=true;
    Vec normal{};
    auto axisTest=[&](const Vec &axis) {
        const float n=dot(axis,axis);
        if (n<1e-10f) return true;
        const float x=dot(from,axis), speed=dot(motion,axis);
        const float r=std::fabs(axis[0])*ext[0]+std::fabs(axis[1])*ext[1]+std::fabs(axis[2])*ext[2]+
            std::fabs(dot(axes[0],axis))*half[0]+std::fabs(dot(axes[1],axis))*half[1]+
            std::fabs(dot(axes[2],axis))*half[2];
        inside&=std::fabs(x)<=r;
        insideEnd&=std::fabs(x+speed)<=r;
        if (std::fabs(speed)<1e-8f) return std::fabs(x)<=r;
        const float first=((speed>0 ? -r : r)-x)/speed;
        const float last=((speed>0 ? r : -r)-x)/speed;
        if (first>enter) {
            enter=first;
            const float scale=(speed>0 ? -1.0f : 1.0f)/std::sqrt(n);
            for (int j=0;j<3;++j) normal[j]=axis[j]*scale;
        }
        exit=std::min(exit,last);
        return enter<=exit;
    };
    for (const auto &axis:axes) if (!axisTest(axis)) return false;
    for (const auto &unit:basis) {
        if (!axisTest(unit)) return false;
        for (const auto &axis:axes) if (!axisTest(cross(axis,unit))) return false;
    }
    if (enter>=hit.fraction) return false;
    hit.fraction=enter; hit.normal=normal; hit.start=inside; hit.end=insideEnd;
    return true;
}
inline bool traceHull(const Model &m,const Geometry &g,const Vec &start,const Vec &end,
                      const Vec &ext,Hit &hit) {
    bool used=false;
    for (const auto &box:m.boxes) {
        if (g.skipShield && box.group==ShieldGroup) continue;
        if (sweepBox(g.xform[box.bone],start,end,xyz(box.bbmin),xyz(box.bbmax),ext,hit)) {
            hit.group=box.group;
            used=true;
        }
    }
    return used;
}
} // namespace sparta_mm
