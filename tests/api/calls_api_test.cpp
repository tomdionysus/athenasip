//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "api/calls_api.h"

#include <gtest/gtest.h>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/json.hpp>
#include <ctime>
#include <memory>
#include <string>

#include "../helpers/core_fixture_helper.h"
#include "../helpers/openapi_document_helper.h"
#include "../helpers/signed_in_users_helper.h"
#include "api/admin_api.h"
#include "api/router.h"
#include "call.h"
#include "media/media_engine.h"
#include "qualifier.h"

using namespace athenasip;

namespace {

namespace beast = boost::beast;
namespace http = boost::beast::http;

// An hour ago, so a call that ended since is within the retention whenever the test is run.
const std::time_t kStarted = std::time(nullptr) - 3600;

// An engine that answers with what a test gives it.
class StubEngine : public media::MediaEngine {
 public:
  std::string name() const override { return "stub"; }
  std::string version() const override { return "0.0.1"; }

  void connect(plugins::Executor on, plugins::StatusHandler handler) override { _complete(std::move(on), std::move(handler), plugins::Status::success()); }
  void close() override {}
  bool is_connected() const override { return true; }

  media::Capabilities capabilities() const override {
    media::Capabilities capabilities;
    capabilities.bridge = true;
    capabilities.record = true;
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
    _complete(std::move(on), std::move(handler), plugins::Result<std::string>::success(document));
  }

  std::optional<std::uint64_t> packets_relayed() const override { return 123; }

  std::string document =
      R"({"engine":"stub","idle_seconds":2,"legs":[{"packets_in":1427,"bytes_in":84790,"packets_out":4,"bytes_out":336},{"packets_in":4,"bytes_in":336}]})";
};

struct Response {
  unsigned status = 0;
  std::string body;
  std::string content_type;

  boost::json::value json() const {
    boost::system::error_code ec;
    auto parsed = boost::json::parse(body, ec);
    return ec ? boost::json::value() : parsed;
  }
};

struct CallsFixture : CoreFixture {
  std::shared_ptr<api::AdminAPI> admin;
  std::shared_ptr<api::Router> router;
  SignedInUsers signed_in;
  OpenApiDocument openapi;
  std::shared_ptr<api::Sessions> sessions;
  std::shared_ptr<api::CallsAPI> calls;

  explicit CallsFixture(bool with_engine = true) {
    if (with_engine) core->media_register(std::make_shared<StubEngine>());

    admin = std::make_shared<api::AdminAPI>(logger, "127.0.0.1", 0);
    auto bearer = std::make_shared<api::BearerAuth>();
    sessions = std::make_shared<api::Sessions>(logger, datastore, admin->executor(), api::Sessions::Lifetimes{3600, 600});
    bearer->sessions_register(sessions);
    router = std::make_shared<api::Router>(bearer);
    calls = std::make_shared<api::CallsAPI>(logger, core, admin->executor());
    calls->register_routes(*router);

    admin->middlewares.push_back(router->middleware("/api/"));
    admin->middlewares.push_back(router->middleware("/metrics"));
    admin->start();
    signed_in = SignedInUsers(sessions, *store);
  }

  ~CallsFixture() { admin->stop(); }

  std::shared_ptr<Call> add_call(const std::string& id) {
    auto call = std::make_shared<Call>();
    call->id = id;
    call->state = Call::State::Connected;
    call->created_at = kStarted;
    call->answered_at = kStarted + 5;

    auto& alice = call->add_participant(std::make_shared<types::SIPIdentity>("sip:alice@example.com"), nullptr, true);
    alice.profile = media::Profile::WebRtc;
    alice.dtmf = types::MediaPolicy::Dtmf::Rfc4733;
    call->add_participant(std::make_shared<types::SIPIdentity>("sip:bob@example.com"));

    on_strand([&]() { core->call_register(call); });
    return call;
  }

  Response get(const std::string& target, const std::string& token = "admin-token") {
    boost::asio::io_context io_context;
    boost::asio::ip::tcp::socket socket(io_context);
    socket.connect(boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), admin->port()));

