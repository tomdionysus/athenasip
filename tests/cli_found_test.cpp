//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "cli_found.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>

using namespace athenasip;
using Outcome = cli::Founded::Outcome;

namespace {

// A node that founds once, unless it is told to answer otherwise.
class FakeFounder : public cli::Founder {
 public:
  FakeFounder() = default;
  explicit FakeFounder(cli::Founded answer) : _answer(std::move(answer)), _told(true) {}

  cli::Founded found_here() override {
    if (_told) return _answer;
    return {std::exchange(_founded, true) ? Outcome::already_founded : Outcome::founded, "", {}};
  }

 private:
  cli::Founded _answer;
  bool _told = false;
  bool _founded = false;
};

}  // namespace

TEST(CliFoundTest, ASecondRunIsNoFailureAndCanBeToldFromTheFirst) {
  FakeFounder node;
  EXPECT_EQ(cli::found(node).exit_code, 0);

  const auto again = cli::found(node);
  EXPECT_EQ(again.exit_code, 3);
  EXPECT_NE(again.text.find("nothing was changed"), std::string::npos) << again.text;
}

TEST(CliFoundTest, ARefusalFailsAndNamesWhatStandsInTheWay) {
  for (const auto outcome : {Outcome::peer_founded, Outcome::holds_stores, Outcome::refused}) {
    FakeFounder node({outcome, "node-b", {}});
    const auto report = cli::found(node);
    EXPECT_EQ(report.exit_code, 1);
    EXPECT_NE(report.text.find("node-b"), std::string::npos) << report.text;
  }
}

// No answer in time is neither a yes nor a no, and is not told as either.
TEST(CliFoundTest, NoAnswerInTimeIsToldAsNotKnown) {
  FakeFounder node({Outcome::not_known, "", {}});
  const auto report = cli::found(node);
  EXPECT_EQ(report.exit_code, 1);
  EXPECT_NE(report.text.find("may or may not"), std::string::npos) << report.text;
}

TEST(CliFoundTest, WarningsAreShown) {
  FakeFounder node({Outcome::founded, "", {"one node keeps one copy"}});
  const auto report = cli::found(node);
  EXPECT_EQ(report.exit_code, 0);
  EXPECT_NE(report.text.find("warning: one node keeps one copy"), std::string::npos) << report.text;
}
