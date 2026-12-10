// Included by r_studio.cpp after the stock Studio SetupBones implementation.
void R_StudioPlayerBlend(mstudioseqdesc_t *pseqdesc, int *pBlend, float *pPitch);

static bool SV_SpartaSpan(int offset, int count, size_t width, size_t total)
{
	if (count == 0)
		return true;
	if (count < 0 || offset < int(sizeof(studiohdr_t)) || size_t(offset) > total)
		return false;
	return size_t(count) <= (total - size_t(offset)) / width;
}

static bool SV_SpartaHeaderValid(const studiohdr_t &header)
{
	if (header.length < int(sizeof(studiohdr_t)))
		return false;
	const size_t total = size_t(header.length);
	if (header.numbones <= 0 || header.numbones > MAXSTUDIOBONES ||
		header.numhitboxes <= 0 || header.numhitboxes > STUDIO_NUM_HULLS ||
		header.numbonecontrollers < 0 || header.numbonecontrollers > MAXSTUDIOCONTROLLERS ||
		header.numseq <= 0 || header.numseq > 4096 ||
		header.numseqgroups <= 0 || header.numseqgroups > MAXSTUDIOGROUPS)
		return false;
	return SV_SpartaSpan(header.boneindex, header.numbones, sizeof(mstudiobone_t), total) &&
		SV_SpartaSpan(header.hitboxindex, header.numhitboxes, sizeof(mstudiobbox_t), total) &&
		SV_SpartaSpan(header.seqindex, header.numseq, sizeof(mstudioseqdesc_t), total) &&
		SV_SpartaSpan(header.bonecontrollerindex, header.numbonecontrollers, sizeof(mstudiobonecontroller_t), total) &&
		SV_SpartaSpan(header.seqgroupindex, header.numseqgroups, sizeof(mstudioseqgroup_t), total);
}

struct SpartaEnvelope
{
	model_t *model;
	int spawn;
	bool valid;
	int numbones;
	int numseq;
	int activeCount;
	unsigned char activeBones[MAXSTUDIOBONES];
	unsigned char lowerMask[MAXSTUDIOBONES];
	float radius;
};

static SpartaEnvelope spartaEnvelopes[MAX_MODELS];

