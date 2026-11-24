/* WonderSwan Color HAL: display, vblank, input and scrolling. */
#include <stdint.h>
#include <string.h>
#include <wonderful.h>
#include <ws.h>
#include "hal.h"
#include "hal_wsc_internal.h"
#include "wsc_tiles.h"

uint8_t hal_screen_w;
uint8_t hal_screen_h;
uint16_t hal_screen_w_px;
uint16_t hal_screen_h_px;
uint8_t hal_scroll_pad_left;
uint8_t hal_scroll_pad_right;
uint8_t hal_scroll_pad_top;
uint8_t hal_scroll_pad_bottom;
uint8_t hal_scroll_refresh_w;
uint8_t hal_scroll_refresh_h;

static uint8_t hal_vertical;

/* GB-compatible mode: a 160x144 logical screen centred in the 224 px display.
 * Screen 2 draws the border outside that rectangle; the sprite window clips
 * sprites to it.  Both are hardware features, so the border costs no CPU work
 * once the map and control registers are set up. */
static uint8_t hal_gb_border;

#define HAL_GB_INNER_LEFT  4
#define HAL_GB_INNER_RIGHT 24
#define HAL_GB_BORDER_WIDTH_PX 160

uint8_t hal_orientation(void) {
    return hal_vertical ? HAL_ORIENTATION_VERTICAL
                        : HAL_ORIENTATION_HORIZONTAL;
}

static volatile uint16_t hal_vblanks;

/* Script-visible DIV. The ISR advances it so VM_RANDOMIZE sees a value that
 * keeps moving once the game is running. stubs_wsc.c (or the datarom stub
 * file) provides the real byte array; the weak copy lets the standalone HAL
 * test ROM link without the engine stubs. */
__attribute__((weak)) uint8_t DIV_REG[4];

static uint8_t hal_win_x;
static uint8_t hal_win_y;
static uint8_t hal_win_visible;
static uint8_t hal_win_palette;

uint8_t hal_win_tiles[WS_SCREEN_WIDTH_TILES * WS_SCREEN_HEIGHT_TILES]
    WSC_UPPER_RAM;
uint8_t hal_win_attrs[WS_SCREEN_WIDTH_TILES * WS_SCREEN_HEIGHT_TILES]
    WSC_UPPER_RAM;

/* Global tile offset applied by the GB map writers (vm_overlay_set_map). */
volatile uint8_t _map_tile_offset;

/* Screens 1 and 2 are 32x32 cells; the hardware needs them 2 KiB aligned. */
volatile ws_screen_t hal_screen
    __attribute__((section(".iramx_screen"), aligned(0x800)));
volatile ws_screen_t hal_win_screen
    __attribute__((section(".iramx_screen"), aligned(0x800)));

/* Strong definition lives in parallax_wsc.c; the HAL-only ROM links the
 * empty fallback. */
__attribute__((weak)) void hal_parallax_vblank(void) {
}

static void __attribute__((interrupt)) hal_vblank_isr(void) {
    hal_vblanks++;
    DIV_REG[0] += 1 + inportb(WS_DISPLAY_LINE_PORT);
    hal_parallax_vblank();
    ws_int_ack(WS_INT_ACK_VBLANK);
}

/* Distance from the left edge of the physical display to the logical screen.
 * Zero at the full 224 px width. */
int16_t hal_screen_origin_x(void) {
    if (hal_vertical)
        return 0;
    return (int16_t)((WS_DISPLAY_WIDTH_PIXELS - hal_screen_w_px) >> 1);
}

