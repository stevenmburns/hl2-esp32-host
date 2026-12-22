CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined

test: test_hl2_proto
	./test_hl2_proto

test_hl2_proto: test_hl2_proto.c ../main/hl2_proto.c ../main/hl2_proto.h
	$(CC) $(CFLAGS) -o $@ test_hl2_proto.c ../main/hl2_proto.c

clean:
	rm -f test_hl2_proto

.PHONY: test clean
