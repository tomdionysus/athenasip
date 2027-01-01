//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//

#include "focus.h"

#include <gtest/gtest.h>

#include <boost/json.hpp>
#include <memory>
#include <string>
#include <vector>

#include "helpers/proxy_fixture_helper.h"
#include "policy/lua_policy.h"

// Step 5c (docs/design/conferencing.md, "The node is the focus"): the node answers a room itself, as an RFC 4579
// focus, with the media in the engine. Written from RFC 4579, RFC 3261 12 to 15 and RFC 6026, with injected time.

using namespace athenasip;

namespace {

const std::string kOffer = "v=0\r\no=alice 1 1 IN IP4 192.0.2.10\r\ns=-\r\nc=IN IP4 192.0.2.10\r\nt=0 0\r\nm=audio 49170 RTP/AVP 0\r\n";
const std::string kAnswer = "v=0\r\no=focus 1 1 IN IP4 192.0.2.1\r\ns=-\r\nc=IN IP4 192.0.2.1\r\nt=0 0\r\nm=audio 40000 RTP/AVP 0\r\n";
const std::string kUpdated = "v=0\r\no=focus 1 2 IN IP4 192.0.2.1\r\ns=-\r\nc=IN IP4 192.0.2.1\r\nt=0 0\r\nm=audio 40002 RTP/AVP 0\r\n";

// An engine that serves rooms, and says what it was asked.
class RoomEngine : public media::MediaEngine {
 public:
  std::string name() const override { return "rooms"; }
  std::string version() const override { return "0.0.1"; }

  void connect(plugins::Executor on, plugins::StatusHandler handler) override { _complete(std::move(on), std::move(handler), plugins::Status::success()); }
  void close() override {}
  bool is_connected() const override { return true; }

  media::Capabilities capabilities() const override {
    media::Capabilities capabilities;
    capabilities.conference = true;
    return capabilities;
  }

  void offer(plugins::Executor on, std::shared_ptr<Call>, std::string sdp, media::Flags, MediaHandler handler) override {
    _complete(std::move(on), std::move(handler), media::Result::success(std::move(sdp)));
  }
  void answer(plugins::Executor on, std::shared_ptr<Call>, std::string sdp, media::Flags, MediaHandler handler) override {
    _complete(std::move(on), std::move(handler), media::Result::success(std::move(sdp)));
  }
  void release(plugins::Executor on, std::shared_ptr<Call>, plugins::StatusHandler handler) override {
    _complete(std::move(on), std::move(handler), plugins::Status::success());
  }
  void query(plugins::Executor on, std::shared_ptr<Call>, plugins::Handler<std::string> handler) override {
    _complete(std::move(on), std::move(handler), plugins::Result<std::string>::success("{}"));
  }

  void room_open(plugins::Executor on, std::string room, std::uint64_t epoch, plugins::StatusHandler handler) override {
    asked.push_back("open " + room + " " + std::to_string(epoch));
    _complete(std::move(on), std::move(handler), plugins::Status::success());
  }
  void member_add(plugins::Executor on, std::string room, std::string member, std::string sdp, media::Flags, MediaHandler handler) override {
    asked.push_back("add " + room);
    if (refuse) return _complete(std::move(on), std::move(handler), media::Result::failure("no codec in common"));
    offers.push_back(sdp);
    members.push_back(member);
    _complete(std::move(on), std::move(handler), media::Result::success(kAnswer));
  }
  void member_update(plugins::Executor on, std::string room, std::string member, std::string sdp, media::Flags, MediaHandler handler) override {
    asked.push_back("update " + room);
    (void)member;
    offers.push_back(sdp);
    _complete(std::move(on), std::move(handler), media::Result::success(kUpdated));
  }
  void member_remove(plugins::Executor on, std::string room, std::string member, plugins::StatusHandler handler) override {
    asked.push_back("remove " + room);
    (void)member;
    _complete(std::move(on), std::move(handler), plugins::Status::success());
  }
  void room_close(plugins::Executor on, std::string room, plugins::StatusHandler handler) override {
    asked.push_back("close " + room);
    _complete(std::move(on), std::move(handler), plugins::Status::success());
  }

  // Written on the strand and read there.
  std::vector<std::string> asked;
  std::vector<std::string> offers;
  std::vector<std::string> members;
  bool refuse = false;
};

std::string cseq_method(const std::shared_ptr<SIPMessage>& message) {
  if (!message->header->contains("CSeq")) return "";
  const auto value = message->header->headers_map["CSeq"][0]->to_string();
  return value.substr(value.find(' ') + 1);
}

std::string field(const std::shared_ptr<SIPMessage>& message, const std::string& name) {
  return message && message->header->contains(name) ? message->header->headers_map[name][0]->to_string() : std::string();
}

}  // namespace

