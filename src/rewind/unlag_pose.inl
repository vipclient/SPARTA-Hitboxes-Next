#include "sparta_pose.h"

cvar_t sv_sparta_hitbox_rewind = { "sv_sparta_hitbox_rewind", "0", 0, 0.0f, NULL };

namespace {

constexpr int SPARTA_HISTORY_SLOTS = 64;
constexpr int SPARTA_HISTORY_MASK = SPARTA_HISTORY_SLOTS - 1;

enum SpartaExtraFlags : unsigned int
{
	SPARTA_EXTRA_VALID = 1u << 0,
	SPARTA_EXTRA_HAS_GAIT = 1u << 1,
	SPARTA_EXTRA_SKIP_SHIELD = 1u << 2,
	SPARTA_EXTRA_HAS_SHIELD = 1u << 3,
};

struct SpartaFrameStamp
{
	int sequence;
	int observerUserid;
	int spawnCount;
	double sentTime;
};

struct SpartaTargetExtra
{
	int targetUserid;
	float gaitYaw;
	float gaitFrame;
	unsigned int flags;
};

struct SpartaObserverTracker
{
	int spawnCount;
	int observerUserid;
	int targetUserid;
	int modelindex;
	sparta_pose::GaitState state;
};

struct SpartaTargetPose
{
	const edict_t *target;
	int serial;
	int userid;
	vec3_t origin;
	sparta_pose::Pair pose;
	int anchorDepth;
	double targetTime;
	bool transitionResolved;
};

struct SpartaRuntimeStats
{
	uint64 commands;
	uint64 rayTraces;
	uint64 hullTraces;
	uint64 coarseRejects;
	uint64 exactRejects;
	uint64 boneBuilds;
	uint64 boneCacheHits;
	uint64 planeCacheHits;
	uint64 prunedBones;
	uint64 buildTimeUs;
	uint64 transitions;
	uint64 singlePacketFallbacks;
	uint64 gaitPackets;
};

} // namespace

static SpartaTargetPose spartaPoseHistory[MAX_CLIENTS];
static SpartaFrameStamp spartaFrameStamps[MAX_CLIENTS][SPARTA_HISTORY_SLOTS];
static SpartaTargetExtra spartaFrameExtras[MAX_CLIENTS][SPARTA_HISTORY_SLOTS][MAX_CLIENTS];
static SpartaObserverTracker spartaObserverGaits[MAX_CLIENTS][MAX_CLIENTS];
static SpartaRuntimeStats spartaStats;

static const client_t *spartaPoseShooter;
static bool spartaCaptured;
static uint64 spartaCommandSerial;
static int spartaPacketSequence;

uint64 SV_SpartaCommandSerial() { return spartaCommandSerial; }

void SV_SpartaStatRayTrace() { ++spartaStats.rayTraces; }
void SV_SpartaStatHullTrace() { ++spartaStats.hullTraces; }
void SV_SpartaStatCoarseReject() { ++spartaStats.coarseRejects; }
void SV_SpartaStatExactReject() { ++spartaStats.exactRejects; }
void SV_SpartaStatBoneBuild() { ++spartaStats.boneBuilds; }
void SV_SpartaStatBoneCacheHit() { ++spartaStats.boneCacheHits; }
void SV_SpartaStatPlaneCacheHit() { ++spartaStats.planeCacheHits; }
void SV_SpartaStatPrunedBones(uint64 count) { spartaStats.prunedBones += count; }
void SV_SpartaStatBuildTimeUs(uint64 us) { spartaStats.buildTimeUs += us; }

bool SV_SpartaRewindEnabled()
{
	return sv_sparta_hitbox_rewind.value != 0.0f &&
		(g_eGameType == GT_CStrike || g_eGameType == GT_CZero);
}

bool SV_SpartaShotTrace(const edict_t *source)
{
	return source && spartaCaptured && spartaPoseShooter && spartaPoseShooter == host_client &&
		spartaPoseShooter->edict == source && SV_SpartaRewindEnabled();
}

static sparta_pose::Pose SV_SpartaPacketPose(const entity_state_t &state)
{
	sparta_pose::Pose pose{};
	pose.model = state.modelindex;
	pose.sequence = state.sequence;
	pose.gait = state.gaitsequence;
	pose.frame = state.frame;
	pose.angles[0] = state.angles[0];
	pose.angles[1] = state.angles[1];
	pose.angles[2] = state.angles[2];
	for (int i = 0; i < 4; ++i) pose.controllers[i] = state.controller[i];
	pose.blends[0] = state.blending[0];
	pose.blends[1] = state.blending[1];
	pose.hull = state.usehull;
	pose.framerate = state.framerate;
	return pose;
}

