#include "dream_ch32_banked_iq.h"
#include <algorithm>
#include <cassert>
#include <cstdio>

static uint32_t pattern(uint32_t counter) { return counter * 37u + 19u; }

template <size_t Primary, size_t Spill> void exercise() {
  constexpr size_t capacity = Primary + Spill;
  uint32_t primary[Primary + 2] = {};
  uint32_t spill[Spill + 2] = {};
  primary[0] = primary[Primary + 1] = 0x12345678u;
  spill[0] = spill[Spill + 1] = 0x87654321u;
  uint32_t read = UINT32_MAX - 2048u, write = read, random = 31;
  auto span = [&](uint32_t counter, size_t *available) {
    return dream_ch32_banked_iq_span<Primary, Spill>(
        counter, primary + 1, Spill ? spill + 1 : nullptr, available);
  };
  // Every physical boundary, including counter wrap, must yield a safe span.
  for (uint32_t index = 0; index < capacity * 2; ++index) {
    size_t n = 0;
    uint32_t *p = span(index, &n);
    assert(n > 0 && n <= capacity);
    const size_t slot = index & (capacity - 1);
    assert(p == (slot < Primary ? primary + 1 + slot :
                                spill + 1 + slot - Primary));
    assert(n == (slot < Primary ? Primary - slot : capacity - slot));
  }
  for (unsigned step = 0; step < 100000; ++step) {
    random = random * 1664525u + 1013904223u;
    // ADC-sized writes and foreground-sized reads share no bank assumptions.
    const size_t offered = 19u + (random & 1u);
    if (capacity - uint32_t(write - read) >= offered) {
      size_t left = offered;
      while (left) {
        size_t n = 0;
        uint32_t *p = span(write, &n);
        n = std::min(n, left);
        for (size_t i = 0; i < n; ++i) p[i] = pattern(write + i);
        write += n;
        left -= n;
      }
    }
    if ((random & 31u) == 0u || step == 99999) {
      size_t left = uint32_t(write - read);
      while (left) {
        size_t n = 0;
        const uint32_t *p = span(read, &n);
        n = std::min(n, std::min(left, size_t(640)));
        for (size_t i = 0; i < n; ++i) assert(p[i] == pattern(read + i));
        read += n;
        left -= n;
      }
    }
    assert(uint32_t(write - read) <= capacity);
    assert(primary[0] == 0x12345678u && primary[Primary + 1] == 0x12345678u);
    assert(spill[0] == 0x87654321u && spill[Spill + 1] == 0x87654321u);
  }
  assert(read == write);
}

int main() {
  exercise<4096, 4096>();
  exercise<4096, 0>();
  std::puts("banked IQ: bank boundaries, ordering, counter wrap, guards PASS");
}
