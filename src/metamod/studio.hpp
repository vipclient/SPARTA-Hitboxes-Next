// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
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
constexpr size_t MaxModelFile=32*1024*1024;

inline bool pathOK(std::string_view s) {
    if (s.size()<12 || s.size()>127 || s.substr(0,7)!="models/" ||
        s.substr(s.size()-4)!=".mdl") return false;
    const auto path=s.substr(7,s.size()-11);
    return path.front()!='/' && path.back()!='/' && path.front()!='.' && path.back()!='.' &&
        path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-/.")==path.npos &&
        path.find("//")==path.npos && path.find("..")==path.npos &&
        path.find("/.")==path.npos && path.find("./")==path.npos;
}

inline float dot(const Vec &a, const Vec &b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}
inline Vec sub(const Vec &a, const Vec &b) {
    return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
}
inline Vec cross(const Vec &a, const Vec &b) {
    return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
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
        size_t(count)>(raw.size()-size_t(off))/sizeof(T)) return false;
    if (count && size_t(off)<sizeof(studiohdr_t)) return false;
    out.resize(size_t(count));
    if (count) std::memcpy(out.data(), raw.data()+off, size_t(count)*sizeof(T));
    return true;
}

// GoldSrc R_StudioPlayerBlend mapping for 2-blend sequences.
inline void playerBlend2(const mstudioseqdesc_t &seq, int &blendOut, float &pitchInOut) {
    if (!std::isfinite(pitchInOut)) { blendOut=127; pitchInOut=0.0f; return; }
    const float b=std::trunc(pitchInOut*3.0f);
    if (b<seq.blendstart[0]) {
        blendOut=0;
        pitchInOut-=seq.blendstart[0]/3.0f;
    } else if (b<=seq.blendend[0]) {
        const float diff=seq.blendend[0]-seq.blendstart[0];
        if (diff>=0.1f) {
            blendOut=std::clamp(int((b-seq.blendstart[0])*255.0f/diff),0,255);
            pitchInOut=0.0f;
        } else {
            blendOut=127;
            pitchInOut=0.0f;
        }
    } else {
        blendOut=255;
        pitchInOut-=seq.blendend[0]/3.0f;
    }
}

struct Model {
    Bytes data[MAXSTUDIOGROUPS];
    std::vector<mstudiobone_t> bones;
    std::vector<mstudiobonecontroller_t> controls;
    std::vector<mstudiobbox_t> boxes;
    std::vector<mstudioseqdesc_t> seq;
    std::vector<mstudioseqgroup_t> groups;
    unsigned char activeBones[MAXSTUDIOBONES]{};
    unsigned char lowerBones[MAXSTUDIOBONES]{};
    int activeCount{}, lowerCount{};
    float controlMax[MAXSTUDIOCONTROLLERS]{};
    float radius{};

