// PlexBOX: start-up and the frame loop.
//
// For testing from the PC (tools/deploy.py) the app also watches for three files beside itself: "quit" closes it,
// "shot" saves screen.bmp, and "input" holds button names to press, such as "down a".

#include <xtl.h>
#include <stdio.h>
#include <string.h>
#include <deque>
#include <string>

#include "app.h"
#include "h264.h"
#include "jukebox.h"
#include "player.h"
#include "sfx.h"
#include "log.h"
#include "net.h"
#include "screen.h"
#include "ui.h"
#include "views.h"

WORD g_held; // every button down this frame; see views.h

namespace {

bool TakeFile(const char *path) // true if it was there, and removes it
{
	if (GetFileAttributesA(path) == static_cast<DWORD>(-1))
		return false;
	DeleteFileA(path);
	return true;
}

void ReadInjected(std::deque<WORD> &queue)
{
	static const struct {
		const char *name;
		WORD button;
	} names[] = { { "up", XINPUT_GAMEPAD_DPAD_UP }, { "down", XINPUT_GAMEPAD_DPAD_DOWN },
		{ "left", XINPUT_GAMEPAD_DPAD_LEFT }, { "right", XINPUT_GAMEPAD_DPAD_RIGHT }, { "a", XINPUT_GAMEPAD_A },
		{ "b", XINPUT_GAMEPAD_B }, { "x", XINPUT_GAMEPAD_X }, { "y", XINPUT_GAMEPAD_Y },
		{ "lb", XINPUT_GAMEPAD_LEFT_SHOULDER }, { "rb", XINPUT_GAMEPAD_RIGHT_SHOULDER },
		{ "back", XINPUT_GAMEPAD_BACK }, { "start", XINPUT_GAMEPAD_START }, { "lt", kLeftTrigger }, { "rt", kRightTrigger }, { "holda", kLeftTrigger | kRightTrigger } }; // holda: A, held for a moment
	FILE *file = 0;
	if (fopen_s(&file, DataPath("input").c_str(), "r") != 0 || !file)
		return;
	char word[16];
	while (fscanf_s(file, "%15s", word, static_cast<unsigned>(sizeof word)) == 1)
		for (int i = 0; i < sizeof names / sizeof names[0]; ++i)
			if (strcmp(word, names[i].name) == 0)
				queue.push_back(names[i].button);
	fclose(file);
	// while the file is still arriving it cannot be removed, and would be read a second time
	if (!DeleteFileA(DataPath("input").c_str()))
		queue.clear();
}

// Buttons newly pressed on any controller; the left stick counts as the D-pad, and a held direction repeats.
WORD ReadPad(DWORD &controller)
{
	static WORD held;
	static DWORD repeat_at;
	const WORD directions = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT |
		XINPUT_GAMEPAD_DPAD_RIGHT;
	WORD now = 0;
	for (DWORD i = 0; i < 4; ++i) {
		XINPUT_STATE state = {};
		if (XInputGetState(i, &state) != ERROR_SUCCESS)
			continue;
		WORD buttons = state.Gamepad.wButtons & ~(kLeftTrigger | kRightTrigger);
		if (state.Gamepad.bLeftTrigger > 100) buttons |= kLeftTrigger;
		if (state.Gamepad.bRightTrigger > 100) buttons |= kRightTrigger;
		if (state.Gamepad.sThumbLX < -20000) buttons |= XINPUT_GAMEPAD_DPAD_LEFT;
		if (state.Gamepad.sThumbLX > 20000) buttons |= XINPUT_GAMEPAD_DPAD_RIGHT;
		if (state.Gamepad.sThumbLY > 20000) buttons |= XINPUT_GAMEPAD_DPAD_UP;
		if (state.Gamepad.sThumbLY < -20000) buttons |= XINPUT_GAMEPAD_DPAD_DOWN;
		if (buttons)
			controller = i;
		now |= buttons;
	}
	WORD pressed = static_cast<WORD>(now & ~held);
	const DWORD time = GetTickCount();
	if (pressed & directions) {
		repeat_at = time + 400;
	} else if ((now & directions) && time >= repeat_at) {
		pressed |= now & directions;
		repeat_at = time + 110;
	}
	held = now;
	g_held = now;
	return pressed;
}

// The display's refresh, so that each frame is swapped just after one.
HANDLE g_refresh;
void WINAPI OnRefresh(D3DVBLANKDATA *)
{
	SetEvent(g_refresh);
}

volatile unsigned g_frames;

// If the drawing thread stops, says where, and still answers the PC's request to quit.
DWORD WINAPI Watchdog(LPVOID)
{
	unsigned last = 0;
	int stalled = 0;
	for (;;) {
		Sleep(2000);
		stalled = g_frames == last ? stalled + 2 : 0;
		last = g_frames;
		if (stalled == 8)
			Log("watchdog: the screen has stopped, in: %s", g_stage);
		if (stalled >= 8 && TakeFile(DataPath("quit").c_str())) {
			Log("watchdog: leaving");
			XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0);
		}
	}
}

} // namespace

