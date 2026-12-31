#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

using Key256 = std::array<uint8_t, 32>;

bool RandomBytes(void* out, size_t size);
bool HmacSha256(const void* key, size_t keySize, const void* data, size_t dataSize, Key256& out);

// 14 characters from a 32-character alphabet = 70 bits of randomness. The slow DeriveMasterKey is what makes brute force expensive.
std::wstring GeneratePairingCode();
// Empty string if the code is not valid.
std::string NormalizePairingCode(const std::wstring& code);
// Slow on purpose, a fraction of a second.
bool DeriveMasterKey(const std::string& normalizedCode, Key256& out);

// AES-256-GCM in one direction. The nonce is a counter, so the key must be new in every session.
class CipherStream
{
public:
    static constexpr size_t TagSize = 16;

    CipherStream() = default;
    ~CipherStream();
    CipherStream(const CipherStream&) = delete;
    CipherStream& operator=(const CipherStream&) = delete;

    bool Init(const Key256& key);
    bool Seal(const uint8_t* plain, size_t size, uint8_t* outCipherAndTag);
    bool Open(const uint8_t* cipherAndTag, size_t plainSize, uint8_t* outPlain);

private:
    void* m_alg = nullptr;
    void* m_key = nullptr;
    uint64_t m_counter = 0;
};
