#include "Common.hpp"
#include "Features.hpp"

static safetyhook::InlineHook MainLoop_Hook{};

static void* __fastcall Loop_Hook(int thisp, int)
{
	const bool trackDevice = EnableControllerIcons && UseSDLControllerInput;

	static bool engineUsingGamepad = false;
	if (!trackDevice && g_State.AlicePlayerController && g_State.AlicePlayerController->PlayerInput && g_State.AlicePlayerController->PlayerInput->bUsingGamepad != engineUsingGamepad)
	{
		engineUsingGamepad = g_State.AlicePlayerController->PlayerInput->bUsingGamepad;
		g_State.isUsingGamepad = engineUsingGamepad;
	}

	if (FixMissingMusicEnabled) FixMissingMusic::Tick();
	if (UnlockCompleteEditionDLC) RefreshDLCWeapon();
	if (FixAspectRatio) BlackBarGuard::Tick();
	if (trackDevice) MenuMouseCursor::Tick();

	if (AchievementSupport)
	{
		UpdateAchievementProgress();
		AchievementOverlay::Update();
		BlockCameraInMenu::Tick();
	}

	return MainLoop_Hook.fastcall<void*>(thisp);
}

void ApplyMainLoopHooks()
{
	MainLoop_Hook = HookHelper::CreateHook((void*)GetAddress(Addr::EngineTick), &Loop_Hook);
}
