/* WonderSwan Color renderer for the virtual Game Boy APU.
 *
 * Formulas (WSdev wiki, "Sound", https://ws.nesdev.org/wiki/Sound):
 *   WSC sample rate   = 3072000 / (2048 - d)
 *   WSC waveform Hz   = 96000 / (2048 - d)       (32-sample wavetable)
 *   WSC noise clock   = 3072000 / (2048 - d)
 *   WSC out_sample    = wavetable sample (0..15) * channel volume (0..15)
 *   WSC sweep         = 375 Hz step clock, signed amount at port $8C
 *
 * Game Boy formulas (Pan Docs, "Audio Registers"; SameBoy Core/apu.c):
 *   pulse Hz          = 131072 / (2048 - x)
 *   wave Hz           = 65536 / (2048 - x)
 *   noise clock Hz    = 524288 / r / 2^(s+1), r = 0.5 or divisor
 *   envelope clock    = 64 Hz, length clock = 256 Hz, sweep clock = 128 Hz
 */

#include <stdint.h>

#include <wonderful.h>
#include <ws.h>

#include "wsc_sound.h"

/* Virtual APU offsets (0 = NR10).  Duplicated rather than including the
 * hUGE header so effects and the song driver use exactly this interface. */
#define APU_NR10 0x00
#define APU_NR11 0x01
#define APU_NR12 0x02
#define APU_NR13 0x03
#define APU_NR14 0x04
#define APU_NR21 0x06
#define APU_NR22 0x07
#define APU_NR23 0x08
#define APU_NR24 0x09
#define APU_NR30 0x0A
#define APU_NR31 0x0B
#define APU_NR32 0x0C
#define APU_NR33 0x0D
#define APU_NR34 0x0E
#define APU_NR41 0x10
#define APU_NR42 0x11
#define APU_NR43 0x12
#define APU_NR44 0x13
#define APU_NR50 0x14
#define APU_NR51 0x15
#define APU_NR52 0x16
#define APU_WAVE 0x20

#define CH1 0
#define CH2 1
#define CH3 2
#define CH4 3

#define DAC_ON(env) (((env) & 0xF8) != 0)

typedef struct {
    uint16_t period;        /* GB frequency register, 11-bit x */
    uint8_t active;         /* trigger accepted, length not expired */
    uint8_t dac;
    uint8_t volume;         /* pulse/noise envelope volume 0..15 */
    uint8_t env_initial;
    uint8_t env_period;
    uint8_t env_dir;
    uint8_t env_timer;
    uint16_t length;
    uint16_t length_load;
    uint8_t length_enable;
    uint8_t duty;           /* pulse only */
    uint8_t output_level;   /* wave only, NR32 bits 6-5 */
    uint8_t sweep_time;
    uint8_t sweep_dir;
    uint8_t sweep_shift;
    uint8_t sweep_timer;
    uint8_t noise_shift;
    uint8_t noise_div;
    uint8_t noise_width;
} wsc_sound_channel_t;

static wsc_sound_channel_t channels[4];
static uint8_t sound_enabled;
static uint8_t nr51 = 0xFF;
static uint8_t nr50 = 0x77;

volatile uint16_t wsc_sound_ticks;

/* Four 16-byte waveforms in the first 16 KiB of IRAM (the wavetable address
 * port holds address bits 6..13).  The default .bss placement is low IRAM. */
static uint8_t wave_ram[64] __attribute__((aligned(64)));

/* 2048 - round(3072000 / noise_clock_hz), indexed [shift][divisor].
 * A divisor code of 0 means r = 0.5 (Pan Docs).  Values clamp to the WSC's
 * 1500 Hz minimum noise clock (divisor 0). */
static const uint16_t noise_divisor[16][8] = {
    { 2042, 2036, 2025, 2013, 2001, 1989, 1978, 1966 },
    { 2036, 2025, 2001, 1978, 1954, 1931, 1907, 1884 },
    { 2025, 2001, 1954, 1907, 1860, 1814, 1767, 1720 },
    { 2001, 1954, 1860, 1767, 1673, 1579, 1485, 1392 },
    { 1954, 1860, 1673, 1485, 1298, 1110, 923, 735 },
    { 1860, 1673, 1298, 923, 548, 173, 0, 0 },
    { 1673, 1298, 548, 0, 0, 0, 0, 0 },
    { 1298, 548, 0, 0, 0, 0, 0, 0 },
    { 548, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0 },
};

