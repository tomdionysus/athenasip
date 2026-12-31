//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "room.h"

namespace athenasip::types {

namespace {

std::string text_at(const boost::json::object& object, const char* key) {
  const auto* value = object.if_contains(key);
  return value != nullptr && value->is_string() ? std::string(value->as_string()) : std::string();
}

std::uint64_t count_at(const boost::json::object& object, const char* key) {
  const auto* value = object.if_contains(key);
  if (value == nullptr || !value->is_number()) return 0;
  const auto number = value->to_number<std::int64_t>();
  return number < 0 ? 0 : static_cast<std::uint64_t>(number);
}

bool flag_at(const boost::json::object& object, const char* key) {
  const auto* value = object.if_contains(key);
  return value != nullptr && value->is_bool() && value->as_bool();
}

}  // namespace

boost::json::object Room::to_json() const {
  boost::json::object object;
  object["realm"] = realm;
  object["name"] = name;
  object["profile"] = profile;
  object["locked"] = locked;
  object["node_id"] = node_id;
  object["epoch"] = epoch;
  object["version"] = version;
  object["created_at"] = static_cast<std::int64_t>(created_at);
  return object;
}

std::optional<Room> Room::from_json(const boost::json::object& object) {
  Room room;
  room.realm = text_at(object, "realm");
  room.name = text_at(object, "name");
  if (room.realm.empty() || room.name.empty()) return std::nullopt;

  room.profile = text_at(object, "profile");
  room.locked = flag_at(object, "locked");
  room.node_id = text_at(object, "node_id");
  room.epoch = count_at(object, "epoch");
  room.version = count_at(object, "version");
  room.created_at = static_cast<std::time_t>(count_at(object, "created_at"));
  return room;
}

boost::json::object Member::to_json() const {
  boost::json::object object;
  object["realm"] = realm;
  object["room"] = room;
  object["id"] = id;
  object["dialog"] = dialog.to_json();
  object["display_name"] = display_name;
  object["muted"] = muted;
  object["deaf"] = deaf;
  object["node_id"] = node_id;
  object["epoch"] = epoch;
  object["joined_at"] = static_cast<std::int64_t>(joined_at);
  return object;
}

std::optional<Member> Member::from_json(const boost::json::object& object) {
  Member member;
  member.realm = text_at(object, "realm");
  member.room = text_at(object, "room");
  member.id = text_at(object, "id");
  if (member.realm.empty() || member.room.empty() || member.id.empty()) return std::nullopt;

  if (const auto* dialog = object.if_contains("dialog"); dialog != nullptr && dialog->is_object()) {
    if (auto parsed = Dialog::from_json(dialog->as_object())) member.dialog = *parsed;
  }
  member.display_name = text_at(object, "display_name");
  member.muted = flag_at(object, "muted");
  member.deaf = flag_at(object, "deaf");
  member.node_id = text_at(object, "node_id");
  member.epoch = count_at(object, "epoch");
  member.joined_at = static_cast<std::time_t>(count_at(object, "joined_at"));
  return member;
}

}  // namespace athenasip::types
