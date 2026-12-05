// Copyright (c) 2026 The Q-BitX Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_WALLET_DILITHIUM_CRYPTER_H
#define BITCOIN_WALLET_DILITHIUM_CRYPTER_H

#include <pubkey.h>
#include <span.h>
#include <uint256.h>
#include <wallet/crypter.h>

#include <vector>

namespace wallet {

/** AES-CBC IV material for a Dilithium secret.
 *
 * EncryptSecret() and DecryptSecret() use the first WALLET_CRYPTO_IV_SIZE
 * bytes of a uint256. CPubKey::GetHash() is the double-SHA256 of the full
 * public key, so Dilithium uses the same construction over the full public
 * key. The 160-bit CKeyID is not an input: constructing uint256 from it
 * asserts, because base_blob requires WIDTH bytes.
 *
 * Records written by release builds before this fix (asserts compiled out)
 * used the first 16 bytes of the CKeyID as the IV. DecryptDilithiumSecret()
 * still accepts that IV after the public-key hash fails, and only after the
 * decrypted secret matches the stored public key. New writes always use the
 * public-key hash. The on-disk record types are unchanged.
 */
uint256 DilithiumKeyEncryptionIV(std::span<const unsigned char> pubkey);

/** Deterministic 32-byte encoding of a 160-bit CKeyID. The first 16 bytes
 *  match the IV accidentally used when uint256(CKeyID) did not abort. */
uint256 DilithiumLegacyKeyIdIV(const CKeyID& keyid);

/** True when secret is a Dilithium private key for pubkey.
 *  Checks the packed rho prefix and a real signature verification. */
bool DilithiumSecretMatchesPubKey(std::span<const unsigned char> secret, std::span<const unsigned char> pubkey);

/** Decrypt a Dilithium secret. Tries the public-key IV, then the legacy
 *  key-id IV. Accepts a result only when it matches pubkey. */
bool DecryptDilithiumSecret(const CKeyingMaterial& master_key,
                            std::span<const unsigned char> ciphertext,
                            std::span<const unsigned char> pubkey,
                            const CKeyID& keyid,
                            std::vector<unsigned char>& secret_out);

} // namespace wallet

#endif // BITCOIN_WALLET_DILITHIUM_CRYPTER_H
