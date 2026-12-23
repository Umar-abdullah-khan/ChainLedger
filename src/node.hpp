// node.hpp - a ChainLedger node: P2P networking over sockets, mempool, mining (OpenMP), wallets.
#pragma once
#include "chain.hpp"
#include "miner.hpp"
#include "net.hpp"
#include <thread>
#include <atomic>
#include <deque>
#include <set>
#include <fstream>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <ctime>
#include <filesystem>
#include <random>

namespace cl {
struct NodeConfig {
    int port = 9001;
    int httpPort = 8081;
    std::vector<std::string> seeds;   // "host:port"
    int threads = 0;                  // 0 = number of cores
    int difficulty = 18;
    std::string dataDir;
    std::string webDir = "web";
    std::string minerWallet = "miner";
    bool autoMine = false;
};

struct Wallet { std::string name, priv, pub, addr; };

struct Peer {
    sock_t sock = CL_BAD_SOCKET;
    std::string ip;
    int listenPort = 0;
    std::string key;                  // "ip:listenPort"
    bool inbound = false;
    std::atomic<bool> alive{true};
    std::atomic<i64> height{0};
    std::atomic<double> lastFullSync{0};
    std::mutex sendMx;
    i64 connectedAt = 0;
    bool send(const std::string& line) {
        std::lock_guard<std::mutex> lk(sendMx);
        return sendAll(sock, line + "\n");
    }
};

class Node {
public:
    explicit Node(const NodeConfig& c)
        : cfg_(c), chain_(makeParams(c)) {
        if (cfg_.threads <= 0) cfg_.threads = maxThreads();
        startTime_ = nowSec();
        std::random_device rd;
        u64 id = ((u64)rd() << 32) ^ rd() ^ (u64)startTime_;
        char buf[24]; snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)id);
        nodeId_ = buf;
    }

    // ------------------------------------------------------------------ startup
    void start() {
        netInit();
        std::filesystem::create_directories(cfg_.dataDir);
        loadWallets();
        ensureWallet(cfg_.minerWallet);
        loadChainFile();
        log("node started: p2p port " + std::to_string(cfg_.port) + ", http port " + std::to_string(cfg_.httpPort) +
            ", " + std::to_string(cfg_.threads) + " mining thread(s), difficulty " + std::to_string(cfg_.difficulty));
        sock_t ls = listenOn(cfg_.port);
        if (ls == CL_BAD_SOCKET) { std::cerr << "cannot listen on p2p port " << cfg_.port << "\n"; exit(1); }
        std::thread([this, ls] { acceptLoop(ls); }).detach();
        for (auto& s : cfg_.seeds) knownAddrs_.insert(s);
        std::thread([this] { peerManager(); }).detach();
        std::thread([this] { miningLoop(); }).detach();
        if (cfg_.autoMine) mining_ = true;
    }

    // ------------------------------------------------------------------ wallets
    std::vector<Wallet> wallets() const { std::lock_guard<std::mutex> lk(walletMx_); return wallets_; }

    bool createWallet(const std::string& name, std::string& err) {
        if (name.empty() || name.size() > 24) { err = "wallet name must be 1 to 24 characters"; return false; }
        for (char ch : name) if (!(isalnum((unsigned char)ch) || ch == '_' || ch == '-')) { err = "use only letters, digits, _ and -"; return false; }
        std::lock_guard<std::mutex> lk(walletMx_);
        for (auto& w : wallets_) if (w.name == name) { err = "a wallet with this name already exists"; return false; }
        KeyPair kp = generateKeyPair();
        if (kp.priv.empty()) { err = "key generation failed"; return false; }
        Wallet w{name, kp.priv, kp.pub, addressOfPub(kp.pub)};
        wallets_.push_back(w);
        std::ofstream f(cfg_.dataDir + "/wallets.txt", std::ios::app);
        f << w.name << " " << w.priv << " " << w.pub << "\n";
        log("wallet created: " + name + " (" + w.addr + ")");
        return true;
    }

    bool findWallet(const std::string& name, Wallet& out) const {
        std::lock_guard<std::mutex> lk(walletMx_);
        for (auto& w : wallets_) if (w.name == name) { out = w; return true; }
        return false;
    }

    // Creates, signs and submits a transaction from one of the node's wallets.
    bool sendFromWallet(const std::string& name, const std::string& to, i64 amount, i64 fee, std::string& err, std::string* idOut = nullptr) {
        Wallet w;
        if (!findWallet(name, w)) { err = "unknown wallet"; return false; }
        if (!isAddress(to)) { err = "receiver address is not valid"; return false; }
        if (amount <= 0) { err = "amount must be positive"; return false; }
        if (fee < 0) { err = "fee cannot be negative"; return false; }
        Account acct = chain_.accountOf(w.addr);
        i64 pendingCount = 0, pendingSpend = 0;
        {
            std::lock_guard<std::mutex> lk(memMx_);
            for (auto& kv : mempool_)
                if (kv.second.from == w.pub) { pendingCount++; pendingSpend += kv.second.amount + kv.second.fee; }
        }
        if (acct.balance - pendingSpend < amount + fee) { err = "insufficient balance"; return false; }
        Transaction t;
        t.from = w.pub; t.to = to; t.amount = amount; t.fee = fee;
        t.nonce = acct.nonce + pendingCount;
        t.timestamp = nowSec();
        t.sig = signMessage(w.priv, t.payload());
        if (t.sig.empty()) { err = "signing failed"; return false; }
        if (!processTx(t, nullptr, err)) return false;
        if (idOut) *idOut = t.id();
        return true;
    }

    // ------------------------------------------------------------------ transactions
    bool processTx(const Transaction& t, Peer* from, std::string& err) {
        if (!Chain::verifyTx(t)) { err = "invalid transaction or signature"; return false; }
        std::string id = t.id();
        Account a = chain_.accountOf(addressOfPub(t.from));
        if (t.nonce < a.nonce) { err = "transaction is already confirmed or its nonce is old"; return false; }
        if (a.balance < t.amount + t.fee) { err = "sender balance is too low"; return false; }
        {
            std::lock_guard<std::mutex> lk(memMx_);
            if (mempool_.count(id)) { err = "already in the mempool"; return false; }
            if (mempool_.size() >= 20000) { err = "mempool is full"; return false; }
            mempool_[id] = t;
        }
        txReceived_++;
        broadcast("TX " + t.serialize(), from);
        return true;
    }

    std::vector<Transaction> mempoolList() const {
        std::lock_guard<std::mutex> lk(memMx_);
        std::vector<Transaction> v;
        for (auto& kv : mempool_) v.push_back(kv.second);
        std::sort(v.begin(), v.end(), [](const Transaction& a, const Transaction& b) { return a.fee > b.fee; });
        return v;
    }

    // ------------------------------------------------------------------ blocks
    // Used for blocks from the network and for our own mined blocks.
    AddResult processBlock(const Block& b, Peer* from) {
        AddResult r = chain_.addBlock(b, cfg_.threads);
        if (r.status == AddStatus::Added) {
            for (auto& blk : r.accepted) {
                persistBlock(blk);
                broadcast("BLOCK " + blk.serialize(), from);
            }
            if (from) blocksReceived_ += (u64)r.accepted.size();
            if (r.tipChanged) onTipChanged(r);
        } else if (r.status == AddStatus::Orphan) {
            if (from) requestSync(from, 0);
        } else if (r.status == AddStatus::Invalid) {
            log("rejected a block: " + r.error);
            invalidBlocks_++;
        }
        return r;
    }

    // ------------------------------------------------------------------ mining control
    void setMining(bool on) { mining_ = on; log(on ? "mining started" : "mining stopped"); abortMining_ = true; }
    bool isMining() const { return mining_; }
    void setThreads(int n) { if (n < 1) n = 1; if (n > 64) n = 64; cfg_.threads = n; abortMining_ = true; log("mining threads set to " + std::to_string(n)); }
    int threads() const { return cfg_.threads; }

    // ------------------------------------------------------------------ peers
    bool addPeerAddress(const std::string& addr) {
        auto p = split(addr, ':');
        if (p.size() != 2 || p[0].empty()) return false;
        { std::lock_guard<std::mutex> lk(peerMx_); knownAddrs_.insert(addr); }
        std::thread([this, addr] { connectPeer(addr); }).detach();
        return true;
    }

    struct PeerInfo { std::string key; bool inbound; i64 height; i64 since; };
    std::vector<PeerInfo> peerList() const {
        std::lock_guard<std::mutex> lk(peerMx_);
        std::vector<PeerInfo> v;
        for (auto& p : peers_) if (p->alive) v.push_back({p->key, p->inbound, p->height.load(), p->connectedAt});
        return v;
    }

    // ------------------------------------------------------------------ info
    Chain& chain() { return chain_; }
    const NodeConfig& config() const { return cfg_; }
    i64 uptime() const { return nowSec() - startTime_; }

    struct Stats {
        u64 blocksMined, blocksReceived, txReceived, reorgs, invalidBlocks, totalHashes;
        double hashrate;
    };
    Stats stats() const {
        return {blocksMined_.load(), blocksReceived_.load(), txReceived_.load(), reorgs_.load(), invalidBlocks_.load(),
                totalHashes_.load(), hashrate_.load()};
    }

    std::vector<std::string> events() const { std::lock_guard<std::mutex> lk(logMx_); return std::vector<std::string>(log_.begin(), log_.end()); }

    void log(const std::string& msg) {
        time_t t = time(nullptr);
        char buf[16];
        strftime(buf, sizeof(buf), "%H:%M:%S", localtime(&t));
        std::string line = std::string("[") + buf + "] " + msg;
        {
            std::lock_guard<std::mutex> lk(logMx_);
            log_.push_back(line);
            if (log_.size() > 200) log_.pop_front();
        }
        std::cout << line << std::endl;
    }

