// must be in the same bank with ui_a.s
#pragma bank 1

#include <string.h>

#include "system.h"
#include "ui.h"
#include "game_time.h"
#include "data/data_bootstrap.h"
#include "data/frame_image.h"
#include "data/cursor_image.h"
#include "bankdata.h"
#include "camera.h"
#include "scroll.h"
#include "input.h"
#include "math.h"
#include "actor.h"
#include "projectiles.h"
#include "shadow.h"
#include "music_manager.h"

#ifdef __ia16__
#include "hal.h"
#include "wsc_tiles.h"
#endif

#define ui_frame_tl_tiles 0xC0u
#define ui_frame_bl_tiles 0xC6u
#define ui_frame_tr_tiles 0xC2u
#define ui_frame_br_tiles 0xC8u
#define ui_frame_t_tiles  0xC1u
#define ui_frame_b_tiles  0xC7u
#define ui_frame_l_tiles  0xC3u
#define ui_frame_r_tiles  0xC5u
#define ui_frame_bg_tiles 0xC4u

/* The font bitmap lives in far ROM on the WonderSwan. */
typedef const UBYTE FAR * ui_font_bitmap_t;
typedef const far_ptr_t FAR * ui_font_desc_ptr_t;
#ifdef __ia16__
void ui_set_tile_banked(UBYTE * addr, UBYTE tile, UBYTE bank);
#endif

UBYTE win_pos_x, win_dest_pos_x;
UBYTE win_pos_y, win_dest_pos_y;
UBYTE win_speed;

UBYTE text_drawn;
UBYTE current_text_speed;

UBYTE text_options;
UBYTE text_in_speed;
UBYTE text_out_speed;
UBYTE text_draw_speed;
UBYTE text_ff_joypad;
UBYTE text_ff;
UBYTE text_bkg_fill;

unsigned char ui_text_data[TEXT_MAX_LENGTH + 1] WSC_UPPER_RAM;

// char printer internals
static UBYTE * ui_text_ptr;
static UBYTE * ui_dest_ptr;
static UBYTE * ui_dest_base;
static UBYTE ui_current_tile;
static UBYTE ui_current_tile_bank;
static UBYTE ui_prev_tile;
static UBYTE ui_prev_tile_bank;
static UBYTE vwf_current_offset;
//UBYTE vwf_tile_data[16 * 2]; // moved into absolute.c to free 64 bytes of WRAM (move after shadow_OAM[] which is 256-boundary aligned)
UBYTE vwf_current_mask;
UBYTE vwf_current_rotate;
UBYTE vwf_inverse_map;
UBYTE vwf_direction;

font_desc_t vwf_current_font_desc;
UBYTE vwf_current_font_bank;
UBYTE vwf_current_font_idx;

UBYTE * text_render_base_addr;

UBYTE * text_scroll_addr;
UBYTE text_scroll_width, text_scroll_height;
UBYTE text_scroll_fill;

#ifdef __ia16__
/* Set by VM_OVERLAY_TEXT_LAYOUT: wrap dialogue/menu text at the runtime
 * logical width instead of the compiler's 20-column layout. */
UBYTE text_wrap_width;
UBYTE text_layout_x;
static UBYTE ui_line_width;
#endif

UBYTE text_sound_mask;
UBYTE text_sound_bank;
const UBYTE FAR * text_sound_data;

UBYTE overlay_priority;
UBYTE text_palette;

