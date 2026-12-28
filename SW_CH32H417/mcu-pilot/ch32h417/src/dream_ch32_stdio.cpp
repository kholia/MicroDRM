/*
 * CH32H417 has no hosted FILE devices.  Supplying the no-device operations
 * here prevents references in garbage-collected desktop/debug functions from
 * extracting newlib's buffered FILE implementation before --gc-sections runs.
 * The bounded formatter below covers the small conversion subset retained by
 * embedded settings and Journaline without extracting newlib's stdio state.
 */

#include <stdio.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __PICOLIBC__
#include <cerrno>
#include <ctime>
#endif

extern "C" {

#ifdef __PICOLIBC__
// Picolibc leaves the standard streams and process termination to the target.
FILE *const stdin = nullptr;
FILE *const stdout = nullptr;
FILE *const stderr = nullptr;

[[noreturn]] void _exit(int) { __builtin_trap(); }

// Match the no-device behavior of the existing firmware stdio wrappers.
int __wrap_open(const char *, int, ...) {
  errno = ENOSYS;
  return -1;
}

FILE *__wrap_fdopen(int, const char *) {
  errno = ENOSYS;
  return nullptr;
}

clock_t __wrap_clock() { return static_cast<clock_t>(-1); }
#endif

/* Newlib's gmtime() retains an internal invariant assertion.  A failed
   invariant is fatal on this no-FILE target; routing it here avoids dragging
   the entire buffered stdio implementation into flash and static SRAM. */
__attribute__((noreturn)) void __wrap___assert_func(
    const char *, int, const char *, const char *) {
  __builtin_trap();
}

int __wrap_printf(const char *, ...) { return 0; }
int __wrap_vprintf(const char *, va_list) { return 0; }
int __wrap_fprintf(FILE *, const char *, ...) { return 0; }
int __wrap_vfprintf(FILE *, const char *, va_list) { return 0; }
int __wrap_puts(const char *) { return 0; }
int __wrap_fputs(const char *, FILE *) { return 0; }
int __wrap_fputc(int c, FILE *) { return c; }

namespace {

struct BoundedOutput {
  char *dst;
  size_t capacity;
  size_t length;

  void put(char c) {
    if (capacity != 0 && length + 1 < capacity) dst[length] = c;
    ++length;
  }

  void finish() {
    if (capacity != 0) dst[length < capacity ? length : capacity - 1] = '\0';
  }
};

void put_unsigned(BoundedOutput &out, unsigned long value, unsigned base,
                  unsigned width, bool zero_pad) {
  /* Decimal needs 10 digits for RV32 ULONG_MAX (20 for RV64). The former
     hex-sized buffer held only nine on RV32 and overwrote the stack while
     formatting long-running counters and AVERROR_INVALIDDATA. */
  char digits[3 * sizeof(value)];
  unsigned count = 0;
  do {
    const unsigned digit = (unsigned)(value % base);
    digits[count++] = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
    value /= base;
  } while (value != 0);
  while (width > count) {
    out.put(zero_pad ? '0' : ' ');
    --width;
  }
  while (count != 0) out.put(digits[--count]);
}

int tiny_vsnprintf(char *dst, size_t capacity, const char *format, va_list ap) {
  BoundedOutput out = {dst, capacity, 0};
  while (*format != '\0') {
    if (*format++ != '%') {
      out.put(format[-1]);
      continue;
    }
    if (*format == '%') {
      ++format;
      out.put('%');
      continue;
    }

    bool zero_pad = false;
    if (*format == '0') {
      zero_pad = true;
      ++format;
    }
    unsigned width = 0;
    while (*format >= '0' && *format <= '9')
      width = width * 10u + (unsigned)(*format++ - '0');
    if (*format == '.') {
      ++format;
      while (*format >= '0' && *format <= '9') ++format;
    }
    const bool is_long = *format == 'l';
    if (is_long) ++format;
    const char conversion = *format == '\0' ? '\0' : *format++;

    if (conversion == 'd' || conversion == 'i') {
      const long value = is_long ? va_arg(ap, long) : va_arg(ap, int);
      unsigned long magnitude;
      if (value < 0) {
        out.put('-');
        magnitude = (unsigned long)(-(value + 1)) + 1u;
      } else {
        magnitude = (unsigned long)value;
      }
      put_unsigned(out, magnitude, 10, width, zero_pad);
    } else if (conversion == 'u' || conversion == 'x' || conversion == 'X') {
      const unsigned long value = is_long ? va_arg(ap, unsigned long)
                                          : va_arg(ap, unsigned int);
      put_unsigned(out, value, conversion == 'u' ? 10 : 16, width, zero_pad);
    } else if (conversion == 'c') {
      out.put((char)va_arg(ap, int));
    } else if (conversion == 's') {
      const char *s = va_arg(ap, const char *);
      if (s == NULL) s = "(null)";
      while (*s != '\0') out.put(*s++);
    } else if (conversion == 'f') {
      /* newlib-nano also omits float formatting unless explicitly linked. */
      (void)va_arg(ap, double);
      out.put('0');
    } else if (conversion != '\0') {
      out.put('%');
      out.put(conversion);
    }
  }
  out.finish();
  return (int)out.length;
}

}  // namespace

int __wrap_vsnprintf(char *dst, size_t capacity, const char *format,
                     va_list ap) {
  return tiny_vsnprintf(dst, capacity, format, ap);
}

int __wrap_snprintf(char *dst, size_t capacity, const char *format, ...) {
  va_list ap;
  va_start(ap, format);
  const int length = tiny_vsnprintf(dst, capacity, format, ap);
  va_end(ap);
  return length;
}

int dream_ch32_snprintf(char *dst, size_t capacity, const char *format, ...) {
  va_list ap;
  va_start(ap, format);
  const int length = tiny_vsnprintf(dst, capacity, format, ap);
  va_end(ap);
  return length;
}

FILE *__wrap_fopen(const char *, const char *) { return NULL; }
int __wrap_fclose(FILE *) { return -1; }
size_t __wrap_fread(void *, size_t, size_t, FILE *) { return 0; }
size_t __wrap_fwrite(const void *, size_t, size_t, FILE *) { return 0; }
int __wrap_fseek(FILE *, long, int) { return -1; }
long __wrap_ftell(FILE *) { return -1; }
int __wrap_feof(FILE *) { return 1; }
int __wrap_fflush(FILE *) { return 0; }

static uint32_t random_state = UINT32_C(1);

void __wrap_srand(unsigned seed) { random_state = seed != 0 ? seed : 1u; }

int __wrap_rand(void) {
  /* Deterministic, reentrancy-free fallback for dormant DSP test helpers. */
  uint32_t value = random_state;
  value ^= value << 13;
  value ^= value >> 17;
  value ^= value << 5;
  random_state = value;
  return (int)(value & UINT32_C(0x7fffffff));
}

}  // extern "C"