static bool SV_SpartaCompatiblePacket(const entity_state_t *packet, int model)
{
	return packet && model > 0 && packet->modelindex == model && packet->health > 0 && !packet->spectator &&
		!(packet->effects & EF_NOINTERP) && packet->usehull >= 0 && packet->usehull <= 1;
}

static void SV_SpartaApplyPacketExtra(const client_t *observer, int frameSequence, double sentTime,
	int targetSlot, int targetUserid, sparta_pose::Pose &pose)
{
	if (!observer || targetSlot < 0 || targetSlot >= MAX_CLIENTS)
		return;
	const auto obsSlot = observer - g_psvs.clients;
	if (obsSlot < 0 || obsSlot >= MAX_CLIENTS)
		return;
	const int ring = frameSequence & SPARTA_HISTORY_MASK;
	const auto &stamp = spartaFrameStamps[obsSlot][ring];
	if (stamp.sequence != frameSequence || stamp.observerUserid != observer->userid ||
		stamp.spawnCount != g_psvs.spawncount || stamp.sentTime != sentTime)
		return;
	const auto &extra = spartaFrameExtras[obsSlot][ring][targetSlot];
	if (!(extra.flags & SPARTA_EXTRA_VALID) || extra.targetUserid != targetUserid)
		return;
	pose.gaitYaw = extra.gaitYaw;
	pose.hasGaitYaw = true;
	if (extra.flags & SPARTA_EXTRA_HAS_GAIT)
	{
		pose.gaitFrame = extra.gaitFrame;
		pose.hasGaitFrame = true;
	}
	if (extra.flags & SPARTA_EXTRA_HAS_SHIELD)
	{
		pose.hasSkipShield = true;
		pose.skipShield = (extra.flags & SPARTA_EXTRA_SKIP_SHIELD) != 0;
	}
}

void SV_SpartaRecordClientFrame(const client_t *observer, const client_frame_t *frame)
{
	if (!SV_SpartaRewindEnabled() || !observer || !frame || !frame->entities.entities ||
		observer->fakeclient || observer->proxy || !observer->active)
		return;
	const auto obsSlot = observer - g_psvs.clients;
	if (obsSlot < 0 || obsSlot >= MAX_CLIENTS)
		return;
	const int frameSequence = observer->netchan.outgoing_sequence;
	const int ring = frameSequence & SPARTA_HISTORY_MASK;
	auto &stamp = spartaFrameStamps[obsSlot][ring];
	stamp.sequence = frameSequence;
	stamp.observerUserid = observer->userid;
	stamp.spawnCount = g_psvs.spawncount;
	stamp.sentTime = frame->senttime;

	auto *extras = spartaFrameExtras[obsSlot][ring];
	const int maxSlots = g_psvs.maxclients < MAX_CLIENTS ? g_psvs.maxclients : MAX_CLIENTS;
	for (int s = 0; s < maxSlots; ++s)
		extras[s].flags = 0;

	const auto &pack = frame->entities;
	for (int i = 0; i < pack.num_entities; ++i)
	{
		const auto &state = pack.entities[i];
		if (state.number <= 0)
			continue;
		if (state.number > maxSlots)
			break;
		const int targetSlot = state.number - 1;
		if (targetSlot == obsSlot)
			continue;
		const auto &target = g_psvs.clients[targetSlot];
		if (!target.active || !target.edict || target.edict->free)
			continue;

		auto &tracker = spartaObserverGaits[obsSlot][targetSlot];
		const bool identityChanged = tracker.spawnCount != g_psvs.spawncount ||
			tracker.observerUserid != observer->userid ||
			tracker.targetUserid != target.userid ||
			tracker.modelindex != state.modelindex;
		if (state.health <= 0 || state.spectator || (state.effects & EF_NOINTERP))
		{
			tracker.state = sparta_pose::GaitState{};
			tracker.spawnCount = g_psvs.spawncount;
			tracker.observerUserid = observer->userid;
			tracker.targetUserid = target.userid;
			tracker.modelindex = state.modelindex;
			continue;
		}
		const bool teleported = !identityChanged && tracker.state.initialized &&
			SV_UnlagCheckTeleport(const_cast<vec_t *>(state.origin), tracker.state.prevOrigin);
		if (identityChanged)
		{
			tracker.spawnCount = g_psvs.spawncount;
			tracker.observerUserid = observer->userid;
			tracker.targetUserid = target.userid;
			tracker.modelindex = state.modelindex;
		}
		int gaitNumFrames = 0;
		float gaitFps = 0.0f;
		float gaitLinearX = 0.0f;
		const bool hasGaitSeq = state.gaitsequence > 0 &&
			SV_SpartaGaitSeqInfo(state.modelindex, state.gaitsequence, gaitNumFrames, gaitFps, gaitLinearX);
		const float originCopy[3] = {state.origin[0], state.origin[1], state.origin[2]};
		sparta_pose::stepGait(tracker.state, frame->senttime, originCopy, state.angles[1],
			state.framerate, hasGaitSeq ? gaitNumFrames : 0, gaitFps, gaitLinearX, identityChanged || teleported);
		if (!tracker.state.initialized)
			continue;

		auto &extra = extras[targetSlot];
		extra.targetUserid = target.userid;
		extra.gaitYaw = tracker.state.gaitYaw;
		extra.gaitFrame = tracker.state.gaitFrame;
		extra.flags = SPARTA_EXTRA_VALID | SPARTA_EXTRA_HAS_SHIELD;
		if (hasGaitSeq)
			extra.flags |= SPARTA_EXTRA_HAS_GAIT;
		if (target.edict->v.gamestate == 1)
			extra.flags |= SPARTA_EXTRA_SKIP_SHIELD;
		++spartaStats.gaitPackets;
	}
}

