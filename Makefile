CXX ?= clang++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Iinclude
SAN = -fsanitize=address,undefined -fno-omit-frame-pointer -g

all: build/tests build/bench

build/tests: src/orderbook.cpp tests/test_orderbook.cpp include/orderbook.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) src/orderbook.cpp tests/test_orderbook.cpp -o $@

build/tests_san: src/orderbook.cpp tests/test_orderbook.cpp include/orderbook.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SAN) src/orderbook.cpp tests/test_orderbook.cpp -o $@

build/bench: src/orderbook.cpp bench/bench.cpp include/orderbook.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -O3 -DNDEBUG src/orderbook.cpp bench/bench.cpp -o $@

test: build/tests
	./build/tests

sanitize: build/tests_san
	./build/tests_san

bench: build/bench
	./build/bench

clean:
	rm -rf build

.PHONY: all test sanitize bench clean
