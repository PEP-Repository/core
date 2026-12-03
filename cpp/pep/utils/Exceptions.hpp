#pragma once

#include <exception>
#include <optional>
#include <string>

namespace pep {

std::string GetExceptionMessage(std::exception_ptr source);

/// \brief Unpacks an exception_ptr to an exception of a specified type
/// \tparam T The (exception) type to return
/// \param ptr The exception_ptr to unpack
/// \return An instance of the specified type if the pointer points to such an instance, or std::nullopt otherwise.
template <typename T>
std::optional<T> TryUnpackException(std::exception_ptr ptr) {
  if (ptr == nullptr) {
    return std::nullopt;
  }

  try {
    std::rethrow_exception(ptr);
  }
  catch (const T& matched) {
    return matched;
  }
  catch (...) {
    return std::nullopt;
  }
}

}
