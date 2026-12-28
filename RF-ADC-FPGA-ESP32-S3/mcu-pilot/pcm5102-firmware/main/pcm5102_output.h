#ifndef PCM5102_OUTPUT_H
#define PCM5102_OUTPUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pcm5102_output pcm5102_output;

int pcm5102_output_open(pcm5102_output **output);
int pcm5102_output_write(const int16_t *samples, size_t sample_count,
                         uint32_t sample_rate, uint32_t channels,
                         void *context);
void pcm5102_output_close(pcm5102_output *output);
uint64_t pcm5102_output_bytes(const pcm5102_output *output);

#ifdef __cplusplus
}
#endif

#endif
