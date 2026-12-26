// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.
// Linux datacore/runtime/effects.cc, blob dfc60439bd9c452a3c2c7a4e65258a7983a435ba.
// Only the platform-independent refusal mapping; namespace adapted for Windows.
#include "client/phi_data_core_runtime.h"
namespace phi_client::data_core {
namespace host_v1 = phi_datacore::host_v1;
using namespace host;
EffectCompletion DeclinedEffect(const Effect& effect) {
  // The forms of Swift Effect.declined() (AccountSession.swift), member by
  // member of Effect.kind (phi_host.proto, Effect; answers EffectCompletion).
  EffectCompletion answer;
  answer.token = effect.token;
  auto& result = answer.result;
  switch (effect.kind.index()) {
    case Effect::kHideSpace:
      result.emplace<EffectCompletion::kSpaceHidden>().outcome =
          host_v1::SpaceHideOutcome::kUnknown;
      break;
    case Effect::kReadDeviceKey:
    case Effect::kCreateDeviceKey:
      // Nobody read the secret store: "missing" would prove to the core that
      // the key is gone, and it would enable a new one over it.
      result.emplace<EffectCompletion::kDeviceKeyUnavailable>();
      break;
    case Effect::kHttp:
      result.emplace<EffectCompletion::kHttp>()
          .kind.emplace<host_v1::HttpAnswer::kNoResponse>();
      break;
    case Effect::kObserveProfiles:
      result.emplace<EffectCompletion::kProfiles>()
          .kind.emplace<host_v1::NativeProfileList::kUnavailable>();
      break;
    case Effect::kCheckProfileNames:
      result.emplace<EffectCompletion::kProfileNames>()
          .kind.emplace<host_v1::ProfileNamesChecked::kUnavailable>();
      break;
    case Effect::kCreateProfile:
      result.emplace<EffectCompletion::kProfileCreation>()
          .kind.emplace<host_v1::ProfileCreation::kUnresolved>();
      break;
    case Effect::kCompareProfileNames:
      result.emplace<EffectCompletion::kProfileNamesCompared>()
          .kind.emplace<host_v1::ProfileNamesCompared::kUnavailable>();
      break;
    case Effect::kRenameProfile:
      result.emplace<EffectCompletion::kProfileRenamed>()
          .kind.emplace<host_v1::ProfileRenamed::kUnresolved>();
      break;
    case Effect::kObserveProfile:
      result.emplace<EffectCompletion::kProfileObserved>()
          .kind.emplace<host_v1::ProfileObserved::kUnavailable>();
      break;
    case Effect::kDeleteProfile:
      result.emplace<EffectCompletion::kProfileDeleted>().outcome =
          host_v1::ProfileDeletionOutcome::kUnknown;
      break;
    case Effect::kOpenInvalidationStream:
      result.emplace<EffectCompletion::kStreamOpened>()
          .kind.emplace<host_v1::StreamOpened::kNoResponse>();
      break;
    case Effect::kQuiesceSync:
      result.emplace<EffectCompletion::kSyncQuiesced>().quiesced = false;
      break;
    case Effect::kSyncArtifacts:
      result.emplace<EffectCompletion::kSyncArtifacts>().available = false;
      break;
    case Effect::kDeviceKeyRotation:
      result.emplace<EffectCompletion::kDeviceKeyRotation>().result =
          host_v1::DeviceKeyRotationResult::kUnavailable;
      break;
    case Effect::kDeviceKeyRemoval:
      result.emplace<EffectCompletion::kDeviceKeyRemoval>().available = false;
      break;
    case Effect::kRemoveAccountData:
      result.emplace<EffectCompletion::kAccountDataRemoval>().accepted = false;
      break;
    default:  // observe_space, and an effect with no kind.
      result.emplace<EffectCompletion::kSpaceObserved>()
          .kind.emplace<host_v1::SpaceObserved::kUnavailable>();
      break;
  }
  return answer;
}

}
