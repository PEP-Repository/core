#include <pep/auth/Certificate.hpp>
#include <pep/crypto/tests/X509Certificate.Samples.test.hpp>
#include <pep/crypto/AsymmetricKey.hpp>
#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509CertificateSigningRequest.hpp>
#include <gtest/gtest.h>

#include <string>

using namespace std::literals;

TEST(Certificate, IsntServerCertificate) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  EXPECT_FALSE(pep::IsServerSigningCertificate(cert)) << "Certificate is incorrectly identified as a server certificate";
}
