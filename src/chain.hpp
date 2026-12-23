// chain.hpp - the ledger: block tree, account state, validation (with parallel signature checks),
//             longest-chain (most work) fork resolution.
#pragma once
#include "util.hpp"
#include "sha256.hpp"
#include "crypto.hpp"
#include "types.hpp"
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <memory>
#include <mutex>
#include <algorithm>
#include <cmath>

namespace cl {
struct Params {
    int difficulty = 16;          // required number of leading zero bits in a block hash
    i64 reward = 50;              // coins created by every block
    size_t maxTx = 500;           // transactions per block, including the coinbase
    i64 maxFutureSec = 7200;      // blocks may not be dated more than 2 hours in the future
};

struct Account { i64 balance = 0; i64 nonce = 0; };   // nonce = number of transactions already sent
typedef std::unordered_map<std::string, Account> State;

enum class AddStatus { Added, Known, Orphan, Invalid };

struct AddResult {
    AddStatus status = AddStatus::Invalid;
    std::string error;
    std::vector<Block> accepted;        // blocks stored by this call (the block itself + any orphans it released)
    bool tipChanged = false;
    bool reorg = false;                 // the new tip is not a child of the old tip
    int reorgDepth = 0;
    std::vector<Transaction> reverted;  // transactions of blocks that left the main chain
};

struct VerifyReport {
    bool ok = true;
    std::string error;
    size_t blocks = 0, txs = 0;
    double seconds = 0;
};

class Chain {
public:
    explicit Chain(const Params& p) : params_(p) {
        Block g = makeGenesis();
        Entry e;
        e.block = g; e.hash = g.hash(); e.height = 0; e.work = 0;
        e.state = std::make_shared<State>();
        tip_ = e.hash;
        genesisHash_ = e.hash;
        blocks_[e.hash] = e;
    }

    const Params& params() const { return params_; }
    std::string genesisHash() const { return genesisHash_; }

    // ---------- stateless checks (no access to the chain, so they run outside the lock) ----------

    // Checks the form of a transaction and its signature.
    static bool verifyTx(const Transaction& t) {
        if (t.isCoinbase()) return false;
        if (!isHex(t.from, 64) || !isAddress(t.to) || !isHex(t.sig, 128)) return false;
        if (t.amount <= 0 || t.amount > 1000000000000LL || t.fee < 0 || t.fee > 1000000000000LL || t.nonce < 0) return false;
        return verifyMessage(t.from, t.payload(), t.sig);
    }

    // Verifies the signatures of many transactions with `threads` OpenMP threads.
    // Returns the index of the first bad transaction, or -1 when all are valid.
    static long verifyTxsParallel(const std::vector<const Transaction*>& txs, int threads) {
        std::vector<char> ok(txs.size(), 1);
        long n = (long)txs.size();
#pragma omp parallel for num_threads(threads) schedule(dynamic, 32)
        for (long i = 0; i < n; i++) ok[i] = verifyTx(*txs[i]) ? 1 : 0;
        for (long i = 0; i < n; i++) if (!ok[i]) return i;
        return -1;
    }

    bool preValidate(const Block& b, int threads, std::string& err) const {
        if (b.height < 1) { err = "bad height"; return false; }
        if (b.difficulty != params_.difficulty) { err = "wrong difficulty"; return false; }
        uint8_t d[32];
        b.hashRaw(d);
        if (leadingZeroBits(d) < b.difficulty) { err = "proof of work is not enough"; return false; }
        if (b.txs.empty() || b.txs.size() > params_.maxTx) { err = "bad number of transactions"; return false; }
        if (!isAddress(b.miner)) { err = "bad miner address"; return false; }
        if (b.timestamp > nowSec() + params_.maxFutureSec) { err = "timestamp too far in the future"; return false; }
        const Transaction& cb = b.txs[0];
        if (!cb.isCoinbase() || cb.to != b.miner || cb.nonce != b.height || cb.amount < params_.reward) {
            err = "bad coinbase"; return false;
        }
        std::unordered_set<std::string> ids;
        ids.insert(cb.id());
        std::vector<const Transaction*> others;
        for (size_t i = 1; i < b.txs.size(); i++) {
            if (b.txs[i].isCoinbase()) { err = "second coinbase"; return false; }
            if (!ids.insert(b.txs[i].id()).second) { err = "duplicate transaction"; return false; }
            others.push_back(&b.txs[i]);
        }
        if (Block::computeMerkle(b.txs) != b.merkle) { err = "merkle root does not match"; return false; }
        if (verifyTxsParallel(others, threads) >= 0) { err = "invalid signature or transaction"; return false; }
        return true;
    }