static void SV_SpartaFindTransition(const client_t *observer, entity_state_t *anchor, int anchorDepth,
	double targetTime, int targetSlot, int targetUserid, sparta_pose::Pair &out)
{
	// The change starts at the first packet with the new sequence, never before it.
	auto *last = anchor;
	const auto outgoing = observer->netchan.outgoing_sequence;
	auto *frames = observer->frames;
	double since = frames[SV_UPDATE_MASK & (outgoing + ~anchorDepth)].senttime;
	for (int i = anchorDepth + 1; i < SV_UPDATE_BACKUP && sparta_pose::transitionWeight(targetTime, since) > 0.0f; ++i)
	{
		const int sampleSeq = outgoing + ~i;
		auto &frame = frames[SV_UPDATE_MASK & sampleSeq];
		if (!std::isfinite(frame.senttime) || frame.senttime >= since ||
			since - frame.senttime > sparta_pose::TransitionSeconds || !frame.entities.entities)
			return;
		auto *sample = SV_FindEntInPack(anchor->number, &frame.entities);
		if (!SV_SpartaCompatiblePacket(sample, anchor->modelindex) || sample->usehull != anchor->usehull ||
			SV_UnlagCheckTeleport(sample->origin, last->origin))
			return;
		if (sample->sequence != anchor->sequence)
		{
			out.previous = SV_SpartaPacketPose(*sample);
			SV_SpartaApplyPacketExtra(observer, sampleSeq, frame.senttime, targetSlot, targetUserid, out.previous);
			out.previousElapsed = since - frame.senttime;
			out.previousWeight = sparta_pose::transitionWeight(targetTime, since);
			++spartaStats.transitions;
			return;
		}
		since = frame.senttime;
		last = sample;
	}
}

static void SV_SpartaCapturePose(const client_t *observer, const client_t *client, entity_state_t *a, entity_state_t *b,
	float fraction, const vec_t *origin, int olderDepth, double olderTime, double newerTime, double targetTime)
{
	if (!client->edict || client->edict->free || !SV_SpartaCompatiblePacket(a, client->edict->v.modelindex))
		return;
	if (!b)
	{
		// ReHLDS rewound origin to `a->origin` when the target was absent from the newer frame.
		b = a;
		fraction = 0.0f;
		newerTime = olderTime;
		++spartaStats.singlePacketFallbacks;
	}
	else if (!SV_SpartaCompatiblePacket(b, client->edict->v.modelindex))
	{
		return;
	}
	const auto slot = static_cast<int>(client - g_psvs.clients);
	if (slot < 0 || slot >= MAX_CLIENTS)
		return;
	auto &entry = spartaPoseHistory[slot];
	entry.target = client->edict;
	entry.serial = client->edict->serialnumber;
	entry.userid = client->userid;
	VectorCopy(origin, entry.origin);

	sparta_pose::Pose olderPose = SV_SpartaPacketPose(*a);
	sparta_pose::Pose newerPose = SV_SpartaPacketPose(*b);
	const int outgoing = observer->netchan.outgoing_sequence;
	const int olderSeq = outgoing + ~olderDepth;
	const int newerSeq = (a != b && olderDepth > 0) ? (outgoing + ~(olderDepth - 1)) : olderSeq;
	SV_SpartaApplyPacketExtra(observer, olderSeq, olderTime, slot, client->userid, olderPose);
	SV_SpartaApplyPacketExtra(observer, newerSeq, newerTime, slot, client->userid, newerPose);

	entry.pose = {};
	entry.pose.older = olderPose;
	entry.pose.newer = newerPose;
	entry.pose.fraction = fraction;
	entry.pose.olderTime = olderTime;
	entry.pose.newerTime = newerTime;
	const bool newer = a != b && olderDepth > 0 && fraction == 1.0f;
	entry.anchorDepth = olderDepth - int(newer);
	entry.targetTime = targetTime;
	entry.transitionResolved = false;
	spartaCaptured = true;
}

