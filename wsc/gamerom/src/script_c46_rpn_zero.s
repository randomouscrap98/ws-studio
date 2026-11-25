.module script_c46_rpn_zero

.include "vm.i"
.include "data/game_globals.i"

.area _CODE_255

; C46 regression: VM_RPN division and modulo by zero must give 0, as the
; SDCC division routines do on the Game Boy, instead of hanging the V30MZ
; on its divide-error trap. Duck Hunt evaluates `duck_frame % numframes`
; while numframes is still zero.
_script_c46_rpn_zero::
        VM_RPN
            .R_INT16    7
            .R_INT16    0
            .R_OPERATOR .MOD
            .R_REF_SET  VAR_QUEST1
            .R_STOP

        VM_RPN
            .R_INT16    -7
            .R_INT16    0
            .R_OPERATOR .DIV
            .R_REF_SET  VAR_QUEST2
            .R_STOP

        VM_SET_CONST_INT8       _wsc_test_marker, 2
        VM_STOP
