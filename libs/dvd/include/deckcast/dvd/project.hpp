// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The project of a DVD-Video disc (Dub milestone 7, step 1): the menus with their pages and items (text,
/// pictures and buttons), the titles made of video clips and pictures (slideshows) with chapters, the
/// playlists, the colour sets of the button highlights and the disc settings. The project holds file paths and
/// times only; it decodes no media. The rules come from the mechanics sheet of the dub-re-dvda reference design
/// (the safe areas, the colour sets, the end actions, the button rules and the slide times).
///
/// Times are in ticks of the 90 kHz clock of MPEG (90000 ticks in one second), as on the disc.

#include <deckcast/base/types.hpp>

#include <array>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace dc::dvd {

/// Ticks of the 90 kHz MPEG clock in one second.
inline constexpr s64 kTicksPerSecond = 90000;

/// The TV standard of the disc.
enum class VideoStandard {
    ntsc,  ///< 720 x 480, 29.97 frames each second.
    pal,   ///< 720 x 576, 25 frames each second.
};

/// The shape of the picture.
enum class Aspect {
    standard,    ///< 4:3.
    widescreen,  ///< 16:9.
};

/// The size of the disc for the space check.
enum class DiscSize {
    dvd5,  ///< One layer: 2,293,520 sectors of 2048 bytes (4.7 GB), the value of the reference design.
    dvd9,  ///< Two layers: 4,169,040 sectors (8.5 GB), the value of the reference design.
};

/// Gives the sectors of 2048 bytes that a disc holds.
[[nodiscard]] u64 disc_sectors(DiscSize size) noexcept;

/// Gives the width of the frame in pixels (720).
[[nodiscard]] u32 frame_width(VideoStandard standard) noexcept;

/// Gives the height of the frame in pixels: 480 (NTSC) or 576 (PAL).
[[nodiscard]] u32 frame_height(VideoStandard standard) noexcept;

/// Gives the ticks of one video frame: 3003 (NTSC) or 3600 (PAL).
[[nodiscard]] s64 frame_ticks(VideoStandard standard) noexcept;

/// A rectangle in the frame, from 0 to 1 on each axis (0, 0 is the top left).
struct Rect {
    double left{0.0};    ///< The left edge.
    double top{0.0};     ///< The top edge.
    double right{1.0};   ///< The right edge.
    double bottom{1.0};  ///< The bottom edge.

    /// Tells if the rectangle has a width and a height and is in the frame.
    [[nodiscard]] bool valid() const noexcept;
    /// Tells if the rectangle is inside another rectangle (the edges can touch).
    [[nodiscard]] bool inside(const Rect& outer) const noexcept;
    /// Compares all edges.
    friend bool operator==(const Rect&, const Rect&) = default;
};

/// Gives the safe area of a fraction of the frame: the fraction of the width and the height is left out, half on
/// each side. The title safe area uses 0.2 and the action safe area 0.1.
[[nodiscard]] Rect safe_area(double fraction) noexcept;

/// The title safe area fraction of the reference design.
inline constexpr double kTitleSafe = 0.2;
/// The action safe area fraction of the reference design.
inline constexpr double kActionSafe = 0.1;

/// A colour with alpha, 8 bits for each channel.
struct Rgba {
    u8 r{0};    ///< Red.
    u8 g{0};    ///< Green.
    u8 b{0};    ///< Blue.
    u8 a{255};  ///< Alpha: 0 is transparent, 255 is opaque.
    /// Compares all channels.
    friend bool operator==(const Rgba&, const Rgba&) = default;
};

/// The four colours of a button highlight: the background, the pattern (the fill) and the two emphasis colours
/// (the edges), as the sub-picture of a DVD uses them.
struct ColorSet {
    std::array<Rgba, 4> colors{};  ///< Background, pattern, emphasis 1 and emphasis 2.
    /// Compares the colours.
    friend bool operator==(const ColorSet&, const ColorSet&) = default;
};

/// The number of colour sets of a project.
inline constexpr usize kColorSets = 4;

/// What a button, an end action or the first play does.
enum class LinkKind {
    none,           ///< Nothing (stay).
    menu,           ///< Show a menu (target) at a page (page, from 0).
    title,          ///< Play a title (target) from the start.
    chapter,        ///< Play a title (target) from a chapter (chapter: the id of the chapter).
    playlist,       ///< Play a playlist (target).
    parent_menu,    ///< Go to the menu with the button that leads to this menu ("Back").
    previous_page,  ///< Show the page before this page of the menu.
    next_page,      ///< Show the page after this page of the menu.
    calling_menu,   ///< Go back to the last menu that was shown.
    loop,           ///< Play the menu or the title again.
    stop,           ///< Stop playback.
    script,         ///< Run a script (target) (milestone 7, step 8).
};

