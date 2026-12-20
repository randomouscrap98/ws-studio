#pragma bank 255

#include "scroll.h"

#include <string.h>

#include "system.h"
#include "actor.h"
#include "camera.h"
#include "data_manager.h"
#include "game_time.h"
#include "math.h"
#include "fade_manager.h"
#include "parallax.h"
#include "palette.h"

#ifdef __ia16__
#include "hal.h"
#endif

// put submap of a large map to screen
void set_bkg_submap(UINT8 x, UINT8 y, UINT8 w, UINT8 h, const unsigned char FAR *map, UINT8 map_w) OLDCALL;

void scroll_queue_row(UBYTE x, UBYTE y);
void scroll_queue_col(UBYTE x, UBYTE y);
void scroll_load_pending_row(void);
void scroll_load_pending_col(void);
void scroll_load_row(UBYTE x, UBYTE y);
void scroll_load_col(UBYTE x, UBYTE y, UBYTE height);
void scroll_render_rows(INT16 scroll_x, INT16 scroll_y, BYTE row_offset, BYTE n_rows);
UBYTE scroll_viewport(parallax_row_t * port);

INT16 scroll_x;
INT16 scroll_y;
INT16 draw_scroll_x;
INT16 draw_scroll_y;
UINT16 scroll_x_min;
UINT16 scroll_y_min;
UINT16 scroll_x_max;
UINT16 scroll_y_max;
BYTE scroll_offset_x;
BYTE scroll_offset_y;
UBYTE pending_h_x, pending_h_y;
UBYTE pending_h_i;
UBYTE pending_w_x, pending_w_y;
UBYTE pending_w_i;
INT16 current_row, new_row;
INT16 current_col, new_col;

#ifdef __ia16__
INT16 scroll_center_x;
INT16 scroll_center_y;
#endif

static FASTUBYTE _save_bank;

void scroll_init(void) BANKED {
    draw_scroll_x   = 0;
    draw_scroll_y   = 0;
    scroll_x_min    = 0;
    scroll_y_min    = 0;
    scroll_x_max    = 0;
    scroll_y_max    = 0;
    scroll_offset_x = 0;
    scroll_offset_y = 0;
#ifdef __ia16__
    scroll_center_x = 0;
    scroll_center_y = 0;
#endif
    scroll_reset();
}

#ifdef __ia16__
/* A scene smaller than the screen is centred; its source origin stays at 0
 * and scroll_center_* holds the distance to the hardware scroll position.
 * The bounds themselves are the raw, screen-independent rectangle that the
 * compiler emits (see scroll_update for the screen-size subtraction). */
void scroll_set_center(UINT16 image_w, UINT16 image_h) {
    scroll_center_x = (image_w < hal_screen_w_px)
        ? (INT16)((hal_screen_w_px - image_w) >> 1)
        : 0;
    scroll_center_y = (image_h < hal_screen_h_px)
        ? (INT16)((hal_screen_h_px - image_h) >> 1)
        : 0;
}
#endif

void scroll_reset(void) BANKED {
    pending_w_i     = 0;
    pending_h_i     = 0;
    scroll_x        = 0x7FFF;
    scroll_y        = 0x7FFF;

    game_time       = 0; // was in scroll_render_rows() - that is insane, here is not the best place either
}

void scroll_update(void) BANKED {
    INT16 x, y;
    UINT16 x_max, y_max;
    UBYTE render = FALSE;

    /* scroll_x_max/scroll_y_max are the raw right/bottom edges emitted by
     * the compiler; the visible scroll range ends one screen earlier. */
    x_max = (scroll_x_max > SCREENWIDTH) ? scroll_x_max - SCREENWIDTH : 0;
    y_max = (scroll_y_max > SCREENHEIGHT) ? scroll_y_max - SCREENHEIGHT : 0;
    if (x_max < scroll_x_min) x_max = scroll_x_min;
    if (y_max < scroll_y_min) y_max = scroll_y_min;

    x = SUBPX_TO_PX(camera_x) - (SCREENWIDTH >> 1);
    y = SUBPX_TO_PX(camera_y) - (SCREENHEIGHT >> 1);

    if ((x & 0x8000u) || (x < scroll_x_min)) {  // check for negative signed bit
        x = scroll_x_min;
    } else if (x > x_max) {
        x = x_max;
    }
    if ((y & 0x8000u) || (y < scroll_y_min)) {
        y = scroll_y_min;
    } else if (y > y_max) {
        y = y_max;
    }

    current_col = PX_TO_TILE(scroll_x);
    current_row = PX_TO_TILE(scroll_y);
    new_col = PX_TO_TILE(x);
    new_row = PX_TO_TILE(y);

    scroll_x = x;
    scroll_y = y;
#ifdef __ia16__
    draw_scroll_x = x + scroll_offset_x - scroll_center_x;
    draw_scroll_y = y + scroll_offset_y - scroll_center_y;
#else
    draw_scroll_x = x + scroll_offset_x;
    draw_scroll_y = y + scroll_offset_y;
#endif

#ifdef __ia16__
    /* Set the hardware scroll before the viewport early-returns.  In a
     * horizontal parallax scene the line-match ISR owns screen 1's scroll;
     * writing it here from the frame loop can land inside the first band and
     * overwrite that band's scroll until the next line match. */
    if (scene_LCD_type != LCD_parallax ||
        hal_orientation() == HAL_ORIENTATION_VERTICAL)
        hal_scroll_to(draw_scroll_x, draw_scroll_y);
#endif

    if (scroll_viewport(parallax_rows)) return;
    if (scroll_viewport(parallax_rows + 1)) return;
    scroll_viewport(parallax_rows + 2);
}

