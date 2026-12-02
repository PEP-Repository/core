#include <pep/crypto/X509IdentityFiles.hpp>
#include <pep/crypto/AsymmetricKey.hpp>
#include <pep/utils/Configuration.hpp>
#include <pep/utils/File.hpp>
#include <pep/utils/Log.hpp>

#include <stdexcept>
#include <string>
#include <utility>

namespace pep {

static const std::string LogTag ("X509IdentityFiles");

X509IdentityFiles::X509IdentityFiles(std::filesystem::path privateKeyFilePath, std::filesystem::path certificateChainFilePath, const X509RootCertificates& rootCas)
  : privateKeyFilePath_(std::move(privateKeyFilePath)),
  certificateChainFilePath_(std::move(certificateChainFilePath)),
  identity_(std::make_shared<X509Identity>(AsymmetricKey(ReadFile(privateKeyFilePath_)),
    X509CertificateChain(X509CertificatesFromPem(ReadFile(certificateChainFilePath_))))) {
  PEP_LOG(LogTag, Severity::Debug) << "Added X509IdentityFiles from Configuration";
  if (!identity_->getCertificateChain().verify(rootCas)) {
    throw std::runtime_error("X509 identity does not pass validation against root CAs");
  }
}

X509IdentityFiles X509IdentityFiles::FromConfig(const Configuration& identityConfig, const X509RootCertificates& rootCas) {
  return X509IdentityFiles(
    identityConfig.get<std::filesystem::path>("PrivateKeyFile"),
    identityConfig.get<std::filesystem::path>("CertificateFile"),
    rootCas);
}

}
