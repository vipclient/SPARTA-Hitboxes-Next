#include <amxmodx>
#include <fakemeta>
#include <reapi>
#include <sparta_hitboxes_public>

const MODEL_LIMIT = 512 // ReHLDS 9-bit model index.
const APPROVAL_LIMIT = MODEL_LIMIT - 1
const Float:POLL_INTERVAL = 0.2
const STABLE_POLLS = 3
new const MODE_NAME[] = "sparta_hbp_mode"
new const MODE_DESCRIPTION[] = "Режим на следующей карте. 0 — выключено, 1 — диагностика, 2 — синхронизация разрешённых моделей."
new const CFG_NAME[] = "sparta_hitboxes_public.cfg"
new const APPROVAL_NAME[] = "sparta_hitboxes_public_models.ini"
new const MODEL_PREFIX[] = "models/player/"
new Trie:g_tModels, Trie:g_tApprovals
new g_iMode, g_iApproved, g_iInvalid, bool:g_bActive
new g_iSequences[MODEL_LIMIT], bool:g_bStock[MODEL_LIMIT]
new g_szName[MAX_PLAYERS + 1][64]
new g_szUserinfoConflict[MAX_PLAYERS + 1][64]
new g_iWanted[MAX_PLAYERS + 1], g_iPacket[MAX_PLAYERS + 1], g_iStable[MAX_PLAYERS + 1]
new g_iOwned[MAX_PLAYERS + 1], g_iPreviousIndex[MAX_PLAYERS + 1], g_iPreviousMember[MAX_PLAYERS + 1]
new bool:g_bViewer[MAX_PLAYERS + 1], bool:g_bConflict[MAX_PLAYERS + 1]

public plugin_precache() {
    new mode = create_cvar(MODE_NAME, "1", FCVAR_NONE, MODE_DESCRIPTION, true, 0.0, true, 2.0)
    g_iMode = 1
    new configs[128], path[192]
    get_localinfo("amxx_configsdir", configs, charsmax(configs))
    if(!configs[0]) copy(configs, charsmax(configs), "addons/amxmodx/configs")
    formatex(path, charsmax(path), "%s/%s", configs, CFG_NAME)
    LoadMode(path)
    set_pcvar_num(mode, g_iMode)
    if(!g_iMode) return

    g_tModels = TrieCreate()
    g_tApprovals = TrieCreate()
    if(!g_tModels || !g_tApprovals) return
    RegisterHookChain(RH_PF_precache_model_I, "OnPrecachePost", true)
    formatex(path, charsmax(path), "%s/%s", configs, APPROVAL_NAME)
    LoadApprovals(path)
}

public plugin_init() {
    register_plugin("SPARTA Hitboxes Public", "1.1.0", "SPARTA")
    register_srvcmd("sparta_hbp_status", "Status")
    if(!g_iMode || !g_tModels || !g_tApprovals) return
    if(find_plugin_byfile("player_models.amxx") != INVALID_PLUGIN_ID && LibraryExists("sparta_hitboxes", LibType_Library)) {
        log_amx("[SPARTA HBP] SPARTA Player Models integration detected. Public adapter is idle.")
        return
    }
    g_bActive = true
    register_forward(FM_AddToFullPack, "OnPackPost", true)
    RegisterHookChain(RH_SV_WriteFullClientUpdate, "OnUserinfoPacket", true)
    RegisterHookChain(RG_CBasePlayer_Spawn, "OnSpawnPost", true)
    RegisterHookChain(RG_CBasePlayer_Killed, "OnKilledPost", true)
    set_task(POLL_INTERVAL, "Poll", 0, _, _, "b")
}

public plugin_end() {
    remove_task(0)
    if(g_tModels) TrieDestroy(g_tModels)
    if(g_tApprovals) TrieDestroy(g_tApprovals)
}

public plugin_pause() {
    for(new id = 1; id <= MaxClients; id++) if(is_user_alive(id)) Restore(id)
}

