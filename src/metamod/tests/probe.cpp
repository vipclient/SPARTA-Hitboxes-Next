// SPDX-License-Identifier: GPL-3.0-or-later
// Local fixture driver only. Never included in the runtime package.
#include <extdll.h>
#include <meta_api.h>
#include <cmath>
#include <cstdio>
#include <cstring>

enginefuncs_t g_engfuncs{};
globalvars_t *gpGlobals{};
mutil_funcs_t *gpMetaUtilFuncs{};
meta_globals_t *gpMetaGlobals{};
plugin_info_t Plugin_info={META_INTERFACE_VERSION,"SPARTA Hitboxes QA","1",
    "2026-12-11","SPARTA","","SPARTA_HB_QA",PT_STARTUP,PT_NEVER};

namespace {
bool clearBullet{};
struct Control {
    edict_t *from{}, *to{};
    TraceResult *edit{};
    bool veto{},turn{};
    unsigned contacts{};
} control;
void enableClear() {
    clearBullet=g_engfuncs.pfnCmd_Argc()==2 && g_engfuncs.pfnCmd_Argv(1)[0]=='1';
}
void tracePre(const float *,const float *,int,edict_t *,TraceResult *) {
    if (clearBullet) gpGlobals->trace_flags&=~(1<<16);
    RETURN_META(MRES_IGNORED);
}
int engineTable(enginefuncs_t *t,int *v) {
    if (!t || !v || *v!=ENGINE_INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnTraceLine=tracePre; return TRUE;
}
void editPost(const float *,const float *,int,edict_t *,TraceResult *tr) {
    if (tr && tr==control.edit) {
        tr->iHitgroup=6;
        RETURN_META(MRES_HANDLED);
    }
    RETURN_META(MRES_IGNORED);
}
int enginePost(enginefuncs_t *t,int *v) {
    if (!t || !v || *v!=ENGINE_INTERFACE_VERSION) return FALSE;
    *t={}; t->pfnTraceLine=editPost; return TRUE;
}
int collide(edict_t *target,edict_t *shooter) {
    if (control.from && control.from==shooter && control.to==target) {
        ++control.contacts;
        if (control.turn) { target->v.angles[1]+=45.0f; control.turn=false; }
        if (control.veto) RETURN_META_VALUE(MRES_SUPERCEDE,FALSE);
    }
    RETURN_META_VALUE(MRES_IGNORED,TRUE);
}
int newTable(NEW_DLL_FUNCTIONS *t,int *v) {
    if (!t || !v || *v!=NEW_DLL_FUNCTIONS_VERSION) return FALSE;
    *t={}; t->pfnShouldCollide=collide; return TRUE;
}
void probe() {
    int shooter=0,target=0,hull=0;
    float x=0,z=0,dist=0;
    const int argc=g_engfuncs.pfnCmd_Argc();
    if (control.from || (argc!=7 && argc!=8) ||
        std::sscanf(g_engfuncs.pfnCmd_Argv(1),"%d",&shooter)!=1 ||
        std::sscanf(g_engfuncs.pfnCmd_Argv(2),"%d",&target)!=1 ||
        std::sscanf(g_engfuncs.pfnCmd_Argv(3),"%d",&hull)!=1 ||
        std::sscanf(g_engfuncs.pfnCmd_Argv(4),"%f",&x)!=1 ||
        std::sscanf(g_engfuncs.pfnCmd_Argv(5),"%f",&z)!=1 ||
        std::sscanf(g_engfuncs.pfnCmd_Argv(6),"%f",&dist)!=1 ||
        shooter<1 || target<1 || shooter==target ||
        shooter>gpGlobals->maxClients || target>gpGlobals->maxClients ||
        hull<0 || hull>1 || !std::isfinite(x) || !std::isfinite(z) || !std::isfinite(dist) ||
        std::fabs(x)>256 || std::fabs(z)>256 || dist<1 || dist>2048) return;
    auto *from=g_engfuncs.pfnPEntityOfEntIndex(shooter);
    auto *to=g_engfuncs.pfnPEntityOfEntIndex(target);
    if (!from || !to || from->free || to->free || from->v.health<=0 || to->v.health<=0) return;
    enginefuncs_t *hooks=nullptr;
    GET_HOOK_TABLES(PLID,&hooks,nullptr,nullptr);
    if (!hooks) return;
    const auto &p=to->v.origin;
    const float a[3]={p[0]+x,p[1]+dist,p[2]+z};
    const float b[3]={a[0],p[1]-48,a[2]};
    TraceResult result{};
    const char *mode=argc==8 ? g_engfuncs.pfnCmd_Argv(7) : "";
    const bool edit=mode && !std::strcmp(mode,"post");
    const bool veto=mode && !std::strcmp(mode,"veto");
    const bool turn=mode && !std::strcmp(mode,"turn");
    if (argc==8 && ((!edit && !veto && !turn) || (hull && (edit || turn)))) return;
    const float yaw=to->v.angles[1];
    const auto serial=to->serialnumber;
    control={from,to,edit ? &result : nullptr,veto,turn,0};
    const auto saved=*gpGlobals;
    gpGlobals->trace_flags=hull ? (1<<18) : (1<<16);
    if (hull) hooks->pfnTraceHull(a,b,0,head_hull,from,&result);
    else hooks->pfnTraceLine(a,b,0,from,&result);
    const unsigned contacts=control.contacts;
    const bool restore=turn && !control.turn;
    control={};
    *gpGlobals=saved;
    if (to->free || to->serialnumber!=serial) return;
    if (restore) to->v.angles[1]=yaw;
    char msg[384];
    const int output=result.pHit ? g_engfuncs.pfnIndexOfEdict(result.pHit) : -1;
    const char *path=g_engfuncs.pfnSzFromIndex(to->v.model);
    std::snprintf(msg,sizeof(msg),"SPHB_PROBE hit=%d group=%d fraction=%.7f start=%d solid=%d model=%d path=%.100s pos=%.1f,%.1f,%.1f yaw=%.1f seq=%d gait=%d frame=%.1f\n",
                  output,result.iHitgroup,result.flFraction,result.fStartSolid,result.fAllSolid,to->v.modelindex,
                  path ? path : "",p[0],p[1],p[2],to->v.angles[1],to->v.sequence,to->v.gaitsequence,to->v.frame);
    g_engfuncs.pfnServerPrint(msg);
    std::snprintf(msg,sizeof(msg),"SPHB_CONTACTS count=%u\n",contacts);
    g_engfuncs.pfnServerPrint(msg);
}
}

C_DLLEXPORT void WINAPI GiveFnptrsToDll(enginefuncs_t *e,globalvars_t *g) { g_engfuncs=*e; gpGlobals=g; }
C_DLLEXPORT int Meta_Query(char *,plugin_info_t **info,mutil_funcs_t *util) {
    *info=&Plugin_info; gpMetaUtilFuncs=util; return TRUE;
}
C_DLLEXPORT int Meta_Attach(PLUG_LOADTIME,META_FUNCTIONS *f,meta_globals_t *g,gamedll_funcs_t *) {
    gpMetaGlobals=g;
    *f={};
    f->pfnGetEngineFunctions=engineTable;
    f->pfnGetEngineFunctions_Post=enginePost;
    f->pfnGetNewDLLFunctions=newTable;
    g_engfuncs.pfnAddServerCommand("sphb_probe",probe);
    g_engfuncs.pfnAddServerCommand("sphb_clear_bullet",enableClear);
    return TRUE;
}
C_DLLEXPORT int Meta_Detach(PLUG_LOADTIME,PL_UNLOAD_REASON) { return FALSE; }
