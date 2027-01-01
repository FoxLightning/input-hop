#include "Release.h"

#include <gtest/gtest.h>

#include "FakeUpdates.h"

namespace
{
TEST(ReleaseTest, ReadsVersions)
{
    EXPECT_EQ(ParseVersion("4.1.0"), 0x04010000U);
    EXPECT_EQ(ToText(ParseVersion("12.34.5678")), "12.34.5678");
    EXPECT_LT(ParseVersion("4.9.9"), ParseVersion("4.10.0"));
    for (const char* wrong : {"", "4", "4.1", "4.1.", "4.1.0.0", "4.1.0-beta", "v4.1.0", "-4.1.0", "256.0.0", "4.256.0",
                              "4.1.65536", "4..1"})
        EXPECT_EQ(ParseVersion(wrong), 0U) << wrong;
}

class ReleaseFileTest : public testing::Test
{
protected:
    auto Read(const std::string& file, std::string_view channel = "test")
    {
        return ReadRelease(file, channel, "a.zip", web.publicKey);
    }
    FakeGitHub web;
    const std::string hash = std::string(62, '0') + "ff";
    const std::string file =
        web.Sign("{\"channel\":\"test\",\"issue\":1798812345,\"new\":[1,{}],\"version\":\"4.1.0\",\"a.zip\":\"" + hash + "\"}\n");
};

TEST_F(ReleaseFileTest, ReadsWhatItKnowsAndSkipsTheRest)
{
    const auto release = Read(file);
    ASSERT_TRUE(release);
    EXPECT_EQ(release->issue, 1798812345U);
    EXPECT_EQ(release->version, ParseVersion("4.1.0"));
    EXPECT_EQ(release->hash[31], 0xFF);
    EXPECT_EQ(ReadRelease(file, "test", "b.zip", web.publicKey)->hash, Key256{}) << "there is nothing for this system";
}

TEST_F(ReleaseFileTest, AnyChangeBreaksTheSignature)
{
    for (size_t i = 0; i < file.size(); ++i)
    {
        std::string changed = file;
        changed[i] ^= 1;
        EXPECT_FALSE(Read(changed)) << i;
    }
    for (size_t size = 0; size < file.size(); ++size) EXPECT_FALSE(Read(file.substr(0, size)));
    EXPECT_FALSE(Read(file + " "));
    EXPECT_FALSE(ReadRelease(file, "test", "a.zip", Key256{1}));
}

TEST_F(ReleaseFileTest, AnotherChannelIsNotTaken)
{
    EXPECT_FALSE(Read(file, "release"));
    EXPECT_FALSE(Read(web.Sign("{\"channel\":\"test\",\"issue\":1}"))) << "no version";
    const std::string tooLong(MaxChannelFile, 'x');
    EXPECT_FALSE(Read(web.Sign("{\"channel\":\"test\",\"version\":\"4.1.0\",\"x\":\"" + tooLong + "\"}")));
}
}
