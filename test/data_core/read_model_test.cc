// Shared Linux read model exercised with Windows-host scheduling semantics.
#include "datacore/model/read_model.h"
#include <cassert>
#include <cstdio>
#include <deque>
using namespace phi_datacore;
namespace h=host_v1;
int main() {
  struct Read {uint64_t ticket;h::Family family;};
  std::deque<Read> reads;
  uint64_t serial=0;
  bool busy=false;
  model::ReadModel model("store",[&](const h::Submission& s) {
    using Status=model::ReadModel::SubmitStatus;
    if(busy)return model::ReadModel::Submitted{Status::kBusy,0};
    reads.push_back({++serial,std::get<h::Submission::kRead>(s.work).family});
    return model::ReadModel::Submitted{Status::kAccepted,serial};
  },[](const std::string&){});
  auto answer=[&](Read r,int64_t revision=1,const std::string& store="store") {
    h::Completed c;c.ticket=r.ticket;
    auto& s=c.result.emplace<h::Completed::kSnapshot>();s.store=store;s.revision=revision;
    switch(r.family) {
      case h::Family::kProfiles:s.content.emplace<h::Snapshot::kProfiles>();break;
      case h::Family::kSpaces:s.content.emplace<h::Snapshot::kSpaces>();break;
      case h::Family::kPins:s.content.emplace<h::Snapshot::kPins>();break;
      case h::Family::kBookmarks:s.content.emplace<h::Snapshot::kBookmarks>();break;
      case h::Family::kRules:s.content.emplace<h::Snapshot::kRules>();break;
      case h::Family::kSettings:s.content.emplace<h::Snapshot::kSettings>();break;
      default:assert(false);
    }
    return c;
  };
  model.Begin();assert(reads.size()==6 && !model.loaded());
  // Responses may arrive out of order; the UI must see no partial account.
  for(int i=0;i<5;++i){auto r=reads.back();reads.pop_back();assert(model.OnCompleted(answer(r)));assert(!model.loaded());}
  h::Changed changed;changed.revision=2;changed.families.push_back({h::Family::kSpaces});
  model.OnChanged(changed); // A newer change during the first read round.
  auto first=reads.front();reads.pop_front();assert(model.OnCompleted(answer(first)));
  assert(model.loaded() && model.Pending(model::Families::All()) && reads.size()==1);
  auto reread=reads.front();reads.pop_front();assert(model.OnCompleted(answer(reread,2)));
  assert(!model.Pending(model::Families::All()) && model.revision()==2);
  const auto retained=model.spaces();assert(retained);
  // BUSY retries when another host ticket completes; no timer or busy loop.
  busy=true;changed.revision=3;model.OnChanged(changed);assert(reads.empty());
  assert(model.Pending(model::Families::All()));busy=false;
  h::Completed other;other.ticket=999;assert(!model.OnCompleted(other));assert(reads.size()==1);
  auto wrong=reads.front();reads.pop_front();assert(model.OnCompleted(answer(wrong,3,"foreign")));
  assert(model.stale(h::Family::kSpaces) && model.spaces()==retained && !model.failed());
  changed.revision=4;model.OnChanged(changed);assert(reads.size()==1);
  auto pending=reads.front();reads.pop_front();model.Stop();
  assert(model.OnCompleted(answer(pending,4)) && model.spaces()==retained);
  assert(!model.Pending(model::Families::All()));
  // An interrupted initial load must never be treated as an empty account.
  model::ReadModel failed("store",[](const h::Submission&){return model::ReadModel::Submitted{};},[](const std::string&){});
  failed.Begin();assert(failed.failed() && !failed.loaded());
  std::puts("PASS read model: atomic six-family load, change during round, busy retry, foreign snapshot, retirement, interrupted first load");
}
