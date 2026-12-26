//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "cli_found.h"

namespace athenasip::cli {

FoundReport found(Founder& founder) {
  const auto answer = founder.found_here();
  const auto because = answer.detail.empty() ? std::string() : ": " + answer.detail;

  FoundReport report;
  switch (answer.outcome) {
    case Founded::Outcome::founded:
      report = {0, "The cluster is founded, with this node as its first. Create an administrator with athenasip --add-user, and let the other nodes join\n"};
      break;
    case Founded::Outcome::already_founded:
      report = {3, "This node is in a cluster already, so nothing was changed\n"};
      break;
    case Founded::Outcome::peer_founded:
      report = {1, "Not founded, as a node this one is configured with is in a cluster already" + because + ". This node should join that cluster\n"};
      break;
    case Founded::Outcome::holds_stores:
      report = {1, "Not founded, as this node holds data from before" + because + ". Nothing was changed\n"};
      break;
    case Founded::Outcome::refused:
      report = {1, "Not founded" + because + "\n"};
      break;
    case Founded::Outcome::not_known:
      report = {
          1, "No answer came in time, so the cluster may or may not be founded" + because + ". Run athenasip --found again: it founds a cluster only once\n"};
      break;
  }

  for (const auto& warning : answer.warnings) report.text += "warning: " + warning + "\n";
  return report;
}

}  // namespace athenasip::cli
