SOLIDCRAFT_CLI ?= solidcraft-cli
MODEL ?= Magnetic_Antenna_Enclosure_V9.sc
PRINT_DIR ?= build/print

.PHONY: all stl
.DELETE_ON_ERROR:

all: stl

stl: $(PRINT_DIR)/Case.stl $(PRINT_DIR)/Cover.stl

# Export the named enclosure body and lay its marked face on the print bed.
$(PRINT_DIR)/%.stl: $(MODEL) Makefile | $(PRINT_DIR)
	"$(SOLIDCRAFT_CLI)" exec --in "$<" file.export '{"path":"$@","bodies":["$*"],"quality":"standard","lay_on_print_faces":true}'

$(PRINT_DIR):
	mkdir -p "$@"