UBYTE scroll_viewport(parallax_row_t * port) {
    if (port->next_y) {
        // one of upper parallax slices
        UINT16 shift_scroll_x;
        if (port->shift == 127) {
            shift_scroll_x = 0;
        } else if (port->shift < 0) {
            shift_scroll_x = draw_scroll_x << (-port->shift);
        } else {
            shift_scroll_x = draw_scroll_x >> port->shift;
        }

        port->shadow_scx = shift_scroll_x;
        UBYTE shift_col = PX_TO_TILE(shift_scroll_x);

        // If column is +/- 1 just render next column
        if (current_col == new_col - 1) {
            // Render right column
            UBYTE x = shift_col - SCREEN_PAD_LEFT + SCREEN_TILE_REFRES_W - 1;
            scroll_load_col(x, port->start_tile, port->tile_height);
        } else if (current_col == new_col + 1) {
            // Render left column
            UBYTE x = MAX(0, shift_col - SCREEN_PAD_LEFT);
            scroll_load_col(x, port->start_tile, port->tile_height);
        } else if (current_col != new_col) {
            // If column differs by more than 1 render entire viewport
            scroll_render_rows(shift_scroll_x, 0, port->start_tile, port->tile_height);
        }
        return FALSE;
    } else {
        // last parallax slice OR no parallax
        port->shadow_scx = draw_scroll_x;

        // If column is +/- 1 just render next column
        if (current_col == new_col - 1) {
            // Queue right column
            UBYTE x = new_col - SCREEN_PAD_LEFT + SCREEN_TILE_REFRES_W - 1;
            UBYTE y = MAX(0, MAX((new_row - SCREEN_PAD_TOP), port->start_tile));
            UBYTE full_y = MAX(0, (new_row - SCREEN_PAD_TOP));
            scroll_queue_col(x, y);
            activate_actors_in_col(x, full_y);
        } else if (current_col == new_col + 1) {
            // Queue left column
            UBYTE x = MAX(0, new_col - SCREEN_PAD_LEFT);
            UBYTE y = MAX(0, MAX((new_row - SCREEN_PAD_TOP), port->start_tile));
            UBYTE full_y = MAX(0, (new_row - SCREEN_PAD_TOP));
            scroll_queue_col(x, y);
            activate_actors_in_col(x, full_y);
        } else if (current_col != new_col) {
            // If column differs by more than 1 render entire screen
            scroll_render_rows(draw_scroll_x, draw_scroll_y, ((scene_LCD_type == LCD_parallax) ? port->start_tile : -SCREEN_PAD_TOP), SCREEN_TILE_REFRES_H);
            return TRUE;
        } else if (pending_h_i) {
            scroll_load_pending_col();
        }

        // If row is +/- 1 just render next row
        if (current_row == new_row - 1) {
            // Queue bottom row
            UBYTE x = MAX(0, new_col - SCREEN_PAD_LEFT);
            UBYTE y = new_row - SCREEN_PAD_TOP + SCREEN_TILE_REFRES_H - 1;
            scroll_queue_row(x, y);
            activate_actors_in_row(x, y);
        } else if (current_row == new_row + 1) {
            // Queue top row
            UBYTE x = MAX(0, new_col - SCREEN_PAD_LEFT);
            UBYTE y = MAX(port->start_tile, new_row - SCREEN_PAD_TOP);
            scroll_queue_row(x, y);
            activate_actors_in_row(x, y);
        } else if (current_row != new_row) {
            // If row differs by more than 1 render entire screen
            scroll_render_rows(draw_scroll_x, draw_scroll_y, ((scene_LCD_type == LCD_parallax) ? port->start_tile : -SCREEN_PAD_TOP), SCREEN_TILE_REFRES_H);
            return TRUE;
        } else if (pending_w_i) {
            scroll_load_pending_row();
        }

        return TRUE;
    }
}

