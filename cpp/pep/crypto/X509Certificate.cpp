#include <openssl/asn1.h>
#include <openssl/pem.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/x509_vfy.h>
#include <openssl/bn.h>
#include <openssl/err.h>
#include <openssl/sha.h>
#include <openssl/bio.h>
#include <openssl/crypto.h> // for X509_NAME, X509, BIO, ...
#include <openssl/obj_mac.h> // for NID_commonName
#include <openssl/pemerr.h> // for PEM_R_NO_START_LINE
#include <openssl/safestack.h> // for STACK_OF

#include <boost/numeric/conversion/cast.hpp>

#include <pep/utils/File.hpp>
#include <pep/utils/Log.hpp>
#include <pep/utils/Platform.hpp> //for windows timegm
#include <pep/utils/OpensslUtils.hpp>
#include <pep/utils/Defer.hpp>
#include <pep/utils/CollectionUtils.hpp>

#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/AsymmetricKey.hpp>
#include <pep/crypto/X509Name.hpp>

#include <ctime> //for tm, time_t
#include <chrono>
#include <string>
#include <optional>
#include <algorithm>
#include <stdexcept>
#include <filesystem>
#include <array>
#include <span>
#include <string_view>
#include <cassert>
#include <compare>
#include <cstdint>
#include <memory>
#include <utility>

