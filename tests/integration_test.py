#!/usr/bin/env python3
"""Integration test: starts real chainnode processes on this computer and checks the whole network.
Usage:  python3 tests/integration_test.py [path-to-chainnode] [web-folder]
"""
import json, os, urllib.error, shutil, subprocess, sys, time, urllib.request, urllib.parse

BIN = sys.argv[1] if len(sys.argv) > 1 else "./chainnode"
WEB = sys.argv[2] if len(sys.argv) > 2 else "web"
DIFF = "12"
procs, results = [], []

def call(http, path, data=None):
    url = "http://127.0.0.1:%d%s" % (http, path)
    body = urllib.parse.urlencode(data).encode() if data is not None else None
    try:
        with urllib.request.urlopen(urllib.request.Request(url, data=body), timeout=20) as r:
            return json.loads(r.read().decode())
    except urllib.error.HTTPError as e:          # the API reports errors as JSON with status 400/404
        return json.loads(e.read().decode())

def start(name, p2p, http, peers=(), miner="miner"):
    d = "it_data/" + name
    shutil.rmtree(d, ignore_errors=True)
    return launch(name, p2p, http, d, peers, miner)

def launch(name, p2p, http, d, peers=(), miner="miner"):
    args = [BIN, "--port", str(p2p), "--http", str(http), "--difficulty", DIFF, "--data", d, "--web", WEB, "--miner", miner]
    for p in peers: args += ["--peer", p]
    pr = subprocess.Popen(args, stdout=open("it_data/%s.log" % name, "a"), stderr=subprocess.STDOUT)
    procs.append(pr)
    return pr

def wait(cond, timeout=40, step=0.3):
    t = time.time()
    while time.time() - t < timeout:
        try:
            if cond(): return True
        except Exception:
            pass
        time.sleep(step)
    return False

def check(tid, desc, ok):
    results.append(ok)
    print("[%s] %s  %s" % ("PASS" if ok else "FAIL", tid, desc), flush=True)

def st(http): return call(http, "/api/status")

