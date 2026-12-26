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
#include <boost/system/error_code.hpp>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../call.h"
#include "../loggers/logger.h"
#include "../loggers/logger_scoped.h"
#include "../types/presence_record.h"
#include "../types/session.h"
#include "../types/url.h"
#include "../types/user.h"
#include "../util.h"
#include "datastore.h"
#include "resp_connection.h"

namespace athenasip::datastores {

class RedisError {
 public:
  RedisError() = default;
  explicit RedisError(boost::system::error_code ec) : ec(ec) {}
  RedisError(boost::system::error_code ec, std::string diagnostic) : ec(ec), diagnostic(std::move(diagnostic)) {}

  bool ok() const { return !ec && diagnostic.empty(); }
  explicit operator bool() const { return !ok(); }

  std::string message() const {
    if (!diagnostic.empty()) {
      return diagnostic;
    }

    return ec ? ec.message() : "";
  }

  boost::system::error_code ec;
  std::string diagnostic;
};

class RedisDatastore : public Datastore {
 public:
  RedisDatastore(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<types::URL> url);
  ~RedisDatastore() override;

  // The redis section: how to talk to the server the URL names.
  static plugins::Settings settings();

  std::string name() const override;
  bool configure(const YAML::Node& own_root, const Config& system) override;
  std::string version() const override;

  void connect(plugins::Executor on, plugins::StatusHandler handler) override;
  void close() override;
  bool is_connected() const override;

  void realm_get_by_name(plugins::Executor on, std::string realm_name, plugins::Handler<std::shared_ptr<types::Realm>> handler) override;
  void realm_create(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) override;
  void realm_update(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) override;
  void realm_delete(plugins::Executor on, std::string realm_name, plugins::StatusHandler handler) override;
  void realm_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Realm>>> handler) override;

