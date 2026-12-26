//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "redis_datastore.h"

#include <boost/asio/consign.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/json.hpp>
#include <boost/system/system_error.hpp>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "../config.h"

namespace athenasip::datastores {
namespace {

RedisError make_redis_response_error(const std::string& diagnostic) {
  return RedisError(boost::system::errc::make_error_code(boost::system::errc::protocol_error), diagnostic);
}

std::string json_string(const boost::json::object& obj, const char* key) {
  const auto* value = obj.if_contains(key);
  if (value == nullptr || !value->is_string()) {
    throw std::runtime_error(std::string("Missing or non-string JSON field: ") + key);
  }

  return std::string(value->as_string().c_str());
}

std::uint64_t json_uint64(const boost::json::object& obj, const char* key) {
  const auto* value = obj.if_contains(key);
  if (value == nullptr) {
    throw std::runtime_error(std::string("Missing JSON field: ") + key);
  }

  if (value->is_uint64()) {
    return value->as_uint64();
  }

  if (value->is_int64()) {
    const auto signed_value = value->as_int64();
    if (signed_value < 0) {
      throw std::runtime_error(std::string("Negative value for unsigned JSON field: ") + key);
    }
    return static_cast<std::uint64_t>(signed_value);
  }

  if (value->is_string()) {
    return static_cast<std::uint64_t>(std::stoull(std::string(value->as_string().c_str())));
  }

  throw std::runtime_error(std::string("Non-integer JSON field: ") + key);
}

std::uint32_t json_uint32(const boost::json::object& obj, const char* key) {
  const auto value = json_uint64(obj, key);
  if (value > std::numeric_limits<std::uint32_t>::max()) {
    throw std::runtime_error(std::string("JSON field out of uint32 range: ") + key);
  }
  return static_cast<std::uint32_t>(value);
}

std::uint16_t parse_port(std::string value) {
  if (value.empty()) {
    return 6379;
  }

  const auto parsed = std::stoul(value);
  if (parsed > std::numeric_limits<std::uint16_t>::max()) {
    throw std::runtime_error("Redis URL port is out of range: " + value);
  }

  return static_cast<std::uint16_t>(parsed);
}

types::Location parse_location(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  types::Location location;
  location.subscriber_id = json_uint64(obj, "subscriber_id");
  location.contact = std::make_shared<types::SIPUri>(json_string(obj, "contact"));
  location.registered_at = static_cast<std::time_t>(json_uint64(obj, "registered_at"));
  location.expires_at = static_cast<std::time_t>(json_uint64(obj, "expires_at"));
  location.nat = json_string(obj, "nat") == "Y";

  if (obj.if_contains("node_id")) location.node_id = json_string(obj, "node_id");
  if (obj.if_contains("flow_id")) location.flow_id = json_string(obj, "flow_id");
  if (obj.if_contains("path")) location.path = json_string(obj, "path");
  if (obj.if_contains("instance")) location.instance = json_string(obj, "instance");
  if (const auto* reg_id = obj.if_contains("reg_id"); reg_id != nullptr && reg_id->is_number()) location.reg_id = reg_id->to_number<std::uint32_t>();
  if (obj.if_contains("call_id")) location.call_id = json_string(obj, "call_id");
  if (const auto* cseq = obj.if_contains("cseq"); cseq != nullptr && cseq->is_number()) location.cseq = cseq->to_number<std::uint64_t>();
  if (const auto* push = obj.if_contains("push"); push != nullptr && push->is_bool()) location.push = push->as_bool();

  return location;
}

// A list is a set read followed by a read per member. With nothing to block on, each
// step starts the next from its own completion; done() runs at the end.
using SequenceStep = std::function<void(std::string, std::function<void()>)>;

void run_sequence(std::shared_ptr<std::vector<std::string>> items, std::size_t index, std::shared_ptr<SequenceStep> step,
                  std::shared_ptr<std::function<void()>> done) {
  if (index >= items->size()) {
    if (*done) (*done)();
    return;
  }

  const auto item = (*items)[index];
  (*step)(item, [items, index, step, done]() { run_sequence(items, index + 1, step, done); });
}

void run_sequence(std::vector<std::string> items, SequenceStep step, std::function<void()> done) {
  run_sequence(std::make_shared<std::vector<std::string>>(std::move(items)), 0, std::make_shared<SequenceStep>(std::move(step)),
               std::make_shared<std::function<void()>>(std::move(done)));
}

}  // namespace

RedisDatastore::RedisDatastore(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<types::URL> url)
    : _logger(std::make_shared<loggers::LoggerScoped>("redis_datastore", std::move(logger))), _url(std::move(url)) {
  _apply_url(_url);
}

RedisDatastore::~RedisDatastore() { close(); }

std::string RedisDatastore::name() const { return "redis"; }

std::string RedisDatastore::version() const { return "0.0.1"; }

void RedisDatastore::close() {
  _stop();

  // Joined even when _started is already false: a connect that failed stops from the thread itself.
  if (!_io_thread.joinable()) return;
  _io_thread.join();

  _connection.reset();
  _io_context.restart();
}

void RedisDatastore::_stop() {
  if (!_started.exchange(false)) return;

  // The connection answers everything still waiting on its own thread, and the thread stops once it has.
  if (_connection) _connection->stop();
  boost::asio::post(_io_context, [this]() { _io_context.stop(); });

  _work_guard.reset();
}

bool RedisDatastore::is_connected() const { return _started.load(); }

void RedisDatastore::connect(plugins::Executor on, plugins::StatusHandler handler) {
  if (_started.load()) {
    return _async_ping([this, on, handler](RedisError error, bool ok) mutable {
      _complete(on, handler, !error && ok ? plugins::Status::success() : plugins::Status::failure(error ? error.message() : "PING failed"));
    });
  }

  _logger->debug("URL: " + _host + ":" + std::to_string(_port));

  // A connect that failed leaves its thread to be joined.
  close();

  try {
    _work_guard = std::make_unique<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>>(_io_context.get_executor());

    // The connection checks who answers rediss://, as mqtts:// does: the server's certificate against the system's
    // roots and redis.ca_file, and its name against the URL's host.
    _connection = std::make_shared<resp::Connection>(_io_context, _logger, _settings_from_url());
    _connection->start();

    _io_thread = std::thread([this]() {
      try {
        _io_context.run();
      } catch (const std::exception& ex) {
        _logger->error(std::string("IO thread exception: ") + ex.what());
      } catch (...) {
        _logger->error("IO thread unknown exception.");
      }
    });

    _started.store(true);
  } catch (const std::exception& ex) {
    _logger->error(std::string("Exception while connecting: ") + ex.what());
    close();
    return _complete(on, handler, plugins::Status::failure(ex.what()));
  } catch (...) {
    _logger->error("Unknown exception occurred while connecting.");
    close();
    return _complete(on, handler, plugins::Status::failure("unknown exception while connecting"));
  }

  // connect() succeeds only once Redis has answered a PING.
  _async_ping([this, on, handler](RedisError error, bool ok) mutable {
    if (error || !ok) {
      _logger->error("Initial PING failed.");
      // Not close(): this is the connection's own thread, which cannot join itself.
      _stop();
      return _complete(on, handler, plugins::Status::failure(error ? error.message() : "initial PING failed"));
    }

    _complete(on, handler, plugins::Status::success());
  });
}

void RedisDatastore::realm_get_by_name(plugins::Executor on, std::string realm_name, plugins::Handler<std::shared_ptr<types::Realm>> handler) {
  using Answer = plugins::Result<std::shared_ptr<types::Realm>>;

  _async_get(_realm_key(realm_name), [this, on, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));

    // Not found is a success carrying nothing.
    if (!value) return _complete(on, handler, Answer::success(nullptr));

    try {
      _complete(on, handler, Answer::success(_parse_realm(*value)));
    } catch (const std::exception& ex) {
      _logger->error("realm_get_by_name: " + std::string(ex.what()));
      _complete(on, handler, Answer::failure(ex.what()));
    }
  });
}

void RedisDatastore::realm_create(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) {
  if (!realm || realm->name.empty()) return _complete(on, handler, plugins::Status::failure("realm_create: no realm"));

  const auto key = _realm_key(realm->name);
  const auto index = _realm_index_key();
  const auto name = realm->name;
  const auto body = _serialise_realm(realm);

  // An existing realm is a conflict, not an overwrite.
  _async_exists(key, [this, on, handler, key, index, name, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (exists) return _complete(on, handler, plugins::Status::failure("realm_create: " + name + " already exists"));

    _async_set(key, body, [this, on, handler, index, name](RedisError error, bool ok) mutable {
      if (error || !ok) return _complete(on, handler, plugins::Status::failure(error ? error.message() : "realm_create: SET failed"));

      _async_sadd(index, name, [this, on, handler](RedisError error, bool) mutable {
        _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
      });
    });
  });
}

void RedisDatastore::realm_update(plugins::Executor on, std::shared_ptr<types::Realm> realm, plugins::StatusHandler handler) {
  if (!realm || realm->name.empty()) return _complete(on, handler, plugins::Status::failure("realm_update: no realm"));

  const auto key = _realm_key(realm->name);
  const auto name = realm->name;
  const auto body = _serialise_realm(realm);

  _async_exists(key, [this, on, handler, key, name, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (!exists) return _complete(on, handler, plugins::Status::failure("realm_update: " + name + " does not exist"));

    _async_set(key, body, [this, on, handler](RedisError error, bool ok) mutable {
      _complete(on, handler, !error && ok ? plugins::Status::success() : plugins::Status::failure(error ? error.message() : "realm_update: SET failed"));
    });
  });
}

// Subscribers first, each through subscriber_delete so their bindings go too, and the
// realm last: a delete that fails part way leaves a realm that can be deleted again.
void RedisDatastore::realm_delete(plugins::Executor on, std::string realm_name, plugins::StatusHandler handler) {
  _async_smembers(_subscriber_index_key(realm_name), [this, on, handler, realm_name](RedisError error, std::vector<std::string> users) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

    auto failed = std::make_shared<std::string>();

    run_sequence(
        std::move(users),
        [this, on, realm_name, failed](std::string user, std::function<void()> next) {
          if (!failed->empty()) return next();

          auto identity = std::make_shared<types::SIPIdentity>("sip:" + user + "@" + realm_name);

          subscriber_delete(on, std::move(identity), [failed, next](plugins::Status status) mutable {
            // Already gone is not a failure: a concurrent delete may have taken the record.
            if (!status.ok && status.error != "subscriber_delete failed") *failed = status.error;
            next();
          });
        },
        [this, on, handler, realm_name, failed]() {
          if (!failed->empty()) return _complete(on, handler, plugins::Status::failure("realm_delete: " + *failed));
          _realm_delete_record(on, handler, realm_name);
        });
  });
}

void RedisDatastore::_realm_delete_record(plugins::Executor on, plugins::StatusHandler handler, std::string realm_name) {
  const auto index = _realm_index_key();

  _async_del(_realm_key(realm_name), [this, on, handler, index, realm_name](RedisError error, std::int64_t removed) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

    _async_srem(index, realm_name, [this, on, handler, removed](RedisError error, bool) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
      _complete(on, handler, _status(removed > 0, "realm_delete"));
    });
  });
}