LoadMode(const path[]) {
    if(!file_exists(path)) {
        new output = fopen(path, "wt")
        if(output) {
            fprintf(output, "// %s^n%s 1^n", MODE_DESCRIPTION, MODE_NAME)
            fclose(output)
        }
        return
    }
    new input = fopen(path, "rt")
    if(!input) return
    new line[192], key[32], value[8]
    while(fgets(input, line, charsmax(line))) {
        if(parse(line, key, charsmax(key), value, charsmax(value)) >= 2 && equal(key, MODE_NAME)
            && value[0] >= '0' && value[0] <= '2' && !value[1]) g_iMode = value[0] - '0'
    }
    fclose(input)
}

bool:ValidName(const name[]) {
    new length = strlen(name)
    if(length < 1 || length > 62) return false
    for(new i = 0; i < length; i++) {
        new c = name[i]
        if(!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '_' && c != '-')
            return false
    }
    return true
}

bool:Stock(const name[]) {
    static const names[][] = {"urban", "gsg9", "sas", "gign", "vip", "terror", "leet", "arctic", "guerilla", "player"}
    for(new i = 0; i < sizeof names; i++) if(equali(name, names[i])) return true
    return false
}

bool:ModelNumber(index) { return index > 0 && index < MODEL_LIMIT; }

public OnPrecachePost(const path[]) {
    new index = GetHookChainReturn(ATYPE_INTEGER)
    if(!ModelNumber(index)) return HC_CONTINUE
    if(equali(path, "models/player.mdl")) {
        g_bStock[index] = true
        return HC_CONTINUE
    }
    if(!equal(path, MODEL_PREFIX, charsmax(MODEL_PREFIX))) return HC_CONTINUE
    new start = charsmax(MODEL_PREFIX), size = contain(path[start], "/")
    if(size < 1 || size > 62) return HC_CONTINUE
    new name[64], canonical[160]
    copy(name, size, path[start])
    if(!ValidName(name)) return HC_CONTINUE
    formatex(canonical, charsmax(canonical), "%s%s/%s.mdl", MODEL_PREFIX, name, name)
    if(equal(canonical, path)) {
        TrieSetCell(g_tModels, name, index)
        g_bStock[index] = Stock(name)
        TrieGetCell(g_tApprovals, name, g_iSequences[index])
    }
    return HC_CONTINUE
}

LoadApprovals(const path[]) {
    new input = fopen(path, "rt")
    if(!input) return
    new line[192], name[64], hash[66], extra[4], count
    while(g_iApproved < APPROVAL_LIMIT && count++ < 2048 && fgets(input, line, charsmax(line))) {
        trim(line)
        if(!line[0] || line[0] == ';' || line[0] == '#') continue
        if(parse(line, name, charsmax(name), hash, charsmax(hash), extra, charsmax(extra)) != 2 || !ValidName(name) || Stock(name)) {
            g_iInvalid++
            continue
        }
        if(TrieKeyExists(g_tApprovals, name)) continue
        new sequences = sparta_hbp_inspect(name, hash)
        if(!sequences) {
            g_iInvalid++
            log_amx("[SPARTA HBP] Rejected MDL %s: layout, animation group or SHA-256 mismatch.", name)
            continue
        }
        TrieSetCell(g_tApprovals, name, sequences)
        g_iApproved++
        new index
        if(TrieGetCell(g_tModels, name, index)) g_iSequences[index] = sequences
    }
    fclose(input)
}

public client_putinserver(id) { g_bViewer[id] = !is_user_bot(id) && !is_user_hltv(id); }

public client_disconnected(id) {
    if(is_user_connected(id)) Restore(id)
    g_bViewer[id] = false
    g_szUserinfoConflict[id][0] = EOS
    Reset(id)
}

Reset(id) {
    g_iOwned[id] = 0
    g_iWanted[id] = 0
    g_iPacket[id] = 0
    g_iStable[id] = 0
    g_bConflict[id] = false
    g_szName[id][0] = EOS
}

Restore(id) {
    new owned = g_iOwned[id]
    if(!owned) return
    g_iOwned[id] = 0
    if(get_entvar(id, var_modelindex) == owned) set_entvar(id, var_modelindex, g_iPreviousIndex[id])
    if(get_member(id, m_modelIndexPlayer) == owned) set_member(id, m_modelIndexPlayer, g_iPreviousMember[id])
}