    http::request<http::string_body> request{http::verb::get, target, 11};
    request.set(http::field::host, "127.0.0.1");
    if (!token.empty()) request.set(http::field::authorization, "Bearer " + signed_in.presented(token));
    request.prepare_payload();
    http::write(socket, request);

    beast::flat_buffer buffer;
    http::response<http::string_body> response;
    boost::system::error_code ec;
    http::read(socket, buffer, response, ec);
    socket.close(ec);
    openapi.expect_described(request, response);

    return Response{response.result_int(), response.body(), std::string(response[http::field::content_type])};
  }
};

}  // namespace

TEST(CallsApiTest, ListsTheLiveCallsWithWhatTheEngineCarried) {
  CallsFixture f;
  f.add_call("call-one@example.com");

  const auto response = f.get("/api/v1/calls");
  ASSERT_EQ(response.status, 200u) << response.body;

  const auto calls = response.json().as_array();
  ASSERT_EQ(calls.size(), 1u);
  const auto& call = calls[0].as_object();

  EXPECT_EQ(call.at("id").as_string(), "call-one@example.com");
  EXPECT_EQ(call.at("state").as_string(), "Connected");
  EXPECT_EQ(call.at("created_at").as_string(), "2026-09-21T14:13:20Z");
  EXPECT_EQ(call.at("answered_at").as_string(), "2026-09-21T14:13:25Z");

  const auto& participants = call.at("participants").as_array();
  ASSERT_EQ(participants.size(), 2u);
  EXPECT_EQ(participants[0].as_object().at("identity").as_string(), "sip:alice@example.com");
  EXPECT_TRUE(participants[0].as_object().at("originator").as_bool());
  EXPECT_EQ(participants[0].as_object().at("profile").as_string(), "webrtc");
  EXPECT_EQ(participants[0].as_object().at("dtmf").as_string(), "rfc4733");
  EXPECT_TRUE(participants[1].as_object().at("dtmf").is_null()) << "a leg that has not described itself has no method yet";
  EXPECT_TRUE(participants[1].as_object().at("profile").is_null()) << "a leg that has not described itself has no profile yet";

  const auto& media = call.at("media").as_object();
  EXPECT_EQ(media.at("engine").as_string(), "stub");
  EXPECT_EQ(media.at("idle_seconds").as_int64(), 2);

  const auto& legs = media.at("legs").as_array();
  ASSERT_EQ(legs.size(), 2u);
  EXPECT_EQ(legs[0].as_object().at("packets_in").as_int64(), 1427);
  EXPECT_EQ(legs[0].as_object().at("packets_out").as_int64(), 4);
  EXPECT_TRUE(legs[0].as_object().at("participant").is_null()) << "the engine cannot say which participant an end is";
  EXPECT_FALSE(legs[1].as_object().contains("packets_out")) << "what the engine did not report is not made up";
}

TEST(CallsApiTest, NoCallsIsAnEmptyList) {
  CallsFixture f;

  const auto response = f.get("/api/v1/calls");
  ASSERT_EQ(response.status, 200u);
  EXPECT_TRUE(response.json().as_array().empty());
}

// RFC 3261 25.1 lets a Call-ID hold a "/", so it arrives percent-encoded and is matched as one segment before decoding.
TEST(CallsApiTest, OneCallByItsIdEvenWithASlashInIt) {
  CallsFixture f;
  f.add_call("a/b@example.com");

  const auto response = f.get("/api/v1/calls/a%2Fb%40example.com");
  ASSERT_EQ(response.status, 200u) << response.body;
  EXPECT_EQ(response.json().as_object().at("id").as_string(), "a/b@example.com");
}

TEST(CallsApiTest, ACallThatIsNotLiveIsNotFound) {
  CallsFixture f;

  EXPECT_EQ(f.get("/api/v1/calls/nobody%40example.com").status, 404u);
}

