// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "client/phi_animator.h"

#include <algorithm>
#include <atomic>
#include <utility>

#include "client/phi_frame_clock.h"

namespace phi_client {

namespace {
// Read by the holographic card's render thread too.
std::atomic<PhiAnimationMode> g_mode{PhiAnimationMode::kSystem};
}  // namespace

void PhiSetAnimationMode(PhiAnimationMode mode) {
  g_mode.store(mode);
}

PhiAnimationMode PhiGetAnimationMode() {
  return g_mode.load();
}

bool PhiAnimationsEnabled() {
  const PhiAnimationMode mode = g_mode.load();
  if (mode == PhiAnimationMode::kOn) {
    return true;
  }
  if (mode == PhiAnimationMode::kOff) {
    return false;
  }
  // Windows' Settings ▸ Accessibility ▸ Visual effects ▸ Animation effects;
  // on when it cannot be read.
  BOOL on = TRUE;
  if (!::SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) {
    return true;
  }
  return on != FALSE;
}

// static
PhiAnimator& PhiAnimator::ForThread() {
  // Leaked on purpose: no exit-time destructor, and a late tick never
  // reaches a dead object.
  static thread_local PhiAnimator* animator = new PhiAnimator();
  return *animator;
}

PhiAnimator::PhiAnimator() = default;

PhiAnimator::~PhiAnimator() = default;

void PhiAnimator::SyncTimer() {
  PhiFrameClock& clock = PhiFrameClock::ForThread();
  const bool want = !animations_.empty();
  if (want == (clock_ != 0)) {
    return;
  }
  if (want) {
    clock_ = clock.Add([this](double now_ms) { Tick(now_ms); });
    if (!clock_ && !ticking_) {
      // No clock to be had: every animation lands now rather than never.
      Tick(PhiFrameClock::NowMs() + 1e9);
    }
  } else {
    clock.Remove(clock_);
    clock_ = 0;
  }
}

int PhiAnimator::Animate(HWND target,
                         int duration_ms,
                         PhiEasing easing,
                         TickFn on_tick,
                         DoneFn on_done) {
  if (!target || !::IsWindow(target) || duration_ms <= 0 || !on_tick ||
      !PhiAnimationsEnabled()) {
    // Degenerate (or animations off): land on the end state immediately so no caller needs a
    // second copy of it.
    if (on_tick) {
      RECT dirty = {};
      on_tick(1.0, &dirty);
      if (target && ::IsWindow(target) && dirty.right > dirty.left &&
          dirty.bottom > dirty.top) {
        ::InvalidateRect(target, &dirty, FALSE);
      }
    }
    if (on_done) {
      on_done();
    }
    return 0;
  }
  Animation animation;
  animation.handle = next_handle_++;
  animation.target = target;
  animation.duration_ms = duration_ms;
  animation.start_ms = PhiFrameClock::NowMs();
  animation.easing = easing;
  animation.on_tick = std::move(on_tick);
  animation.on_done = std::move(on_done);
  const int handle = animation.handle;
  animations_.push_back(std::move(animation));
  SyncTimer();
  return handle;
}

void PhiAnimator::Cancel(int handle) {
  if (!handle) {
    return;
  }
  animations_.erase(
      std::remove_if(
          animations_.begin(), animations_.end(),
          [handle](const Animation& a) { return a.handle == handle; }),
      animations_.end());
  if (!ticking_) {
    SyncTimer();
  }
}

void PhiAnimator::CancelForWindow(HWND target) {
  if (!target) {
    return;
  }
  animations_.erase(
      std::remove_if(animations_.begin(), animations_.end(),
                     [target](const Animation& a) {
                       return a.target == target;
                     }),
      animations_.end());
  if (!ticking_) {
    SyncTimer();
  }
}

bool PhiAnimator::IsRunning(int handle) const {
  return handle != 0 &&
         std::any_of(
             animations_.begin(), animations_.end(),
             [handle](const Animation& a) { return a.handle == handle; });
}

void PhiAnimator::Tick(double now_ms) {
  if (ticking_) {
    return;  // A callback pumped messages; one advance per tick.
  }
  ticking_ = true;
  // Snapshot the handles: a callback may start or cancel animations.
  std::vector<int> handles;
  handles.reserve(animations_.size());
  for (const Animation& animation : animations_) {
    handles.push_back(animation.handle);
  }

  for (const int handle : handles) {
    auto it = std::find_if(
        animations_.begin(), animations_.end(),
        [handle](const Animation& a) { return a.handle == handle; });
    if (it == animations_.end()) {
      continue;
    }
    if (!it->target || !::IsWindow(it->target)) {
      animations_.erase(it);
      continue;
    }
    // Where it really is, however late this frame came.
    const double elapsed = now_ms - it->start_ms;
    const bool finished = elapsed >= it->duration_ms;
    const double raw =
        finished ? 1.0
                 : std::max(0.0, elapsed) /
                       static_cast<double>(it->duration_ms);
    // Copy what the callback needs: the vector may move under it.
    const HWND target = it->target;
    TickFn tick = it->on_tick;
    DoneFn done;
    if (finished) {
      done = std::move(it->on_done);
    }
    const double eased = PhiEase(it->easing, raw);
    RECT dirty = {};
    tick(eased, &dirty);
    if (::IsWindow(target) && dirty.right > dirty.left &&
        dirty.bottom > dirty.top) {
      ::InvalidateRect(target, &dirty, FALSE);
    }
    if (!finished) {
      continue;
    }
    // Remove BEFORE on_done: it may destroy the window, the caller, or
    // itself (the toast's fade-out does).
    auto live = std::find_if(
        animations_.begin(), animations_.end(),
        [handle](const Animation& a) { return a.handle == handle; });
    if (live != animations_.end()) {
      animations_.erase(live);
    }
    if (done) {
      done();
    }
  }
  ticking_ = false;
  SyncTimer();
}

}  // namespace phi_client
