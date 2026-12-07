#include "Common.hpp"
#include "Features.hpp"

namespace BlockCameraInMenu
{
	static bool s_applied = false;
	static void* s_pc = nullptr;

	constexpr size_t InputKeyIndex = 5;
	constexpr size_t InputAxisIndex = 7;
	constexpr int IE_Released = 1;

	static void* s_client = nullptr;
	static safetyhook::VmtHook* s_clientVmt = nullptr;
	static safetyhook::VmHook* s_inputKey = nullptr;
	static safetyhook::VmHook* s_inputAxis = nullptr;

	static int __fastcall InputKey_Hook(void* client, void*, void* viewport, int32_t controllerId, int32_t keyIndex, int32_t keyNumber, int32_t event, float amount, int32_t gamepad)
	{
		if (AchievementOverlay::WantCaptureController() && event != IE_Released)
		{
			return 1;
		}

		return s_inputKey->thiscall<int>(client, viewport, controllerId, keyIndex, keyNumber, event, amount, gamepad);
	}

	static int __fastcall InputAxis_Hook(void* client, void*, void* viewport, int32_t controllerId, int32_t keyIndex, int32_t keyNumber, float delta, float deltaTime, int32_t gamepad)
	{
		if (AchievementOverlay::WantCaptureController())
		{
			return 1;
		}

		return s_inputAxis->thiscall<int>(client, viewport, controllerId, keyIndex, keyNumber, delta, deltaTime, gamepad);
	}

	static void HookViewportClient()
	{
		if (s_client) return;

		UAliceGameEngine* engine = g_State.AliceEngine;
		UGameViewportClient* viewport = engine ? engine->GameViewport : nullptr;
		if (!viewport) return;

		void* client = &viewport->VfTable_FViewportClient;
		s_clientVmt = new safetyhook::VmtHook(safetyhook::create_vmt(client));
		s_inputKey = new safetyhook::VmHook(safetyhook::create_vm(*s_clientVmt, InputKeyIndex, &InputKey_Hook));
		s_inputAxis = new safetyhook::VmHook(safetyhook::create_vm(*s_clientVmt, InputAxisIndex, &InputAxis_Hook));
		s_client = client;
	}

	void Tick()
	{
		HookViewportClient();

		AAlicePlayerController* pc = g_State.AlicePlayerController;
		if (pc)
		{
			pc->bIgnoreLookInput = AchievementOverlay::IsVisible();
		}
	}
}