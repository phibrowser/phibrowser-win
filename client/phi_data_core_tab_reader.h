// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_TAB_READER_H_
#define PHI_DATA_CORE_TAB_READER_H_
#include "client/phi_tab_store.h"
#include "client/phi_data_core_ui_session.h"
namespace phi_client::data_core {
// Immutable core rows projected for the existing sidebar/control readers.
// Assets use the separate core image API; this never reads legacy favicon data.
class TabReader final:public PhiTabStore::Reader {
 public:
  explicit TabReader(const UiSession& ui):ui_(ui){}
  bool Routed()const override;
  PhiPinScope Scope()const override;
  std::vector<PhiRow> Pins(const std::string& profile,const std::string& space)const override;
  std::vector<PhiRow> Bookmarks(const std::string& profile,const std::string& space)const override;
  std::optional<PhiRow> Find(const std::string& id)const override;
 private:
  bool Fresh(host::Family family)const;
  bool ProfileAvailable(const std::string& id)const;
  bool SpaceAvailable(const std::string& profile,const std::string& space)const;
  const UiSession& ui_;
};
}
#endif
