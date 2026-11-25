#ifndef GAMEROM_TEST_SCENES_H
#define GAMEROM_TEST_SCENES_H

#include "gbs_types.h"

/* Boot ids used by wsrun's --boot-id. Keep in step with tests/run.py. */
enum {
    BOOT_SCENE_LOGO = 0,
    BOOT_SCENE_TOWN,
    BOOT_SCENE_TOWN_WALK,
    BOOT_SCENE_C13,
    BOOT_SCENE_C14,
    BOOT_SCENE_C15_INSTANT,
    BOOT_SCENE_C15_SPEED,
    BOOT_SCENE_C15_VAR,
    BOOT_SCENE_C16_CHOICE,
    BOOT_SCENE_C17_EDGE,
    BOOT_SCENE_C18_BIG,
    BOOT_SCENE_C18_BLANK,
    BOOT_SCENE_PLATFORM_DEEPER,
    BOOT_SCENE_PLATFORM_PATH,
    BOOT_SCENE_PLATFORM_PARALLAX,
    BOOT_SCENE_PLATFORM_HAZARD,
    BOOT_SCENE_SHMUP,
    BOOT_SCENE_POINTNCLICK,
    BOOT_SCENE_SAVE_POINT,
    BOOT_SCENE_TITLE,
    BOOT_SCENE_C35_SWITCH,
    BOOT_SCENE_C35_IDLE,
    BOOT_SCENE_C38_DIALOGUE,
    BOOT_SCENE_C38_CHOICE,
    BOOT_SCENE_C38_MENU,
    BOOT_SCENE_C38_COST,
    BOOT_SCENE_C46_RPN_ZERO,
    BOOT_SCENE_C46_STACK,
    BOOT_SCENE_COUNT
};

extern const __far struct scene_t scene_c13_test;
extern const __far struct scene_t scene_c14_test;
extern const __far struct scene_t scene_c15_instant;
extern const __far struct scene_t scene_c15_speed;
extern const __far struct scene_t scene_c15_var;
extern const __far struct scene_t scene_c16_choice;
extern const __far struct scene_t scene_c17_edge;
extern const __far struct scene_t scene_c18_big;
extern const __far struct scene_t scene_c18_blank;
extern const __far struct scene_t scene_c35_switch;
extern const __far struct scene_t scene_c35_idle;
extern const __far struct scene_t scene_c38_dialogue;
extern const __far struct scene_t scene_c38_choice;
extern const __far struct scene_t scene_c38_menu;
extern const __far struct scene_t scene_c38_cost;
extern const __far struct scene_t scene_c46_rpn_zero;
extern const __far struct scene_t scene_c46_stack_a;
extern const __far struct scene_t scene_c46_stack_b;

#endif
