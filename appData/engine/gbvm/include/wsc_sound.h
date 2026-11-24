#ifndef WSC_SOUND_H_INCLUDE
#define WSC_SOUND_H_INCLUDE

/* WonderSwan Color renderer for the virtual Game Boy APU.
 *
 * The hUGE port (and the sound-effect player) write GB APU registers through
 * huge_apu_write().  This module sees those writes, keeps the GB hardware
 * state that is not expressible as a single register value (envelope, length
 * and sweep counters) and programs the WSC's four wavetable channels.
 *
 * It knows nothing about hUGE: the interface is APU register offsets plus a
 * 64 Hz tick, the same rate at which the GB envelope clock runs.
 */

#include <stdint.h>

void wsc_sound_init(void);
void wsc_sound_apu_write(uint8_t reg, uint8_t value);
void wsc_sound_tick(void);
void wsc_sound_silence(void);

/* Monotonic 64 Hz renderer ticks.  Used by the audio oracle to turn a
 * captured WAV's duration into driver ticks per second. */
extern volatile uint16_t wsc_sound_ticks;

#endif