/// A link to a part of the project.
struct Link {
    LinkKind kind{LinkKind::none};  ///< What the link does.
    u64 target{0};                  ///< The id of the menu, title or playlist, or 0.
    u32 page{0};                    ///< The page of a menu link, from 0.
    u64 chapter{0};                 ///< The id of the chapter of a chapter link, or 0.
    /// Compares all fields.
    friend bool operator==(const Link&, const Link&) = default;
};

/// The registers that scripts can use: 0 to 13. On the disc, register n is GPRM n + 2 (GPRM 0 keeps the menu page
/// to return to, and GPRM 1 the script that a title calls).
inline constexpr u8 kScriptRegisters = 14;
/// The highest system register (SPRM) that a script can read.
inline constexpr u8 kMaxSystemRegister = 23;
/// The most commands in one script. The disc holds at most 128 commands before a PGC, and the compiled script needs
/// room for the jumps of its conditions.
inline constexpr usize kMaxScriptCommands = 60;

/// The kinds of the value of a script command.
enum class OperandKind {
    value,   ///< A number from 0 to 65535.
    reg,     ///< A script register (0 to 13).
    system,  ///< A system register (SPRM 0 to 23) of the player, which a script can only read.
};

/// The value of a script command: a number or a register.
struct Operand {
    OperandKind kind{OperandKind::value};  ///< What the value is.
    u16 value{0};                          ///< The number, or the number of the register.
    /// Compares the kind and the value.
    friend bool operator==(const Operand&, const Operand&) = default;
};

/// The operations of an assignment to a register. The arithmetic wraps at 65536, as on the disc.
enum class AssignOp {
    set,       ///< r = v
    add,       ///< r += v
    subtract,  ///< r -= v
    multiply,  ///< r *= v
    divide,    ///< r /= v
    modulo,    ///< r %= v
    bit_and,   ///< r &= v
    bit_or,    ///< r |= v
    bit_xor,   ///< r ^= v
    random,    ///< r = a random number from 1 to v
};

/// The compare operations of a condition.
enum class CompareOp {
    equal,       ///< ==
    not_equal,   ///< !=
    greater_eq,  ///< >=
    greater,     ///< >
    less_eq,     ///< <=
    less,        ///< <
    bit_and,     ///< & (true when a bit is set in both)
};

/// A condition: a register compared with a value.
struct Condition {
    Operand left{OperandKind::reg, 0};    ///< A script register or a system register.
    CompareOp compare{CompareOp::equal};  ///< The compare operation.
    Operand right;                        ///< The value, a script register or a system register.
    /// Compares all fields.
    friend bool operator==(const Condition&, const Condition&) = default;
};

/// A script command that changes a register.
struct AssignCommand {
    u8 reg{0};                   ///< The script register (0 to 13).
    AssignOp op{AssignOp::set};  ///< The operation.
    Operand value;               ///< The value.
    /// Compares all fields.
    friend bool operator==(const AssignCommand&, const AssignCommand&) = default;
};

/// The style of the text of a menu item.
struct TextStyle {
    std::string font{"Arial"};      ///< The font name.
    Rgba color{240, 240, 240};      ///< The colour of the text.
    bool bold{false};               ///< Bold.
    bool italic{false};             ///< Italic.
    bool shadow{false};             ///< A shadow under the text.
    Rgba shadow_color{16, 16, 16};  ///< The colour of the shadow.
    double size{0.0};               ///< The height in frame heights (0: fit the text into its box).
    /// Compares all fields.
    friend bool operator==(const TextStyle&, const TextStyle&) = default;
};

/// Text on a menu page.
struct TextItem {
    std::string text;   ///< The text. A line feed starts a new line.
    TextStyle style;    ///< The style.
    bool title{false};  ///< The title of the menu (the safe area check uses the title safe area for all text).
    /// Compares all fields.
    friend bool operator==(const TextItem&, const TextItem&) = default;
};

/// A picture on a menu page.
struct PictureItem {
    std::string path;     ///< The picture file.
    double opacity{1.0};  ///< 0 is transparent, 1 is opaque.
    /// Compares all fields.
    friend bool operator==(const PictureItem&, const PictureItem&) = default;
};

/// A button on a menu page. Its rectangle is the area that the highlight covers.
struct ButtonItem {
    std::string label;                ///< The text of the button, or empty.
    TextStyle style;                  ///< The style of the label.
    std::string picture;              ///< The picture of the button (a thumbnail or a frame), or empty.
    Link link;                        ///< What the button does.
    std::array<u64, 4> neighbours{};  ///< The item ids of the buttons up, down, left and right (0: the nearest one).
    /// Compares all fields.
    friend bool operator==(const ButtonItem&, const ButtonItem&) = default;
};

