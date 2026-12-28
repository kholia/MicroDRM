# Specs must belong to the selected compiler: picolibc specs also change
# header search paths, so using another toolchain's copy breaks libstdc++.
NANO_SPECS := $(shell $(CC) -print-file-name=nano.specs 2>/dev/null)
NOSYS_SPECS := $(shell $(CC) -print-file-name=nosys.specs 2>/dev/null)
PICOLIBC_SPECS := $(shell $(CC) -print-file-name=picolibc.specs 2>/dev/null)
ifneq ($(and $(wildcard $(NANO_SPECS)),$(wildcard $(NOSYS_SPECS))),)
LIBC_SPECS := --specs=nano.specs --specs=nosys.specs
else ifneq ($(wildcard $(PICOLIBC_SPECS)),)
LIBC_SPECS := --specs=$(PICOLIBC_SPECS)
else
# Host-only targets must remain usable without an installed cross compiler.
# A firmware recipe will report the missing compiler when it runs.
LIBC_SPECS := --specs=nano.specs --specs=nosys.specs
endif