// A realm that does not anchor media has none for the engine to report on.
TEST(CallsApiTest, AnUnanchoredCallHasNoMedia) {
  CallsFixture f;
  auto call = f.add_call("plain@example.com");
  f.on_strand([&]() { call->media_policy.anchor = false; });

  const auto response = f.get("/api/v1/calls/plain%40example.com");
  ASSERT_EQ(response.status, 200u);
  EXPECT_TRUE(response.json().as_object().at("media").is_null());
}

TEST(CallsApiTest, WithNoEngineThereIsNoMedia) {
  CallsFixture f(/*with_engine=*/false);
  f.add_call("call-one@example.com");

  const auto response = f.get("/api/v1/calls");
  ASSERT_EQ(response.status, 200u);
  EXPECT_TRUE(response.json().as_array()[0].as_object().at("media").is_null());
}

// Call records: the calls that are over, from the datastore, newest first, each saying who called whom, for how
// long, and which nodes and engine carried it.
TEST(CallsApiTest, CallRecordsListTheCallsThatHaveEndedNewestFirst) {
  CallsFixture f;

  auto first = f.add_call("first-call");
  auto second = f.add_call("second-call");
  f.add_call("still-up");

  f.on_strand([&]() {
    first->state = Call::State::Closed;
    first->ended_at = kStarted + 65;
    first->media_engine = "stub 0.0.1";

    second->state = Call::State::Closed;
    second->answered_at = 0;
    second->ended_at = kStarted + 900;
    second->participants.back().node_id = "node-b";
  });

  const auto response = f.get("/api/v1/call-records");
  ASSERT_EQ(response.status, 200u);

  const auto records = response.json().as_array();
  ASSERT_EQ(records.size(), 2u) << "a call still up is not a record";

  EXPECT_EQ(records[0].at("id").as_string(), "second-call");
  EXPECT_EQ(records[0].at("duration").as_int64(), 0) << "nobody answered";
  EXPECT_TRUE(records[0].at("answered_at").is_null());
  ASSERT_EQ(records[0].at("nodes").as_array().size(), 2u);
  EXPECT_EQ(records[0].at("nodes").as_array()[0].as_string(), "test-node");
  EXPECT_EQ(records[0].at("nodes").as_array()[1].as_string(), "node-b");
  EXPECT_TRUE(records[0].at("media_engine").is_null());

  EXPECT_EQ(records[1].at("id").as_string(), "first-call");
  EXPECT_EQ(records[1].at("caller").as_string(), "sip:alice@example.com");
  EXPECT_EQ(records[1].at("callee").as_string(), "sip:bob@example.com");
  EXPECT_EQ(records[1].at("duration").as_int64(), 60);
  EXPECT_EQ(records[1].at("media_engine").as_string(), "stub 0.0.1");

  EXPECT_EQ(f.get("/api/v1/call-records?limit=1").json().as_array().size(), 1u);
  EXPECT_EQ(f.get("/api/v1/call-records?limit=lots").status, 400u);
  EXPECT_EQ(f.get("/api/v1/call-records", "").status, 401u);
}

// A record says which trunk each side of the call ran over, as the live call did, and null for a side that ran over none.
TEST(CallsApiTest, ACallRecordNamesTheTrunkEachSideRanOver) {
  CallsFixture f;

  auto out = f.add_call("out-by-acme");
  auto in = f.add_call("in-by-acme");

  f.on_strand([&]() {
    out->state = Call::State::Closed;
    out->ended_at = kStarted + 900;
    out->participants[1].trunk = "acme";

    in->state = Call::State::Closed;
    in->ended_at = kStarted + 65;
    in->participants[0].trunk = "acme";
  });

  const auto response = f.get("/api/v1/call-records");
  ASSERT_EQ(response.status, 200u);

  const auto records = response.json().as_array();
  ASSERT_EQ(records.size(), 2u);

  ASSERT_TRUE(records[0].as_object().contains("caller_trunk"));
  ASSERT_TRUE(records[0].as_object().contains("callee_trunk"));
  EXPECT_TRUE(records[0].at("caller_trunk").is_null());
  EXPECT_EQ(records[0].at("callee_trunk").as_string(), "acme");

  EXPECT_EQ(records[1].at("caller_trunk").as_string(), "acme");
  EXPECT_TRUE(records[1].at("callee_trunk").is_null());
}

