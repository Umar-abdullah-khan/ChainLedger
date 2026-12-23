// Unit tests for the ChainLedger engine. Build and run with:  make test
#include "../src/chain.hpp"
#include "../src/miner.hpp"
#include <iostream>
#include <random>
#include <thread>
#include <openssl/evp.h>
using namespace cl;

static int passed = 0, failed = 0;
#define CHECK(id, desc, cond) do { bool ok_ = (cond); std::cout << (ok_ ? "[PASS] " : "[FAIL] ") << id << "  " << desc << std::endl; ok_ ? passed++ : failed++; } while (0)

struct Person { KeyPair kp; std::string addr; Person() { kp = generateKeyPair(); addr = addressOfPub(kp.pub); } };

static Transaction mkTx(const Person& from, const std::string& to, i64 amount, i64 fee, i64 nonce) {
    Transaction t;
    t.from = from.kp.pub; t.to = to; t.amount = amount; t.fee = fee; t.nonce = nonce; t.timestamp = nowSec();
    t.sig = signMessage(from.kp.priv, t.payload());
    return t;
}

// Builds and mines a block on top of `prev`. cbExtra lets a test create a wrong coinbase.
static Block mkBlock(Chain& c, const std::string& prev, const std::vector<Transaction>& txs, const std::string& miner,
                     i64 cbExtra = 0, i64 tsShift = 0) {
    Block parent; c.getBlock(prev, parent);
    Block b;
    b.height = parent.height + 1; b.prev = prev; b.miner = miner;
    b.timestamp = std::max(nowSec(), parent.timestamp) + tsShift;
    b.difficulty = c.params().difficulty;
    i64 fees = 0;
    for (auto& t : txs) fees += t.fee;
    Transaction cb; cb.from = COINBASE; cb.to = miner; cb.amount = c.params().reward + fees + cbExtra;
    cb.nonce = b.height; cb.timestamp = b.timestamp;
    b.txs.push_back(cb);
    for (auto& t : txs) b.txs.push_back(t);
    b.merkle = Block::computeMerkle(b.txs);
    MineResult r = mineNonce(b.headerPrefix(), b.difficulty, 1);
    b.nonce = r.nonce;
    return b;
}

static Params testParams() { Params p; p.difficulty = 10; p.reward = 50; return p; }

