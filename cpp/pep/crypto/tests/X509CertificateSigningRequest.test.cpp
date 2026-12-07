#include <pep/crypto/X509Serializers.hpp>
#include <pep/crypto/tests/X509Certificate.Samples.test.hpp>

#include <openssl/err.h>

#include <gtest/gtest.h>

using namespace std::literals;

namespace {

TEST(X509CertificateSigningRequestTest, GenerationAndSigning) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);

  EXPECT_EQ(csr.getCommonName(), testCN) << "CN in CSR does not match input";
  EXPECT_EQ(csr.getOrganizationalUnit(), testOU) << "OU in CSR does not match input";

  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);

  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  EXPECT_EQ(cert.getCommonName(), testCN) << "CN in certificate does not match input";
  EXPECT_EQ(cert.getOrganizationalUnit(), testOU) << "OU in certificate does not match input";
}

TEST(X509CertificateSigningRequestTest, CertificateDuration) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);

  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);

  auto invalidMaximumDuration = std::chrono::years{2} + 1s; // Duration above 2 years
  auto invalidMinimumDuration = -1s;

  EXPECT_THROW(csr.signCertificate(caCertificate, caPrivateKey, invalidMinimumDuration), std::invalid_argument) << "Signing a certificate with a negative duration did not throw an error";
  EXPECT_THROW(csr.signCertificate(caCertificate, caPrivateKey, invalidMaximumDuration), std::invalid_argument) << "Signing a certificate with a duration above 2 years did not throw an error";
}

TEST(X509CertificateSigningRequestTest, VerifySignature) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  EXPECT_TRUE(csr.verifySignature()) << "Signature verification of correct signature threw an error";

  pep::proto::X509CertificateSigningRequest proto;
  pep::Serializer<pep::X509CertificateSigningRequest> serializer;
  serializer.moveIntoProtocolBuffer(proto, csr);

  csr = serializer.fromProtocolBuffer(std::move(proto));
  EXPECT_TRUE(csr.verifySignature()) << "Signature verification of correct signature after proto roundtrip threw an error";

  serializer.moveIntoProtocolBuffer(proto, csr);
  auto der = proto.mutable_data();
  der->back() = static_cast<char>(static_cast<unsigned char>(der->back()) ^ 0xff);

  csr = serializer.fromProtocolBuffer(std::move(proto));
  EXPECT_FALSE(csr.verifySignature()) << "Signature verification of invalid signature did not throw an error";

  // Openssl errors should be cleared after parsing errors, a false result with verification will still produce an error
  EXPECT_TRUE(ERR_get_error() == 0) << "Openssl errors are not cleared after parsing errors";

  // If the previous test fails, still make sure the rest of the tests have the correct error queue state, if it didn't fail the error queue is empty anyway
  ERR_clear_error();
}

TEST(X509CertificateSigningRequestTest, CertificateExtensions) {

  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);
  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  // The generated certificate should have the following extensions set:
  ASSERT_TRUE(cert.hasDigitalSignatureKeyUsage()) << "Generated certificate does not have Digital Signature Key Usage";

  // Warning: We are assuming that the KI extension is a SHA-1 hash of the public key,
  // which is not by RFC definition always the case. Openssl may change this behavior in the future, breaking our test.
  // In that case re-evaluate the testing of the certificate extensions or fix the VerifyKeyIdentifier function in X509Certificate.cpp.
  ASSERT_TRUE(cert.verifySubjectKeyIdentifier()) << "Generated certificate does not have a valid Subject Key Identifier";
  ASSERT_TRUE(cert.verifyAuthorityKeyIdentifier(caCertificate)) << "Generated certificate does not have a valid Authority Key Identifier";

  // The generated certificate should not have basic constraints set
  ASSERT_FALSE(cert.hasBasicConstraints()) << "Generated certificate has the Basic Constraints set, which it should not have";
  // And it should not have a path length constraint, so the result should be std::nullopt
  ASSERT_FALSE(cert.pathLengthConstraint().has_value()) << "Generated certificate has a pathlength constraint";

  // The intermediate root certificate should however have basic constraints and a pathlength of 0
  pep::X509Certificate intermediateCACert = pep::X509Certificate::FromPem(pepServerCACertPEM);
  ASSERT_TRUE(intermediateCACert.hasBasicConstraints()) << "Intermediate CA cert does not have Basic Constraints";
  ASSERT_TRUE(intermediateCACert.pathLengthConstraint().has_value()) << "Intermediate CA cert does not have a pathlength constraint";
  ASSERT_TRUE(intermediateCACert.pathLengthConstraint().value() == 0) << "Intermediate CA cert has a pathlength constraint different from 0";
}

