#pragma once

#include <iosfwd>

namespace dream_embedded {

/* Compile desktop stream diagnostics to zero instructions on bare metal. */
struct NullStream {
  template <typename T> NullStream &operator<<(const T &) { return *this; }
  NullStream &operator<<(std::ios_base &(*)(std::ios_base &)) { return *this; }
  NullStream &operator<<(std::ostream &(*)(std::ostream &)) { return *this; }
};

static NullStream null_stream __attribute__((unused));

}  // namespace dream_embedded

#define cerr dream_embedded::null_stream
#define cout dream_embedded::null_stream
