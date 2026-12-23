# ChainLedger - build file.  Works with MSYS2 UCRT64 on Windows and with Linux.
#   make          builds chainnode (parallel node), bench, serial_demo and the unit tests
#   make test     runs the unit tests and the integration test
CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra
# set OPENSSL_INC / OPENSSL_LIB if OpenSSL is not in the default compiler paths
OPENSSL_INC ?=
OPENSSL_LIB ?= -lcrypto

ifeq ($(OS),Windows_NT)
  EXE  = .exe
  NET  = -lws2_32
  PY  ?= python
else
  EXE  =
  NET  = -lpthread
  PY  ?= python3
endif

all: chainnode$(EXE) chainbench$(EXE) serial_demo$(EXE) unit_tests$(EXE)

chainnode$(EXE): src/main.cpp src/*.hpp
	$(CXX) $(CXXFLAGS) -fopenmp $(OPENSSL_INC) src/main.cpp -o $@ $(OPENSSL_LIB) $(NET)

chainbench$(EXE): bench/bench.cpp src/*.hpp
	$(CXX) $(CXXFLAGS) -fopenmp $(OPENSSL_INC) bench/bench.cpp -o $@ $(OPENSSL_LIB) $(NET)

unit_tests$(EXE): tests/unit_tests.cpp src/*.hpp
	$(CXX) $(CXXFLAGS) -fopenmp $(OPENSSL_INC) tests/unit_tests.cpp -o $@ $(OPENSSL_LIB) $(NET)

# the serial prototype is built WITHOUT -fopenmp: everything runs in one thread
serial_demo$(EXE): prototype/serial_demo.cpp src/*.hpp
	$(CXX) $(CXXFLAGS) -Wno-unknown-pragmas -Wno-unused-parameter $(OPENSSL_INC) prototype/serial_demo.cpp -o $@ $(OPENSSL_LIB) $(NET)

test: unit_tests$(EXE) chainnode$(EXE)
	./unit_tests$(EXE)
	$(PY) tests/integration_test.py ./chainnode$(EXE) web

benchmark: chainbench$(EXE)
	./chainbench$(EXE) > results.csv
	$(PY) tools/make_graphs.py results.csv

clean:
	rm -f chainnode$(EXE) chainbench$(EXE) serial_demo$(EXE) unit_tests$(EXE)