struct FocusFixture : ProxyFixture {
  std::shared_ptr<RoomEngine> engine = std::make_shared<RoomEngine>();
  std::shared_ptr<Focus> focus;

  FocusFixture() {
    // Rooms are athenasip.standard's (decision 2), so these run under lua:// whatever the suite's policy.
    core->policy_register(std::make_shared<policy::LuaPolicy>(logger, nullptr));

    auto realm = store->realm_get_by_name("example.com");
    realm->attributes = boost::json::parse(R"({"conference": {"prefix": "conf-"}})").as_object();
    store->realm_update(realm);

    core->media_register(engine);

    // Wired as the composition root wires it.
    Focus::Settings settings;
    settings.node_id = config->sip_node_id;
    settings.timers = transactions::Timers::from_config(*config);

    std::weak_ptr<Core> weak = core;
    focus = std::make_shared<Focus>(
        logger, core->strand(), datastore, engine, timers, []() { return std::time(nullptr); }, settings,
        [weak](std::shared_ptr<SIPMessage> request, transactions::TransactionBase::SendFn on_final) {
          if (auto node = weak.lock()) node->local_request(std::move(request), std::move(on_final));
        },
        [weak](const Channel& facing, bool secure) -> std::shared_ptr<headers::SIPIdentityHeader> {
          auto node = weak.lock();
          return node ? node->route_to_this_node(facing, secure) : nullptr;
        });
    core->focus_register(focus);
  }

  ~FocusFixture() {
    on_strand([this]() { focus->stop(); });
  }

  std::string join(const std::string& from = "alice", const std::string& call_id = "call-room", const std::string& room = "sip:conf-1@example.com",
                   const std::string& source = "192.0.2.10") {
    std::string raw = "INVITE " + room + " SIP/2.0\r\n";
    raw += "Via: SIP/2.0/UDP " + source + ":5060;branch=z9hG4bK-join-" + call_id + "\r\n";
    raw += "From: <sip:" + from + "@example.com>;tag=" + from + "\r\n";
    raw += "To: <" + room + ">\r\n";
    raw += "Call-ID: " + call_id + "\r\n";
    raw += "CSeq: 1 INVITE\r\n";
    raw += "Contact: <sip:" + from + "@" + source + ":5060>\r\n";
    raw += "Max-Forwards: 70\r\n";
    raw += "Content-Type: application/sdp\r\n";
    raw += "\r\n" + kOffer;
    return raw;
  }

  // The focus's 2xx to the INVITE of a leg: the last one written, since it is sent again until acknowledged.
  static std::shared_ptr<SIPMessage> answer_on(const std::shared_ptr<MockConnection>& connection, const std::string& method = "INVITE") {
    std::shared_ptr<SIPMessage> found;
    for (const auto& response : responses_with(connection, 200)) {
      if (cseq_method(response) == method) found = response;
    }
    return found;
  }

  static std::size_t answers_on(const std::shared_ptr<MockConnection>& connection, const std::string& method = "INVITE") {
    std::size_t count = 0;
    for (const auto& response : responses_with(connection, 200)) {
      if (cseq_method(response) == method) ++count;
    }
    return count;
  }

  // A request inside the leg the 2xx set up, as the participant sends it (RFC 3261 12.2.1.1): to the focus's Contact,
  // by the route set the Record-Route gave, reversed for the caller (12.1.2).
  static std::string in_leg(const std::shared_ptr<SIPMessage>& answer, const std::string& method, std::uint64_t cseq, const std::string& body = "",
                            const std::string& from = "alice", const std::string& call_id = "call-room", const std::string& source = "192.0.2.10") {
    auto contact = answer->header->headers_map["Contact"][0]->as<headers::SIPIdentityHeader>();
    std::string raw = method + " " + contact->value->uri->to_string() + " SIP/2.0\r\n";
    raw += "Via: SIP/2.0/UDP " + source + ":5060;branch=z9hG4bK-" + method + "-" + std::to_string(cseq) + "-" + call_id + "\r\n";
    auto routes = answer->header->contains("Record-Route") ? answer->header->headers_map["Record-Route"] : std::vector<std::shared_ptr<headers::Header>>{};
    for (auto route = routes.rbegin(); route != routes.rend(); ++route) raw += "Route: " + (*route)->to_string() + "\r\n";
    raw += "From: <sip:" + from + "@example.com>;tag=" + from + "\r\n";
    raw += "To: " + field(answer, "To") + "\r\n";
    raw += "Call-ID: " + call_id + "\r\n";
    raw += "CSeq: " + std::to_string(cseq) + " " + method + "\r\n";
    raw += "Max-Forwards: 70\r\n";
    if (!body.empty()) raw += "Content-Type: application/sdp\r\n";
    raw += "\r\n" + body;
    return raw;
  }

