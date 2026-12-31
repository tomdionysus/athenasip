//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// Conference rooms, their members and the lease with an epoch, as docs/design/conferencing.md ("The node is the
// focus", step 5a) asks of every store. The same cases run against memory and Redis; the Redis ones skip without
// ATHENA_TEST_REDIS_URL.
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>
#include <thread>

#include "../helpers/sync_datastore_helper.h"
#include "../mocks/logger_mock.h"
#include "datastores/memory_datastore.h"
#include "datastores/redis_datastore.h"
#include "types/room.h"
#include "types/url.h"

using namespace athenasip;

namespace {

enum class Driver { Memory, Redis };

std::shared_ptr<SyncDatastore> make_store(Driver driver) {
  auto logger = std::make_shared<MockLogger>();
  if (driver == Driver::Memory) {
    auto store = std::make_shared<SyncDatastore>(std::make_shared<datastores::MemoryDatastore>(logger, std::make_shared<types::URL>("memory://")));
    store->connect();
    return store;
  }

  const char* url = std::getenv("ATHENA_TEST_REDIS_URL");
  if (url == nullptr || *url == '\0') return nullptr;
  auto store = std::make_shared<SyncDatastore>(std::make_shared<datastores::RedisDatastore>(logger, std::make_shared<types::URL>(url)));
  if (!store->connect()) return nullptr;
  return store;
}

// A Redis is shared between runs, so each test names its own realm and leases.
std::string unique(const std::string& stem) {
  static std::atomic<unsigned> counter{0};
  return stem + "-" + std::to_string(std::time(nullptr)) + "-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
}

types::Room room_in(const std::string& realm, const std::string& name) {
  types::Room room;
  room.realm = realm;
  room.name = name;
  room.profile = "default";
  room.node_id = "node-a";
  room.epoch = 1;
  room.created_at = 1767225600;
  return room;
}

types::Member member_of(const types::Room& room, const std::string& id, std::time_t joined_at, std::uint64_t epoch = 1) {
  types::Member member;
  member.realm = room.realm;
  member.room = room.name;
  member.id = id;
  member.dialog.call_id = "call-" + id;
  member.dialog.caller_tag = "from-" + id;
  member.dialog.callee_tag = "focus-" + id;
  member.dialog.state = types::Dialog::State::Confirmed;
  member.display_name = "Participant " + id;
  member.node_id = room.node_id;
  member.epoch = epoch;
  member.joined_at = joined_at;
  return member;
}

class RoomRecordsTest : public ::testing::TestWithParam<Driver> {
 protected:
  void SetUp() override {
    _store = make_store(GetParam());
    if (!_store) GTEST_SKIP() << "no Redis: set ATHENA_TEST_REDIS_URL to run these";
    _realm = unique("rooms.example.com");
  }

  std::shared_ptr<SyncDatastore> _store;
  std::string _realm;
};

}  // namespace

// The first holder holds the lease under epoch 1, and renewing it keeps the epoch.
TEST_P(RoomRecordsTest, TheFirstHolderHoldsUnderEpochOneAndARenewalKeepsIt) {
  const auto name = unique("conference/conf-sales");
  EXPECT_EQ(_store->lease_epoch(name, "node-a", 30), std::optional<std::uint64_t>(1)) << _store->last_error();
  EXPECT_EQ(_store->lease_epoch(name, "node-a", 30), std::optional<std::uint64_t>(1)) << _store->last_error();
}

// A second node is refused while the lease is live, and is not an error.
TEST_P(RoomRecordsTest, AnotherHolderIsRefusedWhileTheLeaseIsLive) {
  const auto name = unique("conference/conf-sales");
  ASSERT_EQ(_store->lease_epoch(name, "node-a", 30), std::optional<std::uint64_t>(1));
  EXPECT_EQ(_store->lease_epoch(name, "node-b", 30), std::nullopt);
  EXPECT_TRUE(_store->last_error().empty()) << _store->last_error();
}

// Every takeover raises the epoch, and a lapse never takes it back: the same holder again after a lapse is a takeover
// too, since another may have held it between.
TEST_P(RoomRecordsTest, EveryTakeoverRaisesTheEpochAndALapseNeverLowersIt) {
  const auto name = unique("conference/conf-sales");
  ASSERT_EQ(_store->lease_epoch(name, "node-a", 1), std::optional<std::uint64_t>(1));

  std::this_thread::sleep_for(std::chrono::milliseconds(2100));
  EXPECT_EQ(_store->lease_epoch(name, "node-b", 1), std::optional<std::uint64_t>(2)) << _store->last_error();

  std::this_thread::sleep_for(std::chrono::milliseconds(2100));
  EXPECT_EQ(_store->lease_epoch(name, "node-b", 30), std::optional<std::uint64_t>(3)) << _store->last_error();
}