void scroll_repaint(void) BANKED {
    scroll_reset();
    scroll_update();
}

void scroll_render_rows(INT16 scroll_x, INT16 scroll_y, BYTE row_offset, BYTE n_rows) {
    // Clear pending rows/ columns
    pending_w_i = 0;
    pending_h_i = 0;

#ifdef __ia16__
    UBYTE x = MAX(0, PX_TO_TILE(scroll_x + scroll_center_x) - SCREEN_PAD_LEFT);
    UBYTE y = MAX(0, PX_TO_TILE(scroll_y + scroll_center_y) + row_offset);
#else
    UBYTE x = MAX(0, PX_TO_TILE(scroll_x) - SCREEN_PAD_LEFT);
    UBYTE y = MAX(0, PX_TO_TILE(scroll_y) + row_offset);
#endif

    for (BYTE i = 0; i != n_rows && y != image_tile_height; ++i, y++) {
        scroll_load_row(x, y);
        activate_actors_in_row(x, y);
    }
}

void scroll_queue_row(UBYTE x, UBYTE y) {
    while (pending_w_i) {
        // If previous row wasn't fully rendered
        // render it now before starting next row
        scroll_load_pending_row();
    }

    // Don't queue rows past image height
    if (y >= image_tile_height) {
        return;
    }

    pending_w_x = x;
    pending_w_y = y;
    pending_w_i = SCREEN_TILE_REFRES_W;
}

void scroll_queue_col(UBYTE x, UBYTE y) {
    while (pending_h_i) {
        // If previous column wasn't fully rendered
        // render it now before starting next column
        scroll_load_pending_col();
    }

    pending_h_x = x;
    pending_h_y = y;
    pending_h_i = MIN(SCREEN_TILE_REFRES_H, image_tile_height - y);
}

/* Update pending (up to 5) rows */
void scroll_load_pending_row(void) NONBANKED {
    _save_bank = CURRENT_BANK;
    UBYTE width = MIN(pending_w_i, PENDING_BATCH_SIZE);

#ifdef CGB
    if (_is_CGB) {  // Color Row Load
        SWITCH_ROM(image_attr_bank);
        set_bkg_submap_attributes(pending_w_x, pending_w_y, width, 1, image_attr_ptr, image_tile_width);
    }
#endif
    // DMG Row Load
    SWITCH_ROM(image_bank);
    set_bkg_submap(pending_w_x, pending_w_y, width, 1, image_ptr, image_tile_width);

    pending_w_x += width;
    pending_w_i -= width;

    SWITCH_ROM(_save_bank);
}


void scroll_load_row(UBYTE x, UBYTE y) NONBANKED {
    _save_bank = CURRENT_BANK;

#ifdef CGB
    if (_is_CGB) {  // Color Column Load
        SWITCH_ROM(image_attr_bank);
        set_bkg_submap_attributes(x, y, SCREEN_TILE_REFRES_W, 1, image_attr_ptr, image_tile_width);
    }
#endif
    // DMG Row Load
    SWITCH_ROM(image_bank);
    set_bkg_submap(x, y, MIN(SCREEN_TILE_REFRES_W, image_tile_width), 1, image_ptr, image_tile_width);

    SWITCH_ROM(_save_bank);
}

void scroll_load_col(UBYTE x, UBYTE y, UBYTE height) NONBANKED {
    _save_bank = CURRENT_BANK;

#ifdef CGB
    if (_is_CGB) {  // Color Column Load
        SWITCH_ROM(image_attr_bank);
        set_bkg_submap_attributes(x, y, 1, height, image_attr_ptr, image_tile_width);
    }
#endif
    // DMG Column Load
    SWITCH_ROM(image_bank);
    set_bkg_submap(x, y, 1, height, image_ptr, image_tile_width);
    SWITCH_ROM(_save_bank);
}

void scroll_load_pending_col(void) NONBANKED {
    _save_bank = CURRENT_BANK;
    UBYTE height = MIN(pending_h_i, PENDING_BATCH_SIZE);

    SWITCH_ROM(image_bank);
#ifdef CGB
    if (_is_CGB) {  // Color Column Load
        SWITCH_ROM(image_attr_bank);
        set_bkg_submap_attributes(pending_h_x, pending_h_y, 1, height, image_attr_ptr, image_tile_width);
    }
#endif
    // DMG Column Load
    SWITCH_ROM(image_bank);
    set_bkg_submap(pending_h_x, pending_h_y, 1, height, image_ptr, image_tile_width);

    pending_h_y += height;
    pending_h_i -= height;

    SWITCH_ROM(_save_bank);
}
