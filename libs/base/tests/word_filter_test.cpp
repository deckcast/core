// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/word_filter.hpp>

#include <gtest/gtest.h>

namespace {

/// Checks full words, with the case, the accents and the signs changed.
TEST(WordFilter, FindsFullWords) {
    const dc::text::WordFilter filter({"Darn", "bad word", "Čert", "слово", "!!"});
    for (const char* text : {"darn", "Oh DARN!", "a dárn song", "a bad,  WORD.", "cert", "одно слово"}) {
        EXPECT_TRUE(filter.finds(text)) << text;
    }
    for (const char* text : {"darning is fun", "bad. A word", "Hello!!", ""}) {
        EXPECT_FALSE(filter.finds(text)) << text;
    }
    EXPECT_FALSE(dc::text::WordFilter().finds("darn"));
}

/// Checks the starts of web addresses.
TEST(WordFilter, FindsLinks) {
    EXPECT_TRUE(dc::text::has_link("see HTTPS://example.com"));
    EXPECT_TRUE(dc::text::has_link("see WWW.example.com"));
    EXPECT_FALSE(dc::text::has_link("see you at table 4."));
}

}  // namespace
