// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_BROWSER_HOST_H_
#define PHI_DATA_CORE_BROWSER_HOST_H_
#include <map>
#include "client/phi_data_core_kernel_bridge.h"
#include "client/phi_data_core_runtime.h"
#include "client/phi_data_core_store.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#if defined(_WIN32)
namespace phi_client::data_core {
// One account, one owning worker. All callbacks run there: UI sinks must post
// immutable events to their UI thread. Stop and destruction JOIN and therefore
// belong on a retirement worker, not the UI. Effects must have bounded I/O.
// The account identity and effect adapter never change during this lifetime.
class BrowserHost {
 public:
  class PreparedUpgrade;
  using EffectHandler=std::function<bool(AccountRuntime&,const host::Effect&)>;
  using EventSink=std::function<void(const host::Event&)>;
  using ViewSink=std::function<void(std::shared_ptr<const StoreSnapshot>)>;
  using Accepted=std::function<void(bool,uint64_t)>;
  struct Upgrade {
    std::wstring user_data, backup;
    host::OpenRequest request;
    std::array<unsigned char,16> proposed_target{};
    std::function<bool()> quiesce;
    UpgradeValidation validation;
    uint64_t generation = 1;
    // Offline preparation completes before ChromeMain opens native profiles.
    // Copies share a one-shot claim and the same writer/identity fences.
    std::shared_ptr<PreparedUpgrade> prepared;
    bool active_only = false;
    // Only before ChromeMain while holding the device startup fence.
    bool cold_import = false;
    std::wstring first_mount_directory;
    bool guest_committed = false;
    std::map<std::string,std::string> guest_bindings;
  };
  static std::shared_ptr<PreparedUpgrade> PrepareUpgrade(
      WindowsKernelBridge::Version version,WindowsKernelBridge::Import import,
      const Upgrade& upgrade);
  // Retain before Start, for UI native operations whose callbacks can outlive
  // worker retirement. Releasing a token never closes the runtime itself.
  static std::shared_ptr<void> RetainPreparedFence(const std::shared_ptr<PreparedUpgrade>& prepared);
  BrowserHost(CoreApi api, WindowsKernelBridge::Version version,
      WindowsKernelBridge::Import import, EffectHandler effects, EventSink sink,
      ViewSink views = {});
  ~BrowserHost();
  BrowserHost(const BrowserHost&)=delete;
  BrowserHost& operator=(const BrowserHost&)=delete;
  bool Start(Upgrade upgrade);
  // Nonblocking admission. A rejected/retired queued submission is answered
  // once through accepted(false,0); core tickets are forwarded unchanged.
  bool Post(host::Submission submission, Accepted accepted);
  // Nonblocking native/UI-effect reply. May arrive during startup before
  // readiness. Tokens are checked by core on its owning worker; a late reply
  // never revives a retired host. accepted reports transport admission to core.
  bool CompleteEffect(host::EffectCompletion answer,
                      std::function<void(bool)> accepted = {});
  // Test/startup coordination only. Never wait on the browser's UI thread.
  bool WaitReady(uint32_t milliseconds);
  void Stop();
 private:
  void Run(Upgrade upgrade);
  bool Dispatch(AccountRuntime& runtime,const host::Event& event,bool closing);
  void Ready(bool ready);
  bool DrainEffect(AccountRuntime& runtime);
  void Publish(bool available);
  bool CanSubmit(const host::Submission& submission) const;
  struct Work {host::Submission submission; Accepted accepted;};
  CoreApi api_; WindowsKernelBridge::Version version_; WindowsKernelBridge::Import import_;
  EffectHandler effects_; EventSink sink_; ViewSink views_;
  // Accessed only on worker_; UI receives immutable copies.
  std::unique_ptr<model::ReadModel> model_;
  std::shared_ptr<const StoreSnapshot> published_;
  std::string account_, store_;
  uint64_t generation_=0, sequence_=0;
  std::thread worker_; std::mutex mutex_; std::condition_variable changed_;
  struct EffectReply {host::EffectCompletion answer; std::function<void(bool)> accepted;};
  std::deque<EffectReply> replies_;
  std::deque<Work> work_; bool started_=false,stop_=false,ready_=false,resolved_=false;
};
}
#endif
#endif