void RedisDatastore::realm_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Realm>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<types::Realm>>>;

  _read_index(
      _realm_index_key(), [](const std::string& name) { return _realm_key(name); },
      [this, on, handler](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<std::shared_ptr<types::Realm>> realms;
        for (const auto& [name, value] : records) {
          try {
            realms.push_back(_parse_realm(value));
          } catch (const std::exception& ex) {
            _logger->error("realm_list: skipping " + name + ": " + std::string(ex.what()));
          }
        }
        _complete(on, handler, Answer::success(std::move(realms)));
      });
}

void RedisDatastore::user_get(plugins::Executor on, std::string username, plugins::Handler<std::shared_ptr<types::User>> handler) {
  using Answer = plugins::Result<std::shared_ptr<types::User>>;

  _async_get(_user_key(username), [this, on, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));

    // Not found is a success carrying nothing.
    if (!value) return _complete(on, handler, Answer::success(nullptr));

    try {
      _complete(on, handler, Answer::success(_parse_user(*value)));
    } catch (const std::exception& ex) {
      _logger->error("user_get: " + std::string(ex.what()));
      _complete(on, handler, Answer::failure(ex.what()));
    }
  });
}

void RedisDatastore::user_create(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) {
  if (!user || user->username.empty()) return _complete(on, handler, plugins::Status::failure("user_create: no user"));

  const auto key = _user_key(user->username);
  const auto index = _user_index_key();
  const auto name = user->key();
  const auto body = _serialise_user(user);

  // An existing user is a conflict. The key is case-folded, so "Ada" and "ada" collide.
  _async_exists(key, [this, on, handler, key, index, name, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (exists) return _complete(on, handler, plugins::Status::failure("user_create: " + name + " already exists"));

    _async_set(key, body, [this, on, handler, index, name](RedisError error, bool ok) mutable {
      if (error || !ok) return _complete(on, handler, plugins::Status::failure(error ? error.message() : "user_create: SET failed"));

      _async_sadd(index, name, [this, on, handler](RedisError error, bool) mutable {
        _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
      });
    });
  });
}

void RedisDatastore::user_update(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) {
  if (!user || user->username.empty()) return _complete(on, handler, plugins::Status::failure("user_update: no user"));

  const auto key = _user_key(user->username);
  const auto name = user->key();
  const auto body = _serialise_user(user);

  _async_exists(key, [this, on, handler, key, name, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (!exists) return _complete(on, handler, plugins::Status::failure("user_update: " + name + " does not exist"));

    _async_set(key, body, [this, on, handler](RedisError error, bool ok) mutable {
      _complete(on, handler, !error && ok ? plugins::Status::success() : plugins::Status::failure(error ? error.message() : "user_update: SET failed"));
    });
  });
}

void RedisDatastore::user_delete(plugins::Executor on, std::string username, plugins::StatusHandler handler) {
  const auto name = types::User::normalise(username);
  const auto index = _user_index_key();

  _async_del(_user_key(username), [this, on, handler, index, name](RedisError error, std::int64_t removed) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

    _async_srem(index, name, [this, on, handler, name, removed](RedisError error, bool) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

      // The user's sessions go too, or they could not be revoked by username. The answer
      // still reflects whether there was a user to delete.
      _session_delete_all_for(name, [this, on, handler, removed](RedisError error) mutable {
        if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
        _complete(on, handler, _status(removed > 0, "user_delete"));
      });
    });
  });
}

void RedisDatastore::user_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::User>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<types::User>>>;

  _read_index(
      _user_index_key(), [](const std::string& name) { return _user_key(name); },
      [this, on, handler](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<std::shared_ptr<types::User>> users;
        for (const auto& [name, value] : records) {
          try {
            users.push_back(_parse_user(value));
          } catch (const std::exception& ex) {
            _logger->error("user_list: skipping " + name + ": " + std::string(ex.what()));
          }
        }
        _complete(on, handler, Answer::success(std::move(users)));
      });
}

// One script, so taking and renewing are atomic: two nodes asking at once cannot both win.
void RedisDatastore::lease(plugins::Executor on, std::string name, std::string holder, std::uint32_t seconds, plugins::Handler<bool> handler) {
  static constexpr const char* kTake = R"lua(
    local held = redis.call('GET', KEYS[1])
    if not held then redis.call('SET', KEYS[1], ARGV[1], 'EX', ARGV[2]) return 1 end
    if held == ARGV[1] then redis.call('EXPIRE', KEYS[1], ARGV[2]) return 1 end
    return 0
  )lua";

  resp::Request request;
  request.push("EVAL", kTake, 1, "athena:lease:" + name, holder, seconds);

  _async_integer("EVAL", std::move(request), [this, on, handler](RedisError error, std::int64_t taken) mutable {
    if (error) return _complete(on, handler, plugins::Result<bool>::failure(error.message()));
    _complete(on, handler, plugins::Result<bool>::success(taken == 1));
  });
}

// One script, so adding and starting the window are atomic. A counter with no window that comes back to nothing
// is removed, so counting up and down leaves no key behind.
void RedisDatastore::counter_add(plugins::Executor on, std::string name, std::int64_t delta, std::uint32_t seconds, plugins::Handler<std::int64_t> handler) {
  static constexpr const char* kAdd = R"lua(
    local value = redis.call('INCRBY', KEYS[1], ARGV[1])
    local lapses = redis.call('TTL', KEYS[1])
    if tonumber(ARGV[2]) > 0 and lapses < 0 then redis.call('EXPIRE', KEYS[1], ARGV[2]) end
    if value == 0 and lapses < 0 and tonumber(ARGV[2]) == 0 then redis.call('DEL', KEYS[1]) end
    return value
  )lua";

  resp::Request request;
  request.push("EVAL", kAdd, 1, "athena:counter:" + name, delta, seconds);

  _async_integer("EVAL", std::move(request), [this, on, handler](RedisError error, std::int64_t value) mutable {
    if (error) return _complete(on, handler, plugins::Result<std::int64_t>::failure(error.message()));
    _complete(on, handler, plugins::Result<std::int64_t>::success(value));
  });
}

void RedisDatastore::counter_get(plugins::Executor on, std::string name, plugins::Handler<std::int64_t> handler) {
  _async_get("athena:counter:" + name, [this, on, name, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, plugins::Result<std::int64_t>::failure(error.message()));
    try {
      _complete(on, handler, plugins::Result<std::int64_t>::success(value ? std::stoll(*value) : 0));
    } catch (const std::exception&) {
      _complete(on, handler, plugins::Result<std::int64_t>::failure("counter " + name + " holds something that is not a number"));
    }
  });
}

// A trunk is one JSON value under its key, with an index of names, as a user is.
void RedisDatastore::trunk_get(plugins::Executor on, std::string name, plugins::Handler<std::shared_ptr<types::Trunk>> handler) {
  using Answer = plugins::Result<std::shared_ptr<types::Trunk>>;

  _async_get(_trunk_key(name), [this, on, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    if (!value) return _complete(on, handler, Answer::success(nullptr));

    try {
      _complete(on, handler, Answer::success(std::make_shared<types::Trunk>(types::Trunk::from_json(boost::json::parse(*value).as_object()))));
    } catch (const std::exception& ex) {
      _logger->error("trunk_get: " + std::string(ex.what()));
      _complete(on, handler, Answer::failure(ex.what()));
    }
  });
}

void RedisDatastore::trunk_create(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) {
  if (!trunk || trunk->name.empty()) return _complete(on, handler, plugins::Status::failure("trunk_create: no trunk"));

  const auto key = _trunk_key(trunk->name);
  const auto name = trunk->key();
  const auto body = boost::json::serialize(trunk->to_json());

  _async_exists(key, [this, on, handler, key, name, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (exists) return _complete(on, handler, plugins::Status::failure("trunk_create: " + name + " already exists"));

    _async_set(key, body, [this, on, handler, name](RedisError error, bool ok) mutable {
      if (error || !ok) return _complete(on, handler, plugins::Status::failure(error ? error.message() : "trunk_create: SET failed"));

      _async_sadd(_trunk_index_key(), name, [this, on, handler](RedisError error, bool) mutable {
        _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
      });
    });
  });
}

void RedisDatastore::trunk_update(plugins::Executor on, std::shared_ptr<types::Trunk> trunk, plugins::StatusHandler handler) {
  if (!trunk || trunk->name.empty()) return _complete(on, handler, plugins::Status::failure("trunk_update: no trunk"));

  const auto key = _trunk_key(trunk->name);
  const auto name = trunk->key();
  const auto body = boost::json::serialize(trunk->to_json());

  _async_exists(key, [this, on, handler, key, name, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (!exists) return _complete(on, handler, plugins::Status::failure("trunk_update: " + name + " does not exist"));

    _async_set(key, body, [this, on, handler](RedisError error, bool ok) mutable {
      _complete(on, handler, !error && ok ? plugins::Status::success() : plugins::Status::failure(error ? error.message() : "trunk_update: SET failed"));
    });
  });
}

void RedisDatastore::trunk_delete(plugins::Executor on, std::string name, plugins::StatusHandler handler) {
  const auto normalised = types::Trunk::normalise(name);

  _async_del(_trunk_key(name), [this, on, handler, name, normalised](RedisError error, std::int64_t removed) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

    _async_srem(_trunk_index_key(), normalised, [this, on, handler, name, removed](RedisError error, bool) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

      // The status goes with the trunk.
      _async_del(_trunk_status_key(name), [this, on, handler, removed](RedisError error, std::int64_t) mutable {
        if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
        _complete(on, handler, _status(removed > 0, "trunk_delete"));
      });
    });
  });
}

namespace {

// Thirty days: long enough to notice a phone that keeps needing the other profile, short enough that a phone
// replaced is forgotten.
constexpr std::chrono::seconds kReofferRetention{30 * 24 * 3600};

}  // namespace

// Read, raised, written back with the retention renewed. Two nodes reporting the same subscriber at once may lose
// one count to the other, which the report can bear.
void RedisDatastore::reoffer_record(plugins::Executor on, std::string subscriber, media::Profile rejected, std::optional<media::Profile> took,
                                    plugins::StatusHandler handler) {
  const std::string member = subscriber + "|" + media::setting_name(rejected);
  const auto key = _reoffer_key(member);

  _async_get(key, [this, on, handler, key, member, subscriber, rejected, took](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

    media::Reoffer entry;
    entry.subscriber = subscriber;
    entry.rejected = rejected;
    if (value) {
      boost::system::error_code parse_error;
      const auto parsed = boost::json::parse(*value, parse_error);
      if (!parse_error && parsed.is_object()) entry.count = json_uint64(parsed.as_object(), "count");
    }
    entry.took = took;
    entry.count++;
    entry.last_at = std::time(nullptr);

    boost::json::object obj;
    obj["subscriber"] = entry.subscriber;
    obj["rejected"] = media::setting_name(entry.rejected);
    obj["took"] = entry.took ? boost::json::value(media::setting_name(*entry.took)) : boost::json::value(nullptr);
    obj["count"] = entry.count;
    obj["last_at"] = static_cast<std::int64_t>(entry.last_at);

    _async_set_ex(key, boost::json::serialize(obj), kReofferRetention, [this, on, handler, member](RedisError error, bool) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
      _async_sadd(_reoffer_index_key(), member, [this, on, handler](RedisError error, bool) mutable {
        if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
        _complete(on, handler, plugins::Status::success());
      });
    });
  });
}

