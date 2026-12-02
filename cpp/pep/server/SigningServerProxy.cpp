#include <pep/async/RxRequireCount.hpp>
#include <pep/messaging/MessagingSerializers.hpp>
#include <pep/messaging/ResponseToVoid.hpp>
#include <pep/server/SigningServerProxy.hpp>
#include <pep/server/CertificateRenewalMessages.hpp>
#include <pep/server/CertificateRenewalSerializers.hpp>
#include <pep/async/FakeVoid.hpp>
#include <pep/auth/Signature.hpp> // for Signatory
#include <pep/auth/Signed.hpp>
#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509CertificateSigningRequest.hpp>
#include <pep/messaging/HousekeepingMessages.hpp> // for SignedPingResponse, PingRequest, PingResponse

#include <rxcpp/rx-lite.hpp>

#include <format>
#include <sstream>
#include <stdexcept>
#include <string>

namespace pep {

namespace {

template <typename T>
Signatory ValidateCsrMessage(const Signed<T>& message, const X509RootCertificates& rootCAs, const std::string& expectedCommonName) {
  auto result = message.validate(rootCAs);
  if (result.commonName() != expectedCommonName) {
    throw std::runtime_error(GetNormalizedTypeName<T>() + " was signed using an unexpected common name");
  }
  return result;
}

}

void SigningServerProxy::validateCertificateChain(const X509CertificateChain& chain, bool allowChangingSubject) const {
  // Validity will also be checked by the server, but is safer to check that both client and server agree that the certificate is valid.
  if (!allowChangingSubject && chain.leaf().getCommonName() != expectedCommonName_) {
    throw std::runtime_error(std::format("Certificate chain has common name {} but the expected common name is {}", chain.leaf().getCommonName().value_or("<NOT SET>"), expectedCommonName_));
  }
  if (!chain.verify(*rootCertificates_)) {
    throw std::runtime_error("Certificate chain is not valid");
  }
}

rxcpp::observable<SignedPingResponse> SigningServerProxy::requestSignedPing(const PingRequest& request) const {
  return this->sendRequest<SignedPingResponse>(request)
    .op(RxGetOne());
}

rxcpp::observable<PingResponse> SigningServerProxy::requestPing() const {
  return this->requestSignedPing(PingRequest{})
    .map([](const SignedPingResponse& response) { return response.openWithoutCheckingSignature(); });
}

rxcpp::observable<X509CertificateChain> SigningServerProxy::requestCertificateChain() const {
  PingRequest request;
  return this->requestSignedPing(request)
    .map([request, rootCAs = rootCertificates_](const SignedPingResponse& response) {
    auto certified = response.open(*rootCAs);
    certified.message.validate(request);
    return certified.signatory.certificateChain();
      });

}

rxcpp::observable<X509CertificateSigningRequest> SigningServerProxy::requestCertificateSigningRequest() const {
  return this->sendRequest<SignedCsrResponse>(this->sign(CsrRequest{}))
  .op(RxGetOne("Signed CSR Response"))
  .map([rootCAs=rootCertificates_, expectedCommonName=expectedCommonName_](const SignedCsrResponse& signedResponse) {
    ValidateCsrMessage(signedResponse, *rootCAs, expectedCommonName);
    auto response = signedResponse.openWithoutCheckingSignature();
    if (response.csr.getCommonName() != expectedCommonName) {
      throw std::runtime_error("Received certificate signing request does not have expected common name");
    }
    if (!response.csr.verifySignature()) {
      throw std::runtime_error("Received certificate signing request does not have a valid signature");
    }
    auto extensions= response.csr.getExtensions();
    if (!extensions.empty()) {
      std::ostringstream message;
      message << "Received certificate signing requests should not contain extensions, but it does. Encountered extensions: ";
      bool first = true;
      for (auto& extension : response.csr.getExtensions()) {
        if (!first) {
          message << ", ";
        }
        message << extension.getName();
        first = false;
      }
      throw std::runtime_error(message.str());
    }
    return response.csr;
  });
}

rxcpp::observable<FakeVoid> SigningServerProxy::requestCertificateReplacement(const X509CertificateChain& newCertificateChain, bool allowChangingSubject) const {
  validateCertificateChain(newCertificateChain, allowChangingSubject);
  return this->sendRequest<SignedCertificateReplacementResponse>(this->sign(CertificateReplacementRequest{newCertificateChain, allowChangingSubject}))
  .op(RxGetOne("Signed Certificate Replacement Response"))
  .map([rootCAs=rootCertificates_, expectedCommonName=expectedCommonName_, newCertificateChain](const SignedCertificateReplacementResponse& signedResponse) {
    auto signatory = ValidateCsrMessage(signedResponse, *rootCAs, expectedCommonName);
    if (signatory.certificateChain() != newCertificateChain) {
      throw std::runtime_error("The response from the server was not signed by the new certificate chain");
    }
    return FakeVoid{};
  });
}

rxcpp::observable<FakeVoid> SigningServerProxy::commitCertificateReplacement(const X509CertificateChain& newCertificateChain) const{
  validateCertificateChain(newCertificateChain, true);
  return this->sendRequest<CertificateReplacementCommitResponse>(this->sign(CertificateReplacementCommitRequest{ newCertificateChain }))
  .op(messaging::ResponseToVoid());
}
}
