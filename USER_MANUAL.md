# ChainLedger user manual

Open the web interface of your node (for example http://localhost:8081). The top bar has three pages.

## 1. Start mining (Dashboard)

1. Click **Dashboard**.
2. Under *Mining*, choose how many **OpenMP threads** to use.
3. Click **Start mining**. The button turns red and the label shows *running*.
4. Watch *Chain length* and *Mining rate*. Every found block gives the reward wallet 50 coins.
5. Click **Stop mining** to stop.

## 2. Connect to another node (Dashboard)

1. In the *Peers* box type the address of the other node, for example `127.0.0.1:9002`.
2. Click **Connect**.
3. The peer appears in the table. Blocks and transactions are now shared in both directions.

## 3. Create a wallet and send coins (Wallet)

1. Click **Wallet**.
2. Type a name under *New wallet name* and click **Create wallet**. The wallet gets its own address (CL + 40 characters).
3. Coins only exist after mining: the reward wallet of a node (default name `miner`) receives them.
4. Under *Send coins* choose the **From wallet**.
5. Type the receiver in **To**: an address, or the name of another wallet on this node.
6. Type the **Amount** and a **Fee** (miners take transactions with higher fees first) and click **Send transaction**.
7. The transaction appears under *Pending transactions*. When a miner puts it into a block it moves to the history of the wallet.
8. If something is wrong (not enough coins, wrong address) a red message explains why.

## 4. Look at the chain (Block explorer)

1. Click **Block explorer**. The newest blocks are listed first.
2. Click a block number or hash to see its details: previous block, Merkle root, nonce, miner and all transactions.
3. Click an address to see its balance and transactions.
4. Use the search box with a block height, a block hash, a transaction id or an address.

## 5. Stop and restart

Stop a node with Ctrl+C in its terminal. The chain and the wallets are saved in the data folder, so starting the node again with the same `--data` folder continues where it stopped. Do not delete `wallets.txt`: it holds the private keys.

## Messages you may see

| Message | Meaning |
|---|---|
| insufficient balance | the wallet does not have enough coins for amount + fee (pending transactions count too) |
| receiver address is not valid | the address must start with CL and have 42 characters |
| chain reorganisation ... | two miners found a block at the same time; the node switched to the heavier chain |
| peer ... uses another network | the other node has a different difficulty, so it is refused |