static void hal_gb_border_map_init(void) {
    volatile uint8_t *tile =
        (volatile uint8_t *)WS_TILE_4BPP_MEM(WSC_TILE_CLEAR);
    uint16_t row, col, i;

    /* Colour index 0 is transparent in WSC colour mode. */
    for (i = 0; i < 32; i++)
        tile[i] = 0;

    for (row = 0; row < WS_SCREEN_HEIGHT_TILES; row++) {
        for (col = 0; col < WS_SCREEN_WIDTH_TILES; col++) {
            uint16_t cell = (col < HAL_GB_INNER_LEFT ||
                             col >= HAL_GB_INNER_RIGHT)
                ? WS_SCREEN_ATTR_TILE_EX(WSC_TILE_BLANK)
                : WS_SCREEN_ATTR_TILE_EX(WSC_TILE_CLEAR);

            hal_win_screen.cell[row * WS_SCREEN_WIDTH_TILES + col] = cell;
        }
    }

    /* Screen 2 covers the whole physical display, so its window is not the
     * overlay rectangle.  The overlay cells are written into this map at the
     * logical position instead (see hal_gb_overlay_flush). */
    ws_display_set_screen2_window(0, 0, WS_DISPLAY_WIDTH_PIXELS,
                                  WS_DISPLAY_HEIGHT_PIXELS);
    ws_display_scroll_screen2_to(0, 0);

    /* Sprites default to "inside the window"; anything outside the logical
     * 160 px is clipped by the hardware. */
    ws_display_set_sprite_window(
        (uint8_t)((WS_DISPLAY_WIDTH_PIXELS - HAL_GB_BORDER_WIDTH_PX) >> 1),
        0, HAL_GB_BORDER_WIDTH_PX, WS_DISPLAY_HEIGHT_PIXELS);
}

/* Clear the overlay part of screen 2, leaving the border columns intact. */
static void hal_gb_clear_overlay(void) {
    uint16_t row, col;

    for (row = 0; row < WS_SCREEN_HEIGHT_TILES; row++) {
        for (col = HAL_GB_INNER_LEFT; col < HAL_GB_INNER_RIGHT; col++) {
            hal_win_screen.cell[row * WS_SCREEN_WIDTH_TILES + col] =
                WS_SCREEN_ATTR_TILE_EX(WSC_TILE_CLEAR);
        }
    }
}

static uint16_t hal_win_cell(uint16_t i) {
    uint8_t attr = hal_win_attrs[i];
    uint16_t cell = WS_SCREEN_ATTR_TILE_EX(hal_win_tiles[i]);

    if (attr & HAL_WIN_BANK1)
        cell |= WS_SCREEN_ATTR_BANK(1);

    if (attr & HAL_WIN_UI_ATTR) {
        cell |= WS_SCREEN_ATTR_PALETTE(hal_win_palette);
    } else {
        cell |= WS_SCREEN_ATTR_PALETTE(attr & 0x07);
        if (attr & 0x20)
            cell |= WS_SCREEN_ATTR_FLIP_H;
        if (attr & 0x40)
            cell |= WS_SCREEN_ATTR_FLIP_V;
    }
    return cell;
}

/* Write the UI shadow map into the fixed screen-2 map.  Overlay positions are
 * tile aligned (the engine shifts by <<3), so the vertical sub-tile offset is
 * the screen-2 scroll; horizontal placement is a map column offset. */
static void hal_gb_overlay_flush(void) {
    uint16_t sx, sy, base_col;

    hal_gb_clear_overlay();
    if (!hal_win_visible)
        return;

    base_col = (uint16_t)HAL_GB_INNER_LEFT + ((uint16_t)hal_win_x >> 3);
    for (sy = 0; sy < WS_SCREEN_HEIGHT_TILES; sy++) {
        uint16_t row_base = (uint16_t)(sy * WS_SCREEN_WIDTH_TILES);

        if ((uint16_t)hal_win_y + (sy << 3) >= hal_screen_h_px)
            break;
        for (sx = 0; sx < WS_SCREEN_WIDTH_TILES; sx++) {
            uint16_t col = (uint16_t)(base_col + sx);
            uint16_t i = (uint16_t)(row_base + sx);

            if ((uint16_t)hal_win_x + (sx << 3) >= hal_screen_w_px)
                break;
            if (col >= HAL_GB_INNER_RIGHT)
                break;
            hal_win_screen.cell[(sy * WS_SCREEN_WIDTH_TILES) + col] =
                hal_win_cell(i);
        }
    }
}

