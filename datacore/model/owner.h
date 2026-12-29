// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_OWNER_H_
#define DATACORE_MODEL_OWNER_H_

#include <compare>
#include <optional>
#include <string>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// Who owns a Pin or a bookmark tree, in the core's own terms (phi_host.proto
// PinOwner, SpaceOwner, SpaceRef): the whole app, one Profile, or one Space
// of a Profile, which is either the Profile's default tree or a named Space.
// A host maps its own words onto it; the model keeps the core's.
struct OwnerKey {
  enum class Kind { kApp, kProfile, kSpace };
  Kind kind = Kind::kApp;
  std::string profile;         // kProfile and kSpace.
  bool default_space = false;  // kSpace: SpaceRef.default_space.
  std::string space;           // kSpace, not default_space: SpaceRef.space.

  auto operator<=>(const OwnerKey&) const = default;
  bool operator==(const OwnerKey&) const = default;

  static OwnerKey App();
  static OwnerKey Profile(std::string profile);
  static OwnerKey DefaultSpace(std::string profile);
  static OwnerKey Space(std::string profile, std::string space);
};

// The owner a row names; nullopt when it names none (an unset oneof).
std::optional<OwnerKey> OwnerOf(const host_v1::PinOwner& owner);
std::optional<OwnerKey> OwnerOf(const host_v1::SpaceOwner& owner);

// The way back, for a write that names its owner: the core's PinOwner of
// |owner|, and the SpaceOwner of a kSpace key (a key of another kind names no
// Space: its SpaceRef is absent).
host_v1::PinOwner PinOwnerOf(const OwnerKey& owner);
host_v1::SpaceOwner SpaceOwnerFor(const OwnerKey& owner);

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_OWNER_H_
