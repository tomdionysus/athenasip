//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "events/topics.h"
#include "helpers/proxy_fixture_helper.h"
#include "node_directory.h"
#include "types/location.h"

using namespace athenasip;

namespace {

const std::string kInstance = "<urn:uuid:00000000-0000-1000-8000-000A95A0E128>";

// RFC 3841 9.2: how one node names that client to another.
const std::string kAccept = "*;+sip.instance=\"" + kInstance + "\";require;explicit";
const std::string kReject = "*;+sip.instance=\"" + kInstance + "\"";

// Two nodes and one datastore, seen from node "test-node". Bindings are shared and flows are not: a
// node that reads a binding whose flow another node holds forwards to that node, which delivers.
struct ClusterFixture : ProxyFixture {
  std::shared_ptr<MockConnection> peer_connection;
  std::shared_ptr<Channel> peer;

  // Bob's second device, an ordinary binding.
  std::shared_ptr<MockConnection> desk_connection;
  std::shared_ptr<Channel> desk;

  ClusterFixture() {
    // node-b's status as published on the bus, and the mutual-TLS flow to it.
    hear("node-b", "ok", "198.51.100.80");
    peer = make_channel("198.51.100.80", &peer_connection, "tls", 5062);
    peer_connection->peer = "node-b";
  }

  void hear(const std::string& node, const std::string& state, const std::string& address) {
    const auto report = R"({"status":")" + state + R"(","node":")" + node + R"(","version":"1.0.0","at":"2026-10-03T10:00:00Z","transports":[],)" +
                        R"("cluster":{"address":")" + address + R"(","port":5062}})";
    on_strand([this, node, report]() { core->nodes()->observe(events::topics::node_status(node), report); });
  }

  // Bob registered over a WebSocket another node holds: an unresolvable Contact and a flow with no
  // channel here.
  void bind_bob_on(const std::string& node, const std::string& flow = "wss://203.0.113.9:50000",
                   const std::string& contact = "sip:k3j2@n7.invalid;transport=ws") {
    types::Location binding;
    binding.contact = std::make_shared<types::SIPUri>(contact);
    binding.flow_id = flow;
    binding.node_id = node;
    ASSERT_TRUE(store->subscriber_register(bob, binding, 3600));
  }

  // One of Bob's RFC 5626 outbound flows, held by another node.
  void bind_outbound_on(const std::string& node, const std::string& instance, std::uint32_t reg_id, const std::string& flow = "wss://203.0.113.9:50000",
                        const std::string& contact = "sip:k3j2@n7.invalid;transport=ws") {
    types::Location binding;
    binding.contact = std::make_shared<types::SIPUri>(contact);
    binding.flow_id = flow;
    binding.node_id = node;
    binding.instance = instance;
    binding.reg_id = reg_id;
    ASSERT_TRUE(store->subscriber_register(bob, binding, 3600));
  }

  // One client with a flow here, on `callee`, and another on node-b.
  void bind_one_client_on_both() {
    register_outbound(bob, std::make_shared<types::SIPUri>("sip:bob@192.0.2.20:40001;transport=tcp"), callee, kInstance, 1);
    bind_outbound_on("node-b", kInstance, 2);
  }

  // The client with an outbound flow on `callee`, over TCP because a forgotten UDP flow can still be sent down, and a
  // desk phone, both on this node.
  void bind_client_and_desk_phone() {
    callee = make_channel("192.0.2.20", &callee_connection, "tcp", 40001);
    register_outbound(bob, std::make_shared<types::SIPUri>("sip:bob@192.0.2.20:40001;transport=tcp"), callee, kInstance, 1);
    desk = make_channel("192.0.2.30", &desk_connection);
    register_binding(bob, std::make_shared<types::SIPUri>("sip:bob@192.0.2.30:5060"), desk, 3600);
  }

  std::size_t invites_to_desk() { return requests_with(desk_connection, "INVITE").size(); }

