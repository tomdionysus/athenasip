//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "events/mqtt_event_system.h"

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <array>
#include <atomic>
#include <boost/asio.hpp>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../helpers/sync_event_system_helper.h"
#include "../mocks/logger_mock.h"
#include "config.h"
#include "events/topics.h"
#include "types/url.h"

using namespace athenasip;
using athenasip::events::MQTTEventSystem;

// These run against a real broker and skip without ATHENA_TEST_MQTT_URL:
//
//   mosquitto -p 1883 -d
//   ATHENA_TEST_MQTT_URL=mqtt://127.0.0.1:1883 ./build-tests/athenasip_tests --gtest_filter='MqttEventSystemTest.*'
namespace {

std::string broker_url() {
  const char* url = std::getenv("ATHENA_TEST_MQTT_URL");
  return url ? std::string(url) : std::string();
}

std::shared_ptr<SyncEventSystem> connect_to(const std::string& suffix = "") {
  const auto url = broker_url();
  if (url.empty()) return nullptr;

  auto logger = std::make_shared<MockLogger>();
  auto events = std::make_shared<MQTTEventSystem>(logger, std::make_shared<types::URL>(url + suffix));

  auto bus = std::make_shared<SyncEventSystem>(events);
  if (!bus->connect()) return nullptr;

  return bus;
}

// A topic unique to this run, so two runs against one broker do not see each other's messages.
std::string unique_topic(const std::string& leaf) {
  static std::atomic<int> counter{0};
  return "athenatest/" + std::to_string(::getpid()) + "-" + std::to_string(counter.fetch_add(1)) + "/" + leaf;
}

// What a consumer saw, under a lock: the callback arrives on the bus's own thread.
struct Received {
  std::mutex mutex;
  std::vector<std::pair<std::string, std::string>> messages;

  void add(const std::string& topic, const std::string& payload) {
    std::lock_guard<std::mutex> lock(mutex);
    messages.emplace_back(topic, payload);
  }

  std::size_t size() {
    std::lock_guard<std::mutex> lock(mutex);
    return messages.size();
  }

  std::vector<std::pair<std::string, std::string>> all() {
    std::lock_guard<std::mutex> lock(mutex);
    return messages;
  }
};

// Waits for the count rather than sleeping a fixed time: delivery through a broker is eventual.
bool eventually(Received& received, std::size_t count, std::chrono::milliseconds limit = std::chrono::seconds(5)) {
  const auto deadline = std::chrono::steady_clock::now() + limit;

  while (std::chrono::steady_clock::now() < deadline) {
    if (received.size() >= count) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  return received.size() >= count;
}

// A fixed wait, for asserting that nothing arrived.
void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(400)); }

// The first bytes the driver sends to a listener of the test's own at <address>, or nothing if it never comes. The
// listener does not answer, so the driver gives up at its connect timeout.
std::string first_bytes_sent_to(boost::asio::io_context& io, boost::asio::ip::tcp::acceptor& listener, const std::string& url) {
  auto events = std::make_shared<MQTTEventSystem>(std::make_shared<MockLogger>(), std::make_shared<types::URL>(url + "/?connect_timeout_ms=1500"));
  SyncEventSystem bus(events);

  boost::asio::ip::tcp::socket peer(io);
  std::array<char, 16384> buffer{};
  std::string first;
  listener.async_accept(peer, [&](boost::system::error_code failed) {
    if (failed) return;
    peer.async_read_some(boost::asio::buffer(buffer), [&](boost::system::error_code, std::size_t size) {
      first.assign(buffer.data(), size);
      io.stop();
    });
  });

  std::thread connecting([&bus]() { bus.connect(); });
  io.run_for(std::chrono::seconds(3));
  connecting.join();
  bus.close();
  return first;
}

#define SKIP_WITHOUT_BROKER(bus)                                                               \
  if ((bus) == nullptr) {                                                                      \
    GTEST_SKIP() << "set ATHENA_TEST_MQTT_URL to a broker to run the MQTT event system tests"; \
  }

}  // namespace