void RedisDatastore::reoffer_list(plugins::Executor on, plugins::Handler<std::vector<media::Reoffer>> handler) {
  using Answer = plugins::Result<std::vector<media::Reoffer>>;

  _read_index(
      _reoffer_index_key(), [](const std::string& member) { return _reoffer_key(member); },
      [this, on, handler](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<media::Reoffer> out;
        for (const auto& [member, value] : records) {
          boost::system::error_code parse_error;
          const auto parsed = boost::json::parse(value, parse_error);
          if (parse_error || !parsed.is_object()) continue;
          const auto& obj = parsed.as_object();

          media::Reoffer entry;
          entry.subscriber = json_string(obj, "subscriber");
          const auto rejected = media::parse_setting(json_string(obj, "rejected"));
          if (!rejected) continue;
          entry.rejected = *rejected;
          if (const auto* took = obj.if_contains("took"); took != nullptr && took->is_string())
            entry.took = media::parse_setting(std::string(took->as_string()));
          entry.count = json_uint64(obj, "count");
          entry.last_at = static_cast<std::time_t>(json_uint64(obj, "last_at"));
          out.push_back(std::move(entry));
        }

        std::stable_sort(out.begin(), out.end(), [](const media::Reoffer& a, const media::Reoffer& b) { return a.last_at > b.last_at; });
        _complete(on, handler, Answer::success(std::move(out)));
      });
}

void RedisDatastore::trunk_status_set(plugins::Executor on, std::string name, boost::json::object status, plugins::StatusHandler handler) {
  _async_set(_trunk_status_key(name), boost::json::serialize(status), [this, on, handler](RedisError error, bool) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    _complete(on, handler, plugins::Status::success());
  });
}

void RedisDatastore::trunk_status_get(plugins::Executor on, std::string name, plugins::Handler<std::optional<boost::json::object>> handler) {
  using Answer = plugins::Result<std::optional<boost::json::object>>;

  _async_get(_trunk_status_key(name), [this, on, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    if (!value) return _complete(on, handler, Answer::success(std::nullopt));

    boost::system::error_code parse_error;
    const auto parsed = boost::json::parse(*value, parse_error);
    if (parse_error || !parsed.is_object()) return _complete(on, handler, Answer::success(std::nullopt));
    _complete(on, handler, Answer::success(parsed.as_object()));
  });
}

void RedisDatastore::trunk_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Trunk>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<types::Trunk>>>;

  _read_index(
      _trunk_index_key(), [](const std::string& name) { return _trunk_key(name); },
      [this, on, handler](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<std::shared_ptr<types::Trunk>> trunks;
        for (const auto& [name, value] : records) {
          try {
            trunks.push_back(std::make_shared<types::Trunk>(types::Trunk::from_json(boost::json::parse(value).as_object())));
          } catch (const std::exception& ex) {
            _logger->error("trunk_list: skipping " + name + ": " + std::string(ex.what()));
          }
        }
        _complete(on, handler, Answer::success(std::move(trunks)));
      });
}

// Creating over a held hash replaces the record, which is how last_seen_at moves: the
// contract has no session_update. Redis expires the record at its absolute expiry; idle
// expiry is the caller's rule (Session::has_expired).
void RedisDatastore::session_create(plugins::Executor on, types::Session session, plugins::StatusHandler handler) {
  if (session.token_hash.empty()) return _complete(on, handler, plugins::Status::failure("session_create: no token hash"));
  if (session.username.empty()) return _complete(on, handler, plugins::Status::failure("session_create: no user"));

  const auto now = std::time(nullptr);
  if (session.expires_at <= now) {
    _logger->warn("session_create: refusing to create already-expired session");
    return _complete(on, handler, plugins::Status::failure("session_create: already expired"));
  }

  // Filed under the user's case-folded key, so revoking by username finds it.
  session.username = types::User::normalise(session.username);

  const auto key = _session_key(session.token_hash);
  const auto index = _session_index_key(session.username);
  const auto hash = session.token_hash;
  const auto ttl = std::chrono::seconds(session.expires_at - now);
  const auto body = _serialise_session(session);

  _async_set_ex(key, body, ttl, [this, on, handler, index, hash](RedisError error, bool ok) mutable {
    if (error || !ok) return _complete(on, handler, plugins::Status::failure(error ? error.message() : "session_create: SETEX failed"));

    _async_sadd(index, hash, [this, on, handler](RedisError error, bool) mutable {
      _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
    });
  });
}

void RedisDatastore::session_get(plugins::Executor on, std::string token_hash, plugins::Handler<std::shared_ptr<types::Session>> handler) {
  using Answer = plugins::Result<std::shared_ptr<types::Session>>;

  if (token_hash.empty()) return _complete(on, handler, Answer::success(nullptr));

  _async_get(_session_key(token_hash), [this, on, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    if (!value) return _complete(on, handler, Answer::success(nullptr));

    try {
      _complete(on, handler, Answer::success(_parse_session(*value)));
    } catch (const std::exception& ex) {
      _logger->error("session_get: " + std::string(ex.what()));
      _complete(on, handler, Answer::failure(ex.what()));
    }
  });
}

void RedisDatastore::session_delete(plugins::Executor on, std::string token_hash, plugins::StatusHandler handler) {
  // The record names its user, which is how the index entry is reached without KEYS.
  session_get(on, token_hash, [this, on, handler, token_hash](plugins::Result<std::shared_ptr<types::Session>> found) mutable {
    if (!found.ok) return _complete(on, handler, plugins::Status::failure(found.error));

    const auto username = found.value ? found.value->username : std::string();

    // Succeeds whether or not the key was there, as the contract requires; only Redis
    // refusing is a failure.
    _async_del(_session_key(token_hash), [this, on, handler, token_hash, username](RedisError error, std::int64_t) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

      if (username.empty()) return _complete(on, handler, plugins::Status::success());

      _async_srem(_session_index_key(username), token_hash, [this, on, handler](RedisError error, bool) mutable {
        _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
      });
    });
  });
}

// Having nothing to revoke is success.
void RedisDatastore::session_delete_for_user(plugins::Executor on, std::string username, plugins::StatusHandler handler) {
  _session_delete_all_for(types::User::normalise(username), [this, on, handler](RedisError error) mutable {
    _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
  });
}

void RedisDatastore::_session_delete_all_for(std::string key, std::function<void(RedisError)> done) {
  const auto index = _session_index_key(key);

  _async_smembers(index, [this, index, done](RedisError error, std::vector<std::string> hashes) mutable {
    if (error) return done(error);

    run_sequence(
        std::move(hashes),
        [this](std::string hash, std::function<void()> next) { _async_del(_session_key(hash), [next](RedisError, std::int64_t) mutable { next(); }); },
        [this, index, done]() {
          // The index is deleted whole: it holds nothing that outlives its sessions.
          _async_del(index, [done](RedisError error, std::int64_t) mutable { done(error); });
        });
  });
}

std::shared_ptr<types::Subscriber> RedisDatastore::_parse_subscriber(const std::string& value, std::shared_ptr<types::SIPIdentity> identity) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto subscriber = std::make_shared<types::Subscriber>();
  subscriber->id = json_uint64(obj, "id");
  subscriber->identity = std::move(identity);
  subscriber->ha1 = json_string(obj, "ha1");

  // Optional: a subscriber imported as a bare MD5 hash has no SHA-256 credential.
  if (obj.if_contains("ha1_sha256")) subscriber->ha1_sha256 = json_string(obj, "ha1_sha256");
  if (obj.contains("media_profile")) subscriber->media_profile = types::MediaPolicy::parse_profiles(json_string(obj, "media_profile"));
  if (obj.contains("dtmf")) subscriber->dtmf = types::MediaPolicy::parse_dtmf(json_string(obj, "dtmf"));
  if (const auto* attributes = obj.if_contains("attributes"); attributes != nullptr && attributes->is_object()) {
    subscriber->attributes = attributes->as_object();
  }
  return subscriber;
}

void RedisDatastore::subscriber_get(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity,
                                    plugins::Handler<std::shared_ptr<types::Subscriber>> handler) {
  using Answer = plugins::Result<std::shared_ptr<types::Subscriber>>;

  if (!identity || !identity->uri) return _complete(on, handler, Answer::failure("subscriber_get: no identity"));

  _async_get(_subscriber_key(identity->uri->host, identity->uri->user),
             [this, on, handler, identity](RedisError error, std::optional<std::string> value) mutable {
               if (error) return _complete(on, handler, Answer::failure(error.message()));
               if (!value) return _complete(on, handler, Answer::success(nullptr));

               try {
                 _complete(on, handler, Answer::success(_parse_subscriber(*value, std::move(identity))));
               } catch (const std::exception& ex) {
                 _logger->error("subscriber_get: " + std::string(ex.what()));
                 _complete(on, handler, Answer::failure(ex.what()));
               }
             });
}

void RedisDatastore::subscriber_create(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) {
  if (!subscriber || !subscriber->identity || !subscriber->identity->uri)
    return _complete(on, handler, plugins::Status::failure("subscriber_create: no subscriber"));

  const auto& uri = subscriber->identity->uri;
  const auto key = _subscriber_key(uri->host, uri->user);
  const auto index = _subscriber_index_key(uri->host);
  const auto user = uri->user;
  const auto body = _serialise_subscriber(subscriber);

  _async_exists(key, [this, on, handler, key, index, user, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (exists) return _complete(on, handler, plugins::Status::failure("subscriber_create: " + user + " already exists"));

    _async_set(key, body, [this, on, handler, index, user](RedisError error, bool ok) mutable {
      if (error || !ok) return _complete(on, handler, plugins::Status::failure(error ? error.message() : "subscriber_create: SET failed"));

      _async_sadd(index, user, [this, on, handler](RedisError error, bool) mutable {
        _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
      });
    });
  });
}

void RedisDatastore::subscriber_update(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, plugins::StatusHandler handler) {
  if (!subscriber || !subscriber->identity || !subscriber->identity->uri)
    return _complete(on, handler, plugins::Status::failure("subscriber_update: no subscriber"));

  const auto& uri = subscriber->identity->uri;
  const auto key = _subscriber_key(uri->host, uri->user);
  const auto user = uri->user;
  const auto body = _serialise_subscriber(subscriber);

  _async_exists(key, [this, on, handler, key, user, body](RedisError error, bool exists) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (!exists) return _complete(on, handler, plugins::Status::failure("subscriber_update: " + user + " does not exist"));

    _async_set(key, body, [this, on, handler](RedisError error, bool ok) mutable {
      _complete(on, handler, !error && ok ? plugins::Status::success() : plugins::Status::failure(error ? error.message() : "subscriber_update: SET failed"));
    });
  });
}

