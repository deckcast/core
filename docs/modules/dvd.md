# dc_dvd

`dc_dvd` is layer 3 of core. It has the data of DVD-Video mastering (Dub milestone 7): the project of a disc, its rules check, its project file, the menu player and the authoring of the VIDEO_TS folder. It uses `dc_base` and no other library.

The rules come from the mechanics sheet of the `dub-re-dvda` reference design (`MECHANICS.md`) and the public DVD-Video limits. The byte layouts of the authoring come from the public DVD-Video information pages (dvd.sourceforge.net/dvdinfo: IFO, PGC, PCI, DSI, SPU and VM commands). No program source was read.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/dvd/project.hpp` | `VideoStandard`, `Aspect`, `DiscSize`, `disc_sectors`, `frame_width`, `frame_height`, `frame_ticks`, `Rect`, `safe_area`, `Rgba`, `ColorSet`, `LinkKind`, `Link`, `TextStyle`, `TextItem`, `PictureItem`, `ButtonItem`, `MenuItem`, `MenuPage`, `ButtonColors`, `Menu`, `ClipKind`, `Clip`, `Chapter`, `Title`, `Playlist`, `kScriptRegisters`, `kMaxSystemRegister`, `kMaxScriptCommands`, `OperandKind`, `Operand`, `AssignOp`, `CompareOp`, `Condition`, `AssignCommand`, `JumpCommand`, `ScriptCommand`, `Script`, `Project`, `default_color_sets`, `new_project`, `add_video_title`, `add_slideshow`, `add_chapter`, `add_script` and `remove_part` |
| `deckcast/dvd/script_text.hpp` | `link_to_text`, `link_from_text`, `command_to_text`, `script_to_text` and `parse_script`: the text view of scripts |
| `deckcast/dvd/check.hpp` | `Severity`, `Issue`, `max_buttons`, `check_project` and `has_errors` |
| `deckcast/dvd/project_file.hpp` | `project_to_json`, `project_from_json`, `write_project` and `read_project` |
| `deckcast/dvd/navigation.hpp` | `Direction`, `next_button`, `page_buttons`, `kActivatedTime`, `PlayerMode`, `PlayerState` and `Player` |
| `deckcast/dvd/vm.hpp` | `vm::Command`, `vm::MenuId`, `vm::Compare`, `vm::LinkSub`, the command builders and `vm::to_string` |
| `deckcast/dvd/program_stream.hpp` | `put_pack_header`, `PrivatePackOptions`, `private_stream_packs`, `private_pack_room` and `first_private_pack_room`: the 2048-byte packs of private stream 1, for sub-pictures and for DVD-Audio |
| `deckcast/dvd/subpicture.hpp` | `SubpictureImage`, `SubpictureColors`, `encode_subpicture_line`, `encode_subpicture` and `subpicture_packs` |
| `deckcast/dvd/vob.hpp` | `kSectorSize`, `VobUnit`, `ProgramStream`, `scan_program_stream`, `HighlightButton`, `HighlightColors`, `Highlight`, `NavPackData`, `vobu_search_pointers`, `fill_nav_pack`, `read_highlight` and `read_cell_highlight` |
| `deckcast/dvd/ifo.hpp` | `IfoCell`, `IfoPgc`, `IfoCellAddress`, `IfoVideo`, `TitleSetIfo`, `IfoTitle`, `VideoManagerIfo`, `ifo_sectors`, `palette_entry`, `write_pgc`, `write_title_set_ifo`, `write_video_manager_ifo`, `VideoManagerRead`, `read_pgc`, `read_video_manager_ifo` and `read_title_set_ifo` |
| `deckcast/dvd/layer_break.hpp` | `kEccSectors`, `BreakPoint`, `title_break_points`, `title_vobs_sector`, `TitleSetFile`, `disc_break_points`, `LayerBreak` and `choose_layer_break` |
| `deckcast/dvd/import.hpp` | `VobSpan`, `ImportedStream`, `DvdImport` and `import_video_ts`: an existing `VIDEO_TS` folder as a project |
| `deckcast/dvd/dvd_audio_channels.hpp` | `Speaker`, `ChannelAssignment`, `channel_assignments`, `channel_assignment`, `find_channel_assignment`, `speaker_name`, `ChannelGroupFormat`, `is_valid_channel_groups`, `lpcm_bit_rate`, `kMaxLpcmBitRate`, `MixLevel`, `MixTable`, `default_mix_table` and `encode_mix_table`: the channel groups of DVD-Audio surround |
| `deckcast/dvd/audio_ts.hpp` | `DvdAudioFormat`, `is_valid_dvd_audio_format`, `dvd_audio_frame_samples`, `dvd_audio_frame_bytes`, `dvd_audio_bytes_per_second`, `dvd_audio_rate_code`, `DvdAudioTrack`, `DvdAudioGroup`, `DvdAudioReadFn`, `DvdAudioProgressFn`, `AudioTsFile`, `AudioTsTrack`, `AudioTsReport`, `kDvdAudioFirstPts`, `kAobMaxSectors`, `write_audio_ts`, `write_audio_pp`, `AobAudio` and `read_aob_lpcm`: the `AUDIO_TS` folder of a DVD-Audio disc |
| `deckcast/dvd/authoring.hpp` | `AuthorPage`, `AuthorTitle`, `AuthorInput`, `AuthorReport`, `AuthorProgress`, `kMaxVobSectors`, `LinkContext`, `menu_link_commands`, `title_end_commands`, `PageHighlight`, `page_highlight` and `author_video_ts` |

## Project

A `Project` has the disc settings, the menus, the titles and the playlists. Each part has an id that is unique in the project. `Project::new_id()` gives a new id. Links use the ids.

- **Settings.** The TV standard (NTSC 720 × 480 or PAL 720 × 576), the picture shape (4:3 or 16:9), the disc size (DVD-5 or DVD-9, with the capacities of the reference design), the first play and four colour sets.
- **Times** are ticks of the 90 kHz MPEG clock (90000 in one second). An NTSC frame is 3003 ticks and a PAL frame is 3600 ticks.
- **Menus.** A menu has one or more pages, a background picture or video, music, a length (0: the longer of the background video and the music, else 0.5 s), the colour sets of the selected, activated and inactive buttons (sets 1, 2 and none by default), an end action (loop by default) and a timeout (60 s). The items of a page are text, pictures and buttons, in z-order. Each item has a rectangle from 0 to 1 in the frame. A button has a label, a picture, a link and the ids of its neighbours up, down, left and right (0: the nearest button).
- **Titles.** A title plays video clips (with an in and an out time) and pictures (slides) one after the other. A picture has its own time or the slide time of the title (5 s), with a crossfade of 1 s. The chapters are sorted by time. Music under the title replaces the sound of the clips. The end action is "calling menu" by default.
- **Playlists** play titles one after the other.
- **Links.** `LinkKind` gives what a button, an end action or the first play does: a menu at a page, a title, a chapter of a title, a playlist, the parent menu, the page before or after, the calling menu, loop, stop or a script. `Project::link_valid()` tells if the target exists.

`new_project()` makes a project with a main menu and a title text in the title box of the default theme (0.10, 0.17 to 0.90, 0.30; Arial, bold, with a shadow). `add_video_title()` adds a title with a chapter at its start, and `add_slideshow()` adds a title with a picture and a chapter for each slide. `remove_part()` removes a menu, a title, a playlist, a chapter or a script, and clears every link to it (also the links in scripts and the start scripts of menus).

The menu items use a `std::variant` of `TextItem`, `PictureItem` and `ButtonItem`, not a class hierarchy. The set of kinds is closed, the project is a value that the editor copies for its undo history, and the project file and the renderer visit each kind.

## Scripts

A `Script` is a list of commands that runs one after the other (Dub milestone 7, step 8). A button, an end action, the first play or another script runs it with a script link. A menu runs its start script (`Menu::start_script`) before each of its pages shows. A command is one of two kinds:

- **Assign** (`AssignCommand`): set, add, subtract, multiply, divide, modulo, AND, OR, XOR or a random number from 1 to the value, into a script register. The arithmetic wraps at 65536, as on the disc.
- **Jump** (`JumpCommand`): follow a link, always or when a condition is true. A condition compares a script register or a system register with a number or a register (`==`, `!=`, `>=`, `>`, `<=`, `<` or a bit in common). The script stops after the jump.

A script that ends without a jump goes back to the last menu page. A start script that ends without a jump lets its menu show. A value is a number from 0 to 65535, a script register (r0 to r13) or a system register of the player (s0 to s23), which a script can only read. On the disc, r*n* is GPRM *n* + 2: GPRM 0 keeps the menu page to go back to, and GPRM 1 the script that a title calls. The reference design gives 16 registers in its editor, but its authoring keeps GPRM 0 for itself, so DeckCast offers the 14 registers that remain for the scripts.

The commands are a `std::variant` of `AssignCommand` and `JumpCommand`, not a class hierarchy with virtual functions. The set of kinds is closed, and three modules visit it: the text view, the preview player and the authoring. A virtual `run()` or `compile()` in the project would tie the project model to the player and to the VM encoder.

`script_text.hpp` gives the text view of a script, one command on each line, for example `r0 = 3`, `r1 += r0`, `r2 = random 6`, `r3 = s8`, `go title 7` and `if r0 == 2 go menu 1 page 2`. The links are `menu ID [page N]` (N from 1), `title ID`, `chapter TITLE CHAPTER`, `playlist ID`, `script ID`, `parent`, `calling-menu`, `previous-page`, `next-page`, `loop` and `stop`. Empty lines and the text after `#` are left out. `parse_script()` gives the number of the first bad line. The project file keeps each script as these lines.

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
| A script uses a register that is not r0 to r13 or s0 to s23, compares a number with a value, or divides by 0 | Error |
| A script has more than 60 commands, or links to a page or loops (a script has no page) | Error |
| A start script is not in the project | Error |
| A script runs itself again without a condition | Warning |

## Project file

The project file is JSON with the format `deckcast-dvd-project` and version 2. Version 2 adds the scripts (each command as a line of the text view) and the start scripts of the menus. `project_from_json()` reads older versions, gives fields that are missing their default values and sets `next_id` above all ids. It fails with `parse` for other files and with `unsupported` for newer versions. `write_project()` writes a temporary file, then renames it, so a failure does not leave a part-written file.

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

The player runs scripts with their registers (`Player::registers()`), which keep their values until `start()`. `Player::system_register()` gives the system registers that a script reads: s4 (the title number: the titles, then the playlists, from 1), s7 (the chapter of the title, from 1) and s8 (the selected button, from 1, times 1024). The other system registers read 0 in the preview. A division by 0 keeps the register. The random numbers start from the same seed on each `start()`, so that a preview gives the same result each time. A chain of more than 64 scripts and start scripts stops the player, as a disc player that hangs in a loop.

## Authoring

`author_video_ts()` writes the `VIDEO_TS` and `AUDIO_TS` folders of a project. The input is one MPEG-2 program stream for each menu page and for each title, as the DVD encode of `dc_media` writes them (a NAV pack at the start of each VOBU, with an empty PCI and DSI). The authoring does not encode video.

The steps are:

1. Scan each stream once (`scan_program_stream()`). The scan finds the VOBUs, their sectors, their first and last video times, the ends of their first three reference pictures and their first audio and sub-picture packs.
2. Make the sub-picture of each menu page (`page_highlight()`). Each button is a fill in pixel code 1 with a 2-pixel edge in code 2. The highlight colours come from the colour sets of the project, with 4 palette entries for each set (BT.601 YCrCb). The sub-picture packs go after the first NAV pack of the page.
3. Make the cells. A title has a cell at each chapter: the first VOBU at or after the chapter time.
4. Write the title set: `VTS_01_0.IFO`, `VTS_01_0.VOB` (the menus) and `VTS_01_1.VOB` and on (the titles, split at 524,287 sectors), then `VTS_01_0.BUP`. The authoring fills the PCI and the DSI of each NAV pack while it writes the VOB.
5. Write the video manager: `VIDEO_TS.IFO` and `VIDEO_TS.BUP` with the first play and the title table.

The disc uses one title set. Its navigation follows the plan of the mechanics sheet:

| Part | Commands |
| --- | --- |
| First play | `GPRM0 = page PGC` (0 by default), then `JumpSS VTSM root`, or `JumpTT` for a title, chapter or playlist. A script also sets `GPRM1 = script PGC` |
| Menu PGC 1 (root) | A router: `if GPRM1 == s Goto` for each script (there: `GPRM1 = 0`, `LinkPGCN s`), then `if GPRM0 == n LinkPGCN n` for each page, else `LinkPGCN 2` |
| Menu page PGC | Pre command `GPRM0 = own PGC`, then the commands of the start script of the menu, which end in `Break` (the page plays). A loop or stop menu has an infinite cell still. A moving page (`AuthorPage::moving`: a background video or music) of a loop menu has no still and the post command `LinkPGCN` to itself, so it plays again from its start. Other menus have a still of the timeout and the end action as post commands |
| Script PGC | One menu PGC after the pages for each script, with only pre commands and no cells. The commands of the script end in `LinkPGCN 1` (the router: back to the page in GPRM0) |
| Button | `LinkPGCN` (a menu, a page, the page before or after, the parent, a script), `JumpVTS_TT` (a title or a playlist), `JumpVTS_PTT` (a chapter) or `Exit` (stop) |
| Title PGC | Post command `CallSS VTSM root`. GPRM0 keeps the last menu page, so playback goes back to the calling menu. A menu end action sets GPRM0 to that page first. A title, chapter or playlist end action jumps there. A script end action sets `GPRM1` to the script PGC first. Loop plays the title again and stop exits |
| Playlist PGC | The cells of its titles, one after the other |

`script_commands()` compiles the commands of a script. Script register r*n* is GPRM *n* + 2 and system register s*n* is the operand byte 0x80 + *n*. An assignment becomes one `SetGPRM` with an immediate value or a source register (set operations 1, 3 to 11 of the command table). A jump without a condition becomes the command of its link. A jump with a condition becomes `if (...) Goto` to a line after the end command, and that line holds the command of its link. So a script of *n* commands needs at most 2*n* + 1 commands, and a script holds at most 60 commands (a PGC holds 128). The router needs one line for each page, two lines for each script and one line more, so the pages and two times the scripts must be fewer than 128.

The IFO tables each start on their own sector. The VM commands are 8-byte values that the builders of `vm.hpp` make. `vm::to_string()` gives a readable form for logs and tests.

A cancel stops the authoring with `ErrorCode::conflict`. A missing stream, a stream without NAV packs or a write error stops it with an error.

## Program stream packs

`private_stream_packs()` puts a payload into 2048-byte packs of private stream 1 (ISO/IEC 13818-1 and the public DVD-Video information pages). Each pack has a 14-byte pack header with the SCR and the mux rate, a PES header with the PTS in the first pack only, the sub-stream header of the caller (the sub-stream ID, then any private header), and the payload. A last pack with 1 to 5 free bytes gets stuffing bytes in the PES header; a last pack with 6 or more gets a padding packet (stream `0xBE`). `subpicture_packs()` uses it with the sub-stream ID `0x20` + stream. The DVD-Audio writer uses it with the LPCM sub-stream `0xA0`. It also sets `system_header` (a system header after the first pack header) and `pstd_buffer` (a PES extension with the P-STD buffer size in the first pack). `first_private_pack_room()` gives the payload room of the first pack with these options.

## DVD-Audio

`write_audio_ts()` writes the `AUDIO_TS` folder of a DVD-Audio disc (Dub milestone 8, step 7). The layout comes from the clean-room note `dub/clean-room/dvda-format.md` in the project files. The note comes from the prose and tables of the public "Unofficial DVD-Audio Specification" pages. No code of other DVD-Audio tools was read.

- **Groups**: 1 to 9 groups. Each group is one audio title set with one title. The tracks of the title (1 to 99, and at most 99 on the disc) play without gaps. All tracks of a group have one format: LPCM at 44.1, 48, 88.2, 96, 176.4 or 192 kHz, 16 or 24 bits, mono or stereo, or surround in two channel groups (see below).
- **AOB files**: the audio of a title goes into 2048-byte packs of private stream 1, sub-stream `0xA0`. The first pack has a system header, a P-STD buffer field and an 11-byte LPCM header. The next packs have an 8-byte LPCM header. The header holds the continuity counter (0 to 31), the pointer to the first whole frame (40, 80 or 160 samples for each channel), the sample size, the rate and the channel assignment. A pack with the start of a frame has the PTS of that frame. The PTS of each title starts at 585. The SCR steps by 43,885 (27 MHz) for the first three packs, then follows the audio. The audio is padded with zeros to a whole frame at the end of the title. A new AOB file starts every 524,272 sectors.
- **Samples**: 16-bit samples are big-endian. 24-bit samples go in groups of two sample frames: the high 16 bits of each sample, then the low 8 bits of each sample. The note marks this 24-bit order as not sure.
- **IFO files**: `ATS_NN_0.IFO` (2 sectors) holds the format, the downmix record and the title table with the time and the sectors of each track. `AUDIO_TS.IFO` (3 sectors) holds the title tables of the disc. `AUDIO_PP.IFO` (64 sectors, 8 copies of a 16 KiB block) holds one record for each track with its time, format and absolute sectors. Each IFO file has a `.BUP` copy.
- **Disc order**: `AUDIO_PP.IFO`, `AUDIO_TS.IFO`, `AUDIO_TS.BUP`, then for each group its IFO, its AOB files and its BUP. `AudioTsReport::files` gives this order. The disc image must put the files one after the other, in this order, from `first_sector`, because `AUDIO_PP.IFO` holds absolute sectors. `write_audio_pp()` writes `AUDIO_PP.IFO` again for another `first_sector`, when the image knows where the folder goes.
- **Surround**: `DvdAudioFormat::assignment` sets one of the 21 channel assignments (for example 17: L R C in group 1, LFE Ls Rs in group 2). `sample_rate2` and `bits2` set group 2 to half the rate (of 88.2 or 96 kHz) or to 16 bits when group 1 has 24 bits. `is_valid_dvd_audio_format()` applies the group rules and the 9.6 Mbit/s limit. The LPCM header and the IFO records hold both groups: group 1 in the high nibble, group 2 in the low nibble, then the assignment. A surround title sets bits 19–16 of its category to 1 and has no mix table bit. No written source gives the order of the surround samples, so `DvdAudioFormat::sample_order` selects one of two orders. Each order puts two samples of each channel of a block together: the high 16 bits for the first sample, then for the second, then for 24 bits the low bytes. `dvda_author` (the default) is the order that dvda-author writes, from a black-box study of its output files (section 10 of the clean-room note): the later channels first, in blocks that depend only on the channel count and the sample size. It applies to 3 to 6 channels with both groups at one rate and one size. `channel_groups` is the order of the figures of the Toshiba patent DE69926693T2: a pair of group 1, then a pair of group 2; at half rate, frames 0 and 1 of group 1, frames 0 and 2 of group 2, then frames 2 and 3 of group 1. Other formats always use `channel_groups`. The stream does not record the order, so `read_aob_lpcm()` takes it. The writer takes group 2 from the even frames at half rate, so the caller must filter group 2 first. A check on a player is an open item.
- **Channel groups**: `dvd_audio_channels.hpp` holds the table of channel assignments, the group rules and the mix tables to stereo (6 pairs of coefficients in steps of −0.2 dB). The source is the DVD-Audio book of core (`docs/books/dvd-audio.md`), which comes from written descriptions only. The ATS holds the example mix table of the book.
- **Not written**: menus, still pictures, text, MLP, 20-bit samples, the bit shift of group 2 and CPPM.

`read_aob_lpcm()` reads the LPCM packs of AOB data back into samples. The tests use it, and it refuses MLP. A cancel stops the writer with `ErrorCode::conflict`.

## Layer break

A two-layer disc (DVD-9) uses the opposite track path: layer 0 holds at least half of the sectors, and layer 1 starts on the first sector of an ECC block (a multiple of 16 sectors). A player jumps to layer 1 with a short pause, so the break must be on the first sector of a VOBU of a title.

- `title_break_points()` reads the first sector of each VOBU of the title VOBS from the VOBU address map of a VTS IFO file (`VTS_VOBU_ADMAP`, pointer at 0xE4), and marks the VOBUs that start a cell (`VTS_C_ADT`, pointer at 0xE0). `title_vobs_sector()` gives the start of the title VOBS in the title set (0xC4).
- `choose_layer_break()` takes the points as disc sectors. For each point it finds the padding (0 to 15 empty sectors before the first file) that puts the point on an ECC block. Layer 0 must hold at least half of the sectors and at most the capacity of a layer, and so must layer 1. A cell start comes first, then the point nearest to the middle. The disc image writes the padding with `IsoBuildOptions::data_padding` of `dc_fs`, because the files of `VIDEO_TS` must stay one after the other.

## Import of a VIDEO_TS folder

`import_video_ts()` opens a `VIDEO_TS` folder (or the folder that holds it) as a project (Dub milestone 7, step 10). It reads the IFO files with the readers of `ifo.hpp`. When an IFO file cannot be read, it reads the BUP copy. The layouts come from the public DVD-Video information pages (dvd.sourceforge.net).

- **Titles**: each title of the title table becomes a title with one clip. Each chapter starts at its program: the time of the cells before the first cell of the program. A chapter in another PGC is left out with a note.
- **Menus**: each menu PGC with cells (the video manager menus first, then the menus of each title set) becomes a menu with one page. The menu is named by its type: Title menu, Root menu, Chapter menu and the others. A cell with an infinite still, or a menu shorter than 1 s, is a still menu.
- **Buttons**: the highlight of the first NAV pack of the first cell gives the buttons. Each button gets its rectangle (from 720 × 480 or 720 × 576 pixels), its neighbours and the link of its command. The colours of button group 1 give colour set 1 (selected) and colour set 2 (activated), from the PGC palette.
- **Links**: Exit, JumpTT, JumpVTS_TT, JumpVTS_PTT, JumpSS and CallSS to a menu, LinkPGCN, and the LinkSIns codes TopCell, TopPG and TopPGC (loop) and NextPGC, PrevPGC and GoUpPGC. A link to a PGC without cells (commands only, for example the menu router of a Dub disc) follows the first link of that PGC that has no condition.
- **Not imported**: register commands, conditions and compound commands. Each gives a note in `DvdImport::notes`, and the button or end action gets no link. Angle blocks and the menus of other languages are not read.

The video stays in the VOB files. For each title and menu, `ImportedStream` gives the parts of the VOB files (`VobSpan`, split at the 1 GiB file ends) and the file name that the clip or the background names. The caller copies the parts into one program stream, and makes a picture of a still menu. Only discs that Dub authored were tested; real discs are an open item. When the PCI has two or three button groups, each group is taken to have 36 / groups button slots (the public pages do not say this).

## Tests and benchmarks

The tests make projects with each kind of part, check each rule, write and read project files, and play a disc with menus, chapters, pages and a playlist in the player. `BM_CheckProject` checks a project with 99 titles of 99 chapters and 20 menus of 36 buttons (the editor runs the check after each change). `BM_ProjectJsonRoundTrip` writes and reads the same project. The script tests read and write each command and link of the text view, report bad lines, keep scripts in the project file, check the script rules, and run assignments, conditions, start scripts, the return to the last page and a loop in the player. `BM_ParseScript` parses a script of 60 commands (the text view parses after each key) and `BM_RunScript` runs it in the player.

The script authoring tests compile each kind of command, check the router, the start script, the script PGC, the title end action and the first play in the IFO files, and check the set and compare bytes of the new VM commands. CI plays a sample disc with a script button: the script copies a register, reads system register 8 (the button), compares two registers, then plays chapter 3; the playlist ends in a script that goes back to the menu through the router. The authoring tests use synthetic program streams (`tests/synthetic_stream.hpp`) with the pack layout of the FFmpeg DVD muxer. They check the scan, the search pointers, the VM command bytes, the sub-picture run-length code, the PGC layout, the palette and a full `VIDEO_TS` folder (the title table, the title set sectors, the router PGC, the NAV packs and the highlight). `BM_ScanProgramStream` scans a stream of 2000 VOBUs, `BM_FillNavPacks` fills the NAV packs of the same stream and `BM_EncodeSubpicture` codes a menu highlight with 36 buttons. The program stream tests check the bytes of the pack header, the split of a payload over packs with a sub-stream header and a PTS in the first pack, and the stuffing (1 to 5 bytes left) or the padding packet (6 or more) at the end. `BM_PrivateStreamPacks` packs 1 MB of audio. The DVD-Audio tests write and read back 16-bit and 24-bit stereo, 24-bit mono, 5.1 with two groups at one rate, 5.1 with a half-rate 16-bit group 2 and 16-bit quadraphonic over track and pack boundaries, check the bytes of the first surround unit in each order (the dvda-author order gives the bytes that dvda-author writes for 16-bit and 24-bit 5.1 and 16-bit 5.0) and the surround header and IFO bytes (with a 24-bit sample pair that spans two tracks), check the bytes of the first and second packs (the system header, the P-STD field, the LPCM headers, the continuity counter and the SCR step), check the IFO identifiers, the file order and sizes, the absolute sectors in `AUDIO_PP.IFO` (also after `write_audio_pp()`) and the BUP copies, and check the refusals. `BM_WriteAudioTs` writes 10 s of 24-bit stereo at 96 kHz, and `BM_WriteAudioTsSurround` writes 10 s of 5.1 (96 kHz 24 bits with group 2 at 48 kHz 16 bits). The channel group tests check the 21 assignments, the group rules and the bytes of the mix table. FFmpeg reads the `0xA0` sub-stream of an AOB as MLP, so it cannot check the LPCM; a check on a player is an open item. The layer break tests read the points of a VTS IFO file and choose breaks with padding, cell starts and full layers. The layer break runs once for each disc, so it has no benchmark. The import tests read back the IFO files that the writers make (title sets with menus, chapters, cell tables, VOBU maps and time maps, and a video manager with three titles in two title sets), refuse damaged files, read the highlight of an authored menu, and import an authored disc: the titles and chapters, the menus with their buttons, neighbours and links (title, chapter and the end of a title through the router), the first play, the colour sets and the VOB parts. They also read the BUP copy of a damaged IFO. `BM_ReadTitleSetIfo` reads a title set with 99 titles of 99 chapters.

CI also plays real discs (`tools/dvd_check.py`, Linux). The ffmpeg program encodes a menu and two titles with its DVD target, for NTSC and for PAL. `dc_dvd_sample` authors a folder with three menu buttons (a title, a chapter and a playlist). lsdvd (libdvdread) must read the three titles, their video and audio and the chapters. A small program with the public libdvdnav API (`tools/dvd_nav_check.c`) plays the folder as a DVD player, once for each button. Each button must play its title, chapter or playlist, and the playback must come back to the menu. The menu of the sample is a moving menu, so the program presses the button while the menu plays and the menu plays again at its end. ffmpeg, lsdvd and libdvdnav are black boxes: their source was not read.
