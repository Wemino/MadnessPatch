#include "Common.hpp"
#include "Features.hpp"

static safetyhook::MidHook RenderCommandExecuted{};

static void OnRenderCommandExecuted(safetyhook::Context& ctx)
{
	static ULONGLONG lastTry = 0;
	ULONGLONG now = GetTickCount64();
	if (now - lastTry < 10)
		return;

	lastTry = now;

	uint32_t* idling = reinterpret_cast<uint32_t*>(GetAddress(Addr::RenderingThreadIdling));
	*idling = 1;
	reinterpret_cast<void(__cdecl*)()>(GetAddress(Addr::TickRenderingTickables))();
	*idling = 0;
}

void ApplyFixSlowLoading()
{
	if (!FixSlowLoading) return;

	MemoryHelper::MakeJMP(GetAddress(Addr::AsyncIOCacheHandles), GetAddress(Addr::AsyncIOCacheHandlesEnd));
	RenderCommandExecuted = safetyhook::create_mid(GetAddress(Addr::RenderCommandExecuted), OnRenderCommandExecuted);
}