void RedisDatastore::subscriber_delete(plugins::Executor on, std::shared_ptr<types::SIPIdentity> identity, plugins::StatusHandler handler) {
  if (!identity || !identity->uri) return _complete(on, handler, plugins::Status::failure("subscriber_delete: no identity"));

  const auto realm_name = identity->uri->host;
  const auto user = identity->uri->user;

  // Read before deleting: the location index is keyed on the subscriber id.
  subscriber_get(on, identity, [this, on, handler, realm_name, user](plugins::Result<std::shared_ptr<types::Subscriber>> found) mutable {
    if (!found.ok) return _complete(on, handler, plugins::Status::failure(found.error));

    auto subscriber = found.value;

    _async_del(_subscriber_key(realm_name, user), [this, on, handler, realm_name, user, subscriber](RedisError error, std::int64_t removed) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

      _async_srem(_subscriber_index_key(realm_name), user, [this, on, handler, subscriber, removed](RedisError error, bool) mutable {
        if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

        if (!subscriber) return _complete(on, handler, _status(removed > 0, "subscriber_delete"));

        // A deleted subscriber keeps no bindings.
        const auto index = _location_index_key(subscriber->id);

        _async_smembers(index, [this, on, handler, index, removed](RedisError error, std::vector<std::string> keys) mutable {
          if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

          run_sequence(
              std::move(keys), [this](std::string key, std::function<void()> next) { _async_del(key, [next](RedisError, std::int64_t) mutable { next(); }); },
              [this, on, handler, index, removed]() {
                _async_del(index, [this, on, handler, removed](RedisError error, std::int64_t) mutable {
                  if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
                  _complete(on, handler, _status(removed > 0, "subscriber_delete"));
                });
              });
        });
      });
    });
  });
}

void RedisDatastore::subscriber_list(plugins::Executor on, std::string realm_name, plugins::Handler<std::vector<std::shared_ptr<types::Subscriber>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<types::Subscriber>>>;

  _read_index(
      _subscriber_index_key(realm_name), [realm_name](const std::string& user) { return _subscriber_key(realm_name, user); },
      [this, on, handler, realm_name](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<std::shared_ptr<types::Subscriber>> subscribers;
        for (const auto& [user, value] : records) {
          try {
            subscribers.push_back(_parse_subscriber(value, std::make_shared<types::SIPIdentity>("sip:" + user + "@" + realm_name)));
          } catch (const std::exception& ex) {
            _logger->error("subscriber_list: skipping " + user + ": " + std::string(ex.what()));
          }
        }
        _complete(on, handler, Answer::success(std::move(subscribers)));
      });
}

void RedisDatastore::subscriber_register(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, types::Location binding,
                                         std::uint32_t expires_seconds, plugins::StatusHandler handler) {
  if (!subscriber || !binding.contact) return _complete(on, handler, plugins::Status::failure("subscriber_register: no subscriber or contact"));

  const auto contact = binding.contact;
  const std::uint16_t port = contact->port.value_or(0);
  const auto now = static_cast<std::int64_t>(std::time(nullptr));
  const bool is_nat = Util::is_ipv4(contact->host) && Util::is_ipv4_private(contact->host);

  constexpr std::int64_t kDefaultRegistrationSeconds = 3600;

  // The lifetime the registrar granted, which Redis expires the binding on.
  const std::int64_t ttl = expires_seconds > 0 ? static_cast<std::int64_t>(expires_seconds) : kDefaultRegistrationSeconds;

  boost::json::object location;
  location["subscriber_id"] = subscriber->id;
  location["contact"] = contact->to_string();
  location["user"] = contact->user;
  location["host"] = contact->host;
  location["port"] = port;
  location["registered_at"] = now;
  location["expires_at"] = now + ttl;
  location["nat"] = is_nat ? "Y" : "N";
  if (!binding.path.empty()) location["path"] = binding.path;

  // What another node needs to use this binding. Written only when set; empty on a
  // single node.
  if (!binding.flow_id.empty()) location["flow_id"] = binding.flow_id;
  if (!binding.node_id.empty()) location["node_id"] = binding.node_id;
  if (!binding.instance.empty()) location["instance"] = binding.instance;
  if (binding.reg_id != 0) location["reg_id"] = binding.reg_id;
  if (!binding.call_id.empty()) location["call_id"] = binding.call_id;
  if (binding.cseq != 0) location["cseq"] = binding.cseq;
  if (binding.push) location["push"] = true;

  const auto key = _location_key(subscriber->id, contact->user, contact->host, port);
  const auto index = _location_index_key(subscriber->id);

  _async_set_ex(key, boost::json::serialize(location), std::chrono::seconds(ttl), [this, on, handler, key, index](RedisError error, bool ok) mutable {
    if (error || !ok) return _complete(on, handler, plugins::Status::failure(error ? error.message() : "subscriber_register: SETEX failed"));

    // location_list reads this index, so listing never needs KEYS.
    _async_sadd(index, key, [this, on, handler](RedisError error, bool) mutable {
      _complete(on, handler, error ? plugins::Status::failure(error.message()) : plugins::Status::success());
    });
  });
}

void RedisDatastore::subscriber_unregister(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                           plugins::StatusHandler handler) {
  if (!subscriber || !contact) return _complete(on, handler, plugins::Status::failure("subscriber_unregister: no subscriber or contact"));

  const std::uint16_t port = contact->port.value_or(0);
  const auto key = _location_key(subscriber->id, contact->user, contact->host, port);
  const auto index = _location_index_key(subscriber->id);

  _async_del(key, [this, on, handler, key, index](RedisError error, std::int64_t removed) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));

    _async_srem(index, key, [this, on, handler, removed](RedisError error, bool) mutable {
      if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
      _complete(on, handler, _status(removed > 0, "subscriber_unregister"));
    });
  });
}

void RedisDatastore::subscriber_unregister_flow(plugins::Executor on, std::shared_ptr<types::Subscriber> subscriber, std::shared_ptr<types::SIPUri> contact,
                                                std::string node_id, std::string flow_id, plugins::Handler<bool> handler) {
  if (!subscriber || !contact) return _complete(on, handler, plugins::Result<bool>::failure("subscriber_unregister_flow: no subscriber or contact"));

  FlowRemoval removal;
  removal.key = _location_key(subscriber->id, contact->user, contact->host, contact->port.value_or(0));
  removal.index = _location_index_key(subscriber->id);
  removal.node_id = std::move(node_id);
  removal.flow_id = std::move(flow_id);

  const auto key = removal.key;
  _async_get(key, [this, on, handler, removal = std::move(removal)](RedisError error, std::optional<std::string> held) mutable {
    if (error) return _complete(on, handler, plugins::Result<bool>::failure(error.message()));
    removal.held = held.value_or("");
    _flow_removal(std::move(removal), on, handler);
  });
}

void RedisDatastore::location_list(plugins::Executor on, std::uint64_t subscriber_id, plugins::Handler<std::vector<types::Location>> handler) {
  using Answer = plugins::Result<std::vector<types::Location>>;

  // The index holds the binding keys themselves; an expired binding leaves it here.
  _read_index(
      _location_index_key(subscriber_id), [](const std::string& key) { return key; },
      [this, on, handler](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<types::Location> locations;
        for (const auto& [key, value] : records) {
          try {
            locations.push_back(parse_location(value));
          } catch (const std::exception& ex) {
            // One unreadable binding must not hide the others (RFC 3261 16.5).
            _logger->error("location_list: skipping " + key + ": " + std::string(ex.what()));
          }
        }
        _complete(on, handler, Answer::success(std::move(locations)));
      });
}

void RedisDatastore::call_create(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) {
  if (!call || call->id.empty()) return _complete(on, handler, plugins::Status::failure("call_create: no call"));
  _call_write(call, true, std::move(on), std::move(handler));
}

void RedisDatastore::call_update(plugins::Executor on, std::shared_ptr<Call> call, plugins::StatusHandler handler) {
  if (!call || call->id.empty()) return _complete(on, handler, plugins::Status::failure("call_update: no call"));
  _call_write(call, false, std::move(on), std::move(handler));
}

// The record and every index that names it in one script: a node that died, or was answered late, between two commands
// would leave a record nothing lists and nothing removes. The record goes first, so a server with no memory left
// refuses the whole of it. An ended call is kept for the retention period.
void RedisDatastore::_call_write(const std::shared_ptr<Call>& call, bool create, plugins::Executor on, plugins::StatusHandler handler) {
  static constexpr const char* kCall = R"lua(
    if ARGV[3] == '0' and redis.call('EXISTS', KEYS[1]) == 0 then return 0 end
    local closed = ARGV[4] ~= ''
    if closed and ARGV[5] ~= '0' then
      redis.call('SET', KEYS[1], ARGV[2], 'EX', ARGV[5])
    else
      redis.call('SET', KEYS[1], ARGV[2])
    end
    if closed then
      redis.call('SREM', KEYS[2], ARGV[1])
      redis.call('ZADD', KEYS[3], ARGV[4], ARGV[1])
      redis.call('ZREMRANGEBYSCORE', KEYS[3], '-inf', ARGV[6])
    else
      redis.call('SADD', KEYS[2], ARGV[1])
      redis.call('ZREM', KEYS[3], ARGV[1])
    end
    for i = 4, #KEYS do
      redis.call(closed and 'SREM' or 'SADD', KEYS[i], ARGV[1])
    end
    return 1
  )lua";

  std::vector<std::string> keys{_call_key(call->id), _call_index_key(), _ended_calls_key()};
  for (const auto& participant : call->participants) {
    if (!participant.subscriber.empty()) keys.push_back(_subscriber_calls_key(participant.subscriber));
  }

  std::vector<std::string> args{kCall, std::to_string(keys.size())};
  args.insert(args.end(), keys.begin(), keys.end());
  args.push_back(call->id);
  args.push_back(_serialise_call(call));
  args.push_back(create ? "1" : "0");
  args.push_back(call->state == Call::State::Closed ? std::to_string(_ended_at(*call)) : "");
  args.push_back(std::to_string(_call_retention));
  args.push_back(_history_cutoff());

  resp::Request request;
  request.push_range("EVAL", args);

  const auto id = call->id;
  _async_integer("EVAL", std::move(request), [this, on, handler, id](RedisError error, std::int64_t written) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    if (written == 0) return _complete(on, handler, plugins::Status::failure("call_update: " + id + " does not exist"));
    _complete(on, handler, plugins::Status::success());
  });
}

std::time_t RedisDatastore::_ended_at(const Call& call) { return call.ended_at != 0 ? call.ended_at : std::time(nullptr); }

// The lowest score still within the retention, as a sorted set's range takes it.
std::string RedisDatastore::_history_cutoff() const {
  return _call_retention == 0 ? "-inf" : "(" + std::to_string(std::time(nullptr) - static_cast<std::time_t>(_call_retention));
}

plugins::Settings RedisDatastore::settings() {
  using namespace plugins::define;
  return {
      section("redis", "The redis:// and rediss:// datastore. The URL names the server; this says how to talk to it."),
      text("redis.ca_file", "",
           "For rediss://: more CA certificates to trust for the server, beside the system's. The server's name is checked against its certificate."),
  };
}

bool RedisDatastore::configure(const YAML::Node& own_root, const Config& system) {
  if (own_root && own_root["ca_file"]) _ca_file = own_root["ca_file"].as<std::string>();
  _call_retention = system.calls_history_retention;
  return true;
}

void RedisDatastore::call_get(plugins::Executor on, std::string id, plugins::Handler<std::shared_ptr<Call>> handler) {
  using Answer = plugins::Result<std::shared_ptr<Call>>;

  _async_get(_call_key(id), [this, on, handler](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    if (!value) return _complete(on, handler, Answer::success(nullptr));

    try {
      _complete(on, handler, Answer::success(_parse_call(*value)));
    } catch (const std::exception& ex) {
      _logger->error("call_get: " + std::string(ex.what()));
      _complete(on, handler, Answer::failure(ex.what()));
    }
  });
}

