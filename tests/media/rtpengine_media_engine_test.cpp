//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "media/rtpengine_media_engine.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <boost/asio/ip/udp.hpp>
#include <boost/json.hpp>
#include <atomic>
#include <chrono>
#include <mutex>
#include <ctime>
#include <memory>
#include <set>
#include <string>
#include <thread>

#include "../helpers/fake_rtpengine_helper.h"
#include "../helpers/sync_media_engine_helper.h"
#include "../helpers/wait_for_condition_helper.h"
#include "../mocks/logger_mock.h"
#include "call.h"
#include "config.h"
#include "media/bencode.h"
#include "media/media_engine.h"
#include "media/media_engine_drivers.h"

using namespace athenasip;
using athenasip::media::Bencode;
using athenasip::media::Flags;
using athenasip::media::MediaEngine;
using athenasip::media::RtpengineMediaEngine;

namespace {

const std::string kOffer =
    "v=0\r\n"
    "o=alice 2890844526 2890844526 IN IP4 198.51.100.1\r\n"
    "s=-\r\n"
    "c=IN IP4 198.51.100.1\r\n"
    "t=0 0\r\n"
    "m=audio 49170 RTP/AVP 0\r\n";

// A two-party call as the proxy hands one to the engine: one dialog, both legs on it, the caller marked as
// originator (RFC 3261 12.1.1).
std::shared_ptr<Call> make_call() {
  auto dialog = std::make_shared<types::Dialog>();
  dialog->call_id = "call-1@example.com";
  dialog->caller_tag = "alice-tag";
  dialog->callee_tag = "bob-tag";

  auto call = std::make_shared<Call>();
  call->id = dialog->call_id;

  auto& caller = call->add_participant(std::make_shared<types::SIPIdentity>("sip:alice@example.com"), nullptr, true);
  caller.dialog = dialog;

  auto& callee = call->add_participant(std::make_shared<types::SIPIdentity>("sip:bob@example.com"), nullptr, false);
  callee.dialog = dialog;

  return call;
}

std::shared_ptr<SyncMediaEngine> make_engine(const FakeRtpengine& fake, const std::string& settings = "timeout_ms: 100\nattempts: 3") {
  auto logger = std::make_shared<MockLogger>();
  auto url = std::make_shared<types::URL>("rtpengine://127.0.0.1:" + std::to_string(fake.port()));

  auto engine = std::make_shared<SyncMediaEngine>(std::make_shared<RtpengineMediaEngine>(logger, url));

  EXPECT_TRUE(engine->configure(YAML::Load(settings), Config(logger)));

  return engine;
}

Bencode ok_with_sdp(const std::string& sdp) { return Bencode::dictionary({{"result", Bencode(std::string("ok"))}, {"sdp", Bencode(sdp)}}); }

}  // namespace

// The ng handshake. A UDP socket opens whether or not anything listens, so only the ping shows the engine
// is reachable.
TEST(RtpengineMediaEngineTest, ConnectPingsAndWaitsForAPong) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto engine = make_engine(fake);

  ASSERT_TRUE(engine->connect());
  EXPECT_TRUE(engine->is_connected());

  auto ping = fake.last("ping");
  ASSERT_TRUE(ping.has_value());
  EXPECT_EQ(ping->string_at("command"), "ping");

  engine->close();
}

// The control socket is bound to the address that reaches the engine, so a node told to use one address uses only
// that: a local engine is spoken to from loopback, not from every interface.
TEST(RtpengineMediaEngineTest, TheControlSocketIsBoundToTheAddressThatReachesTheEngine) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto logger = std::make_shared<MockLogger>();
  auto driver = std::make_shared<RtpengineMediaEngine>(logger, std::make_shared<types::URL>("rtpengine://127.0.0.1:" + std::to_string(fake.port())));
  auto engine = std::make_shared<SyncMediaEngine>(driver);
  ASSERT_TRUE(engine->configure(YAML::Load("timeout_ms: 100\nattempts: 3"), Config(logger)));

  ASSERT_TRUE(engine->connect());

  const auto bound = driver->control_endpoint();
  ASSERT_TRUE(bound.has_value());
  EXPECT_EQ(bound->address().to_string(), "127.0.0.1");
  EXPECT_EQ(fake.client().port(), bound->port());

  engine->close();
}

TEST(RtpengineMediaEngineTest, ConnectFailsWhenNothingAnswers) {
  FakeRtpengine fake;
  fake.swallow(5);

  auto engine = make_engine(fake, "timeout_ms: 50\nattempts: 2");

  EXPECT_FALSE(engine->connect());
  EXPECT_FALSE(engine->is_connected());

  // Asked twice, then given up on.
  EXPECT_EQ(fake.count(), 2u);
}

// Anything but pong is not a usable engine.
TEST(RtpengineMediaEngineTest, ConnectFailsWhenThePingIsAnsweredWithAnythingElse) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("error"))}, {"error-reason", Bencode(std::string("no"))}}));

  auto engine = make_engine(fake);

  EXPECT_FALSE(engine->connect());
  EXPECT_FALSE(engine->is_connected());
}

TEST(RtpengineMediaEngineTest, AnOfferNamesTheCallTheOffererAndTheDescription) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp("v=0\r\no=alice 1 1 IN IP4 203.0.113.9\r\ns=-\r\nc=IN IP4 203.0.113.9\r\nt=0 0\r\nm=audio 30000 RTP/AVP 0\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();

  Flags flags;
  flags.participant = 0;  // The caller's own description.

  const auto result = engine->offer(call, kOffer, flags);

  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_NE(result.sdp.find("203.0.113.9"), std::string::npos);

  auto request = fake.last("offer");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->string_at("call-id"), "call-1@example.com");
  EXPECT_EQ(request->string_at("from-tag"), "alice-tag");
  EXPECT_EQ(request->string_at("sdp"), kOffer);

  // The two substitutions that keep one end from learning the other's address (RFC 8866 5.2).
  const auto* replace = request->find("replace");
  ASSERT_NE(replace, nullptr);
  ASSERT_TRUE(replace->is_list());

  // A list is a set here: order does not matter.
  std::set<std::string> replacements;
  for (const auto& value : replace->values()) replacements.insert(value.string());

  // RFC 3264 8: the version is rtpengine's too, because what this node emits is not what the endpoint sent.
  EXPECT_EQ(replacements, (std::set<std::string>{"origin", "sdp-version", "session-connection"}));

  engine->close();
}

