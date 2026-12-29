// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#ifndef PHI_DATA_CORE_GUEST_TRANSFER_WIN_H_
#define PHI_DATA_CORE_GUEST_TRANSFER_WIN_H_
#include "client/phi_data_core_guest_transfer.h"
#include <memory>
namespace phi_client::data_core {
// Open an existing, local, plain directory. Each journal instance holds its
// ancestor directories against replacement and an exclusive journal lock.
// Its two fixed record names belong to exactly one transfer for its lifetime.
class WindowsGuestTransferJournal final : public GuestTransferJournal {
 public:
  static std::unique_ptr<WindowsGuestTransferJournal> Open(const std::wstring& directory);
  ~WindowsGuestTransferJournal() override;
  State ReadIntent(GuestTransferIntent*) override;
  State ReadReceipt(GuestTransferReceipt*) override;
  bool CreateIntent(const GuestTransferIntent&) override;
  bool CreateReceipt(const GuestTransferReceipt&) override;
 private:
  struct Impl;
  explicit WindowsGuestTransferJournal(std::unique_ptr<Impl>);
  std::unique_ptr<Impl> impl_;
};
}
#endif