namespace pep {

static const std::string LogTag ("X509Certificate");

constexpr std::chrono::seconds MaxPepCertificateValidityPeriod = std::chrono::years{2};

namespace {

// Warning: We are assuming that the KI extension is a SHA-1 hash of the public key,
// which is not by RFC definition always the case. Openssl may change this behavior in the future, breaking our test.
// In that case re-evaluate the testing of the certificate extensions or fix this function.
bool VerifyKeyIdentifier(const ASN1_OCTET_STRING* ki, const X509& cert) {
  // If KI extension is missing
  if (!ki) {
    throw std::invalid_argument("Key Identifier extension is missing in VerifyKeyIdentifier.");
  }

  // Retrieve the KI data and length from ASN1 byte string
  const unsigned char* kiData = ASN1_STRING_get0_data(ki);
  int kiLength = ASN1_STRING_length(ki);

  // Compute SHA-1 hash of the public key
  std::array<unsigned char, SHA_DIGEST_LENGTH> hash{};
  unsigned int hashLength = 0;
  if (X509_pubkey_digest(&cert, EVP_sha1(), hash.data(), &hashLength) <= 0) {
    throw pep::OpenSSLError("Failed to compute public key digest in VerifyKeyIdentifier.");
  }

  // Convert the KI data and hash to std::string_view
  std::string_view kiView = SpanToString(std::span(kiData, static_cast<size_t>(kiLength)));
  std::string_view hashView = SpanToString(std::span(hash.data(), static_cast<size_t>(hashLength)));

  // Compare the computed hash with the KI from the certificate
  return kiView == hashView;
}

std::chrono::sys_seconds ConvertASN1TimeToTimePoint(const ASN1_TIME* asn1Time) {
  // Convert ASN1_TIME to struct tm
  std::tm timeTm{};
  if (ASN1_TIME_to_tm(asn1Time, &timeTm) <= 0) {
    throw pep::OpenSSLError("Failed to convert ASN1_TIME to tm struct in X509Certificate.");
  }

  // Convert std::tm to time_point
  std::time_t time_in_time_t = ::timegm(&timeTm); // Use timegm to get time in UTC
  return time_point_cast<std::chrono::seconds>(std::chrono::system_clock::from_time_t(time_in_time_t));
}

bool HasExtensionFlag(X509& x509, uint32_t flag) {
  auto flags = X509_get_extension_flags(&x509);
  return (flags & flag) != 0;
}

} // namespace

X509Certificate::X509Certificate(const X509Certificate& other) {
  *this = other;
}

X509Certificate& X509Certificate::operator=(const X509Certificate& other) {
  if (this != &other) {
    X509* clone = X509_dup(&other.raw());
    if (!clone) {
      throw pep::OpenSSLError("Failed to duplicate X509 certificate in X509Certificate assignment operator.");
    }
    PEP_DEFER(X509_free(clone));

    // Rebuilds cached data: https://www.openssl.org/docs/manmaster/man3/X509_dup.html
    int result = X509_check_purpose(clone, -1, 0);
    if (result != 1) {
      throw pep::OpenSSLError("Failed to rebuild cached data by X509_check_purpose in X509Certificate assignment operator.");
    }

    // Save the new state and let the PEP_DEFERred code invoke X509_free on the state that we used to have (if any).
    // https://docs.openssl.org/master/man3/X509_new/#description about X509_free: "If the argument is NULL, nothing is done."
    std::swap(raw_, clone);
  }
  return *this;
}

X509Certificate& X509Certificate::operator=(X509Certificate&& other) noexcept {
  std::swap(this->raw_, other.raw_);
  return *this;
}

X509Certificate::X509Certificate(X509Certificate&& other) noexcept {
  *this = std::move(other);
}

X509Certificate::~X509Certificate() noexcept {
  X509_free(raw_); // https://docs.openssl.org/master/man3/X509_new/#description: "If the argument is NULL, nothing is done."
}

AsymmetricKey X509Certificate::getPublicKey() const {
  EVP_PKEY* pkey = X509_get0_pubkey(&this->raw());
  if (!pkey) {
    throw pep::OpenSSLError("Failed to get public key from X509 certificate in X509Certificate::getPublicKey.");
  }
  return AsymmetricKey(AsymmetricKeyType::Public, pkey);
}

bool X509Certificate::hasBasicConstraints() const {
  return HasExtensionFlag(this->raw(), EXFLAG_BCONS);
}

/// \brief Check whether the certificate has the digital signature key usage.
/// \note The key usage extension must be present in the certificate. This method
///      returns false for unrestricted keys.
bool X509Certificate::hasDigitalSignatureKeyUsage() const {
  auto& internal = this->raw();

  // Check if the KU extension is present
  if (!HasExtensionFlag(internal, EXFLAG_KUSAGE)) {
    return false;
  }

  // Check if the digital signature key KU is set
  uint32_t keyUsage = X509_get_key_usage(&internal);
  return (keyUsage & KU_DIGITAL_SIGNATURE) != 0;
}

/// \brief Check whether the certificate has the TLS server extended key usage (EKU).
/// \note The extended key usage extension must be present in the certificate. This method
///      returns false for unrestricted keys.
bool X509Certificate::hasTLSServerEKU() const {
  auto& internal = this->raw();

  // Check if the EKU extension is present
  if (!HasExtensionFlag(internal, EXFLAG_XKUSAGE)) {
    return false;
  }

  // Check if the TLS server EKU is set
  uint32_t extKeyUsage = X509_get_extended_key_usage(&internal);
  return (extKeyUsage & XKU_SSL_SERVER) != 0;
}

bool X509Certificate::isSelfSigned() const {
  auto result = X509_self_signed(raw_, 1);

  switch (result) { // https://docs.openssl.org/3.3/man3/X509_verify/#return-values
  case 1: // "if the signature is valid"
    return true;
  case 0: // "if the signature check fails"
    return false;
  case -1: // "If the signature could not be checked at all"
    throw OpenSSLError("Could not determine if certificate was self signed");
  default:
    throw OpenSSLError("Undocumented return value " + std::to_string(result) + " from X509_self_signed");
  }
}

/// \brief Check the path lengths constraint of the X509Certificate.
/// \return The path length constraint, or std::nullopt if not present.
//NOLINTBEGIN(google-runtime-int)
std::optional<unsigned long> X509Certificate::pathLengthConstraint() const {
  long pathLength = X509_get_pathlen(&this->raw());
  if (pathLength == -1) {
    return std::nullopt;
  }
  return static_cast<unsigned long>(pathLength);
}
//NOLINTEND(google-runtime-int)

bool X509Certificate::verifySubjectKeyIdentifier() const {
  auto& internal = this->raw();

  // Retrieve the Subject Key Identifier (SKI)
  const ASN1_OCTET_STRING* ski = X509_get0_subject_key_id(&internal);
  return VerifyKeyIdentifier(ski, internal);
}

bool X509Certificate::verifyAuthorityKeyIdentifier(const X509Certificate& issuerCert) const {
  // Retrieve the Authority Key Identifier (AKI) from this certificate
  const ASN1_OCTET_STRING* aki = X509_get0_authority_key_id(&this->raw());
  return VerifyKeyIdentifier(aki, issuerCert.raw());
}

X509& X509Certificate::raw() const noexcept {
  assert(raw_ != nullptr);
  return *raw_;
}

std::optional<std::string> X509Certificate::searchOIDinSubject(int nid) const {
  X509_NAME* subjectName = X509_get_subject_name(&this->raw());
  return SearchOIDinName(subjectName, nid);
}

std::optional<std::string> X509Certificate::getCommonName() const {
  return searchOIDinSubject(NID_commonName);
}

std::optional<std::string> X509Certificate::getOrganizationalUnit() const {
  return searchOIDinSubject(NID_organizationalUnitName);
}

std::optional<std::string> X509Certificate::getIssuerCommonName() const {
  X509_NAME* issuerName = X509_get_issuer_name(&this->raw());
  return SearchOIDinName(issuerName, NID_commonName);
}

std::chrono::sys_seconds X509Certificate::getNotBefore() const {
  const ASN1_TIME* notBefore = X509_get0_notBefore(&this->raw());
  return ConvertASN1TimeToTimePoint(notBefore);
}

std::chrono::sys_seconds X509Certificate::getNotAfter() const {
  const ASN1_TIME* notAfter = X509_get0_notAfter(&this->raw());
  return ConvertASN1TimeToTimePoint(notAfter);
}

bool X509Certificate::isCurrentTimeInValidityPeriod() const {
  auto now = std::chrono::system_clock::now();
  auto notBefore = getNotBefore();
  auto notAfter = getNotAfter();

  return (now >= notBefore && now <= notAfter);
}

std::string X509Certificate::toPem() const {
  BIO *bio = BIO_new(BIO_s_mem());
  if (!bio) {
    throw pep::OpenSSLError("Failed to create IO buffer (BIO) in X509Certificate::toPem.");
  }
  PEP_DEFER(BIO_free(bio));

  if (PEM_write_bio_X509(bio, &this->raw()) <= 0) {
    throw pep::OpenSSLError("Failed to write certificate to IO buffer (BIO) in X509Certificate::toPem.");
  }

  return OpenSSLBIOToString(bio);
}

std::string X509Certificate::toDer() const {
  // Create a BIO for the DER-encoded data
  BIO* bio = BIO_new(BIO_s_mem());
  if (!bio) {
    throw pep::OpenSSLError("Failed to create BIO in X509Certificate::toDer.");
  }
  PEP_DEFER(BIO_free(bio));

  // Convert the X509 structure to DER format and write it to the BIO
  if (i2d_X509_bio(bio, &this->raw()) <= 0) {
    throw pep::OpenSSLError("Failed to convert X509 to DER in X509Certificate::toDer.");
  }

  return OpenSSLBIOToString(bio);
}

bool X509Certificate::hasSameSubject(const X509Certificate& other) const {
  int result = X509_subject_name_cmp(raw_, other.raw_);
  if (result == -2) {
    throw OpenSSLError("Failed to compare certificate subjects.");
  }
  return result == 0;
}

X509Certificate X509Certificate::FromPem(const std::string& pem) {

  // Create a BIO for the PEM-encoded data
  BIO* bio = BIO_new_mem_buf(pem.data(), boost::numeric_cast<int>(pem.size()));
  if (!bio) {
    throw pep::OpenSSLError("Failed to create BIO in X509Certificate::FromPem.");
  }
  PEP_DEFER(BIO_free(bio));

  // Read the X509 structure from the BIO
  X509* cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
  if (!cert) {
    throw pep::OpenSSLError("Failed to parse PEM-encoded certificate in X509Certificate::FromPem.");
  }

  return X509Certificate(*cert);
}

X509Certificate X509Certificate::FromDer(const std::string& der) {

  // Create a BIO for the DER-encoded data
  BIO* bio = BIO_new_mem_buf(der.data(), boost::numeric_cast<int>(der.size()));
  if (!bio) {
    throw pep::OpenSSLError("Failed to create BIO in X509Certificate::FromDer.");
  }
  PEP_DEFER(BIO_free(bio));

  // Read the X509 structure from the BIO
  X509* cert = d2i_X509_bio(bio, nullptr);
  if (!cert) {
    throw pep::OpenSSLError("Failed to parse DER-encoded certificate in X509Certificate::FromDer.");
  }

  return X509Certificate(*cert);
}

X509Certificate X509Certificate::MakeSelfSigned(const AsymmetricKeyPair& keys, std::string_view organization, std::string_view commonName, std::string_view countryCode, std::chrono::seconds validityPeriod) {
  X509_NAME* name = X509_NAME_new();
  if (name == nullptr) {
    throw pep::OpenSSLError("Failed to create X509_NAME for self-signed certificate");
  }
  PEP_DEFER(X509_NAME_free(name));

  X509_NAME_add_entry_by_txt(name, "C", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(countryCode.data()), -1, -1, 0); // "country code"
  X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(organization.data()), -1, -1, 0); // "organization ('O')"
  X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(commonName.data()), -1, -1, 0); // "common name ('CN')"

  auto pub = keys.getPublicKey();
  assert(pub.key_ != nullptr);
  auto result = MakeUnsigned(pub, *name, validityPeriod);

  auto priv = keys.getPrivateKey();
  assert(priv.key_ != nullptr);
  result.sign(priv, *name);

  return result;
}

