// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/tags/tags.hpp>

#include <aiffproperties.h>
#include <apeproperties.h>
#include <fileref.h>
#include <flacproperties.h>
#include <mp4properties.h>
#include <tbytevector.h>
#include <tpropertymap.h>
#include <tstring.h>
#include <tstringlist.h>
#include <tvariant.h>
#include <wavpackproperties.h>
#include <wavproperties.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <locale>
#include <set>
#include <sstream>
#include <system_error>

namespace dc::tags {

namespace {

/// A text field of TrackTags and its TagLib property name.
struct TextField {
    std::string TrackTags::*member;  ///< The field.
    const char* key;                 ///< The TagLib property name.
};

/// The text fields of TrackTags. The keys are the TagLib property names, which TagLib maps to the
/// frames, comments or atoms of each format.
constexpr std::array<TextField, 16> text_fields{{
    {&TrackTags::title, "TITLE"},
    {&TrackTags::artist, "ARTIST"},
    {&TrackTags::album, "ALBUM"},
    {&TrackTags::album_artist, "ALBUMARTIST"},
    {&TrackTags::genre, "GENRE"},
    {&TrackTags::composer, "COMPOSER"},
    {&TrackTags::comment, "COMMENT"},
    {&TrackTags::grouping, "GROUPING"},
    {&TrackTags::work, "WORK"},
    {&TrackTags::label, "LABEL"},
    {&TrackTags::isrc, "ISRC"},
    {&TrackTags::catalog_number, "CATALOGNUMBER"},
    {&TrackTags::barcode, "BARCODE"},
    {&TrackTags::key, "INITIALKEY"},
    {&TrackTags::date, "DATE"},
    {&TrackTags::lyrics, "LYRICS"},
}};

/// A decimal field of TrackTags and its TagLib property name.
struct NumberField {
    std::optional<double> TrackTags::*member;  ///< The field.
    const char* key;                           ///< The TagLib property name.
    int decimals;                              ///< The number of decimals to write.
    const char* unit;                          ///< The text after the number, for example " dB".
};

/// The decimal fields of TrackTags.
constexpr std::array<NumberField, 5> number_fields{{
    {&TrackTags::bpm, "BPM", 2, ""},
    {&TrackTags::replay_gain_track_gain, "REPLAYGAIN_TRACK_GAIN", 2, " dB"},
    {&TrackTags::replay_gain_track_peak, "REPLAYGAIN_TRACK_PEAK", 6, ""},
    {&TrackTags::replay_gain_album_gain, "REPLAYGAIN_ALBUM_GAIN", 2, " dB"},
    {&TrackTags::replay_gain_album_peak, "REPLAYGAIN_ALBUM_PEAK", 6, ""},
}};

/// The property names that hold the track and disc numbers and totals.
constexpr std::array<const char*, 6> position_keys{
    "TRACKNUMBER", "TRACKTOTAL", "TOTALTRACKS", "DISCNUMBER", "DISCTOTAL", "TOTALDISCS",
};

/// The English names of the picture types, in the order of PictureType. They are also the names that
/// TagLib uses in its "pictureType" values.
constexpr std::array<const char*, 21> picture_type_names{
    "Other",
    "File Icon",
    "Other File Icon",
    "Front Cover",
    "Back Cover",
    "Leaflet Page",
    "Media",
    "Lead Artist",
    "Artist",
    "Conductor",
    "Band",
    "Composer",
    "Lyricist",
    "Recording Location",
    "During Recording",
    "During Performance",
    "Movie Screen Capture",
    "Coloured Fish",
    "Illustration",
    "Band Logo",
    "Publisher Logo",
};

/// Converts a TagLib string to UTF-8.
std::string to_utf8(const TagLib::String& s) {
    return s.to8Bit(true);
}

/// Converts UTF-8 text to a TagLib string.
TagLib::String from_utf8(const std::string& s) {
    return TagLib::String(s, TagLib::String::UTF8);
}

/// Joins the values of a property with "; ".
std::string join(const TagLib::StringList& values) {
    std::string out;
    for (const auto& v : values) {
        if (!out.empty()) {
            out += "; ";
        }
        out += to_utf8(v);
    }
    return out;
}

/// Reads the integer at the start of the text, after spaces. Gives no value when there is none.
std::optional<int> leading_int(const std::string& text) {
    std::size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])) != 0) {
        ++i;
    }
    int value = 0;
    const char* first = text.data() + i;
    const char* last = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(first, last, value);
    if (ec != std::errc{} || ptr == first) {
        return std::nullopt;
    }
    return value;
}

