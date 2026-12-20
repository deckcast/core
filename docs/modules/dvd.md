# dc_dvd

`dc_dvd` is layer 3 of core. It has the data of DVD-Video mastering (Dub milestone 7): the project of a disc, its rules check and its project file. It uses `dc_base` and no other library.

The rules come from the mechanics sheet of the `dub-re-dvda` reference design (`MECHANICS.md`) and the public DVD-Video limits. No program source was read.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/dvd/project.hpp` | `VideoStandard`, `Aspect`, `DiscSize`, `disc_sectors`, `frame_width`, `frame_height`, `frame_ticks`, `Rect`, `safe_area`, `Rgba`, `ColorSet`, `LinkKind`, `Link`, `TextStyle`, `TextItem`, `PictureItem`, `ButtonItem`, `MenuItem`, `MenuPage`, `ButtonColors`, `Menu`, `ClipKind`, `Clip`, `Chapter`, `Title`, `Playlist`, `Project`, `default_color_sets`, `new_project`, `add_video_title`, `add_slideshow`, `add_chapter` and `remove_part` |
| `deckcast/dvd/check.hpp` | `Severity`, `Issue`, `max_buttons`, `check_project` and `has_errors` |
| `deckcast/dvd/project_file.hpp` | `project_to_json`, `project_from_json`, `write_project` and `read_project` |
| `deckcast/dvd/navigation.hpp` | `Direction`, `next_button`, `page_buttons`, `kActivatedTime`, `PlayerMode`, `PlayerState` and `Player` |

## Project

A `Project` has the disc settings, the menus, the titles and the playlists. Each part has an id that is unique in the project. `Project::new_id()` gives a new id. Links use the ids.

- **Settings.** The TV standard (NTSC 720 × 480 or PAL 720 × 576), the picture shape (4:3 or 16:9), the disc size (DVD-5 or DVD-9, with the capacities of the reference design), the first play and four colour sets.
- **Times** are ticks of the 90 kHz MPEG clock (90000 in one second). An NTSC frame is 3003 ticks and a PAL frame is 3600 ticks.
- **Menus.** A menu has one or more pages, a background picture or video, music, a length (0: the longer of the background video and the music, else 0.5 s), the colour sets of the selected, activated and inactive buttons (sets 1, 2 and none by default), an end action (loop by default) and a timeout (60 s). The items of a page are text, pictures and buttons, in z-order. Each item has a rectangle from 0 to 1 in the frame. A button has a label, a picture, a link and the ids of its neighbours up, down, left and right (0: the nearest button).
- **Titles.** A title plays video clips (with an in and an out time) and pictures (slides) one after the other. A picture has its own time or the slide time of the title (5 s), with a crossfade of 1 s. The chapters are sorted by time. Music under the title replaces the sound of the clips. The end action is "calling menu" by default.
- **Playlists** play titles one after the other.
- **Links.** `LinkKind` gives what a button, an end action or the first play does: a menu at a page, a title, a chapter of a title, a playlist, the parent menu, the page before or after, the calling menu, loop or stop. `Project::link_valid()` tells if the target exists.

`new_project()` makes a project with a main menu and a title text in the title box of the default theme (0.10, 0.17 to 0.90, 0.30; Arial, bold, with a shadow). `add_video_title()` adds a title with a chapter at its start, and `add_slideshow()` adds a title with a picture and a chapter for each slide. `remove_part()` removes a menu, a title, a playlist or a chapter, and clears every link to it.

The menu items use a `std::variant` of `TextItem`, `PictureItem` and `ButtonItem`, not a class hierarchy. The set of kinds is closed, the project is a value that the editor copies for its undo history, and the project file and the renderer visit each kind.

## Rules check

`check_project()` gives a list of issues. An error makes a disc that cannot be made or does not play as planned. A warning is a problem that a TV or a player can show.

| Rule | Severity |
| --- | --- |
| The project has no menu and no title | Error |
| More than 99 titles and playlists, or more than 99 chapters in a title | Error |
| An id is 0, used twice, or not below `next_id` | Error |
| A link (first play, end action, button) has no target, or a menu link has no such page | Error |
| More than 36 buttons on a 4:3 page, or more than 18 on a 16:9 page | Error |
| An item is not inside the frame | Error |
| Text outside the title safe area (20 %), or a button outside the action safe area (10 %) | Warning |
| A button goes to the page before the first page or after the last page | Warning |
| A button neighbour is not a button of the page | Error |
| A colour set is not 1 to 4 | Error |
| A title has no clip, a clip has no file, or a video clip ends before it starts | Error |
| Two chapters are less than 1 s apart, or a chapter is before 0 or after the end of a slideshow | Error |
| A playlist has no title | Warning |
| A playlist has a title that is not in the project | Error |

## Project file

The project file is JSON with the format `deckcast-dvd-project` and version 1. `project_from_json()` reads older versions, gives fields that are missing their default values and sets `next_id` above all ids. It fails with `parse` for other files and with `unsupported` for newer versions. `write_project()` writes a temporary file, then renames it, so a failure does not leave a part-written file.

## Navigation

`navigation.hpp` does what a DVD player does with a project, so that the preview of the editor can show it. `next_button()` gives the button that an arrow key moves to: the neighbour that the button names, else the nearest button whose centre lies in that direction. The score is the distance along the direction plus two times the distance across it. `Player` keeps a `PlayerState` (menu, page, selected button, title, time and playlist) and changes it for each key and each tick:

| Event | Result |
|---|---|
| `start()` | The first play link, else the first menu, else the first title |
| `press()`, `select()` | The selection moves. It stays when no button lies in that direction |
| `activate()` | The button shows the activated colours for 0.25 s, then its link runs |
| `menu_key()` | The menu with the button that leads to the shown menu, or the first menu from a title |
| `advance()` | The time moves on. A loop menu starts again at its length. A stop menu holds its last frame. Other menus hold the last frame and run their end action after the timeout without a key. A title runs its end action at its length |
| `end_of_title()` | The next title of the playlist, else the end action of the playlist or the title |

The player keeps the menus that were shown, so that `calling_menu` goes back through them.

## Tests and benchmarks

The tests make projects with each kind of part, check each rule, write and read project files, and play a disc with menus, chapters, pages and a playlist in the player. `BM_CheckProject` checks a project with 99 titles of 99 chapters and 20 menus of 36 buttons (the editor runs the check after each change). `BM_ProjectJsonRoundTrip` writes and reads the same project.