/* (base volume 0..15) * (GB master volume 0..7) / 7, rounded. */
static const uint8_t master_scale[16][8] = {
    { 0, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 1, 1, 1, 1, 1 },
    { 0, 0, 1, 1, 1, 2, 2, 2 },
    { 0, 1, 1, 1, 2, 2, 3, 3 },
    { 0, 1, 1, 2, 2, 3, 3, 4 },
    { 0, 1, 2, 2, 3, 4, 4, 5 },
    { 0, 1, 2, 3, 3, 4, 5, 6 },
    { 0, 1, 2, 3, 4, 5, 6, 7 },
    { 0, 1, 2, 3, 4, 6, 7, 8 },
    { 0, 1, 3, 4, 5, 6, 8, 9 },
    { 0, 1, 3, 4, 6, 7, 9, 10 },
    { 0, 2, 3, 5, 6, 8, 9, 11 },
    { 0, 2, 3, 5, 7, 9, 10, 12 },
    { 0, 2, 4, 6, 7, 9, 11, 13 },
    { 0, 2, 4, 6, 8, 10, 12, 14 },
    { 0, 2, 4, 6, 9, 11, 13, 15 },
};

/* Channel register bases as offsets from 0: NR10, NR21, NR31, NR41.
 * A table because gcc-ia16 encodes "channel * 5" as AAD 5, which the
 * V30MZ/beetle-wswan interprets in base 10. */
static const uint8_t channel_base[4] = { 0x00, 0x06, 0x0B, 0x10 };
static const uint8_t channel_env[4] = { 0x02, 0x07, 0x0C, 0x11 };

/* GB duty patterns: 12.5%, 25%, 50%, 75% (Pan Docs). */
static const uint8_t duty_pattern[4] = { 0x01, 0x81, 0x87, 0x7E };

static void write_wave_byte(uint8_t index, uint8_t value) {
    ((volatile uint8_t *)wave_ram)[index & 0x3F] = value;
}

static void build_duty_wave(uint8_t channel, uint8_t duty) {
    uint8_t pattern = duty_pattern[duty & 3];
    uint8_t base = (uint8_t)(channel << 4);
    uint8_t i;

    /* GB duty is an 8-step sequence per period; the WSC table has 32
     * samples per period, so each GB step lasts four WSC samples. */
    for (i = 0; i < 32; i++) {
        uint8_t high = (uint8_t)((pattern >> (i >> 2)) & 1);
        uint8_t sample = high ? 15 : 0;
        uint8_t at = (uint8_t)(base + (i >> 1));

        if ((i & 1) == 0)
            wave_ram[at] = (uint8_t)((wave_ram[at] & 0xF0) | sample);
        else
            wave_ram[at] = (uint8_t)((wave_ram[at] & 0x0F) | (sample << 4));
    }
}

static uint16_t pulse_divisor(uint16_t period) {
    uint16_t q = (uint16_t)(((uint32_t)(2048u - (period & 0x7FF)) * 750u +
                             512u) >> 10);

    if (q < 1)
        q = 1;
    else if (q > 2048)
        q = 2048;
    return (uint16_t)(2048u - q);
}

static uint16_t wave_divisor(uint16_t period) {
    uint16_t q = (uint16_t)(((uint32_t)(2048u - (period & 0x7FF)) * 375u +
                             128u) >> 8);

    if (q < 1)
        q = 1;
    else if (q > 2048)
        q = 2048;
    return (uint16_t)(2048u - q);
}

static uint16_t noise_divisor_for(uint8_t value) {
    uint8_t shift = (uint8_t)(value >> 4);
    uint8_t div = (uint8_t)(value & 0x07);

    if (shift > 15)
        shift = 15;
    return noise_divisor[shift][div];
}

