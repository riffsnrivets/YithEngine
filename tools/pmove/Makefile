CC = gcc
Q = ../../Quake
CFLAGS = -I$(Q) -std=c99 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math
.PHONY: test reference sanitize clean
test_zero_pmove: $(Q)/zero_pmove.c $(Q)/zero_pred.c test_zero_pmove.c test_reference.c $(Q)/zero_pmove.h $(Q)/zero_pred.h test_reference.h
	$(CC) $(CFLAGS) $(Q)/zero_pmove.c $(Q)/zero_pred.c test_zero_pmove.c test_reference.c -lm -o $@
test: test_zero_pmove
	./test_zero_pmove
reference:
	python3 -B make_reference.py
sanitize:
	$(CC) $(CFLAGS) -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer $(Q)/zero_pmove.c $(Q)/zero_pred.c test_zero_pmove.c test_reference.c -lm -o test_zero_pmove_sanitize
	./test_zero_pmove_sanitize
clean:
	$(RM) test_zero_pmove test_zero_pmove.exe test_zero_pmove_sanitize