  std::string invite_with(const std::string& header) {
    auto raw = invite();
    raw.insert(raw.find("\r\n") + 2, header + "\r\n");
    return raw;
  }

  static std::vector<std::string> values(const std::shared_ptr<SIPMessage>& message, const std::string& field) {
    std::vector<std::string> found;
    if (!message->header->contains(field)) return found;
    for (const auto& value : message->header->headers_map[field]) found.push_back(value->to_string());
    return found;
  }

  std::size_t invites_here() { return requests_with(callee_connection, "INVITE").size(); }
  std::size_t invites_to_peer() { return requests_with(peer_connection, "INVITE").size(); }

  // Answers the flow the call was tried down first.
  void answer_first(int code, const std::string& reason) {
    const bool here = invites_here() == 1;
    const auto raw = response_to_latest_on(here ? callee_connection : peer_connection, code, reason);
    receive(here ? callee : peer, raw);
  }

  // A final response to the INVITE most recently written to that connection.
  static std::string response_to_latest_on(const std::shared_ptr<MockConnection>& connection, int code, const std::string& reason) {
    const auto forwarded = requests_with(connection, "INVITE");
    if (forwarded.empty()) return "";

    std::string raw = "SIP/2.0 " + std::to_string(code) + " " + reason + "\r\n";
    for (const auto& via : forwarded.back()->header->headers_map["Via"]) raw += "Via: " + via->to_string() + "\r\n";
    raw += "From: <sip:alice@example.com>;tag=alice\r\n";
    raw += "To: <sip:bob@example.com>;tag=bob\r\n";
    raw += "Call-ID: call-proxy\r\n";
    raw += "CSeq: 1 INVITE\r\n";
    raw += "\r\n";
    return raw;
  }
};

}  // namespace

// A call for a flow held elsewhere is forwarded to the holding node, still addressed to Bob.
TEST(ProxyClusterForwardingTest, ACallForAFlowHeldElsewhereGoesToTheNodeThatHoldsIt) {
  ClusterFixture f;
  f.bind_bob_on("node-b");

  f.receive(f.caller, f.invite());

  const auto forwarded = ProxyFixture::requests_with(f.peer_connection, "INVITE");
  ASSERT_EQ(forwarded.size(), 1u);
  EXPECT_EQ(forwarded[0]->header->request_uri->to_string(), "sip:bob@example.com");
  EXPECT_EQ(ProxyFixture::request_with(f.callee_connection, "INVITE"), nullptr);
}

// A peer is sent one request however many of the subscriber's flows it holds; the peer forks to them.
TEST(ProxyClusterForwardingTest, ANodeHoldingTwoFlowsIsSentOneRequest) {
  ClusterFixture f;
  f.bind_bob_on("node-b", "wss://203.0.113.9:50000", "sip:one@n7.invalid;transport=ws");
  f.bind_bob_on("node-b", "wss://203.0.113.9:50001", "sip:two@n7.invalid;transport=ws");

  f.receive(f.caller, f.invite());

  EXPECT_EQ(ProxyFixture::requests_with(f.peer_connection, "INVITE").size(), 1u);
}

// With one device registered here and one on node-b, the local flow and the peer are both tried.
TEST(ProxyClusterForwardingTest, LocalFlowsAndAPeersAreBothTried) {
  ClusterFixture f;
  f.bind_bob();
  f.bind_bob_on("node-b");

  f.receive(f.caller, f.invite());
  ASSERT_TRUE(ProxyFixture::request_with(f.callee_connection, "INVITE") != nullptr || ProxyFixture::request_with(f.peer_connection, "INVITE") != nullptr);

  // The fork is serial: the second target is tried once the first has refused.
  auto first_local = ProxyFixture::request_with(f.callee_connection, "INVITE") != nullptr;
  f.receive(first_local ? f.callee : f.peer, ClusterFixture::response_to_latest_on(first_local ? f.callee_connection : f.peer_connection, 486, "Busy Here"));

  EXPECT_NE(ProxyFixture::request_with(f.callee_connection, "INVITE"), nullptr);
  EXPECT_NE(ProxyFixture::request_with(f.peer_connection, "INVITE"), nullptr);
}

