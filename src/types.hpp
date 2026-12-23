// types.hpp - transactions and blocks, with their text (wire / disk) format
#pragma once
#include "util.hpp"
#include "sha256.hpp"

namespace cl {
static const char* COINBASE = "COINBASE";

struct Transaction {
    std::string from;      // sender public key (hex) or "COINBASE"
    std::string to;        // receiver address
    i64 amount = 0, fee = 0, nonce = 0, timestamp = 0;
    std::string sig;       // Ed25519 signature (hex), empty for coinbase

    bool isCoinbase() const { return from == COINBASE; }
    std::string payload() const {
        return from + "|" + to + "|" + std::to_string(amount) + "|" + std::to_string(fee) + "|" +
               std::to_string(nonce) + "|" + std::to_string(timestamp);
    }
    std::string id() const { return sha256Hex(payload()); }
    std::string serialize() const {
        return from + "," + to + "," + std::to_string(amount) + "," + std::to_string(fee) + "," +
               std::to_string(nonce) + "," + std::to_string(timestamp) + "," + (sig.empty() ? "-" : sig);
    }
    static bool parse(const std::string& s, Transaction& t) {
        auto f = split(s, ',');
        if (f.size() != 7) return false;
        try {
            t.from = f[0]; t.to = f[1];
            t.amount = std::stoll(f[2]); t.fee = std::stoll(f[3]);
            t.nonce = std::stoll(f[4]); t.timestamp = std::stoll(f[5]);
        } catch (...) { return false; }
        t.sig = (f[6] == "-") ? "" : f[6];
        return true;
    }
};

struct Block {
    i64 height = 0;
    std::string prev, merkle, miner;
    i64 timestamp = 0;
    int difficulty = 0;
    u64 nonce = 0;
    std::vector<Transaction> txs;

    // Everything in the header except the nonce; the miner appends the nonce to this text.
    std::string headerPrefix() const {
        return std::to_string(height) + "|" + prev + "|" + merkle + "|" + std::to_string(timestamp) + "|" +
               std::to_string(difficulty) + "|" + miner + "|";
    }
    void hashRaw(uint8_t out[32]) const {
        std::string s = headerPrefix() + std::to_string(nonce);
        sha256(s.data(), s.size(), out);
    }
    std::string hash() const { uint8_t d[32]; hashRaw(d); return toHex(d, 32); }

    static std::string computeMerkle(const std::vector<Transaction>& txs) {
        if (txs.empty()) return sha256Hex("");
        std::vector<std::string> level;
        for (auto& t : txs) level.push_back(t.id());
        while (level.size() > 1) {
            if (level.size() % 2) level.push_back(level.back());
            std::vector<std::string> next;
            for (size_t i = 0; i < level.size(); i += 2) next.push_back(sha256Hex(level[i] + level[i + 1]));
            level.swap(next);
        }
        return level[0];
    }

    std::string serialize() const {
        std::string s = std::to_string(height) + ";" + prev + ";" + merkle + ";" + std::to_string(timestamp) + ";" +
                        std::to_string(difficulty) + ";" + miner + ";" + std::to_string(nonce) + ";" +
                        std::to_string(txs.size());
        for (auto& t : txs) s += ";" + t.serialize();
        return s;
    }
    static bool parse(const std::string& s, Block& b) {
        auto f = split(s, ';');
        if (f.size() < 8) return false;
        try {
            b.height = std::stoll(f[0]); b.prev = f[1]; b.merkle = f[2];
            b.timestamp = std::stoll(f[3]); b.difficulty = std::stoi(f[4]); b.miner = f[5];
            b.nonce = std::stoull(f[6]);
            size_t n = std::stoull(f[7]);
            if (f.size() != 8 + n) return false;
            b.txs.clear();
            for (size_t i = 0; i < n; i++) {
                Transaction t;
                if (!Transaction::parse(f[8 + i], t)) return false;
                b.txs.push_back(t);
            }
        } catch (...) { return false; }
        return true;
    }
};

inline Block makeGenesis() {
    Block g;
    g.height = 0;
    g.prev = std::string(64, '0');
    g.merkle = Block::computeMerkle({});
    g.timestamp = 1764806400;   // fixed, so that every node has the same first block
    g.difficulty = 0;
    g.miner = "genesis";
    g.nonce = 0;
    return g;
}
} // namespace cl
