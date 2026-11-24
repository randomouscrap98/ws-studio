#ifndef __MUSIC_MANAGER_WSC_H_INCLUDE__
#define __MUSIC_MANAGER_WSC_H_INCLUDE__

/* WonderSwan Color music manager.
 *
 * The control flow, routine queue, mute masks and SFX priority mirror the
 * vendored appData/engine/gbvm/src/core/music_manager.c.  The music driver
 * is the C hUGE port in src/wsc/huge_wsc.c, which writes a virtual GB APU.
 * Real WSC sound output is C37. */

#include <stdint.h>

#include "compat.h"
#include "events.h"
#include "hUGEDriver.h"

#define TRACK_T hUGESong_t

extern script_event_t music_events[4];

#define MUSIC_SFX_PRIORITY_MINIMAL 0
#define MUSIC_SFX_PRIORITY_NORMAL 4
#define MUSIC_SFX_PRIORITY_HIGH 8

#define MUSIC_STOP_BANK SFX_STOP_BANK

extern volatile uint8_t music_current_track_bank;
extern uint8_t music_mute_mask;
extern uint8_t music_effective_mute;
extern const TRACK_T FAR *music_next_track;
extern const TRACK_T FAR *music_current_track;
extern uint8_t music_global_mute_mask;
extern uint8_t music_sfx_priority;

#define MUSIC_CH_1 SFX_CH_1
#define MUSIC_CH_2 SFX_CH_2
#define MUSIC_CH_3 SFX_CH_3
#define MUSIC_CH_4 SFX_CH_4

#define MUTE_MASK_NONE 0
#define MUTE_MASK_WAVE MUSIC_CH_3

void driver_init(uint8_t bank, const TRACK_T FAR *track, uint8_t loop);
void driver_update(void);
void driver_reset_wave(void);
uint8_t driver_set_mute_mask(uint8_t mute_mask);
void music_setpos(UBYTE pattern, UBYTE row);

void music_load(uint8_t bank, const TRACK_T FAR *data);
void music_stop(void);
void music_sound_cut(void);
uint8_t music_sound_cut_mask(uint8_t mask);
void music_setup_timer(void);
void music_init(void);
void music_play_sfx(uint8_t bank, const uint8_t FAR *sample,
                    uint8_t mute_mask, uint8_t priority);

void music_init_driver(void) BANKED;
void music_init_events(uint8_t preserve) BANKED;
void music_events_update(void) NONBANKED;
uint8_t music_events_poll(void) BANKED;
void music_play_isr(void);
void music_update(void);
void music_pause(uint8_t pause);

uint8_t sfx_play_isr(void);

#endif
