//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "dannan/config/config.h"

namespace athenasip::cli {

// The parsed command line.
struct Options {
  // Empty: search for one (see config_search_paths).
  std::string config;

  bool version = false;
  bool help = false;

  // Print the effective configuration, defaults included, and exit.
  bool print_config = false;

  // With print_config: print the settings that hold a credential as they are, not masked.
  bool show_secrets = false;

  // Print every setting, as a JSON Schema ("json") or the reference ("markdown"), and exit.
  std::string print_schema;

  // Try the datastore, event bus, media engine and cluster peers, report which answered,
  // and exit. Nothing is started.
  bool check = false;

  // Send each trunk an OPTIONS from a socket of its own, say which answered, and exit.
  bool check_trunks = false;

  // Load the plugin modules in plugins.path, say which loaded and why any did not, and the
  // drivers there are for each kind, and exit.
  bool list_plugins = false;

  // Put a request read from a file to the configured policy against the live store, say what it decided, and
  // exit. explain_from is where it is taken to have come from.
  std::string explain;
  std::string explain_from;

  // Create an administrator in the datastore and exit, without starting a listener. The way
  // back in when the API is unreachable or every admin password is lost.
  std::string add_user;

  // Give an existing user a new password and end its sessions.
  std::string reset_password;
  std::string display_name;
  std::vector<std::string> roles;

  // The cluster CA (see cluster_ca.h): make one, or issue a node its certificate. Neither
  // reads the configuration. ca_dir defaults to ~/.athenasip/ca.
  bool ca_init = false;
  std::string ca_node;
  std::string ca_dir;
  std::vector<std::string> sans;
  bool replace = false;

  // The flags that give a setting (--udp-port 5060), as they came, for the settings reader.
  std::vector<std::string> settings;

