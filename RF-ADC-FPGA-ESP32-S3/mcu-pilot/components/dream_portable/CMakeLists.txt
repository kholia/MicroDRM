idf_component_register(SRCS "dream_pilot.c" INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -O3 -Wall -Wextra)