X509CertificateChain::X509CertificateChain(X509Certificates certificates)
  : certificates_(std::move(certificates)) {
  if (certificates_.empty()) {
    throw std::runtime_error("Certificate chain cannot be empty"); // We need (to be able to produce) a leaf certificate
  }
}

std::strong_ordering X509Certificate::operator<=>(const X509Certificate& other) const {
  if (this == &other) {
    return std::strong_ordering::equal;
  }
  int result = X509_cmp(raw_, other.raw_);
  switch (result) {
  case 0:
    return std::strong_ordering::equal;
  case -1:
    return std::strong_ordering::less;
  case 1:
    return std::strong_ordering::greater;
  }
  throw std::runtime_error("Unexpected return code from X509_cmp");
}

/// \brief Factory method for X509Certificates that takes a PEM-encoded list of certificates.
/// \param in The PEM-encoded certificate chain.
X509Certificates X509CertificatesFromPem(const std::string& in) {
  if (in.empty()) {
    throw std::runtime_error("Certificates input is empty in X509Certificates PEM reader.");
  }

  BIO *bio = BIO_new_mem_buf(in.data(), boost::numeric_cast<int>(in.size()));
  if (!bio) {
    throw pep::OpenSSLError("Failed to create IO buffer (BIO) in X509Certificates PEM reader.");
  }
  PEP_DEFER(BIO_free(bio));

  X509Certificates result;
  while (true) {
    X509* cert = nullptr;
    cert = PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
    if (!cert) {
      // Break out of the loop if cert is nullptr, indicating either end of file or an error
      break;
    }
    result.emplace_back(X509Certificate(*cert));
  }

  // When the while loop ends, it's usually just EOF, otherwise throw the error
  auto err = ERR_peek_last_error();
  if (ERR_GET_LIB(err) == ERR_LIB_PEM && ERR_GET_REASON(err) == PEM_R_NO_START_LINE) {
    ERR_clear_error();
  } else {
    throw pep::OpenSSLError("Failed to parse certificate chain from IO buffer (BIO) in X509Certificates PEM reader.");
  }

  return result;
}