    bool parseEngine(const void *ptr,size_t resourceSize) {
        if (!ptr || resourceSize<sizeof(studiohdr_t) || resourceSize>MaxModelFile) return false;
        studiohdr_t h{};
        std::memcpy(&h,ptr,sizeof(h));
        if (h.id!=0x54534449 || h.version!=10 || h.length!=int(resourceSize)) return false;
        // ReHLDS Mod_LoadStudioModel expands palettes after texturedataindex.
        // Copy only the unchanged prefix. The engine owns and can evict the buffer.
        int end=h.length;
        if (h.textureindex) {
            if (h.textureindex<int(sizeof(h)) || h.texturedataindex<h.textureindex ||
                h.texturedataindex>h.length || h.numtextures<0 ||
                size_t(h.numtextures)>size_t(h.texturedataindex-h.textureindex)/sizeof(mstudiotexture_t))
                return false;
            end=h.texturedataindex;
        }
        const auto *p=static_cast<const unsigned char *>(ptr);
        return parsePayload(Bytes(p,p+end),h);
    }
    bool parse(Bytes raw) {
        studiohdr_t h{};
        if (!read(raw,0,h) || h.id!=0x54534449 || h.version!=10 ||
            h.length<0 || size_t(h.length)!=raw.size()) return false;
        return parsePayload(std::move(raw),h);
    }
private:
    bool parsePayload(Bytes raw,const studiohdr_t &h) {
        static_assert(sizeof(studiohdr_t)==244 && sizeof(mstudiobone_t)==112 &&
            sizeof(mstudioseqdesc_t)==176 && sizeof(mstudiobbox_t)==32, "GoldSrc MDL layout");
        if (h.numbones<1 ||
            h.numhitboxes<1 || h.numseq<1 || h.numseqgroups<1 ||
            !table(raw,h.boneindex,h.numbones,MAXSTUDIOBONES,bones) ||
            !table(raw,h.bonecontrollerindex,h.numbonecontrollers,MAXSTUDIOCONTROLLERS,controls) ||
            !table(raw,h.hitboxindex,h.numhitboxes,ModelBoxes,boxes) ||
            !table(raw,h.seqindex,h.numseq,MAXSTUDIOSEQUENCES,seq) ||
            !table(raw,h.seqgroupindex,h.numseqgroups,MAXSTUDIOGROUPS,groups)) return false;
        for (const auto &s:seq) {
            if (s.numblends==2 && (!std::isfinite(s.blendstart[0]) || !std::isfinite(s.blendend[0]) ||
                std::fabs(s.blendstart[0])>4096 || std::fabs(s.blendend[0])>4096)) return false;
        }
        for (size_t i=0; i<controls.size(); ++i) {
            const auto &c=controls[i];
            if (c.index<0 || c.index>4 || !std::isfinite(c.start) || !std::isfinite(c.end) ||
                std::fabs(c.start)>4096 || std::fabs(c.end)>4096) return false;
            controlMax[i]=std::max(std::fabs(c.start),std::fabs(c.end))+
                ((c.type&STUDIO_RLOOP) ? 360.0f : 0.0f);
        }
        for (size_t i=0; i<bones.size(); ++i) {
            const auto &b=bones[i];
            if (b.parent < -1 || b.parent >= int(i)) return false;
            for (int axis=0; axis<6; ++axis) {
                const int c=b.bonecontroller[axis];
                if (c < -1 || c>=int(controls.size()) || !std::isfinite(b.value[axis]) ||
                    !std::isfinite(b.scale[axis]) || std::fabs(b.value[axis])>8192 ||
                    std::fabs(b.scale[axis])>8) return false;
            }
        }
        // Build compact hitbox-required bone chain (topologically sorted ascending).
        bool needed[MAXSTUDIOBONES]{};
        for (const auto &box:boxes) {
            if (box.bone<0 || box.bone>=int(bones.size()) || box.group<0 || box.group>ShieldGroup ||
                !finite(xyz(box.bbmin)) || !finite(xyz(box.bbmax))) return false;
            for (int j=0; j<3; ++j) {
                if (box.bbmin[j]>box.bbmax[j]) return false;
                if (std::max(std::fabs(box.bbmin[j]),std::fabs(box.bbmax[j]))>4096) return false;
            }
            for (int b=box.bone; b>=0 && !needed[b]; b=bones[size_t(b)].parent)
                needed[b]=true;
        }
        // CS gait replaces lower-body branches, not the spine subtree.
        const char spine[]="Bip01 Spine";
        const char pelvis[]="Bip01 Pelvis";
        bool foundSpine=false;
        bool gaitBranch=true;
        activeCount=lowerCount=0;
        for (size_t i=0; i<bones.size(); ++i) {
            const int parent=bones[i].parent;
            if (!std::strncmp(bones[i].name,spine,sizeof(spine))) { foundSpine=true; gaitBranch=false; }
            else if (parent>=0 && !std::strncmp(bones[size_t(parent)].name,pelvis,sizeof(pelvis))) gaitBranch=true;
            if (!needed[i]) continue;
            activeBones[activeCount++]=static_cast<unsigned char>(i);
            if (gaitBranch) lowerBones[lowerCount++]=static_cast<unsigned char>(i);
        }
        if (!foundSpine) lowerCount=0;
        if (activeCount<=0) return false;
        data[0]=std::move(raw);
        finalizeBounds();
        return true;
    }

public:
    // Recompute tight coarse radius by scanning actual RLE position channels on activeBones
    // across all loaded sequence groups. Falls back safely to 32768*scale if any sequence is unreadable.
    void finalizeBounds() {
        double maxAnim[MAXSTUDIOBONES][3]{};
        bool fallbackFullScale=false;
        const size_t nb=bones.size();
        for (size_t sIdx=0; sIdx<seq.size() && !fallbackFullScale; ++sIdx) {
            const auto &s=seq[sIdx];
            if (s.seqgroup<0 || s.seqgroup>=int(groups.size()) || s.numframes<1 ||
                s.numframes>65535 || s.numblends<1 || s.numblends>9 || s.animindex<0) {
                fallbackFullScale=true; break;
            }
            const auto &raw=data[s.seqgroup];
            const size_t minOff=s.seqgroup ? sizeof(studioseqhdr_t) : sizeof(studiohdr_t);
            const size_t off=size_t(s.animindex);
            if (raw.empty() || off<minOff || off>raw.size() ||
                nb*size_t(s.numblends)>(raw.size()-off)/sizeof(mstudioanim_t)) {
                fallbackFullScale=true; break;
            }
            for (int bl=0; bl<s.numblends && !fallbackFullScale; ++bl) {
                for (int c=0; c<activeCount && !fallbackFullScale; ++c) {
                    const int bi=activeBones[c];
                    const size_t row=off+(size_t(bl)*nb+size_t(bi))*sizeof(mstudioanim_t);
                    mstudioanim_t anim{};
                    if (!read(raw,row,anim)) { fallbackFullScale=true; break; }
                    for (int axis=0; axis<3; ++axis) {
                        if (!anim.offset[axis]) continue;
                        size_t at=row+anim.offset[axis];
                        int f=0;
                        while (f<s.numframes) {
                            if (at+2>raw.size()) { fallbackFullScale=true; break; }
                            const int valid=raw[at], total=raw[at+1];
                            if (valid<=0 || total<=0 || valid>total || size_t(valid)>(raw.size()-at-2)/2) {
                                fallbackFullScale=true; break;
                            }
                            for (int k=1; k<=valid; ++k) {
                                int16_t sample{};
                                if (!read(raw,at+size_t(k)*2,sample)) { fallbackFullScale=true; break; }
                                const double v=std::fabs(double(sample));
                                if (v>maxAnim[bi][axis]) maxAnim[bi][axis]=v;
                            }
                            if (fallbackFullScale) break;
                            at+=size_t(valid+1)*2;
                            f+=total;
                        }
                        if (fallbackFullScale) break;
                    }
                }
            }
        }
        double reach[MAXSTUDIOBONES]{};
        for (int c=0; c<activeCount; ++c) {
            const int i=activeBones[c];
            const auto &b=bones[size_t(i)];
            double sq=0.0;
            for (int axis=0; axis<3; ++axis) {
                const int ctrl=b.bonecontroller[axis];
                const double animBound=fallbackFullScale ? 32768.0 : maxAnim[i][axis];
                const double lim=std::fabs(double(b.value[axis]))+animBound*std::fabs(double(b.scale[axis]))+
                    (ctrl>=0 ? double(controlMax[ctrl]) : 0.0);
                sq+=lim*lim;
            }
            reach[i]=std::sqrt(sq)+(b.parent<0 ? 0.0 : reach[b.parent]);
        }
        double r=0.0;
        for (const auto &box:boxes) {
            double sq=0.0;
            for (int j=0; j<3; ++j) {
                const double e=std::max(std::fabs(double(box.bbmin[j])),std::fabs(double(box.bbmax[j])));
                sq+=e*e;
            }
            const double lim=reach[box.bone]+std::sqrt(sq);
            if (lim>r) r=lim;
        }
        radius=static_cast<float>(r*1.01+2.0);
    }
};

