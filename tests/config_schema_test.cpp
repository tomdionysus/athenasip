//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "config_schema.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <boost/json.hpp>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <string>

#include "config.h"
#include "datastores/datastore_drivers.h"
#include "events/event_system_drivers.h"
#include "media/media_engine_drivers.h"
#include "mocks/logger_mock.h"
#include "plugins/plugin_registry.h"
#include "policy/policy_drivers.h"
#include "push/push_service_drivers.h"

using namespace athenasip;
using plugins::Setting;

namespace {

struct Loaded {
  std::shared_ptr<MockLogger> logger = std::make_shared<MockLogger>();
  std::shared_ptr<Config> config = std::make_shared<Config>(logger);
  bool ok = false;

  explicit Loaded(const std::string& yaml) {
    static int counter = 0;
    const auto path =
        std::filesystem::temp_directory_path() / ("athenasip-schema-test-" + std::to_string(::getpid()) + "-" + std::to_string(++counter) + ".yaml");
    {
      std::ofstream out(path);
      out << yaml;
    }
    ok = config->load_from_yaml(path.string());
    std::filesystem::remove(path);
  }

  std::string warnings() const {
    std::string all;
    for (const auto& line : logger->lines(loggers::LogLevel::WARN)) all += line + "\n";
    return all;
  }
};

YAML::Node at(const YAML::Node& root, const std::string& key) {
  YAML::Node node = YAML::Clone(root);
  std::stringstream path(key);
  for (std::string part; std::getline(path, part, '.');) {
    if (!node.IsMap() || !node[part]) return YAML::Node(YAML::NodeType::Undefined);
    node = node[part];
  }
  return node;
}

void put(YAML::Node& root, const std::string& key, const YAML::Node& value) {
  std::vector<std::string> parts;
  std::stringstream path(key);
  for (std::string part; std::getline(path, part, '.');) parts.push_back(part);

  std::vector<YAML::Node> chain{root};
  for (std::size_t i = 0; i + 1 < parts.size(); ++i) chain.push_back(chain.back()[parts[i]]);
  chain.back()[parts.back()] = value;
}

// A value for the setting that is valid and is not its default. Lists get a prefix, which is what sip.localnet
// needs and the others take as it comes, but for the origins, which are checked.
YAML::Node sample(const Setting& setting) {
  switch (setting.type) {
    case Setting::Type::Boolean:
      return YAML::Node(setting.fallback != "true");
    case Setting::Type::Integer: {
      if (setting.fallback.empty()) return YAML::Node(setting.minimum.value_or(0) + 7);

      const auto fallback = std::stoll(setting.fallback);
      if (setting.or_zero && fallback == 0) return YAML::Node(*setting.minimum);
      if (setting.maximum && fallback + 1 > *setting.maximum) return YAML::Node(fallback - 1);
      return YAML::Node(fallback + 1);
    }
    case Setting::Type::Choice:
      for (const auto& value : setting.choices) {
        // Another name for debug, and printed as debug: ConfigLayersTest.LogLevelAllIsTheStacksNameForEverything.
        if (setting.key == "log.level" && value == "all") continue;
        if (value != setting.fallback) return YAML::Node(value);
      }
      return YAML::Node(setting.fallback);
    case Setting::Type::List: {
      YAML::Node values(YAML::NodeType::Sequence);
      values.push_back(setting.key == "http.allowed_origins" ? "https://console.example.com" : "10.9.8.0/24");
      return values;
    }
    default:
      return YAML::Node("sample-" + setting.key);
  }
}

// cluster: holds the keys moved to peers: on 2026-11-30. They are read where there is no peers: section, and never
// printed, so they do not round-trip; ConfigTest.TheOldClusterKeysAreReadWithAWarning covers them.
bool moved(const Setting& setting) { return setting.key == "cluster" || setting.key.rfind("cluster.", 0) == 0; }

bool same(const Setting& setting, const YAML::Node& expected, const YAML::Node& actual) {
  if (!actual) return false;
  switch (setting.type) {
    case Setting::Type::Boolean:
      return expected.as<bool>() == actual.as<bool>();
    case Setting::Type::Integer:
      return expected.as<std::int64_t>() == actual.as<std::int64_t>();
    case Setting::Type::List:
      return expected.as<std::vector<std::string>>() == actual.as<std::vector<std::string>>();
    default:
      return expected.as<std::string>() == actual.as<std::string>();
  }
}

void leaves(const YAML::Node& node, const std::string& prefix, std::vector<std::string>& out) {
  for (const auto& entry : node) {
    const auto key = prefix.empty() ? entry.first.as<std::string>() : prefix + "." + entry.first.as<std::string>();
    if (entry.second.IsMap()) {
      leaves(entry.second, key, out);
    } else {
      out.push_back(key);
    }
  }
}

// As main does before it reads the file.
void register_builtin_drivers() {
  auto logger = std::make_shared<MockLogger>();
  datastores::register_builtin_datastores(logger);
  events::register_builtin_event_systems(logger);
  media::register_builtin_media_engines(logger);
  push::register_builtin_push_services(logger);
  policy::register_builtin_policies(logger);
}

std::string read_file(const std::string& relative) {
  std::ifstream in(std::string(ATHENA_TEST_SOURCE_DIR) + "/" + relative);
  std::stringstream all;
  all << in.rdbuf();
  return all.str();
}

}  // namespace