    // ---------- state transition ----------

    // Applies a block to a copy of the parent state. Needs signatures to be checked already.
    bool applyBlock(State& st, const Block& b, std::string& err) const {
        i64 fees = 0;
        for (size_t i = 1; i < b.txs.size(); i++) {
            const Transaction& t = b.txs[i];
            Account& a = st[addressOfPub(t.from)];
            if (t.nonce != a.nonce) { err = "wrong transaction nonce (replay or gap)"; return false; }
            if (a.balance < t.amount + t.fee) { err = "insufficient balance"; return false; }
            a.balance -= t.amount + t.fee;
            a.nonce++;
            st[t.to].balance += t.amount;
            fees += t.fee;
        }
        if (b.txs[0].amount != params_.reward + fees) { err = "coinbase amount is wrong"; return false; }
        st[b.txs[0].to].balance += b.txs[0].amount;
        return true;
    }

    // ---------- adding blocks ----------

    AddResult addBlock(const Block& b, int threads) {
        AddResult r;
        std::string h = b.hash();
        {
            std::lock_guard<std::mutex> lk(mx_);
            if (blocks_.count(h) || orphanHashes_.count(h)) { r.status = AddStatus::Known; return r; }
        }
        std::string err;
        if (!preValidate(b, threads, err)) { r.status = AddStatus::Invalid; r.error = err; return r; }

        std::lock_guard<std::mutex> lk(mx_);
        if (blocks_.count(h)) { r.status = AddStatus::Known; return r; }
        if (!blocks_.count(b.prev)) {
            if (orphanHashes_.size() < 200) { orphans_[b.prev].push_back(b); orphanHashes_.insert(h); }
            r.status = AddStatus::Orphan;
            return r;
        }
        std::string oldTip = tip_;
        if (!attach(b, h, r.error)) { r.status = AddStatus::Invalid; return r; }
        r.status = AddStatus::Added;
        r.accepted.push_back(b);
        // blocks that were waiting for this one
        std::vector<std::string> queue{h};
        while (!queue.empty()) {
            std::string cur = queue.back(); queue.pop_back();
            auto it = orphans_.find(cur);
            if (it == orphans_.end()) continue;
            std::vector<Block> kids = it->second;
            orphans_.erase(it);
            for (auto& k : kids) {
                std::string kh = k.hash();
                orphanHashes_.erase(kh);
                std::string e2;
                if (attach(k, kh, e2)) { r.accepted.push_back(k); queue.push_back(kh); }
            }
        }
        if (tip_ != oldTip) {
            r.tipChanged = true;
            finishTipChange(oldTip, r);
        }
        return r;
    }

    // ---------- queries ----------

    i64 height() const { std::lock_guard<std::mutex> lk(mx_); return blocks_.at(tip_).height; }
    std::string tipHash() const { std::lock_guard<std::mutex> lk(mx_); return tip_; }
    size_t orphanCount() const { std::lock_guard<std::mutex> lk(mx_); return orphanHashes_.size(); }
    size_t blockCount() const { std::lock_guard<std::mutex> lk(mx_); return blocks_.size(); }

    bool getBlock(const std::string& hash, Block& out, i64* height = nullptr) const {
        std::lock_guard<std::mutex> lk(mx_);
        auto it = blocks_.find(hash);
        if (it == blocks_.end()) return false;
        out = it->second.block;
        if (height) *height = it->second.height;
        return true;
    }

    // block of the main chain at a given height
    bool getBlockAtHeight(i64 h, Block& out) const {
        std::lock_guard<std::mutex> lk(mx_);
        if (h < 0 || h > blocks_.at(tip_).height) return false;
        const Entry* e = &blocks_.at(tip_);
        while (e->height > h) e = &blocks_.at(e->block.prev);
        out = e->block;
        return true;
    }

    // main chain blocks from `from` up to the tip, at most `limit` blocks
    std::vector<Block> mainChainFrom(i64 from, size_t limit = 100000) const {
        std::lock_guard<std::mutex> lk(mx_);
        std::vector<Block> v;
        const Entry* e = &blocks_.at(tip_);
        while (true) {
            if (e->height >= from) v.push_back(e->block);
            if (e->height == 0 || e->height < from) break;
            e = &blocks_.at(e->block.prev);
        }
        std::reverse(v.begin(), v.end());
        if (v.size() > limit) v.resize(limit);
        return v;
    }

