CXX ?= c++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra

.PHONY: test clean

test: tests
	./tests

tests: tests.cpp world.cpp world.hpp packed_world.cpp packed_world.hpp ../margolus-etat/world.cpp ../margolus-etat/world.hpp \
       $(wildcard ../../engines/common/blocks/*.h)
	$(CXX) $(CXXFLAGS) -fopenmp tests.cpp world.cpp packed_world.cpp ../margolus-etat/world.cpp -o $@

clean:
	rm -f tests
