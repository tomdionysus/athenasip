//
// AthenaSIP - Secure, Minimal, Cloud-Native SIP Server
//
// Copyright (C) 2026 Tom Cully <mail@tomcully.com>
// Licensed under the GNU GPLv3 – see <https://www.gnu.org/licenses/gpl-3.0.html>
//
#pragma once

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

namespace athenasip {

// An EC P-256 authority and what it signs, as a public authority or a carrier has, and as a cluster's was until its
// certificates became ML-DSA-65. Files are named as the cluster CA's are: ca.crt, ca.key, NAME.crt, NAME.key.
class EcAuthority {
 public:
  explicit EcAuthority(std::filesystem::path directory) : _directory(std::move(directory)) {
    std::filesystem::create_directories(_directory);
    _certificate = _certify(_key.get(), "EC authority", nullptr, "");
    _write("ca", _certificate.get(), _key.get());
  }

  // `names` in OpenSSL's form: "DNS:sip.example.com,IP:127.0.0.1".
  void issue(const std::string& name, const std::string& names) {
    auto key = _new_key();
    auto certificate = _certify(key.get(), name, _certificate.get(), names);
    _write(name, certificate.get(), key.get());
  }

  std::string file(const std::string& name) const { return (_directory / name).string(); }

 private:
  using KeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
  using CertPtr = std::unique_ptr<X509, decltype(&X509_free)>;
  using FilePtr = std::unique_ptr<FILE, int (*)(FILE*)>;

  static KeyPtr _new_key() { return {EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "P-256"), EVP_PKEY_free}; }

  static void _extend(X509* certificate, X509* issuer, int nid, const std::string& value) {
    X509V3_CTX context;
    X509V3_set_ctx_nodb(&context);
    X509V3_set_ctx(&context, issuer, certificate, nullptr, nullptr, 0);
    if (auto* extension = X509V3_EXT_conf_nid(nullptr, &context, nid, value.c_str())) {
      X509_add_ext(certificate, extension, -1);
      X509_EXTENSION_free(extension);
    }
  }

  // Signed by this authority; self-signed, and an authority, with no issuer.
  CertPtr _certify(EVP_PKEY* key, const std::string& name, X509* issuer, const std::string& names) {
    CertPtr certificate(X509_new(), X509_free);
    X509_set_version(certificate.get(), 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate.get()), ++_serial);
    X509_gmtime_adj(X509_getm_notBefore(certificate.get()), -60);
    X509_gmtime_adj(X509_getm_notAfter(certificate.get()), 3600);
    X509_set_pubkey(certificate.get(), key);

    std::unique_ptr<X509_NAME, void (*)(X509_NAME*)> subject(X509_NAME_new(), X509_NAME_free);
    X509_NAME_add_entry_by_txt(subject.get(), "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(name.c_str()), -1, -1, 0);
    X509_set_subject_name(certificate.get(), subject.get());
    X509_set_issuer_name(certificate.get(), issuer != nullptr ? X509_get_subject_name(issuer) : subject.get());

    _extend(certificate.get(), issuer != nullptr ? issuer : certificate.get(), NID_basic_constraints,
            issuer != nullptr ? "critical,CA:FALSE" : "critical,CA:TRUE");
    if (!names.empty()) _extend(certificate.get(), issuer, NID_subject_alt_name, names);
    X509_sign(certificate.get(), _key.get(), EVP_sha256());
    return certificate;
  }

  void _write(const std::string& name, X509* certificate, EVP_PKEY* key) const {
    FilePtr certificate_file(std::fopen(file(name + ".crt").c_str(), "w"), std::fclose);
    PEM_write_X509(certificate_file.get(), certificate);
    FilePtr key_file(std::fopen(file(name + ".key").c_str(), "w"), std::fclose);
    PEM_write_PrivateKey(key_file.get(), key, nullptr, nullptr, 0, nullptr, nullptr);
  }

  std::filesystem::path _directory;
  long _serial = 0;
  KeyPtr _key = _new_key();
  CertPtr _certificate{nullptr, X509_free};
};

}  // namespace athenasip