// An epoch lease and a plain lease of the same name are not the same record.
TEST_P(RoomRecordsTest, AnEpochLeaseIsNotAPlainLease) {
  const auto name = unique("conference/conf-sales");
  ASSERT_TRUE(_store->lease(name, "node-a", 30));
  EXPECT_EQ(_store->lease_epoch(name, "node-b", 30), std::optional<std::uint64_t>(1)) << _store->last_error();
}

TEST_P(RoomRecordsTest, ARoomNotStoredIsNull) {
  EXPECT_EQ(_store->room_get(_realm, "conf-none"), nullptr);
  EXPECT_TRUE(_store->last_error().empty()) << _store->last_error();
  EXPECT_TRUE(_store->member_list(_realm, "conf-none").empty());
}

// A new room is written at version 0 and stored at 1, with every field read back.
TEST_P(RoomRecordsTest, ANewRoomIsStoredAtVersionOneAndReadsBackWhole) {
  auto room = room_in(_realm, "conf-Sales");
  room.locked = true;
  room.epoch = 4;

  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1)) << _store->last_error();

  const auto read = _store->room_get(_realm, "conf-Sales");
  ASSERT_NE(read, nullptr) << _store->last_error();
  EXPECT_EQ(read->realm, _realm);
  EXPECT_EQ(read->name, "conf-Sales");
  EXPECT_EQ(read->profile, "default");
  EXPECT_TRUE(read->locked);
  EXPECT_EQ(read->node_id, "node-a");
  EXPECT_EQ(read->epoch, 4u);
  EXPECT_EQ(read->version, 1u);
  EXPECT_EQ(read->created_at, 1767225600);

  // RFC 3261 19.1.4: the user part is case-sensitive, so another case is another room.
  EXPECT_EQ(_store->room_get(_realm, "conf-sales"), nullptr);
}

// Two writers read version 1; the first to write wins and the second is told to read again.
TEST_P(RoomRecordsTest, AWriteAtAVersionAnotherWriteHasPassedIsRefused) {
  ASSERT_EQ(_store->room_put(room_in(_realm, "conf-sales")), std::optional<std::uint64_t>(1));
  auto first = *_store->room_get(_realm, "conf-sales");
  auto second = first;

  first.locked = true;
  ASSERT_EQ(_store->room_put(first), std::optional<std::uint64_t>(2)) << _store->last_error();

  second.profile = "other";
  EXPECT_EQ(_store->room_put(second), std::nullopt);
  EXPECT_TRUE(_store->last_error().empty()) << _store->last_error();

  const auto read = _store->room_get(_realm, "conf-sales");
  ASSERT_NE(read, nullptr);
  EXPECT_TRUE(read->locked);
  EXPECT_EQ(read->profile, "default");
  EXPECT_EQ(read->version, 2u);
}

// Version 0 means "not stored": a room of that name already there is not overwritten.
TEST_P(RoomRecordsTest, ARoomAlreadyStoredIsNotCreatedAgain) {
  ASSERT_EQ(_store->room_put(room_in(_realm, "conf-sales")), std::optional<std::uint64_t>(1));
  auto again = room_in(_realm, "conf-sales");
  again.node_id = "node-b";
  EXPECT_EQ(_store->room_put(again), std::nullopt);
  EXPECT_EQ(_store->room_get(_realm, "conf-sales")->node_id, "node-a");
}

TEST_P(RoomRecordsTest, RoomsOfTheSameNameInTwoRealmsAreTwoRooms) {
  const auto other = unique("other.example.com");
  ASSERT_EQ(_store->room_put(room_in(_realm, "conf-sales")), std::optional<std::uint64_t>(1));
  ASSERT_EQ(_store->room_put(room_in(other, "conf-sales")), std::optional<std::uint64_t>(1));

  const auto room = *_store->room_get(_realm, "conf-sales");
  ASSERT_TRUE(_store->member_put(member_of(room, "a", 100))) << _store->last_error();
  EXPECT_EQ(_store->member_list(_realm, "conf-sales").size(), 1u);
  EXPECT_TRUE(_store->member_list(other, "conf-sales").empty());
}

