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
#include <optional>
#include <string>
#include <vector>

namespace athenasip::types {

// TLS to a trunk: its CA file (empty for the system's store), whether its carrier's RSA certificate is accepted, and
// the trunk's name, for what is logged.
struct TrunkTls {
  std::string ca;
  bool allow_rsa = false;
  std::string trunk;
};

// A conference focus (RFC 4579), as a trunk's focus attribute names one (docs/design/conferencing.md): the prefix a
// room's user part starts with, and the realms whose rooms it serves, every realm when none is named.
struct TrunkFocus {
  std::string prefix;
  std::vector<std::string> realms;

  // Whether it serves a realm's rooms. Realms are compared without regard to case.
  bool serves(const std::string& realm) const;
};

// A connection to another SIP service - a carrier, or a PBX this node peers with - that calls leave by and arrive
// from. The node registers to it and answers its challenges; which calls use it is the policy's to say, from the
// trunk's attributes (docs/scripting.md). Kept in the datastore so every node of a cluster has the same trunks.
struct Trunk {
  // Letters, digits, '.', '-' and '_': what a script names it by. Matched without regard to case.
  std::string name;

  // The carrier's domain, which calls and the REGISTER are addressed to: sip:sip.carrier.example;transport=tls.
  // Located by RFC 3263 unless there is a proxy.
  std::string uri;

  // An outbound proxy: where calls and the REGISTER are sent when not where the URI says. Empty for none.
  std::string proxy;

  // The carrier's credentials, for its challenges (RFC 3261 22.2). No username, no answer. The password is kept as
  // given: answering a challenge needs it with the realm the challenge names, which is not known before.
  std::string username;
  std::string password;

  // RFC 3261 10: whether the node registers to the trunk, for how long it asks, and the user part of the Contact
  // it registers, which is where the carrier then sends calls.
  bool register_enabled = false;
  std::uint32_t register_expires = 300;
  std::string contact_user;

  // The user part of the Contact registered: contact_user, else the username.
  const std::string& registered_user() const { return contact_user.empty() ? username : contact_user; }

  // The addresses a request from this trunk arrives from, as CIDR ranges. A request from one of them is the trunk.
  std::vector<std::string> inbound_addresses;

  // A CA file for TLS to the trunk; empty is the system's store.
  std::string tls_ca;

  // Whether TLS to the trunk accepts the carrier's RSA certificate. RSA is refused by default (the maintainer,
  // 2026-11-30); a carrier that serves nothing else is opted in here, one trunk at a time, and warned of at startup,
  // at each connect and by --check. TLS 1.2 to it is still ECDHE only.
  bool tls_allow_rsa = false;

  // What TLS to the trunk is verified with.
  TrunkTls tls() const { return TrunkTls{tls_ca, tls_allow_rsa, name}; }

  // Anything a script wants to know about the trunk: prefixes, numbers, caller id. The node reads only `focus`, and
  // only for the API's views; routing by it is the policy's.
  boost::json::object attributes;

  // The focus its attributes name: an object with a prefix, as athenasip.standard's focus_for reads it. None for a
  // trunk that is no focus, and for a focus attribute without a prefix, which no conference URI matches.
  std::optional<TrunkFocus> focus() const;

  std::time_t created_at = 0;

  // The name as stored and looked up.
  std::string key() const { return normalise(name); }
  static std::string normalise(const std::string& name);

  // Whether a name may be stored.
  static bool valid_name(const std::string& name);

  // Whether a text is a CIDR range (192.0.2.0/24, 2001:db8::/32) or a single address.
  static bool valid_range(const std::string& range);

  // Whether an address is in one of the trunk's inbound ranges.
  bool admits(const std::string& address) const;

  // The stored form, password included.
  boost::json::object to_json() const;

  // From the stored form. Throws on what is not a trunk.
  static Trunk from_json(const boost::json::object& stored);
};

// Whether an address is in a CIDR range or is the address given. False for either that does not parse.
bool in_range(const std::string& range, const std::string& address);

}  // namespace athenasip::types
