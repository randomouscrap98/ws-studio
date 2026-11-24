#pragma bank 255

#include <string.h>
#include <stdlib.h>

#include "system.h"
#include "vm.h"

#include "vm_ui.h"

#include "ui.h"
#include "input.h"
#include "scroll.h"
#include "gbs_types.h"
#include "bankdata.h"
#include "data_manager.h"
#include "data/data_bootstrap.h"

#ifdef __ia16__
#include "hal.h"
#endif

BANKREF(VM_UI)

typedef struct set_submap_params_t {
    UBYTE x;
    UBYTE _pad0;
    UBYTE y;
    UBYTE _pad1;
    UBYTE w;
    UBYTE _pad2;
    UBYTE h;
    UBYTE _pad3;
    UBYTE scene_x;
    UBYTE _pad4;
    UBYTE scene_y;
} set_submap_params_t;


void ui_draw_frame(UBYTE x, UBYTE y, UBYTE width, UBYTE height) BANKED;

#ifdef __ia16__
/* vm_ui_a.s keeps the fixed-width request here. */
static UBYTE _itoa_fmt_len;
#else
extern UBYTE _itoa_fmt_len;
UBYTE itoa_fmt(INT16 v, UBYTE * d) OLDCALL BANKED PRESERVES_REGS(b, c);
#endif

#ifdef __ia16__
/* vm_ui_a.s _itoa_fmt / .utoa_fmt: decimal, '-' for negative values, and
 * %Dn zero padding.  dlen is set by itoa_format before the call and counts
 * digits only; the sign is written in addition to it. */
static UBYTE itoa_fmt(INT16 v, UBYTE * d) {
    UBYTE * start = d;
    UBYTE digits[5];
    UBYTE count = 0;
    UBYTE width = _itoa_fmt_len;
    UWORD value;

    if (v < 0) {
        if (_itoa_fmt_len) _itoa_fmt_len--;
        *d++ = '-';
        value = (UWORD)(-(INT32)v);
    } else {
        value = (UWORD)v;
    }

    do {
        digits[count++] = (UBYTE)('0' + (value % 10u));
        value /= 10u;
    } while (value);

    if (width >= 5u) {
        while (width > 5u) {
            *d++ = '0';
            width--;
        }
        _itoa_fmt_len = 5u;
        width = 5u;
    }
    while (count < width) digits[count++] = '0';

    while (count) *d++ = digits[--count];
    return (UBYTE)(d - start);
}

static void reverse_text(UBYTE * s) {
    UBYTE * end = s;
    while (*end) end++;
    while (s < --end) {
        UBYTE t = *s;
        *s++ = *end;
        *end = t;
    }
}
#else
#define reverse_text reverse
#endif

inline UBYTE itoa_format(INT16 v, UBYTE * d, UBYTE dlen) {
    _itoa_fmt_len = dlen;
    UBYTE len = itoa_fmt(v, d);
    if (vwf_direction != UI_PRINT_LEFTTORIGHT) reverse_text(d);
    return len;
}

/* Script strings are far ROM on the WonderSwan and near ROM on the GB. */
typedef const UBYTE FAR * ui_text_src_t;

static ui_text_src_t load_text(ui_text_src_t s, INT16 * args) NONBANKED {
    unsigned char * d = ui_text_data;
    while (*s) {
        if (*s == '%') {
            switch (*++s) {
                // variable value of fixed width, zero padded
                case 'D':
                    d += itoa_format(*args, d, *++s - '0');
                    break;
                // variable value
                case 'd':
                    d += itoa_format(*args, d, 0);
                    break;
                // char from variable
                case 'c':
                    *d++ = (unsigned char)(*args);
                    break;
                // text tempo from variable
                case 't':
                    *d++ = 0x01u;
                    *d++ = (unsigned char)(*args) + 0x02u;
                    break;
                // font index from variable
                case 'f':
                    *d++ = 0x02u;
                    *d++ = (unsigned char)(*args) + 0x01u;
                    break;
                // excape % symbol
                case '%':
                    s++;
                default:
                    s--;
                    *d++ = *s++;
                    continue;
            }
        } else {
            *d++ = *s++;
            continue;
        }
        s++; args--;
    }
    *d = 0;
    return s + 1;
}