// A wrong broker address fails connect(): boost.mqtt5 reconnects for ever on its own, so only a round trip tells.
TEST(MqttEventSystemTest, ConnectFailsWhenNoBrokerIsThere) {
  if (broker_url().empty()) GTEST_SKIP() << "set ATHENA_TEST_MQTT_URL to a broker to run the MQTT event system tests";

  auto logger = std::make_shared<MockLogger>();

  // Port 1 on loopback: privileged, unbound, and refused immediately.
  auto events = std::make_shared<MQTTEventSystem>(logger, std::make_shared<types::URL>("mqtt://127.0.0.1:1/?connect_timeout_ms=800"));

  SyncEventSystem bus(events);

  EXPECT_FALSE(bus.connect());
  EXPECT_FALSE(bus.is_connected());

  bus.close();
}

// An owner may let go of a driver whose connect failed without calling close(). The driver's own thread then holds the
// last reference and destroys it. The logger is the last thing let go, so its end says the driver and its thread ended.
TEST(MqttEventSystemTest, ADriverLetGoWhileItsConnectFailsEndsCleanly) {
  auto logger = std::make_shared<MockLogger>();
  auto events = std::make_shared<MQTTEventSystem>(logger, std::make_shared<types::URL>("mqtt://127.0.0.1:1/?connect_timeout_ms=200"));

  auto answer = std::make_shared<std::promise<plugins::Status>>();
  auto answered = answer->get_future();
  events->connect(detail::get_global_io_context().get_executor(), [answer](plugins::Status status) { answer->set_value(std::move(status)); });

  std::weak_ptr<MockLogger> held = logger;
  events.reset();
  logger.reset();

  ASSERT_EQ(answered.wait_for(std::chrono::seconds(5)), std::future_status::ready);
  EXPECT_FALSE(answered.get().ok);

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!held.expired() && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_TRUE(held.expired()) << "the driver is still there";
}

// mqtt:// takes a list of brokers, host:port pairs separated by commas, and moves to the next when one does not answer,
// backing off with jitter between rounds (boost.mqtt5's reconnect). A pair of brokers needs no load balancer.
TEST(MqttEventSystemTest, AListOfBrokersMovesPastOneThatDoesNotAnswer) {
  const auto url = broker_url();
  if (url.empty()) GTEST_SKIP() << "set ATHENA_TEST_MQTT_URL to a broker to run the MQTT event system tests";

  // The test broker's host and port, after the scheme and before any path.
  auto authority = url.substr(url.find("://") + 3);
  authority = authority.substr(0, authority.find('/'));

  // Port 1 on loopback is refused at once; the real broker comes second.
  auto logger = std::make_shared<MockLogger>();
  auto events = std::make_shared<MQTTEventSystem>(logger, std::make_shared<types::URL>("mqtt://127.0.0.1:1," + authority + "/"));
  SyncEventSystem bus(events);
  ASSERT_TRUE(bus.connect());

  Received received;
  const auto topic = unique_topic("listed");
  ASSERT_TRUE(bus.subscribe(topic, [&received](std::string t, std::string m) { received.add(t, m); }) != nullptr);
  bus.publish(topic, "through the second broker");
  EXPECT_TRUE(eventually(received, 1));

  bus.close();
}

// RFC 3986 3.2.2: an IPv6 host is written in brackets.
TEST(MqttEventSystemTest, ABrokerIsReachedAtItsIpv6Address) {
  using boost::asio::ip::tcp;
  boost::asio::io_context io;
  tcp::acceptor listener(io);
  boost::system::error_code failed;
  listener.open(tcp::v6(), failed);
  if (!failed) listener.bind({boost::asio::ip::address_v6::loopback(), 0}, failed);
  if (failed) GTEST_SKIP() << "no IPv6 loopback here: " << failed.message();
  listener.listen();

  const auto sent = first_bytes_sent_to(io, listener, "mqtt://[::1]:" + std::to_string(listener.local_endpoint().port()));

  // MQTT 5 section 3.1.1: CONNECT, packet type 1.
  ASSERT_FALSE(sent.empty());
  EXPECT_EQ(static_cast<unsigned char>(sent.front()), 0x10);
}

// Needs no IPv6: port 1 is refused or unreachable, and the broker after it is still tried.
TEST(MqttEventSystemTest, AnIpv6BrokerInAListDoesNotHideTheOnesAfterIt) {
  using boost::asio::ip::tcp;
  boost::asio::io_context io;
  tcp::acceptor listener(io, {boost::asio::ip::address_v4::loopback(), 0});

  EXPECT_FALSE(first_bytes_sent_to(io, listener, "mqtt://[::1]:1,127.0.0.1:" + std::to_string(listener.local_endpoint().port())).empty());
}