// Each setting is read from where the schema says, and --print-config shows it there: a document that sets every
// one to something other than its default loads, and every value comes back.
TEST(ConfigSchemaTest, EverySettingIsReadWhereTheSchemaPutsIt) {
  YAML::Node document(YAML::NodeType::Map);
  for (const auto& setting : config_settings()) {
    if (setting.type != Setting::Type::Section && !moved(setting)) put(document, setting.key, sample(setting));
  }

  std::stringstream yaml;
  yaml << document;
  Loaded loaded(yaml.str());
  ASSERT_TRUE(loaded.ok) << loaded.logger->text() << yaml.str();
  EXPECT_EQ(loaded.warnings().find("is not a setting"), std::string::npos) << loaded.warnings();

  const auto effective = YAML::Load(loaded.config->effective_yaml());
  for (const auto& setting : config_settings()) {
    if (setting.type == Setting::Type::Section || moved(setting)) continue;
    EXPECT_TRUE(same(setting, sample(setting), at(effective, setting.key)))
        << setting.key << " set to " << sample(setting) << ", printed as " << at(effective, setting.key);
  }
}

// The defaults the schema states are the ones a node runs with. Every section is present, holding only what it
// must, so a listener's own defaults apply.
TEST(ConfigSchemaTest, TheDefaultsAreTheOnesTheNodeUses) {
  YAML::Node document(YAML::NodeType::Map);
  for (const auto& setting : config_settings()) {
    if (moved(setting)) continue;
    if (setting.type == Setting::Type::Section) {
      if (!at(document, setting.key)) put(document, setting.key, YAML::Node(YAML::NodeType::Map));
    } else if (setting.required) {
      put(document, setting.key, setting.fallback.empty() ? sample(setting) : YAML::Load(setting.fallback));
    }
  }

  // Each needs something it has no default for.
  put(document, "websocket.secure_port", YAML::Node(0));
  put(document, "tls.cert_pem_filename", YAML::Node("cert.pem"));
  put(document, "tls.key_pem_filename", YAML::Node("key.pem"));

  std::stringstream yaml;
  yaml << document;
  Loaded loaded(yaml.str());
  ASSERT_TRUE(loaded.ok) << loaded.logger->text() << yaml.str();

  const auto effective = YAML::Load(loaded.config->effective_yaml());
  for (const auto& setting : config_settings()) {
    if (setting.type == Setting::Type::Section || moved(setting) || setting.fallback.empty() || setting.required) continue;
    EXPECT_TRUE(same(setting, YAML::Load(setting.fallback), at(effective, setting.key)))
        << setting.key << " defaults to " << setting.fallback << " in the schema and " << at(effective, setting.key) << " in the node";
  }
}

