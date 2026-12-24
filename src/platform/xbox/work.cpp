#include <xtl.h>
#include <deque>

#include "log.h"
#include "work.h"

namespace {

const int kWorkers = 4; // 0: Plex calls; 1 to 3: pictures

CRITICAL_SECTION g_lock;
std::deque<std::function<work::Done(int)> > g_jobs[2];
std::deque<work::Done> g_done;

DWORD WINAPI Run(LPVOID parameter)
{
	const int worker = static_cast<int>(reinterpret_cast<INT_PTR>(parameter));
	const int lane = worker == 0 ? 0 : 1;
	for (;;) {
		std::function<work::Done(int)> job;
		EnterCriticalSection(&g_lock);
		if (!g_jobs[lane].empty()) {
			job = g_jobs[lane].front();
			g_jobs[lane].pop_front();
		}
		LeaveCriticalSection(&g_lock);
		if (!job) {
			Sleep(10);
			continue;
		}
		const work::Done done = job(worker);
		if (done) {
			EnterCriticalSection(&g_lock);
			g_done.push_back(done);
			LeaveCriticalSection(&g_lock);
		}
	}
}

} // namespace

namespace work {

void Start()
{
	InitializeCriticalSection(&g_lock);
	for (int i = 0; i < kWorkers; ++i) {
		// Large stacks: TLS needs room. Hardware threads 2 to 4 leave the drawing thread its core.
		HANDLE thread = CreateThread(0, 512 * 1024, Run, reinterpret_cast<LPVOID>(static_cast<INT_PTR>(i)),
			CREATE_SUSPENDED, 0);
		XSetThreadProcessor(thread, i < 3 ? 2 + i : 1);
		ResumeThread(thread);
		CloseHandle(thread);
	}
}

void Post(int lane, const std::function<Done(int worker)> &job)
{
	EnterCriticalSection(&g_lock);
	g_jobs[lane].push_back(job);
	LeaveCriticalSection(&g_lock);
}

void Pump(int limit)
{
	for (int i = 0; i < limit; ++i) {
		Done done;
		EnterCriticalSection(&g_lock);
		if (!g_done.empty()) {
			done = g_done.front();
			g_done.pop_front();
		}
		LeaveCriticalSection(&g_lock);
		if (!done)
			return;
		const DWORD began = GetTickCount();
		done();
		if (GetTickCount() - began > 25)
			Log("work: a result took %u ms on the drawing thread", static_cast<unsigned>(GetTickCount() - began));
	}
}

void DropPictures()
{
	EnterCriticalSection(&g_lock);
	g_jobs[1].clear();
	LeaveCriticalSection(&g_lock);
}

} // namespace work
