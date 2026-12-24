//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>

#include "../helpers/core_fixture_helper.h"
#include "api/admin_api.h"
#include "servers/tcp_server.h"
#include "servers/tls_server.h"
#include "servers/websocket_server.h"

using namespace athenasip;

namespace {

const std::string kCert = std::string(ATHENA_TEST_SOURCE_DIR) + "/tls/snakeoil.cer";
const std::string kKey = std::string(ATHENA_TEST_SOURCE_DIR) + "/tls/snakeoil.key";

const std::string kRequest = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
const std::string kRegister =
    "REGISTER sip:example.com SIP/2.0\r\n"
    "Via: SIP/2.0/TCP 127.0.0.1:9;branch=z9hG4bK-starved\r\n"
    "From: <sip:alice@example.com>;tag=alice\r\n"
    "To: <sip:alice@example.com>\r\n"
    "Call-ID: starved\r\n"
    "CSeq: 1 REGISTER\r\n"
    "Contact: <sip:alice@127.0.0.1:9>\r\n"
    "Max-Forwards: 70\r\n"
    "Content-Length: 0\r\n\r\n";

// While one of these lives the process can open no new descriptor, so every accept fails with EMFILE.
class NoNewDescriptors {
 public:
  NoNewDescriptors() {
    ::getrlimit(RLIMIT_NOFILE, &_before);
    rlimit none = _before;
    none.rlim_cur = 0;
    ::setrlimit(RLIMIT_NOFILE, &none);
  }
  ~NoNewDescriptors() { ::setrlimit(RLIMIT_NOFILE, &_before); }

 private:
  rlimit _before{};
};

std::size_t errors_in(const MockLogger& logger) { return logger.lines(loggers::LogLevel::ERROR).size(); }

// Connects to a listener that cannot accept, and expects it to say so a few times rather than flood the log, and to
// serve that same connection once descriptors are free again.
void expect_patience(const MockLogger& logger, std::uint16_t port, const std::string& request) {
  const int client = ::socket(AF_INET, SOCK_STREAM, 0);
  ASSERT_GE(client, 0);

  const timeval deadline{5, 0};
  ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &deadline, sizeof(deadline));

  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  const auto before = errors_in(logger);
  std::size_t errors = 0;
  {
    NoNewDescriptors starved;
    EXPECT_EQ(::connect(client, reinterpret_cast<const sockaddr*>(&to), sizeof(to)), 0);

    for (int i = 0; i < 1000 && errors_in(logger) == before; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    errors = errors_in(logger) - before;
  }

  EXPECT_GE(errors, 1u) << "the listener did not say it could not accept";
  EXPECT_LE(errors, 10u) << "the listener retried without a pause";

  // Bytes or a close are both an answer from the listener's side; only silence means nobody accepted.
  EXPECT_EQ(::send(client, request.data(), request.size(), MSG_NOSIGNAL), static_cast<ssize_t>(request.size()));
  char byte = 0;
  const auto got = ::recv(client, &byte, 1, 0);
  EXPECT_FALSE(got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) << "the waiting connection was never served";

  ::close(client);
}

template <typename Server>
struct ListenerFixture : CoreFixture {
  std::shared_ptr<Server> server;

  explicit ListenerFixture(bool certificates) {
    seed_realm("example.com");
    server = std::make_shared<Server>(logger, core, "127.0.0.1", 0);
    if constexpr (!std::is_same_v<Server, servers::TCPServer>) {
      if (certificates) EXPECT_TRUE(server->set_certificates(kCert, kKey));
    }
    core->server_register(server);
    server->start();
  }

  ~ListenerFixture() {
    on_strand([this]() { core->channel_close_all(); });
    settle();
    core->server_stop_all();
  }
};

}  // namespace

TEST(AcceptErrorTest, TcpWaitsBeforeAcceptingAgain) {
  ListenerFixture<servers::TCPServer> f(false);
  expect_patience(*f.logger, f.server->port(), kRegister);
  EXPECT_EQ(f.logger->text().find("Accept Error: Success"), std::string::npos) << "the reason logged is not the error's";
}

TEST(AcceptErrorTest, TlsWaitsBeforeAcceptingAgain) {
  ListenerFixture<servers::TLSServer> f(true);
  expect_patience(*f.logger, f.server->port(), kRequest);
}

TEST(AcceptErrorTest, WebsocketWaitsBeforeAcceptingAgain) {
  ListenerFixture<servers::WebsocketServer> f(false);
  expect_patience(*f.logger, f.server->port(), kRequest);
}

TEST(AcceptErrorTest, AdminWaitsBeforeAcceptingAgain) {
  auto logger = std::make_shared<MockLogger>();
  api::AdminAPI admin(logger, "127.0.0.1", 0);
  admin.middlewares.push_back(api::AdminAPI::send_404_end());
  ASSERT_TRUE(admin.start());
  expect_patience(*logger, admin.port(), kRequest);
}

TEST(AcceptErrorTest, AdminHttpsWaitsBeforeAcceptingAgain) {
  auto logger = std::make_shared<MockLogger>();
  api::AdminAPI admin(logger, "127.0.0.1", 0);
  ASSERT_TRUE(admin.tls_enable("127.0.0.1", 0, kCert, kKey));
  ASSERT_TRUE(admin.start());
  expect_patience(*logger, admin.tls_port(), kRequest);
}

// A port another process holds: the API is not listening, so it must not say that it is.
TEST(AcceptErrorTest, AdminDoesNotStartOnAPortAlreadyTaken) {
  auto logger = std::make_shared<MockLogger>();
  api::AdminAPI holder(logger, "127.0.0.1", 0);
  ASSERT_NE(holder.port(), 0);

  auto refused = std::make_shared<MockLogger>();
  api::AdminAPI admin(refused, "127.0.0.1", holder.port());
  EXPECT_FALSE(admin.start());
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  EXPECT_EQ(refused->text().find("Listening on"), std::string::npos);
  EXPECT_EQ(refused->text().find("Accept error"), std::string::npos);
  EXPECT_NE(refused->text().find("Failed to bind"), std::string::npos);
}
