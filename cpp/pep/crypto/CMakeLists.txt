# Library providing general cryptographic functionality such as
# signing, encryption, and X509 certificates.
# For ElGamal, see the Elgamal lib.
# For PEP(repo)'s polymorphic cryptography, see the Rsk, RskPep, and Morphing libs.


add_library(${PROJECT_NAME}Cryptolib
    AsymmetricKey.cpp AsymmetricKey.hpp
    Bytes.hpp
    BytesSerializer.cpp BytesSerializer.hpp
    ConstTime.cpp ConstTime.hpp
    Encrypted.cpp Encrypted.hpp
    EncryptedSerializer.hpp
    GcmContext.hpp
    X509Certificate.cpp X509Certificate.hpp
    X509Extension.cpp X509Extension.hpp
    X509CertificateSigningRequest.cpp X509CertificateSigningRequest.hpp
    X509IdentityFiles.cpp X509IdentityFiles.hpp
    X509Name.cpp X509Name.hpp
    X509Serializers.cpp X509Serializers.hpp
)

find_package(Boost REQUIRED)
find_package(OpenSSL 3.0 REQUIRED COMPONENTS
  Crypto
)

target_link_libraries(${PROJECT_NAME}Cryptolib
  ${PROJECT_NAME}Serializationlib
  Boost::date_time
  OpenSSL::Crypto
)

add_unit_tests(Crypto)
verify_headers_standalone(${PROJECT_NAME}Cryptolib)