/// \brief Convert the X509Certificates to PEM format.
/// \return The PEM-encoded certificate chain.
std::string X509CertificatesToPem(const X509Certificates& certificates) {
  std::string out;

  for (const X509Certificate& cert : certificates) {
    out += cert.toPem();
  }

  return out;
}

X509RootCertificates::X509RootCertificates(X509Certificates certificates)
  : items_(std::move(certificates)) {
  for (const auto& cert : items_) {
    if (!cert.isSelfSigned()) {
      throw std::runtime_error("Root CA certificate is not self signed");
    }
    if (!cert.isCurrentTimeInValidityPeriod()) {
      throw std::runtime_error("Root CA certificate has expired");
    }
    /* TODO: perform (the) proper validation that this is a root CA
    if (!cert.hasDigitalSignatureKeyUsage()) { // Untrue for certificates generated using X509Certificate::MakeSelfSigned
      throw std::runtime_error("Root CA certificate cannot be used for digital signatures");
    }
    */
  }
}

X509RootCertificates X509RootCertificates::FromFile(const std::filesystem::path& caCertFilePath) {
  return X509RootCertificates(X509CertificatesFromPem(ReadFile(caCertFilePath)));
}

bool X509CertificateChain::isCurrentTimeInValidityPeriod() const {
  return std::ranges::all_of(certificates_, &X509Certificate::isCurrentTimeInValidityPeriod);
}

