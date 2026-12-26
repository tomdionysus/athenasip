//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "api/users_api.h"

#include <gtest/gtest.h>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/json.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../helpers/openapi_document_helper.h"
#include "../helpers/signed_in_users_helper.h"
#include "../helpers/sync_datastore_helper.h"
#include "../mocks/logger_mock.h"
#include "api/admin_api.h"
#include "api/auth_api.h"
#include "api/router.h"
#include "api/sessions.h"
#include "config.h"
#include "datastores/memory_datastore.h"
#include "types/password.h"
#include "types/url.h"
#include "types/user.h"

using namespace athenasip;

namespace {

namespace beast = boost::beast;
namespace http = boost::beast::http;

constexpr const char* kPassword = "correct horse battery staple";
constexpr std::uint32_t kIterations = 1000;

struct Response {
  unsigned status = 0;
  std::string body;

  boost::json::value json() const {
    boost::system::error_code ec;
    auto parsed = boost::json::parse(body, ec);
    return ec ? boost::json::value() : parsed;
  }
};

// Refuses to create a user, for the reason given.
class RefusingDatastore : public datastores::MemoryDatastore {
 public:
  using MemoryDatastore::MemoryDatastore;

  std::optional<plugins::Reason> refuses;

  void user_create(plugins::Executor on, std::shared_ptr<types::User> user, plugins::StatusHandler handler) override {
    if (!refuses) return MemoryDatastore::user_create(on, std::move(user), std::move(handler));
    boost::asio::post(on, [handler, reason = *refuses] { handler(plugins::Status::failure("the store's own words", reason)); });
  }
};

struct UsersFixture {
  std::shared_ptr<MockLogger> logger = std::make_shared<MockLogger>();
  std::shared_ptr<Config> config;
  std::shared_ptr<RefusingDatastore> datastore;
  std::shared_ptr<SyncDatastore> store;
  std::shared_ptr<api::AdminAPI> admin;
  std::shared_ptr<api::Router> router;
  SignedInUsers signed_in;
  OpenApiDocument openapi;
  std::shared_ptr<api::AuthAPI> auth;
  std::shared_ptr<api::UsersAPI> users;

  UsersFixture() {
    config = std::make_shared<Config>(logger);
    config->sip_node_id = "test-node";

    datastore = std::make_shared<RefusingDatastore>(logger, std::make_shared<types::URL>("memory://"));
    store = std::make_shared<SyncDatastore>(datastore);
    store->connect();

    admin = std::make_shared<api::AdminAPI>(logger, "127.0.0.1", 0);

    auto bearer = std::make_shared<api::BearerAuth>();
    router = std::make_shared<api::Router>(bearer);

    auto sessions = std::make_shared<api::Sessions>(logger, datastore, admin->executor(), api::Sessions::Lifetimes{3600, 600});
    bearer->sessions_register(sessions);

    auth = std::make_shared<api::AuthAPI>(logger, sessions);
    auth->register_routes(*router);

    // A low iteration count: these tests are about the routes, not PBKDF2.
    users = std::make_shared<api::UsersAPI>(logger, datastore, admin->executor(), sessions, kIterations);
    users->register_routes(*router);

    admin->middlewares.push_back(router->middleware("/api/"));
    admin->start();
    signed_in = SignedInUsers(sessions, *store);
  }

  ~UsersFixture() { admin->stop(); }

  void add_user(const std::string& username, std::vector<std::string> roles, bool disabled = false) {
    auto user = std::make_shared<types::User>();
    user->username = username;
    user->roles = std::move(roles);
    user->password_hash = types::Password::hash(kPassword, kIterations);
    user->disabled = disabled;
    user->created_at = std::time(nullptr);

    EXPECT_TRUE(store->user_create(user));
  }

  Response request(http::verb method, const std::string& target, const std::string& token, const std::string& body = "") {
    boost::asio::io_context io_context;
    boost::asio::ip::tcp::socket socket(io_context);

    socket.connect(boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), admin->port()));

    http::request<http::string_body> request{method, target, 11};
    request.set(http::field::host, "127.0.0.1");
    if (!token.empty()) request.set(http::field::authorization, "Bearer " + signed_in.presented(token));
    if (!body.empty()) {
      request.set(http::field::content_type, "application/json");
      request.body() = body;
    }
    request.prepare_payload();

