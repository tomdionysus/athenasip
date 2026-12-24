//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "util.h"

#include <openssl/rand.h>

#include <limits>
#include <string_view>

namespace athenasip {

std::string Util::to_hex(const std::vector<uint8_t>& vec) {
  std::ostringstream oss;
  oss << std::hex << std::setfill('0');
  for (const auto& num : vec) {
    oss << std::setw(2) << static_cast<unsigned int>(num);
  }
  return oss.str();
}

std::string Util::to_hex(const uint8_t arr[], uint16_t len) {
  std::ostringstream oss;
  oss << std::hex << std::setfill('0');
  for (uint16_t i = 0; i < len; i++) {
    oss << std::setw(2) << static_cast<uint>(arr[i]);
  }
  return oss.str();
}

std::string Util::to_upper(const std::string& input) {
  std::string result = input;
  std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return std::toupper(c); });
  return result;
}

std::string Util::to_lower(const std::string& input) {
  std::string result = input;
  std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return std::tolower(c); });
  return result;
}

std::string Util::trim(const std::string& str) { return trim(str, " \t\r\n"); }

std::string Util::trim(const std::string& str, const std::string& trimmable) {
  size_t first = str.find_first_not_of(trimmable);
  size_t last = str.find_last_not_of(trimmable);
  return (first == std::string::npos) ? "" : str.substr(first, last - first + 1);
}

namespace {

std::string digest_hex(const EVP_MD* algorithm, const std::string& input) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int digest_len = 0;

  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  if (!ctx) throw std::runtime_error("EVP_MD_CTX_new failed");

  if (EVP_DigestInit_ex(ctx, algorithm, nullptr) != 1) {
    EVP_MD_CTX_free(ctx);
    throw std::runtime_error("EVP_DigestInit_ex failed");
  }

  if (EVP_DigestUpdate(ctx, input.data(), input.size()) != 1) {
    EVP_MD_CTX_free(ctx);
    throw std::runtime_error("EVP_DigestUpdate failed");
  }

  if (EVP_DigestFinal_ex(ctx, digest, &digest_len) != 1) {
    EVP_MD_CTX_free(ctx);
    throw std::runtime_error("EVP_DigestFinal_ex failed");
  }

  EVP_MD_CTX_free(ctx);

  std::ostringstream oss;
  oss << std::hex << std::setfill('0');
  for (unsigned int i = 0; i < digest_len; ++i) {
    oss << std::setw(2) << static_cast<unsigned int>(digest[i]);
  }
  return oss.str();
}

}  // namespace

std::string Util::md5(const std::string& input) { return digest_hex(EVP_md5(), input); }

std::string Util::sha256(const std::string& input) { return digest_hex(EVP_sha256(), input); }

std::filesystem::path Util::expand_path(const std::string& path) {
  std::filesystem::path p(path);

  // Expand a leading ~ to the home directory.
  if (!path.empty() && path[0] == '~') {
    const char* home = std::getenv("HOME");
    if (!home) {
#ifdef _WIN32
      home = std::getenv("USERPROFILE");  // Windows equivalent of $HOME
#endif
    }
    if (home) {
      std::string remaining = path.substr(1);  // Strip ~
      if (!remaining.empty() && remaining[0] == '/') {
        remaining = remaining.substr(1);  // Strip leading '/'
      }
      return std::filesystem::path(home) / remaining;
    }
  }

  return std::filesystem::absolute(p);
}

bool Util::is_realm_name(const std::string& name) {
  if (name.empty() || name.size() > 253) return false;

  std::size_t start = 0;
  while (true) {
    const auto dot = name.find('.', start);
    const auto label = name.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    for (const char c : label) {
      if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') return false;
    }
    if (dot == std::string::npos) return true;
    start = dot + 1;
  }
}

bool Util::is_web_origin(const std::string& origin) {
  const bool secure = origin.rfind("https://", 0) == 0;
  if (!secure && origin.rfind("http://", 0) != 0) return false;

  std::string host = origin.substr(secure ? 8 : 7);

  // The colon before a port is the last one, and outside the brackets of an IPv6 address.
  const auto bracket = host.rfind(']');
  const auto colon = host.rfind(':');
  if (colon != std::string::npos && (bracket == std::string::npos || colon > bracket)) {
    const auto port = host.substr(colon + 1);
    if (port.empty() || port.size() > 5 || port.front() == '0' || port.find_first_not_of("0123456789") != std::string::npos) return false;
    if (std::stoi(port) > 65535 || port == (secure ? "443" : "80")) return false;
    host.erase(colon);
  }

  if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
    return host.find_first_not_of("0123456789abcdef:.", 1) == host.size() - 1;
  }
  return host == to_lower(host) && is_realm_name(host);
}