/* Rebuild the display control byte from the current border/overlay state. */
static uint8_t hal_build_display_control(void) {
    uint8_t control = WS_DISPLAY_CTRL_SCR1_ENABLE |
                      WS_DISPLAY_CTRL_SPR_ENABLE;

    if (hal_gb_border) {
        control |= WS_DISPLAY_CTRL_SCR2_ENABLE |
                   WS_DISPLAY_CTRL_SCR2_WIN_INSIDE |
                   WS_DISPLAY_CTRL_SPR_WIN_ENABLE;
    } else if (hal_win_visible) {
        control |= WS_DISPLAY_CTRL_SCR2_ENABLE |
                   WS_DISPLAY_CTRL_SCR2_WIN_INSIDE;
    }
    return control;
}

/* Apply the control byte only if the display is already on.  The mode setters
 * run from hal_display_init() before display_on, where control must stay 0. */
static void hal_update_display_control(void) {
    if (ws_display_get_control() &
        (WS_DISPLAY_CTRL_SCR1_ENABLE | WS_DISPLAY_CTRL_SPR_ENABLE))
        ws_display_set_control(hal_build_display_control());
}

void hal_screen_set_width(uint16_t width_px) {
    if (width_px != WS_DISPLAY_WIDTH_PIXELS && width_px != 160)
        return;
    hal_vertical = 0;
    hal_screen_w_px = width_px;
    hal_screen_w = (uint8_t)(width_px >> 3);
    hal_screen_h_px = WS_DISPLAY_HEIGHT_PIXELS;
    hal_screen_h = WS_DISPLAY_HEIGHT_TILES;

    if (width_px == 160) {
        /* Match the GB's scroll padding so the same rows/columns activate
         * at the same ticks as the oracle's GB build. */
        hal_scroll_pad_left = 1;
        hal_scroll_pad_right = 2;
        hal_scroll_pad_top = 1;
        hal_scroll_pad_bottom = 2;
        hal_scroll_refresh_w = (uint8_t)(hal_screen_w + 3);
        hal_scroll_refresh_h = (uint8_t)(hal_screen_h + 3);
    } else {
        hal_scroll_pad_left = 0;
        hal_scroll_pad_right = 0;
        hal_scroll_pad_top = 0;
        hal_scroll_pad_bottom = 0;
        hal_scroll_refresh_w = (uint8_t)(hal_screen_w + 1);
        hal_scroll_refresh_h = (uint8_t)(hal_screen_h + 1);
    }

    hal_gb_border = (width_px == HAL_GB_BORDER_WIDTH_PX);
    if (hal_gb_border)
        hal_gb_border_map_init();
    hal_update_display_control();
}

/* Portrait logical screen: 144x224.  The engine keeps using logical pixels
 * and the HAL transposes map cells, sprites and scroll when it talks to the
 * hardware.  No scroll padding is needed because the hardware map wraps in
 * both directions. */
void hal_screen_set_vertical(void) {
    hal_gb_border = 0;
    hal_vertical = HAL_ORIENTATION_VERTICAL;
    hal_screen_w_px = WS_DISPLAY_HEIGHT_PIXELS; /* 144 */
    hal_screen_h_px = WS_DISPLAY_WIDTH_PIXELS;  /* 224 */
    hal_screen_w = (uint8_t)(hal_screen_w_px >> 3);
    hal_screen_h = (uint8_t)(hal_screen_h_px >> 3);
    hal_scroll_pad_left = 0;
    hal_scroll_pad_right = 0;
    hal_scroll_pad_top = 0;
    hal_scroll_pad_bottom = 0;
    hal_scroll_refresh_w = (uint8_t)(hal_screen_w + 1);
    hal_scroll_refresh_h = (uint8_t)(hal_screen_h + 1);
    hal_update_display_control();
}

