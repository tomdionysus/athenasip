//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "peer_server.h"

#include <exception>
#include <system_error>
#include <utility>

#include "../channel.h"
#include "stream_connection.h"
#include "tls_policy.h"

namespace athenasip::servers {

PeerServer::PeerServer(std::shared_ptr<Logger> logger, std::shared_ptr<Core> core, std::string address, std::uint16_t port, PeerTransport transport)
    : Server(std::make_unique<LoggerScoped>("peer_server", logger), core), _address(std::move(address)), _port(port), _transport(std::move(transport)) {}

PeerServer::~PeerServer() { stop(); }

bool PeerServer::open(const std::string& ca, const std::string& certificate, const std::string& key) {
  if (ca.empty() || certificate.empty() || key.empty()) {
    _logger->error("peers needs tls.ca, tls.certificate and tls.key");
    return false;
  }

  // Said by name before Dannan refuses them, so the operator is told which file and why.
  for (const auto& [what, path] : {std::pair{"peers.tls.ca", ca}, std::pair{"peers.tls.certificate", certificate}}) {
    if (const auto fault = tls::not_cluster_grade(path); !fault.empty()) {
      _logger->error(std::string(what) + " " + path + ": " + fault + "; " + tls::kClusterGradeAdvice);
      return false;
    }
  }

  try {
    _certificates = std::make_shared<dannan::listen::Certificates>(dannan::listen::CertificatePaths{certificate, key, ca});

    dannan::listen::ListenerConfig config;
    config.name = "peers";
    config.host = _address;
    config.port = _port;
    config.certificates = _certificates;
    config.tls.client_certificates = dannan::listen::ClientCertificates::required;
    config.tls.minimum = dannan::listen::TlsVersion::tls13;
    config.tls.tuning.groups = _transport.algorithms.groups;
    config.tls.tuning.signature_algorithms = _transport.algorithms.signature_algorithms;
    config.handshake_timeout = std::chrono::duration_cast<std::chrono::milliseconds>(kHandshakeDeadline);

    _listener = std::make_unique<dannan::listen::StreamListener>(_io_context, std::move(config), _transport.time);
    _listener->start(_io_context.get_executor(), [this](std::shared_ptr<dannan::listen::Stream> stream) { _accepted(std::move(stream)); });
  } catch (const std::exception& e) {
    _logger->error("Cannot listen for peers on " + _address + ":" + std::to_string(_port) + " - " + e.what());
    _listener.reset();
    return false;
  }
  return true;
}

void PeerServer::start() {
  if (!_listener || _thread) return;
  _logger->info("Listening for peers on " + _address + ":" + std::to_string(port()) + " (mutual TLS)");
  _thread = std::make_shared<std::thread>([this]() { _io_context.run(); });
}

void PeerServer::stop() {
  if (_listener) _listener->stop();
  if (_thread) {
    _io_context.stop();
    if (_thread->joinable()) _thread->join();
    _thread.reset();
    _logger->info("Stopped");
  }
  _listener.reset();
}

std::uint16_t PeerServer::port() const { return _listener ? _listener->port() : _port; }

void PeerServer::_accepted(std::shared_ptr<dannan::listen::Stream> stream) {
  std::shared_ptr<Connection> connection = std::make_shared<StreamConnection>(stream);
  if (connection->peer_identity().empty()) {
    // Dannan ends the handshake on a chain that does not verify, so this is never reached; it is not trusted either.
    _logger->info("A peer at " + connection->remote_endpoint_name() + " named no node - closed");
    connection->close();
    return;
  }

  auto channel = std::make_shared<Channel>(_logger->base_logger(), _core, connection);
  _logger->info("Peer connection from " + connection->remote_endpoint_name() + ", node " + connection->peer_identity());
  channel->start();
}

}  // namespace athenasip::servers
