//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "cli_check.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/write.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <thread>

#include "cli.h"
#include "config.h"
#include "datastores/datastore_drivers.h"
#include "datastores/memory_datastore.h"
#include "dns/sip_locator.h"
#include "events/event_system_drivers.h"
#include "events/topics.h"
#include "global_io_context.h"
#include "helpers/ec_authority_helper.h"
#include "helpers/fake_resolver_helper.h"
#include "helpers/peer_transport_helper.h"
#include "helpers/sync_datastore_helper.h"
#include "media/media_engine_drivers.h"
#include "mocks/logger_mock.h"
#include "policy/policy_drivers.h"
#include "stun.h"
#include "types/trunk.h"

using namespace athenasip;

namespace {

// Runs a driver's connect to completion on a private io_context, as main does for --check.
plugins::Status wait_for(const std::function<void(plugins::Executor, plugins::StatusHandler)>& start) {
  boost::asio::io_context io;
  auto status = plugins::Status::failure("the driver never answered");

  start(io.get_executor(), [&status](plugins::Status answered) { status = std::move(answered); });
  io.run_for(std::chrono::seconds(5));

  return status;
}

struct CheckFixture {
  std::shared_ptr<MockLogger> logger = std::make_shared<MockLogger>();
  std::shared_ptr<Config> config = std::make_shared<Config>(logger);

  CheckFixture() {
    datastores::register_builtin_datastores(logger);
    events::register_builtin_event_systems(logger);
    media::register_builtin_media_engines(logger);
    policy::register_builtin_policies(logger);

    config->sip_node_id = "test-node";
    config->db_url = "memory://";
    config->events_url = "local://";
    config->media_url = "builtin://";
  }

  PeerTransportFixture peers;

  std::vector<cli::CheckLine> run() { return cli::check(logger, config, wait_for, peers.transport); }

  static const cli::CheckLine* find(const std::vector<cli::CheckLine>& lines, const std::string& what) {
    for (const auto& line : lines) {
      if (line.what == what) return &line;
    }
    return nullptr;
  }
};

}  // namespace

// The default drivers (memory, local, builtin) need nothing external and pass.
TEST(CliCheckTest, ANodeThatNeedsNothingExternalPasses) {
  CheckFixture f;

  const auto lines = f.run();

  ASSERT_NE(CheckFixture::find(lines, "datastore"), nullptr);
  ASSERT_NE(CheckFixture::find(lines, "events"), nullptr);
  ASSERT_NE(CheckFixture::find(lines, "media"), nullptr);
  EXPECT_TRUE(cli::passed(lines)) << cli::report(lines);
}

// Each push service accepted with RSA as a named exception is said, as a warning that does not fail the check.
TEST(CliCheckTest, APushServiceThatNeedsRsaIsAWarning) {
  CheckFixture f;
  f.config->push_urls = {"apns://", "webpush://"};

  const auto lines = f.run();

  const auto* apns = CheckFixture::find(lines, "push apns");
  ASSERT_NE(apns, nullptr) << cli::report(lines);
  EXPECT_TRUE(apns->ok);
  EXPECT_TRUE(apns->warning);
  ASSERT_NE(CheckFixture::find(lines, "push webpush"), nullptr);
  EXPECT_TRUE(cli::passed(lines)) << cli::report(lines);
  EXPECT_NE(cli::report(lines).find("warn  push apns"), std::string::npos) << cli::report(lines);
}

// A listener's RSA certificate fails the check, saying it is RSA rather than that the files cannot be read.
TEST(CliCheckTest, AnRsaListenerCertificateFailsWithTheReason) {
  CheckFixture f;
  f.config->tls_enable = true;
  f.config->tls_cert_pem_filename = std::string(ATHENA_TEST_SOURCE_DIR) + "/tls/rsa-test.cer";
  f.config->tls_key_pem_filename = std::string(ATHENA_TEST_SOURCE_DIR) + "/tls/rsa-test.key";

  const auto lines = f.run();

  const auto* certificate = CheckFixture::find(lines, "tls certificate");
  ASSERT_NE(certificate, nullptr) << cli::report(lines);
  EXPECT_FALSE(certificate->ok);
  EXPECT_NE(certificate->detail.find("RSA is refused"), std::string::npos) << certificate->detail;
}

