//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <cstdint>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../call.h"
#include "../loggers/logger.h"
#include "../loggers/logger_scoped.h"
#include "../types/presence_record.h"
#include "../types/session.h"
#include "../types/url.h"
#include "../types/user.h"
#include "datastore.h"

namespace athenasip::datastores {

// The zero-config datastore: everything lives in this process and nothing survives a
// restart. A single node without Redis runs on it, and so do the tests.
class MemoryDatastore : public Datastore {
 public:
  MemoryDatastore(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<types::URL> url);
  ~MemoryDatastore() override;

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
  void lease_epoch(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds,
                   plugins::Handler<std::optional<std::uint64_t>> handler) override;

  void room_get(plugins::Executor on, std::string realm, std::string name, plugins::Handler<std::shared_ptr<types::Room>> handler) override;
  void room_put(plugins::Executor on, types::Room room, plugins::Handler<std::optional<std::uint64_t>> handler) override;
  void room_delete(plugins::Executor on, std::string realm, std::string name, plugins::StatusHandler handler) override;
  void member_put(plugins::Executor on, types::Member member, plugins::StatusHandler handler) override;
  void member_delete(plugins::Executor on, std::string realm, std::string room, std::string id, plugins::StatusHandler handler) override;
  void member_list(plugins::Executor on, std::string realm, std::string room, plugins::Handler<std::vector<types::Member>> handler) override;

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
  void location_remove_on_flow(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact, std::string node_id,
                               std::string flow_id, plugins::Handler<bool> handler) override;
  void location_list(plugins::Executor on, std::uint64_t subscriber_id, plugins::Handler<std::vector<types::Location>> handler) override;

  void call_create(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) override;
  void call_update(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) override;
  void call_get(plugins::Executor on, std::string id, plugins::Handler<std::shared_ptr<Call>> handler) override;
  void call_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) override;
  void call_list_for_subscriber(plugins::Executor on, std::string aor, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) override;

  bool supports_presence() const override { return true; }
  void presence_put(plugins::Executor on, types::PresenceRecord record, std::uint32_t seconds, plugins::StatusHandler handler) override;
  void presence_get(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id,
                    plugins::Handler<std::optional<types::PresenceRecord>> handler) override;
  void presence_list(plugins::Executor on, std::string aor, types::PresenceRecord::Kind kind,
                     plugins::Handler<std::vector<types::PresenceRecord>> handler) override;
  void presence_delete(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id, plugins::StatusHandler handler) override;
  void presence_list_node(plugins::Executor on, std::string node_id, plugins::Handler<std::vector<types::PresenceRecord>> handler) override;

 private:
  // The synchronous work behind the public operations, which deliver these results on the
  // caller's executor.
  std::shared_ptr<types::Realm> _realm_get_by_name(const std::string& realm_name);
  bool _realm_create(std::shared_ptr<types::Realm> realm);
  bool _realm_update(std::shared_ptr<types::Realm> realm);
  bool _realm_delete(const std::string& realm_name);
  std::vector<std::shared_ptr<types::Realm>> _realm_list();

  std::shared_ptr<types::User> _user_get(const std::string& username);
  bool _user_create(std::shared_ptr<types::User> user);
  bool _user_update(std::shared_ptr<types::User> user);
  bool _user_delete(const std::string& username);
  std::vector<std::shared_ptr<types::User>> _user_list();

  bool _session_create(types::Session session);
  std::shared_ptr<types::Session> _session_get(const std::string& token_hash);
  bool _session_delete(const std::string& token_hash);
  bool _session_delete_for_user(const std::string& username);

  // Called with _mutex held: every session that names this user, by User::key().
  std::size_t _session_erase_for_user(const std::string& key);

  std::shared_ptr<types::Subscriber> _subscriber_get(std::shared_ptr<types::SIPIdentity> identity);
  bool _subscriber_create(std::shared_ptr<types::Subscriber> subscriber);
  bool _subscriber_update(std::shared_ptr<types::Subscriber> subscriber);
  bool _subscriber_delete(std::shared_ptr<types::SIPIdentity> identity);
  std::vector<std::shared_ptr<types::Subscriber>> _subscriber_list(const std::string& realm_name);

  bool _subscriber_register(const std::shared_ptr<types::Subscriber>& subscriber, types::Location binding, std::uint32_t expires_seconds);
  bool _subscriber_unregister(std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact);
  bool _location_remove_on_flow(const std::shared_ptr<types::Subscriber>& subscriber, const std::shared_ptr<types::SIPUri>& contact, const std::string& node_id,
                                const std::string& flow_id);
  std::vector<types::Location> _location_list(std::uint64_t subscriber_id);

  bool _call_create(std::shared_ptr<Call> call);
  void _call_prune(std::time_t now);
  bool _call_update(std::shared_ptr<Call> call);
  std::shared_ptr<Call> _call_get(const std::string& id);
  std::vector<std::shared_ptr<Call>> _call_list();
  std::vector<std::shared_ptr<Call>> _call_list_for_subscriber(const std::string& aor);

  // Every unlapsed presence record that passes `keep`, pruning the lapsed ones as it goes.
  template <typename Keep>
  std::vector<types::PresenceRecord> _presence_select(Keep keep);

  static std::string _subscriber_key(const std::string& realm_name, const std::string& user);
  static std::string _location_key(std::uint64_t subscriber_id, const std::string& user, const std::string& host, std::uint16_t port);

  // Called with _mutex held.
  void _prune_expired();

  std::shared_ptr<loggers::Logger> _logger;
  std::shared_ptr<types::URL> _url;

  mutable std::mutex _mutex;
  bool _connected = false;

  std::unordered_map<std::string, std::shared_ptr<types::Realm>> _realms;
  std::unordered_map<std::string, std::shared_ptr<types::User>> _users;
  std::map<std::string, types::Trunk> _trunks;
  std::map<std::string, boost::json::object> _trunk_statuses;
  media::Reoffers _reoffers;

  // name -> holder and when the lease lapses.
  std::map<std::string, std::pair<std::string, std::time_t>> _leases;

  // name -> holder, when it lapses and its epoch; kept apart from _leases, and never removed, so an epoch only rises.
  struct EpochLease {
    std::string holder;
    std::time_t until = 0;
    std::uint64_t epoch = 0;
  };
  std::map<std::string, EpochLease> _epoch_leases;

  // Rooms by realm and name, each with its members by id.
  struct StoredRoom {
    types::Room room;
    std::map<std::string, types::Member> members;
  };
  std::map<std::pair<std::string, std::string>, StoredRoom> _rooms;

  // name -> value and when it lapses, 0 for never.
  std::map<std::string, std::pair<std::int64_t, std::time_t>> _counters;
  std::unordered_map<std::string, types::Session> _sessions;
  std::unordered_map<std::string, std::shared_ptr<types::Subscriber>> _subscribers;
  std::unordered_map<std::string, types::Location> _locations;
  std::unordered_map<std::string, std::shared_ptr<Call>> _calls;

  // Presence records by kind and ID. A store this size is read whole; the indexes a networked store needs are
  // what Redis keeps.
  std::map<std::pair<types::PresenceRecord::Kind, std::string>, types::PresenceRecord> _presence;

  // How long the record of an ended call is kept, in seconds; zero for ever.
  std::uint32_t _call_retention = 30 * 24 * 60 * 60;
};

}  // namespace athenasip::datastores
