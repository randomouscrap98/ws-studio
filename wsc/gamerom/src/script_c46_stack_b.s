.module script_c46_stack_b

.include "vm.i"
.include "data/game_globals.i"

.area _CODE_255

; C46 regression: return to the scene pushed by script_c46_stack_a.
_script_c46_stack_b::
        VM_SCENE_POP
        VM_STOP
