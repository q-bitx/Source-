# Q-BitX Core v0.4.1 — encrypted Dilithium wallet hotfix

## Original commit

Tag `v0.4.0` is `23cad23744485d011d9518d5ad2e62c81d9b5ce1` (`docs: publish 0.4.0 as Linux/Windows Core-only release; defer GUI`).

Branch: `hotfix/v0.4.1-encrypted-dilithium-wallet`.

Worktree: `/home/sus/pesok/qbitx-v0.4.1-hotfix`. Unmodified tree used only to reproduce the crash and to write the old wallet files: `/home/sus/pesok/qbitx-v040-unmodified-repro`.

## Defect

`CKeyID` is 160 bits. `AddDilithiumKeyWithDB`, `GetDilithiumKey_Locked` and `GetDilithiumKeys` in `src/wallet/scriptpubkeyman.cpp` constructed `uint256(keyid)`. `base_blob<256>` asserts `vch.size() == WIDTH` (32). A debug build aborts.

Reproduced on the unmodified debug binary. `createwallet` and `walletpassphrase` returned 0. `getnewaddress "" pq` on the unlocked encrypted descriptor wallet dropped the RPC connection. The process died with `Aborted (core dumped)`, wait status 134.

```
qbitx: .../src/uint256.h:63: ... base_blob<256>::base_blob(...): Assertion `vch.size() == WIDTH' failed.
```

Evidence: `evidence/unmodified-crash.log`, `evidence/unmodified-qbitx.stdout`, `evidence/unmodified-crash-debug.log`.

The same conversion was on the decrypt path, so a release build (asserts compiled out) used the first 16 bytes of the key id as the AES IV. `encryptwallet` also skipped `m_map_dilithium_keys`, and descriptor load never read `dilithiumckey`. A locked encrypted wallet could still return a leftover plaintext secret. `UpgradeDescriptorCache` dereferenced the null descriptor on the Dilithium placeholder and crashed inside `EncryptWallet`.

## What changed

| File | Role |
| --- | --- |
| `src/wallet/dilithium_crypter.h` | IV, match check, decrypt with fallback |
| `src/wallet/dilithium_crypter.cpp` | those helpers |
| `src/wallet/CMakeLists.txt` | compile the new file |
| `src/wallet/scriptpubkeyman.h` | encrypt / wipe helpers |
| `src/wallet/scriptpubkeyman.cpp` | encrypt, load, locked reads, null-descriptor guard |
| `src/wallet/wallet.h` | migration hook |
| `src/wallet/wallet.cpp` | `encryptwallet` pre-checks, migration on unlock, no locked fallback |
| `src/wallet/walletdb.cpp` | crypted write, descriptor load order, corrupt records kept |
| `src/wallet/rpc/addresses.cpp` | unlock required for `getnewaddress` / `getrawchangeaddress` |
| `src/wallet/rpc/pqsendto.cpp` | unlock required; legacy map refused while locked |
| `src/wallet/rpc/pqsendfrom.cpp` | same |
| `src/wallet/rpc/pqconsolidatelegacy.cpp` | same |
| `src/wallet/rpc/pqmigratelegacy.cpp` | legacy lookup refused while locked |
| `src/wallet/test/dilithium_encryption_tests.cpp` | unit scenarios |
| `src/wallet/test/dilithium_encryption_main.cpp` | standalone test entry |
| `src/wallet/test/CMakeLists.txt` | lists the unit file |
| `test/functional/wallet_dilithium_encryption.py` | functional scenarios |
| `test/functional/test_runner.py` | registers that test |

Production diff: **533 insertions, 100 deletions**. That count includes the two new crypter files (133 lines) and excludes tests. Tests add about 720 lines.

`src/vendor/pq_wallet` still contains `uint256(keyID)` and was left untouched. That tree is not a CMake target and is not linked into `qbitx`.

No change to Dilithium parameters, signature bytes, the 160-bit key id, address formats, consensus, chain params, mining, P2P, or unrelated RPCs.

## IV and compatibility

`EncryptSecret` / `DecryptSecret` take the first 16 bytes of a `uint256` as the AES-CBC IV.

New ciphertext uses `DilithiumKeyEncryptionIV`: double SHA-256 of the full Dilithium public key, the same construction as `CPubKey::GetHash()`. Every encrypt path and the first decrypt attempt use that value.

`DilithiumLegacyKeyIdIV` is the 20-byte key id copied into a 32-byte value and padded with zeros. Its first 16 bytes are the IV a release build produced before this fix. Decrypt tries it only after the public-key IV fails, and keeps the plaintext only when `DilithiumSecretMatchesPubKey` succeeds (rho prefix plus a real `PQ_Sign` / `PQ_Verify` of `qbitx-dilithium-key-binding-v1`).

Record types stay `dilsk`, `dilpk`, `dilithiumckey`, `dilithiumkeymeta`. No format migration of old ciphertext is required.

## Wallet behaviour

`DescriptorScriptPubKeyMan::Encrypt` encrypts `m_map_dilithium_keys` in the same database transaction as the ECDSA keys. Each secret is checked against its public key, encrypted, and decrypted again before any write. Public keys and metadata stay. Plaintext `dilsk` rows are erased only after the crypted writes succeed. A failed write leaves the plaintext map and returns false.

`GetDilithiumKeys` returns false when the wallet has encryption keys and is locked. It does not hand back a leftover plaintext secret. `HaveDilithiumKey` stays true for a crypted id, so addresses and balances remain visible while locked.

`encryptwallet` returns false, and does not mark the wallet encrypted, when a non-descriptor wallet holds `map_dilithium_priv` or `pq_private_key`, or when a descriptor wallet holds `pq_private_key` or a legacy secret that no descriptor manager owns. Legacy PQ encryption was not added.

Unlock of a wallet that still has plaintext `dilsk` (the v0.4.0 `encryptwallet` result) encrypts those keys in one transaction, then runs `Rewrite()`. That rewrite turns on `secure_delete`, truncates the WAL, runs VACUUM, and discards the rollback journal. If the rewrite does not finish, unlock returns false, the wallet stays locked, and the next load or unlock retries the rewrite. A failed rewrite is not reported as success.

One public key can be stored under several database ids. Load keeps every id. Migration checks that every row is the same key pair, writes the encrypted record, and deletes all of those plaintext rows in the same transaction. If the secrets or public keys disagree, or an existing ciphertext is different, the transaction is aborted: no row is deleted and unlock is not success.

`walletpassphrase` and `walletpassphrasechange` each start from a failed-authentication status. A wrong passphrase on that call is -14. A migration or cleanup failure on that call is -4. A previous call does not decide the next one.

A corrupt crypted row is not deleted. An empty ciphertext is rejected.

## Before and after

| | Unmodified v0.4.0 debug | This hotfix |
| --- | --- | --- |
| Unlocked encrypted `getnewaddress "" pq` | SIGABRT, exit 134 | address returned |
| `encryptwallet` with existing Dilithium keys | ECDSA keys encrypted, `dilsk` left in the database, process then stopped | keys moved to `dilithiumckey`, `dilsk` removed |
| Locked `GetDilithiumKeys` | could return leftover plaintext | returns false |
| Reload of `dilithiumckey` | descriptor load skipped the record | loaded after descriptors |

## Scenarios

| # | Check | Result | Where |
| --- | --- | --- | --- |
| 1–2 | Plain descriptor PQ address | PASS | `wallet_dilithium_encryption.py` |
| 3–4 | Encrypted wallet, unlock, then PQ address | PASS | same |
| 5 | 100 distinct PQ addresses | PASS | same |
| 6 | Explicit `dilithium-legacy` address | PASS | same |
| 7 | `pq-bech32` after activation, script `5214` + 20 bytes | PASS | same |
| 8–9 | Change address after restart, `ismine` | PASS | same |
| 10 | `encryptwallet` | PASS | same |
| 11 | No `dilsk` and no raw secret in `wallet.dat` / `-wal` / `-shm` | PASS | same |
| 12 | Addresses and balance survive encryption | PASS | same |
| 13 | Spend of a UTXO that existed before encryption | PASS | same |
| 14 | Lock, unlock, lock | PASS | same |
| 15 | Passphrase timeout | PASS | same |
| 16 | `walletpassphrasechange`, old passphrase rejected | PASS | same |
| 17 | Unload and load | PASS | same |
| 18 | Daemon restart | PASS | same |
| 19 | Backup, restore, and spend of the restored legacy and native keys | PASS | same |
| 20 | Wallet files written by unmodified v0.4.0 | external check | `evidence/compat-v040-wallet.py`, `evidence/compat-continue.py` |
| 21–22 | Locked wallet sees an incoming payment | PASS | functional test |
| 24 | `pqsendtoaddress` of the change output | PASS | functional test |
| 25 | `sendmany` | PASS | functional test |
| 28 | Second node accepts the mined transaction | PASS | functional test |
| 29 | Locked `getnewaddress` returns -13 | PASS | functional test |
| 30 | Locked `sendtoaddress` returns -13 | PASS | functional test |
| 31 | Wrong passphrase returns -14 | PASS | functional test |
| 32 | Locked `pqsendtoaddress` returns -13 | PASS | functional test |
| 33 | Wrong master key and corrupt ciphertext fail | PASS | `wrong_key_corrupt_ciphertext_and_swapped_pubkey_fail` |
| 34 | Ciphertext with a swapped public key fails | PASS | same unit test |
| 35 | A failed database write is not reported as success; plaintext remains | PASS | `database_write_failure_keeps_plaintext_and_is_not_success` |
| — | 1, 2, and 5 plaintext ids of one key: first unlock deletes all of them, backup has no `dilsk`, spend and restart keep the address and the funds | this run | `wallet_dilithium_encryption.py`, `several_plaintext_keyids_of_one_key_are_deleted_together` |
| — | Conflicting plaintext aliases are kept and unlock is not success | this run | `conflicting_plaintext_aliases_are_kept` |
| — | After a migration error, `walletpassphrasechange` with the wrong old passphrase is a bad passphrase; the correct passphrase still reports the migration error until the database fault is gone | this run | `passphrase_change_does_not_reuse_migration_status` |

Rows 23, 26, and 27 were the same spends as rows 13 and 24. They are not separate checks.

Scenario 20 is an external cross-binary check from an earlier run. It is not part of this regression and is not a new fixture.

Extra unit cases: IV construction, sign/verify round trip, legacy IV decrypt, full descriptor `encryptwallet`, unlock migration, legacy wallet refuses Dilithium secrets, corrupt rows are not deleted, one mismatched key id, and a failed rewrite.

Mining instruction on the debug binary, height 0:

```
createwallet "pqwallet"
getnewaddress "" pq
getaddressbalances
```

PASS. Observed address `27q2AnZMGkfqYPbDFfwrUzXMg8fozvTh9xL` (not `rdil1`). The same three calls on the release binary returned `282tKFY8WGuHd61FrQ5w8edvGmKJ9zb5dUW`.

## Other tests

| Test | Result |
| --- | --- |
| `build-debug/dilithium_wallet_tests` (14 cases) | PASS, no errors, exit 0 |
| `feature_pq_rpc_safety.py --descriptors` | PASS |
| `wallet_pq_send.py --descriptors` | PASS on the rerun after the release compile finished. The first run died in the output-capacity search with `http.client.CannotSendRequest` while the release build was using the CPUs. The node had not aborted. |
| `feature_pool_gbt_p0.py` | PASS |
| `wallet_encryption.py --descriptors` | FAIL before encryption. `getnewaddress` with `address_type=legacy` returns `Only Dilithium address generation is supported (-8)`. That rejection is existing fork policy. |
| `feature_pq_witness_mempool_rpc.py --descriptors` | FAIL in `TestNode.generate`: missing `called_by_framework`, and the framework coinbase address is not a PQ address. |
| `mining_basic.py` | FAIL at the first `generate`: `Coinbase must use PQ address (-5)`. |
| `mining_getblocktemplate_longpoll.py` | FAIL for the same coinbase rule. |

`getblocktemplate` itself ran inside `feature_pool_gbt_p0.py`, which passed. The mining three-liner passed on both builds.

## Commands and binaries

Debug configure and build (already produced the binaries below):

```
cmake -B build-debug -DCMAKE_BUILD_TYPE=Debug -DWITH_BDB=OFF -DWITH_ZMQ=OFF -DBUILD_BITCOIN_TESTS=ON -DENABLE_WALLET=ON
cmake --build build-debug -j8 --target qbitx qbitx-cli
```

The daemon target is `qbitx`. Functional tests use `build-debug/bin/bitcoind` → `../qbitx` and `build-debug/bin/bitcoin-cli` → `../qbitx-cli`. `test/config.ini` in this worktree points `SRCDIR` and `BUILDDIR` at this tree. `BUILD_BITCOIN_TESTS` does not link: this fork has no `bitcoin_node` / `bitcoin_cli` libraries, so `test_bitcoin` is not a usable target. The Dilithium unit binary is `build-debug/dilithium_wallet_tests`, linked from the `qbitx` objects by `evidence/build-unit-tests.sh`.

Release:

```
cmake -B build-release -DCMAKE_BUILD_TYPE=Release -DWITH_BDB=OFF -DWITH_ZMQ=OFF -DBUILD_BITCOIN_TESTS=OFF -DENABLE_WALLET=ON
cmake --build build-release -j4 --target qbitx qbitx-cli
```

Release configure and build finished with exit 0.

| Binary | SHA-256 |
| --- | --- |
| `build-debug/qbitx` | `77a104d7cf168e32c5a284ccf1a1fb9018fb53de07acd9863152c21a6c1dca38` |
| `build-debug/qbitx-cli` | `10b91160139cad73988301028608106eeb6105a14e58f1479a8d3324ef4d505a` |
| `build-release/qbitx` | `327e7ce88796104d75257a6eb5a099c35c1f7691f0ebf86c1f13668e10db963a` |
| `build-release/qbitx-cli` | `de900988872604d8f96c46fbf96da3ddce62c439325de3a7bdd71ed4782cf1ca` |

Paths:

- `/home/sus/pesok/qbitx-v0.4.1-hotfix/build-debug/qbitx`
- `/home/sus/pesok/qbitx-v0.4.1-hotfix/build-debug/qbitx-cli`
- `/home/sus/pesok/qbitx-v0.4.1-hotfix/build-release/qbitx`
- `/home/sus/pesok/qbitx-v0.4.1-hotfix/build-release/qbitx-cli`

Release smoke (`evidence/release-smoke.py`): mining three-liner PASS, and an encrypted descriptor wallet created a `dilithium-legacy` address after unlock. Locked `getnewaddress` returned -13.

## Old wallets

Unencrypted v0.4.0 descriptor wallets open and spend with this binary. Encrypted v0.4.0 wallets that still contain `dilsk` open, show balances while locked, and migrate those keys on the first successful unlock. Ciphertext written with the old release IV still decrypts when the secret matches the stored public key. New writes use the public-key hash.

A non-descriptor wallet that holds a Dilithium secret or `pq_private_key` cannot be encrypted by this binary. `encryptwallet` returns false and leaves it unencrypted. Move those keys into a descriptor wallet before encrypting.

## Residual risks

- `Rewrite()` does not promise that an SSD, a copy-on-write snapshot, or a backup taken before the migration has lost the old bytes.
- `src/vendor/pq_wallet` is not shipped in this binary and still has the 160-to-256 conversion.
- A failure inside `Encrypt()` after the database transaction has started still aborts the transaction and then `assert(false)`, which is the existing Core behaviour for that path. The mock write-failure test covers the path that returns false without that assert.
- `wallet_encryption.py`, `mining_basic.py`, `mining_getblocktemplate_longpoll.py` and `feature_pq_witness_mempool_rpc.py` fail on this fork for the reasons in the table above. Those failures are outside this wallet change.

## Upgrade

1. Stop the node. Back up the wallet directory, including `wallet.dat`, `-wal` and `-shm`.
2. Replace `qbitx` and `qbitx-cli` with the release binaries. Do not copy a debug build to a production host.
3. Start the node with the same datadir, network and config. A chain reindex is not required. Consensus and address formats are unchanged.
4. For each encrypted descriptor wallet, call `walletpassphrase` once. That pass encrypts any Dilithium secret still stored as `dilsk`.
5. Confirm `getnewaddress "" pq` while unlocked, then lock the wallet. Confirm balances and transaction history are unchanged.
6. An exchange that signs from an encrypted wallet must unlock before `pqsendtoaddress` / `sendtoaddress`. A locked wallet returns RPC -13 and does not reveal the secret.
7. Do not point this binary at a live datadir until the operator has finished the backup in step 1. This hotfix was not deployed and was not pushed.

## Status

The duplicate scenario rows and the earlier “scenarios 1–35 passed” claim are removed. On this change, `dilithium_wallet_tests` passed 14 cases, `wallet_dilithium_encryption.py` passed, and `evidence/release-final-smoke.py` printed `SMOKE_OK`. The four upstream scripts that fail do so on existing fork rules (classic addresses disabled, coinbase must be a PQ address, broken `generate()` wrapper).