void RedisDatastore::call_list(plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<Call>>>;

  _async_smembers(_call_index_key(), [this, on, handler](RedisError error, std::vector<std::string> ids) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));

    auto calls = std::make_shared<std::vector<std::shared_ptr<Call>>>();
    _read_records(
        std::move(ids), [](const std::string& id) { return _call_key(id); },
        [this, calls](std::vector<std::pair<std::string, std::string>> records, std::vector<std::string> gone) {
          for (const auto& id : gone) _async_srem(_call_index_key(), id, [](RedisError, bool) {});

          std::vector<std::shared_ptr<Call>> ended;
          for (const auto& call : _parse_calls("call_list", records)) (call->state == Call::State::Closed ? ended : *calls).push_back(call);
          _calls_to_history(ended);
        },
        [this, on, handler, calls](RedisError error) mutable {
          if (error) return _complete(on, handler, Answer::failure(error.message()));
          _complete(on, handler, Answer::success(std::move(*calls)));
        });
  });
}

// Before contract 25 an ended call stayed in the open index until its record expired.
// ZADD goes first: a server with no memory left refuses it, and the call then stays where it was.
void RedisDatastore::_calls_to_history(const std::vector<std::shared_ptr<Call>>& ended) {
  static constexpr const char* kMove = R"lua(
    for i = 1, #ARGV, 2 do
      if redis.call('SISMEMBER', KEYS[1], ARGV[i]) == 1 then
        redis.call('ZADD', KEYS[2], ARGV[i + 1], ARGV[i])
        redis.call('SREM', KEYS[1], ARGV[i])
      end
    end
    return #ARGV / 2
  )lua";

  if (ended.empty()) return;

  std::vector<std::string> args{kMove, "2", _call_index_key(), _ended_calls_key()};
  for (const auto& call : ended) {
    args.push_back(call->id);
    args.push_back(std::to_string(_ended_at(*call)));
  }

  resp::Request request;
  request.push_range("EVAL", args);
  _async_integer("EVAL", std::move(request), [this](RedisError error, std::int64_t) {
    if (error) _logger->warn("Could not move ended calls to the history - " + error.message());
  });
}

void RedisDatastore::call_history(plugins::Executor on, std::size_t limit, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<Call>>>;
  if (limit == 0) return _complete(on, handler, Answer::success({}));

  resp::Request request;
  request.push("ZREVRANGEBYSCORE", _ended_calls_key(), "+inf", _history_cutoff(), "LIMIT", "0", std::to_string(limit));
  _async_strings("ZREVRANGEBYSCORE", std::move(request), [this, on, handler](RedisError error, std::vector<std::string> ids) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));

    auto calls = std::make_shared<std::vector<std::shared_ptr<Call>>>();
    _read_records(
        std::move(ids), [](const std::string& id) { return _call_key(id); },
        [this, calls](std::vector<std::pair<std::string, std::string>> records, std::vector<std::string> gone) {
          if (!gone.empty()) {
            gone.insert(gone.begin(), _ended_calls_key());
            resp::Request drop;
            drop.push_range("ZREM", gone);
            _async_integer("ZREM", std::move(drop), [](RedisError, std::int64_t) {});
          }
          for (auto& call : _parse_calls("call_history", records)) {
            if (call->state == Call::State::Closed) calls->push_back(std::move(call));
          }
        },
        [this, on, handler, calls](RedisError error) mutable {
          if (error) return _complete(on, handler, Answer::failure(error.message()));
          _complete(on, handler, Answer::success(std::move(*calls)));
        });
  });
}

std::vector<std::shared_ptr<Call>> RedisDatastore::_parse_calls(const std::string& reader,
                                                                const std::vector<std::pair<std::string, std::string>>& records) const {
  std::vector<std::shared_ptr<Call>> calls;
  for (const auto& [id, value] : records) {
    try {
      calls.push_back(_parse_call(value));
    } catch (const std::exception& ex) {
      _logger->error(reader + ": skipping " + id + ": " + std::string(ex.what()));
    }
  }
  return calls;
}

void RedisDatastore::_async_sadd(std::string key, std::string member, BoolCallback callback) {
  resp::Request request;
  request.push("SADD", key, member);

  _async_integer("SADD", std::move(request), [callback = std::move(callback)](RedisError error, std::int64_t value) mutable { callback(error, value >= 0); });
}

void RedisDatastore::_async_srem(std::string key, std::string member, BoolCallback callback) {
  resp::Request request;
  request.push("SREM", key, member);

  _async_integer("SREM", std::move(request), [callback = std::move(callback)](RedisError error, std::int64_t value) mutable { callback(error, value > 0); });
}

void RedisDatastore::_async_smembers(std::string key, StringsCallback callback) {
  resp::Request request;
  request.push("SMEMBERS", key);

  _async_strings("SMEMBERS", std::move(request), std::move(callback));
}

std::string RedisDatastore::_serialise_realm(const std::shared_ptr<types::Realm>& realm) {
  boost::json::object obj;
  obj["id"] = realm->id;
  obj["name"] = realm->name;
  obj["nonce_secret"] = realm->nonce_secret;
  obj["nonce_expiry"] = realm->nonce_expiry;
  obj["registration_timeout"] = realm->registration_timeout;
  obj["registration_minimum"] = realm->registration_minimum;
  obj["registration_max_bindings"] = realm->registration_max_bindings;
  // Only what the realm chose is stored; an unset setting inherits the server's default.
  // The profile is stored under the key "media_profiles".
  if (realm->behaviour.media_anchor) obj["media_anchor"] = *realm->behaviour.media_anchor;
  if (realm->behaviour.media_profile) obj["media_profiles"] = types::MediaPolicy::to_string(*realm->behaviour.media_profile);
  if (realm->behaviour.dtmf) obj["dtmf"] = types::MediaPolicy::to_string(*realm->behaviour.dtmf);
  if (realm->behaviour.qualify_interval) obj["qualify_interval"] = *realm->behaviour.qualify_interval;
  if (realm->behaviour.rewrite_contact) obj["rewrite_contact"] = *realm->behaviour.rewrite_contact;
  if (!realm->attributes.empty()) obj["attributes"] = realm->attributes;
  return boost::json::serialize(obj);
}

std::shared_ptr<types::Realm> RedisDatastore::_parse_realm(const std::string& value) const {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto realm = std::make_shared<types::Realm>(json_string(obj, "name"));
  realm->id = json_uint64(obj, "id");
  realm->nonce_secret = json_string(obj, "nonce_secret");
  realm->nonce_expiry = json_uint32(obj, "nonce_expiry");
  realm->registration_timeout = json_uint32(obj, "registration_timeout");
  realm->registration_minimum = json_uint32(obj, "registration_minimum");
  // A realm stored before the cap existed gets the default.
  if (obj.if_contains("registration_max_bindings")) realm->registration_max_bindings = json_uint32(obj, "registration_max_bindings");

  // Absent is unset. A stored value that does not parse leaves the setting unset.
  if (const auto* anchor = obj.if_contains("media_anchor"); anchor != nullptr && anchor->is_bool()) realm->behaviour.media_anchor = anchor->as_bool();
  if (obj.contains("media_profiles")) realm->behaviour.media_profile = types::MediaPolicy::parse_profiles(json_string(obj, "media_profiles"));
  if (obj.contains("dtmf")) realm->behaviour.dtmf = types::MediaPolicy::parse_dtmf(json_string(obj, "dtmf"));
  if (const auto* rewrite = obj.if_contains("rewrite_contact"); rewrite != nullptr && rewrite->is_bool()) realm->behaviour.rewrite_contact = rewrite->as_bool();
  if (const auto* qualify = obj.if_contains("qualify_interval"); qualify != nullptr && qualify->is_number()) {
    const auto seconds = qualify->to_number<std::int64_t>();
    if (types::Behaviour::valid_qualify_interval(seconds)) realm->behaviour.qualify_interval = static_cast<std::uint32_t>(seconds);
  }
  if (const auto* attributes = obj.if_contains("attributes"); attributes != nullptr && attributes->is_object()) realm->attributes = attributes->as_object();

  return realm;
}

std::string RedisDatastore::_serialise_user(const std::shared_ptr<types::User>& user) {
  boost::json::object obj;

  // The username as given, not the case-folded key.
  obj["username"] = user->username;
  obj["display_name"] = user->display_name;
  obj["password_hash"] = user->password_hash;
  obj["disabled"] = user->disabled;
  obj["created_at"] = static_cast<std::uint64_t>(user->created_at);
  obj["last_login_at"] = static_cast<std::uint64_t>(user->last_login_at);

  boost::json::array roles;
  for (const auto& role : user->roles) roles.push_back(boost::json::string(role));
  obj["roles"] = std::move(roles);

  return boost::json::serialize(obj);
}

std::shared_ptr<types::User> RedisDatastore::_parse_user(const std::string& value) const {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto user = std::make_shared<types::User>();
  user->username = json_string(obj, "username");
  user->display_name = json_string(obj, "display_name");
  user->password_hash = json_string(obj, "password_hash");
  user->created_at = static_cast<std::time_t>(json_uint64(obj, "created_at"));
  user->last_login_at = static_cast<std::time_t>(json_uint64(obj, "last_login_at"));

  if (const auto* disabled = obj.if_contains("disabled"); disabled != nullptr && disabled->is_bool()) user->disabled = disabled->as_bool();

  // An unknown role is kept rather than dropped, so an older node rewriting a user does
  // not strip a role a newer node granted. It grants nothing; the API validates roles on
  // the way in.
  if (const auto* roles = obj.if_contains("roles"); roles != nullptr && roles->is_array()) {
    for (const auto& role : roles->as_array()) {
      if (role.is_string()) user->roles.push_back(std::string(role.as_string().c_str()));
    }
  }

  return user;
}

std::string RedisDatastore::_serialise_session(const types::Session& session) {
  boost::json::object obj;
  obj["token_hash"] = session.token_hash;
  obj["username"] = session.username;
  obj["created_at"] = static_cast<std::uint64_t>(session.created_at);
  obj["expires_at"] = static_cast<std::uint64_t>(session.expires_at);
  obj["last_seen_at"] = static_cast<std::uint64_t>(session.last_seen_at);
  return boost::json::serialize(obj);
}

std::shared_ptr<types::Session> RedisDatastore::_parse_session(const std::string& value) const {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto session = std::make_shared<types::Session>();
  session->token_hash = json_string(obj, "token_hash");
  session->username = json_string(obj, "username");
  session->created_at = static_cast<std::time_t>(json_uint64(obj, "created_at"));
  session->expires_at = static_cast<std::time_t>(json_uint64(obj, "expires_at"));
  session->last_seen_at = static_cast<std::time_t>(json_uint64(obj, "last_seen_at"));

  return session;
}

std::string RedisDatastore::_serialise_subscriber(const std::shared_ptr<types::Subscriber>& subscriber) {
  boost::json::object obj;
  obj["id"] = subscriber->id;
  obj["ha1"] = subscriber->ha1;

  // Written only when present: an MD5-only subscriber has no SHA-256 credential.
  if (!subscriber->ha1_sha256.empty()) obj["ha1_sha256"] = subscriber->ha1_sha256;

  // Written only when the subscriber chose one; absent takes the realm's.
  if (subscriber->media_profile) obj["media_profile"] = types::MediaPolicy::to_string(*subscriber->media_profile);
  if (subscriber->dtmf) obj["dtmf"] = types::MediaPolicy::to_string(*subscriber->dtmf);
  if (!subscriber->attributes.empty()) obj["attributes"] = subscriber->attributes;
  obj["uri"] = subscriber->identity->uri->to_string();
  return boost::json::serialize(obj);
}

