//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <cstddef>
#include <functional>
#include <memory>

namespace athenasip::servers {

class Connection {
 public:
  virtual ~Connection() = default;

  virtual bool start() = 0;

  // The executor this connection's stream belongs to: its server's io_context, or the strand the server shares between
  // its connections. A socket is not safe for two threads, so every read, write and teardown runs here; the Core strand
  // hands the work over.
  virtual boost::asio::any_io_executor executor() = 0;

  virtual void async_read_some(boost::asio::mutable_buffer buffer, std::function<void(const boost::system::error_code&, std::size_t)> handler) = 0;

  virtual void async_write_some(boost::asio::const_buffer buffer, std::function<void(const boost::system::error_code&, std::size_t)> handler) = 0;

  virtual boost::asio::ip::tcp::endpoint remote_endpoint() = 0;
  virtual boost::asio::ip::tcp::endpoint local_endpoint() = 0;

  virtual std::string remote_endpoint_name() {
    auto rep = remote_endpoint();
    return rep.address().to_string() + ":" + std::to_string(rep.port());
  }

  virtual std::string local_endpoint_name() {
    auto rep = local_endpoint();
    return rep.address().to_string() + ":" + std::to_string(rep.port());
  }

  virtual bool is_open() = 0;

  virtual bool is_reliable() = 0;

  virtual void shutdown() = 0;

  virtual void close() = 0;

  virtual std::string transport_name() const = 0;

  // The common name of a peer certificate the handshake verified. Empty for any other connection.
  virtual std::string peer_identity() const { return ""; }

  // On a TLS flow this node accepted, the name the client asked for (SNI), when this node's certificate covers it:
  // the name the client verified. Empty for any other connection, for a flow this node dialled, and for a name the
  // certificate does not cover, since the client chooses it.
  virtual std::string server_name() const { return ""; }

 protected:
  static std::string covered_server_name(SSL* ssl) {
    if (ssl == nullptr || SSL_is_server(ssl) != 1) return "";
    const char* name = SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name);
    X509* certificate = SSL_get_certificate(ssl);
    if (name == nullptr || certificate == nullptr) return "";
    return X509_check_host(certificate, name, 0, 0, nullptr) == 1 ? std::string(name) : std::string();
  }
};

}  // namespace athenasip::servers
