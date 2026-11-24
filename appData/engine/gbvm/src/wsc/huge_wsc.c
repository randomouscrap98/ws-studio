/* hUGEDriver in C for the WonderSwan Color.
 *
 * This is a direct port of appData/engine/gbvm/third-party/HUGE_TRACKER/
 * hUGEDriver.asm (the GB Studio 4.3.2 vendored copy).  The GB assembly is
 * still used for GB builds; this file runs on WSC and writes GB APU
 * registers into huge_apu instead of 0xFF10..0xFF3F.
 */

#include <stdint.h>
#include <stddef.h>

#include "compat.h"
#include "hUGEDriver.h"
#include "huge_wsc.h"
#include "wsc_sound.h"

huge_apu_t huge_apu;
huge_apu_log_entry_t huge_apu_log[HUGE_APU_LOG_SIZE] WSC_UPPER_RAM;
volatile uint16_t huge_apu_log_head;

volatile unsigned char hUGE_current_wave;
volatile unsigned char hUGE_mute_mask;

/* Monotonic driver ticks since the last huge_song_init.  The oracle uses it
 * because an all-muted song produces no APU writes to count. */
volatile uint16_t huge_driver_ticks;

#define NO_NOTE 90
#define HUGE_NO_WAVE 100
#define PATTERN_LENGTH 64

typedef struct huge_channel_t {
    uint16_t period;            /* channel_periodN */
    uint16_t toneporta_target;
    uint8_t note;               /* channel_noteN */
    uint8_t highmask;
    uint8_t step_width;         /* channel 4 only */
    uint8_t vibrato_phase;      /* unused by the driver, kept for the layout */
    uint8_t envelope;           /* channel 1/2 initial 0xF0 */
    const uint8_t FAR *table;   /* subpattern pointer */
    uint8_t table_row;
} huge_channel_t;

static struct {
    uint8_t ticks_per_row;
    uint8_t order_cnt;
    const uint8_t FAR *const FAR *order[4];
    const hUGEDutyInstr_t FAR *duty_instruments;
    const hUGEWaveInstr_t FAR *wave_instruments;
    const hUGENoiseInstr_t FAR *noise_instruments;
    const hUGERoutine_t FAR *routines;
    const uint8_t FAR *waves;
    const uint8_t FAR *pattern[4];

    uint8_t counter;
    uint8_t tick;
    uint8_t row_break;
    uint8_t next_order;
    uint8_t row;
    uint8_t current_order;

    huge_channel_t ch[4];

    uint16_t group;
} huge;

static void huge_apu_log_write(uint8_t reg, uint8_t value) {
    uint16_t head = huge_apu_log_head;
    uint16_t index = (uint16_t)(head & (HUGE_APU_LOG_SIZE - 1));
    huge_apu_log_entry_t FAR *entry = &huge_apu_log[index];

    entry->group = huge.group;
    entry->reg = reg;
    entry->value = value;
    huge_apu_log_head = (uint16_t)(head + 1);
}

/* SameBoy's APU read masks (Core/apu.c GB_apu_read), for the registers the
 * driver reads.  The unmasked bits read back as ones on the GB. */