static void update_frequency(uint8_t channel) {
    uint16_t divisor;

    if (channel == CH4) {
        divisor = noise_divisor_for((uint8_t)((channels[CH4].noise_shift << 4) |
                                              channels[CH4].noise_div));
    } else if (channel == CH3) {
        divisor = wave_divisor(channels[CH3].period);
    } else {
        divisor = pulse_divisor(channels[channel].period);
    }
    outportw((uint16_t)(WS_SOUND_FREQ_CH1_PORT + (uint16_t)channel * 2u),
             divisor);
}

static uint8_t channel_base_volume(uint8_t channel) {
    if (channel == CH3) {
        switch (channels[CH3].output_level) {
        case 1: return 15;
        case 2: return 8;   /* 50% */
        case 3: return 4;   /* 25% */
        default: return 0;
        }
    }
    return channels[channel].volume;
}

static void update_mix(void) {
    uint8_t control = 0;
    uint8_t channel;

    for (channel = 0; channel < 4; channel++) {
        wsc_sound_channel_t *ch = &channels[channel];
        uint8_t base = channel_base_volume(channel);
        uint8_t left = 0;
        uint8_t right = 0;
        uint8_t on = (uint8_t)(sound_enabled && ch->active && ch->dac);

        if (on && (nr51 & (uint8_t)(1u << (4 + channel))))
            left = master_scale[base][(nr50 >> 4) & 0x07];
        if (on && (nr51 & (uint8_t)(1u << channel)))
            right = master_scale[base][nr50 & 0x07];

        outportb((uint16_t)(WS_SOUND_VOL_CH1_PORT + channel),
                 (uint8_t)((left << 4) | right));
        if (on)
            control = (uint8_t)(control | (1u << channel));
    }

    /* Channel 4 is only ever used for GB noise, channel 2 never in voice
     * mode, and channel 3's sweep is done in software. */
    control = (uint8_t)(control | WS_SOUND_CH_CTRL_CH4_NOISE);
    outportb(WS_SOUND_CH_CTRL_PORT, control);
}

static void update_noise_control(void) {
    uint8_t value = WS_SOUND_NOISE_CTRL_LENGTH_32767;

    if (channels[CH4].active && channels[CH4].dac)
        value = (uint8_t)(value | WS_SOUND_NOISE_CTRL_ENABLE);
    /* A 7-bit GB LFSR has a sequence length of 127; the WSC's closest tap
     * mode (tap bit 4, sequence length 217) is selected below. */
    if (channels[CH4].noise_width)
        value = (uint8_t)((value & ~WS_SOUND_NOISE_CTRL_TAP_MASK) |
                          WS_SOUND_NOISE_CTRL_TAP_4);
    outportb(WS_SOUND_NOISE_CTRL_PORT, value);
}

/* Trigger is a write event, not a level: perform the GB trigger actions. */
static void trigger_channel(uint8_t channel) {
    wsc_sound_channel_t *ch = &channels[channel];

    ch->length = ch->length_load;
    if (channel == CH3) {
        ch->active = ch->dac;
        return;
    }

    ch->dac = DAC_ON(ch->env_initial);
    ch->volume = (uint8_t)(ch->env_initial >> 4);
    ch->env_timer = ch->env_period;
    if (channel == CH1 && ch->sweep_time != 0)
        ch->sweep_timer = ch->sweep_time;
    ch->active = ch->dac;
}

void wsc_sound_init(void) {
    uint8_t channel;

    for (channel = 0; channel < 4; channel++) {
        wsc_sound_channel_t *ch = &channels[channel];

        ch->period = 0;
        ch->active = 0;
        ch->dac = 0;
        ch->volume = 0;
        ch->env_initial = 0;
        ch->env_period = 0;
        ch->env_dir = 0;
        ch->env_timer = 0;
        ch->length = 0;
        ch->length_load = 0;
        ch->length_enable = 0;
        ch->duty = 0;
        ch->output_level = 0;
        ch->sweep_time = 0;
        ch->sweep_dir = 0;
        ch->sweep_shift = 0;
        ch->sweep_timer = 0;
        ch->noise_shift = 0;
        ch->noise_div = 0;
        ch->noise_width = 0;
    }

    sound_enabled = 1;
    nr51 = 0xFF;
    nr50 = 0x77;
    wsc_sound_ticks = 0;

    for (channel = 0; channel < 4; channel++)
        for (uint8_t i = 0; i < 16; i++)
            write_wave_byte((uint8_t)((channel << 4) + i), 0);

    build_duty_wave(CH1, 2);
    build_duty_wave(CH2, 2);

    ws_sound_set_wavetable_address((const void __wf_iram *)wave_ram);

    outportb(WS_SOUND_OUT_CTRL_PORT,
             WS_SOUND_OUT_CTRL_SPEAKER_ENABLE |
             WS_SOUND_OUT_CTRL_SPEAKER_VOLUME_100 |
             WS_SOUND_OUT_CTRL_HEADPHONE_ENABLE);
    outportb(WS_SOUND_NOISE_CTRL_PORT, WS_SOUND_NOISE_CTRL_LENGTH_32767);
    outportb(WS_SOUND_SWEEP_PORT, 0);
    outportb(WS_SOUND_SWEEP_TIME_PORT, 0);
    outportb(WS_SOUND_VOICE_VOL_PORT, WS_SOUND_VOICE_VOL_LEFT_FULL |
                                      WS_SOUND_VOICE_VOL_RIGHT_FULL);
    update_mix();
}