static void SV_SpartaBuildEnvelope(const studiohdr_t &header, SpartaEnvelope &env)
{
	env.valid = false;
	env.numbones = 0;
	env.numseq = 0;
	env.activeCount = 0;
	env.radius = -1.0f;
	if (!SV_SpartaHeaderValid(header))
		return;

	const auto *base = (const byte *)&header;
	const auto *end = base + header.length;
	const auto *bones = (const mstudiobone_t *)(base + header.boneindex);
	const auto *controls = (const mstudiobonecontroller_t *)(base + header.bonecontrollerindex);
	const auto *boxes = (const mstudiobbox_t *)(base + header.hitboxindex);
	const auto *sequences = (const mstudioseqdesc_t *)(base + header.seqindex);

	for (int j = 0; j < header.numbonecontrollers; ++j)
	{
		if (controls[j].index < 0 || !std::isfinite(controls[j].start) || !std::isfinite(controls[j].end))
			return;
	}
	for (int i = 0; i < header.numbones; ++i)
	{
		if (bones[i].parent < -1 || bones[i].parent >= i)
			return;
		for (int j = 0; j < 6; ++j)
		{
			if (bones[i].bonecontroller[j] < -1 || bones[i].bonecontroller[j] >= header.numbonecontrollers)
				return;
		}
	}

	// Build hitbox-required bone chain (topologically sorted ascending) and precompute lower-body gait mask once per map.
	bool needed[MAXSTUDIOBONES]{};
	for (int i = 0; i < header.numhitboxes; ++i)
	{
		const int hbBone = boxes[i].bone;
		if (hbBone < 0 || hbBone >= header.numbones)
			return;
		for (int b = hbBone; b >= 0 && !needed[b]; b = bones[b].parent)
			needed[b] = true;
	}

	bool lower = true;
	int activeCount = 0;
	for (int i = 0; i < header.numbones; ++i)
	{
		if (!Q_strncmp(bones[i].name, "Bip01 Spine", sizeof(bones[i].name)))
			lower = false;
		else if (bones[i].parent >= 0 && !Q_strncmp(bones[bones[i].parent].name, "Bip01 Pelvis", sizeof(bones[i].name)))
			lower = true;
		env.lowerMask[i] = lower ? 1 : 0;
		if (needed[i])
			env.activeBones[activeCount++] = static_cast<unsigned char>(i);
	}
	if (activeCount <= 0)
		return;

	env.valid = true;
	env.numbones = header.numbones;
	env.numseq = header.numseq;
	env.activeCount = activeCount;

	// Scan seqgroup-0 RLE position channels on hitbox-chain bones once per map for a tight coarse radius.
	double maxAnim[MAXSTUDIOBONES][3]{};
	bool fallbackFullScale = false;
	for (int s = 0; s < header.numseq && !fallbackFullScale; ++s)
	{
		const auto &seq = sequences[s];
		if (seq.seqgroup != 0)
		{
			fallbackFullScale = true;
			break;
		}
		if (seq.numframes < 1 || seq.numblends < 1 ||
			!SV_SpartaSpan(seq.animindex, header.numbones * seq.numblends, sizeof(mstudioanim_t), size_t(header.length)))
		{
			fallbackFullScale = true;
			break;
		}
		const auto *animBase = (const mstudioanim_t *)(base + seq.animindex);
		for (int b = 0; b < seq.numblends && !fallbackFullScale; ++b)
		{
			const auto *row = animBase + b * header.numbones;
			for (int c = 0; c < activeCount && !fallbackFullScale; ++c)
			{
				const int bi = env.activeBones[c];
				const auto &anim = row[bi];
				const auto *animBytes = (const byte *)&anim;
				for (int axis = 0; axis < 3; ++axis)
				{
					if (anim.offset[axis] == 0)
						continue;
					const byte *ptr = animBytes + anim.offset[axis];
					int f = 0;
					while (f < seq.numframes)
					{
						if (ptr < base + sizeof(studiohdr_t) || ptr + sizeof(mstudioanimvalue_t) > end)
						{
							fallbackFullScale = true;
							break;
						}
						const auto *hdr = (const mstudioanimvalue_t *)ptr;
						const int valid = hdr->num.valid;
						const int total = hdr->num.total;
						if (total <= 0 || valid <= 0 || valid > total ||
							ptr + size_t(1 + valid) * sizeof(mstudioanimvalue_t) > end)
						{
							fallbackFullScale = true;
							break;
						}
						for (int k = 1; k <= valid; ++k)
						{
							const double v = std::fabs(double(hdr[k].value));
							if (v > maxAnim[bi][axis])
								maxAnim[bi][axis] = v;
						}
						ptr += size_t(1 + valid) * sizeof(mstudioanimvalue_t);
						f += total;
					}
					if (fallbackFullScale)
						break;
				}
			}
		}
	}

	double reach[MAXSTUDIOBONES]{};
	for (int c = 0; c < activeCount; ++c)
	{
		const int i = env.activeBones[c];
		const auto &bone = bones[i];
		double localSquared = 0.0;
		for (int axis = 0; axis < 3; ++axis)
		{
			const int j = bone.bonecontroller[axis];
			const double animBound = fallbackFullScale ? 32768.0 : maxAnim[i][axis];
			double limit = std::fabs(double(bone.value[axis])) + animBound * std::fabs(double(bone.scale[axis]));
			if (j != -1)
			{
				const auto &control = controls[j];
				const double low = std::fabs(double(control.start));
				const double high = std::fabs(double(control.end));
				limit += (low > high ? low : high) + ((control.type & STUDIO_RLOOP) ? 360.0 : 0.0);
			}
			localSquared += limit * limit;
		}
		reach[i] = std::sqrt(localSquared) + (bone.parent < 0 ? 0.0 : reach[bone.parent]);
		if (!std::isfinite(reach[i]))
			return;
	}
	double radius = 0.0;
	for (int i = 0; i < header.numhitboxes; ++i)
	{
		const auto &box = boxes[i];
		double localSquared = 0.0;
		for (int axis = 0; axis < 3; ++axis)
		{
			const double a = std::fabs(double(box.bbmin[axis])), b = std::fabs(double(box.bbmax[axis]));
			if (!std::isfinite(a) || !std::isfinite(b))
				return;
			const double extent = a > b ? a : b;
			localSquared += extent * extent;
		}
		const double limit = reach[box.bone] + std::sqrt(localSquared);
		if (limit > radius)
			radius = limit;
	}
	const float safe = static_cast<float>(radius * 1.01 + 2.0);
	env.radius = std::isfinite(safe) ? safe : -1.0f;
}

