//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <boost/json.hpp>
#include <cctype>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// docs/api/openapi.yaml, and whether an answer is one it describes. An API suite's fixture holds one and hands it
// every answer it gets, so each test there also holds the node to its document.
class OpenApiDocument {
 public:
  OpenApiDocument() : _document(YAML::LoadFile(std::string(ATHENA_TEST_SOURCE_DIR) + "/docs/api/openapi.yaml")) {}

  // The answer to a Boost.Beast request, checked as below.
  template <typename Request, typename Response>
  void expect_described(const Request& request, const Response& response) const {
    expect_described(std::string(request.method_string()), std::string(request.target()), response.result_int(), response.body());
  }

  // Fails the running test where the answer is not one the document gives. `method` is in capitals, `target` as sent.
  void expect_described(const std::string& method, const std::string& target, unsigned status, const std::string& body) const {
    static constexpr std::string_view kPrefix = "/api/v1";
    if (target.rfind(kPrefix, 0) != 0) return;

    const auto path = target.substr(kPrefix.size(), target.find('?') == std::string::npos ? std::string::npos : target.find('?') - kPrefix.size());
    const auto where = method + " " + path + " " + std::to_string(status);

    const auto operation = _operation(method, path);
    if (!operation) {
      EXPECT_GE(status, 400u) << where << ": the node serves what the document does not describe";
      return;
    }

    const YAML::Node response = _resolved((*operation)["responses"][std::to_string(status)]);
    if (!response || !response.IsMap()) {
      ADD_FAILURE() << where << ": the document gives the operation no such status";
      return;
    }

    const YAML::Node content = response["content"];
    if (!content) {
      EXPECT_TRUE(body.empty()) << where << ": a body where the document gives none: " << body;
      return;
    }
    const YAML::Node json = content["application/json"];
    if (!json) return;

    boost::system::error_code ec;
    const auto value = boost::json::parse(body, ec);
    if (ec) {
      ADD_FAILURE() << where << ": not JSON: " << body;
      return;
    }

    std::vector<std::string> faults;
    check(json["schema"], value, "$", faults);
    for (const auto& fault : faults) ADD_FAILURE() << where << ": " << fault;
  }

  // Each way `value` is not what `schema` says, by JSON path.
  void check(const YAML::Node& unresolved, const boost::json::value& value, const std::string& at, std::vector<std::string>& faults) const {
    const YAML::Node schema = _resolved(unresolved);
    if (!schema || !schema.IsMap()) {
      faults.push_back(at + " has no schema");
      return;
    }
    for (const auto* keyword : {"allOf", "oneOf", "anyOf"}) {
      if (schema[keyword]) faults.push_back(at + " is described with " + keyword + ", which this check does not read");
    }

    if (value.is_null()) {
      if (!schema["nullable"] || !schema["nullable"].as<bool>()) faults.push_back(at + " is null");
      return;
    }

    const auto type = schema["type"] ? schema["type"].as<std::string>() : std::string();
    if (!_is(type, value)) {
      faults.push_back(at + " is not of type " + type + ": " + boost::json::serialize(value));
      return;
    }

    if (schema["enum"] && value.is_string()) {
      bool named = false;
      for (const auto& allowed : schema["enum"]) named = named || (!allowed.IsNull() && allowed.as<std::string>() == value.as_string());
      if (!named) faults.push_back(at + " is not in its enum: " + boost::json::serialize(value));
    }

    if (value.is_array()) {
      for (std::size_t i = 0; i < value.as_array().size(); ++i) check(schema["items"], value.as_array()[i], at + "[" + std::to_string(i) + "]", faults);
    }
    if (value.is_object()) _check_object(schema, value.as_object(), at, faults);
  }

  // Every object an answer can hold, by where it is, whose schema names its fields and not which are always sent.
  std::set<std::string> answers_without_required() const {
    std::set<std::string> found;
    std::set<std::string> visited;
    for (const auto& path : _document["paths"]) {
      for (const auto& operation : path.second) {
        if (!operation.second.IsMap() || !operation.second["responses"]) continue;
        for (const auto& entry : operation.second["responses"]) {
          const YAML::Node response = _resolved(entry.second);
          if (!response["content"] || !response["content"]["application/json"]) continue;
          _walk(response["content"]["application/json"]["schema"], operation.second["operationId"].as<std::string>(), visited, found);
        }
      }
    }
    return found;
  }

