// Copyright (c) 2026 The Q-BitX Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <addresstype.h>
#include <chainparams.h>
#include <crypto/dilithium.h>
#include <hash.h>
#include <crypto/dilithium_key.h>
#include <key.h>
#include <key_io.h>
#include <outputtype.h>
#include <support/cleanse.h>
#include <util/chaintype.h>
#include <util/check.h>
#include <streams.h>
#include <wallet/crypter.h>
#include <wallet/db.h>
#include <wallet/dilithium_crypter.h>
#include <wallet/sqlite.h>
#include <wallet/test/util.h>
#include <wallet/wallet.h>
#include <wallet/walletdb.h>

#include <sqlite3.h>
#include <util/fs.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace wallet {

class DilithiumEncryptionTest
{
public:
    static bool Unlock(CWallet& wallet, const CKeyingMaterial& master)
    {
        return wallet.Unlock(master);
    }
};

namespace {

struct GeneratedKey {
    std::vector<unsigned char> pub;
    std::vector<unsigned char> priv;
    CKeyID id;
};

GeneratedKey Generate()
{
    GeneratedKey out;
    BOOST_REQUIRE(PQ_GenerateKeypair(out.pub, out.priv));
    CDilithiumPubKey pubkey{out.pub};
    BOOST_REQUIRE(pubkey.IsValid());
    out.id = CKeyID{pubkey.GetID()};
    return out;
}

CKeyingMaterial Master(unsigned char fill)
{
    return CKeyingMaterial(WALLET_CRYPTO_KEY_SIZE, fill);
}

bool BlobContains(const SerializeData& blob, const std::vector<unsigned char>& needle)
{
    if (needle.empty() || blob.size() < needle.size()) return false;
    for (size_t i = 0; i + needle.size() <= blob.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (std::to_integer<unsigned char>(blob[i + j]) != needle[j]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool RecordsContain(const MockableData& records, const std::vector<unsigned char>& needle)
{
    for (const auto& [key, value] : records) {
        if (BlobContains(key, needle) || BlobContains(value, needle)) return true;
    }
    return false;
}

bool RecordsContainText(const MockableData& records, const std::string& text)
{
    return RecordsContain(records, std::vector<unsigned char>(text.begin(), text.end()));
}

std::unique_ptr<WalletDatabase> MakeMockDB()
{
    return std::make_unique<MockableDatabase>();
}

MockableDatabase& MockDB(CWallet& wallet)
{
    return dynamic_cast<MockableDatabase&>(wallet.GetDatabase());
}

CKeyID KeyIdFromDestination(const CTxDestination& dest)
{
    const auto* hash = std::get_if<DilithiumPKHash>(&dest);
    BOOST_REQUIRE(hash != nullptr);
    CKeyID keyid;
    BOOST_REQUIRE(static_cast<size_t>(std::distance(hash->begin(), hash->end())) == keyid.size());
    std::copy(hash->begin(), hash->end(), keyid.begin());
    return keyid;
}

DescriptorScriptPubKeyMan& DilithiumManager(CWallet& wallet)
{
    LOCK(wallet.cs_wallet);
    auto* manager = dynamic_cast<DescriptorScriptPubKeyMan*>(
        wallet.GetScriptPubKeyMan(OutputType::DILITHIUM_LEGACY, /*internal=*/false));
    BOOST_REQUIRE(manager != nullptr);
    return *manager;
}

} // namespace

struct DilithiumWalletFixture {
    DilithiumWalletFixture()
    {
        ECC_Start();
        SelectParams(ChainType::REGTEST);
    }
    ~DilithiumWalletFixture()
    {
        ECC_Stop();
    }
};

BOOST_FIXTURE_TEST_SUITE(dilithium_encryption_tests, DilithiumWalletFixture)

BOOST_AUTO_TEST_CASE(iv_is_pubkey_hash_and_legacy_iv_is_padded_keyid)
{
    const GeneratedKey key{Generate()};
    const uint256 iv{DilithiumKeyEncryptionIV(key.pub)};
    uint256 expected;
    CHash256().Write(key.pub).Finalize(expected);
    BOOST_CHECK(iv == expected);
    BOOST_CHECK_EQUAL(iv.size(), 32U);

    const uint256 legacy{DilithiumLegacyKeyIdIV(key.id)};
    BOOST_CHECK(std::equal(key.id.begin(), key.id.end(), legacy.begin()));
    BOOST_CHECK(std::all_of(legacy.begin() + key.id.size(), legacy.end(), [](unsigned char b) { return b == 0; }));
    // The first 16 bytes are the AES IV. They stay inside the 20-byte key id.
    BOOST_CHECK(std::equal(key.id.begin(), key.id.begin() + WALLET_CRYPTO_IV_SIZE, legacy.begin()));
    BOOST_CHECK(iv != legacy);
}

BOOST_AUTO_TEST_CASE(encrypt_decrypt_roundtrip_signs)
{
    const GeneratedKey key{Generate()};
    const CKeyingMaterial master{Master(0x11)};
    std::vector<unsigned char> ciphertext;
    CKeyingMaterial plain(key.priv.begin(), key.priv.end());
    BOOST_REQUIRE(EncryptSecret(master, plain, DilithiumKeyEncryptionIV(key.pub), ciphertext));
    BOOST_CHECK(ciphertext != key.priv);

    std::vector<unsigned char> recovered;
    BOOST_REQUIRE(DecryptDilithiumSecret(master, ciphertext, key.pub, key.id, recovered));
    BOOST_CHECK(recovered == key.priv);

    static constexpr unsigned char message_bytes[] = "qbitx-dilithium-wallet-test";
    const std::vector<unsigned char> message(message_bytes, message_bytes + sizeof(message_bytes) - 1);
    std::vector<unsigned char> signature;
    BOOST_REQUIRE(PQ_Sign(signature, message, recovered));
    BOOST_CHECK(PQ_Verify(signature, message, key.pub));
    memory_cleanse(recovered.data(), recovered.size());
}

BOOST_AUTO_TEST_CASE(legacy_release_iv_still_decrypts)
{
    // Release builds before this fix used the leading bytes of the CKeyID as
    // the IV, because the width assert was compiled out. That ciphertext must
    // still open, and only when the secret matches the stored public key.
    const GeneratedKey key{Generate()};
    const CKeyingMaterial master{Master(0x22)};
    std::vector<unsigned char> ciphertext;
    CKeyingMaterial plain(key.priv.begin(), key.priv.end());
    BOOST_REQUIRE(EncryptSecret(master, plain, DilithiumLegacyKeyIdIV(key.id), ciphertext));

    std::vector<unsigned char> recovered;
    BOOST_REQUIRE(DecryptDilithiumSecret(master, ciphertext, key.pub, key.id, recovered));
    BOOST_CHECK(recovered == key.priv);
    memory_cleanse(recovered.data(), recovered.size());
}

BOOST_AUTO_TEST_CASE(wrong_key_corrupt_ciphertext_and_swapped_pubkey_fail)
{
    const GeneratedKey key{Generate()};
    const GeneratedKey other{Generate()};
    const CKeyingMaterial master{Master(0x33)};
    std::vector<unsigned char> ciphertext;
    CKeyingMaterial plain(key.priv.begin(), key.priv.end());
    BOOST_REQUIRE(EncryptSecret(master, plain, DilithiumKeyEncryptionIV(key.pub), ciphertext));

    std::vector<unsigned char> recovered;
    BOOST_CHECK(!DecryptDilithiumSecret(Master(0x34), ciphertext, key.pub, key.id, recovered));
    BOOST_CHECK(recovered.empty());

    std::vector<unsigned char> corrupt = ciphertext;
    corrupt[0] ^= 0x01;
    BOOST_CHECK(!DecryptDilithiumSecret(master, corrupt, key.pub, key.id, recovered));
    BOOST_CHECK(recovered.empty());

    BOOST_CHECK(!DilithiumSecretMatchesPubKey(key.priv, other.pub));
    BOOST_CHECK(!DecryptDilithiumSecret(master, ciphertext, other.pub, other.id, recovered));
    BOOST_CHECK(recovered.empty());

    std::vector<unsigned char> flipped = key.priv;
    flipped[100] ^= 0x80;
    BOOST_CHECK(!DilithiumSecretMatchesPubKey(flipped, key.pub));
}

BOOST_AUTO_TEST_CASE(descriptor_wallet_encrypts_existing_dilithium_keys)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, "deposit"))};
    const CKeyID keyid{KeyIdFromDestination(dest)};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};

    std::vector<unsigned char> priv;
    std::vector<unsigned char> pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));
    BOOST_CHECK(DilithiumSecretMatchesPubKey(priv, pub));
    BOOST_CHECK(manager.HaveDilithiumKey(keyid));
    const std::vector<unsigned char> secret_before_encrypt = priv;

    BOOST_REQUIRE(wallet.EncryptWallet(SecureString("passphrase")));
    BOOST_CHECK(wallet.IsCrypted());
    BOOST_CHECK(wallet.IsLocked());
    BOOST_CHECK(!manager.GetDilithiumKeys(keyid, priv, pub));
    BOOST_CHECK(manager.HaveDilithiumKey(keyid));
    BOOST_CHECK(!RecordsContain(MockDB(wallet).m_records, secret_before_encrypt));
    BOOST_CHECK(!RecordsContainText(MockDB(wallet).m_records, "dilsk"));
    BOOST_CHECK(RecordsContainText(MockDB(wallet).m_records, "dilpk"));
    BOOST_CHECK(RecordsContainText(MockDB(wallet).m_records, "dilithiumckey"));

    BOOST_CHECK(!wallet.Unlock(SecureString("wrong")));
    BOOST_REQUIRE(wallet.Unlock(SecureString("passphrase")));
    BOOST_CHECK(!wallet.IsLocked());
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));
    BOOST_CHECK(DilithiumSecretMatchesPubKey(priv, pub));
    static constexpr unsigned char message_bytes[] = "spend-after-encrypt";
    const std::vector<unsigned char> message(message_bytes, message_bytes + sizeof(message_bytes) - 1);
    std::vector<unsigned char> signature;
    BOOST_REQUIRE(PQ_Sign(signature, message, priv));
    BOOST_CHECK(PQ_Verify(signature, message, pub));
    memory_cleanse(priv.data(), priv.size());

    BOOST_CHECK(wallet.Lock());
    BOOST_CHECK(!manager.GetDilithiumKeys(keyid, priv, pub));
    BOOST_CHECK(manager.HaveDilithiumKey(keyid));
}

