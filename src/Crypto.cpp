#include "Crypto.h"

#include <windows.h>
#include <bcrypt.h>
#include <cstring>

namespace
{
constexpr char CodeAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
constexpr size_t CodeLength = 14;
// Work needed to check one code in a brute-force attack. Change it on both computers at once.
constexpr ULONGLONG KeyIterations = 1'000'000;

BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO MakeAuthInfo(uint8_t (&nonce)[12], uint8_t* tag, uint64_t counter)
{
    std::memset(nonce, 0, sizeof(nonce));
    std::memcpy(nonce + 4, &counter, sizeof(counter));

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof(nonce);
    info.pbTag = tag;
    info.cbTag = CipherStream::TagSize;
    return info;
}
}

bool RandomBytes(void* out, size_t size)
{
    return BCRYPT_SUCCESS(
        BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

bool HmacSha256(const void* key, size_t keySize, const void* data, size_t dataSize, Key256& out)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    const bool ok =
        BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG))
        && BCRYPT_SUCCESS(
            BCryptCreateHash(alg, &hash, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(key)), static_cast<ULONG>(keySize), 0))
        && BCRYPT_SUCCESS(BCryptHashData(hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(dataSize), 0))
        && BCRYPT_SUCCESS(BCryptFinishHash(hash, out.data(), static_cast<ULONG>(out.size()), 0));
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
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
    static constexpr char Salt[] = "InputHop/2 master";
    if (normalizedCode.empty()) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    const bool ok =
        BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG))
        && BCRYPT_SUCCESS(BCryptDeriveKeyPBKDF2(alg, reinterpret_cast<PUCHAR>(const_cast<char*>(normalizedCode.data())),
                                                static_cast<ULONG>(normalizedCode.size()),
                                                reinterpret_cast<PUCHAR>(const_cast<char*>(Salt)), sizeof(Salt) - 1,
                                                KeyIterations, out.data(), static_cast<ULONG>(out.size()), 0));
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

CipherStream::~CipherStream()
{
    if (m_key) BCryptDestroyKey(m_key);
    if (m_alg) BCryptCloseAlgorithmProvider(m_alg, 0);
}

bool CipherStream::Init(const Key256& key)
{
    return BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&m_alg, BCRYPT_AES_ALGORITHM, nullptr, 0))
        && BCRYPT_SUCCESS(BCryptSetProperty(m_alg, BCRYPT_CHAINING_MODE,
                                            reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),
                                            sizeof(BCRYPT_CHAIN_MODE_GCM), 0))
        && BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(m_alg, &m_key, nullptr, 0, const_cast<PUCHAR>(key.data()),
                                                     static_cast<ULONG>(key.size()), 0));
}

bool CipherStream::Seal(const uint8_t* plain, size_t size, uint8_t* out)
{
    uint8_t nonce[12];
    auto info = MakeAuthInfo(nonce, out + size, m_counter++);
    ULONG written = 0;
    return BCRYPT_SUCCESS(BCryptEncrypt(m_key, const_cast<PUCHAR>(plain), static_cast<ULONG>(size), &info, nullptr, 0, out,
                                        static_cast<ULONG>(size), &written, 0));
}

bool CipherStream::Open(const uint8_t* cipherAndTag, size_t plainSize, uint8_t* outPlain)
{
    uint8_t nonce[12];
    auto info = MakeAuthInfo(nonce, const_cast<uint8_t*>(cipherAndTag) + plainSize, m_counter++);
    ULONG written = 0;
    return BCRYPT_SUCCESS(BCryptDecrypt(m_key, const_cast<PUCHAR>(cipherAndTag), static_cast<ULONG>(plainSize), &info, nullptr, 0,
                                        outPlain, static_cast<ULONG>(plainSize), &written, 0));
}
