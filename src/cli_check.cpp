//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "cli_check.h"

#include <array>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ip/udp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/write.hpp>
#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

#include "address_discovery.h"
#include "dannan/listen/certificates.h"
#include "dannan/listen/connector.h"
#include "datastores/datastore.h"
#include "dns/resolver.h"
#include "events/event_system.h"
#include "events/topics.h"
#include "global_io_context.h"
#include "media/media_engine.h"
#include "node_directory.h"
#include "policy/lua_policy.h"
#include "policy/policy.h"
#include "servers/stream_connection.h"
#include "servers/tls_context.h"
#include "servers/tls_policy.h"
#include "stun.h"
#include "types/sip_uri.h"
#include "types/trunk.h"
#include "types/url.h"
#include "util.h"

namespace athenasip::cli {

namespace {

using boost::asio::ip::tcp;

CheckLine line(bool ok, std::string what, std::string detail) { return CheckLine{ok, std::move(what), std::move(detail)}; }
CheckLine warning(std::string what, std::string detail) { return CheckLine{true, std::move(what), std::move(detail), true}; }

// Creates, configures and connects a plugin as main does, then closes it.
template <typename Plugin>
CheckLine check_plugin(const std::string& what, const std::string& url, std::shared_ptr<Plugin> plugin, const std::shared_ptr<Config>& config,
                       const ConnectAndWait& connect_and_wait, bool keep_open = false) {
  if (!plugin) return line(false, what, "no driver for " + redacted(url));

  const auto where = plugin->describe() + " at " + redacted(url);

  if (!plugin->configure(config->plugin_root(plugin->kind(), plugin->name()), *config))
    return line(false, what, where + " - the driver refused its configuration");

  const auto connected =
      connect_and_wait([&plugin](plugins::Executor on, plugins::StatusHandler handler) { plugin->connect(std::move(on), std::move(handler)); });
  if (!keep_open || !connected.ok) plugin->close();

  return connected.ok ? line(true, what, where) : line(false, what, where + " - " + connected.error);
}

// Blocks for one async answer, from the global io context.
template <typename T, typename Start>
plugins::Result<T> wait_for(Start start) {
  std::promise<plugins::Result<T>> promise;
  auto future = promise.get_future();
  start(detail::get_global_io_context().get_executor(), [&promise](plugins::Result<T> result) { promise.set_value(std::move(result)); });
  return future.get();
}

// Creates and configures the policy as main does. For lua:// that loads the scripts and runs their init(), so a
// script that does not compile is found here, with its file and line, rather than at the first call.
CheckLine check_policy(const std::shared_ptr<loggers::Logger>& logger, const std::shared_ptr<Config>& config) {
  auto policy = policy::Policy::create_driver(logger, config->policy_url);
  if (!policy) return line(false, "policy", "no driver for " + config->policy_url);

  const auto where = policy->describe() + " at " + config->policy_url;
  if (policy->configure(config->plugin_root(policy->kind(), policy->name()), *config)) return line(true, "policy", where);

  const auto lua = std::dynamic_pointer_cast<policy::LuaPolicy>(policy);
  return line(false, "policy", where + " - " + (lua && !lua->error().empty() ? lua->error() : std::string("the driver refused its configuration")));
}

// Loads a certificate and key the way the listener that uses them does.
CheckLine check_certificate(const std::shared_ptr<loggers::Logger>& logger, const std::string& what, const std::string& cert, const std::string& key) {
  boost::asio::ssl::context context(boost::asio::ssl::context::tls_server);

  if (servers::load_tls_certificates(logger, context, cert, key)) return line(true, what, cert);

  // RSA is refused in what this node serves (servers/tls_policy.h): said as such, since the files load.
  if (!cert.empty()) {
    if (const auto rsa = servers::tls::rsa_in_file(cert, true); !rsa.empty()) {
      return line(false, what, cert + " - " + rsa + ", and RSA is refused: use an EC key (P-256) and a chain without RSA");
    }
  }
  return line(false, what, (cert.empty() ? std::string("no certificate") : cert) + " - cannot be loaded with " + (key.empty() ? std::string("no key") : key));
}

// Loads this node's cluster certificate the way the inter-node listener does.
CheckLine check_cluster_certificate(const Config& config) {
  const auto what = "cluster certificate";
  const auto& path = config.peers_certificate;
  if (path.empty() || config.peers_key.empty()) return line(false, what, path.empty() ? "no certificate" : path + " - no key");
  if (const auto fault = servers::tls::not_cluster_grade(path); !fault.empty()) {
    return line(false, what, path + " - " + fault + "; " + servers::tls::kClusterGradeAdvice);
  }

  try {
    dannan::listen::Certificates loaded(dannan::listen::CertificatePaths{path, config.peers_key, config.peers_ca});
  } catch (const std::exception& e) {
    return line(false, what, path + " - cannot be loaded: " + e.what());
  }
  return line(true, what, path);
}

}  // namespace

// Built as Core::cluster_tls_set builds the node's own connector.
CheckLine check_peer(const Config& config, const NodeDirectory::Node& node, const servers::PeerTransport& transport) {
  const auto what = "peer " + node.id;
  const auto where = node.cluster_address + ":" + std::to_string(node.cluster_port);

  for (const auto& path : {config.peers_ca, config.peers_certificate}) {
    if (const auto fault = servers::tls::not_cluster_grade(path); !fault.empty()) {
      return line(false, what, where + " - " + path + ": " + fault + "; " + servers::tls::kClusterGradeAdvice);
    }
  }

  boost::asio::io_context io;
  std::unique_ptr<dannan::listen::StreamConnector> connector;
  dannan::listen::ClientTls tls;
  try {
    tls.trust = std::make_shared<dannan::listen::ClientTrust>(config.peers_ca);
    tls.certificate = std::make_shared<dannan::listen::Certificates>(dannan::listen::CertificatePaths{config.peers_certificate, config.peers_key, {}});
    tls.minimum = dannan::listen::TlsVersion::tls13;
    tls.tuning.groups = transport.algorithms.groups;
    tls.tuning.signature_algorithms = transport.algorithms.signature_algorithms;
    tls.server_name = node.cluster_address;

    dannan::listen::ConnectorConfig settings;
    settings.name = "peers";
    connector = std::make_unique<dannan::listen::StreamConnector>(io, std::move(settings), transport.time);
  } catch (const std::exception& e) {
    return line(false, what, where + " - this node's cluster certificates cannot be loaded: " + e.what());
  }

  std::string failed = "timed out";
  std::string identity;
  connector->connect(io.get_executor(), node.cluster_address, node.cluster_port, std::move(tls), std::chrono::seconds(5),
                     [&](std::shared_ptr<dannan::listen::Stream> stream, std::string why) {
                       if (!stream) {
                         failed = why.empty() ? std::string("refused") : why;
                         return;
                       }
                       servers::StreamConnection connection(stream);
                       identity = connection.peer_identity();
                       failed = identity.empty() ? "the peer's certificate names no node" : "";
                       connection.close();
                     });

  io.run_for(std::chrono::seconds(6));

  return failed.empty() ? line(true, what, where + ", mutual TLS, node " + identity) : line(false, what, where + " - " + failed);
}

std::string redacted(const std::string& url) {
  types::URL parsed(url);
  if (!parsed.password) return url;

  parsed.password = "***";
  return parsed.to_string();
}

namespace {

// What the stun: servers in http.api.ice_servers say this node's address is, against sip.public_address. Asked
// from a socket of its own, because the node may be running and holding the SIP port, so only the address is
// reported.
CheckLine check_address(const Config& config) {
  std::vector<std::string> urls;
  for (const auto& server : config.ice_servers) urls.push_back(server.url);
  const auto servers = AddressDiscovery::servers_from(urls);

  const auto& configured = config.sip_public_address;
  if (servers.empty()) {
    return line(true, "public address",
                configured.empty() ? "not configured, and no stun: server in http.api.ice_servers to ask" : configured + " (sip.public_address)");
  }

  for (const auto& [host, port] : servers) {
    boost::asio::io_context io;
    boost::system::error_code ec;

    boost::asio::ip::udp::resolver resolver(io);
    const auto endpoints = resolver.resolve(host, std::to_string(port), ec);
    if (ec || endpoints.empty()) continue;
    const auto server = *endpoints.begin();

    boost::asio::ip::udp::socket socket(io);
    socket.open(server.endpoint().protocol(), ec);
    if (ec) continue;

    const std::string transaction = "athenasipchk";
    socket.send_to(boost::asio::buffer(stun::binding_request(transaction)), server.endpoint(), 0, ec);
    if (ec) continue;

    std::string answer(2048, '\0');
    boost::asio::ip::udp::endpoint from;
    std::optional<stun::Mapped> mapped;
    socket.async_receive_from(boost::asio::buffer(answer), from, [&](const boost::system::error_code& received, std::size_t size) {
      if (received) return;
      answer.resize(size);
      mapped = stun::binding_success(answer);
    });
    io.run_for(std::chrono::seconds(3));

    if (!mapped || mapped->transaction_id != transaction) continue;

    const auto seen = mapped->address.to_string();
    const auto source = "stun:" + host + ":" + std::to_string(port);

    // A router that hairpins answers a request to its own public name from its inside address: the server saw
    // this node from inside the network, which says nothing about the public address.
    if (mapped->address.is_v4() && Util::is_ipv4_private(seen)) {
      return line(true, "public address",
                  (configured.empty() ? std::string("not configured, and ") : configured + " (sip.public_address), unverified: ") + source +
                      " answered from inside the network (" + seen + "), as a router that hairpins does; check from outside");
    }

    if (configured.empty()) return line(true, "public address", seen + " according to " + source + "; set sip.public_address to advertise it");

    // sip.public_address may be a name: it matches if it resolves to what the server saw.
    bool matches = configured == seen;
    if (!matches) {
      for (const auto& entry : resolver.resolve(configured, "", ec)) matches = matches || entry.endpoint().address() == mapped->address;
    }

    if (matches) return line(true, "public address", configured + ", as " + source + " sees it");
    return line(false, "public address", "sip.public_address is " + configured + " but " + source + " sees " + seen);
  }

  return line(false, "public address", "no stun: server in http.api.ice_servers answered");
}

}  // namespace

std::vector<CheckLine> check(std::shared_ptr<loggers::Logger> logger, std::shared_ptr<Config> config, const ConnectAndWait& connect_and_wait,
                             const servers::PeerTransport& transport) {
  std::vector<CheckLine> lines;

  // Held open for the trunks, read below.
  auto datastore = datastores::Datastore::create_driver(logger, config->db_url);
  lines.push_back(check_plugin("datastore", config->db_url, datastore, config, connect_and_wait, true));
  const auto datastore_open = datastore && lines.back().ok;

  // Node statuses are retained on the bus, so listening briefly discovers the peers.
  auto nodes = std::make_shared<NodeDirectory>();
  auto events = events::EventSystem::create_driver(logger, config->events_url);
  lines.push_back(check_plugin("events", config->events_url, events, config, connect_and_wait, true));

  if (events && lines.back().ok) {
    events->subscribe(
        detail::get_global_io_context().get_executor(), events::topics::node_status("+"),
        [nodes](std::string topic, std::string message) { nodes->observe(topic, message); }, [](plugins::Result<std::shared_ptr<events::Subscription>>) {});

    if (config->peers_enable) std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    events->close();
  }

  lines.push_back(check_plugin("media", config->media_url, media::MediaEngine::create_driver(logger, config->media_url), config, connect_and_wait));
  lines.push_back(check_policy(logger, config));

  // The node turns presence off on a datastore that cannot hold it (docs/design/presence.md); said here, before a
  // desk phone's key that never lights says it.
  if (datastore_open && config->presence_enable) {
    lines.push_back(datastore->supports_presence()
                        ? line(true, "presence", "the datastore holds subscriptions and publications")
                        : line(false, "presence",
                               datastore->describe() + " cannot hold presence, so the node will proxy SUBSCRIBE and PUBLISH instead; set "
                                                       "presence.enable: false to say so"));
  }

  if (datastore_open) {
    auto servers = dns::UdpResolver::servers_from("/etc/resolv.conf");
    auto locator = std::make_shared<dns::SipLocator>(std::make_shared<dns::UdpResolver>(logger, std::move(servers)));
    for (auto& trunk : check_trunks(datastore, locator)) lines.push_back(std::move(trunk));
    datastore->close();
  }

  // Every certificate a listener will load, so a missing file is found before a client is.
  if (config->tls_enable) lines.push_back(check_certificate(logger, "tls certificate", config->tls_cert_pem_filename, config->tls_key_pem_filename));
  if (config->websocket_enable && (config->websocket_tls || config->websocket_secure_port != 0)) {
    lines.push_back(check_certificate(logger, "websocket certificate", config->websocket_cert(), config->websocket_key()));
  }
  if (config->http_tls_enable) lines.push_back(check_certificate(logger, "http certificate", config->http_tls_cert(), config->http_tls_key()));

  if (config->peers_enable) {
    lines.push_back(check_cluster_certificate(*config));
    if (const auto fault = servers::tls::not_cluster_grade(config->peers_ca); !fault.empty()) {
      lines.push_back(line(false, "cluster CA", config->peers_ca + " - " + fault + "; " + servers::tls::kClusterGradeAdvice));
    }

    std::size_t peers = 0;
    for (const auto& node : nodes->list(std::chrono::seconds::max())) {
      if (node.id == config->sip_node_id || node.status != "ok" || node.cluster_address.empty() || node.cluster_port == 0) continue;

      lines.push_back(check_peer(*config, node, transport));
      peers++;
    }

    // Not a failure: the first node of a cluster has no peers.
    if (peers == 0) lines.push_back(line(true, "peers", "no other node has said it is up on the event bus"));

    // What the other nodes have found when they tried this one: its inter-node listener, and the address its
    // STUN servers see. A listener no peer reaches is not forwarded to, which is a failure; an address no peer
    // reached is only not advertised.
    std::vector<std::string> reached_listener;
    std::vector<std::string> missed_listener;
    std::vector<std::string> reached_address;
    for (const auto& node : nodes->list(std::chrono::seconds::max())) {
      if (node.id == config->sip_node_id) continue;
      for (const auto& [target, reached] : node.cluster_probes) {
        if (target == config->sip_node_id) (reached ? reached_listener : missed_listener).push_back(node.id);
      }
      for (const auto& [target, address] : node.reaches) {
        if (target == config->sip_node_id) reached_address.push_back(node.id + " at " + address);
      }
    }

    const auto joined = [](const std::vector<std::string>& items) {
      std::string out;
      for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
      return out;
    };

    if (!reached_listener.empty()) {
      lines.push_back(line(true, "reached by peers", joined(reached_listener) + " reach this node's inter-node listener"));
    } else if (!missed_listener.empty()) {
      lines.push_back(line(false, "reached by peers", joined(missed_listener) + " tried this node's inter-node listener and could not reach it"));
    }

    if (!reached_address.empty()) lines.push_back(line(true, "address verified", "reached by " + joined(reached_address)));
  }

  // The push services that accept RSA, as named exceptions to its refusal (servers/tls_policy.h).
  for (const auto& url : config->push_urls) {
    const auto scheme = Util::to_lower(types::URL(url).scheme);
    if (scheme == "apns") lines.push_back(warning("push apns", "APNs serves only RSA certificates; accepted from Apple's hosts as a named exception"));
    if (scheme == "fcm") {
      lines.push_back(warning("push fcm", "signs in with the RSA key Google issues (RS256), a named exception; Google publishes its public half"));
    }
    if (scheme == "webpush") {
      lines.push_back(warning("push webpush", "Mozilla's push service serves only RSA certificates; accepted from it as a named exception"));
    }
  }

  lines.push_back(check_address(*config));

  return lines;
}

std::vector<CheckLine> check_trunks(const std::shared_ptr<datastores::Datastore>& datastore, const std::shared_ptr<dns::SipLocator>& locator,
                                    const TrunkProbe& probe) {
  std::vector<CheckLine> lines;

  const auto listed = wait_for<std::vector<std::shared_ptr<types::Trunk>>>(
      [&datastore](plugins::Executor on, plugins::Handler<std::vector<std::shared_ptr<types::Trunk>>> handler) {
        datastore->trunk_list(std::move(on), std::move(handler));
      });
  if (!listed.ok) {
    if (listed.error.find("does not support") == std::string::npos) lines.push_back(line(false, "trunks", "cannot read them - " + listed.error));
    return lines;
  }

  for (const auto& trunk : listed.value) {
    const auto what = "trunk " + trunk->name;
    if (trunk->tls_allow_rsa) lines.push_back(warning(what, "accepts its carrier's RSA certificate (tls_allow_rsa); RSA is refused everywhere else"));

    const auto& next = trunk->proxy.empty() ? trunk->uri : trunk->proxy;
    const types::SIPUri uri(next);
    if (!uri.valid || uri.host.empty()) {
      lines.push_back(line(false, what, next + " does not parse"));
      continue;
    }

    const auto located = wait_for<std::vector<dns::Hop>>(
        [&locator, &uri](plugins::Executor on, plugins::Handler<std::vector<dns::Hop>> handler) { locator->locate(std::move(on), uri, std::move(handler)); });
    if (!located.ok) {
      lines.push_back(line(false, what, next + " - " + located.error));
    } else if (located.value.empty()) {
      lines.push_back(line(false, what, next + " - DNS gives nowhere to send it"));
    } else if (!probe) {
      std::string hops;
      for (const auto& hop : located.value) hops += (hops.empty() ? "" : ", ") + hop.transport + " " + hop.address + ":" + std::to_string(hop.port);
      lines.push_back(line(true, what, next + " - " + hops));
    } else {
      const auto& hop = located.value.front();
      const auto where = hop.transport + " " + hop.address + ":" + std::to_string(hop.port);
      const auto started = std::chrono::steady_clock::now();
      const auto answered = probe(*trunk, hop);
      const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
      lines.push_back(answered.ok ? line(true, what, where + " answered " + answered.value + " in " + std::to_string(took) + " ms")
                                  : line(false, what, where + " - " + answered.error));
    }
  }
  return lines;
}

plugins::Result<std::string> options_probe(const types::Trunk& trunk, const dns::Hop& hop) {
  using Answer = plugins::Result<std::string>;

  boost::system::error_code bad;
  const auto address = boost::asio::ip::make_address(hop.address, bad);
  if (bad) return Answer::failure(hop.address + " is not an address");

  const types::SIPUri target(trunk.uri);
  const auto request = [&](const std::string& transport, const std::string& sent_by) {
    std::string raw = "OPTIONS " + std::string(target.scheme == "sips" ? "sips:" : "sip:") + target.host + " SIP/2.0\r\n";
    raw += "Via: SIP/2.0/" + Util::to_upper(transport) + " " + sent_by + ";branch=z9hG4bK" + Util::generate_random_string("", 16) + ";rport\r\n";
    raw += "Max-Forwards: 70\r\n";
    raw += "From: <sip:athenasip-check@" + sent_by.substr(0, sent_by.rfind(':')) + ">;tag=" + Util::generate_random_string("", 10) + "\r\n";
    raw += "To: <" + std::string(target.scheme == "sips" ? "sips:" : "sip:") + target.host + ">\r\n";
    raw += "Call-ID: " + Util::generate_random_string("", 20) + "\r\nCSeq: 1 OPTIONS\r\nAccept: application/sdp\r\nContent-Length: 0\r\n\r\n";
    return raw;
  };
  const auto start_line = [](const std::string& response) {
    const auto end = response.find("\r\n");
    return response.substr(0, end).rfind("SIP/2.0 ", 0) == 0 ? response.substr(8, end - 8) : std::string();
  };
  const auto endpoint_name = [](const auto& endpoint) {
    const auto host = endpoint.address().is_v6() ? "[" + endpoint.address().to_string() + "]" : endpoint.address().to_string();
    return host + ":" + std::to_string(endpoint.port());
  };

  boost::asio::io_context io;
  std::string answer;
  boost::system::error_code failed = boost::asio::error::timed_out;

  if (hop.transport == "udp") {
    boost::asio::ip::udp::socket socket(io);
    const boost::asio::ip::udp::endpoint remote(address, hop.port);
    socket.open(remote.protocol(), bad);
    if (!bad) socket.connect(remote, bad);
    if (bad) return Answer::failure(bad.message());

    const auto sent = request("udp", endpoint_name(socket.local_endpoint()));
    std::array<char, 8192> buffer{};
    socket.async_receive(boost::asio::buffer(buffer), [&](boost::system::error_code ec, std::size_t size) {
      failed = ec;
      if (!ec) answer.assign(buffer.data(), size);
      io.stop();
    });

    // RFC 3261 17.1.2.2: sent again after T1, then doubling, until an answer.
    boost::asio::steady_timer again(io);
    auto interval = std::make_shared<std::chrono::milliseconds>(500);
    std::function<void()> send = [&]() {
      socket.send(boost::asio::buffer(sent), 0, bad);
      again.expires_after(*interval);
      *interval = std::min(*interval * 2, std::chrono::milliseconds(4000));
      again.async_wait([&](boost::system::error_code ec) {
        if (!ec) send();
      });
    };
    send();
    io.run_for(std::chrono::seconds(4));
  } else {
    boost::asio::ssl::context context(boost::asio::ssl::context::tls_client);
    const bool tls = hop.transport == "tls";
    if (tls) {
      servers::tls::harden(context);
      context.set_verify_mode(boost::asio::ssl::verify_peer);
      if (trunk.tls_ca.empty()) {
        context.set_default_verify_paths();
      } else {
        context.load_verify_file(trunk.tls_ca, bad);
        if (bad) return Answer::failure("cannot load " + trunk.tls_ca + " - " + bad.message());
      }
    }

    boost::asio::ssl::stream<tcp::socket> stream(io, context);
    if (tls) {
      // As the node connects: RSA refused unless the trunk accepts its carrier's.
      if (trunk.tls_allow_rsa) servers::tls::permit_rsa(stream.native_handle());
      stream.set_verify_callback(servers::tls::refusing_rsa(boost::asio::ssl::host_name_verification(target.host), trunk.tls_allow_rsa));
      SSL_set_tlsext_host_name(stream.native_handle(), target.host.c_str());
    }

    std::string sent;
    std::array<char, 8192> buffer{};
    std::function<void()> read = [&]() {
      const auto on_read = [&](boost::system::error_code ec, std::size_t size) {
        if (ec) {
          failed = ec;
          return io.stop();
        }
        answer.append(buffer.data(), size);
        if (answer.find("\r\n\r\n") != std::string::npos) {
          failed = {};
          return io.stop();
        }
        read();
      };
      if (tls) {
        stream.async_read_some(boost::asio::buffer(buffer), on_read);
      } else {
        stream.next_layer().async_read_some(boost::asio::buffer(buffer), on_read);
      }
    };
    const auto write = [&]() {
      sent = request(hop.transport, endpoint_name(stream.next_layer().local_endpoint()));
      const auto on_written = [&](boost::system::error_code ec, std::size_t) {
        if (ec) {
          failed = ec;
          return io.stop();
        }
        read();
      };
      if (tls) {
        boost::asio::async_write(stream, boost::asio::buffer(sent), on_written);
      } else {
        boost::asio::async_write(stream.next_layer(), boost::asio::buffer(sent), on_written);
      }
    };

    stream.next_layer().async_connect(tcp::endpoint(address, hop.port), [&](boost::system::error_code ec) {
      if (ec) {
        failed = ec;
        return io.stop();
      }
      if (!tls) return write();
      stream.async_handshake(boost::asio::ssl::stream_base::client, [&](boost::system::error_code ec) {
        if (ec) {
          failed = ec;
          return io.stop();
        }
        write();
      });
    });
    io.run_for(std::chrono::seconds(4));

    boost::system::error_code ignored;
    stream.next_layer().close(ignored);
  }

  if (failed == boost::asio::error::timed_out || (!failed && answer.empty())) return Answer::failure("no answer in 4 s");
  if (failed) return Answer::failure(failed.message());

  const auto status = start_line(answer);
  if (status.empty()) return Answer::failure("answered with something that is not a SIP response");
  return Answer::success(status);
}

std::string report(const std::vector<CheckLine>& lines) {
  std::size_t width = 0;
  for (const auto& entry : lines) width = std::max(width, entry.what.size());

  std::string out;
  for (const auto& entry : lines) {
    out += !entry.ok ? "FAIL  " : entry.warning ? "warn  " : "ok    ";
    out += entry.what + std::string(width - entry.what.size() + 2, ' ') + entry.detail + "\n";
  }
  return out;
}

bool passed(const std::vector<CheckLine>& lines) {
  for (const auto& entry : lines) {
    if (!entry.ok) return false;
  }
  return true;
}

}  // namespace athenasip::cli