void ui_init(void) BANKED {
    vwf_direction               = UI_PRINT_LEFTTORIGHT;
    vwf_current_font_idx        = 0;
    vwf_current_font_bank       = ui_fonts[0].bank;
    MemcpyBanked(&vwf_current_font_desc, ui_fonts[0].ptr, sizeof(font_desc_t), vwf_current_font_bank);

    text_options                = TEXT_OPT_DEFAULT;
    text_in_speed               = 0;
    text_out_speed              = 0;
    text_ff_joypad              = TRUE;
    text_bkg_fill               = TEXT_BKG_FILL_W;

    ui_text_ptr                 = 0;

    vwf_current_offset          = 0;

    ui_current_tile             = TEXT_BUFFER_START;
    ui_current_tile_bank        = 0;
    ui_prev_tile                = TEXT_BUFFER_START;
    ui_prev_tile_bank           = 0;

    ui_set_pos(0, MENU_CLOSED_Y);

    win_speed                   = 1;
    text_drawn                  = TRUE;
    text_draw_speed             = 1;
    current_text_speed          = 0;

    ui_dest_ptr = ui_dest_base  = (text_render_base_addr = GetWinAddr()) + 32 + 1;

    text_scroll_addr            = GetWinAddr();
#ifdef __ia16__
    text_scroll_width           = hal_screen_w;
#else
    text_scroll_width           = 20;
#endif
    text_scroll_height          = 8;
    text_scroll_fill            = ui_white_tile;
#ifdef __ia16__
    text_wrap_width             = 0;
    text_layout_x               = 0;
    ui_line_width               = 0;
#endif

    text_sound_bank             = SFX_STOP_BANK;

    ui_load_tiles();

#ifdef CGB
    overlay_priority            = S_PRIORITY;
    text_palette                = UI_DEFAULT_PALETTE;
#endif
#ifdef __ia16__
    /* Screen 2 is the overlay on WSC; the frame tiles use the CGB UI
     * palette, and the window starts closed at MENU_CLOSED_Y. */
    text_palette                = UI_DEFAULT_PALETTE;
    hal_window_set_palette(text_palette);
    hal_window_reset();
    hal_window_set(win_pos_x, win_pos_y);
#endif
}

void ui_load_tiles(void) BANKED {
    // load frame
    SetBankedBkgData(ui_frame_tl_tiles, 9, frame_image, BANK(frame_image));
    // load cursor
    SetBankedBkgData(ui_cursor_tile, 1, cursor_image, BANK(cursor_image));

    memset(vwf_tile_data, TEXT_BKG_FILL_W, 16);
    set_bkg_data(ui_white_tile, 1, vwf_tile_data);
    memset(vwf_tile_data, TEXT_BKG_FILL_B, 16);
    set_bkg_data(ui_black_tile, 1, vwf_tile_data);
}

void ui_draw_frame_row(void * dest, UBYTE tile, UBYTE width) OLDCALL;

#ifdef CGB
void ui_draw_frame_row_cgb(void * dest, UBYTE tile, UBYTE width, UBYTE attr) OLDCALL;
#endif

void ui_draw_frame(UBYTE x, UBYTE y, UBYTE width, UBYTE height) BANKED {
    if (height == 0) return;
    UBYTE * base_addr = GetWinAddr() + (y << 5) + x;
#ifdef CGB
    if (_is_CGB) {
        UBYTE attr = overlay_priority | (text_palette & 0x07u);
        ui_draw_frame_row_cgb(base_addr, ui_frame_tl_tiles, width, attr);
        if (--height == 0) return;
        if (height > 1)
            for (UBYTE i = height - 1; i != 0; i--) {
                base_addr += 32;
                ui_draw_frame_row_cgb(base_addr, ui_frame_l_tiles, width, attr);
            }
        base_addr += 32;
        ui_draw_frame_row_cgb(base_addr, ui_frame_bl_tiles, width, attr);
        return;
    }
#endif
    ui_draw_frame_row(base_addr, ui_frame_tl_tiles, width);
    if (--height == 0) return;
    if (height > 1)
        for (UBYTE i = height - 1; i != 0; i--) {
            base_addr += 32;
            ui_draw_frame_row(base_addr, ui_frame_l_tiles, width);
        }
    base_addr += 32;
    ui_draw_frame_row(base_addr, ui_frame_bl_tiles, width);
}

inline void ui_load_tile(ui_font_bitmap_t tiledata, UBYTE bank) {
#ifdef __ia16__
    /* Text tiles are GB 2bpp data; the HAL conversion shifts every colour
     * index up by one.  The bank bit selects the same 256-tile window as the
     * GB's two VRAM banks. */
    hal_load_bkg_tiles((uint16_t)ui_current_tile +
                       ((ui_current_tile_bank) ? WSC_TILE_BG_BANK1_BASE : WSC_TILE_BG_BANK0_BASE),
                       1, (const uint8_t FAR *)tiledata, 2);
#else
#ifdef CGB
    VBK_REG = (ui_current_tile_bank != 0) ? VBK_BANK_1 : VBK_BANK_0;
#endif
    SetBankedBkgData(ui_current_tile, 1, tiledata, bank);
#ifdef CGB
    VBK_REG = VBK_BANK_0;
#endif
#endif
}