// A member reads back whole, its dialog included, which is what lets another node carry the leg on.
TEST_P(RoomRecordsTest, AMemberReadsBackWithItsDialog) {
  const auto room = room_in(_realm, "conf-sales");
  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1));

  auto member = member_of(room, "a", 100);
  member.muted = true;
  member.dialog.caller_cseq = 7;
  member.dialog.callee_cseq = 3;
  member.dialog.caller_target = std::make_shared<types::SIPUri>("sip:alice@192.0.2.10:5060");
  ASSERT_TRUE(_store->member_put(member)) << _store->last_error();

  const auto members = _store->member_list(_realm, "conf-sales");
  ASSERT_EQ(members.size(), 1u) << _store->last_error();
  const auto& read = members[0];
  EXPECT_EQ(read.id, "a");
  EXPECT_EQ(read.display_name, "Participant a");
  EXPECT_TRUE(read.muted);
  EXPECT_FALSE(read.deaf);
  EXPECT_EQ(read.node_id, "node-a");
  EXPECT_EQ(read.epoch, 1u);
  EXPECT_EQ(read.joined_at, 100);
  EXPECT_EQ(read.dialog.call_id, "call-a");
  EXPECT_EQ(read.dialog.caller_tag, "from-a");
  EXPECT_EQ(read.dialog.callee_tag, "focus-a");
  EXPECT_EQ(read.dialog.caller_cseq, 7u);
  EXPECT_EQ(read.dialog.callee_cseq, 3u);
  ASSERT_NE(read.dialog.caller_target, nullptr);
  EXPECT_EQ(read.dialog.caller_target->to_string(), "sip:alice@192.0.2.10:5060");
}

TEST_P(RoomRecordsTest, AMemberOfARoomNotStoredIsRefused) {
  EXPECT_FALSE(_store->member_put(member_of(room_in(_realm, "conf-none"), "a", 100)));
  EXPECT_FALSE(_store->last_error().empty());
  EXPECT_TRUE(_store->member_list(_realm, "conf-none").empty());
}

// The fence: once the room is held under epoch 3, a write from the holder of epoch 2 changes nothing.
TEST_P(RoomRecordsTest, AMemberWrittenUnderAnEpochBelowTheRoomsIsRefused) {
  auto room = room_in(_realm, "conf-sales");
  room.epoch = 3;
  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1));

  EXPECT_FALSE(_store->member_put(member_of(room, "stale", 100, 2)));
  EXPECT_FALSE(_store->last_error().empty());
  EXPECT_TRUE(_store->member_put(member_of(room, "current", 100, 3))) << _store->last_error();

  const auto members = _store->member_list(_realm, "conf-sales");
  ASSERT_EQ(members.size(), 1u);
  EXPECT_EQ(members[0].id, "current");
}

// Members come in the order they joined, and a member written again keeps its place.
TEST_P(RoomRecordsTest, MembersListInTheOrderTheyJoined) {
  const auto room = room_in(_realm, "conf-sales");
  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1));
  ASSERT_TRUE(_store->member_put(member_of(room, "z", 100)));
  ASSERT_TRUE(_store->member_put(member_of(room, "b", 300)));
  ASSERT_TRUE(_store->member_put(member_of(room, "m", 200)));

  auto again = member_of(room, "z", 100);
  again.muted = true;
  ASSERT_TRUE(_store->member_put(again));

  const auto members = _store->member_list(_realm, "conf-sales");
  ASSERT_EQ(members.size(), 3u);
  EXPECT_EQ(members[0].id, "z");
  EXPECT_TRUE(members[0].muted);
  EXPECT_EQ(members[1].id, "m");
  EXPECT_EQ(members[2].id, "b");
}

TEST_P(RoomRecordsTest, DeletingAMemberRemovesThatMemberAlone) {
  const auto room = room_in(_realm, "conf-sales");
  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1));
  ASSERT_TRUE(_store->member_put(member_of(room, "a", 100)));
  ASSERT_TRUE(_store->member_put(member_of(room, "b", 200)));

  EXPECT_TRUE(_store->member_delete(_realm, "conf-sales", "a")) << _store->last_error();
  EXPECT_TRUE(_store->member_delete(_realm, "conf-sales", "never-there")) << _store->last_error();

  const auto members = _store->member_list(_realm, "conf-sales");
  ASSERT_EQ(members.size(), 1u);
  EXPECT_EQ(members[0].id, "b");
}

// A room deleted takes its members, so a room made again under the name starts empty.
TEST_P(RoomRecordsTest, DeletingARoomTakesItsMembers) {
  const auto room = room_in(_realm, "conf-sales");
  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1));
  ASSERT_TRUE(_store->member_put(member_of(room, "a", 100)));

  EXPECT_TRUE(_store->room_delete(_realm, "conf-sales")) << _store->last_error();
  EXPECT_EQ(_store->room_get(_realm, "conf-sales"), nullptr);
  EXPECT_TRUE(_store->member_list(_realm, "conf-sales").empty());

  ASSERT_EQ(_store->room_put(room), std::optional<std::uint64_t>(1)) << _store->last_error();
  EXPECT_TRUE(_store->member_list(_realm, "conf-sales").empty());
}

INSTANTIATE_TEST_SUITE_P(Drivers, RoomRecordsTest, ::testing::Values(Driver::Memory, Driver::Redis),
                         [](const ::testing::TestParamInfo<Driver>& info) { return info.param == Driver::Memory ? "Memory" : "Redis"; });
