// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_MODEL_READ_MODEL_H_
#define DATACORE_MODEL_READ_MODEL_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "datacore/codec/host_v1.h"
#include "datacore/model/bookmarks_view.h"
#include "datacore/model/pins_view.h"
#include "datacore/model/profiles_view.h"
#include "datacore/model/rules_view.h"
#include "datacore/model/settings_view.h"
#include "datacore/model/spaces_view.h"

// The read model of one mounted account: the latest view of each of the six
// families the data core reads, re-read when the core says a family changed
// (phi_host.proto Changed), the way the reference host keeps them (DC
// AccountSession.swift: "the latest snapshot of each family that was read ...
// as an immutable cache"; a family is marked stale on Changed, and the mark is
// removed BEFORE the read is submitted, so that a change that arrives later is
// newer than the read).
//
// Rounds, no timer. Kick starts a ROUND when none is in flight: every dirty
// family, in Family order, is cleaned and read. A Changed during a round
// only marks families dirty; they make the next round, so any number of
// events during a round cost one more round. A read the core's mailbox
// refused (BUSY) keeps its round open: it is tried again on each Completed
// the host sees, together with what became dirty meanwhile. When every read
// of the round is answered, the views received are installed at once (a reader
// sees all old or all new), the listener is told once which views differ, and
// the next round is kicked. A failed read keeps the family's old view, marks it
// stale and is not retried (a retry would need a timer or would spin): the
// next Changed naming it reads it again.
//
// Threads: one, the host's (the UI thread). The model starts none, takes
// no lock, reads no clock.

namespace phi_datacore::model {

namespace host_v1 = phi_datacore::host_v1;

// A set of families.
class Families {
 public:
  Families() = default;
  static Families All();

  void Add(host_v1::Family family);
  void Add(const Families& other);
  bool Has(host_v1::Family family) const;
  bool empty() const { return bits_ == 0; }

  bool operator==(const Families&) const = default;

 private:
  uint32_t bits_ = 0;
};

// The family's name as phi_host.proto spells it (SPACES, ...).
const char* FamilyName(host_v1::Family family);

class ReadModel {
 public:
  enum class SubmitStatus {
    kAccepted,
    kBusy,     // The core's mailbox is full: try again later.
    kRefused,  // Anything else: the mount is not usable.
  };
  struct Submitted {
    SubmitStatus status = SubmitStatus::kRefused;
    uint64_t ticket = 0;  // Set when kAccepted.
  };
  // The mount's Submit. It must not hand a Completed to the model before
  // it returns (the host delivers events in a later task): the model
  // matches the answer by the ticket this returns.
  using Submit = std::function<Submitted(const host_v1::Submission&)>;
  // Told, once per round, which families' views differ from the ones
  // before. Never during the first load, and never from inside another
  // call of the listener: a round that ends meanwhile is told after it
  // returns. It may destroy the model: the model then touches nothing of
  // itself after the call (no more notices, no next round).
  using Listener = std::function<void(const Families& changed)>;
  // One line for the host's log.
  using Log = std::function<void(const std::string& line)>;

  // |store| is the mount's (MountReady.store): a snapshot of another store
  // is not taken.
  ReadModel(std::string store, Submit submit, Log log);
  ReadModel(const ReadModel&) = delete;
  ReadModel& operator=(const ReadModel&) = delete;
  ~ReadModel();

  void SetListener(Listener listener);

  // The account has its first rows: every family is read.
  void Begin();
  // The core's Changed: each named family is read again.
  void OnChanged(const host_v1::Changed& changed);
  // A Completed the host received. False when its ticket is not one of the
  // model's (the host's own, or another reader's); every Completed, the
  // model's or not, may free the core's mailbox, so a read that was BUSY
  // is tried again here.
  bool OnCompleted(const host_v1::Completed& completed);
  // The mount ended: nothing is read or installed any more (a read still
  // in flight is dropped); the views stay.
  void Stop();

  // Every family has a view (the first load is done).
  bool loaded() const;
  // A read was refused for good (the mount is not usable), or a family
  // could not be read before it ever had a view: the first load will not
  // complete.
  bool failed() const { return failed_; }
  // The family's last read failed and nothing replaced its view.
  bool stale(host_v1::Family family) const;
  // A read of one of |families| is still to come or to be installed: the family
  // is marked by a Changed, its read is in flight or waits for a place in the
  // mailbox, or it was answered and its round waits for other answers. False
  // once nothing more is read (stopped, failed). A host's write waits until the
  // families its command can change have none.
  bool Pending(const Families& families) const;
  // The revision of the latest Changed (a command's expected revision).
  int64_t revision() const { return revision_; }

  // The installed views; null before the family's first read. A reader that
  // keeps the pointer keeps one consistent view, whatever is installed
  // after.
  std::shared_ptr<const ProfilesView> profiles() const;
  std::shared_ptr<const SpacesView> spaces() const;
  std::shared_ptr<const PinsView> pins() const;
  std::shared_ptr<const BookmarksView> bookmarks() const;
  std::shared_ptr<const RulesView> rules() const;
  std::shared_ptr<const SettingsView> settings() const;

 private:
  struct Views;
  struct FamilyState {
    bool dirty = false;
    bool stale = false;
    int64_t revision = 0;
  };

  void Kick();
  void EndRound();
  // The family has an installed view.
  bool Has(host_v1::Family family) const;
  // False when the listener destroyed the model.
  bool Notify(const Families& changed);
  // The snapshot's view, for its family, into |received_|; false when it is
  // not the family's or not of the mount's store, or older than its view.
  bool Receive(host_v1::Family family, const host_v1::Snapshot& snapshot);
  FamilyState& state(host_v1::Family family);
  const FamilyState& state(host_v1::Family family) const;

  const std::string store_;
  const Submit submit_;
  const Log log_;
  Listener listener_;

  std::map<host_v1::Family, FamilyState> families_;
  std::unique_ptr<Views> installed_;
  std::unique_ptr<Views> received_;
  Families received_families_;
  // The reads in flight: ticket -> family.
  std::map<uint64_t, host_v1::Family> in_flight_;
  // A read of the round in flight waits for a place in the mailbox.
  bool busy_ = false;
  bool begun_ = false;
  bool stopped_ = false;
  bool failed_ = false;
  int64_t revision_ = 0;
  // Notify's queue (re-entrant listener).
  bool delivering_ = false;
  Families undelivered_;
  // Points to Notify's local flag while it delivers; the destructor sets
  // it.
  bool* destroyed_ = nullptr;
};

}  // namespace phi_datacore::model

#endif  // DATACORE_MODEL_READ_MODEL_H_
