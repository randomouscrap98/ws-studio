#ifndef HUGE_WSC_H_INCLUDE
#define HUGE_WSC_H_INCLUDE

/* C port of hUGEDriver for the WonderSwan Color.
 *
 * The driver keeps the GB song format and writes the GB APU registers into
 * a virtual register file instead of hardware.  C37 maps that register file
 * onto the WSC sound hardware.  The write log exists so the GB differential
 * oracle can compare register writes per driver tick.
 */

#include <stdint.h>

#include "compat.h"
#include "hUGEDriver.h"

/* NR10..NR3F, offset 0 = 0xFF10. */
#define HUGE_APU_NR10_OFFSET 0x00
#define HUGE_APU_NR11_OFFSET 0x01
#define HUGE_APU_NR12_OFFSET 0x02
#define HUGE_APU_NR13_OFFSET 0x03
#define HUGE_APU_NR14_OFFSET 0x04
#define HUGE_APU_NR21_OFFSET 0x06
#define HUGE_APU_NR22_OFFSET 0x07
#define HUGE_APU_NR23_OFFSET 0x08
#define HUGE_APU_NR24_OFFSET 0x09
#define HUGE_APU_NR30_OFFSET 0x0A
#define HUGE_APU_NR31_OFFSET 0x0B
#define HUGE_APU_NR32_OFFSET 0x0C
#define HUGE_APU_NR33_OFFSET 0x0D
#define HUGE_APU_NR34_OFFSET 0x0E
#define HUGE_APU_NR41_OFFSET 0x10
#define HUGE_APU_NR42_OFFSET 0x11
#define HUGE_APU_NR43_OFFSET 0x12
#define HUGE_APU_NR44_OFFSET 0x13
#define HUGE_APU_NR50_OFFSET 0x14
#define HUGE_APU_NR51 0x15
#define HUGE_APU_NR52 0x16
#define HUGE_APU_WAVE 0x20
#define HUGE_APU_SIZE 0x30

/* Log-only entry written at hUGE_init; the oracle starts a song segment here. */
#define HUGE_APU_MARKER 0xFE

typedef struct huge_apu_t {
    uint8_t regs[HUGE_APU_SIZE];
} huge_apu_t;

extern huge_apu_t huge_apu;

/* One register write.  ``group`` is the driver tick the write belongs to:
 * it advances after every hUGE_dosound call and on hUGE init, exactly like
 * the GB write callback follows the driver's own tick counter. */
typedef struct huge_apu_log_entry_t {
    uint16_t group;
    uint8_t reg;
    uint8_t value;
} huge_apu_log_entry_t;

#define HUGE_APU_LOG_SIZE 1024

extern huge_apu_log_entry_t huge_apu_log[HUGE_APU_LOG_SIZE] WSC_UPPER_RAM;
/* Monotonic 16-bit sequence number; wsrun drains new entries per frame. */
extern volatile uint16_t huge_apu_log_head;

uint8_t huge_apu_read(uint8_t reg);
void huge_apu_write(uint8_t reg, uint8_t value);

void huge_song_reset_state(void);
void huge_song_init(const hUGESong_t FAR *song);
void huge_song_tick(void);
void huge_song_reset_wave(void);
void huge_song_set_position(uint8_t pattern);

uint16_t huge_driver_groups(void);

#endif
