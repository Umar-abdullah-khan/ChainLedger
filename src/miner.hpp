// miner.hpp - proof-of-work search, with the nonce range split across OpenMP threads
#pragma once
#include "util.hpp"
#include "sha256.hpp"
#include <atomic>
#include <cstring>

namespace cl {
struct MineResult {
    bool found = false;
    u64 nonce = 0;
    u64 hashes = 0;
    double seconds = 0;
};

// Searches nonces for the header text "prefix + nonce". Thread t tests offsets t, t+T, t+2T, ...
// (interleaved split, so all threads share the same easy-to-hard ordering of nonces).
//   stop        : optional flag that aborts the search (new block arrived, mining stopped)
//   maxSeconds  : give up after this time (0 = no limit), the caller then rebuilds the block
//   maxNonces   : upper limit of tested nonces (used by the benchmark with an impossible target)
inline MineResult mineNonce(const std::string& prefix, int difficulty, int threads,
                            const std::atomic<bool>* stop = nullptr, double maxSeconds = 0,
                            u64 maxNonces = ~(u64)0) {
    MineResult res;
    if (threads < 1) threads = 1;
    std::atomic<bool> done(false);
    std::atomic<u64> foundNonce(0), total(0);
    double t0 = steadySec();

#pragma omp parallel num_threads(threads)
    {
        int tid = 0, nt = 1;
#ifdef _OPENMP
        tid = omp_get_thread_num();
        nt = omp_get_num_threads();
#endif
        char buf[320];
        size_t pl = prefix.size();
        memcpy(buf, prefix.data(), pl);
        u64 local = 0;
        uint8_t dig[32];
        for (u64 off = (u64)tid; off < maxNonces; off += (u64)nt) {
            if ((local & 0xFFF) == 0) {
                if (done.load(std::memory_order_relaxed)) break;
                if (stop && stop->load(std::memory_order_relaxed)) break;
                if (maxSeconds > 0 && steadySec() - t0 > maxSeconds) break;
            }
            // write the nonce in decimal after the prefix
            char tmp[24]; int k = 0; u64 v = off;
            do { tmp[k++] = (char)('0' + v % 10); v /= 10; } while (v);
            size_t len = pl;
            while (k) buf[len++] = tmp[--k];
            sha256(buf, len, dig);
            local++;
            if (leadingZeroBits(dig) >= difficulty) {
                bool expected = false;
                if (done.compare_exchange_strong(expected, true)) foundNonce.store(off);
                break;
            }
        }
        total.fetch_add(local);
    }
    res.found = done.load();
    res.nonce = foundNonce.load();
    res.hashes = total.load();
    res.seconds = steadySec() - t0;
    return res;
}
} // namespace cl