void __cdecl main()
{
	const bool network = net::Init(); // the log uses it too
	LogOpen();
	Log("app: PlexBOX " PLEXBOX_VERSION " starting%s", network ? "" : ", NO NETWORK");

	IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
	D3DPRESENT_PARAMETERS present = {};
	present.BackBufferWidth = 1920;
	present.BackBufferHeight = 1080;
	present.BackBufferFormat = D3DFMT_A8R8G8B8;
	present.BackBufferCount = 1;
	present.MultiSampleType = D3DMULTISAMPLE_NONE;
	present.SwapEffect = D3DSWAPEFFECT_DISCARD;
	present.PresentationInterval = D3DPRESENT_INTERVAL_ONE;

	IDirect3DDevice9 *device = 0;
	if (!d3d || FAILED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, 0, D3DCREATE_HARDWARE_VERTEXPROCESSING | h264::DeviceFlags(),
			&present, &device)) || !ui::Init(device, present)) {
		Log("app: graphics setup failed");
		LogClose();
		return;
	}
	// While video plays, frames are swapped from our own front buffers: that swap is where the decoder's work runs.
	IDirect3DTexture9 *fronts[3] = {};
	for (int i = 0; i < 3; ++i) {
		if (FAILED(device->CreateTexture(1920, 1080, 1, 0, D3DFMT_LE_X8R8G8B8, D3DPOOL_DEFAULT, &fronts[i], 0))) {
			Log("app: no memory for the front buffers");
			LogClose();
			return;
		}
	}
	g_refresh = CreateEvent(0, FALSE, FALSE, 0);
	device->SetVerticalBlankCallback(OnRefresh);
	CloseHandle(CreateThread(0, 64 * 1024, Watchdog, 0, 0, 0));
	player::Init(device, &present); // before the first frame: the decoder is set up here
	app::Init(device);
	sfx::Preload(); // after player::Init has started the audio engine

	std::deque<WORD> injected;
	DWORD controller = 0;
	bool shot = false;
	DWORD hold_a_until = 0;
	for (unsigned frame = 0;; ++frame) {
		WORD pressed = ReadPad(controller);
		if (GetTickCount() < hold_a_until)
			g_held |= XINPUT_GAMEPAD_A;
		if (frame % 20 == 0) {
			if (TakeFile(DataPath("quit").c_str()))
				break;
			if (injected.empty())
				ReadInjected(injected);
			shot = shot || TakeFile(DataPath("shot").c_str());
			if (!injected.empty()) {
				if (injected.front() == (kLeftTrigger | kRightTrigger)) { // holda
					pressed |= XINPUT_GAMEPAD_A;
					hold_a_until = GetTickCount() + 800;
				} else {
					pressed |= injected.front();
				}
				injected.pop_front();
			}
		}
		g_stage = "updating the screens";
		const DWORD t0 = GetTickCount();
		app::Update(pressed, controller);
		const DWORD t1 = GetTickCount();
		if (app::WantsExit())
			break;
		if (t1 - t0 > 40)
			Log("main: update took %u ms", static_cast<unsigned>(t1 - t0));
		g_stage = "drawing";

		device->Clear(0, 0, D3DCLEAR_TARGET, 0xFF0C0E13, 1.0f, 0);
		ui::Begin();
		app::Draw();
		if (GetTickCount() - t1 > 40)
			Log("main: draw took %u ms", static_cast<unsigned>(GetTickCount() - t1));
		if (shot) {
			SaveScreen(device);
			shot = false;
		}
		if (!player::Decoding()) {
			g_stage = "presenting";
			player::BeforePresent();
			device->Present(0, 0, 0, 0);
			player::AfterPresent();
			++g_frames;
			continue;
		}
		g_stage = "resolving the frame";
		IDirect3DTexture9 *front = fronts[frame % 3];
		device->Resolve(D3DRESOLVE_RENDERTARGET0, 0, front, 0, 0, 0, 0, 1.0f, 0, 0);
		device->InsertFence();
		g_stage = "waiting for the display";
		WaitForSingleObject(g_refresh, 50);
		g_stage = "swapping";
		device->Swap(front, 0);
		++g_frames;
	}

	jukebox::Stop();
	player::Stop(); // the decoder must be closed before the app goes
	Log("app: done");
	LogClose();
}
