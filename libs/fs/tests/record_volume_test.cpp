// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/record_volume.hpp>

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

namespace {

using dc::u64;
using dc::u8;
using dc::usize;
using dc::fs::Entry;
using dc::fs::Extent;
using dc::fs::MemorySource;
using dc::fs::RecordVolume;

/// A record volume of three entries: the folder "Docs" in the root, the file "Note.TXT" in it, and the file
/// "README" in the root. The data of each file is a byte extent of the source.
class TinyVolume final : public RecordVolume<int> {
public:
    /// Makes the records.
    explicit TinyVolume(MemorySource& source) : RecordVolume(source) {
        root_.folder = true;
        add("Docs", true, 1, {}, 0);
        add("Note.TXT", false, 2, {Extent{4, 3}}, 1);
        add("README", false, 3, {Extent{0, 4}}, 0);
    }

private:
    /// Adds a record with its facts, and puts it in the kids of its parent.
    void add(const std::string& name, bool folder, int facts, std::vector<Extent> extents, u64 parent) {
        Record rec;
        rec.entry.name = name;
        rec.entry.folder = folder;
        rec.entry.id = records_.size() + 1;
        for (const auto& e : extents) {
            rec.entry.size += e.length;
        }
        rec.entry.extents = std::move(extents);
        rec.file = facts;
        (parent == 0 ? root_kids_ : records_[static_cast<usize>(parent - 1)].kids).push_back(rec.entry.id);
        records_.push_back(std::move(rec));
    }
};

/// Gives a source of the bytes "abcdefg".
MemorySource make_source() {
    return MemorySource(std::vector<u8>{'a', 'b', 'c', 'd', 'e', 'f', 'g'}, 1);
}

/// The base class lists the kids in order, finds names without case and reads through the extents.
TEST(RecordVolume, ListsFindsAndReads) {
    auto source = make_source();
    TinyVolume v(source);
    auto root = v.list(v.root());
    ASSERT_TRUE(root.ok());
    ASSERT_EQ(root.value().size(), 2U);
    EXPECT_EQ(root.value()[0].name, "Docs");
    EXPECT_EQ(root.value()[1].name, "README");

    auto note = v.find("/docs/note.txt");
    ASSERT_TRUE(note.ok());
    EXPECT_EQ(note.value().name, "Note.TXT");
    std::array<u8, 8> out{};
    auto got = v.read(note.value(), 1, out);
    ASSERT_TRUE(got.ok());
    EXPECT_EQ(got.value(), 2U);
    EXPECT_EQ(out[0], 'f');
    EXPECT_EQ(out[1], 'g');
    EXPECT_FALSE(v.find("/Docs/Missing").ok());
}

/// file_info() gives the facts of a record and fails for the root and for an entry of another volume.
TEST(RecordVolume, GivesTheFactsOfARecord) {
    auto source = make_source();
    TinyVolume v(source);
    auto readme = v.find("/readme");
    ASSERT_TRUE(readme.ok());
    auto facts = v.file_info(readme.value());
    ASSERT_TRUE(facts.ok());
    EXPECT_EQ(facts.value(), 3);
    EXPECT_FALSE(v.file_info(v.root()).ok());
    Entry other;
    other.id = 99;
    EXPECT_FALSE(v.file_info(other).ok());
    EXPECT_FALSE(v.list(readme.value()).ok());
}

}  // namespace