// An unknown driver scheme fails its own line; the remaining checks still run.
TEST(CliCheckTest, AnUnknownDriverFailsAndTheRestIsStillTried) {
  CheckFixture f;
  f.config->db_url = "carrier-pigeon://loft";

  const auto lines = f.run();

  const auto* datastore = CheckFixture::find(lines, "datastore");
  ASSERT_NE(datastore, nullptr);
  EXPECT_FALSE(datastore->ok);
  EXPECT_NE(datastore->detail.find("carrier-pigeon"), std::string::npos);

  const auto* media = CheckFixture::find(lines, "media");
  ASSERT_NE(media, nullptr);
  EXPECT_TRUE(media->ok);

  EXPECT_FALSE(cli::passed(lines));
}

namespace {

// A third-party datastore built before presence: everything but the presence operations.
class NoPresenceDatastore : public datastores::MemoryDatastore {
 public:
  using MemoryDatastore::MemoryDatastore;
  bool supports_presence() const override { return false; }
};

}  // namespace

// docs/design/presence.md: presence is on by default and both canonical stores hold it.
TEST(CliCheckTest, PresenceOnACanonicalStorePasses) {
  CheckFixture f;

  const auto lines = f.run();

  const auto* presence = CheckFixture::find(lines, "presence");
  ASSERT_NE(presence, nullptr);
  EXPECT_TRUE(presence->ok) << presence->detail;
}

// On a datastore that cannot hold it, the node turns presence off; --check says so before it is found by a desk phone
// whose key never lights, and says how to make the configuration say what will happen.
TEST(CliCheckTest, PresenceOnADatastoreThatCannotHoldItFails) {
  CheckFixture f;
  datastores::Datastore::register_driver<NoPresenceDatastore>(f.logger, "nopresence");
  f.config->db_url = "nopresence://";

  const auto lines = f.run();

  const auto* presence = CheckFixture::find(lines, "presence");
  ASSERT_NE(presence, nullptr);
  EXPECT_FALSE(presence->ok);
  EXPECT_NE(presence->detail.find("presence.enable: false"), std::string::npos) << presence->detail;
}

// With presence off there is nothing to hold.
TEST(CliCheckTest, PresenceOffIsNotChecked) {
  CheckFixture f;
  datastores::Datastore::register_driver<NoPresenceDatastore>(f.logger, "nopresence");
  f.config->db_url = "nopresence://";
  f.config->presence_enable = false;

  const auto lines = f.run();

  EXPECT_EQ(CheckFixture::find(lines, "presence"), nullptr);
  EXPECT_TRUE(cli::passed(lines)) << cli::report(lines);
}

// A certificate file a TLS listener needs and cannot read fails the check.
TEST(CliCheckTest, AMissingCertificateIsFound) {
  CheckFixture f;
  f.config->http_tls_enable = true;
  f.config->http_tls_cert_pem_filename = "/nowhere/admin.cer";
  f.config->http_tls_key_pem_filename = "/nowhere/admin.key";

  const auto lines = f.run();

  const auto* certificate = CheckFixture::find(lines, "http certificate");
  ASSERT_NE(certificate, nullptr);
  EXPECT_FALSE(certificate->ok);
  EXPECT_FALSE(cli::passed(lines));
}

// A cluster's first node has no peers, which is not a failure.
TEST(CliCheckTest, AClusterOfOneHasNoPeersAndStillPasses) {
  CheckFixture f;
  f.config->peers_enable = true;

  const auto lines = f.run();

  const auto* peers = CheckFixture::find(lines, "peers");
  ASSERT_NE(peers, nullptr);
  EXPECT_TRUE(peers->ok);
}

// Passwords in driver URLs are redacted from the report.
TEST(CliCheckTest, APasswordInAUrlIsNotPrinted) {
  EXPECT_EQ(cli::redacted("memory://"), "memory://");

  const auto shown = cli::redacted("redis://:hunter2@127.0.0.1:6379/3");
  EXPECT_EQ(shown.find("hunter2"), std::string::npos) << shown;
  EXPECT_NE(shown.find("127.0.0.1"), std::string::npos) << shown;
}

