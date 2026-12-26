//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "plugins/plugin.h"

namespace athenasip::datastores {

// What the dagda:// datastore needs of the cluster's store: spaces of keys, each held on every node that has a place for
// it. The adapter speaks to Dagda and Dannan; the tests have a cluster of their own that can be cut apart.
//
// Merged operations are answered by this node alone, cut off or not, and what two sides wrote apart is merged when they
// meet, the later write winning. Decided ones need a majority, and fail with `no_majority` without one. A failure with
// `outcome_unknown` is neither a yes nor a no: the operation may yet be found to have happened.
//
// Every handler is called on the executor given, never inside the call.
class ClusterStore {
 public:
  struct Entry {
    std::string key;
    std::string value;
  };

  // No value deletes the key. A lifetime of 0 seconds is no end.
  struct Write {
    std::string space;
    std::string key;
    std::optional<std::string> value;
    std::uint32_t seconds = 0;
  };

  // Entries in the order of their keys, and where to go on from when there are more.
  struct Page {
    std::vector<Entry> entries;
    std::optional<std::string> next;
  };

  virtual ~ClusterStore() = default;

  // Whether a removal in this space beats every other write of its key, whichever is later, and is remembered for good. An
  // administrator removed on one side of a split stays removed. A key of such a space is never used again.
  static bool removal_is_final(const std::string& space) { return space == "administrators"; }

  // Merged: all of the writes are seen on this node, or none. A value for a key this node knows to be removed for good fails
  // them all. A removal it has not heard of yet cannot fail them: the value is held here, and is lost when the two meet.
  virtual void commit(plugins::Executor on, std::vector<Write> writes, plugins::StatusHandler handler) = 0;

  // Merged: what this node knows. Nothing for a key that is not there, was deleted or has lapsed.
  virtual void read(plugins::Executor on, std::string space, std::string key, plugins::Handler<std::optional<std::string>> handler) = 0;

  // Merged: up to `limit` entries whose keys begin with `prefix`, after the key `after` when it is not empty.
  virtual void walk(plugins::Executor on, std::string space, std::string prefix, std::string after, std::size_t limit, plugins::Handler<Page> handler) = 0;

  // Decided: writes only while the key holds `expected` (nothing: while it is not there), and answers whether it did.
  virtual void decide(plugins::Executor on, Write write, std::optional<std::string> expected, plugins::Handler<bool> handler) = 0;

  // Decided: whether `holder` holds the lease now, taken or renewed for `seconds`. The holder counts them from when it
  // asked. `lease_wait` says no lease is given yet, and for how long.
  virtual void lease(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds, plugins::Handler<bool> handler) = 0;

  // Whether this node can serve, and if not the reason: `not_founded` until the cluster is, `arriving` until this node has
  // heard which store is the cluster's (Dannan's `no_entry`). An operation fails with the same reason meanwhile: it never
  // answers that nothing is there.
  virtual plugins::Status state() const = 0;

  // Calls `changed` on the executor at every change of state, until the store is destroyed.
  virtual void on_state(plugins::Executor on, std::function<void(plugins::Status)> changed) = 0;
};

}  // namespace athenasip::datastores