    http::write(socket, request);

    beast::flat_buffer buffer;
    http::response<http::string_body> response;
    boost::system::error_code ec;
    http::read(socket, buffer, response, ec);

    socket.close(ec);
    openapi.expect_described(request, response);

    return Response{response.result_int(), response.body()};
  }

  Response get(const std::string& target, const std::string& token = "admin-token") { return request(http::verb::get, target, token); }
  Response post(const std::string& target, const std::string& body, const std::string& token = "admin-token") {
    return request(http::verb::post, target, token, body);
  }
  Response put(const std::string& target, const std::string& body, const std::string& token = "admin-token") {
    return request(http::verb::put, target, token, body);
  }
  Response del(const std::string& target, const std::string& token = "admin-token") { return request(http::verb::delete_, target, token); }

  std::string login(const std::string& username, const std::string& password = kPassword) {
    boost::json::object body;
    body["username"] = username;
    body["password"] = password;

    auto response = request(http::verb::post, "/api/v1/auth/login", "", boost::json::serialize(body));
    EXPECT_EQ(response.status, 200u);

    return std::string(response.json().at("token").as_string());
  }
};

}  // namespace

// --- Creating ---

TEST(UsersApiTest, ACallerWithTheRoleCreatesAUser) {
  UsersFixture f;

  // A caller holding the role creates a user.
  auto response = f.post("/api/v1/users", R"({"username":"ada","password":"a long enough password","roles":["manage-realms"]})");

  ASSERT_EQ(response.status, 201u);

  const auto body = response.json();
  EXPECT_EQ(body.at("username").as_string(), "ada");
  EXPECT_EQ(body.at("roles").at(0).as_string(), types::roles::manage_realms);
  EXPECT_FALSE(body.at("disabled").as_bool());

  // The new user can log in.
  EXPECT_EQ(f.login("ada", "a long enough password").size(), 64u);
}

TEST(UsersApiTest, APasswordNeverComesBackOut) {
  UsersFixture f;

  auto created = f.post("/api/v1/users", R"({"username":"ada","password":"a long enough password"})");
  ASSERT_EQ(created.status, 201u);

  // The password hash is in no answer: not creation, not a read, not the list.
  EXPECT_EQ(created.body.find("password_hash"), std::string::npos);
  EXPECT_EQ(f.get("/api/v1/users/ada").body.find("password_hash"), std::string::npos);
  EXPECT_EQ(f.get("/api/v1/users").body.find("password_hash"), std::string::npos);
  EXPECT_EQ(created.body.find("a long enough password"), std::string::npos);
}

// RFC 9110 15.5.10 and 15.6: a conflict is with what is there; a store that failed or cannot say is the server's.
TEST(UsersApiTest, AStoreThatFailsIsNotATakenName) {
  UsersFixture f;
  const std::string ada = R"({"username":"ada","password":"a long enough password"})";

  for (const auto& [reason, status] :
       {std::pair{plugins::Reason::failed, 500u}, std::pair{plugins::Reason::unsupported, 500u}, std::pair{plugins::Reason::no_majority, 503u},
        std::pair{plugins::Reason::arriving, 503u}, std::pair{plugins::Reason::outcome_unknown, 503u}}) {
    f.datastore->refuses = reason;
    const auto response = f.post("/api/v1/users", ada);
    EXPECT_EQ(response.status, status);
    EXPECT_EQ(response.json().at("error").at("code").as_string(), "datastore_error");
    EXPECT_NE(response.body.find("the store's own words"), std::string::npos);
  }
}

TEST(UsersApiTest, ATakenUsernameIsAConflictRatherThanAnOverwrite) {
  UsersFixture f;
  f.add_user("ada", {types::roles::manage_realms});

  auto response = f.post("/api/v1/users", R"({"username":"ADA","password":"another password"})");

  // Usernames are case-folded, so "ADA" and "ada" conflict: 409.
  EXPECT_EQ(response.status, 409u);
  EXPECT_EQ(response.json().at("error").at("code").as_string(), "conflict");

  // The existing user is untouched.
  auto existing = f.store->user_get("ada");
  ASSERT_NE(existing, nullptr);
  EXPECT_TRUE(existing->has_role(types::roles::manage_realms));
}

