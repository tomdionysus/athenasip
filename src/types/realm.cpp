//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "realm.h"

#include <regex>
#include <sstream>

#include "../util.h"

namespace athenasip::types {

std::optional<MediaPolicy::Profiles> MediaPolicy::parse_profiles(const std::string& value) {
  const auto name = Util::to_lower(Util::trim(value));

  if (name == "transport") return Profiles::FromTransport;
  if (name == "mirror") return Profiles::Mirror;
  if (name == "rtp") return Profiles::PlainRtp;
  if (name == "webrtc") return Profiles::WebRtc;
  if (name == "srtp") return Profiles::SrtpSdes;

  return std::nullopt;
}

MediaPolicy::Profiles MediaPolicy::profiles_from_string(const std::string& value, Profiles fallback) { return parse_profiles(value).value_or(fallback); }

std::string MediaPolicy::to_string(Profiles value) {
  switch (value) {
    case Profiles::FromTransport:
      return "transport";
    case Profiles::Mirror:
      return "mirror";
    case Profiles::PlainRtp:
      return "rtp";
    case Profiles::WebRtc:
      return "webrtc";
    case Profiles::SrtpSdes:
      return "srtp";
  }

  return "mirror";
}

std::optional<MediaPolicy::Dtmf> MediaPolicy::parse_dtmf(const std::string& value) {
  const auto name = Util::to_lower(Util::trim(value));

  if (name == "auto") return Dtmf::Auto;
  if (name == "rfc4733") return Dtmf::Rfc4733;
  if (name == "info") return Dtmf::Info;
  if (name == "inband") return Dtmf::Inband;

  return std::nullopt;
}

std::string MediaPolicy::to_string(Dtmf value) {
  switch (value) {
    case Dtmf::Auto:
      return "auto";
    case Dtmf::Rfc4733:
      return "rfc4733";
    case Dtmf::Info:
      return "info";
    case Dtmf::Inband:
      return "inband";
  }

  return "auto";
}

Realm::Realm() {}

Realm::Realm(const std::string& _name) { name = _name; }

std::optional<std::string> Realm::conference_prefix() const {
  const auto* conference = attributes.if_contains("conference");
  if (conference == nullptr || !conference->is_object()) return std::nullopt;
  const auto* prefix = conference->as_object().if_contains("prefix");
  if (prefix == nullptr || !prefix->is_string() || prefix->as_string().empty()) return std::nullopt;
  return std::string(prefix->as_string());
}

std::string Realm::to_string() const { return name; }

}  // namespace athenasip::types