void hal_display_init(void) {
    uint16_t i;

    ws_display_set_control(0);
    ws_system_set_mode(WS_MODE_COLOR_4BPP);

    hal_screen_h = WS_DISPLAY_HEIGHT_TILES;
    hal_screen_h_px = WS_DISPLAY_HEIGHT_PIXELS;
    hal_screen_set_width(WS_DISPLAY_WIDTH_PIXELS);

    ws_display_set_screen1_address((const void __wf_iram *)&hal_screen);
    ws_display_set_screen2_address((const void __wf_iram *)&hal_win_screen);
    ws_display_scroll_screen1_to(0, 0);
    ws_display_scroll_screen2_to(0, 0);
    outportb(WS_DISPLAY_BACK_PORT, 0x00);

    for (i = 0; i < WS_SCREEN_WIDTH_TILES * WS_SCREEN_HEIGHT_TILES; i++) {
        hal_screen.cell[i] = 0;
        hal_win_screen.cell[i] = 0;
    }
    hal_win_visible = 0;
    hal_win_x = 0;
    hal_win_y = 0;

    ws_int_set_handler(WS_INT_VBLANK, (void __far *)hal_vblank_isr);
    ws_int_enable(WS_INT_ENABLE_VBLANK);
    ia16_enable_irq();
}

void hal_display_on(void) {
    ws_display_set_control(hal_build_display_control());
}

void hal_display_off(void) {
    ws_display_set_control(0);
}

void hal_window_hide(void) {
    uint8_t control;

    if (hal_gb_border) {
        /* Screen 2 stays enabled: it is the border. */
        if (hal_win_visible) {
            hal_win_visible = 0;
            hal_gb_clear_overlay();
            ws_display_scroll_screen2_to(0, 0);
        }
        return;
    }

    control = ws_display_get_control();
    control &= (uint8_t)~(WS_DISPLAY_CTRL_SCR2_ENABLE |
                          WS_DISPLAY_CTRL_SCR2_WIN_MASK);
    ws_display_set_control(control);
    hal_win_visible = 0;
}

void hal_window_set(int16_t x, int16_t y) {
    uint8_t control;
    int16_t origin_x = hal_screen_origin_x();

    if (hal_gb_border) {
        if (x < 0 || y < 0 || x >= hal_screen_w_px ||
            y >= hal_screen_h_px) {
            hal_window_hide();
            return;
        }
        hal_win_x = (uint8_t)x;
        hal_win_y = (uint8_t)y;
        hal_win_visible = 1;
        /* Only the vertical sub-tile offset scrolls; horizontal overlay
         * positions are whole tiles, so the border stays put. */
        ws_display_scroll_screen2_to(0, (uint8_t)(-y));
        hal_gb_overlay_flush();
        return;
    }

    if (x < 0 || y < 0 || x >= hal_screen_w_px || y >= hal_screen_h_px) {
        hal_window_hide();
        return;
    }

    if (hal_vertical) {
        /* The logical window extends to the bottom-right of the logical
         * screen.  Rotated clockwise, that is a physical window from the
         * left edge at logical y down to the bottom edge at logical x.  Its
         * map is addressed from the physical window origin, so the logical
         * window cell (0, 0) lands there; the horizontal shift makes the
         * sub-tile offset come out as the rotated tile's 90-degree offset. */
        ws_display_set_screen2_window(0, (uint8_t)x,
                                      (uint8_t)(WS_DISPLAY_WIDTH_PIXELS - y),
                                      (uint8_t)(WS_DISPLAY_HEIGHT_PIXELS - x));
        ws_display_scroll_screen2_to((uint8_t)(y & 7), 0);
    } else {
        ws_display_set_screen2_window((uint8_t)(origin_x + x), (uint8_t)y,
                                      (uint8_t)(hal_screen_w_px - x),
                                      (uint8_t)(hal_screen_h_px - y));
        /* Screen 2 has a fixed origin.  Scrolling it by -(origin + x)/-y puts
         * window-map cell (0, 0) at the window's top-left corner, as on the
         * GB. */
        ws_display_scroll_screen2_to((uint8_t)(-(origin_x + x)),
                                     (uint8_t)(-y));
    }

    control = ws_display_get_control();
    control |= WS_DISPLAY_CTRL_SCR2_ENABLE |
               WS_DISPLAY_CTRL_SCR2_WIN_INSIDE;
    ws_display_set_control(control);

    hal_win_x = (uint8_t)x;
    hal_win_y = (uint8_t)y;
    hal_win_visible = 1;
    hal_window_flush();
}

