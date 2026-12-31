#include "Crypto.h"

#include <gtest/gtest.h>

#include <cstring>
#include <numeric>
#include <vector>

namespace
{
template <class Bytes>
std::string Hex(const Bytes& bytes)
{
    std::string out;
    for (const uint8_t b : bytes)
    {
        out += "0123456789abcdef"[b >> 4];
        out += "0123456789abcdef"[b & 15];
    }
    return out;
}

template <size_t Size>
std::array<uint8_t, Size> Counting()
{
    std::array<uint8_t, Size> out;
    std::iota(out.begin(), out.end(), uint8_t{0});
    return out;
}

using Plain = std::array<uint8_t, 12>;
using Sealed = std::array<uint8_t, 12 + CipherStream::TagSize>;

TEST(PairingCode, IsNormalized)
{
    EXPECT_EQ(NormalizePairingCode(L" abcd-efgh-jklm-np\r\n"), "ABCDEFGHJKLMNP");
    EXPECT_EQ(NormalizePairingCode(L"ABCDEFGHJKLMNP"), "ABCDEFGHJKLMNP");
}

TEST(PairingCode, BadCodeIsRefused)
{
    for (const wchar_t* code :
         {L"", L"ABCD-EFGH", L"ABCD-EFGH-JKLM-N", L"ABCD-EFGH-JKLM-NPQ", L"ABCD-EFGH-JKLM-N0", L"ABCD-EFGH-JKLM-N1",
          L"ABCD-EFGH-JKLM-NI", L"ABCD-EFGH-JKLM-NO", L"ABCD-EFGH-JKLM-N!", L"ABCD-EFGH-JKLM-N\x0410", L"ABCD-EFGH-JKLM-N\x0141"})
        EXPECT_EQ(NormalizePairingCode(code), "");
}

TEST(PairingCode, GeneratedCodeIsValidAndNew)
{
    const std::wstring code = GeneratePairingCode();
    ASSERT_EQ(code.size(), 17U);
    for (const size_t dash : {4U, 9U, 14U}) EXPECT_EQ(code[dash], L'-');
    EXPECT_EQ(NormalizePairingCode(code).size(), 14U);
    EXPECT_NE(code, GeneratePairingCode());
}

// Calculated with OpenSSL: openssl kdf -kdfopt iter:3 -kdfopt lanes:1 -kdfopt memcost:65536 ... ARGON2ID.
// Two computers connect only while these values stay the same.
TEST(Keys, MasterKeyMatchesAnIndependentImplementation)
{
    Key256 master;
    ASSERT_TRUE(DeriveMasterKey("ABCDEFGHJKLMNP", master));
    EXPECT_EQ(Hex(master), "b723d0f0969c6c58dfc4fec0c00232e6684648257af4d10a489eb194a930dab0");
}

TEST(Keys, EmptyCodeIsRefused)
{
    Key256 master;
    EXPECT_FALSE(DeriveMasterKey("", master));
}

// Calculated with Python: hashlib.blake2b(text, key=key, digest_size=32).
TEST(Keys, DerivedKeyMatchesAnIndependentImplementation)
{
    std::string text = "host->guest";
    for (const uint8_t b : Counting<32>()) text += static_cast<char>(b);
    EXPECT_EQ(Hex(DeriveKey(Counting<32>(), text)), "1bfce14a3bbe19c37ec65e62a7d071228dd3510c166c0a75ef37c119b2185226");
}

// Calculated with OpenSSL and Python from RFC 8439. The next key is bytes 32-63 of the block that gives the Poly1305 key.
TEST(CipherStream, MatchesAnIndependentImplementation)
{
    CipherStream stream;
    stream.Init(Counting<32>());
    const Plain plain = Counting<12>();
    for (const char* expected :
         {"18b94032a9e3a0d61b68566ab67b282976fa90b2c02dd581b728cb16", "12ebe33be0e5f97dba10b670657024ecb458c00683b2d331d1d11039",
          "2404a0a11d708cf7557d8850ba975ddea1d0aa972be695da6d35ff90"})
    {
        Sealed out;
        stream.Seal(plain.data(), plain.size(), out.data());
        EXPECT_EQ(Hex(out), expected);
    }
}

class CipherPair : public testing::Test
{
protected:
    void SetUp() override
    {
        tx.Init(Counting<32>());
        rx.Init(Counting<32>());
        tx.Seal(plain.data(), plain.size(), first.data());
        tx.Seal(plain.data(), plain.size(), second.data());
    }
    bool Open(const Sealed& sealed) { return rx.Open(sealed.data(), opened.size(), opened.data()); }

    CipherStream tx, rx;
    Plain plain = Counting<12>(), opened{};
    Sealed first{}, second{};
};

TEST_F(CipherPair, OpensInOrder)
{
    EXPECT_TRUE(Open(first));
    EXPECT_EQ(opened, plain);
    EXPECT_TRUE(Open(second));
    EXPECT_EQ(opened, plain);
}

TEST_F(CipherPair, RefusesAChangedByte)
{
    first[3] ^= 1;
    EXPECT_FALSE(Open(first));
    second.back() ^= 1;
    EXPECT_FALSE(Open(second));
}

TEST_F(CipherPair, RefusesARepeatedFrame)
{
    EXPECT_TRUE(Open(first));
    EXPECT_FALSE(Open(first));
}

TEST_F(CipherPair, RefusesASkippedFrame) { EXPECT_FALSE(Open(second)); }
}