TEST(CallsApiTest, ReadingCallsTakesACredential) {
  CallsFixture f;

  EXPECT_EQ(f.get("/api/v1/calls", "").status, 401u);
  EXPECT_EQ(f.get("/api/v1/media", "").status, 401u);
}

TEST(CallsApiTest, TheMediaEngineDescribesItselfWithoutItsAddress) {
  CallsFixture f;

  const auto response = f.get("/api/v1/media");
  ASSERT_EQ(response.status, 200u) << response.body;

  const auto parsed = response.json();
  const auto& engine = parsed.as_object();
  EXPECT_EQ(engine.at("engine").as_string(), "stub");
  EXPECT_TRUE(engine.at("connected").as_bool());

  const auto& capabilities = engine.at("capabilities").as_array();
  ASSERT_EQ(capabilities.size(), 2u);
  EXPECT_EQ(capabilities[0].as_string(), "bridge");
  EXPECT_EQ(capabilities[1].as_string(), "record");
}

TEST(CallsApiTest, NoMediaEngineIsSaidPlainly) {
  CallsFixture f(/*with_engine=*/false);

  const auto response = f.get("/api/v1/media");
  ASSERT_EQ(response.status, 200u);
  EXPECT_TRUE(response.json().as_object().at("engine").is_null());
  EXPECT_FALSE(response.json().as_object().at("connected").as_bool());
}

// What the node had to re-offer: which subscriber, what it refused, what it took, and the profile to set, as a
// value the subscriber API takes.
TEST(CallsApiTest, ReoffersSayWhichSubscribersNeededTheOtherProfile) {
  CallsFixture f;
  // Recorded in the datastore, from whichever node saw the re-offer; the fax first, so the phone is more recent.
  ASSERT_TRUE(f.store->reoffer_record("sip:fax@example.com", media::Profile::WebRtc, std::nullopt));
  ASSERT_TRUE(f.store->reoffer_record("sip:phone@example.com", media::Profile::PlainRtp, media::Profile::WebRtc));
  ASSERT_TRUE(f.store->reoffer_record("sip:phone@example.com", media::Profile::PlainRtp, media::Profile::WebRtc));

  const auto response = f.get("/api/v1/media/reoffers");
  ASSERT_EQ(response.status, 200u) << response.body;

  const auto json = response.json();
  const auto& list = json.as_array();
  ASSERT_EQ(list.size(), 2u);

  const auto& phone = list[0].as_object();
  EXPECT_EQ(phone.at("subscriber").as_string(), "sip:phone@example.com");
  EXPECT_EQ(phone.at("rejected").as_string(), "rtp");
  EXPECT_EQ(phone.at("took").as_string(), "webrtc");
  EXPECT_EQ(phone.at("count").as_int64(), 2);
  EXPECT_EQ(phone.at("suggested_media_profile").as_string(), "webrtc");
  EXPECT_FALSE(phone.at("last_at").as_string().empty());

  // Refused both: there is nothing to suggest.
  const auto& fax = list[1].as_object();
  EXPECT_TRUE(fax.at("took").is_null());
  EXPECT_TRUE(fax.at("suggested_media_profile").is_null());

  EXPECT_EQ(f.get("/api/v1/media/reoffers", "").status, 401u);
}

// Which clients the node is qualifying and what they last said.
TEST(CallsApiTest, QualifyListsTheProbedClients) {
  CallsFixture f;
  std::shared_ptr<MockConnection> connection;
  auto channel = f.make_channel("192.0.2.10", &connection);

  f.on_strand([&]() {
    f.core->qualifier()->watch("sip:phone@example.com", std::make_shared<types::SIPUri>("sip:phone@192.0.2.10:5060"), channel->flow_id(), 30, 3600);
  });

  const auto response = f.get("/api/v1/qualify");
  ASSERT_EQ(response.status, 200u) << response.body;

  const auto json = response.json();
  const auto& list = json.as_array();
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].at("subscriber").as_string(), "sip:phone@example.com");
  EXPECT_EQ(list[0].at("interval").as_int64(), 30);
  EXPECT_TRUE(list[0].at("said_media_profile").is_null());
  EXPECT_TRUE(list[0].at("answered_at").is_null());

  EXPECT_EQ(f.get("/api/v1/qualify", "").status, 401u);
}

