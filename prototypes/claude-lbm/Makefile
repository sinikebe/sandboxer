CC ?= gcc
CFLAGS ?= -O3 -march=native -std=c11 -fno-math-errno -fno-trapping-math -fopenmp -Wall -Wextra
all: tests barrage comparaison/banc_lbm
tests: tests.c lbm.h
	$(CC) $(CFLAGS) -o $@ tests.c -lm
barrage: barrage.c lbm.h
	$(CC) $(CFLAGS) -o $@ barrage.c -lm
comparaison/banc_lbm: comparaison/banc_lbm.c lbm.h
	$(CC) $(CFLAGS) -Wno-unused-function -o $@ comparaison/banc_lbm.c -lm
clean:
	rm -f tests barrage comparaison/banc_lbm comparaison/scenes comparaison/croise_long *.ppm comparaison/*.ppm comparaison/*.raw
.PHONY: all clean
