//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include "dannan/contract/time_source.h"
#include "dannan/crypto/suite.h"

namespace athenasip::servers {

// What the inter-node listener and connector run on, chosen in main and handed to each: the time their deadlines are
// on, which outlives them, and the algorithms their TLS is held to.
struct PeerTransport {
  const dannan::contract::TimeSource* time = nullptr;
  dannan::crypto::TlsAlgorithms algorithms;
};

}  // namespace athenasip::servers
