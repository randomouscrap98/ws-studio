/* WonderSwan Color music manager: the vendored music_manager.c behaviour.
 *
 * The GB song driver runs from a 256 Hz timer; every fourth interrupt is a
 * 64 Hz driver tick.  WSC's frame clock is 75.47 Hz and its only sub-frame
 * interrupt source is the HBlank timer, so the driver is paced by an
 * accumulator of 64 * 159 / 12000 ticks per frame (exactly 64 Hz on
 * average).  Keeping the HBlank timer out of ordinary scenes matters:
 * a 256 Hz interrupt perturbs the line-match parallax timing by one line.
 * When a sound effect is playing the same HBlank timer is enabled at 256 Hz
 * and runs the GB music_play_isr body, so SFX frames keep their 1/256 s
 * spacing and both players stay sequential as on GB. */

#include <stdint.h>
#include <string.h>

#include <wonderful.h>
#include <ws.h>

#include "music_manager.h"
#include "huge_wsc.h"
#include "wsc_sound.h"

#define MAX_ROUTINE_QUEUE_LEN 4

uint8_t routine_queue[MAX_ROUTINE_QUEUE_LEN];
uint8_t routine_queue_head, routine_queue_tail;
script_event_t music_events[4];

volatile uint8_t music_current_track_bank;
uint8_t music_mute_mask;
uint8_t music_effective_mute;
const TRACK_T FAR *music_next_track;
const TRACK_T FAR *music_current_track;
uint8_t music_global_mute_mask;
uint8_t music_sfx_priority;
uint8_t music_play_isr_pause;

/* The GB timer ISR runs at 256 Hz and music_play_isr() updates the song on
 * every fourth interrupt: 64 Hz of wall-clock time, independent of the
 * 59.7275 Hz frame rate.  WSC drives the same ISR from its horizontal blank
 * timer.  12000 HBlanks/s divided by 256 is 46.875; alternating 47 and 46
 * reload values (seven 47s then one 46) gives exactly 256 Hz on average. */
#define MUSIC_ISR_RELOAD_HI 47
#define MUSIC_ISR_RELOAD_LO 46
static uint8_t music_isr_reload_phase;
static uint8_t music_play_isr_counter;
static uint8_t music_timer_running;

/* 64 * 159 / 12000: the WSC line rate is 12000 Hz and a frame is 159
 * lines, so this is 64 driver ticks per second. */
#define MUSIC_TICK_NUM 10176u
#define MUSIC_TICK_DEN 12000u
static uint16_t music_tick_phase;

/* Optional ISR cost profiling (written by wsrun --poke and read from RAM).
 * The HBlank timer counter ticks once per scanline (256 CPU cycles), so a
 * before/after read measures the work in scanline units. */
volatile uint8_t music_profile_enable;
volatile uint16_t music_profile_isr_calls;
volatile uint16_t music_profile_isr_lines;
volatile uint16_t music_profile_isr_max;
volatile uint16_t music_profile_drv_calls;
volatile uint16_t music_profile_drv_lines;
volatile uint16_t music_profile_drv_max;

static uint16_t profile_lines(uint16_t before, uint16_t after) {
    if (after <= before)
        return (uint16_t)(before - after);
    return (uint16_t)(before + (MUSIC_ISR_RELOAD_HI - after));
}

static void profile_record(uint16_t before, uint16_t after,
                           volatile uint16_t *calls,
                           volatile uint16_t *lines,
                           volatile uint16_t *maximum) {
    uint16_t used = profile_lines(before, after);
    *calls = (uint16_t)(*calls + 1);
    *lines = (uint16_t)(*lines + used);
    if (used > *maximum)
        *maximum = used;
}

volatile uint8_t sfx_play_bank;
const uint8_t *sfx_play_sample;
uint8_t sfx_frame_skip;

/* Far pointer to the FxHammer-style sound-effect byte stream.  The GB engine
 * switches a ROM bank before the near pointer; on WSC the pointer is far. */
static const uint8_t FAR * volatile sfx_play_sample_far;

/* FxHammer channel N's first APU register as an offset from 0 (NR10).
 * 5*N is a table because gcc-ia16 would otherwise emit AAD 5, which the
 * V30MZ/beetle-wswan evaluates in base 10. */
static const uint8_t sfx_channel_base[4] = { 0x00, 0x05, 0x0A, 0x0F };

void hUGETrackerRoutine(unsigned char tick, unsigned int param) {
    if (tick != 0)
        return;
    routine_queue_head++;
    routine_queue_head &= (MAX_ROUTINE_QUEUE_LEN - 1);
    if (routine_queue_head == routine_queue_tail) {
        routine_queue_tail++;
        routine_queue_tail &= (MAX_ROUTINE_QUEUE_LEN - 1);
    }
    routine_queue[routine_queue_head] = (uint8_t)param;
}