BOOST_AUTO_TEST_CASE(unlock_migrates_plaintext_keys_left_by_old_encryptwallet)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, ""))};
    const CKeyID keyid{KeyIdFromDestination(dest)};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
    std::vector<unsigned char> priv;
    std::vector<unsigned char> pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));

    // v0.4.0 encryptwallet stored a master key and left dilsk plaintext.
    wallet.mapMasterKeys[1] = CMasterKey{};
    wallet.nMasterKeyMaxID = 1;
    const CKeyingMaterial master{Master(0x5a)};
    BOOST_REQUIRE(DilithiumEncryptionTest::Unlock(wallet, master));
    BOOST_CHECK(!wallet.IsLocked());
    {
        LOCK(manager.cs_desc_man);
        BOOST_CHECK(!manager.HasPlaintextDilithiumKeys());
    }
    BOOST_CHECK(!RecordsContainText(MockDB(wallet).m_records, "dilsk"));
    BOOST_CHECK(!RecordsContain(MockDB(wallet).m_records, priv));

    std::vector<unsigned char> recovered;
    std::vector<unsigned char> recovered_pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, recovered, recovered_pub));
    BOOST_CHECK(recovered == priv);
    BOOST_CHECK(DilithiumSecretMatchesPubKey(recovered, recovered_pub));
    memory_cleanse(priv.data(), priv.size());
    memory_cleanse(recovered.data(), recovered.size());

    BOOST_CHECK(wallet.Lock());
    BOOST_CHECK(!manager.GetDilithiumKeys(keyid, recovered, recovered_pub));
    BOOST_CHECK(manager.HaveDilithiumKey(keyid));
}