// rtpengine files media under the offerer's tag, so an answer names the offerer as from and the answerer as
// to. Reversed, it silently makes a second call.
TEST(RtpengineMediaEngineTest, AnAnswerNamesTheOffererAsFromAndTheAnswererAsTo) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("answer", ok_with_sdp("v=0\r\no=bob 1 1 IN IP4 203.0.113.9\r\ns=-\r\nc=IN IP4 203.0.113.9\r\nt=0 0\r\nm=audio 30002 RTP/AVP 0\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();

  Flags flags;
  flags.participant = 1;  // The callee's answer.

  const auto result = engine->answer(call, kOffer, flags);
  ASSERT_TRUE(result.ok) << result.error;

  auto request = fake.last("answer");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->string_at("from-tag"), "alice-tag");
  EXPECT_EQ(request->string_at("to-tag"), "bob-tag");

  engine->close();
}

// RFC 5761: rtcp-mux is offered onward only when the sending end asked for it.
TEST(RtpengineMediaEngineTest, RtcpMuxIsCarriedOnlyWhenTheOfferHadIt) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp("v=0\r\no=- 1 1 IN IP4 203.0.113.9\r\ns=-\r\nt=0 0\r\nm=audio 30000 RTP/AVP 0\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();

  Flags plain;
  plain.participant = 0;
  ASSERT_TRUE(engine->offer(call, kOffer, plain).ok);

  auto without = fake.last("offer");
  ASSERT_TRUE(without.has_value());
  EXPECT_EQ(without->find("rtcp-mux"), nullptr);

  Flags muxed;
  muxed.participant = 0;
  muxed.rtcp_mux = true;
  ASSERT_TRUE(engine->offer(call, kOffer, muxed).ok);

  auto with = fake.last("offer");
  ASSERT_TRUE(with.has_value());

  const auto* mux = with->find("rtcp-mux");
  ASSERT_NE(mux, nullptr);
  ASSERT_TRUE(mux->is_list());
  ASSERT_EQ(mux->values().size(), 1u);
  EXPECT_EQ(mux->values()[0].string(), "offer");

  engine->close();
}

// An engine's refusal comes back with its reason, so the proxy can pass the description through unanchored.
TEST(RtpengineMediaEngineTest, AnErrorReplyIsReportedWithItsReason) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", Bencode::dictionary({{"result", Bencode(std::string("error"))}, {"error-reason", Bencode(std::string("Unknown call-id"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  const auto result = engine->offer(make_call(), kOffer, Flags{});

  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.error, "Unknown call-id");

  engine->close();
}

TEST(RtpengineMediaEngineTest, AnOkWithNoSdpIsNotAnAnswer) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", Bencode::dictionary({{"result", Bencode(std::string("ok"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  EXPECT_FALSE(engine->offer(make_call(), kOffer, Flags{}).ok);

  engine->close();
}

// The delete names the call and no tag, so both legs' ports are released.
TEST(RtpengineMediaEngineTest, ReleaseDeletesTheWholeCall) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  EXPECT_TRUE(engine->release(make_call()));

  auto request = fake.last("delete");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->string_at("call-id"), "call-1@example.com");
  EXPECT_EQ(request->find("from-tag"), nullptr);
  EXPECT_EQ(request->find("to-tag"), nullptr);

  engine->close();
}

// UDP loses datagrams, and rtpengine caches its answer against the cookie, so a retry reuses the cookie.
TEST(RtpengineMediaEngineTest, ARequestLostOnTheWayIsAskedAgainWithTheSameCookie) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto engine = make_engine(fake, "timeout_ms: 50\nattempts: 3");
  ASSERT_TRUE(engine->connect());

  const auto before = fake.count();

  fake.swallow(1);
  EXPECT_TRUE(engine->release(make_call()));

  const auto cookies = fake.cookies();
  ASSERT_GE(cookies.size(), before + 2);

  // The lost request and the one that got through are the same request.
  EXPECT_EQ(cookies[before], cookies[before + 1]);

  engine->close();
}

