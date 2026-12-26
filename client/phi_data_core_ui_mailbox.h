// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_UI_MAILBOX_H_
#define PHI_DATA_CORE_UI_MAILBOX_H_
#include <deque>
#include <functional>
#include <mutex>
namespace phi_client::data_core {
// Worker producers, one UI consumer. Wake only posts a message; never inline.
// Close drops queued callbacks before their UI dependencies are destroyed.
class UiMailbox {
 public:
  explicit UiMailbox(std::function<void()> wake):wake_(std::move(wake)){}
  bool Post(std::function<void()> task){
    std::lock_guard lock(mutex_);if(closed_ || !task)return false;
    tasks_.push_back(std::move(task));wake_();return true;
  }
  void Drain(){
    for(;;){std::function<void()> task;
      {std::lock_guard lock(mutex_);if(closed_ || tasks_.empty())return;task=std::move(tasks_.front());tasks_.pop_front();}
      task();
    }
  }
  void Close(){std::deque<std::function<void()>> discarded;{std::lock_guard lock(mutex_);closed_=true;discarded.swap(tasks_);}}
 private:
  std::mutex mutex_;std::deque<std::function<void()>> tasks_;std::function<void()> wake_;bool closed_=false;
};
}
#endif
