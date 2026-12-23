// server.hpp - small HTTP server: serves the web pages and the JSON API used by the wallet,
//              block explorer and node dashboard.
#pragma once
#include "node.hpp"

namespace cl {
struct HttpRequest {
    std::string method, path, body;
    std::map<std::string, std::string> params;     // query string + form body
};
struct HttpResponse {
    int code = 200;
    std::string type = "application/json";
    std::string body;
};

inline std::string urlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') o += ' ';
        else if (s[i] == '%' && i + 2 < s.size() + 0 && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else o += s[i];
    }
    return o;
}

inline void parseParams(const std::string& q, std::map<std::string, std::string>& out) {
    if (q.empty()) return;
    for (auto& kv : split(q, '&')) {
        size_t e = kv.find('=');
        if (e == std::string::npos) out[urlDecode(kv)] = "";
        else out[urlDecode(kv.substr(0, e))] = urlDecode(kv.substr(e + 1));
    }
}

inline std::string jesc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default: if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; } else o += (char)c;
        }
    }
    return o;
}
inline std::string jstr(const std::string& s) { return "\"" + jesc(s) + "\""; }

class Api {
public:
    explicit Api(Node& n) : node_(n) {}

    HttpResponse handle(const HttpRequest& rq) {
        const std::string& p = rq.path;
        if (p.rfind("/api/", 0) != 0) return staticFile(p);
        try { return route(rq); }
        catch (std::exception& e) { return err(std::string("server error: ") + e.what(), 500); }
    }

private:
    Node& node_;

    static HttpResponse ok(const std::string& json) { HttpResponse r; r.body = json; return r; }
    static HttpResponse err(const std::string& m, int code = 400) {
        HttpResponse r; r.code = code; r.body = "{\"ok\":false,\"error\":" + jstr(m) + "}"; return r;
    }
    static std::string param(const HttpRequest& rq, const std::string& k, const std::string& def = "") {
        auto it = rq.params.find(k); return it == rq.params.end() ? def : it->second;
    }

    HttpResponse staticFile(const std::string& path) {
        std::string f = path;
        if (f == "/" || f == "/dashboard") f = "/dashboard.html";
        else if (f == "/wallet") f = "/wallet.html";
        else if (f == "/explorer") f = "/explorer.html";
        if (f.find("..") != std::string::npos || f.find('\\') != std::string::npos) return err("bad path", 400);
        std::ifstream in(node_.config().webDir + f, std::ios::binary);
        if (!in) { HttpResponse r; r.code = 404; r.type = "text/plain"; r.body = "not found"; return r; }
        std::stringstream ss; ss << in.rdbuf();
        HttpResponse r;
        r.body = ss.str();
        if (f.size() > 5 && f.substr(f.size() - 5) == ".html") r.type = "text/html; charset=utf-8";
        else if (f.size() > 4 && f.substr(f.size() - 4) == ".css") r.type = "text/css";
        else if (f.size() > 3 && f.substr(f.size() - 3) == ".js") r.type = "application/javascript";
        else r.type = "application/octet-stream";
        return r;
    }

    std::string txJson(const Transaction& t, i64 height = -1, const std::string& blockHash = "") {
        std::string j = "{\"id\":" + jstr(t.id()) + ",\"coinbase\":" + (t.isCoinbase() ? "true" : "false") +
            ",\"from\":" + jstr(t.isCoinbase() ? "COINBASE" : addressOfPub(t.from)) + ",\"from_pub\":" + jstr(t.isCoinbase() ? "" : t.from) +
            ",\"to\":" + jstr(t.to) + ",\"amount\":" + std::to_string(t.amount) + ",\"fee\":" + std::to_string(t.fee) +
            ",\"nonce\":" + std::to_string(t.nonce) + ",\"timestamp\":" + std::to_string(t.timestamp);
        if (height >= 0) j += ",\"block_height\":" + std::to_string(height) + ",\"block_hash\":" + jstr(blockHash);
        return j + "}";
    }

