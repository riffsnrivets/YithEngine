CC = gcc
Q = ../../Quake
CFLAGS = -I$(Q) -std=c99 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math
.PHONY: test sanitize clean
test_zero_lagcomp: $(Q)/zero_lagcomp.c $(Q)/zero_lagcomp.h test_zero_lagcomp.c $(Q)/zero_pmove.c $(Q)/zero_pmove.h
	$(CC) $(CFLAGS) $(Q)/zero_lagcomp.c test_zero_lagcomp.c $(Q)/zero_pmove.c -lm -o $@
test: test_zero_lagcomp
	./test_zero_lagcomp
sanitize:
	$(CC) $(CFLAGS) -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer $(Q)/zero_lagcomp.c test_zero_lagcomp.c $(Q)/zero_pmove.c -lm -o test_zero_lagcomp_sanitize
	./test_zero_lagcomp_sanitize
clean:
	$(RM) test_zero_lagcomp test_zero_lagcomp.exe test_zero_lagcomp_sanitize