// Single-pass RLE channel decompression for adjacent frames a and b (b == a or b == a + 1).
// No pointer is derived from an MDL offset until its full record fits in the loaded file.
inline bool channelPair(const Bytes &raw, size_t row, uint16_t offset, int a, int b, float &va, float &vb) {
    va=0; vb=0;
    if (!offset) return true;
    size_t at=row+offset;
    int frame=a;
    while (at+2<=raw.size()) {
        const int valid=raw[at], total=raw[at+1];
        if (!valid || valid>total || size_t(valid)>(raw.size()-at-2)/2) return false;
        if (frame<total) {
            int16_t s0{};
            if (!read(raw,at+size_t(std::min(frame+1,valid))*2,s0)) return false;
            va=float(s0);
            if (b<=a) { vb=va; return true; }
            const int nextFrame=frame+(b-a);
            if (nextFrame<total) {
                int16_t s1{};
                if (!read(raw,at+size_t(std::min(nextFrame+1,valid))*2,s1)) return false;
                vb=float(s1);
                return true;
            }
            // Frame b crosses into the immediately following span (b == a + 1 -> offset 0 in next span).
            at+=size_t(valid+1)*2;
            if (at+2>raw.size()) return false;
            const int nv=raw[at], nt=raw[at+1];
            if (!nv || nv>nt || size_t(nv)>(raw.size()-at-2)/2) return false;
            int16_t s1{};
            if (!read(raw,at+2,s1)) return false;
            vb=float(s1);
            return true;
        }
        frame-=total;
        at+=size_t(valid+1)*2;
    }
    return false;
}

