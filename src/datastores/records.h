//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "../call.h"
#include "../types/presence_record.h"
#include "../types/session.h"
#include "../types/user.h"
#include "datastore.h"

// The JSON a record is stored as, one form for every networked driver. A parser throws on a record it cannot read; those
// that return an optional give nothing for one of a kind this version does not know.
namespace athenasip::datastores::records {

std::string serialise_realm(const std::shared_ptr<types::Realm>& realm);
std::shared_ptr<types::Realm> parse_realm(const std::string& value);

std::string serialise_user(const std::shared_ptr<types::User>& user);
std::shared_ptr<types::User> parse_user(const std::string& value);

std::string serialise_session(const types::Session& session);
std::shared_ptr<types::Session> parse_session(const std::string& value);

// The identity is the key's, not the record's.
std::string serialise_subscriber(const std::shared_ptr<types::Subscriber>& subscriber);
std::shared_ptr<types::Subscriber> parse_subscriber(const std::string& value, std::shared_ptr<types::SIPIdentity> identity);

std::string serialise_location(const types::Location& location);
types::Location parse_location(const std::string& value);

std::string serialise_call(const std::shared_ptr<Call>& call);
std::shared_ptr<Call> parse_call(const std::string& value);

std::string serialise_presence(const types::PresenceRecord& record);
std::optional<types::PresenceRecord> parse_presence(const std::string& value);

std::string serialise_reoffer(const media::Reoffer& entry);
std::optional<media::Reoffer> parse_reoffer(const std::string& value);

}  // namespace athenasip::datastores::records
