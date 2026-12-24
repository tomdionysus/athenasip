//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <boost/asio/io_context.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "dannan/listen/certificates.h"
#include "dannan/listen/listener.h"
#include "peer_transport.h"
#include "server.h"

namespace athenasip::servers {

// The inter-node listener (peers.listen, Decisions 2026-11-30): Dannan's listener, mutual TLS under the cluster CA.
// A peer must present a certificate the cluster CA signed, or the handshake ends; the certificates are ML-DSA-65
// and nothing else, held to by Dannan and by AthenaSIP's own checks on the files. Each stream accepted is a flow from a node.
class PeerServer : public Server {
 public:
  PeerServer(std::shared_ptr<Logger> logger, std::shared_ptr<Core> core, std::string address, std::uint16_t port, PeerTransport transport);
  ~PeerServer();

  // Loads the cluster's files and binds. False, with the reason logged, when a file cannot be used (unreadable, or
  // not ML-DSA-65) or the address cannot be bound.
  bool open(const std::string& ca, const std::string& certificate, const std::string& key);

  // Accepts, on a thread of its own.
  void start() override;
  void stop() override;

  // The port being listened on, which is the operating system's choice when zero was configured.
  std::uint16_t port() const;

  // How long a peer has to finish its handshake before it is closed.
  static constexpr std::chrono::seconds kHandshakeDeadline{10};

 private:
  void _accepted(std::shared_ptr<dannan::listen::Stream> stream);

  std::string _address;
  std::uint16_t _port;
  PeerTransport _transport;
  boost::asio::io_context _io_context;
  std::shared_ptr<dannan::listen::Certificates> _certificates;
  std::unique_ptr<dannan::listen::StreamListener> _listener;
  std::shared_ptr<std::thread> _thread;
};

}  // namespace athenasip::servers