int main() {
    std::mt19937 rng(7);

    // ---- hashing and signatures
    {
        uint8_t d[32];
        sha256("", 0, d);
        bool a = toHex(d, 32) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
        sha256("abc", 3, d);
        bool b = toHex(d, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        sha256(two.data(), two.size(), d);
        bool c = toHex(d, 32) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
        CHECK("T01", "SHA-256 matches the standard test vectors", a && b && c);
    }
    {
        bool all = true;
        for (int len = 0; len < 300; len++) {
            std::string s(len, 'x');
            for (auto& ch : s) ch = (char)(rng() & 0xFF);
            uint8_t mine[32], ref[32];
            unsigned rl = 32;
            sha256(s.data(), s.size(), mine);
            EVP_Digest(s.data(), s.size(), ref, &rl, EVP_sha256(), nullptr);
            if (memcmp(mine, ref, 32) != 0) all = false;
        }
        CHECK("T02", "own SHA-256 equals OpenSSL SHA-256 for 300 random inputs (lengths 0-299)", all);
    }
    {
        KeyPair k1 = generateKeyPair(), k2 = generateKeyPair();
        std::string sig = signMessage(k1.priv, "pay 5 coins");
        bool good = verifyMessage(k1.pub, "pay 5 coins", sig);
        bool tampered = !verifyMessage(k1.pub, "pay 6 coins", sig);
        bool wrongKey = !verifyMessage(k2.pub, "pay 5 coins", sig);
        CHECK("T03", "Ed25519: valid signature accepted, changed message and wrong key rejected", good && tampered && wrongKey);
    }

    // ---- serialisation
    Person alice, bob, miner;
    {
        Chain c(testParams());
        Block b1 = mkBlock(c, c.tipHash(), {}, alice.addr);
        Transaction t = mkTx(alice, bob.addr, 7, 1, 0);
        Transaction t2;
        bool txOk = Transaction::parse(t.serialize(), t2) && t2.id() == t.id() && t2.sig == t.sig;
        Block b2 = mkBlock(c, b1.hash(), {t}, miner.addr), b3;
        bool blkOk = Block::parse(b2.serialize(), b3) && b3.hash() == b2.hash() && b3.txs.size() == 2 && b3.merkle == b2.merkle;
        CHECK("T04", "transaction and block survive serialisation (network / disk format)", txOk && blkOk);
        std::vector<Transaction> v{t, t2};
        std::string m1 = Block::computeMerkle(v);
        v[1].amount += 1;
        CHECK("T05", "Merkle root changes when a transaction is changed", m1 != Block::computeMerkle(v));
    }

    // ---- mining
    {
        Block b; b.prev = "p"; b.miner = alice.addr; b.difficulty = 12;
        MineResult r = mineNonce(b.headerPrefix(), 12, 1);
        b.nonce = r.nonce; uint8_t d[32]; b.hashRaw(d);
        CHECK("T06", "serial mining (1 thread) finds a nonce with 12 leading zero bits", r.found && leadingZeroBits(d) >= 12);
        MineResult r4 = mineNonce(b.headerPrefix(), 14, 4);
        b.nonce = r4.nonce; b.hashRaw(d);
        CHECK("T07", "parallel mining (4 OpenMP threads) finds a valid nonce", r4.found && leadingZeroBits(d) >= 14);
        std::atomic<bool> stop(false);
        std::thread th([&] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); stop = true; });
        MineResult rs = mineNonce(b.headerPrefix(), 200, 4, &stop);
        th.join();
        CHECK("T08", "mining stops quickly when the abort flag is set (new block arrived)", !rs.found && rs.seconds < 2.0);
    }

    // ---- block validation
    {
        Chain c(testParams());
        Block b1 = mkBlock(c, c.tipHash(), {}, alice.addr);
        AddResult r = c.addBlock(b1, 2);
        CHECK("T09", "valid block is accepted, tip moves, miner receives the reward",
              r.status == AddStatus::Added && c.height() == 1 && c.accountOf(alice.addr).balance == 50);
        CHECK("T10", "the same block again is reported as known", c.addBlock(b1, 2).status == AddStatus::Known);

        Block bad = mkBlock(c, c.tipHash(), {}, alice.addr);
        uint8_t d[32];
        do { bad.nonce += 1; bad.hashRaw(d); } while (leadingZeroBits(d) >= bad.difficulty);   // a nonce that does NOT meet the target
        CHECK("T11", "block with insufficient proof of work is rejected", c.addBlock(bad, 2).status == AddStatus::Invalid);

        Transaction t = mkTx(alice, bob.addr, 10, 1, 0);
        Block bm = mkBlock(c, c.tipHash(), {t}, miner.addr);
        bm.merkle = sha256Hex("wrong");
        bm.nonce = mineNonce(bm.headerPrefix(), bm.difficulty, 1).nonce;
        CHECK("T12", "block with a wrong Merkle root is rejected", c.addBlock(bm, 2).status == AddStatus::Invalid);

        Block bc = mkBlock(c, c.tipHash(), {t}, miner.addr, 25);
        CHECK("T13", "block whose coinbase pays more than reward + fees is rejected", c.addBlock(bc, 2).status == AddStatus::Invalid);

        Transaction forged = t;
        forged.amount = 40;                       // changed after signing
        Block bf = mkBlock(c, c.tipHash(), {forged}, miner.addr);
        CHECK("T14", "transaction with a tampered amount (bad signature) is rejected", c.addBlock(bf, 2).status == AddStatus::Invalid);

        Transaction rich = mkTx(alice, bob.addr, 500, 0, 0);
        Block bo = mkBlock(c, c.tipHash(), {rich}, miner.addr);
        CHECK("T15", "spending more than the balance is rejected", c.addBlock(bo, 2).status == AddStatus::Invalid);

        Block bd = mkBlock(c, c.tipHash(), {t, t}, miner.addr);
        CHECK("T16", "the same transaction twice in one block is rejected", c.addBlock(bd, 2).status == AddStatus::Invalid);

        Block good2 = mkBlock(c, c.tipHash(), {t}, miner.addr);
        bool ok2 = c.addBlock(good2, 2).status == AddStatus::Added;
        CHECK("T17", "valid transfer is accepted and balances change (alice 50-10-1, bob +10, miner 50+1)",
              ok2 && c.accountOf(alice.addr).balance == 39 && c.accountOf(bob.addr).balance == 10 && c.accountOf(miner.addr).balance == 51);

        Block replay = mkBlock(c, c.tipHash(), {t}, miner.addr);
        CHECK("T18", "replaying an old transaction (double spend) is rejected", c.addBlock(replay, 2).status == AddStatus::Invalid);

        Block future = mkBlock(c, c.tipHash(), {}, miner.addr, 0, 100000);
        CHECK("T19", "block dated far in the future is rejected", c.addBlock(future, 2).status == AddStatus::Invalid);
    }

    // ---- orphans
    {
        Chain c(testParams());
        Block b1 = mkBlock(c, c.tipHash(), {}, alice.addr);
        Chain scratch(testParams());
        scratch.addBlock(b1, 1);
        Block b2 = mkBlock(scratch, b1.hash(), {}, alice.addr);
        AddResult r2 = c.addBlock(b2, 1);           // arrives before its parent
        AddResult r1 = c.addBlock(b1, 1);
        CHECK("T20", "block that arrives before its parent waits as an orphan and is attached when the parent arrives",
              r2.status == AddStatus::Orphan && r1.status == AddStatus::Added && r1.accepted.size() == 2 && c.height() == 2 && c.orphanCount() == 0);
    }

    // ---- fork resolution
    {
        Chain c(testParams());
        Block b1 = mkBlock(c, c.tipHash(), {}, alice.addr);
        c.addBlock(b1, 1);
        Transaction t = mkTx(alice, bob.addr, 20, 2, 0);
        Block b2 = mkBlock(c, b1.hash(), {t}, alice.addr);
        c.addBlock(b2, 1);
        bool before = c.tipHash() == b2.hash() && c.accountOf(bob.addr).balance == 20;
        Block c2 = mkBlock(c, b1.hash(), {}, miner.addr);        // competing block at the same height
        AddResult rc2 = c.addBlock(c2, 1);
        bool firstSeen = rc2.status == AddStatus::Added && !rc2.tipChanged && c.tipHash() == b2.hash();
        CHECK("T21", "fork: a competing block of equal height is stored but the first-seen branch stays the tip", before && firstSeen);
        Block c3 = mkBlock(c, c2.hash(), {}, miner.addr);
        AddResult rc3 = c.addBlock(c3, 1);
        CHECK("T22", "fork: the branch with more work wins (reorganisation of 1 block)",
              rc3.tipChanged && rc3.reorg && rc3.reorgDepth == 1 && c.tipHash() == c3.hash());
        CHECK("T23", "after the reorganisation the balances follow the new branch (bob 0, miner 100)",
              c.accountOf(bob.addr).balance == 0 && c.accountOf(miner.addr).balance == 100);
        CHECK("T24", "transactions of the replaced block are handed back for the mempool",
              rc3.reverted.size() == 1 && rc3.reverted[0].id() == t.id());
    }

    // ---- parallel validation gives the same answer as serial validation
    {
        std::vector<Transaction> txs;
        Person p;
        for (int i = 0; i < 300; i++) txs.push_back(mkTx(p, bob.addr, 1 + i, 0, i));
        std::vector<const Transaction*> ptrs;
        for (auto& t : txs) ptrs.push_back(&t);
        bool clean = true;
        for (int th : {1, 2, 4, 8}) if (Chain::verifyTxsParallel(ptrs, th) != -1) clean = false;
        txs[217].amount += 5;                                    // tamper with one transaction
        bool same = true;
        for (int th : {1, 2, 4, 8}) if (Chain::verifyTxsParallel(ptrs, th) != 217) same = false;
        CHECK("T25", "parallel signature check: 300 valid transactions pass and one tampered transaction is found at the same index for 1, 2, 4 and 8 threads", clean && same);

        Chain c(testParams());
        Block b1 = mkBlock(c, c.tipHash(), {}, alice.addr);
        c.addBlock(b1, 1);
        std::string prev = b1.hash();
        for (int i = 0; i < 5; i++) {
            Block b = mkBlock(c, prev, {mkTx(alice, bob.addr, 1, 0, i)}, alice.addr);
            c.addBlock(b, 1);
            prev = b.hash();
        }
        VerifyReport s = c.verifyAll(1), q = c.verifyAll(4);
        CHECK("T26", "full chain re-verification: serial and 4-thread results are identical", s.ok && q.ok && s.blocks == q.blocks && s.txs == q.txs && s.txs == 5);
    }

    std::cout << "\n" << passed << " passed, " << failed << " failed" << std::endl;
    return failed ? 1 : 0;
}
