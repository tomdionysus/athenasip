//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <algorithm>
#include <boost/beast/http.hpp>
#include <string>
#include <vector>

#include "admin_api.h"

namespace athenasip::api {

// Lets pages from the configured origins call this node (the Fetch standard's CORS protocol), which is how a console
// served elsewhere reads the plugin, its manifest and the API. First in the chain, so that every answer carries the
// headers, errors and event streams included. Access-Control-Allow-Credentials is never sent: the API takes a token
// in Authorization and no cookie.
class CorsMiddleware {
 public:
  static HttpMiddleware add(std::vector<std::string> origins) {
    return [origins = std::move(origins)](const http::request<http::string_body>& request, const std::string&,
                                          std::shared_ptr<http::response<http::string_body>> response, std::function<void(bool)> next) {
      // The answer differs by origin, so a cache must not give one origin another's.
      response->set(http::field::vary, "Origin");

      const std::string origin(request[http::field::origin]);
      if (std::find(origins.begin(), origins.end(), origin) == origins.end()) return next(true);

      response->set(http::field::access_control_allow_origin, origin);

      // A preflight carries no credential, so it is answered here, before anything asks for one.
      if (request.method() == http::verb::options && request.count(http::field::access_control_request_method)) {
        response->result(http::status::no_content);
        response->set(http::field::access_control_allow_methods, "GET, HEAD, POST, PUT, DELETE");
        response->set(http::field::access_control_allow_headers, "Authorization, Content-Type, If-Match");
        response->set(http::field::access_control_max_age, "600");
        return next(false);
      }

      response->set(http::field::access_control_expose_headers, "ETag, WWW-Authenticate, Retry-After");
      next(true);
    };
  }
};

}  // namespace athenasip::api
