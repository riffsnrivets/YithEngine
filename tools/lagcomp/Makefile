CC = gcc
CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math
.PHONY: test sanitize clean
test_zero_lagcomp: zero_lagcomp.c zero_lagcomp.h test_zero_lagcomp.c test_support/zero_pmove.c test_support/zero_pmove.h
	$(CC) $(CFLAGS) zero_lagcomp.c test_zero_lagcomp.c test_support/zero_pmove.c -lm -o $@
test: test_zero_lagcomp
	./test_zero_lagcomp
sanitize:
	$(CC) $(CFLAGS) -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer zero_lagcomp.c test_zero_lagcomp.c test_support/zero_pmove.c -lm -o test_zero_lagcomp_sanitize
	./test_zero_lagcomp_sanitize
clean:
	$(RM) test_zero_lagcomp test_zero_lagcomp.exe test_zero_lagcomp_sanitize