// What the call sweep reads: the shortest "last packet" idle across the call's streams.
TEST(RtpengineMediaEngineTest, QueryReportsTheShortestIdleAcrossEveryStream) {
  const auto now = static_cast<std::int64_t>(std::time(nullptr));

  auto quiet = Bencode::dictionary({{"last packet", Bencode(now - 600)}});
  auto busy = Bencode::dictionary({{"last packet", Bencode(now - 4)}});

  auto media = Bencode::dictionary({{"streams", Bencode::list({quiet, busy})}});
  auto leg = Bencode::dictionary({{"medias", Bencode::list({media})}});

  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("query", Bencode::dictionary(
                           {{"result", Bencode(std::string("ok"))}, {"created", Bencode(now - 900)}, {"tags", Bencode::dictionary({{"alice-tag", leg}})}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  const auto document = engine->query(make_call());

  EXPECT_NE(document.find("\"engine\":\"rtpengine\""), std::string::npos) << document;
  EXPECT_NE(document.find("\"streams\":2"), std::string::npos) << document;

  // Four seconds ago, give or take the time the test took.
  EXPECT_TRUE(document.find("\"idle_seconds\":4") != std::string::npos || document.find("\"idle_seconds\":5") != std::string::npos) << document;

  engine->close();
}

// The ng query gives each stream a "stats" dictionary of what the engine received from that end. What it
// sent is reported only where the engine reports it, as "stats_out"; nothing is derived from the other leg.
TEST(RtpengineMediaEngineTest, QueryReportsEachEndsCounts) {
  auto with_out = Bencode::dictionary({{"stats", Bencode::dictionary({{"packets", Bencode(1427)}, {"bytes", Bencode(84790)}, {"errors", Bencode(0)}})},
                                       {"stats_out", Bencode::dictionary({{"packets", Bencode(4)}, {"bytes", Bencode(336)}})}});
  auto without_out = Bencode::dictionary({{"stats", Bencode::dictionary({{"packets", Bencode(4)}, {"bytes", Bencode(336)}, {"errors", Bencode(0)}})}});

  auto phone = Bencode::dictionary({{"medias", Bencode::list({Bencode::dictionary({{"streams", Bencode::list({with_out})}})})}});
  auto browser = Bencode::dictionary({{"medias", Bencode::list({Bencode::dictionary({{"streams", Bencode::list({without_out})}})})}});

  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("query", Bencode::dictionary({{"result", Bencode(std::string("ok"))}, {"tags", Bencode::dictionary({{"a", phone}, {"b", browser}})}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  const auto document = boost::json::parse(engine->query(make_call())).as_object();
  ASSERT_TRUE(document.contains("legs")) << boost::json::serialize(document);

  const auto& legs = document.at("legs").as_array();
  ASSERT_EQ(legs.size(), 2u);

  const auto& first = legs[0].as_object();
  EXPECT_EQ(first.at("packets_in").as_int64(), 1427);
  EXPECT_EQ(first.at("bytes_in").as_int64(), 84790);
  EXPECT_EQ(first.at("packets_out").as_int64(), 4);
  EXPECT_EQ(first.at("bytes_out").as_int64(), 336);

  const auto& second = legs[1].as_object();
  EXPECT_EQ(second.at("packets_in").as_int64(), 4);
  EXPECT_FALSE(second.contains("packets_out")) << "an engine that does not say what it sent is not made to";

  engine->close();
}

// A stream with no packet yet is idle since the call was created, as the builtin relay reports, so a call
// that never carried media does not live for ever.
TEST(RtpengineMediaEngineTest, AStreamWithNoPacketIsIdleSinceTheCallWasCreated) {
  const auto now = static_cast<std::int64_t>(std::time(nullptr));

  auto silent = Bencode::dictionary({{"last packet", Bencode(static_cast<std::int64_t>(0))}});
  auto media = Bencode::dictionary({{"streams", Bencode::list({silent})}});
  auto leg = Bencode::dictionary({{"medias", Bencode::list({media})}});

  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("query", Bencode::dictionary(
                           {{"result", Bencode(std::string("ok"))}, {"created", Bencode(now - 300)}, {"tags", Bencode::dictionary({{"alice-tag", leg}})}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  const auto document = engine->query(make_call());
  EXPECT_NE(document.find("\"idle_seconds\":30"), std::string::npos) << document;

  engine->close();
}

// A call with no streams reports no idle figure, which the sweep reads as "no answer".
TEST(RtpengineMediaEngineTest, ACallWithNoStreamsReportsNoIdleAtAll) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("query", Bencode::dictionary({{"result", Bencode(std::string("ok"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  const auto document = engine->query(make_call());
  EXPECT_NE(document.find("\"idle_seconds\":null"), std::string::npos) << document;

  engine->close();
}

TEST(RtpengineMediaEngineTest, RecordingIsAskedForByName) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();

  EXPECT_TRUE(engine->start_recording(call).ok);
  EXPECT_TRUE(engine->stop_recording(call).ok);

  auto started = fake.last("start recording");
  ASSERT_TRUE(started.has_value());
  EXPECT_EQ(started->string_at("call-id"), "call-1@example.com");

  EXPECT_TRUE(fake.last("stop recording").has_value());

  engine->close();
}

// The profile tells the engine which side of the bridge is the browser. Without it rtpengine mirrors what it
// was handed, and a desk phone gets a WebRTC offer.
TEST(RtpengineMediaEngineTest, TheWebRtcProfileAsksRtpengineForIceDtlsAndSavpf) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp("v=0\r\no=- 1 1 IN IP4 203.0.113.9\r\ns=-\r\nt=0 0\r\nm=audio 30000 UDP/TLS/RTP/SAVPF 111\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  flags.target = Flags::Profile::WebRtc;

  ASSERT_TRUE(engine->offer(make_call(), kOffer, flags).ok);

  auto request = fake.last("offer");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->string_at("ICE"), "force");

  // Passive in the offer, so the engine advertises actpass. Only in the offer: see the answer test below.
  EXPECT_EQ(request->string_at("DTLS"), "passive");
  EXPECT_EQ(request->string_at("transport-protocol"), "UDP/TLS/RTP/SAVPF");

  const auto* mux = request->find("rtcp-mux");
  ASSERT_NE(mux, nullptr);
  ASSERT_EQ(mux->values().size(), 2u);
  EXPECT_EQ(mux->values()[0].string(), "offer");
  EXPECT_EQ(mux->values()[1].string(), "require");

  engine->close();
}

// RFC 5763 5: the offerer says actpass and the answerer chooses. Towards an offerer rtpengine is the answerer
// and has already chosen active and started the handshake when ICE came up. Sending "passive" in the answer
// would flip the role under a handshake in flight, and neither end would start again.
TEST(RtpengineMediaEngineTest, TheWebRtcAnswerLeavesTheDtlsRoleToTheEngine) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("answer", ok_with_sdp("v=0\r\no=- 1 1 IN IP4 203.0.113.9\r\ns=-\r\nt=0 0\r\nm=audio 30002 UDP/TLS/RTP/SAVPF 111\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 1;
  flags.target = Flags::Profile::WebRtc;

  ASSERT_TRUE(engine->answer(make_call(), kOffer, flags).ok);

  auto request = fake.last("answer");
  ASSERT_TRUE(request.has_value());

  // Everything else the profile says still applies to the answer.
  EXPECT_EQ(request->string_at("ICE"), "force");
  EXPECT_EQ(request->string_at("transport-protocol"), "UDP/TLS/RTP/SAVPF");

  // The role does not: the engine already chose it.
  EXPECT_EQ(request->find("DTLS"), nullptr);

  engine->close();
}

TEST(RtpengineMediaEngineTest, ThePlainRtpProfileStripsWhatAPhoneCannotUse) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp("v=0\r\no=- 1 1 IN IP4 203.0.113.9\r\ns=-\r\nt=0 0\r\nm=audio 30000 RTP/AVP 0\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  flags.target = Flags::Profile::PlainRtp;

  // Even when the offer in hand is a browser's.
  flags.ice = true;
  flags.dtls = true;
  flags.rtcp_mux = true;

  ASSERT_TRUE(engine->offer(make_call(), kOffer, flags).ok);

  auto request = fake.last("offer");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->string_at("ICE"), "remove");
  EXPECT_EQ(request->string_at("DTLS"), "off");
  EXPECT_EQ(request->string_at("transport-protocol"), "RTP/AVP");

  // Separate RTCP towards the phone (demux), and the browser's rtcp-mux kept on its own leg (accept). Without accept a
  // re-offer after a 488 makes rtpengine drop rtcp-mux from the answer to the browser, which a WebRTC stack refuses
  // (RFC 8834 5.1.3), so a browser or AthenaPhone calling a desk phone had no media. Found on a live call
  // (2026-10-08) and reproduced against rtpengine 12.5 directly.
  const auto* mux = request->find("rtcp-mux");
  ASSERT_NE(mux, nullptr);
  ASSERT_EQ(mux->values().size(), 2u);
  EXPECT_EQ(mux->values()[0].string(), "demux");
  EXPECT_EQ(mux->values()[1].string(), "accept");

  engine->close();
}

// RFC 4568: the keys travel in the description, so there is no DTLS handshake and no ICE.
TEST(RtpengineMediaEngineTest, TheSrtpProfileAsksForSavpWithNoDtls) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp("v=0\r\no=- 1 1 IN IP4 203.0.113.9\r\ns=-\r\nt=0 0\r\nm=audio 30000 RTP/SAVP 0\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  flags.target = Flags::Profile::SrtpSdes;

  ASSERT_TRUE(engine->offer(make_call(), kOffer, flags).ok);

  auto request = fake.last("offer");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->string_at("transport-protocol"), "RTP/SAVP");
  EXPECT_EQ(request->string_at("DTLS"), "off");
  EXPECT_EQ(request->string_at("ICE"), "remove");

  engine->close();
}

// The mirror profile sends no ICE or DTLS instruction, leaving rtpengine to mirror what it was handed.
TEST(RtpengineMediaEngineTest, TheMirrorProfileSaysNothingAboutIceOrDtls) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp("v=0\r\no=- 1 1 IN IP4 203.0.113.9\r\ns=-\r\nt=0 0\r\nm=audio 30000 RTP/AVP 0\r\n"));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  flags.target = Flags::Profile::Mirror;

  ASSERT_TRUE(engine->offer(make_call(), kOffer, flags).ok);

  auto request = fake.last("offer");
  ASSERT_TRUE(request.has_value());

  EXPECT_EQ(request->find("ICE"), nullptr);
  EXPECT_EQ(request->find("DTLS"), nullptr);
  EXPECT_EQ(request->find("transport-protocol"), nullptr);

  engine->close();
}

TEST(RtpengineMediaEngineTest, CapabilitiesAreBridgeRecordAndTranscodeButNotConference) {
  FakeRtpengine fake;
  auto engine = make_engine(fake);

  const auto capabilities = engine->capabilities();

  EXPECT_TRUE(capabilities.bridge);
  EXPECT_TRUE(capabilities.record);
  EXPECT_TRUE(capabilities.transcode);
  EXPECT_FALSE(capabilities.conference);
}

// An engine that cannot record declines rather than silently succeed.
TEST(RtpengineMediaEngineTest, AnEngineThatDoesNotRecordDeclines) {
  auto logger = std::make_shared<MockLogger>();
  auto url = std::make_shared<types::URL>("builtin://?bind_address=127.0.0.1&port_min=24800&port_max=24810");

  SyncMediaEngine builtin(std::make_shared<media::BuiltinMediaEngine>(logger, url));

  EXPECT_FALSE(builtin.start_recording(make_call()).ok);
  EXPECT_FALSE(builtin.stop_recording(make_call()).ok);
}

TEST(RtpengineMediaEngineTest, TheDriverResolvesFromItsUrlScheme) {
  auto logger = std::make_shared<MockLogger>();
  media::register_builtin_media_engines(logger);

  auto engine = MediaEngine::create_driver(logger, "rtpengine://127.0.0.1:2223");

  ASSERT_NE(engine, nullptr);
  EXPECT_EQ(engine->name(), "rtpengine");
}

// A URL with no host is a configuration error at startup.
TEST(RtpengineMediaEngineTest, AUrlWithNoHostIsRefusedAtConfigureTime) {
  auto logger = std::make_shared<MockLogger>();
  auto engine = std::make_shared<RtpengineMediaEngine>(logger, std::make_shared<types::URL>("rtpengine://"));

  EXPECT_FALSE(engine->configure(YAML::Node(), Config(logger)));
}

// A leg inside sip.localnet (Flags::address) is told the local address; every other leg the configured
// media_address. One address for both would depend on the router hairpinning, or be unreachable from outside.
TEST(RtpengineMediaEngineTest, ALegInsideTheLocalNetworkIsGivenTheLocalAddress) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp(kOffer));

  auto engine = make_engine(fake, "timeout_ms: 100\nattempts: 3\nmedia_address: 203.0.113.5");
  ASSERT_TRUE(engine->connect());
  auto call = make_call();

  Flags outside;
  outside.participant = 0;
  ASSERT_TRUE(engine->offer(call, kOffer, outside).ok);
  EXPECT_EQ(fake.last("offer")->string_at("media-address"), "203.0.113.5");

  Flags inside;
  inside.participant = 0;
  inside.address = "10.102.1.50";
  ASSERT_TRUE(engine->offer(call, kOffer, inside).ok);
  EXPECT_EQ(fake.last("offer")->string_at("media-address"), "10.102.1.50");

  engine->close();
}

// media_address may be a name: rtpengine is given the address it resolves to, because phones do not resolve
// a name in a description.
TEST(RtpengineMediaEngineTest, AMediaAddressThatIsANameIsGivenAsTheAddressItResolvesTo) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp(kOffer));

  auto engine = make_engine(fake, "timeout_ms: 100\nattempts: 3\nmedia_address: localhost");
  ASSERT_TRUE(engine->connect());
  auto call = make_call();

  Flags flags;
  flags.participant = 0;
  ASSERT_TRUE(engine->offer(call, kOffer, flags).ok);
  EXPECT_EQ(fake.last("offer")->string_at("media-address"), "127.0.0.1");

  engine->close();
}

// --- A pool of engines -------------------------------------------------------------------

namespace {

Bencode pong() { return Bencode::dictionary({{"result", Bencode(std::string("pong"))}}); }

std::string engine_name(const FakeRtpengine& fake) { return "rtpengine://127.0.0.1:" + std::to_string(fake.port()); }

// Two engines: the URL names the first, rtpengine.engines adds the second.
std::shared_ptr<SyncMediaEngine> make_pool(const FakeRtpengine& first, const FakeRtpengine& second,
                                           const std::string& settings = "timeout_ms: 50\nattempts: 2") {
  auto logger = std::make_shared<MockLogger>();
  auto url = std::make_shared<types::URL>(engine_name(first));

  auto engine = std::make_shared<SyncMediaEngine>(std::make_shared<RtpengineMediaEngine>(logger, url));
  EXPECT_TRUE(engine->configure(YAML::Load(settings + "\nengines: [\"127.0.0.1:" + std::to_string(second.port()) + "\"]"), Config(logger)));

  return engine;
}

std::shared_ptr<Call> make_call_with_id(const std::string& id) {
  auto call = make_call();
  call->id = id;
  for (auto& participant : call->participants) participant.dialog->call_id = id;
  return call;
}

std::size_t offers_to(const FakeRtpengine& fake) {
  std::size_t count = 0;
  for (const auto& request : fake.requests()) count += request.string_at("command") == "offer" ? 1 : 0;
  return count;
}

}  // namespace

// The engine that anchored a call is recorded on it, so every later request for the call, from any node, goes to
// the engine that holds its ports.
TEST(RtpengineMediaEngineTest, ACallIsRecordedOnTheEngineThatAnchoredItAndStaysThere) {
  FakeRtpengine first;
  FakeRtpengine second;
  for (auto* fake : {&first, &second}) {
    fake->answer("ping", pong());
    fake->answer("offer", ok_with_sdp(kOffer));
    fake->answer("answer", ok_with_sdp(kOffer));
  }

  auto engine = make_pool(first, second);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();
  Flags flags;
  flags.participant = 0;
  ASSERT_TRUE(engine->offer(call, kOffer, flags).ok);

  const auto& holder = call->media_engine == engine_name(first) ? first : second;
  const auto& other = &holder == &first ? second : first;
  ASSERT_TRUE(call->media_engine == engine_name(first) || call->media_engine == engine_name(second)) << call->media_engine;

  Flags answering;
  answering.participant = 1;
  ASSERT_TRUE(engine->answer(call, kOffer, answering).ok);
  EXPECT_TRUE(engine->release(call));

  EXPECT_TRUE(holder.last("answer").has_value());
  EXPECT_TRUE(holder.last("delete").has_value());
  EXPECT_FALSE(other.last("answer").has_value());
  EXPECT_FALSE(other.last("delete").has_value());

  engine->close();
}

// A node that never saw the call, reading it from the datastore, reaches the same engine.
TEST(RtpengineMediaEngineTest, ACallRecordedOnAnEngineIsReleasedThereByAnyNode) {
  FakeRtpengine first;
  FakeRtpengine second;
  first.answer("ping", pong());
  second.answer("ping", pong());

  auto engine = make_pool(first, second);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();
  call->media_engine = engine_name(second);
  EXPECT_TRUE(engine->release(call));

  EXPECT_TRUE(second.last("delete").has_value());
  EXPECT_FALSE(first.last("delete").has_value());

  engine->close();
}

// New calls are spread over the engines, and the choice depends on the call alone, so it is the same on every node.
TEST(RtpengineMediaEngineTest, NewCallsAreSpreadOverEveryEngine) {
  FakeRtpengine first;
  FakeRtpengine second;
  for (auto* fake : {&first, &second}) {
    fake->answer("ping", pong());
    fake->answer("offer", ok_with_sdp(kOffer));
  }

  auto engine = make_pool(first, second);
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  for (int i = 0; i < 20; ++i) ASSERT_TRUE(engine->offer(make_call_with_id("spread-" + std::to_string(i) + "@example.com"), kOffer, flags).ok);

  EXPECT_GT(offers_to(first), 0u);
  EXPECT_GT(offers_to(second), 0u);
  EXPECT_EQ(offers_to(first) + offers_to(second), 20u);

  engine->close();
}

// An engine that stops answering costs the call it was asked about one timeout; that call and every later one go
// to an engine that answers.
TEST(RtpengineMediaEngineTest, AnEngineThatStopsAnsweringIsPassedOverForNewCalls) {
  FakeRtpengine first;
  FakeRtpengine second;
  for (auto* fake : {&first, &second}) {
    fake->answer("ping", pong());
    fake->answer("offer", ok_with_sdp(kOffer));
  }

  auto engine = make_pool(first, second);
  ASSERT_TRUE(engine->connect());

  first.swallow(1000);

  Flags flags;
  flags.participant = 0;
  for (int i = 0; i < 10; ++i) {
    auto call = make_call_with_id("over-" + std::to_string(i) + "@example.com");
    ASSERT_TRUE(engine->offer(call, kOffer, flags).ok) << i;
    EXPECT_EQ(call->media_engine, engine_name(second));
  }

  // Asked once, for attempts datagrams, and not again.
  EXPECT_LE(offers_to(first), 2u);
  EXPECT_TRUE(engine->is_connected());

  engine->close();
}

// A call already anchored cannot move: its ports are on the engine that went quiet.
TEST(RtpengineMediaEngineTest, ACallOnAnEngineThatStoppedAnsweringIsNotMoved) {
  FakeRtpengine first;
  FakeRtpengine second;
  for (auto* fake : {&first, &second}) {
    fake->answer("ping", pong());
    fake->answer("offer", ok_with_sdp(kOffer));
  }

  auto engine = make_pool(first, second);
  ASSERT_TRUE(engine->connect());

  first.swallow(1000);

  auto call = make_call();
  call->media_engine = engine_name(first);

  Flags flags;
  flags.participant = 0;
  EXPECT_FALSE(engine->offer(call, kOffer, flags).ok);
  EXPECT_EQ(call->media_engine, engine_name(first));
  EXPECT_EQ(offers_to(second), 0u);

  engine->close();
}

// The pool is pinged, and an engine that answers again takes calls again.
TEST(RtpengineMediaEngineTest, AnEngineThatAnswersAgainTakesCallsAgain) {
  FakeRtpengine first;
  FakeRtpengine second;
  for (auto* fake : {&first, &second}) {
    fake->answer("ping", pong());
    fake->answer("offer", ok_with_sdp(kOffer));
  }

  auto engine = make_pool(first, second, "timeout_ms: 50\nattempts: 2\nping_interval: 1");
  ASSERT_TRUE(engine->connect());

  // Down: every new call goes to the second.
  first.swallow(1000);
  Flags flags;
  flags.participant = 0;
  for (int i = 0; i < 10; ++i) ASSERT_TRUE(engine->offer(make_call_with_id("back-" + std::to_string(i) + "@example.com"), kOffer, flags).ok);
  const auto while_down = offers_to(first);

  first.swallow(0);
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));

  for (int i = 0; i < 10; ++i) ASSERT_TRUE(engine->offer(make_call_with_id("back-" + std::to_string(i) + "@example.com"), kOffer, flags).ok);
  EXPECT_GT(offers_to(first), while_down);

  engine->close();
}

// One engine answering is enough to serve; the rest are tried again by the pings.
TEST(RtpengineMediaEngineTest, ConnectSucceedsWhileAnyEngineAnswers) {
  FakeRtpengine first;
  FakeRtpengine second;
  first.swallow(1000);
  second.answer("ping", pong());

  auto engine = make_pool(first, second);
  EXPECT_TRUE(engine->connect());
  EXPECT_TRUE(engine->is_connected());

  engine->close();
}

TEST(RtpengineMediaEngineTest, ConnectFailsWhenNoEngineAnswers) {
  FakeRtpengine first;
  FakeRtpengine second;
  first.swallow(1000);
  second.swallow(1000);

  auto engine = make_pool(first, second);
  EXPECT_FALSE(engine->connect());
  EXPECT_FALSE(engine->is_connected());
}

// rtpengine.engines alone is a pool; the URL needs no host then.
TEST(RtpengineMediaEngineTest, EnginesAloneNeedNoHostInTheUrl) {
  auto logger = std::make_shared<MockLogger>();
  auto engine = std::make_shared<RtpengineMediaEngine>(logger, std::make_shared<types::URL>("rtpengine://"));

  EXPECT_TRUE(engine->configure(YAML::Load("engines: [\"10.0.0.5:2223\", \"10.0.0.6\"]"), Config(logger)));
}

// A call recorded on an engine this node does not have is not guessed at: another engine would delete nothing,
// or the wrong call's ports.
TEST(RtpengineMediaEngineTest, ACallRecordedOnAnEngineOutsideThePoolIsRefused) {
  FakeRtpengine fake;
  fake.answer("ping", pong());

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto call = make_call();
  call->media_engine = "rtpengine://192.0.2.77:2223";

  EXPECT_FALSE(engine->release(call));
  EXPECT_FALSE(engine->query_result(call).ok);
  EXPECT_FALSE(fake.last("delete").has_value());

  engine->close();
}

// An engine that holds nothing for the call says so, which is how a node tells a call whose media has gone from one
// it cannot see.
TEST(RtpengineMediaEngineTest, AQueryForACallTheEngineDoesNotHoldSaysSo) {
  FakeRtpengine fake;
  fake.answer("ping", pong());
  fake.answer("query", Bencode::dictionary({{"result", Bencode(std::string("error"))}, {"error-reason", Bencode(std::string("Unknown call-id"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto held = engine->query_result(make_call());
  ASSERT_TRUE(held.ok) << held.error;

  const auto document = boost::json::parse(held.value).as_object();
  ASSERT_TRUE(document.contains("held"));
  EXPECT_FALSE(document.at("held").as_bool());

  engine->close();
}

// Key presses are converted when the two legs send them differently. A leg that sends events is answered with
// telephone-event whatever the far leg takes, or it may not send them (RFC 3264 section 6.1): consume keeps it from
// the far leg and converts, accept offers it on and takes it back when refused, and strip would do neither. A leg that
// sends INFO has telephone-event offered on for it, unless the far leg is set to tones.
TEST(RtpengineMediaEngineTest, KeyPressesAreConvertedWhenTheLegsDiffer) {
  using Dtmf = types::MediaPolicy::Dtmf;
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp(kOffer));
  fake.answer("answer", ok_with_sdp(kOffer));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto offer = [&](std::optional<Dtmf> from, std::optional<Dtmf> to) {
    Flags flags;
    flags.participant = 0;
    flags.dtmf_from = from;
    flags.dtmf_to = to;
    EXPECT_TRUE(engine->offer(make_call(), kOffer, flags).ok);
    auto request = fake.last("offer");
    EXPECT_TRUE(request.has_value());
    return *request;
  };
  auto has_flag = [](const Bencode& request, const std::string& name) {
    const auto* flags = request.find("flags");
    if (flags == nullptr) return false;
    for (const auto& value : flags->values()) {
      if (value.string() == name) return true;
    }
    return false;
  };
  auto codec = [](const Bencode& request, const std::string& key) {
    const auto* codec = request.find("codec");
    const auto* list = codec == nullptr ? nullptr : codec->find(key);
    return list != nullptr && list->values().size() == 1 && list->values()[0].string() == "telephone-event";
  };

  auto request = offer(Dtmf::Rfc4733, Dtmf::Inband);
  EXPECT_TRUE(codec(request, "consume"));
  EXPECT_FALSE(codec(request, "strip"));
  EXPECT_FALSE(has_flag(request, "inject DTMF"));

  request = offer(Dtmf::Inband, Dtmf::Rfc4733);
  EXPECT_TRUE(codec(request, "transcode"));

  request = offer(Dtmf::Info, Dtmf::Rfc4733);
  EXPECT_TRUE(has_flag(request, "inject DTMF"));
  EXPECT_TRUE(codec(request, "transcode"));

  request = offer(Dtmf::Info, std::nullopt);
  EXPECT_TRUE(has_flag(request, "inject DTMF"));
  EXPECT_TRUE(codec(request, "transcode")) << "a far leg on auto can only take events it is offered";

  request = offer(Dtmf::Info, Dtmf::Inband);
  EXPECT_TRUE(has_flag(request, "inject DTMF"));
  EXPECT_EQ(request.find("codec"), nullptr) << "the far leg takes tones";

  request = offer(Dtmf::Rfc4733, Dtmf::Info);
  EXPECT_TRUE(has_flag(request, "inject DTMF"));
  EXPECT_TRUE(has_flag(request, "block DTMF"));
  EXPECT_TRUE(codec(request, "accept"));
  EXPECT_EQ(request.string_at("DTMF-security"), "silence") << "blocking alone still plays the events as tones";

  request = offer(Dtmf::Inband, Dtmf::Info);
  EXPECT_TRUE(has_flag(request, "detect DTMF")) << "tones are listened for only when asked";
  EXPECT_EQ(request.string_at("DTMF-security"), "silence");
  EXPECT_EQ(request.find("codec"), nullptr);

  request = offer(Dtmf::Rfc4733, Dtmf::Rfc4733);
  EXPECT_EQ(request.find("flags"), nullptr) << "the legs agree";
  EXPECT_EQ(request.find("codec"), nullptr);

  request = offer(Dtmf::Rfc4733, std::nullopt);
  EXPECT_EQ(request.find("flags"), nullptr) << "the far leg is not known yet";

  // The answer carries the injection flag too, as rtpengine requires.
  Flags flags;
  flags.participant = 1;
  flags.dtmf_from = Dtmf::Rfc4733;
  flags.dtmf_to = Dtmf::Info;
  ASSERT_TRUE(engine->answer(make_call(), kOffer, flags).ok);
  auto answer = fake.last("answer");
  ASSERT_TRUE(answer.has_value());
  EXPECT_TRUE(has_flag(*answer, "inject DTMF"));
  EXPECT_TRUE(has_flag(*answer, "block DTMF"));
  EXPECT_EQ(answer->string_at("DTMF-security"), "silence");
  EXPECT_NE(answer->find("delay-buffer"), nullptr) << "rtpengine silences only what leaves its delay buffer";
  EXPECT_EQ(answer->find("codec"), nullptr) << "what is offered on is settled by the offer";

  engine->close();
}

// rtpengine applies a block to the media the party has, and in a new call's offer it has none yet, so the block on
// what the caller sends towards a callee that speaks INFO is set again, by its own command, once that callee answers.
TEST(RtpengineMediaEngineTest, TheCallersKeyPressesAreBlockedOnceAnInfoCalleeAnswers) {
  using Dtmf = types::MediaPolicy::Dtmf;
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("answer", ok_with_sdp(kOffer));
  fake.answer("block DTMF", Bencode::dictionary({{"result", Bencode(std::string("ok"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());

  auto answer = [&](Dtmf from, Dtmf to) {
    Flags flags;
    flags.participant = 1;
    flags.dtmf_from = from;
    flags.dtmf_to = to;
    return engine->answer(make_call(), kOffer, flags);
  };
  auto detects = [](const Bencode& request) {
    const auto* flags = request.find("flags");
    if (flags == nullptr) return false;
    for (const auto& value : flags->values()) {
      if (value.string() == "detect DTMF") return true;
    }
    return false;
  };

  ASSERT_TRUE(answer(Dtmf::Info, Dtmf::Info).ok);
  ASSERT_TRUE(answer(Dtmf::Rfc4733, Dtmf::Info).ok);
  EXPECT_FALSE(fake.last("block DTMF").has_value()) << "the callee takes no INFO, or the legs agree";

  ASSERT_TRUE(answer(Dtmf::Info, Dtmf::Rfc4733).ok);
  auto block = fake.last("block DTMF");
  ASSERT_TRUE(block.has_value());
  EXPECT_EQ(block->string_at("call-id"), "call-1@example.com");
  EXPECT_EQ(block->string_at("from-tag"), "alice-tag") << "the caller is who sends them";
  EXPECT_EQ(block->string_at("DTMF-security"), "silence");
  const auto* delay = block->find("delay-buffer");
  ASSERT_NE(delay, nullptr);
  EXPECT_GT(delay->integer(), 0);
  EXPECT_FALSE(detects(*block));

  ASSERT_TRUE(answer(Dtmf::Info, Dtmf::Inband).ok);
  EXPECT_TRUE(detects(*fake.last("block DTMF"))) << "the command sets detection too, and would turn it off";

  // The call is answered whether or not rtpengine takes the block.
  fake.answer("block DTMF", Bencode::dictionary({{"result", Bencode(std::string("error"))}, {"error-reason", Bencode(std::string("no"))}}));
  EXPECT_TRUE(answer(Dtmf::Info, Dtmf::Rfc4733).ok);

  engine->close();
}

// Key presses by INFO are played into the media: one "play DTMF" per digit, named by the participant's own tag
// as the end the event comes from, with the length the INFO gave, clamped to what rtpengine takes.
TEST(RtpengineMediaEngineTest, KeyPressesArePlayedInOneDigitAtATime) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto engine = make_engine(fake);
  ASSERT_TRUE(engine->connect());
  EXPECT_TRUE(engine->capabilities().dtmf);

  ASSERT_TRUE(engine->play_dtmf(make_call(), 0, "5*", std::chrono::milliseconds(50)).ok);

  std::vector<Bencode> plays;
  for (const auto& request : fake.requests()) {
    if (request.string_at("command") == "play DTMF") plays.push_back(request);
  }
  ASSERT_EQ(plays.size(), 2u);
  EXPECT_EQ(plays[0].string_at("call-id"), "call-1@example.com");
  EXPECT_EQ(plays[0].string_at("from-tag"), "alice-tag");
  EXPECT_EQ(plays[0].string_at("code"), "5");
  EXPECT_EQ(plays[1].string_at("code"), "*");
  const auto* duration = plays[0].find("duration");
  ASSERT_NE(duration, nullptr);
  EXPECT_EQ(duration->integer(), 100) << "rtpengine takes no less";

  engine->close();
}

// With rtpengine.dtmf_events set, the driver listens there, names it on the offer towards a leg that speaks INFO
// (DTMF-log-dest, with the far leg's own events blocked), and turns each JSON datagram rtpengine sends into a key
// press for the listener.
TEST(RtpengineMediaEngineTest, KeyPressesRtpengineHearsAreReportedToTheListener) {
  using Dtmf = types::MediaPolicy::Dtmf;
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp(kOffer));
  fake.answer("answer", ok_with_sdp(kOffer));

  auto engine = make_engine(fake, "timeout_ms: 100\nattempts: 3\ndtmf_events: 127.0.0.1:0");

  std::atomic<bool> heard{false};
  media::MediaEngine::DtmfEvent pressed;
  std::mutex mutex;
  EXPECT_TRUE(engine->driver()->dtmf_listen([&](media::MediaEngine::DtmfEvent event) {
    std::lock_guard<std::mutex> lock(mutex);
    pressed = std::move(event);
    heard = true;
  }));
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  flags.dtmf_from = Dtmf::Rfc4733;
  flags.dtmf_to = Dtmf::Info;
  ASSERT_TRUE(engine->offer(make_call(), kOffer, flags).ok);

  auto request = fake.last("offer");
  ASSERT_TRUE(request.has_value());
  const auto destination = request->string_at("DTMF-log-dest");
  ASSERT_NE(destination.find("127.0.0.1:"), std::string::npos) << destination;
  const auto* names = request->find("flags");
  ASSERT_NE(names, nullptr);
  bool blocked = false;
  for (const auto& value : names->values()) blocked = blocked || value.string() == "block DTMF";
  EXPECT_TRUE(blocked);

  // A caller that speaks INFO is told of the callee's key presses too, which only the answer can ask for.
  Flags answering;
  answering.participant = 1;
  answering.dtmf_from = Dtmf::Rfc4733;
  answering.dtmf_to = Dtmf::Info;
  ASSERT_TRUE(engine->answer(make_call(), kOffer, answering).ok);
  EXPECT_EQ(fake.last("answer")->string_at("DTMF-log-dest"), destination);

  // What daemon/dtmf.c sends, to where the offer said.
  const auto port = static_cast<std::uint16_t>(std::stoi(destination.substr(destination.rfind(':') + 1)));
  boost::asio::io_context io;
  boost::asio::ip::udp::socket socket(io, boost::asio::ip::udp::endpoint(boost::asio::ip::udp::v4(), 0));
  const std::string datagram =
      R"({"callid":"call-1@example.com","source_tag":"alice-tag","tags":["alice-tag","bob-tag"],"type":"DTMF","timestamp":1,)"
      R"("source_ip":"192.0.2.10","event":11,"duration":120,"volume":10})";
  socket.send_to(boost::asio::buffer(datagram), boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port));

  ASSERT_TRUE(waitForCondition(heard, std::chrono::seconds(2)));
  std::lock_guard<std::mutex> lock(mutex);
  EXPECT_EQ(pressed.call_id, "call-1@example.com");
  EXPECT_EQ(pressed.source_tag, "alice-tag");
  EXPECT_EQ(pressed.digit, '#');
  EXPECT_EQ(pressed.duration, std::chrono::milliseconds(120));

  engine->close();
}

// Without the setting the driver reports no key presses, and an offer names no destination.
TEST(RtpengineMediaEngineTest, WithoutAnEventsAddressNoKeyPressIsReported) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));
  fake.answer("offer", ok_with_sdp(kOffer));

  auto engine = make_engine(fake);
  EXPECT_FALSE(engine->driver()->dtmf_listen([](media::MediaEngine::DtmfEvent) {}));
  ASSERT_TRUE(engine->connect());

  Flags flags;
  flags.participant = 0;
  flags.dtmf_from = types::MediaPolicy::Dtmf::Rfc4733;
  flags.dtmf_to = types::MediaPolicy::Dtmf::Info;
  ASSERT_TRUE(engine->offer(make_call(), kOffer, flags).ok);
  EXPECT_EQ(fake.last("offer")->find("DTMF-log-dest"), nullptr);

  engine->close();
}

// Review finding 33: a reply is the engine's only if it comes from the engine. One with the right cookie from any other
// address is dropped, and the request still waits for, and here times out without, the engine's own answer.
TEST(RtpengineMediaEngineTest, AReplyFromAnywhereButTheEngineIsDropped) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto engine = make_engine(fake, "timeout_ms: 150\nattempts: 2");
  ASSERT_TRUE(engine->connect());
  const auto before = fake.count();

  // The engine hears the request and says nothing; a forger who saw the cookie answers from elsewhere.
  fake.swallow(2);
  std::thread forger([&fake, before]() {
    for (int i = 0; i < 100 && fake.count() <= before; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto cookie = fake.cookies().at(before);
    boost::asio::io_context io;
    boost::asio::ip::udp::socket socket(io, boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
    const auto forged = cookie + " " + Bencode::dictionary({{"result", Bencode(std::string("ok"))}}).encode();
    socket.send_to(boost::asio::buffer(forged), fake.client());
  });

  EXPECT_FALSE(engine->release(make_call())) << "the forged ok was taken as the engine's";
  forger.join();

  engine->close();
}

// Review finding 35: an engine named by a host name is looked up with async_resolve, never a blocking resolve on the
// strand, and the pool is set up once it has an address.
TEST(RtpengineMediaEngineTest, AnEngineNamedByAHostNameIsLookedUpAndUsed) {
  FakeRtpengine fake;
  fake.answer("ping", Bencode::dictionary({{"result", Bencode(std::string("pong"))}}));

  auto logger = std::make_shared<MockLogger>();
  auto url = std::make_shared<types::URL>("rtpengine://localhost:" + std::to_string(fake.port()));
  auto engine = std::make_shared<SyncMediaEngine>(std::make_shared<RtpengineMediaEngine>(logger, url));
  ASSERT_TRUE(engine->configure(YAML::Load("timeout_ms: 200\nattempts: 2"), Config(logger)));

  ASSERT_TRUE(engine->connect());
  EXPECT_TRUE(fake.last("ping").has_value());

  engine->close();
}
