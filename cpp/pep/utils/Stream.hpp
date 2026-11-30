#pragma once

#include <pep/utils/Hasher.hpp>

#include <ios>
#include <streambuf>
#include <string_view>

#ifdef _WIN32
# include <cstdio>
# include <iostream>
#endif

namespace pep {

class [[nodiscard]] SetBinaryFileMode {
private:

#ifdef _WIN32

  FILE* file_{};
  std::streambuf* stream_{};
  int prevMode_{};

  SetBinaryFileMode(FILE* file, std::streambuf* stream);

#else // Entire class is a no-op: only Windows differentiates between binary and text modes

  SetBinaryFileMode() noexcept = default;

#endif

public:
  SetBinaryFileMode(const SetBinaryFileMode&) = delete;
  SetBinaryFileMode& operator=(const SetBinaryFileMode&) = delete;
  SetBinaryFileMode(SetBinaryFileMode&& other) noexcept;
  SetBinaryFileMode& operator=(SetBinaryFileMode&&) = delete;

  ~SetBinaryFileMode() noexcept;

  static SetBinaryFileMode ForStdin();
  static SetBinaryFileMode ForStdout();
};


class CroppingIStreamBuf : public std::streambuf {
private:
  std::streambuf& source_;
  std::streamsize remaining_;

protected:
  std::streamsize xsgetn(char* s, std::streamsize count) override;

public:
  CroppingIStreamBuf(std::streambuf& source, std::streamsize count);

  CroppingIStreamBuf(const CroppingIStreamBuf&) = delete;
  CroppingIStreamBuf& operator=(const CroppingIStreamBuf&) = delete;
};


class HashingIStreamBuf : public std::streambuf {
private:
  std::streambuf& source_;
  HasherBase& hasher_;

protected:
  std::streamsize xsgetn(char* s, std::streamsize count) override;

public:
  explicit HashingIStreamBuf(std::streambuf& source, HasherBase& hasher) noexcept : source_(source), hasher_(hasher) {}

  HashingIStreamBuf(const HashingIStreamBuf&) = delete;
  HashingIStreamBuf& operator=(const HashingIStreamBuf&) = delete;
};


/// Read-only (and seekable) stream buffer over characters in memory, which must outlive this object.
/// Similar to C++23's std::spanbuf, which isn't available in all standard libraries we use (e.g. libc++).
class ViewIStreamBuf : public std::streambuf {
  off_type size_; ///< Equivalent to egptr() - eback()

protected:
  pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override;
  pos_type seekpos(pos_type pos, std::ios_base::openmode which) override;

public:
  explicit ViewIStreamBuf(std::string_view view);

  ViewIStreamBuf(const ViewIStreamBuf&) = delete;
  ViewIStreamBuf& operator=(const ViewIStreamBuf&) = delete;
};

} // namespace pep