void driver_init(uint8_t bank, const TRACK_T FAR *track, uint8_t loop) {
    (void)bank;
    (void)loop;
    huge_song_init(track);
}

void driver_update(void) {
    huge_song_tick();
}

void driver_reset_wave(void) {
    huge_song_reset_wave();
}

uint8_t driver_set_mute_mask(uint8_t mute_mask) {
    hUGE_mute_mask = mute_mask;
    return mute_mask;
}

void music_setpos(UBYTE pattern, UBYTE row) {
    (void)row;
    huge_song_set_position(pattern);
}

/* The GB sfx_player.h inline bodies write the real NRx registers.  On WSC
 * they are virtual APU writes so the oracle sees the same stop/cut stream;
 * sample playback itself arrives in C37. */
void music_sound_cut(void) {
    huge_apu_write(HUGE_APU_NR42_OFFSET, 0);
    huge_apu_write(HUGE_APU_NR32_OFFSET, 0);
    huge_apu_write(HUGE_APU_NR22_OFFSET, 0);
    huge_apu_write(HUGE_APU_NR12_OFFSET, 0);
    huge_apu_write(HUGE_APU_NR44_OFFSET, SFX_CH_RETRIGGER);
    huge_apu_write(HUGE_APU_NR24_OFFSET, SFX_CH_RETRIGGER);
    huge_apu_write(HUGE_APU_NR14_OFFSET, SFX_CH_RETRIGGER);
    huge_apu_write(HUGE_APU_NR51, 0xFF);
}

uint8_t music_sound_cut_mask(uint8_t mask) {
    if (mask & SFX_CH_1) {
        huge_apu_write(HUGE_APU_NR12_OFFSET, 0);
        huge_apu_write(HUGE_APU_NR14_OFFSET, SFX_CH_RETRIGGER);
    }
    if (mask & SFX_CH_2) {
        huge_apu_write(HUGE_APU_NR22_OFFSET, 0);
        huge_apu_write(HUGE_APU_NR24_OFFSET, SFX_CH_RETRIGGER);
    }
    if (mask & SFX_CH_3)
        huge_apu_write(HUGE_APU_NR32_OFFSET, 0);
    if (mask & SFX_CH_4) {
        huge_apu_write(HUGE_APU_NR42_OFFSET, 0);
        huge_apu_write(HUGE_APU_NR44_OFFSET, SFX_CH_RETRIGGER);
    }
    huge_apu_write(HUGE_APU_NR51, 0xFF);
    return mask;
}

void music_init(void) {
    wsc_sound_init();
    music_current_track_bank = MUSIC_STOP_BANK;
    sfx_play_bank = SFX_STOP_BANK;
    sfx_play_sample = NULL;
    sfx_play_sample_far = NULL;
    sfx_frame_skip = 0;

    huge_apu_write(HUGE_APU_NR52, SFX_CH_ENABLE);
    huge_apu_write(HUGE_APU_NR51, 0xFF);
    huge_apu_write(HUGE_APU_NR50_OFFSET, 0x77);
    music_sound_cut();
}

static void music_timer_start(void);
static void music_timer_stop(void);

static void __attribute__((interrupt)) music_timer_isr(void) {
    uint16_t before = 0;

    ws_int_ack(WS_INT_ACK_HBL_TIMER);
    music_isr_reload_phase++;
    outportw(WS_TIMER_HBL_RELOAD_PORT,
             (music_isr_reload_phase & 7) ? MUSIC_ISR_RELOAD_HI
                                          : MUSIC_ISR_RELOAD_LO);
    if (music_profile_enable)
        before = inportw(WS_TIMER_HBL_COUNTER_PORT);
    music_play_isr();
    if (music_timer_running && sfx_play_bank == SFX_STOP_BANK)
        music_timer_stop();
    if (music_profile_enable)
        profile_record(before, inportw(WS_TIMER_HBL_COUNTER_PORT),
                       &music_profile_isr_calls, &music_profile_isr_lines,
                       &music_profile_isr_max);
}

static void music_timer_start(void) {
    if (music_timer_running)
        return;
    music_timer_running = 1;
    music_isr_reload_phase = 0;
    music_play_isr_counter = 0;
    outportw(WS_TIMER_HBL_RELOAD_PORT, MUSIC_ISR_RELOAD_HI);
    ws_int_ack(WS_INT_ACK_HBL_TIMER);
    ws_int_enable(WS_INT_ENABLE_HBL_TIMER);
    outportb(WS_TIMER_CTRL_PORT,
             (uint8_t)((inportb(WS_TIMER_CTRL_PORT) &
                        ~WS_TIMER_CTRL_HBL_MASK) |
                       WS_TIMER_CTRL_HBL_REPEAT));
}