static const SpartaEnvelope *SV_SpartaEnsureEnvelope(int modelindex)
{
	if (modelindex <= 0 || modelindex >= MAX_MODELS)
		return nullptr;
	auto *model = g_psv.models[modelindex];
	if (!model || model->type != mod_studio)
		return nullptr;
	auto &env = spartaEnvelopes[modelindex];
	if (env.model != model || env.spawn != g_psvs.spawncount)
	{
		env.model = model;
		env.spawn = g_psvs.spawncount;
		const auto *header = (const studiohdr_t *)Mod_Extradata(model);
		if (header)
			SV_SpartaBuildEnvelope(*header, env);
		else
		{
			env.valid = false;
			env.radius = -1.0f;
		}
	}
	return env.valid ? &env : nullptr;
}

static mstudioanim_t *SV_SpartaGetAnim(model_t *model, mstudioseqdesc_t *seq)
{
	if (!model || !seq || seq->seqgroup < 0 || seq->seqgroup >= pstudiohdr->numseqgroups || seq->numblends < 1)
		return nullptr;
	if (seq->seqgroup == 0)
	{
		if (!SV_SpartaSpan(seq->animindex, pstudiohdr->numbones * seq->numblends, sizeof(mstudioanim_t), size_t(pstudiohdr->length)))
			return nullptr;
		return (mstudioanim_t *)((byte *)pstudiohdr + seq->animindex);
	}
	mstudioanim_t *anim = R_GetAnim(model, seq);
	auto *groups = (cache_user_t *)model->submodels;
	if (!groups || !groups[seq->seqgroup].data)
		return nullptr;
	return anim;
}

bool SV_SpartaGaitSeqInfo(int modelindex, int gaitsequence, int &numFrames, float &fps, float &linearMoveX)
{
	if (gaitsequence <= 0)
		return false;
	const auto *env = SV_SpartaEnsureEnvelope(modelindex);
	if (!env || gaitsequence >= env->numseq)
		return false;
	const auto *header = (const studiohdr_t *)Mod_Extradata(env->model);
	if (!header)
		return false;
	const auto *sequences = (const mstudioseqdesc_t *)((const byte *)header + header->seqindex);
	const auto &seq = sequences[gaitsequence];
	if (seq.numframes < 1)
		return false;
	numFrames = seq.numframes;
	fps = seq.fps;
	linearMoveX = seq.linearmovement[0];
	return true;
}

static float SV_SpartaClampSeqFrame(float rawFrame, int numFrames)
{
	if (numFrames <= 1 || !std::isfinite(rawFrame))
		return 0.0f;
	const float maxFrame = float(numFrames - 1) - 0.001f;
	if (rawFrame < 0.0f)
		return 0.0f;
	if (rawFrame > maxFrame)
		return maxFrame;
	return rawFrame;
}

static void SV_SpartaSlerpChain(vec4_t *q1, vec3_t *pos1, vec4_t *q2, vec3_t *pos2, float s,
	const unsigned char *chain, int count)
{
	if (s < 0.0f) s = 0.0f;
	else if (s > 1.0f) s = 1.0f;
	const float s1 = 1.0f - s;
	for (int c = 0; c < count; ++c)
	{
		const int i = chain[c];
		vec4_t q3;
		QuaternionSlerp(q1[i], q2[i], s, q3);
		q1[i][0] = q3[0];
		q1[i][1] = q3[1];
		q1[i][2] = q3[2];
		q1[i][3] = q3[3];
		pos1[i][0] = pos1[i][0] * s1 + pos2[i][0] * s;
		pos1[i][1] = pos1[i][1] * s1 + pos2[i][1] * s;
		pos1[i][2] = pos1[i][2] * s1 + pos2[i][2] * s;
	}
}

static void SV_SpartaApplyMotionZero(const mstudioseqdesc_t *seq, int numbones, vec3_t *pos)
{
	const int mtype = seq->motiontype & (STUDIO_X | STUDIO_Y | STUDIO_Z);
	if (!mtype || seq->motionbone < 0 || seq->motionbone >= numbones)
		return;
	if (mtype & STUDIO_X) pos[seq->motionbone][0] = 0.0f;
	if (mtype & STUDIO_Y) pos[seq->motionbone][1] = 0.0f;
	if (mtype & STUDIO_Z) pos[seq->motionbone][2] = 0.0f;
}