  std::vector<std::string> asked() {
    return on_strand([this]() { return engine->asked; });
  }

  void advance_by_steps(std::chrono::milliseconds total, std::chrono::milliseconds step = std::chrono::milliseconds(500)) {
    for (auto passed = std::chrono::milliseconds(0); passed < total; passed += step) {
      advance(step);
      settle();
    }
  }
};

// RFC 4579 4.1 and 5.2: the focus answers the INVITE with the room's media, and its Contact carries isfocus (RFC 3840).
TEST(FocusTest, AnInviteToARoomIsAnsweredByTheFocusWithTheEnginesSdpAndIsfocus) {
  FocusFixture node;
  node.receive(node.caller, node.join());

  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr) << "the room answered nothing";
  EXPECT_EQ(answer->body, kAnswer);
  EXPECT_NE(field(answer, "Content-Type").find("application/sdp"), std::string::npos);

  auto to = answer->header->headers_map["To"][0]->as<headers::SIPIdentityHeader>();
  ASSERT_NE(to, nullptr);
  EXPECT_TRUE(to->value->tags.contains("tag"));

  auto contact = answer->header->headers_map["Contact"][0]->as<headers::SIPIdentityHeader>();
  ASSERT_NE(contact, nullptr);
  EXPECT_TRUE(contact->value->tags.contains("isfocus") || field(answer, "Contact").find(";isfocus") != std::string::npos) << field(answer, "Contact");
  EXPECT_EQ(contact->value->uri->user, "conf-1");
  EXPECT_EQ(contact->value->uri->host, "example.com");
  EXPECT_TRUE(contact->value->uri->has_parameter(Focus::kFocusParameter));

  // The engine saw the offer, in a room opened under the lease's first epoch.
  const auto asked = node.asked();
  ASSERT_GE(asked.size(), 2u);
  EXPECT_EQ(asked[0], "open conf-1@example.com 1");
  EXPECT_EQ(asked[1], "add conf-1@example.com");
  EXPECT_EQ(node.on_strand([&]() { return node.engine->offers.front(); }), kOffer);
}

// The room and its member are in the datastore, not the process (docs/design/conferencing.md).
TEST(FocusTest, TheRoomAndTheMemberAreStoredWithThisNodeAndTheEpoch) {
  FocusFixture node;
  node.receive(node.caller, node.join());

  auto room = node.store->room_get("example.com", "conf-1");
  ASSERT_NE(room, nullptr);
  EXPECT_EQ(room->node_id, "test-node");
  EXPECT_EQ(room->epoch, 1u);

  auto members = node.store->member_list("example.com", "conf-1");
  ASSERT_EQ(members.size(), 1u);
  EXPECT_EQ(members[0].dialog.call_id, "call-room");
  EXPECT_EQ(members[0].dialog.caller_tag, "alice");
  EXPECT_FALSE(members[0].dialog.callee_tag.empty());
  EXPECT_EQ(members[0].id, members[0].dialog.id());
  EXPECT_EQ(members[0].node_id, "test-node");
  EXPECT_EQ(members[0].epoch, 1u);
}

// RFC 3261 12.1.1 and 16.6 step 4: the focus's answer puts this node on the leg's route set, with the flow token of the
// caller's flow (RFC 5626 5.1), so the leg's requests come back here and the focus's reach a caller behind NAT.
TEST(FocusTest, TheAnswerRecordRoutesThisNodeWithTheCallersFlow) {
  FocusFixture node;
  node.receive(node.caller, node.join());

  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr);
  ASSERT_TRUE(answer->header->contains("Record-Route"));

  auto top = answer->header->headers_map["Record-Route"][0]->as<headers::SIPIdentityHeader>();
  ASSERT_NE(top, nullptr);
  EXPECT_TRUE(top->value->uri->has_parameter("lr"));
  EXPECT_EQ(top->value->uri->user, node.caller->flow_token());
}