static void music_timer_stop(void) {
    music_timer_running = 0;
    outportb(WS_TIMER_CTRL_PORT,
             (uint8_t)(inportb(WS_TIMER_CTRL_PORT) &
                       ~WS_TIMER_CTRL_HBL_MASK));
    ws_int_disable(WS_INT_ENABLE_HBL_TIMER);
    ws_int_ack(WS_INT_ACK_HBL_TIMER);
}

void music_setup_timer(void) {
    music_isr_reload_phase = 0;
    music_play_isr_counter = 0;
    music_timer_running = 0;
    music_tick_phase = 0;
    ws_int_set_handler(WS_INT_HBL_TIMER, (void __far *)music_timer_isr);
    ws_int_ack(WS_INT_ACK_HBL_TIMER);
    outportb(WS_TIMER_CTRL_PORT,
             (uint8_t)(inportb(WS_TIMER_CTRL_PORT) &
                       ~WS_TIMER_CTRL_HBL_MASK));
}

void music_load(uint8_t bank, const TRACK_T FAR *data) {
    if ((bank == music_current_track_bank) && (data == music_current_track))
        return;
    music_current_track_bank = MUSIC_STOP_BANK;
    music_current_track = data;
    music_next_track = data;
    music_current_track_bank = bank;
}

void music_stop(void) {
    music_current_track_bank = MUSIC_STOP_BANK;
    music_sound_cut();
}

void music_play_sfx(uint8_t bank, const uint8_t FAR *sample,
                    uint8_t mute_mask, uint8_t priority) {
    if (priority < music_sfx_priority)
        return;
    sfx_play_bank = SFX_STOP_BANK;
    music_sfx_priority = priority;
    music_sound_cut_mask(music_mute_mask);
    music_mute_mask = mute_mask;
    sfx_frame_skip = 0;
    sfx_play_sample = NULL;
    sfx_play_sample_far = sample;
    sfx_play_bank = bank;
    music_timer_start();
}

/* One 256 Hz step of the GB Studio/FxHammer sound-effect stream.  This is
 * the body of the GB sfx_player.c assembly: a frame byte (skip in the high
 * nibble, channel count in the low nibble), then per channel a register
 * selector and the bytes selected by its mask. */
uint8_t sfx_play_isr(void) {
    const uint8_t FAR *p;
    uint8_t frame;
    uint8_t count;

    if (sfx_play_bank == SFX_STOP_BANK || sfx_play_sample_far == NULL)
        return 0;
    if (sfx_frame_skip != 0) {
        sfx_frame_skip--;
        return 1;
    }

    p = sfx_play_sample_far;
    frame = *p++;
    sfx_frame_skip = (uint8_t)(frame >> 4);
    count = (uint8_t)(frame & 0x0F);

    while (count-- != 0) {
        uint8_t selector = *p++;
        uint8_t channel = (uint8_t)(selector & 0x07);

        if (channel < 5) {
            uint8_t mask = (uint8_t)(selector & 0xF8);
            uint8_t base = sfx_channel_base[channel];
            uint8_t i;

            for (i = 0; i < 5; i++) {
                if (mask & 0x80)
                    huge_apu_write((uint8_t)(base + i), *p++);
                mask = (uint8_t)(mask << 1);
            }
        } else if (channel == 7) {
            sfx_play_sample_far = NULL;
            return 0;
        } else {
            uint8_t saved_nr51 = huge_apu_read(HUGE_APU_NR51);
            uint8_t i;

            huge_apu_write(HUGE_APU_NR51,
                           (uint8_t)(saved_nr51 & 0xBB));
            huge_apu_write(HUGE_APU_NR30_OFFSET, 0x00);
            for (i = 0; i < 16; i++)
                huge_apu_write((uint8_t)(HUGE_APU_WAVE + i), *p++);
            if (channel == 6) {
                huge_apu_write(HUGE_APU_NR30_OFFSET, 0x80);
                huge_apu_write(HUGE_APU_NR31_OFFSET, 0xFE);
                huge_apu_write(HUGE_APU_NR32_OFFSET, 0x20);
                huge_apu_write(HUGE_APU_NR33_OFFSET, 0x00);
                huge_apu_write(HUGE_APU_NR34_OFFSET, 0xC7);
            }
            huge_apu_write(HUGE_APU_NR51, saved_nr51);
        }
    }

    sfx_play_sample_far = p;
    return 1;
}

