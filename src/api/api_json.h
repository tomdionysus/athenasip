//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/beast/http.hpp>
#include <boost/json.hpp>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "plugins/plugin.h"

namespace athenasip::api {

namespace http = boost::beast::http;

// The one error shape for the whole API:
//
//   { "error": { "code": "conflict", "message": "realm example.com already exists" } }
//
// Clients branch on the code, which never changes; the message is for a person.
inline void write_error(const std::shared_ptr<http::response<http::string_body>>& response, http::status status, std::string code, std::string message) {
  boost::json::object error;
  error["code"] = std::move(code);
  error["message"] = std::move(message);

  boost::json::object body;
  body["error"] = std::move(error);

  response->result(status);
  response->set(http::field::content_type, "application/json");
  response->body() = boost::json::serialize(body);
}

inline void write_json(const std::shared_ptr<http::response<http::string_body>>& response, http::status status, const boost::json::value& value) {
  response->result(status);
  response->set(http::field::content_type, "application/json");
  response->body() = boost::json::serialize(value);
}

// Answers for a creation the datastore did not make. Only a name that is taken is a conflict: a store that cannot say now
// is a 503, and one that failed is a 500, both with its own words.
inline void write_not_created(const std::shared_ptr<http::response<http::string_body>>& response, const plugins::Status& status, std::string taken) {
  switch (status.reason) {
    case plugins::Reason::exists:
      return write_error(response, http::status::conflict, "conflict", std::move(taken));
    case plugins::Reason::outcome_unknown:
      return write_error(response, http::status::service_unavailable, "datastore_error", "it may have been created or not: " + status.error);
    case plugins::Reason::not_founded:
    case plugins::Reason::no_majority:
    case plugins::Reason::arriving:
    case plugins::Reason::lease_wait:
    case plugins::Reason::directory_recovering:
      return write_error(response, http::status::service_unavailable, "datastore_error", status.error);
    case plugins::Reason::failed:
    case plugins::Reason::unsupported:
      break;
  }
  write_error(response, http::status::internal_server_error, "datastore_error", status.error);
}

// 204 carries no body and no content type.
inline void write_no_content(const std::shared_ptr<http::response<http::string_body>>& response) {
  response->result(http::status::no_content);
  response->body().clear();
}

// nullopt for a body that is not a JSON object, which the caller answers with a 400. An
// empty body is an empty object.
inline std::optional<boost::json::object> parse_object(const std::string& body) {
  if (body.empty()) return boost::json::object{};

  boost::system::error_code ec;
  const auto parsed = boost::json::parse(body, ec);
  if (ec || !parsed.is_object()) return std::nullopt;

  return parsed.as_object();
}

// nullopt when the field is absent or not a string: on a PUT, "not given" and "given as
// empty" differ.
inline std::optional<std::string> string_field(const boost::json::object& object, const std::string& name) {
  const auto it = object.find(name);
  if (it == object.end() || !it->value().is_string()) return std::nullopt;

  return std::string(it->value().as_string());
}

inline std::optional<std::uint32_t> uint_field(const boost::json::object& object, const std::string& name) {
  const auto it = object.find(name);
  if (it == object.end()) return std::nullopt;

  if (it->value().is_int64() && it->value().as_int64() >= 0) return static_cast<std::uint32_t>(it->value().as_int64());
  if (it->value().is_uint64()) return static_cast<std::uint32_t>(it->value().as_uint64());

  return std::nullopt;
}

}  // namespace athenasip::api
