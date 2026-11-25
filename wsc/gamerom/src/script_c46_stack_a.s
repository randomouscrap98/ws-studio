.module script_c46_stack_a

.include "vm.i"
.include "data/game_globals.i"
.include "macro.i"

.area _CODE_255

.globl ___bank_scene_c46_stack_b, _scene_c46_stack_b

; C46 regression: push scene A's state, switch to scene B, and let B pop.
; A runs a second time after the pop and sets the marker; the marker is
; therefore only reached if the popped far pointer was decoded correctly.
_script_c46_stack_a::
        VM_IF_CONST             .EQ, VAR_QUEST10, 1, 1$, 0
        VM_SET_CONST            VAR_QUEST10, 1
        VM_SCENE_PUSH
        VM_RAISE                EXCEPTION_CHANGE_SCENE, 3
            IMPORT_FAR_PTR_DATA _scene_c46_stack_b
1$:
        VM_SET_CONST_INT8       _wsc_test_marker, 2
        VM_STOP
