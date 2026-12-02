#include <pep/crypto/X509Extension.hpp>
#include <pep/utils/Defer.hpp>
#include <pep/utils/OpensslUtils.hpp>

#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <cassert>

namespace pep {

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

}