inline void ui_load_wram_tile(const UBYTE * tiledata) {
#ifdef __ia16__
    hal_load_bkg_tiles_ram((uint16_t)ui_current_tile +
                           ((ui_current_tile_bank) ? WSC_TILE_BG_BANK1_BASE : WSC_TILE_BG_BANK0_BASE),
                           1, tiledata);
#else
#ifdef CGB
    VBK_REG = (ui_current_tile_bank != 0) ? VBK_BANK_1 : VBK_BANK_0;
#endif
    set_bkg_data(ui_current_tile, 1, tiledata);
#ifdef CGB
    VBK_REG = VBK_BANK_0;
#endif
#endif
}

inline void ui_next_tile(void) {
    ui_prev_tile_bank = ui_current_tile_bank;
    ui_prev_tile = ui_current_tile++;
    if (ui_current_tile) return;
#ifdef CGB
    if (_is_CGB) {
        ui_current_tile_bank++;
        ui_current_tile_bank &= 1;
        ui_current_tile = (ui_current_tile_bank) ? TEXT_BUFFER_START_BANK1 : TEXT_BUFFER_START;
    } else {
        ui_current_tile = TEXT_BUFFER_START;
    }
#else
    ui_current_tile = TEXT_BUFFER_START;
#endif
}

void ui_print_reset(void) {
    if (vwf_current_offset) ui_next_tile();
    vwf_current_offset = 0;
    memset(vwf_tile_data, text_bkg_fill, sizeof(vwf_tile_data));
}

void ui_set_start_tile(UBYTE start_tile, UBYTE start_tile_bank) BANKED {
    ui_prev_tile = ui_current_tile = start_tile;
    ui_prev_tile_bank = ui_current_tile_bank = start_tile_bank;
    vwf_current_offset = 0;
    memset(vwf_tile_data, text_bkg_fill, sizeof(vwf_tile_data));
}

#ifdef __ia16__
void ui_print_shift_char(void * dest, ui_font_bitmap_t src, UBYTE bank);
UWORD ui_print_make_mask_lr(UBYTE width, UBYTE ofs);
UWORD ui_print_make_mask_rl(UBYTE width, UBYTE ofs);
#else
void ui_print_shift_char(void * dest, const void * src, UBYTE bank) OLDCALL;
UWORD ui_print_make_mask_lr(UBYTE width, UBYTE ofs) OLDCALL;
UWORD ui_print_make_mask_rl(UBYTE width, UBYTE ofs) OLDCALL;
#endif
void ui_swap_tiles(void);

UBYTE ui_print_render(const unsigned char ch) {
    UBYTE letter = (vwf_current_font_desc.attr & FONT_RECODE) ? ReadBankedUBYTE(vwf_current_font_desc.recode_table + (ch & vwf_current_font_desc.mask), vwf_current_font_bank) : ch;
    ui_font_bitmap_t bitmap = vwf_current_font_desc.bitmaps + letter * 16u;
    if (vwf_current_font_desc.attr & FONT_VWF) {
        vwf_inverse_map = (vwf_current_font_desc.attr & FONT_VWF_1BIT) ? text_bkg_fill : 0u;
        UBYTE width = ReadBankedUBYTE(vwf_current_font_desc.widths + letter, vwf_current_font_bank);
        if (vwf_direction == UI_PRINT_LEFTTORIGHT) {
            vwf_current_rotate = vwf_current_offset;
            UWORD masks = ui_print_make_mask_lr(width, vwf_current_offset);
            vwf_current_mask = (UBYTE)masks;
            ui_print_shift_char(vwf_tile_data, bitmap, vwf_current_font_bank);

            if ((UBYTE)(vwf_current_offset + width) > 8u) {
                vwf_current_rotate = (8u - vwf_current_offset) | 0x80u;
                vwf_current_mask = (UBYTE)(masks >> 8u);
                ui_print_shift_char(vwf_tile_data + 16u, bitmap, vwf_current_font_bank);
            }
        } else {
            UBYTE dx = (8u - vwf_current_offset);
            vwf_current_rotate =  (width < dx) ? (dx - width) : (width - dx) | 0x80u;
            UWORD masks = ui_print_make_mask_rl(width, vwf_current_offset);
            vwf_current_mask = (UBYTE)masks;
            ui_print_shift_char(vwf_tile_data, bitmap, vwf_current_font_bank);

            if ((UBYTE)(vwf_current_offset + width) > 8u) {
                vwf_current_rotate = 16u - (UBYTE)(vwf_current_offset + width);
                vwf_current_mask = (UBYTE)(masks >> 8u);
                ui_print_shift_char(vwf_tile_data + 16u, bitmap, vwf_current_font_bank);
            }
        }
        vwf_current_offset += width;

        ui_load_wram_tile(vwf_tile_data);
        if (vwf_current_offset > 7u) {
            ui_swap_tiles();
            vwf_current_offset -= 8u;
            ui_next_tile();
            if (vwf_current_offset) ui_load_wram_tile(vwf_tile_data);
            return TRUE;
        }
        return FALSE;
    } else {
        if (vwf_current_offset) ui_next_tile();
        ui_load_tile(bitmap, vwf_current_font_bank);
        ui_next_tile();
        vwf_current_offset = 0u;
        return TRUE;
    }
}