static const uint8_t huge_read_mask[HUGE_APU_SIZE] = {
    0x80, 0x3F, 0x00, 0xFF, 0xBF, /* NR10..NR14 */
    0xFF, 0x3F, 0x00, 0xFF, 0xBF, /* 0x15, NR21..NR24 */
    0x7F, 0xFF, 0x9F, 0xFF, 0xBF, /* NR30..NR34 */
    0xFF, 0xFF, 0xFF, 0x00, 0x00, /* 0x1F, NR41..NR44 */
    0x00, 0x00, 0x70, 0xFF, 0xFF, /* NR50..NR52, unused */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, /* unused */
    /* Wave RAM is fully readable. */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

uint8_t huge_apu_read(uint8_t reg) {
    if (reg >= HUGE_APU_SIZE)
        return 0xFF;
    return (uint8_t)(huge_apu.regs[reg] | huge_read_mask[reg]);
}

void huge_apu_write(uint8_t reg, uint8_t value) {
    if (reg >= HUGE_APU_SIZE)
        return;
    /* Global sound disable does not matter to this driver: it never writes
     * NR52 and the engine only writes it through music_init(). */
    huge_apu.regs[reg] = value;
    huge_apu_log_write(reg, value);
    wsc_sound_apu_write(reg, value);
}

static uint16_t note_period(uint8_t note) {
    static const uint16_t note_table[72] = {
        44, 156, 262, 363, 457, 547, 631, 710, 786, 854, 923, 986,
        1046, 1102, 1155, 1205, 1253, 1297, 1339, 1379, 1417, 1452,
        1486, 1517, 1546, 1575, 1602, 1627, 1650, 1673, 1694, 1714,
        1732, 1750, 1767, 1783, 1798, 1812, 1825, 1837, 1849, 1860,
        1871, 1881, 1890, 1899, 1907, 1915, 1923, 1930, 1936, 1943,
        1949, 1954, 1959, 1964, 1969, 1974, 1978, 1982, 1985, 1988,
        1992, 1995, 1998, 2001, 2004, 2006, 2009, 2011, 2013, 2015
    };
    return note_table[note];
}

/* The polynomial counter formula from hUGEDriver.asm / RichardULZ. */
static uint8_t note_poly(uint8_t note) {
    uint8_t a = (uint8_t)(note + 192);
    uint8_t l;
    uint8_t h;

    a = (uint8_t)~a;
    if (a < 7)
        return a;

    h = a;
    a >>= 2;
    a--;
    l = a;
    a = (uint8_t)((h & 3) + 4);
    l = (uint8_t)((l << 4) | (l >> 4));
    return (uint8_t)(a | l);
}

static uint8_t muted(uint8_t channel) {
    return (uint8_t)(hUGE_mute_mask & (1u << channel));
}

static uint8_t swap_nibbles(uint8_t value) {
    return (uint8_t)((value << 4) | (value >> 4));
}

/* Register bases of NRx2 (the envelope register) for the four channels.
 * gcc-ia16 implements ``channel * 5`` with ``AAD 5``; the WonderSwan V30MZ
 * (and the beetle-wswan core) treat the AAD immediate as 10, so a literal
 * multiply would give the wrong channel.  A table avoids the instruction. */
static const uint8_t channel_env_reg[4] = { 0x02, 0x07, 0x0C, 0x11 };

static void get_current_row(const uint8_t FAR *pattern, uint8_t row,
                            uint8_t *note, uint8_t *b, uint8_t *c) {
    const uint8_t FAR *p = pattern + (uint16_t)row * 3;
    *note = p[0];
    *b = p[1];
    *c = p[2];
}

static const void FAR *instrument_ptr_duty(uint8_t b) {
    uint8_t id = (uint8_t)(b >> 4);
    if (id == 0)
        return NULL;
    return (const void FAR *)(huge.duty_instruments + (uint16_t)(id - 1));
}

static const void FAR *instrument_ptr_wave(uint8_t b) {
    uint8_t id = (uint8_t)(b >> 4);
    if (id == 0)
        return NULL;
    return (const void FAR *)(huge.wave_instruments + (uint16_t)(id - 1));
}

static const void FAR *instrument_ptr_noise(uint8_t b) {
    uint8_t id = (uint8_t)(b >> 4);
    if (id == 0)
        return NULL;
    return (const void FAR *)(huge.noise_instruments + (uint16_t)(id - 1));
}

static void load_patterns(uint8_t c) {
    uint8_t channel;

    for (channel = 0; channel < 4; channel++) {
        const uint8_t FAR *const FAR *order = huge.order[channel];
        uint16_t index = (uint16_t)(c >> 1);
        huge.pattern[channel] = order[index];
    }
}

static void update_ch3_waveform(uint8_t wave) {
    const uint8_t FAR *src;
    uint8_t old_nr51;
    uint8_t i;

    hUGE_current_wave = wave;
    src = huge.waves + (uint16_t)wave * 16;

    old_nr51 = huge_apu_read(HUGE_APU_NR51);
    huge_apu_write(HUGE_APU_NR51, (uint8_t)(old_nr51 & 0xBB));
    huge_apu_write(HUGE_APU_NR30_OFFSET, 0x00);
    for (i = 0; i < 16; i++)
        huge_apu_write((uint8_t)(HUGE_APU_WAVE + i), src[i]);
    huge_apu_write(HUGE_APU_NR30_OFFSET, 0x80);
    huge_apu_write(HUGE_APU_NR51, old_nr51);
}

/* update_channel_freq: for CH4 ``period`` carries the note id in its low
 * byte, exactly like the assembly's DE argument. */
static void update_channel_freq(uint8_t channel, uint16_t period,
                                uint8_t highmask) {
    if (muted(channel))
        return;

    switch (channel) {
    case 0:
        huge.ch[0].period = period;
        huge_apu_write(HUGE_APU_NR13_OFFSET, (uint8_t)period);
        huge_apu_write(HUGE_APU_NR14_OFFSET,
                       (uint8_t)((period >> 8) | highmask));
        break;
    case 1:
        huge.ch[1].period = period;
        huge_apu_write(HUGE_APU_NR23_OFFSET, (uint8_t)period);
        huge_apu_write(HUGE_APU_NR24_OFFSET,
                       (uint8_t)((period >> 8) | highmask));
        break;
    case 2:
        huge.ch[2].period = period;
        huge_apu_write(HUGE_APU_NR33_OFFSET, (uint8_t)period);
        huge_apu_write(HUGE_APU_NR34_OFFSET,
                       (uint8_t)((period >> 8) | highmask));
        break;
    default: {
        uint8_t poly = note_poly((uint8_t)period);
        huge_apu_write(HUGE_APU_NR43_OFFSET,
                       (uint8_t)(poly | huge.ch[3].step_width));
        huge_apu_write(HUGE_APU_NR44_OFFSET, highmask);
        break;
    }
    }
}

static void play_note(uint8_t channel) {
    if (muted(channel))
        return;

    switch (channel) {
    case 0:
        huge_apu_write(HUGE_APU_NR13_OFFSET, (uint8_t)huge.ch[0].period);
        huge_apu_write(HUGE_APU_NR14_OFFSET,
                       (uint8_t)((huge.ch[0].period >> 8) |
                                 huge.ch[0].highmask));
        break;
    case 1:
        huge_apu_write(HUGE_APU_NR23_OFFSET, (uint8_t)huge.ch[1].period);
        huge_apu_write(HUGE_APU_NR24_OFFSET,
                       (uint8_t)((huge.ch[1].period >> 8) |
                                 huge.ch[1].highmask));
        break;
    case 2: {
        /* The assembly kills and re-enables CH3 around the trigger to avoid
         * corrupting wave RAM, and temporarily clears the CH3 pan bits. */
        uint8_t old_nr51 = huge_apu_read(HUGE_APU_NR51);
        huge_apu_write(HUGE_APU_NR51, (uint8_t)(old_nr51 & 0xBB));
        huge_apu_write(HUGE_APU_NR30_OFFSET, 0x00);
        huge_apu_write(HUGE_APU_NR30_OFFSET, 0xFF);
        huge_apu_write(HUGE_APU_NR33_OFFSET, (uint8_t)huge.ch[2].period);
        huge_apu_write(HUGE_APU_NR34_OFFSET,
                       (uint8_t)((huge.ch[2].period >> 8) |
                                 huge.ch[2].highmask));
        huge_apu_write(HUGE_APU_NR51, old_nr51);
        break;
    }
    default:
        huge_apu_write(HUGE_APU_NR43_OFFSET, (uint8_t)huge.ch[3].period);
        huge_apu_write(HUGE_APU_NR44_OFFSET, huge.ch[3].highmask);
        break;
    }
}

static void note_cut(uint8_t channel) {
    uint8_t reg = channel_env_reg[channel & 3];

    huge_apu_write(reg, 0x00);
    if (channel != 2)
        huge_apu_write((uint8_t)(reg + 2), 0xFF);
}

static void do_table(uint8_t channel);

/* Effect functions return true when the caller must skip play_note()
 * (the assembly's ret_dont_play_note). */
static uint8_t fx_arpeggio(uint8_t channel, uint8_t c) {
    uint8_t a = (uint8_t)(huge.counter - 1);
    uint8_t note;
    uint16_t period;

    while (a >= 3)
        a -= 3;

    if (a == 0)
        note = (uint8_t)(huge.ch[channel].note + (c & 0x0F));
    else if (a == 1)
        note = (uint8_t)(huge.ch[channel].note + (c >> 4));
    else
        note = huge.ch[channel].note;

    period = note_period(note);
    update_channel_freq(channel, period, 0);
    return 0;
}

static uint8_t fx_porta_up(uint8_t channel, uint8_t c, uint8_t tick) {
    if (tick == 0)
        return 0;
    update_channel_freq(channel, (uint16_t)(huge.ch[channel].period + c), 0);
    return 0;
}

static uint8_t fx_porta_down(uint8_t channel, uint8_t c, uint8_t tick) {
    if (tick == 0)
        return 0;
    update_channel_freq(channel, (uint16_t)(huge.ch[channel].period - c), 0);
    return 0;
}

static uint8_t fx_toneporta(uint8_t channel, uint8_t c, uint8_t tick) {
    if (tick == 0) {
        huge.ch[channel].toneporta_target =
            note_period(huge.ch[channel].note);
        return 1;
    }

    {
        uint16_t current = huge.ch[channel].period;
        uint16_t target = huge.ch[channel].toneporta_target;
        uint16_t next = current;

        if (current < target) {
            next = (uint16_t)(current + c);
            if (next > target)
                next = target;
        } else if (current > target) {
            if ((uint16_t)(current - c) > current) {
                next = target;
            } else {
                next = (uint16_t)(current - c);
                if (next < target)
                    next = target;
            }
        }
        huge.ch[channel].period = next;
        update_channel_freq(channel, next,
                            (uint8_t)(huge.ch[channel].highmask & 0x7F));
    }
    return 0;
}

static uint8_t fx_vibrato(uint8_t channel, uint8_t c, uint8_t tick) {
    uint8_t speed;
    uint16_t period;

    if (tick == 0)
        return 0;

    speed = (uint8_t)(c >> 4);
    period = note_period(huge.ch[channel].note);
    if (!(huge.counter & speed))
        period = (uint16_t)(period + (c & 0x0F));
    update_channel_freq(channel, period, 0);
    return 0;
}

static uint8_t fx_set_master_volume(uint8_t c, uint8_t tick) {
    if (tick == 0)
        huge_apu_write(HUGE_APU_NR50_OFFSET, c);
    return 0;
}

static uint8_t fx_call_routine(uint8_t channel, uint8_t c, uint8_t tick) {
    uint8_t id = (uint8_t)(c & 0x0F);
    hUGERoutine_t fn = huge.routines[id];
    fn(tick, (unsigned int)(((unsigned int)channel << 8) | c));
    return 0;
}

static uint8_t fx_note_delay(uint8_t channel, uint8_t c, uint8_t tick) {
    (void)channel;
    if (tick == 0)
        return 1;
    if (tick == c)
        return 0;
    return 1;
}

static uint8_t fx_set_pan(uint8_t c, uint8_t tick) {
    if (tick == 0)
        huge_apu_write(HUGE_APU_NR51, c);
    return 0;
}

static uint8_t fx_set_duty(uint8_t channel, uint8_t c, uint8_t tick) {
    if (tick != 0)
        return 0;

    switch (channel) {
    case 0:
        if (!muted(0))
            huge_apu_write(HUGE_APU_NR11_OFFSET, c);
        break;
    case 1:
        if (!muted(1))
            huge_apu_write(HUGE_APU_NR21_OFFSET, c);
        break;
    case 2:
        if (!muted(2)) {
            update_ch3_waveform(c);
            play_note(2);
        }
        break;
    default:
        if (!muted(3)) {
            uint8_t poly = huge_apu_read(HUGE_APU_NR43_OFFSET);
            huge_apu_write(HUGE_APU_NR43_OFFSET,
                           (uint8_t)((poly & (uint8_t)~0x08) | c));
        }
        break;
    }
    return 0;
}

static uint8_t fx_vol_slide(uint8_t channel, uint8_t c, uint8_t tick) {
    uint8_t down;
    uint8_t up;
    uint8_t reg;
    uint8_t value;

    if (tick != 0)
        return 0;
    if (muted(channel))
        return 0;

    down = (uint8_t)(c & 0x0F);
    up = (uint8_t)(c >> 4);
    reg = channel_env_reg[channel & 3];

    value = (uint8_t)(huge_apu_read(reg) >> 4);
    value = (uint8_t)(value - down);
    if ((int8_t)value < 0 || value > 15)
        value = 0;
    value = (uint8_t)(value + up);
    if (value > 15)
        value = 15;
    huge_apu_write(reg, (uint8_t)(value << 4));
    huge_apu_write((uint8_t)(reg + 2),
                   (uint8_t)(huge_apu_read((uint8_t)(reg + 2)) | 0x80));
    play_note(channel);
    return 0;
}

static uint8_t fx_set_volume(uint8_t channel, uint8_t c, uint8_t tick) {
    uint8_t volume;

    if (tick != 0)
        return 0;

    /* The assembly uses `swap c`: the volume the driver compares is the low
     * nibble of the effect parameter moved into the high nibble. */
    volume = swap_nibbles(c);
    switch (channel) {
    case 0:
        if (muted(0))
            break;
        huge_apu_write(HUGE_APU_NR12_OFFSET,
                       (uint8_t)((huge_apu_read(HUGE_APU_NR12_OFFSET) &
                                  0x0F) | volume));
        play_note(0);
        break;
    case 1:
        if (muted(1))
            break;
        huge_apu_write(HUGE_APU_NR22_OFFSET,
                       (uint8_t)((huge_apu_read(HUGE_APU_NR22_OFFSET) &
                                  0x0F) | volume));
        play_note(1);
        break;
    case 2:
        if (muted(2))
            break;
        if (volume >= (10 << 4))
            volume = 0x20;
        else if (volume >= (5 << 4))
            volume = 0x40;
        else if (volume == 0)
            volume = 0x00;
        else
            volume = 0x60;
        huge_apu_write(HUGE_APU_NR32_OFFSET, volume);
        break;
    default:
        if (muted(3))
            break;
        huge_apu_write(HUGE_APU_NR42_OFFSET, volume);
        play_note(3);
        break;
    }
    return 0;
}

static uint8_t fx_note_cut(uint8_t channel, uint8_t c, uint8_t tick) {
    if (tick != c)
        return 0;
    if (muted(channel))
        return 0;
    note_cut(channel);
    return 0;
}

static uint8_t fx_set_speed(uint8_t c, uint8_t tick) {
    if (tick == 0)
        huge.ticks_per_row = c;
    return 0;
}

static uint8_t fx_pos_jump(uint8_t c, uint8_t tick) {
    if (tick == 0) {
        if (huge.row_break == 0)
            huge.row_break = 1;
        huge.next_order = c;
    }
    return 0;
}

static uint8_t fx_pattern_break(uint8_t c, uint8_t tick) {
    if (tick == 0)
        huge.row_break = c;
    return 0;
}

/* ``table_effect`` is the assembly's D=1 path: do_table skips the first
 * machine byte of the effect, which disables the tick-0 guards used by the
 * regular row effects. */
static uint8_t do_effect(uint8_t channel, uint8_t b, uint8_t c,
                         uint8_t table_effect) {
    uint8_t effect = (uint8_t)(b & 0x0F);
    uint8_t tick = huge.tick;

    if (effect == 0 && c == 0)
        return 0;

    if (table_effect) {
        switch (effect) {
        case 0x0: return fx_arpeggio(channel, c);
        case 0x1: return fx_porta_up(channel, c, 1);
        case 0x2: return fx_porta_down(channel, c, 1);
        case 0x3: return fx_toneporta(channel, c, tick);
        case 0x4: return fx_vibrato(channel, c, 1);
        case 0x5: return fx_set_master_volume(c, 0);
        case 0x6: return fx_call_routine(channel, c, tick);
        case 0x7: return fx_note_delay(channel, c, tick);
        case 0x8: return fx_set_pan(c, 0);
        case 0x9: return fx_set_duty(channel, c, 0);
        case 0xA: return fx_vol_slide(channel, c, 0);
        case 0xB: return fx_pos_jump(c, 0);
        case 0xC: return fx_set_volume(channel, c, 0);
        case 0xD: return fx_pattern_break(c, 0);
        case 0xE:
            /* Skipping `cp c` leaves `ret nz` reading the tick-0 flag, so a
             * table note-cut only fires on tick 0. */
            if (huge.tick == 0 && !muted(channel))
                note_cut(channel);
            return 0;
        default: return fx_set_speed(c, 0);
        }
    }

    switch (effect) {
    case 0x0: return fx_arpeggio(channel, c);
    case 0x1: return fx_porta_up(channel, c, tick);
    case 0x2: return fx_porta_down(channel, c, tick);
    case 0x3: return fx_toneporta(channel, c, tick);
    case 0x4: return fx_vibrato(channel, c, tick);
    case 0x5: return fx_set_master_volume(c, tick);
    case 0x6: return fx_call_routine(channel, c, tick);
    case 0x7: return fx_note_delay(channel, c, tick);
    case 0x8: return fx_set_pan(c, tick);
    case 0x9: return fx_set_duty(channel, c, tick);
    case 0xA: return fx_vol_slide(channel, c, tick);
    case 0xB: return fx_pos_jump(c, tick);
    case 0xC: return fx_set_volume(channel, c, tick);
    case 0xD: return fx_pattern_break(c, tick);
    case 0xE: return fx_note_cut(channel, c, tick);
    default: return fx_set_speed(c, tick);
    }
}

static void do_table(uint8_t channel) {
    huge_channel_t *ch = &huge.ch[channel];
    uint8_t note;
    uint8_t b;
    uint8_t c;
    uint8_t row = ch->table_row;

    ch->table_row = (uint8_t)(row + 1);
    get_current_row(ch->table, row, &note, &b, &c);

    {
        uint8_t high = (uint8_t)(b & 0xF0);

        if (note & 0x80) {
            note &= 0x7F;
            high |= 0x01;
        }
        high = (uint8_t)((high << 4) | (high >> 4));
        if (high != 0)
            ch->table_row = (uint8_t)(high - 1);
    }

    if (note != NO_NOTE) {
        uint8_t new_note = (uint8_t)(ch->note + (uint8_t)(note - 36));
        uint8_t highmask = (uint8_t)(ch->highmask & 0x7F);

        if (channel == 3)
            update_channel_freq(channel, new_note, highmask);
        else
            update_channel_freq(channel, note_period(new_note), highmask);
    }

    do_effect(channel, b, c, 1);
}

static void process_row_effect(uint8_t channel) {
    uint8_t note;
    uint8_t b;
    uint8_t c;

    if (muted(channel))
        return;
    get_current_row(huge.pattern[channel], huge.row, &note, &b, &c);
    if (c == 0)
        return;
    do_effect(channel, b, c, 0);
}

static void process_note(uint8_t channel) {
    uint8_t note;
    uint8_t b;
    uint8_t c;
    uint8_t valid;
    uint8_t skip_play;

    get_current_row(huge.pattern[channel], huge.row, &note, &b, &c);
    valid = (uint8_t)(note < 72);

    if (valid) {
        if (channel == 3) {
            huge.ch[3].note = note;
            huge.ch[3].period = note_poly(note);
        } else {
            huge.ch[channel].note = note;
            if ((b & 0x0F) != 3)
                huge.ch[channel].period = note_period(note);
        }

        if (channel == 3) {
            const hUGENoiseInstr_t FAR *instr =
                (const hUGENoiseInstr_t FAR *)instrument_ptr_noise(b);
            uint8_t highmask = huge.ch[3].highmask;

            if (instr == NULL) {
                highmask &= 0x7F;
            } else if (!muted(3)) {
                uint8_t poly;

                huge_apu_write(HUGE_APU_NR42_OFFSET, instr->envelope);
                huge.ch[3].table = instr->subpattern;
                huge.ch[3].table_row = 0;
                huge_apu_write(HUGE_APU_NR41_OFFSET,
                               (uint8_t)(instr->highmask & 0x3F));

                poly = (uint8_t)huge.ch[3].period;
                huge.ch[3].step_width =
                    (uint8_t)((instr->highmask & 0x80) >> 4);
                huge.ch[3].period = (uint8_t)(poly | huge.ch[3].step_width);
                highmask = (uint8_t)((instr->highmask & 0x40) | 0x80);
            }
            huge.ch[3].highmask = highmask;
        } else if (channel == 2) {
            const hUGEWaveInstr_t FAR *instr =
                (const hUGEWaveInstr_t FAR *)instrument_ptr_wave(b);
            uint8_t highmask = huge.ch[2].highmask;

            if (instr == NULL) {
                highmask &= 0x7F;
            } else if (!muted(2)) {
                huge_apu_write(HUGE_APU_NR31_OFFSET, instr->length);
                huge_apu_write(HUGE_APU_NR32_OFFSET, instr->volume);
                if (instr->waveform != hUGE_current_wave)
                    update_ch3_waveform(instr->waveform);
                huge.ch[2].table = instr->subpattern;
                huge.ch[2].table_row = 0;
                highmask = instr->highmask;
            }
            huge.ch[2].highmask = highmask;
        } else {
            const hUGEDutyInstr_t FAR *instr =
                (const hUGEDutyInstr_t FAR *)instrument_ptr_duty(b);
            uint8_t highmask = huge.ch[channel].highmask;

            if (instr == NULL) {
                highmask &= 0x7F;
            } else if (!muted(channel)) {
                if (channel == 0) {
                    huge_apu_write(HUGE_APU_NR10_OFFSET, instr->sweep);
                    huge_apu_write(HUGE_APU_NR11_OFFSET, instr->len_duty);
                    huge_apu_write(HUGE_APU_NR12_OFFSET, instr->envelope);
                } else {
                    huge_apu_write(HUGE_APU_NR21_OFFSET, instr->len_duty);
                    huge_apu_write(HUGE_APU_NR22_OFFSET, instr->envelope);
                }
                huge.ch[channel].table = instr->subpattern;
                huge.ch[channel].table_row = 0;
                highmask = instr->highmask;
            }
            huge.ch[channel].highmask = highmask;
        }
    }

    skip_play = do_effect(channel, b, c, 0);
    if (valid && !skip_play)
        play_note(channel);

    if (huge.ch[channel].table != NULL)
        do_table(channel);
}

static void tick_time(void) {
    huge.counter++;
    huge.tick++;
    if (huge.ticks_per_row != huge.tick)
        return;

    huge.tick = 0;

    if (huge.row_break != 0) {
        uint8_t next_row = (uint8_t)(huge.row_break - 1);
        huge.row_break = 0;

        if (huge.next_order != 0) {
            uint8_t order = huge.next_order;
            huge.next_order = 0;
            huge.current_order = (uint8_t)((order - 1) * 2);
        } else {
            huge.current_order = (uint8_t)(huge.current_order + 2);
            if (huge.current_order == huge.order_cnt)
                huge.current_order = 0;
        }
        load_patterns(huge.current_order);
        huge.row = next_row;
        return;
    }

    huge.row++;
    if (huge.row != PATTERN_LENGTH)
        return;

    huge.row = 0;
    huge.current_order = (uint8_t)(huge.current_order + 2);
    if (huge.current_order == huge.order_cnt)
        huge.current_order = 0;
    load_patterns(huge.current_order);
}

void huge_song_reset_state(void) {
    uint8_t channel;

    hUGE_mute_mask = 0;
    huge.counter = 0;
    huge.tick = 0;
    huge.row_break = 0;
    huge.next_order = 0;
    huge.row = 0;
    huge.current_order = 0;

    for (channel = 0; channel < 4; channel++) {
        huge.ch[channel].period = 0;
        huge.ch[channel].toneporta_target = 0;
        huge.ch[channel].note = 0;
        huge.ch[channel].highmask = 0;
        huge.ch[channel].step_width = 0;
        huge.ch[channel].vibrato_phase = 0;
        huge.ch[channel].envelope = 0;
        huge.ch[channel].table = NULL;
        huge.ch[channel].table_row = 0;
    }
    huge.ch[0].envelope = 0xF0;
    huge.ch[1].envelope = 0xF0;
}

void huge_song_init(const hUGESong_t FAR *song) {
    huge.ticks_per_row = song->tempo;
    huge.order_cnt = *song->order_cnt;

    huge.order[0] = song->order1;
    huge.order[1] = song->order2;
    huge.order[2] = song->order3;
    huge.order[3] = song->order4;
    huge.duty_instruments = song->duty_instruments;
    huge.wave_instruments = song->wave_instruments;
    huge.noise_instruments = song->noise_instruments;
    huge.routines = song->routines;
    huge.waves = song->waves;

    huge_song_reset_state();
    huge_song_reset_wave();
    load_patterns(0);
    huge_driver_ticks = 0;

    /* The GB driver zeroes its tick counter in hUGE_init.  Mark the new
     * group so the oracle can start a song segment here. */
    huge.group++;
    huge_apu_log_write(HUGE_APU_MARKER, 0);
}

void huge_song_reset_wave(void) {
    hUGE_current_wave = HUGE_NO_WAVE;
}

void huge_song_set_position(uint8_t pattern) {
    if (huge.row_break == 0)
        huge.row_break = 1;
    huge.next_order = pattern;
}

void huge_song_tick(void) {
    uint8_t channel;

    if (huge.tick == 0) {
        for (channel = 0; channel < 4; channel++)
            process_note(channel);
    } else {
        for (channel = 0; channel < 4; channel++)
            process_row_effect(channel);

        for (channel = 0; channel < 4; channel++) {
            if (huge.ch[channel].table != NULL)
                do_table(channel);
        }
    }

    tick_time();
    huge.group++;
    huge_driver_ticks = (uint16_t)(huge_driver_ticks + 1);
}

uint16_t huge_driver_groups(void) {
    return huge.group;
}
