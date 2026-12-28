# KISS FFT provenance

These files were copied from the KISS FFT snapshot in the local `ft8_lib`
checkout at commit `369790fd88c067e5b2e30d64fa6ed489e07243a9`. The upstream project is
<https://github.com/mborgerding/kissfft> and uses the BSD-3-Clause license in
`COPYING`.

Local changes are intentionally small:

- Dream selects `float` or `double` through `kiss_fft_scalar`.
- `KISS_FFT_MALLOC` and `KISS_FFT_FREE` may be supplied by an MCU platform,
  allowing FFT plans to use a caller-selected heap or arena.