// RFC 6066 section 3: "Literal IPv4 and IPv6 addresses are not permitted" as a server name.
TEST(MqttEventSystemTest, TlsToAnAddressSendsNoServerName) {
  using boost::asio::ip::tcp;
  boost::asio::io_context io;
  tcp::acceptor listener(io, {boost::asio::ip::address_v4::loopback(), 0});

  const auto hello = first_bytes_sent_to(io, listener, "mqtts://127.0.0.1:" + std::to_string(listener.local_endpoint().port()));

  ASSERT_FALSE(hello.empty());
  EXPECT_EQ(hello.front(), 0x16);  // a TLS handshake record
  EXPECT_EQ(hello.find("127.0.0.1"), std::string::npos);
}

TEST(MqttEventSystemTest, ConnectsAndReportsConnected) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  EXPECT_TRUE(bus->is_connected());
  EXPECT_EQ(bus->name(), "mqtt");

  bus->close();
  EXPECT_FALSE(bus->is_connected());
}

TEST(MqttEventSystemTest, APublishedMessageReachesAConsumerOnTheSameTopic) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  const auto topic = unique_topic("status");
  Received received;

  auto subscription = bus->subscribe(topic, [&received](const std::string& name, const std::string& payload) { received.add(name, payload); });
  ASSERT_NE(subscription, nullptr) << bus->last_error();

  EXPECT_TRUE(bus->publish(topic, "{\"started\":\"now\"}"));

  ASSERT_TRUE(eventually(received, 1));

  const auto messages = received.all();
  EXPECT_EQ(messages[0].first, topic);
  EXPECT_EQ(messages[0].second, "{\"started\":\"now\"}");

  bus->close();
}

// A node publishes and another process hears it, which cluster discovery depends on.
TEST(MqttEventSystemTest, OneClientHearsWhatAnotherPublishes) {
  auto publisher = connect_to();
  auto consumer = connect_to();

  SKIP_WITHOUT_BROKER(publisher);
  SKIP_WITHOUT_BROKER(consumer);

  const auto topic = unique_topic("nodes/sip-0002/status");
  Received received;

  auto subscription = consumer->subscribe(topic, [&received](const std::string& name, const std::string& payload) { received.add(name, payload); });
  ASSERT_NE(subscription, nullptr) << consumer->last_error();

  EXPECT_TRUE(publisher->publish(topic, "{\"started\":\"2026-09-22T00:00:00Z\"}"));

  ASSERT_TRUE(eventually(received, 1));
  EXPECT_EQ(received.all()[0].second, "{\"started\":\"2026-09-22T00:00:00Z\"}");

  publisher->close();
  consumer->close();
}

// MQTT's wildcard rules, as docs/events.md promises: + is exactly one level and # is the rest.
TEST(MqttEventSystemTest, PlusMatchesOneLevelAndHashMatchesTheRest) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  const auto root = unique_topic("nodes");
  Received single;
  Received rest;

  ASSERT_NE(bus->subscribe(root + "/+/status", [&single](const std::string& n, const std::string& p) { single.add(n, p); }), nullptr);
  ASSERT_NE(bus->subscribe(root + "/#", [&rest](const std::string& n, const std::string& p) { rest.add(n, p); }), nullptr);

  EXPECT_TRUE(bus->publish(root + "/sip-0001/status", "up"));
  EXPECT_TRUE(bus->publish(root + "/sip-0001/channels/udp/1.2.3.4:5060", "registered"));

  ASSERT_TRUE(eventually(rest, 2));
  ASSERT_TRUE(eventually(single, 1));

  settle();

  // One level deeper than the filter allows, so + must not have matched it.
  EXPECT_EQ(single.size(), 1u);
  EXPECT_EQ(single.all()[0].first, root + "/sip-0001/status");
  EXPECT_EQ(rest.size(), 2u);

  bus->close();
}

TEST(MqttEventSystemTest, AnUnsubscribedCallbackHearsNothingMore) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  const auto topic = unique_topic("goes-away");
  Received received;

  auto subscription = bus->subscribe(topic, [&received](const std::string& n, const std::string& p) { received.add(n, p); });
  ASSERT_NE(subscription, nullptr);

  EXPECT_TRUE(bus->publish(topic, "first"));
  ASSERT_TRUE(eventually(received, 1));

  EXPECT_TRUE(bus->unsubscribe(subscription));

  EXPECT_TRUE(bus->publish(topic, "second"));
  settle();

  EXPECT_EQ(received.size(), 1u);

  bus->close();
}

