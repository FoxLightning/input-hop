#include "Crypto.h"

#include <cstring>
#include <memory>
#include <new>

#include "System.h"

namespace
{
constexpr char CodeAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
constexpr size_t CodeLength = 14;
// Work and memory needed to check one code in a brute-force attack. Raise the protocol version after a change.
constexpr uint32_t KeyBlocks = 64 * 1024; // 1 KB each.
constexpr uint32_t KeyPasses = 3;
constexpr std::string_view KeySalt = "InputHop/3 master";

const uint8_t* Bytes(std::string_view text) { return reinterpret_cast<const uint8_t*>(text.data()); }
}

std::wstring GeneratePairingCode()
{
    uint8_t raw[CodeLength];
    if (!RandomBytes(raw, sizeof(raw))) return {};

    std::wstring code;
    for (size_t i = 0; i < CodeLength; ++i)
    {
        if (i && i % 4 == 0) code += L'-';
        code += static_cast<wchar_t>(CodeAlphabet[raw[i] & 31]);
    }
    return code;
}

std::string NormalizePairingCode(const std::wstring& code)
{
    std::string out;
    for (wchar_t c : code)
    {
        if (c == L'-' || c == L' ' || c == L'\t' || c == L'\r' || c == L'\n') continue;
        if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
        if (c <= 0 || c > 127 || !std::strchr(CodeAlphabet, static_cast<char>(c))) return {};
        out += static_cast<char>(c);
    }
    return out.size() == CodeLength ? out : std::string();
}

bool DeriveMasterKey(const std::string& normalizedCode, Key256& out)
{
    if (normalizedCode.empty()) return false;
    struct Block
    {
        uint64_t words[128];
    };
    const std::unique_ptr<Block[]> work(new (std::nothrow) Block[KeyBlocks]);
    if (!work) return false;
    const crypto_argon2_config config{
        .algorithm = CRYPTO_ARGON2_ID, .nb_blocks = KeyBlocks, .nb_passes = KeyPasses, .nb_lanes = 1};
    const crypto_argon2_inputs inputs{.pass = Bytes(normalizedCode),
                                      .salt = Bytes(KeySalt),
                                      .pass_size = static_cast<uint32_t>(normalizedCode.size()),
                                      .salt_size = static_cast<uint32_t>(KeySalt.size())};
    crypto_argon2(out.data(), static_cast<uint32_t>(out.size()), work.get(), config, inputs, crypto_argon2_no_extras);
    return true;
}

Key256 DeriveKey(const Key256& key, std::string_view text)
{
    Key256 out;
    crypto_blake2b_keyed(out.data(), out.size(), key.data(), key.size(), Bytes(text), text.size());
    return out;
}

Key256 Hash::Finish()
{
    Key256 out;
    crypto_blake2b_final(&m_state, out.data());
    return out;
}

void CipherStream::Init(const Key256& key)
{
    // The nonce may be constant because no key is ever used twice.
    static constexpr uint8_t Nonce[12]{};
    crypto_aead_init_ietf(&m_state, key.data(), Nonce);
}

void CipherStream::Seal(const uint8_t* plain, size_t size, uint8_t* out)
{
    crypto_aead_write(&m_state, out, out + size, nullptr, 0, plain, size);
}

bool CipherStream::Open(const uint8_t* cipherAndTag, size_t plainSize, uint8_t* outPlain)
{
    return crypto_aead_read(&m_state, outPlain, cipherAndTag + plainSize, nullptr, 0, cipherAndTag, plainSize) == 0;
}