// The Prometheus text exposition format, version 0.0.4.
TEST(CallsApiTest, MetricsAreInPrometheusTextFormat) {
  CallsFixture f;
  f.add_call("call-one@example.com");
  f.make_channel("192.0.2.10", nullptr, "udp");
  f.make_channel("192.0.2.11", nullptr, "tcp");
  f.settle();

  const auto response = f.get("/metrics");
  ASSERT_EQ(response.status, 200u) << response.body;
  EXPECT_EQ(response.content_type, "text/plain; version=0.0.4");

  const auto& body = response.body;
  EXPECT_NE(body.find("# TYPE athenasip_calls_active gauge\nathenasip_calls_active 1\n"), std::string::npos) << body;
  EXPECT_NE(body.find("athenasip_channels_open{transport=\"udp\"} 1\n"), std::string::npos) << body;
  EXPECT_NE(body.find("athenasip_channels_open{transport=\"tcp\"} 1\n"), std::string::npos) << body;
  EXPECT_NE(body.find("# TYPE athenasip_dialogs_active gauge\n"), std::string::npos) << body;
  EXPECT_NE(body.find("# TYPE athenasip_transactions_active gauge\n"), std::string::npos) << body;
  EXPECT_NE(body.find("# TYPE athenasip_media_packets_relayed_total counter\nathenasip_media_packets_relayed_total 123\n"), std::string::npos) << body;
}

// Per trunk: the calls on it, and how the branches sent out by it ended, by code.
TEST(CallsApiTest, MetricsCountWhatEachTrunkCarries) {
  CallsFixture f;
  auto call = f.add_call("call-out@example.com");
  f.on_strand([&]() {
    call->participants[1].trunk = "acme";
    f.core->trunk_response_count("acme", 200);
    f.core->trunk_response_count("acme", 486);
    f.core->trunk_response_count("acme", 486);
  });

  const auto response = f.get("/metrics");
  ASSERT_EQ(response.status, 200u) << response.body;
  const auto& body = response.body;
  EXPECT_NE(body.find("athenasip_trunk_calls_active{trunk=\"acme\"} 1\n"), std::string::npos) << body;
  EXPECT_NE(body.find("athenasip_trunk_responses_total{trunk=\"acme\",code=\"200\"} 1\n"), std::string::npos) << body;
  EXPECT_NE(body.find("athenasip_trunk_responses_total{trunk=\"acme\",code=\"486\"} 2\n"), std::string::npos) << body;
}

// Refused strangers leave no call record, so this is where they are seen.
TEST(CallsApiTest, MetricsCountTheInvitesRefusedFromStrangers) {
  CallsFixture f;
  EXPECT_EQ(f.get("/metrics").body.find("athenasip_invites_refused_total"), std::string::npos);

  auto stranger = f.make_channel("192.0.2.40");
  for (const auto* id : {"scan-1", "scan-2"}) {
    f.receive(stranger, "INVITE sip:900441@192.0.2.1 SIP/2.0\r\nVia: SIP/2.0/UDP 192.0.2.40:5060;branch=z9hG4bK-" + std::string(id) +
                            "\r\nFrom: <sip:100@elsewhere.example>;tag=x\r\nTo: <sip:900441@192.0.2.1>\r\nCall-ID: " + id +
                            "\r\nCSeq: 1 INVITE\r\nContact: <sip:100@192.0.2.40:5060>\r\nMax-Forwards: 70\r\n\r\n");
  }

  const auto body = f.get("/metrics").body;
  EXPECT_NE(body.find("# TYPE athenasip_invites_refused_total counter\nathenasip_invites_refused_total{code=\"403\"} 2\n"), std::string::npos) << body;
  EXPECT_TRUE(f.get("/api/v1/call-records").json().as_array().empty());
}