TEST(CliCheckTest, TheFlagIsRead) {
  const char* argv[] = {"athenasip", "--check"};
  const auto options = cli::parse(2, const_cast<char**>(argv));

  EXPECT_TRUE(options.ok);
  EXPECT_TRUE(options.check);
}

namespace {

// A STUN server on loopback, on its own thread, that says whoever asks is at 203.0.113.7, or at the address given.
struct StunResponder {
  boost::asio::io_context io;
  boost::asio::ip::udp::socket socket{io, boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)};
  std::thread thread;

  explicit StunResponder(const std::string& sees = "203.0.113.7") {
    thread = std::thread([this, sees]() {
      std::string request(2048, '\0');
      boost::asio::ip::udp::endpoint from;
      boost::system::error_code ec;
      socket.non_blocking(true);
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (std::chrono::steady_clock::now() < until) {
        const auto size = socket.receive_from(boost::asio::buffer(request), from, 0, ec);
        if (!ec) {
          request.resize(size);
          if (auto response = stun::binding_response(request, boost::asio::ip::make_address(sees), 40000)) {
            socket.send_to(boost::asio::buffer(*response), from, 0, ec);
          }
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    });
  }

  ~StunResponder() { thread.join(); }

  std::string url() { return "stun:127.0.0.1:" + std::to_string(socket.local_endpoint().port()); }
};

}  // namespace

// The address a stun: server sees is reported, so an operator knows what sip.public_address should be.
TEST(CliCheckTest, ReportsTheAddressAStunServerSees) {
  CheckFixture f;
  StunResponder stun;
  f.config->ice_servers.push_back({stun.url()});

  const auto lines = f.run();

  const auto* address = CheckFixture::find(lines, "public address");
  ASSERT_NE(address, nullptr);
  EXPECT_TRUE(address->ok);
  EXPECT_NE(address->detail.find("203.0.113.7"), std::string::npos) << address->detail;
}

// A sip.public_address that is not what the world sees is the likely mistake, and fails the check.
TEST(CliCheckTest, APublicAddressTheStunServerDisagreesWithFails) {
  CheckFixture f;
  StunResponder stun;
  f.config->ice_servers.push_back({stun.url()});
  f.config->sip_public_address = "198.51.100.1";

  const auto lines = f.run();

  const auto* address = CheckFixture::find(lines, "public address");
  ASSERT_NE(address, nullptr);
  EXPECT_FALSE(address->ok) << address->detail;
}

// A router that hairpins answers a STUN request to the node's own public name from its inside address, so the
// server "sees" a private address. That is not the public address being wrong, and the check says so instead of
// failing it (found on a node behind a home router).
TEST(CliCheckTest, APrivateAddressFromTheStunServerIsAHairpinNotAFailure) {
  CheckFixture f;
  StunResponder stun("10.102.1.1");
  f.config->ice_servers.push_back({stun.url()});
  f.config->sip_public_address = "198.51.100.1";

  const auto lines = f.run();

  const auto* address = CheckFixture::find(lines, "public address");
  ASSERT_NE(address, nullptr);
  EXPECT_TRUE(address->ok) << address->detail;
  EXPECT_NE(address->detail.find("10.102.1.1"), std::string::npos) << address->detail;
  EXPECT_NE(address->detail.find("inside"), std::string::npos) << address->detail;
}

// What peers found when they tried this node is reported: a listener none can reach fails, since peers will not
// forward to it. Runs against a real broker, which keeps the peer's status retained; skips without
// ATHENA_TEST_MQTT_URL.
TEST(CliCheckTest, SaysWhetherPeersReachThisNode) {
  const char* broker = std::getenv("ATHENA_TEST_MQTT_URL");
  if (broker == nullptr) GTEST_SKIP() << "ATHENA_TEST_MQTT_URL is not set";

  CheckFixture f;
  const auto url = std::string(broker) + "?prefix=check-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "/";

  auto publisher = events::EventSystem::create_driver(f.logger, url);
  ASSERT_NE(publisher, nullptr);
  f.config->sip_node_id = "node-b-publisher";
  ASSERT_TRUE(publisher->configure(f.config->plugin_root("events", "mqtt"), *f.config));
  f.config->sip_node_id = "test-node";
  std::promise<plugins::Status> connecting;
  auto connected_future = connecting.get_future();
  publisher->connect(detail::get_global_io_context().get_executor(), [&connecting](plugins::Status status) { connecting.set_value(std::move(status)); });
  const auto connected = connected_future.get();
  ASSERT_TRUE(connected.ok) << connected.error;
  publisher->publish_state(events::topics::node_status("node-b"),
                           R"({"status":"ok","node":"node-b","version":"1.0.0","at":"2026-10-04T10:00:00Z","transports":[],)"
                           R"("cluster_probes":[{"node":"test-node","reached":false}]})");
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  publisher->close();

  f.config->events_url = url;
  f.config->peers_enable = true;

  // As main runs it: a driver that keeps working after connecting, as MQTT does, needs an executor that outlives
  // the connect.
  const auto connect_and_wait = [](const std::function<void(plugins::Executor, plugins::StatusHandler)>& start) {
    std::promise<plugins::Status> promise;
    auto future = promise.get_future();
    start(detail::get_global_io_context().get_executor(), [&promise](plugins::Status status) { promise.set_value(std::move(status)); });
    return future.get();
  };
  const auto lines = cli::check(f.logger, f.config, connect_and_wait, f.peers.transport);

  const auto* reached = CheckFixture::find(lines, "reached by peers");
  ASSERT_NE(reached, nullptr) << cli::report(lines);
  EXPECT_FALSE(reached->ok);
  EXPECT_NE(reached->detail.find("node-b"), std::string::npos) << reached->detail;
}

// The cluster's certificates are ML-DSA-65 only (Decisions, 2026-12-24): --check names each file of a cluster made
// before that, so the operator knows to make a new authority before the node refuses to start.
TEST(CliCheckTest, AnEcClusterCertificateAndAuthorityFailTheCheckByName) {
  const auto root = std::filesystem::temp_directory_path() / ("athenasip-check-ec-" + std::to_string(::getpid()));
  EcAuthority authority(root);
  authority.issue("node-a", "DNS:node-a");

  CheckFixture f;
  f.config->peers_enable = true;
  f.config->peers_ca = authority.file("ca.crt");
  f.config->peers_certificate = authority.file("node-a.crt");
  f.config->peers_key = authority.file("node-a.key");
  const auto lines = f.run();

  std::error_code ignored;
  std::filesystem::remove_all(root, ignored);

  for (const std::string what : {"cluster certificate", "cluster CA"}) {
    const auto* checked = CheckFixture::find(lines, what);
    ASSERT_NE(checked, nullptr) << what << "\n" << cli::report(lines);
    EXPECT_FALSE(checked->ok) << what;
    EXPECT_NE(checked->detail.find("ML-DSA-65"), std::string::npos) << checked->detail;
    EXPECT_NE(checked->detail.find("--ca-init"), std::string::npos) << checked->detail;
  }
}

// lua:// loads its scripts at --check, so one that does not compile is found there, with its file and line.
TEST(CliCheckTest, AScriptThatDoesNotCompileFailsTheCheckWithItsLine) {
  const auto root = std::filesystem::temp_directory_path() / ("athenasip-check-" + std::to_string(::getpid()));
  std::filesystem::create_directories(root / "scripts");
  std::ofstream(root / "scripts" / "main.lua") << "-- routing\nfunction route(request\n";
  std::ofstream(root / "config.yaml") << "sip:\n  node_id: test-node\npolicy:\n  url: \"lua://\"\n  lua:\n    path: [\"" << (root / "scripts").string()
                                      << "\"]\n";

  CheckFixture f;
  ASSERT_TRUE(f.config->load_from_yaml((root / "config.yaml").string()));
  f.config->db_url = "memory://";
  f.config->events_url = "local://";
  f.config->media_url = "builtin://";

  const auto lines = f.run();
  std::filesystem::remove_all(root);

  const auto* policy = CheckFixture::find(lines, "policy");
  ASSERT_NE(policy, nullptr);
  EXPECT_FALSE(policy->ok);
  EXPECT_NE(policy->detail.find("main.lua:3"), std::string::npos) << policy->detail;
  EXPECT_FALSE(cli::passed(lines));
}

// With no main.lua of its own, lua:// runs the standard scripts, which load.
TEST(CliCheckTest, TheStandardScriptsPassTheCheck) {
  CheckFixture f;
  f.config->policy_url = "lua://";

  const auto lines = f.run();

  const auto* policy = CheckFixture::find(lines, "policy");
  ASSERT_NE(policy, nullptr);
  EXPECT_TRUE(policy->ok) << policy->detail;
}

// RFC 3263: a trunk's next hop is located as the node would locate it, its proxy before its URI, and one that
// resolves nowhere fails the check.
TEST(CliCheckTest, EachTrunkIsLocated) {
  auto logger = std::make_shared<MockLogger>();
  auto datastore = std::make_shared<datastores::MemoryDatastore>(logger, std::make_shared<types::URL>("memory://"));
  SyncDatastore store(datastore);
  ASSERT_TRUE(store.connect());

  const auto add = [&store](const std::string& name, const std::string& uri, const std::string& proxy) {
    auto trunk = std::make_shared<types::Trunk>();
    trunk->name = name;
    trunk->uri = uri;
    trunk->proxy = proxy;
    return store.trunk_create(trunk);
  };
  ASSERT_TRUE(add("acme", "sip:sip.acme.example", ""));
  ASSERT_TRUE(add("by-proxy", "sip:sip.nowhere.example", "sip:203.0.113.10:5070"));
  ASSERT_TRUE(add("gone", "sip:sip.gone.example", ""));

  auto resolver = std::make_shared<FakeResolver>();
  resolver->srv("_sip._udp.sip.acme.example", 10, 0, 5060, "edge.acme.example");
  resolver->a("edge.acme.example", "198.51.100.7");

  const auto lines = cli::check_trunks(datastore, std::make_shared<dns::SipLocator>(resolver));

  const auto* acme = CheckFixture::find(lines, "trunk acme");
  ASSERT_NE(acme, nullptr);
  EXPECT_TRUE(acme->ok) << acme->detail;
  EXPECT_NE(acme->detail.find("udp 198.51.100.7:5060"), std::string::npos) << acme->detail;

  const auto* proxy = CheckFixture::find(lines, "trunk by-proxy");
  ASSERT_NE(proxy, nullptr);
  EXPECT_TRUE(proxy->ok) << proxy->detail;
  EXPECT_NE(proxy->detail.find("203.0.113.10:5070"), std::string::npos) << proxy->detail;

  const auto* gone = CheckFixture::find(lines, "trunk gone");
  ASSERT_NE(gone, nullptr);
  EXPECT_FALSE(gone->ok) << gone->detail;
}

namespace {

// A SIP server for the probe: answers each request with `answer`, after ignoring the first `drop` of them.
struct OptionsResponder {
  boost::asio::io_context io;
  boost::asio::ip::udp::socket udp{io, boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)};
  boost::asio::ip::tcp::acceptor tcp{io, boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0)};
  std::string answer = "SIP/2.0 200 OK\r\nContent-Length: 0\r\n\r\n";
  std::atomic<int> drop{0};
  std::atomic<int> heard{0};
  std::string last;
  std::thread thread;

