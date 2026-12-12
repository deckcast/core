# CD+EG and CD+MIDI test vectors

These files come from the clean-room work for CD+EG and CD+MIDI (`dub/clean-room/cd-subcode-vectors` in the DeckCast project files). A generator made them from the format description, without code from other readers. `subcode_modes_test.cpp` uses them.

| File | Contents |
| --- | --- |
| `NAME.rw96` | The raw R-W sub-channel, 96 bytes for each sector, interleaved (the swap, then the delay). Bits 7 and 6 are 0. |
| `NAME.packs.cdg` | The same packs, de-interleaved, 24 bytes each: the `.cdg` form. |
| `NAME.expect.mid` | The Standard MIDI File that a reader must make: format 0, 300 ticks for each quarter note, 1 000 000 µs for each quarter note. |

| Vector | What it tests |
| --- | --- |
| `v1_eg_1plane` | The CD+EG 1-plane state: the 256-colour table, the activation by memory control, and fonts in both memories. |
| `v2_eg_2plane_mix` | The CD+EG 2-plane state: two pictures and tables, the additive mix, and item 2 packs that the state ignores. |
| `v3_midi` | CD+MIDI: running status, a SysEx in two packs, and a real-time byte inside a message. |
| `v4_eg_midi_mixed` | The `v1` picture with MIDI packs. One raw symbol is changed, so pack 412 has bad parity. |

The test expectations (memory hashes, colour tables, MIDI bytes) are from the `.expect.json` files of the clean-room folder.
