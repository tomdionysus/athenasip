//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "dagda_datastore.h"

#include <algorithm>
#include <boost/asio/async_result.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/json.hpp>
#include <chrono>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>

#include "../config.h"
#include "../media/media_profile.h"
#include "../util.h"
#include "records.h"

namespace athenasip::datastores {

namespace {

constexpr char kRealms[] = "realms";
constexpr char kSubscribers[] = "subscribers";
constexpr char kAdministrators[] = "administrators";
constexpr char kSessions[] = "sessions";
constexpr char kTrunks[] = "trunks";
constexpr char kTrunkStatus[] = "trunk_status";
constexpr char kBindings[] = "bindings";
constexpr char kCalls[] = "calls";
constexpr char kCounters[] = "counters";
constexpr char kReoffers[] = "reoffers";

constexpr std::size_t kPage = 256;

// Used when a registration names no lifetime.
constexpr std::uint32_t kDefaultRegistrationSeconds = 3600;

// The cluster grants no longer term.
constexpr std::uint32_t kLongestLeaseSeconds = 90;

constexpr std::uint32_t kReofferSeconds = 30 * 24 * 60 * 60;

// The store's failure, carried through the coroutines to the caller with its reason.
class Refused : public std::runtime_error {
 public:
  Refused(const std::string& text, plugins::Reason reason, std::chrono::milliseconds wait) : std::runtime_error(text), reason(reason), wait(wait) {}

  plugins::Reason reason;
  std::chrono::milliseconds wait;
};

Refused taken(const std::string& what) { return Refused(what + " already exists", plugins::Reason::exists, {}); }

// A handler-style operation of the store as something to await. `start` is given the executor and the handler.
template <typename Answer, typename Start>
boost::asio::awaitable<Answer> ask(Start start) {
  const auto on = co_await boost::asio::this_coro::executor;
  auto answer = co_await boost::asio::async_initiate<const boost::asio::use_awaitable_t<>&, void(Answer)>(
      [on, &start](auto handler) {
        auto held = std::make_shared<decltype(handler)>(std::move(handler));
        start(on, [held](Answer given) { std::move (*held)(std::move(given)); });
      },
      boost::asio::use_awaitable);
  if (!answer.ok) throw Refused(answer.error, answer.reason, answer.wait);
  co_return answer;
}

// One part of a key: a SIP user part may hold the separator.
std::string part(const std::string& text) {
  std::string escaped;
  escaped.reserve(text.size());
  for (const char each : text) {
    if (each == '%') {
      escaped += "%25";
    } else if (each == '/') {
      escaped += "%2F";
    } else {
      escaped += each;
    }
  }
  return escaped;
}

// Every number as wide as the widest, so that keys sort as the numbers do.
std::string digits(std::uint64_t number) {
  const auto text = std::to_string(number);
  return std::string(20 - text.size(), '0') + text;
}

// Seconds from now to `end`, at least one: zero would be for ever.
std::uint32_t seconds_until(std::time_t end, std::time_t now) {
  const auto left = static_cast<std::int64_t>(end) - static_cast<std::int64_t>(now);
  return static_cast<std::uint32_t>(std::clamp<std::int64_t>(left, 1, std::numeric_limits<std::uint32_t>::max()));
}

std::string subscriber_prefix(const types::SIPUri& uri) { return part(Util::to_lower(uri.host)) + "/" + part(uri.user) + "/"; }

std::uint64_t subscriber_id_of(const std::string& key) { return std::stoull(key.substr(key.rfind('/') + 1)); }

// The subscriber with the identity it was made with.
std::shared_ptr<types::Subscriber> stored_subscriber(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  auto identity = std::make_shared<types::SIPIdentity>();
  identity->uri = std::make_shared<types::SIPUri>(std::string(parsed.as_object().at("uri").as_string()));
  return records::parse_subscriber(value, std::move(identity));
}

std::string binding_key(std::uint64_t subscriber_id, const types::SIPUri& contact) {
  return std::to_string(subscriber_id) + "/" + part(contact.user + ":" + contact.host + ":" + std::to_string(contact.port.value_or(0)));
}

std::string session_index(const std::string& user_key, const std::string& token_hash) { return "u/" + part(user_key) + "/" + part(token_hash); }

// A realm from its items, or null: it is there while its name is.
std::shared_ptr<types::Realm> realm_of(const boost::json::object& items) {
  if (!items.contains("name")) return nullptr;
  return records::parse_realm(boost::json::serialize(items));
}

boost::json::object realm_items(const std::vector<ClusterStore::Entry>& entries, std::size_t prefix_size) {
  boost::json::object items;
  for (const auto& entry : entries) items[entry.key.substr(prefix_size)] = boost::json::parse(entry.value);
  return items;
}

std::shared_ptr<types::Trunk> parse_trunk(const std::string& value) {
  return std::make_shared<types::Trunk>(types::Trunk::from_json(boost::json::parse(value).as_object()));
}

// What one node has counted. `until` is when the window ends, zero for never.
struct Cell {
  std::int64_t count = 0;
  std::time_t until = 0;

  bool live(std::time_t now) const { return until == 0 || until > now; }
};

Cell parse_cell(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();
  return Cell{obj.at("count").to_number<std::int64_t>(), static_cast<std::time_t>(obj.at("until").to_number<std::int64_t>())};
}

std::string serialise_cell(const Cell& cell) {
  boost::json::object obj;
  obj["count"] = cell.count;
  obj["until"] = static_cast<std::int64_t>(cell.until);
  return boost::json::serialize(obj);
}

std::string presence_space(types::PresenceRecord::Kind kind) { return kind == types::PresenceRecord::Kind::Subscription ? "subscriptions" : "publications"; }

// The index keys of a record.
std::vector<std::string> presence_indexes(const types::PresenceRecord& record) {
  std::vector<std::string> keys{"a/" + part(record.aor) + "/" + part(record.id)};
  if (!record.node_id.empty()) keys.push_back("n/" + part(record.node_id) + "/" + part(record.id));
  return keys;
}

bool has_subscriber(const Call& call, const std::string& aor) {
  return std::any_of(call.participants.begin(), call.participants.end(), [&](const auto& participant) { return participant.subscriber == aor; });
}

}  // namespace

// Each key once. A put wins over a drop of the same key, in either order, so old keys can be dropped without comparing
// them with the new.
class DagdaDatastore::Changes {
 public:
  void put(const std::string& space, const std::string& key, std::string value, std::uint32_t seconds = 0) {
    _writes.insert_or_assign(std::make_pair(space, key), ClusterStore::Write{space, key, std::move(value), seconds});
  }

