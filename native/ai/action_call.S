# 1.15.3, one verified call site only. Its caller already provides
# aligned shadow space for the four arguments. Resume at the original
# test of AL. All other calls still enter the native evaluator directly.
.text
.globl v3_ai_possible_call
v3_ai_possible_call:
    call v3_ai_possible
    jmp *v3_ai_possible_next(%rip)