/// Reads the decimal number at the start of the text, for example "-6.20 dB". The decimal sign is a
/// point in all locales. Gives no value when there is none.
std::optional<double> leading_double(const std::string& text) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    double value = 0.0;
    in >> value;
    if (in.fail()) {
        return std::nullopt;
    }
    return value;
}

/// Writes a decimal number with a point as the decimal sign, and removes the zeros at the end of the
/// fraction when trim is true.
std::string format_double(double value, int decimals, bool trim) {
    std::array<char, 64> buffer{};
    const int n = std::snprintf(buffer.data(), buffer.size(), "%.*f", decimals, value);
    std::string out(buffer.data(), n > 0 ? static_cast<std::size_t>(n) : 0);
    // The C locale of the program can make the decimal sign a comma.
    std::replace(out.begin(), out.end(), ',', '.');
    if (trim && out.find('.') != std::string::npos) {
        while (out.back() == '0') {
            out.pop_back();
        }
        if (out.back() == '.') {
            out.pop_back();
        }
    }
    return out;
}

/// Reads "n" or "n/m" into a number and a total.
void parse_position(const std::string& text, std::optional<int>& number, std::optional<int>& total) {
    number = leading_int(text);
    if (const auto slash = text.find('/'); slash != std::string::npos) {
        total = leading_int(text.substr(slash + 1));
    }
}

/// Gives the first value of a property as UTF-8, or an empty text.
std::string first_value(const TagLib::PropertyMap& props, const char* key) {
    const auto it = props.find(key);
    if (it == props.end() || it->second.isEmpty()) {
        return {};
    }
    return to_utf8(it->second.front());
}

/// Converts a picture type name to the enum. An unknown name gives PictureType::other.
PictureType picture_type_from_name(const std::string& name) {
    for (std::size_t i = 0; i < picture_type_names.size(); ++i) {
        if (name == picture_type_names[i]) {
            return static_cast<PictureType>(i);
        }
    }
    return PictureType::other;
}

/// Copies the properties that TagLib gives into the fields of TrackTags.
TrackTags tags_from_properties(const TagLib::PropertyMap& props) {
    TrackTags tags;
    std::set<std::string> used;
    for (const auto& field : text_fields) {
        if (const auto it = props.find(field.key); it != props.end()) {
            tags.*field.member = join(it->second);
            used.insert(field.key);
        }
    }
    for (const auto& field : number_fields) {
        if (props.contains(field.key)) {
            tags.*field.member = leading_double(first_value(props, field.key));
            used.insert(field.key);
        }
    }

    parse_position(first_value(props, "TRACKNUMBER"), tags.track_number, tags.track_total);
    parse_position(first_value(props, "DISCNUMBER"), tags.disc_number, tags.disc_total);
    for (const char* key : {"TRACKTOTAL", "TOTALTRACKS"}) {
        if (!tags.track_total) {
            tags.track_total = leading_int(first_value(props, key));
        }
    }
    for (const char* key : {"DISCTOTAL", "TOTALDISCS"}) {
        if (!tags.disc_total) {
            tags.disc_total = leading_int(first_value(props, key));
        }
    }
    used.insert(position_keys.begin(), position_keys.end());

    for (const auto& [key, values] : props) {
        const std::string name = to_utf8(key);
        if (used.contains(name)) {
            continue;
        }
        for (const auto& v : values) {
            tags.extra.emplace_back(name, to_utf8(v));
        }
    }
    return tags;
}

