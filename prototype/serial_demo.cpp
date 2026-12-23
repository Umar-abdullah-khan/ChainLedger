// Phase 2 - serial prototype: a complete local blockchain without network and without threads.
// It uses the same ledger code as the parallel node but is built WITHOUT -fopenmp, so the
// proof-of-work search and the signature checks run in one thread.
//   build:  make serial     run:  ./serial_demo [difficulty]
#include "../src/chain.hpp"
#include "../src/miner.hpp"
#include <iostream>
using namespace cl;

static Block makeBlock(Chain& c, const std::vector<Transaction>& txs, const std::string& minerAddr) {
    Block parent;
    c.getBlock(c.tipHash(), parent);
    Block b;
    b.height = parent.height + 1; b.prev = parent.hash(); b.miner = minerAddr;
    b.timestamp = std::max(nowSec(), parent.timestamp);
    b.difficulty = c.params().difficulty;
    i64 fees = 0;
    for (auto& t : txs) fees += t.fee;
    Transaction cb;
    cb.from = COINBASE; cb.to = minerAddr; cb.amount = c.params().reward + fees; cb.nonce = b.height; cb.timestamp = b.timestamp;
    b.txs.push_back(cb);
    for (auto& t : txs) b.txs.push_back(t);
    b.merkle = Block::computeMerkle(b.txs);
    MineResult r = mineNonce(b.headerPrefix(), b.difficulty, 1);      // one thread
    b.nonce = r.nonce;
    std::cout << "  mined block " << b.height << " in " << r.seconds << " s (" << r.hashes << " hashes)\n";
    return b;
}

static Transaction pay(const KeyPair& from, const std::string& to, i64 amount, i64 fee, i64 nonce) {
    Transaction t;
    t.from = from.pub; t.to = to; t.amount = amount; t.fee = fee; t.nonce = nonce; t.timestamp = nowSec();
    t.sig = signMessage(from.priv, t.payload());
    return t;
}

int main(int argc, char** argv) {
    Params p;
    p.difficulty = argc > 1 ? atoi(argv[1]) : 16;
    Chain chain(p);
    KeyPair asad = generateKeyPair(), zubair = generateKeyPair();
    std::string a = addressOfPub(asad.pub), b = addressOfPub(zubair.pub);
    std::cout << "Serial ChainLedger demo, difficulty " << p.difficulty << " bits\n";
    std::cout << "asad   " << a << "\nzubair " << b << "\n";

    chain.addBlock(makeBlock(chain, {}, a), 1);
    chain.addBlock(makeBlock(chain, {pay(asad, b, 20, 1, 0), pay(asad, b, 5, 2, 1)}, a), 1);
    chain.addBlock(makeBlock(chain, {pay(zubair, a, 10, 1, 0)}, b), 1);

    std::cout << "\nChain height " << chain.height() << "\n";
    for (auto& blk : chain.mainChainFrom(0))
        std::cout << "  #" << blk.height << " " << blk.hash().substr(0, 16) << "...  tx=" << blk.txs.size() << "\n";
    std::cout << "Balance asad:   " << chain.accountOf(a).balance << "\nBalance zubair: " << chain.accountOf(b).balance << "\n";
    VerifyReport v = chain.verifyAll(1);
    std::cout << "Chain verification: " << (v.ok ? "OK" : "FAILED") << " (" << v.blocks << " blocks, " << v.txs << " transactions)\n";
    return v.ok ? 0 : 1;
}