/// One item on a menu page: text, a picture or a button, with its place. The items of a page are in z-order (the
/// first one is at the bottom).
struct MenuItem {
    u64 id{0};                                                ///< The id, unique in the project.
    Rect rect;                                                ///< The place in the frame.
    std::variant<TextItem, PictureItem, ButtonItem> content;  ///< The kind and the data.

    /// Gives the button, or nullptr for text and pictures.
    [[nodiscard]] const ButtonItem* button() const noexcept { return std::get_if<ButtonItem>(&content); }
    /// Gives the button, or nullptr for text and pictures.
    [[nodiscard]] ButtonItem* button() noexcept { return std::get_if<ButtonItem>(&content); }
    /// Compares all fields.
    friend bool operator==(const MenuItem&, const MenuItem&) = default;
};

/// One page of a menu.
struct MenuPage {
    std::vector<MenuItem> items;  ///< The items in z-order.
    /// Compares the items.
    friend bool operator==(const MenuPage&, const MenuPage&) = default;
};

/// The colour sets that the buttons of a menu use in each state.
struct ButtonColors {
    std::optional<usize> selected{0};   ///< The set of the selected button (from 0), or no highlight.
    std::optional<usize> activated{1};  ///< The set of a pressed button.
    std::optional<usize> inactive;      ///< The set of the other buttons (none: transparent).
    /// Compares all fields.
    friend bool operator==(const ButtonColors&, const ButtonColors&) = default;
};

/// A menu: one or more pages with the same background and music.
struct Menu {
    u64 id{0};               ///< The id, unique in the project.
    std::string name;        ///< The name in the project tree.
    std::string background;  ///< The background picture or video, or empty (black).
    std::string music;       ///< The background music, or empty.
    s64 length{0};           ///< The length in ticks. 0: the longer of the background video and music, else 0.5 s.
    std::vector<MenuPage> pages{1};     ///< The pages. A menu has at least one.
    ButtonColors colors;                ///< The colour sets of the button states.
    Link end_action{LinkKind::loop};    ///< What happens at the end of the menu.
    s64 timeout{60 * kTicksPerSecond};  ///< The wait without a key before an end action that is not loop runs.
    u64 start_script{0};                ///< The script that runs before each page shows, or 0.
    /// Compares all fields.
    friend bool operator==(const Menu&, const Menu&) = default;
};

/// The kinds of title parts.
enum class ClipKind {
    video,    ///< A video file (its own sound plays unless the title has music).
    picture,  ///< A picture, shown for a time (a slide).
};

/// One part of a title: a video clip or a picture.
struct Clip {
    ClipKind kind{ClipKind::video};  ///< Video or picture.
    std::string path;                ///< The file.
    s64 in{0};                       ///< Video: the start in the file, in ticks.
    s64 out{0};                      ///< Video: the end in the file, in ticks (0: the end of the file).
    s64 duration{0};                 ///< Picture: the time on screen in ticks (0: the slide time of the title).
    /// Compares all fields.
    friend bool operator==(const Clip&, const Clip&) = default;
};

/// A chapter of a title.
struct Chapter {
    u64 id{0};         ///< The id, unique in the project.
    std::string name;  ///< The name (for scene selection menus).
    s64 time{0};       ///< The time from the start of the title, in ticks.
    /// Compares all fields.
    friend bool operator==(const Chapter&, const Chapter&) = default;
};

/// The slide time of the reference design: 5 s for each picture.
inline constexpr s64 kDefaultSlideTime = 5 * kTicksPerSecond;
/// The crossfade from one slide to the next: 1 s.
inline constexpr s64 kDefaultCrossfade = kTicksPerSecond;
/// The least time between two chapters: 1 s.
inline constexpr s64 kMinChapterGap = kTicksPerSecond;

/// A title: video clips and pictures played one after the other, with chapters.
struct Title {
    u64 id{0};                                ///< The id, unique in the project.
    std::string name;                         ///< The name in the project tree.
    std::vector<Clip> clips;                  ///< The parts in order.
    std::vector<Chapter> chapters;            ///< The chapters, sorted by time. The first one is at 0.
    std::string music;                        ///< Music under the whole title (in place of the clip sound), or empty.
    s64 slide_time{kDefaultSlideTime};        ///< The time of a picture without its own duration.
    s64 crossfade{kDefaultCrossfade};         ///< The crossfade between two pictures.
    Link end_action{LinkKind::calling_menu};  ///< What happens at the end of the title.
    /// Compares all fields.
    friend bool operator==(const Title&, const Title&) = default;
};

