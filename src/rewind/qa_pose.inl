// Isolated test tool. This code and its command are absent from the regular build.
bool g_spartaQaReference;
unsigned int g_spartaQaBoundRejects;

void SV_SpartaRewindQA()
{
	if (cmd_source != src_command || (Cmd_Argc() != 5 && Cmd_Argc() != 6) || SV_UPDATE_BACKUP < 3 || SV_UPDATE_BACKUP > 64)
		return;
	const int shooter = Q_atoi(Cmd_Argv(1)) - 1;
	const int target = Q_atoi(Cmd_Argv(2)) - 1;
	const int sequence = Q_atoi(Cmd_Argv(3));
	const bool mismatch = Q_atoi(Cmd_Argv(4)) != 0;
	const int scenario = Cmd_Argc() == 6 ? Q_atoi(Cmd_Argv(5)) : 0;
	if (shooter < 0 || shooter >= g_psvs.maxclients || target < 0 || target >= g_psvs.maxclients || shooter == target)
		return;
	auto &observer = g_psvs.clients[shooter];
	auto &subject = g_psvs.clients[target];
	if (!observer.fakeclient || !subject.fakeclient || !observer.edict || !subject.edict ||
		!observer.active || !subject.active || !sv_unlag.value || sv_unlagpush.value != 0.0f)
		return;
	edict_t *ent = subject.edict;
	vec3_t original, physMin, physMax;
	VectorCopy(ent->v.origin, original);
	VectorCopy(ent->v.mins, physMin);
	VectorCopy(ent->v.maxs, physMax);
	const int duckFlag = ent->v.flags & FL_DUCKING;
	entity_state_t states[3]{};
	const float distance = scenario == 8 ? 60.0f : 16.0f;
	for (int i = 0; i < 3; i++)
	{
		auto &state = states[i];
		state.number = target + 1;
		state.modelindex = ent->v.modelindex + (mismatch && i == 1 ? 1 : 0);
		state.health = 100;
		state.sequence = sequence;
		state.usehull = (scenario == 4 || scenario == 10 || (scenario == 5 && i == 1)) ? 1 : 0;
		state.gaitsequence = scenario == 8 ? 4 : (scenario == 11 ? 0 : (scenario == 12 ? (i == 0 ? 1 : 4) : 2));
		state.frame = i == 0 ? 48.0f : 112.0f;
		state.framerate = scenario == 8 ? 1.0f : 0.0f;
		state.blending[0] = scenario == 7 ? 0 : 127;
		state.blending[1] = 127;
		for (auto &controller : state.controller) controller = 127;
		VectorCopy(original, state.origin);
		state.origin[0] -= distance * (2 - i);
	}
	const bool hasPrevious = (scenario >= 1 && scenario <= 3) || scenario == 6 || scenario == 8;
	const int base = int(hasPrevious);
	states[2] = states[0];
	states[2].sequence = scenario == 8 ? sequence : 6;
	states[2].origin[0] -= distance;
	if (scenario == 3) states[2].modelindex++;
	if (scenario == 6) states[2].usehull = 1;
	static client_frame_t frames[64];
	Q_memset(frames, 0, sizeof(frames));
	frames[base].entities.num_entities = 1;
	frames[base].entities.entities = &states[0];
	frames[base + 1].entities.num_entities = scenario == 9 ? 0 : 1;
	frames[base + 1].entities.entities = &states[1];
	frames[base].senttime = realtime - 0.17;
	frames[base + 1].senttime = realtime - 0.07;
	if (hasPrevious)
	{
		frames[0].entities.num_entities = 1;
		frames[0].entities.entities = &states[2];
		frames[0].senttime = realtime - (scenario == 2 ? 0.55 : 0.22);
	}
	client_t *previous = host_client;
	const auto oldFrames = observer.frames;
	const auto oldSequence = observer.netchan.outgoing_sequence;
	const auto oldLatency = observer.latency;
	const auto oldLerp = observer.lastcmd.lerp_msec;
	const auto oldInterval = observer.next_messageinterval;
	const auto oldLw = observer.lw;
	const auto oldLc = observer.lc;
	const auto oldFake = observer.fakeclient;
	observer.frames = frames;
	observer.latency = 0.06f;
	observer.lastcmd.lerp_msec = 60;
	observer.next_messageinterval = 0.01;
	observer.lw = observer.lc = 1;

	if (scenario == 8)
	{
		// Feed synthetic packets through the real per-observer gait tracker so gaitFrame advances mid-stride.
		observer.fakeclient = FALSE;
		for (int f = 0; f <= base + 1; ++f)
		{
			observer.netchan.outgoing_sequence = f;
			SV_SpartaRecordClientFrame(&observer, &frames[f]);
		}
		observer.fakeclient = oldFake;
	}

	observer.netchan.outgoing_sequence = base + 2;
	host_client = &observer;
	SV_SetupMove(&observer);
	const auto *pair = SV_SpartaTracePair(ent);
	const int selected = pair != nullptr;
	const float fraction = pair ? pair->fraction : -1.0f;
	const float transition = pair ? pair->previousWeight : -1.0f;
	const int hull = pair ? (pair->fraction == 1.0f ? pair->newer.hull : pair->older.hull) : -1;
	const float rewind = ent->v.origin[0] - original[0];
	const float coarseRadius = SV_SpartaQaModelRadius(ent);

	// Exercise coarse slab rejection BEFORE building bones on the target.
	const auto beforeFar = SV_SpartaQaBoneBuilds();
	if (scenario == 11)
	{
		const vec3_t farStart = {original[0] - 420.0f, original[1] + 340.0f, original[2]};
		const vec3_t farEnd = {original[0] + 420.0f, original[1] + 340.0f, original[2]};
		const trace_t farTr = SV_Move(farStart, vec3_origin, vec3_origin, farEnd, MOVE_NORMAL, observer.edict, FALSE);
		(void)farTr;
	}
	const auto farBuilds = SV_SpartaQaBoneBuilds() - beforeFar;

	// Exercise non-point TraceHull (knife head_hull) against historical crouch hull without mutating ent->v.mins/maxs.
	int hullHit = -1;
	if (scenario == 10)
	{
		const vec3_t headMins = {-16.0f, -16.0f, -18.0f};
		const vec3_t headMaxs = {16.0f, 16.0f, 18.0f};
		const vec3_t hStart = {original[0] - 120.0f, original[1], original[2] + 52.0f};
		const vec3_t hEnd = {original[0] + 20.0f, original[1], original[2] + 52.0f};
		const trace_t hTr = SV_Move(hStart, headMins, headMaxs, hEnd, MOVE_NORMAL, observer.edict, FALSE);
		hullHit = hTr.ent == ent ? 1 : 0;
	}

	const auto beforeBuilds = SV_SpartaQaBoneBuilds();
	const auto beforePlaneHits = SV_SpartaQaPlaneHits();
	const int activeBones = SV_SpartaQaActiveBones(ent);
	g_spartaQaBoundRejects = 0;
	char grid[66]{};
	int n = 0;
	for (int z = -24; z <= 36; z += 5)
	{
		for (int y = -16; y <= 16; y += 8)
		{
			const vec3_t start = {original[0] - 180.0f, original[1] + y, original[2] + z};
			const vec3_t end = {original[0] + 12.0f, start[1], start[2]};
			const trace_t tr = SV_Move(start, vec3_origin, vec3_origin, end, MOVE_NORMAL, observer.edict, FALSE);
			g_spartaQaReference = true;
			const trace_t reference = SV_Move(start, vec3_origin, vec3_origin, end, MOVE_NORMAL, observer.edict, FALSE);
			g_spartaQaReference = false;
			if (reference.ent != tr.ent || reference.hitgroup != tr.hitgroup || fabs(reference.fraction - tr.fraction) > 0.001)
			{
				grid[n++] = '!';
				continue;
			}
#if defined(REHLDS_OPT_PEDANTIC)
			const trace_t fast = SV_Move_Point(start, end, MOVE_NORMAL, observer.edict);
			if (fast.ent != tr.ent || fast.hitgroup != tr.hitgroup || fabs(fast.fraction - tr.fraction) > 0.001)
			{
				grid[n++] = '!';
				continue;
			}
#endif
			grid[n++] = tr.ent == ent && tr.hitgroup >= 0 && tr.hitgroup <= 8 ? char('0' + tr.hitgroup) : '-';
		}
	}
	// The main grid samples the body. These rays also exercise the exact-bounds rejection.
	for (const int y : {-44, -36, 36, 44})
	{
		const vec3_t start = {original[0] - 180.0f, original[1] + y, original[2] + 1.0f};
		const vec3_t end = {original[0] + 12.0f, start[1], start[2]};
		const trace_t tr = SV_Move(start, vec3_origin, vec3_origin, end, MOVE_NORMAL, observer.edict, FALSE);
		g_spartaQaReference = true;
		const trace_t reference = SV_Move(start, vec3_origin, vec3_origin, end, MOVE_NORMAL, observer.edict, FALSE);
		g_spartaQaReference = false;
		if (reference.ent != tr.ent || reference.hitgroup != tr.hitgroup || fabs(reference.fraction - tr.fraction) > 0.001)
			grid[0] = '!';
	}
	const auto builds = SV_SpartaQaBoneBuilds() - beforeBuilds;
	const auto planeHits = SV_SpartaQaPlaneHits() - beforePlaneHits;
	SV_RestoreMove(&observer);
	const bool restored = VectorCompare(ent->v.origin, original) && !SV_SpartaTracePair(ent);
	const bool physical = VectorCompare(ent->v.mins, physMin) && VectorCompare(ent->v.maxs, physMax) &&
		(ent->v.flags & FL_DUCKING) == duckFlag;
	observer.frames = oldFrames;
	observer.netchan.outgoing_sequence = oldSequence;
	observer.latency = oldLatency;
	observer.lastcmd.lerp_msec = oldLerp;
	observer.next_messageinterval = oldInterval;
	observer.lw = oldLw;
	observer.lc = oldLc;
	host_client = previous;
	Con_Printf("SPARTA_REWIND_QA selected=%d fraction=%.3f shift=%.3f restored=%d grid=%s transition=%.3f builds=%u hull=%d physical=%d rejects=%u radius=%.1f hullhit=%d farbuilds=%u planehits=%u activebones=%d\n",
		selected, fraction, rewind, int(restored), grid, transition, builds, hull, int(physical), g_spartaQaBoundRejects, coarseRadius, hullHit, farBuilds, planeHits, activeBones);
}
