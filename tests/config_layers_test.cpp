//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "config_layers.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>

#include "cli.h"
#include "config.h"
#include "config_schema.h"
#include "datastores/datastore_drivers.h"
#include "events/event_system_drivers.h"
#include "media/media_engine_drivers.h"
#include "mocks/logger_mock.h"
#include "policy/policy_drivers.h"
#include "push/push_service_drivers.h"

using namespace athenasip;

namespace {

class FakeEnvironment final : public dannan::config::Environment {
 public:
  std::map<std::string, std::string> variables;

  std::optional<std::string> get(const std::string& name) const override {
    const auto found = variables.find(name);
    return found == variables.end() ? std::nullopt : std::optional<std::string>(found->second);
  }
};

class ConfigLayersTest : public ::testing::Test {
 protected:
  void SetUp() override {
    datastores::register_builtin_datastores(logger);
    events::register_builtin_event_systems(logger);
    media::register_builtin_media_engines(logger);
    policy::register_builtin_policies(logger);
    push::register_builtin_push_services(logger);

    const auto* test = ::testing::UnitTest::GetInstance()->current_test_info();
    dir = std::filesystem::temp_directory_path() / ("athenasip-layers-" + std::to_string(::getpid()) + "-" + test->name());
    std::filesystem::create_directories(dir);
  }

  void TearDown() override { std::filesystem::remove_all(dir); }

  std::string write(const std::string& name, const std::string& yaml) {
    std::ofstream(dir / name) << yaml;
    return (dir / name).string();
  }

  dannan::config::Reader reader() const { return config_reader(all_config_settings(), environment); }

  std::shared_ptr<Config> load(const LayeredConfig& layers) {
    auto config = std::make_shared<Config>(logger);
    return config->load(layers.document) ? config : nullptr;
  }

  const dannan::config::Setting* setting(const dannan::config::Reader& from, const std::string& key) const {
    for (const auto& known : from.settings) {
      if (known.key == key) return &known;
    }
    return nullptr;
  }