TEST(MqttEventSystemTest, UnsubscribeAllLeavesNothingListening) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  const auto first = unique_topic("one");
  const auto second = unique_topic("two");
  Received received;

  ASSERT_NE(bus->subscribe(first, [&received](const std::string& n, const std::string& p) { received.add(n, p); }), nullptr);
  ASSERT_NE(bus->subscribe(second, [&received](const std::string& n, const std::string& p) { received.add(n, p); }), nullptr);

  EXPECT_TRUE(bus->unsubscribe_all());

  EXPECT_TRUE(bus->publish(first, "x"));
  EXPECT_TRUE(bus->publish(second, "y"));
  settle();

  EXPECT_EQ(received.size(), 0u);

  bus->close();
}

// The prefix keeps two clusters on one broker apart. It is added on the wire and stripped before a consumer
// sees the topic.
TEST(MqttEventSystemTest, ThePrefixIsAppliedOnTheWireAndStrippedOnTheWayBack) {
  // No trailing separator: the driver puts the '/' between the prefix and the topic.
  const auto prefix = "athenatest-prefix-" + std::to_string(::getpid());

  auto prefixed = connect_to("/?prefix=" + prefix);
  auto plain = connect_to("/?prefix=");

  SKIP_WITHOUT_BROKER(prefixed);
  SKIP_WITHOUT_BROKER(plain);

  const auto topic = unique_topic("prefixed");

  Received inside;
  Received outside;

  ASSERT_NE(prefixed->subscribe(topic, [&inside](const std::string& n, const std::string& p) { inside.add(n, p); }), nullptr);
  ASSERT_NE(plain->subscribe(prefix + "/" + topic, [&outside](const std::string& n, const std::string& p) { outside.add(n, p); }), nullptr);

  EXPECT_TRUE(prefixed->publish(topic, "hello"));

  ASSERT_TRUE(eventually(inside, 1));
  ASSERT_TRUE(eventually(outside, 1));

  // The consumer inside the prefix sees the topic it asked for, not the wire topic.
  EXPECT_EQ(inside.all()[0].first, topic);

  // On the wire the prefix is there.
  EXPECT_EQ(outside.all()[0].first, prefix + "/" + topic);

  prefixed->close();
  plain->close();
}

// A prefixed client does not hear an unprefixed publish.
TEST(MqttEventSystemTest, APrefixedClientDoesNotHearAnUnprefixedPublish) {
  const auto prefix = "athenatest-apart-" + std::to_string(::getpid());

  auto prefixed = connect_to("/?prefix=" + prefix);
  auto plain = connect_to("/?prefix=");

  SKIP_WITHOUT_BROKER(prefixed);
  SKIP_WITHOUT_BROKER(plain);

  const auto topic = unique_topic("apart");
  Received inside;

  ASSERT_NE(prefixed->subscribe(topic, [&inside](const std::string& n, const std::string& p) { inside.add(n, p); }), nullptr);

  EXPECT_TRUE(plain->publish(topic, "not for you"));
  settle();

  EXPECT_EQ(inside.size(), 0u);

  prefixed->close();
  plain->close();
}

// The fire-and-forget publish answers nothing, so what proves it worked is what the consumer saw.
TEST(MqttEventSystemTest, TheFireAndForgetPublishStillDelivers) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  const auto topic = unique_topic("fire-and-forget");
  Received received;

  ASSERT_NE(bus->subscribe(topic, [&received](const std::string& n, const std::string& p) { received.add(n, p); }), nullptr);

  bus->driver()->publish(topic, "sent and not waited for");

  ASSERT_TRUE(eventually(received, 1));
  EXPECT_EQ(received.all()[0].second, "sent and not waited for");

  bus->close();
}

