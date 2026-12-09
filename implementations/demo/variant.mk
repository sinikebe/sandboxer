# Native Linux build. Override SDL_CFLAGS and SDL_LIBS to use a local SDK.
CXX ?= c++
CXXFLAGS ?= -O3
PROJECT_FLAGS = -std=c++17 -Wall -Wextra -Wpedantic
SDL_CFLAGS ?= $(shell pkg-config --cflags sdl2)
SDL_LIBS ?= $(shell pkg-config --libs sdl2)

COMMON = scene.cpp world.cpp $(EXTRA_SOURCES)
# world.{hpp,cpp} of cpp-sdl2 and vases-communicants and sim.h/surface.h relay files of engines/ (issue #72):
# targets depend on the relayed files too.
RELAYED = $(wildcard ../../engines/pixels/*/world.* ../../engines/common/blocks/*.h) \
          ../../engines/common/mouillage_cellule.h ../../engines/common/transport_pore.h ../../engines/include/sandboxer/sandboxer.h
RELAYED += ../../engines/common/appui_grains.h ../../engines/common/sbx_interne.h ../../engines/common/volumes_cellules.h
HEADERS = scene.hpp world.hpp ../cpp-sdl2/world.hpp ../cpp-sdl2/sand-scene.hpp $(EXTRA_HEADERS) $(RELAYED)
UI_HEADERS = ../demo/app.hpp ../cpp-sdl2/playback.hpp
BUILD_RULES = Makefile ../demo/variant.mk
APP = main.cpp $(COMMON)
LINUX_APP = build/linux/sandboxer
WINDOWS_APP = build/windows/sandboxer.exe

# Windows SDK directories extracted from the upstream release archives.
WIN_CXX = $(LLVM_MINGW)/bin/x86_64-w64-mingw32-clang++
WIN_SDL = $(SDL2_MINGW)/x86_64-w64-mingw32
WIN_LIBS = -lmingw32 -lSDL2main "$(WIN_SDL)/lib/libSDL2.a" -ldinput8 -ldxguid -ldxerr8 \
           -luser32 -lgdi32 -lwinmm -limm32 -lole32 -loleaut32 -lshell32 -lsetupapi -lversion -luuid

.PHONY: all linux windows test bench dist

all: linux
linux: $(LINUX_APP)
windows: $(WINDOWS_APP)

$(LINUX_APP): $(APP) $(HEADERS) $(UI_HEADERS) $(BUILD_RULES)
	mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(PROJECT_FLAGS) $(SDL_CFLAGS) $(APP) $(LDFLAGS) $(SDL_LIBS) -o $@

$(WINDOWS_APP): $(APP) $(HEADERS) $(UI_HEADERS) $(BUILD_RULES)
	@test -x "$(WIN_CXX)" || { echo "Set LLVM_MINGW to the extracted llvm-mingw directory"; exit 1; }
	@test -f "$(WIN_SDL)/lib/libSDL2.a" || { echo "Set SDL2_MINGW to the extracted SDL2 MinGW SDK directory"; exit 1; }
	mkdir -p $(@D)
	"$(WIN_CXX)" $(CPPFLAGS) $(CXXFLAGS) $(PROJECT_FLAGS) -I"$(WIN_SDL)/include/SDL2" $(APP) \
		-static -s -mwindows -L"$(WIN_SDL)/lib" $(WIN_LIBS) -o $@

build/tests: tests.cpp $(COMMON) $(HEADERS) $(TEST_HEADERS) $(BUILD_RULES)
	mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(PROJECT_FLAGS) tests.cpp $(COMMON) $(LDFLAGS) -o $@

test: build/tests
	./build/tests

build/bench: bench.cpp $(COMMON) $(HEADERS) $(BUILD_RULES)
	mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(PROJECT_FLAGS) bench.cpp $(COMMON) $(LDFLAGS) -o $@

bench: build/bench
	./build/bench

dist: $(LINUX_APP) $(WINDOWS_APP) README.md
	mkdir -p dist build/windows/licenses
	install -m 644 "$(SDL2_MINGW)/LICENSE.txt" build/windows/licenses/SDL2.txt
	install -m 644 "$(LLVM_MINGW)/LICENSE.TXT" build/windows/licenses/LLVM.txt
	install -m 644 "$(LLVM_MINGW)"/x86_64-w64-mingw32/share/mingw32/COPYING* build/windows/licenses/
	install -m 644 README.md build/windows/README.md
	install -m 644 README.md build/linux/README.md
	chmod 755 $(LINUX_APP)
	tar -czf dist/$(PACKAGE)-linux-x86_64.tar.gz -C build/linux sandboxer README.md
	cd build/windows && zip -q -X ../../dist/$(PACKAGE)-windows-x86_64.zip sandboxer.exe README.md licenses/*