    std::string blockJson(const Block& b, bool full) {
        std::string j = "{\"height\":" + std::to_string(b.height) + ",\"hash\":" + jstr(b.hash()) + ",\"prev\":" + jstr(b.prev) +
            ",\"merkle\":" + jstr(b.merkle) + ",\"timestamp\":" + std::to_string(b.timestamp) + ",\"difficulty\":" + std::to_string(b.difficulty) +
            ",\"nonce\":" + std::to_string(b.nonce) + ",\"miner\":" + jstr(b.miner) + ",\"ntx\":" + std::to_string(b.txs.size());
        if (full) {
            j += ",\"txs\":[";
            for (size_t i = 0; i < b.txs.size(); i++) { if (i) j += ","; j += txJson(b.txs[i]); }
            j += "]";
        }
        return j + "}";
    }

    HttpResponse route(const HttpRequest& rq) {
        const std::string& p = rq.path;
        Chain& ch = node_.chain();

        if (p == "/api/status") {
            auto st = node_.stats();
            Wallet mw; node_.findWallet(node_.config().minerWallet, mw);
            std::ostringstream o;
            o << "{\"port\":" << node_.config().port << ",\"http\":" << node_.config().httpPort
              << ",\"height\":" << ch.height() << ",\"tip\":" << jstr(ch.tipHash())
              << ",\"difficulty\":" << node_.config().difficulty << ",\"reward\":" << ch.params().reward
              << ",\"mining\":" << (node_.isMining() ? "true" : "false") << ",\"threads\":" << node_.threads()
              << ",\"cores\":" << maxThreads() << ",\"hashrate\":" << std::fixed << std::setprecision(0) << st.hashrate
              << ",\"mempool\":" << node_.mempoolList().size() << ",\"peers\":" << node_.peerList().size()
              << ",\"blocks_mined\":" << st.blocksMined << ",\"blocks_received\":" << st.blocksReceived
              << ",\"tx_received\":" << st.txReceived << ",\"reorgs\":" << st.reorgs << ",\"invalid_blocks\":" << st.invalidBlocks
              << ",\"orphans\":" << ch.orphanCount() << ",\"stored_blocks\":" << ch.blockCount()
              << ",\"total_hashes\":" << st.totalHashes << ",\"uptime\":" << node_.uptime()
              << ",\"miner_wallet\":" << jstr(node_.config().minerWallet) << ",\"miner_address\":" << jstr(mw.addr) << "}";
            return ok(o.str());
        }
        if (p == "/api/peers") {
            std::string j = "[";
            bool first = true;
            for (auto& pi : node_.peerList()) {
                if (!first) j += ",";
                first = false;
                j += "{\"address\":" + jstr(pi.key) + ",\"inbound\":" + (pi.inbound ? "true" : "false") +
                     ",\"height\":" + std::to_string(pi.height) + ",\"since\":" + std::to_string(pi.since) + "}";
            }
            return ok(j + "]");
        }
        if (p == "/api/peers/add" && rq.method == "POST") {
            if (!node_.addPeerAddress(param(rq, "address"))) return err("use the form host:port");
            return ok("{\"ok\":true}");
        }
        if (p == "/api/events") {
            std::string j = "[";
            auto ev = node_.events();
            for (size_t i = 0; i < ev.size(); i++) { if (i) j += ","; j += jstr(ev[i]); }
            return ok(j + "]");
        }
        if (p == "/api/wallets" && rq.method == "GET") {
            std::string j = "[";
            bool first = true;
            for (auto& w : node_.wallets()) {
                Account a = ch.accountOf(w.addr);
                if (!first) j += ",";
                first = false;
                j += "{\"name\":" + jstr(w.name) + ",\"address\":" + jstr(w.addr) + ",\"balance\":" + std::to_string(a.balance) +
                     ",\"nonce\":" + std::to_string(a.nonce) + "}";
            }
            return ok(j + "]");
        }
        if (p == "/api/wallets/create" && rq.method == "POST") {
            std::string e;
            if (!node_.createWallet(param(rq, "name"), e)) return err(e);
            return ok("{\"ok\":true}");
        }
        if (p == "/api/send" && rq.method == "POST") {
            std::string to = param(rq, "to");
            Wallet tw;
            if (node_.findWallet(to, tw)) to = tw.addr;          // a wallet name can be used instead of an address
            i64 amount = atoll(param(rq, "amount").c_str()), fee = atoll(param(rq, "fee", "0").c_str());
            std::string e, id;
            if (!node_.sendFromWallet(param(rq, "from"), to, amount, fee, e, &id)) return err(e);
            return ok("{\"ok\":true,\"id\":" + jstr(id) + "}");
        }
        if (p == "/api/mining" && rq.method == "POST") {
            std::string th = param(rq, "threads");
            if (!th.empty()) node_.setThreads(atoi(th.c_str()));
            std::string a = param(rq, "action");
            if (a == "start") node_.setMining(true);
            else if (a == "stop") node_.setMining(false);
            return ok("{\"ok\":true,\"mining\":" + std::string(node_.isMining() ? "true" : "false") + ",\"threads\":" + std::to_string(node_.threads()) + "}");
        }
        if (p == "/api/mempool") {
            std::string j = "[";
            bool first = true;
            for (auto& t : node_.mempoolList()) { if (!first) j += ","; first = false; j += txJson(t); }
            return ok(j + "]");
        }
        if (p == "/api/blocks") {
            i64 count = atoll(param(rq, "count", "15").c_str());
            if (count < 1) count = 1;
            if (count > 100) count = 100;
            i64 top = ch.height();
            std::string before = param(rq, "before");
            if (!before.empty()) top = atoll(before.c_str()) - 1;
            std::string j = "[";
            bool first = true;
            for (i64 h = top; h >= 0 && h > top - count; h--) {
                Block b;
                if (!ch.getBlockAtHeight(h, b)) continue;
                if (!first) j += ",";
                first = false;
                j += blockJson(b, false);
            }
            return ok("{\"height\":" + std::to_string(ch.height()) + ",\"blocks\":" + j + "]}");
        }
        if (p.rfind("/api/block/", 0) == 0) {
            std::string id = p.substr(11);
            Block b;
            bool found = false;
            if (!id.empty() && id.find_first_not_of("0123456789") == std::string::npos) found = ch.getBlockAtHeight(atoll(id.c_str()), b);
            else found = ch.getBlock(id, b);
            if (!found) return err("block not found", 404);
            return ok(blockJson(b, true));
        }
        if (p.rfind("/api/tx/", 0) == 0) {
            std::string id = p.substr(8);
            for (auto& t : node_.mempoolList()) if (t.id() == id) return ok("{\"ok\":true,\"status\":\"pending\",\"tx\":" + txJson(t) + "}");
            i64 top = ch.height();
            for (auto& b : ch.mainChainFrom(0))
                for (auto& t : b.txs)
                    if (t.id() == id) return ok("{\"ok\":true,\"status\":\"confirmed\",\"confirmations\":" + std::to_string(top - b.height + 1) +
                                                ",\"tx\":" + txJson(t, b.height, b.hash()) + "}");
            return err("transaction not found", 404);
        }
        if (p.rfind("/api/address/", 0) == 0) {
            std::string addr = p.substr(13);
            if (!isAddress(addr)) return err("not a valid address");
            Account a = ch.accountOf(addr);
            std::vector<std::string> items;
            for (auto& b : ch.mainChainFrom(0))
                for (auto& t : b.txs)
                    if (t.to == addr || (!t.isCoinbase() && addressOfPub(t.from) == addr)) items.push_back(txJson(t, b.height, b.hash()));
            std::string j = "{\"address\":" + jstr(addr) + ",\"balance\":" + std::to_string(a.balance) + ",\"nonce\":" + std::to_string(a.nonce) +
                            ",\"tx_count\":" + std::to_string(items.size()) + ",\"txs\":[";
            size_t start = items.size() > 50 ? items.size() - 50 : 0;
            bool first = true;
            for (size_t i = items.size(); i > start; i--) { if (!first) j += ","; first = false; j += items[i - 1]; }
            return ok(j + "]}");
        }
        if (p == "/api/verify") {
            int th = atoi(param(rq, "threads", std::to_string(node_.threads())).c_str());
            if (th < 1) th = 1;
            VerifyReport s = ch.verifyAll(1), q = ch.verifyAll(th);
            std::ostringstream o;
            o << "{\"ok\":" << ((s.ok && q.ok) ? "true" : "false") << ",\"error\":" << jstr(s.ok ? q.error : s.error)
              << ",\"blocks\":" << q.blocks << ",\"txs\":" << q.txs << ",\"threads\":" << th
              << ",\"serial_seconds\":" << s.seconds << ",\"parallel_seconds\":" << q.seconds << "}";
            return ok(o.str());
        }
        return err("unknown API call", 404);
    }
};

