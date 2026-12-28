#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <SDL.h>
#ifdef __APPLE__
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#endif

#include "Vdrm_iq_ingress.h"
#include "verilated.h"

namespace {

constexpr size_t kFftSize = 2048;
constexpr double kSampleRate = 24000.0;
constexpr double kPi = 3.14159265358979323846;

void tick(Vdrm_iq_ingress &dut, VerilatedContext &context) {
  dut.clk = 0;
  dut.eval();
  context.timeInc(1);
  dut.clk = 1;
  dut.eval();
  context.timeInc(1);
}

void reset(Vdrm_iq_ingress &dut, VerilatedContext &context) {
  dut.reset_n = 0;
  dut.input_valid = 0;
  dut.output_ready = 1;
  for (int cycle = 0; cycle < 8; ++cycle)
    tick(dut, context);
  dut.reset_n = 1;
}

void fft(std::vector<std::complex<double>> &data) {
  for (size_t i = 1, j = 0; i < data.size(); ++i) {
    size_t bit = data.size() >> 1;
    for (; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if (i < j)
      std::swap(data[i], data[j]);
  }
  for (size_t length = 2; length <= data.size(); length <<= 1) {
    const std::complex<double> step =
        std::polar(1.0, -2.0 * kPi / static_cast<double>(length));
    for (size_t base = 0; base < data.size(); base += length) {
      std::complex<double> phase{1.0, 0.0};
      for (size_t index = 0; index < length / 2; ++index) {
        const auto even = data[base + index];
        const auto odd = data[base + index + length / 2] * phase;
        data[base + index] = even + odd;
        data[base + index + length / 2] = even - odd;
        phase *= step;
      }
    }
  }
}

std::vector<float> calculateSpectrum(
    const std::vector<std::complex<double>> &ring, size_t writePosition,
    size_t available) {
  std::vector<std::complex<double>> bins(kFftSize);
  const size_t valid = std::min(available, kFftSize);
  const size_t zeroes = kFftSize - valid;
  for (size_t index = 0; index < valid; ++index) {
    const size_t source = (writePosition + kFftSize - valid + index) % kFftSize;
    const size_t destination = zeroes + index;
    const double window = 0.5 - 0.5 * std::cos(
        2.0 * kPi * destination / static_cast<double>(kFftSize - 1));
    bins[destination] = ring[source] * window;
  }
  fft(bins);
  std::vector<float> spectrum(kFftSize);
  const double fullScale = 32768.0 * static_cast<double>(kFftSize) * 0.5;
  for (size_t x = 0; x < kFftSize; ++x) {
    const size_t bin = (x + kFftSize / 2) % kFftSize;
    spectrum[x] = static_cast<float>(20.0 * std::log10(
        std::max(std::abs(bins[bin]) / fullScale, 1.0e-9)));
  }
  return spectrum;
}

void drawGrid(int width, int height) {
  glColor3f(0.13f, 0.19f, 0.17f);
  glBegin(GL_LINES);
  for (int division = 0; division <= 12; ++division) {
    const float x = width * division / 12.0f;
    glVertex2f(x, 0.0f);
    glVertex2f(x, static_cast<float>(height));
  }
  for (int division = 0; division <= 10; ++division) {
    const float y = height * division / 10.0f;
    glVertex2f(0.0f, y);
    glVertex2f(static_cast<float>(width), y);
  }
  glEnd();
  glColor3f(0.35f, 0.48f, 0.42f);
  glBegin(GL_LINES);
  glVertex2f(width / 2.0f, 0.0f);
  glVertex2f(width / 2.0f, static_cast<float>(height));
  glEnd();
}

void drawSpectrum(const std::vector<float> &spectrum, int width, int height,
                  float floorDb) {
  glColor3f(0.20f, 1.0f, 0.48f);
  glLineWidth(1.5f);
  glBegin(GL_LINE_STRIP);
  for (size_t index = 0; index < spectrum.size(); ++index) {
    const float x = static_cast<float>(index) * width /
                    static_cast<float>(spectrum.size() - 1);
    const float normalized = std::clamp(
        (spectrum[index] - floorDb) / -floorDb, 0.0f, 1.0f);
    glVertex2f(x, normalized * height);
  }
  glEnd();
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 2 && argc != 3) {
    std::fprintf(stderr, "usage: %s fixture.cs8 [auto-close-seconds]\n", argv[0]);
    return 2;
  }
  const double autoCloseSeconds = argc == 3 ? std::atof(argv[2]) : 0.0;
  if (autoCloseSeconds < 0.0) {
    std::fprintf(stderr, "auto-close-seconds must be non-negative\n");
    return 2;
  }
  std::ifstream input(argv[1], std::ios::binary);
  if (!input) {
    std::perror(argv[1]);
    return 2;
  }
  const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(input),
                                   std::istreambuf_iterator<char>()};
  if (bytes.empty() || bytes.size() % 2 != 0) {
    std::fprintf(stderr, "invalid interleaved CS8 input\n");
    return 2;
  }

  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
    std::fprintf(stderr, "SDL initialization failed: %s\n", SDL_GetError());
    return 1;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_Window *window = SDL_CreateWindow(
      "Dream FPGA Verilator spectrum", SDL_WINDOWPOS_CENTERED,
      SDL_WINDOWPOS_CENTERED, 1100, 620,
      SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
  if (window == nullptr) {
    std::fprintf(stderr, "SDL window creation failed: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }
  SDL_GLContext glContext = SDL_GL_CreateContext(window);
  if (glContext == nullptr) {
    std::fprintf(stderr, "OpenGL context creation failed: %s\n", SDL_GetError());
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  SDL_GL_SetSwapInterval(1);

  VerilatedContext verilatedContext;
  verilatedContext.commandArgs(argc, argv);
  Vdrm_iq_ingress dut{&verilatedContext};
  reset(dut, verilatedContext);
  std::vector<std::complex<double>> ring(kFftSize);
  size_t writePosition = 0;
  size_t available = 0;
  size_t offset = 0;
  bool paused = false;
  bool running = true;
  float floorDb = -100.0f;
  uint64_t previousTicks = SDL_GetPerformanceCounter();
  double sampleCredit = 0.0;

  while (running) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_QUIT)
        running = false;
      if (event.type == SDL_KEYDOWN) {
        switch (event.key.keysym.sym) {
          case SDLK_ESCAPE:
          case SDLK_q:
            running = false;
            break;
          case SDLK_SPACE:
            paused = !paused;
            break;
          case SDLK_r:
            offset = 0;
            writePosition = 0;
            available = 0;
            std::fill(ring.begin(), ring.end(), std::complex<double>{});
            reset(dut, verilatedContext);
            paused = false;
            break;
          case SDLK_UP:
            floorDb = std::min(-40.0f, floorDb + 10.0f);
            break;
          case SDLK_DOWN:
            floorDb = std::max(-160.0f, floorDb - 10.0f);
            break;
          default:
            break;
        }
      }
    }

    const uint64_t now = SDL_GetPerformanceCounter();
    const double elapsed = static_cast<double>(now - previousTicks) /
                           SDL_GetPerformanceFrequency();
    previousTicks = now;
    if (!paused && offset < bytes.size()) {
      sampleCredit = std::min(sampleCredit + elapsed * kSampleRate, 2400.0);
      const size_t samples = static_cast<size_t>(sampleCredit);
      sampleCredit -= samples;
      for (size_t sample = 0; sample < samples && offset < bytes.size(); ++sample) {
        dut.input_i = bytes[offset];
        dut.input_q = bytes[offset + 1];
        dut.input_valid = 1;
        dut.output_ready = 1;
        tick(dut, verilatedContext);
        offset += 2;
        if (dut.output_valid) {
          ring[writePosition] = {
              static_cast<int16_t>(dut.output_i),
              static_cast<int16_t>(dut.output_q)};
          writePosition = (writePosition + 1) % kFftSize;
          ++available;
        }
      }
    }

    const auto spectrum = calculateSpectrum(ring, writePosition, available);
    const auto peak = std::max_element(spectrum.begin(), spectrum.end());
    const ptrdiff_t peakBin = peak - spectrum.begin();
    const double peakHz = (peakBin - static_cast<ptrdiff_t>(kFftSize / 2)) *
                          kSampleRate / kFftSize;
    const double played = (offset / 2) / kSampleRate;
    char title[256];
    std::snprintf(title, sizeof(title),
                  "Dream FPGA / Verilator | %5.2f s | peak %+7.1f Hz %6.1f dBFS | "
                  "span +/-12 kHz | SPACE pause, R restart, arrows range",
                  played, peakHz, *peak);
    SDL_SetWindowTitle(window, title);

    int drawableWidth = 0;
    int drawableHeight = 0;
    SDL_GL_GetDrawableSize(window, &drawableWidth, &drawableHeight);
    glViewport(0, 0, drawableWidth, drawableHeight);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, drawableWidth, 0.0, drawableHeight, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.018f, 0.028f, 0.024f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    drawGrid(drawableWidth, drawableHeight);
    drawSpectrum(spectrum, drawableWidth, drawableHeight, floorDb);
    SDL_GL_SwapWindow(window);
    if (autoCloseSeconds > 0.0 && played >= autoCloseSeconds)
      running = false;
    SDL_Delay(1);
  }

  dut.final();
  SDL_GL_DeleteContext(glContext);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
