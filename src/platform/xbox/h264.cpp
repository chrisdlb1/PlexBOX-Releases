// Adapted from "Xbox 360 GPU Video Decoding" (GpuH264.cpp), Copyright (C) 2026 HG-ERIK, GPL-3.0-or-later:
// https://github.com/HG-ERIK/Xbox360-GPU-Video-Decoding
// The call declarations, parameter offsets and locking below are that project's findings.
#include <xtl.h>
#include <xav.h>

#include "h264.h"
#include "log.h"

struct XAVInitEx;
XBOXAPI HRESULT WINAPI XAVInitialize(const XAVInitEx *init, DWORD affinities[XAVMaxThreadTypes]);

extern "C" {
int H264InitParamStructureEx(void *params, DWORD version, DWORD size);
void *H264DecodeCreateEx(void *params, void *low_priority);
int H264DecodeStart(void *decoder, int flags);
int H264DecodeClose(void *decoder);
int H264DecodeGetOutputInfo(void *decoder, void *info, DWORD size);
int H264DecodeGetOutputGPU(void *decoder, DWORD *frame);
int H264DecodeReturnOutputGPU(void *decoder, DWORD handle, DWORD fence);
HRESULT D3DDevice_ResetLowPriorityQueues(D3DDevice *device, DWORD queues, DWORD entries, DWORD flags);
VOID NTAPI ExRegisterTitleTerminateNotification(void *registration, BOOLEAN create);
}
long D3DDevice_InsertYieldPoint(D3DDevice *device, unsigned long a, unsigned long b);

namespace {

const int kWorkerThreads = 6, kMaxWidth = 1920, kMaxHeight = 1080, kOutputPictures = 8, kLevel = 41;

IDirect3DDevice9 *g_device;
void *g_decoder;
HANDLE g_event;
h264::ReadFn g_read;
BYTE g_params[0x10C];
volatile bool g_closing;

// The decoder's own thread works inside this lock, and the output calls must hold it too. Its address is that of one
// build of dash.ExtraAVCodecs, so the code there is checked first.
CRITICAL_SECTION *g_lock;

void FindLock()
{
	__try {
		const DWORD *code = reinterpret_cast<const DWORD *>(0x9F89CAA0);
		if (code[0] == 0x3D609FB1 && code[1] == 0x7C641B78 && code[2] == 0x386B9160)
			g_lock = reinterpret_cast<CRITICAL_SECTION *>(0x9FB09160 + 0xC4);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		g_lock = 0;
	}
	Log("h264: decoder lock %s", g_lock ? "found" : "NOT found (different decoder build)");
}

// The decoder's thread keeps its lock while it waits for video, so the drawing thread only ever tries it.
struct TryLocked {
	const bool held;
	TryLocked() : held(!g_lock || TryEnterCriticalSection(g_lock) != FALSE) {}
	~TryLocked() { if (held && g_lock) LeaveCriticalSection(g_lock); }

private:
	TryLocked &operator=(const TryLocked &);
};

// Pictures waiting to be handed back until the lock is free.
DWORD g_returns[32];
int g_return_count;
DWORD g_saved_queues;

// Whether the graphics chip is still on a piece of the decoder's work: the last one handed to low-priority queue 0
// (device +0x5F9C, +0x18) against the one the chip says it has finished.
bool JobOnGpu()
{
	BYTE *device = reinterpret_cast<BYTE *>(g_device);
	BYTE *shared = *reinterpret_cast<BYTE *volatile *>(device + 0x2B10);
	return shared && *reinterpret_cast<volatile DWORD *>(device + 0x5F9C + 0x18) !=
		*reinterpret_cast<volatile DWORD *>(shared + 0x64);
}

void ReturnPending() // with the lock held
{
	for (int i = 0; i < g_return_count; ++i)
		H264DecodeReturnOutputGPU(g_decoder, g_returns[i], 0);
	g_return_count = 0;
}

// Closes the decoder when the title is exited, so its threads never run on freed memory.
struct TerminateRegistration {
	void *routine;
	DWORD priority;
	LIST_ENTRY list;
} g_terminate;

void TerminateRoutine(TerminateRegistration *registration)
{
	ExRegisterTitleTerminateNotification(registration, FALSE);
	if (g_decoder && g_lock) {
		bool taken = false;
		for (int i = 0; i < 500 && !taken; ++i) {
			taken = TryEnterCriticalSection(g_lock) != FALSE;
			if (!taken)
				Sleep(2);
		}
		if (taken)
			LeaveCriticalSection(g_lock);
		else
			g_decoder = 0;
	}
	if (g_decoder) {
		g_closing = true;
		H264DecodeClose(g_decoder);
		g_decoder = 0;
	}
}

int __cdecl ReadThunk(void *, BYTE **data, DWORD *length, DWORD, BYTE *info)
{
	for (;;) {
		*data = 0;
		*length = 0;
		if (g_closing)
			return 0;
		__int64 stamp = 0;
		if (g_read(data, length, &stamp) && *length) {
			if (info) {
				*reinterpret_cast<__int64 *>(info + 8) = stamp;
				*reinterpret_cast<DWORD *>(info + 0x10) = 1;
			}
			return 0;
		}
		Sleep(2);
	}
}

void __cdecl NotifyThunk(void *event)
{
	SetEvent(static_cast<HANDLE>(event));
}

} // namespace