struct BonePose { Quat rot; Vec pos; };
using Skeleton=std::array<BonePose,MAXSTUDIOBONES>;
inline void mixChain(Skeleton &a,const Skeleton &b,const unsigned char *chain,int count,float t) {
    for (int c=0; c<count; ++c) {
        const int i=chain[c];
        a[i].pos=lerp(a[i].pos,b[i].pos,t);
        a[i].rot=slerp(a[i].rot,b[i].rot,t);
    }
}
inline bool sample(const Model &m,const mstudioseqdesc_t &s,float frame,
                   const Pose &pose,const unsigned char blend[2],Skeleton &out,bool lowerOnly=false,
                   const Pair *between=nullptr) {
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
        float val=c.index<4 ? float(pose.controllers[c.index]) : 0.0f;
        if (between && c.index<4) {
            float delta=float(between->newer.controllers[c.index])-val;
            if (c.type&STUDIO_RLOOP) {
                if (delta>128) delta-=256;
                else if (delta<-128) delta+=256;
            }
            val+=delta*between->fraction;
            if (val<0) val+=256;
            else if (val>=256) val-=256;
        }
        float d=(c.type&STUDIO_RLOOP) ? c.start+val*(360.0f/256.0f)
                                     : c.start+(c.end-c.start)*(val/255.0f);
        if (c.type&(STUDIO_XR|STUDIO_YR|STUDIO_ZR)) d*=float(sparta_pose::Pi/180);
        adjust[i]=d;
    }
    // Multi-blend gait sequences must only mix the bones that were sampled.
    const unsigned char *chain=lowerOnly ? m.lowerBones : m.activeBones;
    const int count=lowerOnly ? m.lowerCount : m.activeCount;
    auto sampleInto=[&](int blendIdx,Skeleton &dstSkel) -> bool {
        for (int c=0; c<count; ++c) {
            const int i=chain[c];
            const size_t row=off+(size_t(blendIdx)*n+size_t(i))*sizeof(mstudioanim_t);
            mstudioanim_t anim{};
            if (!read(raw,row,anim)) return false;
            const auto &bone=m.bones[size_t(i)];
            float va[6], vb[6];
            for (int k=0; k<6; ++k) {
                float v=0, w=0;
                if (!channelPair(raw,row,anim.offset[k],a,(frac==0.0f ? a : b),v,w)) return false;
                const float d=bone.bonecontroller[k]>=0 ? adjust[bone.bonecontroller[k]] : 0;
                va[k]=bone.value[k]+v*bone.scale[k]+d;
                vb[k]=bone.value[k]+w*bone.scale[k]+d;
            }
            auto &dst=dstSkel[i];
            if (frac==0.0f || (va[3]==vb[3] && va[4]==vb[4] && va[5]==vb[5]))
                dst.rot=quat(va+3);
            else
                dst.rot=slerp(quat(va+3),quat(vb+3),frac);
            dst.pos=frac==0.0f ? Vec{va[0],va[1],va[2]} : lerp({va[0],va[1],va[2]},{vb[0],vb[1],vb[2]},frac);
            if (s.motionbone==i) for (int k=0; k<3; ++k)
                if (s.motiontype&(1<<k)) dst.pos[k]=0;
        }
        return true;
    };

    if (!sampleInto(plan.indices[0],out)) return false;
    if (plan.samples>1) {
        Skeleton s1;
        if (!sampleInto(plan.indices[1],s1)) return false;
        mixChain(out,s1,chain,count,plan.x);
    }
    if (plan.samples==4) {
        Skeleton s2, s3;
        if (!sampleInto(plan.indices[2],s2) || !sampleInto(plan.indices[3],s3)) return false;
        mixChain(s2,s3,chain,count,plan.x);
        mixChain(out,s2,chain,count,plan.y);
    }
    return true;
}