// renders UI text into buffer
void vm_load_text(DUMMY0_t dummy0, DUMMY1_t dummy1, SCRIPT_CTX * THIS, UBYTE nargs) OLDCALL NONBANKED {
    dummy0; dummy1; // suppress warnings
    SWITCH_ROM(THIS->bank);
    INT16 * dargs = ui_text_data + (sizeof(ui_text_data) - sizeof(INT16));
#ifdef __ia16__
    ui_text_src_t sargs = THIS->PC;
    while (nargs--) {
        INT16 idx = (INT16)(sargs[0] | ((UWORD)sargs[1] << 8));
        sargs += 2;
        *dargs-- = *((INT16 *)VM_REF_TO_PTR(idx));
    }
    THIS->PC = load_text(sargs, (INT16 *)(ui_text_data + (sizeof(ui_text_data) - sizeof(INT16))));
#else
    const INT16 * sargs = THIS->PC;
    while (nargs--) {
        *dargs-- = *((INT16 *)VM_REF_TO_PTR(*sargs));
        ++sargs;
    }
    THIS->PC = (const UBYTE FAR *)load_text((const unsigned char *)sargs, (INT16 *)(ui_text_data + (sizeof(ui_text_data) - sizeof(INT16))));
#endif
}

#ifndef __ia16__
// renders UI text into buffer indirectly
void vm_load_text_ex(DUMMY0_t dummy0, DUMMY1_t dummy1, SCRIPT_CTX * THIS, UBYTE n) OLDCALL NONBANKED {
    dummy0; dummy1; // suppress warnings
    INT16* arg0 = VM_REF_TO_PTR(FN_ARG0);
    SWITCH_ROM(*(UBYTE *)(arg0));
    load_text(*(const unsigned char **)(arg0 - 1), (INT16 *)(arg0 - 2));
    if (n) THIS->stack_ptr -= n;
}
#endif

// start displaying text
void vm_display_text(SCRIPT_CTX * THIS, UBYTE options, UBYTE start_tile) OLDCALL BANKED {
    THIS;

    INPUT_RESET;
    text_options = options;
    text_drawn = text_ff = FALSE;

#ifdef CGB
        if (_is_CGB) {
            if (start_tile >= (UBYTE)((0x100 - TEXT_BUFFER_START) + (0x100 - TEXT_BUFFER_START_BANK1))) {
                return;
            } else if (start_tile >= (UBYTE)(0x100 - TEXT_BUFFER_START)) {
                ui_set_start_tile(TEXT_BUFFER_START_BANK1 + (start_tile - (UBYTE)(0x100 - TEXT_BUFFER_START)), 1);
            } else {
                ui_set_start_tile(TEXT_BUFFER_START + start_tile, 0);
            }
        } else {
#endif
            if (start_tile < (UBYTE)(0x100 - TEXT_BUFFER_START)) ui_set_start_tile(TEXT_BUFFER_START + start_tile, 0);
#ifdef CGB
        }
#endif

}

// switch text rendering to window or background
void vm_switch_text_layer(SCRIPT_CTX * THIS, UBYTE target) OLDCALL BANKED {
    THIS;
    if (target) text_render_base_addr = GetWinAddr(); else text_render_base_addr = GetBkgAddr();
#ifdef __ia16__
    /* VM_OVERLAY_TEXT_LAYOUT re-enables wrapping after the text is loaded. */
    text_wrap_width = 0;
#endif
}

// set position of overlayed window
void vm_overlay_setpos(SCRIPT_CTX * THIS, UBYTE pos_x, UBYTE pos_y) OLDCALL BANKED {
    THIS;
    ui_set_pos(pos_x << 3, pos_y << 3);
}

