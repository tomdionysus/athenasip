//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#include "tls_policy.h"

#include <openssl/err.h>
#include <openssl/objects.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <functional>
#include <memory>

namespace athenasip::servers::tls {

namespace {

// TLS 1.2's suites: ephemeral ECDH for the key and an AEAD cipher, so recorded traffic stays sealed whatever later
// becomes of a certificate's key. TLS 1.3's suites are all of that kind already.
constexpr const char* kCiphers = "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-ECDSA-AES128-GCM-SHA256";
constexpr const char* kCiphersWithRsa =
    "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-ECDSA-AES128-GCM-SHA256:"
    "ECDHE-RSA-AES256-GCM-SHA384:ECDHE-RSA-CHACHA20-POLY1305:ECDHE-RSA-AES128-GCM-SHA256";

constexpr const char* kSignatures = "ECDSA+SHA256:ECDSA+SHA384:ECDSA+SHA512:ed25519:ed448";
constexpr const char* kSignaturesWithRsa =
    "ECDSA+SHA256:ECDSA+SHA384:ECDSA+SHA512:ed25519:ed448:"
    "rsa_pss_rsae_sha256:rsa_pss_rsae_sha384:rsa_pss_rsae_sha512:rsa_pss_pss_sha256:rsa_pss_pss_sha384:rsa_pss_pss_sha512:"
    "RSA+SHA256:RSA+SHA384:RSA+SHA512";

std::string subject_of(X509* certificate) {
  char name[512] = {};
  X509_NAME_oneline(X509_get_subject_name(certificate), name, sizeof(name));
  return name;
}

bool certificate_is_rsa(X509* certificate) { return certificate != nullptr && is_rsa(X509_get0_pubkey(certificate)); }

// Whether a certificate was signed with an RSA key: a cross-certificate from an RSA root, say.
bool signed_by_rsa(X509* certificate) {
  int digest = NID_undef;
  int key = NID_undef;
  if (certificate == nullptr || OBJ_find_sigid_algs(X509_get_signature_nid(certificate), &digest, &key) != 1) return false;
  return key == NID_rsaEncryption || key == NID_rsassaPss;
}

// The first fault found in a PEM file's certificates, in order; empty for none, or for a file that cannot be read.
std::string first_fault(const std::string& path, const std::function<std::string(X509*)>& fault) {
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_file(path.c_str(), "r"), BIO_free);
  if (!bio) {
    ERR_clear_error();
    return {};
  }

  std::string found;
  while (found.empty()) {
    std::unique_ptr<X509, decltype(&X509_free)> certificate(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr), X509_free);
    if (!certificate) break;
    found = fault(certificate.get());
  }
  // The end of the file reads as an error.
  ERR_clear_error();
  return found;
}

}  // namespace

bool RsaExceptions::allows(const std::string& host) const {
  for (const auto& allowed : hosts) {
    if (allowed.empty()) continue;
    if (allowed.front() == '.') {
      if (host == allowed.substr(1)) return true;
      if (host.size() > allowed.size() && host.compare(host.size() - allowed.size(), allowed.size(), allowed) == 0) return true;
    } else if (host == allowed) {
      return true;
    }
  }
  return false;
}

void harden(boost::asio::ssl::context& context) {
  context.set_options(boost::asio::ssl::context::default_workarounds | boost::asio::ssl::context::no_sslv2 | boost::asio::ssl::context::no_sslv3 |
                      boost::asio::ssl::context::no_tlsv1 | boost::asio::ssl::context::no_tlsv1_1 | boost::asio::ssl::context::single_dh_use);

  auto* native = context.native_handle();
  SSL_CTX_set_min_proto_version(native, TLS1_2_VERSION);
  SSL_CTX_set_cipher_list(native, kCiphers);
  SSL_CTX_set1_sigalgs_list(native, kSignatures);
  SSL_CTX_set1_client_sigalgs_list(native, kSignatures);
}

