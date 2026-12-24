//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "api/cors_middleware.h"

#include <gtest/gtest.h>

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../mocks/logger_mock.h"
#include "api/admin_api.h"
#include "api/response_stream.h"
#include "api/router.h"

using namespace athenasip;

namespace {

namespace beast = boost::beast;
namespace http = boost::beast::http;
namespace net = boost::asio;

constexpr char kConsole[] = "https://admin.example.com";

// The chain as main wires it: CORS, the API, then what stands in for the files, then 404.
struct CorsFixture {
  std::shared_ptr<MockLogger> logger = std::make_shared<MockLogger>();
  std::shared_ptr<api::AdminAPI> admin = std::make_shared<api::AdminAPI>(logger, "127.0.0.1", 0);
  std::shared_ptr<api::Router> router = std::make_shared<api::Router>(std::make_shared<api::BearerAuth>());

  CorsFixture() {
    router->add(http::verb::get, "/api/v1/things", {}, [](api::RouteContext context) { context.done(); });
    router->add_open(http::verb::get, "/api/v1/stream", [](api::RouteContext context) {
      context.stream([](std::shared_ptr<api::ResponseStream>) {});
      context.done();
    });

    admin->middlewares.push_back(api::CorsMiddleware::add({"https://other.example.com", kConsole}));
    admin->middlewares.push_back(router->middleware("/api/"));
    admin->middlewares.push_back([](const http::request<http::string_body>& request, const std::string&,
                                    std::shared_ptr<http::response<http::string_body>> response, std::function<void(bool)> next) {
      if (request.target() != "/.well-known/tir-admin.json") return next(true);
      response->body() = "{}";
      next(false);
    });
    admin->middlewares.push_back(api::AdminAPI::send_404_end());
    admin->streams_register(router->streams());
    admin->start();
  }

  ~CorsFixture() { admin->stop(); }

  using Fields = std::vector<std::pair<http::field, std::string>>;

  // The header alone is read, so that a stream, which has no end, can be asked for too.
  http::response<http::string_body> send(http::verb method, const std::string& target, const Fields& fields) {
    net::io_context io;
    net::ip::tcp::socket socket(io);
    socket.connect({net::ip::make_address("127.0.0.1"), admin->port()});

    http::request<http::string_body> request{method, target, 11};
    request.set(http::field::host, "127.0.0.1");
    for (const auto& [name, value] : fields) request.set(name, value);
    http::write(socket, request);

    beast::flat_buffer buffer;
    http::response_parser<http::string_body> parser;
    http::read_header(socket, buffer, parser);
    return parser.release();
  }

  http::response<http::string_body> get(const std::string& target, const std::string& origin) {
    return send(http::verb::get, target, {{http::field::origin, origin}});
  }
};

void expect_allowed(const http::response<http::string_body>& response) {
  EXPECT_EQ(response[http::field::access_control_allow_origin], kConsole);
  EXPECT_EQ(response[http::field::vary], "Origin");
  EXPECT_EQ(response.count(http::field::access_control_allow_credentials), 0u);
}

}  // namespace

// Tir Admin's contract (admin-api.md, CORS): the console's origin and Vary on every answer, a file's among them.
TEST(CorsMiddlewareTest, AFileAnswersTheConsolesOrigin) {
  CorsFixture f;
  const auto response = f.get("/.well-known/tir-admin.json", kConsole);
  EXPECT_EQ(response.result(), http::status::ok);
  expect_allowed(response);
}

// Without the headers on an error the plugin cannot see a 401, and without the exposed ones it cannot read what the
// 401 asks for, a version, or how long a 429 asks it to wait.
TEST(CorsMiddlewareTest, AnErrorAnswersItTooWithTheHeadersThePluginReads) {
  CorsFixture f;

  const auto unauthorized = f.get("/api/v1/things", kConsole);
  EXPECT_EQ(unauthorized.result(), http::status::unauthorized);
  expect_allowed(unauthorized);

  const std::string exposed(unauthorized[http::field::access_control_expose_headers]);
  for (const auto* name : {"ETag", "WWW-Authenticate", "Retry-After"}) EXPECT_NE(exposed.find(name), std::string::npos) << exposed;

  const auto missing = f.get("/nothing.js", kConsole);
  EXPECT_EQ(missing.result(), http::status::not_found);
  expect_allowed(missing);
}

TEST(CorsMiddlewareTest, AnEventStreamAnswersIt) {
  CorsFixture f;
  const auto response = f.get("/api/v1/stream", kConsole);
  EXPECT_EQ(response[http::field::content_type], "text/event-stream");
  expect_allowed(response);
}

// The Fetch standard's preflight: OPTIONS with no credential, which must succeed with an ok status and name the
// method and the headers.
TEST(CorsMiddlewareTest, APreflightNeedsNoCredential) {
  CorsFixture f;
  const auto response = f.send(http::verb::options, "/api/v1/things",
                               {{http::field::origin, kConsole},
                                {http::field::access_control_request_method, "DELETE"},
                                {http::field::access_control_request_headers, "authorization"}});

  EXPECT_EQ(http::to_status_class(response.result()), http::status_class::successful);
  expect_allowed(response);

  const std::string methods(response[http::field::access_control_allow_methods]);
  for (const auto* method : {"GET", "POST", "PUT", "DELETE"}) EXPECT_NE(methods.find(method), std::string::npos) << methods;

  const std::string headers(response[http::field::access_control_allow_headers]);
  for (const auto* name : {"Authorization", "Content-Type", "If-Match"}) EXPECT_NE(headers.find(name), std::string::npos) << headers;
}

// Any other origin is answered as if there were no CORS, the preflight included, with Vary so that a cache does not
// hand its answer to the console.
TEST(CorsMiddlewareTest, AnotherOriginIsNotAllowed) {
  CorsFixture f;
  for (const std::string origin : {"https://evil.example.com", "http://admin.example.com", "https://admin.example.com:8443", "null"}) {
    const auto response = f.get("/.well-known/tir-admin.json", origin);
    EXPECT_EQ(response.count(http::field::access_control_allow_origin), 0u) << origin;
    EXPECT_EQ(response[http::field::vary], "Origin") << origin;

    const auto preflight =
        f.send(http::verb::options, "/api/v1/things", {{http::field::origin, origin}, {http::field::access_control_request_method, "DELETE"}});
    EXPECT_NE(http::to_status_class(preflight.result()), http::status_class::successful) << origin;
    EXPECT_EQ(preflight.count(http::field::access_control_allow_origin), 0u) << origin;
  }
}

// The node's own page and a script send no Origin on a GET, and are served as before.
TEST(CorsMiddlewareTest, NoOriginIsServed) {
  CorsFixture f;
  const auto response = f.send(http::verb::get, "/.well-known/tir-admin.json", {});
  EXPECT_EQ(response.result(), http::status::ok);
  EXPECT_EQ(response.count(http::field::access_control_allow_origin), 0u);
  EXPECT_EQ(response[http::field::vary], "Origin");
}
