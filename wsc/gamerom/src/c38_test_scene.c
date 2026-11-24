/* C38 runtime UI layout test scenes: the Sample Town background with no
 * actors or triggers, plus the overlay scripts that exercise the runtime
 * dialogue/choice/menu layout.  The 56x56 background is larger than both
 * logical screens, so the camera never needs the small-scene centring path. */

#include "gbs_types.h"
#include "d2c_scripts.h"

#include "data/scene_sample_town_bg.h"
#include "data/scene_sample_town_collisions.h"
#include "data/palette_8.h"
#include "data/palette_10.h"
#include "data/sprite_player.h"

#define C38_SCENE(NAME, SCRIPT)                                            \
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
        .n_actors = 0,                                                     \
        .n_triggers = 0,                                                   \
        .n_sprites = 0,                                                    \
        .n_projectiles = 0,                                                \
        .actors = NULL,                                                    \
        .triggers = NULL,                                                  \
        .sprites = NULL,                                                   \
        .script_init = S2C_FPTR_##SCRIPT                                   \
    }

C38_SCENE(scene_c38_dialogue, script_c38_dialogue);
C38_SCENE(scene_c38_choice, script_c38_choice);
C38_SCENE(scene_c38_menu, script_c38_menu);
C38_SCENE(scene_c38_cost, script_c38_cost);