// wait until overlay window reaches destination
void vm_overlay_wait(SCRIPT_CTX * THIS, UBYTE is_modal, UBYTE wait_flags) OLDCALL BANKED {
    if (is_modal) {
        ui_run_modal(wait_flags);
        return;
    }

    UBYTE fail = 0;
    if (wait_flags & UI_WAIT_WINDOW)
        if ((win_pos_x != win_dest_pos_x) || (win_pos_y != win_dest_pos_y)) fail = 1;
    if (wait_flags & UI_WAIT_TEXT)
        if (!text_drawn) fail = 1;
    if (wait_flags & UI_WAIT_BTN_A)
        if (!INPUT_A_PRESSED) fail = 1;
    if (wait_flags & UI_WAIT_BTN_B)
        if (!INPUT_B_PRESSED) fail = 1;
    if (wait_flags & UI_WAIT_BTN_ANY)
        if (!INPUT_ANY_PRESSED) fail = 1;

    if (fail) {
        THIS->waitable = 1;
        THIS->PC -= INSTRUCTION_SIZE + sizeof(is_modal) + sizeof(wait_flags);
    }
}

// set position of overlayed window
void vm_overlay_move_to(SCRIPT_CTX * THIS, UBYTE pos_x, UBYTE pos_y, BYTE speed) OLDCALL BANKED {
    THIS;
    if (speed == UI_IN_SPEED) {
        speed = text_in_speed;
    } else if (speed == UI_OUT_SPEED) {
        speed = text_out_speed;
    }
#ifdef __ia16__
    /* .MENU_CLOSED_Y (0xFF) means the runtime bottom edge, so the close
     * animation works on both the 18-row and 28-row logical screens. */
    if (pos_x == 0xFFu) pos_x = text_layout_x;
    if (pos_y == 0xFFu) pos_y = hal_screen_h;
#endif
    ui_move_to(pos_x << 3, pos_y << 3, speed);
}

// set autoscroll parameters
void vm_overlay_set_scroll(SCRIPT_CTX * THIS, UBYTE x, UBYTE y, UBYTE w, UBYTE h, UBYTE color) OLDCALL BANKED {
    THIS;
    text_scroll_addr = GetWinAddr() + (y << 5) + x;
    text_scroll_width = w; text_scroll_height = h;
    text_scroll_fill = (color) ? ui_white_tile : ui_black_tile;
#ifdef __ia16__
    /* An explicit scroll area is authored layout; drop runtime wrapping. */
    text_wrap_width = 0;
#endif
}

#ifdef __ia16__
// lays out a standard dialogue/choice/menu box from the intent in the script
void vm_overlay_text_layout(SCRIPT_CTX * THIS, UBYTE flags, UBYTE text_x, UBYTE text_y, UBYTE text_height, UBYTE min_height, UBYTE max_height, BYTE speed) OLDCALL BANKED {
    THIS;
    UBYTE frame = (flags & UI_TEXT_FRAME) ? 1u : 0u;
    UBYTE avatar = (flags & UI_TEXT_AVATAR) ? 2u : 0u;
    UBYTE box_x = (flags & UI_TEXT_MENU) ? (hal_screen_w >> 1) : 0u;
    UBYTE box_w = (UBYTE)(hal_screen_w - box_x);
    UBYTE scroll_w = (UBYTE)(box_w - frame - avatar - text_x);
    UBYTE box_h;

    if (scroll_w > box_w) scroll_w = box_w;
    text_layout_x = box_x;
    text_wrap_width = scroll_w;
    if (min_height == max_height) {
        /* Fixed-size choice/menu boxes: skip the wrapped-line scan. */
        box_h = max_height;
    } else {
        UBYTE lines = ui_text_wrapped_lines();
        if (avatar && (lines > 1u)) lines--;  /* avatar prefix adds one row */
        box_h = (UBYTE)(((lines < text_height) ? lines : text_height) + text_y + frame);
        if (box_h < min_height) box_h = min_height;
        if (box_h > max_height) box_h = max_height;
    }
    if (box_h > hal_screen_h) box_h = hal_screen_h;

    if (flags & UI_TEXT_CLEAR)
        vm_overlay_clear(THIS, 0, 0, box_w, box_h, 1u, frame ? UI_DRAW_FRAME : 0u);

    text_scroll_addr = GetWinAddr() + ((UWORD)text_y << 5) + text_x + avatar;
    text_scroll_width = scroll_w;
    text_scroll_height = text_height;
    text_scroll_fill = ui_white_tile;

    if ((flags & UI_TEXT_STATIC) == 0u) {
        UBYTE target_y = (flags & UI_TEXT_TOP) ? 0u : (UBYTE)(hal_screen_h - box_h);
        if (speed == UI_IN_SPEED) speed = text_in_speed;
        else if (speed == UI_OUT_SPEED) speed = text_out_speed;
        if (flags & UI_TEXT_JUMP)
            ui_set_pos(box_x << 3, ((flags & UI_TEXT_TOP) ? box_h : hal_screen_h) << 3);
        ui_move_to(box_x << 3, target_y << 3, speed);
    }
}
#endif

