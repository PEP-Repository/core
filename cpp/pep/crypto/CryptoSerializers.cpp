#include <pep/crypto/CryptoSerializers.hpp>
#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509CertificateSigningRequest.hpp>
#include <pep/serialization/Serialization.hpp>

#include <Messages.pb.h> // for proto::X509Certificate, proto::X509CertificateSigningRequest

#include <utility>

namespace pep {

X509Certificate Serializer<X509Certificate>::fromProtocolBuffer(proto::X509Certificate&& source) const {
  return X509Certificate::FromDer(source.data());
}

void Serializer<X509Certificate>::moveIntoProtocolBuffer(proto::X509Certificate& dest, X509Certificate value) const {
  dest.set_data(value.toDer());
}

X509CertificateChain Serializer<X509CertificateChain>::fromProtocolBuffer(proto::X509CertificateChain&& source) const {
  X509Certificates certificates;
  Serialization::AssignFromRepeatedProtocolBuffer(certificates, std::move(*source.mutable_certificate()));
  return X509CertificateChain(certificates);
}

void Serializer<X509CertificateChain>::moveIntoProtocolBuffer(proto::X509CertificateChain& dest, X509CertificateChain value) const {
  Serialization::AssignToRepeatedProtocolBuffer(*dest.mutable_certificate(), std::move(value).certificates());
}

X509CertificateSigningRequest Serializer<X509CertificateSigningRequest>::fromProtocolBuffer(proto::X509CertificateSigningRequest&& source) const {
  return X509CertificateSigningRequest::FromDer(*source.mutable_data());
}

void Serializer<X509CertificateSigningRequest>::moveIntoProtocolBuffer(proto::X509CertificateSigningRequest& dest, X509CertificateSigningRequest value) const {
  dest.set_data(value.toDer());
}

}
