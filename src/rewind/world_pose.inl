#include "sparta_pose.h"

static_assert(AREA_NODES <= 32 && MAX_CLIENTS <= 32, "SPARTA routing masks must hold the full tree and client set");

struct SpartaTraceRoutes
{
	uint32 nodes, examined, accepted;
};

static bool SV_SpartaCollisionPlayer(const edict_t *ent)
{
	return ent && !ent->free && !(ent->v.flags & FL_KILLME) && ent->v.solid == SOLID_SLIDEBOX &&
		(ent->v.flags & FL_CLIENT) && ent->area.prev;
}

static bool SV_SpartaFilteredOut(const edict_t *ent, const moveclip_t &clip)
{
	if (clip.ignoretrans && ent->v.rendermode != kRenderNormal && !(ent->v.flags & FL_WORLDBRUSH))
		return true;
	if (clip.passedict)
	{
		if (ent->v.owner == clip.passedict || clip.passedict->v.owner == ent)
			return true;
		if (ent->v.groupinfo && clip.passedict->v.groupinfo)
		{
			if (g_groupop)
			{
				if (g_groupop == GROUP_OP_NAND && (clip.passedict->v.groupinfo & ent->v.groupinfo))
					return true;
			}
			else if (!(clip.passedict->v.groupinfo & ent->v.groupinfo))
			{
				return true;
			}
		}
	}
	return false;
}

static uint32 SV_SpartaNodeBit(const areanode_t *node)
{
	return uint32(1) << (node - sv_areanodes);
}

static void SV_SpartaBuildAreaPaths(const areanode_t *node, uint32 ancestors)
{
	const uint32 path = ancestors | SV_SpartaNodeBit(node);
	spartaAreaPaths[node - sv_areanodes] = path;
	if (node->axis != -1)
	{
		SV_SpartaBuildAreaPaths(node->children[0], path);
		SV_SpartaBuildAreaPaths(node->children[1], path);
	}
}

static SpartaTraceRoutes SV_SpartaTraceRoutes(const moveclip_t &clip)
{
	SpartaTraceRoutes routes{};
	if (!g_spartaBulletRay && !g_spartaHullTrace)
		return routes;

	if (g_spartaHullTrace)
	{
		SV_SpartaStatHullTrace();
		for (int slot = 0; slot < g_psvs.maxclients && slot < MAX_CLIENTS; ++slot)
		{
			const auto *ent = g_psvs.clients[slot].edict;
			if (ent == clip.passedict || !SV_SpartaCollisionPlayer(ent) || SV_SpartaFilteredOut(ent, clip))
				continue;
			vec3_t boxMins, boxMaxs;
			if (!SV_SpartaHistoricalBox(ent, boxMins, boxMaxs))
				continue;
			vec3_t lo, hi;
			for (int axis = 0; axis < 3; ++axis)
			{
				lo[axis] = ent->v.origin[axis] + boxMins[axis] - 1.0f;
				hi[axis] = ent->v.origin[axis] + boxMaxs[axis] + 1.0f;
			}
			const uint32 bit = uint32(1) << slot;
			routes.examined |= bit;
			if (BoundsIntersect(clip.boxmins, clip.boxmaxs, lo, hi) &&
				sparta_pose::segmentIntersectsExpandedBounds(clip.start, clip.end, lo, hi, clip.mins, clip.maxs))
			{
				routes.accepted |= bit;
				routes.nodes |= spartaPlayerAreaPaths[slot];
			}
			else
			{
				SV_SpartaStatExactReject();
			}
		}
		return routes;
	}

	SV_SpartaStatRayTrace();
#if defined(SPARTA_REWIND_QA)
	const bool reference = g_spartaQaReference;
#else
	constexpr bool reference = false;
#endif
	for (int slot = 0; slot < g_psvs.maxclients && slot < MAX_CLIENTS; ++slot)
	{
		const auto *ent = g_psvs.clients[slot].edict;
		if (ent == clip.passedict || !SV_SpartaCollisionPlayer(ent) ||
			SV_SpartaFilteredOut(ent, clip) || !SV_SpartaTracePair(ent, false))
			continue;
		const uint32 bit = uint32(1) << slot;
		const bool insideStock = BoundsIntersect(clip.boxmins, clip.boxmaxs, ent->v.absmin, ent->v.absmax);
		vec3_t lo, hi;
		if (!reference && SV_SpartaCoarseBounds(ent, lo, hi))
		{
			const bool coarseHit = BoundsIntersect(clip.boxmins, clip.boxmaxs, lo, hi) &&
				sparta_pose::segmentIntersectsBounds(clip.start, clip.end, lo, hi);
			if (!coarseHit)
			{
				if (!insideStock)
				{
					SV_SpartaStatCoarseReject();
					continue;
				}
				if (!sparta_pose::segmentIntersectsBounds(clip.start, clip.end, ent->v.absmin, ent->v.absmax))
				{
					routes.examined |= bit;
					SV_SpartaStatCoarseReject();
					continue;
				}
			}
		}
		if (!SV_SpartaHistoricalBounds(ent, lo, hi))
			continue;
		routes.examined |= bit;
		if (reference || (BoundsIntersect(clip.boxmins, clip.boxmaxs, lo, hi) &&
			sparta_pose::segmentIntersectsBounds(clip.start, clip.end, lo, hi)))
		{
			routes.accepted |= bit;
			routes.nodes |= spartaPlayerAreaPaths[slot];
		}
		else
		{
			SV_SpartaStatExactReject();
#if defined(SPARTA_REWIND_QA)
			++g_spartaQaBoundRejects;
#endif
		}
	}
	return routes;
}