TEST(UsersApiTest, ARoleThisBuildDoesNotKnowIsRefusedOnTheWayIn) {
  UsersFixture f;

  auto response = f.post("/api/v1/users", R"({"username":"ada","password":"a long enough password","roles":["wizard"]})");

  // The datastore carries unknown roles through, so the API is the only place a typo can be caught.
  EXPECT_EQ(response.status, 400u);
  EXPECT_EQ(response.json().at("error").at("code").as_string(), "unknown_role");
  EXPECT_EQ(f.store->user_get("ada"), nullptr);
}

TEST(UsersApiTest, AUserWithNoRolesIsAllowedAndStartsWithNone) {
  UsersFixture f;

  auto response = f.post("/api/v1/users", R"({"username":"ada","password":"a long enough password"})");

  ASSERT_EQ(response.status, 201u);
  EXPECT_TRUE(response.json().at("roles").as_array().empty());
}

// --- Reading ---

TEST(UsersApiTest, ListingAndReadingAUser) {
  UsersFixture f;
  f.add_user("ada", {types::roles::manage_realms});
  f.add_user("sam", {});

  // Five: these two, and the three users the fixture signs in as.
  auto list = f.get("/api/v1/users");
  ASSERT_EQ(list.status, 200u);
  EXPECT_EQ(list.json().as_array().size(), 5u);

  auto one = f.get("/api/v1/users/ADA");
  ASSERT_EQ(one.status, 200u);

  // Looked up case-insensitively, returned with its original spelling.
  EXPECT_EQ(one.json().at("username").as_string(), "ada");
}

TEST(UsersApiTest, AUserThatDoesNotExistIsA404) {
  UsersFixture f;

  EXPECT_EQ(f.get("/api/v1/users/nobody").status, 404u);
  EXPECT_EQ(f.del("/api/v1/users/nobody").status, 404u);
  EXPECT_EQ(f.del("/api/v1/users/nobody/sessions").status, 404u);
}

// --- Changing ---

TEST(UsersApiTest, RolesGivenAsAnEmptyListTakeThemAllAway) {
  UsersFixture f;
  f.add_user("ada", {types::roles::manage_realms});

  auto response = f.put("/api/v1/users/ada", R"({"roles":[]})");

  // An empty value and an absent field are different answers.
  ASSERT_EQ(response.status, 200u);
  EXPECT_TRUE(response.json().at("roles").as_array().empty());
}

TEST(UsersApiTest, AFieldNotGivenIsLeftAlone) {
  UsersFixture f;
  f.add_user("ada", {types::roles::manage_realms});

  ASSERT_EQ(f.put("/api/v1/users/ada", R"({"display_name":"Ada Admin"})").status, 200u);

  auto user = f.store->user_get("ada");
  ASSERT_NE(user, nullptr);
  EXPECT_EQ(user->display_name, "Ada Admin");
  EXPECT_TRUE(user->has_role(types::roles::manage_realms));
}

TEST(UsersApiTest, DisablingAUserRevokesWhatItAlreadyHeld) {
  UsersFixture f;
  f.add_user("ada", {types::roles::manage_realms});
  f.add_user("boss", {types::roles::manage_admin_users});

  const auto token = f.login("ada");
  ASSERT_EQ(f.get("/api/v1/session", token).status, 200u);

  ASSERT_EQ(f.put("/api/v1/users/ada", R"({"disabled":true})", f.login("boss")).status, 200u);

  // Immediate: a disabled user's sessions are revoked with it.
  EXPECT_EQ(f.get("/api/v1/session", token).status, 401u);
  EXPECT_EQ(f.store->session_get(api::Sessions::token_hash(token)), nullptr);
}

// --- Nobody locks themselves out ---

TEST(UsersApiTest, AUserCannotDisableItself) {
  UsersFixture f;
  f.add_user("boss", {types::roles::manage_admin_users});

  auto response = f.put("/api/v1/users/boss", R"({"disabled":true})", f.login("boss"));

  EXPECT_EQ(response.status, 409u);
  EXPECT_EQ(response.json().at("error").at("code").as_string(), "would_lock_out");
}

