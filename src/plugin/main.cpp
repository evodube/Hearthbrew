// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube
//
// This program is free software: you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation, either version 3 of the
// License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
// even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
// General Public License for more details.
//
// You should have received a copy of the GNU General Public License along with this program (LICENSE.txt).
// If not, see <https://www.gnu.org/licenses/>.

#include "SteamOverlay.h"
#include "Menu.h"
#include "Config.h"
#include "Lang.h"
#include "Brew.h"
#include "Potions.h"
#include "Render3D.h"
#include "Overlay.h"

// One DLL for every version: CommonLibSSE-NG built for SE and AE, every game address taken from Address Library by
// ID, and the plugin declared version-independent (add_commonlibsse_plugin ... USE_ADDRESS_LIBRARY), so it loads on
// 1.5.97, every 1.6 release (1.6.1170 included) and later ones Address Library covers, Steam and GOG.
namespace
{
	void SetupLog()
	{
		auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}
		*path /= "Hearthbrew.log";
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto log = std::make_shared<spdlog::logger>("global log", std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%H:%M:%S.%e] [%l] %v");
	}

	void LogEnvironment()
	{
		const auto ver = REL::Module::get().version();
		spdlog::info("Game version {} ({})", ver.string("."sv), REL::Module::IsAE() ? "AE" : (REL::Module::IsSE() ? "SE" : "other"));
		const auto lib = REL::Module::IsAE() ? fmt::format("Data\\SKSE\\Plugins\\versionlib-{}.bin", ver.string()) :
		                                       fmt::format("Data\\SKSE\\Plugins\\version-{}.bin", ver.string());
		std::error_code ec;
		if (std::filesystem::exists(lib, ec)) {
			spdlog::info("Address Library found: {}", lib);
		} else {
			spdlog::critical("Address Library NOT FOUND: {} - install 'Address Library for SKSE Plugins' for this game version", lib);
		}
	}

	// ------------------------------------------------------------------ Present hook (as in Hearthsworn)
	using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
	PresentFn         g_originalPresent = nullptr;
	void**            g_vtable1 = nullptr;
	PresentFn         g_originalPresent2 = nullptr;  // (a second swap chain's, if the game's was swapped for another)
	void**            g_vtable2 = nullptr;
	std::atomic<bool> g_presentDisabled{ false };

	void SafeOnPresent(IDXGISwapChain* a_sc)
	{
		__try {
			Overlay::OnPresent(a_sc);
		} __except (Overlay::SehFilter(GetExceptionInformation(), "OnPresent")) {
			g_presentDisabled = true;
		}
	}

	HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* a_sc, UINT a_sync, UINT a_flags)
	{
		if (!g_presentDisabled) {
			SafeOnPresent(a_sc);
		}
		if (g_vtable2 && *reinterpret_cast<void***>(a_sc) == g_vtable2) {
			return g_originalPresent2(a_sc, a_sync, a_flags);
		}
		return g_originalPresent(a_sc, a_sync, a_flags);
	}

	// which module a function lives in (for the log)
	std::string ModuleOf(const void* a_fn)
	{
		HMODULE m = nullptr;
		if (!a_fn || !::GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(a_fn), &m)) {
			return "unknown";
		}
		char path[MAX_PATH]{};
		::GetModuleFileNameA(m, path, MAX_PATH);
		const std::string_view v(path);
		const auto             slash = v.find_last_of("\\/");
		return std::string(slash == std::string_view::npos ? v : v.substr(slash + 1));
	}

	bool PatchPresentSlot(IDXGISwapChain* a_sc)
	{
		auto** vtable = *reinterpret_cast<void***>(a_sc);
		if (vtable[8] == reinterpret_cast<void*>(&HookedPresent)) {
			return true;
		}
		DWORD old = 0;
		if (!::VirtualProtect(&vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
			spdlog::error("VirtualProtect failed ({})", ::GetLastError());
			return false;
		}
		if (vtable == g_vtable1 || vtable == g_vtable2) {
			// hooked over by another mod since: hooking it again would call round in a circle (theirs calls ours)
			::VirtualProtect(&vtable[8], sizeof(void*), old, &old);
			spdlog::warn("  Present was hooked over by {} after us: left as it is", ModuleOf(vtable[8]));
			return true;
		}
		if (!g_originalPresent) {
			g_vtable1 = vtable;
			g_originalPresent = reinterpret_cast<PresentFn>(vtable[8]);
		} else if (!g_vtable2) {
			// a second swap chain (the game's was replaced after we hooked it): its own Present kept apart
			g_vtable2 = vtable;
			g_originalPresent2 = reinterpret_cast<PresentFn>(vtable[8]);
		} else {
			::VirtualProtect(&vtable[8], sizeof(void*), old, &old);
			return false;
		}
		spdlog::info("  the game's Present is in {}", ModuleOf(vtable[8]));
		vtable[8] = reinterpret_cast<void*>(&HookedPresent);
		::VirtualProtect(&vtable[8], sizeof(void*), old, &old);
		return true;
	}

	bool SafeInstallPresentHook()
	{
		__try {
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			auto* sc = renderer ? reinterpret_cast<IDXGISwapChain*>(renderer->GetRuntimeData().renderWindows[0].swapChain) : nullptr;
			return sc && PatchPresentSlot(sc);
		} __except (Overlay::SehFilter(GetExceptionInformation(), "InstallPresentHook")) {
			return false;
		}
	}

	IDXGISwapChain* GameSwapChain()
	{
		__try {
			auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
			return renderer ? reinterpret_cast<IDXGISwapChain*>(renderer->GetRuntimeData().renderWindows[0].swapChain) : nullptr;
		} __except (Overlay::SehFilter(GetExceptionInformation(), "GameSwapChain")) {
			return nullptr;
		}
	}
}

