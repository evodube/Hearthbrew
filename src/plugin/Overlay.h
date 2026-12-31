// Hearthbrew - brew potions by hand in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

struct IDXGISwapChain;

// The ImGui layer drawn over the game (Present hook), and the mouse and keys while the lab is open. The same plumbing
// as Hearthsworn and Hearthframe: input arrives as the game's own events, is queued here, and is handed both to ImGui
// (the cards, the buttons) and to the lab (the pestle, the dishes, the knob).
namespace Overlay
{
	struct Press
	{
		float x = 0.0f, y = 0.0f;
		int   button = 0;
		bool  down = false;
		bool  onUi = false;  // over an ImGui window when it happened: the lab ignores it
	};

	void SetOpen(bool a_open);  // the lab opened or closed
	bool IsOpen();

	// For the lab, on the main thread
	void               MousePos(float& a_x, float& a_y);
	std::vector<Press> TakePresses();
	std::vector<int>   TakeKeys();  // DirectInput scan codes pressed
	bool               ButtonHeld(int a_button);
	bool               UsingPad();
	void               SetStickOrbit(bool a_on, float a_cx = 0, float a_cy = 0, float a_r = 0);  // the right stick stirs round this (screen)
	void               ScreenSize(float& a_w, float& a_h);  // the back buffer's size: the mouse's and the drawing's
	inline constexpr int kPadSoundKey = 0x1000;  // the controller's Back: the sound panel
	inline constexpr int kPadPumpKey = 0x1001;   // the controller's left shoulder: a pump of the bellows

	// An RGBA texture for ImGui (on the render thread, from DrawUi); null if it couldn't be made
	void* CreateTexture(int a_w, int a_h, const void* a_rgba);

	bool InstallInputSink();
	void OnPresent(IDXGISwapChain* a_swapChain);
	bool AttachTo(IDXGISwapChain* a_swapChain);  // the lab's Direct3D: from Present, or the game's renderer
	bool Attached();
	void PresentFallback();  // (main.cpp) nothing from Present when the lab opens: hooked again, attached directly
	void OnMenuDisplay();     // from the lab menu's turn in the interface's drawing
	bool GameFocused();       // the game's window in front (not alt-tabbed away)
	float SecondsSinceDrawn();  // since the lab last drew a frame (counted from its opening)
	bool GameCursorShown();   // the game's own cursor (or a cursor mod's) is up and ours follows it
	int  SehFilter(EXCEPTION_POINTERS* a_info, const char* a_where);
	std::string ToUtf8(const std::wstring& a_w);
}
