// Native thread backend of the Windows port (TEM-0420 slice 2).
//
// The debugger thread of the core is started through the pthread-shaped shim
// of the OSD prelude (`neo_win_pthread_create/join/exit`, the int-handle
// shape).  This file adapts that shape to the Win32 thread API
// (`_beginthreadex`, so the CRT of the thread is initialized).  It includes
// no core header and is compiled with the compiler `_WIN32`.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <process.h>

#include <cstddef>
#include <new>

#include "win_os_api.hpp"

namespace neo::win {
namespace {

struct ThreadSlot {
  HANDLE handle = nullptr;
  void* retval = nullptr;
  bool used = false;
};

constexpr int kThreadSlots = 4;
ThreadSlot g_threads[kThreadSlots];
CRITICAL_SECTION g_lock;
bool g_lock_ready = false;

void ensure_lock() {
  // Single-threaded first use (the debugger is opened from the main
  // thread); no once-init race in practice.
  if (!g_lock_ready) {
    InitializeCriticalSection(&g_lock);
    g_lock_ready = true;
  }
}

struct ThreadStart {
  void* (*entry)(void*) = nullptr;
  void* arg = nullptr;
  void** retval_slot = nullptr;
};

unsigned __stdcall thread_trampoline(void* param) {
  ThreadStart* start = static_cast<ThreadStart*>(param);
  void* (*entry)(void*) = start->entry;
  void* arg = start->arg;
  void** retval_slot = start->retval_slot;
  delete start;
  void* retval = entry(arg);
  if (retval_slot != nullptr) *retval_slot = retval;
  return 0;
}

}  // namespace

int thread_create(int* id, void* (*entry)(void*), void* arg) {
  if (id == nullptr || entry == nullptr) return -1;
  ensure_lock();
  EnterCriticalSection(&g_lock);
  int slot = -1;
  for (int i = 0; i < kThreadSlots; ++i) {
    if (!g_threads[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    LeaveCriticalSection(&g_lock);
    return -1;
  }
  ThreadStart* start = new (std::nothrow) ThreadStart();
  if (start == nullptr) {
    LeaveCriticalSection(&g_lock);
    return -1;
  }
  start->entry = entry;
  start->arg = arg;
  start->retval_slot = &g_threads[slot].retval;
  g_threads[slot].retval = nullptr;
  const HANDLE handle = reinterpret_cast<HANDLE>(_beginthreadex(
      nullptr, 0, thread_trampoline, start, 0, nullptr));
  if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
    delete start;
    LeaveCriticalSection(&g_lock);
    return -1;
  }
  g_threads[slot].handle = handle;
  g_threads[slot].used = true;
  *id = slot + 1;
  LeaveCriticalSection(&g_lock);
  return 0;
}

int thread_join(int id, void** retval) {
  ensure_lock();
  EnterCriticalSection(&g_lock);
  if (id <= 0 || id > kThreadSlots || !g_threads[id - 1].used) {
    LeaveCriticalSection(&g_lock);
    return -1;
  }
  const HANDLE handle = g_threads[id - 1].handle;
  LeaveCriticalSection(&g_lock);
  // Joined outside the lock: the thread only touches its own slot.
  const DWORD waited = WaitForSingleObject(handle, INFINITE);
  EnterCriticalSection(&g_lock);
  void* result = g_threads[id - 1].retval;
  CloseHandle(handle);
  g_threads[id - 1].handle = nullptr;
  g_threads[id - 1].retval = nullptr;
  g_threads[id - 1].used = false;
  LeaveCriticalSection(&g_lock);
  if (retval != nullptr) *retval = retval;
  return waited == WAIT_OBJECT_0 ? 0 : -1;
}

void thread_exit(void* retval) {
  // Records the value in the joining slot when the exiting thread is a
  // debugger thread of the table; `_endthreadex` never returns.
  ensure_lock();
  EnterCriticalSection(&g_lock);
  const DWORD self = GetCurrentThreadId();
  for (int i = 0; i < kThreadSlots; ++i) {
    if (!g_threads[i].used || g_threads[i].handle == nullptr) continue;
    if (GetThreadId(g_threads[i].handle) == self) {
      g_threads[i].retval = retval;
      break;
    }
  }
  LeaveCriticalSection(&g_lock);
  _endthreadex(0);
}

}  // namespace neo::win