std::string RedisDatastore::_serialise_call(const std::shared_ptr<Call>& call) {
  boost::json::object obj;
  obj["id"] = call->id;
  obj["state"] = Call::state_to_string(call->state);
  obj["created_at"] = static_cast<std::uint64_t>(call->created_at);
  obj["answered_at"] = static_cast<std::uint64_t>(call->answered_at);
  obj["ended_at"] = static_cast<std::uint64_t>(call->ended_at);
  obj["focus"] = call->focus ? call->focus->to_string() : "";
  obj["node"] = call->node;
  obj["media_engine"] = call->media_engine;

  // Participants are persisted; their media streams are not, since a relay set belongs to
  // the node that allocated it.
  boost::json::array participants;
  for (const auto& participant : call->participants) {
    boost::json::object entry;
    entry["identity"] = participant.identity ? participant.identity->to_string() : "";
    entry["node_id"] = participant.node_id;
    // The dialog's identity only. The route set and sequence numbers belong to the node on
    // the path.
    entry["call_id"] = participant.dialog ? participant.dialog->call_id : "";
    entry["caller_tag"] = participant.dialog ? participant.dialog->caller_tag : "";
    entry["callee_tag"] = participant.dialog ? participant.dialog->callee_tag : "";
    entry["originator"] = participant.originator;
    if (!participant.trunk.empty()) entry["trunk"] = participant.trunk;
    if (!participant.subscriber.empty()) entry["subscriber"] = participant.subscriber;
    participants.push_back(std::move(entry));
  }

  obj["participants"] = std::move(participants);

  // The dialog whole, once, for a node that reads the record to carry it on; both legs of a two-party call share it.
  for (const auto& participant : call->participants) {
    if (participant.dialog) {
      obj["dialog"] = participant.dialog->to_json();
      break;
    }
  }

  return boost::json::serialize(obj);
}

std::shared_ptr<Call> RedisDatastore::_parse_call(const std::string& value) const {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  auto call = std::make_shared<Call>();
  call->id = json_string(obj, "id");
  call->created_at = static_cast<std::time_t>(json_uint64(obj, "created_at"));
  call->answered_at = static_cast<std::time_t>(json_uint64(obj, "answered_at"));
  call->ended_at = static_cast<std::time_t>(json_uint64(obj, "ended_at"));

  const auto state = json_string(obj, "state");
  for (const auto candidate :
       {Call::State::Initial, Call::State::Trying, Call::State::Ringing, Call::State::Connected, Call::State::Closing, Call::State::Closed}) {
    if (Call::state_to_string(candidate) == state) {
      call->state = candidate;
      break;
    }
  }

  const auto focus = json_string(obj, "focus");
  if (!focus.empty()) call->focus = std::make_shared<types::SIPUri>(focus);

  if (obj.contains("node")) call->node = json_string(obj, "node");
  if (obj.contains("media_engine")) call->media_engine = json_string(obj, "media_engine");

  if (const auto* participants = obj.if_contains("participants"); participants != nullptr && participants->is_array()) {
    for (const auto& entry : participants->as_array()) {
      const auto& participant_obj = entry.as_object();

      auto& participant = call->add_participant(std::make_shared<types::SIPIdentity>(json_string(participant_obj, "identity")), nullptr,
                                                participant_obj.at("originator").as_bool());
      participant.node_id = json_string(participant_obj, "node_id");
      // Absent from a record written before trunks, and from any leg that ran over none.
      if (const auto* trunk = participant_obj.if_contains("trunk"); trunk != nullptr && trunk->is_string()) participant.trunk = trunk->as_string().c_str();
      // Absent from a record written before presence, and from a leg that is no subscriber of this cluster's.
      if (const auto* subscriber = participant_obj.if_contains("subscriber"); subscriber != nullptr && subscriber->is_string()) {
        participant.subscriber = subscriber->as_string().c_str();
      }

      const auto call_id = json_string(participant_obj, "call_id");

      if (!call_id.empty()) {
        participant.dialog = std::make_shared<types::Dialog>();
        participant.dialog->call_id = call_id;
        participant.dialog->caller_tag = json_string(participant_obj, "caller_tag");
        participant.dialog->callee_tag = json_string(participant_obj, "callee_tag");
      }
    }
  }

  // A record with the dialog whole gives every leg that shares its tags the one dialog, as the node that wrote it had.
  if (const auto* dialog_obj = obj.if_contains("dialog"); dialog_obj != nullptr && dialog_obj->is_object()) {
    auto dialog = types::Dialog::from_json(dialog_obj->as_object());
    for (auto& participant : call->participants) {
      if (participant.dialog && participant.dialog->call_id == dialog->call_id && participant.dialog->caller_tag == dialog->caller_tag &&
          participant.dialog->callee_tag == dialog->callee_tag) {
        participant.dialog = dialog;
      }
    }
  }

  return call;
}

void RedisDatastore::_apply_url(std::shared_ptr<types::URL> url) {
  _host = "127.0.0.1";
  _port = 6379;
  _username = "default";
  _password.clear();
  _database_index = 0;
  _use_ssl = false;

  if (!url) {
    return;
  }

  std::string value = url->to_string();

  const auto scheme_pos = value.find("://");
  std::string scheme;
  if (scheme_pos != std::string::npos) {
    scheme = value.substr(0, scheme_pos);
    value.erase(0, scheme_pos + 3);
  } else {
    scheme = url->scheme;
  }

  _use_ssl = scheme == "rediss" || scheme == "redis+ssl";

  const auto path_pos = value.find('/');
  std::string authority = path_pos == std::string::npos ? value : value.substr(0, path_pos);
  std::string path = path_pos == std::string::npos ? std::string{} : value.substr(path_pos + 1);

  const auto query_pos = path.find('?');
  if (query_pos != std::string::npos) {
    path.erase(query_pos);
  }

  if (!path.empty()) {
    _database_index = static_cast<std::int32_t>(std::stol(path));
  }

  const auto auth_pos = authority.rfind('@');
  if (auth_pos != std::string::npos) {
    const auto auth = authority.substr(0, auth_pos);
    authority.erase(0, auth_pos + 1);

    const auto colon_pos = auth.find(':');
    if (colon_pos == std::string::npos) {
      _password = auth;
    } else {
      _username = auth.substr(0, colon_pos);
      _password = auth.substr(colon_pos + 1);
      if (_username.empty()) {
        _username = "default";
      }
    }
  }

  const auto port_pos = authority.rfind(':');
  if (port_pos == std::string::npos) {
    if (!authority.empty()) {
      _host = authority;
    }
    return;
  }

  _host = authority.substr(0, port_pos);
  _port = parse_port(authority.substr(port_pos + 1));

  if (_host.empty()) {
    _host = "127.0.0.1";
  }
}

resp::Connection::Settings RedisDatastore::_settings_from_url() const {
  resp::Connection::Settings settings;
  settings.host = _host;
  settings.port = _port;
  settings.username = _username;
  settings.password = _password;
  settings.database = _database_index;
  settings.tls = _use_ssl;
  settings.ca_file = _ca_file;
  return settings;
}

void RedisDatastore::_exec(std::string operation, resp::Request request, RepliesCallback callback) {
  if (!_connection) return callback(_not_connected_error(), {});

  const auto start = std::chrono::high_resolution_clock::now();
  auto logger = _logger;
  _connection->exec(std::move(request), [logger, operation = std::move(operation), callback = std::move(callback), start](
                                            boost::system::error_code ec, std::string what, std::vector<resp::Reply> replies) mutable {
    if (ec) {
      logger->error("Error during: " + operation + ": " + what);
      return callback(RedisError(ec, what), {});
    }
    for (const auto& reply : replies) {
      if (reply.is_error()) {
        logger->error("Error during: " + operation + ": " + reply.text);
        return callback(make_redis_response_error(reply.text), {});
      }
    }

    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3)
        << static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - start).count()) / 1000.0;
    logger->debug(operation + " (" + oss.str() + "ms)");
    callback(RedisError{}, std::move(replies));
  });
}

void RedisDatastore::_async_ping(BoolCallback callback) {
  resp::Request req;
  req.push("PING");
  _async_ok("PING", std::move(req), std::move(callback));
}

void RedisDatastore::_async_set(std::string key, std::string value, BoolCallback callback) {
  resp::Request req;
  req.push("SET", key, value);
  _async_ok("SET", std::move(req), std::move(callback));
}

void RedisDatastore::_async_set_ex(std::string key, std::string value, std::chrono::seconds expiry, BoolCallback callback) {
  resp::Request req;
  req.push("SET", key, value, "EX", expiry.count());
  _async_ok("SET EX", std::move(req), std::move(callback));
}

void RedisDatastore::_async_get(std::string key, StringCallback callback) {
  resp::Request req;
  req.push("GET", key);
  _async_string("GET", std::move(req), std::move(callback));
}

void RedisDatastore::_async_del(std::string key, IntegerCallback callback) {
  resp::Request req;
  req.push("DEL", key);
  _async_integer("DEL", std::move(req), std::move(callback));
}

void RedisDatastore::_async_exists(std::string key, BoolCallback callback) {
  resp::Request req;
  req.push("EXISTS", key);

  _async_integer("EXISTS", std::move(req),
                 [callback = std::move(callback)](RedisError error, std::int64_t value) mutable { callback(std::move(error), value > 0); });
}

namespace {

RedisError unexpected(const std::string& operation, const std::string& wanted) {
  return make_redis_response_error(operation + ": Redis answered with something other than " + wanted);
}

}  // namespace

void RedisDatastore::_async_ok(std::string operation, resp::Request request, BoolCallback callback) {
  const auto name = operation;
  _exec(std::move(operation), std::move(request), [name, callback = std::move(callback)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return callback(std::move(error), false);
    const auto& reply = replies.at(0);
    if (reply.type != resp::Reply::Type::SimpleString) return callback(unexpected(name, "a status"), false);
    callback(RedisError{}, reply.text == "OK" || reply.text == "PONG");
  });
}

void RedisDatastore::_async_string(std::string operation, resp::Request request, StringCallback callback) {
  const auto name = operation;
  _exec(std::move(operation), std::move(request), [name, callback = std::move(callback)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return callback(std::move(error), std::nullopt);
    auto& reply = replies.at(0);
    if (reply.type == resp::Reply::Type::Null) return callback(RedisError{}, std::nullopt);
    if (reply.type != resp::Reply::Type::Bulk && reply.type != resp::Reply::Type::SimpleString) return callback(unexpected(name, "a string"), std::nullopt);
    callback(RedisError{}, std::move(reply.text));
  });
}

void RedisDatastore::_async_integer(std::string operation, resp::Request request, IntegerCallback callback) {
  const auto name = operation;
  _exec(std::move(operation), std::move(request), [name, callback = std::move(callback)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return callback(std::move(error), 0);
    const auto& reply = replies.at(0);
    if (reply.type != resp::Reply::Type::Integer) return callback(unexpected(name, "an integer"), 0);
    callback(RedisError{}, reply.integer);
  });
}

