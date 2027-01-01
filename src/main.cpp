//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <boost/asio.hpp>
#include <boost/asio/signal_set.hpp>
#include <boost/asio/ssl.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>

#include "api/admin_api.h"
#include "api/auth_api.h"
#include "api/calls_api.h"
#include "api/cors_middleware.h"
#include "api/events_api.h"
#include "api/presence_api.h"
#include "api/provisioning_api.h"
#include "api/router.h"
#include "api/security_api.h"
#include "api/sessions.h"
#include "api/static_middleware.h"
#include "api/subscriber_auth.h"
#include "api/trunks_api.h"
#include "api/users_api.h"
#include "build_version.h"
#include "cli.h"
#include "cli_add_user.h"
#include "cli_check.h"
#include "cli_explain.h"
#include "cluster_ca.h"
#include "config.h"
#include "config_layers.h"
#include "config_schema.h"
#include "core.h"
#include "dannan/config/config.h"
#include "dannan/config/environment.h"
#include "dannan/contract/time_source.h"
#include "dannan/crypto/openssl/standard.h"
#include "datastores/datastore.h"
#include "datastores/datastore_drivers.h"
#include "dns/resolver.h"
#include "dns/sip_locator.h"
#include "events/event_system.h"
#include "events/event_system_drivers.h"
#include "events/topics.h"
#include "focus.h"
#include "global_io_context.h"
#include "loggers/logger_scoped.h"
#include "loggers/logger_stdio.h"
#include "media/media_engine.h"
#include "media/media_engine_drivers.h"
#include "plugins/module_loader.h"
#include "plugins/plugin.h"
#include "plugins/plugin_registry.h"
#include "policy/policy_drivers.h"
#include "push/push_service.h"
#include "push/push_service_drivers.h"
#include "rtp/rtp_relay.h"
#include "servers/peer_server.h"
#include "servers/tcp_server.h"
#include "servers/tls_server.h"
#include "servers/udp_server.h"
#include "servers/websocket_server.h"
#include "types/url.h"
#include "util.h"
#include "version.h"

using namespace athenasip;
using namespace athenasip::datastores;
using namespace athenasip::events;

// Blocks the main thread until a plugin's async connect answers. Only for startup: the
// Core strand never waits.
plugins::Status connect_and_wait(const std::function<void(plugins::Executor, plugins::StatusHandler)>& start) {
  std::promise<plugins::Status> promise;
  auto future = promise.get_future();

  start(athenasip::detail::get_global_io_context().get_executor(), [&promise](plugins::Status status) { promise.set_value(std::move(status)); });

  return future.get();
}

// Hands a plugin its own config section and the whole config.
bool configure_plugin(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<plugins::Plugin> plugin, std::shared_ptr<Config> config) {
  if (plugin->configure(config->plugin_root(plugin->kind(), plugin->name()), *config)) {
    return true;
  }

  logger->error("Configuration rejected by " + plugin->kind() + " driver " + plugin->describe());
  return false;
}

// Reads a password from the terminal with echo off, or from standard input when piped.
// Never from the command line, which other processes can read.
std::string read_password(const std::string& prompt, bool confirm) {
  const auto read_line = [](std::string& out) -> bool { return static_cast<bool>(std::getline(std::cin, out)); };

  if (!::isatty(STDIN_FILENO)) {
    std::string password;
    if (!read_line(password)) return {};

    return password;
  }

  const auto read_quietly = [&](const std::string& shown, std::string& out) -> bool {
    std::cout << shown << std::flush;

    termios original{};
    if (::tcgetattr(STDIN_FILENO, &original) != 0) return false;

    termios quiet = original;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);

    if (::tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet) != 0) return false;

    const auto read = read_line(out);

    ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &original);
    std::cout << "\n";

    return read;
  };

  std::string password;
  if (!read_quietly(prompt, password)) return {};

  if (confirm) {
    std::string again;
    if (!read_quietly("Again: ", again)) return {};

    if (again != password) {
      std::cerr << "athenasip: the two passwords are not the same\n";
      return {};
    }
  }

  return password;
}

