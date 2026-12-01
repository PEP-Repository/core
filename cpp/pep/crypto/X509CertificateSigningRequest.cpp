#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/objects.h> // for OBJ_obj2txt
#include <openssl/obj_mac.h> // for NID_commonName
#include <openssl/pem.h>
#include <openssl/safestack.h> // for STACK_OF
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <boost/numeric/conversion/cast.hpp>

#include <pep/utils/Defer.hpp>
#include <pep/utils/Log.hpp>
#include <pep/utils/OpensslUtils.hpp>

#include <pep/crypto/AsymmetricKey.hpp>
#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509CertificateSigningRequest.hpp>
#include <pep/crypto/X509Name.hpp>

#include <cassert>
#include <chrono>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pep {

static const std::string LogTag ("X509CertificateSigningRequest");

X509Extension::X509Extension(const X509Extension& other) {
  assert(other.raw_ != nullptr);
  raw_ = X509_EXTENSION_dup(other.raw_);
  if (!raw_) {
    throw pep::OpenSSLError("Failed to duplicate X509_EXTENSION object in X509Extension copy constructor.");
  }
}

X509Extension::X509Extension(X509Extension&& other) noexcept : raw_(other.raw_) {
  other.raw_ = nullptr;
}

X509Extension::~X509Extension() noexcept {
  X509_EXTENSION_free(raw_);
}

X509Extension& X509Extension::operator=(X509Extension other) noexcept {
  std::swap(raw_, other.raw_);
  return *this;
}

bool X509Extension::isCritical() const noexcept {
  return X509_EXTENSION_get_critical(raw_) != 0;
}

std::string X509Extension::getName() const {
  const ASN1_OBJECT* object = X509_EXTENSION_get_object(raw_); //should not be freed by us
  int bufsize_result = OBJ_obj2txt(nullptr, 0, object, 0); // Returns the length, excluding the null-terminator
  if (bufsize_result < 0) {
    throw OpenSSLError("Failed to get buffer size for extension name");
  }
  size_t bufsize = static_cast<size_t>(bufsize_result);
  std::string buffer;
  buffer.resize(bufsize);
  // The buffer size passed to OBJ_obj2txt should include the null-terminator.
  // std::string guarantees a null-terminator at the end of it's internal buffer. Overwriting that is UB, unless it is with another `\0`: https://eel.is/c++draft/basic.string#string.access-2
  // So this should be fine:
  int result = OBJ_obj2txt(buffer.data(), static_cast<int>(buffer.size()) + 1, object, 0);
  if (result < 0) {
    throw OpenSSLError("Failed to get extension name");
  }
  assert(result == bufsize_result);
  return buffer;
}

std::string X509Extension::getValue() const {
  BIO *bio = BIO_new(BIO_s_mem());
  if (!bio) {
    throw pep::OpenSSLError("Failed to create IO buffer (BIO) in X509Certificate::toPem.");
  }
  PEP_DEFER(BIO_free(bio));

  if (X509V3_EXT_print(bio, raw_, 0, 0) <= 0) {
    throw pep::OpenSSLError("Failed to write certificate to IO buffer (BIO) in X509Certificate::toPem.");
  }

  return OpenSSLBIOToString(bio);
}

/// \brief Constructor for X509CertificateSigningRequest that generates a new CSR.
/// \param keyPair The key pair to use for the CSR.
/// \param commonName The common name for the CSR.
/// \param organizationalUnit The organizational unit for the CSR.
X509CertificateSigningRequest::X509CertificateSigningRequest(AsymmetricKeyPair& keyPair, const std::string& commonName, const std::string& organizationalUnit) : X509CertificateSigningRequest(MakeStub(keyPair)) {
  // Obtain the subject name of the X509 request, pointer must not be freed
  X509_NAME* name = X509_REQ_get_subject_name(csr_);

  // Add the common name and organizational unit to the subject (name, OID, type, value, length, position, set)
  // position of -1 means it is appended, and set of 0 means a new RDN is created
  if(X509_NAME_add_entry_by_NID(name, NID_commonName, MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(commonName.data()), static_cast<int>(commonName.size()), -1, 0) <= 0) {
    throw pep::OpenSSLError("Failed to add CN to X509CertificateSigningRequest.");
  }

  if(X509_NAME_add_entry_by_NID(name, NID_organizationalUnitName, MBSTRING_UTF8, reinterpret_cast<const unsigned char*>(organizationalUnit.data()), static_cast<int>(organizationalUnit.size()), -1, 0) <= 0) {
    throw pep::OpenSSLError("Failed to add OU to X509CertificateSigningRequest.");
  }

  sign(keyPair);
}

X509CertificateSigningRequest::X509CertificateSigningRequest(const X509CertificateSigningRequest& other) {
  assert(other.csr_ != nullptr);
  csr_ = X509_REQ_dup(other.csr_);
  if (!csr_) {
    throw pep::OpenSSLError("Failed to duplicate X509_REQ object in X509CertificateSigningRequest copy constructor.");
  }
}