  void user_get(plugins::Executor on, std::string username, plugins::Handler<std::shared_ptr<types::User>> handler) override;
  void user_create(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) override;
  void user_update(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) override;
  void user_delete(plugins::Executor on, std::string username, plugins::StatusHandler handler) override;
  void user_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::User>>> handler) override;

  void trunk_get(plugins::Executor on, std::string name, plugins::Handler<std::shared_ptr<types::Trunk>> handler) override;
  void trunk_create(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) override;
  void trunk_update(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) override;
  void trunk_delete(plugins::Executor on, std::string name, plugins::StatusHandler handler) override;
  void trunk_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Trunk>>> handler) override;
  void reoffer_record(plugins::Executor on, std::string subscriber, media::Profile rejected, std::optional<media::Profile> took,
                      plugins::StatusHandler handler) override;
  void reoffer_list(plugins::Executor on, plugins::Handler<std::vector<media::Reoffer>> handler) override;
  void trunk_status_set(plugins::Executor on, std::string name, boost::json::object status, plugins::StatusHandler handler) override;
  void trunk_status_get(plugins::Executor on, std::string name, plugins::Handler<std::optional<boost::json::object>> handler) override;

  void lease(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds, plugins::Handler<bool> handler) override;
  void counter_add(plugins::Executor on, std::string name, std::int64_t delta, std::uint32_t seconds, plugins::Handler<std::int64_t> handler) override;
  void counter_get(plugins::Executor on, std::string name, plugins::Handler<std::int64_t> handler) override;

  void session_create(plugins::Executor on, types::Session session, plugins::StatusHandler handler) override;
  void session_get(plugins::Executor on, std::string token_hash, plugins::Handler<std::shared_ptr<types::Session>> handler) override;
  void session_delete(plugins::Executor on, std::string token_hash, plugins::StatusHandler handler) override;
  void session_delete_for_user(plugins::Executor on, std::string username, plugins::StatusHandler handler) override;

  void subscriber_get(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity,
                      plugins::Handler<std::shared_ptr<types::Subscriber>> handler) override;
  void subscriber_create(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) override;
  void subscriber_update(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) override;
  void subscriber_delete(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity, plugins::StatusHandler handler) override;
  void subscriber_list(plugins::Executor on, std::string realm_name, plugins::Handler<std::vector<std::shared_ptr<types::Subscriber>>> handler) override;

  void subscriber_register(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, types::Location binding, std::uint32_t expires_seconds,
                           plugins::StatusHandler handler) override;
  void subscriber_unregister(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                             plugins::StatusHandler handler) override;
  void subscriber_unregister_flow(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                  std::string node_id, std::string flow_id, plugins::Handler<bool> handler) override;
  void location_list(plugins::Executor on, std::uint64_t subscriber_id, plugins::Handler<std::vector<types::Location>> handler) override;

  void call_create(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) override;
  void call_update(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) override;
  void call_get(plugins::Executor on, std::string id, plugins::Handler<std::shared_ptr<Call>> handler) override;
  void call_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) override;
  void call_history(plugins::Executor on, std::size_t limit, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) override;
  void call_list_for_subscriber(plugins::Executor on, std::string aor, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) override;

  bool supports_presence() const override { return true; }
  void presence_put(plugins::Executor on, types::PresenceRecord record, std::uint32_t seconds, plugins::StatusHandler handler) override;
  void presence_get(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id,
                    plugins::Handler<std::optional<types::PresenceRecord>> handler) override;
  void presence_list(plugins::Executor on, std::string aor, types::PresenceRecord::Kind kind,
                     plugins::Handler<std::vector<types::PresenceRecord>> handler) override;
  void presence_delete(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id, plugins::StatusHandler handler) override;
  void presence_replace(plugins::Executor on, types::PresenceRecord::Kind kind, std::string old_id, std::optional<types::PresenceRecord> record,
                        std::uint32_t seconds, plugins::Handler<bool> handler) override;
  void presence_list_node(plugins::Executor on, std::string node_id, plugins::Handler<std::vector<types::PresenceRecord>> handler) override;

 private:
  using BoolCallback = std::function<void(RedisError error, bool value)>;
  using StringCallback = std::function<void(RedisError error, std::optional<std::string> value)>;
  using IntegerCallback = std::function<void(RedisError error, std::int64_t value)>;
  using StringsCallback = std::function<void(RedisError error, std::vector<std::string> value)>;
  using ValuesCallback = std::function<void(RedisError error, std::vector<std::optional<std::string>> values)>;

  // The records some IDs name, read kBatch at a time and handed to `each` as they come with the IDs whose record has
  // gone, so no one reply grows with the installation.
  using BatchCallback = std::function<void(std::vector<std::pair<std::string, std::string>> records, std::vector<std::string> gone)>;
  using DoneCallback = std::function<void(RedisError error)>;
  static constexpr std::size_t kBatch = 500;
  struct Reading {
    std::vector<std::string> ids;
    std::function<std::string(const std::string&)> key_of;
    BatchCallback each;
    DoneCallback done;
    std::size_t next = 0;
  };
  void _read_records(std::vector<std::string> ids, std::function<std::string(const std::string&)> key_of, BatchCallback each, DoneCallback done);
  void _read_batch(std::shared_ptr<Reading> reading);

  // An index's members and the record each names. A member whose record
  // has gone (it expired) is dropped from the index and not returned.
  using RecordsCallback = std::function<void(RedisError error, std::vector<std::pair<std::string, std::string>> records)>;
  void _read_index(std::string index, std::function<std::string(const std::string&)> key_of, RecordsCallback callback);

  void _apply_url(std::shared_ptr<types::URL> url);

  // Asks the connection and its thread to end, from any thread; close() joins the thread.
  void _stop();

  // How long the record of an ended call is kept, in seconds; zero for ever.
  std::uint32_t _call_retention = 30 * 24 * 60 * 60;
  void _realm_delete_record(plugins::Executor on, plugins::StatusHandler handler, std::string realm_name);
  resp::Connection::Settings _settings_from_url() const;

  // One request on the connection, timed and logged; an error reply or a connection error is a RedisError.
  using RepliesCallback = std::function<void(RedisError error, std::vector<resp::Reply> replies)>;
  void _exec(std::string operation, resp::Request request, RepliesCallback callback);

  void _async_ping(BoolCallback callback);
  void _async_set(std::string key, std::string value, BoolCallback callback);
  void _async_set_ex(std::string key, std::string value, std::chrono::seconds expiry, BoolCallback callback);
  void _async_get(std::string key, StringCallback callback);
  void _async_del(std::string key, IntegerCallback callback);
  void _async_exists(std::string key, BoolCallback callback);

  // Sets serve as indexes, so listing never needs KEYS or SCAN: KEYS blocks the server, and
  // location_list is on the call path.
  void _async_sadd(std::string key, std::string member, BoolCallback callback);
  void _async_srem(std::string key, std::string member, BoolCallback callback);
  void _async_smembers(std::string key, StringsCallback callback);
  void _async_mget(std::vector<std::string> keys, ValuesCallback callback);
  void _async_strings(std::string operation, resp::Request request, StringsCallback callback);

  void _async_ok(std::string operation, resp::Request request, BoolCallback callback);
  void _async_string(std::string operation, resp::Request request, StringCallback callback);
  void _async_integer(std::string operation, resp::Request request, IntegerCallback callback);

  static std::string _realm_key(const std::string& realm_name);
  static std::string _subscriber_key(const std::string& realm_name, const std::string& user);
  static std::string _location_key(std::uint64_t subscriber_id, const std::string& user, const std::string& host, std::uint16_t port);
  static std::string _user_key(const std::string& username);
  static std::string _trunk_key(const std::string& name);
  static std::string _trunk_status_key(const std::string& name);
  static std::string _reoffer_key(const std::string& member);
  static std::string _reoffer_index_key();
  static std::string _session_key(const std::string& token_hash);
  static std::string _call_key(const std::string& call_id);
  static std::shared_ptr<types::Subscriber> _parse_subscriber(const std::string& value, std::shared_ptr<types::SIPIdentity> identity);

  static std::string _realm_index_key();
  static std::string _subscriber_index_key(const std::string& realm_name);
  static std::string _location_index_key(std::uint64_t subscriber_id);
  static std::string _call_index_key();

  // The calls that are over, by when each ended.
  static std::string _ended_calls_key();

  // The calls not yet closed that a subscriber is on, by call ID: what the dialog package reads.
  static std::string _subscriber_calls_key(const std::string& aor);

  // A presence record, and its two indexes: by presentity within its kind, and by holder across kinds. A holder's
  // index names each record as "<kind>:<id>".
  static std::string _presence_key(types::PresenceRecord::Kind kind, const std::string& id);
  static std::string _presence_aor_index_prefix(types::PresenceRecord::Kind kind);
  static std::string _presence_node_index_prefix();
  static std::string _serialise_presence(const types::PresenceRecord& record);

  // A binding to remove if it names this node and flow: the record as last read, empty for none, and how often it has
  // changed under the attempt.
  struct FlowRemoval {
    std::string key;
    std::string index;
    std::string node_id;
    std::string flow_id;
    std::string held;
    int tries = 0;
  };
  void _flow_removal(FlowRemoval removal, plugins::Executor on, plugins::Handler<bool> handler);

  // A presence record to write, or to delete when there is no value, and what it was last seen to hold.
  struct PresenceChange {
    types::PresenceRecord::Kind kind;
    std::string id;
    std::string value;
    std::string aor;
    std::string node_id;
    std::uint32_t seconds = 0;
    std::string expected;
    int tries = 0;
  };
  void _presence_change(PresenceChange change, plugins::Executor on, plugins::StatusHandler handler);

  // A presence record to take out, with the one to put in its place, if any, and what the old was last seen to hold.
  struct PresenceReplacement {
    types::PresenceRecord::Kind kind;
    std::string old_id;
    std::optional<types::PresenceRecord> record;
    std::uint32_t seconds = 0;
    std::string expected;
    int tries = 0;
  };
  void _presence_replacement(PresenceReplacement change, plugins::Executor on, plugins::Handler<bool> handler);
  static std::optional<types::PresenceRecord> _parse_presence(const std::string& value);

  void _call_write(const std::shared_ptr<Call>& call, bool create, plugins::Executor on, plugins::StatusHandler handler);
  void _calls_to_history(const std::vector<std::shared_ptr<Call>>& ended);
  std::vector<std::shared_ptr<Call>> _parse_calls(const std::string& reader, const std::vector<std::pair<std::string, std::string>>& records) const;
  static std::time_t _ended_at(const Call& call);
  std::string _history_cutoff() const;
  void _presence_records(std::string index, std::function<std::string(const std::string&)> key_of, std::function<bool(const types::PresenceRecord&)> keep,
                         plugins::Executor on, plugins::Handler<std::vector<types::PresenceRecord>> handler);
  static std::string _user_index_key();
  static std::string _trunk_index_key();

  // Every session a user holds, so revoking by username never needs KEYS. A session that
  // reaches its own expiry leaves its hash behind here; the listing side removes it.
  static std::string _session_index_key(const std::string& username);

  static std::string _serialise_realm(const std::shared_ptr<types::Realm>& realm);
  static std::string _serialise_user(const std::shared_ptr<types::User>& user);
  static std::string _serialise_session(const types::Session& session);
  static std::string _serialise_subscriber(const std::shared_ptr<types::Subscriber>& subscriber);
  static std::string _serialise_call(const std::shared_ptr<Call>& call);

  std::shared_ptr<types::Realm> _parse_realm(const std::string& value) const;
  std::shared_ptr<types::User> _parse_user(const std::string& value) const;
  std::shared_ptr<types::Session> _parse_session(const std::string& value) const;

  // Both deletes need this, and it must not go through the public operation: user_delete
  // has already answered whether there was a user to delete.
  void _session_delete_all_for(std::string key, std::function<void(RedisError)> done);
  std::shared_ptr<Call> _parse_call(const std::string& value) const;

  std::string _duration_ms(std::chrono::high_resolution_clock::time_point start) const;
  RedisError _not_connected_error() const;

  std::shared_ptr<loggers::Logger> _logger;
  std::shared_ptr<types::URL> _url;

  std::string _host{"127.0.0.1"};
  std::uint16_t _port{6379};
  std::string _username{"default"};
  std::string _password;
  std::int32_t _database_index{0};
  bool _use_ssl{false};

  // For rediss://: more CA certificates to trust beside the system's.
  std::string _ca_file;

  boost::asio::io_context _io_context;
  std::unique_ptr<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> _work_guard;
  std::shared_ptr<resp::Connection> _connection;
  std::thread _io_thread;
  std::atomic_bool _started{false};
};

}  // namespace athenasip::datastores