// A request from a peer is delivered to this node's own flows only. Forwarding it on would ring
// other devices twice or loop.
TEST(ProxyClusterForwardingTest, ARequestFromAPeerIsDeliveredLocallyAndNeverForwardedOn) {
  ClusterFixture f;
  f.hear("node-c", "ok", "198.51.100.81");
  std::shared_ptr<MockConnection> other_connection;
  auto other = f.make_channel("198.51.100.81", &other_connection, "tls", 5062);
  other_connection->peer = "node-c";

  f.bind_bob();
  f.bind_bob_on("node-c");

  f.receive(f.peer, f.invite());

  EXPECT_NE(ProxyFixture::request_with(f.callee_connection, "INVITE"), nullptr);
  EXPECT_EQ(ProxyFixture::request_with(other_connection, "INVITE"), nullptr);
  EXPECT_EQ(ProxyFixture::request_with(f.peer_connection, "INVITE"), nullptr);
}

// Nothing is forwarded to a node that is down, stale or unknown: its flows went with it.
TEST(ProxyClusterForwardingTest, NothingIsForwardedToANodeThatIsNotUp) {
  ClusterFixture f;
  f.hear("node-b", "down", "198.51.100.80");
  f.bind_bob_on("node-b");

  f.receive(f.caller, f.invite());

  EXPECT_EQ(ProxyFixture::request_with(f.peer_connection, "INVITE"), nullptr);
}

// RFC 3581: the response from a peer carries, on this node's Via, where the peer saw the request come from; a
// public address there is where this node is.
TEST(ProxyClusterForwardingTest, WhereAPeerSawThisNodeIsAFinding) {
  ClusterFixture f;
  f.bind_bob_on("node-b");
  f.receive(f.caller, f.invite());

  auto response = ClusterFixture::response_to_latest_on(f.peer_connection, 486, "Busy Here");
  ASSERT_FALSE(response.empty());
  const auto at = response.find(";branch=");
  response.insert(at, ";received=203.0.113.50");
  f.receive(f.peer, response);

  const auto found = f.on_strand([&f]() { return f.core->address_discovery()->finding(); });
  ASSERT_TRUE(found.has_value());
  EXPECT_EQ(found->address, "203.0.113.50");
}

// A node that has found no peer reaches its inter-node listener is not forwarded to, as if it were down.
TEST(ProxyClusterForwardingTest, NothingIsForwardedToANodeNoPeerCanReach) {
  ClusterFixture f;
  const auto report = R"({"status":"ok","node":"node-b","version":"1.0.0","at":"2026-10-03T10:00:00Z","transports":[],)"
                      R"("cluster":{"address":"198.51.100.80","port":5062,"reachable":false}})";
  f.on_strand([&f, report]() { f.core->nodes()->observe(events::topics::node_status("node-b"), report); });
  f.bind_bob_on("node-b");

  f.receive(f.caller, f.invite());

  EXPECT_EQ(ProxyFixture::request_with(f.peer_connection, "INVITE"), nullptr);
}

// The Record-Route towards a peer names this node's inter-node listener, where the peer can reach
// it for the ACK and BYE, not the ephemeral source of the outbound connection.
TEST(ProxyClusterForwardingTest, TheRecordRouteTowardsAPeerNamesTheInterNodeListener) {
  ClusterFixture f;
  f.on_strand([&f]() {
    f.config->peers_enable = true;
    f.config->peers_advertise = "10.0.0.1";
    f.config->peers_port = 5062;
  });
  f.bind_bob_on("node-b");

  f.receive(f.caller, f.invite());

  const auto forwarded = ProxyFixture::request_with(f.peer_connection, "INVITE");
  ASSERT_NE(forwarded, nullptr);
  ASSERT_TRUE(forwarded->header->contains("Record-Route"));

  const auto facing_peer = forwarded->header->headers_map["Record-Route"][0]->to_string();
  EXPECT_NE(facing_peer.find("@10.0.0.1:5062"), std::string::npos) << facing_peer;
  EXPECT_NE(facing_peer.find("transport=tls"), std::string::npos) << facing_peer;
}

