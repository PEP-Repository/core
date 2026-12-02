#pragma once

#include <pep/async/IoContext_fwd.hpp>
#include <pep/auth/Signed.hpp> // for MessageSigner
#include <pep/crypto/AsymmetricKey.hpp>
#include <pep/crypto/X509Certificate.hpp> // for X509Identity
#include <pep/messaging/HousekeepingMessages.hpp>
#include <pep/messaging/MessageSequence.hpp> // for messaging::MessageBatches
#include <pep/server/CertificateRenewalMessages.hpp>
#include <pep/server/Server.hpp>
#include <pep/utils/Configuration_fwd.hpp>

#include <memory>
#include <optional>

namespace pep {

class X509IdentityFiles;

/// A Server that can cryptographically sign its messages.
class SigningServer : public Server, protected MessageSigner {
public:
  /// \copydoc Server::Parameters
  class Parameters;

  messaging::MessageBatches handlePingRequest(std::shared_ptr<PingRequest> request);

  messaging::MessageBatches handleCsrRequest(std::shared_ptr<SignedCsrRequest> signedRequest);
  messaging::MessageBatches handleCertificateReplacementRequest(std::shared_ptr<SignedCertificateReplacementRequest> signedRequest);
  messaging::MessageBatches handleCertificateReplacementCommitRequest(std::shared_ptr<SignedCertificateReplacementCommitRequest> signedRequest);

protected:
  explicit SigningServer(std::shared_ptr<Parameters> parameters);

private:
  std::shared_ptr<X509IdentityFiles> identityFiles_;
  std::optional<AsymmetricKey> newPrivateKey_;
};


/// \copydoc Server::Parameters
class SigningServer::Parameters : public Server::Parameters {
private:
  std::shared_ptr<X509IdentityFiles> identityFiles_;

protected:
  void check() const override;

  /// \copydoc Server::Parameters::Parameters
  Parameters(std::shared_ptr<boost::asio::io_context> io_context, const Configuration& config);

public:
  std::shared_ptr<const X509Identity> getSigningIdentity() const;
  std::shared_ptr<X509IdentityFiles> getIdentityFilesConfig() const { return identityFiles_; }
};

}