TEST(X509CertificateSigningRequestTest, UTF8CharsInUTFField) {

  std::string UTF8TestCN = std::string("Тестовая строка"); // UTF-8 string in Russian

  std::string UTF8TestOU = std::string("Ć̶̨t̶̪̊h̸̠͒ȗ̸̘l̵͙̇h̶̥̑u̵͍̓ ̴̖̿r̸̹͒i̷̩̍s̸̘̅e̵̝͒s̶͇̓"); // He comes

  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();

  // Create CSR with UTF-8 string in CN field
  pep::X509CertificateSigningRequest csr(keyPair, UTF8TestCN, UTF8TestOU);

  // Verify that the CN field contains the UTF-8 string
  EXPECT_EQ(csr.getCommonName(), UTF8TestCN) << "CN in CSR does not match UTF-8 input";
  EXPECT_EQ(csr.getOrganizationalUnit(), UTF8TestOU) << "OU in CSR does not match UTF-8 input";

  pep::AsymmetricKey caPrivateKey(pepServerCAPrivateKeyPEM);
  pep::X509Certificate caCertificate = pep::X509Certificate::FromPem(pepServerCACertPEM);

  // Sign the certificate
  pep::X509Certificate cert = csr.signCertificate(caCertificate, caPrivateKey, 1min);

  // Verify that the fields in the certificate contain the UTF-8 string
  EXPECT_EQ(cert.getCommonName(), UTF8TestCN) << "CN in certificate does not match UTF-8 input";
  EXPECT_EQ(cert.getOrganizationalUnit(), UTF8TestOU) << "OU in certificate does not match UTF-8 input";
}

// As per X.509 ASN.1 specification (https://www.rfc-editor.org/rfc/rfc5280#appendix-A):
// the CN and OU are limited to 64 characters (64 code points if using UTF8String)
TEST(X509CertificateSigningRequestTest, LongStringInField) {
  std::string testCNSucceeds = std::string(64, 'A');
  std::string testCNFails = std::string(65, 'A');
  std::string testOUSucceeds = std::string(64, 'A');
  std::string testOUFails = std::string(65, 'A');

  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();

  // Create CSR that should work
  EXPECT_NO_THROW(pep::X509CertificateSigningRequest csr(keyPair, testCNSucceeds, testOUSucceeds)) << "Creating a CSR fails with valid strings as CN and OU";

  // Create CSR with a very long string in the CN field
  EXPECT_ANY_THROW(pep::X509CertificateSigningRequest csr(keyPair, testCNFails, testOUSucceeds)) << "Creating a CSR with a too long CN string does not throw an error";
  // Create CSR with a very long string in the OU field
  EXPECT_ANY_THROW(pep::X509CertificateSigningRequest csr(keyPair, testCNSucceeds, testOUFails)) << "Creating a CSR with a too long OU string does not throw an error";
}

TEST(X509CertificateSigningRequestTest, Extensions) {
  std::unordered_map<std::string, std::pair<std::string, bool>> expectedExtensions = { // name -> (value, critical)
    {"X509v3 Certificate Policies",  {"Policy: 1.2.3.4", false}},
    {"X509v3 Subject Alternative Name", {"DNS:authserver.pep.cs.ru.nl", false}},
    {"X509v3 Basic Constraints",  {"CA:TRUE", true}}
  };
  pep::X509CertificateSigningRequest csr = pep::X509CertificateSigningRequest::FromPem(pepAuthserverCSRWithExtension);
  auto extensions = csr.getExtensions();
  EXPECT_EQ(extensions.size(), expectedExtensions.size());
  for (auto& extension : extensions) {
    auto found = expectedExtensions.find(extension.getName());
    ASSERT_NE(found, expectedExtensions.end());
    auto& [value, isCritical] = found->second;
    EXPECT_EQ(extension.getValue(), value);
    EXPECT_EQ(extension.isCritical(), isCritical);
  }
}

TEST(X509CertificateSigningRequestTest, GetPublicKey) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  pep::AsymmetricKey publicKey = csr.getPublicKey();
  EXPECT_TRUE(keyPair.getPrivateKey().isPrivateKeyFor(publicKey)) << "Public key in CSR does not match the private key";
}

TEST(X509CertificateSigningRequestTest, ToPem) {
  std::string testCN = "TestCN";
  std::string testOU = "TestOU";
  pep::AsymmetricKeyPair keyPair = pep::AsymmetricKeyPair::GenerateKeyPair();
  pep::X509CertificateSigningRequest csr(keyPair, testCN, testOU);
  std::string pem = csr.toPem();
  pep::X509CertificateSigningRequest csrFromPem = pep::X509CertificateSigningRequest::FromPem(pem);
  EXPECT_EQ(csr.toPem(), csrFromPem.toPem()) << "PEM conversion of X509CertificateSigningRequest failed";
}

}
