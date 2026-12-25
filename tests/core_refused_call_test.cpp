//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// "Count, don't store" (the maintainer, 2026-12-25): an INVITE this node's own policy refuses, from a caller who proved
// nothing, before it is sent on to anyone, is counted and logged at a limited rate, and leaves no call record. Busy,
// no answer and wrong number stay in the history.
#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "call.h"
#include "core.h"
#include "helpers/proxy_fixture_helper.h"
#include "mocks/connection_mock.h"

using namespace athenasip;

namespace {

struct RefusedFixture : ProxyFixture {
  std::shared_ptr<MockConnection> stranger_connection;
  std::shared_ptr<Channel> stranger;

  RefusedFixture() { stranger = make_channel("192.0.2.40", &stranger_connection); }

  // An INVITE from outside, each a call of its own.
  std::string invite_from(const std::string& from, const std::string& to, const std::string& call_id) {
    auto raw = invite("z9hG4bK-" + call_id, to);
    swap(raw, "sip:alice@example.com>", from + ">");
    swap(raw, "Call-ID: call-proxy", "Call-ID: " + call_id);
    return raw;
  }

  void scan(int count, const std::string& prefix = "scan-") {
    for (int i = 0; i < count; ++i) {
      receive(stranger, invite_from("sip:100@elsewhere.example", "sip:900441@192.0.2.1", prefix + std::to_string(i)));
    }
  }

  std::uint64_t refused(std::uint16_t code) {
    return on_strand([&]() {
      const auto& counts = core->invites_refused();
      const auto found = counts.find(code);
      return found == counts.end() ? std::uint64_t{0} : found->second;
    });
  }

  std::vector<std::string> refusal_lines() {
    std::vector<std::string> found;
    for (const auto& line : logger->lines(loggers::LogLevel::INFO)) {
      if (line.find("Refused an INVITE") != std::string::npos) found.push_back(line);
    }
    return found;
  }

  static void swap(std::string& raw, const std::string& from, const std::string& to) { raw.replace(raw.find(from), from.size(), to); }
};

}  // namespace

TEST(CoreRefusedCallTest, AScannersInviteIsCountedAndNotStored) {
  RefusedFixture f;
  f.scan(1);

  ASSERT_NE(f.response_with(f.stranger_connection, 403), nullptr);
  EXPECT_EQ(f.store->call_get("scan-0"), nullptr);
  EXPECT_EQ(f.call("scan-0"), nullptr) << "nor held";
  EXPECT_EQ(f.refused(403), 1u);
}

// The caller claims a subscriber's name and answers nothing.
TEST(CoreRefusedCallTest, AChallengedInviteIsCountedAndNotStored) {
  RefusedFixture f;
  f.receive(f.stranger, f.invite_from("sip:alice@example.com", "sip:bob@example.com", "challenged"));

  ASSERT_NE(f.response_with(f.stranger_connection, 407), nullptr);
  EXPECT_EQ(f.store->call_get("challenged"), nullptr);
  EXPECT_EQ(f.refused(407), 1u);
}

// RFC 3261 22.3: the caller tries again with credentials, on the same Call-ID. That call is recorded.
TEST(CoreRefusedCallTest, ACallThatAnswersItsChallengeIsStored) {
  RefusedFixture f;
  f.bind_bob();

  const auto first = f.invite_from("sip:alice@example.com", "sip:bob@example.com", "answers");
  f.receive(f.stranger, first);
  ASSERT_EQ(f.store->call_get("answers"), nullptr);

  auto again = first;
  RefusedFixture::swap(again, "z9hG4bK-answers", "z9hG4bK-answers-again");
  RefusedFixture::swap(again, "CSeq: 1 INVITE", "CSeq: 2 INVITE");
  f.receive(f.stranger, f.with_credentials(again, "alice", "alice-ha1", "192.0.2.40"));

  ASSERT_NE(f.request_with(f.callee_connection, "INVITE"), nullptr);
  auto record = f.store->call_get("answers");
  ASSERT_NE(record, nullptr);
  EXPECT_NE(record->state, Call::State::Closed);
  EXPECT_EQ(f.refused(407), 1u);
}

// Anybody may call a realm here, and a call sent on is a call whoever made it.
TEST(CoreRefusedCallTest, AStrangersCallThatIsBusyIsKept) {
  RefusedFixture f;
  f.bind_bob();
  f.receive(f.stranger, f.invite_from("sip:dave@elsewhere.example", "sip:bob@example.com", "call-proxy"));
  ASSERT_NE(f.store->call_get("call-proxy"), nullptr) << "stored once it is sent on";

  auto busy = f.response_from_callee(486, "Busy Here");
  RefusedFixture::swap(busy, "sip:alice@example.com", "sip:dave@elsewhere.example");
  f.receive(f.callee, busy);

  auto record = f.store->call_get("call-proxy");
  ASSERT_NE(record, nullptr);
  EXPECT_EQ(record->state, Call::State::Closed);
  EXPECT_EQ(f.refused(486), 0u);
}

TEST(CoreRefusedCallTest, AWrongNumberAndACalleeWhoIsAwayAreKept) {
  RefusedFixture f;
  f.receive(f.stranger, f.invite_from("sip:dave@elsewhere.example", "sip:nobody@example.com", "wrong-number"));
  f.receive(f.stranger, f.invite_from("sip:dave@elsewhere.example", "sip:bob@example.com", "away"));

  ASSERT_NE(f.response_with(f.stranger_connection, 404), nullptr);
  ASSERT_NE(f.response_with(f.stranger_connection, 480), nullptr);

  for (const auto* id : {"wrong-number", "away"}) {
    auto record = f.store->call_get(id);
    ASSERT_NE(record, nullptr) << id;
    EXPECT_EQ(record->state, Call::State::Closed) << id;
    EXPECT_NE(record->ended_at, 0) << id;
  }
  EXPECT_EQ(f.refused(404) + f.refused(480), 0u);
}

// Only an INVITE is a call.
TEST(CoreRefusedCallTest, ARefusedRequestThatIsNoCallIsNotCounted) {
  RefusedFixture f;
  auto raw = f.invite_from("sip:100@elsewhere.example", "sip:900441@192.0.2.1", "message");
  RefusedFixture::swap(raw, "INVITE sip:", "MESSAGE sip:");
  RefusedFixture::swap(raw, "1 INVITE", "1 MESSAGE");
  f.receive(f.stranger, raw);

  ASSERT_NE(f.response_with(f.stranger_connection, 403), nullptr);
  EXPECT_EQ(f.refused(403), 0u);
}

// One line a minute however many there are, and it says how many it stands for.
TEST(CoreRefusedCallTest, RefusalsAreLoggedAtALimitedRate) {
  RefusedFixture f;
  f.scan(20);
  auto lines = f.refusal_lines();
  ASSERT_EQ(lines.size(), 1u);
  EXPECT_NE(lines[0].find("sip:100@elsewhere.example"), std::string::npos) << lines[0];
  EXPECT_NE(lines[0].find("192.0.2.40"), std::string::npos) << lines[0];
  EXPECT_NE(lines[0].find("403"), std::string::npos) << lines[0];

  f.advance(std::chrono::seconds(61));
  f.scan(1, "later-");
  lines = f.refusal_lines();
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_NE(lines[1].find("19 more"), std::string::npos) << lines[1];
  EXPECT_EQ(f.refused(403), 21u);
}