def main():
    os.makedirs("it_data", exist_ok=True)
    try:
        # ---- three nodes in a line: A - B - C
        start("A", 9201, 8201, miner="minerA"); time.sleep(0.7)
        start("B", 9202, 8202, peers=["127.0.0.1:9201"], miner="minerB"); time.sleep(0.7)
        start("C", 9203, 8203, peers=["127.0.0.1:9202"], miner="minerC")
        check("I01", "three nodes start and connect to each other over TCP sockets",
              wait(lambda: st(8201)["peers"] >= 1 and st(8202)["peers"] >= 2 and st(8203)["peers"] >= 1))

        call(8201, "/api/mining", {"action": "start", "threads": "2"})
        check("I02", "node A mines blocks (OpenMP, 2 threads) and the blocks reach B and C (gossip)",
              wait(lambda: st(8203)["height"] >= 8 and st(8202)["height"] >= 8))

        call(8203, "/api/wallets/create", {"name": "alice"})
        alice = [w for w in call(8203, "/api/wallets") if w["name"] == "alice"][0]["address"]
        wait(lambda: [w for w in call(8201, "/api/wallets") if w["name"] == "minerA"][0]["balance"] >= 100)
        r = call(8201, "/api/send", {"from": "minerA", "to": alice, "amount": "30", "fee": "2"})
        check("I03", "a signed transaction is created on A and accepted by its mempool", r.get("ok") is True)
        check("I04", "the transaction is broadcast: it appears in the mempool of C or is already confirmed",
              wait(lambda: len(call(8203, "/api/mempool")) >= 1 or [w for w in call(8203, "/api/wallets") if w["name"] == "alice"][0]["balance"] > 0, 15))
        check("I05", "the transaction is mined into a block and alice (wallet on node C) receives 30 coins",
              wait(lambda: [w for w in call(8203, "/api/wallets") if w["name"] == "alice"][0]["balance"] == 30, 40))

        r = call(8203, "/api/send", {"from": "alice", "to": "minerA", "amount": "999", "fee": "0"})
        check("I06", "spending more than the balance is refused by the wallet", r.get("ok") is False)

        call(8201, "/api/mining", {"action": "stop"}); time.sleep(2.5)
        check("I07", "after mining stops all three nodes agree on the same chain tip",
              wait(lambda: st(8201)["tip"] == st(8202)["tip"] == st(8203)["tip"], 15))
        v = call(8203, "/api/verify", {})
        check("I08", "full chain verification (hashes, links, Merkle roots, signatures) passes on node C", v["ok"] is True and v["txs"] >= 1)
        height_before = st(8201)["height"]

        # ---- restart: the chain is reloaded from disk
        procs[0].terminate(); procs[0].wait(); time.sleep(0.5)
        launch("A", 9201, 8201, "it_data/A", ["127.0.0.1:9202"], "minerA")
        check("I09", "node A is restarted and loads the same chain from its data folder",
              wait(lambda: st(8201)["height"] == height_before, 20))

        # ---- fork test: two separate networks mine different chains, then get connected
        start("D", 9204, 8204, miner="minerD"); start("E", 9205, 8205, miner="minerE"); time.sleep(0.8)
        call(8204, "/api/mining", {"action": "start", "threads": "1"}); time.sleep(0.5)
        call(8204, "/api/mining", {"action": "stop"})
        call(8205, "/api/mining", {"action": "start", "threads": "1"}); time.sleep(0.9)
        call(8205, "/api/mining", {"action": "stop"}); time.sleep(0.5)
        while st(8204)["height"] == st(8205)["height"]:      # make sure one chain is heavier
            call(8204, "/api/mining", {"action": "start", "threads": "1"}); time.sleep(0.3)
            call(8204, "/api/mining", {"action": "stop"}); time.sleep(0.4)
        d_h, e_h = st(8204)["height"], st(8205)["height"]
        win, lose = (8204, 8205) if d_h > e_h else (8205, 8204)
        loser_wallet = "minerE" if lose == 8205 else "minerD"
        check("I10", "two isolated nodes build two different chains (D: %d blocks, E: %d blocks)" % (d_h, e_h),
              st(8204)["tip"] != st(8205)["tip"])
        call(8204, "/api/peers/add", {"address": "127.0.0.1:9205"})
        ok = wait(lambda: st(8204)["tip"] == st(8205)["tip"], 30)
        check("I11", "after D and E connect, both end on the heavier chain (fork resolved, tip %s...)" % st(win)["tip"][:10], ok and st(8204)["tip"] == st(win)["tip"])
        check("I12", "the node with the shorter chain counted the chain reorganisation (replaced %d blocks)" % min(d_h, e_h), st(lose)["reorgs"] >= 1)
        bal = [w for w in call(lose, "/api/wallets") if w["name"] == loser_wallet][0]["balance"]
        check("I13", "the coins mined on the losing branch are gone from the loser's wallet (balance 0)", bal == 0)
        check("I14", "the loser's chain verifies completely after the reorganisation", call(lose, "/api/verify", {})["ok"] is True)

        # ---- web pages and explorer API
        pages = []
        for path in ["/", "/wallet", "/explorer", "/style.css", "/common.js"]:
            with urllib.request.urlopen("http://127.0.0.1:8201" + path, timeout=10) as rr:
                pages.append(rr.status == 200 and len(rr.read()) > 100)
        check("I15", "the dashboard, wallet and explorer pages and their files are served by the node", all(pages))
        blk = call(8201, "/api/block/1")
        check("I16", "the explorer API returns block 1 with its coinbase transaction", blk.get("height") == 1 and blk["txs"][0]["coinbase"] is True)
    finally:
        for p in procs:
            try: p.terminate()
            except Exception: pass
        time.sleep(0.5)
    print("\n%d passed, %d failed" % (sum(results), len(results) - sum(results)))
    return 0 if all(results) else 1

if __name__ == "__main__":
    sys.exit(main())
