// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef PHIBROWSER_WIN_CLIENT_PHI_FRAME_CLOCK_H_
#define PHIBROWSER_WIN_CLIENT_PHI_FRAME_CLOCK_H_

#include <windows.h>

#include <functional>
#include <vector>

namespace phi_client {

// The UI thread's frame clock: one tick per frame the display shows, for
// every animation the client draws itself (PHI-2269, feedback 447: menus
// popped in choppy and the Settings glide stuttered).
//
// SetTimer could not pace them. Its period rounds up to the system timer
// tick (15.6 ms by default), so a 16 ms timer fired every 31 ms (a 160 ms
// Settings glide got five frames) and an 8 ms one every 15.6 ms, out of
// step with a 60 Hz display and far below a 120-165 Hz one. WM_TIMER also
// comes after every paint and input message, so a busy thread drops ticks.
//
// Here a worker thread waits for the compositor's clock (Windows 11), or
// a high-resolution timer at the display's refresh rate, and posts one
// message to this thread per frame; a new one is posted only after the last was handled, so a slow
// frame skips display frames instead of queueing them. Callbacks get the
// time of the tick and must work out where they are from it, never by
// counting ticks.
//
// Inside a native modal loop (a menu's, a dialog's: PhiModalScope) a posted
// message does not wake the loop: Windows' menu loop sleeps until input, a
// timer or a SENT message arrives, so a pop-in posted to while its menu
// was up waited for the next mouse move (37-105 ms, or seconds with the
// pointer still). There the tick is sent instead (SendNotifyMessage), which
// any message wait handles at once. A tick left unhandled for long is sent
// again, so the clock can never wedge on a lost one.
class PhiFrameClock {
 public:
  // `now_ms` is NowMs() when the tick was handled.
  using TickFn = std::function<void(double now_ms)>;

  static PhiFrameClock& ForThread();

  PhiFrameClock(const PhiFrameClock&) = delete;
  PhiFrameClock& operator=(const PhiFrameClock&) = delete;

  // Calls `tick` once per frame from the next frame on, until Remove.
  // Returns its id (never 0), or 0 when the clock cannot run.
  int Add(TickFn tick);
  // Safe from inside a tick, including the tick being removed.
  void Remove(int id);
  bool Has(int id) const;

  // A monotonic clock in milliseconds (QueryPerformanceCounter).
  static double NowMs();

  // PhiModalScope's: a native modal loop starts (true) or ends (false) on
  // this thread.
  void NoteNestedLoop(bool entering);

 private:
  PhiFrameClock();
  ~PhiFrameClock();

  struct Entry {
    int id = 0;
    TickFn tick;
  };

  static LRESULT CALLBACK ClockProc(HWND hwnd,
                                    UINT message,
                                    WPARAM wparam,
                                    LPARAM lparam);
  static DWORD WINAPI Pace(void* param);
  void Tick();
  void SyncWorker();

  HWND hwnd_ = nullptr;
  HANDLE worker_ = nullptr;
  // Signalled while there is something to tick for.
  HANDLE wanted_ = nullptr;
  // 1 while a posted tick waits to be handled.
  volatile LONG pending_ = 0;
  // How many native modal loops this thread is in (written by it, read by
  // the worker).
  volatile LONG nested_ = 0;
  int next_id_ = 1;
  bool ticking_ = false;
  std::vector<Entry> entries_;
};

}  // namespace phi_client

#endif  // PHIBROWSER_WIN_CLIENT_PHI_FRAME_CLOCK_H_
