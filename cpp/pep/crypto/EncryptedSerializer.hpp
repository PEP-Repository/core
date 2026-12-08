#pragma once

#include <pep/crypto/Encrypted.hpp>
#include <pep/serialization/ProtocolBufferedSerializer.hpp>

#include <boost/preprocessor/cat.hpp>

#include <utility>

#define PEP_DEFINE_ENCRYPTED_SERIALIZATION(t) \
  PEP_DEFINE_PROTOCOL_BUFFER_SERIALIZATION(Encrypted<t>, proto::BOOST_PP_CAT(Encrypted, t))

namespace pep {

template <typename T>
class Serializer<Encrypted<T> > : public ProtocolBufferedMessageSerializer<Encrypted<T>> {
public:
  using EncryptedProtocolBufferType = typename ProtocolBufferedSerialization<Encrypted<T> >::ProtocolBufferType;
  using UnsignedProtocolBufferType = typename ProtocolBufferedSerialization<T>::ProtocolBufferType;
  void moveIntoProtocolBuffer(EncryptedProtocolBufferType& dest, Encrypted<T> value) const override;
  Encrypted<T> fromProtocolBuffer(EncryptedProtocolBufferType&& source) const override;
};


template <typename T>
void Serializer<Encrypted<T> >::moveIntoProtocolBuffer(
  EncryptedProtocolBufferType& dest, Encrypted<T> value) const {
  dest.set_ciphertext(std::move(value.ciphertext));
  dest.set_iv(std::move(value.iv));
  dest.set_tag(std::move(value.tag));
}

template <typename T>
Encrypted<T> Serializer<Encrypted<T> >::fromProtocolBuffer(EncryptedProtocolBufferType&& source) const {
  return Encrypted<T>(
    std::move(*source.mutable_ciphertext()),
    std::move(*source.mutable_iv()),
    std::move(*source.mutable_tag()));
}

}
