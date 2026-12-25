//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/mqtt5.hpp>
#include <boost/mqtt5/ssl.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../global_io_context.h"
#include "../loggers/logger.h"
#include "../loggers/logger_scoped.h"
#include "../plugins/plugin.h"
#include "../types/url.h"
#include "event_system.h"

// boost.mqtt5's own reading of a broker list stops at the '[' of an IPv6 address, and drops that broker and all after
// it. This one reads the list the driver writes. Declared before the client is used, as a specialisation must be.
namespace boost::mqtt5::detail {
template <>
void endpoints<noop_logger>::brokers(std::string hosts, uint16_t default_port);
}  // namespace boost::mqtt5::detail

namespace athenasip::events {

namespace asio = boost::asio;
namespace mqtt = boost::mqtt5;

class MQTTEventSystem final : public EventSystem, public std::enable_shared_from_this<MQTTEventSystem> {
 public:
  explicit MQTTEventSystem(std::shared_ptr<athenasip::loggers::Logger> logger, std::string prefix = "athenasip/", std::string broker_host = "127.0.0.1",
                           std::uint16_t broker_port = 1883, std::string client_id = {}, std::string username = {}, std::string password = {},
                           std::uint16_t keep_alive_seconds = 30);
  MQTTEventSystem(std::shared_ptr<athenasip::loggers::Logger> logger, std::shared_ptr<types::URL> url);
  ~MQTTEventSystem() override;

  std::string name() const override;

  // The section named after this driver, for the reference and the misspelt-key check.

  static plugins::Settings settings();
  std::string version() const override;

  bool configure(const YAML::Node& own_root, const Config& system) override;

  MQTTEventSystem(const MQTTEventSystem&) = delete;
  MQTTEventSystem& operator=(const MQTTEventSystem&) = delete;
  MQTTEventSystem(MQTTEventSystem&&) = delete;
  MQTTEventSystem& operator=(MQTTEventSystem&&) = delete;

  void connect(plugins::Executor on, plugins::StatusHandler handler) override;
  void close() override;
  bool is_connected() const override;

  void publish(std::string event_name, std::string message) override;
  void publish(plugins::Executor on, std::string event_name, std::string message, plugins::StatusHandler handler) override;
  void publish_state(std::string event_name, std::string message) override;
  void will_set(std::string event_name, std::string message) override;

  void subscribe(plugins::Executor on, std::string event_name, Subscription::EventCallbackFn event_callback,
                 plugins::Handler<std::shared_ptr<Subscription>> handler) override;

  void unsubscribe(plugins::Executor on, std::shared_ptr<Subscription> subscription, plugins::StatusHandler handler) override;
  void unsubscribe_all(plugins::Executor on, plugins::StatusHandler handler) override;

 private:
  // A handler bound to the executor it answers on, carried to the MQTT strand as one
  // callable. Null for the fire-and-forget publish.
  using Completion = std::function<void(plugins::Status)>;

  Completion bind_completion(plugins::Executor on, plugins::StatusHandler handler);
  static void finish(const Completion& completion, plugins::Status status);

  void publish_event(std::string event_name, std::string message, Completion completion, bool retain = false);

  using MQTTClient = mqtt::mqtt_client<asio::ip::tcp::socket>;
  using MQTTTlsClient = mqtt::mqtt_client<asio::ssl::stream<asio::ip::tcp::socket>, asio::ssl::context>;

  // The plain client or the TLS one, chosen by the URL's scheme (mqtt:// or mqtts://, review finding 32), behind the
  // calls this driver makes, so neither the call sites nor the run logic know which. Made by configure_client.
  struct Client {
    std::unique_ptr<MQTTClient> plain;
    std::unique_ptr<MQTTTlsClient> secure;

    template <typename Fn>
    void visit(Fn&& fn) {
      if (secure) {
        fn(*secure);
      } else if (plain) {
        fn(*plain);
      }
    }

