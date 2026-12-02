#include <pep/crypto/X509Certificate.hpp>
#include <pep/crypto/X509CertificateSigningRequest.hpp>
#include <pep/crypto/AsymmetricKey.hpp>
#include <pep/crypto/tests/X509Certificate.Samples.test.hpp>
#include <pep/utils/CollectionUtils.hpp>

#include <openssl/err.h>

#include <gtest/gtest.h>

#include <string>
#include <stdexcept>
#include <unordered_map>
#include <utility>

using namespace std::literals;

namespace {

TEST(X509CertificateTest, CopyConstructor) {
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate caCertificate2(caCertificate);
  EXPECT_EQ(caCertificate.toPem(), caCertificate2.toPem());
}

TEST(X509CertificateTest, AssignmentOperator) {
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate caCertificate2 = pep::X509Certificate::FromPem(rootCACertPEM);
  EXPECT_NE(caCertificate.toPem(), caCertificate2.toPem());

  caCertificate2 = caCertificate;
  EXPECT_EQ(caCertificate.toPem(), caCertificate2.toPem());
}

TEST(X509CertificateTest, GetPublicKey) {
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::AsymmetricKey publicKey = caCertificate.getPublicKey();
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  EXPECT_TRUE(caPrivateKey.isPrivateKeyFor(publicKey));
}

TEST(X509CertificateTest, GetCommonName) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);

  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);

  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  EXPECT_EQ(cert.getCommonName(), testCN) << "CN in certificate does not match expected value";
}

TEST(X509CertificateTest, GetOrganizationalUnit) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  EXPECT_EQ(cert.getOrganizationalUnit(), testOU) << "OU in certificate does not match expected value";
}

TEST(X509CertificateTest, GetIssuerCommonName) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  EXPECT_EQ(cert.getIssuerCommonName(), "PEP Intermediate PEP Server CA") << "Issuer CN in certificate does not match expected value";
}

TEST(X509CertificateTest, DoesntHaveTLSServerEKU) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  EXPECT_FALSE(cert.hasTLSServerEKU()) << "Certificate unexpectedly has a TLS Server EKU";
}

TEST(X509CertificateTest, HasTLSServerEKU) {
  pep::X509Certificate cert = pep::X509Certificate::FromPem(accessmanagerTLSCertPEM);

  EXPECT_TRUE(cert.hasTLSServerEKU()) << "Certificate doesn't have a TLS Server EKU.";
}

TEST(X509CertificateTest, CertificateValidity) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);

  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::X509CertificateSigningRequest csr2(keyPair, testCN, testOU);

  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);
  pep::X509Certificate cert2 = csr2.signCertificate(caCertificate, caPrivateKey, 1h);
  pep::X509Certificate expiredCert = pep::X509Certificate::FromPem(pepAuthserverCertPEMExpired);

  EXPECT_TRUE(cert.isCurrentTimeInValidityPeriod()) << "Certificate should be within the validity period";
  EXPECT_TRUE(cert2.isCurrentTimeInValidityPeriod()) << "Certificate should be within the validity period";

  EXPECT_FALSE(expiredCert.isCurrentTimeInValidityPeriod()) << "Certificate should not be within the validity period";
}

TEST(X509CertificateTest, ToPEM) {
  pep::X509Certificate cert = pep::X509Certificate::FromPem(pepServerCACertPEM);
  EXPECT_EQ(cert.toPem(), pepServerCACertPEM);
}

TEST(X509CertificateTest, ToDER) {
  pep::X509Certificate cert = pep::X509Certificate::FromPem(pepServerCACertPEM);
  EXPECT_EQ(cert.toDer(), pep::SpanToString(pepServerCACertDER));
}

TEST(X509CertificateTest, SelfSigned) {
  auto cert = pep::X509Certificate::MakeSelfSigned(pep::AsymmetricKeyPair::GenerateKeyPair(), "Metacortex", "Mr. Anderson", "US");
  EXPECT_TRUE(cert.isSelfSigned());

  auto chain = pep::X509CertificateChain({ std::move(cert) });
  auto rootCAs = pep::X509RootCertificates({ chain.leaf() });
  EXPECT_TRUE(chain.verify(rootCAs));
}

TEST(X509CertificateTest, EqualityInequality) {
  auto baseCert = pep::X509Certificate::FromPem(pepAuthserverCertPEM);
  auto equalCert = pep::X509Certificate::FromPem(pepAuthserverCertPEM);
  auto differentCert = pep::X509Certificate::FromPem(pepServerCACertPEM);

  EXPECT_TRUE(baseCert == equalCert);
  EXPECT_FALSE(baseCert == differentCert);

  EXPECT_FALSE(baseCert != equalCert);
  EXPECT_TRUE(baseCert != differentCert);
}

