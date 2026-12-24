//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/standard.h"
#include "servers/peer_transport.h"

namespace athenasip {

// What main hands the inter-node listener and connector: the real clock and the stack's own algorithms. Declared
// before whatever it is handed to.
struct PeerTransportFixture {
  dannan::contract::SteadyTimeSource time;
  dannan::crypto::openssl::StandardSuite suite;
  servers::PeerTransport transport{&time, suite.suite().tls};
};

}  // namespace athenasip
