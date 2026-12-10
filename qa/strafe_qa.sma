#include <amxmodx>
#include <fakemeta>
#include <reapi>
#include <matrix_models>

new g_iTarget, g_iShooter, g_iModel, g_iSample, g_iActualShooter, g_iActualShot
new bool:g_bStrafing

public plugin_precache() {
    new path[160]
    for(new i; i < sizeof g_szModel; i++) {
        formatex(path, charsmax(path), "models/player/%s/%s.mdl", g_szModel[i], g_szModel[i])
        precache_model(path)
    }
}

public plugin_init() {
    register_plugin("SPARTA Strafe Client QA", "1.1", "SPARTA")
    register_srvcmd("hbq_boot", "Boot")
    register_srvcmd("hbq_model", "Model")
    register_srvcmd("hbq_probe", "Probe")
    register_srvcmd("hbq_strafe_start", "StrafeStart")
    register_clcmd("hbq_view", "View")
    register_forward(FM_StartFrame, "OnFrame")
    register_forward(FM_AddToFullPack, "Pack", true)
    RegisterHookChain(RG_CBasePlayer_TraceAttack, "TraceAttack", true)
    RegisterHookChain(RG_CBaseEntity_FireBullets3, "FireBullets", false)
    new const menus[][] = {"VGUIMenu", "ShowMenu", "MOTD"}
    for(new i; i < sizeof menus; i++) {
        new msg = get_user_msgid(menus[i])
        if(msg > 0) register_message(msg, "HideMenu")
    }
}

public HideMenu() { return PLUGIN_HANDLED; }

Create(const name[], TeamName:team) {
    new id = engfunc(EngFunc_CreateFakeClient, name), reject[128]
    if(id < 1 || id > MaxClients || !dllfunc(DLLFunc_ClientConnect, id, name, "127.0.0.1", reject)) return 0
    dllfunc(DLLFunc_ClientPutInServer, id)
    Spawn(id, team)
    return is_user_alive(id) ? id : 0
}

Spawn(id, TeamName:team) {
    rg_set_user_team(id, team, team == TEAM_CT ? MODEL_CT_URBAN : MODEL_T_LEET)
    set_member(id, m_iJoiningState, 0)
    rg_round_respawn(id)
}

public Boot() {
    if(!g_iShooter) {
        g_iShooter = Create("SPARTA Strafe Observer", TEAM_TERRORIST)
        if(g_iShooter) set_entvar(g_iShooter, var_movetype, MOVETYPE_NONE)
    }
    if(!g_iTarget) {
        g_iTarget = Create("SPARTA Strafe Target", TEAM_CT)
    }
    new Float:obsPos[3] = {-832.0, -768.0, 176.0}
    new Float:tgtPos[3] = {-732.0, -740.0, 176.0}
    if(g_iQaMode == 1) {
        tgtPos[1] = -910.0
    } else if(g_iQaMode == 2) {
        tgtPos[0] = -652.0
        tgtPos[1] = -760.0
    }
    if(g_iShooter) engfunc(EngFunc_SetOrigin, g_iShooter, obsPos)
    if(g_iTarget) {
        engfunc(EngFunc_SetOrigin, g_iTarget, tgtPos)
        set_entvar(g_iTarget, var_movetype, MOVETYPE_WALK)
    }
    server_print("HBQ boot shooter=%d target=%d", g_iShooter, g_iTarget)
    return PLUGIN_HANDLED
}

public Model() {
    if(!is_user_alive(g_iTarget) || read_argc() != 3) return PLUGIN_HANDLED
    new mode = read_argv_int(2)
    if(mode == 0) {
        rg_reset_user_model(g_iTarget, true)
        set_entvar(g_iTarget, var_body, 0)
        return PLUGIN_HANDLED
    }
    new item = read_argv_int(1)
    if(item < 0 || item >= sizeof g_szModel || mode < 1 || mode > 2) return PLUGIN_HANDLED
    g_iModel = item
    rg_set_user_model(g_iTarget, g_szModel[item], mode == 2)
    set_entvar(g_iTarget, var_body, g_iBody[item])
    return PLUGIN_HANDLED
}

public Probe() {
    if(!is_user_alive(g_iTarget)) return PLUGIN_HANDLED
    new info[64], path[160]
    get_user_info(g_iTarget, "model", info, charsmax(info))
    formatex(path, charsmax(path), "models/player/%s/%s.mdl", g_szModel[g_iModel], g_szModel[g_iModel])
    server_print("HBQ probe name=%s expected=%d collision=%d member=%d", info,
        engfunc(EngFunc_ModelIndex, path), get_entvar(g_iTarget, var_modelindex), get_member(g_iTarget, m_modelIndexPlayer))
    return PLUGIN_HANDLED
}

public StrafeStart() {
    if(!is_user_alive(g_iTarget)) return PLUGIN_HANDLED
    new Float:tgtPos[3] = {-732.0, -740.0, 176.0}
    new Float:zero[3] = {0.0, 0.0, 0.0}
    new Float:initAng[3] = {0.0, 0.0, 0.0}
    if(g_iQaMode == 1) {
        tgtPos[1] = -910.0
        initAng[1] = -90.0
    } else if(g_iQaMode == 2) {
        tgtPos[0] = -652.0
        tgtPos[1] = -760.0
        initAng[0] = 20.0
    }
    engfunc(EngFunc_SetOrigin, g_iTarget, tgtPos)
    set_entvar(g_iTarget, var_velocity, zero)
    set_entvar(g_iTarget, var_angles, initAng)
    set_entvar(g_iTarget, var_v_angle, initAng)
    set_entvar(g_iTarget, var_movetype, MOVETYPE_WALK)
    set_entvar(g_iTarget, var_health, 1000.0)
    rg_give_item(g_iTarget, "weapon_ak47")
    g_bStrafing = true
    return PLUGIN_HANDLED
}