private:
    NodeConfig cfg_;
    Chain chain_;
    i64 startTime_ = 0;
    std::string nodeId_;
    std::set<std::string> selfAddrs_;

    mutable std::mutex walletMx_;
    std::vector<Wallet> wallets_;

    mutable std::mutex memMx_;
    std::unordered_map<std::string, Transaction> mempool_;

    mutable std::mutex peerMx_;
    std::vector<std::shared_ptr<Peer>> peers_;
    std::set<std::string> knownAddrs_;

    mutable std::mutex logMx_;
    std::deque<std::string> log_;
    std::mutex fileMx_;

    std::atomic<bool> mining_{false}, abortMining_{false};
    std::atomic<u64> blocksMined_{0}, blocksReceived_{0}, txReceived_{0}, reorgs_{0}, invalidBlocks_{0}, totalHashes_{0};
    std::atomic<double> hashrate_{0};

    static Params makeParams(const NodeConfig& c) { Params p; p.difficulty = c.difficulty; return p; }

    // ------------------------------------------------------------------ storage
    void loadWallets() {
        std::ifstream f(cfg_.dataDir + "/wallets.txt");
        std::string name, priv, pub;
        while (f >> name >> priv >> pub) wallets_.push_back({name, priv, pub, addressOfPub(pub)});
    }
    void ensureWallet(const std::string& name) {
        Wallet w;
        std::string err;
        if (!findWallet(name, w)) createWallet(name, err);
    }
    void persistBlock(const Block& b) {
        std::lock_guard<std::mutex> lk(fileMx_);
        std::ofstream f(cfg_.dataDir + "/chain.dat", std::ios::app);
        f << b.serialize() << "\n";
    }
    void loadChainFile() {
        std::ifstream f(cfg_.dataDir + "/chain.dat");
        std::string line;
        size_t n = 0;
        while (std::getline(f, line)) {
            Block b;
            if (Block::parse(line, b) && chain_.addBlock(b, cfg_.threads).status == AddStatus::Added) n++;
        }
        if (n) log("loaded " + std::to_string(n) + " block(s) from disk, height is " + std::to_string(chain_.height()));
    }

    // ------------------------------------------------------------------ mempool housekeeping
    void onTipChanged(const AddResult& r) {
        abortMining_ = true;      // the candidate block we are mining is out of date
        if (r.reorg) {
            reorgs_++;
            log("chain reorganisation: switched to a heavier branch, " + std::to_string(r.reorgDepth) + " block(s) replaced");
        }
        State st = chain_.tipState();
        std::lock_guard<std::mutex> lk(memMx_);
        for (auto& t : r.reverted) mempool_[t.id()] = t;
        // drop every transaction that is now confirmed or no longer payable
        std::vector<Transaction> all;
        for (auto& kv : mempool_) all.push_back(kv.second);
        std::sort(all.begin(), all.end(), [](const Transaction& a, const Transaction& b) {
            return a.from == b.from ? a.nonce < b.nonce : a.from < b.from; });
        mempool_.clear();
        for (auto& t : all) {
            Account& a = st[addressOfPub(t.from)];
            if (t.nonce < a.nonce) continue;
            if (t.nonce == a.nonce) {
                if (a.balance < t.amount + t.fee) continue;
                a.balance -= t.amount + t.fee; a.nonce++;
            }
            mempool_[t.id()] = t;
        }
    }

    // Picks transactions for the next block: highest fee first, but each sender's nonces in order.
    Block buildCandidate(const std::string& minerAddr) {
        Block parent;
        State st;
        chain_.tipSnapshot(parent, st);
        std::string tipH = parent.hash();
        std::map<std::string, std::vector<Transaction>> bySender;
        {
            std::lock_guard<std::mutex> lk(memMx_);
            for (auto& kv : mempool_) bySender[kv.second.from].push_back(kv.second);
        }
        for (auto& kv : bySender)
            std::sort(kv.second.begin(), kv.second.end(), [](const Transaction& a, const Transaction& b) { return a.nonce < b.nonce; });
        std::map<std::string, size_t> idx;
        std::vector<Transaction> chosen;
        i64 fees = 0;
        while (chosen.size() + 1 < chain_.params().maxTx) {
            const Transaction* best = nullptr;
            std::string bestSender;
            for (auto& kv : bySender) {
                size_t i = idx[kv.first];
                if (i >= kv.second.size()) continue;
                const Transaction& t = kv.second[i];
                Account& a = st[addressOfPub(t.from)];
                if (t.nonce != a.nonce || a.balance < t.amount + t.fee) continue;
                if (!best || t.fee > best->fee) { best = &t; bestSender = kv.first; }
            }
            if (!best) break;
            Account& a = st[addressOfPub(best->from)];
            a.balance -= best->amount + best->fee; a.nonce++;
            st[best->to].balance += best->amount;
            fees += best->fee;
            chosen.push_back(*best);
            idx[bestSender]++;
        }
        Block b;
        b.height = parent.height + 1;
        b.prev = tipH;
        b.timestamp = std::max(nowSec(), parent.timestamp);
        b.difficulty = chain_.params().difficulty;
        b.miner = minerAddr;
        Transaction cb;
        cb.from = COINBASE; cb.to = minerAddr; cb.amount = chain_.params().reward + fees;
        cb.fee = 0; cb.nonce = b.height; cb.timestamp = b.timestamp;
        b.txs.push_back(cb);
        for (auto& t : chosen) b.txs.push_back(t);
        b.merkle = Block::computeMerkle(b.txs);
        return b;
    }

    void miningLoop() {
        while (true) {
            if (!mining_) { hashrate_ = 0; std::this_thread::sleep_for(std::chrono::milliseconds(150)); continue; }
            Wallet w;
            if (!findWallet(cfg_.minerWallet, w)) { std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; }
            abortMining_ = false;
            Block cand = buildCandidate(w.addr);
            MineResult mr = mineNonce(cand.headerPrefix(), cand.difficulty, cfg_.threads, &abortMining_, 2.0);
            totalHashes_ += mr.hashes;
            if (mr.seconds > 0) hashrate_ = (double)mr.hashes / mr.seconds;
            if (mr.found && !abortMining_) {
                cand.nonce = mr.nonce;
                AddResult r = processBlock(cand, nullptr);
                if (r.status == AddStatus::Added) {
                    blocksMined_++;
                    log("mined block " + std::to_string(cand.height) + " (" + cand.hash().substr(0, 12) + "..., " +
                        std::to_string(cand.txs.size() - 1) + " tx, " + std::to_string((u64)mr.hashes) + " hashes)");
                }
            }
        }
    }

    // ------------------------------------------------------------------ networking
    std::string helloLine() {
        return "HELLO " + std::to_string(cfg_.port) + " " + std::to_string(chain_.height()) + " " + chain_.tipHash() +
               " " + std::to_string(cfg_.difficulty) + " " + chain_.genesisHash() + " " + nodeId_;
    }

    void broadcast(const std::string& line, Peer* except) {
        std::vector<std::shared_ptr<Peer>> ps;
        { std::lock_guard<std::mutex> lk(peerMx_); ps = peers_; }
        for (auto& p : ps) if (p.get() != except && p->alive && !p->key.empty()) p->send(line);
    }

    void requestSync(Peer* p, i64 from) {
        double now = steadySec();
        if (from == 0) {
            if (now - p->lastFullSync.load() < 3.0) return;
            p->lastFullSync = now;
        }
        p->send("GETBLOCKS " + std::to_string(from));
    }

    void acceptLoop(sock_t ls) {
        while (true) {
            sockaddr_in a; socklen_t l = sizeof(a);
            sock_t s = accept(ls, (sockaddr*)&a, &l);
            if (s == CL_BAD_SOCKET) continue;
            auto p = std::make_shared<Peer>();
            p->sock = s; p->ip = peerIp(s); p->inbound = true; p->connectedAt = nowSec();
            std::thread([this, p] { peerLoop(p); }).detach();
        }
    }

    void connectPeer(const std::string& addr) {
        { std::lock_guard<std::mutex> lk(peerMx_);
          for (auto& p : peers_) if (p->alive && p->key == addr) return; }
        auto parts = split(addr, ':');
        if (parts.size() != 2) return;
        int port = atoi(parts[1].c_str());
        if (port == cfg_.port && (parts[0] == "127.0.0.1" || parts[0] == "localhost")) return;   // ourselves
        sock_t s = connectTo(parts[0], port);
        if (s == CL_BAD_SOCKET) return;
        auto p = std::make_shared<Peer>();
        p->sock = s; p->ip = parts[0]; p->listenPort = port; p->key = addr; p->inbound = false; p->connectedAt = nowSec();
        p->send(helloLine());
        peerLoop(p);
    }

    void peerManager() {
        while (true) {
            std::set<std::string> addrs;
            { std::lock_guard<std::mutex> lk(peerMx_); addrs = knownAddrs_; }
            for (auto& a : addrs) {
                bool connected = false;
                { std::lock_guard<std::mutex> lk(peerMx_); if (selfAddrs_.count(a)) continue; }
                { std::lock_guard<std::mutex> lk(peerMx_);
                  for (auto& p : peers_) if (p->alive && p->key == a) connected = true; }
                if (!connected) std::thread([this, a] { connectPeer(a); }).detach();
            }
            broadcast("GETPEERS", nullptr);
            for (int i = 0; i < 50; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    // One thread per connection: reads lines and handles the messages.
    void peerLoop(std::shared_ptr<Peer> p) {
        LineReader rd(p->sock);
        std::string line;
        bool registered = false;
        while (p->alive && rd.readLine(line)) {
            if (line.empty()) continue;
            size_t sp = line.find(' ');
            std::string cmd = line.substr(0, sp);
            std::string arg = sp == std::string::npos ? "" : line.substr(sp + 1);
            if (cmd == "HELLO") {
                auto f = split(arg, ' ');
                if (f.size() != 6) break;
                int port = atoi(f[0].c_str());
                i64 h = atoll(f[1].c_str());
                if (f[3] != std::to_string(cfg_.difficulty) || f[4] != chain_.genesisHash()) { log("peer " + p->ip + " uses another network, disconnected"); break; }
                p->listenPort = port;
                p->key = p->ip + ":" + std::to_string(port);
                p->height = h;
                if (f[5] == nodeId_) {          // we connected to ourselves
                    std::lock_guard<std::mutex> lk(peerMx_);
                    selfAddrs_.insert(p->key);
                    knownAddrs_.erase(p->key);
                    break;
                }
                if (!registerPeer(p)) break;
                if (p->inbound) p->send(helloLine());
                if (!registered) { registered = true; log("peer connected: " + p->key + " (height " + std::to_string(h) + ")"); }
                if (f[2] != chain_.tipHash()) {
                    i64 mine = chain_.height();
                    requestSync(p.get(), std::max<i64>(0, std::min(mine, h) - 6));
                }
            } else if (!registered) {
                break;      // the first message must be HELLO
            } else if (cmd == "TX") {
                Transaction t; std::string err;
                if (Transaction::parse(arg, t)) processTx(t, p.get(), err);
            } else if (cmd == "BLOCK") {
                Block b;
                if (Block::parse(arg, b)) {
                    if (b.height > p->height) p->height = b.height;
                    processBlock(b, p.get());
                }
            } else if (cmd == "GETBLOCKS") {
                i64 from = atoll(arg.c_str());
                std::vector<Block> v = chain_.mainChainFrom(from, 2000);
                for (auto& b : v) if (!p->send("BLOCK " + b.serialize())) break;
            } else if (cmd == "GETPEERS") {
                std::string out = "PEERS";
                { std::lock_guard<std::mutex> lk(peerMx_);
                  for (auto& q : peers_) if (q->alive && !q->key.empty()) out += " " + q->key; }
                p->send(out);
            } else if (cmd == "PEERS") {
                for (auto& a : split(arg, ' ')) {
                    if (a.empty() || a == "PEERS") continue;
                    std::lock_guard<std::mutex> lk(peerMx_);
                    knownAddrs_.insert(a);
                }
            }
        }
        p->alive = false;
        sockClose(p->sock);
        if (registered) log("peer disconnected: " + p->key);
        std::lock_guard<std::mutex> lk(peerMx_);
        peers_.erase(std::remove(peers_.begin(), peers_.end(), p), peers_.end());
    }

    // Port of the node that opened the connection (used to pick the same survivor on both sides).
    int initiatorPort(const std::shared_ptr<Peer>& p) const { return p->inbound ? p->listenPort : cfg_.port; }

    // Adds the peer to the list. When two connections exist between the same two nodes, both nodes keep
    // the one that was opened by the node with the lower port number.
    bool registerPeer(const std::shared_ptr<Peer>& p) {
        std::lock_guard<std::mutex> lk(peerMx_);
        for (auto& q : peers_) {
            if (q == p) return true;
            if (q->alive && q->key == p->key) {
                if (initiatorPort(p) < initiatorPort(q)) { q->alive = false; sockShutdown(q->sock); break; }
                return false;
            }
        }
        peers_.push_back(p);
        knownAddrs_.insert(p->key);
        return true;
    }
};
} // namespace cl