#ifdef __ia16__
/* Printed width of one character in pixels, for the current font. */
static UBYTE ui_glyph_width(UBYTE ch) {
    UBYTE letter = (vwf_current_font_desc.attr & FONT_RECODE) ? ReadBankedUBYTE(vwf_current_font_desc.recode_table + (ch & vwf_current_font_desc.mask), vwf_current_font_bank) : ch;
    if (vwf_current_font_desc.attr & FONT_VWF) return ReadBankedUBYTE(vwf_current_font_desc.widths + letter, vwf_current_font_bank);
    return 8u;
}

/* Number of rows the loaded text occupies at the runtime wrap width.  This
 * mirrors ui_draw_text_buffer_char()'s control-code handling; it is only a
 * count, the real wrap happens while printing so variable values use their
 * printed width. */
UBYTE ui_text_wrapped_lines(void) BANKED {
    UBYTE * p = ui_text_data;
    UBYTE lines = 1, width = 0, printable;
    UWORD wrap_px = (UWORD)text_wrap_width << 3;

    while (*p) {
        UBYTE ch = *p++;
        printable = 1;
        switch (ch) {
            case 0x01: case 0x02: case 0x06: case 0x07: case 0x08: case 0x0b:
                p++;
                printable = 0;
                break;
            case 0x03: case 0x04:
                p += 2;
                width = 0;
                printable = 0;
                break;
            case 0x05:
                ch = *p++;
                break;
            case 0x09:
                printable = 0;
                break;
            case '\n':
            case '\r':
                lines++;
                width = 0;
                printable = 0;
                break;
            default:
                break;
        }
        if (printable) {
            UBYTE gw = ui_glyph_width(ch);
            if (wrap_px && width && ((UWORD)width + gw > wrap_px)) {
                lines++;
                width = gw;
            } else {
                width += gw;
            }
        }
    }
    return lines;
}
#endif

inline void ui_set_tile(UBYTE * addr, UBYTE tile, UBYTE bank) {
#ifdef __ia16__
    ui_set_tile_banked(addr, tile, bank);
#else
#ifdef CGB
    if (_is_CGB) {
        VBK_REG = VBK_ATTRIBUTES;
        set_vram_byte(addr, overlay_priority | ((bank) ? ((text_palette & 0x07u) | 0x08u) : (text_palette & 0x07u)));
        VBK_REG = VBK_TILES;
    }
#else
    bank;
#endif
    set_vram_byte(addr, tile);
#endif
}

/* Move to the next text row.  `scroll` enables the auto-scroll area, the
 * same behaviour as the \r control code. */
static void ui_text_next_line(UBYTE scroll) {
    if (scroll && ((ui_dest_ptr + 32u) > (UBYTE *)((((UWORD)text_scroll_addr + ((UWORD)text_scroll_height << 5)) & 0xFFE0) - 1))) {
        scroll_rect(text_scroll_addr, text_scroll_width, text_scroll_height, text_scroll_fill);
#ifdef CGB
        if (_is_CGB) {
            VBK_REG = VBK_ATTRIBUTES;
            scroll_rect(text_scroll_addr, text_scroll_width, text_scroll_height, overlay_priority | (text_palette & 0x07u));
            VBK_REG = VBK_TILES;
        }
#endif
        ui_dest_ptr = ui_dest_base;
    } else {
        ui_dest_ptr = ui_dest_base += 32u;
    }
    if (vwf_current_offset) ui_print_reset();
}