TEST(X509CertificatesTest, X509CertificatesFormatting) {

  // An empty string input should throw an error
  EXPECT_THROW(pep::X509CertificatesFromPem(""), std::runtime_error);

  // Certificates chains in PEM format can be interleaved with text, for example as comments
  EXPECT_NO_THROW(pep::X509CertificatesFromPem("extra text\n" + pepAuthserverCertPEM + pepServerCACertPEM));
  EXPECT_NO_THROW(pep::X509CertificatesFromPem(pepAuthserverCertPEM + "extra text\n" + pepServerCACertPEM));

  // But bad formatting after a -----BEGIN CERTIFICATE----- block should produce an error
  EXPECT_THROW(pep::X509CertificatesFromPem(pepAuthserverCertPEM + "-----BEGIN CERTIFICATE-----\nbad formatting\n-----END CERTIFICATE-----" + pepServerCACertPEM), std::runtime_error);
  // Also without a -----END CERTIFICATE----- block
  EXPECT_THROW(pep::X509CertificatesFromPem(pepAuthserverCertPEM + "-----BEGIN CERTIFICATE-----\nbad formatting" + pepServerCACertPEM), std::runtime_error);
  // But bad formatting with only an -----END CERTIFICATE----- doesnt throw an error
  EXPECT_NO_THROW(pep::X509CertificatesFromPem(pepAuthserverCertPEM + "bad formatting\n-----END CERTIFICATE-----\n" + pepServerCACertPEM));

  // Openssl error should be cleared after parsing errors
  EXPECT_TRUE(ERR_get_error() == 0) << "Openssl errors are not cleared after parsing errors";

  // If the previous test fails, still make sure the rest of the tests have the correct error queue state, if it didn't fail the error queue is empty anyway
  ERR_clear_error();
}

TEST(X509CertificatesTest, ToPem) {
  pep::X509Certificates certificates = pep::X509CertificatesFromPem(pepAuthserverCertPEM + pepServerCACertPEM);
  std::string expectedPem = pepAuthserverCertPEM + pepServerCACertPEM;
  EXPECT_EQ(X509CertificatesToPem(certificates), expectedPem) << "PEM conversion of X509Certificates failed";
}

TEST(X509CertificateChainTest, VerifyCertificateChain) {
  // Load the root CA certificate
  pep::X509RootCertificates rootCA(pep::X509CertificatesFromPem(rootCACertPEM));
  ASSERT_TRUE(rootCA.items().front().isCurrentTimeInValidityPeriod());

  // Load the intermediate and server certificates
  pep::X509CertificateChain certChain(pep::X509CertificatesFromPem(pepAuthserverCertPEM + pepServerCACertPEM));
  ASSERT_TRUE(certChain.isCurrentTimeInValidityPeriod());

  // Verify the certificate chain against the root CAs
  EXPECT_TRUE(certChain.verify(rootCA)) << "Certificate chain verification failed";
}

TEST(X509CertificateChainTest, VerifyCertificateChainWithExpiredRootCA) {
  // Load the root CA certificate
  EXPECT_ANY_THROW(pep::X509RootCertificates(pep::X509CertificatesFromPem(rootCACertPEMExpired)));
}

TEST(X509CertificateChainTest, VerifyCertificateChainWithExpiredLeafCert) {
  // Load the root CA certificate
  pep::X509RootCertificates rootCA(pep::X509CertificatesFromPem(rootCACertPEM));
  ASSERT_TRUE(rootCA.items().front().isCurrentTimeInValidityPeriod());

  // Create the certificate chain with the expired leaf certificate and the CA certificate
  pep::X509CertificateChain certChain(pep::X509CertificatesFromPem(pepAuthserverCertPEMExpired + pepServerCACertPEM));

  // Verify the certificate chain against the root CAs
  EXPECT_FALSE(certChain.verify(rootCA)) << "Certificate chain verification succeeded with expired leaf certificate";
}

TEST(X509CertificateChainTest, VerifyCertificateChainOrdering) {
  // Load the root CA certificate
  pep::X509RootCertificates rootCA(pep::X509CertificatesFromPem(rootCACertPEM));
  ASSERT_TRUE(rootCA.items().front().isCurrentTimeInValidityPeriod());

  // Load the intermediate and server certificates
  pep::X509CertificateChain certChain(pep::X509CertificatesFromPem(pepServerCACertPEM + pepAuthserverCertPEM));
  ASSERT_TRUE(certChain.isCurrentTimeInValidityPeriod());

  // Verify the certificate chain against the root CAs
  EXPECT_TRUE(certChain.verify(rootCA)) << "Certificate chain verification failed for reverse ordering";
}

TEST(X509CertificateChainTest, CertifiesPrivateKey) {
  pep::X509CertificateChain certChain(pep::X509CertificatesFromPem(pepServerCACertPEM + rootCACertPEM));
  pep::AsymmetricKey privateKey(pepServerCAPrivateKeyPEM);
  EXPECT_TRUE(certChain.certifiesPrivateKey(privateKey)) << "Certificate chain does not certify the private key";
}

TEST(X509CertificateChainTest, EqualityInequality) {
  pep::X509CertificateChain baseChain(pep::X509CertificatesFromPem(pepServerCACertPEM + pepAuthserverCertPEM));
  pep::X509CertificateChain equalChain(pep::X509CertificatesFromPem(pepServerCACertPEM + pepAuthserverCertPEM));
  pep::X509CertificateChain differentChain(pep::X509CertificatesFromPem(pepServerCACertPEM));

  EXPECT_TRUE(baseChain == equalChain);
  EXPECT_FALSE(baseChain == differentChain);

  EXPECT_FALSE(baseChain != equalChain);
  EXPECT_TRUE(baseChain != differentChain);
}

}
