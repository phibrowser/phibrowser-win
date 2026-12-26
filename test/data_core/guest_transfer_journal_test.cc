#include "client/phi_data_core_guest_transfer.h"
#include <cassert>
#include <cstdio>
using namespace phi_client::data_core;
struct Journal : GuestTransferJournal {
  State is = State::kAbsent, rs = State::kAbsent;
  GuestTransferIntent intent; GuestTransferReceipt receipt;
  bool intent_write = true, receipt_write = true;
  bool wrong_intent_read=false, wrong_receipt_read=false;
  State ReadIntent(GuestTransferIntent* out) override { *out=intent; if(is==State::kPresent && wrong_intent_read)out->source_snapshot="wrong"; return is; }
  State ReadReceipt(GuestTransferReceipt* out) override { *out=receipt; if(rs==State::kPresent && wrong_receipt_read)out->import_token="wrong"; return rs; }
  bool CreateIntent(const GuestTransferIntent& v) override {
    if (!intent_write || is!=State::kAbsent) return false;
    intent=v; is=State::kPresent; return true;
  }
  bool CreateReceipt(const GuestTransferReceipt& v) override {
    if (!receipt_write || rs!=State::kAbsent) return false;
    receipt=v; rs=State::kPresent; return true;
  }
};
struct Backend : GuestTransferBackend {
  int dispatches=0, lookups=0; std::optional<GuestTransferReceipt> answer;
  bool lookup_missing=false;
  std::optional<GuestTransferReceipt> Dispatch(const GuestTransferIntent&) override { ++dispatches; return answer; }
  std::optional<GuestTransferReceipt> Lookup(const GuestTransferIntent&) override { ++lookups; return lookup_missing ? std::nullopt : answer; }
};
int main() {
  GuestTransferIntent i{std::string(16,'x'),"guest","frozen-1","account","account-store"};
  GuestTransferReceipt r{i,"durable-import"};
  { Journal j; Backend b; b.answer=r; assert(RunGuestTransfer(i,j,b)==r); assert(b.dispatches==1);
    assert(RunGuestTransfer(i,j,b)==r); assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; b.answer=r; b.lookup_missing=true;
    assert(!RunGuestTransfer(i,j,b)); assert(j.rs==Journal::State::kAbsent);
    b.lookup_missing=false; assert(RunGuestTransfer(i,j,b)==r);
    assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; assert(!RunGuestTransfer(i,j,b)); assert(b.dispatches==1);
    assert(!RunGuestTransfer(i,j,b)); assert(b.dispatches==1 && b.lookups==1);
    b.answer=r; assert(RunGuestTransfer(i,j,b)==r); assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; b.answer=r; j.receipt_write=false; assert(!RunGuestTransfer(i,j,b));
    j.receipt_write=true; assert(RunGuestTransfer(i,j,b)==r); assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; b.answer=r; assert(RunGuestTransfer(i,j,b)==r);
    j.receipt.import_token="corrupt-but-nonempty"; assert(!RunGuestTransfer(i,j,b)); assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; b.answer=r; assert(RunGuestTransfer(i,j,b)==r);
    b.answer.reset(); assert(!RunGuestTransfer(i,j,b)); assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; j.rs=Journal::State::kPresent; j.receipt=r; assert(!RunGuestTransfer(i,j,b)); assert(!b.dispatches); }
  { Journal j; Backend b; j.is=Journal::State::kError; assert(!RunGuestTransfer(i,j,b)); assert(!b.dispatches); }
  { Journal j; Backend b; j.intent_write=false; assert(!RunGuestTransfer(i,j,b)); assert(!b.dispatches); }
  { Journal j; Backend b; b.answer=r; j.wrong_intent_read=true; assert(!RunGuestTransfer(i,j,b)); assert(!b.dispatches); }
  { Journal j; Backend b; b.answer=r; j.wrong_receipt_read=true; assert(!RunGuestTransfer(i,j,b)); assert(b.dispatches==1);
    j.wrong_receipt_read=false; assert(RunGuestTransfer(i,j,b)==r); assert(b.dispatches==1 && b.lookups==2); }
  { Journal j; Backend b; b.answer=r; auto wrong=i; wrong.source_snapshot="other";
    b.answer->intent=wrong; assert(!RunGuestTransfer(i,j,b)); assert(!RunGuestTransfer(wrong,j,b)); assert(b.dispatches==1 && !b.lookups); }
  { Journal j; Backend b; auto bad=i; bad.destination_store=bad.source_store; assert(!RunGuestTransfer(bad,j,b)); assert(!b.dispatches); }
  std::puts("PASS guest transfer journal recovery");
}