/// Reads the attached pictures of an open file.
std::vector<Picture> read_pictures(const TagLib::FileRef& ref) {
    std::vector<Picture> pictures;
    for (const auto& map : ref.complexProperties("PICTURE")) {
        Picture picture;
        const TagLib::ByteVector bytes = map.value("data").toByteVector();
        picture.data.resize(bytes.size());
        if (!bytes.isEmpty()) {
            std::memcpy(picture.data.data(), bytes.data(), bytes.size());
        }
        picture.mime_type = to_utf8(map.value("mimeType").toString());
        picture.description = to_utf8(map.value("description").toString());
        // MP4 cover art has no type. It is the front cover.
        picture.type = map.contains("pictureType")
                           ? picture_type_from_name(to_utf8(map.value("pictureType").toString()))
                           : PictureType::front_cover;
        pictures.push_back(std::move(picture));
    }
    return pictures;
}

/// Converts the pictures to the form that TagLib writes.
TagLib::List<TagLib::VariantMap> pictures_to_maps(const std::vector<Picture>& pictures) {
    TagLib::List<TagLib::VariantMap> maps;
    for (const auto& picture : pictures) {
        TagLib::VariantMap map;
        map.insert("data", TagLib::ByteVector(reinterpret_cast<const char*>(picture.data.data()),
                                              static_cast<unsigned int>(picture.data.size())));
        map.insert("mimeType", from_utf8(picture.mime_type));
        map.insert("description", from_utf8(picture.description));
        map.insert("pictureType", TagLib::String(to_string(picture.type)));
        maps.append(map);
    }
    return maps;
}

/// Sets a property to one value, or removes it when the value is empty.
void set_or_erase(TagLib::PropertyMap& props, const char* key, const std::string& value) {
    props.erase(key);
    if (!value.empty()) {
        props.insert(key, TagLib::StringList(from_utf8(value)));
    }
}

/// Writes "n" or "n/m". Gives an empty text when there is no number.
std::string format_position(const std::optional<int>& number, const std::optional<int>& total) {
    if (!number) {
        return {};
    }
    std::string out = std::to_string(*number);
    if (total) {
        out += '/' + std::to_string(*total);
    }
    return out;
}

/// Puts the fields of TrackTags into a property map.
void tags_to_properties(const TrackTags& tags, TagLib::PropertyMap& props) {
    for (const auto& field : text_fields) {
        set_or_erase(props, field.key, tags.*field.member);
    }
    for (const auto& field : number_fields) {
        const auto& value = tags.*field.member;
        const bool trim = field.unit[0] == '\0';
        set_or_erase(props, field.key,
                     value ? format_double(*value, field.decimals, trim) + field.unit : std::string());
    }
    for (const char* key : position_keys) {
        props.erase(key);
    }
    set_or_erase(props, "TRACKNUMBER", format_position(tags.track_number, tags.track_total));
    set_or_erase(props, "DISCNUMBER", format_position(tags.disc_number, tags.disc_total));

    // A name in extra replaces all the values of that name in the file.
    std::set<std::string> replaced;
    for (const auto& [key, value] : tags.extra) {
        const TagLib::String name = from_utf8(key).upper();
        if (replaced.insert(to_utf8(name)).second) {
            props.erase(name);
        }
        props[name].append(from_utf8(value));
    }
}

/// Gives the sample size from the format-specific properties, or 0.
int bits_per_sample(const TagLib::AudioProperties* p) {
    if (const auto* flac = dynamic_cast<const TagLib::FLAC::Properties*>(p)) {
        return flac->bitsPerSample();
    }
    if (const auto* wav = dynamic_cast<const TagLib::RIFF::WAV::Properties*>(p)) {
        return wav->bitsPerSample();
    }
    if (const auto* aiff = dynamic_cast<const TagLib::RIFF::AIFF::Properties*>(p)) {
        return aiff->bitsPerSample();
    }
    if (const auto* mp4 = dynamic_cast<const TagLib::MP4::Properties*>(p)) {
        return mp4->bitsPerSample();
    }
    if (const auto* ape = dynamic_cast<const TagLib::APE::Properties*>(p)) {
        return ape->bitsPerSample();
    }
    if (const auto* wv = dynamic_cast<const TagLib::WavPack::Properties*>(p)) {
        return wv->bitsPerSample();
    }
    return 0;
}

