// The in-game window (New Vegas): Dear ImGui drawn over the game's frame (Direct3D 9 Present), with the game's keys and
// mouse held back while it is open.
//
// - Direct3D 9: IDirect3D9::CreateDevice is hooked at load, so the game's device is hooked as it is made: its Present
//   and Reset entries are pointed here.
// - DirectInput 8: the game reads keyboard and mouse through DirectInput, not window messages. The same way, the
//   device's GetDeviceState and GetDeviceData are pointed here: while the window is open the game gets no keys and no
//   mouse movement, and the mouse movement moves ImGui's pointer instead. Keys and typed text reach the window through
//   the game window's messages.

#include "Data.h"

#include <d3d9.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <shellapi.h>
#include <shlobj.h>

#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{
	using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
	using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
	using StateFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, LPVOID);
	using DataFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8A*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);

	PresentFn  g_present = nullptr;
	ResetFn    g_reset = nullptr;
	StateFn    g_state[2] = {};  // ANSI and wide DirectInput devices have their own tables
	DataFn     g_data[2] = {};
	void**     g_diTable[2] = {};
	WNDPROC    g_wndProc = nullptr;
	HWND       g_window = nullptr;
	bool       g_ready = false, g_failed = false, g_shown = false;
	std::atomic<bool> g_open{ false }, g_listen{ false };
	std::chrono::steady_clock::time_point g_closedAt{};
	float      g_mouseX = 400.0f, g_mouseY = 300.0f;

	// where the mouse comes from while the window is drawn (written to the log once, to find setups where it does not move)
	std::atomic<std::uint32_t> g_diMouse{ 0 }, g_rawMouse{ 0 }, g_winMouse{ 0 };

	std::mutex                                   g_kindLock;
	std::unordered_map<void*, int>               g_kind;  // device -> 1 keyboard, 2 mouse, 0 other

	bool WritePointer(void** a_where, void* a_value)
	{
		DWORD old = 0;
		if (!VirtualProtect(a_where, sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
		*a_where = a_value;
		VirtualProtect(a_where, sizeof(void*), old, &old);
		return true;
	}

	// keys and mouse stay with the window while it is open, and for a moment after it closes (the Esc that closed it)
	// Only while the window is really drawn: if it cannot be drawn, the game keeps its keys and mouse (version 1 held them
	// back whenever the item was used, so without a window the game stopped responding).
	bool Blocking() { return g_shown || (g_ready && std::chrono::steady_clock::now() - g_closedAt < 400ms); }

	int KindOf(IDirectInputDevice8A* a_device)
	{
		{
			std::scoped_lock l(g_kindLock);
			if (const auto it = g_kind.find(a_device); it != g_kind.end()) return it->second;
		}
		DIDEVCAPS caps{};
		caps.dwSize = sizeof(caps);
		int kind = 0;
		if (SUCCEEDED(a_device->GetCapabilities(&caps))) {
			const auto type = GET_DIDEVICE_TYPE(caps.dwDevType);
			kind = type == DI8DEVTYPE_KEYBOARD ? 1 : type == DI8DEVTYPE_MOUSE ? 2 : 0;
		}
		std::scoped_lock l(g_kindLock);
		g_kind[a_device] = kind;
		return kind;
	}

	void MouseMove(long a_dx, long a_dy, long a_wheel)
	{
		if (!g_ready) return;
		auto& io = ImGui::GetIO();
		g_mouseX = std::clamp(g_mouseX + static_cast<float>(a_dx), 0.0f, (std::max)(1.0f, io.DisplaySize.x - 1));
		g_mouseY = std::clamp(g_mouseY + static_cast<float>(a_dy), 0.0f, (std::max)(1.0f, io.DisplaySize.y - 1));
		io.AddMousePosEvent(g_mouseX, g_mouseY);
		if (a_wheel) io.AddMouseWheelEvent(0.0f, static_cast<float>(a_wheel) / 120.0f);
	}

	void MouseButton(int a_button, bool a_down)
	{
		if (g_ready && a_button >= 0 && a_button < 5) ImGui::GetIO().AddMouseButtonEvent(a_button, a_down);
	}

	// One key press, from the game window's messages or from DirectInput (the game may hold the keyboard so that no
	// messages come). The same press can come both ways: a second one within 250 ms is the same press.
	std::chrono::steady_clock::time_point g_lastKey{};
	int                                   g_lastVk = 0;

	bool KeyPress(int a_vk)
	{
		const auto now = std::chrono::steady_clock::now();
		if (a_vk == g_lastVk && now - g_lastKey < 250ms) return g_open || g_shown;
		g_lastVk = a_vk;
		g_lastKey = now;
		if (g_open && g_listen) {
			g_listen = false;
			if (a_vk != VK_ESCAPE) Recorder::SetHotkey(a_vk);
			return true;
		}
		if (g_open && (a_vk == VK_ESCAPE || a_vk == Recorder::Hotkey())) {
			Overlay::Close();
			return true;
		}
		if (!g_open && a_vk != 0 && a_vk == Recorder::Hotkey() && Game::InGame()) {
			Overlay::Open();
			return g_open;
		}
		return false;
	}

	int VkOfDik(DWORD a_dik)
	{
		switch (a_dik) {  // keys whose scan code has the extended bit (MapVirtualKey does not know these)
		case DIK_UP: return VK_UP;
		case DIK_DOWN: return VK_DOWN;
		case DIK_LEFT: return VK_LEFT;
		case DIK_RIGHT: return VK_RIGHT;
		case DIK_HOME: return VK_HOME;
		case DIK_END: return VK_END;
		case DIK_PRIOR: return VK_PRIOR;
		case DIK_NEXT: return VK_NEXT;
		case DIK_INSERT: return VK_INSERT;
		case DIK_DELETE: return VK_DELETE;
		case DIK_RCONTROL: return VK_RCONTROL;
		case DIK_RMENU: return VK_RMENU;
		case DIK_DIVIDE: return VK_DIVIDE;
		case DIK_NUMPADENTER: return VK_RETURN;
		default: return static_cast<int>(MapVirtualKeyW(a_dik, MAPVK_VSC_TO_VK_EX));
		}
	}

	// keys ImGui uses inside the window (moving in lists and fields, deleting, Enter)
	ImGuiKey ImGuiKeyOf(int a_vk)
	{
		switch (a_vk) {
		case VK_TAB: return ImGuiKey_Tab;
		case VK_LEFT: return ImGuiKey_LeftArrow;
		case VK_RIGHT: return ImGuiKey_RightArrow;
		case VK_UP: return ImGuiKey_UpArrow;
		case VK_DOWN: return ImGuiKey_DownArrow;
		case VK_PRIOR: return ImGuiKey_PageUp;
		case VK_NEXT: return ImGuiKey_PageDown;
		case VK_HOME: return ImGuiKey_Home;
		case VK_END: return ImGuiKey_End;
		case VK_DELETE: return ImGuiKey_Delete;
		case VK_BACK: return ImGuiKey_Backspace;
		case VK_RETURN: return ImGuiKey_Enter;
		case VK_SPACE: return ImGuiKey_Space;
		default: return ImGuiKey_None;
		}
	}

	bool g_keyDown[256] = {};

	void DiKey(DWORD a_dik, bool a_down)
	{
		if (a_dik >= 256 || g_keyDown[a_dik] == a_down) return;
		g_keyDown[a_dik] = a_down;
		const int vk = VkOfDik(a_dik);
		if (!vk) return;
		if (a_down) {
			if (static bool once = false; !once) once = true, logger::info("Window: keys come from DirectInput too");
			KeyPress(vk);
		}
		if (g_ready && g_shown)
			if (const auto key = ImGuiKeyOf(vk); key != ImGuiKey_None) ImGui::GetIO().AddKeyEvent(key, a_down);
	}

	template <int W>
	HRESULT STDMETHODCALLTYPE StateHook(IDirectInputDevice8A* a_device, DWORD a_size, LPVOID a_out)
	{
		const HRESULT hr = g_state[W](a_device, a_size, a_out);
		if (FAILED(hr) || !a_out) return hr;
		const int kind = KindOf(a_device);
		if (kind == 1 && a_size >= 256) {
			const auto* keys = static_cast<const std::uint8_t*>(a_out);
			for (DWORD k = 1; k < 256; ++k) DiKey(k, (keys[k] & 0x80) != 0);
		}
		if (!Blocking()) return hr;
		if (kind == 2 && g_shown) ++g_diMouse;
		if (kind == 2 && g_shown && a_size >= sizeof(DIMOUSESTATE)) {
			if (static bool once = false; !once) once = true, logger::info("Window: the mouse comes from DirectInput (device state)");
			const auto* m = static_cast<const DIMOUSESTATE*>(a_out);
			MouseMove(m->lX, m->lY, m->lZ);
			static bool was[4] = {};
			for (int b = 0; b < 4; ++b) {
				const bool down = (m->rgbButtons[b] & 0x80) != 0;
				if (down != was[b]) MouseButton(b, down);
				was[b] = down;
			}
		}
		if (kind != 0) std::memset(a_out, 0, a_size);
		return hr;
	}

	template <int W>
	HRESULT STDMETHODCALLTYPE DataHook(IDirectInputDevice8A* a_device, DWORD a_size, LPDIDEVICEOBJECTDATA a_out, LPDWORD a_count, DWORD a_flags)
	{
		const HRESULT hr = g_data[W](a_device, a_size, a_out, a_count, a_flags);
		if (FAILED(hr) || !a_count) return hr;
		const int kind = KindOf(a_device);
		if (kind == 0) return hr;
		if (kind == 1 && a_out && !(a_flags & DIGDD_PEEK)) {
			for (DWORD i = 0; i < *a_count; ++i) {
				const auto& d = *reinterpret_cast<const DIDEVICEOBJECTDATA*>(reinterpret_cast<const std::uint8_t*>(a_out) + i * a_size);
				DiKey(d.dwOfs, (d.dwData & 0x80) != 0);
			}
		}
		if (!Blocking()) return hr;
		if (kind == 2 && g_shown) ++g_diMouse;
		if (kind == 2 && g_shown && a_out && !(a_flags & DIGDD_PEEK)) {
			if (static bool once = false; !once && *a_count) once = true, logger::info("Window: the mouse comes from DirectInput (device data)");
			for (DWORD i = 0; i < *a_count; ++i) {
				const auto& d = *reinterpret_cast<const DIDEVICEOBJECTDATA*>(reinterpret_cast<const std::uint8_t*>(a_out) + i * a_size);
				const auto  value = static_cast<long>(d.dwData);
				if (d.dwOfs == DIMOFS_X) MouseMove(value, 0, 0);
				else if (d.dwOfs == DIMOFS_Y) MouseMove(0, value, 0);
				else if (d.dwOfs == DIMOFS_Z) MouseMove(0, 0, value);
				else if (d.dwOfs >= DIMOFS_BUTTON0 && d.dwOfs <= DIMOFS_BUTTON4) MouseButton(static_cast<int>(d.dwOfs - DIMOFS_BUTTON0), (d.dwData & 0x80) != 0);
			}
		}
		*a_count = 0;  // the game sees nothing
		return hr;
	}

	// Windows raw input (WM_INPUT): some setups give the game its mouse this way (mouse fix mods) instead of DirectInput.
	// While the window is drawn, the raw mouse moves the window's pointer and does not reach the game.
	bool RawMouse(LPARAM a_l)
	{
		RAWINPUT raw{};
		UINT     size = sizeof(raw);
		if (GetRawInputData(reinterpret_cast<HRAWINPUT>(a_l), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) return false;
		if (raw.header.dwType != RIM_TYPEMOUSE) return false;
		++g_rawMouse;
		const auto& m = raw.data.mouse;
		if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) MouseMove(m.lLastX, m.lLastY, 0);
		const USHORT b = m.usButtonFlags;
		if (b & RI_MOUSE_LEFT_BUTTON_DOWN) MouseButton(0, true);
		if (b & RI_MOUSE_LEFT_BUTTON_UP) MouseButton(0, false);
		if (b & RI_MOUSE_RIGHT_BUTTON_DOWN) MouseButton(1, true);
		if (b & RI_MOUSE_RIGHT_BUTTON_UP) MouseButton(1, false);
		if (b & RI_MOUSE_MIDDLE_BUTTON_DOWN) MouseButton(2, true);
		if (b & RI_MOUSE_MIDDLE_BUTTON_UP) MouseButton(2, false);
		if (b & RI_MOUSE_WHEEL) MouseMove(0, 0, static_cast<SHORT>(m.usButtonData));
		return true;
	}

	LRESULT CALLBACK WndProcHook(HWND a_window, UINT a_msg, WPARAM a_w, LPARAM a_l)
	{
		if (g_shown && g_ready && a_msg == WM_INPUT && RawMouse(a_l)) return DefWindowProcW(a_window, a_msg, a_w, a_l);  // not to the game
		const bool press = (a_msg == WM_KEYDOWN || a_msg == WM_SYSKEYDOWN) && (a_l & 0x40000000) == 0;
		if (press && KeyPress(static_cast<int>(a_w))) return 0;
		if (g_shown && g_ready) {
			const bool mouse = a_msg >= WM_MOUSEFIRST && a_msg <= WM_MOUSELAST;  // the mouse comes from DirectInput
			if (mouse) ++g_winMouse;
			if (!mouse) ImGui_ImplWin32_WndProcHandler(a_window, a_msg, a_w, a_l);
			if ((a_msg >= WM_KEYFIRST && a_msg <= WM_KEYLAST) || mouse) return 0;
		}
		return CallWindowProcW(g_wndProc, a_window, a_msg, a_w, a_l);
	}

	void LoadFont(float a_size)
	{
		auto&           io = ImGui::GetIO();
		wchar_t         fonts[MAX_PATH]{};
		std::error_code ec;
		if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_FONTS, nullptr, 0, fonts))) {
			for (const wchar_t* name : { L"segoeui.ttf", L"arial.ttf", L"tahoma.ttf" }) {
				const auto path = std::filesystem::path(fonts) / name;
				if (!std::filesystem::exists(path, ec)) continue;
				static const ImWchar ranges[] = { 0x0020, 0x00FF, 0x0100, 0x024F, 0x0370, 0x03FF, 0x0400, 0x052F, 0x2000, 0x206F, 0x2190, 0x21FF, 0 };
				if (io.Fonts->AddFontFromFileTTF(path.string().c_str(), a_size, nullptr, ranges)) return;
			}
		}
		ImFontConfig config;
		config.SizePixels = a_size;
		io.Fonts->AddFontDefault(&config);
	}

	bool Setup(IDirect3DDevice9* a_device)
	{
		D3DDEVICE_CREATION_PARAMETERS params{};
		a_device->GetCreationParameters(&params);
		g_window = params.hFocusWindow;
		if (!g_window) return false;
		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		auto& io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
		io.ConfigInputTrickleEventQueue = false;  // all of a frame's input at once: the last mouse position (ours) counts
		ImGui::StyleColorsDark();
		RECT client{};
		GetClientRect(g_window, &client);
		const float scale = (std::max)(1.0f, static_cast<float>(client.bottom - client.top) / 1080.0f);
		LoadFont(18.0f * scale);
		ImGui::GetStyle().ScaleAllSizes(scale);
		if (!ImGui_ImplWin32_Init(g_window) || !ImGui_ImplDX9_Init(a_device)) return false;
		g_wndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcHook)));
		if (!g_wndProc) return false;
		g_mouseX = static_cast<float>(client.right - client.left) / 2;
		g_mouseY = static_cast<float>(client.bottom - client.top) / 2;
		logger::info("Window ready ({} x {}, text {:.0f} px)", client.right - client.left, client.bottom - client.top, 18.0f * scale);
		return true;
	}

	bool Init(IDirect3DDevice9* a_device)
	{
		const bool ok = Setup(a_device);
		if (!ok) logger::error("The window could not be set up on the game's frame: it cannot be shown");
		return ok;
	}

	void Draw(IDirect3DDevice9* a_device)
	{
		if (g_open != g_shown) {
			g_shown = g_open;
			if (!g_shown) {
				g_listen = false;
				g_closedAt = std::chrono::steady_clock::now();
			}
			ImGui::GetIO().ClearInputKeys();
		}
		if (!g_shown) return;
		static std::uint32_t shownFrames = 0;
		if (++shownFrames == 180)
			logger::info("Window open 180 frames: mouse input seen - DirectInput {} reads, raw input {}, Windows mouse messages {}; pointer at {:.0f}, {:.0f}",
				g_diMouse.load(), g_rawMouse.load(), g_winMouse.load(), g_mouseX, g_mouseY);

		ImGui_ImplDX9_NewFrame();
		ImGui_ImplWin32_NewFrame();
		auto& io = ImGui::GetIO();
		io.AddMousePosEvent(g_mouseX, g_mouseY);  // after the Windows mouse position ImGui_ImplWin32_NewFrame put in
		io.MouseDrawCursor = true;
		ImGui::NewFrame();
		const auto& view = io.DisplaySize;
		ImGui::SetNextWindowSize(ImVec2(view.x * 0.66f, view.y * 0.74f), ImGuiCond_Appearing);
		ImGui::SetNextWindowPos(ImVec2(view.x * 0.5f, view.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		bool open = true;
		if (ImGui::Begin(std::format("{}###slr", kName).c_str(), &open, ImGuiWindowFlags_NoCollapse)) Page::Render(open);
		ImGui::End();
		if (!open) Overlay::Close();
		ImGui::EndFrame();
		if (SUCCEEDED(a_device->BeginScene())) {
			ImGui::Render();
			ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
			a_device->EndScene();
		}
	}

	__declspec(noinline) void DrawFailed() { logger::error("The window failed while drawing and is turned off for this session"); }

	// The game shows its frame through the device's Present or its swap chain's Present; both are hooked, and the window
	// is drawn from the one that comes first (1 device, 2 swap chain).
	std::atomic<int>           g_via{ 0 };
	std::atomic<std::uint64_t> g_frames{ 0 };
	IDirect3DDevice9*          g_device = nullptr;

	bool Frame(int a_via)
	{
		int expected = 0;
		if (!g_via.compare_exchange_strong(expected, a_via) && expected != a_via) return false;
		if (const auto n = ++g_frames; n == 1 || n == 600)
			logger::info("Frame {} came through the {} Present hook", n, a_via == 1 ? "device's" : "swap chain's");
		return true;
	}

	void OnFrame(IDirect3DDevice9* a_device)
	{
		if (!g_ready && !g_failed) {
			g_ready = Init(a_device);
			g_failed = !g_ready;
		}
		if (g_ready) {
			__try {
				Draw(a_device);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				g_failed = true;
				g_ready = false;
				DrawFailed();
			}
		}
	}

	HRESULT STDMETHODCALLTYPE PresentHook(IDirect3DDevice9* a_device, const RECT* a_src, const RECT* a_dst, HWND a_window, const RGNDATA* a_dirty)
	{
		if (Frame(1)) OnFrame(a_device);
		return g_present(a_device, a_src, a_dst, a_window, a_dirty);
	}

	using ChainPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
	ChainPresentFn g_chainPresent = nullptr;

	HRESULT STDMETHODCALLTYPE ChainPresentHook(IDirect3DSwapChain9* a_chain, const RECT* a_src, const RECT* a_dst, HWND a_window, const RGNDATA* a_dirty, DWORD a_flags)
	{
		if (g_device && Frame(2)) OnFrame(g_device);
		return g_chainPresent(a_chain, a_src, a_dst, a_window, a_dirty, a_flags);
	}

	HRESULT STDMETHODCALLTYPE ResetHook(IDirect3DDevice9* a_device, D3DPRESENT_PARAMETERS* a_params)
	{
		if (g_ready) ImGui_ImplDX9_InvalidateDeviceObjects();
		const HRESULT hr = g_reset(a_device, a_params);
		if (g_ready && SUCCEEDED(hr)) ImGui_ImplDX9_CreateDeviceObjects();
		return hr;
	}

	using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
	CreateDeviceFn g_createDevice = nullptr;

	// the game's own device: its Present and Reset entries are pointed here (all devices of one kind share the table)
	std::atomic<bool> g_deviceHooked{ false };

	std::mutex g_hookLock;

	void HookDevice(IDirect3DDevice9* a_device, const char* a_how)
	{
		std::scoped_lock l(g_hookLock);
		if (g_deviceHooked) return;
		g_device = a_device;
		void** table = *reinterpret_cast<void***>(a_device);
		if (table[17] != reinterpret_cast<void*>(&PresentHook)) {
			g_reset = reinterpret_cast<ResetFn>(table[16]);
			g_present = reinterpret_cast<PresentFn>(table[17]);
		}
		const bool ok = WritePointer(&table[16], reinterpret_cast<void*>(&ResetHook)) && WritePointer(&table[17], reinterpret_cast<void*>(&PresentHook));
		// (4) only the device's table is written: no call into the device from this thread (DXVK and other
		// Direct3D 9 replacements are not made for calls from two threads; the game presents through the device)
		g_deviceHooked = ok;
		HMODULE module = nullptr;
		wchar_t name[MAX_PATH]{};
		if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(g_present), &module))
			GetModuleFileNameW(module, name, MAX_PATH - 1);
		logger::info("Game's Direct3D 9 device {:08X} ({}): Present and Reset hooked{}; Present is in {}", reinterpret_cast<std::uintptr_t>(a_device),
			a_how, ok ? "" : " - FAILED", name[0] ? std::filesystem::path(name).filename().string() : std::string("?"));
	}

	// NiDX9Renderer (pointer at 0x11F4748 in FalloutNV.exe 1.4.0.525) keeps the game's device at +0x288: CreateDevice
	// stores it there (0xE731DD). The game makes its device before NVSE plugins load, so CreateDevice is not seen; the
	// device is read from there instead, once the game has made it.
	IDirect3DDevice9* ReadRendererDevice()
	{
		__try {
			const auto renderer = *reinterpret_cast<const std::uintptr_t*>(0x11F4748);
			if (!renderer) return nullptr;
			return *reinterpret_cast<IDirect3DDevice9* const*>(renderer + 0x288);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return nullptr;
		}
	}

	// (4) The device is only hooked once the game has had it for 2 seconds: the pointer is written while CreateDevice
	// is still making it, and nothing of ours touches the device before the game has finished setting it up.
	void WatchRenderer()
	{
		IDirect3DDevice9* seen = nullptr;
		int               since = 0;
		for (int i = 0; i < 1200 && !g_deviceHooked; ++i) {  // up to 5 minutes
			auto* device = ReadRendererDevice();
			if (device && device == seen) {
				if (++since >= 8) {
					HookDevice(device, std::format("read from the game's renderer after {} ms", i * 250).c_str());
					return;
				}
			} else {
				seen = device;
				since = 0;
			}
			Sleep(250);
		}
		if (!g_deviceHooked) logger::error("The game's Direct3D device was never found: the window cannot be shown (scripts and DLLs are still recorded)");
	}

	HRESULT STDMETHODCALLTYPE CreateDeviceHook(IDirect3D9* a_d3d, UINT a_adapter, D3DDEVTYPE a_type, HWND a_window, DWORD a_flags,
		D3DPRESENT_PARAMETERS* a_params, IDirect3DDevice9** a_out)
	{
		const HRESULT hr = g_createDevice(a_d3d, a_adapter, a_type, a_window, a_flags, a_params, a_out);
		if (SUCCEEDED(hr) && a_out && *a_out) HookDevice(*a_out, "as the game made it");
		return hr;
	}

	using CreateDeviceExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*, IDirect3DDevice9Ex**);
	CreateDeviceFn   g_createDeviceEx9 = nullptr;  // IDirect3D9Ex's own CreateDevice
	CreateDeviceExFn g_createDeviceEx = nullptr;

	HRESULT STDMETHODCALLTYPE CreateDeviceHookEx9(IDirect3D9* a_d3d, UINT a_adapter, D3DDEVTYPE a_type, HWND a_window, DWORD a_flags,
		D3DPRESENT_PARAMETERS* a_params, IDirect3DDevice9** a_out)
	{
		const HRESULT hr = g_createDeviceEx9(a_d3d, a_adapter, a_type, a_window, a_flags, a_params, a_out);
		if (SUCCEEDED(hr) && a_out && *a_out) HookDevice(*a_out, "as the game made it");
		return hr;
	}

	HRESULT STDMETHODCALLTYPE CreateDeviceExHook(IDirect3D9Ex* a_d3d, UINT a_adapter, D3DDEVTYPE a_type, HWND a_window, DWORD a_flags,
		D3DPRESENT_PARAMETERS* a_params, D3DDISPLAYMODEEX* a_mode, IDirect3DDevice9Ex** a_out)
	{
		const HRESULT hr = g_createDeviceEx(a_d3d, a_adapter, a_type, a_window, a_flags, a_params, a_mode, a_out);
		if (SUCCEEDED(hr) && a_out && *a_out) HookDevice(*a_out, "as the game made it");
		return hr;
	}

	// Direct3D 9 is hooked through the game's own device: the tables of IDirect3D9's functions (shared by every one the
	// game makes) have CreateDevice pointed here, so the device the game makes is hooked as it is made. The game uses
	// Direct3D 9 or Direct3D 9Ex (FalloutNV.exe loads both, "Create D3D9Ex instance..."), so both are hooked.
	// (Version 1 before its first test made a small device of its own instead; that failed, D3DERR_INVALIDCALL.)
	bool HookD3D9(HWND)
	{
		bool ok = false;
		if (auto* d3d = Direct3DCreate9(D3D_SDK_VERSION)) {
			void** table = *reinterpret_cast<void***>(d3d);
			g_createDevice = reinterpret_cast<CreateDeviceFn>(table[16]);
			ok = WritePointer(&table[16], reinterpret_cast<void*>(&CreateDeviceHook));
			d3d->Release();
		}
		IDirect3D9Ex* ex = nullptr;
		if (SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &ex)) && ex) {
			void** table = *reinterpret_cast<void***>(ex);
			if (table[16] != reinterpret_cast<void*>(&CreateDeviceHook)) {
				g_createDeviceEx9 = reinterpret_cast<CreateDeviceFn>(table[16]);
				WritePointer(&table[16], reinterpret_cast<void*>(&CreateDeviceHookEx9));
			}
			g_createDeviceEx = reinterpret_cast<CreateDeviceExFn>(table[20]);
			ok = WritePointer(&table[20], reinterpret_cast<void*>(&CreateDeviceExHook)) || ok;
			ex->Release();
		}
		logger::info("Direct3D 9 and 9Ex CreateDevice hooked{}: the game's device is hooked when it is made", ok ? "" : " - FAILED");
		return ok;
	}

	void HookDirectInput(HWND a_window)
	{
		const GUID* kinds[2] = { &IID_IDirectInput8A, &IID_IDirectInput8W };
		for (int w = 0; w < 2; ++w) {
			void* di = nullptr;
			if (FAILED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, *kinds[w], &di, nullptr)) || !di) continue;
			auto*                 input = static_cast<IDirectInput8A*>(di);
			IDirectInputDevice8A* device = nullptr;
			if (SUCCEEDED(input->CreateDevice(GUID_SysKeyboard, &device, nullptr)) && device) {
				void** table = *reinterpret_cast<void***>(device);
				g_diTable[w] = table;
				g_state[w] = reinterpret_cast<StateFn>(table[9]);
				g_data[w] = reinterpret_cast<DataFn>(table[10]);
				WritePointer(&table[9], w ? reinterpret_cast<void*>(&StateHook<1>) : reinterpret_cast<void*>(&StateHook<0>));
				WritePointer(&table[10], w ? reinterpret_cast<void*>(&DataHook<1>) : reinterpret_cast<void*>(&DataHook<0>));
				device->Release();
			}
			input->Release();
		}
		(void)a_window;
		if (g_diTable[0] && g_diTable[0] == g_diTable[1]) {
			// one table for both: the second hook wrote over the first; both now call g_state[1], which is our own first hook
			// pointing back to the real function through g_state[0]. Use the real one directly.
			g_state[1] = g_state[0];
			g_data[1] = g_data[0];
		}
		logger::info("DirectInput hooked (keyboard and mouse are held back while the window is open)");
	}
}

