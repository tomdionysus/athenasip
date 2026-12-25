//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <yaml-cpp/yaml.h>

#include <string>
#include <vector>

#include "dannan/config/config.h"
#include "plugins/setting.h"

namespace athenasip {

// The stack's settings reader, taking this server's settings: the file, secrets.yaml beside it, ATHENASIP_<KEY> in the
// environment, then --<key> on the command line, each over the one before. A flag and a variable are made from the key
// (Dannan's docs/config.md). A secret has no flag, since other processes can read a command line; a setting whose shape
// neither can carry has neither. The environment must outlive the reader.
dannan::config::Reader config_reader(const plugins::Settings& settings, const dannan::config::Environment& environment);

// What the layers came to.
struct LayeredConfig {
  // The whole configuration, as if one file had held it.
  YAML::Node document;

  // The files read; empty for none.
  std::string path;
  std::string secrets_path;

  // Each setting the environment or the command line gave, and which: "udp.port from --udp-port". Never the value,
  // which may be a secret.
  std::vector<std::string> overrides;
};

// Reads the layers. `path` is the file, empty for none; `arguments` are the setting flags alone.
// Throws dannan::config::ConfigError, whose message names the source and the key.
LayeredConfig read_config_layers(const dannan::config::Reader& reader, const std::string& path, const std::vector<std::string>& arguments);

}  // namespace athenasip