public OnFrame() {
    if(!g_bStrafing || !is_user_alive(g_iTarget)) return FMRES_IGNORED
    new Float:org[3]
    get_entvar(g_iTarget, var_origin, org)
    if(g_iQaMode == 1) {
        // Backflip mode: face -Y (yaw=-90) and backpedal toward +Y (|flYaw|=180 > 120 flips gaityaw=-90).
        if(org[1] > -740.0) {
            org[0] = -732.0
            org[1] = -910.0
            org[2] = 176.0
            engfunc(EngFunc_SetOrigin, g_iTarget, org)
        }
        new Float:viewAngles[3] = {0.0, -90.0, 0.0}
        engfunc(EngFunc_RunPlayerMove, g_iTarget, viewAngles, -90.0, 0.0, 0.0, 0, 0, 10)
    } else if(g_iQaMode == 2) {
        // Real 53-bone VIP skin crouched + angled pitch + strafing right along x=-652.
        if(org[1] < -920.0) {
            org[0] = -652.0
            org[1] = -760.0
            org[2] = 176.0
            engfunc(EngFunc_SetOrigin, g_iTarget, org)
        }
        new Float:viewAngles[3] = {20.0, 0.0, 0.0}
        engfunc(EngFunc_RunPlayerMove, g_iTarget, viewAngles, 0.0, 90.0, 0.0, IN_DUCK, 0, 10)
    } else {
        // Default strafe mode: face +X (yaw=0) while strafing right (-Y) via real RunPlayerMove.
        if(org[1] < -920.0) {
            org[0] = -732.0
            org[1] = -740.0
            org[2] = 176.0
            engfunc(EngFunc_SetOrigin, g_iTarget, org)
        }
        new Float:viewAngles[3] = {0.0, 0.0, 0.0}
        engfunc(EngFunc_RunPlayerMove, g_iTarget, viewAngles, 0.0, 90.0, 0.0, 0, 0, 10)
    }
    return FMRES_IGNORED
}

public View(id) {
    if(is_user_bot(id) || !is_user_connected(id) || !is_user_alive(g_iTarget)) return PLUGIN_HANDLED
    if(!is_user_alive(id)) Spawn(id, TEAM_TERRORIST)
    if(!is_user_alive(id)) return PLUGIN_HANDLED
    new Float:point[3] = {-652.0, -680.0, 176.0}
    new Float:look[3] = {0.0, -90.0, 0.0}
    if(g_iQaMode == 2) look[0] = 8.0
    point[0] += g_fViewOffset
    engfunc(EngFunc_SetOrigin, id, point)
    set_entvar(id, var_angles, look)
    set_entvar(id, var_v_angle, look)
    set_entvar(id, var_fixangle, 1)
    rg_give_item(id, "weapon_ak47")
    rg_set_user_bpammo(id, WEAPON_AK47, 90)
    set_entvar(g_iTarget, var_health, 1000.0)
    g_iSample = id
    g_iActualShooter = id
    g_iActualShot = 0
    client_print(id, print_console, "HBQ view ready")
    return PLUGIN_HANDLED
}

public FireBullets(id, const Float:source[3], const Float:direction[3]) {
    if(id == g_iActualShooter && is_user_alive(id)) {
        new Float:tOrg[3], Float:tVel[3], Float:tAng[3], tBlend[2]
        get_entvar(g_iTarget, var_origin, tOrg)
        get_entvar(g_iTarget, var_velocity, tVel)
        get_entvar(g_iTarget, var_angles, tAng)
        tBlend[0] = get_entvar(g_iTarget, var_blending, 0)
        tBlend[1] = get_entvar(g_iTarget, var_blending, 1)
        server_print("HBQ player_fire shot=%d src=%.2f,%.2f,%.2f dir=%.4f,%.4f,%.4f tgt=%.1f,%.1f,%.1f vel=%.1f,%.1f blend=%d,%d gait=%d duck=%d",
            ++g_iActualShot, source[0], source[1], source[2], direction[0], direction[1], direction[2],
            tOrg[0], tOrg[1], tOrg[2], tVel[0], tVel[1], tBlend[0], tBlend[1],
            get_entvar(g_iTarget, var_gaitsequence), (get_entvar(g_iTarget, var_flags) & FL_DUCKING) ? 1 : 0)
    }
    return HC_CONTINUE
}

public TraceAttack(victim, attacker, Float:damage, const Float:direction[3], trace, damageBits) {
    if(victim == g_iTarget && attacker >= 1 && attacker <= MaxClients && !is_user_bot(attacker)) {
        new model[64]
        get_user_info(victim, "model", model, charsmax(model))
        server_print("HBQ player_shot model=%s hitgroup=%d damage=%.1f shot=%d",
            model, get_tr2(trace, TR_iHitgroup), damage, g_iActualShot)
    }
    return HC_CONTINUE
}

public Pack(packetState, e, ent, host, hostFlags, player, pSet) {
    if(host != g_iSample || !player || ent != g_iTarget || !get_orig_retval()) return FMRES_IGNORED
    new model[64]
    get_user_info(ent, "model", model, charsmax(model))
    server_print("HBQ view model=%s packet=%d collision=%d body=%d", model, get_es(packetState, ES_ModelIndex),
        get_entvar(ent, var_modelindex), get_es(packetState, ES_Body))
    g_iSample = 0
    return FMRES_IGNORED
}
