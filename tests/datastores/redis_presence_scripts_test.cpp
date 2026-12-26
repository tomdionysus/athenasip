//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
// A presence record and its indexes change in one script. Every key a script touches is passed in KEYS, which Redis
// documents as the rule and Redis Cluster and Mimir enforce, so the driver names the old record's indexes itself, and a
// record that changes in between is tried again rather than written over.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <boost/asio.hpp>
#include <boost/json.hpp>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../helpers/scripted_resp_server_helper.h"
#include "../helpers/sync_datastore_helper.h"
#include "../mocks/logger_mock.h"
#include "datastores/redis_datastore.h"
#include "types/presence_record.h"
#include "types/url.h"

using namespace athenasip;
using athenasip::datastores::RedisDatastore;
using scripted_resp::Action;
using scripted_resp::Command;
using scripted_resp::ScriptedServer;
using Kind = types::PresenceRecord::Kind;

namespace {

std::shared_ptr<SyncDatastore> connect_to(const std::string& url) {
  auto datastore = std::make_shared<SyncDatastore>(std::make_shared<RedisDatastore>(std::make_shared<MockLogger>(), std::make_shared<types::URL>(url)));
  if (!datastore->connect()) return nullptr;
  return datastore;
}

types::PresenceRecord subscription(const std::string& id, const std::string& aor, const std::string& node_id) {
  types::PresenceRecord record;
  record.kind = Kind::Subscription;
  record.id = id;
  record.aor = aor;
  record.node_id = node_id;
  record.content_type = "application/json";
  record.body = "{}";
  return record;
}

std::string stored(const std::string& id, const std::string& aor, const std::string& node_id) {
  boost::json::object record;
  record["kind"] = types::PresenceRecord::to_string(Kind::Subscription);
  record["id"] = id;
  record["aor"] = aor;
  record["node_id"] = node_id;
  record["content_type"] = "application/json";
  record["body"] = "{}";
  record["expires_at"] = 4102444800;
  return boost::json::serialize(record);
}

std::string bulk(const std::string& text) { return "$" + std::to_string(text.size()) + "\r\n" + text + "\r\n"; }

// The keys an EVAL declares: EVAL <body> <numkeys> <keys...> <args...>.
std::vector<std::string> declared_keys(const Command& eval) {
  const auto count = std::stoul(eval.at(2));
  return {eval.begin() + 3, eval.begin() + 3 + static_cast<std::ptrdiff_t>(count)};
}

bool contains(const std::vector<std::string>& values, const std::string& wanted) { return std::find(values.begin(), values.end(), wanted) != values.end(); }

Command last_eval(const ScriptedServer& server) {
  Command last;
  for (const auto& command : server.commands()) {
    if (command[0] == "EVAL") last = command;
  }
  return last;
}

// Everything the server runs, scripts' own commands included, as MONITOR reports it.
class Monitor {
 public:
  struct Line {
    bool from_script = false;
    Command command;
  };

  explicit Monitor(const types::URL& url) : _socket(_io) {
    boost::asio::ip::tcp::resolver resolver(_io);
    boost::asio::connect(_socket, resolver.resolve(url.host, std::to_string(url.port.value_or(6379))));
    boost::asio::write(_socket, boost::asio::buffer(std::string("MONITOR\r\n")));
    _next();
  }

  // The lines up to the first command that names the sentinel.
  std::vector<Line> until(const std::string& sentinel) {
    std::vector<Line> lines;
    while (true) {
      auto line = _parse(_next());
      if (contains(line.command, sentinel)) return lines;
      lines.push_back(std::move(line));
    }
  }

 private:
  std::string _next() {
    const auto length = boost::asio::read_until(_socket, boost::asio::dynamic_buffer(_buffer), "\r\n");
    auto line = _buffer.substr(0, length - 2);
    _buffer.erase(0, length);
    return line;
  }

  // +1339518083.107412 [0 lua] "SET" "a key" "a \"value\"\n"
  static Line _parse(const std::string& text) {
    Line line;
    line.from_script = text.find(" lua] ") < text.find('"');
    std::string word;
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] == '"') {
        if (quoted) line.command.push_back(std::exchange(word, {}));
        quoted = !quoted;
      } else if (quoted && text[i] == '\\' && i + 1 < text.size()) {
        word += text[++i];
      } else if (quoted) {
        word += text[i];
      }
    }
    return line;
  }

  boost::asio::io_context _io;
  boost::asio::ip::tcp::socket _socket;
  std::string _buffer;
};

}  // namespace