static bool SV_SpartaSampleSequence(model_t *model, const SpartaEnvelope &env, int sequenceIndex, float poseFrame,
	const unsigned char controllers[4], const unsigned char blendsIn[2], mstudiobone_t *bone,
	vec4_t *outQ, vec3_t *outPos)
{
	const int bones = pstudiohdr->numbones;
	auto *sequences = (mstudioseqdesc_t *)((byte *)pstudiohdr + pstudiohdr->seqindex);
	auto *seq = &sequences[sequenceIndex];
	const int blends = seq->numblends;
	if (seq->numframes < 1 || (blends != 1 && blends != 2 && blends != 4 && blends != 9))
		return false;
	mstudioanim_t *anim = SV_SpartaGetAnim(model, seq);
	if (!anim)
		return false;
	float adj[MAXSTUDIOCONTROLLERS]{};
	R_StudioCalcBoneAdj(0.0f, adj, controllers, controllers, 0);
	const float frame = SV_SpartaClampSeqFrame(
		seq->numframes > 1 ? (seq->numframes - 1) * poseFrame / 256.0f : 0.0f, seq->numframes);
	const int baseFrame = static_cast<int>(frame);
	const float phase = frame - float(baseFrame);

	sparta_pose::Blend plan{};
	if (!sparta_pose::blendPlan(blends, blendsIn[0], blendsIn[1], plan))
		return false;

	const unsigned char *chain = env.activeBones;
	const int count = env.activeCount;
	auto sampleInto = [&](int blendIdx, vec4_t *dstQ, vec3_t *dstPos)
	{
		mstudioanim_t *row = anim + blendIdx * bones;
		for (int c = 0; c < count; ++c)
		{
			const int i = chain[c];
			R_StudioCalcBoneQuaterion(baseFrame, phase, &bone[i], &row[i], adj, dstQ[i]);
			R_StudioCalcBonePosition(baseFrame, phase, &bone[i], &row[i], adj, dstPos[i]);
		}
		SV_SpartaApplyMotionZero(seq, bones, dstPos);
	};

	sampleInto(plan.indices[0], outQ, outPos);
	if (plan.samples > 1)
	{
		vec4_t q1[MAXSTUDIOBONES];
		vec3_t pos1[MAXSTUDIOBONES];
		sampleInto(plan.indices[1], q1, pos1);
		SV_SpartaSlerpChain(outQ, outPos, q1, pos1, plan.x, chain, count);
	}
	if (plan.samples == 4)
	{
		vec4_t q2[MAXSTUDIOBONES], q3[MAXSTUDIOBONES];
		vec3_t pos2[MAXSTUDIOBONES], pos3[MAXSTUDIOBONES];
		sampleInto(plan.indices[2], q2, pos2);
		sampleInto(plan.indices[3], q3, pos3);
		SV_SpartaSlerpChain(q2, pos2, q3, pos3, plan.x, chain, count);
		SV_SpartaSlerpChain(outQ, outPos, q2, pos2, plan.y, chain, count);
	}
	return true;
}

