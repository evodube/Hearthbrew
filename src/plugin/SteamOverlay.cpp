// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#include "SteamOverlay.h"

#include <atomic>
#include <cstdint>

namespace SteamOverlay
{
	namespace
	{
		using SteamAPICall_t = std::uint64_t;

		// Steam's callback base, declared just as its SDK does (so the compiler lays its table out as Steam's does)
		class CCallbackBase
		{
		public:
			CCallbackBase()
			{
				m_nCallbackFlags = 0;
				m_iCallback = 0;
			}
			virtual void Run(void* a_param) = 0;
			virtual void Run(void* a_param, bool a_ioFailure, SteamAPICall_t a_call) = 0;
			virtual int  GetCallbackSizeBytes() = 0;

		protected:
			std::uint8_t m_nCallbackFlags;
			int          m_iCallback;
		};

		constexpr int     kGameOverlayActivated = 300 + 31;  // GameOverlayActivated_t (its first byte: open or not)
		std::atomic<bool> g_open = false;

		class Activated : public CCallbackBase
		{
		public:
			explicit Activated(int a_size) :
				_size(a_size) {}
			void Run(void* a_param) override
			{
				if (a_param) {
					g_open = *static_cast<const std::uint8_t*>(a_param) != 0;
				}
			}
			void Run(void* a_param, bool, SteamAPICall_t) override { Run(a_param); }
			int  GetCallbackSizeBytes() override { return _size; }

		private:
			int _size;
		};

		// the event's size grew in later SDKs (1 byte, then 8): one listener for each, whichever Steam's matches
		Activated g_old{ 1 }, g_new{ 8 };
		bool      g_done = false;
	}

	void Init()
	{
		if (g_done) {
			return;
		}
		g_done = true;
		const HMODULE steam = GetModuleHandleW(L"steam_api64.dll");
		if (!steam) {
			spdlog::info("No Steam: the lab won't hold still for its overlay");
			return;
		}
		using Register = void (*)(CCallbackBase*, int);
		const auto reg = reinterpret_cast<Register>(GetProcAddress(steam, "SteamAPI_RegisterCallback"));
		if (!reg) {
			spdlog::info("Steam's callbacks not found: the lab won't hold still for its overlay");
			return;
		}
		reg(&g_old, kGameOverlayActivated);
		reg(&g_new, kGameOverlayActivated);
		spdlog::info("Listening for the Steam overlay");
	}

	bool Open() { return g_open; }
}
