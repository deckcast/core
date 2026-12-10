// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "xml.hpp"

#include <gtest/gtest.h>

namespace dc::object::detail {
namespace {

/// The reader finds each element by its exact name, also an empty one, and decodes the entities.
TEST(Xml, Elements) {
    const std::string xml =
        "<?xml version=\"1.0\"?><R><KeyCount>2</KeyCount><Contents><Key>a&amp;b &lt;1&gt; &#x41;&#66;</Key>"
        "</Contents><Contents><Key>c</Key></Contents><Empty/><Prefix></Prefix></R>";
    const auto contents = xml_elements(xml, "Contents");
    ASSERT_EQ(contents.size(), 2U);
    EXPECT_EQ(xml_text(contents[0], "Key"), "a&b <1> AB");
    EXPECT_EQ(xml_text(xml, "KeyCount"), "2");
    EXPECT_EQ(xml_text(xml, "Key"), "a&b <1> AB");
    EXPECT_EQ(xml_elements(xml, "Empty").size(), 1U);
    EXPECT_EQ(xml_text(xml, "Prefix"), "");
    EXPECT_EQ(xml_text(xml, "Missing"), "");
    EXPECT_TRUE(xml_elements("<A><B>open", "B").empty());
    EXPECT_EQ(xml_unescape("&unknown; &#xZZ; &#233; &"), "&unknown; &#xZZ; \xC3\xA9 &");
    EXPECT_EQ(xml_escape("a&b<c>\"'"), "a&amp;b&lt;c&gt;&quot;&apos;");
}

/// The two time forms of the S3 API.
TEST(Xml, Times) {
    EXPECT_EQ(parse_iso_time("1970-01-01T00:00:00.000Z"), 0);
    EXPECT_EQ(parse_iso_time("2009-10-12T17:50:30.123Z"), 1255369830123);
    EXPECT_EQ(parse_iso_time("2009-10-12T17:50:30Z"), 1255369830000);
    EXPECT_FALSE(parse_iso_time("2009-13-12T17:50:30Z").has_value());
    EXPECT_FALSE(parse_iso_time("2009-10-12T17:50:30").has_value());
    EXPECT_FALSE(parse_iso_time("bad").has_value());
    EXPECT_EQ(parse_http_date("Mon, 12 Oct 2009 17:50:30 GMT"), 1255369830000);
    EXPECT_FALSE(parse_http_date("Mon, 12 Foo 2009 17:50:30 GMT").has_value());
    EXPECT_FALSE(parse_http_date("12 Oct 2009").has_value());
}

}  // namespace
}  // namespace dc::object::detail
