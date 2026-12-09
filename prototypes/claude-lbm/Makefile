CC ?= gcc
CFLAGS ?= -O3 -march=native -std=c11 -fno-math-errno -fno-trapping-math -fopenmp -Wall -Wextra
# Les en-têtes locaux relaient ceux de engines/ (issue #72) : les cibles dépendent aussi des fichiers relayés.
LBM = lbm.h $(wildcard ../../engines/lbm/*.h) ../../engines/common/mouillage_cellule.h ../../engines/common/transport_pore.h ../../engines/include/sandboxer/sandboxer.h
all: tests barrage comparaison/banc_lbm
tests: tests.c $(LBM)
	$(CC) $(CFLAGS) -o $@ tests.c -lm
barrage: barrage.c $(LBM)
	$(CC) $(CFLAGS) -o $@ barrage.c -lm
comparaison/banc_lbm: comparaison/banc_lbm.c $(LBM)
	$(CC) $(CFLAGS) -Wno-unused-function -o $@ comparaison/banc_lbm.c -lm
clean:
	rm -f tests barrage comparaison/banc_lbm comparaison/scenes comparaison/croise_long *.ppm comparaison/*.ppm comparaison/*.raw
.PHONY: all clean
