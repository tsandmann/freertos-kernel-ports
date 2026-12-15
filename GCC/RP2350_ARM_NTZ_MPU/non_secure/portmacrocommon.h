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

#ifndef PORTMACROCOMMON_H
#define PORTMACROCOMMON_H

/* *INDENT-OFF* */
#ifdef __cplusplus
    extern "C" {
#endif
/* *INDENT-ON* */

/*------------------------------------------------------------------------------
 * Port specific definitions.
 *
 * The settings in this file configure FreeRTOS correctly for the given hardware
 * and compiler.
 *
 * These settings should not be altered.
 *------------------------------------------------------------------------------
 */

#ifndef configENABLE_FPU
    #error configENABLE_FPU must be defined in FreeRTOSConfig.h.  Set configENABLE_FPU to 1 to enable the FPU or 0 to disable the FPU.
#endif /* configENABLE_FPU */

#ifndef configENABLE_MPU
    #error configENABLE_MPU must be defined in FreeRTOSConfig.h.  Set configENABLE_MPU to 1 to enable the MPU or 0 to disable the MPU.
#endif /* configENABLE_MPU */

#ifndef configENABLE_TRUSTZONE
    #error configENABLE_TRUSTZONE must be defined in FreeRTOSConfig.h.  Set configENABLE_TRUSTZONE to 1 to enable TrustZone or 0 to disable TrustZone.
#endif /* configENABLE_TRUSTZONE */

/*-----------------------------------------------------------*/

/**
 * @brief Type definitions.
 */
#define portCHAR          char
#define portFLOAT         float
#define portDOUBLE        double
#define portLONG          long
#define portSHORT         short
#define portSTACK_TYPE    uint32_t
#define portBASE_TYPE     long

typedef portSTACK_TYPE   StackType_t;
typedef long             BaseType_t;
typedef unsigned long    UBaseType_t;

#if ( configTICK_TYPE_WIDTH_IN_BITS == TICK_TYPE_WIDTH_16_BITS )
    typedef uint16_t     TickType_t;
    #define portMAX_DELAY              ( TickType_t ) 0xffff
#elif ( configTICK_TYPE_WIDTH_IN_BITS == TICK_TYPE_WIDTH_32_BITS )
    typedef uint32_t     TickType_t;
    #define portMAX_DELAY              ( TickType_t ) 0xffffffffUL

/* 32-bit tick type on a 32-bit architecture, so reads of the tick count do
 * not need to be guarded with a critical section. */
    #define portTICK_TYPE_IS_ATOMIC    1
#else
    #error configTICK_TYPE_WIDTH_IN_BITS set to unsupported tick type width.
#endif
/*-----------------------------------------------------------*/

/**
 * Architecture specifics.
 */
#define portSTACK_GROWTH                   ( -1 )
#define portTICK_PERIOD_MS                 ( ( TickType_t ) 1000 / configTICK_RATE_HZ )
#define portBYTE_ALIGNMENT                 8
#define portNOP()
#define portINLINE                         __inline
#ifndef portFORCE_INLINE
    #define portFORCE_INLINE               inline __attribute__( ( always_inline ) )
#endif
#define portHAS_STACK_OVERFLOW_CHECKING    1
/*-----------------------------------------------------------*/

/**
 * @brief Extern declarations.
 */
extern BaseType_t xPortIsInsideInterrupt( void );

extern void vPortYield( void ) /* PRIVILEGED_FUNCTION */;

extern void vPortEnterCritical( void ) /* PRIVILEGED_FUNCTION */;
extern void vPortExitCritical( void ) /* PRIVILEGED_FUNCTION */;

extern uint32_t ulSetInterruptMask( void ) /* __attribute__(( naked )) PRIVILEGED_FUNCTION */;
extern void vClearInterruptMask( uint32_t ulMask ) /* __attribute__(( naked )) PRIVILEGED_FUNCTION */;

#if ( configENABLE_TRUSTZONE == 1 )
    extern void vPortAllocateSecureContext( uint32_t ulSecureStackSize ); /* __attribute__ (( naked )) */
    extern void vPortFreeSecureContext( uint32_t * pulTCB ) /* __attribute__ (( naked )) PRIVILEGED_FUNCTION */;
#endif /* configENABLE_TRUSTZONE */

#if ( configENABLE_MPU == 1 )
    extern BaseType_t xIsPrivileged( void ) /* __attribute__ (( naked )) */;
    extern void vResetPrivilege( void ) /* __attribute__ (( naked )) */;
#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

/**
 * @brief MPU specific constants.
 */
#if ( configENABLE_MPU == 1 )
    #define portUSING_MPU_WRAPPERS    1
    #define portPRIVILEGE_BIT         ( 0x80000000UL )
#else
    #define portPRIVILEGE_BIT         ( 0x0UL )
#endif /* configENABLE_MPU */

/* MPU settings that can be overriden in FreeRTOSConfig.h. */
#ifndef configTOTAL_MPU_REGIONS
    /* Define to 8 for backward compatibility. */
    #define configTOTAL_MPU_REGIONS    ( 8UL )
#endif

/* 1: fixed region portUNPRIVILEGED_READ_ONLY_RAM_REGION covers the RAM between
 * __unprivileged_ro_ram_start__ and __unprivileged_ro_ram_end__ (the last byte), read only for
 * both privilege levels while the MPU is on. The consumer then defines
 * vApplicationUnprivilegedReadOnlyRamHook(), the one place that RAM is written -- see item 4 of
 * the region list below. 0: the region stays disabled. */
#ifndef configENABLE_UNPRIVILEGED_READ_ONLY_RAM
    #define configENABLE_UNPRIVILEGED_READ_ONLY_RAM    0
#endif

/* MPU regions.
 *
 * 1. Upstream describes the syscalls flash and the unprivileged flash with two regions although
 *    their settings are byte-identical (read only for both privilege levels, normal memory,
 *    executable). Upstream's linker script need not place the two sections next to each
 *    other. Ours does, so one region covers both. Nothing else depended on the split: 
 *    what actually guards the system call path is the symbol comparison in vSystemCallEnter(),
 *    which tests the SVC's PC against __syscalls_flash_start__/__syscalls_flash_end__ and never 
 *    looks at an MPU region.
 *
 * 2. The region freed that way holds SIO_NONSEC_BASE, so that unprivileged code can read CPUID and
 *    therefore reach a thread_local at all -- __aeabi_read_tp() needs the core number. It cannot be
 *    the secure SIO: an ARMv8-M region's permissions apply to privileged accesses too, and the
 *    32-byte granule would take GPIO_OUT with it. The non-secure mirror is a bank this firmware
 *    never touches, and the datasheet (§ 3.1.1) allows secure accesses to it explicitly. Fixed
 *    rather than per-task because every unprivileged task that touches any thread_local needs it,
 *    and spending a configurable region on it would take a task's slot for good. 64 bytes and
 *    read/write rather than the 32 read-only bytes CPUID alone would need: ACCESSCTRL.GPIO_NSMASK
 *    gates this bank per pin and resets to "all Secure-only", so the region grants nothing by
 *    itself -- see the long comment at prvSetupMPU() in port.c.
 *
 * 3. The privileged flash region is gone, and with it the fourth per-task region arrived. Upstream
 *    programs privileged flash as "privileged read only", and on this configuration that grants
 *    nothing the rest of the setup does not already grant. MPU_CTRL.PRIVDEFENA is set, so
 *    privileged code reaches unmapped memory through the default map -- where flash is readable and
 *    executable -- and unprivileged code is denied there, which is exactly what the region did for
 *    privileged flash. What is given up is the read-only half, i.e. privileged code may now write
 *    to privileged flash; on XIP flash a store cannot program anything, so what is lost is a
 *    diagnostic (a clean MemManage naming the address), not a protection.
 *
 * 4. Read-only RAM for every task (configENABLE_UNPRIVILEGED_READ_ONLY_RAM): state that
 *    unprivileged code has to read and no task may write -- one task forging it would steer
 *    another. ARMv8-M has no "privileged write, unprivileged read" encoding, so the region is read
 *    only for both levels and the RAM is written only while the MPU is off: both restore paths
 *    call vApplicationUnprivilegedReadOnlyRamHook() between programming the incoming task's
 *    regions and enabling the MPU again, i.e. on every switch to a different task and at the first
 *    task on each core. The hook runs in handler mode with interrupts enabled and the MPU off,
 *    and has to stay short: every interrupt it lets in runs unprotected.
 *
 * The stack region sits at 4 so that it and the configurable regions form one block of four at an
 * RNR that is a multiple of four, which the restore paths program in a single alias burst (see the
 * comment there).
 */
#define portUNPRIVILEGED_FLASH_REGION                 ( 0UL ) /* syscalls flash included, see above */
#define portUNPRIVILEGED_SIO_NONSEC_REGION            ( 1UL )
#define portPRIVILEGED_RAM_REGION                     ( 2UL )
#define portUNPRIVILEGED_READ_ONLY_RAM_REGION         ( 3UL )
#define portSTACK_REGION                              ( 4UL )
#define portFIRST_CONFIGURABLE_REGION                 ( 5UL )
#define portLAST_CONFIGURABLE_REGION                  ( configTOTAL_MPU_REGIONS - 1UL )
#define portNUM_CONFIGURABLE_REGIONS                  ( ( portLAST_CONFIGURABLE_REGION - portFIRST_CONFIGURABLE_REGION ) + 1 )
#define portTOTAL_NUM_REGIONS                         ( portNUM_CONFIGURABLE_REGIONS + 1 )       /* Plus one to make space for the stack region. */

/* Device memory attributes used in MPU_MAIR registers.
 *
 * 8-bit values encoded as follows:
 *  Bit[7:4] - 0000 - Device Memory
 *  Bit[3:2] - 00 --> Device-nGnRnE
 *             01 --> Device-nGnRE
 *             10 --> Device-nGRE
 *             11 --> Device-GRE
 *  Bit[1:0] - 00, Reserved.
 */
#define portMPU_DEVICE_MEMORY_nGnRnE                  ( 0x00 )       /* 0000 0000 */
#define portMPU_DEVICE_MEMORY_nGnRE                   ( 0x04 )       /* 0000 0100 */
#define portMPU_DEVICE_MEMORY_nGRE                    ( 0x08 )       /* 0000 1000 */
#define portMPU_DEVICE_MEMORY_GRE                     ( 0x0C )       /* 0000 1100 */

/* Normal memory attributes used in MPU_MAIR registers. */
#define portMPU_NORMAL_MEMORY_NON_CACHEABLE           ( 0x44 )       /* Non-cacheable. */
#define portMPU_NORMAL_MEMORY_BUFFERABLE_CACHEABLE    ( 0xFF )       /* Non-Transient, Write-back, Read-Allocate and Write-Allocate. */

/* Attributes used in MPU_RBAR registers. */
#define portMPU_REGION_NON_SHAREABLE                  ( 0UL << 3UL )
#define portMPU_REGION_INNER_SHAREABLE                ( 1UL << 3UL )
#define portMPU_REGION_OUTER_SHAREABLE                ( 2UL << 3UL )

#define portMPU_REGION_PRIVILEGED_READ_WRITE          ( 0UL << 1UL )
#define portMPU_REGION_READ_WRITE                     ( 1UL << 1UL )
#define portMPU_REGION_PRIVILEGED_READ_ONLY           ( 2UL << 1UL )
#define portMPU_REGION_READ_ONLY                      ( 3UL << 1UL )

#define portMPU_REGION_EXECUTE_NEVER                  ( 1UL )
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

/**
 * @brief Settings to define an MPU region.
 */
    typedef struct MPURegionSettings
    {
        uint32_t ulRBAR; /**< RBAR for the region. */
        uint32_t ulRLAR; /**< RLAR for the region. */
    } MPURegionSettings_t;

    #if ( configUSE_MPU_WRAPPERS_V1 == 0 )

        #ifndef configSYSTEM_CALL_STACK_SIZE
            #error configSYSTEM_CALL_STACK_SIZE must be defined to the desired size of the system call stack in words for using MPU wrappers v2.
        #endif

/**
 * @brief System call stack.
 */
        typedef struct SYSTEM_CALL_STACK_INFO
        {
            /* RP2350 fork: the run itself, not an array inline in the TCB.
             *
             * Upstream gives every task configSYSTEM_CALL_STACK_SIZE words whether it can raise a
             * system call or not -- and a privileged task never can: every wrapper, the kernel's and
             * this port's application ones alike, reads CONTROL.nPRIV and branches straight to the
             * implementation for a privileged caller. The SVC path, and with it this stack, exists
             * for unprivileged tasks only. On the framework's task set that was 768 bytes of
             * privileged heap for each of a dozen privileged tasks, about 9 KB, held for the whole
             * run and never touched.
             *
             * So it is allocated in vPortStoreTaskMPUSettings() for an unprivileged task and left
             * NULL for a privileged one, and released through portCLEAN_UP_TCB(). NULL is therefore
             * a state the code has to carry: vSystemCallEnter() refuses a system call without a
             * stack rather than writing through the null pointer. */
            uint32_t * pulSystemCallStackBuffer; /**< the run, or NULL for a privileged task */
            uint32_t ulSystemCallStackWords;     /**< its length in words, 0 for a privileged task; the creator's
                                                  *   choice, see ulPortSetChildSystemCallStackWords() */
            uint32_t * pulSystemCallStack;
            uint32_t * pulSystemCallStackLimit;
            uint32_t * pulTaskStack;
            uint32_t ulLinkRegisterAtSystemCallEntry;
            uint32_t ulStackLimitRegisterAtSystemCallEntry;

            /* RP2350 fork: the run's high-water mark, taken where the run is released. The run is
             * painted with portSYSTEM_CALL_STACK_FILL_WORD when it is allocated, and
             * vPortFreeSystemCallStack() counts the words that still hold the pattern -- the ones
             * the task never reached -- into this field just before it frees the run. It is the
             * one figure about the run that outlives it: portCLEAN_UP_TCB() calls the consumer's
             * vPortCleanUpTCB() after the release, and the TCB holding this field is still there
             * at that point. UINT32_MAX while the run exists and for a task that never had one. */
            uint32_t ulSystemCallStackUnusedWordsAtFree;
        } xSYSTEM_CALL_STACK_INFO;

/* The word a fresh system call stack is filled with, so that the words a task never reached can be
 * counted: by vPortFreeSystemCallStack() when the run is released, and by anyone measuring a live
 * task (pico_frtos_syscall_stack_unused_words() in pico-utils). The kernel's own stack fill byte
 * repeated, so a memory dump reads the same way for both stacks. */
        #define portSYSTEM_CALL_STACK_FILL_WORD    ( 0xa5a5a5a5UL )

    #endif /* configUSE_MPU_WRAPPERS_V1 == 0 */

/**
 * @brief MPU settings as stored in the TCB.
 */
    #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )

        #if ( configENABLE_TRUSTZONE == 1 )

/*
 * +-----------+---------------+----------+-----------------+------------------------------+-----+
 * |  s16-s31  | s0-s15, FPSCR |  r4-r11  | r0-r3, r12, LR, | xSecureContext, PSP, PSPLIM, |     |
 * |           |               |          | PC, xPSR        | CONTROL, EXC_RETURN          |     |
 * +-----------+---------------+----------+-----------------+------------------------------+-----+
 *
 * <-----------><--------------><---------><----------------><-----------------------------><---->
 *      16             17            8               8                     5                   1
 */
            #define MAX_CONTEXT_SIZE    55

        #else /* #if( configENABLE_TRUSTZONE == 1 ) */

/*
 * +-----------+---------------+----------+-----------------+----------------------+-----+
 * |  s16-s31  | s0-s15, FPSCR |  r4-r11  | r0-r3, r12, LR, | PSP, PSPLIM, CONTROL |     |
 * |           |               |          | PC, xPSR        | EXC_RETURN           |     |
 * +-----------+---------------+----------+-----------------+----------------------+-----+
 *
 * <-----------><--------------><---------><----------------><---------------------><---->
 *      16             17            8               8                  4              1
 */
            #define MAX_CONTEXT_SIZE    54

        #endif /* #if( configENABLE_TRUSTZONE == 1 ) */

    #else /* #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) ) */

        #if ( configENABLE_TRUSTZONE == 1 )

/*
 * +----------+-----------------+------------------------------+-----+
 * |  r4-r11  | r0-r3, r12, LR, | xSecureContext, PSP, PSPLIM, |     |
 * |          | PC, xPSR        | CONTROL, EXC_RETURN          |     |
 * +----------+-----------------+------------------------------+-----+
 *
 * <---------><----------------><------------------------------><---->
 *     8               8                      5                   1
 */
            #define MAX_CONTEXT_SIZE    22

        #else /* #if( configENABLE_TRUSTZONE == 1 ) */

/*
 * +----------+-----------------+----------------------+-----+
 * |  r4-r11  | r0-r3, r12, LR, | PSP, PSPLIM, CONTROL |     |
 * |          | PC, xPSR        | EXC_RETURN           |     |
 * +----------+-----------------+----------------------+-----+
 *
 * <---------><----------------><----------------------><---->
 *     8               8                  4              1
 */
            #define MAX_CONTEXT_SIZE    21

        #endif /* #if( configENABLE_TRUSTZONE == 1 ) */

    #endif /* #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) ) */

/* Flags used for xMPU_SETTINGS.ulTaskFlags member. */
    #define portSTACK_FRAME_HAS_PADDING_FLAG    ( 1UL << 0UL )
    #define portTASK_IS_PRIVILEGED_FLAG         ( 1UL << 1UL )
/* RP2350 fork: set from entry to exit of an application system call (portFIRST_APP_SYSTEM_CALL and
 * up), clear during a kernel one. What xPortIsAuthorizedToAccessBufferFromWrapper() and, with the
 * access control list on, xPortIsAuthorizedToAccessKernelObject() decide by. */
    #define portTASK_IN_APP_SYSTEM_CALL_FLAG    ( 1UL << 2UL )
/* RP2350 fork: the current system call was entered with an extended (FPU) exception frame. Recorded
 * by vSystemCallEnter(), so that ulSystemCallExit() copies back the frame the call was entered with
 * rather than the one the exit SVC stacked -- see there. */
    #define portSYSTEM_CALL_EXTENDED_FRAME_FLAG    ( 1UL << 3UL )
/* RP2350 fork: the task waits at a point that handles an aborted wait, between
 * xPortTaskEnterAbortableWait() and vPortTaskLeaveAbortableWait(). Only then does a deleter end its
 * wait with xTaskAbortDelay(); see MPU_xPortTaskDeleteSettled() in mpu_wrappers_v2_smp.c. Written by
 * the task alone, in thread mode -- the deleter only reads it. */
    #define portTASK_WAIT_ABORTABLE_FLAG           ( 1UL << 4UL )

/* RP2350 fork: values of xMPU_SETTINGS.ulDeletePending. PENDING: a deleter has asked for the task
 * while it was inside an application system call; vSystemCallEnter() parks it instead of entering
 * the next one, ulSystemCallExit() parks it instead of returning from the current one, and the parked
 * task deletes itself. CLAIMED: one caller has taken the task's kernel object pool slot and deletes
 * it; nobody else may. See MPU_xPortTaskDeleteSettled() in mpu_wrappers_v2_smp.c. */
    #define portTASK_DELETE_PENDING             ( 1UL )
    #define portTASK_DELETE_CLAIMED             ( 2UL )

/* RP2350 fork: what MPU_xPortTaskDeleteSettled() returns, beside pdPASS and pdFAIL, for a task that
 * is still inside its application system call and deletes itself when that call ends. */
    #define portTASK_DELETE_DEFERRED            ( 2 )

/* Size of an Access Control List (ACL) entry in bits. */
    #define portACL_ENTRY_SIZE_BITS             ( 32U )

/* The RP2350 fork additionally preserves the DCP (double coprocessor) accumulator across a context
 * switch -- PXMD/PYMD/REFD, six words, stored between the task's r4-r11 and the hardware-saved
 * frame. The sibling non-MPU port keeps them on the task stack and widens the kernel's stack check
 * by them (portSTACK_LIMIT_PADDING); here the context lives in the TCB, so the room is added to
 * MAX_CONTEXT_SIZE instead. There is no portSTACK_LIMIT_PADDING in this port: the task stack holds
 * no DCP words, and stack_macros.h compiles the check out for every MPU port anyway -- PSPLIM and the
 * stack region are what catch an overflow here. */
    #if portUSE_DCP_SAVE_RESTORE
        #define portDCP_CONTEXT_SIZE    6
    #else
        #define portDCP_CONTEXT_SIZE    0
    #endif

    #if ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) && defined( configPICO_ADDRESS_WAIT_NOTIFY_INDEX )

/* A count of address waiters, kept by the port: incremented by the prepare that names it, decremented
 * wherever the port takes that waiter off its list again -- at the end of the block, at the task's
 * next prepare, and when the task is deleted. ulCount is the authority and has to lie in memory only
 * privileged code can write; after every change the port copies it to *pulMirror (unless NULL), for
 * readers that may not read the authority. What a counter stands for -- one address, a group of
 * them -- is the caller's choice; the port only counts. Never decremented below 0. */
        typedef struct PortAddressWaitCounter
        {
            uint32_t ulCount;
            volatile uint32_t * pulMirror;
        } PortAddressWaitCounter_t;

    #endif

    typedef struct MPU_SETTINGS
    {
        uint32_t ulMAIR0;                                              /**< MAIR0 for the task containing attributes for all the 4 per task regions. */
        MPURegionSettings_t xRegionsSettings[ portTOTAL_NUM_REGIONS ]; /**< Settings for the per task regions. */

/* RP2350 fork: which encoding of the regions above this is. vPortStoreTaskMPUSettings() gives every
 * store a new number from one counter that only counts up, both at creation and when
 * vTaskAllocateMPURegions() changes the regions later; a restore path programs the MPU only when the
 * number differs from the one it last programmed on that core (ulPortProgrammedRegionGeneration[] in
 * port.c). A number rather than a TCB comparison, because a TCB address comes back for the next task
 * and a task's own address does not change when its regions do. Read by PendSV_Handler() at the
 * offset portMPU_SETTINGS_REGION_GENERATION_OFFSET. */
        uint32_t ulRegionGeneration;
        uint32_t ulContext[ MAX_CONTEXT_SIZE + portDCP_CONTEXT_SIZE ];
        uint32_t ulTaskFlags;

/* Task lineage, for a privileged caller that has to answer "did this task create that one" without
 * reading the answer out of memory the asking task can write. Two serials rather than two task
 * handles, and that is the whole point: a handle is reused once its task is gone, so a child that
 * outlives its parent would eventually name an unrelated task as its creator -- and the ownership
 * test built on it would hand that task the right to delete the child. Serials come from a counter
 * that only ever counts up, so a dead creator's number is never issued again and the test simply
 * stops matching. Both are set once, in vPortStoreTaskMPUSettings()'s creation call, and no API
 * writes them afterwards.
 *
 * That leaves where they live, which is not this port's to guarantee: xMPU_SETTINGS sits in the TCB,
 * and a TCB is privileged memory only if the integration puts it there. A statically created task's
 * TCB is wherever the application declared it, and a dynamically created one is whatever
 * pvPortMalloc() returned -- from an ordinary heap that is memory every unprivileged task may write,
 * and the ownership test built on these two words is then worth nothing.
 *
 * Zero means "none": the parent of a task created before the scheduler ran. */
        uint32_t ulTaskSerial;
        uint32_t ulParentSerial;

        #if ( configUSE_MPU_WRAPPERS_V1 == 0 )
            xSYSTEM_CALL_STACK_INFO xSystemCallStackInfo;
            #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )
                uint32_t ulAccessControlList[ ( configPROTECTED_KERNEL_OBJECT_POOL_SIZE + portACL_ENTRY_SIZE_BITS - 1U ) / portACL_ENTRY_SIZE_BITS ];

/* Every task's settings on one list, linked in vPortStoreTaskMPUSettings()'s creation call and
 * unlinked from portCLEAN_UP_TCB(). What vPortRevokeAccessToKernelObjectFromAllTasks() walks when a
 * kernel object pool slot is freed: the kernel object pool cannot serve, because a task enters it only
 * once its create call has returned, and it inherits its creator's list before that. */
                struct MPU_SETTINGS * pxNextTaskSettings;

                #ifdef configPICO_ADDRESS_WAIT_NOTIFY_INDEX

/* The address this task waits on in vPortAddressWaitPrepare() / xPortAddressWaitBlock(), NULL when
 * it waits on none. Written only by the task itself, read by uxPortAddressWake()'s walk -- both
 * inside a critical section. Only ever compared, never dereferenced. */
                    const void * pvAddressWait;

/* The next task with an address recorded: the tasks whose pvAddressWait is not NULL form a list of
 * their own, which is all uxPortAddressWake() walks. Linked by the prepare that sets the address,
 * unlinked by the block that clears it and by portCLEAN_UP_TCB(). */
                    struct MPU_SETTINGS * pxNextAddressWaiter;

/* The counter the prepare named, NULL for none; counted down where the task leaves the list. */
                    PortAddressWaitCounter_t * pxAddressWaitCounter;
                #endif
            #endif

/* 0, portTASK_DELETE_PENDING or portTASK_DELETE_CLAIMED. A word of its own rather than a bit in
 * ulTaskFlags, which the task itself rewrites on every system call: the deleter runs on the other
 * core, and a read-modify-write of a shared word would lose one side's update. */
            uint32_t ulDeletePending;

/* How deep the task is in vPortTaskEnterNoDeleteSection() brackets, 0 outside them. Written by the
 * task alone, in thread mode; a deleter on the other core only reads it -- see prvPortTaskTryClaim()
 * in mpu_wrappers_v2_smp.c. */
            uint32_t ulNoDeleteDepth;

/* The task's external handle -- its kernel object pool index plus one -- once a lookup has found it,
 * 0 until then. A cache, filled by the first lookup that scans the pool for this task and checked
 * against the pool on every later one, so a stale or forged value is never taken on trust. It never
 * goes stale in practice: a task keeps its slot until it is deleted, and a TCB is zeroed when it is
 * created, so a task that inherits a dead one's address starts at 0. See prvPortTaskExternalIndex() in
 * mpu_wrappers_v2_smp.c and xPortGetCurrentTaskExternalHandle(). */
            uint32_t ulExternalHandle;

/* The system call stack, in words, of the unprivileged tasks this task creates; 0 means
 * configSYSTEM_CALL_STACK_SIZE. Read by pxPortInitialiseStack() in the creating task's context, written
 * only by ulPortSetChildSystemCallStackWords() for the task that calls it. A task creates one child at
 * a time, so a value set around a create is the one that create reads. Not inherited: a new task
 * starts at 0. */
            uint32_t ulChildSystemCallStackWords;

/* The highest priority this task may give the tasks it creates on its own behalf, 0 meaning its own
 * priority. The port only carries the number: what it allows is the consumer's policy, enforced where
 * the consumer creates a task for an unprivileged caller. Set once, in vPortStoreTaskMPUSettings()'s
 * creation call, from the creator's ulChildPriorityCeiling, and written by nothing afterwards -- so
 * neither the task nor anything it runs can raise it. */
            uint32_t ulPriorityCeiling;

/* The ulPriorityCeiling of the tasks this task creates, 0 for none. Same rules as
 * ulChildSystemCallStackWords: written only by ulPortSetChildPriorityCeiling() for the task that calls
 * it, read in the creating task's context, not inherited. */
            uint32_t ulChildPriorityCeiling;
        #endif
    } xMPU_SETTINGS;

/* Where PendSV_Handler() finds xMPU_SETTINGS::ulRegionGeneration, counted from the start of the TCB:
 * xMPUSettings is the TCB's second member, behind pxTopOfStack -- the same assumption every restore
 * path makes when it reads MAIR0 at TCB + 4. */
    #define portMPU_SETTINGS_REGION_GENERATION_OFFSET    ( 4U + __builtin_offsetof( xMPU_SETTINGS, ulRegionGeneration ) )

/**
 * @brief Read back the calling task's configurable MPU regions in MemoryRegion_t form.
 *
 * The inverse of vPortStoreTaskMPUSettings(), which keeps no copy of the
 * table it was given. @p pxRegions must have room for portNUM_CONFIGURABLE_REGIONS entries; a
 * disabled region comes back with a zero length, which is what vPortStoreTaskMPUSettings() reads as
 * "no region". The stack region is not reported.
 *
 * Privileged callers only.
 */
    struct xMEMORY_REGION;
    void vPortGetCurrentTaskMPURegions( struct xMEMORY_REGION * pxRegions ) /* PRIVILEGED_FUNCTION */;

    #if ( configENABLE_UNPRIVILEGED_READ_ONLY_RAM == 1 )

/**
 * @brief Write the read-only RAM for the task this core is switching to (consumer-provided).
 *
 * Called by both restore paths on the core that switches, with the MPU off, after the incoming
 * task's regions are programmed and before the MPU is enabled again: at the first task on each core
 * and on every switch to a different task, not when the same task comes back. Handler mode,
 * interrupts enabled. May use r0-r3, r12 and lr freely and must preserve the rest (AAPCS); must
 * not touch the MPU and should be a handful of stores -- every interrupt taken meanwhile runs with
 * the MPU off.
 */
        void vApplicationUnprivilegedReadOnlyRamHook( void );

    #endif

    #if ( ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) && defined( configPICO_ADDRESS_WAIT_NOTIFY_INDEX ) )

/**
 * @brief Address wait, the sleeping half of a futex-style wait on an arbitrary address.
 *
 * A wait is three steps, and the middle one belongs to the caller: vPortAddressWaitPrepare(addr)
 * records the address in the calling task's settings (and counts the task in pxCounter, if not NULL --
 * see PortAddressWaitCounter_t), the caller then loads the value it waits on
 * and compares it with the one it last saw, and only if nothing changed does it call
 * xPortAddressWaitBlock(). A uxPortAddressWake(addr) after the prepare is never lost: it leaves a
 * notification on configPICO_ADDRESS_WAIT_NOTIFY_INDEX that ends the block at once. One before the
 * prepare happened before the caller's load, so the compare already sees the change.
 *
 * The address is only compared, never dereferenced, here or anywhere in the port. What it points to
 * and whether the caller may read it is the caller's business.
 *
 * A prepare not followed by a block -- the compare saw a change -- leaves the address recorded, and
 * the task counted, until the task's next prepare or block; xPortAddressWaitBlock( 0 ) ends both at
 * once. A wake then reaches a task that does not wait; that costs a
 * notification the next prepare discards, which is why there is no "wake one": it could pick exactly
 * such a task and leave the real waiter asleep.
 *
 * A wake walks only the tasks that have an address recorded, and when there are none it returns
 * without a critical section: a barrier, then one load of the list head. That is safe because each
 * side stores before it loads -- the waker its value before the wake, the waiter its list entry
 * (inside the prepare, followed by a barrier) before its own load of the value -- so a wake that
 * finds the list empty happened before the waiter's load, which sees the change. @p pvAddress must
 * not be NULL; NULL is what marks a task as waiting on nothing.
 *
 * Privileged callers only, task context; uxPortAddressWake() also from an ISR.
 *
 * @return xPortAddressWaitBlock(): pdTRUE if woken, pdFALSE on timeout. uxPortAddressWake(): the
 *         number of tasks notified.
 */
        void vPortAddressWaitPrepare( const void * pvAddress,
                                      PortAddressWaitCounter_t * pxCounter ) /* PRIVILEGED_FUNCTION */;
        BaseType_t xPortAddressWaitBlock( TickType_t xTicksToWait ) /* PRIVILEGED_FUNCTION */;
        UBaseType_t uxPortAddressWake( const void * pvAddress ) /* PRIVILEGED_FUNCTION */;

    #endif

    #if ( configUSE_MPU_WRAPPERS_V1 == 0 )

        struct tskTaskControlBlock;

/**
 * @brief xTaskGetCurrentTaskHandle() for an unprivileged caller, without the SVC where possible.
 *
 * The unprivileged branch of MPU_xTaskGetCurrentTaskHandle() branches here instead of raising the
 * system call. The weak default in mpu_wrappers_v2_asm.c branches on to
 * MPU_xTaskGetCurrentTaskHandleSystemCall(), i.e. it is the system call. A consumer that keeps the
 * task's handle somewhere an unprivileged task may read and no task may write -- the read-only RAM
 * that vApplicationUnprivilegedReadOnlyRamHook() writes, say -- overrides it and answers from there;
 * whenever it cannot tell the answer, it calls MPU_xTaskGetCurrentTaskHandleSystemCall() and
 * returns what that returns.
 *
 * Entered with CONTROL.nPRIV set, which includes a handler that interrupted an unprivileged task;
 * an override has to tell that case apart itself. A plain function as far as its caller is
 * concerned: AAPCS, result in r0. An override is reached only from assembly, so under LTO it needs
 * `used` and `externally_visible`.
 */
        struct tskTaskControlBlock * xApplicationUnprivilegedGetCurrentTaskHandle( void );

/**
 * @brief The system call behind xTaskGetCurrentTaskHandle(), as a function of its own.
 *
 * Lies in the system call section and does nothing but raise the SVC, so it may be called from
 * unprivileged code anywhere. For an override of xApplicationUnprivilegedGetCurrentTaskHandle().
 */
        struct tskTaskControlBlock * MPU_xTaskGetCurrentTaskHandleSystemCall( void ) /* __attribute__( ( naked ) ) FREERTOS_SYSTEM_CALL */;

/**
 * @brief The running task's external handle, if a lookup has found it already; NULL otherwise.
 *
 * Reads xMPU_SETTINGS::ulExternalHandle of the task on this core and nothing else -- no pool scan,
 * which makes it short enough for vApplicationUnprivilegedReadOnlyRamHook(). NULL until the task
 * has asked for its handle once through MPU_xTaskGetCurrentTaskHandle().
 *
 * Privileged callers only, with the task unable to move to the other core while it runs: handler
 * mode, or interrupts masked.
 */
        struct tskTaskControlBlock * xPortGetCurrentTaskExternalHandle( void ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief Set the system call stack size of the unprivileged tasks the calling task creates.
 *
 * Applies to every create that follows, until the next call -- so a creator that wants one size for
 * one child sets it, creates, and restores the value this returned. Before the scheduler runs there
 * is no calling task, and the value is the one creations from main() get.
 *
 * Taken as given, beyond 0 meaning configSYSTEM_CALL_STACK_SIZE: a privileged caller decides, and a
 * stack too small for the system calls its task makes ends in a PSPLIM fault inside one of them. A
 * request on an unprivileged task's behalf is bounded by whoever makes it. The allocation is made at
 * the create, from the privileged heap; when it fails the task has no system call stack, exactly as
 * with the default size.
 *
 * Privileged callers only.
 *
 * @param ulWords the size in words, 0 for configSYSTEM_CALL_STACK_SIZE.
 * @return the previous value.
 */
        uint32_t ulPortSetChildSystemCallStackWords( uint32_t ulWords ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief Set the priority ceiling of the tasks the calling task creates.
 *
 * Applies like ulPortSetChildSystemCallStackWords(): to every create that follows, until the next
 * call, and before the scheduler runs to the creations from main(). Taken as given -- the bound on a
 * request made for an unprivileged task is the consumer's to apply.
 *
 * Privileged callers only.
 *
 * @param ulCeiling the ceiling, 0 for none (the created task's own priority).
 * @return the previous value.
 */
        uint32_t ulPortSetChildPriorityCeiling( uint32_t ulCeiling ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief The calling task's priority ceiling, xMPU_SETTINGS::ulPriorityCeiling.
 *
 * Privileged callers only.
 *
 * @return the ceiling, 0 for none -- and 0 before the scheduler runs.
 */
        uint32_t ulPortGetPriorityCeiling( void ) /* PRIVILEGED_FUNCTION */;

/* For the task delete claim in mpu_wrappers_v2_smp.c only, inside its critical section: wakes an
 * address wait and a pico_sync wait of xTask (an internal handle), so that a task a deleter waits for
 * leaves its application system call without waiting out the timeout. Both waits allow a spurious
 * return, and both notifications are counted, so one given before the task blocks is not lost. */
        struct tskTaskControlBlock;
        void vPortTaskDeleteKick( struct tskTaskControlBlock * xTask ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief Whether a deleter has asked for the calling task (xMPU_SETTINGS::ulDeletePending non-zero).
 *
 * For a wait inside an application system call that should give up rather than keep the deleter
 * waiting: the call returns, and ulSystemCallExit() parks the task.
 *
 * Privileged callers only.
 */
        BaseType_t xPortTaskDeletePending( void ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief Bracket a wait that handles being aborted: between these two, a deleter ends the calling
 * task's blocked state with xTaskAbortDelay() instead of only waiting for it.
 *
 * Every kernel wait of the task in between may then return early -- a receive with nothing, a take
 * that failed, a delay cut short, portMAX_DELAY included. That is why the bracket is opt-in: code
 * that treats a portMAX_DELAY wait as one that can only succeed must never run inside it. The wait
 * that sees the early return asks xPortTaskDeletePending() and gives up.
 *
 * The enter publishes the flag before it reads ulDeletePending, the deleter publishes
 * ulDeletePending before it reads the flag, each with a full barrier: either the enter returns
 * pdFALSE, or the deleter sees the flag. A kick that lands before the task has blocked is lost, so
 * the deleter repeats it every tick while it waits.
 *
 * @return xPortTaskEnterAbortableWait(): pdFALSE when a delete is already pending -- the flag is not
 *         set then, and the caller gives up without waiting.
 *
 * Privileged callers only, task context, not nested.
 */
        BaseType_t xPortTaskEnterAbortableWait( void ) /* PRIVILEGED_FUNCTION */;
        void vPortTaskLeaveAbortableWait( void ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief Bracket privileged work that must not be cut off halfway: between these two, a deleter
 * that claims the calling task (MPU_xPortTaskDeleteSettled()) marks it instead of deleting it, as it
 * does for a task inside an application system call, and the task deletes itself where the outermost
 * bracket ends.
 *
 * For work that leaves something behind when the task dies in the middle of it -- an allocation not
 * handed on yet, a task created but not yet released to run. The bracket covers the whole of it,
 * release on the failure path included, so that the moment the task deletes itself is one at which
 * it holds nothing.
 *
 * The enter publishes the depth before it reads ulDeletePending, the claim publishes ulDeletePending
 * before it reads the depth, each with a full barrier: either the enter sees the mark, or the claim
 * sees the bracket. An outermost enter that finds a mark deletes the task on the spot, before any of
 * the work has begun. A task inside an application system call leaves both deletes to the system call
 * boundary, which parks it when the call ends.
 *
 * Only MPU_xPortTaskDeleteSettled() honours the bracket; MPU_vTaskDelete() on another task's handle
 * deletes at once, as upstream's does.
 *
 * Privileged callers only, task context, nests. Neither may be called with the scheduler suspended:
 * either may delete the calling task.
 */
        void vPortTaskEnterNoDeleteSection( void ) /* PRIVILEGED_FUNCTION */;
        void vPortTaskLeaveNoDeleteSection( void ) /* PRIVILEGED_FUNCTION */;

    #endif

    #if ( ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )

/**
 * @brief Clear one kernel object's bit in the access control list of every task.
 *
 * For the moment its kernel object pool slot is freed: the slot is handed out again at once, and a
 * bit left standing would grant the next object in it. Covers tasks still inside their create call,
 * which the pool does not list yet. The caller holds a critical section across this and the free, so
 * that no grant and no inheriting create lands in between -- vPortGrantAccessToKernelObject() and
 * vPortStoreTaskMPUSettings() take one too.
 *
 * Privileged callers only.
 */
        void vPortRevokeAccessToKernelObjectFromAllTasks( int32_t lInternalIndexOfKernelObject ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief The number of tasks whose recorded creator has serial @p ulParentSerial.
 *
 * Counts every task from its creation call until its control block is freed, deleted tasks the idle
 * task has not cleaned up yet included. One walk of the task list in a critical section, so it is
 * meant for a create path, not for a loop.
 *
 * Privileged callers only.
 */
        UBaseType_t uxPortCountChildren( uint32_t ulParentSerial ) /* PRIVILEGED_FUNCTION */;

/**
 * @brief Record @p ulToSerial as the creator of every task whose creator has serial @p ulFromSerial.
 *
 * For deleting a whole lineage without remembering it: before a task of the lineage is gone for good,
 * its children are handed to the lineage's root, which is the one serial the deleter keeps. Rewrites
 * nothing else; @p ulFromSerial 0 is ignored, since every kernel task has no creator.
 *
 * Privileged callers only. One walk of the task list in a critical section.
 */
        void vPortReparentChildren( uint32_t ulFromSerial,
                                    uint32_t ulToSerial ) /* PRIVILEGED_FUNCTION */;

    #endif

#endif /* configENABLE_MPU == 1 */
/*-----------------------------------------------------------*/

/**
 * @brief Validate priority of ISRs that are allowed to call FreeRTOS
 * system calls.
 */
#ifdef configASSERT
    #if ( portHAS_ARMV8M_MAIN_EXTENSION == 1 )
        void vPortValidateInterruptPriority( void );
        #define portASSERT_IF_INTERRUPT_PRIORITY_INVALID()    vPortValidateInterruptPriority()
    #endif
#endif

/**
 * @brief SVC numbers.
 *
 * 128 upwards, nothing about these six numbers matters except that they lie above the application 
 * system call window below . See portNUM_APP_SYSTEM_CALLS.
 */
#define portSVC_ALLOCATE_SECURE_CONTEXT    128
#define portSVC_FREE_SECURE_CONTEXT        129
#define portSVC_START_SCHEDULER            130
#define portSVC_RAISE_PRIVILEGE            131
#define portSVC_SYSTEM_CALL_EXIT           132
#define portSVC_YIELD                      133
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/**
 * @brief A refused SVC, RP2350 fork.
 *
 * An SVC the port refuses does not return behind the svc instruction: whatever follows it there is
 * the next naked wrapper or code that assumes the call happened. The handler points the stacked frame
 * at vPortRejectedSystemCall() instead -- r0 the SVC number, r1 one of the reasons below, xPSR plain
 * Thumb state -- and that stub is a single "udf #portREJECTED_SYSTEM_CALL_UDF". The task therefore
 * takes a usage fault at a known address, and the consumer's fault handler decides what follows,
 * exactly as for any other fault of the task. The stub lies in the system call section, so an
 * unprivileged task can execute it. A refused SVC taken in handler mode returns there too and
 * faults in handler mode.
 *
 * What is refused, and which reason it carries: vSystemCallEnter() refuses a call from handler mode
 * or the main stack (HANDLER_MODE), from outside the system call section (ORIGIN), inside another
 * system call (NESTED), with no implementation behind the number (NO_IMPLEMENTATION) or without a
 * system call stack (NO_STACK); ulSystemCallExit() an exit SVC not raised from privileged code
 * (ORIGIN) or outside a system call (NOT_IN_SYSTEM_CALL). vPortSVCHandler_C() refuses
 * portSVC_START_SCHEDULER not raised from privileged code (ORIGIN) and an unknown number
 * (UNKNOWN_NUMBER) -- both only from an unprivileged thread; for privileged code it keeps ignoring
 * the first and hands the second to vApplicationInvalidSVCHook().
 */
    #define portREJECTED_SYSTEM_CALL_UDF                     ( 0x5c )
    #define portSYSTEM_CALL_REJECTED_NO_IMPLEMENTATION       ( 1UL )
    #define portSYSTEM_CALL_REJECTED_NO_STACK                ( 2UL )
    #define portSYSTEM_CALL_REJECTED_NESTED                  ( 3UL )
    #define portSYSTEM_CALL_REJECTED_ORIGIN                  ( 4UL )
    #define portSYSTEM_CALL_REJECTED_HANDLER_MODE            ( 5UL )
    #define portSYSTEM_CALL_REJECTED_UNKNOWN_NUMBER          ( 6UL )
    #define portSYSTEM_CALL_REJECTED_NOT_IN_SYSTEM_CALL      ( 7UL )

    void vPortRejectedSystemCall( void ) /* __attribute__( ( naked ) ) FREERTOS_SYSTEM_CALL */;

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

/**
 * @brief Application-defined system calls.
 *
 * The kernel's own system calls occupy SVC numbers 0 to NUM_SYSTEM_CALLS - 1 and the port's own
 * occupy 128 upwards, which leaves a free window in between. This port lends that window to the
 * application so that it can put a privilege boundary in front of code the kernel knows nothing
 * about.
 *
 * The port supplies only the mechanism: it dispatches numbers portFIRST_APP_SYSTEM_CALL and up
 * through uxAppSystemCallImplementations[] (see port.c), exactly as it dispatches the kernel's own
 * through uxSystemCallImplementations[]. What each index means is the application's business; the
 * weak default table in port.c is all zeros, and vSystemCallEnter() rejects a zero entry, so a
 * build that defines no table of its own simply has no application system calls.
 */
#ifndef portNUM_APP_SYSTEM_CALLS
    #define portNUM_APP_SYSTEM_CALLS       12
#endif
#define portFIRST_APP_SYSTEM_CALL          ( NUM_SYSTEM_CALLS )
#define portLAST_APP_SYSTEM_CALL           ( portFIRST_APP_SYSTEM_CALL + portNUM_APP_SYSTEM_CALLS - 1 )
/*-----------------------------------------------------------*/

/**
 * @brief Scheduler utilities.
 */
#if ( configENABLE_MPU == 1 )
    #define portYIELD()               __asm volatile ( "svc %0" ::"i" ( portSVC_YIELD ) : "memory" )
    #define portYIELD_WITHIN_API()    vPortYield()
#else
    #define portYIELD()               vPortYield()
    #define portYIELD_WITHIN_API()    vPortYield()
#endif

#define portNVIC_INT_CTRL_REG     ( *( ( volatile uint32_t * ) 0xe000ed04 ) )
#define portNVIC_PENDSVSET_BIT    ( 1UL << 28UL )
#define portEND_SWITCHING_ISR( xSwitchRequired )            \
    do                                                      \
    {                                                       \
        if( xSwitchRequired )                               \
        {                                                   \
            traceISR_EXIT_TO_SCHEDULER();                   \
            portNVIC_INT_CTRL_REG = portNVIC_PENDSVSET_BIT; \
        }                                                   \
        else                                                \
        {                                                   \
            traceISR_EXIT();                                \
        }                                                   \
    } while( 0 )
#define portYIELD_FROM_ISR( x )    portEND_SWITCHING_ISR( x )
/*-----------------------------------------------------------*/

/**
 * @brief Critical section management.
 */
#define portSET_INTERRUPT_MASK_FROM_ISR()         ulSetInterruptMask()
#define portCLEAR_INTERRUPT_MASK_FROM_ISR( x )    vClearInterruptMask( x )
#define portENTER_CRITICAL()                      vPortEnterCritical()
#define portEXIT_CRITICAL()                       vPortExitCritical()
/*-----------------------------------------------------------*/

/**
 * @brief Tickless idle/low power functionality.
 */
#ifndef portSUPPRESS_TICKS_AND_SLEEP
    extern void vPortSuppressTicksAndSleep( TickType_t xExpectedIdleTime );
    #define portSUPPRESS_TICKS_AND_SLEEP( xExpectedIdleTime )    vPortSuppressTicksAndSleep( xExpectedIdleTime )
#endif
/*-----------------------------------------------------------*/

/**
 * @brief Task function macros as described on the FreeRTOS.org WEB site.
 */
#define portTASK_FUNCTION_PROTO( vFunction, pvParameters )    void vFunction( void * pvParameters )
#define portTASK_FUNCTION( vFunction, pvParameters )          void vFunction( void * pvParameters )
/*-----------------------------------------------------------*/

#if ( configENABLE_TRUSTZONE == 1 )

/**
 * @brief Allocate a secure context for the task.
 *
 * Tasks are not created with a secure context. Any task that is going to call
 * secure functions must call portALLOCATE_SECURE_CONTEXT() to allocate itself a
 * secure context before it calls any secure function.
 *
 * @param[in] ulSecureStackSize The size of the secure stack to be allocated.
 */
    #define portALLOCATE_SECURE_CONTEXT( ulSecureStackSize )    vPortAllocateSecureContext( ulSecureStackSize )

/**
 * @brief Called when a task is deleted to delete the task's secure context,
 * if it has one.
 *
 * @param[in] pxTCB The TCB of the task being deleted.
 */
    #define portCLEAN_UP_TCB( pxTCB )                           vPortFreeSecureContext( ( uint32_t * ) pxTCB )
#endif /* configENABLE_TRUSTZONE */
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

/**
 * @brief Checks whether or not the processor is privileged.
 *
 * @return 1 if the processor is already privileged, 0 otherwise.
 */
    #define portIS_PRIVILEGED()      xIsPrivileged()

/**
 * @brief Raise an SVC request to raise privilege.
 *
 * The SVC handler checks that the SVC was raised from a system call and only
 * then it raises the privilege. If this is called from any other place,
 * the privilege is not raised.
 */
    #define portRAISE_PRIVILEGE()    __asm volatile ( "svc %0 \n" ::"i" ( portSVC_RAISE_PRIVILEGE ) : "memory" );

/**
 * @brief Lowers the privilege level by setting the bit 0 of the CONTROL
 * register.
 */
    #define portRESET_PRIVILEGE()    vResetPrivilege()
#else
    #define portIS_PRIVILEGED()
    #define portRAISE_PRIVILEGE()
    #define portRESET_PRIVILEGE()
#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

    extern BaseType_t xPortIsTaskPrivileged( void );

/**
 * @brief Checks whether or not the calling task is privileged.
 *
 * @return pdTRUE if the calling task is privileged, pdFALSE otherwise.
 */
    #define portIS_TASK_PRIVILEGED()    xPortIsTaskPrivileged()

#endif /* configENABLE_MPU == 1 */
/*-----------------------------------------------------------*/

/**
 * @brief Barriers.
 */
#define portMEMORY_BARRIER()    __asm volatile ( "" ::: "memory" )
/*-----------------------------------------------------------*/

/* Select correct value of configUSE_PORT_OPTIMISED_TASK_SELECTION
 * based on whether or not Mainline extension is implemented. */
#ifndef configUSE_PORT_OPTIMISED_TASK_SELECTION
    #if ( portHAS_ARMV8M_MAIN_EXTENSION == 1 && !( configNUMBER_OF_CORES > 1 ))
        #define configUSE_PORT_OPTIMISED_TASK_SELECTION    1
    #else
        #define configUSE_PORT_OPTIMISED_TASK_SELECTION    0
    #endif
#endif /* #ifndef configUSE_PORT_OPTIMISED_TASK_SELECTION */

/**
 * @brief Port-optimised task selection.
 */
#if ( configUSE_PORT_OPTIMISED_TASK_SELECTION == 1 )

/**
 * @brief Count the number of leading zeros in a 32-bit value.
 */
    static portFORCE_INLINE uint32_t ulPortCountLeadingZeros( uint32_t ulBitmap )
    {
        uint32_t ulReturn;

        __asm volatile ( "clz %0, %1" : "=r" ( ulReturn ) : "r" ( ulBitmap ) : "memory" );

        return ulReturn;
    }

/* Check the configuration. */
    #if ( configMAX_PRIORITIES > 32 )
        #error configUSE_PORT_OPTIMISED_TASK_SELECTION can only be set to 1 when configMAX_PRIORITIES is less than or equal to 32.  It is very rare that a system requires more than 10 to 15 different priorities as tasks that share a priority will time slice.
    #endif

    #if ( portHAS_ARMV8M_MAIN_EXTENSION == 0 )
        #error ARMv8-M baseline implementations (such as Cortex-M23) do not support port-optimised task selection.  Please set configUSE_PORT_OPTIMISED_TASK_SELECTION to 0 or leave it undefined.
    #endif

/**
 * @brief Store/clear the ready priorities in a bit map.
 */
    #define portRECORD_READY_PRIORITY( uxPriority, uxReadyPriorities )      ( uxReadyPriorities ) |= ( 1UL << ( uxPriority ) )
    #define portRESET_READY_PRIORITY( uxPriority, uxReadyPriorities )       ( uxReadyPriorities ) &= ~( 1UL << ( uxPriority ) )

/**
 * @brief Get the priority of the highest-priority task that is ready to execute.
 */
    #define portGET_HIGHEST_PRIORITY( uxTopPriority, uxReadyPriorities )    uxTopPriority = ( 31UL - ulPortCountLeadingZeros( ( uxReadyPriorities ) ) )

#endif /* configUSE_PORT_OPTIMISED_TASK_SELECTION */
/*-----------------------------------------------------------*/

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* PORTMACROCOMMON_H */