BOOST_AUTO_TEST_CASE(database_write_failure_keeps_plaintext_and_is_not_success)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, ""))};
    const CKeyID keyid{KeyIdFromDestination(dest)};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
    std::vector<unsigned char> priv;
    std::vector<unsigned char> pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));

    MockDB(wallet).m_pass = false;
    {
        LOCK(manager.cs_desc_man);
        WalletBatch batch(wallet.GetDatabase());
        BOOST_CHECK(!manager.EncryptPlaintextDilithiumKeys(Master(0x44), batch, /*wipe_plaintext=*/true));
        BOOST_CHECK(manager.HasPlaintextDilithiumKeys());
    }
    MockDB(wallet).m_pass = true;
    std::vector<unsigned char> still_priv;
    std::vector<unsigned char> still_pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, still_priv, still_pub));
    BOOST_CHECK(still_priv == priv);
    memory_cleanse(priv.data(), priv.size());
    memory_cleanse(still_priv.data(), still_priv.size());

    // encryptwallet itself must fail closed when the database refuses the transaction.
    MockDB(wallet).m_pass = false;
    BOOST_CHECK(!wallet.EncryptWallet(SecureString("passphrase")));
    BOOST_CHECK(!wallet.IsCrypted());
    MockDB(wallet).m_pass = true;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, still_priv, still_pub));
    memory_cleanse(still_priv.data(), still_priv.size());
}

BOOST_AUTO_TEST_CASE(legacy_wallet_encrypt_refuses_dilithium_secrets)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    const GeneratedKey key{Generate()};
    {
        LOCK(wallet.cs_wallet);
        wallet.map_dilithium_priv[key.id] = key.priv;
        wallet.map_dilithium_pub[key.id] = key.pub;
    }
    BOOST_CHECK(!wallet.EncryptWallet(SecureString("passphrase")));
    BOOST_CHECK(!wallet.IsCrypted());
    {
        LOCK(wallet.cs_wallet);
        BOOST_CHECK(wallet.map_dilithium_priv.count(key.id) == 1);
        BOOST_CHECK(wallet.map_dilithium_priv[key.id] == key.priv);
    }
}

BOOST_AUTO_TEST_CASE(corrupt_and_mismatched_records_are_not_destroyed)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, ""))};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
    const GeneratedKey key{Generate()};

    BOOST_CHECK(!manager.LoadCryptedDilithiumKey(key.id, key.pub, {}));
    BOOST_CHECK(!manager.HaveDilithiumKey(key.id));

    std::vector<unsigned char> garbage(16, 0xab);
    CKeyID wrong;
    wrong.begin()[0] = 0x01;
    BOOST_CHECK(manager.LoadCryptedDilithiumKey(wrong, key.pub, garbage));
    BOOST_CHECK(manager.HaveDilithiumKey(key.id));
    BOOST_CHECK(!manager.HaveDilithiumKey(wrong));

    // The original destination key is still available. Loading a bad record
    // did not remove it.
    BOOST_CHECK(manager.HaveDilithiumKey(KeyIdFromDestination(dest)));
}