void wait_for_signal(boost::asio::signal_set& signals, std::function<void(int)> onsignal) {
  signals.async_wait([&signals, onsignal = std::move(onsignal)](const boost::system::error_code& error, int signal_number) mutable {
    if (!error) {
      onsignal(signal_number);
      wait_for_signal(signals, std::move(onsignal));
    }
  });
}

int main(int argc, char* argv[]) {
  auto version = std::make_shared<Version>(ATHENA_VERSION_MAJOR, ATHENA_VERSION_MINOR, ATHENA_VERSION_PATCH);

  // The drivers' settings may be given on the command line, so the drivers register before it is read. The level is set
  // once the command line has said what this run is.
  auto logger = std::make_shared<loggers::LoggerStdIO>(LogLevel::WARN);
  register_builtin_datastores(logger);
  register_builtin_event_systems(logger);
  media::register_builtin_media_engines(logger);
  policy::register_builtin_policies(logger);
  push::register_builtin_push_services(logger);

  const dannan::config::ProcessEnvironment environment;
  const auto reader = config_reader(all_config_settings(), environment);
  const auto options = cli::parse(argc, argv, reader.settings);

  // Usage errors, --version and --help are answered before anything starts.
  if (!options.ok) {
    std::cerr << "athenasip: " << options.error << "\n\n" << cli::usage();
    return 2;
  }

  if (options.version) {
    std::cout << version->to_string() << "\n";
    return 0;
  }

  if (options.help) {
    std::cout << cli::usage();
    return 0;
  }

  // The cluster CA needs no configuration and starts nothing.
  if (options.ca_init || !options.ca_node.empty()) {
    auto dir = options.ca_dir;
    if (dir.empty()) {
      const char* home = std::getenv("HOME");
      dir = std::string(home != nullptr ? home : ".") + "/.athenasip/ca";
    }

    const auto made = options.ca_init ? ca::init(dir) : ca::issue_node(dir, options.ca_node, options.sans, options.replace);
    if (!made.ok) {
      std::cerr << "athenasip: " << made.error << "\n";
      return 1;
    }

    std::cout << "Certificate: " << made.certificate << "\nKey:         " << made.key << "\n";
    return 0;
  }

  // An administrative command logs at WARN so its answer is the whole output. A node logs
  // at DEBUG until the configuration sets the level.
  const auto administering = !options.add_user.empty() || !options.reset_password.empty() || options.print_config || options.check || options.list_plugins ||
                             !options.print_schema.empty() || !options.explain.empty() || options.check_trunks;

  if (!administering) logger->set_level(LogLevel::DEBUG);

  if (!administering) {
    auto title = " AthenaSIP v" + version->to_string() + " ";
    auto lines = std::string(title.size(), '-');
    logger->raw(lines);
    logger->raw(title);
    logger->raw(lines);
  }

  // The settings are the server's and the drivers' built in, whatever the file says, so no
  // file is read.
  if (!options.print_schema.empty()) {
    const auto settings = all_config_settings();
    std::cout << (options.print_schema == "markdown" ? config_reference_markdown(settings) : config_schema_json(settings));
    return 0;
  }

  auto config = std::make_shared<Config>(logger);

  // Configuration search order: --config, ATHENASIP_CONFIG, /etc/athenasip/config.yaml,
  // ~/.athenasip/config.yaml. One that is named must exist; with none of the others, the settings may all come from the
  // environment and the command line.
  const auto config_path = [&]() -> std::filesystem::path {
    if (!options.config.empty()) return Util::expand_path(options.config);

    if (const auto named = environment.get("ATHENASIP_CONFIG"); named && !named->empty()) return Util::expand_path(*named);

    std::error_code ec;
    for (const auto& path : {std::filesystem::path("/etc/athenasip/config.yaml"), Util::expand_path("~/.athenasip/config.yaml")}) {
      if (std::filesystem::exists(path, ec)) return path;
    }
    return {};
  }();

  const auto config_source = config_path.empty() ? std::string("no file (none in /etc/athenasip or ~/.athenasip)") : config_path.string();
  logger->info("Configuration: " + config_source);

  LayeredConfig layers;
  try {
    layers = read_config_layers(reader, config_path.string(), options.settings);
    if (!layers.secrets_path.empty()) logger->info("Configuration: " + layers.secrets_path);
    for (const auto& override_given : layers.overrides) logger->info("Configuration: " + override_given);

    if (!config->load(layers.document)) {
      logger->error("Cannot load configuration: " + config_source);
      return -1;
    }
  } catch (const std::exception& error) {
    logger->error("Cannot load configuration: " + std::string(error.what()));
    return -1;
  }

  // Apply log.format and log.level. An administrative command keeps its quieter level.
  logger->set_format(config->log_format);
  if (!administering) logger->set_level(config->log_level);

  // Plugin modules register beside the drivers built in, before anything is constructed.
  const auto described = all_config_settings();
  const auto modules = plugins::load_modules(logger, config->plugins_path);

  // The file was checked before the modules' drivers described their sections, so those are checked now.
  const auto settings = all_config_settings();
  for (const auto& setting : settings) {
    if (setting.type != plugins::Setting::Type::Section) continue;
    if (std::any_of(described.begin(), described.end(), [&setting](const plugins::Setting& known) { return known.key == setting.key; })) continue;
    for (const auto& unknown : unknown_config_keys_in(config->root(), setting.key, settings)) logger->warn(unknown);
  }

  // --print-config needs only the loaded file and the modules' descriptions of their settings, so a module's secrets
  // are masked too: no driver is constructed, so it works when the datastore is unreachable.
  if (options.print_config) {
    std::cout << "# AthenaSIP " << version->to_string() << " effective configuration\n";
    std::cout << "# from " << config_source << ", with defaults resolved\n";
    if (!layers.secrets_path.empty()) std::cout << "# and " << layers.secrets_path << "\n";
    for (const auto& override_given : layers.overrides) std::cout << "# " << override_given << "\n";
    std::cout << "#\n";
    std::cout << "# What this node would run on.\n";
    if (options.show_secrets) {
      std::cout << config->effective_yaml() << "\n";
    } else {
      std::cout << "# Credentials are masked as ***, so this does not load as it stands: --show-secrets prints them.\n";
      std::cout << masked_config_yaml(config->effective_yaml(), settings) << "\n";
    }
    return 0;
  }

  if (options.list_plugins) {
    for (const auto& module : modules) {
      std::cout << (module.loaded ? "loaded   " : "refused  ") << module.path << (module.name.empty() ? "" : " (" + module.name + ")") << ": " << module.detail
                << "\n";
    }
    if (modules.empty()) std::cout << "No plugin modules" << (config->plugins_path.empty() ? " (plugins.path is not set)" : "") << "\n";

    std::cout << "\nDrivers:\n";
    for (const auto& registration : plugins::PluginRegistry::instance().list()) std::cout << "  " << registration.kind << " " << registration.scheme << "://\n";
    return 0;
  }

  // What the inter-node listener and connector run on. Made here, before the Core and the servers it is handed to, so it
  // outlives them.
  const dannan::contract::SteadyTimeSource peer_time;
  const dannan::crypto::openssl::StandardSuite peer_suite;
  const servers::PeerTransport peer_transport{&peer_time, peer_suite.suite().tls};
  // The Core's end closes its flows to peers on the global io_context's thread, which reads that clock.
  const athenasip::detail::IoThreadStop io_stopped(athenasip::detail::global_io_thread());

  // --check tries each thing the node needs, with drivers of its own, and exits.
  if (options.check) {
    auto lines = cli::check(logger, config, connect_and_wait, peer_transport);

    // The configuration loaded, or this would not be reached.
    lines.insert(lines.begin(), cli::CheckLine{true, "configuration", config_source});
    std::cout << cli::report(lines);
    return cli::passed(lines) ? 0 : 1;
  }

  // --check-trunks: the trunks from the datastore, each located and sent an OPTIONS. Traffic to the carriers, so
  // not part of --check.
  if (options.check_trunks) {
    auto store = Datastore::create_driver(logger, config->db_url);
    if (!store || !configure_plugin(logger, store, config)) {
      std::cerr << "athenasip: no datastore driver for " << cli::redacted(config->db_url) << "\n";
      return 1;
    }
    const auto connected =
        connect_and_wait([&store](plugins::Executor on, plugins::StatusHandler handler) { store->connect(std::move(on), std::move(handler)); });
    if (!connected.ok) {
      std::cerr << "athenasip: cannot reach the datastore - " << connected.error << "\n";
      return 1;
    }

    auto locator = std::make_shared<dns::SipLocator>(std::make_shared<dns::UdpResolver>(logger, dns::UdpResolver::servers_from("/etc/resolv.conf")));
    const auto lines = cli::check_trunks(store, locator, cli::options_probe);
    store->close();
    std::cout << (lines.empty() ? std::string("No trunks\n") : cli::report(lines));
    return cli::passed(lines) ? 0 : 1;
  }

  auto datastore = Datastore::create_driver(logger, config->db_url);
  if (!datastore) {
    logger->error("Unknown datastore scheme: " + cli::redacted(config->db_url));
  }

  auto events = EventSystem::create_driver(logger, config->events_url);
  if (!events) {
    logger->error("Unknown event scheme: " + cli::redacted(config->events_url));
  }

  if (!events || !datastore) {
    if (datastore) datastore->close();
    if (events) events->close();
    return -2;
  }

  logger->info("Datastore Driver: " + datastore->describe());
  logger->info("Events Driver: " + events->describe());

  // Configure before connect. A driver rejects a configuration it cannot work with.
  if (!configure_plugin(logger, datastore, config) || !configure_plugin(logger, events, config)) {
    datastore->close();
    events->close();
    return -2;
  }

  const auto datastore_connected =
      connect_and_wait([&datastore](plugins::Executor on, plugins::StatusHandler handler) { datastore->connect(std::move(on), std::move(handler)); });

  if (!datastore_connected.ok) {
    logger->error("Datastore Connection Failed: " + cli::redacted(config->db_url) + " - " + datastore_connected.error);
    return -3;
  }

  // docs/design/presence.md: a datastore built before presence keeps working, with presence off.
  if (config->presence_enable && !datastore->supports_presence()) {
    logger->warn(datastore->describe() + " cannot hold presence: SUBSCRIBE and PUBLISH are proxied to the devices. Set presence.enable: false to say so.");
  }

  // --explain needs the datastore and the policy, and a Core to lend the policy what it decides with; it starts no
  // listener and joins no bus.
  if (!options.explain.empty()) {
    const auto source = cli::parse_explain_source(options.explain_from.empty() ? "udp:192.0.2.1:5060" : options.explain_from);
    std::ifstream file(Util::expand_path(options.explain));
    std::stringstream request;
    request << file.rdbuf();
    if (!source || !file) {
      std::cerr << "athenasip: " << (!source ? "--from is an address, as udp:203.0.113.5:5060" : "cannot read " + options.explain) << "\n";
      datastore->close();
      return 2;
    }

    auto policy = policy::Policy::create_driver(logger, config->policy_url);
    auto quiet = EventSystem::create_driver(logger, "local://");
    if (!policy || !configure_plugin(logger, policy, config) || !quiet) {
      std::cerr << "athenasip: the policy " << config->policy_url << " did not start\n";
      datastore->close();
      return 1;
    }

    auto core = std::make_shared<Core>(logger, config, datastore, quiet);
    core->policy_register(policy);
    for (const auto& transport : config->advertised_transports()) core->local_address_add(transport.address + ":" + std::to_string(transport.port));

    const auto explained = cli::explain(logger, core, request.str(), *source);
    std::cout << explained.text;
    datastore->close();
    return explained.ok ? 0 : 1;
  }

  // --reset-password and --add-user need only the datastore, then exit. They connect no
  // bus and start no listener, so they are safe to run beside a serving node.
  //
  // With memory:// the datastore dies with the process, so --add-user creates the user and
  // carries on to start the node.
  const bool keeps_nothing = Util::to_lower(types::URL(config->db_url).scheme) == "memory";

  if (!options.reset_password.empty()) {
    const auto password = read_password("New password for " + options.reset_password + ": ", ::isatty(STDIN_FILENO));

    if (password.empty()) {
      std::cerr << "athenasip: no password given, so nothing was changed\n";
      datastore->close();
      return 2;
    }

    const auto result = cli::reset_password(datastore, athenasip::detail::get_global_io_context().get_executor(), options.reset_password, password);
    datastore->close();

    if (!result.ok()) {
      std::cerr << "athenasip: " << result.message << "\n";
      return result.outcome == cli::ResetPasswordResult::Outcome::missing ? 3 : 1;
    }

    std::cout << "New password set for " << result.message << ", and every session it held ended\n";
    return 0;
  }

  if (!options.add_user.empty()) {
    const auto password = read_password("Password for " + options.add_user + ": ", ::isatty(STDIN_FILENO));

    if (password.empty()) {
      std::cerr << "athenasip: no password given, so no user was created\n";
      datastore->close();
      return 2;
    }

    const auto result =
        cli::add_user(datastore, athenasip::detail::get_global_io_context().get_executor(), options.add_user, options.display_name, options.roles, password);

    if (!result.ok()) {
      datastore->close();
      std::cerr << "athenasip: " << result.message << "\n";
      return result.outcome == cli::AddUserResult::Outcome::taken ? 3 : 1;
    }

    const auto roles = options.roles.empty() ? cli::default_roles() : options.roles;

    std::cout << "Created " << result.message << " holding";
    for (const auto& role : roles) std::cout << " " << role;
    std::cout << "\n";

    if (!keeps_nothing) {
      datastore->close();
      return 0;
    }

    std::cout << "memory:// keeps nothing once this process exits, so this node now starts with that user\n" << std::flush;
    logger->set_level(config->log_level);
  }

  // The last-will status, which the broker publishes if this node vanishes. A broker takes
  // a will only at connect, so it is set first.
  events->will_set(events::topics::node_status(config->sip_node_id),
                   Core::node_status_json("down", config->sip_node_id, version->to_string(), datastore->describe(), 0, config->events_status_interval));

  const auto events_connected =
      connect_and_wait([&events](plugins::Executor on, plugins::StatusHandler handler) { events->connect(std::move(on), std::move(handler)); });

  if (!events_connected.ok) {
    datastore->close();
    logger->error("Event System Connection Failed: " + cli::redacted(config->events_url) + " - " + events_connected.error);
    return -3;
  }

  auto media_engine = media::MediaEngine::create_driver(logger, config->media_url);
  if (!media_engine) {
    logger->error("Unknown media scheme: " + cli::redacted(config->media_url));
    datastore->close();
    events->close();
    return -2;
  }

  logger->info("Media Driver: " + media_engine->describe());

  if (!configure_plugin(logger, media_engine, config)) {
    datastore->close();
    events->close();
    return -2;
  }

  const auto media_connected =
      connect_and_wait([&media_engine](plugins::Executor on, plugins::StatusHandler handler) { media_engine->connect(std::move(on), std::move(handler)); });

  if (!media_connected.ok) {
    logger->error("Media Engine Connection Failed: " + cli::redacted(config->media_url) + " - " + media_connected.error);
    datastore->close();
    events->close();
    return -3;
  }

  // RFC 8599 push services. With none, a REGISTER asking for push is answered 555.
  std::vector<std::shared_ptr<push::PushService>> push_services;
  for (const auto& url : config->push_urls) {
    auto service = push::PushService::create_driver(logger, url);
    const bool ready =
        service && configure_plugin(logger, service, config) &&
        connect_and_wait([&service](plugins::Executor on, plugins::StatusHandler handler) { service->connect(std::move(on), std::move(handler)); }).ok;

    if (!ready) {
      logger->error(service ? "Push service " + url + " did not start" : "Unknown push scheme: " + url);
      for (const auto& started : push_services) started->close();
      media_engine->close();
      datastore->close();
      events->close();
      return -2;
    }

    logger->info("Push Driver: " + service->describe());
    push_services.push_back(service);
  }

  auto policy = policy::Policy::create_driver(logger, config->policy_url);
  if (!policy || !configure_plugin(logger, policy, config)) {
    logger->error(policy ? "Policy " + config->policy_url + " did not start" : "Unknown policy scheme: " + config->policy_url);
    for (const auto& started : push_services) started->close();
    media_engine->close();
    datastore->close();
    events->close();
    return -2;
  }

  logger->info("Policy Driver: " + policy->describe());

  auto core = std::make_shared<Core>(logger, config, datastore, events);
  core->media_register(media_engine);
  for (const auto& service : push_services) core->push_register(service);
  core->policy_register(policy);

  // The node's own conference focus (docs/design/conferencing.md, "The node is the focus"), for the rooms realms
  // serve. It reaches the node only through these two functions.
  Focus::Settings focus_settings;
  focus_settings.node_id = config->sip_node_id;
  focus_settings.timers = transactions::Timers::from_config(*config);
  if (!config->public_address().empty()) focus_settings.via_host = config->public_address();

  std::weak_ptr<Core> focus_core = core;
  auto focus = std::make_shared<Focus>(
      logger, core->strand(), datastore, media_engine, core->timer_source(), []() { return std::time(nullptr); }, focus_settings,
      [focus_core](std::shared_ptr<SIPMessage> request, transactions::TransactionBase::SendFn on_final) {
        if (auto node = focus_core.lock()) node->local_request(std::move(request), std::move(on_final));
      },
      [focus_core](const Channel& facing, bool secure) -> std::shared_ptr<headers::SIPIdentityHeader> {
        auto node = focus_core.lock();
        return node ? node->route_to_this_node(facing, secure) : nullptr;
      });
  core->focus_register(focus);

  // The HTTP listener: admin API and static files.
  std::shared_ptr<api::Router> api_router;
  std::shared_ptr<api::ProvisioningAPI> provisioning;

  if (config->http_api_enable || config->http_files_enable) {
    auto adminAPI = std::make_shared<api::AdminAPI>(logger, config->http_address, config->http_port);

    // Review finding 28: plain HTTP beyond this host carries administrators' passwords and session tokens in clear.
    if (config->http_api_enable) {
      boost::system::error_code bad;
      const auto bound = boost::asio::ip::make_address(config->http_address, bad);
      if (bad || !bound.is_loopback()) {
        logger->warn("The admin API is plain HTTP on " + config->http_address + ":" + std::to_string(config->http_port) +
                     ": passwords and session tokens cross the network in clear. Bind http.address to 127.0.0.1 and use http.tls for "
                     "anything else.");
      }
    }

    // HTTPS that was asked for and cannot start stops the node.
    if (config->http_tls_enable && !adminAPI->tls_enable(config->http_tls_address, config->http_tls_port, config->http_tls_cert(), config->http_tls_key())) {
      logger->error("Could not start the HTTPS listener on " + config->http_tls_address + ":" + std::to_string(config->http_tls_port));
      return 1;
    }

    // First, so that every answer after it carries the headers.
    if (!config->http_allowed_origins.empty()) adminAPI->middlewares.push_back(api::CorsMiddleware::add(config->http_allowed_origins));

    if (config->http_api_enable) {
      // The API talks to the datastore on its own executor, never the Core strand, so an
      // admin request cannot hold up a call.
      auto bearer = std::make_shared<api::BearerAuth>();

      const auto limit = [](const Config::RateLimit& from) { return api::RateLimiter::Policy{from.burst, from.per_minute}; };

      api::RateLimits limits;
      limits.open = limit(config->http_api_limit_open);
      limits.login_source = limit(config->http_api_limit_login_source);
      limits.login_user = limit(config->http_api_limit_login_user);
      limits.session = limit(config->http_api_limit_session);

      api_router = std::make_shared<api::Router>(bearer, std::make_shared<api::Throttle>(limits));
      provisioning = std::make_shared<api::ProvisioningAPI>(logger, datastore, adminAPI->executor(), config, version->to_string());
      provisioning->register_routes(*api_router);

      // /api/v1/subscriber/{realm}/...: a subscriber's own routes, signed with its SIP credentials (RFC 7616).
      api_router->subscriber_auth_register(std::make_shared<api::SubscriberAuth>(logger, datastore, adminAPI->executor()));
      provisioning->nodes_register(core->nodes(), std::chrono::seconds(config->events_status_interval));
      provisioning->push_register(push_services);

      // Admin logins. Users live in the datastore; with a driver that cannot hold them a
      // login fails as unavailable, not as a wrong password.
      auto sessions = std::make_shared<api::Sessions>(
          logger, datastore, adminAPI->executor(),
          api::Sessions::Lifetimes{static_cast<std::time_t>(config->http_api_session_lifetime), static_cast<std::time_t>(config->http_api_session_idle)});

      // The router resolves session tokens through this, so routes are guarded by role.
      bearer->sessions_register(sessions);

      auto auth = std::make_shared<api::AuthAPI>(logger, sessions);
      auth->register_routes(*api_router);

      auto users = std::make_shared<api::UsersAPI>(logger, datastore, adminAPI->executor(), sessions);
      users->register_routes(*api_router);

      auto trunks = std::make_shared<api::TrunksAPI>(logger, datastore, adminAPI->executor());
      trunks->events_register(events);
      trunks->register_routes(*api_router);

      // Live calls, the media engine and /metrics, read from Core on its strand.
      auto calls = std::make_shared<api::CallsAPI>(logger, core, adminAPI->executor());
      calls->register_routes(*api_router);

      // Who watches whom, and each subscriber's presence, read through the notifier on the Core strand.
      auto presence_api = std::make_shared<api::PresenceAPI>(logger, core, adminAPI->executor());
      presence_api->register_routes(*api_router);

      // The bans and closed AORs that guessing over SIP put in force, and a lift (docs/authentication.md, Guessing).
      auto security_api = std::make_shared<api::SecurityAPI>(logger, core, adminAPI->executor());
      security_api->register_routes(*api_router);

      // The event bus as Server-Sent Events, on a response the listener holds open.
      auto events_api = std::make_shared<api::EventsAPI>(logger, events, adminAPI->executor());
      events_api->register_routes(*api_router);
      adminAPI->streams_register(api_router->streams());

      adminAPI->middlewares.push_back(api_router->middleware("/api/"));
      adminAPI->middlewares.push_back(api_router->middleware("/metrics"));
    }

    if (config->http_files_enable) {
      StaticOptions so;

      // Without SPA mode an unknown path is a 404.
      if (!config->http_files_spa) so.fallback.clear();

      logger->info("Serving files from " + config->http_files_path + (config->http_files_spa ? " (SPA mode)" : ""));

      adminAPI->middlewares.push_back(api::StaticMiddleware::add(config->http_files_path, so));
    }

    adminAPI->middlewares.push_back(api::AdminAPI::send_404_end());
    core->admin_register(adminAPI);
    if (!core->admin_start()) {
      logger->error("Could not start the HTTP listener on " + config->http_address + ":" + std::to_string(config->http_port));
      datastore->close();
      return 1;
    }
  }

  // SIP listeners.
  if (config->tls_enable) {
    auto tlsServer = std::make_shared<servers::TLSServer>(logger, core, config->tls_address, config->tls_port);
    if (!tlsServer->set_certificates(config->tls_cert_pem_filename, config->tls_key_pem_filename)) {
      logger->error("Cannot load TLS certificates");
      datastore->close();
      return -4;
    }
    core->server_register(tlsServer);
  }

  // The inter-node listener (peers.listen): Dannan's, mutual TLS, admitting only certificates the cluster CA signed.
  // The same certificates secure the flows this node opens to its peers, over Dannan's connector.
  if (config->peers_enable) {
    auto peerServer = std::make_shared<servers::PeerServer>(logger, core, config->peers_address, config->peers_port, peer_transport);
    if (!peerServer->open(config->peers_ca, config->peers_certificate, config->peers_key) ||
        !core->cluster_tls_set(config->peers_ca, config->peers_certificate, config->peers_key, peer_transport)) {
      logger->error("Cannot start the inter-node listener (peers)");
      datastore->close();
      return -4;
    }
    core->server_register(peerServer);
  }

  if (config->tcp_enable) {
    auto tcpServer = std::make_shared<servers::TCPServer>(logger, core, config->tcp_address, config->tcp_port);
    core->server_register(tcpServer);
  }

  if (config->udp_enable) {
    auto udpServer = std::make_shared<servers::UDPServer>(logger, core, config->udp_address, config->udp_port);
    core->server_register(udpServer);
  }

  if (config->websocket_enable) {
    auto websocketServer = std::make_shared<servers::WebsocketServer>(logger, core, config->websocket_address, config->websocket_port);

    // Never fall back to ws:// when wss was asked for.
    if (config->websocket_tls && !websocketServer->set_certificates(config->websocket_cert(), config->websocket_key())) {
      logger->error("Cannot load WebSocket TLS certificates");
      datastore->close();
      return -4;
    }

    core->server_register(websocketServer);

    // websocket.secure_port: a wss listener beside the plain one.
    if (!config->websocket_tls && config->websocket_secure_port != 0) {
      auto secureServer = std::make_shared<servers::WebsocketServer>(logger, core, config->websocket_address, config->websocket_secure_port);

      if (!secureServer->set_certificates(config->websocket_cert(), config->websocket_key())) {
        logger->error("Cannot load the certificates for 'websocket.secure_port': set them in the websocket section or the tls section");
        datastore->close();
        return -4;
      }

      core->server_register(secureServer);
    }
  }

  core->server_start_all();

  // Publish this node's status, retained, on events.status_interval.
  core->version_set(version->to_string());
  core->node_status_start();

  // Expire idle UDP flows.
  core->flow_sweep_start();

  // Ask the stun: servers in http.api.ice_servers where this node is, for --check and the node status.
  core->post([core]() { core->address_discovery()->start(); });

  // Register to the trunks that ask for it, now the listeners are up to take the calls that follow.
  core->post([core]() { core->trunk_registrar()->start(); });

  // SIGINT and SIGTERM (what systemctl stop sends) shut the node down cleanly. SIGHUP (systemctl reload) has the
  // policy read its rules again.
  boost::asio::io_context signal_wait_context;
  boost::asio::signal_set signals(signal_wait_context, SIGINT, SIGTERM, SIGHUP);
  wait_for_signal(signals, [&](int signal_number) {
    switch (signal_number) {
      case SIGHUP:
        logger->info("Received SIGHUP - reloading the policy");
        core->call_on_strand([&core]() { core->policy_reload(); });
        break;

      case SIGINT:
      case SIGTERM:
        logger->info(std::string("Received ") + (signal_number == SIGTERM ? "SIGTERM" : "SIGINT") + " - shutting down");

        // Strand-confined state, reached from the main thread.
        core->call_on_strand([&core]() {
          core->transaction_end_all();
          core->channel_close_all();
        });

        core->server_stop_all();
        core->admin_stop();

        // Replaces the retained status with "stopped".
        core->node_status_stop();

        core->call_on_strand([core]() { core->address_discovery()->stop(); });
        core->call_on_strand([focus]() { focus->stop(); });
        media_engine->close();
        for (const auto& service : push_services) service->close();
        datastore->close();
        events->close();

        signal_wait_context.stop();
        return;

      default:
        logger->error("Received Unknown Signal " + std::to_string(signal_number));
        break;
    }
  });

  signal_wait_context.run();
}
