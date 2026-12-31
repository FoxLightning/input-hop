#include "Crypto.h"

#include <gtest/gtest.h>

#include <cstring>
#include <numeric>
#include <string_view>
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

// Calculated with .NET. The Mac app and the Windows app connect only while these values stay the same.
TEST(Keys, MatchAnIndependentImplementation)
{
    Key256 master;
    ASSERT_TRUE(DeriveMasterKey("ABCDEFGHJKLMNP", master));
    EXPECT_EQ(Hex(master), "da1f8b7bfe90738948fac96682d0c0387cf76a057838e452ea23c678db1fe887");
}

TEST(Keys, EmptyCodeIsRefused)
{
    Key256 master;
    EXPECT_FALSE(DeriveMasterKey("", master));
}

TEST(Keys, HmacSha256MatchesRfc4231)
{
    constexpr std::string_view Key = "Jefe", Data = "what do ya want for nothing?";
    Key256 out;
    ASSERT_TRUE(HmacSha256(Key.data(), Key.size(), Data.data(), Data.size(), out));
    EXPECT_EQ(Hex(out), "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

// Calculated with .NET: AES-256-GCM, the nonce is 4 zero bytes and a little-endian counter.
TEST(CipherStream, MatchesAnIndependentImplementation)
{
    CipherStream stream;
    ASSERT_TRUE(stream.Init(Counting<32>()));
    const Plain plain = Counting<12>();
    Sealed out;
    ASSERT_TRUE(stream.Seal(plain.data(), plain.size(), out.data()));
    EXPECT_EQ(Hex(out), "0ebdb7ddb12985ba00a1a33e3b61014f8a3b6d45421dd686fc0438d4");
    ASSERT_TRUE(stream.Seal(plain.data(), plain.size(), out.data()));
    EXPECT_EQ(Hex(out), "e59677337ac4180f5694457dd95887ac7dc76cc9a1bc073228d8c364");
}

class CipherPair : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(tx.Init(Counting<32>()));
        ASSERT_TRUE(rx.Init(Counting<32>()));
        ASSERT_TRUE(tx.Seal(plain.data(), plain.size(), first.data()));
        ASSERT_TRUE(tx.Seal(plain.data(), plain.size(), second.data()));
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
