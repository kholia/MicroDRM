#ifndef DREAM_CH32H417_ZLIB_COMPAT_H
#define DREAM_CH32H417_ZLIB_COMPAT_H

// One-shot zlib compatibility layer for compressed Journaline/MOT objects.
#include <stddef.h>
#include "dream_tiny_inflate.h"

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
#define Z_NO_FLUSH 0
#define Z_FINISH 4
#define MAX_WBITS 15

static inline int inflateInit2(z_stream *stream, int window_bits) {
  if (stream == NULL || window_bits != -MAX_WBITS)
    return Z_STREAM_ERROR;
  stream->total_in = 0;
  stream->total_out = 0;
  return Z_OK;
}

static inline int inflate(z_stream *stream, int flush) {
  size_t output_size = 0;
  if (stream == NULL || (flush != Z_FINISH && flush != Z_NO_FLUSH) ||
      dream_tiny_inflate_raw(stream->next_out, stream->avail_out, &output_size,
                             stream->next_in, stream->avail_in) != 0)
    return Z_STREAM_ERROR;
  stream->total_in = stream->avail_in;
  stream->total_out = (uLong)output_size;
  stream->avail_in = 0;
  stream->avail_out -= (uInt)output_size;
  return Z_STREAM_END;
}

static inline int inflateEnd(z_stream *stream) {
  return stream == NULL ? Z_STREAM_ERROR : Z_OK;
}

#ifdef __cplusplus
}
#endif

#endif