struct Geometry {
    std::array<Matrix,MAXSTUDIOBONES> xform;
    sparta_pose::Bounds bounds{};
    bool skipShield{};
};
inline bool geometry(const Model &m,const Pair &pair,const Vec &origin,Geometry &g) {
    if (!sparta_pose::valid(pair.older,pair.older.model,int(m.seq.size())) || !finite(origin)) return false;
    const auto &older=m.seq[size_t(pair.older.sequence)];
    const auto &gait=m.seq[size_t(pair.older.gait)];
    Pose pose;
    if (!sparta_pose::select(pair,pair.older.model,int(m.seq.size()),(older.flags&STUDIO_LOOPING)!=0,
                            pose,older.numframes,older.fps,gait.numframes,gait.fps,
                            gait.linearmovement[0])) return false;
    const auto &s=m.seq[size_t(pose.sequence)];
    // CS 1.6 client.dll (StudioSetupBones) overlays lower-body gaitsequence for ALL living
    // sequences (< 101, != swim 8/9) -- including 1-blend reload and C4 planting sequences.
    const bool applyGait=pose.gait>0 && pose.gait<int(m.seq.size()) &&
                         pose.sequence<101 && pose.sequence!=8 && pose.sequence!=9;

    // CS 1.6 client.dll subtracts 26 (clamped at 0) from blending[0] while Shift-walking (seq 3).
    auto applyWalkOffset=[](unsigned char b,int gaitSeq) -> unsigned char {
        if (gaitSeq==3) return b>26 ? static_cast<unsigned char>(b-26) : 0;
        return b;
    };

    float rootPitch=0.0f;
    float yaw=pose.angles[1];
    std::array<unsigned char,2> blend{pose.blends[0],pose.blends[1]};
    if (applyGait) {
        if (pose.hasGaitYaw) {
            yaw=pose.gaitYaw;
            if (s.numblends==9) {
                blend[0]=applyWalkOffset(sparta_pose::encodeYawBlend(pose.angles[1],yaw),pose.gait);
                blend[1]=sparta_pose::encodePitchBlend(pose.angles[0]);
            }
        } else if (pose.blends[0]==0 && pose.blends[1]==0) {
            // Uninitialized blends on idle/bot/first-frame entities must never rotate -90 deg.
            yaw=sparta_pose::wrap180(pose.angles[1]);
            if (s.numblends==9) {
                blend[0]=applyWalkOffset(128,pose.gait);
                blend[1]=sparta_pose::encodePitchBlend(pose.angles[0]);
            }
        } else if (s.numblends==9) {
            yaw=sparta_pose::inferGaitYawFromBlend(pose.angles[1],pose.blends[0]);
            blend[0]=applyWalkOffset(blend[0],pose.gait);
            blend[1]=sparta_pose::encodePitchBlend(pose.angles[0]);
        }
        if (s.numblends==2) {
            int b0=127;
            float pitch=pose.angles[0];
            playerBlend2(s,b0,pitch);
            blend[0]=static_cast<unsigned char>(b0);
            rootPitch=-pitch;
        }
    } else if (s.numblends==9) {
        blend[0]=128;
        blend[1]=sparta_pose::encodePitchBlend(pose.angles[0]);
    } else if (s.numblends==2) {
        int b0=127;
        float pitch=pose.angles[0];
        playerBlend2(s,b0,pitch);
        blend[0]=static_cast<unsigned char>(b0);
        rootPitch=-pitch;
    } else if (pose.hasGaitYaw && pose.gait>0) {
        yaw=pose.gaitYaw;
    }

    const Pair *between=pair.fraction>0 && pair.fraction<1 &&
        sparta_pose::sameClip(pair,(older.flags&STUDIO_LOOPING)!=0) ? &pair : nullptr;
    Skeleton bones;
    if (!sample(m,s,pose.frame*float(std::max(0,s.numframes-1))/256.0f,pose,blend.data(),bones,false,between))
        return false;
    if (pair.previousWeight>0 && pair.previousWeight<=1 &&
        pair.previous.hull==pose.hull && pair.previous.sequence!=pose.sequence &&
        sparta_pose::valid(pair.previous,pose.model,int(m.seq.size()))) {
        const auto &prev=m.seq[size_t(pair.previous.sequence)];
        std::array<unsigned char,2> pblend{pair.previous.blends[0],pair.previous.blends[1]};
        if (prev.numblends==9) {
            if (applyGait) {
                const float pyaw=pair.previous.hasGaitYaw ? pair.previous.gaitYaw : yaw;
                pblend[0]=applyWalkOffset(sparta_pose::encodeYawBlend(pair.previous.angles[1],pyaw),
                                          pair.previous.gait>0 ? pair.previous.gait : pose.gait);
            } else {
                pblend[0]=128;
            }
            pblend[1]=sparta_pose::encodePitchBlend(pair.previous.angles[0]);
        } else if (prev.numblends==2) {
            int b0=127;
            float pitch=pair.previous.angles[0];
            playerBlend2(prev,b0,pitch);
            pblend[0]=static_cast<unsigned char>(b0);
        }
        const float pframe=sparta_pose::advanceFrame(pair.previous.frame,pair.previous.framerate,
            pair.previousElapsed,prev.numframes,prev.fps,(prev.flags&STUDIO_LOOPING)!=0);
        Skeleton prior;
        if (sample(m,prev,pframe*float(std::max(0,prev.numframes-1))/256.0f,
                   pair.previous,pblend.data(),prior))
            mixChain(bones,prior,m.activeBones,m.activeCount,pair.previousWeight);
    }
    if (applyGait && m.lowerCount>0) {
        // Always apply lower-body gaitsequence (matching CS 1.6 client.dll StudioCalcRotations wrap).
        const auto &gs=m.seq[size_t(pose.gait)];
        const unsigned char neutral[2]={0,0};
        float gf=0.0f;
        if (pose.hasGaitFrame && gs.numframes>1 && std::isfinite(pose.gaitFrame)) {
            const double span=double(gs.numframes);
            double w=std::fmod(double(pose.gaitFrame),span);
            if (w<0.0) w+=span;
            if (w>double(gs.numframes-1)) w=0.0;
            gf=static_cast<float>(std::clamp(w,0.0,double(gs.numframes-1)));
        }
        if (!sample(m,gs,gf,pose,neutral,bones,true,between)) return false;
    }
    constexpr float radians=float(sparta_pose::Pi/180);
    const float rootAngles[3]={pose.angles[2]*radians,rootPitch*radians,yaw*radians};
    const Matrix root=matrix(quat(rootAngles),origin);
    for (int c=0; c<m.activeCount; ++c) {
        const int i=m.activeBones[c];
        const auto parent=m.bones[size_t(i)].parent;
        g.xform[i]=concat(parent<0 ? root : g.xform[size_t(parent)],matrix(bones[i].rot,bones[i].pos));
    }
    g.skipShield=pose.skipShield;

    // Build tight world AABB across all active hitboxes for fast 3D slab rejection.
    bool anyBox=false;
    for (const auto &box:m.boxes) {
        if (g.skipShield && box.group==ShieldGroup) continue;
        const auto &xm=g.xform[size_t(box.bone)];
        const float mat[3][4]={
            {xm.r[0][0],xm.r[0][1],xm.r[0][2],xm.t[0]},
            {xm.r[1][0],xm.r[1][1],xm.r[1][2],xm.t[1]},
            {xm.r[2][0],xm.r[2][1],xm.r[2][2],xm.t[2]},
        };
        sparta_pose::Bounds b{};
        if (!sparta_pose::transformedBounds(mat,box.bbmin,box.bbmax,b)) return false;
        if (!anyBox) {
            g.bounds=b;
            anyBox=true;
        } else {
            for (int axis=0; axis<3; ++axis) {
                if (b.lo[axis]<g.bounds.lo[axis]) g.bounds.lo[axis]=b.lo[axis];
                if (b.hi[axis]>g.bounds.hi[axis]) g.bounds.hi[axis]=b.hi[axis];
            }
        }
    }
    return anyBox;
}

