// Match the ARMv5E Opus SMULWB followed by a left shift, including truncation.
// The integrated assembler lacks mnemonics for the product and shift opcodes.
.text
.global mul_q15
.type mul_q15, %function
mul_q15:
    push y0
    mov a1l, y0
    .short 0x815a // mpysu y0, a0l
    .short 0x5b2b // mov p0, a1
    .short 0x9ff0 // shfi a1, a1, -16
    .short 0x805c // mpy y0, a0h
    .short 0x5b0b // mov p0, a0
    add a1, a0
    .short 0x9b41 // shfi a0, a0, 1
    pop y0
    ret always
