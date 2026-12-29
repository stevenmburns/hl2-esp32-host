CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
PYTHON ?= python3

test: test_hl2_proto test_tuning test_ssb test_resamp test_ftx test_buck_plan golden_ep6.bin
	./test_hl2_proto golden_ep6.bin
	./test_tuning
	./test_ssb
	./test_resamp
	./test_ftx
	./test_buck_plan
	$(PYTHON) -I ../../tools/wiring_page.py --check
	$(PYTHON) -I ../../tools/stripboard.py --check
	$(PYTHON) -I ../../tools/pcb_placement.py --check
	$(PYTHON) -I ../../tools/power_page.py --check

# Packets encoded by the independent Python fake HL2.
golden_ep6.bin: ../../tools/fake_hl2.py
	$(PYTHON) -I ../../tools/fake_hl2.py --write-golden $@

test_hl2_proto: test_hl2_proto.c ../main/hl2_proto.c ../main/hl2_proto.h
	$(CC) $(CFLAGS) -o $@ test_hl2_proto.c ../main/hl2_proto.c

test_tuning: test_tuning.c ../main/tuning.c ../main/tuning.h ../main/pins.c ../main/pins.h
	$(CC) $(CFLAGS) -o $@ test_tuning.c ../main/tuning.c ../main/pins.c

test_buck_plan: test_buck_plan.c ../main/buck_plan.c ../main/buck_plan.h
	$(CC) $(CFLAGS) -o $@ test_buck_plan.c ../main/buck_plan.c

SSB_SRC = ../main/ssb_rx.c ../main/fir_design.c ../main/agc.c
test_ssb: test_ssb.c $(SSB_SRC) ../main/ssb_rx.h ../main/fir_design.h ../main/agc.h ../main/dsp_dot.h
	$(CC) $(CFLAGS) -o $@ test_ssb.c $(SSB_SRC) -lm

test_resamp: test_resamp.c ../main/resamp.c ../main/resamp.h ../main/audio_fifo.h ../main/audio_cfg.h ../main/dsp_dot.h ../main/fir_design.c ../main/fir_design.h
	$(CC) $(CFLAGS) -o $@ test_resamp.c ../main/resamp.c ../main/fir_design.c -lm

# ft8_lib (vendored), built as upstream ships it: no extra warnings.
FT8LIB = ../components/ft8_lib
# ldpc.c is replaced by ../main/ftx_ldpc.c (as in the firmware build); the
# original is compiled separately under other names for comparison.
FT8LIB_SRC = $(filter-out %/ldpc.c,$(wildcard $(FT8LIB)/ft8/*.c)) $(FT8LIB)/common/monitor.c $(FT8LIB)/fft/kiss_fft.c $(FT8LIB)/fft/kiss_fftr.c
FT8LIB_HDR = $(wildcard $(FT8LIB)/ft8/*.h $(FT8LIB)/common/*.h $(FT8LIB)/fft/*.h)
LIBCFLAGS ?= -std=gnu11 -w -O2 -g -fsanitize=address,undefined

libft8_host.a: $(FT8LIB_SRC) $(FT8LIB_HDR)
	rm -rf .ft8obj && mkdir -p .ft8obj
	cd .ft8obj && $(CC) $(LIBCFLAGS) -I../$(FT8LIB) -c $(addprefix ../,$(FT8LIB_SRC))
	$(AR) rcs $@ .ft8obj/*.o

FTX_SRC = ../main/ftx_log.c ../main/ftx_rx.c ../main/ftx_demod.c ../main/ftx_osd.c ../main/ftx_subtract.c ../main/ftx_slot.c ../main/ftx_ldpc.c ../main/ssb_rx.c ../main/fir_design.c
FTX_HDR = ../main/ftx_log.h ../main/ftx_rx.h ../main/ftx_demod.h ../main/ftx_osd.h ../main/ftx_subtract.h ../main/ftx_slot.h ../main/ssb_rx.h ../main/fir_design.h ../main/dsp_dot.h ftx_synth.h
ref_ldpc.o: $(FT8LIB)/ft8/ldpc.c
	$(CC) $(LIBCFLAGS) -I$(FT8LIB) -Dbp_decode=ref_bp_decode -Dldpc_decode=ref_ldpc_decode -c -o $@ $<

test_ftx: test_ftx.c $(FTX_SRC) $(FTX_HDR) libft8_host.a ref_ldpc.o
	$(CC) $(CFLAGS) -I../main -I$(FT8LIB) -o $@ test_ftx.c $(FTX_SRC) ref_ldpc.o libft8_host.a -lm

# Decoder benchmark (not part of `make test`): needs ft8_lib's recordings,
# e.g. FT8_WAV_DIR=/path/to/ft8_lib/test/wav.
ftx_bench: ftx_bench.c $(FTX_SRC) $(FTX_HDR) libft8_host.a
	$(CC) $(CFLAGS) -O2 -I../main -I$(FT8LIB) -o $@ ftx_bench.c $(FTX_SRC) libft8_host.a -lm

# 48 kHz I/Q of the recordings, for ftx_bench iq and the fake HL2.
ftx_mkiq: ftx_mkiq.c ../main/fir_design.c ../main/fir_design.h
	$(CC) -std=c11 -Wall -Wextra -Werror -O2 -I../main -o $@ ftx_mkiq.c ../main/fir_design.c -lm

bench: ftx_bench
	./ftx_bench recordings $(FT8_WAV_DIR) $(MIN_RECALL)
	./ftx_bench sweep

clean:
	rm -rf .ft8obj libft8_host.a ref_ldpc.o test_ftx ftx_bench ftx_mkiq
	rm -f test_resamp test_ssb test_tuning test_hl2_proto golden_ep6.bin

.PHONY: test clean bench
