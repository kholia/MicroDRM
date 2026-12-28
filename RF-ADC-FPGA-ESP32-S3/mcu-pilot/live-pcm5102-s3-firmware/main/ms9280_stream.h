#ifndef MS9280_STREAM_H
#define MS9280_STREAM_H

/* FreeRTOS task entry point. Context is the downstream IQ stream buffer. */
void ms9280_stream_task(void *context);

#endif