X509CertificateSigningRequest& X509CertificateSigningRequest::operator=(X509CertificateSigningRequest other) {
  std::swap(csr_, other.csr_);
  return *this;
}

X509CertificateSigningRequest::X509CertificateSigningRequest(X509CertificateSigningRequest&& other) noexcept : csr_(other.csr_) {
  other.csr_ = nullptr;
}

X509CertificateSigningRequest::~X509CertificateSigningRequest() {
  X509_REQ_free(csr_);
}

std::optional<std::string> X509CertificateSigningRequest::searchOIDinSubject(int nid) const {
  assert(csr_);
  X509_NAME* subjectName = X509_REQ_get_subject_name(csr_);
  return SearchOIDinName(subjectName, nid);
}

std::optional<std::string> X509CertificateSigningRequest::getCommonName() const {
  return searchOIDinSubject(NID_commonName);
}

std::optional<std::string> X509CertificateSigningRequest::getOrganizationalUnit() const {
  return searchOIDinSubject(NID_organizationalUnitName);
}

std::vector<X509Extension> X509CertificateSigningRequest::getExtensions() const {
  assert(csr_);

  STACK_OF(X509_EXTENSION)* extensions = X509_REQ_get_extensions(csr_);
  if(extensions == nullptr) {
    throw OpenSSLError("Failed to get extensions from CSR.");
  }
  PEP_DEFER(sk_X509_EXTENSION_pop_free(extensions, X509_EXTENSION_free)); //Free up the stack itself, as well as any remaining elements in the stack
  int numExtensions = sk_X509_EXTENSION_num(extensions);
  assert(numExtensions >= 0); //If extensions!=nullptr, this should always be the case
  std::vector<X509Extension> result;
  result.reserve(static_cast<size_t>(numExtensions));
  while (sk_X509_EXTENSION_num(extensions) > 0) {
    X509_EXTENSION* extension = sk_X509_EXTENSION_pop(extensions);
    assert(extension != nullptr);
    result.emplace_back(extension); //X509Extension is now the owner of the pointer, and responsible for freeing it
  }
  return result;
}

AsymmetricKey X509CertificateSigningRequest::getPublicKey() const {
  assert(csr_);
  EVP_PKEY* pkey = X509_REQ_get0_pubkey(csr_);
  return AsymmetricKey(AsymmetricKeyType::Public, pkey);
}

bool X509CertificateSigningRequest::verifySignature() const {
  assert(csr_);
  EVP_PKEY *pubKey = X509_REQ_get0_pubkey(csr_);
  if (!pubKey) {
    throw pep::OpenSSLError("Couldn't get public key from CSR.");
  }

  int result = X509_REQ_verify(csr_, pubKey);

  if (result == 1) {
    return true;
  } else if (result == 0) {
    auto errors = pep::TakeOpenSSLErrors();
    PEP_LOG(LogTag, Severity::Error) << "Failed to verify CSR signature." << errors;
    return false;
  } else {
    throw pep::OpenSSLError("Error while verifying CSR signature.");
  }
}

std::string X509CertificateSigningRequest::toPem() const {
  assert(csr_);
  BIO *bio = BIO_new(BIO_s_mem());
  if (!bio) {
    throw pep::OpenSSLError("Failed to create IO buffer (BIO) in X509CertificateSigningRequest::toPem.");
  }
  PEP_DEFER(BIO_free(bio));

  if (PEM_write_bio_X509_REQ(bio, csr_) <= 0) {
    throw pep::OpenSSLError("Failed to write certificate request to IO buffer (BIO) in X509CertificateSigningRequest::toPem.");
  }

  return OpenSSLBIOToString(bio);
}

std::string X509CertificateSigningRequest::toDer() const {
  assert(csr_);
  // Create a BIO for the DER-encoded data
  BIO* bio = BIO_new(BIO_s_mem());
  if (!bio) {
    throw pep::OpenSSLError("Failed to create BIO in X509CertificateSigningRequest::toDer.");
  }
  PEP_DEFER(BIO_free(bio));

  // Convert the X509 structure to DER format and write it to the BIO
  if (i2d_X509_REQ_bio(bio, csr_) <= 0) {
    throw pep::OpenSSLError("Failed to convert X509_REQ to DER in X509CertificateSigningRequest::toDer.");
  }

  return OpenSSLBIOToString(bio);
}

X509CertificateSigningRequest X509CertificateSigningRequest::FromPem(const std::string& pem) {

  BIO *bio = BIO_new_mem_buf(pem.data(), boost::numeric_cast<int>(pem.size()));
  if (!bio) {
    throw pep::OpenSSLError("Failed to create IO buffer (BIO) in X509CertificateSigningRequest::FromPem.");
  }
  PEP_DEFER(BIO_free(bio));

  X509_REQ* csr = PEM_read_bio_X509_REQ(bio, nullptr, nullptr, nullptr);
  if (!csr) {
    throw pep::OpenSSLError("Failed to parse CSR in X509CertificateSigningRequest::FromPem.");
  }

  // Create an X509CertificateSigningRequest object and set its internal CSR
  return X509CertificateSigningRequest(*csr);
}

