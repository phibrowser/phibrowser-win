// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_frame_clock.h"

#include <dwmapi.h>

#include <algorithm>
#include <utility>

#pragma comment(lib, "dwmapi.lib")

namespace phi_client {

namespace {

const wchar_t kClockClassName[] = L"PhiFrameClock";
constexpr UINT kTickMessage = WM_APP + 0x269;

// Windows 11's compositor clock (dcomp.dll, build 22000 on): returns on the
// compositor's next frame. Looked up by name so Windows 10 still loads us.
using WaitForCompositorClockFn = DWORD(WINAPI*)(UINT, const HANDLE*, DWORD);

WaitForCompositorClockFn CompositorClock() {
  static const WaitForCompositorClockFn fn = [] {
    HMODULE dcomp = ::LoadLibraryExW(L"dcomp.dll", nullptr,
                                     LOAD_LIBRARY_SEARCH_SYSTEM32);
    return dcomp ? reinterpret_cast<WaitForCompositorClockFn>(
                       ::GetProcAddress(dcomp,
                                        "DCompositionWaitForCompositorClock"))
                 : nullptr;
  }();
  return fn;
}

// A tick unhandled this long is taken for lost and delivered again, once.
constexpr double kResendMs = 500;

// A tick reaches the UI thread posted, behind its sent messages and ahead of
// input and paint; inside a native modal loop, which a posted message does
// not wake, it is sent.
bool Deliver(HWND hwnd, bool nested) {
  return nested ? ::SendNotifyMessageW(hwnd, kTickMessage, 0, 0) != FALSE
                : ::PostMessageW(hwnd, kTickMessage, 0, 0) != FALSE;
}

// The display's frame period, for when no wait above actually waits (the
// display is off, a remote session): DWM's own refresh rate, else 60 Hz.
double FramePeriodMs() {
  DWM_TIMING_INFO timing = {};
  timing.cbSize = sizeof(timing);
  if (SUCCEEDED(::DwmGetCompositionTimingInfo(nullptr, &timing)) &&
      timing.rateRefresh.uiNumerator > 0 &&
      timing.rateRefresh.uiDenominator > 0) {
    const double hz = static_cast<double>(timing.rateRefresh.uiNumerator) /
                      timing.rateRefresh.uiDenominator;
    if (hz >= 20.0 && hz <= 500.0) {
      return 1000.0 / hz;
    }
  }
  return 1000.0 / 60.0;
}

}  // namespace

// static
double PhiFrameClock::NowMs() {
  static const double frequency = [] {
    LARGE_INTEGER f = {};
    ::QueryPerformanceFrequency(&f);
    return static_cast<double>(std::max<LONGLONG>(1, f.QuadPart));
  }();
  LARGE_INTEGER now = {};
  ::QueryPerformanceCounter(&now);
  return static_cast<double>(now.QuadPart) * 1000.0 / frequency;
}

// static
PhiFrameClock& PhiFrameClock::ForThread() {
  // Leaked on purpose, like PhiAnimator's: the worker holds a pointer to it
  // for the life of the process.
  static thread_local PhiFrameClock* clock = new PhiFrameClock();
  return *clock;
}

PhiFrameClock::PhiFrameClock() {
  WNDCLASSEXW wc = {};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = &PhiFrameClock::ClockProc;
  wc.hInstance = ::GetModuleHandleW(nullptr);
  wc.lpszClassName = kClockClassName;
  if (::RegisterClassExW(&wc) == 0 &&
      ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return;
  }
  hwnd_ = ::CreateWindowExW(0, kClockClassName, L"", 0, 0, 0, 0, 0,
                            HWND_MESSAGE, nullptr, ::GetModuleHandleW(nullptr),
                            nullptr);
  wanted_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

PhiFrameClock::~PhiFrameClock() = default;

// static
LRESULT CALLBACK PhiFrameClock::ClockProc(HWND hwnd,
                                          UINT message,
                                          WPARAM wparam,
                                          LPARAM lparam) {
  if (message == kTickMessage) {
    PhiFrameClock::ForThread().Tick();
    return 0;
  }
  return ::DefWindowProcW(hwnd, message, wparam, lparam);
}

// static
DWORD WINAPI PhiFrameClock::Pace(void* param) {
  PhiFrameClock* clock = static_cast<PhiFrameClock*>(param);
  const WaitForCompositorClockFn compositor = CompositorClock();
  HANDLE sleeper = ::CreateWaitableTimerExW(
      nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
      TIMER_ALL_ACCESS);
  if (!sleeper) {
    sleeper = ::CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
  }
  double period = FramePeriodMs();
  double last = NowMs();
  double sent_at = last;
  bool was_sent = false;  // The outstanding tick was sent, not posted.
  bool resent = false;    // It has been delivered a second time.
  for (;;) {
    if (::WaitForSingleObject(clock->wanted_, 0) != WAIT_OBJECT_0) {
      ::WaitForSingleObject(clock->wanted_, INFINITE);
      period = FramePeriodMs();  // The display may have changed meanwhile.
      last = NowMs();
    }
    // The compositor's clock, for at most a frame and a bit: it stops while
    // nothing on screen changes, and the first frame after a quiet spell
    // must not wait for it (a Settings glide's first frame came 127 ms late
    // on a 100 ms wait). Without it (Windows 10, or it did not tick), the
    // high-resolution timer paces the frame at the display's rate.
    bool waited = false;
    if (compositor) {
      waited = compositor(0, nullptr,
                          static_cast<DWORD>(period * 1.25) + 1) ==
               WAIT_OBJECT_0;
    }
    // A wait that did not wait must not turn into a spin: sleep out the
    // rest of a frame instead.
    const double now = NowMs();
    if (!waited || now - last < period * 0.5) {
      const double rest = std::max(1.0, last + period - now);
      if (sleeper) {
        LARGE_INTEGER due = {};
        due.QuadPart = -static_cast<LONGLONG>(rest * 10000.0);
        ::SetWaitableTimer(sleeper, &due, 0, nullptr, nullptr, FALSE);
        ::WaitForSingleObject(sleeper, 100);
      } else {
        ::Sleep(static_cast<DWORD>(rest));
      }
    }
    last = NowMs();
    const bool nested = ::InterlockedCompareExchange(&clock->nested_, 0, 0) > 0;
    // One tick in the queue at a time: a frame still being handled (or one
    // not yet picked up) makes this display frame a skipped one.
    if (::InterlockedCompareExchange(&clock->pending_, 1, 0) == 0) {
      sent_at = last;
      was_sent = nested;
      resent = false;
      if (!Deliver(clock->hwnd_, nested)) {
        ::InterlockedExchange(&clock->pending_, 0);
      }
    } else if (!resent &&
               ((nested && !was_sent && last - sent_at > period * 1.5) ||
                last - sent_at > kResendMs)) {
      // A posted tick waiting in a loop it does not wake (posted just
      // before the loop began), or one that never came: delivered once
      // more. A sent one is always handled, however busy the thread; a
      // tick that arrives twice runs one extra frame.
      resent = true;
      was_sent = was_sent || nested;
      Deliver(clock->hwnd_, nested);
    }
  }
}

void PhiFrameClock::NoteNestedLoop(bool entering) {
  if (entering) {
    ::InterlockedIncrement(&nested_);
  } else if (::InterlockedDecrement(&nested_) < 0) {
    ::InterlockedExchange(&nested_, 0);
  }
}

void PhiFrameClock::SyncWorker() {
  if (!wanted_) {
    return;
  }
  if (entries_.empty()) {
    ::ResetEvent(wanted_);
    return;
  }
  if (!worker_) {
    worker_ = ::CreateThread(nullptr, 0, &PhiFrameClock::Pace, this, 0,
                             nullptr);
    if (worker_) {
      ::SetThreadPriority(worker_, THREAD_PRIORITY_ABOVE_NORMAL);
    }
  }
  ::SetEvent(wanted_);
}

int PhiFrameClock::Add(TickFn tick) {
  if (!hwnd_ || !wanted_ || !tick) {
    return 0;
  }
  Entry entry;
  entry.id = next_id_++;
  entry.tick = std::move(tick);
  const int id = entry.id;
  entries_.push_back(std::move(entry));
  SyncWorker();
  return worker_ ? id : (entries_.pop_back(), 0);
}

void PhiFrameClock::Remove(int id) {
  if (!id) {
    return;
  }
  for (Entry& entry : entries_) {
    if (entry.id == id) {
      entry.id = 0;  // Swept after the tick, or right now outside one.
    }
  }
  if (!ticking_) {
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [](const Entry& e) { return e.id == 0; }),
                   entries_.end());
    SyncWorker();
  }
}

bool PhiFrameClock::Has(int id) const {
  return id != 0 && std::any_of(entries_.begin(), entries_.end(),
                                [id](const Entry& e) { return e.id == id; });
}

void PhiFrameClock::Tick() {
  if (ticking_) {
    return;  // A callback pumped messages: one tick at a time.
  }
  ticking_ = true;
  const double now = NowMs();
  // By index: a callback may Add (its entry ticks from the next frame).
  const size_t count = entries_.size();
  for (size_t i = 0; i < count && i < entries_.size(); ++i) {
    if (entries_[i].id == 0) {
      continue;
    }
    TickFn tick = entries_[i].tick;  // A copy: the callback may Remove itself.
    tick(now);
  }
  ticking_ = false;
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                [](const Entry& e) { return e.id == 0; }),
                 entries_.end());
  SyncWorker();
  // Only now may the next frame be posted, so there is always room between
  // two ticks for paint and input.
  ::InterlockedExchange(&pending_, 0);
}

}  // namespace phi_client