// RFC 3261 13.3.1.4 and RFC 6026 7.1: the 2xx is sent again at T1, doubling to T2, until its ACK comes.
TEST(FocusTest, TheAnswerIsSentAgainAtT1DoublingUntilItsAck) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  ASSERT_EQ(FocusFixture::answers_on(node.caller_connection), 1u);

  node.advance(std::chrono::milliseconds(500));
  node.settle();
  EXPECT_EQ(FocusFixture::answers_on(node.caller_connection), 2u) << "not sent again at T1";

  node.advance(std::chrono::milliseconds(999));
  node.settle();
  EXPECT_EQ(FocusFixture::answers_on(node.caller_connection), 2u) << "the interval did not double";

  node.advance(std::chrono::milliseconds(1));
  node.settle();
  EXPECT_EQ(FocusFixture::answers_on(node.caller_connection), 3u);

  auto answer = FocusFixture::answer_on(node.caller_connection);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));

  node.advance_by_steps(std::chrono::seconds(10));
  EXPECT_EQ(FocusFixture::answers_on(node.caller_connection), 3u) << "sent again after its ACK";
}

// RFC 3261 13.3.1.4: no ACK by 64*T1, and the focus ends the leg with a BYE; the room goes with its last member.
TEST(FocusTest, WithoutAnAckTheFocusHangsUpAfter64T1) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  ASSERT_NE(FocusFixture::answer_on(node.caller_connection), nullptr);

  node.advance_by_steps(std::chrono::milliseconds(32000));

  auto bye = FocusFixture::request_with(node.caller_connection, "BYE");
  ASSERT_NE(bye, nullptr) << "no BYE reached the caller";
  EXPECT_EQ(bye->header->request_uri->to_string(), "sip:alice@192.0.2.10:5060");
  EXPECT_NE(field(bye, "From").find("conf-1"), std::string::npos);

  EXPECT_TRUE(node.store->member_list("example.com", "conf-1").empty());
  EXPECT_EQ(node.store->room_get("example.com", "conf-1"), nullptr);
}

// RFC 3261 15.1.2 and RFC 4579 5.6: a BYE ends the participant's leg; the room closes with its last.
TEST(FocusTest, AByeEndsTheLegAndTheLastClosesTheRoom) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));

  node.receive(node.caller, FocusFixture::in_leg(answer, "BYE", 2));
  EXPECT_NE(FocusFixture::answer_on(node.caller_connection, "BYE"), nullptr) << "the BYE was not answered 200";

  const auto asked = node.asked();
  EXPECT_NE(std::find(asked.begin(), asked.end(), "remove conf-1@example.com"), asked.end());
  EXPECT_NE(std::find(asked.begin(), asked.end(), "close conf-1@example.com"), asked.end());
  EXPECT_EQ(node.store->room_get("example.com", "conf-1"), nullptr);
}

// A second caller joins the room already open; the first leaving does not close it.
TEST(FocusTest, ASecondCallerJoinsTheOpenRoomAndTheFirstLeavingKeepsIt) {
  FocusFixture node;
  node.bind_bob();

  node.receive(node.caller, node.join());
  node.receive(node.callee, node.join("bob", "call-room-bob", "sip:conf-1@example.com", "192.0.2.20"));
  ASSERT_NE(FocusFixture::answer_on(node.callee_connection), nullptr) << "the second caller was not answered";

  auto asked = node.asked();
  EXPECT_EQ(std::count(asked.begin(), asked.end(), "open conf-1@example.com 1"), 1) << "the room was opened twice";
  EXPECT_EQ(std::count(asked.begin(), asked.end(), "add conf-1@example.com"), 2);
  EXPECT_EQ(node.store->member_list("example.com", "conf-1").size(), 2u);

  auto answer = FocusFixture::answer_on(node.caller_connection);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));
  node.receive(node.caller, FocusFixture::in_leg(answer, "BYE", 2));

  asked = node.asked();
  EXPECT_EQ(std::count(asked.begin(), asked.end(), "close conf-1@example.com"), 0) << "the room closed with a member in it";
  EXPECT_NE(node.store->room_get("example.com", "conf-1"), nullptr);
  EXPECT_EQ(node.store->member_list("example.com", "conf-1").size(), 1u);
}

