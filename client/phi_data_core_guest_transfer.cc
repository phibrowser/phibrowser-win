// Copyright 2026 Phinomenon Inc. Licensed under Apache-2.0.
#include "client/phi_data_core_guest_transfer.h"
namespace phi_client::data_core {
namespace {
bool ValidText(const std::string& s) {
  return !s.empty() && s.size() <= 16384 && s.find('\0') == std::string::npos;
}
bool Valid(const GuestTransferIntent& i) {
  return i.operation.size() == 16 && ValidText(i.source_store) &&
      ValidText(i.source_snapshot) && ValidText(i.destination_account) &&
      ValidText(i.destination_store) && i.source_store != i.destination_store;
}
bool Valid(const GuestTransferReceipt& r, const GuestTransferIntent& i) {
  return r.intent == i && ValidText(r.import_token);
}
}
std::optional<GuestTransferReceipt> RunGuestTransfer(
    const GuestTransferIntent& intent, GuestTransferJournal& journal,
    GuestTransferBackend& backend) {
  if (!Valid(intent)) return {};
  GuestTransferIntent recorded;
  GuestTransferReceipt receipt;
  const auto intent_state = journal.ReadIntent(&recorded);
  const auto receipt_state = journal.ReadReceipt(&receipt);
  if (intent_state == GuestTransferJournal::State::kError ||
      receipt_state == GuestTransferJournal::State::kError) return {};
  if (intent_state == GuestTransferJournal::State::kAbsent) {
    // An orphan receipt or a failed write can never authorize dispatch.
    if (receipt_state != GuestTransferJournal::State::kAbsent ||
        !journal.CreateIntent(intent)) return {};
    GuestTransferIntent persisted;
    if (journal.ReadIntent(&persisted) != GuestTransferJournal::State::kPresent || persisted != intent) return {};
    auto result = backend.Dispatch(intent);
    if (!result || !Valid(*result, intent)) return {};
    // A dispatch response is not itself proof that the destination can recover
    // the outcome after restart. Require the same durable evidence as resume
    // before recording a receipt or allowing the caller to proceed.
    auto verified = backend.Lookup(intent);
    if (!verified || !Valid(*verified, intent) || *verified != *result ||
        !journal.CreateReceipt(*result)) return {};
    GuestTransferReceipt saved;
    if (journal.ReadReceipt(&saved) != GuestTransferJournal::State::kPresent || saved != *result) return {};
    return result;
  }
  if (intent_state != GuestTransferJournal::State::kPresent || recorded != intent) return {};
  if (receipt_state == GuestTransferJournal::State::kPresent) {
    // A well-formed file is not proof of an import. Revalidate it against
    // the backend's durable operation-bound evidence on every resume.
    if (!Valid(receipt, intent)) return {};
    auto verified = backend.Lookup(intent);
    if (!verified || !Valid(*verified, intent) || *verified != receipt) return {};
    return receipt;
  }
  if (receipt_state != GuestTransferJournal::State::kAbsent) return {};
  auto result = backend.Lookup(intent);
  if (!result || !Valid(*result, intent) || !journal.CreateReceipt(*result)) return {};
  GuestTransferReceipt saved;
  if (journal.ReadReceipt(&saved) != GuestTransferJournal::State::kPresent || saved != *result) return {};
  return result;
}
}
