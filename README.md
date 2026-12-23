# ChainLedger - mini blockchain network

Educational blockchain for the PDC semester project (Group 6, project 45).
Nodes talk to each other over TCP sockets, mining uses OpenMP threads, incoming blocks are validated in
parallel, and every node has a web interface (wallet, block explorer, node dashboard).

## What is inside

| Folder / file | Content |
|---|---|
| `src/` | the engine (header files) and `main.cpp` of the node: SHA-256, Ed25519 (OpenSSL), blocks, chain and fork resolution, OpenMP miner, sockets, HTTP/JSON API |
| `web/` | wallet, block explorer and node dashboard pages |
| `prototype/serial_demo.cpp` | phase 2: serial prototype (built without OpenMP, no network) |
| `tests/` | `unit_tests.cpp` (26 tests) and `integration_test.py` (16 tests with real nodes) |
| `bench/bench.cpp`, `tools/make_graphs.py` | phase 6: speedup / efficiency measurement and graphs |
| `Makefile` | build file |
| `USER_MANUAL.md` | step by step user manual |

## Install on Windows (MSYS2 UCRT64 shell)

1. Open **MSYS2 UCRT64** from the Start menu.
2. Install the tools and OpenSSL:
   ```
   pacman -S --needed base-devel mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-python mingw-w64-ucrt-x86_64-python-matplotlib
   ```
3. Go to the project folder (type the path in double quotes if it has spaces): `cd "/c/path/to/chainledger"`
4. Build everything: `make`
5. Check that it works: `make test` (unit tests, then the integration test with real nodes).

If `make` cannot find OpenSSL, run: `make OPENSSL_INC="-I/ucrt64/include" OPENSSL_LIB="-L/ucrt64/lib -lcrypto"`

## Install on Linux

```
sudo apt install g++ make libssl-dev python3 python3-matplotlib
make
make test
```

## Run one node

```
./chainnode --port 9001 --http 8081 --difficulty 18 --mine
```

Open http://localhost:8081 in a browser. Windows may ask to allow the program through the firewall: allow it.

## Run a network of three nodes (three terminals)

```
./chainnode --port 9001 --http 8081 --difficulty 18 --miner minerA --mine
./chainnode --port 9002 --http 8082 --difficulty 18 --miner minerB --peer 127.0.0.1:9001
./chainnode --port 9003 --http 8083 --difficulty 18 --miner minerC --peer 127.0.0.1:9002
```

On several computers use the real IP address instead of `127.0.0.1` (and open the p2p port in the firewall).
All nodes of one network must use the same `--difficulty`.

## Options of `chainnode`

| Option | Meaning |
|---|---|
| `--port N` | peer-to-peer port (default 9001) |
| `--http N` | web interface port (default 8081) |
| `--peer host:port` | connect to another node (can be repeated) |
| `--threads N` | OpenMP threads for mining and validation (default: all cores) |
| `--difficulty N` | leading zero bits needed in a block hash (default 18) |
| `--data DIR` | folder for `chain.dat` and `wallets.txt` (default `data_<port>`) |
| `--web DIR` | folder with the web pages (default `web`) |
| `--miner NAME` | wallet that gets the mining reward (default `miner`, created automatically) |
| `--mine` | start mining immediately |

## Performance measurement (phase 6)

```
make benchmark
```
runs `chainbench` (1, 2, 4 and 8 threads, three input sizes, average of 3 runs), writes `results.csv`
and creates `graph_mining.png`, `graph_validation.png` and `performance_table.csv`.

## Git

```
git init
git add .
git commit -m "ChainLedger"
```