bool permit_rsa(SSL* ssl) { return SSL_set_cipher_list(ssl, kCiphersWithRsa) == 1 && SSL_set1_sigalgs_list(ssl, kSignaturesWithRsa) == 1; }

bool is_rsa(const EVP_PKEY* key) {
  if (key == nullptr) return false;
  const auto id = EVP_PKEY_get_base_id(key);
  return id == EVP_PKEY_RSA || id == EVP_PKEY_RSA_PSS;
}

std::string own_rsa(boost::asio::ssl::context& context) {
  auto* native = context.native_handle();

  // What this node serves: no RSA key, and no certificate signed by one, so a cross-certificate from an RSA root is
  // refused too and must be left out of the chain file.
  if (auto* certificate = SSL_CTX_get0_certificate(native); certificate != nullptr) {
    if (certificate_is_rsa(certificate)) return "the certificate " + subject_of(certificate) + " has an RSA key";
    if (signed_by_rsa(certificate)) return "the certificate " + subject_of(certificate) + " is signed with RSA";
  }

  STACK_OF(X509)* chain = nullptr;
  if (SSL_CTX_get0_chain_certs(native, &chain) == 1 && chain != nullptr) {
    for (int index = 0; index < sk_X509_num(chain); ++index) {
      auto* certificate = sk_X509_value(chain, index);
      if (certificate_is_rsa(certificate)) return "the chain's " + subject_of(certificate) + " has an RSA key";
      if (signed_by_rsa(certificate)) return "the chain's " + subject_of(certificate) + " is signed with RSA";
    }
  }

  if (is_rsa(SSL_CTX_get0_privatekey(native))) return "the private key is RSA";
  return {};
}

std::string rsa_in_file(const std::string& path, bool signatures) {
  return first_fault(path, [signatures](X509* certificate) -> std::string {
    if (certificate_is_rsa(certificate)) return subject_of(certificate) + " has an RSA key";
    if (signatures && signed_by_rsa(certificate)) return subject_of(certificate) + " is signed with RSA";
    return {};
  });
}

std::string not_cluster_grade(const std::string& path) {
  return first_fault(path, [](X509* certificate) -> std::string {
    if (certificate_is_rsa(certificate)) return subject_of(certificate) + " has an RSA key, and RSA is refused";
    if (signed_by_rsa(certificate)) return subject_of(certificate) + " is signed with RSA, and RSA is refused";

    const auto* key = X509_get0_pubkey(certificate);
    if (key == nullptr) return subject_of(certificate) + " has a key that cannot be read";
    if (EVP_PKEY_is_a(key, "ML-DSA-65") != 1) {
      const char* type = EVP_PKEY_get0_type_name(key);
      return subject_of(certificate) + " has an " + (type != nullptr ? type : "unknown") + " key";
    }
    if (const auto signature = X509_get_signature_nid(certificate); signature != NID_ML_DSA_65) {
      const char* type = OBJ_nid2sn(signature);
      return subject_of(certificate) + " is signed with " + (type != nullptr ? type : "an unknown algorithm");
    }
    return {};
  });
}

VerifyCallback refusing_rsa(VerifyCallback inner, bool allow_rsa) {
  return [inner = std::move(inner), allow_rsa](bool preverified, boost::asio::ssl::verify_context& verify) {
    const bool passed = inner ? inner(preverified, verify) : preverified;
    if (!passed || allow_rsa) return passed;

    // Called once for each certificate in the chain, the trust anchor included, so every key the chain rests on is seen.
    auto* store = verify.native_handle();
    if (certificate_is_rsa(X509_STORE_CTX_get_current_cert(store))) {
      X509_STORE_CTX_set_error(store, X509_V_ERR_APPLICATION_VERIFICATION);
      return false;
    }
    return true;
  };
}

VerifyCallback refusing_rsa() { return refusing_rsa(nullptr, false); }

}  // namespace athenasip::servers::tls
