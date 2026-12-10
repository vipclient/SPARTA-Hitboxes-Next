"""Generate the experimental SPARTA rewind changes as a patch for a pinned ReHLDS tree."""

import argparse
import difflib
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parent
REVISION = "550f2d62f13f4ebeb029c1d9d1c212133202611d"
ENGINE = "rehlds/engine/"


def replace(data, old, new):
    if data.count(old) != 1:
        raise ValueError(f"unrecognized source anchor: {old[:80]!r}")
    return data.replace(old, new, 1)


def diff(name, before, after):
    return "".join(difflib.unified_diff(before.splitlines(keepends=True), after.splitlines(keepends=True),
                                        "a/" + name if before else "/dev/null", "b/" + name))


def prepare(tree):
    def original(path):
        return subprocess.check_output(["git", "-C", str(tree), "show", f"{REVISION}:{ENGINE}{path}"]).decode("utf8").replace("\r\n", "\n")

    files = {}
    for name in ("sparta_pose.h", "studio_pose.inl", "unlag_pose.inl", "qa_pose.inl", "world_pose.inl"):
        files[name] = ("", (ROOT / name).read_text(encoding="utf8"))

    before = original("sv_user.cpp")
    after = replace(before, 'cvar_t mp_consistency =',
                    '#include "unlag_pose.inl"\n\ncvar_t mp_consistency =')
    after = replace(after, '\tif (!host_client->fakeclient)\n\t\tSV_SetupMove(host_client);',
                    '\tspartaPoseShooter = nullptr;\n\tif (!host_client->fakeclient)\n\t\tSV_SetupMove(host_client);')
    after = replace(after, '\tQ_memset(truepositions, 0, sizeof(truepositions));\n\tnofind = 1;',
                    '\tspartaPoseShooter = nullptr;\n\tQ_memset(truepositions, 0, sizeof(truepositions));\n\tnofind = 1;')
    after = replace(after, '\tfor (i = 0; i < nextFrame->entities.num_entities; i++)\n\t{',
                    '\tconst int olderDepth = i;\n'
                    '\tconst bool recordPose = SV_SpartaRewindEnabled();\n'
                    '\tif (recordPose)\n\t{\n\t\tfor (auto &entry : spartaPoseHistory) entry.target = nullptr;\n'
                    '\t\tspartaCaptured = false;\n\t\tspartaPoseShooter = _host_client;\n'
                    '\t\tspartaPacketSequence = _host_client->netchan.outgoing_sequence;\n'
                    '\t\t++spartaCommandSerial;\n\t\t++spartaStats.commands;\n\t}\n'
                    '\tfor (i = 0; i < nextFrame->entities.num_entities; i++)\n\t{')
    after = replace(after, '\t\tpos->neworg[0] = origin[0];',
                    '\t\tif (recordPose)\n'
                    '\t\t\tSV_SpartaCapturePose(_host_client, cl, state, pnextstate, frac, origin, olderDepth, nextFrame->senttime, frame->senttime, targettime);\n'
                    '\t\tpos->neworg[0] = origin[0];')
    after = replace(after, 'void SV_RestoreMove(client_t *_host_client)\n{',
                    'void SV_RestoreMove(client_t *_host_client)\n{\n\tspartaPoseShooter = nullptr;')
    after = replace(after, 'void SV_ParseStringCommand(client_t *pSenderClient)\n{',
                    '#if defined(SPARTA_REWIND_QA)\n#include "qa_pose.inl"\n#endif\n\n'
                    'void SV_ParseStringCommand(client_t *pSenderClient)\n{')
    files["sv_user.cpp"] = (before, after)

    before = original("sv_user.h")
    after = replace(before, 'extern cvar_t sv_unlagsamples;',
                    'extern cvar_t sv_unlagsamples;\nextern cvar_t sv_sparta_hitbox_rewind;\n'
                    'extern bool g_spartaBulletRay;\nextern bool g_spartaHullTrace;\n'
                    'namespace sparta_pose { struct Pair; }\n'
                    'bool SV_SpartaRewindEnabled();\n'
                    'void SV_SpartaRecordClientFrame(const client_t *observer, const client_frame_t *frame);\n'
                    'bool SV_SpartaGaitSeqInfo(int modelindex, int gaitsequence, int &numFrames, float &fps, float &linearMoveX);\n'
                    'const sparta_pose::Pair *SV_SpartaTracePair(const edict_t *target, bool resolve = true);\n'
                    'bool SV_SpartaShotTrace(const edict_t *source);\n'
                    'uint64 SV_SpartaCommandSerial();\n'
                    'bool SV_SpartaCoarseBounds(const edict_t *target, vec_t *mins, vec_t *maxs);\n'
                    'bool SV_SpartaHistoricalBounds(const edict_t *target, vec_t *mins, vec_t *maxs);\n'
                    'bool SV_SpartaHistoricalBox(const edict_t *target, vec_t *mins, vec_t *maxs);\n'
                    'void SV_SpartaHitboxStatus();\n'
                    'void SV_SpartaStatRayTrace();\nvoid SV_SpartaStatHullTrace();\n'
                    'void SV_SpartaStatCoarseReject();\nvoid SV_SpartaStatExactReject();\n'
                    'void SV_SpartaStatBoneBuild();\nvoid SV_SpartaStatBoneCacheHit();\n'
                    'void SV_SpartaStatPlaneCacheHit();\nvoid SV_SpartaStatPrunedBones(uint64 count);\n'
                    'void SV_SpartaStatBuildTimeUs(uint64 us);\n'
                    '#if defined(SPARTA_REWIND_QA)\nvoid SV_SpartaRewindQA();\nunsigned int SV_SpartaQaBoneBuilds();\n'
                    'unsigned int SV_SpartaQaPlaneHits();\nfloat SV_SpartaQaModelRadius(const edict_t *target);\n'
                    'int SV_SpartaQaActiveBones(const edict_t *target);\n'
                    'extern bool g_spartaQaReference;\nextern unsigned int g_spartaQaBoundRejects;\n#endif')
    files["sv_user.h"] = (before, after)

    before = original("sv_main.cpp")
    after = replace(before, '\tSV_EmitPacketEntities(client, pack, msg);',
                    '\tSV_SpartaRecordClientFrame(client, frame);\n\tSV_EmitPacketEntities(client, pack, msg);')
    after = replace(after, '\tCvar_RegisterVariable(&sv_unlagsamples);',
                    '\tCvar_RegisterVariable(&sv_unlagsamples);\n\tCvar_RegisterVariable(&sv_sparta_hitbox_rewind);\n'
                    '\tCmd_AddCommand("sv_sparta_hitbox_status", SV_SpartaHitboxStatus);\n'
                    '#if defined(SPARTA_REWIND_QA)\n\tCmd_AddCommand("sv_sparta_qa_trace", SV_SpartaRewindQA);\n#endif')
    files["sv_main.cpp"] = (before, after)

    before = original("r_studio.cpp")
    after = replace(before, 'void SV_SetStudioHullPlane(', '#include "sparta_pose.h"\n#include "studio_pose.inl"\n\nvoid SV_SetStudioHullPlane(')
    after = replace(after, '\t\t\tpstudiohdr = (studiohdr_t *)Mod_Extradata(g_psv.models[pEdict->v.modelindex]);\n',
                    '\t\t\tif (hull_t *spartaHulls = SV_SpartaStudioHulls(pEdict, size, pNumHulls))\n'
                    '\t\t\t\treturn spartaHulls;\n'
                    '\t\t\tpstudiohdr = (studiohdr_t *)Mod_Extradata(g_psv.models[pEdict->v.modelindex]);\n')
    files["r_studio.cpp"] = (before, after)

    before = original("world.cpp")
    after = replace(before, 'int sv_numareanodes;\n',
                    'int sv_numareanodes;\nstatic uint32 spartaAreaPaths[AREA_NODES];\n'
                    'static uint32 spartaPlayerAreaPaths[MAX_CLIENTS];\n'
                    'static void SV_SpartaBuildAreaPaths(const areanode_t *node, uint32 ancestors);\n')
    after = replace(after, '\t// create a temp hull from bounding box sizes\n\tVectorSubtract(ent->v.mins, maxs, hullmins);\n\tVectorSubtract(ent->v.maxs, mins, hullmaxs);',
                    '\t// create a temp hull from bounding box sizes\n'
                    '\tvec3_t entMins, entMaxs;\n'
                    '\tif (g_spartaHullTrace && (ent->v.flags & FL_CLIENT) && SV_SpartaHistoricalBox(ent, entMins, entMaxs))\n\t{\n'
                    '\t\tVectorSubtract(entMins, maxs, hullmins);\n'
                    '\t\tVectorSubtract(entMaxs, mins, hullmaxs);\n\t}\n'
                    '\telse\n\t{\n'
                    '\t\tVectorSubtract(ent->v.mins, maxs, hullmins);\n'
                    '\t\tVectorSubtract(ent->v.maxs, mins, hullmaxs);\n\t}')
    after = replace(after, '\tSV_CreateAreaNode(0, g_psv.worldmodel->mins, g_psv.worldmodel->maxs);',
                    '\tSV_CreateAreaNode(0, g_psv.worldmodel->mins, g_psv.worldmodel->maxs);\n'
                    '\tSV_SpartaBuildAreaPaths(sv_areanodes, 0);\n'
                    '\tQ_memset(spartaPlayerAreaPaths, 0, sizeof(spartaPlayerAreaPaths));')
    after = replace(after, '\tRemoveLink(&ent->area);\n\tent->area.prev = ent->area.next = nullptr;',
                    '\tRemoveLink(&ent->area);\n\tent->area.prev = ent->area.next = nullptr;\n'
                    '\tconst int unlinkSlot = NUM_FOR_EDICT(ent) - 1;\n'
                    '\tif (unlinkSlot >= 0 && unlinkSlot < MAX_CLIENTS) spartaPlayerAreaPaths[unlinkSlot] = 0;')
    after = replace(after, '\telse\n\t\tInsertLinkBefore(&ent->area, &node->solid_edicts);\n',
                    '\telse\n\t{\n\t\tInsertLinkBefore(&ent->area, &node->solid_edicts);\n'
                    '\t\tconst int slot = NUM_FOR_EDICT(ent) - 1;\n'
                    '\t\tif (slot >= 0 && slot < MAX_CLIENTS) spartaPlayerAreaPaths[slot] = spartaAreaPaths[node - sv_areanodes];\n\t}\n')
    begin = after.index("void SV_ClipToLinks(areanode_t *node, moveclip_t *clip)")
    end = after.index("void SV_ClipToWorldbrush(", begin)
    body = after[begin:end]
    changed = replace(body, 'void SV_ClipToLinks(areanode_t *node, moveclip_t *clip)\n{',
                      '#include "world_pose.inl"\n\n'
                      'static void SV_ClipToLinksWithPose(areanode_t *node, moveclip_t *clip, const SpartaTraceRoutes &routes, bool stockPath)\n{')
    changed = replace(changed, '\t\ttouch = EDICT_FROM_AREA(l);\n',
                      '\t\ttouch = EDICT_FROM_AREA(l);\n'
                      '\t\tconst int slot = routes.examined && (touch->v.flags & FL_CLIENT) ? NUM_FOR_EDICT(touch) - 1 : -1;\n'
                      '\t\tconst uint32 bit = slot >= 0 && slot < MAX_CLIENTS ? uint32(1) << slot : 0;\n'
                      '\t\tconst bool spartaTarget = (routes.accepted & bit) != 0;\n'
                      '\t\tif (!stockPath && !spartaTarget) continue;\n')
    changed = replace(changed, '\t\tif (!BoundsIntersect(clip->boxmins, clip->boxmaxs, touch->v.absmin, touch->v.absmax))\n\t\t\tcontinue;',
                      '\t\tif (!spartaTarget && ((routes.examined & bit) ||\n'
                      '\t\t\t!BoundsIntersect(clip->boxmins, clip->boxmaxs, touch->v.absmin, touch->v.absmax))) continue;')
    changed = replace(changed, 'if (touch->v.solid != SOLID_SLIDEBOX\n', 'if (!spartaTarget && (touch->v.solid != SOLID_SLIDEBOX\n')
    changed = replace(changed, '#endif\n)\n\t\t{\n\t\t\tif (!SV_CheckSphereIntersection',
                      '#endif\n))\n\t\t{\n\t\t\tif (!SV_CheckSphereIntersection')
    changed = replace(changed, '\t\ttrace_t trace;\n',
                      '\t\tif (spartaTarget && !SV_SpartaTracePair(touch, false) && (!stockPath ||\n'
                      '\t\t\t!BoundsIntersect(clip->boxmins, clip->boxmaxs, touch->v.absmin, touch->v.absmax))) continue;\n\n'
                      '\t\ttrace_t trace;\n')
    changed = replace(changed, '\tif (clip->boxmaxs[node->axis] > node->dist)\n\t\tSV_ClipToLinks(node->children[0], clip);\n\n'
                      '\tif (node->dist > clip->boxmins[node->axis])\n\t\tSV_ClipToLinks(node->children[1], clip);\n}',
                      '\tconst bool near0 = stockPath && clip->boxmaxs[node->axis] > node->dist;\n'
                      '\tconst bool near1 = stockPath && node->dist > clip->boxmins[node->axis];\n'
                      '\tif (near0 || (routes.nodes & SV_SpartaNodeBit(node->children[0])))\n'
                      '\t\tSV_ClipToLinksWithPose(node->children[0], clip, routes, near0);\n'
                      '\tif (near1 || (routes.nodes & SV_SpartaNodeBit(node->children[1])))\n'
                      '\t\tSV_ClipToLinksWithPose(node->children[1], clip, routes, near1);\n'
                      '}\n\nvoid SV_ClipToLinks(areanode_t *node, moveclip_t *clip)\n{\n'
                      '\tconst auto routes = SV_SpartaTraceRoutes(*clip);\n'
                      '\tSV_ClipToLinksWithPose(node, clip, routes, true);\n}')
    after = after[:begin] + changed + after[end:]
    normal_move = 'trace_t SV_Move(const vec_t *start, const vec_t *mins, const vec_t *maxs, const vec_t *end, int type, edict_t *passedict, qboolean monsterClipBrush)\n{'
    point_move = 'trace_t SV_Move_Point(const vec_t *start, const vec_t *end, int type, edict_t *passedict)\n{'
    after = replace(after, normal_move,
                    'bool g_spartaBulletRay;\nbool g_spartaHullTrace;\n\n'
                    '// A nested trace must not inherit the historical pose of a different ray.\n'
                    'struct SpartaTraceScope\n{\n'
                    '\tbool prevRay;\n\tbool prevHull;\n'
                    '\tSpartaTraceScope(int type, const edict_t *owner, bool point) : prevRay(g_spartaBulletRay), prevHull(g_spartaHullTrace)\n\t{\n'
                    '\t\tconst bool shot = (type & 0xff) == MOVE_NORMAL && SV_SpartaShotTrace(owner);\n'
                    '\t\tconst bool simpleBox = (gGlobalVariables.trace_flags & FTRACE_SIMPLEBOX) != 0;\n'
                    '\t\tconst bool useStudio = point && !simpleBox && sv_clienttrace.value != 0.0f;\n'
                    '\t\tg_spartaBulletRay = shot && useStudio;\n'
                    '\t\tg_spartaHullTrace = shot && !useStudio;\n\t}\n'
                    '\t~SpartaTraceScope() { g_spartaBulletRay = prevRay; g_spartaHullTrace = prevHull; }\n};\n\n' + normal_move +
                    '\n\tconst SpartaTraceScope spartaScope(type, passedict, VectorCompare(mins, vec3_origin) && VectorCompare(maxs, vec3_origin));')
    after = replace(after, point_move, point_move + '\n\tconst SpartaTraceScope spartaScope(type, passedict, true);')
    files["world.cpp"] = (before, after)

    return "".join(diff(ENGINE + name, *versions) for name, versions in sorted(files.items()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Checkout containing the pinned ReHLDS commit")
    parser.add_argument("output", type=Path, help="Destination .patch file")
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(prepare(args.source), encoding="utf8", newline="\n")


if __name__ == "__main__":
    main()
