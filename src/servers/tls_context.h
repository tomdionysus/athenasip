//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/asio/ssl.hpp>
#include <exception>
#include <memory>
#include <string>

#include "../loggers/logger.h"
#include "tls_policy.h"

namespace athenasip::servers {

// The one loader for every secure listener, so TLS and secure WebSocket are set up identically: TLS 1.2 or later, TLS
// 1.2 only with ECDHE and AEAD, and no RSA in what is served (tls_policy.h): an RSA key, or a chain holding an RSA key
// or a certificate signed with one, is refused with the reason.
inline bool load_tls_certificates(const std::shared_ptr<loggers::Logger>& logger, boost::asio::ssl::context& context, const std::string& cert,
                                  const std::string& key) {
  if (cert.empty() || key.empty()) {
    logger->error("TLS needs both a certificate and a key");
    return false;
  }

  try {
    tls::harden(context);

    context.use_certificate_chain_file(cert);
    logger->info("Using Certificate PEM: " + cert);

    context.use_private_key_file(key, boost::asio::ssl::context::pem);
    logger->info("Using Key PEM: " + key);

    if (const auto rsa = tls::own_rsa(context); !rsa.empty()) {
      logger->error(cert + ": " + rsa + ". RSA is refused: use an EC key (P-256) and a chain without RSA");
      return false;
    }
  } catch (const std::exception& e) {
    logger->error("Exception While Loading Certificates: " + std::string(e.what()));
    return false;
  }

  return true;
}

// Mutual TLS for the inter-node listener and the flows a node opens to its peers: the far end must present a
// certificate signed by the cluster CA or the handshake fails, and neither the CA nor any certificate in the chain may
// have an RSA key.
inline bool require_peer_certificates(const std::shared_ptr<loggers::Logger>& logger, boost::asio::ssl::context& context, const std::string& ca) {
  if (ca.empty()) {
    logger->error("Mutual TLS needs the cluster CA certificate");
    return false;
  }

  if (const auto rsa = tls::rsa_in_file(ca); !rsa.empty()) {
    logger->error("The cluster CA " + ca + ": " + rsa + ". RSA is refused: make the CA with an EC key (athenasip --ca-init)");
    return false;
  }

  try {
    context.load_verify_file(ca);
    context.set_verify_mode(boost::asio::ssl::verify_peer | boost::asio::ssl::verify_fail_if_no_peer_cert);
    context.set_verify_callback(tls::refusing_rsa());
    logger->info("Requiring peers signed by: " + ca);
  } catch (const std::exception& e) {
    logger->error("Cannot load the cluster CA " + ca + " - " + e.what());
    return false;
  }

  return true;
}

}  // namespace athenasip::servers