bool Util::is_sip_user(const std::string& user) {
  if (user.empty()) return false;

  for (std::size_t i = 0; i < user.size(); ++i) {
    const auto c = static_cast<unsigned char>(user[i]);
    if (std::isalnum(c)) continue;
    // mark, then user-unreserved.
    if (std::string_view("-_.!~*'()&=+$,;?/").find(static_cast<char>(c)) != std::string_view::npos) continue;
    // escaped: % HEXDIG HEXDIG.
    if (c == '%' && i + 2 < user.size() && std::isxdigit(static_cast<unsigned char>(user[i + 1])) && std::isxdigit(static_cast<unsigned char>(user[i + 2]))) {
      i += 2;
      continue;
    }
    return false;
  }
  return true;
}

bool Util::is_ipv4_private(const std::string& ipv4) {
  std::istringstream iss(ipv4);
  std::array<int, 4> parts{};
  int i = 0;
  std::string token;
  while (std::getline(iss, token, '.')) {
    if (i >= 4) {
      return false;
    }
    try {
      int num = std::stoi(token);
      if (num < 0 || num > 255) {
        return false;
      }
      parts[i++] = num;
    } catch (...) {
      return false;
    }
  }
  if (i != 4) {
    return false;
  }

  // RFC 1918 private ranges.
  // 10.0.0.0/8
  if (parts[0] == 10) return true;
  // 172.16.0.0/12
  if (parts[0] == 172 && (parts[1] >= 16 && parts[1] <= 31)) return true;
  // 192.168.0.0/16
  if (parts[0] == 192 && parts[1] == 168) return true;

  return false;
}

bool Util::is_ipv4(const std::string& ip) {
  static const std::regex ipv4Pattern(R"(^(25[0-5]|2[0-4]\d|[0-1]?\d?\d)(\.(25[0-5]|2[0-4]\d|[0-1]?\d?\d)){3}$)");
  return std::regex_match(ip, ipv4Pattern);
}

std::string Util::to_iso8601(const std::chrono::system_clock::time_point& tp) { return Util::to_iso8601(std::chrono::system_clock::to_time_t(tp)); }

std::string Util::to_iso8601(const std::time_t& t) {
  std::tm tm = *std::gmtime(&t);
  std::ostringstream oss;
  oss << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
  return oss.str();
}

std::size_t Util::hash_combine(std::size_t seed, std::size_t hash_value) { return seed ^ (hash_value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2)); }

std::uint64_t Util::stable_id(const std::string& name) {
  std::uint64_t hash = 1469598103934665603ULL;

  for (const unsigned char c : name) {
    hash ^= c;
    hash *= 1099511628211ULL;
  }

  // Never zero: zero means the id was never set.
  return hash == 0 ? 1 : hash;
}

// From the system's cryptographic generator: what this makes is a branch, a tag, a Call-ID, a cookie, a
// subscription id, things a peer must not be able to guess from the ones before.
std::string Util::generate_random_string(const std::string& prefix, uint16_t length) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::vector<unsigned char> bytes((length + 1) / 2);
  if (!bytes.empty() && RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1) throw std::runtime_error("RAND_bytes failed");

  std::string out = prefix;
  out.reserve(prefix.size() + length);
  for (std::size_t i = 0; i < length; ++i) out.push_back(kHex[(bytes[i / 2] >> (i % 2 == 0 ? 4 : 0)) & 0x0f]);
  return out;
}

std::string const Util::get_zulu_time() {
  auto now = std::chrono::system_clock::now();
  auto now_c = std::chrono::system_clock::to_time_t(now);
  std::tm now_tm = *std::gmtime(&now_c);

  std::ostringstream oss;
  oss << std::put_time(&now_tm, "%Y-%m-%dT%H:%M:%SZ");
  return oss.str();
}

}  // namespace athenasip