bool X509CertificateChain::certifiesPrivateKey(const AsymmetricKey& privateKey) const {
  // Check whether the given private key corresponds to the public key of the leaf certificate
  return privateKey.isPrivateKeyFor(this->leaf().getPublicKey());
}

const X509Certificate& X509CertificateChain::leaf() const {
  assert(!certificates_.empty());
  return certificates_.front();
}

X509CertificateChain& X509CertificateChain::operator/=(X509Certificate leaf) {
  certificates_.push_front(std::move(leaf));
  return *this;
}

bool X509CertificateChain::verify(const X509RootCertificates& rootCAs) const { // TODO: move code to constructor; validate correct order (leaf first)
  // https://stackoverflow.com/questions/16291809/programmatically-verify-certificate-chain-using-openssl-api
  // https://stackoverflow.com/questions/3412032/how-do-you-verify-a-public-key-was-issued-by-your-private-ca

  // Create a stack for the trusted root certificates
  STACK_OF(X509)* trusted = sk_X509_new_reserve(nullptr, static_cast<int>(certificates_.size()));
  if (!trusted) {
    throw pep::OpenSSLError("Failed to create trusted STACK_OF(X509) root certificates in X509CertificateChain::verify.");
  }
  PEP_DEFER(sk_X509_free(trusted));

  // Add root certificates to the trusted stack
  for (const X509Certificate& rootCert : rootCAs.items()) {
    if (sk_X509_push(trusted, &rootCert.raw()) <= 0) {
      throw pep::OpenSSLError("Failed to push root certificate to trusted STACK_OF(X509) in X509CertificateChain::verify.");
    }
  }

  // Create a stack for the untrusted certificates
  STACK_OF(X509)* untrusted = sk_X509_new_reserve(nullptr, static_cast<int>(certificates_.size()));
  if (!untrusted) {
    throw pep::OpenSSLError("Failed to create untrusted STACK_OF(X509) in X509CertificateChain::verify.");
  }
  PEP_DEFER(sk_X509_free(untrusted));

  // Add the certificates to the untrusted stack
  for (const X509Certificate& cert : certificates_) {
    if (sk_X509_push(untrusted, &cert.raw()) <= 0) {
      throw pep::OpenSSLError("Failed to push certificate to untrusted STACK_OF(X509) in X509CertificateChain::verify.");
    }
  }

  // Create a new X509_STORE_CTX for the verification
  X509_STORE_CTX* ctx = X509_STORE_CTX_new();
  if (!ctx) {
    throw pep::OpenSSLError("Failed to create X509_STORE_CTX in X509CertificateChain::verify.");
  }
  PEP_DEFER(X509_STORE_CTX_free(ctx));

  // Initialize the X509_STORE_CTX with the certificate chain
  if (X509_STORE_CTX_init(ctx, nullptr, &leaf().raw(), untrusted) <= 0) {
    throw pep::OpenSSLError("Failed to initialize X509_STORE_CTX in X509CertificateChain::verify.");
  }

  // Add the tusted root certificates to the X509_STORE_CTX
  X509_STORE_CTX_set0_trusted_stack(ctx, trusted);

  X509_VERIFY_PARAM* param = X509_VERIFY_PARAM_new();
  if (!param) {
    throw pep::OpenSSLError("Failed to initialize X509_VERIFY_PARAM in X509CertificateChain::verify.");
  }

  if (X509_VERIFY_PARAM_set_purpose(param, X509_PURPOSE_ANY) <= 0) {
    throw pep::OpenSSLError("Failed to set purpose in X509CertificateChain::verify.");
  }

  // Depth of 1 means that the chain can have at most one intermediate CA certificate
  X509_VERIFY_PARAM_set_depth(param, 1);

  // Set security level, for the levels see: https://docs.openssl.org/master/man3/SSL_CTX_set_security_level/#default-callback-behaviour
  X509_VERIFY_PARAM_set_auth_level(param, 2);

  X509_VERIFY_PARAM_set_flags(param, X509_V_FLAG_X509_STRICT);

  X509_STORE_CTX_set0_param(ctx, param);

  int result = X509_verify_cert(ctx);
  if (result < 0) {
    throw pep::OpenSSLError("Failure during certificate chain verification in X509CertificateChain::verify.");
  } else if (result == 0) {
    PEP_DEFER(ERR_clear_error());
    std::string diagnostic = X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx));
    PEP_LOG(LogTag, Severity::Error) << "Verification failed with error string: " << diagnostic << " in X509CertificateChain::verify.";
    PEP_LOG(LogTag, Severity::Error) << "Leaf certificate public key: " << leaf().getPublicKey().toPem();
    return false;
  }

  return true;
}

