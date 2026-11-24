/* WonderSwan Color music manager: the vendored music_manager.c behaviour,
 * driving the C hUGE port one tick per engine tick.  The GB version ticks
 * from its 256 Hz timer ISR every fourth interrupt (64 Hz); WSC's engine
 * ticks at 75.47 Hz, so one driver tick per engine tick keeps the oracle
 * aligned on song ticks instead of wall-clock time.  C37 owns real output. */

#include <stdint.h>
#include <string.h>

#include "music_manager.h"
#include "huge_wsc.h"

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

/* GB driver rate: 256 Hz timer ISR / 4 = 64 Hz, against a 59.7275 Hz frame
 * (4194304 / 70224).  64 * 70224 / 4194304 = 4389/4096 driver ticks per
 * engine tick.  Keeping this ratio means a scripted stop lands on the same
 * song tick as on GB even though the WSC frame clock is 75.47 Hz. */
#define MUSIC_TICK_NUM 4389
#define MUSIC_TICK_DEN 4096
static uint16_t music_tick_phase;

volatile uint8_t sfx_play_bank;
const uint8_t *sfx_play_sample;
uint8_t sfx_frame_skip;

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
    music_current_track_bank = MUSIC_STOP_BANK;
    sfx_play_bank = SFX_STOP_BANK;
    sfx_play_sample = NULL;
    sfx_frame_skip = 0;

    huge_apu_write(HUGE_APU_NR52, SFX_CH_ENABLE);
    huge_apu_write(HUGE_APU_NR51, 0xFF);
    huge_apu_write(HUGE_APU_NR50_OFFSET, 0x77);
    music_sound_cut();
}

void music_setup_timer(void) {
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
    /* C37 replaces this with the GB sample stream.  There is no near
     * pointer that can represent the far sample yet. */
    (void)sample;
    sfx_play_sample = NULL;
    sfx_frame_skip = 0;
    sfx_play_bank = bank;
}

/* C37 replaces this with GB sample-stream playback. */
uint8_t sfx_play_isr(void) {
    return 0;
}

void music_init_driver(void) BANKED {
    music_init();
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
    if (music_play_isr_pause)
        return;
    if (music_current_track_bank == MUSIC_STOP_BANK)
        return;

    music_tick_phase = (uint16_t)(music_tick_phase + MUSIC_TICK_NUM);
    while (music_tick_phase >= MUSIC_TICK_DEN) {
        music_tick_phase = (uint16_t)(music_tick_phase - MUSIC_TICK_DEN);
        if (music_next_track) {
            music_sound_cut();
            driver_init(music_current_track_bank, music_next_track, TRUE);
            music_next_track = NULL;
        } else {
            driver_update();
        }
    }
}

void music_pause(uint8_t pause) {
    music_play_isr_pause = pause;
    if (pause)
        music_sound_cut();
}