  void start() {
    receive();
    tcp.async_accept([this](boost::system::error_code ec, boost::asio::ip::tcp::socket socket) {
      if (ec) return;
      auto shared = std::make_shared<boost::asio::ip::tcp::socket>(std::move(socket));
      auto buffer = std::make_shared<std::array<char, 4096>>();
      shared->async_read_some(boost::asio::buffer(*buffer), [this, shared, buffer](boost::system::error_code ec, std::size_t size) {
        if (ec) return;
        last.assign(buffer->data(), size);
        heard++;
        boost::asio::write(*shared, boost::asio::buffer(answer), ec);
      });
    });
    thread = std::thread([this]() { io.run_for(std::chrono::seconds(10)); });
  }

  void receive() {
    auto from = std::make_shared<boost::asio::ip::udp::endpoint>();
    auto buffer = std::make_shared<std::array<char, 4096>>();
    udp.async_receive_from(boost::asio::buffer(*buffer), *from, [this, from, buffer](boost::system::error_code ec, std::size_t size) {
      if (ec) return;
      last.assign(buffer->data(), size);
      if (heard++ >= drop) udp.send_to(boost::asio::buffer(answer), *from, 0, ec);
      receive();
    });
  }

  ~OptionsResponder() {
    io.stop();
    if (thread.joinable()) thread.join();
  }
};

}  // namespace