TEST(UsersApiTest, AUserCannotTakeManageAdminUsersFromItself) {
  UsersFixture f;
  f.add_user("boss", {types::roles::manage_admin_users, types::roles::manage_realms});

  auto response = f.put("/api/v1/users/boss", R"({"roles":["manage-realms"]})", f.login("boss"));

  EXPECT_EQ(response.status, 409u);
  EXPECT_EQ(response.json().at("error").at("code").as_string(), "would_lock_out");

  // Keeping it while changing the others is fine.
  EXPECT_EQ(f.put("/api/v1/users/boss", R"({"roles":["manage-admin-users"]})", f.login("boss")).status, 200u);
}

TEST(UsersApiTest, AUserCannotDeleteItself) {
  UsersFixture f;
  f.add_user("boss", {types::roles::manage_admin_users});

  // Deleting yourself is refused, like disabling yourself.
  auto response = f.del("/api/v1/users/boss", f.login("boss"));

  EXPECT_EQ(response.status, 409u);
  EXPECT_NE(f.store->user_get("boss"), nullptr);
}

TEST(UsersApiTest, TheLockoutRulesAreAboutSelfAndNotAboutTheRole) {
  UsersFixture f;
  f.add_user("boss", {types::roles::manage_admin_users});
  f.add_user("other", {types::roles::manage_admin_users});

  // Another holder of the same role may be disabled, demoted and deleted. `athenasip --add-user` on the host
  // recovers a node with no administrators left.
  const auto token = f.login("boss");
  EXPECT_EQ(f.put("/api/v1/users/other", R"({"disabled":true})", token).status, 200u);
  EXPECT_EQ(f.del("/api/v1/users/other", token).status, 204u);
}

// --- Deleting and revoking ---

TEST(UsersApiTest, DeletingAUserAnswers204AndTakesItsSessions) {
  UsersFixture f;
  f.add_user("ada", {});
  f.add_user("boss", {types::roles::manage_admin_users});

  const auto token = f.login("ada");

  auto response = f.del("/api/v1/users/ada", f.login("boss"));
  EXPECT_EQ(response.status, 204u);
  EXPECT_TRUE(response.body.empty());

  EXPECT_EQ(f.store->user_get("ada"), nullptr);
  EXPECT_EQ(f.get("/api/v1/session", token).status, 401u);
}

TEST(UsersApiTest, RevokingSessionsSignsOutEverywhereAndLeavesTheUser) {
  UsersFixture f;
  f.add_user("ada", {});

  const auto first = f.login("ada");
  const auto second = f.login("ada");

  EXPECT_EQ(f.del("/api/v1/users/ada/sessions").status, 204u);

  EXPECT_EQ(f.get("/api/v1/session", first).status, 401u);
  EXPECT_EQ(f.get("/api/v1/session", second).status, 401u);

  // The user remains and can log in again: this is "sign out everywhere", not a delete.
  EXPECT_NE(f.store->user_get("ada"), nullptr);
  EXPECT_EQ(f.login("ada").size(), 64u);
}

TEST(UsersApiTest, RevokingForAUserThatHasNeverLoggedInIs204) {
  UsersFixture f;
  f.add_user("ada", {});

  // Nothing to revoke is success.
  EXPECT_EQ(f.del("/api/v1/users/ada/sessions").status, 204u);
}

// --- Passwords ---

TEST(UsersApiTest, AUserChangesItsOwnPasswordWithTheOldOne) {
  UsersFixture f;
  f.add_user("ada", {});

  auto response = f.post("/api/v1/users/ada/password", R"({"old_password":"correct horse battery staple","password":"a brand new password"})", f.login("ada"));

  EXPECT_EQ(response.status, 204u);

  // The new one works and the old one does not.
  EXPECT_EQ(f.login("ada", "a brand new password").size(), 64u);

  boost::json::object body;
  body["username"] = "ada";
  body["password"] = kPassword;
  EXPECT_EQ(f.request(http::verb::post, "/api/v1/auth/login", "", boost::json::serialize(body)).status, 401u);
}