static void SV_SpartaApplyGait(model_t *model, const SpartaEnvelope &env, const sparta_pose::Pose &pose,
	mstudiobone_t *bone, vec4_t *q, vec3_t *pos)
{
	if (pose.gait <= 0 || pose.gait >= pstudiohdr->numseq)
		return;
	auto *sequences = (mstudioseqdesc_t *)((byte *)pstudiohdr + pstudiohdr->seqindex);
	auto *gaitSeq = &sequences[pose.gait];
	if (gaitSeq->numframes < 1)
		return;
	mstudioanim_t *gaitAnim = SV_SpartaGetAnim(model, gaitSeq);
	if (!gaitAnim)
		return;
	float adj[MAXSTUDIOCONTROLLERS]{};
	R_StudioCalcBoneAdj(0.0f, adj, pose.controllers, pose.controllers, 0);

	float rawGaitFrame = 0.0f;
	if (pose.hasGaitFrame && gaitSeq->numframes > 1 && std::isfinite(pose.gaitFrame))
	{
		const double span = double(gaitSeq->numframes);
		double wrapped = std::fmod(double(pose.gaitFrame), span);
		if (wrapped < 0.0) wrapped += span;
		// Map [0, numframes) onto [0, numframes - 1) safely for RLE span lookup.
		if (wrapped >= double(gaitSeq->numframes - 1))
			wrapped = double(gaitSeq->numframes - 1) - 0.001;
		rawGaitFrame = SV_SpartaClampSeqFrame(static_cast<float>(wrapped), gaitSeq->numframes);
	}
	const int baseFrame = static_cast<int>(rawGaitFrame);
	const float phase = rawGaitFrame - float(baseFrame);

	for (int c = 0; c < env.activeCount; ++c)
	{
		const int i = env.activeBones[c];
		if (!env.lowerMask[i])
			continue;
		R_StudioCalcBoneQuaterion(baseFrame, phase, &bone[i], &gaitAnim[i], adj, q[i]);
		R_StudioCalcBonePosition(baseFrame, phase, &bone[i], &gaitAnim[i], adj, pos[i]);
	}
	if (gaitSeq->motionbone >= 0 && gaitSeq->motionbone < pstudiohdr->numbones && env.lowerMask[gaitSeq->motionbone])
		SV_SpartaApplyMotionZero(gaitSeq, pstudiohdr->numbones, pos);
}

struct SpartaGeometry
{
	uint64 serial;
	model_t *cachedModel;
	float cachedClientTrace;
	bool ready;
	bool skipShield;
	bool planesReady;
	vec3_t cachedSize;
	int numHulls;
	int hitgroups[STUDIO_NUM_HULLS];
	hull_t hulls[STUDIO_NUM_HULLS];
	mplane_t planes[STUDIO_NUM_HULLS * 6];
	float bones[MAXSTUDIOBONES][3][4];
	sparta_pose::Bounds bounds;
};

static SpartaGeometry spartaGeometries[MAX_CLIENTS];

bool SV_SpartaCoarseBounds(const edict_t *target, vec_t *mins, vec_t *maxs)
{
	// Unknown envelopes use the exact path, not a guessed limit.
	if (!std::isfinite(sv_clienttrace.value) || sv_clienttrace.value <= 0.0f)
		return false;
	const auto *env = SV_SpartaEnsureEnvelope(target->v.modelindex);
	if (!env || env->radius < 0.0f)
		return false;
	const float radius = env->radius + 1.5f * sv_clienttrace.value + 1.0f;
	for (int axis = 0; axis < 3; ++axis)
	{
		mins[axis] = target->v.origin[axis] - radius;
		maxs[axis] = target->v.origin[axis] + radius;
	}
	return true;
}

#if defined(SPARTA_REWIND_QA)
static unsigned int spartaQaBoneBuilds;
static unsigned int spartaQaPlaneHits;
unsigned int SV_SpartaQaBoneBuilds() { return spartaQaBoneBuilds; }
unsigned int SV_SpartaQaPlaneHits() { return spartaQaPlaneHits; }
float SV_SpartaQaModelRadius(const edict_t *target)
{
	vec3_t lo, hi;
	return SV_SpartaCoarseBounds(target, lo, hi) ? (hi[0] - lo[0]) * 0.5f : -1.0f;
}
int SV_SpartaQaActiveBones(const edict_t *target)
{
	const auto *env = SV_SpartaEnsureEnvelope(target->v.modelindex);
	return env ? env->activeCount : -1;
}
#endif