namespace Overlay
{
	bool Start()
	{
		// (4) no Direct3D object of our own at load (the old CreateDevice hook made one): with DXVK, that builds a
		// whole Vulkan renderer before the game's (the likely reason a player's game with DXVK did not start). The game's own device is read from
		// its renderer once it has made it.
		HookDirectInput(nullptr);
		std::thread(WatchRenderer).detach();
		logger::info("Waiting for the game's Direct3D 9 device (read from its renderer)");
		return true;
	}

	void Open()
	{
		if (!g_ready) {
			logger::warn("Window asked to open, but it is not set up: {}", g_failed ? "its setup failed (see above)" :
				!g_deviceHooked ? "the game's Direct3D device is not hooked" : g_frames == 0 ? "no frame has come through the Present hooks yet" :
				"the first frame is still being set up");
			if (g_failed || !g_deviceHooked || g_frames == 0) return;  // nothing would draw it: the game keeps its keys and mouse
		}
		g_open = true;
	}

	bool IsOpen() { return g_open; }

	void Close()
	{
		if (g_open.exchange(false)) g_closedAt = std::chrono::steady_clock::now();
	}

	bool Ready() { return g_deviceHooked; }
	void ListenForKey() { g_listen = true; }
	bool Listening() { return g_listen; }
}