// RFC 3261 14.2: a re-INVITE's offer is answered from the engine.
TEST(FocusTest, AReInviteIsAnsweredFromTheEngine) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));

  node.receive(node.caller, FocusFixture::in_leg(answer, "INVITE", 2, kOffer));

  std::shared_ptr<SIPMessage> second;
  for (const auto& response : FocusFixture::responses_with(node.caller_connection, 200)) {
    if (field(response, "CSeq").rfind("2 ", 0) == 0) second = response;
  }
  ASSERT_NE(second, nullptr) << "the re-INVITE was not answered 200";
  EXPECT_EQ(second->body, kUpdated);
  EXPECT_EQ(field(second, "To"), field(answer, "To")) << "the leg's tag changed";

  const auto asked = node.asked();
  EXPECT_NE(std::find(asked.begin(), asked.end(), "update conf-1@example.com"), asked.end());
}

// RFC 3311 5.2: an UPDATE's offer is answered in its 200.
TEST(FocusTest, AnUpdateIsAnsweredFromTheEngine) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));

  node.receive(node.caller, FocusFixture::in_leg(answer, "UPDATE", 2, kOffer));

  auto updated = FocusFixture::answer_on(node.caller_connection, "UPDATE");
  ASSERT_NE(updated, nullptr);
  EXPECT_EQ(updated->body, kUpdated);
}

// RFC 3261 11.2: OPTIONS inside the leg is answered, with the room's Allow.
TEST(FocusTest, OptionsInsideTheLegIsAnsweredWithTheRoomsAllow) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));

  node.receive(node.caller, FocusFixture::in_leg(answer, "OPTIONS", 2));

  auto options = FocusFixture::answer_on(node.caller_connection, "OPTIONS");
  ASSERT_NE(options, nullptr);
  std::string allow;
  for (const auto& value : options->header->headers_map["Allow"]) allow += (allow.empty() ? "" : ", ") + value->to_string();
  EXPECT_EQ(allow, Focus::allowed());
}

// RFC 3261 15.1.2: a BYE for no leg the focus holds is 481.
TEST(FocusTest, AByeForNoLegIs481) {
  FocusFixture node;

  std::string raw = "BYE sip:conf-1@example.com;athena-focus SIP/2.0\r\n";
  raw += "Via: SIP/2.0/UDP 192.0.2.10:5060;branch=z9hG4bK-stray\r\n";
  raw += "From: <sip:alice@example.com>;tag=alice\r\n";
  raw += "To: <sip:conf-1@example.com>;tag=nobody\r\n";
  raw += "Call-ID: call-stray\r\n";
  raw += "CSeq: 2 BYE\r\n";
  raw += "Max-Forwards: 70\r\n\r\n";
  node.receive(node.caller, raw);

  EXPECT_NE(FocusFixture::response_with(node.caller_connection, 481), nullptr);
}

// RFC 3261 12.2.2: a request below the leg's remote sequence number is out of order, 500, and changes nothing.
TEST(FocusTest, ARequestOutOfOrderIs500AndTheLegStays) {
  FocusFixture node;
  node.receive(node.caller, node.join());
  auto answer = FocusFixture::answer_on(node.caller_connection);
  ASSERT_NE(answer, nullptr);
  node.receive(node.caller, FocusFixture::in_leg(answer, "ACK", 1));

  node.receive(node.caller, FocusFixture::in_leg(answer, "BYE", 0));

  EXPECT_NE(FocusFixture::response_with(node.caller_connection, 500), nullptr);
  EXPECT_EQ(node.store->member_list("example.com", "conf-1").size(), 1u);
}

// RFC 3261 13.3.1.3: an offer the room cannot take is 488, and opens no room that stays.
TEST(FocusTest, AnOfferTheEngineRefusesIs488AndLeavesNoRoom) {
  FocusFixture node;
  node.on_strand([&]() { node.engine->refuse = true; });

  node.receive(node.caller, node.join());

  EXPECT_NE(FocusFixture::response_with(node.caller_connection, 488), nullptr);
  EXPECT_EQ(FocusFixture::answer_on(node.caller_connection), nullptr);
  EXPECT_EQ(node.store->room_get("example.com", "conf-1"), nullptr);
}

// A room whose lease another node holds is that node's (step 7 forwards to it); until then it is not opened here.
TEST(FocusTest, ARoomAnotherNodeHoldsIsNotOpenedHere) {
  FocusFixture node;
  ASSERT_TRUE(node.store->lease_epoch("conference/conf-1@example.com", "other-node", 30).has_value());

  node.receive(node.caller, node.join());

  EXPECT_NE(FocusFixture::response_with(node.caller_connection, 480), nullptr);
  EXPECT_TRUE(node.asked().empty());
}