// Only the node the caller reached writes the call record; a node a peer forwarded to records nothing.
TEST(ProxyClusterForwardingTest, ACallAPeerForwardedIsNotRecordedHere) {
  ClusterFixture f;
  f.bind_bob();

  f.receive(f.peer, f.invite());
  ASSERT_NE(ProxyFixture::request_with(f.callee_connection, "INVITE"), nullptr);
  f.receive(f.callee, ClusterFixture::response_to_latest_on(f.callee_connection, 180, "Ringing"));

  EXPECT_NE(f.call(), nullptr) << "the node still carries the call";
  EXPECT_TRUE(f.store->call_list().empty());
}

// The call record names the node that held the callee.
TEST(ProxyClusterForwardingTest, TheRecordNamesTheNodeThatHeldTheCallee) {
  ClusterFixture f;
  f.bind_bob_on("node-b");

  f.receive(f.caller, f.invite());
  f.receive(f.peer, ClusterFixture::response_to_latest_on(f.peer_connection, 200, "OK"));

  const auto records = f.store->call_list();
  ASSERT_EQ(records.size(), 1u);
  EXPECT_EQ(records[0]->node, "test-node");
  ASSERT_EQ(records[0]->participants.size(), 2u);
  EXPECT_EQ(records[0]->participants[0].node_id, "test-node");
  EXPECT_EQ(records[0]->participants[1].node_id, "node-b");
}

// RFC 5626 5.3: the target set holds at most one contact per AOR and instance-id, whichever node holds each
// flow. A client that has answered is not rung again down its flow on the other node.
TEST(ProxyClusterForwardingTest, OneClientWithAFlowOnEachNodeIsRungOnce) {
  ClusterFixture f;
  f.bind_one_client_on_both();

  f.receive(f.caller, f.invite());
  ASSERT_EQ(f.invites_here() + f.invites_to_peer(), 1u);
  f.answer_first(486, "Busy Here");

  EXPECT_EQ(f.invites_here() + f.invites_to_peer(), 1u);
  EXPECT_NE(f.response_with(f.caller_connection, 486), nullptr);
}

// RFC 5626 5.3: a 430 is the flow failing, so the client's flow on the other node is tried.
TEST(ProxyClusterForwardingTest, AFailedFlowIsReplacedByTheClientsFlowOnTheOtherNode) {
  ClusterFixture f;
  f.bind_one_client_on_both();

  f.receive(f.caller, f.invite());
  ASSERT_EQ(f.invites_here() + f.invites_to_peer(), 1u);
  f.answer_first(430, "Flow Failed");

  EXPECT_EQ(f.invites_here(), 1u);
  EXPECT_EQ(f.invites_to_peer(), 1u);
}

// RFC 5626 section 11: 430 is said between proxies, so a peer that forwarded a call is told the flow failed.
TEST(ProxyClusterForwardingTest, APeerIsToldThatAFlowFailed) {
  ClusterFixture f;
  f.register_outbound(f.bob, std::make_shared<types::SIPUri>("sip:bob@192.0.2.20:40001;transport=tcp"), f.callee, kInstance, 1);

  f.receive(f.peer, f.invite());
  ASSERT_EQ(f.invites_here(), 1u);
  f.receive(f.callee, ClusterFixture::response_to_latest_on(f.callee_connection, 430, "Flow Failed"));

  EXPECT_NE(f.response_with(f.peer_connection, 430), nullptr);
  EXPECT_EQ(f.response_with(f.peer_connection, 480), nullptr);
}

