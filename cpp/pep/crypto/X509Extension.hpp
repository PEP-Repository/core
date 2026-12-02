#pragma once

#include <string>

// Forward declaration of an OpenSSL type that <openssl/types.h> doesn't provide. This header is included (indirectly) by many
// sources, so we avoid including <openssl/x509.h> here: it's costly to compile.
using X509_EXTENSION = struct X509_extension_st;

namespace pep {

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

}
