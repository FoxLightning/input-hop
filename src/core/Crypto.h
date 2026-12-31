#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <monocypher.h>

using Key256 = std::array<uint8_t, 32>;

// From the secure generator of the system. Every system has its own.
bool RandomBytes(void* out, size_t size);

// 14 characters from a 32-character alphabet = 70 bits of randomness. The slow DeriveMasterKey is what makes brute force expensive.
std::wstring GeneratePairingCode();
// Empty string if the code is not valid.
std::string NormalizePairingCode(const std::wstring& code);
// Slow on purpose and takes 64 MB of memory for that moment. False if the code is empty or there is no memory.
bool DeriveMasterKey(const std::string& normalizedCode, Key256& out);
// Another key made from this one. Different text gives an unrelated key.
Key256 DeriveKey(const Key256& key, std::string_view text);

// ChaCha20-Poly1305 in one direction. Every message changes the key, so the key must be new in every session,
// and a message opens only once and only in its turn.
class CipherStream
{
public:
    static constexpr size_t TagSize = 16;

    CipherStream() = default;
    ~CipherStream() { crypto_wipe(&m_state, sizeof(m_state)); }
    CipherStream(const CipherStream&) = delete;
    CipherStream& operator=(const CipherStream&) = delete;

    void Init(const Key256& key);
    void Seal(const uint8_t* plain, size_t size, uint8_t* outCipherAndTag);
    [[nodiscard]] bool Open(const uint8_t* cipherAndTag, size_t plainSize, uint8_t* outPlain);

private:
    crypto_aead_ctx m_state{};
};