// RFC 3261 17.1.2.2: over UDP an unanswered OPTIONS is sent again, and the answer counts whatever its code.
TEST(CliCheckTest, TheProbeSendsAnOptionsAndSendsAgainOverUdp) {
  OptionsResponder responder;
  responder.drop = 1;
  responder.answer = "SIP/2.0 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n";
  responder.start();

  types::Trunk trunk;
  trunk.name = "acme";
  trunk.uri = "sip:sip.acme.example";
  const auto answered = cli::options_probe(trunk, dns::Hop{"udp", "127.0.0.1", responder.udp.local_endpoint().port()});

  ASSERT_TRUE(answered.ok) << answered.error;
  EXPECT_EQ(answered.value, "407 Proxy Authentication Required") << "a challenge is the carrier answering";
  EXPECT_EQ(responder.heard, 2) << "the first was not answered, so it was sent again";
  EXPECT_EQ(responder.last.rfind("OPTIONS sip:sip.acme.example SIP/2.0\r\n", 0), 0u) << responder.last;
  EXPECT_NE(responder.last.find("Via: SIP/2.0/UDP 127.0.0.1:"), std::string::npos) << responder.last;
  EXPECT_NE(responder.last.find("CSeq: 1 OPTIONS"), std::string::npos) << responder.last;
}