SerializeData RecordKey(const std::string& type, const CKeyID& id)
{
    DataStream ss{};
    ss << type;
    ss << id;
    return SerializeData{ss.begin(), ss.end()};
}

BOOST_AUTO_TEST_CASE(mismatched_keyid_plaintext_record_is_deleted)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, "kept"))};
    const std::string address_before{EncodeDestination(dest)};
    const CKeyID keyid{KeyIdFromDestination(dest)};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
    std::vector<unsigned char> priv;
    std::vector<unsigned char> pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));

    CKeyID wrong = keyid;
    wrong.begin()[0] ^= 0xff;
    auto& records = MockDB(wallet).m_records;
    const SerializeData stored_key{RecordKey(DBKeys::DILITHIUM_KEY, keyid)};
    const auto it = records.find(stored_key);
    BOOST_REQUIRE(it != records.end());
    const SerializeData original = it->second;
    DataStream value{std::span<const std::byte>{original.data(), original.size()}};
    std::pair<std::vector<unsigned char>, uint256> stored;
    value >> stored;
    std::vector<unsigned char> material(wrong.begin(), wrong.end());
    material.insert(material.end(), stored.first.begin(), stored.first.end());
    stored.second = Hash(material);
    DataStream rewritten;
    rewritten << stored;
    records.erase(it);
    const SerializeData wrong_key{RecordKey(DBKeys::DILITHIUM_KEY, wrong)};
    records.emplace(wrong_key, SerializeData{rewritten.begin(), rewritten.end()});
    BOOST_REQUIRE(manager.LoadDilithiumKeyFromDB(wrong, priv, pub));

    // A different ciphertext under the computed id must not be overwritten,
    // and the original plaintext row must stay until that conflict is gone.
    {
        LOCK(wallet.cs_wallet);
        WalletBatch batch(wallet.GetDatabase());
        BOOST_REQUIRE(batch.WriteCryptedDilithiumKeyByID(keyid, std::vector<unsigned char>(64, 0xab), CKeyMetadata(GetTime())));
    }
    BOOST_REQUIRE(records.count(wrong_key) == 1);
    wallet.mapMasterKeys[1] = CMasterKey{};
    wallet.nMasterKeyMaxID = 1;
    const CKeyingMaterial master{Master(0x61)};
    BOOST_CHECK(!DilithiumEncryptionTest::Unlock(wallet, master));
    BOOST_CHECK(wallet.IsLocked());
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::MIGRATION_FAILED);
    BOOST_CHECK(records.count(wrong_key) == 1);
    {
        LOCK(manager.cs_desc_man);
        BOOST_CHECK(manager.HasPlaintextDilithiumKeys());
    }

    records.erase(RecordKey(DBKeys::DILITHIUM_CRYPTED_KEY, keyid));
    BOOST_REQUIRE(DilithiumEncryptionTest::Unlock(wallet, master));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::OK);
    BOOST_CHECK(records.count(wrong_key) == 0);
    BOOST_CHECK(!RecordsContainText(records, "dilsk"));
    BOOST_CHECK(RecordsContainText(records, "dilithiumckey"));
    BOOST_CHECK(!RecordsContain(records, priv));
    BOOST_CHECK_EQUAL(EncodeDestination(dest), address_before);
    BOOST_CHECK(manager.HaveDilithiumKey(keyid));
    BOOST_CHECK(!manager.HaveDilithiumKey(wrong));
    std::vector<unsigned char> recovered;
    std::vector<unsigned char> recovered_pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, recovered, recovered_pub));
    BOOST_CHECK(recovered == priv);

    BOOST_CHECK(wallet.Lock());
    BOOST_REQUIRE(DilithiumEncryptionTest::Unlock(wallet, master));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::OK);
    BOOST_CHECK(!RecordsContainText(records, "dilsk"));
    BOOST_CHECK_EQUAL(EncodeDestination(dest), address_before);
    memory_cleanse(priv.data(), priv.size());
    memory_cleanse(recovered.data(), recovered.size());
}

SerializeData SecretRecord(const SerializeData& original_value, const CKeyID& record_id, const std::vector<unsigned char>& priv)
{
    DataStream in{std::span<const std::byte>{original_value.data(), original_value.size()}};
    std::pair<std::vector<unsigned char>, uint256> stored;
    in >> stored;
    stored.first = priv;
    std::vector<unsigned char> material(record_id.begin(), record_id.end());
    material.insert(material.end(), priv.begin(), priv.end());
    stored.second = Hash(material);
    DataStream out;
    out << stored;
    return SerializeData{out.begin(), out.end()};
}

