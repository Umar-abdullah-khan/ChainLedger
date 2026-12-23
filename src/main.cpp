// ChainLedger node - educational mini blockchain with a socket peer network and OpenMP mining/validation
#include "server.hpp"

using namespace cl;

static void usage() {
    std::cout <<
        "ChainLedger node\n"
        "  chainnode [options]\n"
        "    --port N         peer-to-peer port (default 9001)\n"
        "    --http N         web interface port (default 8081)\n"
        "    --peer host:port connect to this node (can be repeated)\n"
        "    --threads N      OpenMP threads for mining and validation (default: all cores)\n"
        "    --difficulty N   required leading zero bits of a block hash (default 18, same on all nodes)\n"
        "    --data DIR       folder for the chain and wallet files (default data_<port>)\n"
        "    --web DIR        folder with the web pages (default web)\n"
        "    --miner NAME     wallet that receives the mining reward (default miner)\n"
        "    --mine           start mining immediately\n";
}

int main(int argc, char** argv) {
    NodeConfig cfg;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { usage(); exit(1); } return argv[++i]; };
        if (a == "--port") cfg.port = atoi(next().c_str());
        else if (a == "--http") cfg.httpPort = atoi(next().c_str());
        else if (a == "--peer") cfg.seeds.push_back(next());
        else if (a == "--threads") cfg.threads = atoi(next().c_str());
        else if (a == "--difficulty") cfg.difficulty = atoi(next().c_str());
        else if (a == "--data") cfg.dataDir = next();
        else if (a == "--web") cfg.webDir = next();
        else if (a == "--miner") cfg.minerWallet = next();
        else if (a == "--mine") cfg.autoMine = true;
        else { usage(); return a == "--help" ? 0 : 1; }
    }
    if (cfg.dataDir.empty()) cfg.dataDir = "data_" + std::to_string(cfg.port);
    if (cfg.difficulty < 1 || cfg.difficulty > 40) { std::cerr << "difficulty must be between 1 and 40\n"; return 1; }

    Node node(cfg);
    node.start();
    HttpServer http(node, cfg.httpPort);
    http.start();
    std::cout << "Open http://localhost:" << cfg.httpPort << " in a browser. Press Ctrl+C to stop." << std::endl;
    while (true) std::this_thread::sleep_for(std::chrono::seconds(3600));
}
