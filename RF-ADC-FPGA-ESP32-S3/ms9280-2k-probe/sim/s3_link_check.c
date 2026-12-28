#include "../s3-link/main/iq_packet.h"

#include <assert.h>
#include <inttypes.h>
#include <stdio.h>

int main(void)
{
    FILE *spi = fopen("spi_iq.bin", "rb");
    FILE *reference = fopen("expected_iq.bin", "rb");
    assert(spi && reference);
    uint8_t wire[IQ_PACKET_BYTES];
    unsigned packets = 0, clipped = 0, nonzero = 0;
    uint32_t expected_sequence = 0, missing = 0;
    size_t length;
    while ((length = fread(wire, 1, sizeof(wire), spi)) != 0) {
        struct iq_packet packet;
        assert(iq_packet_parse(wire, length, &packet));
        assert(!iq_packet_parse(wire, length - 1, &packet));
        assert(packet.sequence >= expected_sequence);
        if (packets < 4)
            assert(packet.sequence == packets);
        missing += packet.sequence - expected_sequence;
        expected_sequence = packet.sequence + 1;
        assert(fseek(reference, (long)packet.sequence * IQ_PAIRS * 5, SEEK_SET) == 0);
        bool expected_overrange = false;
        for (unsigned i = 0; i < IQ_PAIRS; ++i) {
            uint8_t pair[5];
            assert(fread(pair, 1, sizeof(pair), reference) == sizeof(pair));
            expected_overrange |= pair[0] != 0;
            assert(packet.samples[2 * i] == iq_read_s16(pair + 1));
            assert(packet.samples[2 * i + 1] == iq_read_s16(pair + 3));
            nonzero += packet.samples[2 * i] != 0 || packet.samples[2 * i + 1] != 0;
        }
        assert(packet.overrange == expected_overrange);
        clipped += packet.overrange;
        ++packets;
    }
    assert(!ferror(spi));
    assert(packets == 12 && missing == 4 && clipped == 1 && nonzero > 32);
    fclose(spi);
    fclose(reference);
    printf("Verified %u exact I/Q pairs, one overrange packet, and %" PRIu32
           " whole blocks dropped during the deliberate S3 stall\n", packets * IQ_PAIRS, missing);
}