static bool SV_SpartaBuildGeometry(SpartaGeometry &geometry, model_t *model, const SpartaEnvelope &env,
	const sparta_pose::Pair &pair, const edict_t *target)
{
	if (!sparta_pose::valid(pair.older, target->v.modelindex, pstudiohdr->numseq))
		return false;
	const double buildStart = Sys_FloatTime();
	const int bones = pstudiohdr->numbones;
	const int boxes = pstudiohdr->numhitboxes;
	auto *bone = (mstudiobone_t *)((byte *)pstudiohdr + pstudiohdr->boneindex);
	auto *sequences = (mstudioseqdesc_t *)((byte *)pstudiohdr + pstudiohdr->seqindex);
	const auto &olderSeq = sequences[pair.older.sequence];
	const int gaitFrames = pair.older.gait > 0 && pair.older.gait < pstudiohdr->numseq
		? sequences[pair.older.gait].numframes : 0;

	sparta_pose::Pose pose;
	if (!sparta_pose::select(pair, target->v.modelindex, pstudiohdr->numseq,
		(olderSeq.flags & STUDIO_LOOPING) != 0, pose, olderSeq.numframes, olderSeq.fps, gaitFrames))
		return false;

	auto *seq = &sequences[pose.sequence];
	const bool csGaitEligible = seq->numblends == 9 && pose.gait > 0 &&
		pose.sequence < 101 && pose.sequence != 8 && pose.sequence != 9;

	float rootPitch = 0.0f;
	float rootYaw = pose.angles[1];
	unsigned char effBlends[2] = {pose.blends[0], pose.blends[1]};
	if (csGaitEligible)
	{
		if (pose.hasGaitYaw)
		{
			rootYaw = pose.gaitYaw;
			effBlends[0] = sparta_pose::encodeYawBlend(pose.angles[1], rootYaw);
			effBlends[1] = sparta_pose::encodePitchBlend(pose.angles[0]);
		}
		else if (pose.blends[0] == 0 && pose.blends[1] == 0)
		{
			rootYaw = sparta_pose::wrap180(pose.angles[1]);
			effBlends[0] = 128;
			effBlends[1] = sparta_pose::encodePitchBlend(pose.angles[0]);
		}
		else
		{
			rootYaw = sparta_pose::inferGaitYawFromBlend(pose.angles[1], pose.blends[0]);
		}
	}
	else if (seq->numblends == 9)
	{
		// Ladder/swim/death without gaitsequence: keep root at view yaw with neutral yaw blend.
		effBlends[0] = 128;
		if (pose.hasGaitYaw || (pose.blends[0] == 0 && pose.blends[1] == 0))
			effBlends[1] = sparta_pose::encodePitchBlend(pose.angles[0]);
	}
	else if (seq->numblends == 2)
	{
		int iBlend = 0;
		float pitch = pose.angles[0];
		R_StudioPlayerBlend(seq, &iBlend, &pitch);
		effBlends[0] = static_cast<unsigned char>(iBlend < 0 ? 0 : (iBlend > 255 ? 255 : iBlend));
		rootPitch = -pitch;
	}
	else if (pose.hasGaitYaw && pose.gait > 0)
	{
		rootYaw = pose.gaitYaw;
	}

	vec4_t q[MAXSTUDIOBONES];
	vec3_t pos[MAXSTUDIOBONES];
	if (!SV_SpartaSampleSequence(model, env, pose.sequence, pose.frame, pose.controllers, effBlends, bone, q, pos))
		return false;

	// Blend from the previous sequence BEFORE applying lower-body gait, matching the CS 1.6 client.
	if (pair.previousWeight > 0.0f && pair.previousWeight <= 1.0f && pair.previous.hull == pose.hull &&
		pair.previous.sequence != pose.sequence && sparta_pose::valid(pair.previous, pose.model, pstudiohdr->numseq))
	{
		auto &prevSeq = sequences[pair.previous.sequence];
		const float prevFrame = sparta_pose::advanceFrame(pair.previous.frame, pair.previous.framerate,
			pair.previousElapsed, prevSeq.numframes, prevSeq.fps, (prevSeq.flags & STUDIO_LOOPING) != 0);
		unsigned char prevBlends[2] = {pair.previous.blends[0], pair.previous.blends[1]};
		if (prevSeq.numblends == 9)
		{
			if (csGaitEligible)
			{
				if (pair.previous.hasGaitYaw)
				{
					prevBlends[0] = sparta_pose::encodeYawBlend(pair.previous.angles[1], pair.previous.gaitYaw);
					prevBlends[1] = sparta_pose::encodePitchBlend(pair.previous.angles[0]);
				}
				else
				{
					prevBlends[0] = effBlends[0];
					if (pair.previous.blends[0] == 0 && pair.previous.blends[1] == 0)
						prevBlends[1] = sparta_pose::encodePitchBlend(pair.previous.angles[0]);
				}
			}
			else
			{
				prevBlends[0] = 128;
				if (pair.previous.hasGaitYaw || (pair.previous.blends[0] == 0 && pair.previous.blends[1] == 0))
					prevBlends[1] = sparta_pose::encodePitchBlend(pair.previous.angles[0]);
			}
		}
		else if (prevSeq.numblends == 2)
		{
			int iBlend = 0;
			float pitch = pair.previous.angles[0];
			R_StudioPlayerBlend(&prevSeq, &iBlend, &pitch);
			prevBlends[0] = static_cast<unsigned char>(iBlend < 0 ? 0 : (iBlend > 255 ? 255 : iBlend));
		}
		vec4_t oldQ[MAXSTUDIOBONES];
		vec3_t oldPos[MAXSTUDIOBONES];
		if (SV_SpartaSampleSequence(model, env, pair.previous.sequence, prevFrame, pair.previous.controllers,
			prevBlends, bone, oldQ, oldPos))
			SV_SpartaSlerpChain(q, pos, oldQ, oldPos, pair.previousWeight, env.activeBones, env.activeCount);
	}

	if (csGaitEligible)
		SV_SpartaApplyGait(model, env, pose, bone, q, pos);

	float root[3][4];
	const vec3_t angles = {rootPitch, rootYaw, pose.angles[2]};
	AngleMatrix(angles, root);
	for (int j = 0; j < 3; j++) root[j][3] = target->v.origin[j];
	for (int c = 0; c < env.activeCount; ++c)
	{
		const int i = env.activeBones[c];
		float matrix[3][4];
		QuaternionMatrix(q[i], matrix);
		for (int j = 0; j < 3; j++) matrix[j][3] = pos[i][j];
		R_ConcatTransforms(bone[i].parent < 0 ? root : geometry.bones[bone[i].parent], matrix, geometry.bones[i]);
	}

	const bool liveSkipShield = target->v.gamestate == 1 &&
		(g_eGameType == GT_TerrorStrike || g_eGameType == GT_CStrike || g_eGameType == GT_CZero);
	const bool skipShield = pose.hasSkipShield ? pose.skipShield : liveSkipShield;
	geometry.skipShield = skipShield;
	geometry.planesReady = false;

	const auto *bbox = (const mstudiobbox_t *)((const byte *)pstudiohdr + pstudiohdr->hitboxindex);
	bool anyBox = false;
	for (int i = 0; i < boxes; i++)
	{
		const auto &hitbox = bbox[i];
		if (skipShield && i == 20 && hitbox.group == 8)
			continue;
		sparta_pose::Bounds bound;
		if (!sparta_pose::transformedBounds(geometry.bones[hitbox.bone], hitbox.bbmin, hitbox.bbmax, bound))
			return false;
		if (!anyBox)
		{
			geometry.bounds = bound;
			anyBox = true;
		}
		else
		{
			for (int axis = 0; axis < 3; axis++)
			{
				if (bound.lo[axis] < geometry.bounds.lo[axis]) geometry.bounds.lo[axis] = bound.lo[axis];
				if (bound.hi[axis] > geometry.bounds.hi[axis]) geometry.bounds.hi[axis] = bound.hi[axis];
			}
		}
	}
	if (!anyBox)
		return false;

	const double elapsedSec = Sys_FloatTime() - buildStart;
	if (elapsedSec > 0.0 && elapsedSec < 1.0)
		SV_SpartaStatBuildTimeUs(static_cast<uint64>(elapsedSec * 1000000.0 + 0.5));
	SV_SpartaStatBoneBuild();
	SV_SpartaStatPrunedBones(static_cast<uint64>(bones - env.activeCount));
#if defined(SPARTA_REWIND_QA)
	++spartaQaBoneBuilds;
#endif
	return true;
}

