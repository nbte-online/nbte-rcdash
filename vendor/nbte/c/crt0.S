@ crt0.S - process entry for QNX 6.5 ARM executables built without the QNX SDP.
@
@ Same sequence as the _start of QNX-built binaries (disassembled from a car-proven
@ helper): ldqnx.so.2 enters with r0 = its exit/fini hook and the initial stack
@ holding argc, argv[], NULL, envp[], NULL, auxv[].
@   _init_libc(argc, argv, envp, auxv, exit_hook)   (5th argument on the stack)
@   exit(main(argc, argv, envp))
@ We use no constructors, so _preinit_array/_init_array are not walked.

    .syntax unified
    .arm
    .text
    .globl  _start
    .type   _start, %function
_start:
    mov     r4, r0              @ exit hook from the dynamic linker
    ldr     r0, [sp]            @ argc
    add     r1, sp, #4          @ argv
    add     r2, r1, r0, lsl #2
    add     r2, r2, #4          @ envp = argv + argc + 1
    mov     r3, r2
1:  ldr     ip, [r3], #4        @ skip envp[] up to and past its NULL -> auxv
    teq     ip, #0
    bne     1b
    str     r4, [sp, #-4]!      @ 5th argument
    mov     r4, r0
    mov     r5, r1
    mov     r6, r2
    bl      _init_libc
    add     sp, sp, #4
    mov     r0, r4
    mov     r1, r5
    mov     r2, r6
    bl      main
    bl      exit
2:  b       2b
    .size   _start, . - _start

    .section .note.GNU-stack,"",%progbits
