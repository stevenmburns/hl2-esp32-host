CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
PYTHON ?= python3

test: test_hl2_proto test_tuning test_ssb test_resamp golden_ep6.bin
	./test_hl2_proto golden_ep6.bin
	./test_tuning
	./test_ssb
	./test_resamp

# Packets encoded by the independent Python fake HL2.
golden_ep6.bin: ../../tools/fake_hl2.py
	$(PYTHON) -I ../../tools/fake_hl2.py --write-golden $@

test_hl2_proto: test_hl2_proto.c ../main/hl2_proto.c ../main/hl2_proto.h
	$(CC) $(CFLAGS) -o $@ test_hl2_proto.c ../main/hl2_proto.c

test_tuning: test_tuning.c ../main/tuning.c ../main/tuning.h
	$(CC) $(CFLAGS) -o $@ test_tuning.c ../main/tuning.c

SSB_SRC = ../main/ssb_rx.c ../main/fir_design.c ../main/agc.c
test_ssb: test_ssb.c $(SSB_SRC) ../main/ssb_rx.h ../main/fir_design.h ../main/agc.h ../main/dsp_dot.h
	$(CC) $(CFLAGS) -o $@ test_ssb.c $(SSB_SRC) -lm

test_resamp: test_resamp.c ../main/resamp.c ../main/resamp.h ../main/audio_fifo.h ../main/audio_cfg.h ../main/dsp_dot.h ../main/fir_design.c ../main/fir_design.h
	$(CC) $(CFLAGS) -o $@ test_resamp.c ../main/resamp.c ../main/fir_design.c -lm

clean:
	rm -f test_resamp test_ssb test_tuning test_hl2_proto golden_ep6.bin

.PHONY: test clean