    Account accountOf(const std::string& addr) const {
        std::lock_guard<std::mutex> lk(mx_);
        const State& st = *blocks_.at(tip_).state;
        auto it = st.find(addr);
        return it == st.end() ? Account() : it->second;
    }

    // Parent block and account state of the tip, read under one lock (used to build a consistent candidate block)
    void tipSnapshot(Block& parent, State& st) const {
        std::lock_guard<std::mutex> lk(mx_);
        const Entry& e = blocks_.at(tip_);
        parent = e.block;
        st = *e.state;
    }

    State tipState() const { std::lock_guard<std::mutex> lk(mx_); return *blocks_.at(tip_).state; }

    // Re-checks the whole main chain (hashes, links, merkle roots, proof of work and every signature).
    VerifyReport verifyAll(int threads) const {
        VerifyReport rep;
        double t0 = steadySec();
        std::vector<Block> chain = mainChainFrom(0);
        std::vector<const Transaction*> all;
        for (size_t i = 0; i < chain.size(); i++) {
            const Block& b = chain[i];
            rep.blocks++;
            if (i > 0) {
                if (b.prev != chain[i - 1].hash()) { rep.ok = false; rep.error = "broken link at height " + std::to_string(b.height); break; }
                uint8_t d[32]; b.hashRaw(d);
                if (leadingZeroBits(d) < b.difficulty) { rep.ok = false; rep.error = "bad proof of work at height " + std::to_string(b.height); break; }
                if (Block::computeMerkle(b.txs) != b.merkle) { rep.ok = false; rep.error = "bad merkle root at height " + std::to_string(b.height); break; }
            }
            for (size_t k = 1; k < b.txs.size(); k++) all.push_back(&b.txs[k]);
        }
        rep.txs = all.size();
        if (rep.ok) {
            long bad = verifyTxsParallel(all, threads);
            if (bad >= 0) { rep.ok = false; rep.error = "bad signature in transaction " + all[bad]->id().substr(0, 12); }
        }
        rep.seconds = steadySec() - t0;
        return rep;
    }

private:
    struct Entry {
        Block block;
        std::string hash;
        i64 height = 0;
        double work = 0;                          // total work of the branch up to this block
        std::shared_ptr<const State> state;       // account state after this block
    };

    Params params_;
    mutable std::mutex mx_;
    std::unordered_map<std::string, Entry> blocks_;
    std::unordered_map<std::string, std::vector<Block>> orphans_;   // waiting for the parent (key = parent hash)
    std::unordered_set<std::string> orphanHashes_;
    std::string tip_, genesisHash_;

    // Stores a block whose parent is known. Caller holds the lock.
    bool attach(const Block& b, const std::string& h, std::string& err) {
        const Entry& parent = blocks_.at(b.prev);
        if (b.height != parent.height + 1) { err = "height does not follow the parent"; return false; }
        if (b.timestamp < parent.block.timestamp) { err = "timestamp is older than the parent"; return false; }
        auto st = std::make_shared<State>(*parent.state);
        if (!applyBlock(*st, b, err)) return false;
        Entry e;
        e.block = b; e.hash = h; e.height = b.height;
        e.work = parent.work + std::ldexp(1.0, b.difficulty);
        e.state = st;
        blocks_[h] = e;
        if (e.work > blocks_.at(tip_).work) tip_ = h;     // heavier branch wins; on equal work the first one seen stays
        return true;
    }

    // Works out whether the tip change was a reorganisation and which transactions fell out of the main chain.
    void finishTipChange(const std::string& oldTip, AddResult& r) {
        const Entry* a = &blocks_.at(oldTip);      // old branch
        const Entry* b = &blocks_.at(tip_);        // new branch
        std::vector<const Entry*> oldBranch;
        std::unordered_set<std::string> newIds;
        while (a->hash != b->hash) {
            if (a->height >= b->height) { oldBranch.push_back(a); a = &blocks_.at(a->block.prev); }
            else { for (auto& t : b->block.txs) newIds.insert(t.id()); b = &blocks_.at(b->block.prev); }
        }
        if (!oldBranch.empty()) {
            r.reorg = true;
            r.reorgDepth = (int)oldBranch.size();
            for (auto* e : oldBranch)
                for (auto& t : e->block.txs)
                    if (!t.isCoinbase() && !newIds.count(t.id())) r.reverted.push_back(t);
        }
    }
};
} // namespace cl