// RFC 3841: a peer is asked for that one client. The Request-URI stays Bob's address of record, so the peer's policy
// applies as it does to any call.
TEST(ProxyClusterForwardingTest, APeerIsAskedForTheOneClient) {
  ClusterFixture f;
  f.bind_one_client_on_both();

  f.receive(f.caller, f.invite());
  if (f.invites_to_peer() == 0) f.answer_first(430, "Flow Failed");

  const auto asked = ProxyFixture::request_with(f.peer_connection, "INVITE");
  ASSERT_NE(asked, nullptr);
  EXPECT_EQ(asked->header->request_uri->to_string(), "sip:bob@example.com");
  EXPECT_EQ(ClusterFixture::values(asked, "Accept-Contact"), std::vector<std::string>{kAccept});
  EXPECT_TRUE(ClusterFixture::values(asked, "Reject-Contact").empty());

  for (const auto& here : ProxyFixture::requests_with(f.callee_connection, "INVITE")) EXPECT_FALSE(here->header->contains("Accept-Contact"));
}

// A node holding that client and another is sent a request for each, and the ordinary one leaves the client out.
TEST(ProxyClusterForwardingTest, ANodesOtherClientsAreAskedForWithoutTheOneNamed) {
  ClusterFixture f;
  f.bind_one_client_on_both();
  f.bind_bob_on("node-b", "wss://203.0.113.9:50001", "sip:desk@n7.invalid;transport=ws");

  f.receive(f.caller, f.invite());

  // Every flow fails, so that everything there is to try is tried.
  std::size_t here = 0, there = 0;
  for (int i = 0; i < 4; ++i) {
    if (f.invites_here() > here) {
      here = f.invites_here();
      f.receive(f.callee, ClusterFixture::response_to_latest_on(f.callee_connection, 430, "Flow Failed"));
    } else if (f.invites_to_peer() > there) {
      there = f.invites_to_peer();
      f.receive(f.peer, ClusterFixture::response_to_latest_on(f.peer_connection, 430, "Flow Failed"));
    }
  }

  EXPECT_EQ(f.invites_here(), 1u);
  const auto asked = ProxyFixture::requests_with(f.peer_connection, "INVITE");
  ASSERT_EQ(asked.size(), 2u);
  const auto& by_name = asked[0]->header->contains("Accept-Contact") ? asked[0] : asked[1];
  const auto& others = by_name == asked[0] ? asked[1] : asked[0];
  EXPECT_EQ(ClusterFixture::values(by_name, "Accept-Contact"), std::vector<std::string>{kAccept});
  EXPECT_FALSE(others->header->contains("Accept-Contact"));
  EXPECT_EQ(ClusterFixture::values(others, "Reject-Contact"), std::vector<std::string>{kReject});
  EXPECT_EQ(f.response_with(f.caller_connection, 430), nullptr);
  EXPECT_NE(f.response_with(f.caller_connection, 480), nullptr);
}

// A client whose flows are all on one peer needs no name: the peer groups them itself.
TEST(ProxyClusterForwardingTest, AClientWhollyOnOnePeerIsNotNamed) {
  ClusterFixture f;
  f.bind_outbound_on("node-b", kInstance, 1, "wss://203.0.113.9:50000", "sip:one@n7.invalid;transport=ws");
  f.bind_outbound_on("node-b", kInstance, 2, "wss://203.0.113.9:50001", "sip:two@n7.invalid;transport=ws");

  f.receive(f.caller, f.invite());

  const auto asked = ProxyFixture::requests_with(f.peer_connection, "INVITE");
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_FALSE(asked[0]->header->contains("Accept-Contact"));
  EXPECT_FALSE(asked[0]->header->contains("Reject-Contact"));
}

// RFC 3841 7.2: asked by a peer for one client, this node rings no other, and the client does not see the header.
TEST(ProxyClusterForwardingTest, OnlyTheClientAPeerNamesIsRung) {
  ClusterFixture f;
  f.bind_client_and_desk_phone();

  f.receive(f.peer, f.invite_with("Accept-Contact: " + kAccept));
  ASSERT_EQ(f.invites_here(), 1u);
  EXPECT_FALSE(ProxyFixture::request_with(f.callee_connection, "INVITE")->header->contains("Accept-Contact"));
  f.receive(f.callee, ClusterFixture::response_to_latest_on(f.callee_connection, 486, "Busy Here"));

  EXPECT_EQ(f.invites_to_desk(), 0u);
  EXPECT_NE(f.response_with(f.peer_connection, 486), nullptr);
}