/// A playlist: titles played one after the other.
struct Playlist {
    u64 id{0};                                ///< The id, unique in the project.
    std::string name;                         ///< The name in the project tree.
    std::vector<u64> titles;                  ///< The ids of the titles in order.
    Link end_action{LinkKind::calling_menu};  ///< What happens after the last title.
    /// Compares all fields.
    friend bool operator==(const Playlist&, const Playlist&) = default;
};

/// A script command that follows a link, always or when its condition is true. The script stops after the link.
struct JumpCommand {
    Link link;                      ///< Where to go.
    std::optional<Condition> when;  ///< The condition, or none for always.
    /// Compares all fields.
    friend bool operator==(const JumpCommand&, const JumpCommand&) = default;
};

/// One command of a script. The set is closed: the text view, the preview player and the authoring each visit it.
using ScriptCommand = std::variant<AssignCommand, JumpCommand>;

/// A script: commands that run one after the other (milestone 7, step 8). A button, an end action, the first play
/// or another script runs it with a script link, and a menu runs its start script before it shows. A script that
/// ends without a jump goes back to the last menu page (a start script lets its menu show).
struct Script {
    u64 id{0};                            ///< The id, unique in the project.
    std::string name;                     ///< The name in the project tree.
    std::vector<ScriptCommand> commands;  ///< The commands in order.
    /// Compares all fields.
    friend bool operator==(const Script&, const Script&) = default;
};

/// A DVD-Video project.
struct Project {
    std::string name{"DVD"};                        ///< The disc name (also the volume label).
    VideoStandard standard{VideoStandard::ntsc};    ///< The TV standard.
    Aspect aspect{Aspect::standard};                ///< The picture shape.
    DiscSize disc{DiscSize::dvd5};                  ///< The disc size.
    Link first_play;                                ///< What plays when the disc goes in (none: the first menu).
    std::array<ColorSet, kColorSets> color_sets{};  ///< The colour sets of the button highlights.
    std::vector<Menu> menus;                        ///< The menus. The first one is the main menu.
    std::vector<Title> titles;                      ///< The titles.
    std::vector<Playlist> playlists;                ///< The playlists.
    std::vector<Script> scripts;                    ///< The scripts.
    u64 next_id{1};                                 ///< The next free id.

    /// Gives a new id.
    [[nodiscard]] u64 new_id() noexcept { return next_id++; }
    /// Finds a menu by its id, or gives nullptr.
    [[nodiscard]] const Menu* find_menu(u64 id) const noexcept;
    /// Finds a menu by its id, or gives nullptr.
    [[nodiscard]] Menu* find_menu(u64 id) noexcept;
    /// Finds a title by its id, or gives nullptr.
    [[nodiscard]] const Title* find_title(u64 id) const noexcept;
    /// Finds a title by its id, or gives nullptr.
    [[nodiscard]] Title* find_title(u64 id) noexcept;
    /// Finds a playlist by its id, or gives nullptr.
    [[nodiscard]] const Playlist* find_playlist(u64 id) const noexcept;
    /// Finds a playlist by its id, or gives nullptr.
    [[nodiscard]] Playlist* find_playlist(u64 id) noexcept;
    /// Finds a script by its id, or gives nullptr.
    [[nodiscard]] const Script* find_script(u64 id) const noexcept;
    /// Finds a script by its id, or gives nullptr.
    [[nodiscard]] Script* find_script(u64 id) noexcept;
    /// Tells if a link points to a part of the project that exists (or needs no target).
    [[nodiscard]] bool link_valid(const Link& link) const noexcept;
    /// Compares all fields.
    friend bool operator==(const Project&, const Project&) = default;
};

/// Gives the default colour sets: set 1 (selected) yellow, set 2 (activated) red, sets 3 and 4 grey.
[[nodiscard]] std::array<ColorSet, kColorSets> default_color_sets() noexcept;

/// Makes a new project: one main menu with a title text, and the default colour sets.
[[nodiscard]] Project new_project(std::string name, VideoStandard standard, Aspect aspect);

/// Adds a title with one video clip and a chapter at its start, and gives its id.
u64 add_video_title(Project& project, std::string name, std::string path);

/// Adds a slideshow title with one picture for each path, and a chapter at each slide, and gives its id.
u64 add_slideshow(Project& project, std::string name, const std::vector<std::string>& pictures);

/// Adds a chapter to a title at a time (kept sorted), and gives its id, or 0 when the title is not there.
u64 add_chapter(Project& project, u64 title, s64 time, std::string name = {});

/// Adds an empty script and gives its id.
u64 add_script(Project& project, std::string name);

/// Removes a menu, a title, a playlist, a chapter or a script by its id. Links to it become none, and playlists drop
/// the title. It gives false when no part has the id.
bool remove_part(Project& project, u64 id);

}  // namespace dc::dvd