void RedisDatastore::_async_strings(std::string operation, resp::Request request, StringsCallback callback) {
  const auto name = operation;
  _exec(std::move(operation), std::move(request), [name, callback = std::move(callback)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return callback(std::move(error), {});
    auto& reply = replies.at(0);
    if (reply.type != resp::Reply::Type::Array) return callback(unexpected(name, "a list"), {});
    std::vector<std::string> values;
    values.reserve(reply.elements.size());
    for (auto& element : reply.elements) {
      if (element.type != resp::Reply::Type::Bulk) return callback(unexpected(name, "a list of strings"), {});
      values.push_back(std::move(element.text));
    }
    callback(RedisError{}, std::move(values));
  });
}

void RedisDatastore::_async_mget(std::vector<std::string> keys, ValuesCallback callback) {
  if (keys.empty()) return callback(RedisError{}, {});

  resp::Request request;
  request.push_range("MGET", keys);
  _exec("MGET", std::move(request), [callback = std::move(callback)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return callback(std::move(error), {});
    auto& reply = replies.at(0);
    if (reply.type != resp::Reply::Type::Array) return callback(unexpected("MGET", "a list"), {});
    std::vector<std::optional<std::string>> values;
    values.reserve(reply.elements.size());
    for (auto& element : reply.elements) {
      if (element.type == resp::Reply::Type::Null) {
        values.emplace_back(std::nullopt);
      } else if (element.type == resp::Reply::Type::Bulk) {
        values.emplace_back(std::move(element.text));
      } else {
        return callback(unexpected("MGET", "a list of strings and nulls"), {});
      }
    }
    callback(RedisError{}, std::move(values));
  });
}

void RedisDatastore::_read_index(std::string index, std::function<std::string(const std::string&)> key_of, RecordsCallback callback) {
  _async_smembers(index, [this, index, key_of = std::move(key_of), callback = std::move(callback)](RedisError error, std::vector<std::string> members) mutable {
    if (error) return callback(std::move(error), {});

    auto all = std::make_shared<std::vector<std::pair<std::string, std::string>>>();
    _read_records(
        std::move(members), std::move(key_of),
        [this, index, all](std::vector<std::pair<std::string, std::string>> records, std::vector<std::string> gone) {
          for (const auto& member : gone) _async_srem(index, member, [](RedisError, bool) {});
          std::move(records.begin(), records.end(), std::back_inserter(*all));
        },
        [all, callback = std::move(callback)](RedisError error) mutable {
          if (error) return callback(std::move(error), {});
          callback(RedisError{}, std::move(*all));
        });
  });
}

void RedisDatastore::_read_records(std::vector<std::string> ids, std::function<std::string(const std::string&)> key_of, BatchCallback each, DoneCallback done) {
  _read_batch(std::make_shared<Reading>(Reading{std::move(ids), std::move(key_of), std::move(each), std::move(done)}));
}

void RedisDatastore::_read_batch(std::shared_ptr<Reading> reading) {
  if (reading->next >= reading->ids.size()) return reading->done(RedisError{});

  const auto from = reading->next;
  const auto to = std::min(from + kBatch, reading->ids.size());
  reading->next = to;

  std::vector<std::string> keys;
  keys.reserve(to - from);
  for (auto i = from; i < to; ++i) keys.push_back(reading->key_of(reading->ids[i]));

  _async_mget(std::move(keys), [this, reading, from, to](RedisError error, std::vector<std::optional<std::string>> values) mutable {
    if (error) return reading->done(std::move(error));

    std::vector<std::pair<std::string, std::string>> records;
    std::vector<std::string> gone;
    for (auto i = from; i < to && i - from < values.size(); ++i) {
      if (auto& value = values[i - from]) {
        records.emplace_back(std::move(reading->ids[i]), std::move(*value));
      } else {
        gone.push_back(std::move(reading->ids[i]));
      }
    }
    reading->each(std::move(records), std::move(gone));
    _read_batch(std::move(reading));
  });
}

std::string RedisDatastore::_realm_key(const std::string& realm_name) { return "athena:realm:" + realm_name; }

std::string RedisDatastore::_call_key(const std::string& call_id) { return "athena:call:" + call_id; }

std::string RedisDatastore::_realm_index_key() { return "athena:index:realms"; }

std::string RedisDatastore::_subscriber_index_key(const std::string& realm_name) { return "athena:index:subscribers:" + realm_name; }

std::string RedisDatastore::_location_index_key(std::uint64_t subscriber_id) { return "athena:index:locations:" + std::to_string(subscriber_id); }

std::string RedisDatastore::_call_index_key() { return "athena:index:calls"; }

std::string RedisDatastore::_ended_calls_key() { return "athena:index:calls:ended"; }

std::string RedisDatastore::_subscriber_calls_key(const std::string& aor) { return "athena:index:subscriber-calls:" + aor; }

std::string RedisDatastore::_presence_key(types::PresenceRecord::Kind kind, const std::string& id) {
  return std::string("athena:presence:") + types::PresenceRecord::to_string(kind) + ":" + id;
}

std::string RedisDatastore::_presence_aor_index_prefix(types::PresenceRecord::Kind kind) {
  return std::string("athena:index:presence:") + types::PresenceRecord::to_string(kind) + ":";
}

std::string RedisDatastore::_presence_node_index_prefix() { return "athena:index:presence-node:"; }

// RFC 3261 19.1.4: the host of a URI compares without regard to case; the user part with.
std::string RedisDatastore::_subscriber_key(const std::string& realm_name, const std::string& user) {
  return "athena:subscriber:" + Util::to_lower(realm_name) + ":" + user;
}

std::string RedisDatastore::_location_key(std::uint64_t subscriber_id, const std::string& user, const std::string& host, std::uint16_t port) {
  return "athena:location:" + std::to_string(subscriber_id) + ":" + user + ":" + host + ":" + std::to_string(port);
}

std::string RedisDatastore::_user_key(const std::string& username) { return "athena:user:" + types::User::normalise(username); }

std::string RedisDatastore::_session_key(const std::string& token_hash) { return "athena:session:" + token_hash; }

std::string RedisDatastore::_user_index_key() { return "athena:index:users"; }

std::string RedisDatastore::_trunk_key(const std::string& name) { return "athena:trunk:" + types::Trunk::normalise(name); }

std::string RedisDatastore::_trunk_status_key(const std::string& name) { return "athena:trunk-status:" + types::Trunk::normalise(name); }

std::string RedisDatastore::_reoffer_key(const std::string& member) { return "athena:reoffer:" + member; }

std::string RedisDatastore::_reoffer_index_key() { return "athena:index:reoffers"; }

std::string RedisDatastore::_trunk_index_key() { return "athena:index:trunks"; }

std::string RedisDatastore::_session_index_key(const std::string& username) { return "athena:index:sessions:" + types::User::normalise(username); }

std::string RedisDatastore::_duration_ms(std::chrono::high_resolution_clock::time_point start) const {
  std::ostringstream oss;
  oss << std::fixed << std::setprecision(3)
      << static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - start).count()) / 1000.0;
  return oss.str();
}

void RedisDatastore::call_list_for_subscriber(plugins::Executor on, std::string aor, plugins::Handler<std::vector<std::shared_ptr<Call>>> handler) {
  using Answer = plugins::Result<std::vector<std::shared_ptr<Call>>>;
  if (aor.empty()) return _complete(on, handler, Answer::success({}));

  const auto index = _subscriber_calls_key(aor);
  _read_index(
      index, [](const std::string& id) { return _call_key(id); },
      [this, on, handler, aor, index](RedisError error, std::vector<std::pair<std::string, std::string>> records) mutable {
        if (error) return _complete(on, handler, Answer::failure(error.message()));

        std::vector<std::shared_ptr<Call>> calls;
        for (const auto& [id, value] : records) {
          std::shared_ptr<Call> call;
          try {
            call = _parse_call(value);
          } catch (const std::exception& ex) {
            _logger->error("call_list_for_subscriber: skipping " + id + ": " + std::string(ex.what()));
            continue;
          }

          // The index trails the record when a write was lost: trust the record, and mend the index.
          bool on_call = false;
          for (const auto& participant : call->participants) on_call = on_call || participant.subscriber == aor;
          if (call->state == Call::State::Closed || !on_call) {
            _async_srem(index, id, [](RedisError, bool) {});
            continue;
          }
          calls.push_back(std::move(call));
        }
        _complete(on, handler, Answer::success(std::move(calls)));
      });
}

std::string RedisDatastore::_serialise_presence(const types::PresenceRecord& record) {
  boost::json::object obj;
  obj["kind"] = types::PresenceRecord::to_string(record.kind);
  obj["id"] = record.id;
  obj["aor"] = record.aor;
  obj["node_id"] = record.node_id;
  obj["content_type"] = record.content_type;
  obj["body"] = record.body;
  obj["expires_at"] = static_cast<std::int64_t>(record.expires_at);
  return boost::json::serialize(obj);
}

std::optional<types::PresenceRecord> RedisDatastore::_parse_presence(const std::string& value) {
  const auto parsed = boost::json::parse(value);
  const auto& obj = parsed.as_object();

  types::PresenceRecord record;
  const auto kind = json_string(obj, "kind");
  if (kind == types::PresenceRecord::to_string(types::PresenceRecord::Kind::Subscription)) {
    record.kind = types::PresenceRecord::Kind::Subscription;
  } else if (kind == types::PresenceRecord::to_string(types::PresenceRecord::Kind::Publication)) {
    record.kind = types::PresenceRecord::Kind::Publication;
  } else {
    return std::nullopt;
  }

  record.id = json_string(obj, "id");
  record.aor = json_string(obj, "aor");
  record.node_id = json_string(obj, "node_id");
  record.content_type = json_string(obj, "content_type");
  record.body = json_string(obj, "body");
  record.expires_at = static_cast<std::time_t>(json_uint64(obj, "expires_at"));
  return record;
}

namespace {

// One script, so a record and its indexes change together. Every key is declared, and the script changes nothing unless
// the record holds what is expected; otherwise it answers with what it does hold, and that is tried next. A refusal means
// somebody else's write went through, so there is nothing to back off from.
constexpr const char* kChange = R"lua(
    local held = redis.call('GET', KEYS[1]) or ''
    if held ~= ARGV[1] then return held end
    if ARGV[2] == '' then redis.call('DEL', KEYS[1]) else redis.call('SET', KEYS[1], ARGV[2], 'EX', ARGV[3]) end
    for i = 2, #KEYS do redis.call(ARGV[2 * i], KEYS[i], ARGV[2 * i + 1]) end
    return 1
  )lua";

// The same for a record another takes the place of, in one step: KEYS[2] is the new record when there is one. It is
// written before the old one goes, so a server with no memory left refuses the whole. An old record that is not there is
// answered with the empty string.
constexpr const char* kReplace = R"lua(
    local held = redis.call('GET', KEYS[1]) or ''
    if held == '' or held ~= ARGV[1] then return held end
    local first = 2
    if ARGV[2] ~= '' then
      redis.call('SET', KEYS[2], ARGV[2], 'EX', ARGV[3])
      first = 3
    end
    redis.call('DEL', KEYS[1])
    for i = first, #KEYS do redis.call(ARGV[2 * i], KEYS[i], ARGV[2 * i + 1]) end
    return 1
  )lua";
constexpr int kMaxTries = 10;

}  // namespace