    template <typename... A>
    void async_run(A&&... a) {
      visit([&](auto& c) { c.async_run(std::forward<A>(a)...); });
    }
    template <typename... A>
    void async_subscribe(A&&... a) {
      visit([&](auto& c) { c.async_subscribe(std::forward<A>(a)...); });
    }
    template <mqtt::qos_e Q, typename... A>
    void async_publish(A&&... a) {
      visit([&](auto& c) { c.template async_publish<Q>(std::forward<A>(a)...); });
    }
    template <typename... A>
    void async_receive(A&&... a) {
      visit([&](auto& c) { c.async_receive(std::forward<A>(a)...); });
    }
    template <typename... A>
    void async_disconnect(A&&... a) {
      visit([&](auto& c) { c.async_disconnect(std::forward<A>(a)...); });
    }
    template <typename... A>
    Client& brokers(A&&... a) {
      visit([&](auto& c) { c.brokers(std::forward<A>(a)...); });
      return *this;
    }
    template <typename... A>
    Client& credentials(A&&... a) {
      visit([&](auto& c) { c.credentials(std::forward<A>(a)...); });
      return *this;
    }
    template <typename... A>
    Client& keep_alive(A&&... a) {
      visit([&](auto& c) { c.keep_alive(std::forward<A>(a)...); });
      return *this;
    }
    template <typename... A>
    Client& will(A&&... a) {
      visit([&](auto& c) { c.will(std::forward<A>(a)...); });
      return *this;
    }
  };
  using MQTTStrand = asio::strand<asio::io_context::executor_type>;
  using MQTTWorkGuard = asio::executor_work_guard<asio::io_context::executor_type>;

  std::shared_ptr<athenasip::loggers::Logger> _logger;
  asio::io_context& _callback_io_context;

  std::string _broker_host;
  std::uint16_t _broker_port;
  // Every broker in the URL, as boost.mqtt5 takes them: host:port pairs separated by commas.
  std::string _brokers;
  // A broker disconnects the older of two connections sharing a client id, so there is no
  // shared default: unconfigured, it is this node's id, and failing that a unique value.
  std::string _client_id;
  bool _client_id_was_given = false;
  std::string _username;
  std::string _password;
  std::uint16_t _keep_alive_seconds;
  std::string _prefix;

  // Taken by the broker when the session opens and never afterwards.
  std::string _will_topic;
  std::string _will_message;

  // How long connect() waits for the broker before reporting failure. boost.mqtt5 retries
  // for ever, so without a bound a wrong broker address would hang startup.
  std::uint32_t _connect_timeout_ms = 5000;

  // Shared with the thread that runs it, which may outlive this driver by the end of one handler.
  std::shared_ptr<asio::io_context> _mqtt_io_context;
  MQTTStrand _mqtt_strand;
  std::optional<MQTTWorkGuard> _mqtt_work_guard;
  Client _client;

  // mqtts://: TLS to the broker, verified against the system's roots and `mqtt.ca_file` when given.
  bool _tls = false;
  std::string _ca_file;

  // Identifies the current run. One mqtt_client is reused across connect/close cycles, so a
  // completion from a finished run can arrive while the next is starting; each run captures
  // this value and a completion that does not match it is ignored.
  std::atomic<std::uint64_t> _run_generation{0};

  std::atomic_bool _connected{false};
  std::thread _mqtt_thread;

  mutable std::mutex _subscriptions_mutex;
  std::unordered_map<std::string, std::unordered_set<std::shared_ptr<Subscription>>> _subscriptions;

  // Accessed only on _mqtt_strand while the MQTT event loop is running.
  std::unordered_set<std::string> _broker_subscribed_events;

  // MQTT 5 subscription identifiers say which of this client's filters a message arrived
  // for, so a message matching two filters is not delivered to each consumer twice.
  std::unordered_map<std::int32_t, std::string> _events_by_identifier;
  std::int32_t _next_subscription_identifier = 1;

  bool _receive_active = false;

  void apply_url(std::shared_ptr<types::URL> url);
  void await_broker(plugins::Executor on, plugins::StatusHandler handler);
  void configure_client();

  // The client's thread. It touches nothing of the driver's once run() returns, since the driver may be gone.
  static void run_mqtt_io_context(std::shared_ptr<asio::io_context> io_context, std::shared_ptr<loggers::Logger> logger);
  void close_without_callback() noexcept;

  // Stops the client and its thread. Safe to call twice, and safe from the client's
  // own thread, where it cannot join itself.
  void stop_client();

  void clear_local_subscriptions();
  void remove_subscription(const std::shared_ptr<Subscription>& subscription);

  [[nodiscard]] std::vector<std::string> current_subscription_events() const;
  [[nodiscard]] std::unordered_set<std::shared_ptr<Subscription>> collect_matching_subscriptions(std::string event_name) const;
  [[nodiscard]] std::unordered_set<std::shared_ptr<Subscription>> consumers_of(const std::string& filter) const;

  void subscribe_events_on_mqtt(std::vector<std::string> event_names, Completion completion);
  void ensure_receive_loop();
  void receive_next();
  void dispatch_event(std::string event_name, std::string message, const mqtt::publish_props& props);
  void deliver_to(const std::unordered_set<std::shared_ptr<Subscription>>& consumers, const std::string& event_name, const std::string& message);
};

}  // namespace athenasip::events
