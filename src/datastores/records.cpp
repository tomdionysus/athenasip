//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "records.h"

#include <boost/json.hpp>
#include <boost/system/error_code.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

namespace athenasip::datastores::records {
namespace {

std::string json_string(const boost::json::object& obj, const char* key) {
  const auto* value = obj.if_contains(key);
  if (value == nullptr || !value->is_string()) {
    throw std::runtime_error(std::string("Missing or non-string JSON field: ") + key);
  }

  return std::string(value->as_string().c_str());
}

std::uint64_t json_uint64(const boost::json::object& obj, const char* key) {
  const auto* value = obj.if_contains(key);
  if (value == nullptr) {
    throw std::runtime_error(std::string("Missing JSON field: ") + key);
  }

  if (value->is_uint64()) {
    return value->as_uint64();
  }

  if (value->is_int64()) {
    const auto signed_value = value->as_int64();
    if (signed_value < 0) {
      throw std::runtime_error(std::string("Negative value for unsigned JSON field: ") + key);
    }
    return static_cast<std::uint64_t>(signed_value);
  }

  if (value->is_string()) {
    return static_cast<std::uint64_t>(std::stoull(std::string(value->as_string().c_str())));
  }

  throw std::runtime_error(std::string("Non-integer JSON field: ") + key);
}

std::uint32_t json_uint32(const boost::json::object& obj, const char* key) {
  const auto value = json_uint64(obj, key);
  if (value > std::numeric_limits<std::uint32_t>::max()) {
    throw std::runtime_error(std::string("JSON field out of uint32 range: ") + key);
  }
  return static_cast<std::uint32_t>(value);
}

}  // namespace

std::string serialise_location(const types::Location& location) {
  boost::json::object obj;
  obj["subscriber_id"] = location.subscriber_id;
  obj["contact"] = location.contact->to_string();
  obj["user"] = location.contact->user;
  obj["host"] = location.contact->host;
  obj["port"] = location.contact->port.value_or(0);
  obj["registered_at"] = static_cast<std::int64_t>(location.registered_at);
  obj["expires_at"] = static_cast<std::int64_t>(location.expires_at);
  obj["nat"] = location.nat ? "Y" : "N";
  if (!location.path.empty()) obj["path"] = location.path;

  // What another node needs to use this binding. Written only when set; empty on a
  // single node.
  if (!location.flow_id.empty()) obj["flow_id"] = location.flow_id;
  if (!location.node_id.empty()) obj["node_id"] = location.node_id;
  if (!location.instance.empty()) obj["instance"] = location.instance;
  if (location.reg_id != 0) obj["reg_id"] = location.reg_id;
  if (!location.call_id.empty()) obj["call_id"] = location.call_id;
  if (location.cseq != 0) obj["cseq"] = location.cseq;
  if (location.push) obj["push"] = true;
  return boost::json::serialize(obj);
}

types::Location parse_location(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  types::Location location;
  location.subscriber_id = json_uint64(obj, "subscriber_id");
  location.contact = std::make_shared<types::SIPUri>(json_string(obj, "contact"));
  location.registered_at = static_cast<std::time_t>(json_uint64(obj, "registered_at"));
  location.expires_at = static_cast<std::time_t>(json_uint64(obj, "expires_at"));
  location.nat = json_string(obj, "nat") == "Y";

  if (obj.if_contains("node_id")) location.node_id = json_string(obj, "node_id");
  if (obj.if_contains("flow_id")) location.flow_id = json_string(obj, "flow_id");
  if (obj.if_contains("path")) location.path = json_string(obj, "path");
  if (obj.if_contains("instance")) location.instance = json_string(obj, "instance");
  if (const auto* reg_id = obj.if_contains("reg_id"); reg_id != nullptr && reg_id->is_number()) location.reg_id = reg_id->to_number<std::uint32_t>();
  if (obj.if_contains("call_id")) location.call_id = json_string(obj, "call_id");
  if (const auto* cseq = obj.if_contains("cseq"); cseq != nullptr && cseq->is_number()) location.cseq = cseq->to_number<std::uint64_t>();
  if (const auto* push = obj.if_contains("push"); push != nullptr && push->is_bool()) location.push = push->as_bool();

  return location;
}

std::string serialise_realm(const std::shared_ptr<types::Realm>& realm) {
  boost::json::object obj;
  obj["id"] = realm->id;
  obj["name"] = realm->name;
  obj["nonce_secret"] = realm->nonce_secret;
  obj["nonce_expiry"] = realm->nonce_expiry;
  obj["registration_timeout"] = realm->registration_timeout;
  obj["registration_minimum"] = realm->registration_minimum;
  obj["registration_max_bindings"] = realm->registration_max_bindings;
  // Only what the realm chose is stored; an unset setting inherits the server's default.
  // The profile is stored under the key "media_profiles".
  if (realm->behaviour.media_anchor) obj["media_anchor"] = *realm->behaviour.media_anchor;
  if (realm->behaviour.media_profile) obj["media_profiles"] = types::MediaPolicy::to_string(*realm->behaviour.media_profile);
  if (realm->behaviour.dtmf) obj["dtmf"] = types::MediaPolicy::to_string(*realm->behaviour.dtmf);
  if (realm->behaviour.qualify_interval) obj["qualify_interval"] = *realm->behaviour.qualify_interval;
  if (realm->behaviour.rewrite_contact) obj["rewrite_contact"] = *realm->behaviour.rewrite_contact;
  if (!realm->attributes.empty()) obj["attributes"] = realm->attributes;
  return boost::json::serialize(obj);
}

std::shared_ptr<types::Realm> parse_realm(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto realm = std::make_shared<types::Realm>(json_string(obj, "name"));
  realm->id = json_uint64(obj, "id");
  realm->nonce_secret = json_string(obj, "nonce_secret");
  realm->nonce_expiry = json_uint32(obj, "nonce_expiry");
  realm->registration_timeout = json_uint32(obj, "registration_timeout");
  realm->registration_minimum = json_uint32(obj, "registration_minimum");
  // A realm stored before the cap existed gets the default.
  if (obj.if_contains("registration_max_bindings")) realm->registration_max_bindings = json_uint32(obj, "registration_max_bindings");

  // Absent is unset. A stored value that does not parse leaves the setting unset.
  if (const auto* anchor = obj.if_contains("media_anchor"); anchor != nullptr && anchor->is_bool()) realm->behaviour.media_anchor = anchor->as_bool();
  if (obj.contains("media_profiles")) realm->behaviour.media_profile = types::MediaPolicy::parse_profiles(json_string(obj, "media_profiles"));
  if (obj.contains("dtmf")) realm->behaviour.dtmf = types::MediaPolicy::parse_dtmf(json_string(obj, "dtmf"));
  if (const auto* rewrite = obj.if_contains("rewrite_contact"); rewrite != nullptr && rewrite->is_bool()) realm->behaviour.rewrite_contact = rewrite->as_bool();
  if (const auto* qualify = obj.if_contains("qualify_interval"); qualify != nullptr && qualify->is_number()) {
    const auto seconds = qualify->to_number<std::int64_t>();
    if (types::Behaviour::valid_qualify_interval(seconds)) realm->behaviour.qualify_interval = static_cast<std::uint32_t>(seconds);
  }
  if (const auto* attributes = obj.if_contains("attributes"); attributes != nullptr && attributes->is_object()) realm->attributes = attributes->as_object();

  return realm;
}

std::string serialise_user(const std::shared_ptr<types::User>& user) {
  boost::json::object obj;

  // The username as given, not the case-folded key.
  obj["username"] = user->username;
  obj["display_name"] = user->display_name;
  obj["password_hash"] = user->password_hash;
  obj["disabled"] = user->disabled;
  obj["created_at"] = static_cast<std::uint64_t>(user->created_at);
  obj["last_login_at"] = static_cast<std::uint64_t>(user->last_login_at);

  boost::json::array roles;
  for (const auto& role : user->roles) roles.push_back(boost::json::string(role));
  obj["roles"] = std::move(roles);

  return boost::json::serialize(obj);
}

std::shared_ptr<types::User> parse_user(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto user = std::make_shared<types::User>();
  user->username = json_string(obj, "username");
  user->display_name = json_string(obj, "display_name");
  user->password_hash = json_string(obj, "password_hash");
  user->created_at = static_cast<std::time_t>(json_uint64(obj, "created_at"));
  user->last_login_at = static_cast<std::time_t>(json_uint64(obj, "last_login_at"));

  if (const auto* disabled = obj.if_contains("disabled"); disabled != nullptr && disabled->is_bool()) user->disabled = disabled->as_bool();

  // An unknown role is kept rather than dropped, so an older node rewriting a user does
  // not strip a role a newer node granted. It grants nothing; the API validates roles on
  // the way in.
  if (const auto* roles = obj.if_contains("roles"); roles != nullptr && roles->is_array()) {
    for (const auto& role : roles->as_array()) {
      if (role.is_string()) user->roles.push_back(std::string(role.as_string().c_str()));
    }
  }

  return user;
}

std::string serialise_session(const types::Session& session) {
  boost::json::object obj;
  obj["token_hash"] = session.token_hash;
  obj["username"] = session.username;
  obj["created_at"] = static_cast<std::uint64_t>(session.created_at);
  obj["expires_at"] = static_cast<std::uint64_t>(session.expires_at);
  obj["last_seen_at"] = static_cast<std::uint64_t>(session.last_seen_at);
  return boost::json::serialize(obj);
}

std::shared_ptr<types::Session> parse_session(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto session = std::make_shared<types::Session>();
  session->token_hash = json_string(obj, "token_hash");
  session->username = json_string(obj, "username");
  session->created_at = static_cast<std::time_t>(json_uint64(obj, "created_at"));
  session->expires_at = static_cast<std::time_t>(json_uint64(obj, "expires_at"));
  session->last_seen_at = static_cast<std::time_t>(json_uint64(obj, "last_seen_at"));

  return session;
}

std::string serialise_subscriber(const std::shared_ptr<types::Subscriber>& subscriber) {
  boost::json::object obj;
  obj["id"] = subscriber->id;
  obj["ha1"] = subscriber->ha1;

  // Written only when present: an MD5-only subscriber has no SHA-256 credential.
  if (!subscriber->ha1_sha256.empty()) obj["ha1_sha256"] = subscriber->ha1_sha256;

  // Written only when the subscriber chose one; absent takes the realm's.
  if (subscriber->media_profile) obj["media_profile"] = types::MediaPolicy::to_string(*subscriber->media_profile);
  if (subscriber->dtmf) obj["dtmf"] = types::MediaPolicy::to_string(*subscriber->dtmf);
  if (!subscriber->attributes.empty()) obj["attributes"] = subscriber->attributes;
  obj["uri"] = subscriber->identity->uri->to_string();
  return boost::json::serialize(obj);
}

std::string serialise_call(const std::shared_ptr<Call>& call) {
  boost::json::object obj;
  obj["id"] = call->id;
  obj["state"] = Call::state_to_string(call->state);
  obj["created_at"] = static_cast<std::uint64_t>(call->created_at);
  obj["answered_at"] = static_cast<std::uint64_t>(call->answered_at);
  obj["ended_at"] = static_cast<std::uint64_t>(call->ended_at);
  obj["focus"] = call->focus ? call->focus->to_string() : "";
  obj["node"] = call->node;
  obj["media_engine"] = call->media_engine;

  // Participants are persisted; their media streams are not, since a relay set belongs to
  // the node that allocated it.
  boost::json::array participants;
  for (const auto& participant : call->participants) {
    boost::json::object entry;
    entry["identity"] = participant.identity ? participant.identity->to_string() : "";
    entry["node_id"] = participant.node_id;
    // The dialog's identity only. The route set and sequence numbers belong to the node on
    // the path.
    entry["call_id"] = participant.dialog ? participant.dialog->call_id : "";
    entry["caller_tag"] = participant.dialog ? participant.dialog->caller_tag : "";
    entry["callee_tag"] = participant.dialog ? participant.dialog->callee_tag : "";
    entry["originator"] = participant.originator;
    if (!participant.trunk.empty()) entry["trunk"] = participant.trunk;
    if (!participant.subscriber.empty()) entry["subscriber"] = participant.subscriber;
    participants.push_back(std::move(entry));
  }

  obj["participants"] = std::move(participants);

  // The dialog whole, once, for a node that reads the record to carry it on; both legs of a two-party call share it.
  for (const auto& participant : call->participants) {
    if (participant.dialog) {
      obj["dialog"] = participant.dialog->to_json();
      break;
    }
  }

  return boost::json::serialize(obj);
}

std::shared_ptr<Call> parse_call(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto call = std::make_shared<Call>();
  call->id = json_string(obj, "id");
  call->created_at = static_cast<std::time_t>(json_uint64(obj, "created_at"));
  call->answered_at = static_cast<std::time_t>(json_uint64(obj, "answered_at"));
  call->ended_at = static_cast<std::time_t>(json_uint64(obj, "ended_at"));

  const auto state = json_string(obj, "state");
  for (const auto candidate :
       {Call::State::Initial, Call::State::Trying, Call::State::Ringing, Call::State::Connected, Call::State::Closing, Call::State::Closed}) {
    if (Call::state_to_string(candidate) == state) {
      call->state = candidate;
      break;
    }
  }

  const auto focus = json_string(obj, "focus");
  if (!focus.empty()) call->focus = std::make_shared<types::SIPUri>(focus);

  if (obj.contains("node")) call->node = json_string(obj, "node");
  if (obj.contains("media_engine")) call->media_engine = json_string(obj, "media_engine");

  if (const auto* participants = obj.if_contains("participants"); participants != nullptr && participants->is_array()) {
    for (const auto& entry : participants->as_array()) {
      const auto& participant_obj = entry.as_object();

      auto& participant = call->add_participant(std::make_shared<types::SIPIdentity>(json_string(participant_obj, "identity")), nullptr,
                                                participant_obj.at("originator").as_bool());
      participant.node_id = json_string(participant_obj, "node_id");
      // Absent from a record written before trunks, and from any leg that ran over none.
      if (const auto* trunk = participant_obj.if_contains("trunk"); trunk != nullptr && trunk->is_string()) participant.trunk = trunk->as_string().c_str();
      // Absent from a record written before presence, and from a leg that is no subscriber of this cluster's.
      if (const auto* subscriber = participant_obj.if_contains("subscriber"); subscriber != nullptr && subscriber->is_string()) {
        participant.subscriber = subscriber->as_string().c_str();
      }

      const auto call_id = json_string(participant_obj, "call_id");

      if (!call_id.empty()) {
        participant.dialog = std::make_shared<types::Dialog>();
        participant.dialog->call_id = call_id;
        participant.dialog->caller_tag = json_string(participant_obj, "caller_tag");
        participant.dialog->callee_tag = json_string(participant_obj, "callee_tag");
      }
    }
  }

  // A record with the dialog whole gives every leg that shares its tags the one dialog, as the node that wrote it had.
  if (const auto* dialog_obj = obj.if_contains("dialog"); dialog_obj != nullptr && dialog_obj->is_object()) {
    auto dialog = types::Dialog::from_json(dialog_obj->as_object());
    for (auto& participant : call->participants) {
      if (participant.dialog && participant.dialog->call_id == dialog->call_id && participant.dialog->caller_tag == dialog->caller_tag &&
          participant.dialog->callee_tag == dialog->callee_tag) {
        participant.dialog = dialog;
      }
    }
  }

  return call;
}

std::string serialise_presence(const types::PresenceRecord& record) {
  boost::json::object obj;
  obj["kind"] = types::PresenceRecord::to_string(record.kind);
  obj["id"] = record.id;
  obj["aor"] = record.aor;
  obj["node_id"] = record.node_id;
  obj["content_type"] = record.content_type;
  obj["body"] = record.body;
  obj["expires_at"] = static_cast<std::int64_t>(record.expires_at);
  return boost::json::serialize(obj);
}

std::optional<types::PresenceRecord> parse_presence(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  types::PresenceRecord record;
  const auto kind = json_string(obj, "kind");
  if (kind == types::PresenceRecord::to_string(types::PresenceRecord::Kind::Subscription)) {
    record.kind = types::PresenceRecord::Kind::Subscription;
  } else if (kind == types::PresenceRecord::to_string(types::PresenceRecord::Kind::Publication)) {
    record.kind = types::PresenceRecord::Kind::Publication;
  } else {
    return std::nullopt;
  }

  record.id = json_string(obj, "id");
  record.aor = json_string(obj, "aor");
  record.node_id = json_string(obj, "node_id");
  record.content_type = json_string(obj, "content_type");
  record.body = json_string(obj, "body");
  record.expires_at = static_cast<std::time_t>(json_uint64(obj, "expires_at"));
  return record;
}

std::shared_ptr<types::Subscriber> parse_subscriber(const std::string& value, std::shared_ptr<types::SIPIdentity> identity) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto subscriber = std::make_shared<types::Subscriber>();
  subscriber->id = json_uint64(obj, "id");
  subscriber->identity = std::move(identity);
  subscriber->ha1 = json_string(obj, "ha1");

