//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <set>
#include <string>

#include "../helpers/openapi_document_helper.h"

// docs/api/openapi.yaml is the contract the admin console builds against, so it must parse and name no
// operation twice.
namespace {

YAML::Node document() { return YAML::LoadFile(std::string(ATHENA_TEST_SOURCE_DIR) + "/docs/api/openapi.yaml"); }

const std::set<std::string> kMethods = {"get", "put", "post", "delete", "patch"};

}  // namespace

TEST(OpenApiDocumentTest, ParsesAndEveryOperationIdIsUnique) {
  const auto doc = document();
  ASSERT_TRUE(doc["paths"].IsMap());

  std::set<std::string> seen;
  for (const auto& path : doc["paths"]) {
    for (const auto& entry : path.second) {
      const auto method = entry.first.as<std::string>();
      if (!kMethods.count(method)) continue;

      ASSERT_TRUE(entry.second["operationId"]) << path.first.as<std::string>() << " " << method << " has no operationId";
      const auto id = entry.second["operationId"].as<std::string>();
      EXPECT_TRUE(seen.insert(id).second) << id << " is used twice";
    }
  }
}

// A client generated from the document can only rely on a field the document says is always there. The other API
// suites hold the node's answers to it (OpenApiDocument::expect_described).
TEST(OpenApiDocumentTest, SaysWhichFieldsOfAnAnswerAreAlwaysSent) {
  for (const auto& schema : OpenApiDocument().answers_without_required()) ADD_FAILURE() << schema << " names no required fields";
}

// The live-state routes, by operationId.
TEST(OpenApiDocumentTest, DescribesTheLiveStateRoutes) {
  const auto doc = document();

  EXPECT_EQ(doc["paths"]["/calls"]["get"]["operationId"].as<std::string>(), "listCalls");
  EXPECT_EQ(doc["paths"]["/calls/{call}"]["get"]["operationId"].as<std::string>(), "getCall");
  EXPECT_EQ(doc["paths"]["/call-records"]["get"]["operationId"].as<std::string>(), "listCallRecords");
  EXPECT_EQ(doc["paths"]["/media"]["get"]["operationId"].as<std::string>(), "getMediaEngine");
  EXPECT_EQ(doc["paths"]["/metrics"]["get"]["operationId"].as<std::string>(), "getMetrics");

  // The rooms (RFC 4579), and a participant removed from one.
  EXPECT_EQ(doc["paths"]["/conferences"]["get"]["operationId"].as<std::string>(), "listConferences");
  EXPECT_EQ(doc["paths"]["/conferences/{uri}"]["get"]["operationId"].as<std::string>(), "getConference");
  EXPECT_EQ(doc["paths"]["/conferences/{uri}/calls/{call}"]["delete"]["operationId"].as<std::string>(), "leaveConference");

  // The bans and closed AORs guessing put in force, and their lifting (docs/authentication.md, Guessing).
  EXPECT_EQ(doc["paths"]["/security/bans"]["get"]["operationId"].as<std::string>(), "listBans");
  EXPECT_EQ(doc["paths"]["/security/bans/{source}"]["delete"]["operationId"].as<std::string>(), "liftBan");
  EXPECT_EQ(doc["paths"]["/security/closed-aors"]["get"]["operationId"].as<std::string>(), "listClosedAors");
  EXPECT_EQ(doc["paths"]["/security/closed-aors/{aor}"]["delete"]["operationId"].as<std::string>(), "reopenAor");

  // Outside /api/v1, so it overrides the server.
  EXPECT_TRUE(doc["paths"]["/metrics"]["servers"].IsSequence());

  const auto states = doc["components"]["schemas"]["Call"]["properties"]["state"]["enum"];
  ASSERT_TRUE(states.IsSequence());
  EXPECT_EQ(states.size(), 6u);
}

// The presence routes the console reads (docs/design/presence.md, The API and the console).
TEST(OpenApiDocumentTest, DescribesThePresenceRoutes) {
  const auto doc = document();

  EXPECT_EQ(doc["paths"]["/presence/subscriptions"]["get"]["operationId"].as<std::string>(), "listPresenceSubscriptions");
  EXPECT_EQ(doc["paths"]["/realms/{realm}/subscribers/{user}/presence"]["get"]["operationId"].as<std::string>(), "getSubscriberPresence");
  EXPECT_TRUE(doc["components"]["schemas"]["Presence"]["properties"]["dialogs"].IsMap());
  EXPECT_TRUE(doc["components"]["schemas"]["PresenceSubscription"]["properties"]["watcher"].IsMap());
}
