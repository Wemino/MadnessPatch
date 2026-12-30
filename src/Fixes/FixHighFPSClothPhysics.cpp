#include "Common.hpp"
#include "Features.hpp"

safetyhook::InlineHook ClothSimulator;
static safetyhook::InlineHook BoneClothSimulate{};

constexpr int CLOTH_MAX_PARTICLES = 80;

static uint32_t __fastcall ClothSimulator_Hook(void* thisPtr, int, float delta)
{
	uint8_t* cloth = (uint8_t*)thisPtr;
	int numParticles = *(int*)(cloth + 0xB8);

	bool bypass = numParticles > CLOTH_MAX_PARTICLES;

	// Dollmaker strings
	if (!bypass && *(int*)(cloth + 0xC0) == 0)
	{
		int constraints = *(int*)(cloth + 0xBC);
		bypass = (numParticles == 15 && constraints == 27) || (numParticles == 20 && constraints == 37);
	}

	if (bypass)
		return ClothSimulator.unsafe_thiscall<uint32_t>(thisPtr, delta);

	return StepClothAtFixedRate(ClothSimulator, thisPtr, delta);
}

// ---- Bone cloth ----

constexpr int BONE_CLOTH_MAX_POINTS = 1024;
constexpr double BONE_CLOTH_STALE_TIME = 0.25;
constexpr double BONE_CLOTH_FORGET_TIME = 30.0;
constexpr size_t BONE_CLOTH_MAX_STATES = 256;

// SpaceBases holds these natively, not the script's FMatrix
struct BoneAtom
{
	FQuat Rotation;
	FVector Translation;
	float Scale;
};

struct BoneClothState
{
	const FBonePoint* points = nullptr;
	int32_t numPoints = 0;
	const FBoneLink* links = nullptr;
	int32_t numLinks = 0;
	std::vector<int32_t> rootOf;
	std::vector<FVector> stepped;
	std::vector<FVector> shown;
	std::vector<FVector> offPrev, offCurr;
	double lastSeen = 0.0;
	float accumulator = TARGET_FRAME_TIME;
	float lastStepTime = TARGET_FRAME_TIME; // real time between the two blended steps
	bool primed = false;
};

static std::unordered_map<uintptr_t, BoneClothState> boneClothStates;
static double boneClothPurge = 0.0;

static double BoneClothClock()
{
	static LARGE_INTEGER frequency{};
	if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);

	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