X509Certificate X509Certificate::MakeUnsigned(const AsymmetricKey& publicKey, const X509_NAME& subjectName, const std::chrono::seconds validityPeriod) {
  // Sanity check on the validity period
  if (validityPeriod <= std::chrono::seconds{0}) {
    throw std::invalid_argument("Validity period must be greater than zero");
  }
  if (validityPeriod > MaxPepCertificateValidityPeriod) {
    throw std::invalid_argument("Validity period exceeds the maximum allowed duration");
  }

  // Initialize the certificate writing context using the X509Certificate constructor
  X509* cert = X509_new();
  if (!cert) {
    throw pep::OpenSSLError("Failed to create X509 certificate in X509CertificateSigningRequest::signCertificate.");
  }
  // Take ownership of the X509 structure immediately to prevent it from being leaked if an exception is raised below
  X509Certificate result(*cert);

  // Set version to 2 (which corresponds to X509v3)
  if (X509_set_version(cert, X509_VERSION_3) <= 0) {
    throw pep::OpenSSLError("Failed to set certificate version");
  }

  // Generate a random serial number for the certificate using BIGNUM
  BIGNUM* bn = BN_new();
  if (!bn) {
    throw pep::OpenSSLError("Failed to allocate BIGNUM for serial number.");
  }
  PEP_DEFER(BN_free(bn));

  // Generate a random number of 128 bits, the top bit is set to 1 with BN_RAND_TOP_ONE, so that
  // the number is nonzero and always has the same length
  if (BN_rand(bn, 128, BN_RAND_TOP_ONE, BN_RAND_BOTTOM_ANY) <= 0) {
    throw pep::OpenSSLError("Failed to generate random serial number for certificate.");
  }

  // Convert the BIGNUM to an ASN1_INTEGER
  ASN1_INTEGER* serialNumber = ASN1_INTEGER_new();
  if (!serialNumber) {
    throw pep::OpenSSLError("Failed to allocate ASN1_INTEGER for serial number.");
  }
  PEP_DEFER(ASN1_INTEGER_free(serialNumber));

  if (!BN_to_ASN1_INTEGER(bn, serialNumber)) {
    throw pep::OpenSSLError("Failed to convert BIGNUM to ASN1_INTEGER.");
  }

  // Set the serial number
  if (X509_set_serialNumber(cert, serialNumber) <= 0) {
    throw pep::OpenSSLError("Failed to set serial number for certificate.");
  }

  // Set the validity period, start 60 seconds before the current time
  if (!X509_gmtime_adj(X509_getm_notBefore(cert), -60)) {
    throw pep::OpenSSLError("Failed to set notBefore time in X509CertificateSigningRequest::signCertificate.");
  }
  //NOLINTNEXTLINE(google-runtime-int)
  if (!X509_gmtime_adj(X509_getm_notAfter(cert), boost::numeric_cast<long>(validityPeriod.count()))) {
    throw pep::OpenSSLError("Failed to set notAfter time in X509CertificateSigningRequest::signCertificate.");
  }

  // Set subject name
  if (X509_set_subject_name(cert, &subjectName) <= 0) {
    throw pep::OpenSSLError("Failed to set subject name.");
  }

  // Set public key
  if (X509_set_pubkey(cert, publicKey.key_) <= 0) {
    throw pep::OpenSSLError("Failed to set public key.");
  }

  // The function `X509V3_EXT_conf_nid` is not documented, but we are using it as we lack a good alternative.
  // When a better documented high level function to create x509 extensions is found, this function should be replaced.
  // This comment can be deleted when openssl documentation is updated.
  // The function uses the openssl value syntax: https://docs.openssl.org/master/man5/x509v3_config/#description
  // Add Key Usage extension
  {
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, nullptr, NID_key_usage, "critical,digitalSignature");
    if (!ext) {
      throw pep::OpenSSLError("Failed to create Key Usage extension.");
    }
    PEP_DEFER(X509_EXTENSION_free(ext));

    if (X509_add_ext(cert, ext, -1) <= 0) {
      throw pep::OpenSSLError("Failed to add Key Usage extension to certificate.");
    }
  }

  return result;
}

