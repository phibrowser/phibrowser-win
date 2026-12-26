// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/model/owner.h"

#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "datacore/codec/host_v1.h"

namespace phi_datacore::model {

OwnerKey OwnerKey::App() {
  return {};
}

OwnerKey OwnerKey::Profile(std::string profile) {
  OwnerKey key;
  key.kind = Kind::kProfile;
  key.profile = std::move(profile);
  return key;
}

OwnerKey OwnerKey::DefaultSpace(std::string profile) {
  OwnerKey key;
  key.kind = Kind::kSpace;
  key.profile = std::move(profile);
  key.default_space = true;
  return key;
}

OwnerKey OwnerKey::Space(std::string profile, std::string space) {
  OwnerKey key;
  key.kind = Kind::kSpace;
  key.profile = std::move(profile);
  key.space = std::move(space);
  return key;
}

std::optional<OwnerKey> OwnerOf(const host_v1::SpaceOwner& owner) {
  if (!owner.space) {
    return std::nullopt;
  }
  if (owner.space->kind.index() == host_v1::SpaceRef::kDefaultSpace) {
    return OwnerKey::DefaultSpace(owner.profile);
  }
  if (const std::string* space =
          std::get_if<host_v1::SpaceRef::kSpace>(&owner.space->kind)) {
    return OwnerKey::Space(owner.profile, *space);
  }
  return std::nullopt;
}

std::optional<OwnerKey> OwnerOf(const host_v1::PinOwner& owner) {
  switch (owner.kind.index()) {
    case host_v1::PinOwner::kApp:
      return OwnerKey::App();
    case host_v1::PinOwner::kProfile:
      return OwnerKey::Profile(
          std::get<host_v1::PinOwner::kProfile>(owner.kind));
    case host_v1::PinOwner::kSpace:
      return OwnerOf(std::get<host_v1::PinOwner::kSpace>(owner.kind));
    default:
      return std::nullopt;
  }
}

host_v1::SpaceOwner SpaceOwnerFor(const OwnerKey& owner) {
  host_v1::SpaceOwner named;
  named.profile = owner.profile;
  if (owner.kind != OwnerKey::Kind::kSpace) {
    return named;
  }
  host_v1::SpaceRef& ref = named.space.emplace();
  if (owner.default_space) {
    ref.kind.emplace<host_v1::SpaceRef::kDefaultSpace>();
  } else {
    ref.kind.emplace<host_v1::SpaceRef::kSpace>(owner.space);
  }
  return named;
}

host_v1::PinOwner PinOwnerOf(const OwnerKey& owner) {
  host_v1::PinOwner named;
  switch (owner.kind) {
    case OwnerKey::Kind::kApp:
      named.kind.emplace<host_v1::PinOwner::kApp>();
      break;
    case OwnerKey::Kind::kProfile:
      named.kind.emplace<host_v1::PinOwner::kProfile>(owner.profile);
      break;
    case OwnerKey::Kind::kSpace:
      named.kind.emplace<host_v1::PinOwner::kSpace>(SpaceOwnerFor(owner));
      break;
  }
  return named;
}

}  // namespace phi_datacore::model
