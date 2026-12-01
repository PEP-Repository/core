#pragma once

#include <pep/crypto/AsymmetricKey.hpp>

#include <openssl/types.h> // for X509, X509_NAME

#include <chrono>
#include <compare>
#include <filesystem>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace pep {

class X509Certificate {
public:
  static constexpr const char* defaultSelfSignedCountryCode = "NL";
  static constexpr auto defaultSelfSignedValidity = std::chrono::hours(1);

  X509Certificate(const X509Certificate& other);
  X509Certificate(X509Certificate&& other) noexcept;
  ~X509Certificate() noexcept;
  X509Certificate& operator=(const X509Certificate& other);
  X509Certificate& operator=(X509Certificate&& other) noexcept;

  explicit X509Certificate(X509& cert) noexcept : raw_(&cert) {} // Takes ownership

  AsymmetricKey getPublicKey() const;
  std::optional<std::string> getCommonName() const;
  std::optional<std::string> getOrganizationalUnit() const;
  std::optional<std::string> getIssuerCommonName() const;
  std::optional<unsigned long> pathLengthConstraint() const; //NOLINT(google-runtime-int)

  bool hasBasicConstraints() const;
  bool hasDigitalSignatureKeyUsage() const;
  bool hasTLSServerEKU() const;
  bool isSelfSigned() const;

  [[nodiscard]] bool verifySubjectKeyIdentifier() const;
  [[nodiscard]] bool verifyAuthorityKeyIdentifier(const X509Certificate& issuerCert) const;

  std::chrono::sys_seconds getNotBefore() const;
  std::chrono::sys_seconds getNotAfter() const;
  bool isCurrentTimeInValidityPeriod() const;

  std::string toPem() const;
  std::string toDer() const;

  bool hasSameSubject(const X509Certificate& other) const;

  static X509Certificate FromPem(const std::string& pem);
  static X509Certificate FromDer(const std::string& der);
  static X509Certificate MakeSelfSigned(const AsymmetricKeyPair& keys, std::string_view organization, std::string_view commonName, std::string_view countryCode = defaultSelfSignedCountryCode, std::chrono::seconds validityPeriod = defaultSelfSignedValidity);

  std::strong_ordering operator<=>(const X509Certificate& other) const;
  // We have a non-defaulted operator<=>. Unfortunately, only a defaulted operator<=> comes with a synthesized operator==.
  // So we have to add it explicitly.
  // Furthermore, a defaulted operator== would bypass our operator<=>, so that would just compare the raw_ pointers.
  // We therefore implement it ourselves so we can explicitly call our custom operator<=>.
  bool operator==(const X509Certificate& other) const { return operator<=>(other) == std::strong_ordering::equal; };

 private:
  X509* raw_ = nullptr;

  [[nodiscard]] X509& raw() const noexcept; // Some of our "const" methods require the X509 structure to be mutable
  std::optional<std::string> searchOIDinSubject(int nid) const;

  static X509Certificate MakeUnsigned(const AsymmetricKey& publicKey, const X509_NAME& subjectName, std::chrono::seconds validityPeriod);
  void sign(const AsymmetricKey& caPrivateKey, const X509_NAME& caName);

  friend class X509CertificateChain;
  friend class X509CertificateSigningRequest;
};


using X509Certificates = std::list<X509Certificate>;

X509Certificates X509CertificatesFromPem(const std::string& in);
std::string X509CertificatesToPem(const X509Certificates& certificates);


class X509RootCertificates {
private:
  X509Certificates items_;

public:
  explicit X509RootCertificates(X509Certificates certificates);

  static X509RootCertificates FromFile(const std::filesystem::path& caCertFilePath);

  const X509Certificates& items() const noexcept { return items_; }
};


class X509CertificateChain {
private:
  X509Certificates certificates_;

public:
  X509CertificateChain(X509Certificates certificates);

  const X509Certificate& leaf() const;
  X509CertificateChain& operator/=(X509Certificate leaf);

  [[nodiscard]] bool verify(const X509RootCertificates& rootCAs) const;
  bool isCurrentTimeInValidityPeriod() const;
  bool certifiesPrivateKey(const AsymmetricKey& privateKey) const;

  // You should have no business accessing these methods unless you're serializing
  const X509Certificates& certificates() const& { return certificates_; }
  X509Certificates certificates()&& { return certificates_; }

  auto operator<=>(const X509CertificateChain&) const = default;
};

inline X509CertificateChain operator/(X509CertificateChain chain, X509Certificate leaf) { return chain /= std::move(leaf); }


class X509Identity {
private:
  AsymmetricKey privateKey_;
  X509CertificateChain certificateChain_;

public:
  X509Identity(AsymmetricKey privateKey, X509CertificateChain certificateChain);

  static X509Identity MakeSelfSigned(std::string_view organization, std::string_view commonName, std::string_view countryCode = X509Certificate::defaultSelfSignedCountryCode, std::chrono::seconds validityPeriod = X509Certificate::defaultSelfSignedValidity);

  const AsymmetricKey& getPrivateKey() const noexcept { return privateKey_; }
  const X509CertificateChain& getCertificateChain() const noexcept { return certificateChain_; }
};

}
