//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <atomic>
#include <boost/asio/awaitable.hpp>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../loggers/logger.h"
#include "../loggers/logger_scoped.h"
#include "cluster_store.h"
#include "datastore.h"
#include "turns.h"

namespace athenasip::datastores {

// The datastore of a cluster that keeps its own records, in Dagda, on the nodes themselves
// (TODO/2026-12-26-cluster-store.md has its spaces and keys). A node cut off from the others goes on serving: what it
// writes is merged when they meet. Only a lease and a conditional publication need a majority.
//
// Always held by a shared_ptr: an operation in progress keeps it.
class DagdaDatastore : public Datastore, public std::enable_shared_from_this<DagdaDatastore> {
 public:
  // `identities` gives a random identity, different at each call on any node. It and `clock` may be called from any thread.
  DagdaDatastore(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<ClusterStore> store, std::function<std::time_t()> clock,
                 std::function<std::string()> identities);

  std::string name() const override;
  bool configure(const YAML::Node& own_root, const Config& system) override;
  std::string version() const override;
  bool health() const override;

  // Answers the cluster's state: a failure with `not_founded` until it is founded.
  void connect(plugins::Executor on, plugins::StatusHandler handler) override;
  void close() override;
  bool is_connected() const override;
  plugins::Status state() const override;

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
  template <typename T>
  using Task = boost::asio::awaitable<T>;

  // The writes of one commit.
  class Changes;

  // A call as it was when it was given: the caller goes on changing its own.
  struct CallRecord;

  // Runs `body`, a coroutine, on the caller's executor and answers what it returns; what it throws is a failure.
  template <typename T, typename Body>
  void _answer(plugins::Executor on, plugins::Handler<T> handler, const char* operation, Body body);

  // The same for an operation with no value: a body that returns false is "<operation> failed".
  template <typename Body>
  void _change(plugins::Executor on, plugins::StatusHandler handler, const char* operation, Body body);

  template <typename Answer>
  Answer _failure(const std::exception_ptr& error, const char* operation) const;

  // The store's operations as a coroutine calls them. Each throws the failure the store answered.
  Task<void> _commit(Changes changes);
  Task<std::optional<std::string>> _read(std::string space, std::string key);
  Task<bool> _decide(ClusterStore::Write write, std::optional<std::string> expected);
  Task<ClusterStore::Page> _walk(std::string space, std::string prefix, std::string after, std::size_t limit);
  Task<std::vector<ClusterStore::Entry>> _all(std::string space, std::string prefix);
  Task<std::optional<ClusterStore::Entry>> _first(std::string space, std::string prefix);

  // The records kept as "<name>/<identity>", of which the first answers for the name.
  Task<bool> _named_create(std::string space, std::string name, std::string value);
  Task<bool> _named_update(std::string space, std::string name, std::string value);

  Task<void> _drop_bindings(std::uint64_t subscriber_id, Changes& changes);
  Task<void> _drop_sessions(std::string user_key, Changes& changes);

  Task<std::shared_ptr<Call>> _call_read(std::string id);
  Task<bool> _call_write(CallRecord call, bool existing);

  Task<std::optional<types::PresenceRecord>> _presence_read(types::PresenceRecord::Kind kind, std::string id);
  Task<std::vector<types::PresenceRecord>> _presence_indexed(types::PresenceRecord::Kind kind, std::string prefix);

  std::shared_ptr<loggers::Logger> _logger;
  std::shared_ptr<ClusterStore> _store;
  std::function<std::time_t()> _clock;
  std::function<std::string()> _identities;

  Turns _turns;
  std::atomic<bool> _opened{false};

  // This node's own cell of a counter or a re-offer is under its ID.
  std::string _node_id;

  // How long the record of an ended call is kept, in seconds; zero for ever.
  std::uint32_t _call_retention = 30 * 24 * 60 * 60;
};

}  // namespace athenasip::datastores
