// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/settings_map.hpp>

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <utility>

namespace dc {
namespace {

/// An enumeration that the file keeps as text.
enum class Curve { cut, linear, smooth };

constexpr SettingName<Curve> kCurves[] = {{"cut", Curve::cut}, {"linear", Curve::linear}, {"smooth", Curve::smooth}};

/// Values of each type that a map can bind.
struct Values {
    bool online{true};
    int offset{6};
    u32 kinds{32};
    f32 gain{0.5F};
    std::string name{"Studio"};
    std::filesystem::path folder{"/music"};
    Curve curve{Curve::smooth};

    /// Binds all values.
    SettingsMap map() {
        SettingsMap m;
        m.bind("online", online)
            .bind("read.offset", offset, {-5880, 5880})
            .bind("kinds", kinds)
            .bind("gain", gain, {0.0F, 1.0F})
            .bind("name", name)
            .bind("folder", folder)
            .bind("curve", curve, kCurves);
        return m;
    }
};

/// Checks that all types come back after a save and a load.
TEST(SettingsMap, RoundTrip) {
    Values a;
    const auto from = a.map();
    a.online = false;
    a.offset = -12;
    a.kinds = std::numeric_limits<u32>::max();
    a.gain = 0.25F;
    a.name = "";
    a.folder = "/other";
    a.curve = Curve::cut;
    Settings file;
    from.save(file);

    Values b;
    b.map().load(file);
    EXPECT_FALSE(b.online);
    EXPECT_EQ(b.offset, -12);
    EXPECT_EQ(b.kinds, std::numeric_limits<u32>::max());
    EXPECT_FLOAT_EQ(b.gain, 0.25F);
    EXPECT_EQ(b.name, "");
    EXPECT_EQ(b.folder, "/other");
    EXPECT_EQ(b.curve, Curve::cut);
}

/// Checks that a missing value, a wrong type, a value outside the range and an unknown name give the default.
TEST(SettingsMap, BadValuesGiveTheDefault) {
    const auto file = Settings::parse(
        R"({"online": "yes", "read": {"offset": 5881}, "kinds": -1, "gain": 1.5, "name": 3, "curve": "round"})");
    ASSERT_TRUE(file.ok());
    Values v;
    const auto map = v.map();
    v.offset = 1;  // The default is the value at bind time, not the present value.
    map.load(file.value());
    EXPECT_TRUE(v.online);
    EXPECT_EQ(v.offset, 6);
    EXPECT_EQ(v.kinds, 32U);
    EXPECT_FLOAT_EQ(v.gain, 0.5F);
    EXPECT_EQ(v.name, "Studio");
    EXPECT_EQ(v.folder, "/music");
    EXPECT_EQ(v.curve, Curve::smooth);
}

/// Checks that the limits of a range are permitted, and that zero is a value and not a missing value.
TEST(SettingsMap, LimitsAndZeroAreValues) {
    const auto file = Settings::parse(R"({"read": {"offset": -5880}, "kinds": 0, "gain": 0})");
    ASSERT_TRUE(file.ok());
    Values v;
    v.map().load(file.value());
    EXPECT_EQ(v.offset, -5880);
    EXPECT_EQ(v.kinds, 0U);
    EXPECT_FLOAT_EQ(v.gain, 0.0F);
}

/// Checks that save keeps the keys of other code, that reset gives the defaults, and that the keys have an order.
TEST(SettingsMap, KeepsOtherKeysAndResets) {
    Settings file;
    file.set("other.key", 7);
    Values v;
    const auto map = v.map();
    v.offset = 1;
    v.curve = Curve::linear;
    map.save(file);
    EXPECT_EQ(file.get_int("other.key", 0), 7);
    EXPECT_EQ(file.get_string("curve", ""), "linear");
    map.reset();
    EXPECT_EQ(v.offset, 6);
    EXPECT_EQ(v.curve, Curve::smooth);
    ASSERT_EQ(map.keys().size(), 7U);
    EXPECT_EQ(map.keys()[1], "read.offset");
}

/// Checks that a correct file has no mistake, and that a missing key is correct.
TEST(SettingsMap, CheckAcceptsCorrectSettings) {
    Values v;
    const auto map = v.map();
    Settings file;
    EXPECT_TRUE(map.check(file).ok());
    map.save(file);
    const auto checked = map.check(file);
    EXPECT_TRUE(checked.ok()) << checked.error().message;
}

/// Checks that each kind of mistake gives the key and the permitted values.
TEST(SettingsMap, CheckFindsMistakes) {
    const std::pair<const char*, const char*> cases[] = {
        {R"({"onlin": true})", "The setting \"onlin\" is not known."},
        {R"({"read": {"ofset": 1}})", "The setting \"read.ofset\" is not known."},
        {R"({"read.offset": 1})", "The setting \"read.offset\" is not known."},
        {R"({"online": 1})", "The setting \"online\" must be true or false."},
        {R"({"read": {"offset": 6000}})", "The setting \"read.offset\" must be a whole number from -5880 to 5880."},
        {R"({"read": {"offset": 1.5}})", "The setting \"read.offset\" must be a whole number from -5880 to 5880."},
        {R"({"kinds": -1})", "The setting \"kinds\" must be a whole number."},
        {R"({"name": 5})", "The setting \"name\" must be a text."},
        {R"({"curve": "round"})", R"(The setting "curve" must be one of: "cut" "linear" "smooth".)"},
    };
    for (const auto& [text, message] : cases) {
        Values v;
        const auto checked = v.map().check(Settings::parse(text).value());
        ASSERT_FALSE(checked.ok()) << text;
        EXPECT_EQ(checked.error().code, ErrorCode::invalid_argument);
        EXPECT_EQ(checked.error().message, message);
    }
}

}  // namespace
}  // namespace dc
