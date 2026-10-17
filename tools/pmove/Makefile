CC = gcc
CFLAGS = -std=c99 -O2 -Wall -Wextra -Wpedantic -ffp-contract=off -fno-fast-math
.PHONY: test reference sanitize clean
test_zero_pmove: zero_pmove.c zero_pred.c test_zero_pmove.c test_reference.c zero_pmove.h zero_pred.h test_reference.h
	$(CC) $(CFLAGS) zero_pmove.c zero_pred.c test_zero_pmove.c test_reference.c -lm -o $@
test: test_zero_pmove
	./test_zero_pmove
reference:
	python3 -B make_reference.py
sanitize:
	$(CC) $(CFLAGS) -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer zero_pmove.c zero_pred.c test_zero_pmove.c test_reference.c -lm -o test_zero_pmove_sanitize
	./test_zero_pmove_sanitize
clean:
	$(RM) test_zero_pmove test_zero_pmove.exe test_zero_pmove_sanitize
