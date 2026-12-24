# Upstream ft8_lib, unmodified. ft8/ldpc.c is left out: our
# hl2host/main/ftx_ldpc.c provides the same interface, faster on the
# ESP32-S3, and is built here so ft8_lib's decoder links against it.
set(upstream
    "ft8/constants.c" "ft8/crc.c" "ft8/decode.c" "ft8/encode.c"
    "ft8/message.c" "ft8/text.c"
    "common/monitor.c"
    "fft/kiss_fft.c" "fft/kiss_fftr.c")

idf_component_register(
    SRCS ${upstream} "../../main/ftx_ldpc.c"
    INCLUDE_DIRS ".")

# Upstream code is built as it is, without our stricter warnings.
set_source_files_properties(${upstream} PROPERTIES COMPILE_OPTIONS "-w")