X509CertificateSigningRequest X509CertificateSigningRequest::FromDer(const std::string& der) {

  // Create a BIO for the DER-encoded data
  BIO* bio = BIO_new_mem_buf(der.data(), boost::numeric_cast<int>(der.size()));
  if (!bio) {
    throw pep::OpenSSLError("Failed to create BIO in X509CertificateSigningRequest::FromDer.");
  }
  PEP_DEFER(BIO_free(bio));

  // Read the X509_REQ structure from the BIO
  X509_REQ* csr = d2i_X509_REQ_bio(bio, nullptr);
  if (!csr) {
    throw pep::OpenSSLError("Failed to parse DER-encoded CSR in X509CertificateSigningRequest::FromDer.");
  }

  // Create an X509CertificateSigningRequest object and set its internal CSR
  return X509CertificateSigningRequest(*csr);
}

X509CertificateSigningRequest X509CertificateSigningRequest::CreateWithSubjectFromExistingCertificate(
  AsymmetricKeyPair& keyPair, const X509Certificate& certificate) {
  X509CertificateSigningRequest result = MakeStub(keyPair);

  // pointer must not be freed
  X509_NAME* subject = X509_get_subject_name(certificate.raw_);

  //X509_REQ_set_subject_name will make an internal copy of the X509_NAME*
  if (X509_REQ_set_subject_name(result.csr_, subject) <= 0) {
    throw OpenSSLError("Failed to set subject name of certificate signing request.");
  }

  result.sign(keyPair);

  return result;
}

/// \brief Sign a certificate based on the X509CertificateSigningRequest.
/// \param caCert The issuer's certificate.
/// \param caPrivateKey The private key of the CA used to sign the certificate.
/// \param validityPeriod seconds that the certificate should be valid.
/// \return The newly generated certificate.
X509Certificate X509CertificateSigningRequest::signCertificate(const X509Certificate& caCert, const AsymmetricKey& caPrivateKey, const std::chrono::seconds validityPeriod) const {
  assert(csr_);
  if (!caPrivateKey.isSet()) {
    throw std::invalid_argument("CA private key is not set in X509CertificateSigningRequest::signCertificate.");
  }

  auto rawCaCert = &caCert.raw();

  auto result = X509Certificate::MakeUnsigned(this->getPublicKey(), *X509_REQ_get_subject_name(csr_), validityPeriod);
  auto cert = &result.raw();

  X509V3_CTX ctx;
  X509V3_set_ctx(&ctx, rawCaCert, cert, csr_, nullptr, 0);

  // Add Subject Key Identifier extension
  {
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, NID_subject_key_identifier, "hash");
    if (!ext) {
      throw pep::OpenSSLError("Failed to create Subject Key Identifier extension.");
    }
    PEP_DEFER(X509_EXTENSION_free(ext));

    if (X509_add_ext(cert, ext, -1) <= 0) {
      throw pep::OpenSSLError("Failed to add Subject Key Identifier extension to certificate.");
    }
  }

  // Add Authority Key Identifier extension
  {
    X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, &ctx, NID_authority_key_identifier, "keyid:always,issuer");
    if (!ext) {
      throw pep::OpenSSLError("Failed to create Authority Key Identifier extension.");
    }
    PEP_DEFER(X509_EXTENSION_free(ext));

    if (X509_add_ext(cert, ext, -1) <= 0) {
      throw pep::OpenSSLError("Failed to add Authority Key Identifier extension to certificate.");
    }
  }

  result.sign(caPrivateKey, *X509_get_subject_name(rawCaCert));

  return result;
}

X509CertificateSigningRequest X509CertificateSigningRequest::MakeStub(AsymmetricKeyPair& keyPair) {
  if (!keyPair.keyPair_) {
    throw std::invalid_argument("Input key pair cannot be nullptr for X509CertificateSigningRequest.");
  }

  // Create a new X509_REQ object
  auto csr = X509_REQ_new();
  if (!csr) {
    throw pep::OpenSSLError("Failed to create X509_REQ object for X509CertificateSigningRequest.");
  }
  // Take ownership of the X509_REQ structure immediately to prevent it from being leaked if an exception is raised below
  X509CertificateSigningRequest result(*csr);

  if (X509_REQ_set_version(csr, X509_REQ_VERSION_1) <= 0) {
    throw pep::OpenSSLError("Failed to set version for X509CertificateSigningRequest.");
  }

  // Set the public key
  if(X509_REQ_set_pubkey(csr, keyPair.keyPair_) <= 0) {
    throw pep::OpenSSLError("Failed to set public key in X509CertificateSigningRequest.");
  }

  return result;
}

void X509CertificateSigningRequest::sign(const AsymmetricKeyPair& keyPair) {
  if(X509_REQ_sign(csr_, keyPair.keyPair_, EVP_sha256()) <= 0) {
    throw pep::OpenSSLError("Failed to sign X509 request.");
  }
}

}
