/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (C) 2026 The DeckCast authors */

/* dvd_nav_check: plays a VIDEO_TS folder with the public API of libdvdnav (a black box, as a DVD player) and prints
 * what happens, one event on each line. On the first menu still, or the first NAV pack of a moving menu with
 * buttons, it prints the buttons of the highlight, then it activates a button. It stops when the playback comes back to a menu after a title, at the end of the disc or after
 * a limit of blocks. tools/dvd_check.py reads the lines.
 *
 * Usage: dvd_nav_check FOLDER BUTTON
 *
 * Lines:
 *   titles N PARTS               the titles and the chapters of title 1
 *   button N X0 Y0 X1 Y1 UP DOWN LEFT RIGHT   one button of the menu highlight
 *   menu-cell CELL               a cell of a menu
 *   title-cell TITLE PART CELL   a cell of a title
 *   back-in-menu                 the menu shows again after a title
 *   stop                         the end of the disc
 *   error MESSAGE                libdvdnav gave an error
 */

#include <dvdnav/dvdnav.h>

#include <stdio.h>
#include <stdlib.h>

/** Prints the buttons of the highlight of the current menu VOBU. Gives the number of buttons. */
static int print_buttons(dvdnav_t* nav) {
    pci_t* pci = dvdnav_get_current_nav_pci(nav);
    int count = pci->hli.hl_gi.btn_ns;
    for (int b = 0; b < count; ++b) {
        btni_t* button = &pci->hli.btnit[b];
        printf("button %d %u %u %u %u %u %u %u %u\n", b + 1, button->x_start, button->y_start, button->x_end,
               button->y_end, button->up, button->down, button->left, button->right);
    }
    return count;
}

/** Opens the folder and plays it. Gives 0 when the playback ends as expected and 1 on an error. */
int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: dvd_nav_check FOLDER BUTTON\n");
        return 2;
    }
    dvdnav_t* nav = NULL;
    if (dvdnav_open(&nav, argv[1]) != DVDNAV_STATUS_OK) {
        printf("error open\n");
        return 1;
    }
    int32_t titles = 0;
    int32_t parts = 0;
    dvdnav_get_number_of_titles(nav, &titles);
    dvdnav_get_number_of_parts(nav, 1, &parts);
    printf("titles %d %d\n", titles, parts);
    const int button = atoi(argv[2]);
    int pressed = 0;
    int title_cells = 0;
    static uint8_t block[2048];
    for (long i = 0; i < 1000000; ++i) {
        int32_t event = 0;
        int32_t length = 0;
        if (dvdnav_get_next_block(nav, block, &event, &length) != DVDNAV_STATUS_OK) {
            printf("error %s\n", dvdnav_err_to_string(nav));
            dvdnav_close(nav);
            return 1;
        }
        switch (event) {
            case DVDNAV_STILL_FRAME:
                if (!pressed && dvdnav_is_domain_vtsm(nav)) {
                    print_buttons(nav);
                    dvdnav_button_select_and_activate(nav, dvdnav_get_current_nav_pci(nav), button);
                    pressed = 1;
                } else {
                    dvdnav_still_skip(nav);
                }
                break;
            case DVDNAV_NAV_PACKET:
                /* A moving menu has no still: press the button while it plays, as a viewer does. */
                if (!pressed && dvdnav_is_domain_vtsm(nav) &&
                    dvdnav_get_current_nav_pci(nav)->hli.hl_gi.btn_ns > 0) {
                    print_buttons(nav);
                    dvdnav_button_select_and_activate(nav, dvdnav_get_current_nav_pci(nav), button);
                    pressed = 1;
                }
                break;
            case DVDNAV_WAIT: dvdnav_wait_skip(nav); break;
            case DVDNAV_CELL_CHANGE: {
                dvdnav_cell_change_event_t* cell = (dvdnav_cell_change_event_t*)block;
                if (dvdnav_is_domain_vtsm(nav) || dvdnav_is_domain_vmgm(nav)) {
                    if (title_cells > 0) {
                        printf("back-in-menu\n");
                        dvdnav_close(nav);
                        return 0;
                    }
                    printf("menu-cell %d\n", cell->cellN);
                } else {
                    int32_t title = 0;
                    int32_t part = 0;
                    dvdnav_current_title_info(nav, &title, &part);
                    printf("title-cell %d %d %d\n", title, part, cell->cellN);
                    ++title_cells;
                }
                break;
            }
            case DVDNAV_STOP:
                printf("stop\n");
                dvdnav_close(nav);
                return 0;
            default: break;
        }
    }
    printf("error limit\n");
    dvdnav_close(nav);
    return 1;
}