  std::shared_ptr<MockLogger> logger = std::make_shared<MockLogger>();
  FakeEnvironment environment;
  std::filesystem::path dir;
};

const char* const kFile = "sip:\n  node_id: from-file\n  localnet: [10.0.0.0/8]\nudp:\n  port: 5060\ndatastore:\n  url: memory://\nevents:\n  url: local://\n";

TEST_F(ConfigLayersTest, EachLayerOverridesTheOneBefore) {
  const auto path = write("config.yaml", kFile);
  EXPECT_EQ(load(read_config_layers(reader(), path, {}))->sip_node_id, "from-file");

  write("secrets.yaml", "sip:\n  node_id: from-secrets\n");
  EXPECT_EQ(load(read_config_layers(reader(), path, {}))->sip_node_id, "from-secrets");

  environment.variables["ATHENASIP_SIP_NODE_ID"] = "from-environment";
  EXPECT_EQ(load(read_config_layers(reader(), path, {}))->sip_node_id, "from-environment");

  EXPECT_EQ(load(read_config_layers(reader(), path, {"--sip-node-id", "from-flag"}))->sip_node_id, "from-flag");
}

TEST_F(ConfigLayersTest, SecretsMergeOverTheFileKeyByKey) {
  const auto path = write("config.yaml", std::string(kFile) + "http:\n  port: 8080\n  api:\n    session_idle: 60\n");
  write("secrets.yaml", "http:\n  api:\n    turn_shared_secret: hush\n");

  const auto layers = read_config_layers(reader(), path, {});
  const auto config = load(layers);
  ASSERT_TRUE(config);
  EXPECT_EQ(layers.secrets_path, (dir / "secrets.yaml").string());
  EXPECT_EQ(config->turn_shared_secret, "hush");
  EXPECT_EQ(config->http_api_session_idle, 60u);
  EXPECT_EQ(config->http_port, 8080);
}

TEST_F(ConfigLayersTest, ListsAndTogglesAreTakenFromVariablesAndFlags) {
  const auto path = write("config.yaml", kFile);
  environment.variables["ATHENASIP_SIP_LOCALNET"] = "192.168.0.0/16, 172.16.0.0/12";
  environment.variables["ATHENASIP_PRESENCE_ENABLE"] = "0";

  auto config = load(read_config_layers(reader(), path, {"--sip-log-messages"}));
  ASSERT_TRUE(config);
  EXPECT_EQ(config->sip_localnet, (std::vector<std::string>{"192.168.0.0/16", "172.16.0.0/12"}));
  EXPECT_FALSE(config->presence_enable);
  EXPECT_TRUE(config->sip_log_messages);

  config = load(read_config_layers(reader(), path, {"--sip-localnet=192.0.2.0/24", "--sip-localnet=198.51.100.0/24"}));
  ASSERT_TRUE(config);
  EXPECT_EQ(config->sip_localnet, (std::vector<std::string>{"192.0.2.0/24", "198.51.100.0/24"}));
}

TEST_F(ConfigLayersTest, ANodeRunsWithNoFileAtAll) {
  environment.variables = {
      {"ATHENASIP_SIP_NODE_ID", "node-a"}, {"ATHENASIP_UDP_PORT", "5070"}, {"ATHENASIP_DATASTORE_URL", "memory://"}, {"ATHENASIP_EVENTS_URL", "local://"}};

  const auto layers = read_config_layers(reader(), "", {});
  const auto config = load(layers);
  ASSERT_TRUE(config);
  EXPECT_TRUE(layers.path.empty());
  EXPECT_EQ(config->sip_node_id, "node-a");
  EXPECT_TRUE(config->udp_enable);
  EXPECT_EQ(config->udp_port, 5070);
}

TEST_F(ConfigLayersTest, ASectionLeftEmptyInTheFileTakesAnOverride) {
  const auto path = write("config.yaml", std::string(kFile) + "tcp:\n");
  const auto config = load(read_config_layers(reader(), path, {"--tcp-port", "5071"}));
  ASSERT_TRUE(config);
  EXPECT_EQ(config->tcp_port, 5071);
}

TEST_F(ConfigLayersTest, ADriversOwnSettingIsOverriddenAndReachesTheDriver) {
  const auto path = write("config.yaml", kFile);
  environment.variables["ATHENASIP_EVENTS_MQTT_PASSWORD"] = "hush";

  const auto config = load(read_config_layers(reader(), path, {}));
  ASSERT_TRUE(config);
  EXPECT_EQ(config->plugin_root("events", "mqtt")["password"].as<std::string>(), "hush");
}

TEST_F(ConfigLayersTest, BlocksAreReadWholeFromTheFile) {
  const auto path =
      write("config.yaml", std::string(kFile) + "plugins:\n  path: /opt/plugins\nhttp:\n  port: 8080\n  api:\n    ice_servers: [{url: 'stun:192.0.2.1'}]\n");
  const auto config = load(read_config_layers(reader(), path, {}));
  ASSERT_TRUE(config);
  EXPECT_EQ(config->plugins_path, (std::vector<std::string>{"/opt/plugins"}));
  ASSERT_EQ(config->ice_servers.size(), 1u);
  EXPECT_EQ(config->ice_servers[0].url, "stun:192.0.2.1");
}

TEST_F(ConfigLayersTest, AnOverrideIsNamedWithItsSourceAndNeverItsValue) {
  const auto path = write("config.yaml", kFile);
  environment.variables["ATHENASIP_HTTP_API_TURN_SHARED_SECRET"] = "hush";

  const auto layers = read_config_layers(reader(), path, {"--udp-port=5072"});
  EXPECT_EQ(layers.overrides, (std::vector<std::string>{"udp.port from --udp-port", "http.api.turn_shared_secret from ATHENASIP_HTTP_API_TURN_SHARED_SECRET"}));
}

TEST_F(ConfigLayersTest, ARefusalNamesTheSourceAndTheKey) {
  const auto path = write("config.yaml", kFile);
  environment.variables["ATHENASIP_UDP_ENABLE"] = "perhaps";
  try {
    read_config_layers(reader(), path, {});
    FAIL() << "taken";
  } catch (const dannan::config::ConfigError& error) {
    const std::string said = error.what();
    EXPECT_NE(said.find("ATHENASIP_UDP_ENABLE"), std::string::npos) << said;
    EXPECT_NE(said.find("udp.enable"), std::string::npos) << said;
  }

  EXPECT_THROW(read_config_layers(reader(), (dir / "absent.yaml").string(), {}), dannan::config::ConfigError);
}

// ps shows a command line to every process on the host.
TEST_F(ConfigLayersTest, ASecretHasAVariableAndNoFlag) {
  const auto taken = reader();
  for (const auto* key :
       {"http.api.turn_shared_secret", "datastore.url", "events.url", "events.mqtt.password", "push.urls", "push.webpush.vapid_private_key"}) {
    const auto* known = setting(taken, key);
    ASSERT_NE(known, nullptr) << key;
    EXPECT_TRUE(known->flag.empty()) << key;
    EXPECT_FALSE(known->variable.empty()) << key;
  }
}

TEST_F(ConfigLayersTest, MovedKeysGainNoFlagOrVariable) {
  const auto taken = reader();
  const auto* known = setting(taken, "cluster.key");
  ASSERT_NE(known, nullptr);
  EXPECT_TRUE(known->flag.empty());
  EXPECT_TRUE(known->variable.empty());
}

TEST_F(ConfigLayersTest, EveryFlagAndVariableIsItsOwn) {
  std::set<std::string> flags;
  std::set<std::string> variables{"ATHENASIP_CONFIG"};
  for (const auto& known : reader().settings) {
    if (!known.flag.empty()) {
      EXPECT_TRUE(flags.insert(known.flag).second) << known.flag;
      const char* alone[] = {"athenasip", known.flag.c_str()};
      EXPECT_EQ(cli::parse(2, const_cast<char**>(alone)).error, "unknown option: " + known.flag) << "already an option of the program's";
    }
    if (!known.variable.empty()) EXPECT_TRUE(variables.insert(known.variable).second) << known.variable;
  }
}

TEST_F(ConfigLayersTest, TheCommandLineKeepsSettingFlagsApartFromTheProgramsOwn) {
  const char* arguments[] = {"athenasip", "--udp-port", "5073", "--print-config", "--sip-log-messages", "--tcp-port=5074"};
  const auto options = cli::parse(6, const_cast<char**>(arguments), reader().settings);
  EXPECT_TRUE(options.ok) << options.error;
  EXPECT_TRUE(options.print_config);
  EXPECT_EQ(options.settings, (std::vector<std::string>{"--udp-port", "5073", "--sip-log-messages", "--tcp-port=5074"}));

  const char* missing[] = {"athenasip", "--udp-port"};
  EXPECT_FALSE(cli::parse(2, const_cast<char**>(missing), reader().settings).ok);

  const char* secret[] = {"athenasip", "--http-api-turn-shared-secret", "hush"};
  EXPECT_FALSE(cli::parse(3, const_cast<char**>(secret), reader().settings).ok);
}

TEST_F(ConfigLayersTest, LogLevelAllIsTheStacksNameForEverything) {
  const auto path = write("config.yaml", kFile);
  const auto config = load(read_config_layers(reader(), path, {"--log-level", "all"}));
  ASSERT_TRUE(config);
  EXPECT_EQ(config->log_level, loggers::LogLevel::DEBUG);
}

}  // namespace