// Against a real Redis, which does not enforce the rule on a lone node: what each script touched, against what it declared.
TEST(RedisPresenceScriptsTest, EveryKeyAPresenceScriptTouchesIsDeclared) {
  const char* url = std::getenv("ATHENA_TEST_REDIS_URL");
  if (!url) GTEST_SKIP() << "no Redis: set ATHENA_TEST_REDIS_URL to run these";
  auto datastore = connect_to(url);
  ASSERT_TRUE(datastore);

  const auto x = std::to_string(std::time(nullptr)) + "-" + std::to_string(std::rand() % 100000);
  const auto id = "sub-" + x;
  const auto aor = "sip:1001-" + x + "@example.com";
  Monitor monitor{types::URL(url)};

  ASSERT_TRUE(datastore->presence_put(subscription(id, aor, "node-a-" + x), 60)) << "new";
  ASSERT_TRUE(datastore->presence_put(subscription(id, aor, "node-a-" + x), 60)) << "refreshed";
  ASSERT_TRUE(datastore->presence_put(subscription(id, aor, "node-b-" + x), 60)) << "moved to another holder";
  ASSERT_TRUE(datastore->presence_replace(Kind::Subscription, id, subscription("next-" + id, aor, "node-c-" + x), 60)) << "replaced by another";
  ASSERT_TRUE(datastore->presence_delete(Kind::Subscription, "next-" + id));
  datastore->presence_get(Kind::Subscription, "sentinel-" + x);

  std::vector<std::string> declared;
  std::vector<std::string> touched;
  for (const auto& line : monitor.until("athena:presence:subscription:sentinel-" + x)) {
    if (line.command.empty()) continue;
    if (!line.from_script) {
      declared = line.command[0] == "EVAL" ? declared_keys(line.command) : std::vector<std::string>{};
      continue;
    }
    ASSERT_GE(line.command.size(), 2u);
    touched.push_back(line.command[1]);
    EXPECT_TRUE(contains(declared, line.command[1])) << line.command[0] << " " << line.command[1] << " was not in KEYS";
  }

  // The indexes were changed in a script, and by both holders' names, or the loop above proved nothing.
  EXPECT_TRUE(contains(touched, "athena:index:presence:subscription:" + aor));
  EXPECT_TRUE(contains(touched, "athena:index:presence-node:node-a-" + x));
  EXPECT_TRUE(contains(touched, "athena:index:presence-node:node-b-" + x));
  EXPECT_TRUE(contains(touched, "athena:index:presence-node:node-c-" + x));
}

// Another node moves the record between our reading it and writing it: the write is tried again against what is there
// now, and takes the record out of that holder's index.
TEST(RedisPresenceScriptsTest, ARecordThatChangedIsTriedAgainAgainstWhatItHoldsNow) {
  const auto aor = std::string("sip:1001@example.com");
  const auto first = stored("sub-1", aor, "node-b");
  const auto second = stored("sub-1", aor, "node-c");
  std::atomic<int> evals{0};
  ScriptedServer server([&](const Command& command, int) {
    if (command[0] == "PING") return Action::answer("+PONG\r\n");
    if (command[0] != "EVAL") return Action::answer("+OK\r\n");
    switch (++evals) {
      case 1:
        return Action::answer(bulk(first));
      case 2:
        return Action::answer(bulk(second));
      default:
        return Action::answer(":1\r\n");
    }
  });
  auto datastore = connect_to("redis://127.0.0.1:" + std::to_string(server.port()));
  ASSERT_TRUE(datastore);

  EXPECT_TRUE(datastore->presence_put(subscription("sub-1", aor, "node-a"), 60)) << datastore->last_error();
  ASSERT_EQ(evals.load(), 3);

  const auto last = last_eval(server);
  const auto keys = declared_keys(last);
  EXPECT_TRUE(contains(last, second)) << "it writes only over the record it read";
  EXPECT_TRUE(contains(keys, "athena:presence:subscription:sub-1"));
  EXPECT_TRUE(contains(keys, "athena:index:presence:subscription:" + aor));
  EXPECT_TRUE(contains(keys, "athena:index:presence-node:node-a"));
  EXPECT_TRUE(contains(keys, "athena:index:presence-node:node-c")) << "the holder it has now";
  EXPECT_FALSE(contains(keys, "athena:index:presence-node:node-b")) << "not the one it had";
}

// A record that never holds still is an error to the caller, not a loop.
TEST(RedisPresenceScriptsTest, ARecordThatNeverHoldsStillIsAFailure) {
  std::atomic<int> evals{0};
  ScriptedServer server([&](const Command& command, int) {
    if (command[0] == "PING") return Action::answer("+PONG\r\n");
    if (command[0] != "EVAL") return Action::answer("+OK\r\n");
    return Action::answer(bulk(stored("sub-1", "sip:1001@example.com", "node-" + std::to_string(++evals))));
  });
  auto datastore = connect_to("redis://127.0.0.1:" + std::to_string(server.port()));
  ASSERT_TRUE(datastore);

  EXPECT_FALSE(datastore->presence_put(subscription("sub-1", "sip:1001@example.com", "node-a"), 60));
  const auto puts = evals.load();
  EXPECT_GT(puts, 1);
  EXPECT_LE(puts, 10);

  EXPECT_FALSE(datastore->presence_delete(Kind::Subscription, "sub-1"));
  EXPECT_GT(evals.load(), puts + 1);
  EXPECT_LE(evals.load(), puts + 10);
}

// A record nobody can read must not block its own replacement for the rest of its lifetime.
TEST(RedisPresenceScriptsTest, AnUnreadableRecordIsReplaced) {
  std::atomic<int> evals{0};
  ScriptedServer server([&](const Command& command, int) {
    if (command[0] == "PING") return Action::answer("+PONG\r\n");
    if (command[0] != "EVAL") return Action::answer("+OK\r\n");
    return ++evals == 1 ? Action::answer(bulk("not json")) : Action::answer(":1\r\n");
  });
  auto datastore = connect_to("redis://127.0.0.1:" + std::to_string(server.port()));
  ASSERT_TRUE(datastore);

  EXPECT_TRUE(datastore->presence_put(subscription("sub-1", "sip:1001@example.com", "node-a"), 60)) << datastore->last_error();
  EXPECT_TRUE(contains(last_eval(server), "not json"));
}
