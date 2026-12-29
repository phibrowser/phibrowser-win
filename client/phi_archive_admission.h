// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHIBROWSER_WIN_CLIENT_PHI_ARCHIVE_ADMISSION_H_
#define PHIBROWSER_WIN_CLIENT_PHI_ARCHIVE_ADMISSION_H_

#include <memory>

namespace phi_client {

// UI thread only. Tokens may outlive the archive when observers tear down
// the browser. Releasing one must never call back into its former owner.
class PhiArchiveAdmission {
 public:
  struct Token {};
  using Guard = std::shared_ptr<Token>;

  bool accepting() const { return !retired_ && handoff_.expired(); }
  void Retire() { retired_ = true; }

  // Nested notifications share the outermost callback's lifetime.
  Guard Observe() {
    auto guard = callbacks_.lock();
    if (!guard) callbacks_ = guard = std::make_shared<Token>();
    return guard;
  }

  bool Activate(const Guard& guard) {
    if (!guard || handoff_.lock() != guard || !callbacks_.expired()) return false;
    retired_ = false;
    return true;
  }

  Guard BeginHandoff(bool from_retirement = false) {
    if (retired_ != from_retirement || !handoff_.expired() || !callbacks_.expired())
      return {};
    auto guard = std::make_shared<Token>();
    handoff_ = guard;
    return guard;
  }

 private:
  bool retired_ = false;
  std::weak_ptr<Token> handoff_, callbacks_;
};

}  // namespace phi_client
#endif