const sparta_pose::Pair *SV_SpartaTracePair(const edict_t *target, bool resolve)
{
	if (!spartaPoseShooter || spartaPoseShooter != host_client || !SV_SpartaRewindEnabled() ||
		!target || target->free || target->v.deadflag != DEAD_NO || target->v.health <= 0.0f)
		return nullptr;
	const int slot = NUM_FOR_EDICT(target) - 1;
	if (slot < 0 || slot >= MAX_CLIENTS || slot >= g_psvs.maxclients)
		return nullptr;
	auto &entry = spartaPoseHistory[slot];
	const auto &client = g_psvs.clients[slot];
	if (entry.target != target || client.edict != target || !client.active || client.userid != entry.userid ||
		target->serialnumber != entry.serial || !VectorCompare(target->v.origin, entry.origin) ||
		entry.pose.older.model != target->v.modelindex)
		return nullptr;
	if (resolve && !entry.transitionResolved)
	{
		entry.transitionResolved = true;
		const auto *observer = spartaPoseShooter;
		if (observer->active && observer->frames && observer->netchan.outgoing_sequence == spartaPacketSequence &&
			entry.anchorDepth >= 0 && entry.anchorDepth < SV_UPDATE_BACKUP)
		{
			auto &frame = observer->frames[SV_UPDATE_MASK & (observer->netchan.outgoing_sequence + ~entry.anchorDepth)];
			auto *anchor = frame.entities.entities ? SV_FindEntInPack(slot + 1, &frame.entities) : nullptr;
			const auto &picked = entry.pose.fraction == 1.0f ? entry.pose.newer : entry.pose.older;
			if (SV_SpartaCompatiblePacket(anchor, picked.model) && anchor->sequence == picked.sequence &&
				anchor->usehull == picked.hull && anchor->gaitsequence == picked.gait)
				SV_SpartaFindTransition(observer, anchor, entry.anchorDepth, entry.targetTime, slot, entry.userid, entry.pose);
		}
	}
	return &entry.pose;
}

bool SV_SpartaHistoricalBox(const edict_t *target, vec_t *mins, vec_t *maxs)
{
	const auto *pair = SV_SpartaTracePair(target, false);
	if (!pair)
		return false;
	const int hull = pair->fraction == 1.0f ? pair->newer.hull : pair->older.hull;
	if (hull < 0 || hull > 1)
		return false;
	VectorCopy(player_mins[hull], mins);
	VectorCopy(player_maxs[hull], maxs);
	return true;
}

void SV_SpartaHitboxStatus()
{
	if (cmd_source != src_command)
		return;
	if (Cmd_Argc() >= 2 && !Q_stricmp(Cmd_Argv(1), "reset"))
	{
		Q_memset(&spartaStats, 0, sizeof(spartaStats));
		Con_Printf("[SPARTA Hitboxes Next] stats reset\n");
		return;
	}
	const double avgBuildUs = spartaStats.boneBuilds ? double(spartaStats.buildTimeUs) / double(spartaStats.boneBuilds) : 0.0;
	Con_Printf("[SPARTA Hitboxes Next] rewind=%d active=%d unlag=%.0f clienttrace=%.2f "
		"cmds=%llu rays=%llu hulls=%llu coarse_rej=%llu exact_rej=%llu builds=%llu cache_hits=%llu "
		"plane_hits=%llu pruned_bones=%llu build_us=%llu avg_build_us=%.2f "
		"transitions=%llu single_pkt=%llu gait_pkts=%llu\n",
		int(sv_sparta_hitbox_rewind.value != 0.0f), int(SV_SpartaRewindEnabled()),
		sv_unlag.value, sv_clienttrace.value,
		(unsigned long long)spartaStats.commands,
		(unsigned long long)spartaStats.rayTraces,
		(unsigned long long)spartaStats.hullTraces,
		(unsigned long long)spartaStats.coarseRejects,
		(unsigned long long)spartaStats.exactRejects,
		(unsigned long long)spartaStats.boneBuilds,
		(unsigned long long)spartaStats.boneCacheHits,
		(unsigned long long)spartaStats.planeCacheHits,
		(unsigned long long)spartaStats.prunedBones,
		(unsigned long long)spartaStats.buildTimeUs,
		avgBuildUs,
		(unsigned long long)spartaStats.transitions,
		(unsigned long long)spartaStats.singlePacketFallbacks,
		(unsigned long long)spartaStats.gaitPackets);
}
