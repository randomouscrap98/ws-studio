.module script_c38_dialogue

.include "vm.i"
.include "data/game_globals.i"

.area _CODE_255

; C38 runtime dialogue layout.
;
; The 50-character first line (with a 5-digit variable) does not fit the
; 26-column text area at 224 px or the 16-column area in vertical mode, so
; the engine wraps it at the runtime width.  The second line is an explicit
; hard break.
_script_c38_dialogue::
        VM_SET_CONST_INT8       _wsc_test_marker, 2
        VM_LOCK
        ; Hide the player actor (index 0); this scene has no other actors.
        VM_SET_CONST_INT8       .ARG0, 0
        VM_ACTOR_SET_HIDDEN     .ARG0, 1

        VM_OVERLAY_SHOW         1, 1, .UI_COLOR_BLACK, 0
        VM_OVERLAY_MOVE_TO      0, .MENU_CLOSED_Y, .OVERLAY_SPEED_INSTANT
        VM_SET_CONST            VAR_QUEST10, 32767
        VM_SWITCH_TEXT_LAYER    .TEXT_LAYER_WIN

        VM_LOAD_TEXT            1
        .dw VAR_QUEST10
        .asciz "\001\001The ancient chest contains %d shiny gold pieces\012inside it."
        VM_OVERLAY_TEXT_LAYOUT  ^/(.UI_TEXT_FRAME | .UI_TEXT_CLEAR | .UI_TEXT_JUMP)/, 1, 1, 5, 4, 7, .OVERLAY_IN_SPEED
        VM_DISPLAY_TEXT

        VM_OVERLAY_WAIT         .UI_MODAL, ^/(.UI_WAIT_WINDOW | .UI_WAIT_TEXT | .UI_WAIT_BTN_A)/
        VM_STOP
