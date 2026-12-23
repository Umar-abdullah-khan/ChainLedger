// Phase 6 - performance measurement of the two parallel parts of the engine:
//   1. proof-of-work search (hashes of a fixed nonce range, split over OpenMP threads)
//   2. validation: Ed25519 signature checking of many transactions (parallel for)
// Output is CSV:  kind,size,threads,seconds   (average of --reps runs)
//   usage: bench [--reps N] [--threads 1,2,4,8]
#include "../src/chain.hpp"
#include "../src/miner.hpp"
#include <iostream>
using namespace cl;

int main(int argc, char** argv) {
    int reps = 3;
    std::vector<int> threadList{1, 2, 4, 8};
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--reps" && i + 1 < argc) reps = atoi(argv[++i]);
        else if (a == "--threads" && i + 1 < argc) {
            threadList.clear();
            for (auto& s : split(argv[++i], ',')) threadList.push_back(atoi(s.c_str()));
        }
    }
    std::cerr << "cores available: " << maxThreads() << ", repetitions: " << reps << "\n";
    std::cout << "kind,size,threads,seconds\n";

    // 1. mining: an impossible target (256 zero bits) makes every run test exactly `size` nonces
    const u64 mineSizes[] = {1u << 19, 1u << 20, 1u << 21};
    Block hdr; hdr.prev = std::string(64, 'a'); hdr.merkle = std::string(64, 'b'); hdr.miner = "CL" + std::string(40, 'c'); hdr.difficulty = 256;
    std::string prefix = hdr.headerPrefix();
    for (u64 size : mineSizes)
        for (int th : threadList) {
            double sum = 0;
            for (int r = 0; r < reps; r++) sum += mineNonce(prefix, 256, th, nullptr, 0, size).seconds;
            std::cout << "mining," << size << "," << th << "," << sum / reps << std::endl;
        }

    // 2. validation: signature verification of N transactions
    const int txSizes[] = {1000, 4000, 16000};
    KeyPair kp = generateKeyPair();
    std::string to = "CL" + std::string(40, 'd');
    for (int n : txSizes) {
        std::vector<Transaction> txs(n);
        for (int i = 0; i < n; i++) {
            txs[i].from = kp.pub; txs[i].to = to; txs[i].amount = 1 + i; txs[i].fee = 1; txs[i].nonce = i; txs[i].timestamp = 1;
            txs[i].sig = signMessage(kp.priv, txs[i].payload());
        }
        std::vector<const Transaction*> ptrs;
        for (auto& t : txs) ptrs.push_back(&t);
        for (int th : threadList) {
            double sum = 0;
            for (int r = 0; r < reps; r++) {
                double t0 = steadySec();
                long bad = Chain::verifyTxsParallel(ptrs, th);
                sum += steadySec() - t0;
                if (bad != -1) { std::cerr << "verification failed!\n"; return 1; }
            }
            std::cout << "validation," << n << "," << th << "," << sum / reps << std::endl;
        }
    }
    return 0;
}