static void write_env_register(uint8_t channel, uint8_t value) {
    wsc_sound_channel_t *ch = &channels[channel];

    ch->env_initial = value;
    ch->env_dir = (uint8_t)((value >> 3) & 1);
    ch->env_period = (uint8_t)(value & 0x07);
    if (channel == CH3)
        return;
    ch->dac = DAC_ON(value);
    if (!ch->dac)
        ch->active = 0;
}

void wsc_sound_apu_write(uint8_t reg, uint8_t value) {
    uint8_t channel = 0xFF;

    if (reg == APU_NR10) {
        channels[CH1].sweep_time = (uint8_t)((value >> 4) & 0x07);
        channels[CH1].sweep_dir = (uint8_t)((value >> 3) & 1);
        channels[CH1].sweep_shift = (uint8_t)(value & 0x07);
    } else if (reg == APU_NR11) {
        channels[CH1].duty = (uint8_t)(value >> 6);
        channels[CH1].length_load = (uint16_t)(64u - (value & 0x3F));
        build_duty_wave(CH1, channels[CH1].duty);
    } else if (reg == APU_NR12) {
        write_env_register(CH1, value);
    } else if (reg == APU_NR13) {
        channels[CH1].period =
            (uint16_t)((channels[CH1].period & 0x700) | value);
        update_frequency(CH1);
    } else if (reg == APU_NR14) {
        channels[CH1].period =
            (uint16_t)((channels[CH1].period & 0xFF) |
                       ((uint16_t)(value & 0x07) << 8));
        channels[CH1].length_enable = (uint8_t)((value >> 6) & 1);
        update_frequency(CH1);
        if (value & 0x80)
            trigger_channel(CH1);
    } else if (reg == APU_NR21) {
        channels[CH2].duty = (uint8_t)(value >> 6);
        channels[CH2].length_load = (uint16_t)(64u - (value & 0x3F));
        build_duty_wave(CH2, channels[CH2].duty);
    } else if (reg == APU_NR22) {
        write_env_register(CH2, value);
    } else if (reg == APU_NR23) {
        channels[CH2].period =
            (uint16_t)((channels[CH2].period & 0x700) | value);
        update_frequency(CH2);
    } else if (reg == APU_NR24) {
        channels[CH2].period =
            (uint16_t)((channels[CH2].period & 0xFF) |
                       ((uint16_t)(value & 0x07) << 8));
        channels[CH2].length_enable = (uint8_t)((value >> 6) & 1);
        update_frequency(CH2);
        if (value & 0x80)
            trigger_channel(CH2);
    } else if (reg == APU_NR30) {
        channels[CH3].dac = (uint8_t)((value >> 7) & 1);
        if (!channels[CH3].dac)
            channels[CH3].active = 0;
    } else if (reg == APU_NR31) {
        channels[CH3].length_load = (uint16_t)(256u - value);
    } else if (reg == APU_NR32) {
        channels[CH3].output_level = (uint8_t)((value >> 5) & 0x03);
    } else if (reg == APU_NR33) {
        channels[CH3].period =
            (uint16_t)((channels[CH3].period & 0x700) | value);
        update_frequency(CH3);
    } else if (reg == APU_NR34) {
        channels[CH3].period =
            (uint16_t)((channels[CH3].period & 0xFF) |
                       ((uint16_t)(value & 0x07) << 8));
        channels[CH3].length_enable = (uint8_t)((value >> 6) & 1);
        update_frequency(CH3);
        if (value & 0x80)
            trigger_channel(CH3);
    } else if (reg == APU_NR41) {
        channels[CH4].length_load = (uint16_t)(64u - (value & 0x3F));
    } else if (reg == APU_NR42) {
        write_env_register(CH4, value);
    } else if (reg == APU_NR43) {
        channels[CH4].noise_shift = (uint8_t)(value >> 4);
        channels[CH4].noise_div = (uint8_t)(value & 0x07);
        channels[CH4].noise_width = (uint8_t)((value >> 3) & 1);
        update_frequency(CH4);
        update_noise_control();
    } else if (reg == APU_NR44) {
        channels[CH4].length_enable = (uint8_t)((value >> 6) & 1);
        if (value & 0x80) {
            trigger_channel(CH4);
            outportb(WS_SOUND_NOISE_CTRL_PORT,
                     (uint8_t)((channels[CH4].active
                                ? WS_SOUND_NOISE_CTRL_ENABLE : 0) |
                               (channels[CH4].noise_width
                                ? WS_SOUND_NOISE_CTRL_TAP_4 : 0) |
                               WS_SOUND_NOISE_CTRL_RESET));
            update_noise_control();
        }
    } else if (reg == APU_NR50) {
        nr50 = value;
    } else if (reg == APU_NR51) {
        nr51 = value;
    } else if (reg == APU_NR52) {
        sound_enabled = (uint8_t)((value >> 7) & 1);
        if (!sound_enabled) {
            for (channel = 0; channel < 4; channel++)
                channels[channel].active = 0;
        }
    } else if (reg >= APU_WAVE && reg < APU_WAVE + 16) {
        write_wave_byte((uint8_t)(32u + (reg - APU_WAVE)), value);
        return;
    }

    update_mix();
}

