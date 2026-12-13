// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// mirage_check: opens a disc image with libmirage (CDemu) and writes one line for each track, in the same form as
// "dc_disc_image tracks": the number, "audio" or "data", the start (index 1), the end and the FNV-1a 64-bit hash of
// the user data that libmirage gives for each sector from the start to the end. CI uses it as a black box to check
// the image files that DeckCast writes. Only the public API of libmirage is used.
//
// Usage: mirage_check IMAGE...
// With MIRAGE_CHECK_DEBUG set in the environment, libmirage writes its parser messages to stdout.

#include <mirage/mirage.h>

#include <stdio.h>
#include <stdlib.h>

/// Writes the message of an error and frees it. Gives 1, the exit code of a failure.
static int report(const char* what, GError* error) {
    fprintf(stderr, "%s: %s\n", what, error != NULL ? error->message : "unknown error");
    if (error != NULL) {
        g_error_free(error);
    }
    return 1;
}

/// Hashes the user data of the sectors from start to end with FNV-1a (64 bits).
static int hash_sectors(MirageDisc* disc, gint start, gint end, guint64* hash) {
    *hash = 0xCBF29CE484222325ULL;
    for (gint address = start; address < end; ++address) {
        GError* error = NULL;
        MirageSector* sector = mirage_disc_get_sector(disc, address, &error);
        if (sector == NULL) {
            return report("mirage_disc_get_sector", error);
        }
        const guint8* data = NULL;
        gint length = 0;
        if (!mirage_sector_get_data(sector, &data, &length, &error)) {
            g_object_unref(sector);
            return report("mirage_sector_get_data", error);
        }
        for (gint i = 0; i < length; ++i) {
            *hash = (*hash ^ data[i]) * 0x100000001B3ULL;
        }
        g_object_unref(sector);
    }
    return 0;
}

/// Opens the image and writes the line of each track.
int main(int argc, char** argv) {
    if (argc < 2) {
        fputs("Usage: mirage_check IMAGE...\n", stderr);
        return 2;
    }
    GError* error = NULL;
    if (!mirage_initialize(&error)) {
        return report("mirage_initialize", error);
    }
    MirageContext* context = g_object_new(MIRAGE_TYPE_CONTEXT, NULL);
    if (getenv("MIRAGE_CHECK_DEBUG") != NULL) {
        mirage_context_set_debug_domain(context, "mirage_check");
        mirage_context_set_debug_mask(context, 0xFFFF);
        mirage_context_set_debug_to_stdout(context, TRUE);
    }
    MirageDisc* disc = mirage_context_load_image(context, argv + 1, &error);
    if (disc == NULL) {
        return report("mirage_context_load_image", error);
    }
    const gint tracks = mirage_disc_get_number_of_tracks(disc);
    for (gint i = 0; i < tracks; ++i) {
        MirageTrack* track = mirage_disc_get_track_by_index(disc, i, &error);
        if (track == NULL) {
            return report("mirage_disc_get_track_by_index", error);
        }
        const gint layout_start = mirage_track_layout_get_start_sector(track);
        const gint start = layout_start + mirage_track_get_track_start(track);
        const gint end = layout_start + mirage_track_layout_get_length(track);
        const gboolean audio = mirage_track_get_sector_type(track) == MIRAGE_SECTOR_AUDIO;
        guint64 hash = 0;
        if (hash_sectors(disc, start, end, &hash) != 0) {
            return 1;
        }
        printf("%d %s %d %d %016llx\n", mirage_track_layout_get_track_number(track), audio ? "audio" : "data", start,
               end, (unsigned long long)hash);
        g_object_unref(track);
    }
    g_object_unref(disc);
    g_object_unref(context);
    mirage_shutdown(NULL);
    return 0;
}
