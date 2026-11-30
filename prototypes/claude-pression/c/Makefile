CC ?= gcc
CFLAGS ?= -O3 -march=native -std=c11 -Wall -Wextra -fopenmp
all: tests banc
tests: tests.c pression.h ../../claude/c/sim.h
	$(CC) $(CFLAGS) -o $@ tests.c
banc: banc.c pression.h ../../claude/c/sim.h
	$(CC) $(CFLAGS) -o $@ banc.c
clean:
	rm -f tests banc
.PHONY: all clean