public OnSpawnPost(id) {
    if(!is_user_alive(id)) return HC_CONTINUE
    Restore(id)
    Reset(id)
    return HC_CONTINUE
}

public OnKilledPost(id) {
    if(is_user_connected(id)) Restore(id)
    Reset(id)
    return HC_CONTINUE
}

public OnPackPost(packetState, edictIndex, ent, host, hostFlags, player, pSet) {
    if(!player || ent == host || ent < 1 || ent > MaxClients || host < 1 || host > MaxClients
        || !g_bViewer[host] || !g_szName[ent][0] || !get_orig_retval()) return FMRES_IGNORED
    new index = get_es(packetState, ES_ModelIndex)
    g_iPacket[ent] = index
    if(index > 0 && index != g_iWanted[ent] && index != get_entvar(ent, var_modelindex)) g_bConflict[ent] = true
    return FMRES_IGNORED
}

public OnUserinfoPacket(client, buffer, receiver) {
    if(client < 1 || client > MaxClients || receiver < 0 || receiver > MaxClients || client == receiver
        || (receiver && !g_bViewer[receiver]) || !buffer) return HC_CONTINUE
    new sent[64], actual[64]
    get_user_info(client, "model", actual, charsmax(actual))
    get_key_value(buffer, "model", sent, charsmax(sent))
    if(ValidName(actual) && sent[0] && !equal(actual, sent)) {
        copy(g_szUserinfoConflict[client], charsmax(g_szUserinfoConflict[]), actual)
        if(equal(actual, g_szName[client])) g_bConflict[client] = true
    }
    return HC_CONTINUE
}

public Poll() {
    new name[64]
    for(new id = 1; id <= MaxClients; id++) {
        if(!is_user_alive(id) || is_user_hltv(id)) continue
        new TeamName:team = get_member(id, m_iTeam)
        if(team != TEAM_TERRORIST && team != TEAM_CT) {
            Restore(id)
            Reset(id)
            continue
        }
        get_user_info(id, "model", name, charsmax(name))
        if(!ValidName(name)) name[0] = EOS
        if(!equal(name, g_szName[id])) {
            Restore(id)
            Reset(id)
            copy(g_szName[id], charsmax(g_szName[]), name)
            if(name[0]) {
                TrieGetCell(g_tModels, name, g_iWanted[id])
                if(equal(name, g_szUserinfoConflict[id])) g_bConflict[id] = true
            }
        }
        if(g_iMode != 2) continue
        new desired = g_iWanted[id]
        if(!desired || !g_iSequences[desired] || g_bConflict[id]) {
            Restore(id)
            continue
        }
        if(g_iStable[id] < STABLE_POLLS) {
            g_iStable[id]++
            continue
        }
        new index = get_entvar(id, var_modelindex), member = get_member(id, m_modelIndexPlayer)
        if(index == desired && member == desired) continue
        if(g_iOwned[id]) {
            Restore(id)
            g_bConflict[id] = true
            continue
        }
        if(!ModelNumber(index) || !ModelNumber(member) || !g_bStock[index] || !g_bStock[member]) continue
        new seq = get_entvar(id, var_sequence), gait = get_entvar(id, var_gaitsequence)
        if(seq < 0 || gait < 0 || seq >= g_iSequences[desired] || gait >= g_iSequences[desired]) continue
        g_iPreviousIndex[id] = index
        g_iPreviousMember[id] = member
        g_iOwned[id] = desired
        set_member(id, m_modelIndexPlayer, desired)
        set_entvar(id, var_modelindex, desired)
    }
}

public Status() {
    server_print("[SPARTA HBP] mode=%d active=%d validated=%d rejected=%d", g_iMode, g_bActive, g_iApproved, g_iInvalid)
    for(new id = 1; id <= MaxClients; id++) {
        if(!g_szName[id][0] || !is_user_alive(id) || (Stock(g_szName[id]) && !g_bConflict[id])) continue
        server_print("[SPARTA HBP] slot=%d name=%s model=%d collision=%d packet=%d applied=%d conflict=%d", id,
            g_szName[id], g_iWanted[id], get_entvar(id, var_modelindex), g_iPacket[id], g_iOwned[id], g_bConflict[id])
    }
    return PLUGIN_HANDLED
}