void X509Certificate::sign(const AsymmetricKey& caPrivateKey, const X509_NAME& caName) {
  auto internal = &this->raw();

  // Set issuer name from CA's subject
  if (X509_set_issuer_name(internal, &caName) <= 0) {
    throw pep::OpenSSLError("Failed to set issuer name.");
  }

  // Sign the certificate with CA's private key, X509_sign returns the size
  // of the signature in bytes for success and zero for failure.
  if (X509_sign(internal, caPrivateKey.key_, EVP_sha256()) <= 0) {
    throw pep::OpenSSLError("Failed to sign the certificate.");
  }
}

X509Identity::X509Identity(AsymmetricKey privateKey, X509CertificateChain certificateChain)
  : privateKey_(std::move(privateKey)), certificateChain_(std::move(certificateChain)) {
  if (!certificateChain_.certifiesPrivateKey(privateKey_)) {
    throw std::runtime_error("certificateChain does not match private key");
  }
}

X509Identity X509Identity::MakeSelfSigned(std::string_view organization, std::string_view commonName, std::string_view countryCode, std::chrono::seconds validityPeriod) {
  auto keys = AsymmetricKeyPair::GenerateKeyPair();
  auto cert = X509Certificate::MakeSelfSigned(keys, organization, commonName, countryCode, validityPeriod);
  return X509Identity(std::move(keys).getPrivateKey(), X509CertificateChain({ std::move(cert) }));
}

}
