#ifndef HAL_H
#define HAL_H

#include <stdint.h>
#include <gbdk/metasprites.h>

#include "compat.h"

/* WonderSwan Color hardware abstraction used by the GBVM engine port.
 * Background and sprite paths are implemented. */

/* GB joypad bits; X1/X2/X3/X4 map to up/right/down/left. */
#ifndef J_RIGHT
#define J_RIGHT 0x01
#endif
#ifndef J_LEFT
#define J_LEFT 0x02
#endif
#ifndef J_UP
#define J_UP 0x04
#endif
#ifndef J_DOWN
#define J_DOWN 0x08
#endif
#ifndef J_A
#define J_A 0x10
#endif
#ifndef J_B
#define J_B 0x20
#endif
#ifndef J_SELECT
#define J_SELECT 0x40
#endif
#ifndef J_START
#define J_START 0x80
#endif

/* Visible size. The values are variables so a later mode can switch the
 * screen orientation at runtime. */
extern uint8_t hal_screen_w;      /* tiles */
extern uint8_t hal_screen_h;      /* tiles */
extern uint16_t hal_screen_w_px;  /* pixels */
extern uint16_t hal_screen_h_px;  /* pixels */

/* Scroll streaming margins. On the GB the visible map is surrounded by
 * 1/2-cell padding; the WSC map wraps instead, so the full 224 px mode uses
 * no padding. GB-width mode keeps the GB values so row/column activation and
 * refresh happen at the same ticks as on the GB. */
extern uint8_t hal_scroll_pad_left;
extern uint8_t hal_scroll_pad_right;
extern uint8_t hal_scroll_pad_top;
extern uint8_t hal_scroll_pad_bottom;
extern uint8_t hal_scroll_refresh_w;
extern uint8_t hal_scroll_refresh_h;

/* Set the logical screen width before the engine loads its first scene. The
 * hardware display stays 224 px wide; a narrower logical screen is centred
 * and only that part of the display is rendered. 224 and 160 are the only
 * supported horizontal widths. */
void hal_screen_set_width(uint16_t width_px);

/* Screen orientation.  Horizontal is the native 224x144 (or 160x144) view;
 * vertical is a logical 144x224 portrait view whose image is rotated 90
 * degrees clockwise onto the physical display.  Set it before the first
 * scene with hal_screen_set_vertical(), or switch at run time with
 * hal_screen_switch_orientation(), which re-rotates the tiles already in
 * VRAM and repaints the visible scene. */
#define HAL_ORIENTATION_HORIZONTAL 0
#define HAL_ORIENTATION_VERTICAL   1
uint8_t hal_orientation(void);
void hal_screen_set_vertical(void);
/* Switches at run time.  Returning to horizontal restores the width the game
 * used before it went vertical (160 or 224 px). */
void hal_screen_switch_orientation(uint8_t orientation);

/* Number of vblank frames the last runtime orientation switch took. */
extern uint16_t hal_orientation_switch_frames;

/* Distance from the left edge of the physical display to the logical screen.
 * Zero at 224 px and 32 px for the centred 160 px mode. */
int16_t hal_screen_origin_x(void);

/* Parallax band scroll (WSC builds only; the GB LYC path stays in
 * parallax.c).  parallax_LCD_isr is only a marker: add_LCD() uses it to
 * recognise the parallax scene and enables the line-match interrupt.  The
 * vblank reset copies every band's shadow scroll into its live scroll value
 * and rewinds the band walk.  Vertical mode has no horizontal bands, so the
 * band table is saved and replaced by one full-screen band until the next
 * horizontal switch. */
void hal_parallax_enable(void);
void hal_parallax_disable(void);
void hal_parallax_vblank(void);
void hal_parallax_vertical_enter(void);
void hal_parallax_vertical_leave(void);

/* Display and frame timing. hal_display_init also installs and enables the
 * vblank interrupt used by hal_wait_vblank/hal_vblank_count. */
void hal_display_init(void);
void hal_display_on(void);
void hal_display_off(void);
void hal_wait_vblank(void);
uint16_t hal_vblank_count(void);

/* Returns a GB J_* mask: X1-X4 -> up/right/down/left, A/B/Start,
 * Y1 -> Select.  In vertical mode the Y pad is the d-pad (rotated with the
 * console) and X1 is Select. */
uint8_t hal_input_read(void);

/* Load count GB 2bpp tiles at logical tile index first, converting each
 * pixel index i to i+1 so GB background colour 0 stays opaque. */
void hal_load_bkg_tiles(uint16_t first, uint16_t count,
                        const uint8_t FAR *data, uint8_t bpp);

/* Same conversion for GB 2bpp data already in near RAM (the UI text tiles
 * are composed in WRAM before upload). */
void hal_load_bkg_tiles_ram(uint16_t first, uint16_t count,
                            const uint8_t *data);

/* Load count CGB RGB555 palettes into WSC palettes starting at first.
 * Each palette is four colours written to entries 1-4; entry 0 is cleared. */
void hal_set_bkg_palette(uint8_t first, uint8_t count,
                         const uint16_t FAR *cgb_colors);

