#ifndef DREAM_ESP32_SOUND_H
#define DREAM_ESP32_SOUND_H

class CSoundInInterface;
class CSoundOutInterface;

CSoundInInterface *dream_esp32_create_sound_in();
CSoundOutInterface *dream_esp32_create_sound_out();

#endif
