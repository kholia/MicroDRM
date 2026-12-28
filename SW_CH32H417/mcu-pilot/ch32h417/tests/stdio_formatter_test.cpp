#include <climits>
#include <cstdio>
#include <cstring>

extern "C" int dream_ch32_snprintf(char *, size_t, const char *, ...);

int main() {
  char expected[128], actual[128];
  const unsigned long values[] = {0, 999999999UL, 1000000000UL,
      1094995529UL, 4294967295UL, ULONG_MAX};
  for (unsigned long value : values) {
    const int want = std::snprintf(expected, sizeof(expected), "%lu %08lx", value, value);
    const int got = dream_ch32_snprintf(actual, sizeof(actual), "%lu %08lx", value, value);
    if (want != got || std::strcmp(expected, actual)) return 1;
  }
  const long signedValues[] = {LONG_MIN, INT_MIN, -1094995529L, -1, 0, LONG_MAX};
  for (long value : signedValues) {
    const int want = std::snprintf(expected, sizeof(expected), "%ld", value);
    const int got = dream_ch32_snprintf(actual, sizeof(actual), "%ld", value);
    if (want != got || std::strcmp(expected, actual)) return 2;
  }
  char guarded[] = {'A', 'B', 'C', 'D', 'E', 'F'};
  if (dream_ch32_snprintf(guarded + 1, 3, "%lu", ULONG_MAX) <= 3 ||
      guarded[0] != 'A' || guarded[3] != '\0' || guarded[4] != 'E' ||
      guarded[5] != 'F') return 3;
  if (dream_ch32_snprintf(nullptr, 0, "%lu", 4294967295UL) != 10) return 4;
  std::puts("PASS: decimal/hex extremes and bounded output");
  return 0;
}