  void drop(const std::string& space, const std::string& key) {
    _writes.try_emplace(std::make_pair(space, key), ClusterStore::Write{space, key, std::nullopt, 0});
  }

  std::vector<ClusterStore::Write> drain() {
    std::vector<ClusterStore::Write> writes;
    writes.reserve(_writes.size());
    for (auto& [key, write] : _writes) writes.push_back(std::move(write));
    _writes.clear();
    return writes;
  }

 private:
  std::map<std::pair<std::string, std::string>, ClusterStore::Write> _writes;
};

struct DagdaDatastore::CallRecord {
  explicit CallRecord(const std::shared_ptr<Call>& call)
      : id(call->id), value(records::serialise_call(call)), ended(call->state == Call::State::Closed), ended_at(call->ended_at) {
    for (const auto& participant : call->participants) {
      if (!participant.subscriber.empty()) subscribers.push_back(participant.subscriber);
    }
  }

  std::string id;
  std::string value;
  bool ended;
  std::time_t ended_at;
  std::vector<std::string> subscribers;
};

DagdaDatastore::DagdaDatastore(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<ClusterStore> store, std::function<std::time_t()> clock,
                               std::function<std::string()> identities)
    : _logger(std::make_shared<loggers::LoggerScoped>("dagda_datastore", std::move(logger))),
      _store(std::move(store)),
      _clock(std::move(clock)),
      _identities(std::move(identities)) {}

std::string DagdaDatastore::name() const { return "dagda"; }

std::string DagdaDatastore::version() const { return "0.0.1"; }

bool DagdaDatastore::configure(const YAML::Node& own_root, const Config& system) {
  (void)own_root;
  _node_id = system.sip_node_id;
  _call_retention = system.calls_history_retention;
  return true;
}

bool DagdaDatastore::health() const { return is_connected(); }

void DagdaDatastore::connect(plugins::Executor on, plugins::StatusHandler handler) {
  // Open whatever the state: a node started before its cluster is founded serves once it is.
  _opened = true;
  auto state = _store->state();
  if (state.ok) _logger->info("Connected");
  _complete(std::move(on), std::move(handler), std::move(state));
}

void DagdaDatastore::close() {
  if (_opened.exchange(false)) _logger->info("Closed");
}

bool DagdaDatastore::is_connected() const { return _opened && _store->state().ok; }

plugins::Status DagdaDatastore::state() const { return _store->state(); }

template <typename Answer>
Answer DagdaDatastore::_failure(const std::exception_ptr& error, const char* operation) const {
  try {
    std::rethrow_exception(error);
  } catch (const Refused& refused) {
    return Answer::failure(refused.what(), refused.reason, refused.wait);
  } catch (const std::exception& unreadable) {
    _logger->warn(std::string(operation) + ": " + unreadable.what());
    return Answer::failure(std::string(operation) + " failed: " + unreadable.what());
  }
}

template <typename T, typename Body>
void DagdaDatastore::_answer(plugins::Executor on, plugins::Handler<T> handler, const char* operation, Body body) {
  boost::asio::co_spawn(on, std::move(body),
                        [this, self = shared_from_this(), on, handler = std::move(handler), operation](std::exception_ptr error, T value) mutable {
                          auto answer = error ? _failure<plugins::Result<T>>(error, operation) : plugins::Result<T>::success(std::move(value));
                          _complete(on, std::move(handler), std::move(answer));
                        });
}

template <typename Body>
void DagdaDatastore::_change(plugins::Executor on, plugins::StatusHandler handler, const char* operation, Body body) {
  boost::asio::co_spawn(on, std::move(body),
                        [this, self = shared_from_this(), on, handler = std::move(handler), operation](std::exception_ptr error, bool done) mutable {
                          auto answer = error ? _failure<plugins::Status>(error, operation) : _status(done, operation);
                          _complete(on, std::move(handler), std::move(answer));
                        });
}

DagdaDatastore::Task<void> DagdaDatastore::_commit(Changes changes) {
  auto writes = changes.drain();
  if (writes.empty()) co_return;

  auto start = [this, &writes](plugins::Executor on, plugins::StatusHandler handler) { _store->commit(std::move(on), std::move(writes), std::move(handler)); };
  co_await ask<plugins::Status>(start);
}

DagdaDatastore::Task<std::optional<std::string>> DagdaDatastore::_read(std::string space, std::string key) {
  using Answer = plugins::Result<std::optional<std::string>>;
  auto start = [&](plugins::Executor on, std::function<void(Answer)> handler) { _store->read(std::move(on), space, key, std::move(handler)); };
  auto answer = co_await ask<Answer>(start);
  co_return std::move(answer.value);
}

DagdaDatastore::Task<bool> DagdaDatastore::_decide(ClusterStore::Write write, std::optional<std::string> expected) {
  using Answer = plugins::Result<bool>;
  auto start = [&](plugins::Executor on, std::function<void(Answer)> handler) { _store->decide(std::move(on), write, expected, std::move(handler)); };
  const auto answer = co_await ask<Answer>(start);
  co_return answer.value;
}

DagdaDatastore::Task<ClusterStore::Page> DagdaDatastore::_walk(std::string space, std::string prefix, std::string after, std::size_t limit) {
  using Answer = plugins::Result<ClusterStore::Page>;
  auto start = [&](plugins::Executor on, std::function<void(Answer)> handler) { _store->walk(std::move(on), space, prefix, after, limit, std::move(handler)); };
  auto answer = co_await ask<Answer>(start);
  co_return std::move(answer.value);
}

DagdaDatastore::Task<std::vector<ClusterStore::Entry>> DagdaDatastore::_all(std::string space, std::string prefix) {
  std::vector<ClusterStore::Entry> entries;
  std::string after;
  while (true) {
    auto page = co_await _walk(space, prefix, after, kPage);
    std::move(page.entries.begin(), page.entries.end(), std::back_inserter(entries));
    if (!page.next) break;
    after = *page.next;
  }
  co_return entries;
}

DagdaDatastore::Task<std::optional<ClusterStore::Entry>> DagdaDatastore::_first(std::string space, std::string prefix) {
  std::optional<ClusterStore::Entry> first;
  std::string after;
  while (true) {
    auto page = co_await _walk(space, prefix, after, 1);
    if (!page.entries.empty()) first = std::move(page.entries.front());
    if (first || !page.next) break;
    after = *page.next;
  }
  co_return first;
}

// Realms.

void DagdaDatastore::realm_get_by_name(plugins::Executor on, std::string realm_name, plugins::Handler<std::shared_ptr<types::Realm>> handler) {
  _answer(std::move(on), std::move(handler), "realm_get_by_name", [this, prefix = part(realm_name) + "/"]() -> Task<std::shared_ptr<types::Realm>> {
    const auto entries = co_await _all(kRealms, prefix);
    co_return realm_of(realm_items(entries, prefix.size()));
  });
}

void DagdaDatastore::realm_create(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) {
  if (!realm || realm->name.empty()) return _complete(std::move(on), std::move(handler), _status(false, "realm_create"));

  _change(std::move(on), std::move(handler), "realm_create", [this, prefix = part(realm->name) + "/", value = records::serialise_realm(realm)]() -> Task<bool> {
    const auto turn = co_await _turns.take(kRealms + ("/" + prefix));
    const auto entries = co_await _all(kRealms, prefix);
    if (realm_items(entries, prefix.size()).contains("name")) throw taken("the realm");

    // Items an earlier realm of this name left behind are not this one's.
    Changes changes;
    for (const auto& entry : entries) changes.drop(kRealms, entry.key);
    const auto wanted = boost::json::parse(value);
    for (const auto& item : wanted.as_object()) changes.put(kRealms, prefix + std::string(item.key()), boost::json::serialize(item.value()));
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::realm_update(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) {
  if (!realm || realm->name.empty()) return _complete(std::move(on), std::move(handler), _status(false, "realm_update"));

  _change(std::move(on), std::move(handler), "realm_update", [this, prefix = part(realm->name) + "/", value = records::serialise_realm(realm)]() -> Task<bool> {
    const auto turn = co_await _turns.take(kRealms + ("/" + prefix));
    const auto entries = co_await _all(kRealms, prefix);
    const auto held = realm_items(entries, prefix.size());
    if (!held.contains("name")) co_return false;

    // Only what changed, so that two sides of a split that changed different items both keep theirs.
    Changes changes;
    const auto parsed = boost::json::parse(value);
    const auto& wanted = parsed.as_object();
    for (const auto& item : held) {
      if (!wanted.contains(item.key())) changes.drop(kRealms, prefix + std::string(item.key()));
    }
    for (const auto& item : wanted) {
      const auto* before = held.if_contains(item.key());
      if (before == nullptr || *before != item.value()) changes.put(kRealms, prefix + std::string(item.key()), boost::json::serialize(item.value()));
    }
    co_await _commit(std::move(changes));
    co_return true;
  });
}

// Its subscribers and their bindings go first, a page at a time; the realm goes last, so a deletion cut short can be
// asked for again.
void DagdaDatastore::realm_delete(plugins::Executor on, std::string realm_name, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "realm_delete", [this, realm_name]() -> Task<bool> {
    const auto prefix = part(realm_name) + "/";
    const auto turn = co_await _turns.take(kRealms + ("/" + prefix));
    const auto entries = co_await _all(kRealms, prefix);
    if (!realm_items(entries, prefix.size()).contains("name")) co_return false;

    const auto subscribers = part(Util::to_lower(realm_name)) + "/";
    std::string after;
    while (true) {
      const auto page = co_await _walk(kSubscribers, subscribers, after, kPage);
      Changes gone;
      for (const auto& entry : page.entries) {
        gone.drop(kSubscribers, entry.key);
        co_await _drop_bindings(subscriber_id_of(entry.key), gone);
      }
      co_await _commit(std::move(gone));
      if (!page.next) break;
      after = *page.next;
    }

    Changes changes;
    for (const auto& entry : entries) changes.drop(kRealms, entry.key);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::realm_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Realm>>> handler) {
  _answer(std::move(on), std::move(handler), "realm_list", [this]() -> Task<std::vector<std::shared_ptr<types::Realm>>> {
    const auto entries = co_await _all(kRealms, "");
    std::map<std::string, boost::json::object> found;
    for (const auto& entry : entries) {
      const auto split = entry.key.find('/');
      if (split == std::string::npos) continue;
      found[entry.key.substr(0, split)][entry.key.substr(split + 1)] = boost::json::parse(entry.value);
    }

    std::vector<std::shared_ptr<types::Realm>> realms;
    for (const auto& [name, items] : found) {
      if (auto realm = realm_of(items)) realms.push_back(std::move(realm));
    }
    co_return realms;
  });
}

// Users and trunks: "<name>/<identity>".

DagdaDatastore::Task<bool> DagdaDatastore::_named_create(std::string space, std::string name, std::string value) {
  const auto prefix = part(name) + "/";
  const auto turn = co_await _turns.take(space + "/" + prefix);
  const auto held = co_await _first(space, prefix);
  if (held) throw taken(name);

  Changes changes;
  changes.put(space, prefix + part(_identities()), std::move(value));
  co_await _commit(std::move(changes));
  co_return true;
}

DagdaDatastore::Task<bool> DagdaDatastore::_named_update(std::string space, std::string name, std::string value) {
  const auto prefix = part(name) + "/";
  const auto turn = co_await _turns.take(space + "/" + prefix);
  const auto held = co_await _first(space, prefix);
  if (!held) co_return false;

  Changes changes;
  changes.put(space, held->key, std::move(value));
  co_await _commit(std::move(changes));
  co_return true;
}

void DagdaDatastore::user_get(plugins::Executor on, std::string username, plugins::Handler<std::shared_ptr<types::User>> handler) {
  _answer(std::move(on), std::move(handler), "user_get", [this, prefix = part(types::User::normalise(username)) + "/"]() -> Task<std::shared_ptr<types::User>> {
    const auto held = co_await _first(kAdministrators, prefix);
    if (!held) co_return nullptr;
    co_return records::parse_user(held->value);
  });
}

void DagdaDatastore::user_create(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) {
  if (!user || user->username.empty()) return _complete(std::move(on), std::move(handler), _status(false, "user_create"));

  _change(std::move(on), std::move(handler), "user_create",
          [this, key = user->key(), value = records::serialise_user(user)]() -> Task<bool> { co_return co_await _named_create(kAdministrators, key, value); });
}

void DagdaDatastore::user_update(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) {
  if (!user || user->username.empty()) return _complete(std::move(on), std::move(handler), _status(false, "user_update"));

  _change(std::move(on), std::move(handler), "user_update",
          [this, key = user->key(), value = records::serialise_user(user)]() -> Task<bool> { co_return co_await _named_update(kAdministrators, key, value); });
}

// Every user of the name, so that none made apart is left able to sign in, and their sessions with them.
void DagdaDatastore::user_delete(plugins::Executor on, std::string username, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "user_delete", [this, key = types::User::normalise(username)]() -> Task<bool> {
    const auto prefix = part(key) + "/";
    const auto turn = co_await _turns.take(kAdministrators + ("/" + prefix));
    const auto held = co_await _all(kAdministrators, prefix);
    if (held.empty()) co_return false;

    Changes changes;
    for (const auto& entry : held) changes.drop(kAdministrators, entry.key);
    co_await _drop_sessions(key, changes);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::user_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::User>>> handler) {
  _answer(std::move(on), std::move(handler), "user_list", [this]() -> Task<std::vector<std::shared_ptr<types::User>>> {
    const auto entries = co_await _all(kAdministrators, "");
    std::vector<std::shared_ptr<types::User>> users;
    users.reserve(entries.size());
    for (const auto& entry : entries) users.push_back(records::parse_user(entry.value));
    co_return users;
  });
}

void DagdaDatastore::trunk_get(plugins::Executor on, std::string name, plugins::Handler<std::shared_ptr<types::Trunk>> handler) {
  _answer(std::move(on), std::move(handler), "trunk_get", [this, prefix = part(types::Trunk::normalise(name)) + "/"]() -> Task<std::shared_ptr<types::Trunk>> {
    const auto held = co_await _first(kTrunks, prefix);
    if (!held) co_return nullptr;
    co_return parse_trunk(held->value);
  });
}

void DagdaDatastore::trunk_create(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) {
  if (!trunk || trunk->name.empty()) return _complete(std::move(on), std::move(handler), _status(false, "trunk_create"));

  _change(std::move(on), std::move(handler), "trunk_create", [this, key = trunk->key(), value = boost::json::serialize(trunk->to_json())]() -> Task<bool> {
    co_return co_await _named_create(kTrunks, key, value);
  });
}

void DagdaDatastore::trunk_update(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) {
  if (!trunk || trunk->name.empty()) return _complete(std::move(on), std::move(handler), _status(false, "trunk_update"));

  _change(std::move(on), std::move(handler), "trunk_update", [this, key = trunk->key(), value = boost::json::serialize(trunk->to_json())]() -> Task<bool> {
    co_return co_await _named_update(kTrunks, key, value);
  });
}

void DagdaDatastore::trunk_delete(plugins::Executor on, std::string name, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "trunk_delete", [this, key = part(types::Trunk::normalise(name))]() -> Task<bool> {
    const auto prefix = key + "/";
    const auto turn = co_await _turns.take(kTrunks + ("/" + prefix));
    const auto held = co_await _all(kTrunks, prefix);

    Changes changes;
    for (const auto& entry : held) changes.drop(kTrunks, entry.key);
    changes.drop(kTrunkStatus, key);
    co_await _commit(std::move(changes));
    co_return !held.empty();
  });
}

void DagdaDatastore::trunk_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Trunk>>> handler) {
  _answer(std::move(on), std::move(handler), "trunk_list", [this]() -> Task<std::vector<std::shared_ptr<types::Trunk>>> {
    const auto entries = co_await _all(kTrunks, "");
    std::vector<std::shared_ptr<types::Trunk>> trunks;
    trunks.reserve(entries.size());
    for (const auto& entry : entries) trunks.push_back(parse_trunk(entry.value));
    co_return trunks;
  });
}

void DagdaDatastore::trunk_status_set(plugins::Executor on, std::string name, boost::json::object status, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "trunk_status_set",
          [this, key = part(types::Trunk::normalise(name)), value = boost::json::serialize(status)]() -> Task<bool> {
            Changes changes;
            changes.put(kTrunkStatus, key, value);
            co_await _commit(std::move(changes));
            co_return true;
          });
}

void DagdaDatastore::trunk_status_get(plugins::Executor on, std::string name, plugins::Handler<std::optional<boost::json::object>> handler) {
  _answer(std::move(on), std::move(handler), "trunk_status_get",
          [this, key = part(types::Trunk::normalise(name))]() -> Task<std::optional<boost::json::object>> {
            const auto value = co_await _read(kTrunkStatus, key);
            std::optional<boost::json::object> status;
            if (value) status = boost::json::parse(*value).as_object();
            co_return status;
          });
}

// Re-offers: each node writes its own count, and a list adds them up.

void DagdaDatastore::reoffer_record(plugins::Executor on, std::string subscriber, media::Profile rejected, std::optional<media::Profile> took,
                                    plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "reoffer_record", [this, subscriber, rejected, took]() -> Task<bool> {
    const auto key = part(subscriber) + "/" + std::string(media::setting_name(rejected)) + "/" + part(_node_id);
    const auto turn = co_await _turns.take(kReoffers + ("/" + key));
    const auto held = co_await _read(kReoffers, key);

    media::Reoffer entry;
    if (held) entry = records::parse_reoffer(*held).value_or(media::Reoffer{});
    entry.subscriber = subscriber;
    entry.rejected = rejected;
    entry.took = took;
    entry.count++;
    entry.last_at = _clock();

    Changes changes;
    changes.put(kReoffers, key, records::serialise_reoffer(entry), kReofferSeconds);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::reoffer_list(plugins::Executor on, plugins::Handler<std::vector<media::Reoffer>> handler) {
  _answer(std::move(on), std::move(handler), "reoffer_list", [this]() -> Task<std::vector<media::Reoffer>> {
    const auto entries = co_await _all(kReoffers, "");
    std::map<std::string, media::Reoffer> found;
    for (const auto& entry : entries) {
      const auto cell = records::parse_reoffer(entry.value);
      if (!cell) continue;

      const auto [sum, first] = found.try_emplace(entry.key.substr(0, entry.key.rfind('/')), *cell);
      if (first) continue;
      const auto count = sum->second.count + cell->count;
      if (cell->last_at > sum->second.last_at) sum->second = *cell;
      sum->second.count = count;
    }

    std::vector<media::Reoffer> out;
    out.reserve(found.size());
    for (auto& [key, sum] : found) out.push_back(std::move(sum));
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.last_at > b.last_at; });
    co_return out;
  });
}

// Leases and counters.

void DagdaDatastore::lease(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds, plugins::Handler<bool> handler) {
  if (seconds > kLongestLeaseSeconds) {
    return _complete(std::move(on), std::move(handler),
                     plugins::Result<bool>::failure("lease: a term is " + std::to_string(kLongestLeaseSeconds) + " seconds at most"));
  }
  _store->lease(std::move(on), std::move(name), std::move(holder), seconds, std::move(handler));
}

void DagdaDatastore::counter_add(plugins::Executor on, std::string name, std::int64_t delta, std::uint32_t seconds, plugins::Handler<std::int64_t> handler) {
  _answer(std::move(on), std::move(handler), "counter_add", [this, prefix = part(name) + "/", delta, seconds]() -> Task<std::int64_t> {
    const auto turn = co_await _turns.take(kCounters + ("/" + prefix));
    const auto entries = co_await _all(kCounters, prefix);
    const auto own_key = prefix + part(_node_id);
    const auto now = _clock();

    std::optional<Cell> own;
    std::optional<Cell> other;
    std::int64_t others = 0;
    for (const auto& entry : entries) {
      const auto cell = parse_cell(entry.value);
      if (!cell.live(now)) continue;
      if (entry.key == own_key) {
        own = cell;
      } else {
        others += cell.count;
        if (!other) other = cell;
      }
    }

    // A window already open elsewhere is this one's too, so that its cells lapse together.
    if (!own) {
      own = Cell{};
      if (other) {
        own->until = other->until;
      } else if (seconds != 0) {
        own->until = now + static_cast<std::time_t>(seconds);
      }
    }
    own->count += delta;

    Changes changes;
    if (own->count == 0 && own->until == 0) {
      changes.drop(kCounters, own_key);
    } else {
      changes.put(kCounters, own_key, serialise_cell(*own), own->until == 0 ? 0 : seconds_until(own->until, now));
    }
    co_await _commit(std::move(changes));
    co_return others + own->count;
  });
}

void DagdaDatastore::counter_get(plugins::Executor on, std::string name, plugins::Handler<std::int64_t> handler) {
  _answer(std::move(on), std::move(handler), "counter_get", [this, prefix = part(name) + "/"]() -> Task<std::int64_t> {
    const auto entries = co_await _all(kCounters, prefix);
    const auto now = _clock();
    std::int64_t total = 0;
    for (const auto& entry : entries) {
      const auto cell = parse_cell(entry.value);
      if (cell.live(now)) total += cell.count;
    }
    co_return total;
  });
}

// Sessions: "t/<token hash>", and "u/<user>/<token hash>" to revoke by.

void DagdaDatastore::session_create(plugins::Executor on, types::Session session, plugins::StatusHandler handler) {
  if (session.token_hash.empty() || session.username.empty()) return _complete(std::move(on), std::move(handler), _status(false, "session_create"));

  session.username = types::User::normalise(session.username);
  _change(std::move(on), std::move(handler), "session_create", [this, session]() -> Task<bool> {
    const auto now = _clock();
    if (session.expires_at <= now) {
      _logger->warn("session_create: refusing to create already-expired session");
      co_return false;
    }

    const auto key = "t/" + part(session.token_hash);
    const auto turn = co_await _turns.take(kSessions + ("/" + key));
    const auto held = co_await _read(kSessions, key);

    Changes changes;
    if (held) changes.drop(kSessions, session_index(records::parse_session(*held)->username, session.token_hash));
    const auto seconds = seconds_until(session.expires_at, now);
    changes.put(kSessions, key, records::serialise_session(session), seconds);
    changes.put(kSessions, session_index(session.username, session.token_hash), session.token_hash, seconds);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::session_get(plugins::Executor on, std::string token_hash, plugins::Handler<std::shared_ptr<types::Session>> handler) {
  _answer(std::move(on), std::move(handler), "session_get", [this, key = "t/" + part(token_hash)]() -> Task<std::shared_ptr<types::Session>> {
    const auto held = co_await _read(kSessions, key);
    if (!held) co_return nullptr;

    auto session = records::parse_session(*held);
    if (session->expires_at <= _clock()) co_return nullptr;
    co_return session;
  });
}

void DagdaDatastore::session_delete(plugins::Executor on, std::string token_hash, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "session_delete", [this, token_hash]() -> Task<bool> {
    const auto key = "t/" + part(token_hash);
    const auto turn = co_await _turns.take(kSessions + ("/" + key));
    const auto held = co_await _read(kSessions, key);
    if (!held) co_return true;

    Changes changes;
    changes.drop(kSessions, key);
    changes.drop(kSessions, session_index(records::parse_session(*held)->username, token_hash));
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::session_delete_for_user(plugins::Executor on, std::string username, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "session_delete_for_user", [this, key = types::User::normalise(username)]() -> Task<bool> {
    Changes changes;
    co_await _drop_sessions(key, changes);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

DagdaDatastore::Task<void> DagdaDatastore::_drop_sessions(std::string user_key, Changes& changes) {
  const auto entries = co_await _all(kSessions, session_index(user_key, ""));
  for (const auto& entry : entries) {
    changes.drop(kSessions, entry.key);
    changes.drop(kSessions, "t/" + part(entry.value));
  }
}

// Subscribers: "<host>/<user>/<id>". Of two made apart under one name the lowest ID answers, on every node.

void DagdaDatastore::subscriber_get(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity,
                                    plugins::Handler<std::shared_ptr<types::Subscriber>> handler) {
  if (!identity || !identity->uri) return _complete(std::move(on), std::move(handler), plugins::Result<std::shared_ptr<types::Subscriber>>::success(nullptr));

  // The answer carries the identity it was asked with, and so this request's tags.
  _answer(std::move(on), std::move(handler), "subscriber_get",
          [this, identity, prefix = subscriber_prefix(*identity->uri)]() -> Task<std::shared_ptr<types::Subscriber>> {
            const auto held = co_await _first(kSubscribers, prefix);
            if (!held) co_return nullptr;
            co_return records::parse_subscriber(held->value, identity);
          });
}

void DagdaDatastore::subscriber_create(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) {
  if (!subscriber || !subscriber->identity || !subscriber->identity->uri) {
    return _complete(std::move(on), std::move(handler), _status(false, "subscriber_create"));
  }

  _change(
      std::move(on), std::move(handler), "subscriber_create",
      [this, id = subscriber->id, prefix = subscriber_prefix(*subscriber->identity->uri), value = records::serialise_subscriber(subscriber)]() -> Task<bool> {
        const auto turn = co_await _turns.take(kSubscribers + ("/" + prefix));
        const auto held = co_await _first(kSubscribers, prefix);
        if (held) throw taken("the subscriber");

        Changes changes;
        changes.put(kSubscribers, prefix + digits(id), value);
        co_await _commit(std::move(changes));
        co_return true;
      });
}

void DagdaDatastore::subscriber_update(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) {
  if (!subscriber || !subscriber->identity || !subscriber->identity->uri) {
    return _complete(std::move(on), std::move(handler), _status(false, "subscriber_update"));
  }

  _change(
      std::move(on), std::move(handler), "subscriber_update",
      [this, id = subscriber->id, prefix = subscriber_prefix(*subscriber->identity->uri), value = records::serialise_subscriber(subscriber)]() -> Task<bool> {
        const auto turn = co_await _turns.take(kSubscribers + ("/" + prefix));
        const auto held = co_await _all(kSubscribers, prefix);
        if (held.empty()) co_return false;

        // One given a new ID takes the place of the one that answered for the name.
        const auto key = prefix + digits(id);
        const bool known = std::any_of(held.begin(), held.end(), [&](const auto& entry) { return entry.key == key; });

        Changes changes;
        if (!known) changes.drop(kSubscribers, held.front().key);
        changes.put(kSubscribers, key, value);
        co_await _commit(std::move(changes));
        co_return true;
      });
}

void DagdaDatastore::subscriber_delete(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity, plugins::StatusHandler handler) {
  if (!identity || !identity->uri) return _complete(std::move(on), std::move(handler), _status(false, "subscriber_delete"));

  _change(std::move(on), std::move(handler), "subscriber_delete", [this, prefix = subscriber_prefix(*identity->uri)]() -> Task<bool> {
    const auto turn = co_await _turns.take(kSubscribers + ("/" + prefix));
    const auto held = co_await _all(kSubscribers, prefix);
    if (held.empty()) co_return false;

    Changes changes;
    for (const auto& entry : held) {
      changes.drop(kSubscribers, entry.key);
      co_await _drop_bindings(subscriber_id_of(entry.key), changes);
    }
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::subscriber_list(plugins::Executor on, std::string realm_name, plugins::Handler<std::vector<std::shared_ptr<types::Subscriber>>> handler) {
  _answer(
      std::move(on), std::move(handler), "subscriber_list",
      [this, prefix = realm_name.empty() ? std::string() : part(Util::to_lower(realm_name)) + "/"]() -> Task<std::vector<std::shared_ptr<types::Subscriber>>> {
        const auto entries = co_await _all(kSubscribers, prefix);
        std::vector<std::shared_ptr<types::Subscriber>> subscribers;
        subscribers.reserve(entries.size());
        for (const auto& entry : entries) subscribers.push_back(stored_subscriber(entry.value));
        co_return subscribers;
      });
}

// Bindings: "<subscriber id>/<user:host:port>".

void DagdaDatastore::subscriber_register(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, types::Location binding,
                                         std::uint32_t expires_seconds, plugins::StatusHandler handler) {
  if (!subscriber || !binding.contact) return _complete(std::move(on), std::move(handler), _status(false, "subscriber_register"));

  // The lifetime the client was told in its 200, or the default (RFC 3261 10.2.1).
  const auto seconds = expires_seconds > 0 ? expires_seconds : kDefaultRegistrationSeconds;
  binding.subscriber_id = subscriber->id;
  binding.registered_at = _clock();
  binding.expires_at = binding.registered_at + static_cast<std::time_t>(seconds);
  binding.nat = Util::is_ipv4(binding.contact->host) && Util::is_ipv4_private(binding.contact->host);

  _change(std::move(on), std::move(handler), "subscriber_register",
          [this, seconds, key = binding_key(subscriber->id, *binding.contact), value = records::serialise_location(binding)]() -> Task<bool> {
            const auto turn = co_await _turns.take(kBindings + ("/" + key));
            Changes changes;
            changes.put(kBindings, key, value, seconds);
            co_await _commit(std::move(changes));
            co_return true;
          });
}

void DagdaDatastore::subscriber_unregister(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                           plugins::StatusHandler handler) {
  if (!subscriber || !contact) return _complete(std::move(on), std::move(handler), _status(false, "subscriber_unregister"));

  _change(std::move(on), std::move(handler), "subscriber_unregister", [this, key = binding_key(subscriber->id, *contact)]() -> Task<bool> {
    const auto turn = co_await _turns.take(kBindings + ("/" + key));
    const auto held = co_await _read(kBindings, key);
    if (!held) co_return false;

    Changes changes;
    changes.drop(kBindings, key);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::subscriber_unregister_flow(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                                std::string node_id, std::string flow_id, plugins::Handler<bool> handler) {
  if (!subscriber || !contact) return _complete(std::move(on), std::move(handler), plugins::Result<bool>::success(false));

  _answer(std::move(on), std::move(handler), "subscriber_unregister_flow",
          [this, key = binding_key(subscriber->id, *contact), node_id, flow_id]() -> Task<bool> {
            const auto turn = co_await _turns.take(kBindings + ("/" + key));
            const auto held = co_await _read(kBindings, key);
            if (!held) co_return false;

            const auto binding = records::parse_location(*held);
            if (binding.node_id != node_id || binding.flow_id != flow_id || binding.expires_at <= _clock()) co_return false;

            Changes changes;
            changes.drop(kBindings, key);
            co_await _commit(std::move(changes));
            co_return true;
          });
}

void DagdaDatastore::location_list(plugins::Executor on, std::uint64_t subscriber_id, plugins::Handler<std::vector<types::Location>> handler) {
  _answer(std::move(on), std::move(handler), "location_list", [this, prefix = std::to_string(subscriber_id) + "/"]() -> Task<std::vector<types::Location>> {
    const auto entries = co_await _all(kBindings, prefix);
    const auto now = _clock();
    std::vector<types::Location> locations;
    for (const auto& entry : entries) {
      auto location = records::parse_location(entry.value);
      if (location.expires_at > now) locations.push_back(std::move(location));
    }
    co_return locations;
  });
}

DagdaDatastore::Task<void> DagdaDatastore::_drop_bindings(std::uint64_t subscriber_id, Changes& changes) {
  const auto entries = co_await _all(kBindings, std::to_string(subscriber_id) + "/");
  for (const auto& entry : entries) changes.drop(kBindings, entry.key);
}

// Calls: "o/<id>" while open and "s/<address of record>/<id>" for each subscriber in it; "h/<ended, latest first>/<id>"
// once ended, and "e/<id>" with that key.

DagdaDatastore::Task<std::shared_ptr<Call>> DagdaDatastore::_call_read(std::string id) {
  auto value = co_await _read(kCalls, "o/" + part(id));
  if (!value) {
    const auto ended = co_await _read(kCalls, "e/" + part(id));
    if (ended) value = co_await _read(kCalls, *ended);
  }
  if (!value) co_return nullptr;
  co_return records::parse_call(*value);
}

// Puts or drops every key a call has, so that after a split the later write is the whole of it.
DagdaDatastore::Task<bool> DagdaDatastore::_call_write(CallRecord call, bool existing) {
  const auto id = part(call.id);
  const auto turn = co_await _turns.take(kCalls + ("/" + id));
  const auto open = co_await _read(kCalls, "o/" + id);
  const auto ended = co_await _read(kCalls, "e/" + id);
  if (existing && !open && !ended) co_return false;

  Changes changes;
  changes.drop(kCalls, "o/" + id);
  changes.drop(kCalls, "e/" + id);
  if (ended) changes.drop(kCalls, *ended);
  if (open) {
    const auto old = records::parse_call(*open);
    for (const auto& participant : old->participants) {
      if (!participant.subscriber.empty()) changes.drop(kCalls, "s/" + part(participant.subscriber) + "/" + id);
    }
  }

  if (call.ended) {
    const auto now = _clock();
    const auto ended_at = call.ended_at != 0 ? call.ended_at : now;
    const auto seconds = _call_retention == 0 ? 0 : seconds_until(ended_at + static_cast<std::time_t>(_call_retention), now);
    const auto key = "h/" + digits(std::numeric_limits<std::uint64_t>::max() - static_cast<std::uint64_t>(ended_at)) + "/" + id;
    for (const auto& subscriber : call.subscribers) changes.drop(kCalls, "s/" + part(subscriber) + "/" + id);
    changes.put(kCalls, key, std::move(call.value), seconds);
    changes.put(kCalls, "e/" + id, key, seconds);
  } else {
    changes.put(kCalls, "o/" + id, std::move(call.value));
    for (const auto& subscriber : call.subscribers) changes.put(kCalls, "s/" + part(subscriber) + "/" + id, call.id);
  }
  co_await _commit(std::move(changes));
  co_return true;
}

void DagdaDatastore::call_create(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) {
  if (!call || call->id.empty()) return _complete(std::move(on), std::move(handler), _status(false, "call_create"));

  _change(std::move(on), std::move(handler), "call_create",
          [this, record = CallRecord(call)]() -> Task<bool> { co_return co_await _call_write(record, false); });
}

void DagdaDatastore::call_update(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) {
  if (!call || call->id.empty()) return _complete(std::move(on), std::move(handler), _status(false, "call_update"));

  _change(std::move(on), std::move(handler), "call_update",
          [this, record = CallRecord(call)]() -> Task<bool> { co_return co_await _call_write(record, true); });
}

void DagdaDatastore::call_get(plugins::Executor on, std::string id, plugins::Handler<std::shared_ptr<Call>> handler) {
  _answer(std::move(on), std::move(handler), "call_get", [this, id]() -> Task<std::shared_ptr<Call>> { co_return co_await _call_read(id); });
}

void DagdaDatastore::call_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
  _answer(std::move(on), std::move(handler), "call_list", [this]() -> Task<std::vector<std::shared_ptr<Call>>> {
    const auto entries = co_await _all(kCalls, "o/");
    std::vector<std::shared_ptr<Call>> calls;
    calls.reserve(entries.size());
    for (const auto& entry : entries) calls.push_back(records::parse_call(entry.value));
    co_return calls;
  });
}

void DagdaDatastore::call_history(plugins::Executor on, std::size_t limit, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
  _answer(std::move(on), std::move(handler), "call_history", [this, limit]() -> Task<std::vector<std::shared_ptr<Call>>> {
    struct Ended {
      std::string when;
      std::shared_ptr<Call> call;
    };
    std::vector<Ended> found;

    // The keys give the latest first. Of calls that ended in one second the larger ID comes first, so a second is read
    // to its end before the list is cut.
    constexpr std::size_t kWhen = 2 + 20;
    std::string after;
    bool more = limit > 0;
    while (more) {
      const auto page = co_await _walk(kCalls, "h/", after, kPage);
      for (const auto& entry : page.entries) {
        auto when = entry.key.substr(0, kWhen);
        if (found.size() >= limit && found.back().when != when) {
          more = false;
          break;
        }
        const auto believed = co_await _read(kCalls, "e/" + entry.key.substr(kWhen + 1));
        if (believed && *believed == entry.key) found.push_back(Ended{std::move(when), records::parse_call(entry.value)});
      }
      if (!page.next) break;
      after = *page.next;
    }

    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.when != b.when ? a.when < b.when : a.call->id > b.call->id; });
    std::vector<std::shared_ptr<Call>> calls;
    for (auto& each : found) {
      if (calls.size() == limit) break;
      calls.push_back(std::move(each.call));
    }
    co_return calls;
  });
}

void DagdaDatastore::call_list_for_subscriber(plugins::Executor on, std::string aor, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
  _answer(std::move(on), std::move(handler), "call_list_for_subscriber", [this, aor]() -> Task<std::vector<std::shared_ptr<Call>>> {
    std::vector<std::shared_ptr<Call>> calls;
    if (aor.empty()) co_return calls;

    const auto entries = co_await _all(kCalls, "s/" + part(aor) + "/");
    for (const auto& entry : entries) {
      const auto value = co_await _read(kCalls, "o/" + part(entry.value));
      if (!value) continue;
      auto call = records::parse_call(*value);
      if (has_subscriber(*call, aor)) calls.push_back(std::move(call));
    }
    co_return calls;
  });
}

// Presence: "r/<id>" is the record, "a/<presentity>/<id>" and "n/<node>/<id>" find it.

DagdaDatastore::Task<std::optional<types::PresenceRecord>> DagdaDatastore::_presence_read(types::PresenceRecord::Kind kind, std::string id) {
  std::optional<types::PresenceRecord> record;
  const auto value = co_await _read(presence_space(kind), "r/" + part(id));
  if (value) record = records::parse_presence(*value);
  if (record && record->expires_at <= _clock()) record.reset();
  co_return record;
}

DagdaDatastore::Task<std::vector<types::PresenceRecord>> DagdaDatastore::_presence_indexed(types::PresenceRecord::Kind kind, std::string prefix) {
  const auto entries = co_await _all(presence_space(kind), prefix);
  std::vector<types::PresenceRecord> found;
  for (const auto& entry : entries) {
    auto record = co_await _presence_read(kind, entry.value);
    if (record) found.push_back(std::move(*record));
  }
  co_return found;
}

void DagdaDatastore::presence_put(plugins::Executor on, types::PresenceRecord record, std::uint32_t seconds, plugins::StatusHandler handler) {
  if (record.id.empty() || record.aor.empty() || seconds == 0) {
    return _complete(std::move(on), std::move(handler), plugins::Status::failure("presence_put: a record needs an id, a presentity and a lifetime"));
  }

  record.expires_at = _clock() + static_cast<std::time_t>(seconds);
  _change(std::move(on), std::move(handler), "presence_put", [this, record, seconds]() -> Task<bool> {
    const auto space = presence_space(record.kind);
    const auto key = "r/" + part(record.id);
    const auto turn = co_await _turns.take(space + "/" + key);
    const auto old = co_await _presence_read(record.kind, record.id);

    Changes changes;
    if (old) {
      for (const auto& index : presence_indexes(*old)) changes.drop(space, index);
    }
    changes.put(space, key, records::serialise_presence(record), seconds);
    for (const auto& index : presence_indexes(record)) changes.put(space, index, record.id, seconds);
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::presence_get(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id,
                                  plugins::Handler<std::optional<types::PresenceRecord>> handler) {
  _answer(std::move(on), std::move(handler), "presence_get",
          [this, kind, id]() -> Task<std::optional<types::PresenceRecord>> { co_return co_await _presence_read(kind, id); });
}

void DagdaDatastore::presence_list(plugins::Executor on, std::string aor, types::PresenceRecord::Kind kind,
                                   plugins::Handler<std::vector<types::PresenceRecord>> handler) {
  _answer(std::move(on), std::move(handler), "presence_list", [this, aor, kind]() -> Task<std::vector<types::PresenceRecord>> {
    auto found = co_await _presence_indexed(kind, "a/" + part(aor) + "/");
    std::erase_if(found, [&](const auto& record) { return record.aor != aor; });
    co_return found;
  });
}

void DagdaDatastore::presence_delete(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id, plugins::StatusHandler handler) {
  _change(std::move(on), std::move(handler), "presence_delete", [this, kind, id]() -> Task<bool> {
    const auto space = presence_space(kind);
    const auto key = "r/" + part(id);
    const auto turn = co_await _turns.take(space + "/" + key);
    const auto old = co_await _presence_read(kind, id);

    Changes changes;
    changes.drop(space, key);
    if (old) {
      for (const auto& index : presence_indexes(*old)) changes.drop(space, index);
    }
    co_await _commit(std::move(changes));
    co_return true;
  });
}

// The removal of the old record is decided, so of two requests naming one entity tag, on any nodes, one succeeds
// (RFC 3903 section 6). The new record is an ordinary write after it.
void DagdaDatastore::presence_replace(plugins::Executor on, types::PresenceRecord::Kind kind, std::string old_id, std::optional<types::PresenceRecord> record,
                                      std::uint32_t seconds, plugins::Handler<bool> handler) {
  if (auto refusal = _replacement_refusal(kind, old_id, record, seconds); !refusal.empty()) {
    return _complete(std::move(on), std::move(handler), plugins::Result<bool>::failure(std::move(refusal)));
  }

  if (record) record->expires_at = _clock() + static_cast<std::time_t>(seconds);
  _answer(std::move(on), std::move(handler), "presence_replace", [this, kind, old_id, record, seconds]() -> Task<bool> {
    const auto space = presence_space(kind);
    const auto key = "r/" + part(old_id);
    const auto turn = co_await _turns.take(space + "/" + key);
    const auto held = co_await _read(space, key);
    if (!held) co_return false;
    const auto old = records::parse_presence(*held);
    if (!old || old->expires_at <= _clock()) co_return false;

    ClusterStore::Write removal;
    removal.space = space;
    removal.key = key;
    const bool taken = co_await _decide(std::move(removal), held);
    if (!taken) co_return false;

    Changes changes;
    for (const auto& index : presence_indexes(*old)) changes.drop(space, index);
    if (record) {
      changes.put(space, "r/" + part(record->id), records::serialise_presence(*record), seconds);
      for (const auto& index : presence_indexes(*record)) changes.put(space, index, record->id, seconds);
    }
    co_await _commit(std::move(changes));
    co_return true;
  });
}

void DagdaDatastore::presence_list_node(plugins::Executor on, std::string node_id, plugins::Handler<std::vector<types::PresenceRecord>> handler) {
  _answer(std::move(on), std::move(handler), "presence_list_node", [this, node_id]() -> Task<std::vector<types::PresenceRecord>> {
    std::vector<types::PresenceRecord> found;
    if (node_id.empty()) co_return found;

    const auto prefix = "n/" + part(node_id) + "/";
    found = co_await _presence_indexed(types::PresenceRecord::Kind::Subscription, prefix);
    auto published = co_await _presence_indexed(types::PresenceRecord::Kind::Publication, prefix);
    std::move(published.begin(), published.end(), std::back_inserter(found));
    std::erase_if(found, [&](const auto& record) { return record.node_id != node_id; });
    co_return found;
  });
}

}  // namespace athenasip::datastores
