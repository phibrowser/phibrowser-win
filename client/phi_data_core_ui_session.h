// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_UI_SESSION_H_
#define PHI_DATA_CORE_UI_SESSION_H_
#include "client/phi_data_core_command_work.h"
namespace phi_client::data_core {
// UI half of one BrowserHost mount. The account owner marshals immutable
// views/events and admission callbacks in order to this sequence. Retirement
// detaches all work before calling clients and never reopens legacy access.
// The worker and its writer fence must still join separately before rollback.
// The owner calls Retire before destruction to deliver pending cancellations.
class UiSession {
 public:
  ~UiSession();
  bool Bind(std::string account,uint64_t generation,ProfileWork::Post post);
  // BrowserHost invokes these on its worker. Dispatch must enqueue FIFO on
  // this UI sequence, never inline; shutdown retires this session before
  // dropping queued tasks. No worker callback reads UI-owned state.
  using Dispatch = std::function<void(std::function<void()>)>;
  struct HostCallbacks {
    std::function<void(std::shared_ptr<const StoreSnapshot>)> view;
    std::function<void(const host::Event&)> event;
  };
  std::optional<HostCallbacks> BindQueued(std::string account,uint64_t generation,
                                        ProfileWork::Post worker,Dispatch dispatch);
  bool Install(std::shared_ptr<const StoreSnapshot> snapshot);
  void Completed(const std::string& account,uint64_t generation,
                 const std::string& store,const host::Completed& completed);
  void Retire();
  void SetViewChanged(std::function<void()> changed) { changed_=std::move(changed); }
  void SetLocalCommitted(std::function<void()> committed){committed_=std::move(committed);}
  // Enqueue on this same UI sequence after the delay, never inline. A missing
  // scheduler fails closed on contention. Retirement cancels deferred work.
  using RetryScheduler=std::function<bool(unsigned,std::function<void()>)>;
  void SetRetryScheduler(RetryScheduler schedule){retry_schedule_=std::move(schedule);}
  // Space control/UI entry points use the same immutable view and receipt
  // owner. A false admission performs no local or legacy mutation.
  std::shared_ptr<const model::SpacesView> Spaces() const;
  std::shared_ptr<const model::RulesView> Rules() const;
  std::shared_ptr<const model::SettingsView> Settings() const;
  bool EditSetting(std::string operation,host::EditSetting edit,CommandWork::Done done);
  struct TabEdit {
    std::optional<std::string> title,url,icon,layout;
  };
  bool EditTab(std::string operation,const std::string& id,TabEdit edit,CommandWork::Done done);
  bool EditBookmarkPanes(std::string operation,const std::string& id,
      const std::vector<model::PaneView>& panes,CommandWork::Done done);
  bool SetPinSplit(std::string operation,const std::string& id,
      const std::vector<std::string>& panes,std::optional<std::string> layout,CommandWork::Done done);
  bool DeleteTab(std::string operation,const std::string& id,CommandWork::Done done);
  bool CreatePin(std::string operation,const std::string& profile,const std::string& space,
      std::string title,std::string url,std::optional<int64_t> index,CommandWork::Done done);
  bool CreateTabCell(std::string operation,const std::string& profile,const std::string& space,
      const std::string& parent,const std::vector<model::PaneView>& panes,bool bookmark,
      const std::string& layout,std::optional<int64_t> index,CommandWork::Done done);
  bool CreateBookmark(std::string operation,model::OwnerKey owner,
      std::string parent,std::string title,std::string url,bool folder,
      std::optional<int64_t> index,CommandWork::Done done);
  bool MoveBookmark(std::string operation,const std::string& id,
      model::OwnerKey destination,std::string parent,
      std::optional<int64_t> index,CommandWork::Done done);
  bool CloneBookmark(std::string operation,const std::string& id,
      model::OwnerKey destination,std::string parent,
      std::optional<int64_t> index,CommandWork::Done done);
  // A duplicate is one atomic clone, with a conservative, receipt-based
  // inverse. Replay refuses any intervening change to its owner tree. It
  // never restores an old SQLite snapshot or writes through the legacy store.
  struct CloneHistory {
    std::string account,store,source,copy,parent;
    uint64_t generation=0;
    model::OwnerKey owner;
    int64_t index=0;
    model::BookmarkTree expected;
    bool applied=false,pending=false,ready=false;
  };
  bool DuplicateBookmark(std::string operation,const std::string& id,
      std::shared_ptr<CloneHistory> history,CommandWork::Done done);
  bool ReplayBookmarkClone(std::string operation,std::shared_ptr<CloneHistory> history,
      bool redo,CommandWork::Done done);
  bool EditRules(std::string operation,host::EditRules edits,CommandWork::Done done);
  bool EditSpace(std::string operation,host::EditSpace edit,CommandWork::Done done);
  // A composite is a sequence of durable commands, not an atomic transaction.
  // Each step waits for its receipt and fresh view; partial progress is reported
  // explicitly and is never undone by deleting newly created user data.
  struct SpacePlan {
    std::optional<host::CreateSpace> create;
    std::optional<host::EditSpace> edit;
    std::optional<host::SetSpaceTheme> theme;
    std::vector<host::SetSpacePresentation> presentation;
  };
  struct SpaceResult {
    std::string space;
    size_t completed=0, total=0;
    bool ok=false;
    std::string error;
  };
  using SpaceDone=std::function<void(SpaceResult)>;
  bool ApplySpacePlan(std::string operation,SpacePlan plan,SpaceDone done);
  bool ReorderSpace(std::string operation,std::string space,int index,CommandWork::Done done);
  bool SetSpaceTheme(std::string operation,host::SetSpaceTheme theme,CommandWork::Done done);
  bool SetSpacePresentation(std::string operation,host::SetSpacePresentation presentation,CommandWork::Done done);
  bool RenameSpace(std::string operation,std::string space,std::string name,
                   CommandWork::Done done);
  const BrowserStore& store() const { return store_; }
  ProfileWork* profiles() const { return profiles_.get(); }
  CommandWork* commands() const { return commands_.get(); }
 private:
  struct SpaceSequence;
  void ContinueSpace(const std::shared_ptr<SpaceSequence>& sequence);
  std::vector<std::shared_ptr<SpaceSequence>> waiting_spaces_;
  std::vector<std::shared_ptr<SpaceSequence>> delayed_spaces_;
  RetryScheduler retry_schedule_;
  std::function<void()> changed_;
  std::function<void()> committed_;
  BrowserStore store_;
  ProfileWork::Post post_;
  std::unique_ptr<ProfileWork> profiles_;
  std::unique_ptr<CommandWork> commands_;
  std::shared_ptr<int> queued_binding_;
  std::shared_ptr<int> alive_=std::make_shared<int>(0);
};
}
#endif
