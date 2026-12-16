// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/volume.hpp>

#include <gtest/gtest.h>

#include <cctype>
#include <map>
#include <string>
#include <vector>

namespace {

using dc::u64;
using dc::u8;
using dc::usize;
using dc::fs::Entry;
using dc::fs::Volume;
using dc::fs::WalkOrder;

/// A volume in memory: each folder ID has a list of entries. The test sets the rules that the base class asks for.
class FakeVolume final : public Volume {
public:
    /// Makes a volume whose root has the ID 0.
    FakeVolume() {
        root_.folder = true;
        root_.id = 0;
    }

    /// Adds an entry to the folder with the ID parent, and gives the entry.
    Entry& add(u64 parent, std::string name, bool folder, u64 id) {
        Entry e;
        e.name = std::move(name);
        e.folder = folder;
        e.id = id;
        auto& items = folders_[parent];
        items.push_back(e);
        return items.back();
    }

    /// Gives the entries of the folder.
    dc::Result<std::vector<Entry>> list(const Entry& folder) override {
        if (!folder.folder) {
            return dc::fail(dc::ErrorCode::invalid_argument, "Not a folder");
        }
        ++lists;
        return folders_[folder.id];
    }

    /// Reads nothing.
    dc::Result<usize> read(const Entry& /*file*/, u64 /*offset*/, std::span<u8> /*out*/) override { return usize{0}; }

    WalkOrder order{WalkOrder::depth_first};  ///< The order that walk_order() gives.
    bool fold_case{false};                    ///< True to compare names without case.
    bool deep_is_damage{false};               ///< True to fail when a folder is too deep.
    int depth_limit{64};                      ///< The depth limit.
    int lists{0};                             ///< The number of list() calls.

protected:
    /// Gives the order that the test set.
    WalkOrder walk_order() const noexcept override { return order; }

    /// Compares the names with or without case.
    bool names_match(std::string_view a, std::string_view b) const override {
        if (!fold_case) {
            return a == b;
        }
        if (a.size() != b.size()) {
            return false;
        }
        for (usize i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
                return false;
            }
        }
        return true;
    }

    /// Gives the depth limit that the test set.
    int max_depth() const noexcept override { return depth_limit; }

    /// Fails when the test says that a deep folder is damage.
    dc::Result<void> too_deep(const Entry& /*folder*/) override {
        if (deep_is_damage) {
            return dc::fail(dc::ErrorCode::parse, "Too deep");
        }
        return {};
    }

private:
    std::map<u64, std::vector<Entry>> folders_;  ///< The entries of each folder, by folder ID.
};

/// Makes a tree: /a (folder 1) with /a/x and /a/sub (folder 3) with /a/sub/y, then /b.
FakeVolume make_tree() {
    FakeVolume v;
    v.add(0, "a", true, 1);
    v.add(0, "b", false, 2);
    v.add(1, "x", false, 4);
    v.add(1, "sub", true, 3);
    v.add(3, "y", false, 5);
    return v;
}

/// Collects the paths of a walk.
std::vector<std::string> paths_of(Volume& v) {
    std::vector<std::string> paths;
    EXPECT_TRUE(v.walk([&](const std::string& path, const Entry&) {
                     paths.push_back(path);
                     return true;
                 }).ok());
    return paths;
}

/// Volume: find follows the path.
TEST(Volume, FindFollowsThePath) {
    FakeVolume v = make_tree();
    auto y = v.find("/a/sub/y");
    ASSERT_TRUE(y.ok());
    EXPECT_EQ(y.value().id, 5U);
    EXPECT_EQ(v.find("a//./sub/").value().id, 3U);
    EXPECT_TRUE(v.find("").value().folder);
    EXPECT_EQ(v.find("/").value().id, 0U);
}

/// Volume: find fails for a missing entry or a part below a file.
TEST(Volume, FindFailsForAMissingEntryOrAPartBelowAFile) {
    FakeVolume v = make_tree();
    EXPECT_EQ(v.find("/a/none").error().code, dc::ErrorCode::not_found);
    EXPECT_EQ(v.find("/b/c").error().code, dc::ErrorCode::not_found);
}

/// Volume: find uses the name rule of the reader.
TEST(Volume, FindUsesTheNameRuleOfTheReader) {
    FakeVolume v = make_tree();
    EXPECT_FALSE(v.find("/A/SUB").ok());
    v.fold_case = true;
    EXPECT_EQ(v.find("/A/SUB").value().id, 3U);
}

/// Volume: find stops below the depth limit.
TEST(Volume, FindStopsBelowTheDepthLimit) {
    FakeVolume v = make_tree();
    v.depth_limit = 1;
    EXPECT_TRUE(v.find("/a").ok());
    EXPECT_EQ(v.find("/a/sub").error().code, dc::ErrorCode::not_found);
}

/// Volume: depth first walk visits the contents of a folder after the folder.
TEST(Volume, DepthFirstWalkVisitsTheContentsOfAFolderAfterTheFolder) {
    FakeVolume v = make_tree();
    const std::vector<std::string> expected{"/a", "/a/x", "/a/sub", "/a/sub/y", "/b"};
    EXPECT_EQ(paths_of(v), expected);
}

/// Volume: folder first walk visits all entries of a folder first.
TEST(Volume, FolderFirstWalkVisitsAllEntriesOfAFolderFirst) {
    FakeVolume v = make_tree();
    v.order = WalkOrder::folder_first;
    const std::vector<std::string> expected{"/a", "/b", "/a/x", "/a/sub", "/a/sub/y"};
    EXPECT_EQ(paths_of(v), expected);
}

/// Volume: walk stops when the visitor gives false.
TEST(Volume, WalkStopsWhenTheVisitorGivesFalse) {
    for (const auto order : {WalkOrder::depth_first, WalkOrder::folder_first}) {
        FakeVolume v = make_tree();
        v.order = order;
        int visits = 0;
        ASSERT_TRUE(v.walk([&](const std::string&, const Entry&) { return ++visits < 2; }).ok());
        EXPECT_EQ(visits, 2);
    }
}

/// Volume: walk opens a folder only one time.
TEST(Volume, WalkOpensAFolderOnlyOneTime) {
    for (const auto order : {WalkOrder::depth_first, WalkOrder::folder_first}) {
        FakeVolume v = make_tree();
        v.order = order;
        v.add(3, "loop", true, 1);  // Points back to /a.
        int visits = 0;
        ASSERT_TRUE(v.walk([&](const std::string&, const Entry&) { return ++visits < 1000; }).ok());
        EXPECT_EQ(visits, 6);
    }
}

/// Volume: walk skips or fails on a folder that is too deep.
TEST(Volume, WalkSkipsOrFailsOnAFolderThatIsTooDeep) {
    for (const auto order : {WalkOrder::depth_first, WalkOrder::folder_first}) {
        FakeVolume v = make_tree();
        v.order = order;
        v.depth_limit = 1;
        EXPECT_EQ(paths_of(v).size(), 4U);  // /a/sub/y is too deep.
        v.deep_is_damage = true;
        EXPECT_EQ(v.walk([](const std::string&, const Entry&) { return true; }).error().code, dc::ErrorCode::parse);
    }
}

}  // namespace
