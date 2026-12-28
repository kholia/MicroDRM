# Vendored libxaac decoder

This is the decoder-only portion of
<https://github.com/ittiam-systems/libxaac> at commit
`b9193197055e1e87f841f73c1a3fbca796b2da09`.

Included upstream trees:

- `decoder/`
- `common/`
- `LICENSE`, `NOTICE`, `MODULE_LICENSE_APACHE2`, and `README_dec.md`

The encoder and upstream build/test scaffolding are omitted because the pilot
only decodes xHE-AAC. `decoder/ixheaacd_api.c` includes the changes recorded in
`mcu-pilot/patches/libxaac-drm-low-memory.patch`: one-channel configuration and
the `DREAM_XHE_NO_MPS` workspace exclusion. The MCU-only mono profile also
sets `DREAM_XHE_COMPILED_CHANNELS=2`, shrinking channel-shaped decoder arrays
whose upstream default reserves six channels. Two is the valid minimum because
mono SBR uses a second lane as work storage. The host build retains six by
default, and the build rejects a count below two or the configured maximum.
The MCU profile likewise retains two AAC bitstream-element slots instead of
the upstream multichannel maximum of ten. The DRM adapter rejects more than
one core channel, but mono xHE-AAC/SBR still needs two slots. This shrinks
unused legacy multichannel and DRC arrays; the host default remains ten.
The pilot also adds
`DREAM_XHE_NO_MPEGD_DRC`, which omits an otherwise embedded 1.8 MB unified-DRC
configuration object that is not referenced by this decoder API. The complete
license and notice are kept alongside the source.
