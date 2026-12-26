//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <string>
#include <vector>

namespace athenasip::cli {

// What came of asking this node to found its cluster.
struct Founded {
  enum class Outcome {
    founded,
    already_founded,  // founded, joining or a member before this was asked
    peer_founded,     // a configured peer is, so this node should join it: `detail` names the peer
    holds_stores,     // it holds a store of another founding or of an older version: `detail` names it
    refused,          // for the reason in `detail`
    not_known,        // no answer in time: it may have been founded or not
  };

  Outcome outcome = Outcome::not_known;
  std::string detail;
  std::vector<std::string> warnings;
};

// The one-time act that makes this node a cluster of one, which other nodes then join. It answers within a time of its own.
class Founder {
 public:
  virtual ~Founder() = default;
  virtual Founded found_here() = 0;
};

struct FoundReport {
  int exit_code = 1;
  std::string text;
};

// --found: 0 when it founded the cluster, 3 when there was nothing to do, so that a setup step may run it at every
// start, and 1 for anything else.
FoundReport found(Founder& founder);

}  // namespace athenasip::cli