// The call's legs say which trunk each ran over.
TEST(CallsApiTest, ACallSaysWhichTrunkEachLegRanOver) {
  CallsFixture f;
  auto call = f.add_call("call-out@example.com");
  f.on_strand([&]() { call->participants[1].trunk = "acme"; });

  const auto response = f.get("/api/v1/calls");
  ASSERT_EQ(response.status, 200u) << response.body;
  const auto calls = response.json();
  const auto& participants = calls.as_array().at(0).as_object().at("participants").as_array();
  EXPECT_TRUE(participants[0].as_object().at("trunk").is_null());
  EXPECT_EQ(participants[1].as_object().at("trunk").as_string(), "acme");
}

// An engine that cannot count is omitted, rather than reported as zero.
TEST(CallsApiTest, AnEngineThatCannotCountIsLeftOutOfTheMetrics) {
  CallsFixture f(/*with_engine=*/false);

  const auto response = f.get("/metrics");
  ASSERT_EQ(response.status, 200u);
  EXPECT_EQ(response.body.find("athenasip_media_packets_relayed_total"), std::string::npos);
}

TEST(CallsApiTest, MetricsTakeACredential) {
  CallsFixture f;

  EXPECT_EQ(f.get("/metrics", "").status, 401u);
}

// RFC 4579 (docs/design/conferencing.md): a call to a room's focus carries the room, and the rooms with anyone in
// them are listed from the call records, grouped by conference URI, with who is in each.
TEST(CallsApiTest, TheRoomsWithAnyoneInThemAreListedFromTheCallRecords) {
  CallsFixture f;
  f.add_call("call-two@example.com");

  auto first = f.add_call("call-sales-1@example.com");
  auto second = f.add_call("call-sales-2@example.com");
  f.on_strand([&]() {
    for (auto& call : {first, second}) {
      call->focus = std::make_shared<types::SIPUri>("sip:conf-sales@example.com");
      call->participants[1].trunk = "rooms";
      call->participants[0].subscriber = "sip:alice@example.com";
    }
  });

  const auto call = f.get("/api/v1/calls/call-sales-1@example.com");
  ASSERT_EQ(call.status, 200u) << call.body;
  EXPECT_EQ(call.json().as_object().at("focus").as_string(), "sip:conf-sales@example.com");
  EXPECT_TRUE(f.get("/api/v1/calls/call-two@example.com").json().as_object().at("focus").is_null());

  const auto rooms = f.get("/api/v1/conferences");
  ASSERT_EQ(rooms.status, 200u) << rooms.body;
  const auto list = boost::json::parse(rooms.body).as_array();
  ASSERT_EQ(list.size(), 1u) << rooms.body;
  const auto& room = list[0].as_object();
  EXPECT_EQ(room.at("uri").as_string(), "sip:conf-sales@example.com");
  EXPECT_EQ(room.at("focus").as_string(), "rooms");
  ASSERT_EQ(room.at("participants").as_array().size(), 2u);
  EXPECT_EQ(room.at("participants").as_array()[0].as_object().at("subscriber").as_string(), "sip:alice@example.com");

  const auto one = f.get("/api/v1/conferences/sip:conf-sales@example.com");
  ASSERT_EQ(one.status, 200u) << one.body;
  EXPECT_EQ(one.json().as_object().at("uri").as_string(), "sip:conf-sales@example.com");
  EXPECT_EQ(f.get("/api/v1/conferences/sip:conf-empty@example.com").status, 404u);

  // Asked for as a client dialled it, with its own spelling of the host and a transport parameter, it is the
  // same room (docs/design/conferencing.md, The room's name).
  const auto as_dialled = f.get("/api/v1/conferences/sip%3Aconf-sales%40EXAMPLE.com%3Btransport%3Dws");
  ASSERT_EQ(as_dialled.status, 200u) << as_dialled.body;
  EXPECT_EQ(as_dialled.json().as_object().at("uri").as_string(), "sip:conf-sales@example.com");
}
