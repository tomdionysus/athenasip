//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "config.h"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "config_schema.h"
#include "util.h"

namespace athenasip {

Config::Config(std::shared_ptr<Logger> logger) { _logger = std::make_unique<LoggerScoped>("config", logger); }

bool Config::load_from_yaml(const std::string& filename) {
  try {
    return load(YAML::LoadFile(filename));
  } catch (const YAML::Exception& e) {
    _logger->error("Failed to parse YAML file: " + std::string(e.what()));
    return false;
  }
}

bool Config::load(const YAML::Node& config) {
  _root = config;

  // A misspelt key would otherwise leave its default in place without a word.
  for (const auto& unknown : unknown_config_keys(config, all_config_settings())) _logger->warn(unknown);

  // sip
  if (!config["sip"]) {
    _logger->error("The configuration is missing its 'sip' section");
    return false;
  }
  YAML::Node sip = config["sip"];

  if (sip["node_id"]) {
    sip_node_id = sip["node_id"].as<std::string>();
  } else {
    _logger->error("Missing 'sip.node_id'");
    return false;
  }

  if (sip["allow_unencrypted"]) sip_allow_unencrypted = sip["allow_unencrypted"].as<bool>();

  if (sip["forward_register"]) sip_forward_register = Util::to_lower(sip["forward_register"].as<std::string>());
  if (sip_forward_register != "subscribers" && sip_forward_register != "never") {
    _logger->error("'sip.forward_register' is '" + sip_forward_register + "': it is subscribers or never");
    return false;
  }

  for (const auto& [key, field] : std::initializer_list<std::pair<const char*, std::uint32_t*>>{{"flow_first_message_timeout", &sip_flow_first_message_timeout},
                                                                                                {"max_connections", &sip_max_connections},
                                                                                                {"max_connections_per_source", &sip_max_connections_per_source},
                                                                                                {"max_transactions", &sip_max_transactions}}) {
    if (!sip[key]) continue;
    try {
      *field = sip[key].as<std::uint32_t>();
    } catch (const std::exception& e) {
      _logger->error("Invalid value for 'sip." + std::string(key) + "': " + std::string(e.what()));
      return false;
    }
  }

  if (sip["flow_idle_timeout"]) {
    try {
      sip_flow_idle_timeout = sip["flow_idle_timeout"].as<std::uint32_t>();
    } catch (const std::exception& e) {
      _logger->error("Invalid value for 'sip.flow_idle_timeout': " + std::string(e.what()));
      return false;
    }
  }
  if (YAML::Node limits = sip["auth_limits"]) {
    const auto read = [&limits](const char* name, RateLimit& into) {
      YAML::Node limit = limits[name];
      if (!limit) return;
      if (limit["burst"]) into.burst = limit["burst"].as<std::uint32_t>();
      if (limit["per_minute"]) into.per_minute = limit["per_minute"].as<std::uint32_t>();
    };

    try {
      read("failures_source", sip_auth_failures_source);
      read("failures_aor", sip_auth_failures_aor);
      read("challenges_source", sip_auth_challenges_source);
      if (limits["ban_seconds"]) sip_auth_ban_seconds = limits["ban_seconds"].as<std::uint32_t>();
    } catch (const std::exception& e) {
      _logger->error(
          "Invalid 'sip.auth_limits': failures_source, failures_aor and challenges_source each take burst and per_minute, and "
          "ban_seconds is a number - " +
          std::string(e.what()));
      return false;
    }
  }

  if (sip["log_messages"]) sip_log_messages = sip["log_messages"].as<bool>();
  if (sip["public_address"]) sip_public_address = sip["public_address"].as<std::string>();

  if (sip["websocket_allowed_origins"]) {
    try {
      sip_websocket_allowed_origins = sip["websocket_allowed_origins"].as<std::vector<std::string>>();
    } catch (const std::exception&) {
      _logger->error("Invalid 'sip.websocket_allowed_origins': it is a list of origins, such as [\"https://console.example.com\"]");
      return false;
    }
  }

  if (sip["localnet"]) {
    try {
      sip_localnet = sip["localnet"].as<std::vector<std::string>>();
    } catch (const std::exception&) {
      _logger->error("Invalid 'sip.localnet': it is a list of prefixes, such as [\"192.168.0.0/16\"]");
      return false;
    }
  }
  if (!parse_localnet()) return false;
  if (sip["media_timeout"]) sip_media_timeout = sip["media_timeout"].as<uint32_t>();
  if (sip["max_call_duration"]) sip_max_call_duration = sip["max_call_duration"].as<uint32_t>();
  if (sip["require_session_timer"]) sip_require_session_timer = sip["require_session_timer"].as<bool>();

  if (sip["session_expires"]) {
    const auto configured = sip["session_expires"].as<uint32_t>();

    // RFC 4028 section 4: at least 90 seconds, and an inserted interval SHOULD NOT be under
    // 30 minutes. Zero means insert none.
    if (configured != 0 && configured < 90) {
      _logger->error("sip.session_expires must be at least 90 (RFC 4028) - keeping " + std::to_string(sip_session_expires));
    } else {
      if (configured != 0 && configured < 1800) _logger->warn("sip.session_expires below the 1800 RFC 4028 recommends for an inserted interval");
      sip_session_expires = configured;
    }
  }

  if (sip["session_min_se"]) {
    const auto configured = sip["session_min_se"].as<uint32_t>();

    // RFC 4028 section 8.1: the Min-SE a proxy quotes in a 422 MUST NOT be under 90 seconds.
    if (configured < 90) {
      _logger->error("sip.session_min_se must be at least 90 (RFC 4028) - keeping " + std::to_string(sip_session_min_se));
    } else {
      sip_session_min_se = configured;
    }
  }

  YAML::Node sip_timers = sip["timers"];
  if (sip_timers) try {
      if (sip_timers["t1_rtt_ms"]) sip_timer_t1_rtt_ms = sip_timers["t1_rtt_ms"].as<uint16_t>();
      if (sip_timers["t2_max_retransmit_interval_ms"]) sip_timer_t2_max_retransmit_interval_ms = sip_timers["t2_max_retransmit_interval_ms"].as<uint16_t>();
      if (sip_timers["t4_network_propagation_ms"]) sip_timer_t4_network_propagation_ms = sip_timers["t4_network_propagation_ms"].as<uint16_t>();
      if (sip_timers["a_invite_initial"]) sip_timer_a_invite_initial = sip_timers["a_invite_initial"].as<uint16_t>();
      if (sip_timers["b_invite_timeout"]) sip_timer_b_invite_timeout = sip_timers["b_invite_timeout"].as<uint16_t>();
      if (sip_timers["d_invite_duration"]) sip_timer_d_invite_duration = sip_timers["d_invite_duration"].as<uint16_t>();
      if (sip_timers["e_non_invite_initial"]) sip_timer_e_non_invite_initial = sip_timers["e_non_invite_initial"].as<uint16_t>();
      if (sip_timers["f_non_invite_timeout"]) sip_timer_f_non_invite_timeout = sip_timers["f_non_invite_timeout"].as<uint16_t>();
      if (sip_timers["g_server_invite_initial"]) sip_timer_g_server_invite_initial = sip_timers["g_server_invite_initial"].as<uint16_t>();
      if (sip_timers["h_server_invite_timeout"]) sip_timer_h_server_invite_timeout = sip_timers["h_server_invite_timeout"].as<uint16_t>();
      if (sip_timers["i_server_invite_duration"]) sip_timer_i_server_invite_duration = sip_timers["i_server_invite_duration"].as<uint16_t>();
      if (sip_timers["j_server_non_invite_duration"]) sip_timer_j_server_non_invite_duration = sip_timers["j_server_non_invite_duration"].as<uint16_t>();
      if (sip_timers["k_non_invite_duration"]) sip_timer_k_non_invite_duration = sip_timers["k_non_invite_duration"].as<uint16_t>();

      if (sip_timers["c_invite_proxy_ms"]) {
        const auto configured = sip_timers["c_invite_proxy_ms"].as<uint32_t>();

        // RFC 3261 16.6 step 11: timer C MUST be larger than 3 minutes.
        if (configured <= 180000) {
          _logger->error("sip.timers.c_invite_proxy_ms must be larger than 180000 - keeping " + std::to_string(sip_timer_c_invite_proxy_ms));
        } else {
          sip_timer_c_invite_proxy_ms = configured;
        }
      }
    } catch (const std::exception& e) {
      _logger->error("Invalid 'sip.timers': each is a number - " + std::string(e.what()));
      return false;
    }

  // Review finding 38: a T1 of 0 makes Timer A re-arm at 0 ms, a busy loop of retransmissions; a T2 below T1 breaks
  // the backoff (RFC 3261 17.1.2.2); a zero retransmit or timeout multiplier does the same to its timer. D, I, J and
  // K may be 0, as on a reliable transport.
  for (const auto& [name, value, minimum] : std::initializer_list<std::tuple<const char*, std::uint32_t, std::uint32_t>>{
           {"t1_rtt_ms", sip_timer_t1_rtt_ms, 1},
           {"t2_max_retransmit_interval_ms", sip_timer_t2_max_retransmit_interval_ms, sip_timer_t1_rtt_ms},
           {"t4_network_propagation_ms", sip_timer_t4_network_propagation_ms, 1},
           {"a_invite_initial", sip_timer_a_invite_initial, 1},
           {"b_invite_timeout", sip_timer_b_invite_timeout, 1},
           {"e_non_invite_initial", sip_timer_e_non_invite_initial, 1},
           {"f_non_invite_timeout", sip_timer_f_non_invite_timeout, 1},
           {"g_server_invite_initial", sip_timer_g_server_invite_initial, 1},
           {"h_server_invite_timeout", sip_timer_h_server_invite_timeout, 1}}) {
    if (value < minimum) {
      _logger->error("'sip.timers." + std::string(name) + "' is " + std::to_string(value) + ": it is at least " + std::to_string(minimum) +
                     (std::string(name).rfind("t2", 0) == 0 ? " (T2 is never below T1)" : ""));
      return false;
    }
  }

  if (sip["connect_timeout_ms"]) sip_connect_timeout_ms = sip["connect_timeout_ms"].as<uint32_t>();

  // tls
  YAML::Node tls = config["tls"];
  if (tls) {
    if (tls["enable"])
      tls_enable = tls["enable"].as<bool>();
    else
      tls_enable = true;

    if (tls["address"])
      tls_address = tls["address"].as<std::string>();
    else
      tls_address = "0.0.0.0";

    if (tls["port"]) {
      try {
        tls_port = tls["port"].as<uint16_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'tls.port': " + std::string(e.what()));
        return false;
      }
    } else if (tls_enable) {
      // A port is required only when the listener is enabled. The same holds for tcp, udp
      // and websocket below.
      _logger->error("Missing 'tls.port'");
      return false;
    } else {
      tls_port = 5061;
    }

    if (tls["cert_pem_filename"])
      tls_cert_pem_filename = tls["cert_pem_filename"].as<std::string>();
    else {
      _logger->warn("Missing 'tls.cert_pem_filename'");
      tls_cert_pem_filename.clear();
    }

    if (tls["key_pem_filename"])
      tls_key_pem_filename = tls["key_pem_filename"].as<std::string>();
    else {
      _logger->warn("Missing 'tls.key_pem_filename'");
      tls_key_pem_filename.clear();
    }
  }

  // tcp
  YAML::Node tcp = config["tcp"];
  if (tcp) {
    if (tcp["enable"])
      tcp_enable = tcp["enable"].as<bool>();
    else
      tcp_enable = true;

    if (tcp["address"])
      tcp_address = tcp["address"].as<std::string>();
    else
      tcp_address = "0.0.0.0";

    if (tcp["port"]) {
      try {
        tcp_port = tcp["port"].as<uint16_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'tcp.port': " + std::string(e.what()));
        return false;
      }
    } else if (tcp_enable) {
      _logger->error("Missing 'tcp.port'");
      return false;
    } else {
      tcp_port = 5060;
    }
  }

  // udp
  YAML::Node udp = config["udp"];
  if (udp) {
    if (udp["enable"])
      udp_enable = udp["enable"].as<bool>();
    else
      udp_enable = true;

    if (udp["address"])
      udp_address = udp["address"].as<std::string>();
    else
      udp_address = "0.0.0.0";

    if (udp["port"]) {
      try {
        udp_port = udp["port"].as<uint16_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'udp.port': " + std::string(e.what()));
        return false;
      }
    } else if (udp_enable) {
      _logger->error("Missing 'udp.port'");
      return false;
    } else {
      udp_port = 5060;
    }
  }

  // websocket
  YAML::Node websocket = config["websocket"];
  if (websocket) {
    if (websocket["enable"])
      websocket_enable = websocket["enable"].as<bool>();
    else
      websocket_enable = true;

    if (websocket["address"])
      websocket_address = websocket["address"].as<std::string>();
    else
      websocket_address = "0.0.0.0";

    if (websocket["port"]) {
      try {
        websocket_port = websocket["port"].as<uint16_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'websocket.port': " + std::string(e.what()));
        return false;
      }
    } else if (websocket_enable) {
      _logger->error("Missing 'websocket.port'");
      return false;
    } else {
      websocket_port = 9500;
    }

    if (websocket["tls"]) websocket_tls = websocket["tls"].as<bool>();

    if (websocket["secure_port"]) {
      try {
        websocket_secure_port = websocket["secure_port"].as<std::uint16_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'websocket.secure_port': " + std::string(e.what()));
        return false;
      }
    }

    if (websocket_secure_port != 0 && websocket_secure_port == websocket_port) {
      _logger->error("'websocket.secure_port' is the same as 'websocket.port': the secure listener is a second one, on a port of its own");
      return false;
    }

    if (websocket["cert_pem_filename"]) websocket_cert_pem_filename = websocket["cert_pem_filename"].as<std::string>();
    if (websocket["key_pem_filename"]) websocket_key_pem_filename = websocket["key_pem_filename"].as<std::string>();

    // Never fall back to ws:// when wss was asked for. An empty certificate is the tls section's.
    if (websocket_tls && (websocket_cert().empty() || websocket_key().empty())) {
      _logger->error("'websocket.tls' is set but there is no certificate and key for it: set them in the websocket section or the tls section");
      return false;
    }
  }

  if (!sip_allow_unencrypted) {
    for (const auto& [name, plain] :
         {std::pair<const char*, bool>{"udp", udp_enable}, {"tcp", tcp_enable}, {"websocket", websocket_enable && !websocket_tls}}) {
      if (!plain) continue;
      _logger->error(std::string("'sip.allow_unencrypted' is false but the plain '") + name + "' listener is enabled");
      return false;
    }
  }

  // datastore
  YAML::Node datastore = config["datastore"];
  if (datastore) {
    if (datastore["url"]) {
      db_url = datastore["url"].as<std::string>();
    } else {
      _logger->error("Missing 'datastore.url'");
      return false;
    }
  }

  // events
  YAML::Node events = config["events"];
  if (events) {
    if (events["url"]) {
      events_url = events["url"].as<std::string>();
    } else {
      _logger->error("Missing 'events.url'");
      return false;
    }

    if (events["status_interval"]) events_status_interval = events["status_interval"].as<std::uint32_t>();
  }

  // media
  YAML::Node media = config["media"];
  if (media) {
    if (media["url"]) media_url = media["url"].as<std::string>();
  }

  // policy
  if (YAML::Node policy = config["policy"]; policy && policy["url"]) policy_url = policy["url"].as<std::string>();

  // plugins
  if (YAML::Node plugins = config["plugins"]; plugins && plugins["path"]) {
    try {
      if (plugins["path"].IsSequence()) {
        plugins_path = plugins["path"].as<std::vector<std::string>>();
      } else {
        plugins_path = {plugins["path"].as<std::string>()};
      }
    } catch (const std::exception& e) {
      _logger->error("Invalid 'plugins.path': " + std::string(e.what()));
      return false;
    }
  }

  // push
  if (YAML::Node push = config["push"]) {
    try {
      if (push["urls"]) push_urls = push["urls"].as<std::vector<std::string>>();
      if (push["timeout"]) push_timeout = push["timeout"].as<std::uint32_t>();
      if (push["refresh"]) push_refresh = push["refresh"].as<std::uint32_t>();
    } catch (const std::exception& e) {
      _logger->error("Invalid 'push' section: " + std::string(e.what()));
      return false;
    }

    if (push_timeout == 0 || push_timeout > 30) {
      _logger->error("'push.timeout' is " + std::to_string(push_timeout) + ": it must be 1 to 30 seconds, inside timer F (RFC 8599 5.6.2)");
      return false;
    }

    if (push_refresh <= 120) {
      _logger->error("'push.refresh' is " + std::to_string(push_refresh) + ": it must be over 120 seconds (RFC 8599 5.5)");
      return false;
    }
  }

  // public_port, for each listener.
  for (const auto& [name, field] : std::initializer_list<std::pair<const char*, std::uint16_t*>>{
           {"udp", &udp_public_port}, {"tcp", &tcp_public_port}, {"tls", &tls_public_port}, {"websocket", &websocket_public_port}}) {
    if (!config[name] || !config[name]["public_port"]) continue;
    try {
      *field = config[name]["public_port"].as<std::uint16_t>();
    } catch (const std::exception&) {
      _logger->error(std::string("Invalid '") + name + ".public_port': it is a port number");
      return false;
    }
  }

  // peers: SIP between nodes, mutual TLS under the cluster CA (Decisions, 2026-11-30). Named as Dannan names a
  // listener's settings, so `cluster:` is left to Dannan's node. The section's keys before 2026-11-30, under
  // `cluster:`, are still read when there is no `peers:`, each with a warning naming its new key.
  YAML::Node peers = config["peers"];
  YAML::Node legacy = config["cluster"];
  struct Moved {
    const char* old_key;
    const char* new_key;
  };
  static constexpr Moved kMoved[] = {
      {"enable", "peers.enable"}, {"address", "peers.listen.address"}, {"port", "peers.listen.port"}, {"advertise", "peers.listen.advertise"},
      {"ca", "peers.tls.ca"},     {"cert", "peers.tls.certificate"},   {"key", "peers.tls.key"}};
  try {
    if (legacy && legacy.IsMap()) {
      for (const auto& moved : kMoved) {
        if (!legacy[moved.old_key]) continue;
        if (peers) {
          _logger->warn(std::string("cluster.") + moved.old_key + " is ignored beside peers:; it is " + moved.new_key + " now");
          continue;
        }
        _logger->warn(std::string("cluster.") + moved.old_key + " has moved to " + moved.new_key + "; read from cluster: until it is moved");
      }
      if (!peers) {
        if (legacy["enable"]) peers_enable = legacy["enable"].as<bool>();
        if (legacy["address"]) peers_address = legacy["address"].as<std::string>();
        if (legacy["port"]) peers_port = legacy["port"].as<std::uint16_t>();
        if (legacy["advertise"]) peers_advertise = legacy["advertise"].as<std::string>();
        if (legacy["ca"]) peers_ca = legacy["ca"].as<std::string>();
        if (legacy["cert"]) peers_certificate = legacy["cert"].as<std::string>();
        if (legacy["key"]) peers_key = legacy["key"].as<std::string>();
      }
    }

    if (peers) {
      if (peers["enable"]) peers_enable = peers["enable"].as<bool>();
      if (YAML::Node listen = peers["listen"]) {
        if (listen["address"]) peers_address = listen["address"].as<std::string>();
        if (listen["port"]) peers_port = listen["port"].as<std::uint16_t>();
        if (listen["advertise"]) peers_advertise = listen["advertise"].as<std::string>();
      }
      if (YAML::Node tls = peers["tls"]) {
        if (tls["ca"]) peers_ca = tls["ca"].as<std::string>();
        if (tls["certificate"]) peers_certificate = tls["certificate"].as<std::string>();
        if (tls["key"]) peers_key = tls["key"].as<std::string>();
      }
    }
  } catch (const std::exception& e) {
    _logger->error("Invalid 'peers' section: " + std::string(e.what()));
    return false;
  }

  // SIP between nodes is mutual TLS or nothing.
  if (peers_enable && (peers_ca.empty() || peers_certificate.empty() || peers_key.empty())) {
    _logger->error("peers needs tls.ca, tls.certificate and tls.key: athenasip --ca-init and --ca-node make them (docs/certificates.md)");
    return false;
  }

  // behaviour. An unknown value stops the node rather than being ignored.
  YAML::Node behaviour_section = config["behaviour"];
  if (behaviour_section) {
    try {
      if (behaviour_section["media_anchor"]) behaviour.anchor = behaviour_section["media_anchor"].as<bool>();
    } catch (const std::exception& e) {
      _logger->error("Invalid value for 'behaviour.media_anchor': " + std::string(e.what()));
      return false;
    }

    if (behaviour_section["media_profile"]) {
      const auto named = behaviour_section["media_profile"].as<std::string>();
      const auto profiles = types::MediaPolicy::parse_profiles(named);
      if (!profiles) {
        _logger->error("Unknown 'behaviour.media_profile' '" + named + "': it is one of mirror, transport, webrtc, rtp or srtp");
        return false;
      }
      behaviour.profiles = *profiles;
    }

    if (behaviour_section["dtmf"]) {
      const auto named = behaviour_section["dtmf"].as<std::string>();
      const auto dtmf = types::MediaPolicy::parse_dtmf(named);
      if (!dtmf) {
        _logger->error("Unknown 'behaviour.dtmf' '" + named + "': it is one of auto, rfc4733, info or inband");
        return false;
      }
      behaviour.dtmf = *dtmf;
    }

    if (behaviour_section["qualify_interval"]) {
      std::int64_t seconds = -1;
      try {
        seconds = behaviour_section["qualify_interval"].as<std::int64_t>();
      } catch (const std::exception&) {
      }

      if (!types::Behaviour::valid_qualify_interval(seconds)) {
        _logger->error("Invalid 'behaviour.qualify_interval': it is 0 for never, or seconds from " + std::to_string(types::Behaviour::kQualifyMinimum) +
                       " to " + std::to_string(types::Behaviour::kQualifyMaximum));
        return false;
      }
      behaviour_qualify_interval = static_cast<std::uint32_t>(seconds);
    }

    try {
      if (behaviour_section["rewrite_contact"]) behaviour_rewrite_contact = behaviour_section["rewrite_contact"].as<bool>();
    } catch (const std::exception&) {
      _logger->error("Invalid 'behaviour.rewrite_contact': it is true or false");
      return false;
    }
  }

  // log
  if (YAML::Node log = config["log"]) {
    try {
      if (log["level"]) {
        const auto level = Util::to_lower(log["level"].as<std::string>());
        if (level == "debug" || level == "all") {
          log_level = loggers::LogLevel::DEBUG;
        } else if (level == "info") {
          log_level = loggers::LogLevel::INFO;
        } else if (level == "warn") {
          log_level = loggers::LogLevel::WARN;
        } else if (level == "error") {
          log_level = loggers::LogLevel::ERROR;
        } else {
          _logger->error("Invalid 'log.level': " + level + " - it is all, debug, info, warn or error");
          return false;
        }
      }

      if (log["format"]) {
        const auto format = Util::to_lower(log["format"].as<std::string>());
        if (format == "text") {
          log_format = loggers::LogFormat::Text;
        } else if (format == "json") {
          log_format = loggers::LogFormat::Json;
        } else {
          _logger->error("Invalid 'log.format': " + format + " - it is text or json");
          return false;
        }
      }
    } catch (const std::exception& e) {
      _logger->error("Invalid 'log' section: " + std::string(e.what()));
      return false;
    }
  }

  // presence
  if (YAML::Node presence = config["presence"]) {
    try {
      if (presence["enable"]) presence_enable = presence["enable"].as<bool>();
      if (presence["min_expires"]) presence_min_expires = presence["min_expires"].as<std::uint32_t>();
      if (presence["max_expires"]) presence_max_expires = presence["max_expires"].as<std::uint32_t>();
      if (presence["reconcile"]) presence_reconcile = presence["reconcile"].as<std::uint32_t>();
    } catch (const std::exception& e) {
      _logger->error("Invalid 'presence' section: " + std::string(e.what()));
      return false;
    }

    if (presence_min_expires == 0 || presence_max_expires < presence_min_expires) {
      _logger->error("'presence.min_expires' must be at least 1 and no more than 'presence.max_expires'");
      return false;
    }
  }

  // calls
  if (YAML::Node calls = config["calls"]) {
    try {
      if (calls["history_retention"]) calls_history_retention = calls["history_retention"].as<std::uint32_t>();
    } catch (const std::exception& e) {
      _logger->error("Invalid value for 'calls.history_retention': " + std::string(e.what()));
      return false;
    }
  }

  // http
  YAML::Node http = config["http"];
  if (http) {
    // Plain HTTP carries passwords and session tokens in clear, so unless told otherwise it is only for this host
    // (review finding 28); HTTPS is for anyone, so its default is every interface.
    const bool address_given = static_cast<bool>(http["address"]);
    http_address = address_given ? http["address"].as<std::string>() : "127.0.0.1";

    if (http["port"]) {
      try {
        http_port = http["port"].as<uint16_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'http.port': " + std::string(e.what()));
        return false;
      }
    } else {
      _logger->error("Missing 'http.port'");
      return false;
    }

    if (http["allowed_origins"]) {
      const std::string expected = "a list of origins as a browser sends them, such as [\"https://console.example.com\"]";
      try {
        http_allowed_origins = http["allowed_origins"].as<std::vector<std::string>>();
      } catch (const std::exception&) {
        _logger->error("Invalid 'http.allowed_origins': it is " + expected);
        return false;
      }

      // One that no browser would send allows nobody, and "*" would allow every site.
      for (const auto& origin : http_allowed_origins) {
        if (!Util::is_web_origin(origin)) {
          _logger->error("Invalid 'http.allowed_origins' entry '" + origin + "': it is " + expected);
          return false;
        }
      }
    }

    if (YAML::Node http_tls = http["tls"]) {
      try {
        if (http_tls["enable"]) http_tls_enable = http_tls["enable"].as<bool>();
        if (http_tls["address"]) http_tls_address = http_tls["address"].as<std::string>();
        if (http_tls["port"]) http_tls_port = http_tls["port"].as<std::uint16_t>();
        if (http_tls["cert_pem_filename"]) http_tls_cert_pem_filename = http_tls["cert_pem_filename"].as<std::string>();
        if (http_tls["key_pem_filename"]) http_tls_key_pem_filename = http_tls["key_pem_filename"].as<std::string>();
      } catch (const std::exception& e) {
        _logger->error("Invalid 'http.tls' section: " + std::string(e.what()));
        return false;
      }
    }

    if (http_tls_address.empty()) http_tls_address = address_given ? http_address : "0.0.0.0";

    if (http_tls_enable && (http_tls_cert().empty() || http_tls_key().empty())) {
      _logger->error("'http.tls' needs a certificate and a key: cert_pem_filename and key_pem_filename here, or in the 'tls' section");
      return false;
    }

    YAML::Node http_api = http["api"];
    if (http_api) {
      if (http_api["enable"])
        http_api_enable = http_api["enable"].as<bool>();
      else
        http_api_enable = true;

      // Configured API tokens are not supported. A file that sets them is refused, not
      // ignored, so the operator learns why they cannot sign in.
      if (http_api["tokens"]) {
        _logger->error(
            "'http.api.tokens' is no longer supported: configured API tokens were removed. Delete it, create an administrator with "
            "`athenasip --add-user NAME` on this host, and sign in as that user");
        return false;
      }

      try {
        if (http_api["session_lifetime"]) http_api_session_lifetime = http_api["session_lifetime"].as<std::uint32_t>();
        if (http_api["session_idle"]) http_api_session_idle = http_api["session_idle"].as<std::uint32_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'http.api.session_lifetime' or 'http.api.session_idle': " + std::string(e.what()));
        return false;
      }

      if (YAML::Node limits = http_api["rate_limits"]) {
        const auto read = [&limits](const char* name, RateLimit& into) {
          YAML::Node limit = limits[name];
          if (!limit) return;
          if (limit["burst"]) into.burst = limit["burst"].as<std::uint32_t>();
          if (limit["per_minute"]) into.per_minute = limit["per_minute"].as<std::uint32_t>();
        };

        try {
          read("open", http_api_limit_open);
          read("login_source", http_api_limit_login_source);
          read("login_user", http_api_limit_login_user);
          read("session", http_api_limit_session);
        } catch (const std::exception& e) {
          _logger->error("Invalid 'http.api.rate_limits': each of open, login_source, login_user and session takes burst and per_minute - " +
                         std::string(e.what()));
          return false;
        }
      }

      if (http_api_session_lifetime == 0) {
        _logger->error("'http.api.session_lifetime' cannot be zero: a session the datastore cannot expire is not one it can hold");
        return false;
      }

      // Only a warning: the session still ends, at its absolute lifetime.
      if (http_api_session_idle > http_api_session_lifetime) {
        _logger->warn("'http.api.session_idle' is longer than 'http.api.session_lifetime', so nothing will ever expire on idle");
      }

      YAML::Node ice = http_api["ice_servers"];
      if (ice && ice.IsSequence()) {
        for (const auto& entry : ice) {
          IceServer server;

          if (entry.IsScalar())
            server.url = entry.as<std::string>();
          else if (entry["url"])
            server.url = entry["url"].as<std::string>();

          if (server.url.empty()) {
            _logger->error("Ignoring an 'http.api.ice_servers' entry with no url");
            continue;
          }

          ice_servers.push_back(std::move(server));
        }
      }

      if (http_api["turn_shared_secret"]) turn_shared_secret = http_api["turn_shared_secret"].as<std::string>();

      try {
        if (http_api["turn_credential_ttl"]) turn_credential_ttl = http_api["turn_credential_ttl"].as<std::uint32_t>();
      } catch (const std::exception& e) {
        _logger->error("Invalid value for 'http.api.turn_credential_ttl': " + std::string(e.what()));
        return false;
      }

      if (turn_credential_ttl == 0) {
        _logger->error("'http.api.turn_credential_ttl' cannot be zero: a credential that has already expired is not one a client can use");
        return false;
      }

      // A browser cannot use a turn: URL without a credential, so warn at startup.
      const auto wants_turn = std::any_of(ice_servers.begin(), ice_servers.end(),
                                          [](const IceServer& server) { return server.url.rfind("turn:", 0) == 0 || server.url.rfind("turns:", 0) == 0; });

      if (wants_turn && turn_shared_secret.empty()) {
        _logger->warn("'http.api.ice_servers' names a TURN server with no 'http.api.turn_shared_secret', so clients get a URL they cannot authenticate to");
      }
    }

    YAML::Node http_files = http["files"];
    if (http_files) {
      if (http_files["enable"])
        http_files_enable = http_files["enable"].as<bool>();
      else
        http_files_enable = true;

      if (http_files["path"]) http_files_path = http_files["path"].as<std::string>();
      if (http_files["spa"]) http_files_spa = http_files["spa"].as<bool>();
    }
  }

  return true;
}

YAML::Node Config::plugin_root(const std::string& kind, const std::string& name) const {
  if (!_root || !_root[kind]) {
    return YAML::Node(YAML::NodeType::Undefined);
  }

  const YAML::Node section = _root[kind][name];
  if (!section) {
    return YAML::Node(YAML::NodeType::Undefined);
  }

  return section;
}

namespace {

// Copies a kind's plugin sections through from the document, skipping the keys in `mine`,
// which the server has already emitted from its own fields.
void emit_plugin_sections(YAML::Emitter& out, const YAML::Node& root, const std::string& kind, const std::vector<std::string>& mine) {
  if (!root || !root[kind] || !root[kind].IsMap()) return;

  for (const auto& entry : root[kind]) {
    const auto name = entry.first.as<std::string>();

    if (std::find(mine.begin(), mine.end(), name) != mine.end()) continue;

    out << YAML::Key << name << YAML::Value << entry.second;
  }
}

}  // namespace

std::string Config::effective_yaml() const {
  YAML::Emitter out;

  out << YAML::BeginMap;

  out << YAML::Key << "sip" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "node_id" << YAML::Value << sip_node_id;
  out << YAML::Key << "public_address" << YAML::Value << sip_public_address;
  out << YAML::Key << "localnet" << YAML::Value << YAML::Flow << sip_localnet;
  out << YAML::Key << "websocket_allowed_origins" << YAML::Value << YAML::Flow << sip_websocket_allowed_origins;
  out << YAML::Key << "allow_unencrypted" << YAML::Value << sip_allow_unencrypted;
  out << YAML::Key << "forward_register" << YAML::Value << sip_forward_register;
  out << YAML::Key << "log_messages" << YAML::Value << sip_log_messages;
  out << YAML::Key << "session_expires" << YAML::Value << sip_session_expires;
  out << YAML::Key << "session_min_se" << YAML::Value << sip_session_min_se;
  out << YAML::Key << "require_session_timer" << YAML::Value << sip_require_session_timer;
  out << YAML::Key << "max_call_duration" << YAML::Value << sip_max_call_duration;
  out << YAML::Key << "media_timeout" << YAML::Value << sip_media_timeout;
  out << YAML::Key << "connect_timeout_ms" << YAML::Value << sip_connect_timeout_ms;
  out << YAML::Key << "flow_idle_timeout" << YAML::Value << sip_flow_idle_timeout;
  out << YAML::Key << "flow_first_message_timeout" << YAML::Value << sip_flow_first_message_timeout;
  out << YAML::Key << "max_connections" << YAML::Value << sip_max_connections;
  out << YAML::Key << "max_connections_per_source" << YAML::Value << sip_max_connections_per_source;
  out << YAML::Key << "max_transactions" << YAML::Value << sip_max_transactions;

  out << YAML::Key << "auth_limits" << YAML::Value << YAML::BeginMap;
  for (const auto& [name, limit] : std::initializer_list<std::pair<const char*, const RateLimit*>>{
           {"failures_source", &sip_auth_failures_source}, {"failures_aor", &sip_auth_failures_aor}, {"challenges_source", &sip_auth_challenges_source}}) {
    out << YAML::Key << name << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "burst" << YAML::Value << limit->burst;
    out << YAML::Key << "per_minute" << YAML::Value << limit->per_minute;
    out << YAML::EndMap;
  }
  out << YAML::Key << "ban_seconds" << YAML::Value << sip_auth_ban_seconds;
  out << YAML::EndMap;

  out << YAML::Key << "timers" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "t1_rtt_ms" << YAML::Value << sip_timer_t1_rtt_ms;
  out << YAML::Key << "t2_max_retransmit_interval_ms" << YAML::Value << sip_timer_t2_max_retransmit_interval_ms;
  out << YAML::Key << "t4_network_propagation_ms" << YAML::Value << sip_timer_t4_network_propagation_ms;
  out << YAML::Key << "a_invite_initial" << YAML::Value << sip_timer_a_invite_initial;
  out << YAML::Key << "b_invite_timeout" << YAML::Value << sip_timer_b_invite_timeout;
  out << YAML::Key << "d_invite_duration" << YAML::Value << sip_timer_d_invite_duration;
  out << YAML::Key << "e_non_invite_initial" << YAML::Value << sip_timer_e_non_invite_initial;
  out << YAML::Key << "f_non_invite_timeout" << YAML::Value << sip_timer_f_non_invite_timeout;
  out << YAML::Key << "g_server_invite_initial" << YAML::Value << sip_timer_g_server_invite_initial;
  out << YAML::Key << "h_server_invite_timeout" << YAML::Value << sip_timer_h_server_invite_timeout;
  out << YAML::Key << "i_server_invite_duration" << YAML::Value << sip_timer_i_server_invite_duration;
  out << YAML::Key << "j_server_non_invite_duration" << YAML::Value << sip_timer_j_server_non_invite_duration;
  out << YAML::Key << "k_non_invite_duration" << YAML::Value << sip_timer_k_non_invite_duration;
  out << YAML::Key << "c_invite_proxy_ms" << YAML::Value << sip_timer_c_invite_proxy_ms;
  out << YAML::EndMap;
  out << YAML::EndMap;

  const auto listener = [&out](const std::string& name, bool enable, const std::string& address, std::uint16_t port, std::uint16_t public_port) {
    out << YAML::Key << name << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "enable" << YAML::Value << enable;
    out << YAML::Key << "address" << YAML::Value << address;
    out << YAML::Key << "port" << YAML::Value << port;
    out << YAML::Key << "public_port" << YAML::Value << public_port;
  };

  listener("udp", udp_enable, udp_address, udp_port, udp_public_port);
  out << YAML::EndMap;

  listener("tcp", tcp_enable, tcp_address, tcp_port, tcp_public_port);
  out << YAML::EndMap;

  listener("tls", tls_enable, tls_address, tls_port, tls_public_port);
  out << YAML::Key << "cert_pem_filename" << YAML::Value << tls_cert_pem_filename;
  out << YAML::Key << "key_pem_filename" << YAML::Value << tls_key_pem_filename;
  out << YAML::EndMap;

  listener("websocket", websocket_enable, websocket_address, websocket_port, websocket_public_port);
  out << YAML::Key << "tls" << YAML::Value << websocket_tls;
  out << YAML::Key << "secure_port" << YAML::Value << websocket_secure_port;
  out << YAML::Key << "cert_pem_filename" << YAML::Value << websocket_cert_pem_filename;
  out << YAML::Key << "key_pem_filename" << YAML::Value << websocket_key_pem_filename;
  out << YAML::EndMap;

  out << YAML::Key << "datastore" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "url" << YAML::Value << db_url;
  emit_plugin_sections(out, _root, "datastore", {"url"});
  out << YAML::EndMap;

  out << YAML::Key << "events" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "url" << YAML::Value << events_url;
  out << YAML::Key << "status_interval" << YAML::Value << events_status_interval;
  emit_plugin_sections(out, _root, "events", {"url", "status_interval"});
  out << YAML::EndMap;

  out << YAML::Key << "media" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "url" << YAML::Value << media_url;
  emit_plugin_sections(out, _root, "media", {"url"});
  out << YAML::EndMap;

  out << YAML::Key << "policy" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "url" << YAML::Value << policy_url;
  emit_plugin_sections(out, _root, "policy", {"url"});
  out << YAML::EndMap;

  out << YAML::Key << "plugins" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "path" << YAML::Value << YAML::Flow << plugins_path;
  out << YAML::EndMap;

  out << YAML::Key << "push" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "urls" << YAML::Value << YAML::Flow << push_urls;
  out << YAML::Key << "timeout" << YAML::Value << push_timeout;
  out << YAML::Key << "refresh" << YAML::Value << push_refresh;
  emit_plugin_sections(out, _root, "push", {"urls", "timeout", "refresh"});
  out << YAML::EndMap;

  out << YAML::Key << "peers" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "enable" << YAML::Value << peers_enable;
  out << YAML::Key << "listen" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "address" << YAML::Value << peers_address;
  out << YAML::Key << "port" << YAML::Value << peers_port;
  out << YAML::Key << "advertise" << YAML::Value << peers_advertise;
  out << YAML::EndMap;
  out << YAML::Key << "tls" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "ca" << YAML::Value << peers_ca;
  out << YAML::Key << "certificate" << YAML::Value << peers_certificate;
  out << YAML::Key << "key" << YAML::Value << peers_key;
  out << YAML::EndMap;
  out << YAML::EndMap;

  out << YAML::Key << "behaviour" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "media_anchor" << YAML::Value << behaviour.anchor;
  out << YAML::Key << "media_profile" << YAML::Value << types::MediaPolicy::to_string(behaviour.profiles);
  out << YAML::Key << "dtmf" << YAML::Value << types::MediaPolicy::to_string(behaviour.dtmf);
  out << YAML::Key << "qualify_interval" << YAML::Value << behaviour_qualify_interval;
  out << YAML::Key << "rewrite_contact" << YAML::Value << behaviour_rewrite_contact;
  out << YAML::EndMap;

  out << YAML::Key << "log" << YAML::Value << YAML::BeginMap;
  const char* levels[] = {"debug", "info", "warn", "error"};
  out << YAML::Key << "level" << YAML::Value << levels[static_cast<int>(log_level)];
  out << YAML::Key << "format" << YAML::Value << (log_format == loggers::LogFormat::Json ? "json" : "text");
  out << YAML::EndMap;

  out << YAML::Key << "presence" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "enable" << YAML::Value << presence_enable;
  out << YAML::Key << "min_expires" << YAML::Value << presence_min_expires;
  out << YAML::Key << "max_expires" << YAML::Value << presence_max_expires;
  out << YAML::Key << "reconcile" << YAML::Value << presence_reconcile;
  out << YAML::EndMap;

  out << YAML::Key << "calls" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "history_retention" << YAML::Value << calls_history_retention;
  out << YAML::EndMap;

  out << YAML::Key << "http" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "address" << YAML::Value << http_address;
  out << YAML::Key << "port" << YAML::Value << http_port;
  out << YAML::Key << "allowed_origins" << YAML::Value << YAML::Flow << http_allowed_origins;

  out << YAML::Key << "tls" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "enable" << YAML::Value << http_tls_enable;
  out << YAML::Key << "address" << YAML::Value << http_tls_address;
  out << YAML::Key << "port" << YAML::Value << http_tls_port;
  out << YAML::Key << "cert_pem_filename" << YAML::Value << http_tls_cert();
  out << YAML::Key << "key_pem_filename" << YAML::Value << http_tls_key();
  out << YAML::EndMap;

  out << YAML::Key << "api" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "enable" << YAML::Value << http_api_enable;
  out << YAML::Key << "session_lifetime" << YAML::Value << http_api_session_lifetime;
  out << YAML::Key << "session_idle" << YAML::Value << http_api_session_idle;

  out << YAML::Key << "rate_limits" << YAML::Value << YAML::BeginMap;
  const auto emit_limit = [&out](const char* name, const RateLimit& limit) {
    out << YAML::Key << name << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "burst" << YAML::Value << limit.burst;
    out << YAML::Key << "per_minute" << YAML::Value << limit.per_minute;
    out << YAML::EndMap;
  };
  emit_limit("open", http_api_limit_open);
  emit_limit("login_source", http_api_limit_login_source);
  emit_limit("login_user", http_api_limit_login_user);
  emit_limit("session", http_api_limit_session);
  out << YAML::EndMap;

  out << YAML::Key << "ice_servers" << YAML::Value << YAML::BeginSeq;
  for (const auto& server : ice_servers) out << server.url;
  out << YAML::EndSeq;
  out << YAML::Key << "turn_shared_secret" << YAML::Value << turn_shared_secret;
  out << YAML::Key << "turn_credential_ttl" << YAML::Value << turn_credential_ttl;

  out << YAML::EndMap;

  out << YAML::Key << "files" << YAML::Value << YAML::BeginMap;
  out << YAML::Key << "enable" << YAML::Value << http_files_enable;
  out << YAML::Key << "path" << YAML::Value << http_files_path;
  out << YAML::Key << "spa" << YAML::Value << http_files_spa;
  out << YAML::EndMap;

  out << YAML::EndMap;
  out << YAML::EndMap;

  return std::string(out.c_str());
}

std::string Config::AdvertisedTransport::uri() const {
  return std::string(secure ? "sips:" : "sip:") + address + ":" + std::to_string(port) + ";transport=" + transport;
}

std::string Config::public_address() const {
  if (!sip_public_address.empty()) return sip_public_address;

  std::lock_guard<std::mutex> lock(_discovered->mutex);
  return _discovered->address;
}

void Config::discovered_address_set(std::string address) {
  std::lock_guard<std::mutex> lock(_discovered->mutex);
  _discovered->address = std::move(address);
}

std::vector<Config::AdvertisedTransport> Config::advertised_transports() const {
  std::vector<AdvertisedTransport> out;
  const auto public_address = this->public_address();

  const auto add = [this, &out, &public_address](const std::string& transport, const std::string& bind_address, std::uint16_t port, bool secure) {
    const auto public_port = public_port_for(transport);
    out.push_back(AdvertisedTransport{transport, public_address.empty() ? bind_address : public_address,
                                      !public_address.empty() && public_port != 0 ? public_port : port, secure});
  };

  if (udp_enable) add("udp", udp_address, udp_port, false);
  if (tcp_enable) add("tcp", tcp_address, tcp_port, false);
  if (tls_enable) add("tls", tls_address, tls_port, true);
  if (websocket_enable) add(websocket_tls ? "wss" : "ws", websocket_address, websocket_port, websocket_tls);

  // The secure_port listener. websocket.public_port applies only to the plain one.
  if (websocket_enable && !websocket_tls && websocket_secure_port != 0) {
    out.push_back(AdvertisedTransport{"wss", public_address.empty() ? websocket_address : public_address, websocket_secure_port, true});
  }

  return out;
}

std::vector<std::string> Config::own_origins() const {
  auto host = Util::to_lower(public_address());
  if (host.empty() || !websocket_enable) return {};
  if (host.find(':') != std::string::npos && host.front() != '[') host = "[" + host + "]";

  std::vector<std::string> out{"https://" + host};
  for (const auto& transport : advertised_transports()) {
    if (transport.transport != "ws" && transport.transport != "wss") continue;

    // An origin leaves out its scheme's default port (RFC 6454 6.2).
    const std::string origin = (transport.secure ? "https://" : "http://") + host;
    const bool is_default = transport.port == (transport.secure ? 443 : 80);
    out.push_back(is_default ? origin : origin + ":" + std::to_string(transport.port));
  }
  return out;
}

std::optional<Config::AdvertisedTransport> Config::advertised_peers() const {
  if (!peers_enable) return std::nullopt;

  const bool everywhere = peers_address.empty() || peers_address == "0.0.0.0" || peers_address == "::";

  std::string address = peers_advertise;
  if (address.empty()) address = everywhere && !public_address().empty() ? public_address() : peers_address;

  return AdvertisedTransport{"tls", address, peers_port, true};
}

// Each entry is a prefix or a bare address. Host bits are masked off, so 192.168.1.2/24
// means 192.168.1.0/24.
bool Config::parse_localnet() {
  _localnet_v4.clear();
  _localnet_v6.clear();

  for (const auto& entry : sip_localnet) {
    boost::system::error_code error;
    const auto slash = entry.find('/');

    if (slash == std::string::npos) {
      const auto address = boost::asio::ip::make_address(entry, error);
      if (!error && address.is_v4()) _localnet_v4.emplace_back(address.to_v4(), 32);
      if (!error && address.is_v6()) _localnet_v6.emplace_back(address.to_v6(), 128);
    } else if (entry.find(':') == std::string::npos) {
      const auto network = boost::asio::ip::make_network_v4(entry, error);
      if (!error) _localnet_v4.push_back(network.canonical());
    } else {
      const auto network = boost::asio::ip::make_network_v6(entry, error);
      if (!error) _localnet_v6.push_back(network.canonical());
    }

    if (error) {
      if (_logger) _logger->error("Invalid 'sip.localnet' entry '" + entry + "': it is a prefix such as 192.168.0.0/16, or an address");
      return false;
    }
  }

  return true;
}

bool Config::in_localnet(const boost::asio::ip::address& address) const {
  if (address.is_v4()) {
    const auto v4 = address.to_v4();
    for (const auto& network : _localnet_v4) {
      if (boost::asio::ip::make_network_v4(v4, network.prefix_length()).canonical() == network) return true;
    }
    return false;
  }

  const auto v6 = address.to_v6();
  if (v6.is_v4_mapped()) return in_localnet(boost::asio::ip::make_address_v4(boost::asio::ip::v4_mapped, v6));

  for (const auto& network : _localnet_v6) {
    if (boost::asio::ip::make_network_v6(v6, network.prefix_length()).canonical() == network) return true;
  }
  return false;
}

std::uint16_t Config::public_port_for(const std::string& transport) const {
  if (transport == "udp") return udp_public_port;
  if (transport == "tcp") return tcp_public_port;
  if (transport == "tls") return tls_public_port;
  if (transport == "ws" || transport == "wss") return websocket_public_port;
  return 0;
}

}  // namespace athenasip