// clears overlay window
void vm_overlay_clear(SCRIPT_CTX * THIS, UBYTE x, UBYTE y, UBYTE w, UBYTE h, UBYTE color, UBYTE options) OLDCALL BANKED {
    THIS;
    text_bkg_fill = (color) ? TEXT_BKG_FILL_W : TEXT_BKG_FILL_B;
    if (options & UI_DRAW_FRAME) {
        ui_draw_frame(x, y, w, h);
        if (options & UI_AUTOSCROLL) vm_overlay_set_scroll(THIS, x + 1, y + 1, w - 2, h - 2, color);
    } else {
#ifdef CGB
        if (_is_CGB) {
            VBK_REG = VBK_ATTRIBUTES;
            fill_win_rect(x, y, w, h, overlay_priority | (text_palette & 0x07u));
            VBK_REG = VBK_TILES;
        }
#endif
        fill_win_rect(x, y, w, h, ((color) ? ui_white_tile : ui_black_tile));
        if (options & UI_AUTOSCROLL) vm_overlay_set_scroll(THIS, x, y, w, h, color);
    }
}

// shows overlay
void vm_overlay_show(SCRIPT_CTX * THIS, UBYTE pos_x, UBYTE pos_y, UBYTE color, UBYTE options) OLDCALL BANKED {
    THIS;
#ifdef __ia16__
    if ((pos_x < hal_screen_w) && (pos_y < hal_screen_h))
        vm_overlay_clear(THIS, 0, 0, (UBYTE)(hal_screen_w - pos_x),
                         (UBYTE)(hal_screen_h - pos_y), color, options);
#else
    if ((pos_x < 20u) && (pos_y < 18u)) vm_overlay_clear(THIS, 0, 0, 20u - pos_x, 18u - pos_y, color, options);
#endif
    ui_set_pos(pos_x << 3, pos_y << 3);
}

void vm_choice(SCRIPT_CTX * THIS, INT16 idx, UBYTE options, UBYTE count) OLDCALL BANKED {
    INT16 * v = VM_REF_TO_PTR(idx);
    *v = (count) ? ui_run_menu((const menu_item_t FAR *)(THIS->PC), THIS->bank, options, count, MAX(1, MIN(count, *v))) : 0;
    THIS->PC += sizeof(menu_item_t) * count;
}

void vm_set_font(SCRIPT_CTX * THIS, UBYTE font_index) OLDCALL BANKED {
    THIS;
    vwf_current_font_idx = font_index;
    vwf_current_font_bank = ui_fonts[font_index].bank;
    MemcpyBanked(&vwf_current_font_desc, ui_fonts[font_index].ptr, sizeof(font_desc_t), vwf_current_font_bank);
}

