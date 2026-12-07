#pragma once

#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509CertificateSigningRequest.hpp>
#include <pep/serialization/ProtocolBufferedSerializer.hpp>

#include <Messages.pb.h>

namespace pep {

PEP_DEFINE_CODED_SERIALIZER(X509Certificate);
PEP_DEFINE_CODED_SERIALIZER(X509CertificateChain);
PEP_DEFINE_CODED_SERIALIZER(X509CertificateSigningRequest);

}
