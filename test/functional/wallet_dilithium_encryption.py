#!/usr/bin/env python3
# Copyright (c) 2026 The Q-BitX Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Encrypted Dilithium wallet lifecycle on regtest.

Scenarios 33-35 (corrupt ciphertext, public/private mismatch, and a failed
database write) have no RPC that can inject those states. They are covered by
dilithium_encryption_tests in the unit-test binary.
"""

import hashlib
import sqlite3
import time
from decimal import Decimal
from pathlib import Path

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)


DILITHIUM_SECRET_BYTES = 4032
PASSPHRASE = "liz-passphrase"
PASSPHRASE_2 = "liz-passphrase-rotated"


def secret_from_value(value):
    if len(value) < 3 or value[0] != 0xFD:
        return b""
    size = int.from_bytes(value[1:3], "little")
    if size != DILITHIUM_SECRET_BYTES or len(value) < 3 + size:
        return b""
    return value[3:3 + size]


def read_main(path):
    uri = f"file:{path}?mode=ro"
    con = sqlite3.connect(uri, uri=True)
    try:
        return con.execute("SELECT key, value FROM main").fetchall()
    finally:
        con.close()


def assert_no_unlinked_sqlite_files(node):
    # SQLite must still own any rollback journal or WAL. An unlinked journal
    # inode is the crash-atomicity failure: the next transaction cannot be
    # rolled back after the process is killed.
    fd_dir = Path(f"/proc/{node.process.pid}/fd")
    if not fd_dir.is_dir():
        return
    for fd in fd_dir.iterdir():
        try:
            target = str(fd.readlink())
        except OSError:
            continue
        if "(deleted)" in target and ("-journal" in target or target.endswith("-wal") or "-wal " in target):
            raise AssertionError("SQLite journal was unlinked while the connection is open: " + target)


def assert_loaded_wallet_is_exclusive(database):
    # A loaded wallet keeps SQLite's exclusive lock. Another connection must
    # not be able to start a write transaction. The locking_mode value is not
    # consulted: it can read EXCLUSIVE while the file lock is absent.
    uri = database.resolve().as_uri() + "?mode=rw"
    con = sqlite3.connect(uri, uri=True, timeout=0)
    try:
        con.execute("BEGIN IMMEDIATE")
    except sqlite3.OperationalError as exc:
        if "locked" not in str(exc).lower():
            raise
    else:
        raise AssertionError("another connection acquired the loaded wallet database: " + str(database))
    finally:
        con.close()


def wallet_files(directory):
    directory = Path(directory)
    names = ("wallet.dat", "wallet.dat-journal", "wallet.dat-wal")
    return [directory / name for name in names if (directory / name).exists()]


def secret_fragment(secret):
    # The first 32 bytes are rho, which is also stored in the public key.
    return secret[32:96]


def assert_no_secret_material(paths, secrets):
    for path in paths:
        blob = path.read_bytes()
        # The node holds an exclusive SQLite lock, so this is a direct read of
        # the open database, journal, and WAL rather than a second connection.
        assert b"\x05dilsk" not in blob
        for secret in secrets:
            assert secret not in blob
            assert secret_fragment(secret) not in blob


def spend_from(wallet, source, dest, amount):
    coin = next(
        entry for entry in wallet.listunspent(1)
        if entry["address"] == source and Decimal(str(entry["amount"])) >= amount + Decimal("0.01")
    )
    result = wallet.send(
        outputs={dest: str(amount)},
        fee_rate=5,
        options={
            "inputs": [{"txid": coin["txid"], "vout": coin["vout"]}],
            "add_inputs": False,
            "change_address": source,
        },
    )
    return result["txid"] if isinstance(result, dict) else result


class DilithiumEncryptionTest(BitcoinTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser, legacy=False)

    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.rpc_timeout = 240
        self.extra_args = [["-keypool=2", "-fallbackfee=0.01"], ["-keypool=2", "-fallbackfee=0.01"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def mine(self, node, nblocks, address):
        # A single-node restart drops the regtest connection. generatetoaddress
        # waits for every node to have a peer before it returns.
        if any(not peer.getpeerinfo() for peer in self.nodes):
            self.connect_nodes(0, 1)
        # LWMA retargets from height 1 and ignores fPowNoRetargeting.
        # Blocks have to be 150 seconds apart or mining stalls.
        tip_time = node.getblockheader(node.getbestblockhash())["time"]
        if getattr(self, "mock_time", 0) < tip_time:
            self.mock_time = tip_time
        for _ in range(nblocks):
            self.mock_time += 150
            for peer in self.nodes:
                peer.setmocktime(self.mock_time)
            self.generatetoaddress(node, 1, address)

    def run_test(self):
        node = self.nodes[0]
        other = self.nodes[1]

        # The published mining instruction, before any blocks, so "pq" is legacy.
        node.createwallet("pqwallet")
        mining = node.get_wallet_rpc("pqwallet")
        mining_address = mining.getnewaddress("", "pq")
        mining_balances = mining.getaddressbalances()
        assert mining_address and not mining_address.startswith("rdil1")
        assert "by_address" in mining_balances
        self.log.info("PASS mining-instruction %s", mining_address)

        # 1-2. Unencrypted descriptor wallet and a PQ address.
        node.createwallet(wallet_name="plain", descriptors=True)
        plain = node.get_wallet_rpc("plain")
        plain_address = plain.getnewaddress("", "pq")
        info = plain.getaddressinfo(plain_address)
        assert_equal(info["ismine"], True)
        assert not plain_address.startswith("rdil1")
        script_hex = info["scriptPubKey"]["hex"] if isinstance(info["scriptPubKey"], dict) else info["scriptPubKey"]
        assert len(script_hex) > 40
        self.log.info("PASS 1-2 plain descriptor PQ address")

        # 6. Explicit legacy PQ address.
        legacy = plain.getnewaddress("", "dilithium-legacy")
        assert not legacy.startswith("rdil1")
        self.log.info("PASS 6 legacy PQ address")

        # 3-4. Wallet created with a passphrase, then a PQ address after unlock.
        node.createwallet(wallet_name="withpass", descriptors=True, passphrase=PASSPHRASE)
        locked = node.get_wallet_rpc("withpass")
        assert_raises_rpc_error(-13, "passphrase", locked.getnewaddress, "", "pq")
        assert node.getblockcount() >= 0
        locked.walletpassphrase(PASSPHRASE, 60)
        unlocked_address = locked.getnewaddress("", "pq")
        assert not unlocked_address.startswith("rdil1")
        self.log.info("PASS 3-4 encrypted wallet PQ address after unlock")

        # 5. One hundred distinct PQ addresses.
        node.createwallet(wallet_name="many", descriptors=True)
        many = node.get_wallet_rpc("many")
        batch = [many.getnewaddress("", "dilithium-legacy") for _ in range(100)]
        assert_equal(len(set(batch)), 100)
        self.log.info("PASS 5 100 unique PQ addresses")

        # 29, 31. Locked generation is an RPC error and the process stays up.
        # Wrong passphrase is rejected.
        locked.walletlock()
        assert_raises_rpc_error(-13, "passphrase", locked.getnewaddress, "", "pq")
        assert node.getblockcount() >= 0
        assert_raises_rpc_error(-14, "passphrase", locked.walletpassphrase, "not-the-passphrase", 30)
        self.log.info("PASS 29 locked getnewaddress and 31 wrong passphrase")

        # Fund a wallet that already owns several Dilithium keys, then encrypt it.
        node.createwallet(wallet_name="liz", descriptors=True)
        liz = node.get_wallet_rpc("liz")
        deposits = [liz.getnewaddress("", "dilithium-legacy") for _ in range(3)]
        self.mine(node, 110, deposits[0])
        self.sync_all()
        before = liz.getaddressbalances(1)
        funded = next(row for row in before["by_address"] if row["address"] == deposits[0])
        assert Decimal(funded["confirmed"]) > 0

        backup_parent = Path(node.datadir_path) / "pre-encrypt"
        liz.backupwallet(str(backup_parent))
        pre_rows = read_main(backup_parent / "liz" / "wallet.dat")
        secrets = []
        for key, value in pre_rows:
            if b"dilsk" in key:
                secret = secret_from_value(value)
                assert len(secret) == DILITHIUM_SECRET_BYTES
                secrets.append(secret)
        assert len(secrets) >= 3

        # 10. encryptwallet of an existing wallet with Dilithium keys.
        liz.encryptwallet(PASSPHRASE)
        assert_no_unlinked_sqlite_files(node)
        assert_loaded_wallet_is_exclusive(Path(node.wallets_path) / "liz" / "wallet.dat")
        assert_equal(liz.getwalletinfo()["unlocked_until"], 0)
        self.log.info("PASS 10 encryptwallet")

        # 12. Previously created addresses are still ours, including while locked.
        for address in deposits:
            assert_equal(liz.getaddressinfo(address)["ismine"], True)
        after_lock = liz.getaddressbalances(1)
        funded_after = next(row for row in after_lock["by_address"] if row["address"] == deposits[0])
        assert_equal(Decimal(funded_after["confirmed"]), Decimal(funded["confirmed"]))
        self.log.info("PASS 12 addresses and balance survive encryption")

        # 11. No plaintext dilsk records, and the secret bytes are gone from the
        # rewritten database while the node still has the wallet open.
        live_dir = Path(node.wallets_path) / "liz"
        assert_no_secret_material(wallet_files(live_dir), secrets)
        liz.unloadwallet()
        rows = read_main(live_dir / "wallet.dat")
        assert not any(b"dilsk" in key for key, _value in rows)
        assert any(b"dilpk" in key for key, _value in rows)
        assert any(b"dilithiumckey" in key for key, _value in rows)
        blobs = [(live_dir / name).read_bytes() for name in ("wallet.dat", "wallet.dat-wal", "wallet.dat-shm") if (live_dir / name).exists()]
        for secret in secrets:
            for blob in blobs:
                assert secret not in blob
        node.loadwallet("liz")
        liz = node.get_wallet_rpc("liz")
        self.log.info("PASS 11 no plaintext Dilithium secrets after encryption")

        # 14. lock, unlock, lock.
        assert_raises_rpc_error(-13, "passphrase", liz.getnewaddress, "", "pq")
        liz.walletpassphrase(PASSPHRASE, 60)
        cycled = liz.getnewaddress("", "dilithium-legacy")
        liz.walletlock()
        assert_raises_rpc_error(-13, "passphrase", liz.getnewaddress, "", "pq")
        self.log.info("PASS 14 lock unlock lock")

        # 15. Relock after the timeout. The relock thread uses real time.
        liz.walletpassphrase(PASSPHRASE, 1)
        time.sleep(2)
        assert_raises_rpc_error(-13, "passphrase", liz.getnewaddress, "", "pq")
        self.log.info("PASS 15 passphrase timeout")

        # 16. Passphrase change.
        liz.walletpassphrase(PASSPHRASE, 60)
        liz.walletpassphrasechange(PASSPHRASE, PASSPHRASE_2)
        liz.walletlock()
        assert_raises_rpc_error(-14, "passphrase", liz.walletpassphrase, PASSPHRASE, 30)
        liz.walletpassphrase(PASSPHRASE_2, 60)
        self.log.info("PASS 16 passphrase change")

        # 13 and 26. Spend the UTXO that existed before encryptwallet.
        # A successful Dilithium signature is the proof the decrypted key matches.
        liz.walletpassphrase(PASSPHRASE_2, 120)
        recipient = liz.getnewaddress("", "dilithium-legacy")
        sent = liz.sendtoaddress(recipient, 1, "", "", False, True, None, "unset", False, 5)
        self.mine(node, 1, deposits[0])
        self.sync_all()
        assert liz.gettransaction(sent)["confirmations"] > 0
        self.log.info("PASS 13 sendtoaddress spends the pre-encrypt UTXO %s", sent)

        # 27. Spend the PQ change from that send.
        decoded = node.decoderawtransaction(liz.gettransaction(sent)["hex"])
        change_address = None
        for output in decoded["vout"]:
            script = output["scriptPubKey"]
            address = script.get("address") if isinstance(script, dict) else None
            if address and address != recipient and Decimal(str(output["value"])) > 0:
                change_address = address
                break
        if change_address is None:
            for coin in liz.listunspent(1):
                if coin["address"] != recipient and Decimal(str(coin["amount"])) > 1:
                    change_address = coin["address"]
                    break
        assert change_address is not None
        self.mine(node, 1, deposits[0])
        change_recipient = liz.getnewaddress("", "dilithium-legacy")
        change_tx = liz.pqsendtoaddress(change_address, change_recipient, 1, "normal")
        change_txid = change_tx["txids"][0]
        self.log.info("PASS 24 pqsendtoaddress change spend %s", change_txid)

        # 25. sendmany from the remaining funds.
        many_a = liz.getnewaddress("", "dilithium-legacy")
        many_b = liz.getnewaddress("", "dilithium-legacy")
        many_tx = liz.sendmany("", {many_a: Decimal("0.2"), many_b: Decimal("0.3")}, 1, "", [], False, None, "unset", 5)
        self.log.info("PASS 25 sendmany %s", many_tx)

        # 28. The peer accepts the transactions and a mined block confirms one.
        # Inventory trickle is scheduled from wall clock, and mining runs on a
        # 2011 mock clock, so a mempool inv never becomes due. A mined block
        # is relayed immediately and is the check that matters.
        self.mine(node, 1, deposits[0])
        self.sync_blocks()
        block = other.getblock(other.getbestblockhash())
        assert change_txid in block["tx"]
        self.log.info("PASS 28 confirmed on the second node")

        # 21-22. A locked encrypted wallet detects a new payment.
        node.createwallet(wallet_name="payer", descriptors=True)
        payer = node.get_wallet_rpc("payer")
        payer_address = payer.getnewaddress("", "dilithium-legacy")
        liz.sendtoaddress(payer_address, Decimal("2"), "", "", False, True, None, "unset", False, 5)
        self.mine(node, 1, deposits[0])
        liz.walletlock()
        locked_deposit = deposits[2]
        pay_txid = payer.sendtoaddress(locked_deposit, Decimal("0.5"), "", "", False, True, None, "unset", False, 5)
        self.mine(node, 1, deposits[0])
        self.sync_all()
        assert_equal(liz.getwalletinfo()["unlocked_until"], 0)
        seen = liz.getaddressbalances(0)
        paid = next(row for row in seen["by_address"] if row["address"] == locked_deposit)
        assert Decimal(paid["total"]) > 0
        self.log.info("PASS 21-22 locked wallet received %s", pay_txid)

        # 30, 32. Locked signing and locked pqsendtoaddress fail; the node stays up.
        assert_raises_rpc_error(-13, "passphrase", liz.sendtoaddress, recipient, Decimal("0.1"))
        assert_raises_rpc_error(-13, "passphrase", liz.pqsendtoaddress, deposits[0], recipient, Decimal("0.1"))
        assert node.getblockcount() > 0
        self.log.info("PASS 30 locked send and 32 locked pqsend")

        # 17. Unload and load.
        liz.unloadwallet()
        node.loadwallet("liz")
        liz = node.get_wallet_rpc("liz")
        assert_equal(liz.getaddressinfo(deposits[0])["ismine"], True)
        liz.walletpassphrase(PASSPHRASE_2, 60)
        reloaded = liz.getnewaddress("", "dilithium-legacy")
        assert not reloaded.startswith("rdil1")
        self.log.info("PASS 17 unload and load")

        # 18. Full daemon restart.
        self.restart_node(0)
        node = self.nodes[0]
        node.loadwallet("liz")
        liz = node.get_wallet_rpc("liz")
        assert_equal(liz.getaddressinfo(cycled)["ismine"], True)
        liz.walletpassphrase(PASSPHRASE_2, 60)
        self.log.info("PASS 18 restart")

        # 8-9. Change address and scriptPubKey after restart.
        change = liz.getrawchangeaddress()
        change_info = liz.getaddressinfo(change)
        assert_equal(change_info["ismine"], True)
        change_hex = change_info["scriptPubKey"]["hex"] if isinstance(change_info["scriptPubKey"], dict) else change_info["scriptPubKey"]
        assert len(change_hex) > 40
        self.log.info("PASS 8-9 change address %s", change)

        # 7. Native witness address once activation height is reached.
        if node.getblockcount() < 10:
            self.mine(node, 10 - node.getblockcount(), deposits[0])
        native = liz.getnewaddress("", "pq-bech32")
        assert native.startswith("rdil1")
        native_info = liz.getaddressinfo(native)
        assert_equal(native_info["ismine"], True)
        native_hex = native_info["scriptPubKey"]["hex"] if isinstance(native_info["scriptPubKey"], dict) else native_info["scriptPubKey"]
        # OP_2 is 0x52, then a 20-byte push.
        assert native_hex.startswith("5214")
        assert len(native_hex) == 44
        self.log.info("PASS 7 native PQ witness address")

        # 19. Backup and restore, then spend the restored legacy and native keys.
        liz.sendtoaddress(native, Decimal("1"), "", "", False, True, None, "unset", False, 5)
        self.mine(node, 1, deposits[0])
        restore_parent = Path(node.datadir_path) / "restore-src"
        backed = liz.backupwallet(str(restore_parent))
        backup_files = []
        backup_root = Path(backed["backup_path"])
        if backup_root.is_dir():
            backup_files = [path for path in backup_root.rglob("wallet.dat*") if path.is_file() and not path.name.endswith("-shm")]
        else:
            backup_files = [backup_root]
        assert backup_files
        assert_no_secret_material(backup_files, secrets)
        liz.unloadwallet()
        node.restorewallet("lizrestored", backed["backup_path"])
        restored = node.get_wallet_rpc("lizrestored")
        assert_equal(restored.getaddressinfo(deposits[0])["ismine"], True)
        assert_equal(restored.getaddressinfo(native)["ismine"], True)
        restored.walletpassphrase(PASSPHRASE_2, 120)
        restored_address = restored.getnewaddress("", "pq")
        assert restored_address
        legacy_spend = spend_from(restored, deposits[0], restored.getnewaddress("", "dilithium-legacy"), Decimal("1"))
        native_spend = spend_from(restored, native, restored.getnewaddress("", "pq-bech32"), Decimal("0.5"))
        self.mine(node, 1, deposits[0])
        self.sync_all()
        assert restored.gettransaction(legacy_spend)["confirmations"] > 0
        assert restored.gettransaction(native_spend)["confirmations"] > 0
        self.log.info("PASS 19 backup, restore, and spend of restored legacy and native keys %s %s", legacy_spend, native_spend)

        self.check_plaintext_aliases(node, restored)
        self.check_wal_scrub(self.nodes[0])

        # 20 is the cross-binary check: a wallet written by unmodified v0.4.0
        # is opened by this binary. That needs both builds and is run outside
        # this process. Migration of a v0.4.0-style plaintext dilsk inside an
        # already encrypted wallet is wallet/test/dilithium_encryption_tests.
        self.log.info("PASS functional scenarios executable from this binary")

    def check_plaintext_aliases(self, node, funder):
        # One computed key id with 1, 2, and 5 stored plaintext ids.
        prepared = []
        for count in (1, 2, 5):
            name = f"alias{count}"
            node.createwallet(name)
            wallet = node.get_wallet_rpc(name)
            address = wallet.getnewaddress("", "dilithium-legacy")
            funder.sendtoaddress(address, Decimal("1"), "", "", False, True, None, "unset", False, 5)
            self.mine(node, 1, address)
            wallet.unloadwallet()
            wallet_path = Path(node.wallets_path) / name / "wallet.dat"
            aliases = []
            for salt in range(1, count + 1):
                aliases.extend(self.alias_rows(wallet_path, salt)["rows"])
            secrets = self.alias_rows(wallet_path, 1)["secrets"]
            node.loadwallet(name)
            wallet = node.get_wallet_rpc(name)
            wallet.encryptwallet(f"{name}-pass")
            assert_no_unlinked_sqlite_files(node)
            assert_loaded_wallet_is_exclusive(wallet_path)
            wallet.unloadwallet()
            self.insert_rows(wallet_path, {"rows": aliases})
            node.loadwallet(name)
            wallet = node.get_wallet_rpc(name)
            assert_equal(wallet.getaddressinfo(address)["ismine"], True)
            balance_before = wallet.getbalance()
            wallet.walletpassphrase(f"{name}-pass", 120)
            assert_no_secret_material(wallet_files(wallet_path.parent), secrets)
            backup_parent = Path(node.datadir_path) / f"{name}-backup"
            backed = wallet.backupwallet(str(backup_parent))
            backup_files = [path for path in Path(backed["backup_path"]).rglob("wallet.dat*") if path.is_file() and not path.name.endswith("-shm")]
            assert backup_files
            assert_no_secret_material(backup_files, secrets)
            for backup_dat in backup_files:
                if backup_dat.name == "wallet.dat":
                    assert not any(b"dilsk" in key for key, _value in read_main(backup_dat))
            spent = spend_from(wallet, address, funder.getnewaddress("", "dilithium-legacy"), Decimal("0.2"))
            self.mine(node, 1, address)
            assert wallet.gettransaction(spent)["confirmations"] > 0
            assert wallet.getbalance() < balance_before
            wallet.walletlock()
            wallet.walletpassphrase(f"{name}-pass", 60)
            assert_no_secret_material(wallet_files(wallet_path.parent), secrets)
            wallet.unloadwallet()
            assert not any(b"dilsk" in key for key, _value in read_main(wallet_path))
            prepared.append((name, address, secrets, wallet_path))
            self.log.info("PASS %s plaintext aliases removed on the first unlock", count)

        self.restart_node(0)
        node = self.nodes[0]
        for name, address, secrets, wallet_path in prepared:
            node.loadwallet(name)
            wallet = node.get_wallet_rpc(name)
            assert_equal(wallet.getaddressinfo(address)["ismine"], True)
            assert wallet.getbalance() > 0
            assert_no_secret_material(wallet_files(wallet_path.parent), secrets)
            wallet.walletpassphrase(f"{name}-pass", 60)
            assert_equal(wallet.getaddressinfo(address)["ismine"], True)
            assert b"\x05dilsk" not in wallet_path.read_bytes()
        self.log.info("PASS plaintext aliases stay gone after restart")

    def check_wal_scrub(self, node):
        node.createwallet("walprobe")
        probe = node.get_wallet_rpc("walprobe")
        probe.getnewaddress("", "dilithium-legacy")
        probe.unloadwallet()
        wallet_path = Path(node.wallets_path) / "walprobe" / "wallet.dat"
        secrets = []
        for key, value in read_main(wallet_path):
            if b"dilsk" in key:
                secret = secret_from_value(value)
                assert len(secret) == DILITHIUM_SECRET_BYTES
                secrets.append(secret)
        assert secrets
        con = sqlite3.connect(wallet_path)
        mode = con.execute("PRAGMA journal_mode=WAL").fetchone()[0]
        con.commit()
        con.close()
        assert mode.lower() == "wal"
        node.loadwallet("walprobe")
        probe = node.get_wallet_rpc("walprobe")
        probe.encryptwallet("wal-pass")
        assert_no_unlinked_sqlite_files(node)
        assert_loaded_wallet_is_exclusive(wallet_path)
        assert_no_secret_material(wallet_files(wallet_path.parent), secrets)
        backup_parent = Path(node.datadir_path) / "wal-backup"
        backed = probe.backupwallet(str(backup_parent))
        backup_root = Path(backed["backup_path"])
        backup_files = [path for path in backup_root.rglob("wallet.dat*") if path.is_file() and not path.name.endswith("-shm")]
        assert backup_files
        assert_no_secret_material(backup_files, secrets)
        probe.unloadwallet()
        assert not any(b"dilsk" in key for key, _value in read_main(wallet_path))
        self.restart_node(0)
        node = self.nodes[0]
        node.loadwallet("walprobe")
        wallet_path = Path(node.wallets_path) / "walprobe" / "wallet.dat"
        assert_no_secret_material(wallet_files(wallet_path.parent), secrets)
        self.log.info("PASS live database, WAL, and backup contain no plaintext Dilithium key material")

    def alias_rows(self, path, salt):
        rows = read_main(path)
        secrets = []
        flipped = []
        for key, value in rows:
            if not any(token in key for token in (b"dilsk", b"dilpk", b"dilithiumkeymeta")):
                continue
            typ, off = read_compact(key, 0)
            keyid = key[off:off + 20]
            assert len(keyid) == 20
            new_id = bytearray(keyid)
            new_id[0] ^= salt
            new_id[1] ^= 0x5A + salt
            assert bytes(new_id) != keyid
            new_key = key[:off] + bytes(new_id)
            new_value = value
            if typ == b"dilsk":
                secret = secret_from_value(value)
                assert len(secret) == DILITHIUM_SECRET_BYTES
                assert value[-32:] == hashlib.sha256(hashlib.sha256(keyid + secret).digest()).digest()
                new_hash = hashlib.sha256(hashlib.sha256(bytes(new_id) + secret).digest()).digest()
                new_value = value[:-32] + new_hash
                secrets.append(secret)
            flipped.append((new_key, new_value))
        assert secrets
        return {"rows": flipped, "secrets": secrets}

    def insert_rows(self, path, snapshot):
        con = sqlite3.connect(path)
        try:
            con.executemany("INSERT INTO main(key, value) VALUES (?, ?)", snapshot["rows"])
            con.commit()
        finally:
            con.close()


def read_compact(buf, off):
    n = buf[off]
    off += 1
    if n < 253:
        length = n
    elif n == 253:
        length = int.from_bytes(buf[off:off + 2], "little")
        off += 2
    elif n == 254:
        length = int.from_bytes(buf[off:off + 4], "little")
        off += 4
    else:
        length = int.from_bytes(buf[off:off + 8], "little")
        off += 8
    return buf[off:off + length], off + length


if __name__ == "__main__":
    DilithiumEncryptionTest(__file__).main()