static SpartaGeometry *SV_SpartaStudioGeometry(const edict_t *target)
{
	if (!g_spartaBulletRay || !std::isfinite(sv_clienttrace.value) || sv_clienttrace.value <= 0.0f)
		return nullptr;
	const auto *pair = SV_SpartaTracePair(target);
	if (!pair)
		return nullptr;
	const auto *env = SV_SpartaEnsureEnvelope(pair->older.model);
	if (!env)
		return nullptr;
	auto *model = env->model;
	auto &geometry = spartaGeometries[NUM_FOR_EDICT(target) - 1];
	const auto serial = SV_SpartaCommandSerial();
	if (geometry.serial != serial || geometry.cachedModel != model || geometry.cachedClientTrace != sv_clienttrace.value)
	{
		geometry.serial = serial;
		geometry.cachedModel = model;
		geometry.cachedClientTrace = sv_clienttrace.value;
		geometry.planesReady = false;
		auto *saved = pstudiohdr;
		pstudiohdr = (studiohdr_t *)Mod_Extradata(model);
		geometry.ready = pstudiohdr && SV_SpartaBuildGeometry(geometry, model, *env, *pair, target);
		pstudiohdr = saved;
	}
	else if (geometry.ready)
	{
		SV_SpartaStatBoneCacheHit();
	}
	return geometry.ready ? &geometry : nullptr;
}