TEST(ProxyClusterForwardingTest, AClientAPeerLeavesOutIsNotRung) {
  ClusterFixture f;
  f.bind_client_and_desk_phone();

  f.receive(f.peer, f.invite_with("Reject-Contact: " + kReject));
  ASSERT_EQ(f.invites_to_desk(), 1u);
  EXPECT_FALSE(ProxyFixture::request_with(f.desk_connection, "INVITE")->header->contains("Reject-Contact"));
  f.receive(f.desk, ClusterFixture::response_to_latest_on(f.desk_connection, 486, "Busy Here"));

  EXPECT_EQ(f.invites_here(), 0u);
}

// The names are honoured between nodes only. A caller's own preference changes nothing and reaches the callee as sent.
TEST(ProxyClusterForwardingTest, ACallersOwnPreferenceIsPassedOn) {
  ClusterFixture f;
  f.bind_bob();

  f.receive(f.caller, f.invite_with("Accept-Contact: " + kAccept));

  const auto rung = ProxyFixture::request_with(f.callee_connection, "INVITE");
  ASSERT_NE(rung, nullptr);
  EXPECT_EQ(ClusterFixture::values(rung, "Accept-Contact"), std::vector<std::string>{kAccept});
}

// RFC 5626 5.3 and section 11: the named client's flow here has closed, so the peer is told 430 and tries another.
TEST(ProxyClusterForwardingTest, APeerIsToldThatTheNamedClientsFlowHasClosed) {
  ClusterFixture f;
  f.bind_client_and_desk_phone();
  f.on_strand([&f]() { f.callee->close(); });
  f.settle();

  f.receive(f.peer, f.invite_with("Accept-Contact: " + kAccept));

  EXPECT_EQ(f.invites_to_desk(), 0u);
  EXPECT_NE(f.response_with(f.peer_connection, 430), nullptr);
}

// The same when the client is no longer registered here at all.
TEST(ProxyClusterForwardingTest, APeerIsToldThatTheNamedClientHasGone) {
  ClusterFixture f;
  f.bind_bob();

  f.receive(f.peer, f.invite_with("Accept-Contact: " + kAccept));

  EXPECT_EQ(f.invites_here(), 0u);
  EXPECT_NE(f.response_with(f.peer_connection, 430), nullptr);
}

// A 430 says only that a flow failed, so another client's answer is what the caller hears.
TEST(ProxyClusterForwardingTest, AnAnswerIsBetterThanAFailedFlow) {
  ClusterFixture f;
  f.bind_client_and_desk_phone();

  f.receive(f.caller, f.invite());
  const bool client_first = f.invites_here() == 1;
  auto fail_the_flow = [&f]() { f.receive(f.callee, ClusterFixture::response_to_latest_on(f.callee_connection, 430, "Flow Failed")); };
  if (client_first) fail_the_flow();
  f.receive(f.desk, ClusterFixture::response_to_latest_on(f.desk_connection, 486, "Busy Here"));
  if (!client_first) fail_the_flow();

  EXPECT_EQ(f.invites_here(), 1u);
  EXPECT_EQ(f.invites_to_desk(), 1u);
  EXPECT_NE(f.response_with(f.caller_connection, 486), nullptr);
}

// A peer that cannot be reached is a failed flow too, and the client is rung on its flow here.
TEST(ProxyClusterForwardingTest, AnUnreachablePeerIsReplacedByTheClientsFlowHere) {
  ClusterFixture f;
  f.bind_one_client_on_both();
  f.on_strand([&f]() { f.peer->close(); });
  f.settle();

  f.receive(f.caller, f.invite());

  EXPECT_EQ(f.invites_to_peer(), 0u);
  EXPECT_EQ(f.invites_here(), 1u);
}