uint8_t hal_window_visible(void) {
    return hal_win_visible;
}

uint8_t hal_window_x(void) {
    return hal_win_x;
}

uint8_t hal_window_y(void) {
    return hal_win_y;
}

void hal_window_set_palette(uint8_t palette) {
    hal_win_palette = palette;
}

void hal_window_reset(void) {
    memset(hal_win_tiles, 0, sizeof(hal_win_tiles));
    memset(hal_win_attrs, HAL_WIN_UI_ATTR, sizeof(hal_win_attrs));
    if (hal_gb_border)
        hal_gb_clear_overlay();
}

void hal_window_flush(void) {
    uint16_t i;
    uint8_t row_ofs, win_row;

    if (hal_gb_border) {
        hal_gb_overlay_flush();
        return;
    }

    if (!hal_vertical) {
        for (i = 0; i < WS_SCREEN_WIDTH_TILES * WS_SCREEN_HEIGHT_TILES;
             i++) {
            uint8_t attr = hal_win_attrs[i];
            uint16_t cell = WS_SCREEN_ATTR_TILE_EX(hal_win_tiles[i]);

            if (attr & HAL_WIN_BANK1)
                cell |= WS_SCREEN_ATTR_BANK(1);

            if (attr & HAL_WIN_UI_ATTR) {
                cell |= WS_SCREEN_ATTR_PALETTE(hal_win_palette);
            } else {
                cell |= WS_SCREEN_ATTR_PALETTE(attr & 0x07);
                if (attr & 0x20)
                    cell |= WS_SCREEN_ATTR_FLIP_H;
                if (attr & 0x40)
                    cell |= WS_SCREEN_ATTR_FLIP_V;
            }
            hal_win_screen.cell[i] = cell;
        }
        return;
    }

    row_ofs = (uint8_t)(hal_win_y >> 3);
    /* Screen 2 has no vertical scroll in vertical mode, so the window's
     * physical top edge also selects the map row: window cell (0, 0) must
     * land at map row hal_win_x >> 3, not row 0. */
    win_row = (uint8_t)(hal_win_x >> 3);
    for (i = 0; i < WS_SCREEN_WIDTH_TILES * WS_SCREEN_HEIGHT_TILES; i++) {
        uint8_t attr = hal_win_attrs[i];
        uint16_t cell = WS_SCREEN_ATTR_TILE_EX(hal_win_tiles[i]);
        uint16_t src_x = i & 31;
        uint16_t src_y = (i >> 5) & 31;
        uint16_t dst = (((src_x + win_row) & 31) * 32) +
                        ((27 - row_ofs - src_y) & 31);

        if (attr & HAL_WIN_BANK1)
            cell |= WS_SCREEN_ATTR_BANK(1);

        if (attr & HAL_WIN_UI_ATTR) {
            cell |= WS_SCREEN_ATTR_PALETTE(hal_win_palette);
        } else {
            cell |= WS_SCREEN_ATTR_PALETTE(attr & 0x07);
            /* Tile data was rotated clockwise, so logical flips swap axes. */
            if (attr & 0x20)
                cell |= WS_SCREEN_ATTR_FLIP_V;
            if (attr & 0x40)
                cell |= WS_SCREEN_ATTR_FLIP_H;
        }
        hal_win_screen.cell[dst] = cell;
    }
}

void hal_win_map_put(uint8_t x, uint8_t y, uint8_t w, uint8_t h,
                     const uint8_t __far *map,
                     const uint8_t __far *attrs, uint8_t map_w) {
    uint8_t row, col;

    for (row = 0; row < h; row++) {
        for (col = 0; col < w; col++) {
            uint16_t dst = (((uint16_t)y + row) & 31) * 32 +
                           (((uint16_t)x + col) & 31);
            uint16_t src = (uint16_t)row * map_w + col;

            hal_win_tiles[dst] = (uint8_t)(map[src] + _map_tile_offset);
            hal_win_attrs[dst] = attrs ? attrs[src] : 0;
        }
    }
}

