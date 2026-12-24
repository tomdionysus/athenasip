//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <openssl/ssl.h>

#include <boost/asio/ssl.hpp>
#include <functional>
#include <string>
#include <vector>

// RSA is refused wherever this node or its operator chooses the keys (the maintainer, 2026-11-30, on a complete
// classical break of RSA): the listeners' certificates, the cluster's CA and certificates, and what the cluster's
// peers, Redis and an MQTT broker present. What this node serves carries no RSA-signed certificate either: a
// cross-certificate from an RSA root is left out of the chain. Where the far end's key is a third party's choice and it offers nothing
// else, a named exception accepts it, warned: the push services that serve only RSA certificates (APNs, Mozilla's Web
// Push), FCM's sign-in, which Google requires be signed with the RSA key it issues, and a trunk whose carrier serves
// RSA, opted in one trunk at a time. TLS 1.2 is ECDHE with an AEAD cipher everywhere, so no session's key ever rests
// on a certificate's key.
namespace athenasip::servers::tls {

// The far ends whose RSA certificates a client accepts: names exactly, or ".example.com" for that name and every name
// below it. Empty: none.
struct RsaExceptions {
  std::vector<std::string> hosts;

  bool allows(const std::string& host) const;
  bool empty() const { return hosts.empty(); }
};

// TLS 1.2 or later, TLS 1.2 only with ECDHE and AEAD, and signatures by ECDSA or EdDSA. A client whose RSA exceptions
// include the host it is about to reach widens one connection with permit_rsa().
void harden(boost::asio::ssl::context& context);
// Lets this one connection agree to an RSA certificate's signature, still with ECDHE only. False if OpenSSL refused.
bool permit_rsa(SSL* ssl);

// Whether a key is RSA, in either of its forms.
bool is_rsa(const EVP_PKEY* key);

// Empty when the context serves no RSA: its certificate and chain hold no RSA key and no certificate signed with one,
// and its private key is not RSA. Otherwise which, and how.
std::string own_rsa(boost::asio::ssl::context& context);
// Empty when no certificate in a PEM file has an RSA key, nor, with `signatures`, is signed with one (as a chain this
// node serves must not be); otherwise the first that is, and how. A file that cannot be read has none: loading it is
// what reports that.
std::string rsa_in_file(const std::string& path, bool signatures = false);

// The cluster's certificates are ML-DSA-65 only (the maintainer, 2026-12-24). Empty when every certificate in a PEM
// file has an ML-DSA-65 key and signature; otherwise the first that has not, and what it has. A file that cannot be
// read answers empty, as rsa_in_file does.
std::string not_cluster_grade(const std::string& path);
// What an operator does about one.
inline constexpr const char* kClusterGradeAdvice =
    "the cluster's certificates are ML-DSA-65 only: make a new CA with athenasip --ca-init and each node's certificate from it with --ca-node";

using VerifyCallback = std::function<bool(bool, boost::asio::ssl::verify_context&)>;
// The chain fails at any certificate whose key is RSA, after `inner` (the host name check, typically) has passed it.
// With `allow_rsa`, `inner` alone.
VerifyCallback refusing_rsa(VerifyCallback inner, bool allow_rsa = false);
// For a context that checks the chain with no callback of its own: the cluster's mutual TLS.
VerifyCallback refusing_rsa();

}  // namespace athenasip::servers::tls
