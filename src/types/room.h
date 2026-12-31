//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/json.hpp>
#include <cstdint>
#include <ctime>
#include <memory>
#include <optional>
#include <string>

#include "dialog.h"

namespace athenasip::types {

// A conference room this node's focus serves (RFC 4579, docs/design/conferencing.md, "The node is the focus"). It
// lives in the datastore, never in the process, so whichever node takes the room's lease carries it on.
struct Room {
  std::string realm;
  // The user part of the conference URI as dialled, the realm's prefix included. Case is kept (RFC 3261 19.1.4).
  std::string name;

  std::string profile;
  bool locked = false;

  // The holder of the room's lease and the epoch it holds it under. Every takeover raises the epoch; a member written
  // under a lower one is refused, so a holder that has lost the room cannot change it.
  std::string node_id;
  std::uint64_t epoch = 0;

  // Raised by the store on every write. A write names the version it read, and is refused if another came between.
  // Zero: a room not yet stored.
  std::uint64_t version = 0;

  std::time_t created_at = 0;

  boost::json::object to_json() const;
  static std::optional<Room> from_json(const boost::json::object& object);
};

// One participant's leg to the focus: its dialog, with the focus as callee, and its state in the room.
struct Member {
  std::string realm;
  std::string room;

  // The leg's dialog ID (RFC 3261 12.1.1), unique within the room.
  std::string id;
  Dialog dialog;

  std::string display_name;
  bool muted = false;
  bool deaf = false;

  // The node holding the leg's media, and the room's epoch it was written under.
  std::string node_id;
  std::uint64_t epoch = 0;

  std::time_t joined_at = 0;

  boost::json::object to_json() const;
  static std::optional<Member> from_json(const boost::json::object& object);
};

}  // namespace athenasip::types
