/* C46 regression scenes: the town scene with a script that exercises a VM
 * mechanism found in real projects. */

#include "gbs_types.h"
#include "d2c_scripts.h"

#include "data/scene_sample_town_bg.h"
#include "data/scene_sample_town_collisions.h"
#include "data/palette_8.h"
#include "data/palette_10.h"
#include "data/sprite_player.h"
#include "data/scene_sample_town_actors.h"
#include "data/scene_sample_town_triggers.h"
#include "data/scene_sample_town_sprites.h"

#define C46_SCENE(NAME, SCRIPT)                                            \
    const __far struct scene_t NAME = {                                    \
        .width = 56,                                                       \
        .height = 56,                                                      \
        .type = SCENE_TYPE_TOPDOWN,                                        \
        .background = TO_FAR_PTR_T(scene_sample_town_bg),                  \
        .collisions = TO_FAR_PTR_T(scene_sample_town_collisions),          \
        .parallax_rows = {                                                 \
            PARALLAX_STEP(0, 0, 0)                                         \
        },                                                                 \
        .scroll_bounds = {                                                 \
            .left = 0,                                                     \
            .top = 0,                                                      \
            .right = 288,                                                  \
            .bottom = 304                                                  \
        },                                                                 \
        .palette = TO_FAR_PTR_T(palette_8),                                \
        .sprite_palette = TO_FAR_PTR_T(palette_10),                        \
        .reserve_tiles = 0,                                                \
        .player_sprite = TO_FAR_PTR_T(sprite_player),                      \
        .n_actors = 9,                                                     \
        .n_triggers = 14,                                                  \
        .n_sprites = 8,                                                    \
        .n_projectiles = 0,                                                \
        .actors = TO_FAR_PTR_T(scene_sample_town_actors),                  \
        .triggers = TO_FAR_PTR_T(scene_sample_town_triggers),              \
        .sprites = TO_FAR_PTR_T(scene_sample_town_sprites),                \
        .script_init = S2C_FPTR_##SCRIPT                                   \
    }

C46_SCENE(scene_c46_rpn_zero, script_c46_rpn_zero);
C46_SCENE(scene_c46_stack_a, script_c46_stack_a);
C46_SCENE(scene_c46_stack_b, script_c46_stack_b);