CKeyID AliasId(const CKeyID& keyid, unsigned char salt)
{
    CKeyID alias = keyid;
    alias.begin()[0] ^= salt;
    alias.begin()[1] ^= static_cast<unsigned char>(0x5a + salt);
    return alias;
}

BOOST_AUTO_TEST_CASE(several_plaintext_keyids_of_one_key_are_deleted_together)
{
    for (const int alias_count : {2, 5}) {
        CWallet wallet(nullptr, "", MakeMockDB());
        {
            LOCK(wallet.cs_wallet);
            wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        }
        const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, "aliases"))};
        const std::string address_before{EncodeDestination(dest)};
        const CKeyID keyid{KeyIdFromDestination(dest)};
        DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
        std::vector<unsigned char> priv;
        std::vector<unsigned char> pub;
        BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));

        auto& records = MockDB(wallet).m_records;
        const SerializeData stored_key{RecordKey(DBKeys::DILITHIUM_KEY, keyid)};
        const auto it = records.find(stored_key);
        BOOST_REQUIRE(it != records.end());
        const SerializeData original = it->second;
        records.erase(it);

        std::vector<SerializeData> alias_keys;
        for (int i = 0; i < alias_count; ++i) {
            const CKeyID alias{AliasId(keyid, static_cast<unsigned char>(i + 1))};
            BOOST_REQUIRE(alias != keyid);
            const SerializeData alias_key{RecordKey(DBKeys::DILITHIUM_KEY, alias)};
            records.emplace(alias_key, SecretRecord(original, alias, priv));
            BOOST_REQUIRE(manager.LoadDilithiumKeyFromDB(alias, priv, pub));
            alias_keys.push_back(alias_key);
        }

        wallet.mapMasterKeys[1] = CMasterKey{};
        wallet.nMasterKeyMaxID = 1;
        const CKeyingMaterial master{Master(0x63)};
        BOOST_REQUIRE(DilithiumEncryptionTest::Unlock(wallet, master));
        BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::OK);
        for (const SerializeData& alias_key : alias_keys) {
            BOOST_CHECK(records.count(alias_key) == 0);
        }
        BOOST_CHECK(!RecordsContainText(records, "dilsk"));
        BOOST_CHECK(!RecordsContain(records, priv));
        BOOST_CHECK_EQUAL(EncodeDestination(dest), address_before);
        BOOST_CHECK(manager.HaveDilithiumKey(keyid));
        std::vector<unsigned char> recovered;
        std::vector<unsigned char> recovered_pub;
        BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, recovered, recovered_pub));
        BOOST_CHECK(recovered == priv);
        BOOST_CHECK(wallet.Lock());
        BOOST_REQUIRE(DilithiumEncryptionTest::Unlock(wallet, master));
        BOOST_CHECK(!RecordsContainText(records, "dilsk"));
        BOOST_CHECK_EQUAL(EncodeDestination(dest), address_before);
        memory_cleanse(priv.data(), priv.size());
        memory_cleanse(recovered.data(), recovered.size());
    }
}

BOOST_AUTO_TEST_CASE(conflicting_plaintext_aliases_are_kept)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, "conflict"))};
    const std::string address_before{EncodeDestination(dest)};
    const CKeyID keyid{KeyIdFromDestination(dest)};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
    std::vector<unsigned char> priv;
    std::vector<unsigned char> pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));

    auto& records = MockDB(wallet).m_records;
    const auto it = records.find(RecordKey(DBKeys::DILITHIUM_KEY, keyid));
    BOOST_REQUIRE(it != records.end());
    const SerializeData original = it->second;
    records.erase(it);

    const CKeyID first{AliasId(keyid, 1)};
    const CKeyID second{AliasId(keyid, 2)};
    std::vector<unsigned char> other = priv;
    other[80] ^= 0x5a;
    records.emplace(RecordKey(DBKeys::DILITHIUM_KEY, first), SecretRecord(original, first, priv));
    records.emplace(RecordKey(DBKeys::DILITHIUM_KEY, second), SecretRecord(original, second, other));
    BOOST_REQUIRE(manager.LoadDilithiumKeyFromDB(first, priv, pub));
    BOOST_REQUIRE(manager.LoadDilithiumKeyFromDB(second, other, pub));

    wallet.mapMasterKeys[1] = CMasterKey{};
    wallet.nMasterKeyMaxID = 1;
    BOOST_CHECK(!DilithiumEncryptionTest::Unlock(wallet, Master(0x64)));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::MIGRATION_FAILED);
    BOOST_CHECK(wallet.IsLocked());
    BOOST_CHECK(records.count(RecordKey(DBKeys::DILITHIUM_KEY, first)) == 1);
    BOOST_CHECK(records.count(RecordKey(DBKeys::DILITHIUM_KEY, second)) == 1);
    BOOST_CHECK(!RecordsContainText(records, "dilithiumckey"));
    BOOST_CHECK_EQUAL(EncodeDestination(dest), address_before);
    BOOST_CHECK(manager.HaveDilithiumKey(keyid));
    BOOST_CHECK(!DilithiumEncryptionTest::Unlock(wallet, Master(0x64)));
    BOOST_CHECK(records.count(RecordKey(DBKeys::DILITHIUM_KEY, first)) == 1);
    BOOST_CHECK(records.count(RecordKey(DBKeys::DILITHIUM_KEY, second)) == 1);
    memory_cleanse(priv.data(), priv.size());
    memory_cleanse(other.data(), other.size());
}

