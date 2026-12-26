//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstdint>
#include <ctime>
#include <memory>
#include <string>
#include <utility>

#include "call.h"
#include "types/location.h"
#include "types/presence_record.h"
#include "types/realm.h"
#include "types/session.h"
#include "types/sip_identity.h"
#include "types/subscriber.h"
#include "types/trunk.h"
#include "types/user.h"

// The records the datastore tests store.
namespace stored {

inline std::shared_ptr<athenasip::types::Realm> realm(const std::string& name) {
  auto realm = std::make_shared<athenasip::types::Realm>(name);
  realm->id = 1;
  realm->nonce_secret = "secret";
  return realm;
}

inline std::shared_ptr<athenasip::types::Subscriber> subscriber(std::uint64_t id, const std::string& uri) {
  auto subscriber = std::make_shared<athenasip::types::Subscriber>();
  subscriber->id = id;
  subscriber->identity = std::make_shared<athenasip::types::SIPIdentity>(uri);
  subscriber->ha1 = "deadbeef";
  return subscriber;
}

inline std::shared_ptr<athenasip::types::User> user(const std::string& username, const std::string& password_hash = "hash") {
  auto user = std::make_shared<athenasip::types::User>();
  user->username = username;
  user->password_hash = password_hash;
  return user;
}

inline std::shared_ptr<athenasip::types::Trunk> trunk(const std::string& name) {
  auto trunk = std::make_shared<athenasip::types::Trunk>();
  trunk->name = name;
  trunk->uri = "sip:carrier.example";
  return trunk;
}

inline athenasip::types::Session session(const std::string& token_hash, const std::string& username) {
  athenasip::types::Session session;
  session.token_hash = token_hash;
  session.username = username;
  session.created_at = std::time(nullptr);
  session.expires_at = session.created_at + 3600;
  session.last_seen_at = session.created_at;
  return session;
}

inline athenasip::types::Location binding(const std::string& contact, const std::string& node_id = "", const std::string& flow_id = "") {
  athenasip::types::Location binding;
  binding.contact = std::make_shared<athenasip::types::SIPUri>(contact);
  binding.node_id = node_id;
  binding.flow_id = flow_id;
  return binding;
}

inline std::shared_ptr<athenasip::Call> call(const std::string& id, const std::string& caller, const std::string& callee) {
  auto call = std::make_shared<athenasip::Call>();
  call->id = id;
  call->state = athenasip::Call::State::Connected;
  call->created_at = std::time(nullptr);
  call->add_participant(std::make_shared<athenasip::types::SIPIdentity>("<" + caller + ">"), nullptr, true).subscriber = caller;
  call->add_participant(std::make_shared<athenasip::types::SIPIdentity>("<" + callee + ">")).subscriber = callee;
  return call;
}

inline athenasip::types::PresenceRecord presence(athenasip::types::PresenceRecord::Kind kind, const std::string& id, const std::string& aor,
                                                 const std::string& node_id = "") {
  athenasip::types::PresenceRecord record;
  record.kind = kind;
  record.id = id;
  record.aor = aor;
  record.node_id = node_id;
  record.content_type = "application/pidf+xml";
  record.body = "<presence/>";
  return record;
}

}  // namespace stored