struct Hit { double fraction=1; Vec normal{}; int group=0; bool start=false, end=false; double startDistSq=1e30; };

inline double boxStartDistSq(const Matrix &m,const Vec &start,const Vec &lo,const Vec &hi) {
    const double mx=0.5*(double(lo[0])+double(hi[0]));
    const double my=0.5*(double(lo[1])+double(hi[1]));
    const double mz=0.5*(double(lo[2])+double(hi[2]));
    const double cx=double(m.t[0])+double(m.r[0][0])*mx+double(m.r[0][1])*my+double(m.r[0][2])*mz;
    const double cy=double(m.t[1])+double(m.r[1][0])*mx+double(m.r[1][1])*my+double(m.r[1][2])*mz;
    const double cz=double(m.t[2])+double(m.r[2][0])*mx+double(m.r[2][1])*my+double(m.r[2][2])*mz;
    const double dx=double(start[0])-cx, dy=double(start[1])-cy, dz=double(start[2])-cz;
    return dx*dx+dy*dy+dz*dz;
}

inline Vec fallbackNormal(const Vec &start,const Vec &end) {
    const double dx=double(start[0])-double(end[0]);
    const double dy=double(start[1])-double(end[1]);
    const double dz=double(start[2])-double(end[2]);
    const double len=std::sqrt(dx*dx+dy*dy+dz*dz);
    if (len>1e-9) return {float(dx/len),float(dy/len),float(dz/len)};
    return {0.0f,0.0f,1.0f};
}