// Removes the binding while it is still the one on this flow, and answers false as soon as it is not.
void RedisDatastore::_flow_removal(FlowRemoval removal, plugins::Executor on, plugins::Handler<bool> handler) {
  using Answer = plugins::Result<bool>;

  if (removal.held.empty()) return _complete(on, handler, Answer::success(false));
  try {
    const auto location = parse_location(removal.held);
    if (location.node_id != removal.node_id || location.flow_id != removal.flow_id) return _complete(on, handler, Answer::success(false));
  } catch (const std::exception& ex) {
    return _complete(on, handler, Answer::failure("subscriber_unregister_flow: " + removal.key + " is unreadable: " + ex.what()));
  }

  const std::vector<std::string> command{kChange, "2", removal.key, removal.index, removal.held, "", "0", "SREM", removal.key};
  resp::Request request;
  request.push_range("EVAL", command);

  _exec("EVAL", std::move(request), [this, on, handler, removal = std::move(removal)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    auto& reply = replies.at(0);
    if (reply.type == resp::Reply::Type::Integer) return _complete(on, handler, Answer::success(true));
    if (reply.type != resp::Reply::Type::Bulk) return _complete(on, handler, Answer::failure(unexpected("EVAL", "an integer or a string").message()));
    if (++removal.tries >= kMaxTries) {
      return _complete(on, handler, Answer::failure(removal.key + " changed under every one of " + std::to_string(kMaxTries) + " tries"));
    }
    removal.held = std::move(reply.text);
    _flow_removal(std::move(removal), on, handler);
  });
}

// A subscription moving to another holder leaves the old holder's index in the same step: the old indexes are named only
// by the old record.
void RedisDatastore::_presence_change(PresenceChange change, plugins::Executor on, plugins::StatusHandler handler) {
  std::vector<std::string> keys{_presence_key(change.kind, change.id)};
  std::vector<std::string> args{change.expected, change.value, std::to_string(change.seconds)};
  const auto index = [&](const char* command, std::string key, const std::string& member) {
    keys.push_back(std::move(key));
    args.push_back(command);
    args.push_back(member);
  };

  const auto by_aor = _presence_aor_index_prefix(change.kind);
  const auto by_node = _presence_node_index_prefix();
  const auto node_member = std::string(types::PresenceRecord::to_string(change.kind)) + ":" + change.id;

  if (!change.expected.empty()) {
    std::optional<types::PresenceRecord> was;
    try {
      was = _parse_presence(change.expected);
    } catch (const std::exception& ex) {
      // Replaced all the same; whatever index still names it is mended when it is read.
      _logger->error("presence: replacing " + node_member + ", which is unreadable: " + std::string(ex.what()));
    }
    if (was && !was->aor.empty() && was->aor != change.aor) index("SREM", by_aor + was->aor, change.id);
    if (was && !was->node_id.empty() && was->node_id != change.node_id) index("SREM", by_node + was->node_id, node_member);
  }
  if (!change.aor.empty()) index("SADD", by_aor + change.aor, change.id);
  if (!change.node_id.empty()) index("SADD", by_node + change.node_id, node_member);

  std::vector<std::string> command{kChange, std::to_string(keys.size())};
  command.insert(command.end(), keys.begin(), keys.end());
  command.insert(command.end(), args.begin(), args.end());
  resp::Request request;
  request.push_range("EVAL", command);

  _exec("EVAL", std::move(request), [this, on, handler, change = std::move(change)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return _complete(on, handler, plugins::Status::failure(error.message()));
    auto& reply = replies.at(0);
    if (reply.type == resp::Reply::Type::Integer) return _complete(on, handler, plugins::Status::success());
    if (reply.type != resp::Reply::Type::Bulk) return _complete(on, handler, plugins::Status::failure(unexpected("EVAL", "an integer or a string").message()));
    if (++change.tries >= kMaxTries) {
      return _complete(on, handler, plugins::Status::failure("presence: " + change.id + " changed under every one of " + std::to_string(kMaxTries) + " tries"));
    }
    change.expected = std::move(reply.text);
    _presence_change(std::move(change), on, handler);
  });
}

void RedisDatastore::presence_put(plugins::Executor on, types::PresenceRecord record, std::uint32_t seconds, plugins::StatusHandler handler) {
  if (record.id.empty() || record.aor.empty() || seconds == 0) {
    return _complete(on, handler, plugins::Status::failure("presence_put: a record needs an id, a presentity and a lifetime"));
  }

  record.expires_at = std::time(nullptr) + static_cast<std::time_t>(seconds);

  PresenceChange change;
  change.kind = record.kind;
  change.id = record.id;
  change.value = _serialise_presence(record);
  change.aor = record.aor;
  change.node_id = record.node_id;
  change.seconds = seconds;
  _presence_change(std::move(change), std::move(on), std::move(handler));
}

void RedisDatastore::presence_get(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id,
                                  plugins::Handler<std::optional<types::PresenceRecord>> handler) {
  using Answer = plugins::Result<std::optional<types::PresenceRecord>>;

  _async_get(_presence_key(kind, id), [this, on, handler, id](RedisError error, std::optional<std::string> value) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    if (!value) return _complete(on, handler, Answer::success(std::nullopt));

    try {
      _complete(on, handler, Answer::success(_parse_presence(*value)));
    } catch (const std::exception& ex) {
      _complete(on, handler, Answer::failure("presence_get: " + id + " is unreadable: " + ex.what()));
    }
  });
}

void RedisDatastore::_presence_records(std::string index, std::function<std::string(const std::string&)> key_of,
                                       std::function<bool(const types::PresenceRecord&)> keep, plugins::Executor on,
                                       plugins::Handler<std::vector<types::PresenceRecord>> handler) {
  using Answer = plugins::Result<std::vector<types::PresenceRecord>>;

  _read_index(index, std::move(key_of),
              [this, on, handler, index, keep = std::move(keep)](RedisError error, std::vector<std::pair<std::string, std::string>> found) mutable {
                if (error) return _complete(on, handler, Answer::failure(error.message()));

                std::vector<types::PresenceRecord> records;
                for (const auto& [member, value] : found) {
                  std::optional<types::PresenceRecord> record;
                  try {
                    record = _parse_presence(value);
                  } catch (const std::exception& ex) {
                    _logger->error("presence: skipping " + member + ": " + std::string(ex.what()));
                    continue;
                  }

                  // An index that trails its record, after a write that was lost: trust the record, and mend the index.
                  if (!record || !keep(*record)) {
                    _async_srem(index, member, [](RedisError, bool) {});
                    continue;
                  }
                  records.push_back(std::move(*record));
                }
                _complete(on, handler, Answer::success(std::move(records)));
              });
}

void RedisDatastore::presence_list(plugins::Executor on, std::string aor, types::PresenceRecord::Kind kind,
                                   plugins::Handler<std::vector<types::PresenceRecord>> handler) {
  _presence_records(
      _presence_aor_index_prefix(kind) + aor, [kind](const std::string& id) { return _presence_key(kind, id); },
      [aor, kind](const types::PresenceRecord& record) { return record.kind == kind && record.aor == aor; }, std::move(on), std::move(handler));
}

void RedisDatastore::presence_list_node(plugins::Executor on, std::string node_id, plugins::Handler<std::vector<types::PresenceRecord>> handler) {
  if (node_id.empty()) return _complete(on, handler, plugins::Result<std::vector<types::PresenceRecord>>::success({}));

  // A holder's index names each record by kind and ID; the kind never contains the separator.
  _presence_records(
      _presence_node_index_prefix() + node_id, [](const std::string& member) { return std::string("athena:presence:") + member; },
      [node_id](const types::PresenceRecord& record) { return record.node_id == node_id; }, std::move(on), std::move(handler));
}

void RedisDatastore::presence_delete(plugins::Executor on, types::PresenceRecord::Kind kind, std::string id, plugins::StatusHandler handler) {
  PresenceChange change;
  change.kind = kind;
  change.id = std::move(id);
  _presence_change(std::move(change), std::move(on), std::move(handler));
}

// The first try expects nothing, so it is answered with what the old record holds: its indexes are named only there.
void RedisDatastore::_presence_replacement(PresenceReplacement change, plugins::Executor on, plugins::Handler<bool> handler) {
  using Answer = plugins::Result<bool>;

  std::vector<std::string> keys{_presence_key(change.kind, change.old_id)};
  std::vector<std::string> args{change.expected, change.record ? _serialise_presence(*change.record) : "", std::to_string(change.seconds)};
  const auto index = [&](const char* command, std::string key, std::string member) {
    keys.push_back(std::move(key));
    args.push_back(command);
    args.push_back(std::move(member));
  };

  const auto by_aor = _presence_aor_index_prefix(change.kind);
  const auto by_node = _presence_node_index_prefix();
  const auto node_member = [&](const std::string& id) { return std::string(types::PresenceRecord::to_string(change.kind)) + ":" + id; };

  // The new record is a key and no index, so it has no command.
  if (change.record) index("", _presence_key(change.kind, change.record->id), "");

  if (!change.expected.empty()) {
    try {
      const auto was = _parse_presence(change.expected);
      if (was && !was->aor.empty()) index("SREM", by_aor + was->aor, change.old_id);
      if (was && !was->node_id.empty()) index("SREM", by_node + was->node_id, node_member(change.old_id));
    } catch (const std::exception& ex) {
      // Replaced all the same; whatever index still names it is mended when it is read.
      _logger->error("presence: replacing " + node_member(change.old_id) + ", which is unreadable: " + std::string(ex.what()));
    }
  }
  if (change.record) {
    index("SADD", by_aor + change.record->aor, change.record->id);
    if (!change.record->node_id.empty()) index("SADD", by_node + change.record->node_id, node_member(change.record->id));
  }

  std::vector<std::string> command{kReplace, std::to_string(keys.size())};
  command.insert(command.end(), keys.begin(), keys.end());
  command.insert(command.end(), args.begin(), args.end());
  resp::Request request;
  request.push_range("EVAL", command);

  _exec("EVAL", std::move(request), [this, on, handler, change = std::move(change)](RedisError error, std::vector<resp::Reply> replies) mutable {
    if (error) return _complete(on, handler, Answer::failure(error.message()));
    auto& reply = replies.at(0);
    if (reply.type == resp::Reply::Type::Integer) return _complete(on, handler, Answer::success(true));
    if (reply.type != resp::Reply::Type::Bulk) return _complete(on, handler, Answer::failure(unexpected("EVAL", "an integer or a string").message()));
    if (reply.text.empty()) return _complete(on, handler, Answer::success(false));
    if (++change.tries >= kMaxTries) {
      return _complete(on, handler, Answer::failure("presence: " + change.old_id + " changed under every one of " + std::to_string(kMaxTries) + " tries"));
    }
    change.expected = std::move(reply.text);
    _presence_replacement(std::move(change), on, handler);
  });
}

void RedisDatastore::presence_replace(plugins::Executor on, types::PresenceRecord::Kind kind, std::string old_id, std::optional<types::PresenceRecord> record,
                                      std::uint32_t seconds, plugins::Handler<bool> handler) {
  if (auto refusal = _replacement_refusal(kind, old_id, record, seconds); !refusal.empty()) {
    return _complete(on, handler, plugins::Result<bool>::failure(std::move(refusal)));
  }
  if (record) record->expires_at = std::time(nullptr) + static_cast<std::time_t>(seconds);
  _presence_replacement({kind, std::move(old_id), std::move(record), seconds, {}, 0}, std::move(on), std::move(handler));
}

RedisError RedisDatastore::_not_connected_error() const {
  return RedisError(boost::system::errc::make_error_code(boost::system::errc::not_connected), "Redis connection is not started");
}

}  // namespace athenasip::datastores