class HttpServer {
public:
    HttpServer(Node& n, int port) : api_(n), port_(port) {}

    void start() {
        sock_t ls = listenOn(port_);
        if (ls == CL_BAD_SOCKET) { std::cerr << "cannot listen on http port " << port_ << "\n"; exit(1); }
        std::thread([this, ls] {
            while (true) {
                sock_t s = accept(ls, nullptr, nullptr);
                if (s == CL_BAD_SOCKET) continue;
                std::thread([this, s] { serve(s); }).detach();
            }
        }).detach();
    }

private:
    Api api_;
    int port_;

    void serve(sock_t s) {
        std::string data;
        char buf[4096];
        size_t headEnd = std::string::npos;
        while (headEnd == std::string::npos) {
            int n = (int)recv(s, buf, sizeof(buf), 0);
            if (n <= 0) { sockClose(s); return; }
            data.append(buf, (size_t)n);
            headEnd = data.find("\r\n\r\n");
            if (data.size() > 65536 && headEnd == std::string::npos) { sockClose(s); return; }
        }
        std::string head = data.substr(0, headEnd);
        std::string body = data.substr(headEnd + 4);
        size_t clen = 0;
        {
            std::string low = head;
            for (auto& c : low) c = (char)tolower((unsigned char)c);
            size_t p = low.find("content-length:");
            if (p != std::string::npos) clen = (size_t)atol(low.c_str() + p + 15);
        }
        if (clen > 1000000) { sockClose(s); return; }
        while (body.size() < clen) {
            int n = (int)recv(s, buf, sizeof(buf), 0);
            if (n <= 0) break;
            body.append(buf, (size_t)n);
        }
        HttpRequest rq;
        std::string reqLine = head.substr(0, head.find("\r\n"));
        auto parts = split(reqLine, ' ');
        if (parts.size() < 2) { sockClose(s); return; }
        rq.method = parts[0];
        std::string target = parts[1];
        size_t q = target.find('?');
        rq.path = urlDecode(q == std::string::npos ? target : target.substr(0, q));
        if (q != std::string::npos) parseParams(target.substr(q + 1), rq.params);
        rq.body = body;
        if (rq.method == "POST") parseParams(body, rq.params);

        HttpResponse r = api_.handle(rq);
        std::string status = r.code == 200 ? "200 OK" : r.code == 404 ? "404 Not Found" : r.code == 500 ? "500 Internal Server Error" : "400 Bad Request";
        std::string out = "HTTP/1.1 " + status + "\r\nContent-Type: " + r.type + "\r\nContent-Length: " + std::to_string(r.body.size()) +
                          "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + r.body;
        sendAll(s, out);
        sockShutdown(s);
        sockClose(s);
    }
};
} // namespace cl