  // Optional: a subscriber imported as a bare MD5 hash has no SHA-256 credential.
  if (obj.if_contains("ha1_sha256")) subscriber->ha1_sha256 = json_string(obj, "ha1_sha256");
  if (obj.contains("media_profile")) subscriber->media_profile = types::MediaPolicy::parse_profiles(json_string(obj, "media_profile"));
  if (obj.contains("dtmf")) subscriber->dtmf = types::MediaPolicy::parse_dtmf(json_string(obj, "dtmf"));
  if (const auto* attributes = obj.if_contains("attributes"); attributes != nullptr && attributes->is_object()) {
    subscriber->attributes = attributes->as_object();
  }
  return subscriber;
}

std::string serialise_reoffer(const media::Reoffer& entry) {
  boost::json::object obj;
  obj["subscriber"] = entry.subscriber;
  obj["rejected"] = media::setting_name(entry.rejected);
  obj["took"] = entry.took ? boost::json::value(media::setting_name(*entry.took)) : boost::json::value(nullptr);
  obj["count"] = entry.count;
  obj["last_at"] = static_cast<std::int64_t>(entry.last_at);
  return boost::json::serialize(obj);
}

std::optional<media::Reoffer> parse_reoffer(const std::string& value) {
  boost::system::error_code parse_error;
  const auto parsed = boost::json::parse(value, parse_error);
  if (parse_error || !parsed.is_object()) return std::nullopt;
  const auto& obj = parsed.as_object();

  media::Reoffer entry;
  entry.subscriber = json_string(obj, "subscriber");
  const auto rejected = media::parse_setting(json_string(obj, "rejected"));
  if (!rejected) return std::nullopt;
  entry.rejected = *rejected;
  if (const auto* took = obj.if_contains("took"); took != nullptr && took->is_string()) entry.took = media::parse_setting(std::string(took->as_string()));
  entry.count = json_uint64(obj, "count");
  entry.last_at = static_cast<std::time_t>(json_uint64(obj, "last_at"));
  return entry;
}

}  // namespace athenasip::datastores::records
