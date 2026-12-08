CC ?= gcc
CFLAGS ?= -O3 -march=native -std=c11 -Wall -Wextra -fopenmp
# Les en-têtes locaux relaient ceux de engines/ (issue #72) : les cibles dépendent aussi des fichiers relayés.
SIM = pression.h ../../claude/c/sim.h $(wildcard ../../../engines/margolus/*.h ../../../engines/common/blocks/*.h)
all: tests banc
tests: tests.c $(SIM)
	$(CC) $(CFLAGS) -o $@ tests.c
banc: banc.c $(SIM)
	$(CC) $(CFLAGS) -o $@ banc.c
clean:
	rm -f tests banc
.PHONY: all clean
