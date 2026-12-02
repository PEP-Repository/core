#pragma once

#include <pep/async/FakeVoid.hpp>
#include <pep/auth/Signed.hpp> // for MessageSigner
#include <pep/crypto/X509Certificate.hpp>
#include <pep/messaging/HousekeepingMessages.hpp>
#include <pep/messaging/ServerConnection.hpp>
#include <pep/server/ServerProxy.hpp>

#include <memory>
#include <string>
#include <utility>

namespace pep {

class X509CertificateSigningRequest;

class SigningServerProxy : public ServerProxy {
private:
  std::string expectedCommonName_;
  std::shared_ptr<X509RootCertificates> rootCertificates_;

  void validateCertificateChain(const X509CertificateChain& chain, bool allowChangingSubject) const;

  rxcpp::observable<SignedPingResponse> requestSignedPing(const PingRequest& request) const;

public:
  /// \brief Constructor
  /// \param untyped The ServerConnection that can exchange messages with the proxied server
  /// \param clientMessageSigner The instance that will sign messages sent to the server.
  /// \param expectedCommonName The expected common name in certificates of signed messages from the server.
  /// \param rootCertificates The rootCertificates that can be used to verify signed messages
  /// \remark Caller must ensure that the MessageSigner outlives the ServerProxy
  SigningServerProxy(std::shared_ptr<messaging::ServerConnection> untyped, const MessageSigner& clientMessageSigner,
    std::string expectedCommonName, std::shared_ptr<X509RootCertificates> rootCertificates)
    : ServerProxy(std::move(untyped), clientMessageSigner), expectedCommonName_(std::move(expectedCommonName)), rootCertificates_(std::move(rootCertificates)) {}

  const std::string& getExpectedCommonName() const { return expectedCommonName_; }

  rxcpp::observable<PingResponse> requestPing() const override;
  rxcpp::observable<X509CertificateChain> requestCertificateChain() const;
  rxcpp::observable<X509CertificateSigningRequest> requestCertificateSigningRequest() const;
  rxcpp::observable<FakeVoid> requestCertificateReplacement(const X509CertificateChain& newCertificateChain, bool allowChangingSubject) const;
  rxcpp::observable<FakeVoid> commitCertificateReplacement(const X509CertificateChain& newCertificateChain) const;
};

}