TEST(UsersApiTest, TheWrongOldPasswordIsRefusedWithoutEndingTheSession) {
  UsersFixture f;
  f.add_user("ada", {});

  const auto token = f.login("ada");
  auto response = f.post("/api/v1/users/ada/password", R"({"old_password":"not it","password":"a brand new password"})", token);

  // 403 with its own code, not 401: the bearer is fine and a body field is wrong. A client signs the user out on a 401.
  EXPECT_EQ(response.status, 403u);
  EXPECT_EQ(response.json().at("error").at("code").as_string(), "wrong_password");

  // The session presented still works.
  EXPECT_EQ(f.get("/api/v1/session", token).status, 200u);
  EXPECT_EQ(f.login("ada").size(), 64u);
}

TEST(UsersApiTest, OmittingTheOldPasswordIsRefusedForYourOwn) {
  UsersFixture f;
  f.add_user("ada", {});

  auto response = f.post("/api/v1/users/ada/password", R"({"password":"a brand new password"})", f.login("ada"));

  EXPECT_EQ(response.status, 403u);
  EXPECT_EQ(response.json().at("error").at("code").as_string(), "wrong_password");
}

TEST(UsersApiTest, TheRoleSetsAnyonesPasswordWithoutTheOldOne) {
  UsersFixture f;
  f.add_user("ada", {});
  f.add_user("boss", {types::roles::manage_admin_users});

  // A user who has lost their password cannot present it.
  EXPECT_EQ(f.post("/api/v1/users/ada/password", R"({"password":"a reset password"})", f.login("boss")).status, 204u);
  EXPECT_EQ(f.login("ada", "a reset password").size(), 64u);
}

TEST(UsersApiTest, ChangingAPasswordEndsEverySessionThatUsedTheOldOne) {
  UsersFixture f;
  f.add_user("ada", {});
  f.add_user("boss", {types::roles::manage_admin_users});

  const auto stolen = f.login("ada");
  ASSERT_EQ(f.get("/api/v1/session", stolen).status, 200u);

  ASSERT_EQ(f.post("/api/v1/users/ada/password", R"({"password":"a reset password"})", f.login("boss")).status, 204u);

  // A reset revokes the user's sessions, including a compromised one.
  EXPECT_EQ(f.get("/api/v1/session", stolen).status, 401u);
}

TEST(UsersApiTest, SomebodyElsesPasswordWithoutTheRoleIsForbidden) {
  UsersFixture f;
  f.add_user("ada", {});
  f.add_user("sam", {});

  auto response = f.post("/api/v1/users/sam/password", R"({"password":"not yours to set"})", f.login("ada"));

  EXPECT_EQ(response.status, 403u);

  // The old password still works.
  EXPECT_EQ(f.login("sam").size(), 64u);
}

TEST(UsersApiTest, AskingForSomebodyWhoDoesNotExistSaysNothingWithoutTheRole) {
  UsersFixture f;
  f.add_user("ada", {});

  // 403 before the store is asked, so the route cannot be used to find out who exists. With the role it is a 404.
  EXPECT_EQ(f.post("/api/v1/users/ghost/password", R"({"password":"x"})", f.login("ada")).status, 403u);
  EXPECT_EQ(f.post("/api/v1/users/ghost/password", R"({"password":"x"})").status, 404u);
}

// --- Who may call any of this ---

TEST(UsersApiTest, TheUsersRoutesNeedManageAdminUsers) {
  UsersFixture f;
  f.add_user("ada", {types::roles::manage_realms});

  const auto token = f.login("ada");

  EXPECT_EQ(f.get("/api/v1/users", token).status, 403u);
  EXPECT_EQ(f.post("/api/v1/users", R"({"username":"x","password":"y"})", token).status, 403u);
  EXPECT_EQ(f.get("/api/v1/users/ada", token).status, 403u);
  EXPECT_EQ(f.put("/api/v1/users/ada", R"({"display_name":"x"})", token).status, 403u);
  EXPECT_EQ(f.del("/api/v1/users/ada", token).status, 403u);
  EXPECT_EQ(f.del("/api/v1/users/ada/sessions", token).status, 403u);
}

TEST(UsersApiTest, NoneOfItIsReachableWithoutACredential) {
  UsersFixture f;
  f.add_user("ada", {});

  EXPECT_EQ(f.get("/api/v1/users", "").status, 401u);
  EXPECT_EQ(f.post("/api/v1/users/ada/password", R"({"password":"x"})", "").status, 401u);
}
