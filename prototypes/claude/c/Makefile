CC ?= gcc
CFLAGS ?= -O3 -march=native -std=c11 -Wall -Wextra
all: tests banc banc_fils image
tests: tests.c sim.h
	$(CC) $(CFLAGS) -fopenmp -o $@ tests.c
banc: banc.c sim.h
	$(CC) $(CFLAGS) -o $@ banc.c
banc_fils: banc.c sim.h
	$(CC) $(CFLAGS) -fopenmp -o $@ banc.c
# Même cœur compilé en WebAssembly pour la page web (référence dans le navigateur).
wasm: ../web/sim.wasm
../web/sim.wasm: wasm.c sim.h
	clang --target=wasm32 -O3 -nostdlib -fno-builtin -Wl,--no-entry -Wl,--export-dynamic \
	  -Wl,--initial-memory=8388608 -o $@ wasm.c
clean:
	rm -f tests banc banc_fils image
.PHONY: all wasm clean
image: image.c sim.h
	$(CC) $(CFLAGS) -o $@ image.c
