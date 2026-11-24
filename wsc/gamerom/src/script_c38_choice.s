.module script_c38_choice

.include "vm.i"
.include "data/game_globals.i"

.area _CODE_255

; C38 runtime choice layout.  The text is the same byte sequence the WSC
; compiler emits for EVENT_CHOICE: speed, goto (3,2), first option, newline,
; goto (3,3), second option.  No input is scheduled, so the menu cursor stays
; on item 1 and the frame is stable.
_script_c38_choice::
        VM_SET_CONST_INT8       _wsc_test_marker, 2
        VM_LOCK
        ; Hide the player actor (index 0); this scene has no other actors.
        VM_SET_CONST_INT8       .ARG0, 0
        VM_ACTOR_SET_HIDDEN     .ARG0, 1

        VM_OVERLAY_SHOW         1, 1, .UI_COLOR_BLACK, 0
        VM_OVERLAY_MOVE_TO      0, .MENU_CLOSED_Y, .OVERLAY_SPEED_INSTANT
        VM_SWITCH_TEXT_LAYER    .TEXT_LAYER_WIN

        VM_LOAD_TEXT            0
        .asciz "\001\001\003\003\002Yes, take it\012\003\003\003No, leave it"
        VM_OVERLAY_TEXT_LAYOUT  ^/(.UI_TEXT_FRAME | .UI_TEXT_CLEAR)/, 2, 1, 2, 4, 4, .OVERLAY_IN_SPEED
        VM_DISPLAY_TEXT

        VM_OVERLAY_WAIT         .UI_MODAL, ^/(.UI_WAIT_WINDOW | .UI_WAIT_TEXT)/
        VM_CHOICE               VAR_QUEST10, ^/(.UI_MENU_LAST_0 | .UI_MENU_CANCEL_B)/, 2
        .MENUITEM 1, 1, 0, 0, 0, 2
        .MENUITEM 1, 2, 0, 0, 1, 0
        VM_STOP
