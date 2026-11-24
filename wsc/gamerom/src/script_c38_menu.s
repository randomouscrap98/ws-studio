.module script_c38_menu

.include "vm.i"
.include "data/game_globals.i"

.area _CODE_255

; C38 runtime menu layout.  Matches the TEXT_MENU "menu" layout: goto (3,2),
; font reset before each option, one option per line.  The engine places the
; box on the right half of the runtime screen (column 10 at 160 px, 14 at
; 224 px) and sizes it to the three options.
_script_c38_menu::
        VM_SET_CONST_INT8       _wsc_test_marker, 2
        VM_LOCK
        ; Hide the player actor (index 0); this scene has no other actors.
        VM_SET_CONST_INT8       .ARG0, 0
        VM_ACTOR_SET_HIDDEN     .ARG0, 1

        VM_OVERLAY_SHOW         1, 1, .UI_COLOR_BLACK, 0
        VM_OVERLAY_MOVE_TO      0, .MENU_CLOSED_Y, .OVERLAY_SPEED_INSTANT
        VM_SWITCH_TEXT_LAYER    .TEXT_LAYER_WIN

        VM_LOAD_TEXT            0
        .asciz "\001\001\003\003\002\002\001Apple\012\002\001Pear\012\002\001Plum"
        VM_OVERLAY_TEXT_LAYOUT  ^/(.UI_TEXT_FRAME | .UI_TEXT_CLEAR | .UI_TEXT_MENU | .UI_TEXT_JUMP)/, 2, 1, 3, 5, 5, .OVERLAY_IN_SPEED
        VM_DISPLAY_TEXT

        VM_OVERLAY_WAIT         .UI_MODAL, ^/(.UI_WAIT_WINDOW | .UI_WAIT_TEXT)/
        VM_CHOICE               VAR_QUEST10, ^/(.UI_MENU_LAST_0 | .UI_MENU_CANCEL_B)/, 3
        .MENUITEM 1, 1, 1, 3, 3, 2
        .MENUITEM 1, 2, 1, 3, 1, 3
        .MENUITEM 1, 3, 1, 3, 2, 1
        VM_STOP