UBYTE ui_draw_text_buffer_char(void) BANKED {
    static UBYTE current_font_idx, current_text_bkg_fill, current_vwf_direction, current_text_ff_joypad, current_text_draw_speed;

    if (ui_text_ptr == 0) {
        // set the delay mask
        current_text_speed = ui_time_masks[text_draw_speed];
        // save font and color global properties
        current_font_idx        = vwf_current_font_idx;
        current_text_bkg_fill   = text_bkg_fill;
        current_vwf_direction   = vwf_direction;
        current_text_ff_joypad  = text_ff_joypad;
        current_text_draw_speed = text_draw_speed;
        // reset to first line
        // current char pointer
        ui_text_ptr = ui_text_data;
#ifdef __ia16__
        ui_line_width = 0;
#endif
        // VRAM destination
        if ((text_options & TEXT_OPT_PRESERVE_POS) == 0) {
            ui_dest_base = text_render_base_addr + 32 + 1;                  // gotoxy(1,1)
            if (vwf_direction == UI_PRINT_RIGHTTOLEFT) ui_dest_base += 17;  // right_to_left initial pos correction
            // initialize current pointer with corrected base value
            ui_dest_ptr = ui_dest_base;
            // tileno destination
            ui_print_reset();
        }
    }

    // normally runs once, but if control code encountered, then process them until printable symbol or terminator
    while (TRUE) {
        switch (*ui_text_ptr) {
            case 0x00: {
                ui_text_ptr = 0;
                text_drawn = TRUE;
                if (vwf_current_font_idx != current_font_idx) {
                    ui_font_desc_ptr_t font = ui_fonts + vwf_current_font_idx;
                    MemcpyBanked(&vwf_current_font_desc, font->ptr, sizeof(font_desc_t), vwf_current_font_bank = font->bank);
                }
                text_bkg_fill = current_text_bkg_fill;
                vwf_direction = current_vwf_direction;
                text_ff_joypad = current_text_ff_joypad;
                text_draw_speed = current_text_draw_speed;
                return FALSE;
            }
            case 0x01:
                // set text speed
                text_draw_speed = (*(++ui_text_ptr) - 1u) & 0x07u;
                current_text_speed = ui_time_masks[text_draw_speed];
                break;
            case 0x02: {
                // set current font
                current_font_idx = *(++ui_text_ptr) - 1u;
                ui_font_desc_ptr_t font = ui_fonts + current_font_idx;
                UBYTE old_flags = vwf_current_font_desc.attr;
                MemcpyBanked(&vwf_current_font_desc, font->ptr, sizeof(font_desc_t), vwf_current_font_bank = font->bank);
                if ((vwf_current_offset) && ((old_flags & FONT_VWF) != 0) && ((vwf_current_font_desc.attr & FONT_VWF) == 0)) {
                    ui_dest_ptr++;
                }
                break;
            }
            case 0x03:
                // gotoxy
                ui_dest_ptr = ui_dest_base = text_render_base_addr + (*++ui_text_ptr - 1u) + (*++ui_text_ptr - 1u) * 32u;
                if (vwf_current_offset) ui_print_reset();
#ifdef __ia16__
                ui_line_width = 0;
#endif
                break;
            case 0x04: {
                // relative gotoxy
                BYTE dx = (BYTE)(*++ui_text_ptr);
                if (dx > 0) dx--;
                BYTE dy = (BYTE)(*++ui_text_ptr);
                if (dy > 0) dy--;
                ui_dest_base = ui_dest_ptr += dx + dy * 32u;
                if (vwf_current_offset) ui_print_reset();
#ifdef __ia16__
                ui_line_width = 0;
#endif
                break;
            }
            case 0x06:
                // wait for input cancels fast forward
                if (text_ff) {
                    text_ff = FALSE;
                    INPUT_RESET;
                }
                text_ff_joypad = FALSE;
                // point to the button mask
                ui_text_ptr++;
                // if high speed then skip waiting
                if (text_draw_speed) {
                    // wait for key press (parameter is a mask)
                    if (INPUT_PRESSED(*ui_text_ptr)) {
                        // mask matches
                        text_ff_joypad = current_text_ff_joypad;
                        INPUT_RESET;
                    } else {
                        // go back to 0x06 control code
                        ui_text_ptr--;
                        current_text_speed = 0;
                        return FALSE;
                    }
                }
                current_text_speed = ui_time_masks[text_draw_speed];
                break;
            case 0x07:
                // set text color
                text_bkg_fill = (*++ui_text_ptr & 1u) ? TEXT_BKG_FILL_W : TEXT_BKG_FILL_B;
                break;
            case 0x08:
                // text direction (left-to-right or right-to-left)
                vwf_direction = (*++ui_text_ptr & 1u) ? UI_PRINT_LEFTTORIGHT : UI_PRINT_RIGHTTOLEFT;
                break;
            case 0x09:
                break;
            case '\n':  // 0x0a
                // new line
                ui_text_next_line(FALSE);
#ifdef __ia16__
                ui_line_width = 0;
#endif
                break;
            case 0x0b:
                text_palette = (((*++ui_text_ptr) - 1u) & 0x07u);
                break;
            case '\r':  // 0x0d
                // new line and scroll the text area
                ui_text_next_line(TRUE);
#ifdef __ia16__
                ui_line_width = 0;
#endif
                break;
            case 0x05:
                // escape symbol
                ui_text_ptr++;
                // fall down to default
            default:
#ifdef __ia16__
                if (text_wrap_width && (vwf_direction == UI_PRINT_LEFTTORIGHT)) {
                    UBYTE gw = ui_glyph_width(*ui_text_ptr);
                    if (ui_line_width && ((UWORD)ui_line_width + gw > ((UWORD)text_wrap_width << 3))) {
                        ui_text_next_line(TRUE);
                        ui_line_width = 0;
                    }
                    ui_line_width += gw;
                }
#endif
                if (ui_print_render(*ui_text_ptr)) {
                    ui_set_tile(ui_dest_ptr, ui_prev_tile, ui_prev_tile_bank);
                    if (vwf_direction == UI_PRINT_LEFTTORIGHT)  ui_dest_ptr++; else ui_dest_ptr--;
                }
                if (vwf_current_offset) ui_set_tile(ui_dest_ptr, ui_current_tile, ui_current_tile_bank);
                ui_text_ptr++;
                return TRUE;
        }
        ui_text_ptr++;
    }
}

