#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

namespace {

constexpr size_t kMaximumInputBytes = 4092;

uint32_t next_random(uint32_t &state) {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return state;
}

}  // namespace

int main(int argc, char **argv) {
  unsigned long runs = 4096;
  if (argc == 2) {
    char *end = nullptr;
    errno = 0;
    runs = std::strtoul(argv[1], &end, 10);
    if (errno != 0 || end == argv[1] || *end != '\0' || runs == 0)
      return 2;
  }

  uint8_t input[kMaximumInputBytes];
  uint32_t state = 0x44524d31U;
  for (unsigned long iteration = 0; iteration < runs; ++iteration) {
    size_t size = next_random(state) % (sizeof(input) + 1U);
    for (size_t i = 0; i < size; ++i)
      input[i] = static_cast<uint8_t>(next_random(state));

    /* Repeatedly reach the Journaline cache/update path with structured IDs. */
    if (size >= 3 && iteration % 3U == 0) {
      input[0] = static_cast<uint8_t>(iteration >> 8);
      input[1] = static_cast<uint8_t>(iteration);
      input[2] = static_cast<uint8_t>(0x40U | (iteration & 7U));
    }

    /* A valid final stored DEFLATE block reaches the post-inflate parser. */
    if (iteration % 17U == 0) {
      constexpr uint16_t payload = 8;
      input[0] = 1;
      input[1] = static_cast<uint8_t>(payload);
      input[2] = 0;
      input[3] = static_cast<uint8_t>(~payload);
      input[4] = static_cast<uint8_t>(~payload >> 8);
      for (size_t i = 0; i < payload; ++i)
        input[5 + i] = static_cast<uint8_t>(next_random(state));
      size = 5 + payload;
    }
    LLVMFuzzerTestOneInput(input, size);
  }
  std::printf("Journaline fuzz smoke: %lu deterministic inputs passed\n", runs);
  return 0;
}