/* Write a w*h rectangle from a 32x32-map/attribute pair (stride map_w) into
 * the WSC screen, converting each pair to one 16-bit screen cell. */
void hal_put_bkg_tiles(uint8_t x, uint8_t y, uint8_t w, uint8_t h,
                       const uint8_t FAR *map,
                       const uint8_t FAR *attrs, uint8_t map_w);

/* Scroll the background to the given logical pixel position. */
void hal_scroll_to(int16_t x, int16_t y);

/* Write only screen 1's scroll registers, used by the parallax line ISR. */
void hal_scroll_screen1_to(int16_t x, int16_t y);

/* Screen-2 overlay window.  x/y are the logical screen position of the
 * window's top-left corner, matching the GB window origin (WX-7, WY).  The
 * window always extends to the bottom-right of the runtime screen, so a
 * position outside the screen hides it.  This is the state actors_render()
 * uses for its window_hide_actors rule. */
void hal_window_set(int16_t x, int16_t y);
void hal_window_hide(void);
uint8_t hal_window_visible(void);
uint8_t hal_window_x(void);
uint8_t hal_window_y(void);

/* UI cell storage for screen 2.  The UI writes GB 8-bit tile indices into a
 * shadow map; hal_window_flush() converts it to 16-bit screen cells. */
void hal_window_reset(void);
void hal_window_flush(void);
void hal_window_set_palette(uint8_t palette);

/* Fill screen 1 with WSC_TILE_BLANK (BG palette 0) and clear that tile's
 * pixels. The engine calls this on scene load so areas outside a scene
 * smaller than the screen show BG palette 0 colour 0. */
void hal_clear_bkg(void);

/* Sprite tiles are plain GB 2bpp, converted without an index shift. Index 0
 * stays transparent. */
void hal_load_sprite_tiles(uint16_t first, uint16_t count,
                           const uint8_t FAR *data, uint8_t bpp);

/* Load count CGB RGB555 palettes into sprite palettes starting at first.
 * GB sprite palette p becomes WSC palette 8+p; all four entries are written. */
void hal_set_sprite_palette(uint8_t first, uint8_t count,
                            const uint16_t FAR *cgb_colors);

/* Metasprite drawing. The offset chain is cumulative, as in GBDK: each
 * entry's dx/dy is relative to the previous entry.
 *
 * x/y are 16-bit signed logical screen pixels, with (0, 0) at the top left.
 * The HAL culls an 8x8 entry whose position is fully outside the runtime
 * screen (hal_screen_w_px/hal_screen_h_px). Entries that are only partly off
 * the left/top edge stay: their 8-bit hardware coordinate wraps (x = -4 is
 * written as 252), which the WSC sprite hardware/emulator interprets as -4.
 *
 * props is OR'd with each entry's props. Palette bits 0-2 select the GB sprite
 * palette, bit 3 adds 256 to the tile index, bits 5/6 flip the tile. The GB
 * behind-BG priority bit (7) is ignored because screen 1 has no equivalent
 * priority bit on WSC. Pass bit 3 to put an actor's sprite tiles in the
 * sprite-tile window (WSC_TILE_SPRITE_BASE..+255); this is the only
 * sprite-tile offset mechanism.
 *
 * mode is HAL_SPRITE_MODE_8X8 or HAL_SPRITE_MODE_8X16. In 8x16 mode the low
 * tile bit is ignored, the top half is tile & 0xFE, the bottom tile | 1, and
 * a V-flip swaps the halves. flip is HAL_FLIP_NONE/H/V/HV and mirrors both the
 * tile graphics and the cumulative offsets.
 *
 * Returns the number of 8x8 WSC sprite entries added (after culling). */
#define HAL_SPRITE_MODE_8X8  0
#define HAL_SPRITE_MODE_8X16 1
#define HAL_FLIP_NONE 0
#define HAL_FLIP_H    1
#define HAL_FLIP_V    2
#define HAL_FLIP_HV   3

void hal_sprites_begin(void);
uint16_t hal_draw_metasprite(const metasprite_t FAR *ms, uint16_t base_tile,
                             uint8_t props, int16_t x, int16_t y,
                             uint8_t mode, uint8_t flip);
void hal_sprites_end(void);
uint16_t hal_sprite_count(void);

/* Cartridge SRAM used for save data.  The engine treats it as
 * SRAM_BANKS_TO_SAVE banks of 8 KiB, as on an MBC5 Game Boy cartridge.  A
 * WSC cartridge with 32 KiB of SRAM maps all four 8 KiB banks into the one
 * 64 KiB external RAM window (segment 0x1000), so bank N is at offset
 * N*0x2000.  There is no enable/disable register: the SRAM is always
 * accessible through the window. */
void hal_sram_init(void);
uint8_t FAR *hal_sram_select(uint8_t bank);
void hal_sram_copy_to(uint8_t FAR *dst, const uint8_t *src, uint16_t len);
void hal_sram_copy_from(uint8_t *dst, const uint8_t FAR *src, uint16_t len);

#endif
