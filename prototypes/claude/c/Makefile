CC ?= gcc
CFLAGS ?= -O3 -march=native -std=c11 -Wall -Wextra
# Les en-têtes locaux relaient ceux de engines/ (issue #72) : les cibles dépendent aussi des fichiers relayés.
SIM = sim.h surface.h $(wildcard ../../../engines/common/blocks/*.h)
all: tests banc banc_fils image
tests: tests.c $(SIM)
	$(CC) $(CFLAGS) -fopenmp -o $@ tests.c
banc: banc.c $(SIM)
	$(CC) $(CFLAGS) -o $@ banc.c
banc_fils: banc.c $(SIM)
	$(CC) $(CFLAGS) -fopenmp -o $@ banc.c
# Même cœur compilé en WebAssembly pour la page web (référence dans le navigateur).
wasm: ../web/sim.wasm
../web/sim.wasm: wasm.c $(SIM)
	clang --target=wasm32 -O3 -nostdlib -fno-builtin -Wl,--no-entry -Wl,--export-dynamic \
	  -Wl,--initial-memory=8388608 -o $@ wasm.c
clean:
	rm -f tests banc banc_fils image
.PHONY: all wasm clean
image: image.c $(SIM)
	$(CC) $(CFLAGS) -o $@ image.c