void ui_update(void) BANKED {
    UBYTE flag = FALSE;

    // y should always move first
    if (win_pos_y != win_dest_pos_y) {
        if ((game_time & ui_time_masks[win_speed]) == 0) {
            UBYTE interval = (win_speed == 0) ? 2u : 1u;
            // move window up/down
            if (win_pos_y < win_dest_pos_y) win_pos_y += interval; else win_pos_y -= interval;
        }
        flag = TRUE;
    }
    if (win_pos_x != win_dest_pos_x) {
        if ((game_time & ui_time_masks[win_speed]) == 0) {
            UBYTE interval = (win_speed == 0) ? 2u : 1u;
            // move window left/right
            if (win_pos_x < win_dest_pos_x) win_pos_x += interval; else win_pos_x -= interval;
        }
        flag = TRUE;
    }

#ifdef __ia16__
    /* Apply the WX/WY-style state to the screen-2 window every frame. */
    hal_window_set(win_pos_x, win_pos_y);
#endif

    // don't draw text while moving
    if (flag) return;
    // all drawn - nothing to do
    if (text_drawn) return;
    // too fast - wait
    if ((text_ff_joypad) && (INPUT_A_OR_B_PRESSED)) {
        text_ff = TRUE;
    } else {
        if (game_time & current_text_speed) return;
    }
    // render next char
    do {
        flag = ui_draw_text_buffer_char();
    } while (((text_ff) || (text_draw_speed == 0)) && (!text_drawn));
    // play sound (the WonderSwan audio driver is a stub)
    if ((flag) && (text_sound_bank != SFX_STOP_BANK)) music_play_sfx(text_sound_bank, text_sound_data, text_sound_mask, MUSIC_SFX_PRIORITY_NORMAL);
}