TEST(CliCheckTest, TheProbeSpeaksTcp) {
  OptionsResponder responder;
  responder.start();

  types::Trunk trunk;
  trunk.name = "acme";
  trunk.uri = "sip:sip.acme.example;transport=tcp";
  const auto answered = cli::options_probe(trunk, dns::Hop{"tcp", "127.0.0.1", responder.tcp.local_endpoint().port()});

  ASSERT_TRUE(answered.ok) << answered.error;
  EXPECT_EQ(answered.value, "200 OK");
  EXPECT_NE(responder.last.find("Via: SIP/2.0/TCP "), std::string::npos) << responder.last;
}

TEST(CliCheckTest, AProbeNobodyAnswersFails) {
  boost::asio::io_context io;
  boost::asio::ip::udp::socket silent(io, boost::asio::ip::udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));

  types::Trunk trunk;
  trunk.name = "acme";
  trunk.uri = "sip:sip.acme.example";
  const auto answered = cli::options_probe(trunk, dns::Hop{"udp", "127.0.0.1", silent.local_endpoint().port()});
  EXPECT_FALSE(answered.ok);
  EXPECT_EQ(answered.error, "no answer in 4 s");
}

// With a probe, each trunk's line says what its first hop answered.
TEST(CliCheckTest, CheckTrunksReportsWhatEachTrunkAnswered) {
  auto logger = std::make_shared<MockLogger>();
  auto datastore = std::make_shared<datastores::MemoryDatastore>(logger, std::make_shared<types::URL>("memory://"));
  SyncDatastore store(datastore);
  ASSERT_TRUE(store.connect());
  for (const auto& name : {"acme", "silent"}) {
    auto trunk = std::make_shared<types::Trunk>();
    trunk->name = name;
    trunk->uri = "sip:203.0.113.10:5060";
    ASSERT_TRUE(store.trunk_create(trunk));
  }

  const auto lines =
      cli::check_trunks(datastore, std::make_shared<dns::SipLocator>(std::make_shared<FakeResolver>()), [](const types::Trunk& trunk, const dns::Hop&) {
        return trunk.name == "acme" ? plugins::Result<std::string>::success("200 OK") : plugins::Result<std::string>::failure("no answer in 4 s");
      });

  const auto* acme = CheckFixture::find(lines, "trunk acme");
  ASSERT_NE(acme, nullptr);
  EXPECT_TRUE(acme->ok);
  EXPECT_NE(acme->detail.find("udp 203.0.113.10:5060 answered 200 OK in "), std::string::npos) << acme->detail;

  const auto* silent = CheckFixture::find(lines, "trunk silent");
  ASSERT_NE(silent, nullptr);
  EXPECT_FALSE(silent->ok);
  EXPECT_NE(silent->detail.find("no answer in 4 s"), std::string::npos) << silent->detail;
}
