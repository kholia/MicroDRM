#ifndef DREAM_ESP32_ZLIB_COMPAT_H
#define DREAM_ESP32_ZLIB_COMPAT_H

#ifndef ESP_PLATFORM
/* The same embedded-I/O receiver adapter is used by the finite host
 * qualification runner. Keep its Journaline path on the system zlib. */
#include_next <zlib.h>
#else

/* Journaline needs only one-shot raw DEFLATE expansion.  ESP32-P4 provides
 * tinfl in mask ROM, so expose the tiny subset of zlib's streaming API used by
 * NML.cpp without linking a desktop zlib implementation. */
#include <stddef.h>
#include "miniz.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char Bytef;
typedef unsigned int uInt;
typedef unsigned long uLong;

typedef void *(*alloc_func)(void *, unsigned int, unsigned int);
typedef void (*free_func)(void *, void *);

typedef struct {
  Bytef *next_in;
  uInt avail_in;
  uLong total_in;
  Bytef *next_out;
  uInt avail_out;
  uLong total_out;
  alloc_func zalloc;
  free_func zfree;
} z_stream;

#define Z_OK 0
#define Z_STREAM_END 1
#define Z_STREAM_ERROR (-2)
#define Z_FINISH 4

static inline int inflateInit2(z_stream *stream, int window_bits) {
  if (stream == NULL || window_bits != -15)
    return Z_STREAM_ERROR;
  stream->total_in = 0;
  stream->total_out = 0;
  return Z_OK;
}

static inline int inflate(z_stream *stream, int flush) {
  if (stream == NULL || flush != Z_FINISH)
    return Z_STREAM_ERROR;
  const size_t output_len = tinfl_decompress_mem_to_mem(
      stream->next_out, stream->avail_out, stream->next_in, stream->avail_in,
      TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  if (output_len == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED)
    return Z_STREAM_ERROR;
  stream->total_in = stream->avail_in;
  stream->total_out = (uLong)output_len;
  stream->avail_in = 0;
  stream->avail_out -= (uInt)output_len;
  return Z_STREAM_END;
}

static inline int inflateEnd(z_stream *stream) {
  return stream == NULL ? Z_STREAM_ERROR : Z_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* ESP_PLATFORM */

#endif
