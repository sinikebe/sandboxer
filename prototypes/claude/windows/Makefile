# Compilation croisée depuis Linux (paquet gcc-mingw-w64-x86-64) ou avec MSYS2/MinGW sous Windows.
CC = x86_64-w64-mingw32-gcc
CFLAGS = -O3 -march=x86-64-v2 -std=c11 -Wall -Wno-unused-function -Wno-cast-function-type -Wno-missing-field-initializers
sandboxer-claude.exe: sandboxer_claude.c ../c/sim.h $(wildcard ../../../engines/common/blocks/*.h)
	$(CC) $(CFLAGS) -o $@ sandboxer_claude.c -ld3d11 -ldxgi -ldxguid -luuid -static
clean:
	rm -f sandboxer-claude.exe