// Nothing the node prints as its configuration is missing from the schema.
TEST(ConfigSchemaTest, EverythingTheNodePrintsIsDescribed) {
  Loaded loaded("sip:\n  node_id: test-node\n");
  ASSERT_TRUE(loaded.ok);

  std::vector<std::string> printed;
  leaves(YAML::Load(loaded.config->effective_yaml()), "", printed);
  ASSERT_FALSE(printed.empty());

  for (const auto& key : printed) {
    const auto described = std::any_of(config_settings().begin(), config_settings().end(), [&key](const Setting& setting) { return setting.key == key; });
    EXPECT_TRUE(described) << key;
  }
}

// A misspelt key leaves its default in place, so the node says so and names the key that was probably meant.
TEST(ConfigSchemaTest, AMisspeltKeyIsNamedWithTheOneMeant) {
  Loaded loaded("sip:\n  node_id: test-node\n  sesion_expires: 600\ntcp:\n  port: 5060\n  pubilc_port: 5080\n");
  ASSERT_TRUE(loaded.ok);

  const auto warnings = loaded.warnings();
  EXPECT_NE(warnings.find("'sip.sesion_expires' is not a setting"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("did you mean 'sip.session_expires'"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("did you mean 'tcp.public_port'"), std::string::npos) << warnings;
}

// A key in the wrong section is pointed at the one it belongs in.
TEST(ConfigSchemaTest, AKeyInTheWrongSectionIsPointedAtItsOwn) {
  Loaded loaded("sip:\n  node_id: test-node\n  media_anchor: false\nqualify_interval: 30\n");
  ASSERT_TRUE(loaded.ok);

  const auto warnings = loaded.warnings();
  EXPECT_NE(warnings.find("'sip.media_anchor' is not a setting, and is ignored - did you mean 'behaviour.media_anchor'?"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("did you mean 'behaviour.qualify_interval'"), std::string::npos) << warnings;
}

// A driver's own section belongs to the driver, and a plugin's keys are not the server's to know. A stray key
// beside the url is still the server's.
TEST(ConfigSchemaTest, ADriversOwnSectionIsLeftToTheDriver) {
  Loaded loaded(
      "sip:\n  node_id: test-node\n"
      "media:\n  url: \"rtpengine://127.0.0.1:2223\"\n  acme:\n    anything: 1\n  timeout_ms: 500\n");
  ASSERT_TRUE(loaded.ok);

  const auto warnings = loaded.warnings();
  EXPECT_EQ(warnings.find("media.acme"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("'media.timeout_ms' is not a setting"), std::string::npos) << warnings;
}

TEST(ConfigSchemaTest, TheShippedExampleHasNoUnknownKeys) {
  register_builtin_drivers();
  auto logger = std::make_shared<MockLogger>();
  Config config(logger);
  ASSERT_TRUE(config.load_from_yaml(std::string(ATHENA_TEST_SOURCE_DIR) + "/config/config.example.yaml"));

  for (const auto& line : logger->lines(loggers::LogLevel::WARN)) EXPECT_EQ(line.find("is not a setting"), std::string::npos) << line;
}

// The JSON Schema is one an editor can use: it parses, names its draft, requires sip.node_id, and refuses a key
// it does not know in a section that is not open.
TEST(ConfigSchemaTest, TheJsonSchemaDescribesTheFile) {
  const auto schema = boost::json::parse(config_schema_json(config_settings())).as_object();

  EXPECT_EQ(schema.at("$schema").as_string(), "https://json-schema.org/draft/2020-12/schema");
  EXPECT_EQ(schema.at("required").as_array().at(0).as_string(), "sip");

  const auto& sip = schema.at("properties").at("sip").as_object();
  EXPECT_EQ(sip.at("required").as_array().at(0).as_string(), "node_id");
  EXPECT_FALSE(sip.at("additionalProperties").as_bool());

  const auto& t1 = sip.at("properties").at("timers").at("properties").at("t1_rtt_ms").as_object();
  EXPECT_EQ(t1.at("type").as_string(), "integer");
  EXPECT_EQ(t1.at("default").as_int64(), 500);

  EXPECT_TRUE(schema.at("properties").at("media").at("additionalProperties").is_object());
}

// The reference and the schema in docs/ are what the server generates, so neither falls behind it. To refresh
// them: athenasip --print-schema > docs/configuration.schema.json, and --print-schema=markdown for the reference.
TEST(ConfigSchemaTest, TheDocumentedReferenceIsCurrent) {
  register_builtin_drivers();
  EXPECT_EQ(read_file("docs/configuration-reference.md"), config_reference_markdown(all_config_settings()));
  EXPECT_EQ(read_file("docs/configuration.schema.json"), config_schema_json(all_config_settings()));
}

// A driver that describes its section has its keys checked like the server's.
TEST(ConfigSchemaTest, AMisspeltKeyInADriversSectionIsNamed) {
  register_builtin_drivers();
  Loaded loaded(
      "sip:\n  node_id: test-node\n"
      "media:\n  url: \"rtpengine://127.0.0.1:2223\"\n  rtpengine:\n    timeout: 500\n    attempts: 3\n");
  ASSERT_TRUE(loaded.ok);

  const auto warnings = loaded.warnings();
  EXPECT_NE(warnings.find("'media.rtpengine.timeout' is not a setting, and is ignored - did you mean 'media.rtpengine.timeout_ms'?"), std::string::npos)
      << warnings;
  EXPECT_EQ(warnings.find("attempts"), std::string::npos) << warnings;
}

// A module registers after the file was read, so its section is checked on its own once it has: the same
// warning, for that section only.
TEST(ConfigSchemaTest, AMisspeltKeyInAModulesSectionIsNamed) {
  const auto root = YAML::Load("sip:\n  nodeid: x\npush:\n  sample:\n    regoin: eu\n");
  plugins::Settings settings = {plugins::define::section("push.sample", "A module's service."),
                                plugins::define::text("push.sample.region", "eu", "Where the pushes go.")};

  const auto warnings = unknown_config_keys_in(root, "push.sample", settings);

  ASSERT_EQ(warnings.size(), 1u);
  EXPECT_EQ(warnings[0], "'push.sample.regoin' is not a setting, and is ignored - did you mean 'push.sample.region'?");
}

// A module's section is optional like every other: a file without it, or without the section it sits in, has
// nothing in it to warn about.
TEST(ConfigSchemaTest, AModulesSectionTheFileLeavesOutHasNothingToWarnAbout) {
  plugins::Settings settings = {plugins::define::section("push.sample", "A module's service."),
                                plugins::define::text("push.sample.region", "eu", "Where the pushes go.")};

  EXPECT_TRUE(unknown_config_keys_in(YAML::Load("sip:\n  node_id: x\npush:\n  urls: []\n"), "push.sample", settings).empty());
  EXPECT_TRUE(unknown_config_keys_in(YAML::Load("sip:\n  node_id: x\n"), "push.sample", settings).empty());
  EXPECT_TRUE(unknown_config_keys_in(YAML::Load("sip:\n  node_id: x\npush:\n  sample: eu\n"), "push.sample", settings).empty());
}

// A driver's section is the one named after it (Plugin::name()), under its kind's: that is the section it is
// handed.
TEST(ConfigSchemaTest, EachDriversSectionIsNamedAfterIt) {
  register_builtin_drivers();
  auto logger = std::make_shared<MockLogger>();

  std::set<std::string> named;
  for (const auto& registration : plugins::PluginRegistry::instance().list()) {
    auto plugin = plugins::PluginRegistry::instance().create(logger, registration.kind, registration.scheme + "://127.0.0.1:2223");
    ASSERT_NE(plugin, nullptr) << registration.scheme;
    named.insert(registration.kind + "." + plugin->name());
  }

  std::size_t sections = 0;
  for (const auto& setting : plugins::PluginRegistry::instance().settings()) {
    if (setting.type != Setting::Type::Section || std::count(setting.key.begin(), setting.key.end(), '.') != 1) continue;
    EXPECT_TRUE(named.count(setting.key)) << setting.key << " is not named after a driver of its kind";
    ++sections;
  }

  // redis, mqtt, builtin, rtpengine, apns, fcm, webpush and lua.
  EXPECT_EQ(sections, 8u);
}

// What --print-config prints by default: no credential a setting is marked as holding, the server's own or a driver's,
// is shown, while every other value and an unset secret are, and the output is still YAML an operator can read.
TEST(ConfigSchemaTest, ThePrintedConfigurationMasksEverySecret) {
  register_builtin_drivers();
  Loaded loaded(
      "sip:\n  node_id: test-node\n"
      "datastore:\n  url: redis://:hunter2@127.0.0.1:6379/3\n"
      "events:\n  url: mqtt://broker:swordfish@10.0.0.5:1883\n  mqtt:\n    username: broker\n    password: tiger\n"
      "push:\n  urls: [\"webpush://user:opensesame@push.example.org\"]\n"
      "  webpush:\n    vapid_private_key: /etc/athenasip/vapid.pem\n    subject: mailto:ops@example.org\n"
      "http:\n  port: 8080\n  api:\n    turn_shared_secret: s3cret\n    turn_credential_ttl: 600\n");
  ASSERT_TRUE(loaded.ok) << loaded.warnings();

  const auto masked = masked_config_yaml(loaded.config->effective_yaml(), all_config_settings());

  for (const auto* secret : {"hunter2", "swordfish", "tiger", "opensesame", "vapid.pem", "s3cret"}) {
    EXPECT_EQ(masked.find(secret), std::string::npos) << secret << " is printed:\n" << masked;
  }

  const auto root = YAML::Load(masked);
  EXPECT_EQ(at(root, "http.api.turn_shared_secret").as<std::string>(), "***");
  EXPECT_EQ(at(root, "events.mqtt.password").as<std::string>(), "***");
  EXPECT_EQ(at(root, "push.webpush.vapid_private_key").as<std::string>(), "***");

  // A URL keeps everything but its password, so it still says where the node goes.
  EXPECT_EQ(at(root, "datastore.url").as<std::string>(), "redis://:***@127.0.0.1:6379/3");
  EXPECT_NE(at(root, "events.url").as<std::string>().find("broker:***@10.0.0.5"), std::string::npos) << masked;
  ASSERT_TRUE(at(root, "push.urls").IsSequence());
  EXPECT_NE(at(root, "push.urls")[0].as<std::string>().find("push.example.org"), std::string::npos) << masked;

  // What is not a secret is as it was.
  EXPECT_EQ(at(root, "events.mqtt.username").as<std::string>(), "broker");
  EXPECT_EQ(at(root, "push.webpush.subject").as<std::string>(), "mailto:ops@example.org");
  EXPECT_EQ(at(root, "http.api.turn_credential_ttl").as<int>(), 600);
  EXPECT_EQ(at(root, "sip.node_id").as<std::string>(), "test-node");
}

// An unset secret, and a URL with no password in it, are printed as they are: masking them would hide that nothing is
// there.
TEST(ConfigSchemaTest, ThePrintedConfigurationShowsWhatHoldsNoSecret) {
  Loaded loaded("sip:\n  node_id: test-node\nhttp:\n  port: 8080\n  api:\n    turn_credential_ttl: 600\n");
  ASSERT_TRUE(loaded.ok) << loaded.warnings();

  const auto root = YAML::Load(masked_config_yaml(loaded.config->effective_yaml(), config_settings()));
  EXPECT_EQ(at(root, "http.api.turn_shared_secret").as<std::string>(), "");
  EXPECT_EQ(at(root, "datastore.url").as<std::string>(), "memory://");
  EXPECT_EQ(at(root, "events.url").as<std::string>(), "local://");
}