namespace Overlay
{
	// The lab opening with nothing from Present yet (another mod's frame generation, upscaler or overlay replaced the
	// swap chain, or calls Present its own way): hooked again, and the lab attached to the game's renderer directly
	// so it can still draw inside the interface
	void PresentFallback()
	{
		auto* sc = GameSwapChain();
		if (!sc) {
			spdlog::error("Nothing from Present, and the game has no swap chain to attach to");
			return;
		}
		auto** vtable = *reinterpret_cast<void***>(sc);
		const bool ours = vtable[8] == reinterpret_cast<void*>(&HookedPresent);
		spdlog::warn("Nothing from Present yet: the game's swap chain {}; its Present {} ({})", static_cast<void*>(sc),
			ours ? "is still hooked, but never called" : "isn't ours any more", ModuleOf(vtable[8]));
		if (!ours) {
			PatchPresentSlot(sc);
		}
		AttachTo(sc);
	}
}

namespace
{
	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:
			Menu::Register();
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			Lang::Load();  // (before the potions are named)
			Render3D::Prewarm();  // (the lab's shaders, compiled in the background)
			SteamOverlay::Init();
			Brew::OnDataLoaded();
			if (!Overlay::InstallInputSink()) {
				spdlog::warn("Input events not reachable yet: trying again when a game starts");
			}
			if (SafeInstallPresentHook()) {
				spdlog::info("Present hook installed");
			} else {
				spdlog::error("Could not install the Present hook - the lab will not appear");
			}
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			if (!Overlay::InstallInputSink()) {
				spdlog::error("Could not register for input events");
			}
			Brew::OnGameLoaded();
			Potions::DressPack();
			break;
		default:
			break;
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	SetupLog();
	spdlog::info("Hearthbrew {} loaded", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string("."sv));
	LogEnvironment();
	SKSE::AllocTrampoline(64);
	Config::Load();
	if (auto* ser = SKSE::GetSerializationInterface()) {
		ser->SetUniqueID('HBRW');
		ser->SetSaveCallback(Brew::Save);
		ser->SetLoadCallback(Brew::Load);
		ser->SetRevertCallback(Brew::Revert);
	}
	if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
		spdlog::error("Could not register with the SKSE messaging interface");
		return false;
	}
	return true;
}