static void PurgeBoneClothStates(double now)
{
	if (now >= boneClothPurge && now - boneClothPurge < 5.0)
		return;

	boneClothPurge = now;
	for (auto it = boneClothStates.begin(); it != boneClothStates.end();)
	{
		if (now < it->second.lastSeen || now - it->second.lastSeen > BONE_CLOTH_FORGET_TIME)
		{
			it = boneClothStates.erase(it);
		}
		else
		{
			++it;
		}
	}

	if (boneClothStates.size() > BONE_CLOTH_MAX_STATES)
	{
		// Keep the most recently used cloth states rather than dropping every character
		// and rebuilding them all on the next frame.
		std::vector<std::pair<double, uintptr_t>> ages;
		ages.reserve(boneClothStates.size());
		for (const auto& [key, state] : boneClothStates)
		{
			ages.emplace_back(state.lastSeen, key);
		}

		const size_t drop = boneClothStates.size() - BONE_CLOTH_MAX_STATES;
		std::nth_element(ages.begin(), ages.begin() + drop, ages.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
		for (size_t i = 0; i < drop; i++)
		{
			boneClothStates.erase(ages[i].second);
		}
	}
}

// the nearest fixed point by links
static void FindBoneClothRoots(BoneClothState& st)
{
	st.rootOf.assign(st.numPoints, -1);

	std::vector<int32_t> queue;
	queue.reserve(st.numPoints);
	for (int32_t i = 0; i < st.numPoints; i++)
	{
		if (st.points[i].bFixed)
		{
			st.rootOf[i] = i;
			queue.push_back(i);
		}
	}

	for (size_t head = 0; head < queue.size(); head++)
	{
		const int32_t at = queue[head];
		for (int32_t l = 0; l < st.numLinks; l++)
		{
			const FBoneLink& link = st.links[l];
			const int32_t other = link.NodeIndex0 == at ? link.NodeIndex1 : link.NodeIndex1 == at ? link.NodeIndex0 : -1;
			if (other < 0 || other >= st.numPoints || st.rootOf[other] >= 0)
				continue;

			st.rootOf[other] = st.rootOf[at];
			queue.push_back(other);
		}
	}
}

static const BoneAtom* RootOf(const BoneClothState& st, int32_t i, const BoneAtom* bases, int32_t numBases)
{
	const int32_t root = st.rootOf[i];
	if (root < 0 || root == i)
		return nullptr;

	const int32_t bone = st.points[root].BoneIndex;
	return bone >= 0 && bone < numBases ? &bases[bone] : nullptr;
}

static inline FVector ToBoneFrame(const BoneAtom& bone, const FVector& p)
{
	const float scale = fabsf(bone.Scale) > 1e-6f ? bone.Scale : 1.0f;
	return bone.Rotation.Inverse().RotateVector(p - bone.Translation) / scale;
}

static inline FVector FromBoneFrame(const BoneAtom& bone, const FVector& local)
{
	const float scale = fabsf(bone.Scale) > 1e-6f ? bone.Scale : 1.0f;
	return bone.Translation + bone.Rotation.RotateVector(local * scale);
}

static void TakeBoneClothStep(BoneClothState& st, const FBonePoint* points, const BoneAtom* bases, int32_t numBases)
{
	for (int32_t i = 0; i < st.numPoints; i++)
	{
		st.stepped[i] = points[i].CurPos;
		if (points[i].bFixed)
			continue;

		const BoneAtom* root = RootOf(st, i, bases, numBases);
		st.offCurr[i] = root ? ToBoneFrame(*root, points[i].CurPos) : points[i].CurPos;
	}
}

static void __fastcall BoneClothSimulate_Hook(UAliceGameSkelControl_Cloth* control, void*, float deltaTime)
{
	USkeletalMeshComponent* skelComp = control->SkelComponent;
	const int32_t numPoints = control->ClothBonePoints.size();
	FBonePoint* points = control->ClothBonePoints.data() && numPoints > 0 ? &control->ClothBonePoints[0] : nullptr;
	const FBoneLink* links = control->ClothBoneLinks.data();
	const int32_t numLinks = control->ClothBoneLinks.size();

	if (!skelComp || !points || numPoints <= 0 || numPoints > BONE_CLOTH_MAX_POINTS || numLinks < 0 || (numLinks > 0 && !links))
	{
		BoneClothSimulate.unsafe_thiscall<void>(control, deltaTime);
		return;
	}

	const auto* bases = reinterpret_cast<const BoneAtom*>(skelComp->SpaceBases.data());
	const int32_t numBases = skelComp->SpaceBases.size();
	if (!bases || numBases <= 0)
	{
		BoneClothSimulate.unsafe_thiscall<void>(control, deltaTime);
		return;
	}

	const double now = BoneClothClock();
	PurgeBoneClothStates(now);

	BoneClothState& st = boneClothStates[reinterpret_cast<uintptr_t>(control)];
	if (st.points != points || st.numPoints != numPoints || st.links != links || st.numLinks != numLinks)
	{
		st.points = points;
		st.numPoints = numPoints;
		st.links = links;
		st.numLinks = numLinks;
		st.stepped.assign(numPoints, FVector());
		st.shown.assign(numPoints, FVector());
		st.offPrev.assign(numPoints, FVector());
		st.offCurr.assign(numPoints, FVector());
		FindBoneClothRoots(st);
		st.primed = false;
	}

	const double elapsed = now - st.lastSeen;
	st.lastSeen = now;

	if (st.primed && (elapsed < 0.0 || elapsed > BONE_CLOTH_STALE_TIME))
	{
		st.primed = false;
	}

	for (int32_t i = 0; st.primed && i < numPoints; i++)
	{
		if (!points[i].bFixed && points[i].CurPos != st.shown[i])
		{
			st.primed = false;
		}
	}

	if (!st.primed)
	{
		BoneClothSimulate.unsafe_thiscall<void>(control, deltaTime);
		TakeBoneClothStep(st, points, bases, numBases);
		st.offPrev = st.offCurr;
		for (int32_t i = 0; i < numPoints; i++)
		{
			st.shown[i] = points[i].CurPos;
		}

		st.accumulator = TARGET_FRAME_TIME;
		st.lastStepTime = TARGET_FRAME_TIME;
		st.primed = true;
		return;
	}

	for (int32_t i = 0; i < numPoints; i++)
	{
		if (!points[i].bFixed)
		{
			points[i].CurPos = st.stepped[i];
		}
	}

	const float frameTime = static_cast<float>(elapsed);
	RunTargetSteps(st.accumulator, frameTime, frameTime, 1.0f, [&](const TargetStep& step)
	{
		std::swap(st.offPrev, st.offCurr);
		BoneClothSimulate.unsafe_thiscall<void>(control, deltaTime);
		TakeBoneClothStep(st, points, bases, numBases);
		st.lastStepTime = step.realTime;
		return true;
	});

	const float alpha = std::clamp(1.0f - (TARGET_FRAME_TIME - st.accumulator) / st.lastStepTime, 0.0f, 1.0f);
	for (int32_t i = 0; i < numPoints; i++)
	{
		if (points[i].bFixed)
			continue;

		const FVector local = st.offPrev[i] + (st.offCurr[i] - st.offPrev[i]) * alpha;
		const BoneAtom* root = RootOf(st, i, bases, numBases);
		points[i].CurPos = root ? FromBoneFrame(*root, local) : local;
		st.shown[i] = points[i].CurPos;
	}
}

void ApplyFixHighFPSClothPhysics()
{
	if (!FixHighFPSClothPhysics) return;

	ClothSimulator = HookHelper::CreateHook((void*)GetAddress(Addr::ClothSimulator), &ClothSimulator_Hook);
	BoneClothSimulate = HookHelper::CreateHook((void*)GetAddress(Addr::BoneClothSimulate), &BoneClothSimulate_Hook);
}
