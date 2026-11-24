.module script_c38_cost

.include "vm.i"
.include "data/game_globals.i"

.area _CODE_255

; C38 text print-cost benchmark.  A 224-character, 26-column-wrapped line is
; printed ten times at instant speed.  wsc/tools/text_cost.py measures the
; emulator frames from the start marker to the completion marker with
; runtime wrapping enabled and disabled.
_script_c38_cost::
        VM_SET_CONST_INT8       _wsc_test_marker, 1
        VM_LOCK
        VM_SET_CONST_INT8       .ARG0, 0
        VM_ACTOR_SET_HIDDEN     .ARG0, 1

        VM_OVERLAY_SHOW         1, 1, .UI_COLOR_BLACK, 0
        VM_OVERLAY_MOVE_TO      0, .MENU_CLOSED_Y, .OVERLAY_SPEED_INSTANT
        VM_SWITCH_TEXT_LAYER    .TEXT_LAYER_WIN

        VM_LOAD_TEXT            0
        .asciz "\001\001The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the lazy dog. The quick brown fox jumps over the lazy dog."
        VM_OVERLAY_TEXT_LAYOUT  ^/(.UI_TEXT_FRAME | .UI_TEXT_CLEAR | .UI_TEXT_JUMP)/, 1, 1, 5, 7, 7, .OVERLAY_IN_SPEED
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_DISPLAY_TEXT
        VM_OVERLAY_WAIT         .UI_MODAL, .UI_WAIT_TEXT
        VM_SET_CONST_INT8       _wsc_test_marker, 2
        VM_STOP
