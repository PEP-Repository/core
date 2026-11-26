#include <pep/utils/Stream.hpp>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <ios>
#include <streambuf>
#include <string_view>

#ifdef _WIN32
# include <pep/utils/Log.hpp>
# include <io.h>
# include <fcntl.h>
#endif

namespace pep {

#ifdef _WIN32

namespace {

/// \param file Affected file
/// \param stream Corresponding C++ stream
/// \param mode E.g. \c _O_BINARY (fcntl.h)
/// \return The file's previous mode
int SetMode(FILE* file, std::streambuf* stream, int mode) {
  assert(file && stream);
  // Flush / sync
  if (stream->pubsync() == -1) {
    throw std::runtime_error("Could not sync stream");
  }
  if (auto ret = ::_setmode(_fileno(file), mode); ret != -1) {
    return ret; // previous mode
  } else {
    throw std::system_error(errno, std::generic_category(), "Could not set mode on file");
  }
}

}

SetBinaryFileMode::SetBinaryFileMode(FILE* file, std::streambuf* stream) : file_{ file }, stream_{ stream } {
  prevMode_ = SetMode(file_, stream_, _O_BINARY);
}

SetBinaryFileMode::SetBinaryFileMode(SetBinaryFileMode&& other) noexcept
  : file_{ std::exchange(other.file_, {}) },
  stream_{ std::exchange(other.stream_, {}) },
  prevMode_{ other.prevMode_ } {
}

SetBinaryFileMode::~SetBinaryFileMode() noexcept {
  if (!file_) { return; }
  try {
    SetMode(file_, stream_, prevMode_);
    file_ = {};
  } catch (const std::system_error& ex) {
    PEP_LOG("File mode", Severity::Warning) << ex.what();
  }
}

SetBinaryFileMode SetBinaryFileMode::ForStdin() {
  return SetBinaryFileMode(stdin, std::cin.rdbuf());
}

SetBinaryFileMode SetBinaryFileMode::ForStdout() {
  return SetBinaryFileMode(stdout, std::cout.rdbuf());
}

#else // !_WIN32

SetBinaryFileMode::SetBinaryFileMode(SetBinaryFileMode&& other) noexcept = default;
SetBinaryFileMode::~SetBinaryFileMode() noexcept = default;

SetBinaryFileMode SetBinaryFileMode::ForStdin() { return SetBinaryFileMode(); }
SetBinaryFileMode SetBinaryFileMode::ForStdout() { return SetBinaryFileMode(); }

#endif

CroppingIStreamBuf::CroppingIStreamBuf(std::streambuf& source, std::streamsize count)
  : source_(source), remaining_(count) {
  assert(remaining_ >= 0 && "Can't have negative count now, can we?");
}

std::streamsize CroppingIStreamBuf::xsgetn(char* s, std::streamsize count) {
  auto cropped = std::min(count, remaining_);
  auto result = source_.sgetn(s, cropped);
  remaining_ -= result;
  return result;
}

std::streamsize HashingIStreamBuf::xsgetn(char* s, std::streamsize count) {
  auto result = source_.sgetn(s, count);
  assert(result >= 0 && "Source streambuf reported negative number of extracted characters");
  hasher_.update(s, static_cast<size_t>(result));
  return result;
}

ViewIStreamBuf::ViewIStreamBuf(std::string_view view) {
  // The get area takes non-const pointers, but std::streambuf only writes through them on putback of a different character,
  // which we don't support (since we don't override pbackfail).
  auto begin = const_cast<char*>(view.data()); // NOLINT(cppcoreguidelines-pro-type-const-cast)
  this->setg(begin, begin, begin + view.size());
}

ViewIStreamBuf::pos_type ViewIStreamBuf::seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) {
  const pos_type failure{off_type{-1}};
  if ((which & std::ios_base::in) == 0) {
    return failure;
  }
  off_type base{};
  switch (dir) {
  case std::ios_base::beg:
    base = 0;
    break;
  case std::ios_base::cur:
    base = this->gptr() - this->eback();
    break;
  case std::ios_base::end:
    base = this->egptr() - this->eback();
    break;
#ifdef __clang__
// std enum seekdir will not get new members
# pragma clang diagnostic push
# pragma clang diagnostic ignored "-Wcovered-switch-default"
#endif
  default:
#ifdef __clang__
# pragma clang diagnostic pop
#endif
    return failure;
  }
  auto target = base + off;
  if (target < 0 || target > this->egptr() - this->eback()) {
    return failure;
  }
  this->setg(this->eback(), this->eback() + target, this->egptr());
  return pos_type{target};
}

ViewIStreamBuf::pos_type ViewIStreamBuf::seekpos(pos_type pos, std::ios_base::openmode which) {
  return this->seekoff(off_type{pos}, std::ios_base::beg, which);
}

}