void wsc_sound_tick(void) {
    uint8_t channel;

    wsc_sound_ticks = (uint16_t)(wsc_sound_ticks + 1);

    for (channel = 0; channel < 4; channel++) {
        wsc_sound_channel_t *ch = &channels[channel];
        uint8_t i;

        /* Length counter: 256 Hz, four clocks per 64 Hz tick. */
        if (ch->length_enable) {
            for (i = 0; i < 4; i++) {
                if (ch->length != 0)
                    ch->length--;
                if (ch->length == 0) {
                    ch->active = 0;
                    break;
                }
            }
        }

        /* Envelope: 64 Hz. */
        if (channel != CH3 && ch->env_period != 0) {
            if (ch->env_timer != 0)
                ch->env_timer--;
            if (ch->env_timer == 0) {
                ch->env_timer = ch->env_period;
                if (ch->env_dir) {
                    if (ch->volume < 15)
                        ch->volume++;
                } else if (ch->volume != 0) {
                    ch->volume--;
                }
            }
        }

        /* CH1 sweep: 128 Hz, two clocks per 64 Hz tick. */
        if (channel == CH1 && ch->sweep_time != 0) {
            for (i = 0; i < 2; i++) {
                if (ch->sweep_timer != 0)
                    ch->sweep_timer--;
                if (ch->sweep_timer == 0) {
                    ch->sweep_timer = ch->sweep_time;
                    if (ch->sweep_shift != 0) {
                        uint16_t delta =
                            (uint16_t)(ch->period >> ch->sweep_shift);
                        uint16_t next = ch->sweep_dir
                            ? (uint16_t)(ch->period + delta)
                            : (uint16_t)(ch->period - delta);

                        if (next > 2047) {
                            ch->active = 0;
                        } else {
                            ch->period = next;
                            update_frequency(CH1);
                        }
                    }
                }
            }
        }
    }

    update_noise_control();
    update_mix();
}

void wsc_sound_silence(void) {
    uint8_t channel;

    for (channel = 0; channel < 4; channel++) {
        channels[channel].active = 0;
        channels[channel].volume = 0;
    }
    update_mix();
}
