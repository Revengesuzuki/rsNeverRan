// SPDX-License-Identifier: GPL-3.0-or-later
#include "json.h"

#include <gtest/gtest.h>

using rsnr::Json;

TEST(Json, ReadsNestedValues) {
    const Json j = Json::parse(R"({"a": [1, "two", true, null], "b": {"c": "d"}})");
    ASSERT_EQ(j["a"].items().size(), 4u);
    EXPECT_EQ(j["a"].items()[0].integer(), 1);
    EXPECT_EQ(j["a"].items()[1].string(), "two");
    EXPECT_TRUE(j["a"].items()[2].boolean());
    EXPECT_EQ(j["b"]["c"].string(), "d");
    EXPECT_EQ(j["missing"]["also missing"].string(), "");
}

TEST(Json, DecodesEscapes) {
    EXPECT_EQ(Json::parse(R"("\/a\\b\"\n\u00e7\ud83d\ude00")").string(), "/a\\b\"\n\xc3\xa7\xf0\x9f\x98\x80");
}

TEST(Json, DecodesEveryKindOfEscape) {
    EXPECT_EQ(Json::parse(R"("\b\f\r\t")").string(), "\b\f\r\t");
    EXPECT_EQ(Json::parse(R"("\u0041\u00E7\u20aC\u20Ac\u07ff\u0800\uffff\u007f\u0080")").string(), "A\xc3\xa7\xe2\x82\xac\xe2\x82\xac\xdf\xbf\xe0\xa0\x80\xef\xbf\xbf\x7f\xc2\x80");
    EXPECT_EQ(Json::parse(R"("\u09aF\u9Fa0")").string(), "\xe0\xa6\xaf\xe9\xbe\xa0");
}

TEST(Json, HalfACharacterIsReplaced) {
    for (const char* half : {R"("\ud83d")", R"("\ud83d\u0041")", R"("\ude00")", R"("\ud83d\ud83d")"}) EXPECT_EQ(Json::parse(half).string(), "\xef\xbf\xbd") << half;
}

TEST(Json, WritesWhatItCanReadBack) {
    Json j = Json::object();
    j.set("text", "tab\t \"quote\" \x01 \xc3\xa7");
    Json a = Json::array();
    a.push(3);
    a.push(Json::object());
    j.set("list", std::move(a));
    const Json back = Json::parse(j.dump());
    EXPECT_EQ(back["text"].string(), j["text"].string());
    EXPECT_EQ(back["list"].items()[0].integer(), 3);
}

TEST(Json, RejectsBrokenInput) {
    for (const char* bad : {"", "{", "[1,]", "{\"a\" 1}", "\"open", "[1] 2", "nul", "\"\\u12\"", "\"\\u12g4\"", "\"\\u12G4\"", "\"\\u12/4\"", "\"\\u12:4\"", "\"\\u12@4\"", "\"\\u12`4\"", "\"\\u123", "\"\\x\"", "-", "1-", "{1: 2}", "{\"a\": 1,}", "{\"a\": 1; \"b\": 2}", "[1 2]"})
        EXPECT_THROW(Json::parse(bad), std::runtime_error) << bad;
    EXPECT_THROW(Json::parse(std::string(100000, '[')), std::runtime_error);
}
