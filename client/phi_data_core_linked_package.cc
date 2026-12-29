// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_linked_package.h"
#include "third_party/phi_data_core/phi_windows_guest.h"
namespace phi_client::data_core {
bool LinkedCorePackageCompatible(){
#if defined(PHI_DATA_CORE_LINKED)
  PhiBuffer buffer{};
  auto status=phi_core_info_v1(&buffer);
  if(status!=PHI_CORE_OK || !buffer.data || !buffer.len || buffer.len>1024){phi_core_buffer_free_v1(&buffer);return false;}
  std::string bytes(reinterpret_cast<const char*>(buffer.data),buffer.len);
  phi_core_buffer_free_v1(&buffer);
  auto info=host::Decode<host::CoreInfo>(bytes);
  return info && info->abi_major==1 && info->abi_minor==70 && info->host_schema==1 && info->data_schema==13 &&
      info->max_message_bytes==host::kMaxMessageBytes && phi_windows_import_abi_version_v1()==1 &&
      phi_windows_guest_merge_abi_version_v1()==1;
#else
  return false;
#endif
}

std::shared_ptr<BrowserHost::PreparedUpgrade> PrepareLinkedBrowserUpgrade(const BrowserHost::Upgrade& upgrade){
#if defined(PHI_DATA_CORE_LINKED)
  if(!LinkedCorePackageCompatible())return {};
  return BrowserHost::PrepareUpgrade(&phi_windows_import_abi_version_v1,&phi_windows_import_v1,upgrade);
#else
  return {};
#endif
}
std::optional<SessionBinding::Factory> LinkedBrowserRuntimeFactory(
    BrowserHost::EffectHandler effects,BrowserHost::Upgrade upgrade){
#if defined(PHI_DATA_CORE_LINKED)
  CoreApi api{&phi_core_info_v1,&phi_core_open_v1,&phi_core_poll_v1,
      &phi_core_submit_v1,&phi_core_complete_effect_v1,&phi_core_begin_close_v1,
      &phi_core_join_close_v1,&phi_core_buffer_free_v1,&phi_core_complete_effect_secret_v1};
  return BrowserRuntimeFactory(api,&phi_windows_import_abi_version_v1,
      &phi_windows_import_v1,std::move(effects),std::move(upgrade));
#else
  return std::nullopt;
#endif
}
}
