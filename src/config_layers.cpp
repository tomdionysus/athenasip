//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "config_layers.h"

#include <cctype>

namespace athenasip {

namespace {

using Kind = dannan::config::Setting::Kind;
using plugins::Setting;

std::string flag_of(const std::string& key) {
  std::string flag = "--";
  for (const char c : key) flag += c == '.' || c == '_' ? '-' : c;
  return flag;
}

std::string variable_of(const std::string& key) {
  std::string variable = "ATHENASIP_";
  for (const char c : key) variable += c == '.' || c == '-' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return variable;
}

// A list whose entries may be maps, or which may be written as one value, is read whole from the file.
Kind kind_of(const Setting& setting) {
  if (setting.type == Setting::Type::Boolean) return Kind::toggle;
  if (setting.type != Setting::Type::List) return Kind::value;
  return setting.entry_key.empty() && !setting.or_single ? Kind::list : Kind::node;
}

// cluster: is read only until files have moved to peers:, so it gains no new way of being given.
bool moved(const std::string& key) { return key.rfind("cluster.", 0) == 0; }

void put(const YAML::Node& document, const std::string& key, const YAML::Node& value) {
  // Assigning a YAML::Node writes through to the document, so the walk rebinds with reset().
  YAML::Node node;
  node.reset(document);

  std::size_t start = 0;
  for (auto dot = key.find('.'); dot != std::string::npos; dot = key.find('.', start)) {
    YAML::Node next = node[key.substr(start, dot - start)];
    if (!next.IsMap()) next = YAML::Node(YAML::NodeType::Map);
    node.reset(next);
    start = dot + 1;
  }
  node[key.substr(start)] = value;
}

}  // namespace

dannan::config::Reader config_reader(const plugins::Settings& settings, const dannan::config::Environment& environment) {
  dannan::config::Reader reader;
  reader.environment = &environment;

  for (const auto& setting : settings) {
    if (setting.type == Setting::Type::Section) continue;

    dannan::config::Setting taken;
    taken.key = setting.key;
    taken.kind = kind_of(setting);
    if (taken.kind != Kind::node && !moved(setting.key)) {
      if (!setting.secret) taken.flag = flag_of(setting.key);
      taken.variable = variable_of(setting.key);
    }
    reader.settings.push_back(std::move(taken));
  }

  return reader;
}

LayeredConfig read_config_layers(const dannan::config::Reader& reader, const std::string& path, const std::vector<std::string>& arguments) {
  auto all = arguments;
  if (!path.empty()) all.insert(all.begin(), "--config=" + path);

  const auto read = reader.read(all);

  LayeredConfig out;
  out.document = YAML::Clone(read.document());
  out.path = read.path;
  out.secrets_path = read.secrets_path;

  for (const auto& setting : reader.settings) {
    const auto* value = read.find(setting.key);
    if (value == nullptr || (value->source != setting.flag && value->source != setting.variable)) continue;

    if (setting.kind == Kind::list) {
      YAML::Node items(YAML::NodeType::Sequence);
      for (const auto& item : value->items) items.push_back(item);
      put(out.document, setting.key, items);
    } else if (setting.kind == Kind::toggle) {
      put(out.document, setting.key, YAML::Node(*read.toggle(setting.key)));
    } else {
      put(out.document, setting.key, YAML::Node(*read.text(setting.key)));
    }
    out.overrides.push_back(setting.key + " from " + value->source);
  }

  return out;
}

}  // namespace athenasip
