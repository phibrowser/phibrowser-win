// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_PROFILE_OPERATIONS_H_
#define PHI_DATA_CORE_PROFILE_OPERATIONS_H_
#include <functional>
#include <optional>
#include <string>
namespace phi_client::data_core {
// These records belong to an account's control directory. The caller holds the
// account writer lease throughout. Native calls run on the browser UI thread.
struct ProfileOperation {
  enum class Kind { kCreate, kRename };
  Kind kind;
  std::string account, operation, profile, incarnation, name;
  bool operator==(const ProfileOperation&) const = default;
};
struct ProfileReceipt {
  std::string profile, incarnation, name;
  bool operator==(const ProfileReceipt&) const = default;
};
class ProfileOperationBackend {
 public:
  virtual ~ProfileOperationBackend()=default;
  // Operation-bound durable evidence, never a search by display name. Empty
  // includes unknown, in flight and unavailable; it never authorizes retry.
  virtual std::optional<ProfileReceipt> Lookup(const ProfileOperation&)=0;
  // Exactly one dispatch after its intent has been flushed. A returned receipt
  // certifies native persistence; a fire-and-forget API cannot supply one.
  virtual std::optional<ProfileReceipt> Dispatch(const ProfileOperation&)=0;
};
// Returns only a verified, durably recorded receipt. A missing lookup record
// does not initiate an operation. Unknown dispatch remains held across restart.
std::optional<ProfileReceipt> RunProfileOperation(
    const std::wstring& journal_directory,const ProfileOperation& operation,
    bool lookup_only,ProfileOperationBackend& backend);
}
#endif
