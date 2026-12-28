"""Quisk configuration for the fixed-tuned Dream USB IQ prototype."""
import sys

hardware_file_name = "quisk_hardware_fixed.py"
fixed_vfo_freq = 792000

use_sdriq = 0
use_rx_udp = 0
use_soapy = 0
sample_rate = 48000
playback_rate = 48000
channel_i = 0                 # USB stereo left
channel_q = 1                 # USB stereo right
channel_delay = -1            # channels are simultaneous in FPGA logic

# Quisk accepts "portaudio:text" to select a capture device whose name
# contains text.  If Quisk shows a different name, replace the text after the
# colon.
if sys.platform == "darwin":
    name_of_sound_capt = "portaudio:Dream USB IQ"
elif sys.platform == "win32":
    name_of_sound_capt = "Primary"
else:
    # Prefer an explicit ALSA hw device for stable IQ timing.  Find CARD/DEV
    # with `arecord -l`, then replace this value if the prototype is not card 1.
    name_of_sound_capt = "hw:1"

# Keep receive audio on the normal system output. This can also be selected
# from Quisk's Config -> Sound screen.
if sys.platform == "darwin":
    name_of_sound_play = "portaudiodefault"
elif sys.platform == "win32":
    name_of_sound_play = "Primary"
else:
    name_of_sound_play = "default"

default_mode = "AM"
add_extern_demod = ""
