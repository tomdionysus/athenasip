//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "datastores/records.h"

#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace records = athenasip::datastores::records;
namespace types = athenasip::types;

namespace {

types::Location binding() {
  types::Location location;
  location.subscriber_id = 7;
  location.contact = std::make_shared<types::SIPUri>("sip:alice@192.0.2.4:5070");
  location.registered_at = 1000;
  location.expires_at = 1300;
  return location;
}

}  // namespace

// The text is what every release since the first has read, so nodes of two versions can share a store.
TEST(RecordsTest, ABindingIsStoredAsEveryReleaseReadsIt) {
  EXPECT_EQ(records::serialise_location(binding()), R"({"subscriber_id":7,"contact":"sip:alice@192.0.2.4:5070","user":"alice","host":"192.0.2.4","port":5070,)"
                                                    R"("registered_at":1000,"expires_at":1300,"nat":"N"})");
}

TEST(RecordsTest, ABindingKeepsWhatAnotherNodeNeedsToReachIt) {
  auto location = binding();
  location.node_id = "node-a";
  location.flow_id = "flow-1";
  location.path = "<sip:edge.example.com;lr>";
  location.nat = true;
  location.instance = "<urn:uuid:00000000-0000-1000-8000-000a95a0e128>";
  location.reg_id = 2;
  location.call_id = "call-1";
  location.cseq = 41;
  location.push = true;

  const auto read = records::parse_location(records::serialise_location(location));

  EXPECT_EQ(read.subscriber_id, 7u);
  EXPECT_EQ(read.contact->to_string(), "sip:alice@192.0.2.4:5070");
  EXPECT_EQ(read.registered_at, 1000);
  EXPECT_EQ(read.expires_at, 1300);
  EXPECT_EQ(read.node_id, location.node_id);
  EXPECT_EQ(read.flow_id, location.flow_id);
  EXPECT_EQ(read.path, location.path);
  EXPECT_TRUE(read.nat);
  EXPECT_EQ(read.instance, location.instance);
  EXPECT_EQ(read.reg_id, 2u);
  EXPECT_EQ(read.call_id, location.call_id);
  EXPECT_EQ(read.cseq, 41u);
  EXPECT_TRUE(read.push);
}

TEST(RecordsTest, ASessionIsReadAsItWasWritten) {
  types::Session session;
  session.token_hash = "hash";
  session.username = "admin";
  session.created_at = 10;
  session.expires_at = 20;
  session.last_seen_at = 15;

  const auto read = records::parse_session(records::serialise_session(session));

  EXPECT_EQ(read->token_hash, "hash");
  EXPECT_EQ(read->username, "admin");
  EXPECT_EQ(read->created_at, 10);
  EXPECT_EQ(read->expires_at, 20);
  EXPECT_EQ(read->last_seen_at, 15);
}

// A node that rewrites a user must not strip a role that a newer node granted.
TEST(RecordsTest, AUserKeepsARoleThisVersionDoesNotKnow) {
  auto user = std::make_shared<types::User>();
  user->username = "admin";
  user->roles.push_back("of-a-later-version");

  EXPECT_EQ(records::parse_user(records::serialise_user(user))->roles, user->roles);
}

TEST(RecordsTest, APresenceRecordIsReadAsItWasWritten) {
  types::PresenceRecord record;
  record.kind = types::PresenceRecord::Kind::Publication;
  record.id = "tag-1";
  record.aor = "sip:alice@example.com";
  record.node_id = "node-a";
  record.content_type = "application/pidf+xml";
  record.body = "<presence/>";
  record.expires_at = 500;

  const auto read = records::parse_presence(records::serialise_presence(record));

  ASSERT_TRUE(read);
  EXPECT_EQ(read->kind, record.kind);
  EXPECT_EQ(read->id, record.id);
  EXPECT_EQ(read->aor, record.aor);
  EXPECT_EQ(read->node_id, record.node_id);
  EXPECT_EQ(read->content_type, record.content_type);
  EXPECT_EQ(read->body, record.body);
  EXPECT_EQ(read->expires_at, 500);
}

TEST(RecordsTest, AReofferIsReadAsItWasWritten) {
  athenasip::media::Reoffer entry;
  entry.subscriber = "sip:alice@example.com";
  entry.rejected = athenasip::media::Profile::PlainRtp;
  entry.count = 3;
  entry.last_at = 77;

  const auto read = records::parse_reoffer(records::serialise_reoffer(entry));

  ASSERT_TRUE(read);
  EXPECT_EQ(read->subscriber, entry.subscriber);
  EXPECT_EQ(read->rejected, entry.rejected);
  EXPECT_FALSE(read->took);
  EXPECT_EQ(read->count, 3u);
  EXPECT_EQ(read->last_at, 77);
}

TEST(RecordsTest, WhatCannotBeReadIsRefused) {
  EXPECT_THROW(records::parse_location("{}"), std::runtime_error);
  EXPECT_THROW(records::parse_session("not json"), std::exception);
  EXPECT_FALSE(records::parse_reoffer("not json"));
}