inline bool recordHit(const Matrix &m,const Vec &start,const Vec &end,const Vec &lo,const Vec &hi,
                      double enter,const Vec &normal,bool hasNormal,bool inside,bool insideEnd,Hit &hit) {
    if (enter>hit.fraction) return false;
    if (enter==hit.fraction) {
        // Point-blank startsolid overlap tie-break: pick the hitbox whose center is closest to start.
        if (!inside || !hit.start) return false;
        const double dSq=boxStartDistSq(m,start,lo,hi);
        if (dSq>=hit.startDistSq) return false;
        hit.startDistSq=dSq;
    } else {
        hit.startDistSq=inside ? boxStartDistSq(m,start,lo,hi) : 1e30;
    }
    hit.fraction=enter;
    hit.normal=hasNormal ? normal : fallbackNormal(start,end);
    hit.start=inside;
    hit.end=insideEnd;
    return true;
}

// Double-precision OBB ray-slab test (matches ReHLDS sv_clienttrace face expansion without 8192u float drift).
inline bool clipBox(const Matrix &m, const Vec &start,const Vec &end,
                    const Vec &lo,const Vec &hi,const Vec &ext,Hit &hit) {
    const double ax=double(start[0])-double(m.t[0]);
    const double ay=double(start[1])-double(m.t[1]);
    const double az=double(start[2])-double(m.t[2]);
    const double bx=double(end[0])-double(m.t[0]);
    const double by=double(end[1])-double(m.t[1]);
    const double bz=double(end[2])-double(m.t[2]);
    double enter=0.0, leave=1.0;
    bool inside=true, insideEnd=true;
    Vec normal{};
    bool hasNormal=false;
    for (int i=0; i<3; ++i) {
        const double ux=double(m.r[0][i]), uy=double(m.r[1][i]), uz=double(m.r[2][i]);
        const double x=ax*ux+ay*uy+az*uz;
        const double y=bx*ux+by*uy+bz*uz;
        const double d=y-x;
        const double e=std::fabs(ux)*double(ext[0])+std::fabs(uy)*double(ext[1])+std::fabs(uz)*double(ext[2]);
        const double l=double(lo[i])-e, h=double(hi[i])+e;
        inside&=x>=l && x<=h;
        insideEnd&=y>=l && y<=h;
        if (std::fabs(d)<1e-12) {
            if (x<l || x>h) return false;
            continue;
        }
        const double hitEntry=(d>0.0 ? l-x : h-x)/d;
        const double hitExit=(d>0.0 ? h-x : l-x)/d;
        if (hitEntry>enter) {
            enter=hitEntry;
            const float sign=d>0.0 ? -1.0f : 1.0f;
            normal={float(ux)*sign,float(uy)*sign,float(uz)*sign};
            hasNormal=true;
        }
        if (hitExit<leave) leave=hitExit;
        if (enter>leave) return false;
    }
    return recordHit(m,start,end,lo,hi,enter,normal,hasNormal,inside,insideEnd,hit);
}

inline bool trace(const Model &m,const Geometry &g,const Vec &start,const Vec &end,
                  const Vec &ext,Hit &hit,bool *aabbRejected=nullptr) {
    // Cauchy-Schwarz upper bound on world AABB growth under clipBox OBB face expansion:
    // sum_i |u_{i,w}| * (sum_k |u_{i,k}| * ext[k]) <= ext[0] + ext[1] + ext[2] for any orthonormal U.
    const float margin=ext[0]+ext[1]+ext[2]+0.125f;
    const float lo[3]={g.bounds.lo[0]-margin,g.bounds.lo[1]-margin,g.bounds.lo[2]-margin};
    const float hi[3]={g.bounds.hi[0]+margin,g.bounds.hi[1]+margin,g.bounds.hi[2]+margin};
    if (!sparta_pose::segmentIntersectsBounds(start.data(),end.data(),lo,hi)) {
        if (aabbRejected) *aabbRejected=true;
        return false;
    }
    bool used=false;
    for (const auto &box:m.boxes) {
        if (g.skipShield && box.group==ShieldGroup) continue;
        if (clipBox(g.xform[size_t(box.bone)],start,end,xyz(box.bbmin),xyz(box.bbmax),ext,hit)) {
            hit.group=box.group;
            used=true;
        }
    }
    return used;
}