BOOST_AUTO_TEST_CASE(passphrase_change_does_not_reuse_migration_status)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    BOOST_REQUIRE(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, ""));
    CMasterKey stored;
    stored.vchSalt.assign(WALLET_CRYPTO_SALT_SIZE, 0x11);
    stored.nDeriveIterations = 1;
    stored.nDerivationMethod = 0;
    CCrypter crypter;
    const SecureString correct{"correct-pass"};
    const CKeyingMaterial master{Master(0x65)};
    BOOST_REQUIRE(crypter.SetKeyFromPassphrase(correct, stored.vchSalt, stored.nDeriveIterations, stored.nDerivationMethod));
    BOOST_REQUIRE(crypter.Encrypt(master, stored.vchCryptedKey));
    wallet.mapMasterKeys[1] = stored;
    wallet.nMasterKeyMaxID = 1;

    MockDB(wallet).m_rewrite_pass = false;
    BOOST_CHECK(!wallet.Unlock(correct));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::MIGRATION_FAILED);
    BOOST_CHECK(wallet.IsLocked());

    BOOST_CHECK(!wallet.ChangeWalletPassphrase(SecureString("wrong-pass"), SecureString("next-pass")));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::BAD_PASSPHRASE);

    BOOST_CHECK(!wallet.ChangeWalletPassphrase(correct, SecureString("next-pass")));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::MIGRATION_FAILED);
    BOOST_CHECK(wallet.IsLocked());

    MockDB(wallet).m_rewrite_pass = true;
    BOOST_REQUIRE(wallet.Unlock(correct));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::OK);

    const SecureString rotated{"rotated-pass"};
    BOOST_REQUIRE(wallet.ChangeWalletPassphrase(correct, rotated));
    BOOST_CHECK(!wallet.Unlock(correct));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::BAD_PASSPHRASE);
    BOOST_REQUIRE(wallet.Unlock(rotated));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::OK);
}

BOOST_AUTO_TEST_CASE(scrub_failure_is_not_success_and_retries)
{
    CWallet wallet(nullptr, "", MakeMockDB());
    {
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    }
    const CTxDestination dest{*Assert(wallet.GetNewDestination(OutputType::DILITHIUM_LEGACY, ""))};
    const CKeyID keyid{KeyIdFromDestination(dest)};
    DescriptorScriptPubKeyMan& manager{DilithiumManager(wallet)};
    std::vector<unsigned char> priv;
    std::vector<unsigned char> pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, priv, pub));

    wallet.mapMasterKeys[1] = CMasterKey{};
    wallet.nMasterKeyMaxID = 1;
    MockDB(wallet).m_rewrite_pass = false;
    const CKeyingMaterial master{Master(0x62)};
    BOOST_CHECK(!DilithiumEncryptionTest::Unlock(wallet, master));
    BOOST_CHECK(wallet.IsLocked());
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::MIGRATION_FAILED);
    BOOST_CHECK(!RecordsContainText(MockDB(wallet).m_records, "dilsk"));
    BOOST_CHECK(!RecordsContain(MockDB(wallet).m_records, priv));
    BOOST_CHECK(RecordsContainText(MockDB(wallet).m_records, "dilscrub"));
    {
        LOCK(manager.cs_desc_man);
        BOOST_CHECK(!manager.HasPlaintextDilithiumKeys());
    }

    MockDB(wallet).m_rewrite_pass = true;
    BOOST_REQUIRE(DilithiumEncryptionTest::Unlock(wallet, master));
    BOOST_CHECK(wallet.GetUnlockStatus() == WalletUnlockStatus::OK);
    BOOST_CHECK(!wallet.IsLocked());
    BOOST_CHECK(!RecordsContainText(MockDB(wallet).m_records, "dilscrub"));
    BOOST_CHECK(!RecordsContainText(MockDB(wallet).m_records, "dilsk"));
    std::vector<unsigned char> recovered;
    std::vector<unsigned char> recovered_pub;
    BOOST_REQUIRE(manager.GetDilithiumKeys(keyid, recovered, recovered_pub));
    BOOST_CHECK(recovered == priv);
    memory_cleanse(priv.data(), priv.size());
    memory_cleanse(recovered.data(), recovered.size());
}

