#include <cstdint>
#include <cstdio>
#include <vector>

#include "Vuart_tune_rx.h"
#include "verilated.h"

static void tick(Vuart_tune_rx &dut) {
    dut.clk = 0; dut.eval();
    dut.clk = 1; dut.eval();
}

static uint8_t crc8(uint8_t crc, uint8_t value) {
    for (int bit = 7; bit >= 0; --bit)
        crc = ((crc >> 7) ^ ((value >> bit) & 1))
                  ? static_cast<uint8_t>((crc << 1) ^ 0x07)
                  : static_cast<uint8_t>(crc << 1);
    return crc;
}

static void serial_bit(Vuart_tune_rx &dut, bool value) {
    dut.uart_rx = value;
    for (int i = 0; i < 30; ++i) tick(dut);
}

static void serial_byte(Vuart_tune_rx &dut, uint8_t value) {
    serial_bit(dut, false);
    for (int bit = 0; bit < 8; ++bit) serial_bit(dut, value & (1u << bit));
    serial_bit(dut, true);
}

static std::vector<uint8_t> frame(uint8_t sequence, uint32_t word) {
    std::vector<uint8_t> out{0xA5, 0x5A, 0x01, sequence,
        static_cast<uint8_t>(word), static_cast<uint8_t>(word >> 8),
        static_cast<uint8_t>(word >> 16), static_cast<uint8_t>(word >> 24)};
    uint8_t crc = 0;
    for (size_t i = 2; i < out.size(); ++i) crc = crc8(crc, out[i]);
    out.push_back(crc);
    return out;
}

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    Vuart_tune_rx dut;
    dut.reset_n = 0;
    dut.uart_rx = 1;
    for (int i = 0; i < 8; ++i) tick(dut);
    dut.reset_n = 1;
    for (int i = 0; i < 60; ++i) tick(dut);

    constexpr uint32_t initial = 113387137u;
    constexpr uint32_t tuned = 111382819u;
    if (dut.phase_increment != initial) return 1;

    auto bad = frame(1, tuned);
    bad.back() ^= 0x80;
    for (uint8_t byte : bad) serial_byte(dut, byte);
    for (int i = 0; i < 60; ++i) tick(dut);
    if (dut.phase_increment != initial) return 2;

    auto good = frame(2, tuned);
    for (uint8_t byte : good) serial_byte(dut, byte);
    for (int i = 0; i < 60; ++i) tick(dut);
    if (dut.phase_increment != tuned) {
        std::fprintf(stderr, "phase update failed: got=%u expected=%u\n",
                     dut.phase_increment, tuned);
        return 3;
    }
    std::printf("verilator-uart-tune initial=%u tuned=%u crc-reject=PASS verdict=PASS\n",
                initial, tuned);
    return 0;
}
