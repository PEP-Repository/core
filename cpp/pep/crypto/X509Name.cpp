#include <pep/crypto/X509Name.hpp>
#include <pep/utils/Defer.hpp>
#include <pep/utils/Log.hpp>
#include <pep/utils/OpensslUtils.hpp>

#include <openssl/asn1.h>
#include <openssl/crypto.h> // for OPENSSL_free
#include <openssl/x509.h>

#include <cstddef>

namespace pep {

static const std::string LogTag ("X509Name");

std::optional<std::string> SearchOIDinName(X509_NAME* name, int nid) {

  int index = X509_NAME_get_index_by_NID(name, nid, -1);
  if (index == -1) {
    PEP_LOG(LogTag, Severity::Error) << "Failed to obtain index for NID: " << nid << " in SearchOIDinName.";
    return std::nullopt;
  } else if (index == -2) {
    throw pep::OpenSSLError("Invalid NID: " + std::to_string(nid) + " in SearchOIDinName.");
  }

  X509_NAME_ENTRY* entry = X509_NAME_get_entry(name, index);
  if (!entry) {
    throw pep::OpenSSLError("Failed to obtain entry object for NID: " + std::to_string(nid) + " in SearchOIDinName.");
  }

  ASN1_STRING* data = X509_NAME_ENTRY_get_data(entry);
  if (!data) {
    throw pep::OpenSSLError("Failed to obtain entry data for NID: " + std::to_string(nid) + " in SearchOIDinName.");
  }

  // Convert ASN1_STRING to UTF-8, ASN1_STRING_to_UTF8 allocates memory for the UTF-8 string
  unsigned char* utf8{};
  int length = ASN1_STRING_to_UTF8(&utf8, data);

  // Free the UTF-8 string allocated by ASN1_STRING_to_UTF8
  PEP_DEFER(OPENSSL_free(utf8));

  if (length < 0) {
    throw pep::OpenSSLError("Failed to convert entry data to utf8 for NID: " + std::to_string(nid) + " in SearchOIDinName.");
  }

  std::string result(reinterpret_cast<char*>(utf8), static_cast<std::size_t>(length));

  return result;
}

}
