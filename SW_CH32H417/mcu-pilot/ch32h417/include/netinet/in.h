#ifndef DREAM_CH32H417_NETINET_IN_H
#define DREAM_CH32H417_NETINET_IN_H

#if defined(DREAM_CH32_NATIVE_PROFILE)
# include_next <netinet/in.h>
#else
#include <stdint.h>

/* A host analyzer may have pulled platform byte-order macros in through a C++
   standard header before it reaches this freestanding compatibility header. */
#ifdef htons
#undef htons
#endif
#ifdef ntohs
#undef ntohs
#endif
#ifdef htonl
#undef htonl
#endif
#ifdef ntohl
#undef ntohl
#endif

static inline uint16_t htons(uint16_t value) {
  return (uint16_t)((value << 8) | (value >> 8));
}
static inline uint16_t ntohs(uint16_t value) { return htons(value); }
static inline uint32_t htonl(uint32_t value) {
  return ((value & UINT32_C(0x000000ff)) << 24) |
         ((value & UINT32_C(0x0000ff00)) << 8) |
         ((value & UINT32_C(0x00ff0000)) >> 8) |
         ((value & UINT32_C(0xff000000)) >> 24);
}
static inline uint32_t ntohl(uint32_t value) { return htonl(value); }
#endif

#endif
