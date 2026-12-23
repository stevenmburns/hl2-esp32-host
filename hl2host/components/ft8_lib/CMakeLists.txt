idf_component_register(
    SRCS "ft8/constants.c" "ft8/crc.c" "ft8/decode.c" "ft8/encode.c"
         "ft8/ldpc.c" "ft8/message.c" "ft8/text.c"
         "common/monitor.c"
         "fft/kiss_fft.c" "fft/kiss_fftr.c"
    INCLUDE_DIRS ".")
# Upstream code: build it as it is, without our stricter warnings.
target_compile_options(${COMPONENT_LIB} PRIVATE -w -O2)