int OtherImmediate(const fs::path& file)
{
    sqlite3* probe{nullptr};
    const std::string path{PathToString(file)};
    const int opened = sqlite3_open_v2(path.c_str(), &probe, SQLITE_OPEN_READWRITE, nullptr);
    if (opened != SQLITE_OK) {
        sqlite3_close(probe);
        return opened & 0xff;
    }
    sqlite3_busy_timeout(probe, 0);
    const int rc = sqlite3_exec(probe, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    sqlite3_exec(probe, "ROLLBACK", nullptr, nullptr, nullptr);
    sqlite3_close(probe);
    return rc & 0xff;
}

std::string ReadScalar(sqlite3* db, const char* sql)
{
    std::string value;
    sqlite3_exec(db, sql, [](void* out, int columns, char** values, char**) -> int {
        if (columns > 0 && values && values[0]) *static_cast<std::string*>(out) = values[0];
        return 0;
    }, &value, nullptr);
    return value;
}

std::uintmax_t JournalBytes(const fs::path& file)
{
    std::error_code ec;
    const fs::path journal{PathToString(file) + "-journal"};
    if (!fs::exists(journal, ec) || ec) return 0;
    return fs::file_size(journal, ec);
}

void PlantDeletedBlob(sqlite3* db)
{
    const int rc = sqlite3_exec(db,
                                "CREATE TABLE qbx_plant(v BLOB);"
                                "INSERT INTO qbx_plant VALUES(zeroblob(4000000));"
                                "DELETE FROM qbx_plant;"
                                "DROP TABLE qbx_plant;",
                                nullptr, nullptr, nullptr);
    BOOST_REQUIRE_EQUAL(rc, SQLITE_OK);
}

class FaultSQLiteDatabase : public SQLiteDatabase
{
public:
    using SQLiteDatabase::SQLiteDatabase;
    std::string fail_sql;
    int fail_code{SQLITE_NOMEM};
    int fail_remaining{0};
    fs::path database_file;
    bool other_blocked_during_failure{false};
    bool saw_failure{false};

    int ExecSql(const char* sql) override
    {
        if (fail_remaining > 0 && sql && fail_sql == sql) {
            --fail_remaining;
            saw_failure = true;
            other_blocked_during_failure = OtherImmediate(database_file) == SQLITE_BUSY;
            return fail_code;
        }
        return SQLiteDatabase::ExecSql(sql);
    }
};

class LostLockDatabase : public SQLiteDatabase
{
public:
    using SQLiteDatabase::SQLiteDatabase;
    fs::path database_file;
    bool other_blocked_during_failure{false};
    int exclusive_failures{0};

    bool HoldsExclusiveLock() const override { return false; }

    int ExecSql(const char* sql) override
    {
        if (sql && std::string(sql).find("EXCLUSIVE") != std::string::npos) {
            ++exclusive_failures;
            other_blocked_during_failure = OtherImmediate(database_file) == SQLITE_BUSY;
            return exclusive_failures == 1 ? SQLITE_IOERR : SQLITE_BUSY;
        }
        return SQLiteDatabase::ExecSql(sql);
    }
};

class PauseSQLiteDatabase : public SQLiteDatabase
{
public:
    using SQLiteDatabase::SQLiteDatabase;
    std::atomic<bool> inside{false};
    std::atomic<bool> release{false};

    int ExecSql(const char* sql) override
    {
        if (sql && std::string(sql) == "BEGIN IMMEDIATE") {
            inside = true;
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        return SQLiteDatabase::ExecSql(sql);
    }
};

fs::path FreshWalletDirectory(const std::string& name)
{
    const fs::path dir = fs::temp_directory_path() / "qbx-lock-invariant" / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

void ExpectRewriteFailureKeepsOwnership(const char* sql, int code, const std::string& name)
{
    const fs::path dir{FreshWalletDirectory(name)};
    const fs::path file{dir / "wallet.dat"};
    DatabaseOptions options;
    {
        FaultSQLiteDatabase db(dir, file, options);
        db.database_file = file;
        db.fail_sql = sql;
        db.fail_code = code;
        db.fail_remaining = 1;
        PlantDeletedBlob(db.m_db);
        BOOST_CHECK(!db.Rewrite());
        BOOST_CHECK(db.saw_failure);
        BOOST_CHECK(db.other_blocked_during_failure);
        BOOST_CHECK(db.m_db != nullptr);
        BOOST_CHECK(db.HoldsExclusiveLock());
        BOOST_CHECK_EQUAL(OtherImmediate(file), SQLITE_BUSY);
        const std::string marker{ReadScalar(db.m_db, "SELECT count(*) FROM sqlite_master WHERE name='qbx_journal_truncate'")};
        BOOST_CHECK_EQUAL(marker, "0");
        db.fail_remaining = 0;
        BOOST_CHECK(db.Rewrite());
        BOOST_CHECK(db.HoldsExclusiveLock());
        BOOST_CHECK_EQUAL(JournalBytes(file), 0);
        BOOST_CHECK_EQUAL(OtherImmediate(file), SQLITE_BUSY);
    }
    fs::remove_all(dir);
}

BOOST_AUTO_TEST_CASE(rewrite_truncates_journal_without_releasing_exclusive_lock)
{
    const fs::path dir{FreshWalletDirectory("success")};
    const fs::path file{dir / "wallet.dat"};
    DatabaseOptions options;
    {
        SQLiteDatabase db(dir, file, options);
        PlantDeletedBlob(db.m_db);
        const std::string journal_mode{ReadScalar(db.m_db, "PRAGMA journal_mode")};
        const std::string synchronous{ReadScalar(db.m_db, "PRAGMA synchronous")};
        BOOST_CHECK(journal_mode != "off" && journal_mode != "memory");
        BOOST_CHECK(synchronous != "0");
        BOOST_CHECK(db.Rewrite());
        BOOST_CHECK(db.HoldsExclusiveLock());
        BOOST_CHECK_EQUAL(ReadScalar(db.m_db, "PRAGMA locking_mode"), "exclusive");
        BOOST_CHECK_EQUAL(ReadScalar(db.m_db, "PRAGMA journal_mode"), journal_mode);
        BOOST_CHECK_EQUAL(ReadScalar(db.m_db, "PRAGMA synchronous"), synchronous);
        BOOST_CHECK_EQUAL(ReadScalar(db.m_db, "PRAGMA journal_size_limit"), "-1");
        BOOST_CHECK_EQUAL(JournalBytes(file), 0);
        BOOST_CHECK_EQUAL(ReadScalar(db.m_db, "SELECT count(*) FROM sqlite_master WHERE name='qbx_journal_truncate'"), "0");
        BOOST_CHECK_EQUAL(OtherImmediate(file), SQLITE_BUSY);
        sqlite3_exec(db.m_db, "BEGIN", nullptr, nullptr, nullptr);
        BOOST_CHECK(!db.Rewrite());
        BOOST_CHECK(db.HoldsExclusiveLock());
        BOOST_CHECK_EQUAL(OtherImmediate(file), SQLITE_BUSY);
        sqlite3_exec(db.m_db, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    fs::remove_all(dir);
}

BOOST_AUTO_TEST_CASE(rewrite_nomem_busy_and_ioerr_keep_the_exclusive_lock)
{
    ExpectRewriteFailureKeepsOwnership("COMMIT", SQLITE_NOMEM, "nomem-commit");
    ExpectRewriteFailureKeepsOwnership("COMMIT", SQLITE_BUSY, "busy-commit");
    ExpectRewriteFailureKeepsOwnership("COMMIT", SQLITE_IOERR, "ioerr-commit");
    ExpectRewriteFailureKeepsOwnership("BEGIN IMMEDIATE", SQLITE_NOMEM, "nomem-begin");
    ExpectRewriteFailureKeepsOwnership("PRAGMA journal_size_limit = 0", SQLITE_IOERR, "ioerr-limit");
    ExpectRewriteFailureKeepsOwnership("VACUUM", SQLITE_BUSY, "busy-vacuum");
}

BOOST_AUTO_TEST_CASE(rewrite_closes_database_when_exclusive_lock_cannot_be_restored)
{
    const fs::path dir{FreshWalletDirectory("abandon")};
    const fs::path file{dir / "wallet.dat"};
    DatabaseOptions options;
    {
        LostLockDatabase db(dir, file, options);
        db.database_file = file;
        PlantDeletedBlob(db.m_db);
        BOOST_CHECK(!db.Rewrite());
        BOOST_CHECK(db.other_blocked_during_failure);
        BOOST_CHECK(db.exclusive_failures >= 2);
        BOOST_CHECK(db.m_db == nullptr);
        BOOST_CHECK(!db.IsOpen());
        BOOST_CHECK(!db.HoldsExclusiveLock());
        const auto batch = db.MakeBatch();
        BOOST_CHECK(batch);
        BOOST_CHECK(!batch->TxnBegin());
        BOOST_CHECK(!db.Backup(PathToString(dir / "backup.dat")));
        BOOST_CHECK_EQUAL(OtherImmediate(file), SQLITE_OK);
    }
    fs::remove_all(dir);
}

BOOST_AUTO_TEST_CASE(rewrite_blocks_another_connection_during_the_successful_transaction)
{
    const fs::path dir{FreshWalletDirectory("concurrent")};
    const fs::path file{dir / "wallet.dat"};
    DatabaseOptions options;
    {
        PauseSQLiteDatabase db(dir, file, options);
        PlantDeletedBlob(db.m_db);
        bool rewrite_ok{false};
        std::thread worker([&] { rewrite_ok = db.Rewrite(); });
        for (int i = 0; i < 1000 && !db.inside.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        BOOST_REQUIRE(db.inside.load());
        const int during = OtherImmediate(file);
        db.release = true;
        worker.join();
        BOOST_CHECK(rewrite_ok);
        BOOST_CHECK_EQUAL(during, SQLITE_BUSY);
        BOOST_CHECK(db.HoldsExclusiveLock());
        BOOST_CHECK_EQUAL(OtherImmediate(file), SQLITE_BUSY);
        BOOST_CHECK_EQUAL(JournalBytes(file), 0);
    }
    fs::remove_all(dir);
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet
