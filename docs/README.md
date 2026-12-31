# DeckCast core documentation

| Document | Contents |
| --- | --- |
| [about.md](about.md) | The About box of the programs: the components, the licences and the notices, made at build time |
| [app-icons.md](app-icons.md) | The app icons of the programs: the `.ico`, `.icns` and hicolor files, and `dc_add_app_icon` |
| [file-types.md](file-types.md) | The file types of the programs: double click and "Open with" on Windows, macOS and Linux, and `dc_add_file_types` |
| [architecture.md](architecture.md) | The libraries, their layers and the rules between them |
| [kits.md](kits.md) | The kits: the groups of libraries, which kit can use which, and how the build checks it |
| [benchmarks.md](benchmarks.md) | How to write, run and compare benchmarks |
| [building.md](building.md) | How to build core and run the tests |
| [ci-test-selection.md](ci-test-selection.md) | How CI selects the tests and the black-box checks of a pull request, and when it runs all of them |
| [kiosk.md](kiosk.md) | How to lock down a guest terminal: the keys that the program stops, the Windows policies and registry keys, the macOS profile and the Linux settings |
| [contributing.md](contributing.md) | Code rules, documentation rules and clean-room rules |
| [cla/README.md](cla/README.md) | The contributor licence agreement and how to sign it |
| [books/README.md](books/README.md) | The disc books: our own descriptions of the CD formats (Red, Yellow, Green, Orange, White, Blue, Beige, Scarlet) and the DVD formats (read-only, recordable, file system, DVD-Video, DVD-Audio, DVD-VR) |
| [specs/asset-storage.md](specs/asset-storage.md) | The asset storage specification: storages, mounts, replicas, resolve, copies, caches and deployments |
| [specs/removable-drives.md](specs/removable-drives.md) | Removable drives in a DJ set: the drive watcher, tracks that go offline and come back, guest drives, and decks that keep the track in memory |
| [specs/mix-assist.md](specs/mix-assist.md) | Mix assist in Air and Floor: sync, phase lock, suggested cue points and loops without vocals |
| [specs/disc-storage.md](specs/disc-storage.md) | A plan: the `dc_fs` library for file system readers and builders, disc and disk images, file system forensics (deleted files, hidden and overwritten sessions, lost files), folder detection and removable drives, and window parts for Dub and the other programs |
| [specs/dsd.md](specs/dsd.md) | A plan: DSD audio in core: DSF and DSDIFF files, DSD to PCM, DoP, PCM to DSD and SACD images |
| [specs/hi-res-mastering.md](specs/hi-res-mastering.md) | A plan: HDCD decode and encode, DSD and SACD masters (DSDIFF Edited Master, DST, Scarlet Book images) and DVD-Audio discs |
| [specs/ddp.md](specs/ddp.md) | An open description of DDP 2.00 compatible filesets for audio CD replication: DDPID, map stream, PQ, main data, CD-TEXT and checksum files |
| [specs/visuals.md](specs/visuals.md) | The visual output specification: layers, audio features, browser layers with a JavaScript API, MilkDrop layers, FFGL plugins, Vox crowd displays, themes, outputs and engine licences |
| [licensing.md](licensing.md) | The GPL licence, the commercial licence and the dependency rules |
| [modules/analysis.md](modules/analysis.md) | The `dc_analysis` library: loudness, ReplayGain, waveform data, tempo, beat grid, key, vocals, structure, cue and loop suggestions and beat matching |
| [modules/assets.md](modules/assets.md) | The `dc_assets` library: hosts, storages, mounts, assets, files, replicas, resolve, hashes, scans, copies, the cache policy and the links of library tracks |
| [modules/audio.md](modules/audio.md) | The `dc_audio` library: playback devices, the player and the mixer |
| [modules/base.md](modules/base.md) | The `dc_base` library |
| [modules/cd.md](modules/cd.md) | The `dc_cd` library: MMC commands, TOC, Q sub-channel, CD-TEXT, disc IDs, AccurateRip, CRCs, secure ripping, disc writing (disc at once and track at once), PQ sheets, read-back verification, disc copies and DDP filesets |
| [modules/fs.md](modules/fs.md) | The `dc_fs` library: block sources (image files, memory, ranges), the ISO 9660 and Joliet reader and builder, and the SACD image reader |
| [modules/fs_jobs.md](modules/fs_jobs.md) | The `dc_fs_jobs` library: disc image conversion, data images from files, checksum files, writes to USB drives, images of drives and the image browser, with progress and cancel |
| [modules/disc_jobs.md](modules/disc_jobs.md) | The `dc_disc_jobs` library: identify a disc, rip an album, write discs and copy a CD |
| [modules/control.md](modules/control.md) | The `dc_control` library: MIDI messages, HID controllers, mapping presets, the import of rekordbox mapping files and Serato MIDI presets, the mapper (layers, soft takeover, 14-bit controls, NRPN and encoders), MIDI learn, controller lights, MIDI and HID devices, the controller hub, MIDI clock and MIDI time code |
| [modules/db.md](modules/db.md) | The `dc_db` library: one database API, SQLite, migrations and a connection pool |
| [modules/backup.md](modules/backup.md) | The `dc_backup` library: backup schedules with time zones, retention and the encryption of archives |
| [modules/db-archive.md](modules/db-archive.md) | The portable database archive of `dc_db`: format, export, import and restore test |
| [modules/dsp.md](modules/dsp.md) | The `dc_dsp` library: gain, fades, crossfader, filters, equaliser, linear-phase FIR filters, meters, loudness, FFT, dynamics and dither |
| [modules/fx.md](modules/fx.md) | The `dc_fx` library: DJ effects (filter, echo, reverb, flanger, phaser, gate, bitcrusher and beat roll) with tempo sync, and the effect unit |
| [modules/formats.md](modules/formats.md) | The `dc_formats` library: WAV, AIFF, CUE sheets and M3U8 playlists |
| [modules/library.md](modules/library.md) | The `dc_library` library: tracks, playlists, crates, cue points, beat grids, history, search and song requests |
| [modules/exchange.md](modules/exchange.md) | The `dc_exchange` library: import and export of playlist files, rekordbox XML, Serato, SAM Broadcaster, Karma, Mp3tag and EAC |
| [modules/broadcast.md](modules/broadcast.md) | The `dc_broadcast` library: the schedule, the clockwheels, the rundown, the as-run log, the alarms, the campaigns, the recordings, the messages, the scripts, the triggers, the broadcast delay, the guests, the emergency alerts, the captions, the advert markers and the reports of a station, which Air, Roll and Backline share |
| [modules/broadcast_ui.md](modules/broadcast_ui.md) | The `dc_broadcast_ui` library: the rundown, the schedule, the day log and the clockwheels on the screen, which Air and Roll share |
| [modules/venue.md](modules/venue.md) | The `dc_venue` library: the plan of a night in a venue and its singers, filler music, guest mode and the rules of the guest page, which Floor and Vox share |
| [modules/venue_screens.md](modules/venue_screens.md) | The `dc_venue_screens` library: what the screens of a venue show, and the server that sends it to them |
| [modules/venue_web.md](modules/venue_web.md) | The `dc_venue_web` library: the web page on which guests ask for songs, sign up to sing and send messages from a phone |
| [modules/venue_ui.md](modules/venue_ui.md) | The `dc_venue_ui` library: the screens that Floor and Vox share. The page of the night, filler music, guest mode, the page of the screens in the room, and the staff page for the phones of the guests |
| [modules/mastering.md](modules/mastering.md) | The `dc_mastering` library: the mastering chain for tracks and albums, with minimum-phase or linear-phase EQ, and the export of an album to a DDP master |
| [modules/dvd.md](modules/dvd.md) | The `dc_dvd` library: the project of a DVD-Video disc (menus, titles, chapters and playlists), its rules check, its project file, the menu player and the authoring of the VIDEO_TS folder |
| [modules/sacd.md](modules/sacd.md) | The `dc_sacd` library: the project of an SACD album (discs, areas, clips, tracks, index points and text), its rules check, its project file, the render of its areas and the SACD image writer |
| [modules/vcd.md](modules/vcd.md) | The `dc_vcd` library: the model of a Video CD or Super Video CD with its playback control, the reader of MPEG program streams, the tables of the disc and the writer of its raw sectors |
| [modules/minidisc.md](modules/minidisc.md) | The `dc_minidisc` library: MiniDisc titles and groups, the UTOC, the track layout of a disc, AEA (ATRAC1) files and the NetMD USB protocol |
| [modules/analog.md](modules/analog.md) | The `dc_analog` library: LaserDisc and tape captures. The decoder for the raw capture of a LaserDisc, a VHS tape or an S-VHS tape, the reader of the file sets of ld-decode and vhs-decode, the colour decoder, the decoder of the digital track, and the export of the video, the sound and a disc image |
| [modules/media.md](modules/media.md) | The `dc_media` library: decode and encode audio files with FFmpeg, and the encode queue |
| [modules/stems.md](modules/stems.md) | The `dc_stems` library: AI stem separation with HT-Demucs and MDX-Net models on ONNX Runtime |
| [modules/tags.md](modules/tags.md) | The `dc_tags` library: read and write the tags of audio files with TagLib, and read the Serato DJ data in the tags |
| [modules/obs.md](modules/obs.md) | The `dc_obs` library: control OBS Studio over obs-websocket 5 (scenes, stream, record, inputs, text sources and events), and a WebSocket client |
| [modules/object.md](modules/object.md) | The `dc_object` library: the S3 client (AWS Signature Version 4, objects, multipart uploads, lists, presigned URLs) and credential profiles |
| [modules/ndi.md](modules/ndi.md) | The `dc_ndi` library: NDI senders, finders and receivers, the program output and input (audio, video and now playing), loaded at run time |
| [modules/net.md](modules/net.md) | The `dc_net` library: HTTP with libcurl, rate limits, metadata from MusicBrainz, the Cover Art Archive, Discogs and LRCLIB, and the search for programs on the local network |
| [modules/client.md](modules/client.md) | The `dc_client` library: the link of a program to a DeckCast server, the connection of a screen to its program with the messages, and the errors of the APIs |
| [modules/server.md](modules/server.md) | The `dc_server` library: the web server of the programs with its routes, roles, tokens and settings, and the control of the screens |
| [modules/testing.md](modules/testing.md) | The `dc_testing` helpers for tests |
| [modules/ui.md](modules/ui.md) | The `dc_ui` toolkit: theme, text, widget tree, layout, input, focus, widgets and golden-image tests |
| [modules/app.md](modules/app.md) | The `dc_app` library: the start of a program, commands with hot keys, menus, the main window and its pages, the movable panels and views, the settings window, and the screen lock |
