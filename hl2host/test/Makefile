CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
PYTHON ?= python3

test: test_hl2_proto test_tuning golden_ep6.bin
	./test_hl2_proto golden_ep6.bin
	./test_tuning

# Packets encoded by the independent Python fake HL2.
golden_ep6.bin: ../../tools/fake_hl2.py
	$(PYTHON) -I ../../tools/fake_hl2.py --write-golden $@

test_hl2_proto: test_hl2_proto.c ../main/hl2_proto.c ../main/hl2_proto.h
	$(CC) $(CFLAGS) -o $@ test_hl2_proto.c ../main/hl2_proto.c

test_tuning: test_tuning.c ../main/tuning.c ../main/tuning.h
	$(CC) $(CFLAGS) -o $@ test_tuning.c ../main/tuning.c

clean:
	rm -f test_tuning test_hl2_proto golden_ep6.bin

.PHONY: test clean
