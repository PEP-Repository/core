#pragma once

#include <pep/crypto/X509Certificate.hpp> // for X509Identity, X509RootCertificates
#include <pep/utils/Configuration_fwd.hpp>

#include <filesystem>
#include <memory>

namespace pep {

class X509IdentityFiles {
private:
  std::filesystem::path privateKeyFilePath_;
  std::filesystem::path certificateChainFilePath_;
  std::shared_ptr<X509Identity> identity_;

public:
  X509IdentityFiles(std::filesystem::path privateKeyFilePath, std::filesystem::path certificateChainFilePath, const X509RootCertificates& rootCas);

  static X509IdentityFiles FromConfig(const Configuration& identityConfig, const X509RootCertificates& rootCas);

  const std::filesystem::path& getPrivateKeyFilePath() const noexcept { return privateKeyFilePath_; }
  const std::filesystem::path& getCertificateChainFilePath() const noexcept { return certificateChainFilePath_; }
  std::shared_ptr<const X509Identity> identity() const noexcept { return identity_; }
  std::shared_ptr<X509Identity> identity() noexcept { return identity_; }
};

}
