#pragma once

#include <openssl/types.h> // for X509_NAME

#include <optional>
#include <string>

namespace pep {

/// \brief Looks up an entry in an X509 name.
/// \param name The name to search.
/// \param nid The numeric identifier of the entry's object type.
/// \return The entry's value (as UTF-8), or std::nullopt if the name doesn't contain such an entry.
std::optional<std::string> SearchOIDinName(X509_NAME* name, int nid);

}
