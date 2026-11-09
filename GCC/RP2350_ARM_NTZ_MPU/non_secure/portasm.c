/*
 * FreeRTOS Kernel V11.3.0
 * Copyright (C) 2021 Amazon.com, Inc. or its affiliates. All Rights Reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * https://www.FreeRTOS.org
 * https://github.com/FreeRTOS
 *
 */

/* Standard includes. */
#include <stdint.h>

/* Defining MPU_WRAPPERS_INCLUDED_FROM_API_FILE ensures that PRIVILEGED_FUNCTION
 * is defined correctly and privileged functions are placed in correct sections. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE

/* Portasm includes. */
#include "portasm.h"
#include "hardware/address_mapped.h"

/* System call numbers includes. */
#include "mpu_syscall_numbers.h"

/* MPU_WRAPPERS_INCLUDED_FROM_API_FILE is needed to be defined only for the
 * header files. */
#undef MPU_WRAPPERS_INCLUDED_FROM_API_FILE

#if ( configENABLE_MPU == 1 )

    void vRestoreContextOfFirstTask( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
    {
        __asm volatile
        (
            " .syntax unified                                 \n"
            "                                                 \n"
            " program_mpu_first_task:                         \n"
            #if ( configNUMBER_OF_CORES == 1 )
                "    ldr r2, =pxCurrentTCB                        \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
                "    ldr r0, [r2]                                 \n" /* r0 = pxCurrentTCB. */
            #else /* configNUMBER_OF_CORES == 1 */
                "    adr r3, ulAsmLocalsMpuFirstTask              \n" /* Get the location of the current TCB for the current core. */
                "    ldmia r3!, {r1, r2}                          \n"
                "    ldr r1, [r1]                                 \n" /* r1 = core number. */
                "    ldr r0, [r2, r1, LSL #2]                     \n" /* r0 = pxCurrentTCBs[ get_core_num() ]. */
            #endif /* configNUMBER_OF_CORES == 1 */
            "                                                 \n"
            "    dmb                                          \n" /* Complete outstanding transfers before disabling MPU. */
            "    ldr r1, =0xe000ed94                          \n" /* r1 = 0xe000ed94 [Location of MPU_CTRL]. */
            "    ldr r2, [r1]                                 \n" /* Read the value of MPU_CTRL. */
            "    bic r2, #1                                   \n" /* r2 = r2 & ~1 i.e. Clear the bit 0 in r2. */
            "    str r2, [r1]                                 \n" /* Disable MPU. */
            "                                                 \n"
            "    adds r0, #4                                  \n" /* r0 = r0 + 4. r0 now points to MAIR0 in TCB. */
            "    ldr r1, [r0]                                 \n" /* r1 = *r0 i.e. r1 = MAIR0. */
            "    ldr r2, =0xe000edc0                          \n" /* r2 = 0xe000edc0 [Location of MAIR0]. */
            "    str r1, [r2]                                 \n" /* Program MAIR0. */
            "                                                 \n"
            "    adds r0, #4                                  \n" /* r0 = r0 + 4. r0 now points to first RBAR in TCB. */
            "    ldr r1, =0xe000ed98                          \n" /* r1 = 0xe000ed98 [Location of RNR]. */
            "    ldr r2, =0xe000ed9c                          \n" /* r2 = 0xe000ed9c [Location of RBAR]. */
            "                                                 \n"
            /* Four per-task regions in one burst -- the stack region (portSTACK_REGION) and the
             * portNUM_CONFIGURABLE_REGIONS behind it, in the order the TCB holds them.
             *
             * MPU_RBAR_A1/A2/A3 do NOT address RNR+1..RNR+3: each selects the region given by
             * MPU_RNR[7:2]:n, so the low two bits of RNR are *replaced* by the alias index. A
             * four-register burst therefore only works from an RNR that is a multiple of four --
             * from RNR = 3 it would write regions 3, 1, 2, 3 and silently destroy fixed regions
             * prvSetupMPU() programmed. That is why the stack region is 4 and the per-task block
             * starts there.
             *
             * The 16-region path below picks up at regions 8 and 12, still multiples of four, and the
             * TCB pointer has advanced by the four pairs this burst wrote. */
            "    movs r3, #4                                  \n" /* r3 = 4 [portSTACK_REGION]. */
            "    str r3, [r1]                                 \n" /* Program RNR = 4 -- a multiple of 4, see above. */
            "    ldmia r0!, {r4-r11}                          \n" /* Read 4 sets of RBAR/RLAR registers from TCB. */
            "    stmia r2, {r4-r11}                           \n" /* Write 4 set of RBAR/RLAR registers using alias registers. */
            "                                                 \n"
            #if ( configTOTAL_MPU_REGIONS == 16 )
                "    movs r3, #8                                  \n" /* r3 = 8. */
                "    str r3, [r1]                                 \n" /* Program RNR = 8. */
                "    ldmia r0!, {r4-r11}                          \n" /* Read 4 sets of RBAR/RLAR registers from TCB. */
                "    stmia r2, {r4-r11}                           \n" /* Write 4 set of RBAR/RLAR registers using alias registers. */
                "    movs r3, #12                                 \n" /* r3 = 12. */
                "    str r3, [r1]                                 \n" /* Program RNR = 12. */
                "    ldmia r0!, {r4-r11}                          \n" /* Read 4 sets of RBAR/RLAR registers from TCB. */
                "    stmia r2, {r4-r11}                           \n" /* Write 4 set of RBAR/RLAR registers using alias registers. */
            #endif /* configTOTAL_MPU_REGIONS == 16 */
            "                                                 \n"
            #if ( configENABLE_UNPRIVILEGED_READ_ONLY_RAM == 1 )
                /* The read-only RAM is writable now and only now, with the MPU off (item 4 of the
                 * region list in portmacrocommon.h). Every register the hook may clobber is loaded
                 * from the TCB below, lr included. The stack is as aligned as at the call from
                 * vPortSVCHandler_C(): this function pushes nothing. */
                "    bl vApplicationUnprivilegedReadOnlyRamHook   \n"
            #endif /* configENABLE_UNPRIVILEGED_READ_ONLY_RAM */
            "   ldr r1, =0xe000ed94                           \n" /* r1 = 0xe000ed94 [Location of MPU_CTRL]. */
            "   ldr r2, [r1]                                  \n" /* Read the value of MPU_CTRL. */
            "   orr r2, #1                                    \n" /* r2 = r2 | 1 i.e. Set the bit 0 in r2. */
            "   str r2, [r1]                                  \n" /* Enable MPU. */
            "   dsb                                           \n" /* Force memory writes before continuing. */
            "                                                 \n"
            " restore_context_first_task:                     \n"
            #if ( configNUMBER_OF_CORES == 1 )
                "    ldr r2, =pxCurrentTCB                        \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
                "    ldr r0, [r2]                                 \n" /* r0 = pxCurrentTCB. */
            #else /* configNUMBER_OF_CORES == 1 */
                "    adr r3, ulAsmLocalsMpuFirstTask              \n" /* Get the location of the current TCB for the current core. */
                "    ldmia r3!, {r1, r2}                          \n"
                "    ldr r1, [r1]                                 \n" /* r1 = core number. */
                "    ldr r0, [r2, r1, LSL #2]                     \n" /* r0 = pxCurrentTCBs[ get_core_num() ]. */
            #endif /* configNUMBER_OF_CORES == 1 */
            "    ldr r1, [r0]                                 \n" /* r1 = Location of saved context in TCB. */
            "                                                 \n"
            " restore_special_regs_first_task:                \n"
            "    ldmdb r1!, {r2-r4, lr}                       \n" /* r2 = original PSP, r3 = PSPLIM, r4 = CONTROL, LR restored. */
            "    msr psp, r2                                  \n"
            "    msr psplim, r3                               \n"
            "    msr control, r4                              \n"
            "                                                 \n"
            " restore_general_regs_first_task:                \n"
            "    ldmdb r1!, {r4-r11}                          \n" /* r4-r11 contain hardware saved context. */
            "    stmia r2!, {r4-r11}                          \n" /* Copy the hardware saved context on the task stack. */
            #if portUSE_DCP_SAVE_RESTORE
                "    ldmdb r1!, {r4-r9}                           \n" /* Read the DCP state from the TCB. */
                "    mcrr p4, #0, r4, r5, c0                      \n" /* WXMD r4, r5. */
                "    mcrr p4, #0, r6, r7, c1                      \n" /* WYMD r6, r7. */
                "    mcrr p4, #0, r8, r9, c2                      \n" /* WEFD r8, r9. */
            #endif /* portUSE_DCP_SAVE_RESTORE */
            "    ldmdb r1!, {r4-r11}                          \n" /* r4-r11 restored. */
            "                                                 \n"
            " restore_context_done_first_task:                \n"
            "    str r1, [r0]                                 \n" /* Save the location where the context should be saved next as the first member of TCB. */
            "    mov r0, #0                                   \n"
            "    msr basepri, r0                              \n" /* Ensure that interrupts are enabled when the first task starts. */
            "    bx lr                                        \n"
            /* Dump the assembler's literal pool here rather than at the end of the section. The
             * MPU branch reaches the MPU registers through "ldr rN, =0xe000edXX", and under LTO the
             * whole partition lands in one .text -- the automatic pool then sits far past the
             * 4 KiB PC-relative reach of those loads and the assembler reports "offset out of
             * range". Placed after the return, so it is never executed. Same fix the non-MPU
             * SVC_Handler below already carries. */
            "    .ltorg                                       \n"
            #if ( configNUMBER_OF_CORES != 1 )
                "                                                 \n"
                "    .align 4                                     \n"
                "ulAsmLocalsMpuFirstTask:                         \n"
                "    .word %c0                                    \n" /* SIO (CPUID is at offset 0). */
                "    .word pxCurrentTCBs                          \n"
            #endif /* configNUMBER_OF_CORES != 1 */
            :: "i" ( portSIO_BASE )
        );
    }

#else /* configENABLE_MPU */

    void vRestoreContextOfFirstTask( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
    {
        __asm volatile
        (
            "   .syntax unified                                 \n"
            "                                                   \n"
        #if ( configNUMBER_OF_CORES == 1)
            "   ldr  r2, =pxCurrentTCB                          \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
            "   ldr  r1, [r2]                                   \n" /* Read pxCurrentTCB. */
        #else /* if ( configNUMBER_OF_CORES == 1) */
            "   adr r1, ulAsmLocals                             \n" /* Get the location of the current TCB for the current core. */
            "   ldmia r1!, {r2, r3}                             \n"
            "   ldr r2, [r2]                                    \n" /* r2 = Core number */
            "   ldr r1, [r3, r2, LSL #2]                        \n" /* r1 = pxCurrentTCBs[get_core_num()] */
        #endif /* if ( configNUMBER_OF_CORES == 1) */
            "   ldr  r0, [r1]                                   \n" /* Read top of stack from TCB - The first item in pxCurrentTCB is the task top of stack. */
            "                                                   \n"
            "   ldm  r0!, {r1-r2}                               \n" /* Read from stack - r1 = PSPLIM and r2 = EXC_RETURN. */
            "   msr  psplim, r1                                 \n" /* Set this task's PSPLIM value. */
            "   movs r1, #2                                     \n" /* r1 = 2. */
            "   msr  CONTROL, r1                                \n" /* Switch to use PSP in the thread mode. */
            "   adds r0, #32                                    \n" /* Discard everything up to r0. */
            "   msr  psp, r0                                    \n" /* This is now the new top of stack to use in the task. */
            "   isb                                             \n"
            "   mov  r0, #0                                     \n"
            "   msr  basepri, r0                                \n" /* Ensure that interrupts are enabled when the first task starts. */
            "   bx   r2                                         \n" /* Finally, branch to EXC_RETURN. */
        #if ( configNUMBER_OF_CORES != 1 )
            "                                                   \n"
            "     .align 4                                      \n"
            "ulAsmLocals:                                       \n"
            "    .word %c0                                      \n" /* SIO */
            "    .word pxCurrentTCBs                            \n"
        #endif /* if ( configNUMBER_OF_CORES > 1 ) */
        :: "i" (SIO_BASE)
        );
    }

#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

BaseType_t xIsPrivileged( void ) /* __attribute__ (( naked )) */
{
    __asm volatile
    (
        "   .syntax unified                                 \n"
        "                                                   \n"
        "   mrs r0, control                                 \n" /* r0 = CONTROL. */
        "   tst r0, #1                                      \n" /* Perform r0 & 1 (bitwise AND) and update the conditions flag. */
        "   ite ne                                          \n"
        "   movne r0, #0                                    \n" /* CONTROL[0]!=0. Return false to indicate that the processor is not privileged. */
        "   moveq r0, #1                                    \n" /* CONTROL[0]==0. Return true to indicate that the processor is privileged. */
        "   bx lr                                           \n" /* Return. */
        ::: "r0", "memory"
    );
}
/*-----------------------------------------------------------*/

void vRaisePrivilege( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
{
    __asm volatile
    (
        "   .syntax unified                                 \n"
        "                                                   \n"
        "   mrs  r0, control                                \n" /* Read the CONTROL register. */
        "   bic r0, #1                                      \n" /* Clear the bit 0. */
        "   msr  control, r0                                \n" /* Write back the new CONTROL value. */
        "   bx lr                                           \n" /* Return to the caller. */
        ::: "r0", "memory"
    );
}
/*-----------------------------------------------------------*/

void vResetPrivilege( void ) /* __attribute__ (( naked )) */
{
    __asm volatile
    (
        "   .syntax unified                                 \n"
        "                                                   \n"
        "   mrs r0, control                                 \n" /* r0 = CONTROL. */
        "   orr r0, #1                                      \n" /* r0 = r0 | 1. */
        "   msr control, r0                                 \n" /* CONTROL = r0. */
        "   bx lr                                           \n" /* Return to the caller. */
        ::: "r0", "memory"
    );
}
/*-----------------------------------------------------------*/

void vStartFirstTask( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
{
    __asm volatile
    (
        "   .syntax unified                                 \n"
        "                                                   \n"
    /* Note this config is not really supported; it breaks running on core 1 */
    #if configRESET_STACK_POINTER
        "   ldr r0, =0xe000ed08                             \n" /* Use the NVIC offset register to locate the stack. */
        "   ldr r0, [r0]                                    \n" /* Read the VTOR register which gives the address of vector table. */
        "   ldr r0, [r0]                                    \n" /* The first entry in vector table is stack pointer. */
        "   msr msp, r0                                     \n" /* Set the MSP back to the start of the stack. */
    #endif
        "   cpsie i                                         \n" /* Globally enable interrupts. */
        "   cpsie f                                         \n"
        "   dsb                                             \n"
        "   isb                                             \n"
        "   svc %0                                          \n" /* System call to start the first task. */
        "   nop                                             \n"
        ::"i" ( portSVC_START_SCHEDULER ) : "memory"
    );
}
/*-----------------------------------------------------------*/

uint32_t ulSetInterruptMask( void ) /* __attribute__(( naked )) PRIVILEGED_FUNCTION */
{
    __asm volatile
    (
        "   .syntax unified                                 \n"
        "                                                   \n"
        "   mrs r0, basepri                                 \n" /* r0 = basepri. Return original basepri value. */
        "   mov r1, %0                                      \n" /* r1 = configMAX_SYSCALL_INTERRUPT_PRIORITY. */
        "   msr basepri, r1                                 \n" /* Disable interrupts upto configMAX_SYSCALL_INTERRUPT_PRIORITY. */
        "   dsb                                             \n"
        "   isb                                             \n"
        "   bx lr                                           \n" /* Return. */
        ::"i" ( configMAX_SYSCALL_INTERRUPT_PRIORITY ) : "memory"
    );
}
/*-----------------------------------------------------------*/

void vClearInterruptMask( __attribute__( ( unused ) ) uint32_t ulMask ) /* __attribute__(( naked )) PRIVILEGED_FUNCTION */
{
    __asm volatile
    (
        "   .syntax unified                                 \n"
        "                                                   \n"
        "   msr basepri, r0                                 \n" /* basepri = ulMask. */
        "   dsb                                             \n"
        "   isb                                             \n"
        "   bx lr                                           \n" /* Return. */
        ::: "memory"
    );
}
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

    void PendSV_Handler( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
    {
        __asm volatile
        (
            " .syntax unified                                 \n"
            "                                                 \n"
            #if ( configNUMBER_OF_CORES == 1 )
                " ldr r2, =pxCurrentTCB                           \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
                " ldr r0, [r2]                                    \n" /* r0 = pxCurrentTCB. */
            #else /* configNUMBER_OF_CORES == 1 */
                " adr r3, ulAsmLocalsMpuPendSV                    \n" /* Get the location of the current TCB for the current core. */
                " ldmia r3!, {r1, r2}                             \n"
                " ldr r1, [r1]                                    \n" /* r1 = core number. */
                " ldr r0, [r2, r1, LSL #2]                        \n" /* r0 = pxCurrentTCBs[ get_core_num() ]. */
            #endif /* configNUMBER_OF_CORES == 1 */
            " ldr r1, [r0]                                    \n" /* r1 = Location in TCB where the context should be saved. */
            " mrs r2, psp                                     \n" /* r2 = PSP. */
            "                                                 \n"
            " save_general_regs:                              \n"
            #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )
                "    add r2, r2, #0x20                            \n" /* Move r2 to location where s0 is saved. */
                "    tst lr, #0x10                                \n"
                "    ittt eq                                      \n"
                "    vstmiaeq r1!, {s16-s31}                      \n" /* Store s16-s31. */
                "    vldmiaeq r2, {s0-s16}                        \n" /* Copy hardware saved FP context into s0-s16. */
                "    vstmiaeq r1!, {s0-s16}                       \n" /* Store hardware saved FP context. */
                "    sub r2, r2, #0x20                            \n" /* Set r2 back to the location of hardware saved context. */
            #endif /* configENABLE_FPU || configENABLE_MVE */
            "                                                 \n"
            "    stmia r1!, {r4-r11}                          \n" /* Store r4-r11. */
            #if portUSE_DCP_SAVE_RESTORE
                "    mrrc2 p4, #0, r4, r5, c8                     \n" /* PXMD r4, r5. */
                "    mrrc2 p4, #0, r6, r7, c9                     \n" /* PYMD r6, r7. */
                "    mrrc2 p4, #0, r8, r9, c10                    \n" /* REFD r8, r9. */
                "    stmia r1!, {r4-r9}                           \n" /* Store the DCP state in the TCB. */
            #endif /* portUSE_DCP_SAVE_RESTORE */
            "    ldmia r2, {r4-r11}                           \n" /* Copy the hardware saved context into r4-r11. */
            "    stmia r1!, {r4-r11}                          \n" /* Store the hardware saved context. */
            "                                                 \n"
            " save_special_regs:                              \n"
            "    mrs r3, psplim                               \n" /* r3 = PSPLIM. */
            "    mrs r4, control                              \n" /* r4 = CONTROL. */
            "    stmia r1!, {r2-r4, lr}                       \n" /* Store original PSP (after hardware has saved context), PSPLIM, CONTROL and LR. */
            "    str r1, [r0]                                 \n" /* Save the location from where the context should be restored as the first member of TCB. */
            "                                                 \n"
            " select_next_task:                               \n"
            "    mov r0, %0                                   \n" /* r0 = configMAX_SYSCALL_INTERRUPT_PRIORITY */
            "    msr basepri, r0                              \n" /* Disable interrupts upto configMAX_SYSCALL_INTERRUPT_PRIORITY. */
            "    dsb                                          \n"
            "    isb                                          \n"
            #if ( configNUMBER_OF_CORES != 1 )
                "    adr r0, ulAsmLocalsMpuPendSV                 \n"
                "    ldr r0, [r0]                                 \n" /* r0 = SIO. */
                "    ldr r0, [r0]                                 \n" /* r0 = core number, the argument of vTaskSwitchContext(). */
            #endif /* configNUMBER_OF_CORES != 1 */
            "    bl vTaskSwitchContext                        \n"
            "    mov r0, #0                                   \n" /* r0 = 0. */
            "    msr basepri, r0                              \n" /* Enable interrupts. */
            "                                                 \n"
            " program_mpu:                                    \n"
            #if ( configNUMBER_OF_CORES == 1 )
                "    ldr r2, =pxCurrentTCB                        \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
                "    ldr r0, [r2]                                 \n" /* r0 = pxCurrentTCB. */
            #else /* configNUMBER_OF_CORES == 1 */
                "    adr r3, ulAsmLocalsMpuPendSV              \n" /* Get the location of the current TCB for the current core. */
                "    ldmia r3!, {r1, r2}                          \n"
                "    ldr r1, [r1]                                 \n" /* r1 = core number. */
                "    ldr r0, [r2, r1, LSL #2]                     \n" /* r0 = pxCurrentTCBs[ get_core_num() ]. */
            #endif /* configNUMBER_OF_CORES == 1 */
            "                                                 \n"
            /* The MPU of this core already holds the incoming task's regions when the generation it
             * was last programmed with is the task's current one (xMPU_SETTINGS::ulRegionGeneration):
             * the same task coming back -- a yield nobody was waiting for, a time slice with no peer
             * ready -- with regions nobody changed in between. The context is still restored below;
             * only the reprogramming is skipped, and with it the read-only RAM hook, whose RAM
             * still describes this task.
             *
             * A generation rather than the outgoing TCB: vTaskAllocateMPURegions() gives a task's new
             * regions a new generation, so they take effect at its very next pass through here,
             * a yield to itself included; and a TCB address that comes back for a new task comes with
             * a new generation too. A fault handler that flips a region's permissions in the hardware
             * is undone by the next reprogramming only: the region may stay flipped across a
             * yield-to-self, which such a handler has to tolerate anyway, since an interrupt returning
             * to the same task does not reprogram either. */
            "    ldr r2, [r0, #%c2]                           \n" /* r2 = incoming task's region generation. */
            #if ( configNUMBER_OF_CORES == 1 )
                "    ldr r3, =ulPortProgrammedRegionGeneration    \n" /* r3 = &ulPortProgrammedRegionGeneration[ 0 ]. */
            #else /* configNUMBER_OF_CORES == 1 */
                "    ldr r3, [r3]                                 \n" /* r3 = ulPortProgrammedRegionGeneration (third local word). */
                "    add r3, r3, r1, lsl #2                       \n" /* r3 = &ulPortProgrammedRegionGeneration[ core ]. */
            #endif /* configNUMBER_OF_CORES == 1 */
            "    ldr r1, [r3]                                 \n" /* r1 = generation this core's MPU holds. */
            "    cmp r1, r2                                   \n"
            "    beq restore_context                          \n" /* Then the MPU is already programmed for it. */
            "    str r2, [r3]                                 \n" /* Programmed below, so recorded here; only this core writes its entry. */
            "                                                 \n"
            "    dmb                                          \n" /* Complete outstanding transfers before disabling MPU. */
            "    ldr r1, =0xe000ed94                          \n" /* r1 = 0xe000ed94 [Location of MPU_CTRL]. */
            "    ldr r2, [r1]                                 \n" /* Read the value of MPU_CTRL. */
            "    bic r2, #1                                   \n" /* r2 = r2 & ~1 i.e. Clear the bit 0 in r2. */
            "    str r2, [r1]                                 \n" /* Disable MPU. */
            "                                                 \n"
            "    adds r0, #4                                  \n" /* r0 = r0 + 4. r0 now points to MAIR0 in TCB. */
            "    ldr r1, [r0]                                 \n" /* r1 = *r0 i.e. r1 = MAIR0. */
            "    ldr r2, =0xe000edc0                          \n" /* r2 = 0xe000edc0 [Location of MAIR0]. */
            "    str r1, [r2]                                 \n" /* Program MAIR0. */
            "                                                 \n"
            "    adds r0, #4                                  \n" /* r0 = r0 + 4. r0 now points to first RBAR in TCB. */
            "    ldr r1, =0xe000ed98                          \n" /* r1 = 0xe000ed98 [Location of RNR]. */
            "    ldr r2, =0xe000ed9c                          \n" /* r2 = 0xe000ed9c [Location of RBAR]. */
            "                                                 \n"
            /* Four per-task regions in one burst -- the stack region (portSTACK_REGION) and the
             * portNUM_CONFIGURABLE_REGIONS behind it, in the order the TCB holds them.
             *
             * MPU_RBAR_A1/A2/A3 do NOT address RNR+1..RNR+3: each selects the region given by
             * MPU_RNR[7:2]:n, so the low two bits of RNR are *replaced* by the alias index. A
             * four-register burst therefore only works from an RNR that is a multiple of four --
             * from RNR = 3 it would write regions 3, 1, 2, 3 and silently destroy fixed regions
             * prvSetupMPU() programmed. That is why the stack region is 4 and the per-task block
             * starts there.
             *
             * The 16-region path below picks up at regions 8 and 12, still multiples of four, and the
             * TCB pointer has advanced by the four pairs this burst wrote. */
            "    movs r3, #4                                  \n" /* r3 = 4 [portSTACK_REGION]. */
            "    str r3, [r1]                                 \n" /* Program RNR = 4 -- a multiple of 4, see above. */
            "    ldmia r0!, {r4-r11}                          \n" /* Read 4 sets of RBAR/RLAR registers from TCB. */
            "    stmia r2, {r4-r11}                           \n" /* Write 4 set of RBAR/RLAR registers using alias registers. */
            "                                                 \n"
            #if ( configTOTAL_MPU_REGIONS == 16 )
                "    movs r3, #8                                  \n" /* r3 = 8. */
                "    str r3, [r1]                                 \n" /* Program RNR = 8. */
                "    ldmia r0!, {r4-r11}                          \n" /* Read 4 sets of RBAR/RLAR registers from TCB. */
                "    stmia r2, {r4-r11}                           \n" /* Write 4 set of RBAR/RLAR registers using alias registers. */
                "    movs r3, #12                                 \n" /* r3 = 12. */
                "    str r3, [r1]                                 \n" /* Program RNR = 12. */
                "    ldmia r0!, {r4-r11}                          \n" /* Read 4 sets of RBAR/RLAR registers from TCB. */
                "    stmia r2, {r4-r11}                           \n" /* Write 4 set of RBAR/RLAR registers using alias registers. */
            #endif /* configTOTAL_MPU_REGIONS == 16 */
            "                                                 \n"
            #if ( configENABLE_UNPRIVILEGED_READ_ONLY_RAM == 1 )
                /* The read-only RAM is writable now and only now, with the MPU off (item 4 of the
                 * region list in portmacrocommon.h). Not reached when the same task comes back --
                 * its RAM is still what the hook wrote for it. Every register the hook may clobber
                 * is loaded from the TCB below, lr included, and MSP is as aligned as for the call
                 * to vTaskSwitchContext() above. */
                "    bl vApplicationUnprivilegedReadOnlyRamHook   \n"
            #endif /* configENABLE_UNPRIVILEGED_READ_ONLY_RAM */
            "   ldr r1, =0xe000ed94                           \n" /* r1 = 0xe000ed94 [Location of MPU_CTRL]. */
            "   ldr r2, [r1]                                  \n" /* Read the value of MPU_CTRL. */
            "   orr r2, #1                                    \n" /* r2 = r2 | 1 i.e. Set the bit 0 in r2. */
            "   str r2, [r1]                                  \n" /* Enable MPU. */
            "   dsb                                           \n" /* Force memory writes before continuing. */
            "                                                 \n"
            " restore_context:                                \n"
            #if ( configNUMBER_OF_CORES == 1 )
                "    ldr r2, =pxCurrentTCB                        \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
                "    ldr r0, [r2]                                 \n" /* r0 = pxCurrentTCB. */
            #else /* configNUMBER_OF_CORES == 1 */
                "    adr r3, ulAsmLocalsMpuPendSV              \n" /* Get the location of the current TCB for the current core. */
                "    ldmia r3!, {r1, r2}                          \n"
                "    ldr r1, [r1]                                 \n" /* r1 = core number. */
                "    ldr r0, [r2, r1, LSL #2]                     \n" /* r0 = pxCurrentTCBs[ get_core_num() ]. */
            #endif /* configNUMBER_OF_CORES == 1 */
            "    ldr r1, [r0]                                 \n" /* r1 = Location of saved context in TCB. */
            "                                                 \n"
            " restore_special_regs:                           \n"
            "    ldmdb r1!, {r2-r4, lr}                       \n" /* r2 = original PSP, r3 = PSPLIM, r4 = CONTROL, LR restored. */
            "    msr psp, r2                                  \n"
            "    msr psplim, r3                               \n"
            "    msr control, r4                              \n"
            "                                                 \n"
            " restore_general_regs:                           \n"
            "    ldmdb r1!, {r4-r11}                          \n" /* r4-r11 contain hardware saved context. */
            "    stmia r2!, {r4-r11}                          \n" /* Copy the hardware saved context on the task stack. */
            #if portUSE_DCP_SAVE_RESTORE
                "    ldmdb r1!, {r4-r9}                           \n" /* Read the DCP state from the TCB. */
                "    mcrr p4, #0, r4, r5, c0                      \n" /* WXMD r4, r5. */
                "    mcrr p4, #0, r6, r7, c1                      \n" /* WYMD r6, r7. */
                "    mcrr p4, #0, r8, r9, c2                      \n" /* WEFD r8, r9. */
            #endif /* portUSE_DCP_SAVE_RESTORE */
            "    ldmdb r1!, {r4-r11}                          \n" /* r4-r11 restored. */
            #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )
                "    tst lr, #0x10                                \n"
                "    ittt eq                                      \n"
                "    vldmdbeq r1!, {s0-s16}                       \n" /* s0-s16 contain hardware saved FP context. */
                "    vstmiaeq r2!, {s0-s16}                       \n" /* Copy hardware saved FP context on the task stack. */
                "    vldmdbeq r1!, {s16-s31}                      \n" /* Restore s16-s31. */
            #endif /* configENABLE_FPU || configENABLE_MVE */
            "                                                 \n"
            " restore_context_done:                           \n"
            "    str r1, [r0]                                 \n" /* Save the location where the context should be saved next as the first member of TCB. */
            "    bx lr                                        \n"
            /* Dump the assembler's literal pool here rather than at the end of the section. The
             * MPU branch reaches the MPU registers through "ldr rN, =0xe000edXX", and under LTO the
             * whole partition lands in one .text -- the automatic pool then sits far past the
             * 4 KiB PC-relative reach of those loads and the assembler reports "offset out of
             * range". Placed after the return, so it is never executed. Same fix the non-MPU
             * SVC_Handler below already carries. */
            "    .ltorg                                       \n"
            #if ( configNUMBER_OF_CORES != 1 )
                "                                                 \n"
                "    .align 4                                     \n"
                "ulAsmLocalsMpuPendSV:                            \n"
                "    .word %c1                                    \n" /* SIO (CPUID is at offset 0). */
                "    .word pxCurrentTCBs                          \n"
                "    .word ulPortProgrammedRegionGeneration       \n"
            #endif /* configNUMBER_OF_CORES != 1 */
            ::"i" ( configMAX_SYSCALL_INTERRUPT_PRIORITY ), "i" ( portSIO_BASE ), "i" ( portMPU_SETTINGS_REGION_GENERATION_OFFSET )
        );
    }

#else /* configENABLE_MPU */

    void PendSV_Handler( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
    {
        __asm volatile
        (
            "   .syntax unified                                 \n"
            "                                                   \n"
            "   mrs r1, psp                                     \n" /* Read PSP in r1. */
            "                                                   \n"
            #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )
                "   tst lr, #0x10                                   \n" /* Test Bit[4] in LR. Bit[4] of EXC_RETURN is 0 if the Extended Stack Frame is in use. */
                "   it eq                                           \n"
                "   vstmdbeq r1!, {s16-s31}                         \n" /* Store the additional FP context registers which are not saved automatically. */
            #endif /* configENABLE_FPU || configENABLE_MVE */
            "                                                   \n"
            "   mrs r2, psplim                                  \n" /* r2 = PSPLIM. */
            "   mov r3, lr                                      \n" /* r3 = LR/EXC_RETURN. */
            "   stmdb r1!, {r2-r11}                             \n" /* Store on the stack - PSPLIM, LR and registers that are not automatically saved. */
            "                                                   \n"
            #if portUSE_DCP_SAVE_RESTORE
            "   mrrc2 p4,#0,r4,r5,c8                            \n" /* PXMD r4, r5 */
            "   mrrc2 p4,#0,r6,r7,c9                            \n" /* PYMD r6, r7 */
            "   mrrc2 p4,#0,r8,r9,c10                           \n" /* REFD r8, r9 */
            "   stmdb r1, {r4-r9}                               \n" /* Store DCP state on the stack; don't update r1 as we want the stack frame to be normal for smart debuggers */
            #endif /* portUSE_DIVIDER_SAVE_RESTORE */

            #if ( configNUMBER_OF_CORES == 1)
            "   ldr r2, =pxCurrentTCB                           \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
            "   ldr r3, [r2]                                    \n" /* Read pxCurrentTCB. */
            #else /* if ( configNUMBER_OF_CORES == 1) */
            "   adr r0, ulAsmLocals2                            \n" /* Get the location of the current TCB for the current core. */
            "   ldmia r0!, {r2, r3}                             \n"
            "   ldr r0, [r2]                                    \n" /* r0 = Core number */
            "   ldr r3, [r3, r0, LSL #2]                        \n" /* r3 = pxCurrentTCBs[get_core_num()] */
            #endif /* if ( configNUMBER_OF_CORES == 1) */
            "   str r1, [r3]                                    \n" /* Save the new top of stack in TCB. */
            "                                                   \n"
            "   mov r1, %0                                      \n" /* r1 = configMAX_SYSCALL_INTERRUPT_PRIORITY */
            "   msr basepri, r1                                 \n" /* Disable interrupts upto configMAX_SYSCALL_INTERRUPT_PRIORITY. */
            "   dsb                                             \n"
            "   isb                                             \n"
            /* Note: in configNUMBER_OF_CORES != 1 r0 holds core number from above */
            "   bl vTaskSwitchContext                           \n"
            "   mov r0, #0                                      \n" /* r0 = 0. */
            "   msr basepri, r0                                 \n" /* Enable interrupts. */
            "                                                   \n"
            #if ( configNUMBER_OF_CORES == 1)
            "   ldr r2, =pxCurrentTCB                           \n" /* Read the location of pxCurrentTCB i.e. &( pxCurrentTCB ). */
            "   ldr r1, [r2]                                    \n" /* Read pxCurrentTCB. */
            #else /* if ( configNUMBER_OF_CORES == 1) */
            "   adr r1, ulAsmLocals2                            \n" /* Get the location of the current TCB for the current core. */
            "   ldmia r1!, {r2, r3}                             \n"
            "   ldr r2, [r2]                                    \n" /* r2 = Core number */
            "   ldr r1, [r3, r2, LSL #2]                        \n" /* r1 = pxCurrentTCBs[get_core_num()] */
            #endif /* if ( configNUMBER_OF_CORES == 1) */
            "   ldr r0, [r1]                                    \n" /* The first item in pxCurrentTCB is the task top of stack. r0 now points to the top of stack. */
            "                                                   \n"
            #if portUSE_DCP_SAVE_RESTORE
            "   subs r0, r0, #24                                \n" /* the DCP state is below the stored stack pointer */
            "   ldmia r0!, {r4-r9}                              \n" /* Read DCP state from stack */
            "   mcrr p4,#0,r4,r5,c0                             \n" /* WXMD r4, r5 */
            "   mcrr p4,#0,r6,r7,c1                             \n" /* WYMD r6, r7 */
            "   mcrr p4,#0,r8,r9,c2                             \n" /* WEFD r8, r9 */
            #endif /* portUSE_DIVIDER_SAVE_RESTORE */

            "   ldmia r0!, {r2-r11}                             \n" /* Read from stack - r2 = PSPLIM, r3 = LR and r4-r11 restored. */
            "                                                   \n"
            #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )
                "   tst r3, #0x10                                   \n" /* Test Bit[4] in LR. Bit[4] of EXC_RETURN is 0 if the Extended Stack Frame is in use. */
                "   it eq                                           \n"
                "   vldmiaeq r0!, {s16-s31}                         \n" /* Restore the additional FP context registers which are not restored automatically. */
            #endif /* configENABLE_FPU || configENABLE_MVE */
            "                                                   \n"
            "   msr psplim, r2                                  \n" /* Restore the PSPLIM register value for the task. */
            "   msr psp, r0                                     \n" /* Remember the new top of stack for the task. */
            "   bx r3                                           \n"
            #if ( configNUMBER_OF_CORES != 1 )
                "   .align 4                           \n"
                "ulAsmLocals2:                         \n"
                "   .word %c1                          \n" /* SIO */
                "   .word pxCurrentTCBs                \n"
            #endif /* #if ( configNUMBER_OF_CORES > 1 ) */
            ::"i" ( configMAX_SYSCALL_INTERRUPT_PRIORITY ), "i" ( SIO_BASE )
        );
    }

#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    void SVC_Handler( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
    {
        __asm volatile
        (
            ".syntax unified                \n"
            ".extern vPortSVCHandler_C      \n"
            ".extern vSystemCallEnter       \n"
            ".extern ulSystemCallExit       \n"
            "                               \n"
            "tst lr, #4                     \n"
            "ite eq                         \n"
            "mrseq r0, msp                  \n"
            "mrsne r0, psp                  \n"
            "                               \n"
            "ldr r1, [r0, #24]              \n"
            "ldrb r2, [r1, #-2]             \n"
            "cmp r2, %0                     \n"
            "blt syscall_enter              \n"
            "cmp r2, %1                     \n"
            "beq syscall_exit               \n"
            "mov r1, lr                     \n" /* RP2350 fork: EXC_RETURN as the second argument. */
            "b vPortSVCHandler_C            \n"
            "                               \n"
            "syscall_enter:                 \n"
            "    mov r3, r1                 \n" /* RP2350 fork: the PC the number was read through. */
            "    mov r1, lr                 \n"
            "    b vSystemCallEnter         \n"
            "                               \n"
            "syscall_exit:                  \n"
            "    mov r1, lr                 \n"
            "    bl ulSystemCallExit        \n" /* RP2350 fork: returns the EXC_RETURN to use, */
            "    bx r0                      \n" /* which may differ from lr -- see ulSystemCallExit(). */
            "                               \n"
            : /* No outputs. */
            /* The bound is portLAST_APP_SYSTEM_CALL + 1, so that the application 
             * system call window right above the kernel's own numbers reaches 
             * vSystemCallEnter() too. See portmacrocommon.h. */
            : "i" ( portLAST_APP_SYSTEM_CALL + 1 ), "i" ( portSVC_SYSTEM_CALL_EXIT )
            : "r0", "r1", "r2", "r3", "memory"
        );
    }

#else /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

    void SVC_Handler( void ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */
    {
        __asm volatile
        (
            "   .syntax unified                                 \n"
            "                                                   \n"
            "   tst lr, #4                                      \n"
            "   ite eq                                          \n"
            "   mrseq r0, msp                                   \n"
            "   mrsne r0, psp                                   \n"
            "   ldr r2, =vPortSVCHandler_C                      \n"
            "   mov r1, lr                                      \n" /* RP2350 fork: EXC_RETURN as the second argument. */
            "   bx r2                                           \n"
            "   .ltorg                                          \n" /* make sure the pool is placed here, so ldr doesn't generate a too long jump */
        );
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/
