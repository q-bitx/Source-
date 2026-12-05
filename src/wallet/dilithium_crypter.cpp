// Copyright (c) 2026 The Q-BitX Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <wallet/dilithium_crypter.h>

#include <crypto/dilithium.h>
#include <hash.h>
#include <support/cleanse.h>

#include <algorithm>
#include <array>
#include <cstring>

namespace wallet {

uint256 DilithiumKeyEncryptionIV(std::span<const unsigned char> pubkey)
{
    uint256 result;
    CHash256().Write(pubkey).Finalize(result);
    return result;
}

uint256 DilithiumLegacyKeyIdIV(const CKeyID& keyid)
{
    // Zero-fill first so the unused tail is deterministic. EncryptSecret
    // reads only the first 16 bytes, which are the leading bytes of the
    // 20-byte key id.
    std::array<unsigned char, uint256::size()> padded{};
    static_assert(CKeyID::size() <= padded.size());
    std::copy(keyid.begin(), keyid.end(), padded.begin());
    return uint256{std::span<const unsigned char>{padded.data(), padded.size()}};
}

bool DilithiumSecretMatchesPubKey(std::span<const unsigned char> secret, std::span<const unsigned char> pubkey)
{
    if (secret.size() != DILITHIUM_SECRETKEYBYTES || pubkey.size() != DILITHIUM_PUBLICKEYBYTES) {
        return false;
    }
    // pack_sk and pack_pk both store rho in the first 32 bytes.
    constexpr size_t RHO_BYTES = 32;
    if (!std::equal(secret.begin(), secret.begin() + RHO_BYTES, pubkey.begin())) {
        return false;
    }

    std::vector<unsigned char> secret_copy(secret.begin(), secret.end());
    std::vector<unsigned char> pubkey_copy(pubkey.begin(), pubkey.end());
    static constexpr unsigned char kMessage[] = "qbitx-dilithium-key-binding-v1";
    const std::vector<unsigned char> message(kMessage, kMessage + sizeof(kMessage) - 1);
    std::vector<unsigned char> signature;
    const bool signed_ok = PQ_Sign(signature, message, secret_copy);
    const bool verified = signed_ok && PQ_Verify(signature, message, pubkey_copy);
    memory_cleanse(secret_copy.data(), secret_copy.size());
    return verified;
}

bool DecryptDilithiumSecret(const CKeyingMaterial& master_key,
                            std::span<const unsigned char> ciphertext,
                            std::span<const unsigned char> pubkey,
                            const CKeyID& keyid,
                            std::vector<unsigned char>& secret_out)
{
    secret_out.clear();
    const uint256 ivs[] = {
        DilithiumKeyEncryptionIV(pubkey),
        DilithiumLegacyKeyIdIV(keyid),
    };
    for (const uint256& iv : ivs) {
        CKeyingMaterial plain;
        if (!DecryptSecret(master_key, ciphertext, iv, plain)) {
            continue;
        }
        if (DilithiumSecretMatchesPubKey(plain, pubkey)) {
            secret_out.assign(plain.begin(), plain.end());
            return true;
        }
        memory_cleanse(plain.data(), plain.size());
    }
    return false;
}

} // namespace wallet