static hull_t *SV_SpartaStudioHulls(const edict_t *target, const vec_t *size, int *pNumHulls)
{
	auto *geometry = SV_SpartaStudioGeometry(target);
	if (!geometry)
		return nullptr;
	SV_InitStudioHull();
	if (geometry->planesReady && VectorCompare(geometry->cachedSize, size))
	{
		Q_memcpy(studio_hull_hitgroup, geometry->hitgroups, geometry->numHulls * sizeof(int));
		SV_SpartaStatPlaneCacheHit();
#if defined(SPARTA_REWIND_QA)
		++spartaQaPlaneHits;
#endif
		*pNumHulls = geometry->numHulls;
		return &geometry->hulls[0];
	}

	const auto *header = (const studiohdr_t *)Mod_Extradata(geometry->cachedModel);
	if (!header)
		return nullptr;
#ifdef REHLDS_FIXES
	const int hitboxShieldIndex = 20;
#else
	const int hitboxShieldIndex = 21;
#endif
	const auto *pbbox = (const mstudiobbox_t *)((const byte *)header + header->hitboxindex);
	const bool skipShield = geometry->skipShield;
	int outHull = 0;
	for (int i = 0; i < header->numhitboxes; ++i)
	{
		if (skipShield && i == hitboxShieldIndex && pbbox[i].group == 8)
			continue;
		const auto &mat = geometry->bones[pbbox[i].bone];
		geometry->hitgroups[outHull] = pbbox[i].group;
		mplane_t *hullPlanes = &geometry->planes[outHull * 6];
		for (int j = 0; j < 3; ++j)
		{
			const float nx = mat[0][j];
			const float ny = mat[1][j];
			const float nz = mat[2][j];
			const float baseDist = nz * mat[2][3] + ny * mat[1][3] + nx * mat[0][3];
			const float pad = float(fabs(nx * size[0]) + fabs(ny * size[1]) + fabs(nz * size[2]));

			mplane_t *plane0 = &hullPlanes[j * 2 + 0];
			plane0->type = 5;
			plane0->normal[0] = nx;
			plane0->normal[1] = ny;
			plane0->normal[2] = nz;
			plane0->dist = (baseDist + pbbox[i].bbmax[j]) + pad;

			mplane_t *plane1 = &hullPlanes[j * 2 + 1];
			plane1->type = 5;
			plane1->normal[0] = nx;
			plane1->normal[1] = ny;
			plane1->normal[2] = nz;
			plane1->dist = (baseDist + pbbox[i].bbmin[j]) - pad;
		}
		auto &hull = geometry->hulls[outHull];
		hull.planes = hullPlanes;
		hull.clipnodes = &studio_clipnodes[0];
		hull.firstclipnode = 0;
		hull.lastclipnode = 5;
		++outHull;
	}
	if (outHull <= 0)
		return nullptr;

	geometry->numHulls = outHull;
	VectorCopy(size, geometry->cachedSize);
	geometry->planesReady = true;
	Q_memcpy(studio_hull_hitgroup, geometry->hitgroups, outHull * sizeof(int));
	*pNumHulls = outHull;
	return &geometry->hulls[0];
}

bool SV_SpartaHistoricalBounds(const edict_t *target, vec_t *mins, vec_t *maxs)
{
	const auto *geometry = SV_SpartaStudioGeometry(target);
	if (!geometry)
		return false;
	// Each Studio plane expands by at most sqrt(3) * clienttrace / 2.
	const float margin = 1.5f * sv_clienttrace.value + 1.0f;
	for (int axis = 0; axis < 3; axis++)
	{
		mins[axis] = geometry->bounds.lo[axis] - margin;
		maxs[axis] = geometry->bounds.hi[axis] + margin;
	}
	return true;
}