/// Copies the audio properties of an open file.
AudioProperties properties_of(const TagLib::FileRef& ref) {
    AudioProperties out;
    if (const auto* p = ref.audioProperties()) {
        out.length_ms = p->lengthInMilliseconds();
        out.bitrate_kbps = p->bitrate();
        out.sample_rate = p->sampleRate();
        out.channels = p->channels();
        out.bits_per_sample = bits_per_sample(p);
    }
    return out;
}

/// Opens a file with TagLib, or gives the reason that it cannot be opened.
Result<TagLib::FileRef> open(const std::filesystem::path& file, bool read_audio) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return Error{ErrorCode::not_found, "The file does not exist: " + file.string()};
    }
    TagLib::FileRef ref(file.c_str(), read_audio, TagLib::AudioProperties::Average);
    if (ref.isNull()) {
        return Error{ErrorCode::unsupported,
                     "The format of the file is not supported or the file is damaged: " + file.string()};
    }
    return ref;
}

}  // namespace

/// Gives the year from the first four characters of the date.
std::optional<int> TrackTags::year() const noexcept {
    if (date.size() < 4 || !std::all_of(date.begin(), date.begin() + 4, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    return (date[0] - '0') * 1000 + (date[1] - '0') * 100 + (date[2] - '0') * 10 + (date[3] - '0');
}

/// Finds the first picture of the type.
const Picture* TrackTags::find_picture(PictureType type) const noexcept {
    const auto it = std::find_if(pictures.begin(), pictures.end(), [type](const Picture& p) { return p.type == type; });
    return it == pictures.end() ? nullptr : &*it;
}

/// Gives the name from the table, or "Other" for a value out of range.
const char* to_string(PictureType type) noexcept {
    const auto i = static_cast<std::size_t>(type);
    return i < picture_type_names.size() ? picture_type_names[i] : picture_type_names[0];
}

/// Compares the extension with the list that TagLib gives.
bool is_supported_extension(const std::filesystem::path& file) {
    std::string ext = file.extension().string();
    if (ext.size() < 2) {
        return false;
    }
    ext.erase(0, 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return TagLib::FileRef::defaultFileExtensions().contains(TagLib::String(ext));
}

/// Opens the file without its audio properties and reads the tags and pictures.
Result<TrackTags> read_tags(const std::filesystem::path& file) {
    auto ref = open(file, false);
    if (!ref) {
        return ref.error();
    }
    TrackTags tags = tags_from_properties(ref.value().properties());
    tags.pictures = read_pictures(ref.value());
    return tags;
}

/// Opens the file with its audio properties and copies them.
Result<AudioProperties> read_properties(const std::filesystem::path& file) {
    auto ref = open(file, true);
    if (!ref) {
        return ref.error();
    }
    return properties_of(ref.value());
}

/// Opens the file one time and reads the tags, the pictures and the audio properties.
Result<FileTags> read_file(const std::filesystem::path& file) {
    auto ref = open(file, true);
    if (!ref) {
        return ref.error();
    }
    FileTags out;
    out.tags = tags_from_properties(ref.value().properties());
    out.tags.pictures = read_pictures(ref.value());
    out.properties = properties_of(ref.value());
    return out;
}

/// Merges the tags into the properties of the file, sets the pictures and saves.
Result<void> write_tags(const std::filesystem::path& file, const TrackTags& tags, const WriteOptions& options) {
    auto opened = open(file, false);
    if (!opened) {
        return opened.error();
    }
    TagLib::FileRef& ref = opened.value();
    if (ref.file()->readOnly()) {
        return Error{ErrorCode::io, "The file is read-only: " + file.string()};
    }

    TagLib::PropertyMap props = options.remove_other_tags ? TagLib::PropertyMap() : ref.properties();
    tags_to_properties(tags, props);
    ref.setProperties(props);

    if (options.write_pictures) {
        ref.setComplexProperties("PICTURE", pictures_to_maps(tags.pictures));
    }
    if (!ref.save()) {
        return Error{ErrorCode::io, "TagLib could not save the tags: " + file.string()};
    }
    return {};
}

}  // namespace dc::tags