// The node's own topics through the real driver. No topic begins with a slash: a leading slash is an empty
// first level in MQTT, which a nodes/# filter does not match.
TEST(MqttEventSystemTest, TheNodeTopicSchemeSurvivesTheRoundTrip) {
  auto bus = connect_to();
  SKIP_WITHOUT_BROKER(bus);

  const auto scoped = "athenatest-" + std::to_string(::getpid());
  const auto topic = scoped + "/" + events::topics::node_status("sip-0001");

  ASSERT_NE(topic.front(), '/');

  Received received;
  ASSERT_NE(bus->subscribe(scoped + "/nodes/#", [&received](const std::string& n, const std::string& p) { received.add(n, p); }), nullptr);

  EXPECT_TRUE(bus->publish(topic, "{\"started\":\"now\"}"));

  ASSERT_TRUE(eventually(received, 1));
  EXPECT_EQ(received.all()[0].first, topic);

  bus->close();
}

// One mqtt_client is reused across connect/close cycles, so a completion from a finished run may arrive during
// the next. Each run carries a generation so a late completion cannot reset the new run's work guard or clear
// its subscriptions. This exercises the cycle; it cannot force the interleaving.
TEST(MqttEventSystemTest, AClosedRunDoesNotTakeTheNextOneDownWithIt) {
  const auto url = broker_url();
  if (url.empty()) GTEST_SKIP() << "ATHENA_TEST_MQTT_URL is not set";

  auto logger = std::make_shared<MockLogger>();
  auto events = std::make_shared<MQTTEventSystem>(logger, std::make_shared<types::URL>(url));
  auto bus = std::make_shared<SyncEventSystem>(events);

  const auto topic = unique_topic("generation");

  for (int cycle = 0; cycle < 3; ++cycle) {
    ASSERT_TRUE(bus->connect()) << "cycle " << cycle;
    EXPECT_TRUE(bus->is_connected()) << "cycle " << cycle;

    // A publish needs this run's work guard, which a stale completion would have released.
    EXPECT_TRUE(bus->publish(topic, "still here")) << "cycle " << cycle;

    bus->close();
    EXPECT_FALSE(bus->is_connected()) << "cycle " << cycle;
  }
}

// Review finding 32: mqtts:// speaks TLS to the broker, verifying its certificate against the system's roots and
// mqtt.ca_file, and its name against the URL's host. Against a TLS broker named by ATHENA_TEST_MQTTS_URL, with
// certificates from tls/ (the snakeoil one names localhost):
//   ATHENA_TEST_MQTTS_URL=mqtts://localhost:8883 ./build-tests/athenasip_tests --gtest_filter='MqttEventSystemTest.Tls*'
namespace {

std::shared_ptr<SyncEventSystem> connect_tls(const std::string& ca_file) {
  const char* url = std::getenv("ATHENA_TEST_MQTTS_URL");
  if (url == nullptr) return nullptr;

  auto logger = std::make_shared<MockLogger>();
  auto events = std::make_shared<MQTTEventSystem>(logger, std::make_shared<types::URL>(url));
  YAML::Node settings;
  settings["ca_file"] = ca_file;
  settings["connect_timeout_ms"] = 2000;
  events->configure(settings, Config(logger));
  return std::make_shared<SyncEventSystem>(events);
}

}  // namespace

TEST(MqttEventSystemTest, TlsCarriesAMessageToABrokerItTrusts) {
  if (std::getenv("ATHENA_TEST_MQTTS_URL") == nullptr) GTEST_SKIP() << "ATHENA_TEST_MQTTS_URL is not set";
  auto bus = connect_tls(std::string(ATHENA_TEST_SOURCE_DIR) + "/tls/ca/snakeca.crt");
  ASSERT_TRUE(bus->connect()) << bus->last_error();

  const auto topic = unique_topic("tls");
  Received received;
  auto subscription = bus->subscribe(topic, [&received](const std::string& name, const std::string& payload) { received.add(name, payload); });
  ASSERT_NE(subscription, nullptr) << bus->last_error();
  EXPECT_TRUE(bus->publish(topic, "over tls"));
  ASSERT_TRUE(eventually(received, 1));
  EXPECT_EQ(received.all()[0].second, "over tls");

  bus->unsubscribe(subscription);
  bus->close();
}

// A broker whose certificate no trusted CA signed is not spoken to: the connection fails rather than carrying the
// cluster's events to whoever answered.
TEST(MqttEventSystemTest, TlsRefusesABrokerItDoesNotTrust) {
  if (std::getenv("ATHENA_TEST_MQTTS_URL") == nullptr) GTEST_SKIP() << "ATHENA_TEST_MQTTS_URL is not set";
  auto bus = connect_tls("");
  EXPECT_FALSE(bus->connect());
  bus->close();
}