namespace h264 {

DWORD DeviceFlags()
{
	return D3DCREATE_CREATE_THREAD_ON_1 | D3DCREATE_BUFFER_2_FRAMES;
}

bool Init(IDirect3DDevice9 *device, D3DPRESENT_PARAMETERS *present)
{
	g_device = device;
	static BYTE init_output[0x80];
	DWORD init[8] = { reinterpret_cast<DWORD>(device), reinterpret_cast<DWORD>(present), FALSE, 1, 0, 0, 0,
		reinterpret_cast<DWORD>(init_output) };
	DWORD affinity[XAVMaxThreadTypes] = { 4, 1, 1 };
	HRESULT result = XAVInitialize(reinterpret_cast<const XAVInitEx *>(init), affinity);
	Log("h264: XAVInitialize 0x%08X", static_cast<unsigned>(result));
	if (FAILED(result))
		return false;
	FindLock();
	g_terminate.routine = reinterpret_cast<void *>(TerminateRoutine);
	g_terminate.priority = 100;
	ExRegisterTitleTerminateNotification(&g_terminate, TRUE);
	// The decoder records its graphics work as low-priority commands; the device has no queue for them until now.
	result = D3DDevice_ResetLowPriorityQueues(device, 1, 1024, 0);
	Log("h264: low-priority queues 0x%08X", static_cast<unsigned>(result));
	return SUCCEEDED(result);
}

bool Open(ReadFn read)
{
	g_read = read;
	g_event = CreateEvent(0, TRUE, FALSE, 0);
	g_return_count = 0;
	H264InitParamStructureEx(g_params, 0x47, sizeof g_params);
#define FIELD(offset) (*reinterpret_cast<DWORD *>(g_params + (offset)))
	g_params[0xE] = 1;
	FIELD(0x10) = 1;
	FIELD(0x14) = reinterpret_cast<DWORD>(ReadThunk);
	FIELD(0x18) = 0;
	FIELD(0x1C) = reinterpret_cast<DWORD>(NotifyThunk);
	FIELD(0x20) = reinterpret_cast<DWORD>(g_event);
	FIELD(0x24) = kWorkerThreads;
	FIELD(0x48) = 1;
	FIELD(0x58) = kMaxWidth;
	FIELD(0x5C) = kMaxHeight;
	FIELD(0x68) = 0;
	FIELD(0x70) = kLevel;
	FIELD(0x80) = reinterpret_cast<DWORD>(g_device);
	FIELD(0x94) = kOutputPictures;
	FIELD(0x9C) = 1;
	FIELD(0x100) = 1;
	FIELD(0x104) = 1;
#undef FIELD
	g_decoder = H264DecodeCreateEx(g_params, 0);
	Log("h264: decoder %p", g_decoder);
	if (!g_decoder)
		return false;
	H264DecodeStart(g_decoder, 0);
	return true;
}

bool Take(Frame &frame)
{
	if (!g_decoder)
		return false;
	__declspec(align(8)) BYTE info[0xA0] = { 0 };
	TryLocked lock;
	if (!lock.held)
		return false;
	ReturnPending();
	ResetEvent(g_event);
	if (H264DecodeGetOutputInfo(g_decoder, info, sizeof info) != 0)
		return false;
	DWORD out[15] = { 0 };
	if (H264DecodeGetOutputGPU(g_decoder, out) != 0)
		return false;
	frame.pitch_y = out[4];
	frame.height_y = out[1];
	frame.pitch_c = out[5];
	frame.height_c = out[3];
	frame.y = out[6];
	frame.u = out[7];
	frame.v = out[8];
	frame.crop_x = out[9];
	frame.crop_y = out[10];
	frame.width = out[11];
	frame.height = out[12];
	frame.handle = out[14];
	frame.stamp = *reinterpret_cast<const __int64 *>(info + 0x60);
	return true;
}

void Pump()
{
	if (!g_decoder)
		return;
	TryLocked lock;
	if (lock.held)
		ReturnPending();
}

void HideQueue()
{
	DWORD *queues = reinterpret_cast<DWORD *>(reinterpret_cast<BYTE *>(g_device) + 0x6008);
	g_saved_queues = *queues;
	*queues = 0;
}

void ShowQueue()
{
	*reinterpret_cast<DWORD *>(reinterpret_cast<BYTE *>(g_device) + 0x6008) = g_saved_queues;
}

void Release(const Frame &frame)
{
	if (!g_decoder)
		return;
	if (g_return_count < 32)
		g_returns[g_return_count++] = frame.handle;
	TryLocked lock;
	if (lock.held)
		ReturnPending();
}

void Close()
{
	if (!g_decoder)
		return;
	g_closing = true;
	if (g_lock) {
		EnterCriticalSection(g_lock);
		ReturnPending();
		LeaveCriticalSection(g_lock);
	}
	// Let the queued graphics work finish: it only runs at yield points.
	const DWORD start = GetTickCount();
	while (*static_cast<DWORD *>(g_decoder) == 0x20000420 &&
		*reinterpret_cast<long *>(static_cast<BYTE *>(g_decoder) + 0x63E4) > 0 && GetTickCount() - start < 3000) {
		for (int i = 0; i < 16; ++i)
			D3DDevice_InsertYieldPoint(g_device, 64, 0);
		const DWORD fence = g_device->InsertFence();
		const DWORD waited = GetTickCount();
		while (g_device->IsFencePending(fence) && GetTickCount() - waited < 50)
			Sleep(1);
	}
	// Closing while the chip is still on one of its jobs leaves the chip stuck.
	const DWORD on_chip = GetTickCount();
	while (JobOnGpu() && GetTickCount() - on_chip < 2000) {
		for (int i = 0; i < 16; ++i)
			D3DDevice_InsertYieldPoint(g_device, 64, 0);
		const DWORD fence = g_device->InsertFence();
		const DWORD waited = GetTickCount();
		while (g_device->IsFencePending(fence) && GetTickCount() - waited < 50)
			Sleep(1);
	}
	const int result = H264DecodeClose(g_decoder);
	Log("h264: closed (%d)", result);
	g_decoder = 0;
	g_closing = false;
	CloseHandle(g_event);
	g_event = 0;
}

} // namespace h264