// Double-precision swept AABB vs OBB using all 15 separating axes.
// Expanding only the OBB faces would accept empty regions at rotated corners.
inline bool sweepBox(const Matrix &m,const Vec &start,const Vec &end,const Vec &lo,
                     const Vec &hi,const Vec &ext,Hit &hit) {
    struct D3 { double x, y, z; };
    auto ddot=[](const D3 &a,const D3 &b) { return a.x*b.x+a.y*b.y+a.z*b.z; };
    auto dcross=[](const D3 &a,const D3 &b) -> D3 {
        return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
    };
    const D3 axes[3]={{m.r[0][0],m.r[1][0],m.r[2][0]},
                      {m.r[0][1],m.r[1][1],m.r[2][1]},
                      {m.r[0][2],m.r[1][2],m.r[2][2]}};
    const D3 basis[3]={{1,0,0},{0,1,0},{0,0,1}};
    const D3 mid={0.5*(double(lo[0])+double(hi[0])),0.5*(double(lo[1])+double(hi[1])),0.5*(double(lo[2])+double(hi[2]))};
    const D3 half={double(hi[0])-mid.x,double(hi[1])-mid.y,double(hi[2])-mid.z};
    const D3 box={
        double(m.t[0])+double(m.r[0][0])*mid.x+double(m.r[0][1])*mid.y+double(m.r[0][2])*mid.z,
        double(m.t[1])+double(m.r[1][0])*mid.x+double(m.r[1][1])*mid.y+double(m.r[1][2])*mid.z,
        double(m.t[2])+double(m.r[2][0])*mid.x+double(m.r[2][1])*mid.y+double(m.r[2][2])*mid.z,
    };
    const D3 from={double(start[0])-box.x,double(start[1])-box.y,double(start[2])-box.z};
    const D3 motion={double(end[0])-double(start[0]),double(end[1])-double(start[1]),double(end[2])-double(start[2])};
    double enter=0.0, exit=1.0;
    bool inside=true, insideEnd=true;
    Vec normal{};
    bool hasNormal=false;
    auto axisTest=[&](const D3 &axis) {
        const double n=ddot(axis,axis);
        if (n<1e-12) return true;
        const double x=ddot(from,axis), speed=ddot(motion,axis);
        const double r=std::fabs(axis.x)*double(ext[0])+std::fabs(axis.y)*double(ext[1])+std::fabs(axis.z)*double(ext[2])+
            std::fabs(ddot(axes[0],axis))*half.x+std::fabs(ddot(axes[1],axis))*half.y+
            std::fabs(ddot(axes[2],axis))*half.z;
        inside&=std::fabs(x)<=r;
        insideEnd&=std::fabs(x+speed)<=r;
        if (std::fabs(speed)<1e-12) return std::fabs(x)<=r;
        const double first=((speed>0.0 ? -r : r)-x)/speed;
        const double last=((speed>0.0 ? r : -r)-x)/speed;
        if (first>enter) {
            enter=first;
            const double scale=(speed>0.0 ? -1.0 : 1.0)/std::sqrt(n);
            normal={float(axis.x*scale),float(axis.y*scale),float(axis.z*scale)};
            hasNormal=true;
        }
        if (last<exit) exit=last;
        return enter<=exit;
    };
    for (const auto &axis:axes) if (!axisTest(axis)) return false;
    for (const auto &unit:basis) {
        if (!axisTest(unit)) return false;
        for (const auto &axis:axes) if (!axisTest(dcross(axis,unit))) return false;
    }
    return recordHit(m,start,end,lo,hi,enter,normal,hasNormal,inside,insideEnd,hit);
}
inline bool traceHull(const Model &m,const Geometry &g,const Vec &start,const Vec &end,
                      const Vec &ext,Hit &hit,bool *aabbRejected=nullptr) {
    const float mins[3]={-ext[0],-ext[1],-ext[2]};
    const float maxs[3]={ext[0],ext[1],ext[2]};
    if (!sparta_pose::segmentIntersectsExpandedBounds(start.data(),end.data(),g.bounds.lo,g.bounds.hi,mins,maxs)) {
        if (aabbRejected) *aabbRejected=true;
        return false;
    }
    bool used=false;
    for (const auto &box:m.boxes) {
        if (g.skipShield && box.group==ShieldGroup) continue;
        if (sweepBox(g.xform[size_t(box.bone)],start,end,xyz(box.bbmin),xyz(box.bbmax),ext,hit)) {
            hit.group=box.group;
            used=true;
        }
    }
    return used;
}
} // namespace sparta_mm