UBYTE ui_run_menu(const menu_item_t FAR * start_item, UBYTE bank, UBYTE options, UBYTE count, UBYTE start_index) BANKED {
    menu_item_t current_menu_item;
    UBYTE current_index = ((options & MENU_SET_START) ? start_index : 1u), next_index = 0u;
    // copy first menu item
    MemcpyBanked(&current_menu_item, start_item + (current_index - 1u), sizeof(menu_item_t), bank);

    // draw menu cursor
#ifdef CGB
    if (_is_CGB) {
        // TODO: VBK_REG + set_win_tile_xy can be replaced with set_win_attribute_xy after gbdk-2020 commit fd44443
        VBK_REG = VBK_ATTRIBUTES;
        set_win_tile_xy(current_menu_item.X, current_menu_item.Y, overlay_priority | (text_palette & 0x07u));
        VBK_REG = VBK_TILES;
    }
#endif
    set_win_tile_xy(current_menu_item.X, current_menu_item.Y, ui_cursor_tile);

    // menu loop
    while (TRUE) {
        input_update();
        ui_update();

        toggle_shadow_OAM();
        camera_update();
        scroll_update();
        actors_update();
        actors_render();
        projectiles_render();
        activate_shadow_OAM();

        game_time++;
        wait_vbl_done();

        if (INPUT_UP_PRESSED) {
            next_index = current_menu_item.iU;
        } else if (INPUT_DOWN_PRESSED) {
            next_index = current_menu_item.iD;
        } else if (INPUT_LEFT_PRESSED) {
            next_index = current_menu_item.iL;
        } else if (INPUT_RIGHT_PRESSED) {
            next_index = current_menu_item.iR;
        } else if (INPUT_A_PRESSED) {
            return ((current_index == count) && (options & MENU_CANCEL_LAST)) ? 0u : current_index;
        } else if ((INPUT_B_PRESSED) && (options & MENU_CANCEL_B))  {
            return 0u;
        } else {
            continue;
        }

        if (!next_index) continue;

        // update current index
        current_index = next_index;
        // erase old cursor
#ifdef CGB
        if (_is_CGB) {
            // TODO: VBK_REG + set_win_tile_xy can be replaced with set_win_attribute_xy after gbdk-2020 commit fd44443
            VBK_REG = VBK_ATTRIBUTES;
            set_win_tile_xy(current_menu_item.X, current_menu_item.Y, overlay_priority | (text_palette & 0x07u));
            VBK_REG = VBK_TILES;
        }
#endif
        set_win_tile_xy(current_menu_item.X, current_menu_item.Y, ui_bg_tile);
        // read menu data
        MemcpyBanked(&current_menu_item, start_item + current_index - 1u, sizeof(menu_item_t), bank);
        // put new cursor
#ifdef CGB
        if (_is_CGB) {
            // TODO: VBK_REG + set_win_tile_xy can be replaced with set_win_attribute_xy after gbdk-2020 commit fd44443
            VBK_REG = VBK_ATTRIBUTES;
            set_win_tile_xy(current_menu_item.X, current_menu_item.Y, overlay_priority | (text_palette & 0x07u));
            VBK_REG = VBK_TILES;
        }
#endif
        set_win_tile_xy(current_menu_item.X, current_menu_item.Y, ui_cursor_tile);
        // reset next index
        next_index = 0;
    };
}

void ui_run_modal(UBYTE wait_flags) BANKED {
    UBYTE fail;
    input_update();
    do {
        fail = FALSE;

        if (wait_flags & UI_WAIT_WINDOW)
            if ((win_pos_x != win_dest_pos_x) || (win_pos_y != win_dest_pos_y)) fail = TRUE;
        if (wait_flags & UI_WAIT_TEXT)
            if (!text_drawn) fail = TRUE;
        if (wait_flags & UI_WAIT_BTN_A)
            if (!INPUT_A_PRESSED) fail = TRUE;
        if (wait_flags & UI_WAIT_BTN_B)
            if (!INPUT_B_PRESSED) fail = TRUE;
        if (wait_flags & UI_WAIT_BTN_ANY)
            if (!INPUT_ANY_PRESSED) fail = TRUE;

        if (!fail) return;

        ui_update();

        toggle_shadow_OAM();
        camera_update();
        scroll_update();
        actors_update();
        actors_render();
        projectiles_render();
        activate_shadow_OAM();

        game_time++;
        wait_vbl_done();
        input_update();
    } while (fail);
}