void vm_overlay_scroll(SCRIPT_CTX * THIS, UBYTE x, UBYTE y, UBYTE w, UBYTE h, UBYTE color) OLDCALL BANKED {
    THIS;
    UBYTE * base_addr = GetWinAddr() + (y << 5) + x;
#ifdef CGB
    if (_is_CGB) {
        VBK_REG = VBK_ATTRIBUTES;
        scroll_rect(base_addr, w, h, overlay_priority | (text_palette & 0x07u));
        VBK_REG = VBK_TILES;
    }
#endif
    scroll_rect(base_addr, w, h, ((color) ? ui_white_tile : ui_black_tile));
}

void set_xy_win_submap(const UBYTE FAR * source, UBYTE bank, UBYTE width, UBYTE x, UBYTE y, UBYTE w, UBYTE h) OLDCALL;

void vm_overlay_set_submap(SCRIPT_CTX * THIS, UBYTE x, UBYTE y, UBYTE w, UBYTE h, UBYTE scene_x, UBYTE scene_y) OLDCALL BANKED {
    THIS;
    UWORD offset = (scene_y * image_tile_width) + scene_x;
#ifdef CGB
    if (_is_CGB) {
        VBK_REG = VBK_ATTRIBUTES;
        set_xy_win_submap(image_attr_ptr + offset, image_attr_bank, image_tile_width, x, y, w, h);
        VBK_REG = VBK_TILES;
    }
#endif
    set_xy_win_submap(image_ptr + offset, image_bank, image_tile_width, x, y, w, h);
}

void vm_overlay_set_submap_ex(SCRIPT_CTX * THIS, INT16 params_idx) OLDCALL BANKED {
    set_submap_params_t * params = VM_REF_TO_PTR(params_idx);
    UWORD offset = (params->scene_y * image_tile_width) + params->scene_x;
#ifdef CGB
    if (_is_CGB) {
        VBK_REG = VBK_ATTRIBUTES;
        set_xy_win_submap(image_attr_ptr + offset, image_attr_bank, image_tile_width, params->x, params->y, params->w, params->h);
        VBK_REG = VBK_TILES;
    }
#endif
    set_xy_win_submap(image_ptr + offset, image_bank, image_tile_width, params->x, params->y, params->w, params->h);
}

void vm_overlay_set_map(SCRIPT_CTX * THIS, INT16 idx, INT16 x_idx, INT16 y_idx, UBYTE bank, const background_t FAR * background) OLDCALL BANKED {
    far_ptr_t tilemap;
    UBYTE x = *((x_idx < 0) ? THIS->stack_ptr + x_idx : script_memory + x_idx);
    UBYTE y = *((y_idx < 0) ? THIS->stack_ptr + y_idx : script_memory + y_idx);
    UBYTE w = ReadBankedUBYTE((const void FAR *)&(background->width), bank);
    UBYTE h = ReadBankedUBYTE((const void FAR *)&(background->height), bank);
#ifdef CGB
    if (_is_CGB) {
        ReadBankedFarPtr(&tilemap, (void *)&(background->cgb_tilemap_attr), bank);
        if (tilemap.bank) {
            VBK_REG = VBK_ATTRIBUTES;
            SetBankedWinTiles(x, y, w, h, tilemap.ptr, tilemap.bank);
            VBK_REG = VBK_TILES;
        }
    }
#endif
    _map_tile_offset = *(INT16 *)(VM_REF_TO_PTR(idx));
    ReadBankedFarPtr(&tilemap, (const void FAR *)&(background->tilemap), bank);
    SetBankedWinTiles(x, y, w, h, tilemap.ptr, tilemap.bank);
    _map_tile_offset = 0;
}

void vm_set_text_sound(SCRIPT_CTX * THIS, UBYTE bank, const UBYTE FAR * offset, UBYTE channel_mask) OLDCALL BANKED {
    THIS;
    text_sound_bank = bank;
    text_sound_data = offset;
    text_sound_mask = channel_mask;
}