uint16_t hal_vblank_count(void) {
    return hal_vblanks;
}

void hal_wait_vblank(void) {
    uint16_t start = hal_vblanks;
    while (hal_vblanks == start)
        ia16_halt();
    /* A libretro ``retro_run`` ends a few hundred cycles after the vblank
     * interrupt, so work started right after the wait races with the frame
     * boundary.  Wait for the first line after vblank, which is past that
     * boundary, so input reads always happen at a fixed point in the frame. */
    while (ws_display_get_current_line() == WS_DISPLAY_HEIGHT_PIXELS)
        ;
}

/* WSC keypad bits to GB J_* bits.  Horizontal uses the X pad as the d-pad
 * and Y1 as Select.  Vertical rotates the console 90 degrees
 * counter-clockwise to view the portrait image upright: the Y pad then
 * reads as the d-pad (logical up = physical right = Y2, and so on) and X1
 * takes over Select. */
uint8_t hal_input_read(void) {
    static const struct {
        uint16_t ws_key;
        uint8_t j_mask;
    } map_horizontal[] = {
        { WS_KEY_X1, J_UP },
        { WS_KEY_X2, J_RIGHT },
        { WS_KEY_X3, J_DOWN },
        { WS_KEY_X4, J_LEFT },
        { WS_KEY_A, J_A },
        { WS_KEY_B, J_B },
        { WS_KEY_START, J_START },
        { WS_KEY_Y1, J_SELECT },
    };
    static const struct {
        uint16_t ws_key;
        uint8_t j_mask;
    } map_vertical[] = {
        { WS_KEY_Y2, J_UP },
        { WS_KEY_Y3, J_RIGHT },
        { WS_KEY_Y4, J_DOWN },
        { WS_KEY_Y1, J_LEFT },
        { WS_KEY_A, J_A },
        { WS_KEY_B, J_B },
        { WS_KEY_START, J_START },
        { WS_KEY_X1, J_SELECT },
    };
    const struct {
        uint16_t ws_key;
        uint8_t j_mask;
    } *map = hal_vertical ? map_vertical : map_horizontal;
    uint16_t map_count = hal_vertical
        ? (uint16_t)(sizeof(map_vertical) / sizeof(map_vertical[0]))
        : (uint16_t)(sizeof(map_horizontal) / sizeof(map_horizontal[0]));
    uint16_t keys = ws_keypad_scan();
    uint8_t mask = 0;
    uint16_t i;

    for (i = 0; i < map_count; i++) {
        if (keys & map[i].ws_key)
            mask |= map[i].j_mask;
    }
    /* The active pad has separate up/down and left/right keys; a GB d-pad
     * cannot report both members of a pair. Treat an opposite pair like a
     * neutral d-pad so engine logic sees only states a GB could produce. */
    if ((mask & (J_UP | J_DOWN)) == (J_UP | J_DOWN))
        mask &= (uint8_t)~(J_UP | J_DOWN);
    if ((mask & (J_LEFT | J_RIGHT)) == (J_LEFT | J_RIGHT))
        mask &= (uint8_t)~(J_LEFT | J_RIGHT);
    return mask;
}

void hal_scroll_screen1_to(int16_t x, int16_t y) {
    ws_display_scroll_screen1_to((uint8_t)x, (uint8_t)y);
}

void hal_scroll_to(int16_t x, int16_t y) {
    if (hal_vertical) {
        /* Logical (x, y) is rotated clockwise onto the physical display, so
         * the physical X axis shows the logical Y axis (reversed) and the
         * physical Y axis shows logical X. */
        hal_scroll_screen1_to((int16_t)(-y), x);
        return;
    }
    hal_scroll_screen1_to(x - hal_screen_origin_x(), y);
}