 private:
  static std::vector<std::string> _segments(const std::string& path) {
    std::vector<std::string> out;
    std::string current;
    for (std::size_t i = 1; i <= path.size(); ++i) {
      if (i == path.size() || path[i] == '/') {
        out.push_back(current);
        current.clear();
      } else {
        current += path[i];
      }
    }
    return out;
  }

  static bool _is(const std::string& type, const boost::json::value& value) {
    if (type.empty()) return true;
    if (type == "object") return value.is_object();
    if (type == "array") return value.is_array();
    if (type == "string") return value.is_string();
    if (type == "boolean") return value.is_bool();
    if (type == "integer") return value.is_int64() || value.is_uint64();
    if (type == "number") return value.is_number();
    return false;
  }

  // The operation whose path fits, the one with the fewest parameters where several do.
  std::optional<YAML::Node> _operation(const std::string& method, const std::string& path) const {
    std::string key;
    for (const char c : method) key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    const auto wanted = _segments(path);
    std::optional<YAML::Node> best;
    std::size_t fewest = 0;
    for (const auto& entry : _document["paths"]) {
      const auto segments = _segments(entry.first.as<std::string>());
      if (segments.size() != wanted.size() || !entry.second[key]) continue;

      std::size_t parameters = 0;
      bool fits = true;
      for (std::size_t i = 0; i < segments.size() && fits; ++i) {
        const bool parameter = !segments[i].empty() && segments[i].front() == '{';
        if (parameter) ++parameters;
        fits = parameter ? !wanted[i].empty() : segments[i] == wanted[i];
      }
      if (!fits || (best && parameters >= fewest)) continue;
      best.emplace(entry.second[key]);
      fewest = parameters;
    }
    return best;
  }

  // What a `$ref` within the document points to, or the node itself.
  YAML::Node _resolved(const YAML::Node& node) const {
    if (!node || !node.IsMap() || !node["$ref"]) return node;

    const auto parts = _segments(node["$ref"].as<std::string>().substr(1));
    return _resolved(_document[parts.at(0)][parts.at(1)][parts.at(2)]);
  }

  void _check_object(const YAML::Node& schema, const boost::json::object& object, const std::string& at, std::vector<std::string>& faults) const {
    if (schema["required"]) {
      for (const auto& name : schema["required"]) {
        if (!object.contains(name.as<std::string>())) faults.push_back(at + " lacks " + name.as<std::string>() + ", which is required");
      }
    }

    const YAML::Node properties = schema["properties"];
    const YAML::Node others = schema["additionalProperties"];
    for (const auto& member : object) {
      const std::string name(member.key());
      if (properties && properties[name]) {
        check(properties[name], member.value(), at + "." + name, faults);
      } else if (others && others.IsMap()) {
        check(others, member.value(), at + "." + name, faults);
      } else if (!others || !others.as<bool>()) {
        faults.push_back(at + "." + name + " is not in the document");
      }
    }
  }

  void _walk(const YAML::Node& unresolved, const std::string& at, std::set<std::string>& visited, std::set<std::string>& found) const {
    std::string name = at;
    if (unresolved && unresolved.IsMap() && unresolved["$ref"]) {
      name = _segments(unresolved["$ref"].as<std::string>().substr(1)).at(2);
      if (!visited.insert(name).second) return;
    }

    const YAML::Node schema = _resolved(unresolved);
    if (!schema || !schema.IsMap()) return;
    if (schema["allOf"]) {
      for (const auto& part : schema["allOf"]) _walk(part, name, visited, found);
    }
    if (schema["items"]) _walk(schema["items"], name + "[]", visited, found);
    if (!schema["properties"]) return;

    if (!schema["required"]) found.insert(name);
    for (const auto& property : schema["properties"]) _walk(property.second, name + "." + property.first.as<std::string>(), visited, found);
  }

  YAML::Node _document;
};