void music_init_driver(void) BANKED {
    music_timer_stop();
    music_init();
    music_play_isr_counter = 0;
    music_tick_phase = 0;
    music_effective_mute = hUGE_mute_mask = 0;
    music_mute_mask = MUTE_MASK_NONE;
    music_global_mute_mask = MUTE_MASK_NONE;
    music_sfx_priority = MUSIC_SFX_PRIORITY_MINIMAL;
}

void music_init_events(uint8_t preserve) BANKED {
    if (preserve) {
        for (uint8_t i = 0; i < 4; i++)
            music_events[i].handle = 0;
    } else {
        memset(music_events, 0, sizeof(music_events));
    }
    routine_queue_head = routine_queue_tail = 0;
}

void music_events_update(void) NONBANKED {
    while (routine_queue_head != routine_queue_tail) {
        uint8_t data;
        routine_queue_tail++;
        routine_queue_tail &= (MAX_ROUTINE_QUEUE_LEN - 1);
        data = routine_queue[routine_queue_tail];
        script_event_t *event = &music_events[data & 0x03];
        if (!event->script_addr)
            return;
        if ((event->handle == 0) || ((event->handle & SCRIPT_TERMINATED) != 0))
            script_execute(event->script_bank, event->script_addr,
                           &event->handle, 1, (uint16_t)(data >> 4));
    }

    /* The per-frame music tick is called from core.c: unlike this function,
     * it also runs while the VM is locked (VM_LOCK/VM_IDLE scripts). */
}

uint8_t music_events_poll(void) BANKED {
    if (routine_queue_head != routine_queue_tail) {
        uint8_t data;
        routine_queue_tail++;
        routine_queue_tail &= (MAX_ROUTINE_QUEUE_LEN - 1);
        data = routine_queue[routine_queue_tail];
        return (uint8_t)((data & 0x03) + 1) | (data & 0xF0);
    }
    return 0;
}

void music_play_isr(void) NONBANKED {
    if (sfx_play_bank != SFX_STOP_BANK) {
        if (music_effective_mute !=
                (music_global_mute_mask | music_mute_mask)) {
            music_effective_mute =
                driver_set_mute_mask(music_global_mute_mask | music_mute_mask);
        }
        if (!sfx_play_isr()) {
            music_effective_mute = driver_set_mute_mask(
                music_global_mute_mask);
            driver_reset_wave();
            music_mute_mask = MUTE_MASK_NONE;
            music_sfx_priority = MUSIC_SFX_PRIORITY_MINIMAL;
            sfx_play_bank = SFX_STOP_BANK;
        }
    }
    if (++music_play_isr_counter & 3)
        return;

    {
        uint16_t before = 0;

        if (music_profile_enable)
            before = inportw(WS_TIMER_HBL_COUNTER_PORT);

        /* Envelope/sweep/length clocks run at 64 Hz even if the song is
         * paused or stopped, because a sound effect can still be playing. */
        wsc_sound_tick();

        if (!music_play_isr_pause &&
            music_current_track_bank != MUSIC_STOP_BANK) {
            if (music_next_track) {
                music_sound_cut();
                driver_init(music_current_track_bank, music_next_track, TRUE);
                music_next_track = NULL;
            } else {
                driver_update();
            }
        }

        if (music_profile_enable)
            profile_record(before, inportw(WS_TIMER_HBL_COUNTER_PORT),
                           &music_profile_drv_calls,
                           &music_profile_drv_lines,
                           &music_profile_drv_max);
    }
}

/* Per-engine-frame entry point (see core.c).  While an effect owns the
 * HBlank timer the timer ISR drives both players and this does nothing. */
void music_update(void) NONBANKED {
    if (music_timer_running)
        return;

    music_tick_phase = (uint16_t)(music_tick_phase + MUSIC_TICK_NUM);
    while (music_tick_phase >= MUSIC_TICK_DEN) {
        music_tick_phase = (uint16_t)(music_tick_phase - MUSIC_TICK_DEN);

        wsc_sound_tick();

        if (!music_play_isr_pause &&
            music_current_track_bank != MUSIC_STOP_BANK) {
            if (music_next_track) {
                music_sound_cut();
                driver_init(music_current_track_bank, music_next_track, TRUE);
                music_next_track = NULL;
            } else {
                driver_update();
            }
        }
    }
}

void music_pause(uint8_t pause) {
    music_play_isr_pause = pause;
    if (pause)
        music_sound_cut();
}
