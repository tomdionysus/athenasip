//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <sys/socket.h>

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include "connection.h"
#include "dannan/listen/stream.h"

namespace athenasip::servers {

// A flow to or from another node of the cluster, over Dannan's listener or connector (Decisions, 2026-11-30): mutual
// TLS whose handshake Dannan has already taken, so the stream arrives verified against the cluster CA and the peer's
// certificate names a node.
class StreamConnection : public Connection {
 public:
  explicit StreamConnection(std::shared_ptr<dannan::listen::Stream> stream) : _stream(std::move(stream)) {
    _remote_endpoint = _stream->peer();
    _read_local();
    _read_peer();
  }

  bool start() override { return _stream->is_open(); }

  std::string peer_identity() const override { return _peer; }

  boost::asio::any_io_executor executor() override { return _stream->get_executor(); }

  void async_read_some(boost::asio::mutable_buffer buffer, std::function<void(const boost::system::error_code&, std::size_t)> handler) override {
    // The handler holds the stream, as TLSConnection's does: the channel may let go of this connection while a read
    // is pending, which a close always does.
    _stream->async_read_some(buffer, [stream = _stream, handler](boost::system::error_code ec, std::size_t length) {
      if (ec == boost::asio::ssl::error::stream_truncated) ec = boost::asio::error::operation_aborted;
      handler(ec, length);
    });
  }

  void async_write_some(boost::asio::const_buffer buffer, std::function<void(const boost::system::error_code&, std::size_t)> handler) override {
    _stream->async_write_some(buffer, [stream = _stream, handler](boost::system::error_code ec, std::size_t length) { handler(ec, length); });
  }

  boost::asio::ip::tcp::endpoint local_endpoint() override { return _local_endpoint; }
  boost::asio::ip::tcp::endpoint remote_endpoint() override { return _remote_endpoint; }

  bool is_open() override { return _stream->is_open(); }
  bool is_reliable() override { return true; }

  // A clean end, within the listener's close bound.
  void shutdown() override { _stream->close(); }
  // At once.
  void close() override { _stream->abort(); }

  std::string transport_name() const override { return "tls"; }

 private:
  // Dannan's stream says who the peer is, not where this end is; the socket under the TLS session does.
  void _read_local() {
    SSL* ssl = _stream->native_tls();
    if (ssl == nullptr) return;
    const int descriptor = SSL_get_fd(ssl);
    if (descriptor < 0) return;
    boost::asio::ip::tcp::endpoint local;
    socklen_t length = static_cast<socklen_t>(local.capacity());
    if (::getsockname(descriptor, local.data(), &length) == 0) {
      local.resize(length);
      _local_endpoint = local;
    }
  }

  // The verified peer certificate's common name: the node's id (athenasip --ca-node).
  void _read_peer() {
    SSL* ssl = _stream->native_tls();
    if (ssl == nullptr || SSL_get_verify_result(ssl) != X509_V_OK) return;

    X509* certificate = SSL_get1_peer_certificate(ssl);
    if (certificate == nullptr) return;
    char name[256] = {};
    if (X509_NAME_get_text_by_NID(X509_get_subject_name(certificate), NID_commonName, name, sizeof(name)) > 0) _peer = name;
    X509_free(certificate);
  }

  std::shared_ptr<dannan::listen::Stream> _stream;
  boost::asio::ip::tcp::endpoint _local_endpoint;
  boost::asio::ip::tcp::endpoint _remote_endpoint;
  std::string _peer;
};

}  // namespace athenasip::servers
