#pragma once

#include <pep/crypto/AsymmetricKey.hpp>

#include <openssl/types.h> // for X509

#include <chrono>
#include <optional>
#include <string>
#include <vector>

// Forward declarations of OpenSSL types that <openssl/types.h> doesn't provide. This header is included (indirectly) by many
// sources, so we avoid including <openssl/x509.h> here: it's costly to compile.
using X509_EXTENSION = struct X509_extension_st;
using X509_REQ = struct X509_req_st;

namespace pep {

class X509Certificate;

class X509Extension {
public:
  X509Extension(const X509Extension& other);
  X509Extension(X509Extension&& other) noexcept;
  ~X509Extension() noexcept;
  X509Extension& operator=(X509Extension other) noexcept;

  explicit X509Extension(X509_EXTENSION* extension) noexcept : raw_(extension) {}

  bool isCritical() const noexcept;
  std::string getName() const;
  std::string getValue() const;
private:
  X509_EXTENSION* raw_;
};

class X509CertificateSigningRequest {
 public:
  /// \brief Construct a CSR for the provided key pair, common name and organizational unit.
  /// \warning No check is performed on the provided data.
  X509CertificateSigningRequest(AsymmetricKeyPair& keyPair, const std::string& commonName, const std::string& organizationalUnit);
  X509CertificateSigningRequest(const X509CertificateSigningRequest& other);
  X509CertificateSigningRequest& operator=(X509CertificateSigningRequest other);
  X509CertificateSigningRequest(X509CertificateSigningRequest&& other) noexcept;
  ~X509CertificateSigningRequest();

  AsymmetricKey getPublicKey() const;
  std::optional<std::string> getCommonName() const;
  std::optional<std::string> getOrganizationalUnit() const;
  [[nodiscard]] std::vector<X509Extension> getExtensions() const;
  [[nodiscard]] bool verifySignature() const;
  std::string toPem() const;
  std::string toDer() const;

  static X509CertificateSigningRequest FromPem(const std::string& pem);
  static X509CertificateSigningRequest FromDer(const std::string& der);

  static X509CertificateSigningRequest CreateWithSubjectFromExistingCertificate(AsymmetricKeyPair& keyPair, const X509Certificate& certificate);

  /// \brief Generate a X509 certificate based on the CSR. As subject it will contain the common name returned by getCommonName() and the organizational unit returned by getOrganizationUnit(). Other fields will be ignored.
  /// \param caCert The issuer's certificate
  /// \param caPrivateKey Private key of the CA used to sign the certificate
  /// \param validityPeriod Period in seconds that certificate should be valid
  /// \return X509Certificate Newly generated certificate
  X509Certificate signCertificate(const X509Certificate& caCert, const AsymmetricKey& caPrivateKey, const std::chrono::seconds validityPeriod) const;

 private:
  // This will create a certificate signing request that does not have a subject yet, and therefore can't yet be signed.
  // Make sure to set a subject and sign the certificate, before using it or returning it from a public method/constructor.
  static X509CertificateSigningRequest MakeStub(AsymmetricKeyPair& keyPair);

  void sign(const AsymmetricKeyPair& keyPair);

  X509_REQ* csr_ = nullptr;

  explicit X509CertificateSigningRequest(X509_REQ& csr) noexcept : csr_(&csr) {} // Takes ownership
  std::optional<std::string> searchOIDinSubject(int nid) const;
};

}