  // False stops the node before it starts. An unknown argument is an error, never ignored.
  bool ok = true;
  std::string error;
};

// `settings` are those that may be given as flags (config_reader).
inline Options parse(int argc, char* argv[], const std::vector<dannan::config::Setting>& settings = {}) {
  Options options;

  const auto setting_named = [&settings](const std::string& argument) {
    const auto name = argument.substr(0, argument.find('='));
    return std::find_if(settings.begin(), settings.end(), [&name](const auto& setting) { return !setting.flag.empty() && setting.flag == name; });
  };

  const auto needs_value = [&options](const std::string& name, const std::string& what) {
    options.ok = false;
    options.error = name + " needs " + what;
  };

  for (int i = 1; i < argc && options.ok; ++i) {
    const std::string argument = argv[i];

    // Accepts both --name value and --name=value.
    const auto takes = [&](const std::string& name, const std::string& what, std::string& out) -> bool {
      if (argument == name) {
        if (i + 1 >= argc) {
          needs_value(name, what);
          return true;
        }

        out = argv[++i];
        if (out.empty()) needs_value(name, what);
        return true;
      }

      const auto prefix = name + "=";
      if (argument.rfind(prefix, 0) == 0) {
        out = argument.substr(prefix.size());
        if (out.empty()) needs_value(name, what);
        return true;
      }

      return false;
    };

    std::string role;
    std::string san;

    if (argument == "--version" || argument == "-v") {
      options.version = true;
    } else if (argument == "--help" || argument == "-h") {
      options.help = true;
    } else if (argument == "--print-config") {
      options.print_config = true;
    } else if (argument == "--show-secrets") {
      options.show_secrets = true;
    } else if (argument == "--print-schema" || argument.rfind("--print-schema=", 0) == 0) {
      options.print_schema = argument == "--print-schema" ? "json" : argument.substr(15);
      if (options.print_schema != "json" && options.print_schema != "markdown") {
        options.ok = false;
        options.error = "--print-schema is json or markdown";
      }
    } else if (argument == "--check") {
      options.check = true;
    } else if (argument == "--check-trunks") {
      options.check_trunks = true;
    } else if (argument == "--list-plugins") {
      options.list_plugins = true;
    } else if (takes("--config", "a path", options.config) || takes("-c", "a path", options.config)) {
      // Handled; any error is already recorded.
    } else if (takes("--explain", "a file holding a SIP request", options.explain)) {
    } else if (takes("--from", "an address, as udp:203.0.113.5:5060", options.explain_from)) {
    } else if (takes("--reset-password", "a username", options.reset_password)) {
    } else if (takes("--add-user", "a username", options.add_user)) {
    } else if (takes("--display-name", "a name", options.display_name)) {
    } else if (takes("--role", "a role", role)) {
      if (!role.empty()) options.roles.push_back(role);
    } else if (argument == "--ca-init") {
      options.ca_init = true;
    } else if (takes("--ca-node", "a node id", options.ca_node)) {
    } else if (takes("--ca-dir", "a path", options.ca_dir)) {
    } else if (takes("--san", "an address or host name", san)) {
      if (!san.empty()) options.sans.push_back(san);
    } else if (argument == "--replace") {
      options.replace = true;
    } else if (const auto setting = setting_named(argument); setting != settings.end()) {
      options.settings.push_back(argument);
      // A toggle's flag alone means true.
      if (setting->kind != dannan::config::Setting::Kind::toggle && argument.find('=') == std::string::npos) {
        if (i + 1 >= argc) {
          needs_value(argument, "a value");
        } else {
          options.settings.push_back(argv[++i]);
        }
      }
    } else {
      options.ok = false;
      options.error = "unknown option: " + argument;
    }
  }

  if (options.ok && options.show_secrets && !options.print_config) {
    options.ok = false;
    options.error = "--show-secrets is only for --print-config";
  }

  return options;
}

inline std::string usage() {
  return "Usage: athenasip [options]\n"
         "\n"
         "  -c, --config PATH     the configuration to read\n"
         "  -v, --version         print the version and exit\n"
         "  -h, --help            print this and exit\n"
         "  --print-config        print the effective configuration and exit, with the\n"
         "                        file, the search path and the defaults all resolved,\n"
         "                        and every credential masked\n"
         "  --show-secrets        with --print-config, print the credentials as they are,\n"
         "                        so the output can be loaded as it stands\n"
         "  --print-schema[=FORMAT] print every setting, with its default and limits, as\n"
         "                        a JSON Schema for an editor (json, the default) or as\n"
         "                        the reference (markdown), and exit\n"
         "\n"
         "Administration, which starts no listeners and exits when it is done:\n"
         "\n"
         "  --check               try the datastore, the event bus, the media engine, the\n"
         "                        certificates and the cluster's other nodes, say which\n"
         "                        of them answered, and exit; nothing is started\n"
         "  --check-trunks        send each trunk an OPTIONS from a socket of its own, say\n"
         "                        which answered and how fast, and exit\n"
         "  --explain FILE        put the SIP request in FILE to the routing policy, against\n"
         "                        the datastore, say what it decided at each step, and\n"
         "                        exit; nothing is sent\n"
         "  --from ADDRESS        where that request came from: udp:203.0.113.5:5060, or\n"
         "                        tls:203.0.113.5; 192.0.2.1 over UDP when not given\n"
         "  --list-plugins        load the modules in plugins.path, say which loaded and\n"
         "                        why any did not, list every driver, and exit\n"
         "  --add-user NAME       create an administrator in the configured datastore and\n"
         "                        exit; with memory://, which keeps nothing once this\n"
         "                        process exits, create it and carry on as the node\n"
         "  --display-name NAME   what to call them, for the console\n"
         "  --reset-password NAME give a user a new password, end every session it held,\n"
         "                        and exit\n"
         "  --role ROLE           may be given more than once; without it the new user\n"
         "                        holds manage-admin-users, because a recovery user\n"
         "                        that cannot administer anybody is not a way back in\n"
         "\n"
         "  --ca-init             make the cluster's certificate authority\n"
         "  --ca-node ID          issue node ID its certificate, signed by that authority\n"
         "  --san NAME            an address or host name the node is reached by; may be\n"
         "                        given more than once\n"
         "  --replace             issue again over an existing node certificate\n"
         "  --ca-dir PATH         where the authority lives, ~/.athenasip/ca by default\n"
         "\n"
         "The password is read from the terminal without echoing it, or read from\n"
         "standard input when that is not a terminal. It is never taken from the\n"
         "command line, which every other process on the host can read.\n"
         "\n"
         "With no --config, the first of these that exists is read:\n"
         "\n"
         "  $ATHENASIP_CONFIG\n"
         "  /etc/athenasip/config.yaml\n"
         "  ~/.athenasip/config.yaml\n"
         "\n"
         "Any setting may also be given in secrets.yaml beside that file, in the environment\n"
         "or as an option, each over the one before: udp.port is ATHENASIP_UDP_PORT, or\n"
         "--udp-port 5060. One that holds a credential has no option. --print-schema=markdown\n"
         "lists every setting.\n";
}

}  // namespace athenasip::cli
