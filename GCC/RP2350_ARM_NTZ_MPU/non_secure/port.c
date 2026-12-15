/* clang-format off */
/*
 * FreeRTOS Kernel V11.3.0
 * Copyright (C) 2021 Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * Copyright (c) 2024 Raspberry Pi (Trading) Ltd.
 * Copyright 2025 Arm Limited and/or its affiliates
 * <open-source-office@arm.com>
 *
 * SPDX-License-Identifier: MIT AND BSD-3-Clause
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

/* Defining MPU_WRAPPERS_INCLUDED_FROM_API_FILE prevents task.h from redefining
 * all the API functions to use the MPU wrappers. That should only be done when
 * task.h is included from an application file. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE

/* Standard includes. */
#include <string.h>

/* Scheduler includes. */
#include "FreeRTOS.h"
#include "task.h"
#include "rp2040_config.h"
#include "hardware/clocks.h"
#include "hardware/exception.h"
#if ( configENABLE_MPU == 1 )
    #include "hardware/structs/accessctrl.h"
#endif

/* MPU includes. */
#include "mpu_wrappers.h"
#include "mpu_syscall_numbers.h"

/* Hot path in SRAM: portHOT_FUNCTION() / portPRIVILEGED_HOT_FUNCTION(). */
#include "port_hot_path.h"

/* Portasm includes. */
#include "portasm.h"

#if ( configENABLE_TRUSTZONE == 1 )
    /* Secure components includes. */
    #include "secure_context.h"
    #include "secure_init.h"
#endif /* configENABLE_TRUSTZONE */

/*
 * LIB_PICO_MULTICORE == 1, if we are linked with pico_multicore (note that
 * the non SMP FreeRTOS_Kernel is not linked with pico_multicore itself). We
 * use this flag to determine if we need multi-core functionality.
 */
#if ( LIB_PICO_MULTICORE == 1 )
#include "pico/multicore.h"
#endif /* LIB_PICO_MULTICORE */

#undef MPU_WRAPPERS_INCLUDED_FROM_API_FILE

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )
    /* RP2350 fork: the application system call window lies between the kernel's numbers and the
     * port's own, which start at portSVC_ALLOCATE_SECURE_CONTEXT. One number more and the
     * application's last call would be dispatched as a port SVC instead (portmacrocommon.h). */
    #if ( ( NUM_SYSTEM_CALLS + portNUM_APP_SYSTEM_CALLS ) > portSVC_ALLOCATE_SECURE_CONTEXT )
        #error NUM_SYSTEM_CALLS + portNUM_APP_SYSTEM_CALLS exceeds the SVC window below portSVC_ALLOCATE_SECURE_CONTEXT.
    #endif
#endif

/**
 * The FreeRTOS Cortex M33 port can be configured to run on the Secure Side only
 * i.e. the processor boots as secure and never jumps to the non-secure side.
 * The Trust Zone support in the port must be disabled in order to run FreeRTOS
 * on the secure side. The following are the valid configuration seetings:
 *
 * 1. Run FreeRTOS on the Secure Side:
 *    configRUN_FREERTOS_SECURE_ONLY = 1 and configENABLE_TRUSTZONE = 0
 *
 * 2. Run FreeRTOS on the Non-Secure Side with Secure Side function call support:
 *    configRUN_FREERTOS_SECURE_ONLY = 0 and configENABLE_TRUSTZONE = 1
 *
 * 3. Run FreeRTOS on the Non-Secure Side only i.e. no Secure Side function call support:
 *    configRUN_FREERTOS_SECURE_ONLY = 0 and configENABLE_TRUSTZONE = 0
 */
#if ( ( configRUN_FREERTOS_SECURE_ONLY == 1 ) && ( configENABLE_TRUSTZONE == 1 ) )
    #error TrustZone needs to be disabled in order to run FreeRTOS on the Secure Side.
#endif

/**
 * Cortex-M23 does not have non-secure PSPLIM. We should use PSPLIM on Cortex-M23
 * only when FreeRTOS runs on secure side.
 */
#if ( ( portHAS_ARMV8M_MAIN_EXTENSION == 0 ) && ( configRUN_FREERTOS_SECURE_ONLY == 0 ) )
    #define portUSE_PSPLIM_REGISTER    0
#else
    #define portUSE_PSPLIM_REGISTER    1
#endif
/*-----------------------------------------------------------*/

/**
 * @brief Prototype of all Interrupt Service Routines (ISRs).
 */
typedef void ( * portISR_t )( void );
/*-----------------------------------------------------------*/

/**
 * @brief Constants required to manipulate the NVIC.
 */
#define portNVIC_SYSTICK_CTRL_REG             ( *( ( volatile uint32_t * ) 0xe000e010 ) )
#define portNVIC_SYSTICK_LOAD_REG             ( *( ( volatile uint32_t * ) 0xe000e014 ) )
#define portNVIC_SYSTICK_CURRENT_VALUE_REG    ( *( ( volatile uint32_t * ) 0xe000e018 ) )
#define portNVIC_SHPR3_REG                    ( *( ( volatile uint32_t * ) 0xe000ed20 ) )
#define portNVIC_SYSTICK_ENABLE_BIT           ( 1UL << 0UL )
#define portNVIC_SYSTICK_INT_BIT              ( 1UL << 1UL )
#define portNVIC_SYSTICK_CLK_BIT              ( 1UL << 2UL )
#define portNVIC_SYSTICK_COUNT_FLAG_BIT       ( 1UL << 16UL )
#define portNVIC_PEND_SYSTICK_CLEAR_BIT       ( 1UL << 25UL )
#define portNVIC_PEND_SYSTICK_SET_BIT         ( 1UL << 26UL )
#define portMIN_INTERRUPT_PRIORITY            ( 255UL )
#define portNVIC_PENDSV_PRI                   ( portMIN_INTERRUPT_PRIORITY << 16UL )
#define portNVIC_SYSTICK_PRI                  ( portMIN_INTERRUPT_PRIORITY << 24UL )
/*-----------------------------------------------------------*/

/**
 * @brief Constants required to manipulate the SCB.
 */
#define portSCB_VTOR_REG                      ( *( ( portISR_t ** ) 0xe000ed08 ) )
#define portSCB_SYS_HANDLER_CTRL_STATE_REG    ( *( ( volatile uint32_t * ) 0xe000ed24 ) )
#define portSCB_MEM_FAULT_ENABLE_BIT          ( 1UL << 16UL )
/*-----------------------------------------------------------*/

/**
 * @brief Constants used to check the installation of the FreeRTOS interrupt handlers.
 */
#define portVECTOR_INDEX_SVC       ( 11 )
#define portVECTOR_INDEX_PENDSV    ( 14 )
/*-----------------------------------------------------------*/

/**
 * @brief Constants required to check the validity of an interrupt priority.
 */
#define portNVIC_SHPR2_REG                 ( *( ( volatile uint32_t * ) 0xE000ED1C ) )
#define portFIRST_USER_INTERRUPT_NUMBER    ( 16 )
#define portNVIC_IP_REGISTERS_OFFSET_16    ( 0xE000E3F0 )
#define portAIRCR_REG                      ( *( ( volatile uint32_t * ) 0xE000ED0C ) )
#define portTOP_BIT_OF_BYTE                ( ( uint8_t ) 0x80 )
#define portMAX_PRIGROUP_BITS              ( ( uint8_t ) 7 )
#define portPRIORITY_GROUP_MASK            ( 0x07UL << 8UL )
#define portPRIGROUP_SHIFT                 ( 8UL )
/*-----------------------------------------------------------*/

/**
 * @brief Constants used during system call enter and exit.
 */
#define portPSR_STACK_PADDING_MASK              ( 1UL << 9UL )
#define portPSR_EXCEPTION_NUMBER_MASK           ( 0x1FFUL )
#define portEXC_RETURN_STACK_FRAME_TYPE_MASK    ( 1UL << 4UL )
#define portEXC_RETURN_PROCESS_STACK_MASK       ( 1UL << 2UL ) /* RP2350 fork: the frame is on PSP, i.e. thread mode on the process stack. */
/*-----------------------------------------------------------*/

/**
 * @brief Constants required to manipulate the FPU.
 */
#define portCPACR               ( ( volatile uint32_t * ) 0xe000ed88 )              /* Coprocessor Access Control Register. */
#define portCPACR_CP10_VALUE    ( 3UL )
#define portCPACR_CP11_VALUE    portCPACR_CP10_VALUE
#define portCPACR_CP10_POS      ( 20UL )
#define portCPACR_CP11_POS      ( 22UL )

#define portFPCCR               ( ( volatile uint32_t * ) 0xe000ef34 )              /* Floating Point Context Control Register. */
#define portFPCCR_ASPEN_POS     ( 31UL )
#define portFPCCR_ASPEN_MASK    ( 1UL << portFPCCR_ASPEN_POS )
#define portFPCCR_LSPEN_POS     ( 30UL )
#define portFPCCR_LSPEN_MASK    ( 1UL << portFPCCR_LSPEN_POS )
#define portFPCCR_LSPACT_MASK   ( 1UL << 0UL )
/*-----------------------------------------------------------*/

/**
 * @brief Offsets in the stack to the parameters when inside the SVC handler.
 */
#define portOFFSET_TO_LR     ( 5 )
#define portOFFSET_TO_PC     ( 6 )
#define portOFFSET_TO_PSR    ( 7 )
/*-----------------------------------------------------------*/

/**
 * @brief Constants required to manipulate the MPU.
 */
#define portMPU_TYPE_REG                            ( *( ( volatile uint32_t * ) 0xe000ed90 ) )
#define portMPU_CTRL_REG                            ( *( ( volatile uint32_t * ) 0xe000ed94 ) )
#define portMPU_RNR_REG                             ( *( ( volatile uint32_t * ) 0xe000ed98 ) )

#define portMPU_RBAR_REG                            ( *( ( volatile uint32_t * ) 0xe000ed9c ) )
#define portMPU_RLAR_REG                            ( *( ( volatile uint32_t * ) 0xe000eda0 ) )

#define portMPU_RBAR_A1_REG                         ( *( ( volatile uint32_t * ) 0xe000eda4 ) )
#define portMPU_RLAR_A1_REG                         ( *( ( volatile uint32_t * ) 0xe000eda8 ) )

#define portMPU_RBAR_A2_REG                         ( *( ( volatile uint32_t * ) 0xe000edac ) )
#define portMPU_RLAR_A2_REG                         ( *( ( volatile uint32_t * ) 0xe000edb0 ) )

#define portMPU_RBAR_A3_REG                         ( *( ( volatile uint32_t * ) 0xe000edb4 ) )
#define portMPU_RLAR_A3_REG                         ( *( ( volatile uint32_t * ) 0xe000edb8 ) )

#define portMPU_MAIR0_REG                           ( *( ( volatile uint32_t * ) 0xe000edc0 ) )
#define portMPU_MAIR1_REG                           ( *( ( volatile uint32_t * ) 0xe000edc4 ) )

#define portMPU_RBAR_ADDRESS_MASK                   ( 0xffffffe0 ) /* Must be 32-byte aligned. */
#define portMPU_RLAR_ADDRESS_MASK                   ( 0xffffffe0 ) /* Must be 32-byte aligned. */

#define portMPU_RBAR_ACCESS_PERMISSIONS_MASK        ( 3UL << 1UL )

#define portMPU_MAIR_ATTR0_POS                      ( 0UL )
#define portMPU_MAIR_ATTR0_MASK                     ( 0x000000ff )

#define portMPU_MAIR_ATTR1_POS                      ( 8UL )
#define portMPU_MAIR_ATTR1_MASK                     ( 0x0000ff00 )

#define portMPU_MAIR_ATTR2_POS                      ( 16UL )
#define portMPU_MAIR_ATTR2_MASK                     ( 0x00ff0000 )

#define portMPU_MAIR_ATTR3_POS                      ( 24UL )
#define portMPU_MAIR_ATTR3_MASK                     ( 0xff000000 )

#define portMPU_MAIR_ATTR4_POS                      ( 0UL )
#define portMPU_MAIR_ATTR4_MASK                     ( 0x000000ff )

#define portMPU_MAIR_ATTR5_POS                      ( 8UL )
#define portMPU_MAIR_ATTR5_MASK                     ( 0x0000ff00 )

#define portMPU_MAIR_ATTR6_POS                      ( 16UL )
#define portMPU_MAIR_ATTR6_MASK                     ( 0x00ff0000 )

#define portMPU_MAIR_ATTR7_POS                      ( 24UL )
#define portMPU_MAIR_ATTR7_MASK                     ( 0xff000000 )

#define portMPU_RLAR_ATTR_INDEX0                    ( 0UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX1                    ( 1UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX2                    ( 2UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX3                    ( 3UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX4                    ( 4UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX5                    ( 5UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX6                    ( 6UL << 1UL )
#define portMPU_RLAR_ATTR_INDEX7                    ( 7UL << 1UL )

#define portMPU_RLAR_REGION_ENABLE                  ( 1UL )

#if ( portARMV8M_MINOR_VERSION >= 1 )
    /* Enable Privileged eXecute Never MPU attribute for the selected memory
     * region. */
    #define portMPU_RLAR_PRIVILEGED_EXECUTE_NEVER   ( 1UL << 4UL )
#endif /* portARMV8M_MINOR_VERSION >= 1 */

/* Enable privileged access to unmapped region. */
#define portMPU_PRIV_BACKGROUND_ENABLE_BIT          ( 1UL << 2UL )

/* Enable MPU. */
#define portMPU_ENABLE_BIT                          ( 1UL << 0UL )

/* Expected value of the portMPU_TYPE register. */
#define portEXPECTED_MPU_TYPE_VALUE                 ( configTOTAL_MPU_REGIONS << 8UL )

/* Extract first address of the MPU region as encoded in the
 * RBAR (Region Base Address Register) value. */
#define portEXTRACT_FIRST_ADDRESS_FROM_RBAR( rbar ) \
    ( ( rbar ) & portMPU_RBAR_ADDRESS_MASK )

/* Extract last address of the MPU region as encoded in the
 * RLAR (Region Limit Address Register) value. */
#define portEXTRACT_LAST_ADDRESS_FROM_RLAR( rlar ) \
    ( ( ( rlar ) & portMPU_RLAR_ADDRESS_MASK ) | ~portMPU_RLAR_ADDRESS_MASK )

/* Does addr lies within [start, end] address range? */
#define portIS_ADDRESS_WITHIN_RANGE( addr, start, end ) \
    ( ( ( addr ) >= ( start ) ) && ( ( addr ) <= ( end ) ) )

/* Is the access request satisfied by the available permissions? */
#define portIS_AUTHORIZED( accessRequest, permissions ) \
    ( ( ( permissions ) & ( accessRequest ) ) == accessRequest )

/* Max value that fits in a uint32_t type. */
#define portUINT32_MAX    ( ~( ( uint32_t ) 0 ) )

/* Check if adding a and b will result in overflow. */
#define portADD_UINT32_WILL_OVERFLOW( a, b )    ( ( a ) > ( portUINT32_MAX - ( b ) ) )
/*-----------------------------------------------------------*/

/**
 * @brief The maximum 24-bit number.
 *
 * It is needed because the systick is a 24-bit counter.
 */
#define portMAX_24_BIT_NUMBER       ( 0xffffffUL )

/**
 * @brief A fiddle factor to estimate the number of SysTick counts that would
 * have occurred while the SysTick counter is stopped during tickless idle
 * calculations.
 */
#define portMISSED_COUNTS_FACTOR    ( 94UL )
/*-----------------------------------------------------------*/

/**
 * @brief Constants required to set up the initial stack.
 */
#define portINITIAL_XPSR    ( 0x01000000 )

#if ( configRUN_FREERTOS_SECURE_ONLY == 1 )

/**
 * @brief Initial EXC_RETURN value.
 *
 *     FF         FF         FF         FD
 * 1111 1111  1111 1111  1111 1111  1111 1101
 *
 * Bit[6] - 1 --> The exception was taken from the Secure state.
 * Bit[5] - 1 --> Do not skip stacking of additional state context.
 * Bit[4] - 1 --> The PE did not allocate space on the stack for FP context.
 * Bit[3] - 1 --> Return to the Thread mode.
 * Bit[2] - 1 --> Restore registers from the process stack.
 * Bit[1] - 0 --> Reserved, 0.
 * Bit[0] - 1 --> The exception was taken to the Secure state.
 */
    #define portINITIAL_EXC_RETURN    ( 0xfffffffd )
#else

/**
 * @brief Initial EXC_RETURN value.
 *
 *     FF         FF         FF         BC
 * 1111 1111  1111 1111  1111 1111  1011 1100
 *
 * Bit[6] - 0 --> The exception was taken from the Non-Secure state.
 * Bit[5] - 1 --> Do not skip stacking of additional state context.
 * Bit[4] - 1 --> The PE did not allocate space on the stack for FP context.
 * Bit[3] - 1 --> Return to the Thread mode.
 * Bit[2] - 1 --> Restore registers from the process stack.
 * Bit[1] - 0 --> Reserved, 0.
 * Bit[0] - 0 --> The exception was taken to the Non-Secure state.
 */
    #define portINITIAL_EXC_RETURN    ( 0xffffffbc )
#endif /* configRUN_FREERTOS_SECURE_ONLY */

/**
 * @brief CONTROL register privileged bit mask.
 *
 * Bit[0] in CONTROL register tells the privilege:
 *  Bit[0] = 0 ==> The task is privileged.
 *  Bit[0] = 1 ==> The task is not privileged.
 */
#define portCONTROL_PRIVILEGED_MASK         ( 1UL << 0UL )

/**
 * @brief Initial CONTROL register values.
 */
#define portINITIAL_CONTROL_UNPRIVILEGED    ( 0x3 )
#define portINITIAL_CONTROL_PRIVILEGED      ( 0x2 )

/**
 * @brief Let the user override the default SysTick clock rate.  If defined by the
 * user, this symbol must equal the SysTick clock rate when the CLK bit is 0 in the
 * configuration register.
 */
#ifndef configSYSTICK_CLOCK_HZ
    #define configSYSTICK_CLOCK_HZ             ( configCPU_CLOCK_HZ )
    /* Ensure the SysTick is clocked at the same frequency as the core. */
    #define portNVIC_SYSTICK_CLK_BIT_CONFIG    ( portNVIC_SYSTICK_CLK_BIT )
#else
    /* Select the option to clock SysTick not at the same frequency as the core. */
    #define portNVIC_SYSTICK_CLK_BIT_CONFIG    ( 0 )
#endif

/**
 * @brief Let the user override the pre-loading of the initial LR with the
 * address of prvTaskExitError() in case it messes up unwinding of the stack
 * in the debugger.
 */
#ifdef configTASK_RETURN_ADDRESS
    #define portTASK_RETURN_ADDRESS    configTASK_RETURN_ADDRESS
#else
    #define portTASK_RETURN_ADDRESS    prvTaskExitError
#endif

/**
 * @brief If portPRELOAD_REGISTERS then registers will be given an initial value
 * when a task is created. This helps in debugging at the cost of code size.
 */
#define portPRELOAD_REGISTERS    1

/**
 * @brief A task is created without a secure context, and must call
 * portALLOCATE_SECURE_CONTEXT() to give itself a secure context before it makes
 * any secure calls.
 */
#define portNO_SECURE_CONTEXT    0
/*-----------------------------------------------------------*/

#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 || configNUMBER_OF_CORES > 1 )
    #include "hardware/irq.h"
#endif /* ( configSUPPORT_PICO_SYNC_INTEROP == 1 || configNUMBER_OF_CORES > 1 ) */
#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )
    #include "pico/lock_core.h"

/**
 * @brief Wait lists for the SDK's pico_sync primitives, plus a direct task notification per waiter.
 *
 * A waiter links itself into a list *under the very spin lock the caller used to test its
 * condition* (a pointer store, no blocking), releases the lock, and only then waits. A task
 * notification is per-task state with a counter, so a notify that lands in between has already
 * incremented the task's notification value and the wait returns immediately. A wake-up bit shared
 * between waiters (an event group) cannot give that guarantee: a task cannot enqueue itself on it
 * while still holding the spin lock, and in the window between the two another waiter can consume
 * the bit and drop this waiter's notification for good.
 *
 * Node lifetime: the node lives on the blocking task's stack -- for a task inside an application system call, its
 * system call stack. A notifier copies the task handles out of the list
 * while still holding the spin lock (see prvPortSyncNotify()) and never touches a node afterwards. A
 * waiter that returns unlinks its node under the lock first. A waiter that never returns, because it
 * is deleted while it waits, has its node unlinked by vPortSyncCleanUpTask(), which
 * portCLEAN_UP_TCB() runs before the kernel frees the stack and the port the system call stack. A handle copied out before that unlink is still on its way to
 * the TCB, so the cleanup also waits until no notify is in flight (ulPortSyncNotifiesInFlight[]).
 *
 * A spin lock is *not* a primitive. sem_init()/mutex_init()/queue_init() draw their lock from
 * next_striped_spin_lock_num(), which hands out PICO_SPINLOCK_ID_STRIPED_FIRST..LAST — eight locks —
 * round-robin across the whole firmware, so unrelated primitives routinely share one and which ones
 * do is decided by construction order. Every list belongs to exactly one spin lock, because the lock
 * is what makes access to it atomic. Within a lock, configPICO_SYNC_WAIT_LISTS_PER_LOCK lists split
 * the waiters by a hash of the primitive's lock_core address (prvPortSyncListIndex()), and a notify
 * walks only the list its primitive hashes to. The SDK calls the notify with the spin lock taken by
 * spin_lock_blocking(), i.e. with interrupts disabled, so the walk is interrupt latency: it grows
 * with the waiters on primitives that share both the lock and the hash, not with every waiter on the
 * stripe.
 *
 * A list still holds foreign waiters where two primitives collide, and waking them would wake tasks
 * blocked on an entirely different primitive. Each of those re-checks its own condition, fails, and
 * sleeps again — and since the SDK's acquire paths are do/while loops, that costs a full extra
 * block/wake round each, charged to the notifier's core. Hence pxLockCore: waiters record the
 * primitive they are actually waiting on, and prvPortSyncNotify() skips the ones that do not match.
 * Safe because every SDK primitive pairs its wait and its notify on the same lock_core object
 * (&sem->core, &mtx->core, &q->core, &sleep_notifier) — filtering is stricter than the SDK's own
 * default (a global __sev()), never looser.
 */
    typedef struct PortSyncWaiter
    {
        struct PortSyncWaiter * pxNext;
        TaskHandle_t xTask;
        const struct lock_core * pxLockCore; /* the primitive waited on; see the note on striping above */
    } PortSyncWaiter_t;

/* configPICO_SYNC_WAIT_LISTS_PER_LOCK consecutive lists per spin lock, lock 0 first. */
    static PortSyncWaiter_t * pxPortSyncWaitLists[ NUM_SPIN_LOCKS * configPICO_SYNC_WAIT_LISTS_PER_LOCK ];

/* Notify passes in flight per lock: raised under the lock before a pass takes the first node off the
 * list, dropped once the pass has delivered its handles with the lock released. vPortSyncCleanUpTask()
 * waits for every one of them to drain before the kernel may free a TCB. Atomic, because the drop
 * happens without the lock. */
    static uint32_t ulPortSyncNotifiesInFlight[ NUM_SPIN_LOCKS ];

/* Task handles copied out per pass while the spin lock is held. More waiters than this on one lock
 * simply take another pass; the notify itself always happens with the lock released. */
    #define portPICO_SYNC_NOTIFY_BATCH    8

/* Defined below with the rest of the mechanism, but needed by prvDoorbellInterruptHandler(),
 * which sits above it in the file and calls it in the single-core build. */
    static void prvPortSyncNotify( spin_lock_t * pxSpinLock,
                                   uint32_t ulLockNum,
                                   const struct lock_core * pxLockCore,
                                   uint32_t ulSave ) portHOT_FUNCTION( prvPortSyncNotify );

    #if ( configNUMBER_OF_CORES == 1 )
        /* One bit per spin lock (NUM_SPIN_LOCKS <= 32), collected on a non-FreeRTOS core and handed
         * to the FreeRTOS core by the doorbell IRQ. Distinct per lock, unlike the event bits. */
        static uint32_t ulCrossCoreLockMask;
        static spin_lock_t * pxCrossCoreSpinLock; /* protects ulCrossCoreLockMask */
    #endif
#endif /* configSUPPORT_PICO_SYNC_INTEROP */

/**
 * @brief Used to catch tasks that attempt to return from their implementing
 * function.
 */
static void prvTaskExitError( void );

#if ( configENABLE_MPU == 1 )

/**
 * @brief Extract MPU region's access permissions from the Region Base Address
 * Register (RBAR) value.
 *
 * @param ulRBARValue RBAR value for the MPU region.
 *
 * @return uint32_t Access permissions.
 */
    static uint32_t prvGetRegionAccessPermissions( uint32_t ulRBARValue ) PRIVILEGED_FUNCTION;
#endif /* configENABLE_MPU */

#if ( configENABLE_MPU == 1 )

/**
 * @brief Setup the Memory Protection Unit (MPU).
 */
    static void prvSetupMPU( void ) PRIVILEGED_FUNCTION;
#endif /* configENABLE_MPU */

#if ( configENABLE_FPU == 1 )

/**
 * @brief Setup the Floating Point Unit (FPU).
 */
    static void prvSetupFPU( void ) PRIVILEGED_FUNCTION;
#endif /* configENABLE_FPU */

/**
 * @brief Setup the timer to generate the tick interrupts.
 *
 * The implementation in this file is weak to allow application writers to
 * change the timer used to generate the tick interrupt.
 */
void vPortSetupTimerInterrupt( void ) PRIVILEGED_FUNCTION;

/**
 * @brief Checks whether the current execution context is interrupt.
 *
 * @return pdTRUE if the current execution context is interrupt, pdFALSE
 * otherwise.
 */
BaseType_t xPortIsInsideInterrupt( void );

/**
 * @brief Yield the processor.
 */
void vPortYield( void ) PRIVILEGED_FUNCTION;

/**
 * @brief Enter critical section.
 */
void vPortEnterCritical( void ) PRIVILEGED_FUNCTION;

/**
 * @brief Exit from critical section.
 */
void vPortExitCritical( void ) PRIVILEGED_FUNCTION;

/**
 * @brief SysTick handler.
 */
void SysTick_Handler( void ) portPRIVILEGED_HOT_FUNCTION( SysTick_Handler );

/**
 * @brief C part of SVC handler.
 *
 * RP2350 fork: @p ulLR is the EXC_RETURN the SVC was taken with.
 */
portDONT_DISCARD void vPortSVCHandler_C( uint32_t * pulCallerStackAddress,
                                         uint32_t ulLR ) PRIVILEGED_FUNCTION;

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/**
 * @brief Sets up the system call stack so that upon returning from
 * SVC, the system call stack is used.
 *
 * @param pulTaskStack The current SP when the SVC was raised.
 * @param ulLR The value of Link Register (EXC_RETURN) in the SVC handler.
 * @param ucSystemCallNumber The system call number of the system call.
 * @param ulSystemCallLocation RP2350 fork: the stacked PC the assembly SVC handler read the number
 * through, so the location checked here is the one the number came from.
 */
    void vSystemCallEnter( uint32_t * pulTaskStack,
                           uint32_t ulLR,
                           uint8_t ucSystemCallNumber,
                           uint32_t ulSystemCallLocation ) PRIVILEGED_FUNCTION;

/**
 * @brief Where vSystemCallEnter() sends a task marked for deletion instead of into its next
 * application system call, and ulSystemCallExit() instead of back out of its current one. Deletes
 * the task; never returns.
 */
    static void prvPortParkTaskForDelete( void ) PRIVILEGED_FUNCTION;

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/**
 * @brief Raise SVC for exiting from a system call.
 */
    void vRequestSystemCallExit( void ) __attribute__( ( naked ) ) PRIVILEGED_FUNCTION;

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/**
 * @brief Sets up the task stack so that upon returning from
 * SVC, the task stack is used again.
 *
 * @param pulSystemCallStack The current SP when the SVC was raised.
 * @param ulLR The value of Link Register (EXC_RETURN) in the SVC handler.
 *
 * @return The EXC_RETURN the SVC handler returns with. RP2350 fork: ulLR, except for a call
 * entered without FP context whose implementation used the FPU -- see the function.
 */
    uint32_t ulSystemCallExit( uint32_t * pulSystemCallStack,
                               uint32_t ulLR ) PRIVILEGED_FUNCTION;

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

#if ( configENABLE_MPU == 1 )

/**
 * @brief Checks whether or not the calling task is privileged.
 *
 * @return pdTRUE if the calling task is privileged, pdFALSE otherwise.
 */
    BaseType_t xPortIsTaskPrivileged( void ) PRIVILEGED_FUNCTION;

#endif /* configENABLE_MPU == 1 */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/**
 * @brief This variable is set to pdTRUE when the scheduler is started.
 */
    PRIVILEGED_DATA static BaseType_t xSchedulerRunning = pdFALSE;

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

#if ( configENABLE_TRUSTZONE == 1 )

/**
 * @brief Saved as part of the task context to indicate which context the
 * task is using on the secure side.
 */
    PRIVILEGED_DATA portDONT_DISCARD volatile SecureContextHandle_t xSecureContext = portNO_SECURE_CONTEXT;
#endif /* configENABLE_TRUSTZONE */

/**
 * @brief Used by the portASSERT_IF_INTERRUPT_PRIORITY_INVALID() macro to ensure
 * FreeRTOS API functions are not called from interrupts that have been assigned
 * a priority above configMAX_SYSCALL_INTERRUPT_PRIORITY.
 */
#if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) )

    static uint8_t ucMaxSysCallPriority = 0;
    static uint32_t ulMaxPRIGROUPValue = 0;
    static const volatile uint8_t * const pcInterruptPriorityRegisters = ( const volatile uint8_t * ) portNVIC_IP_REGISTERS_OFFSET_16;

#endif /* #if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) ) */

#if ( configUSE_TICKLESS_IDLE == 1 )

/**
 * @brief The number of SysTick increments that make up one tick period.
 */
    PRIVILEGED_DATA static uint32_t ulTimerCountsForOneTick = 0;

/**
 * @brief The maximum number of tick periods that can be suppressed is
 * limited by the 24 bit resolution of the SysTick timer.
 */
    PRIVILEGED_DATA static uint32_t xMaximumPossibleSuppressedTicks = 0;

/**
 * @brief Compensate for the CPU cycles that pass while the SysTick is
 * stopped (low power functionality only).
 */
    PRIVILEGED_DATA static uint32_t ulStoppedTimerCompensation = 0;
#endif /* configUSE_TICKLESS_IDLE */

void vPortSetupTimerInterrupt( void ) __attribute__( ( weak ) );

/*-----------------------------------------------------------*/
/**
 * @brief Each task maintains its own interrupt status in the critical nesting
 * variable.
 */
#if ( configNUMBER_OF_CORES == 1 )
PRIVILEGED_DATA static volatile uint32_t ulCriticalNesting = 0xaaaaaaaaUL;
#else /* #if ( configNUMBER_OF_CORES == 1 ) */
PRIVILEGED_DATA volatile uint32_t ulCriticalNestings[ configNUMBER_OF_CORES ] = { 0 };

/* The owner and recursion record behind vPortRecursiveLock() (portmacro.h), one per image. */
PRIVILEGED_DATA volatile uint8_t ucOwnedByCore[ portMAX_CORE_COUNT ][ portRTOS_SPINLOCK_COUNT ];
PRIVILEGED_DATA volatile uint8_t ucRecursionCountByLock[ portRTOS_SPINLOCK_COUNT ];

#endif /* #if ( configNUMBER_OF_CORES == 1 ) */
#if ( configUSE_TICKLESS_IDLE == 1 )

    __attribute__( ( weak ) ) void vPortSuppressTicksAndSleep( TickType_t xExpectedIdleTime )
    {
        uint32_t ulReloadValue, ulCompleteTickPeriods, ulCompletedSysTickDecrements, ulSysTickDecrementsLeft;
        TickType_t xModifiableIdleTime;

        #if ( configNUMBER_OF_CORES > 1 )
            /* Only the tick core (configTICK_CORE) owns the SysTick; every other core is driven by
             * the cross-core doorbell and has no per-core tick timer to suppress. A stray call from
             * such a core must be a no-op rather than reprogramming the tick core's SysTick. */
            if( portGET_CORE_ID() != configTICK_CORE )
            {
                return;
            }
        #endif

        /* Make sure the SysTick reload value does not overflow the counter. */
        if( xExpectedIdleTime > xMaximumPossibleSuppressedTicks )
        {
            xExpectedIdleTime = xMaximumPossibleSuppressedTicks;
        }

        /* Enter a critical section but don't use the taskENTER_CRITICAL()
         * method as that will mask interrupts that should exit sleep mode. */
        __asm volatile ( "cpsid i" ::: "memory" );
        __asm volatile ( "dsb" );
        __asm volatile ( "isb" );

        /* If a context switch is pending or a task is waiting for the scheduler
         * to be unsuspended then abandon the low power entry. */
        if( eTaskConfirmSleepModeStatus() == eAbortSleep )
        {
            /* Re-enable interrupts - see comments above the cpsid instruction
             * above. */
            __asm volatile ( "cpsie i" ::: "memory" );
        }
        else
        {
            /* Stop the SysTick momentarily.  The time the SysTick is stopped for
             * is accounted for as best it can be, but using the tickless mode will
             * inevitably result in some tiny drift of the time maintained by the
             * kernel with respect to calendar time. */
            portNVIC_SYSTICK_CTRL_REG = ( portNVIC_SYSTICK_CLK_BIT_CONFIG | portNVIC_SYSTICK_INT_BIT );

            /* Use the SysTick current-value register to determine the number of
             * SysTick decrements remaining until the next tick interrupt.  If the
             * current-value register is zero, then there are actually
             * ulTimerCountsForOneTick decrements remaining, not zero, because the
             * SysTick requests the interrupt when decrementing from 1 to 0. */
            ulSysTickDecrementsLeft = portNVIC_SYSTICK_CURRENT_VALUE_REG;

            if( ulSysTickDecrementsLeft == 0 )
            {
                ulSysTickDecrementsLeft = ulTimerCountsForOneTick;
            }

            /* Calculate the reload value required to wait xExpectedIdleTime
             * tick periods.  -1 is used because this code normally executes part
             * way through the first tick period.  But if the SysTick IRQ is now
             * pending, then clear the IRQ, suppressing the first tick, and correct
             * the reload value to reflect that the second tick period is already
             * underway.  The expected idle time is always at least two ticks. */
            ulReloadValue = ulSysTickDecrementsLeft + ( ulTimerCountsForOneTick * ( xExpectedIdleTime - 1UL ) );

            if( ( portNVIC_INT_CTRL_REG & portNVIC_PEND_SYSTICK_SET_BIT ) != 0 )
            {
                portNVIC_INT_CTRL_REG = portNVIC_PEND_SYSTICK_CLEAR_BIT;
                ulReloadValue -= ulTimerCountsForOneTick;
            }

            if( ulReloadValue > ulStoppedTimerCompensation )
            {
                ulReloadValue -= ulStoppedTimerCompensation;
            }

            /* Set the new reload value. */
            portNVIC_SYSTICK_LOAD_REG = ulReloadValue;

            /* Clear the SysTick count flag and set the count value back to
             * zero. */
            portNVIC_SYSTICK_CURRENT_VALUE_REG = 0UL;

            /* Restart SysTick. */
            portNVIC_SYSTICK_CTRL_REG |= portNVIC_SYSTICK_ENABLE_BIT;

            /* Sleep until something happens. configPRE_SLEEP_PROCESSING() can
             * set its parameter to 0 to indicate that its implementation contains
             * its own wait for interrupt or wait for event instruction, and so wfi
             * should not be executed again. However, the original expected idle
             * time variable must remain unmodified, so a copy is taken. */
            xModifiableIdleTime = xExpectedIdleTime;
            configPRE_SLEEP_PROCESSING( xModifiableIdleTime );

            if( xModifiableIdleTime > 0 )
            {
                __asm volatile ( "dsb" ::: "memory" );
                __asm volatile ( "wfi" );
                __asm volatile ( "isb" );
            }

            configPOST_SLEEP_PROCESSING( xExpectedIdleTime );

            /* Upstream briefly re-enables interrupts here so that the one which ended
             * the sleep runs before the bookkeeping below. This port deliberately does
             * not: interrupts stay masked until vTaskStepTick() further down has caught
             * xTickCount up with the suppressed ticks. An ISR taken before that point
             * still sees the tick count frozen at the moment the sleep began -- and
             * xTaskGetTickCountFromISR() hands that stale value straight to callers.
             * xTimerResetFromISR() and its siblings pass it to the timer daemon as the
             * command time, where prvInsertTimerInActiveList() reads a command older
             * than one period as "expired while queued" and invokes the callback at
             * once, so a software timer armed from a wake-up ISR loses its full period.
             * Nothing is lost by the delay: the interrupt stays pending in the NVIC and
             * is taken at the cpsie i that ends this function.  Holding it back also
             * keeps it out of the window in which the tick clock is stopped, which is
             * what the upstream comment on the second cpsid wanted in the first place.
             */

            /* Disable the SysTick clock without reading the
             * portNVIC_SYSTICK_CTRL_REG register to ensure the
             * portNVIC_SYSTICK_COUNT_FLAG_BIT is not cleared if it is set.  Again,
             * the time the SysTick is stopped for is accounted for as best it can
             * be, but using the tickless mode will inevitably result in some tiny
             * drift of the time maintained by the kernel with respect to calendar
             * time*/
            portNVIC_SYSTICK_CTRL_REG = ( portNVIC_SYSTICK_CLK_BIT_CONFIG | portNVIC_SYSTICK_INT_BIT );

            /* Determine whether the SysTick has already counted to zero. */
            if( ( portNVIC_SYSTICK_CTRL_REG & portNVIC_SYSTICK_COUNT_FLAG_BIT ) != 0 )
            {
                uint32_t ulCalculatedLoadValue;

                /* The tick interrupt ended the sleep (or is now pending), and
                 * a new tick period has started. Reset portNVIC_SYSTICK_LOAD_REG
                 * with whatever remains of the new tick period. */
                ulCalculatedLoadValue = ( ulTimerCountsForOneTick - 1UL ) - ( ulReloadValue - portNVIC_SYSTICK_CURRENT_VALUE_REG );

                /* Don't allow a tiny value, or values that have somehow
                 * underflowed because the post sleep hook did something
                 * that took too long or because the SysTick current-value register
                 * is zero. */
                if( ( ulCalculatedLoadValue <= ulStoppedTimerCompensation ) || ( ulCalculatedLoadValue > ulTimerCountsForOneTick ) )
                {
                    ulCalculatedLoadValue = ( ulTimerCountsForOneTick - 1UL );
                }

                portNVIC_SYSTICK_LOAD_REG = ulCalculatedLoadValue;

                /* As the pending tick will be processed as soon as this
                 * function exits, the tick value maintained by the tick is stepped
                 * forward by one less than the time spent waiting. */
                ulCompleteTickPeriods = xExpectedIdleTime - 1UL;
            }
            else
            {
                /* Something other than the tick interrupt ended the sleep. */

                /* Use the SysTick current-value register to determine the
                 * number of SysTick decrements remaining until the expected idle
                 * time would have ended. */
                ulSysTickDecrementsLeft = portNVIC_SYSTICK_CURRENT_VALUE_REG;
                #if ( portNVIC_SYSTICK_CLK_BIT_CONFIG != portNVIC_SYSTICK_CLK_BIT )
                {
                    /* If the SysTick is not using the core clock, the current-
                     * value register might still be zero here. In that case, the
                     * SysTick didn't load from the reload register, and there are
                     * ulReloadValue decrements remaining in the expected idle
                     * time, not zero. */
                    if( ulSysTickDecrementsLeft == 0 )
                    {
                        ulSysTickDecrementsLeft = ulReloadValue;
                    }
                }
                #endif /* portNVIC_SYSTICK_CLK_BIT_CONFIG */

                /* Work out how long the sleep lasted rounded to complete tick
                 * periods (not the ulReload value which accounted for part
                 * ticks). */
                ulCompletedSysTickDecrements = ( xExpectedIdleTime * ulTimerCountsForOneTick ) - ulSysTickDecrementsLeft;

                /* How many complete tick periods passed while the processor
                 * was waiting? */
                ulCompleteTickPeriods = ulCompletedSysTickDecrements / ulTimerCountsForOneTick;

                /* The reload value is set to whatever fraction of a single tick
                 * period remains. */
                portNVIC_SYSTICK_LOAD_REG = ( ( ulCompleteTickPeriods + 1UL ) * ulTimerCountsForOneTick ) - ulCompletedSysTickDecrements;
            }

            /* Restart SysTick so it runs from portNVIC_SYSTICK_LOAD_REG again,
             * then set portNVIC_SYSTICK_LOAD_REG back to its standard value. If
             * the SysTick is not using the core clock, temporarily configure it to
             * use the core clock. This configuration forces the SysTick to load
             * from portNVIC_SYSTICK_LOAD_REG immediately instead of at the next
             * cycle of the other clock.  Then portNVIC_SYSTICK_LOAD_REG is ready
             * to receive the standard value immediately. */
            portNVIC_SYSTICK_CURRENT_VALUE_REG = 0UL;
            portNVIC_SYSTICK_CTRL_REG = portNVIC_SYSTICK_CLK_BIT | portNVIC_SYSTICK_INT_BIT | portNVIC_SYSTICK_ENABLE_BIT;
            #if ( portNVIC_SYSTICK_CLK_BIT_CONFIG == portNVIC_SYSTICK_CLK_BIT )
            {
                portNVIC_SYSTICK_LOAD_REG = ulTimerCountsForOneTick - 1UL;
            }
            #else
            {
                /* The temporary usage of the core clock has served its purpose,
                 * as described above. Resume usage of the other clock. */
                portNVIC_SYSTICK_CTRL_REG = portNVIC_SYSTICK_CLK_BIT | portNVIC_SYSTICK_INT_BIT;

                if( ( portNVIC_SYSTICK_CTRL_REG & portNVIC_SYSTICK_COUNT_FLAG_BIT ) != 0 )
                {
                    /* The partial tick period already ended. Be sure the SysTick
                     * counts it only once. */
                    portNVIC_SYSTICK_CURRENT_VALUE_REG = 0;
                }

                portNVIC_SYSTICK_LOAD_REG = ulTimerCountsForOneTick - 1UL;
                portNVIC_SYSTICK_CTRL_REG = portNVIC_SYSTICK_CLK_BIT_CONFIG | portNVIC_SYSTICK_INT_BIT | portNVIC_SYSTICK_ENABLE_BIT;
            }
            #endif /* portNVIC_SYSTICK_CLK_BIT_CONFIG */

            /* Step the tick to account for any tick periods that elapsed. */
            vTaskStepTick( ulCompleteTickPeriods );

            /* Exit with interrupts enabled. */
            __asm volatile ( "cpsie i" ::: "memory" );
        }
    }

#endif /* configUSE_TICKLESS_IDLE */
/*-----------------------------------------------------------*/

#define INVALID_PRIMARY_CORE_NUM    0xffu
/* The primary core number (the own which has the SysTick handler) */
static uint8_t ucPrimaryCoreNum = INVALID_PRIMARY_CORE_NUM;
/* Initialize to -1 so that when using INTEROP with SDK and running on one core only, we can tell if this is initialized yet */
static int8_t cDoorbellNum = -1;

/* Note: portIS_FREE_RTOS_CORE() also returns false until the scheduler is started */
#if ( configNUMBER_OF_CORES != 1 )
    #define portIS_FREE_RTOS_CORE()    ( ucPrimaryCoreNum != INVALID_PRIMARY_CORE_NUM )
#else
    #define portIS_FREE_RTOS_CORE()    ( ucPrimaryCoreNum == get_core_num() )
#endif

__attribute__( ( weak ) ) void vPortSetupTimerInterrupt( void ) /* PRIVILEGED_FUNCTION */
{
    /* Calculate the constants required to configure the tick interrupt. */
    #if ( configUSE_TICKLESS_IDLE == 1 )
    {
        /* Derive the tickless constants from the live clk_sys rate — the same source the runtime
         * SysTick LOAD below uses. The SysTick runs from the core clock here
         * (portNVIC_SYSTICK_CLK_BIT_CONFIG == portNVIC_SYSTICK_CLK_BIT), so its rate is clk_sys.
         * This port defines neither of the compile-time configSYSTICK_CLOCK_HZ /
         * configCPU_CLOCK_HZ that the generic ARMv8-M code computes them from. */
        const uint32_t ulSysTickClockHz = clock_get_hz( clk_sys );
        ulTimerCountsForOneTick = ( ulSysTickClockHz / configTICK_RATE_HZ );
        xMaximumPossibleSuppressedTicks = portMAX_24_BIT_NUMBER / ulTimerCountsForOneTick;
        /* SysTick and core clock share the same source here, so the stopped-timer compensation
         * ratio ( configCPU_CLOCK_HZ / configSYSTICK_CLOCK_HZ ) is 1. */
        ulStoppedTimerCompensation = portMISSED_COUNTS_FACTOR;
    }
    #endif /* configUSE_TICKLESS_IDLE */

    /* Stop and reset SysTick.
     *
     * QEMU versions older than 7.0.0 contain a bug which causes an error if we
     * enable SysTick without first selecting a valid clock source. We trigger
     * the bug if we change clock sources from a clock with a zero clock period
     * to one with a nonzero clock period and enable Systick at the same time.
     * So we configure the CLKSOURCE bit here, prior to setting the ENABLE bit.
     * This workaround avoids the bug in QEMU versions older than 7.0.0. */
    portNVIC_SYSTICK_CTRL_REG = portNVIC_SYSTICK_CLK_BIT_CONFIG;
    portNVIC_SYSTICK_CURRENT_VALUE_REG = 0UL;

    /* Configure SysTick to interrupt at the requested rate. */
    portNVIC_SYSTICK_LOAD_REG = ( clock_get_hz( clk_sys ) / configTICK_RATE_HZ ) - 1UL;
    portNVIC_SYSTICK_CTRL_REG = portNVIC_SYSTICK_CLK_BIT_CONFIG | portNVIC_SYSTICK_INT_BIT | portNVIC_SYSTICK_ENABLE_BIT;
}
/*-----------------------------------------------------------*/

static void prvTaskExitError( void )
{
    volatile uint32_t ulDummy = 0UL;

    /* A function that implements a task must not exit or attempt to return to
     * its caller as there is nothing to return to. If a task wants to exit it
     * should instead call vTaskDelete(NULL). Artificially force an assert()
     * to be triggered if configASSERT() is defined, then stop here so
     * application writers can catch the error. */
    configASSERT( portGET_CRITICAL_NESTING_COUNT( portGET_CORE_ID() ) == ~0UL );

    #if ( configENABLE_MPU == 1 )
        /* RP2350 fork: the out-of-line mask, not portDISABLE_INTERRUPTS(), which is inline in this
         * file (portmacro.h). This function is the one of the port that lies in unprivileged flash --
         * an unprivileged task returning from its function lands here. Inline, its "msr basepri"
         * would be ignored and the task would spin below with interrupts enabled; the call into
         * privileged flash faults instead, and the task's fault is handled like any other. */
        ( void ) ulSetInterruptMask();
    #else
        portDISABLE_INTERRUPTS();
    #endif

    while( ulDummy == 0 )
    {
        /* This file calls prvTaskExitError() after the scheduler has been
         * started to remove a compiler warning about the function being
         * defined but never called. ulDummy is used purely to quieten other
         * warnings about code appearing after this function is called - making
         * ulDummy volatile makes the compiler think the function could return
         * and therefore not output an 'unreachable code' warning for code that
         * appears after it. */
    }
}
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

    static uint32_t prvGetRegionAccessPermissions( uint32_t ulRBARValue ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulAccessPermissions = 0;

        if( ( ulRBARValue & portMPU_RBAR_ACCESS_PERMISSIONS_MASK ) == portMPU_REGION_READ_ONLY )
        {
            ulAccessPermissions = tskMPU_READ_PERMISSION;
        }

        if( ( ulRBARValue & portMPU_RBAR_ACCESS_PERMISSIONS_MASK ) == portMPU_REGION_READ_WRITE )
        {
            ulAccessPermissions = ( tskMPU_READ_PERMISSION | tskMPU_WRITE_PERMISSION );
        }

        return ulAccessPermissions;
    }

#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

    static void prvSetupMPU( void ) /* PRIVILEGED_FUNCTION */
    {
        #if defined( __ARMCC_VERSION )

            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __syscalls_flash_start__;
            extern uint32_t * __unprivileged_flash_end__;
            extern uint32_t * __privileged_sram_start__;
            extern uint32_t * __privileged_sram_end__;
        #else /* if defined( __ARMCC_VERSION ) */
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __syscalls_flash_start__[];
            extern uint32_t __unprivileged_flash_end__[];
            extern uint32_t __privileged_sram_start__[];
            extern uint32_t __privileged_sram_end__[];
        #endif /* defined( __ARMCC_VERSION ) */

        #if ( configENABLE_UNPRIVILEGED_READ_ONLY_RAM == 1 )
            extern uint32_t __unprivileged_ro_ram_start__[];
            extern uint32_t __unprivileged_ro_ram_end__[];
        #endif

        /* __syscalls_flash_end__ and __unprivileged_flash_start__ are not declared here.
         * The merged region below runs from the first of the two sections to the last
         * byte of the second, so the boundary between them is never read - the linker fragment
         * asserts that there is no gap at it (section_flash_end.incl). */

        /* The only permitted number of regions are 8 or 16. */
        configASSERT( ( configTOTAL_MPU_REGIONS == 8 ) || ( configTOTAL_MPU_REGIONS == 16 ) );

        /* Ensure that the configTOTAL_MPU_REGIONS is configured correctly. */
        configASSERT( portMPU_TYPE_REG == portEXPECTED_MPU_TYPE_VALUE );

        /* Check that the MPU is present. */
        if( portMPU_TYPE_REG == portEXPECTED_MPU_TYPE_VALUE )
        {
            /* MAIR0 - Index 0. */
            portMPU_MAIR0_REG |= ( ( portMPU_NORMAL_MEMORY_BUFFERABLE_CACHEABLE << portMPU_MAIR_ATTR0_POS ) & portMPU_MAIR_ATTR0_MASK );
            /* MAIR0 - Index 1. */
            portMPU_MAIR0_REG |= ( ( portMPU_DEVICE_MEMORY_nGnRE << portMPU_MAIR_ATTR1_POS ) & portMPU_MAIR_ATTR1_MASK );

            /* No region for privileged flash, it is left to the privileged background (MPU_CTRL.PRIVDEFENA,
             * set at the end of this function), which serves privileged reads and fetches from the default map
             * and denies unprivileged ones because no region covers the address.
             *
             * Setup the syscalls flash and the unprivileged flash as Read Only by both privileged
             * and unprivileged tasks. All tasks can read them but no-one can modify. */
            portMPU_RNR_REG = portUNPRIVILEGED_FLASH_REGION;
            portMPU_RBAR_REG = ( ( ( uint32_t ) __syscalls_flash_start__ ) & portMPU_RBAR_ADDRESS_MASK ) |
                               ( portMPU_REGION_NON_SHAREABLE ) |
                               ( portMPU_REGION_READ_ONLY );
            portMPU_RLAR_REG = ( ( ( uint32_t ) __unprivileged_flash_end__ ) & portMPU_RLAR_ADDRESS_MASK ) |
                               ( portMPU_RLAR_ATTR_INDEX0 ) |
                               ( portMPU_RLAR_REGION_ENABLE );

            /* Setup the Non-secure SIO mirror, readable and writable by both privilege levels.
             *
             * The requirement that created this region is CPUID at offset 0: without it no
             * thread_local is reachable from an unprivileged task, because __aeabi_read_tp() needs
             * the core number. It has to be the mirror at 0xd0020000 and not the secure SIO,
             * because an ARMv8-M region's rights bind privileged accesses too and the 32-byte
             * granule would drag the real GPIO_OUT along with CPUID.
             *
             * 64 bytes and read/write is a deliberate widening beyond that requirement, and the
             * argument for it is that the mirror has a second gate behind it. Writes through this
             * bank are Non-secure accesses, and ACCESSCTRL.GPIO_NSMASK0/1 -- which resets to 0,
             * i.e. every GPIO Secure-only -- decides per pin whether they take effect at all.
             *
             * That second gate is what the region is safe under, so it is checked rather than
             * assumed, on every core that programs the region: a pin given to the Non-secure side
             * before this point would be driven by every task through the mirror. Not an assertion
             * -- configASSERT() is empty in a release build, which is where it matters.
             *
             * Device memory (attribute 1) and execute never. */
            if( ( accessctrl_hw->gpio_nsmask[ 0 ] != 0UL ) || ( accessctrl_hw->gpio_nsmask[ 1 ] != 0UL ) )
            {
                panic( "MPU: ACCESSCTRL.GPIO_NSMASK not 0, the SIO mirror region would expose GPIOs to every task" );
            }

            portMPU_RNR_REG = portUNPRIVILEGED_SIO_NONSEC_REGION;
            portMPU_RBAR_REG = ( ( ( uint32_t ) SIO_NONSEC_BASE ) & portMPU_RBAR_ADDRESS_MASK ) |
                               ( portMPU_REGION_NON_SHAREABLE ) |
                               ( portMPU_REGION_READ_WRITE ) |
                               ( portMPU_REGION_EXECUTE_NEVER );
            portMPU_RLAR_REG = ( ( ( uint32_t ) ( SIO_NONSEC_BASE + 0x3fUL ) ) & portMPU_RLAR_ADDRESS_MASK ) |
                               ( portMPU_RLAR_ATTR_INDEX1 ) |
                               ( portMPU_RLAR_REGION_ENABLE );

            /* Setup RAM containing kernel data for privileged access only. */
            portMPU_RNR_REG = portPRIVILEGED_RAM_REGION;
            portMPU_RBAR_REG = ( ( ( uint32_t ) __privileged_sram_start__ ) & portMPU_RBAR_ADDRESS_MASK ) |
                               ( portMPU_REGION_NON_SHAREABLE ) |
                               ( portMPU_REGION_PRIVILEGED_READ_WRITE ) |
                               ( portMPU_REGION_EXECUTE_NEVER );
            portMPU_RLAR_REG = ( ( ( uint32_t ) __privileged_sram_end__ ) & portMPU_RLAR_ADDRESS_MASK ) |
                               ( portMPU_RLAR_ATTR_INDEX0 ) |
                               ( portMPU_RLAR_REGION_ENABLE );

            /* RAM every task may read and none may write while the MPU is on (item 4 of the region
             * list in portmacrocommon.h). An empty run -- the end symbol one below the start --
             * leaves the region disabled, as does configENABLE_UNPRIVILEGED_READ_ONLY_RAM == 0;
             * written either way, so that nothing a previous image left in the register survives. */
            portMPU_RNR_REG = portUNPRIVILEGED_READ_ONLY_RAM_REGION;
            #if ( configENABLE_UNPRIVILEGED_READ_ONLY_RAM == 1 )
                if( ( uint32_t ) __unprivileged_ro_ram_end__ > ( uint32_t ) __unprivileged_ro_ram_start__ )
                {
                    portMPU_RBAR_REG = ( ( ( uint32_t ) __unprivileged_ro_ram_start__ ) & portMPU_RBAR_ADDRESS_MASK ) |
                                       ( portMPU_REGION_NON_SHAREABLE ) |
                                       ( portMPU_REGION_READ_ONLY ) |
                                       ( portMPU_REGION_EXECUTE_NEVER );
                    portMPU_RLAR_REG = ( ( ( uint32_t ) __unprivileged_ro_ram_end__ ) & portMPU_RLAR_ADDRESS_MASK ) |
                                       ( portMPU_RLAR_ATTR_INDEX0 ) |
                                       ( portMPU_RLAR_REGION_ENABLE );
                }
                else
            #endif /* configENABLE_UNPRIVILEGED_READ_ONLY_RAM */
            {
                portMPU_RBAR_REG = 0UL;
                portMPU_RLAR_REG = 0UL;
            }

            /* Enable mem fault. */
            portSCB_SYS_HANDLER_CTRL_STATE_REG |= portSCB_MEM_FAULT_ENABLE_BIT;

            /* Enable MPU with privileged background access i.e. unmapped
             * regions have privileged access. */
            portMPU_CTRL_REG |= ( portMPU_PRIV_BACKGROUND_ENABLE_BIT | portMPU_ENABLE_BIT );
        }
    }

#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

#if ( configENABLE_FPU == 1 )

    static void prvSetupFPU( void ) /* PRIVILEGED_FUNCTION */
    {
        #if ( configENABLE_TRUSTZONE == 1 )
        {
            /* Enable non-secure access to the FPU. */
            SecureInit_EnableNSFPUAccess();
        }
        #endif /* configENABLE_TRUSTZONE */

        /* CP10 = 11 ==> Full access to FPU i.e. both privileged and
         * unprivileged code should be able to access FPU. CP11 should be
         * programmed to the same value as CP10. */
        *( portCPACR ) |= ( ( portCPACR_CP10_VALUE << portCPACR_CP10_POS ) |
                            ( portCPACR_CP11_VALUE << portCPACR_CP11_POS )
                            );

        /* ASPEN = 1 ==> Hardware should automatically preserve floating point
         * context on exception entry and restore on exception return.
         * LSPEN = 1 ==> Enable lazy context save of FP state. */
        *( portFPCCR ) |= ( portFPCCR_ASPEN_MASK | portFPCCR_LSPEN_MASK );
    }

#endif /* configENABLE_FPU */
/*-----------------------------------------------------------*/

void vPortYield( void ) /* PRIVILEGED_FUNCTION */
{
    /* Set a PendSV to request a context switch. */
    portNVIC_INT_CTRL_REG = portNVIC_PENDSVSET_BIT;

    /* Barriers are normally not required but do ensure the code is
     * completely within the specified behaviour for the architecture. */
    __asm volatile ( "dsb" ::: "memory" );
    __asm volatile ( "isb" );
}
/*-----------------------------------------------------------*/

void vPortEnterCritical( void ) /* PRIVILEGED_FUNCTION */
{
    portDISABLE_INTERRUPTS();
#if configNUMBER_OF_CORES == 1
    ulCriticalNesting++;
#else
    ulCriticalNestings[portGET_CORE_ID()]++;
#endif

    /* Barriers are normally not required but do ensure the code is
     * completely within the specified behaviour for the architecture. */
    __asm volatile ( "dsb" ::: "memory" );
    __asm volatile ( "isb" );
}
/*-----------------------------------------------------------*/

void vPortExitCritical( void ) /* PRIVILEGED_FUNCTION */
{
#if configNUMBER_OF_CORES == 1
    configASSERT( ulCriticalNesting );
    ulCriticalNesting--;

    if( ulCriticalNesting == 0 )
    {
        portENABLE_INTERRUPTS();
    }
#else
    uint32_t ulCoreId = portGET_CORE_ID();
    configASSERT( ulCriticalNestings[ulCoreId] );
    ulCriticalNestings[ulCoreId]--;
    if( ulCriticalNestings[ulCoreId] == 0 )
    {
        portENABLE_INTERRUPTS();
    }
#endif
}

/*-----------------------------------------------------------*/

void SysTick_Handler( void ) /* PRIVILEGED_FUNCTION */
{
    uint32_t ulPreviousMask;

    ulPreviousMask = taskENTER_CRITICAL_FROM_ISR();
    traceISR_ENTER();
    {
        /* Increment the RTOS tick. */
        if( xTaskIncrementTick() != pdFALSE )
        {
            traceISR_EXIT_TO_SCHEDULER();
            /* Pend a context switch. */
            portNVIC_INT_CTRL_REG = portNVIC_PENDSVSET_BIT;
        }
        else
        {
            traceISR_EXIT();
        }
    }
    taskEXIT_CRITICAL_FROM_ISR( ulPreviousMask );
}


/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

/*
 * @brief The TCB of the task running on this core.
 *
 * Upstream's MPU code reads pxCurrentTCB, which the SMP kernel does not define -- there it is
 * pxCurrentTCBs[], one entry per core. Same substitution portasm.c makes in assembly; this is the C
 * side of it, used by the system call entry/exit path below.
 */
    #if ( configNUMBER_OF_CORES == 1 )
        extern TaskHandle_t pxCurrentTCB;
        #define portGET_CURRENT_TCB()    ( pxCurrentTCB )
    #else
        extern TaskHandle_t pxCurrentTCBs[ configNUMBER_OF_CORES ];
        #define portGET_CURRENT_TCB()    ( pxCurrentTCBs[ portGET_CORE_ID() ] )
    #endif /* configNUMBER_OF_CORES == 1 */

/*
 * @brief The settings of the task running on this core, read straight out of its TCB.
 *
 * xMPUSettings is the TCB's second member, behind pxTopOfStack -- the layout every restore path in
 * portasm.c relies on when it reads MAIR0 at TCB + 4. xTaskGetMPUSettings() would cost a call and,
 * on SMP, a critical section to resolve "the calling task", once per system call entry and once per
 * exit. For handler mode, or with interrupts masked, where the core number cannot go stale.
 */
    #define portGET_CURRENT_MPU_SETTINGS()    ( ( xMPU_SETTINGS * ) ( ( ( uint8_t * ) portGET_CURRENT_TCB() ) + sizeof( StackType_t * ) ) )

/*
 * @brief The region generation each core's MPU holds (xMPU_SETTINGS::ulRegionGeneration).
 *
 * Written by the restore paths only, each for its own core: PendSV_Handler() when it programs the
 * MPU, vPortSVCHandler_C() before the first task. 0 is never handed out, so the first switch on a
 * core always programs.
 */
    PRIVILEGED_DATA portDONT_DISCARD uint32_t ulPortProgrammedRegionGeneration[ configNUMBER_OF_CORES ] = { 0 };

#endif /* configENABLE_MPU == 1 */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* See portREJECTED_SYSTEM_CALL_UDF in portmacrocommon.h. Naked and in the system call section, so an
 * unprivileged task returned here executes it; the udf is its first instruction, so the faulting PC
 * is the stub's own address. */
    void vPortRejectedSystemCall( void ) __attribute__( ( naked ) ) FREERTOS_SYSTEM_CALL;

    void vPortRejectedSystemCall( void ) /* __attribute__( ( naked ) ) FREERTOS_SYSTEM_CALL */
    {
        __asm volatile ( "udf %0 \n" ::"i" ( portREJECTED_SYSTEM_CALL_UDF ) : "memory" );
    }

/*-----------------------------------------------------------*/

/* Point an SVC's stacked frame at vPortRejectedSystemCall() instead of behind the svc. r0 and r1 carry
 * the number and the reason into the fault the stub raises. xPSR is plain Thumb state -- a svc may sit
 * in an IT block, whose state must not reach the stub -- except bit 9, which tells the exception return
 * how the hardware aligned the frame and must survive. */
    static void prvPortRejectSystemCall( uint32_t * pulFrame,
                                         uint32_t ulSystemCallNumber,
                                         uint32_t ulReason ) PRIVILEGED_FUNCTION;

    static void prvPortRejectSystemCall( uint32_t * pulFrame,
                                         uint32_t ulSystemCallNumber,
                                         uint32_t ulReason ) /* PRIVILEGED_FUNCTION */
    {
        pulFrame[ 0 ] = ulSystemCallNumber;
        pulFrame[ 1 ] = ulReason;
        pulFrame[ portOFFSET_TO_PC ] = ( ( uint32_t ) vPortRejectedSystemCall ) & ~1UL;
        pulFrame[ portOFFSET_TO_PSR ] = portINITIAL_XPSR | ( pulFrame[ portOFFSET_TO_PSR ] & portPSR_STACK_PADDING_MASK );
    }

/*-----------------------------------------------------------*/

/* Copy an exception frame of ulWords words (8 or 26) four at a time with ldm/stm, and the rest word by
 * word. Both pointers are word aligned. */
    static portFORCE_INLINE void prvPortCopyFrame( uint32_t * pulDestination,
                                                   const uint32_t * pulSource,
                                                   uint32_t ulWords )
    {
        while( ulWords >= 4UL )
        {
            __asm volatile (
                " ldmia %0!, {r4-r7}  \n"
                " stmia %1!, {r4-r7}  \n"
                : "+r" ( pulSource ), "+r" ( pulDestination )
                :: "r4", "r5", "r6", "r7", "memory"
                );
            ulWords -= 4UL;
        }

        while( ulWords > 0UL )
        {
            *pulDestination = *pulSource;
            pulDestination++;
            pulSource++;
            ulWords--;
        }
    }

/*-----------------------------------------------------------*/

    struct tskTaskControlBlock * xPortGetCurrentTaskExternalHandle( void ) portPRIVILEGED_HOT_FUNCTION( xPortGetCurrentTaskExternalHandle );

    struct tskTaskControlBlock * xPortGetCurrentTaskExternalHandle( void ) /* PRIVILEGED_FUNCTION */
    {
        return ( struct tskTaskControlBlock * ) portGET_CURRENT_MPU_SETTINGS()->ulExternalHandle;
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

void vPortSVCHandler_C( uint32_t * pulCallerStackAddress,
                        uint32_t ulLR ) /* PRIVILEGED_FUNCTION portDONT_DISCARD */
{
    #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 1 ) )
        #if defined( __ARMCC_VERSION )

            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __syscalls_flash_start__;
            extern uint32_t * __syscalls_flash_end__;
        #else
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __syscalls_flash_start__[];
            extern uint32_t __syscalls_flash_end__[];
        #endif /* defined( __ARMCC_VERSION ) */
    #endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 1 ) */

    #if ( configENABLE_MPU == 1 )
        #if defined( __ARMCC_VERSION )

            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __privileged_functions_start__;
            extern uint32_t * __privileged_functions_end__;
        #else
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __privileged_functions_start__[];
            extern uint32_t __privileged_functions_end__[];
        #endif /* defined( __ARMCC_VERSION ) */
    #endif /* configENABLE_MPU == 1 */

    uint32_t ulPC;

    #if ( configENABLE_TRUSTZONE == 1 )
        uint32_t ulR0, ulR1;
        #if ( configENABLE_MPU == 1 )
            uint32_t ulControl, ulIsTaskPrivileged;
        #endif /* configENABLE_MPU */
    #endif /* configENABLE_TRUSTZONE */
    uint8_t ucSVCNumber;

    #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )
        /* RP2350 fork: the SVC came from an unprivileged thread -- thread mode on the process stack,
         * CONTROL.nPRIV set. Only such a caller is refused through vPortRejectedSystemCall() here;
         * privileged code keeps upstream's handling. */
        uint32_t ulControl;
        BaseType_t xFromUnprivilegedThread;

        __asm volatile ( "mrs %0, control" : "=r" ( ulControl ) );
        xFromUnprivilegedThread = ( ( ( ulLR & 0xcUL ) == 0xcUL ) && ( ( ulControl & portCONTROL_PRIVILEGED_MASK ) != 0UL ) ) ? pdTRUE : pdFALSE;
    #else
        ( void ) ulLR;
    #endif

    /* Register are stored on the stack in the following order - R0, R1, R2, R3,
     * R12, LR, PC, xPSR. */
    ulPC = pulCallerStackAddress[ portOFFSET_TO_PC ];
    ucSVCNumber = ( ( uint8_t * ) ulPC )[ -2 ];

    switch( ucSVCNumber )
    {
        #if ( configENABLE_TRUSTZONE == 1 )
            case portSVC_ALLOCATE_SECURE_CONTEXT:

                /* R0 contains the stack size passed as parameter to the
                 * vPortAllocateSecureContext function. */
                ulR0 = pulCallerStackAddress[ 0 ];

                #if ( configENABLE_MPU == 1 )
                {
                    /* Read the CONTROL register value. */
                    __asm volatile ( "mrs %0, control"  : "=r" ( ulControl ) );

                    /* The task that raised the SVC is privileged if Bit[0]
                     * in the CONTROL register is 0. */
                    ulIsTaskPrivileged = ( ( ulControl & portCONTROL_PRIVILEGED_MASK ) == 0 );

                    /* Allocate and load a context for the secure task. */
                    xSecureContext = SecureContext_AllocateContext( ulR0, ulIsTaskPrivileged, portGET_CURRENT_TCB() );
                }
                #else /* if ( configENABLE_MPU == 1 ) */
                {
                    /* Allocate and load a context for the secure task. */
                    xSecureContext = SecureContext_AllocateContext( ulR0, portGET_CURRENT_TCB() );
                }
                #endif /* configENABLE_MPU */

                configASSERT( xSecureContext != securecontextINVALID_CONTEXT_ID );
                SecureContext_LoadContext( xSecureContext, portGET_CURRENT_TCB() );
                break;

            case portSVC_FREE_SECURE_CONTEXT:
                #if ( configENABLE_MPU == 1 )
                if( ( ulPC >= ( uint32_t ) __privileged_functions_start__ ) &&
                    ( ulPC <= ( uint32_t ) __privileged_functions_end__ ) )
                {
                #endif /* configENABLE_MPU */
                    /* R0 contains TCB being freed and R1 contains the secure
                     * context handle to be freed. */
                    ulR0 = pulCallerStackAddress[ 0 ];
                    ulR1 = pulCallerStackAddress[ 1 ];

                    /* Free the secure context. */
                    SecureContext_FreeContext( ( SecureContextHandle_t ) ulR1, ( void * ) ulR0 );
                #if ( configENABLE_MPU == 1 )
                }
                #endif /* configENABLE_MPU */
                break;
        #endif /* configENABLE_TRUSTZONE */

        case portSVC_START_SCHEDULER:
            /* Only privileged code may start the scheduler: an unprivileged task raising this SVC
             * would otherwise run vRestoreContextOfFirstTask() in handler mode on a stale context.
             * Taken over from FreeRTOS-Kernel V11.3.1 (PR #1475). */
            #if ( configENABLE_MPU == 1 )
            if( ( ulPC >= ( uint32_t ) __privileged_functions_start__ ) &&
                ( ulPC <= ( uint32_t ) __privileged_functions_end__ ) )
            {
            #endif /* configENABLE_MPU */
                #if ( configENABLE_TRUSTZONE == 1 )
                {
                    /* De-prioritize the non-secure exceptions so that the
                     * non-secure pendSV runs at the lowest priority. */
                    SecureInit_DePrioritizeNSExceptions();

                    /* Initialize the secure context management system. */
                    SecureContext_Init();
                }
                #endif /* configENABLE_TRUSTZONE */

                #if ( configENABLE_FPU == 1 )
                {
                    /* Setup the Floating Point Unit (FPU). */
                    prvSetupFPU();
                }
                #endif /* configENABLE_FPU */

                #if ( configENABLE_MPU == 1 )
                    /* RP2350 fork: vRestoreContextOfFirstTask() programs this core's MPU for the
                     * first task unconditionally; recorded so that PendSV_Handler() can tell later. */
                    ulPortProgrammedRegionGeneration[ portGET_CORE_ID() ] = portGET_CURRENT_MPU_SETTINGS()->ulRegionGeneration;
                #endif

                /* Setup the context of the first task so that the first task starts
                 * executing. */
                vRestoreContextOfFirstTask();
            #if ( configENABLE_MPU == 1 )
            }
                #if ( configUSE_MPU_WRAPPERS_V1 == 0 )
                    else if( xFromUnprivilegedThread != pdFALSE )
                    {
                        prvPortRejectSystemCall( pulCallerStackAddress, ucSVCNumber, portSYSTEM_CALL_REJECTED_ORIGIN );
                    }
                #endif
            #endif /* configENABLE_MPU */
            break;

            #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 1 ) )
                case portSVC_RAISE_PRIVILEGE:

                    /* Only raise the privilege, if the svc was raised from any of
                     * the system calls. */
                    if( ( ulPC >= ( uint32_t ) __syscalls_flash_start__ ) &&
                        ( ulPC <= ( uint32_t ) __syscalls_flash_end__ ) )
                    {
                        vRaisePrivilege();
                    }
                    break;
            #endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 1 ) */

            #if ( configENABLE_MPU == 1 )
                case portSVC_YIELD:
                    vPortYield();
                    break;
            #endif /* configENABLE_MPU == 1 */

        default:
            #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )
                /* RP2350 fork: an unprivileged task can raise any number from its own code. That is
                 * its fault, not the system's, so it faults like any other of its mistakes instead of
                 * reaching the hook -- which a consumer typically makes halt the system. */
                if( xFromUnprivilegedThread != pdFALSE )
                {
                    prvPortRejectSystemCall( pulCallerStackAddress, ucSVCNumber, portSYSTEM_CALL_REJECTED_UNKNOWN_NUMBER );
                    break;
                }
            #endif

            /* Incorrect SVC call. */
            configASSERT( pdFALSE );

            #if ( configENABLE_MPU == 1 )
                vApplicationInvalidSVCHook( ucSVCNumber, ulPC );
            #endif /* configENABLE_MPU == 1 */
    }
}
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

/* Weak default for the invalid-SVC hook declared in portmacro.h. It does nothing, and configASSERT()
 * is empty under NDEBUG, so without an override a stray SVC returns to its caller unreported -- the
 * override is where a consumer makes it loud. An override need not sit in privileged flash --
 * privileged code may execute the unprivileged text region. Reached for privileged code and handler
 * mode only: an unprivileged thread's unknown number is refused through vPortRejectedSystemCall(). */
    __attribute__( ( weak ) ) void vApplicationInvalidSVCHook( uint8_t ucSVCNumber,
                                                               uint32_t ulPC ) /* PRIVILEGED_FUNCTION */
    {
        ( void ) ucSVCNumber;
        ( void ) ulPC;
    }
/*-----------------------------------------------------------*/

#endif /* configENABLE_MPU == 1 */

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* The weak default for the application system call table (see portFIRST_APP_SYSTEM_CALL in 
 * portmacrocommon.h). An application that wants application-defined system calls provides a strong 
 * definition of the same name; one that does not gets this one, and every entry being zero makes 
 * vSystemCallEnter() reject the call.
 *
 * const, hence in flash: the table is a list of jump targets reachable from an unprivileged SVC, so
 * it must not be writable by the tasks that can trigger it. */
    const UBaseType_t uxAppSystemCallImplementations[ portNUM_APP_SYSTEM_CALLS ] __attribute__( ( weak ) ) =
    {
        0
    };

/**
 * @brief Extra words to waste at the top of every system call stack, for margin measurement.
 *
 * Diagnostic only, and 0 unless something sets it. There is no way to read a task's system call
 * stack high-water mark from unprivileged code (the paint/unused-words pair is privileged and is
 * not in the system call table), and a static depth analysis of the deepest handler cannot resolve
 * indirect calls. This turns the question round: waste N words on entry and run the system
 * normally. If nothing faults, every system call path that was actually taken has at least N words
 * of headroom -- a lower bound on the margin over all of them, rather than a point value for one.
 *
 * An overrun is unambiguous: PSPLIM still sits at the base of the buffer, so the handler takes a
 * UsageFault with CFSR.STKOF instead of corrupting anything. The padding is clamped below so the
 * *kernel's* frame copy below can never be the thing that crosses the limit -- that would fault in
 * handler mode, which is a hard fault rather than a readable report.
 */
    PRIVILEGED_DATA volatile uint32_t ulSystemCallStackPadWords = 0;

    void vSystemCallEnter( uint32_t * pulTaskStack,
                           uint32_t ulLR,
                           uint8_t ucSystemCallNumber,
                           uint32_t ulSystemCallLocation ) /* PRIVILEGED_FUNCTION */
    {
        extern const UBaseType_t uxSystemCallImplementations[ NUM_SYSTEM_CALLS ];
        extern const UBaseType_t uxAppSystemCallImplementations[ portNUM_APP_SYSTEM_CALLS ];
        xMPU_SETTINGS * pxMpuSettings;
        uint32_t * pulSystemCallStack;
        uint32_t ulHardwareSavedExceptionFrameSize, ulReason;
        UBaseType_t uxSystemCallImplementation;

        #if defined( __ARMCC_VERSION )
            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __syscalls_flash_start__;
            extern uint32_t * __syscalls_flash_end__;
        #else
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __syscalls_flash_start__[];
            extern uint32_t __syscalls_flash_end__[];
        #endif /* #if defined( __ARMCC_VERSION ) */

        /* RP2350 fork: a system call is a thread on its process stack calling down. An SVC taken from
         * handler mode, or from a thread on the main stack, is none: there is no task whose system
         * call stack it could run on -- before the scheduler starts there is not even a current TCB --
         * so this is checked before anything else is read.
         *
         * From handler mode the return goes back into the interrupted handler, and the hardware
         * refuses a return to handler mode whose stacked xPSR carries no exception number (INVPC)
         * instead of executing the stub. So the exception number goes back into the frame that
         * prvPortRejectSystemCall() rewrote. This frame is on the main stack, which no task can
         * write; a thread on the main stack stacked 0 there, and gets 0 back. */
        if( ( ulLR & portEXC_RETURN_PROCESS_STACK_MASK ) == 0UL )
        {
            const uint32_t ulExceptionNumber = pulTaskStack[ portOFFSET_TO_PSR ] & portPSR_EXCEPTION_NUMBER_MASK;

            prvPortRejectSystemCall( pulTaskStack, ucSystemCallNumber, portSYSTEM_CALL_REJECTED_HANDLER_MODE );
            pulTaskStack[ portOFFSET_TO_PSR ] |= ulExceptionNumber;
            return;
        }

        pxMpuSettings = portGET_CURRENT_MPU_SETTINGS();

        /* Pick the table the number belongs to. The assembly SVC handler
         * has already checked that the number is below portLAST_APP_SYSTEM_CALL, so the only
         * distinction left is which of the two tables holds the implementation. */
        if( ucSystemCallNumber >= ( uint8_t ) portFIRST_APP_SYSTEM_CALL )
        {
            uxSystemCallImplementation = uxAppSystemCallImplementations[ ucSystemCallNumber - portFIRST_APP_SYSTEM_CALL ];
        }
        else
        {
            uxSystemCallImplementation = uxSystemCallImplementations[ ucSystemCallNumber ];
        }

        /* Checks:
         * 1. SVC is raised from the system call section (i.e. application is
         *    not raising SVC directly).
         * 2. pxMpuSettings->xSystemCallStackInfo.pulTaskStack must be NULL as
         *    it is non-NULL only during the execution of a system call (i.e.
         *    between system call enter and exit).
         * 3. System call is not for a kernel API disabled by the configuration
         *    in FreeRTOSConfig.h.
         * 4. We do not need to check that ucSystemCallNumber is within range
         *    because the assembly SVC handler checks that before calling
         *    this function.
         */
        /* RP2350 fork: condition 5 is the fork's, and it is what makes the on-demand system call
         * stack safe. A privileged task has none (portmacrocommon.h), and it also has no way to get
         * here -- every wrapper branches straight to the implementation for a privileged caller. The
         * check is the backstop for the case that is left: a privileged task that raises the SVC by
         * some route nobody intended.
         *
         * A call that fails a check does not return behind its svc but into vPortRejectedSystemCall(),
         * and faults there (portREJECTED_SYSTEM_CALL_UDF in portmacrocommon.h). */
        if( ( ulSystemCallLocation < ( uint32_t ) __syscalls_flash_start__ ) ||
            ( ulSystemCallLocation > ( uint32_t ) __syscalls_flash_end__ ) )
        {
            ulReason = portSYSTEM_CALL_REJECTED_ORIGIN;
        }
        else if( pxMpuSettings->xSystemCallStackInfo.pulTaskStack != NULL )
        {
            ulReason = portSYSTEM_CALL_REJECTED_NESTED;
        }
        else if( uxSystemCallImplementation == ( UBaseType_t ) 0 )
        {
            ulReason = portSYSTEM_CALL_REJECTED_NO_IMPLEMENTATION;
        }
        else if( pxMpuSettings->xSystemCallStackInfo.pulSystemCallStack == NULL )
        {
            ulReason = portSYSTEM_CALL_REJECTED_NO_STACK;
        }
        else
        {
            ulReason = 0UL;
        }

        if( ulReason != 0UL )
        {
            prvPortRejectSystemCall( pulTaskStack, ucSystemCallNumber, ulReason );
        }
        else
        {
            pulSystemCallStack = pxMpuSettings->xSystemCallStackInfo.pulSystemCallStack;

            /* Hardware Saved Stack Frame Size upon Exception entry:
             * - No FPU: basic frame (R0-R3, R12, LR, PC, and xPSR) = 8 words.
             * - With FPU (lazy stacking): basic frame + S0–S15 + FPSCR + reserved word = 26 words.
             */
            #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )
            {
                if( ( ulLR & portEXC_RETURN_STACK_FRAME_TYPE_MASK ) == 0UL )
                {
                    /* Extended frame i.e. FPU in use. */
                    ulHardwareSavedExceptionFrameSize = 26;
                    __asm volatile (
                        " vpush {s0}         \n" /* Trigger lazy stacking. */
                        " vpop  {s0}         \n" /* Nullify the affect of the above instruction. */
                        ::: "memory"
                        );

                    /* RP2350 fork: for ulSystemCallExit(), see portSYSTEM_CALL_EXTENDED_FRAME_FLAG. */
                    pxMpuSettings->ulTaskFlags |= portSYSTEM_CALL_EXTENDED_FRAME_FLAG;
                }
                else
                {
                    /* Standard frame i.e. FPU not in use. */
                    ulHardwareSavedExceptionFrameSize = 8;
                    pxMpuSettings->ulTaskFlags &= ( ~portSYSTEM_CALL_EXTENDED_FRAME_FLAG );
                }
            }
            #else /* if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) ) */
            {
                ulHardwareSavedExceptionFrameSize = 8;
            }
            #endif /* configENABLE_FPU || configENABLE_MVE */

            /* Diagnostic padding, see ulSystemCallStackPadWords above. Clamped so that the frame
             * copy below always fits: an overrun must be the handler's, taken in thread mode with
             * PSPLIM reporting it, never the kernel's in handler mode.
             *
             * The room is the distance between the two pointers, not the buffer's length: both are
             * aligned inwards in vPortStoreTaskMPUSettings(), so the usable run is up to two words
             * shorter than the allocation, and a clamp against the length would let the frame copy
             * land below the buffer -- on the allocator's header of the block. */
            if( ulSystemCallStackPadWords > 0UL )
            {
                uint32_t ulPad = ulSystemCallStackPadWords;
                const uint32_t ulMaxPad = ( uint32_t ) ( pulSystemCallStack - pxMpuSettings->xSystemCallStackInfo.pulSystemCallStackLimit ) - ulHardwareSavedExceptionFrameSize;

                if( ulPad > ulMaxPad )
                {
                    ulPad = ulMaxPad;
                }

                pulSystemCallStack = pulSystemCallStack - ulPad;
            }

            /* Make space on the system call stack for the stack frame. */
            pulSystemCallStack = pulSystemCallStack - ulHardwareSavedExceptionFrameSize;

            /* Copy the stack frame.
             *
             * RP2350 fork: once, and everything below reads the copy rather than the task's stack -- the
             * copy lies in privileged memory, the original in memory the task, or a task sharing its
             * region, may still write while this runs on another core. */
            prvPortCopyFrame( pulSystemCallStack, pulTaskStack, ulHardwareSavedExceptionFrameSize );

            /* Store the value of the Link Register before the SVC was raised.
             * It contains the address of the caller of the System Call entry
             * point (i.e. the caller of the MPU_<API>). We need to restore it
             * when we exit from the system call. */
            pxMpuSettings->xSystemCallStackInfo.ulLinkRegisterAtSystemCallEntry = pulSystemCallStack[ portOFFSET_TO_LR ];
            /* Store the value of the PSPLIM register before the SVC was raised.
             * We need to restore it when we exit from the system call. */
            #if ( portUSE_PSPLIM_REGISTER == 1 )
            {
                __asm volatile ( "mrs %0, psplim" : "=r" ( pxMpuSettings->xSystemCallStackInfo.ulStackLimitRegisterAtSystemCallEntry ) );
            }
            #endif

            /* Use the pulSystemCallStack in thread mode. */
            __asm volatile ( "msr psp, %0" : : "r" ( pulSystemCallStack ) );
            #if ( portUSE_PSPLIM_REGISTER == 1 )
            {
                __asm volatile ( "msr psplim, %0" : : "r" ( pxMpuSettings->xSystemCallStackInfo.pulSystemCallStackLimit ) );
            }
            #endif

            /* RP2350 fork: remember whether this is an application system call, for
             * xPortIsAuthorizedToAccessBufferFromWrapper(). Cleared again on exit.
             *
             * An application system call is also where a task marked for deletion stops: it is parked
             * instead (prvPortParkTaskForDelete()), so that it never starts privileged work its deleter
             * would cut off halfway. The flag is published before ulDeletePending is read, and the
             * deleter publishes ulDeletePending before it reads the flag (MPU_xPortTaskDeleteSettled()
             * in mpu_wrappers_v2_smp.c), with a full barrier on each side -- so at least one of the
             * two sees the other: either this call parks, or the deleter waits for it to end. */
            if( ucSystemCallNumber >= ( uint8_t ) portFIRST_APP_SYSTEM_CALL )
            {
                pxMpuSettings->ulTaskFlags |= portTASK_IN_APP_SYSTEM_CALL_FLAG;
                __atomic_thread_fence( __ATOMIC_SEQ_CST );

                if( __atomic_load_n( &( pxMpuSettings->ulDeletePending ), __ATOMIC_RELAXED ) != 0UL )
                {
                    pxMpuSettings->ulTaskFlags &= ( ~portTASK_IN_APP_SYSTEM_CALL_FLAG );
                    uxSystemCallImplementation = ( UBaseType_t ) prvPortParkTaskForDelete;
                }
            }
            else
            {
                pxMpuSettings->ulTaskFlags &= ( ~portTASK_IN_APP_SYSTEM_CALL_FLAG );
            }

            /* Start executing the system call upon returning from this handler. */
            pulSystemCallStack[ portOFFSET_TO_PC ] = uxSystemCallImplementation;
            /* Raise a request to exit from the system call upon finishing the
             * system call. */
            pulSystemCallStack[ portOFFSET_TO_LR ] = ( uint32_t ) vRequestSystemCallExit;

            /* Remember the location where we should copy the stack frame when we exit from
             * the system call. */
            pxMpuSettings->xSystemCallStackInfo.pulTaskStack = pulTaskStack + ulHardwareSavedExceptionFrameSize;

            /* Record if the hardware used padding to force the stack pointer
             * to be double word aligned. */
            if( ( pulSystemCallStack[ portOFFSET_TO_PSR ] & portPSR_STACK_PADDING_MASK ) == portPSR_STACK_PADDING_MASK )
            {
                pxMpuSettings->ulTaskFlags |= portSTACK_FRAME_HAS_PADDING_FLAG;
            }
            else
            {
                pxMpuSettings->ulTaskFlags &= ( ~portSTACK_FRAME_HAS_PADDING_FLAG );
            }

            /* We ensure in pxPortInitialiseStack that the system call stack is
             * double word aligned and therefore, there is no need of padding.
             *
             * RP2350 fork: the implementation starts in plain Thumb state, not with the caller's flags,
             * IT state or exception number -- bit 9 clear, since the system call stack needs no padding. */
            pulSystemCallStack[ portOFFSET_TO_PSR ] = portINITIAL_XPSR;

            /* Raise the privilege for the duration of the system call. */
            __asm volatile (
                " mrs r0, control     \n" /* Obtain current control value. */
                " movs r1, #1         \n" /* r1 = 1. */
                " bics r0, r1         \n" /* Clear nPRIV bit. */
                " msr control, r0     \n" /* Write back new control value. */
                ::: "r0", "r1", "memory"
                );
        }
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* The replacement in mpu_wrappers_v2_smp.c, whose NULL form is the claiming self-delete. */
    void MPU_vTaskDelete( TaskHandle_t xTaskToDelete ) PRIVILEGED_FUNCTION;

/* Runs like a system call implementation -- privileged, on the task's system call stack -- and
 * deletes the task. It claims itself like any deleter would; if a deleter claimed it first, it waits
 * for that one instead (prvPortTaskDeleteSelf() in mpu_wrappers_v2_smp.c). Deleting rather than
 * waiting is what keeps the task from outliving a deleter that stopped waiting for it
 * (MPU_xPortTaskDeleteSettled() returning portTASK_DELETE_DEFERRED): nobody else comes back for it. */
    static void prvPortParkTaskForDelete( void ) /* PRIVILEGED_FUNCTION */
    {
        MPU_vTaskDelete( NULL );
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    void vRequestSystemCallExit( void ) /* __attribute__( ( naked ) ) PRIVILEGED_FUNCTION */
    {
        __asm volatile ( "svc %0 \n" ::"i" ( portSVC_SYSTEM_CALL_EXIT ) : "memory" );
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    uint32_t ulSystemCallExit( uint32_t * pulSystemCallStack,
                               uint32_t ulLR ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * pxMpuSettings;
        uint32_t * pulTaskStack;
        uint32_t ulHardwareSavedExceptionFrameSize, ulSystemCallLocation;

        #if defined( __ARMCC_VERSION )
            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __privileged_functions_start__;
            extern uint32_t * __privileged_functions_end__;
        #else
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __privileged_functions_start__[];
            extern uint32_t __privileged_functions_end__[];
        #endif /* #if defined( __ARMCC_VERSION ) */

        ulSystemCallLocation = pulSystemCallStack[ portOFFSET_TO_PC ];

        /* RP2350 fork: as in vSystemCallEnter(), a frame on the main stack belongs to no task. */
        if( ( ulLR & portEXC_RETURN_PROCESS_STACK_MASK ) == 0UL )
        {
            prvPortRejectSystemCall( pulSystemCallStack, portSVC_SYSTEM_CALL_EXIT, portSYSTEM_CALL_REJECTED_HANDLER_MODE );
            return ulLR;
        }

        pxMpuSettings = portGET_CURRENT_MPU_SETTINGS();

        /* Checks:
         * 1. SVC is raised from the privileged code (i.e. application is not
         *    raising SVC directly). This SVC is only raised from
         *    vRequestSystemCallExit which is in the privileged code section.
         * 2. pxMpuSettings->xSystemCallStackInfo.pulTaskStack must not be NULL -
         *    this means that we previously entered a system call and the
         *    application is not attempting to exit without entering a system
         *    call.
         *
         * RP2350 fork: either failure is refused through vPortRejectedSystemCall(), see
         * vSystemCallEnter(). */
        if( ( ulSystemCallLocation < ( uint32_t ) __privileged_functions_start__ ) ||
            ( ulSystemCallLocation > ( uint32_t ) __privileged_functions_end__ ) )
        {
            prvPortRejectSystemCall( pulSystemCallStack, portSVC_SYSTEM_CALL_EXIT, portSYSTEM_CALL_REJECTED_ORIGIN );
        }
        else if( pxMpuSettings->xSystemCallStackInfo.pulTaskStack == NULL )
        {
            prvPortRejectSystemCall( pulSystemCallStack, portSVC_SYSTEM_CALL_EXIT, portSYSTEM_CALL_REJECTED_NOT_IN_SYSTEM_CALL );
        }
        else
        {
            /* RP2350 fork: a task a deleter has asked for does not go back to its caller. The frame
             * the exit SVC stacked on the system call stack is pointed at prvPortParkTaskForDelete()
             * instead, which then runs where the implementation ran -- privileged, on the system call
             * stack and under its limit -- and deletes the task. Nothing is copied back, and the
             * EXC_RETURN is the one this SVC was taken with, so the frame type on return is the one
             * the hardware stacked. The flags are cleared as in vSystemCallEnter(): a deleter still
             * waiting for the call to end may claim the task outright now, and the park and the
             * claim settle between them who deletes it. */
            if( __atomic_load_n( &( pxMpuSettings->ulDeletePending ), __ATOMIC_RELAXED ) != 0UL )
            {
                pxMpuSettings->ulTaskFlags &= ( ~( portTASK_IN_APP_SYSTEM_CALL_FLAG | portTASK_WAIT_ABORTABLE_FLAG ) );
                pulSystemCallStack[ portOFFSET_TO_PC ] = ( uint32_t ) prvPortParkTaskForDelete;

                return ulLR;
            }

            pulTaskStack = pxMpuSettings->xSystemCallStackInfo.pulTaskStack;

            /* Hardware Saved Stack Frame Size upon Exception entry:
             * - No FPU: basic frame (R0-R3, R12, LR, PC, and xPSR) = 8 words.
             * - With FPU (lazy stacking): basic frame + S0–S15 + FPSCR + reserved word = 26 words.
             *
             * RP2350 fork: the size is the one the call was ENTERED with, not the one the exit SVC
             * stacked. The two differ when a task without FP context calls an implementation that uses
             * the FPU -- a single vpush in its prologue sets CONTROL.FPCA, and the exit SVC then stacks
             * 26 words. Copying those back would put them 18 words below the frame the task entered
             * with: 72 bytes of task stack per call, written by a handler, without a limit check. With
             * the entry size the copy lands exactly where the entry frame was, which the hardware
             * itself stacked under the task's PSPLIM, so no check is needed. The other way round
             * cannot happen: a call entered with an extended frame starts its implementation with
             * CONTROL.FPCA set, and only an exception return with a basic frame clears it. */
            #if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) )
            {
                if( ( pxMpuSettings->ulTaskFlags & portSYSTEM_CALL_EXTENDED_FRAME_FLAG ) != 0UL )
                {
                    /* Extended frame i.e. FPU in use. */
                    ulHardwareSavedExceptionFrameSize = 26;
                    __asm volatile (
                        " vpush {s0}         \n" /* Trigger lazy stacking. */
                        " vpop  {s0}         \n" /* Nullify the affect of the above instruction. */
                        ::: "memory"
                        );
                }
                else
                {
                    /* Standard frame i.e. FPU not in use. */
                    ulHardwareSavedExceptionFrameSize = 8;

                    if( ( ulLR & portEXC_RETURN_STACK_FRAME_TYPE_MASK ) == 0UL )
                    {
                        /* Entered without FP context, left with it. The task has no FP state to get
                         * back, so the implementation's is dropped: the lazy save the exit SVC armed is
                         * cancelled before anything triggers it -- it would write into the system call
                         * stack, possibly long after this task has left it -- and the return uses a
                         * basic frame, which clears CONTROL.FPCA again. The implementation's
                         * caller-saved FP registers stay in the register file, as after any function
                         * call. */
                        *( portFPCCR ) &= ~portFPCCR_LSPACT_MASK;
                        ulLR |= portEXC_RETURN_STACK_FRAME_TYPE_MASK;
                    }
                }
            }
            #else /* if ( ( configENABLE_FPU == 1 ) || ( configENABLE_MVE == 1 ) ) */
            {
                ulHardwareSavedExceptionFrameSize = 8;
            }
            #endif /* configENABLE_FPU || configENABLE_MVE */

            /* Make space on the task stack for the stack frame. */
            pulTaskStack = pulTaskStack - ulHardwareSavedExceptionFrameSize;

            /* Copy the stack frame. */
            prvPortCopyFrame( pulTaskStack, pulSystemCallStack, ulHardwareSavedExceptionFrameSize );

            /* Use the pulTaskStack in thread mode. */
            __asm volatile ( "msr psp, %0" : : "r" ( pulTaskStack ) );

            /* Return to the caller of the System Call entry point (i.e. the
             * caller of the MPU_<API>). */
            pulTaskStack[ portOFFSET_TO_PC ] = pxMpuSettings->xSystemCallStackInfo.ulLinkRegisterAtSystemCallEntry;
            /* Ensure that LR has a valid value.*/
            pulTaskStack[ portOFFSET_TO_LR ] = pxMpuSettings->xSystemCallStackInfo.ulLinkRegisterAtSystemCallEntry;

            /* Restore the PSPLIM register to what it was at the time of
             * system call entry. */
            #if ( portUSE_PSPLIM_REGISTER == 1 )
            {
                __asm volatile ( "msr psplim, %0" : : "r" ( pxMpuSettings->xSystemCallStackInfo.ulStackLimitRegisterAtSystemCallEntry ) );
            }
            #endif

            /* If the hardware used padding to force the stack pointer
             * to be double word aligned, set the stacked xPSR bit[9],
             * otherwise clear it. */
            if( ( pxMpuSettings->ulTaskFlags & portSTACK_FRAME_HAS_PADDING_FLAG ) == portSTACK_FRAME_HAS_PADDING_FLAG )
            {
                pulTaskStack[ portOFFSET_TO_PSR ] |= portPSR_STACK_PADDING_MASK;
            }
            else
            {
                pulTaskStack[ portOFFSET_TO_PSR ] &= ( ~portPSR_STACK_PADDING_MASK );
            }

            /* This is not NULL only for the duration of the system call. */
            pxMpuSettings->xSystemCallStackInfo.pulTaskStack = NULL;
            pxMpuSettings->ulTaskFlags &= ( ~portTASK_IN_APP_SYSTEM_CALL_FLAG );

            /* Drop the privilege before returning to the thread mode. */
            __asm volatile (
                " mrs r0, control     \n" /* Obtain current control value. */
                " movs r1, #1         \n" /* r1 = 1. */
                " orrs r0, r1         \n" /* Set nPRIV bit. */
                " msr control, r0     \n" /* Write back new control value. */
                ::: "r0", "r1", "memory"
                );
        }

        return ulLR;
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

    BaseType_t xPortIsTaskPrivileged( void ) /* PRIVILEGED_FUNCTION */
    {
        BaseType_t xTaskIsPrivileged = pdFALSE;
        const xMPU_SETTINGS * xTaskMpuSettings = xTaskGetMPUSettings( NULL ); /* Calling task's MPU settings. */

        if( ( xTaskMpuSettings->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) == portTASK_IS_PRIVILEGED_FLAG )
        {
            xTaskIsPrivileged = pdTRUE;
        }

        return xTaskIsPrivileged;
    }

#endif /* configENABLE_MPU == 1 */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* The size for creations made before the scheduler runs, when there is no calling task to hold it. */
    PRIVILEGED_DATA static uint32_t ulPortPreSchedulerChildSystemCallStackWords = 0UL;

/* The system call stack size, in words, for a task the calling task creates: its
 * xMPU_SETTINGS::ulChildSystemCallStackWords, or before the scheduler runs the value set from
 * main(), with 0 meaning configSYSTEM_CALL_STACK_SIZE. Called from pxPortInitialiseStack(), which runs
 * synchronously in the creator's context -- the same reasoning as the lineage stamp in
 * vPortStoreTaskMPUSettings(). */
    static uint32_t prvPortChildSystemCallStackWords( void ) PRIVILEGED_FUNCTION;

    static uint32_t prvPortChildSystemCallStackWords( void ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulWords = ulPortPreSchedulerChildSystemCallStackWords;

        if( xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED )
        {
            ulWords = xTaskGetMPUSettings( NULL )->ulChildSystemCallStackWords;
        }

        return ( ulWords != 0UL ) ? ulWords : ( uint32_t ) configSYSTEM_CALL_STACK_SIZE;
    }

    uint32_t ulPortSetChildSystemCallStackWords( uint32_t ulWords ) PRIVILEGED_FUNCTION;

    uint32_t ulPortSetChildSystemCallStackWords( uint32_t ulWords ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t * pulField = &ulPortPreSchedulerChildSystemCallStackWords;
        uint32_t ulPrevious;

        if( xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED )
        {
            pulField = &( xTaskGetMPUSettings( NULL )->ulChildSystemCallStackWords );
        }

        /* Only the calling task writes its own field and only it reads it, so neither a lock nor an
         * atomic is needed: the task may migrate between the two lines, but it stays the same task. */
        ulPrevious = *pulField;
        *pulField = ulWords;

        return ulPrevious;
    }

/* The ceiling for creations made before the scheduler runs. */
    PRIVILEGED_DATA static uint32_t ulPortPreSchedulerChildPriorityCeiling = 0UL;

/* The ceiling a task the calling task creates gets: its xMPU_SETTINGS::ulChildPriorityCeiling, or
 * before the scheduler runs the value set from main(). Called from vPortStoreTaskMPUSettings()'s
 * creation call, in the creator's context. */
    static uint32_t prvPortChildPriorityCeiling( void ) PRIVILEGED_FUNCTION;

    static uint32_t prvPortChildPriorityCeiling( void ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulCeiling = ulPortPreSchedulerChildPriorityCeiling;

        if( xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED )
        {
            ulCeiling = xTaskGetMPUSettings( NULL )->ulChildPriorityCeiling;
        }

        return ulCeiling;
    }

    uint32_t ulPortSetChildPriorityCeiling( uint32_t ulCeiling ) PRIVILEGED_FUNCTION;

    uint32_t ulPortSetChildPriorityCeiling( uint32_t ulCeiling ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t * pulField = &ulPortPreSchedulerChildPriorityCeiling;
        uint32_t ulPrevious;

        if( xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED )
        {
            pulField = &( xTaskGetMPUSettings( NULL )->ulChildPriorityCeiling );
        }

        /* The calling task's own field, as in ulPortSetChildSystemCallStackWords(). */
        ulPrevious = *pulField;
        *pulField = ulCeiling;

        return ulPrevious;
    }

    uint32_t ulPortGetPriorityCeiling( void ) PRIVILEGED_FUNCTION;

    uint32_t ulPortGetPriorityCeiling( void ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulCeiling = 0UL;

        if( xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED )
        {
            ulCeiling = xTaskGetMPUSettings( NULL )->ulPriorityCeiling;
        }

        return ulCeiling;
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

    StackType_t * pxPortInitialiseStack( StackType_t * pxTopOfStack,
                                         StackType_t * pxEndOfStack,
                                         TaskFunction_t pxCode,
                                         void * pvParameters,
                                         BaseType_t xRunPrivileged,
                                         xMPU_SETTINGS * xMPUSettings ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulIndex = 0;

        xMPUSettings->ulContext[ ulIndex ] = 0x04040404; /* r4. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x05050505; /* r5. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x06060606; /* r6. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x07070707; /* r7. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x08080808; /* r8. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x09090909; /* r9. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x10101010; /* r10. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x11111111; /* r11. */
        ulIndex++;

        #if portUSE_DCP_SAVE_RESTORE
        {
            /* DCP accumulator (PXMD/PYMD/REFD). PendSV_Handler() stores it between the task's
             * r4-r11 and the hardware-saved frame, so the initial context has to reserve the same
             * six words here. The values themselves are don't-care -- they are overwritten by the
             * first save -- but zero keeps a fresh task's coprocessor state defined. */
            uint32_t ulDcpWord;

            for( ulDcpWord = 0; ulDcpWord < portDCP_CONTEXT_SIZE; ulDcpWord++ )
            {
                xMPUSettings->ulContext[ ulIndex ] = 0x00000000;
                ulIndex++;
            }
        }
        #endif /* portUSE_DCP_SAVE_RESTORE */

        xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) pvParameters;            /* r0. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x01010101;                           /* r1. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x02020202;                           /* r2. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x03030303;                           /* r3. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = 0x12121212;                           /* r12. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) portTASK_RETURN_ADDRESS; /* LR. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) pxCode;                  /* PC. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = portINITIAL_XPSR;                     /* xPSR. */
        ulIndex++;

        #if ( configENABLE_TRUSTZONE == 1 )
        {
            xMPUSettings->ulContext[ ulIndex ] = portNO_SECURE_CONTEXT; /* xSecureContext. */
            ulIndex++;
        }
        #endif /* configENABLE_TRUSTZONE */
        xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) ( pxTopOfStack - 8 ); /* PSP with the hardware saved stack. */
        ulIndex++;
        xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) pxEndOfStack;         /* PSPLIM. */
        ulIndex++;

        if( xRunPrivileged == pdTRUE )
        {
            xMPUSettings->ulTaskFlags |= portTASK_IS_PRIVILEGED_FLAG;
            xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) portINITIAL_CONTROL_PRIVILEGED; /* CONTROL. */
            ulIndex++;
        }
        else
        {
            xMPUSettings->ulTaskFlags &= ( ~portTASK_IS_PRIVILEGED_FLAG );
            xMPUSettings->ulContext[ ulIndex ] = ( uint32_t ) portINITIAL_CONTROL_UNPRIVILEGED; /* CONTROL. */
            ulIndex++;
        }

        xMPUSettings->ulContext[ ulIndex ] = portINITIAL_EXC_RETURN; /* LR (EXC_RETURN). */
        ulIndex++;

        #if ( configUSE_MPU_WRAPPERS_V1 == 0 )
        {
            /* RP2350 fork: the system call stack is allocated here, and only for a task that can
             * actually raise a system call -- see xSYSTEM_CALL_STACK_INFO in portmacrocommon.h.
             *
             * "Only when it is still NULL" is not a micro-optimisation but required: this function is
             * also called by vTaskAllocateMPURegions() for a task that already exists (tasks.c), with
             * pxBottomOfStack NULL and this whole block running a second time. Allocating again there
             * would leak the first run. A fresh TCB arrives zeroed (every prvInitialiseNewTask() path
             * memsets it), so a NULL pointer here reliably means "not allocated yet".
             *
             * This function has no way to fail, so an allocation that comes back NULL leaves the task
             * without a system call stack: ulSystemCallStackWords stays 0 and vSystemCallEnter()
             * refuses every call rather than writing a frame through NULL. Whoever creates the task
             * can tell from the pointer and delete it before it first runs, which is how a creation
             * on an unprivileged task's behalf turns exhaustion into an error instead of a halt.
             *
             * A fresh run is filled with portSYSTEM_CALL_STACK_FILL_WORD, so that its high-water mark
             * can be read at any time and is taken when it is released (vPortFreeSystemCallStack()).
             * The fill byte repeats within the word, which is what lets memset() do it. */
            xMPUSettings->xSystemCallStackInfo.ulSystemCallStackUnusedWordsAtFree = UINT32_MAX;

            if( xRunPrivileged == pdFALSE )
            {
                if( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer == NULL )
                {
                    /* The size is the creator's choice (ulPortSetChildSystemCallStackWords()). */
                    const uint32_t ulWords = prvPortChildSystemCallStackWords();

                    xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer =
                        ( uint32_t * ) pvPortMalloc( ( size_t ) ulWords * sizeof( uint32_t ) );

                    if( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer != NULL )
                    {
                        xMPUSettings->xSystemCallStackInfo.ulSystemCallStackWords = ulWords;
                        ( void ) memset( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer,
                                         ( int ) ( portSYSTEM_CALL_STACK_FILL_WORD & 0xffUL ),
                                         ( size_t ) ulWords * sizeof( uint32_t ) );
                    }
                }
            }

            if( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer != NULL )
            {
                /* Ensure that the system call stack is double word aligned. */
                xMPUSettings->xSystemCallStackInfo.pulSystemCallStack =
                    &( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer[ xMPUSettings->xSystemCallStackInfo.ulSystemCallStackWords - 1UL ] );
                xMPUSettings->xSystemCallStackInfo.pulSystemCallStack = ( uint32_t * ) ( ( uint32_t ) ( xMPUSettings->xSystemCallStackInfo.pulSystemCallStack ) &
                                                                                         ( uint32_t ) ( ~( portBYTE_ALIGNMENT_MASK ) ) );

                xMPUSettings->xSystemCallStackInfo.pulSystemCallStackLimit = &( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackBuffer[ 0 ] );
                xMPUSettings->xSystemCallStackInfo.pulSystemCallStackLimit = ( uint32_t * ) ( ( ( uint32_t ) ( xMPUSettings->xSystemCallStackInfo.pulSystemCallStackLimit ) +
                                                                                                ( uint32_t ) ( portBYTE_ALIGNMENT - 1 ) ) &
                                                                                              ( uint32_t ) ( ~( portBYTE_ALIGNMENT_MASK ) ) );
            }
            else
            {
                /* A privileged task: no SVC path, so no stack and nothing to point at. */
                xMPUSettings->xSystemCallStackInfo.pulSystemCallStack = NULL;
                xMPUSettings->xSystemCallStackInfo.pulSystemCallStackLimit = NULL;
            }

            /* This is not NULL only for the duration of a system call. */
            xMPUSettings->xSystemCallStackInfo.pulTaskStack = NULL;
        }
        #endif /* configUSE_MPU_WRAPPERS_V1 == 0 */

        return &( xMPUSettings->ulContext[ ulIndex ] );
    }

#else /* configENABLE_MPU */

    StackType_t * pxPortInitialiseStack( StackType_t * pxTopOfStack,
                                         StackType_t * pxEndOfStack,
                                         TaskFunction_t pxCode,
                                         void * pvParameters ) /* PRIVILEGED_FUNCTION */
    {
        /* Simulate the stack frame as it would be created by a context switch
         * interrupt. */
        #if ( portPRELOAD_REGISTERS == 0 )
        {
            pxTopOfStack--;                                          /* Offset added to account for the way the MCU uses the stack on entry/exit of interrupts. */
            *pxTopOfStack = portINITIAL_XPSR;                        /* xPSR. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) pxCode;                  /* PC. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) portTASK_RETURN_ADDRESS; /* LR. */
            pxTopOfStack -= 5;                                       /* R12, R3, R2 and R1. */
            *pxTopOfStack = ( StackType_t ) pvParameters;            /* R0. */
            pxTopOfStack -= 9;                                       /* R11..R4, EXC_RETURN. */
            *pxTopOfStack = portINITIAL_EXC_RETURN;
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) pxEndOfStack; /* Slot used to hold this task's PSPLIM value. */

            #if ( configENABLE_TRUSTZONE == 1 )
            {
                pxTopOfStack--;
                *pxTopOfStack = portNO_SECURE_CONTEXT; /* Slot used to hold this task's xSecureContext value. */
            }
            #endif /* configENABLE_TRUSTZONE */
        }
        #else /* portPRELOAD_REGISTERS */
        {
            pxTopOfStack--;                                          /* Offset added to account for the way the MCU uses the stack on entry/exit of interrupts. */
            *pxTopOfStack = portINITIAL_XPSR;                        /* xPSR. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) pxCode;                  /* PC. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) portTASK_RETURN_ADDRESS; /* LR. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x12121212UL;            /* R12. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x03030303UL;            /* R3. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x02020202UL;            /* R2. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x01010101UL;            /* R1. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) pvParameters;            /* R0. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x11111111UL;            /* R11. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x10101010UL;            /* R10. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x09090909UL;            /* R09. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x08080808UL;            /* R08. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x07070707UL;            /* R07. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x06060606UL;            /* R06. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x05050505UL;            /* R05. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) 0x04040404UL;            /* R04. */
            pxTopOfStack--;
            *pxTopOfStack = portINITIAL_EXC_RETURN;                  /* EXC_RETURN. */
            pxTopOfStack--;
            *pxTopOfStack = ( StackType_t ) pxEndOfStack;            /* Slot used to hold this task's PSPLIM value. */

            #if ( configENABLE_TRUSTZONE == 1 )
            {
                pxTopOfStack--;
                *pxTopOfStack = portNO_SECURE_CONTEXT; /* Slot used to hold this task's xSecureContext value. */
            }
            #endif /* configENABLE_TRUSTZONE */
        }
        #endif /* portPRELOAD_REGISTERS */

        return pxTopOfStack;
    }

#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

#if ( LIB_PICO_MULTICORE == 1 ) && ( configSUPPORT_PICO_SYNC_INTEROP == 1 || configNUMBER_OF_CORES > 1)
    portHOT_FUNCTION( prvDoorbellInterruptHandler )
    static void prvDoorbellInterruptHandler()
    {
        if (cDoorbellNum >= 0 && multicore_doorbell_is_set_current_core(cDoorbellNum))
        {
            multicore_doorbell_clear_current_core(cDoorbellNum);
            #if ( configNUMBER_OF_CORES != 1 )
                portYIELD_FROM_ISR( pdTRUE );
            #elif ( configSUPPORT_PICO_SYNC_INTEROP == 1 )
                uint32_t ulSave = spin_lock_blocking( pxCrossCoreSpinLock );
                uint32_t ulMask = ulCrossCoreLockMask;
                ulCrossCoreLockMask = 0;
                spin_unlock( pxCrossCoreSpinLock, ulSave );

                /* Notify the waiters of every lock the other core flagged. prvPortSyncNotify()
                 * expects to be entered holding that lock and leaves it released. The mask carries
                 * lock *numbers*, so there is no lock_core to filter on here — NULL wakes every
                 * waiter on every list of the lock, the conservative choice: the SDK's callers all
                 * re-check under the lock. */
                while( ulMask != 0 )
                {
                    uint32_t ulLockNum = ( uint32_t ) __builtin_ctz( ulMask );
                    spin_lock_t * pxSpinLock = spin_lock_instance( ulLockNum );

                    ulMask &= ~( 1u << ulLockNum );
                    prvPortSyncNotify( pxSpinLock, ulLockNum, NULL, spin_lock_blocking( pxSpinLock ) );
                }
            #endif /* configNUMBER_OF_CORES != 1 */
        }
    }
#endif /* ( LIB_PICO_MULTICORE == 1 ) && ( configSUPPORT_PICO_SYNC_INTEROP == 1 || configNUMBER_OF_CORES > 1) */

#if ( configNUMBER_OF_CORES > 1 )
    static BaseType_t xPortStartSchedulerOnCore( void ) /* PRIVILEGED_FUNCTION */
    {
        /* An application can install FreeRTOS interrupt handlers in one of the
         * following ways:
         * 1. Direct Routing - Install the functions SVC_Handler and PendSV_Handler
         *    for SVCall and PendSV interrupts respectively.
         * 2. Indirect Routing - Install separate handlers for SVCall and PendSV
         *    interrupts and route program control from those handlers to
         *    SVC_Handler and PendSV_Handler functions.
         *
         * Applications that use Indirect Routing must set
         * configCHECK_HANDLER_INSTALLATION to 0 in their FreeRTOSConfig.h. Direct
         * routing, which is validated here when configCHECK_HANDLER_INSTALLATION
         * is 1, should be preferred when possible. */
        #if ( configCHECK_HANDLER_INSTALLATION == 1 && configUSE_DYNAMIC_EXCEPTION_HANDLERS == 0)
        {
            const portISR_t * const pxVectorTable = portSCB_VTOR_REG;

            /* Validate that the application has correctly installed the FreeRTOS
             * handlers for SVCall and PendSV interrupts. We do not check the
             * installation of the SysTick handler because the application may
             * choose to drive the RTOS tick using a timer other than the SysTick
             * timer by overriding the weak function vPortSetupTimerInterrupt().
             *
             * Assertion failures here indicate incorrect installation of the
             * FreeRTOS handlers. For help installing the FreeRTOS handlers, see
             * https://www.FreeRTOS.org/FAQHelp.html.
             *
             * Systems with a configurable address for the interrupt vector table
             * can also encounter assertion failures or even system faults here if
             * VTOR is not set correctly to point to the application's vector table. */
            configASSERT( pxVectorTable[ portVECTOR_INDEX_SVC ] == SVC_Handler );
            configASSERT( pxVectorTable[ portVECTOR_INDEX_PENDSV ] == PendSV_Handler );
        }
        #endif /* configCHECK_HANDLER_INSTALLATION */

        #if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) )
        {
            volatile uint32_t ulImplementedPrioBits = 0;
            volatile uint8_t ucMaxPriorityValue;

            /* Determine the maximum priority from which ISR safe FreeRTOS API
             * functions can be called. ISR safe functions are those that end in
             * "FromISR". FreeRTOS maintains separate thread and ISR API functions to
             * ensure interrupt entry is as fast and simple as possible.
             *
             * First, determine the number of priority bits available. Write to all
             * possible bits in the priority setting for SVCall. */
            portNVIC_SHPR2_REG = 0xFF000000;

            /* Read the value back to see how many bits stuck. */
            ucMaxPriorityValue = ( uint8_t ) ( ( portNVIC_SHPR2_REG & 0xFF000000 ) >> 24 );

            /* Use the same mask on the maximum system call priority. */
            ucMaxSysCallPriority = configMAX_SYSCALL_INTERRUPT_PRIORITY & ucMaxPriorityValue;

            /* Check that the maximum system call priority is nonzero after
             * accounting for the number of priority bits supported by the
             * hardware. A priority of 0 is invalid because setting the BASEPRI
             * register to 0 unmasks all interrupts, and interrupts with priority 0
             * cannot be masked using BASEPRI.
             * See https://www.FreeRTOS.org/RTOS-Cortex-M3-M4.html */
            configASSERT( ucMaxSysCallPriority );

            /* Check that the bits not implemented in hardware are zero in
             * configMAX_SYSCALL_INTERRUPT_PRIORITY. */
            configASSERT( ( configMAX_SYSCALL_INTERRUPT_PRIORITY & ( uint8_t ) ( ~( uint32_t ) ucMaxPriorityValue ) ) == 0U );

            /* Calculate the maximum acceptable priority group value for the number
             * of bits read back. */
            while( ( ucMaxPriorityValue & portTOP_BIT_OF_BYTE ) == portTOP_BIT_OF_BYTE )
            {
                ulImplementedPrioBits++;
                ucMaxPriorityValue <<= ( uint8_t ) 0x01;
            }

            if( ulImplementedPrioBits == 8 )
            {
                /* When the hardware implements 8 priority bits, there is no way for
                 * the software to configure PRIGROUP to not have sub-priorities. As
                 * a result, the least significant bit is always used for sub-priority
                 * and there are 128 preemption priorities and 2 sub-priorities.
                 *
                 * This may cause some confusion in some cases - for example, if
                 * configMAX_SYSCALL_INTERRUPT_PRIORITY is set to 5, both 5 and 4
                 * priority interrupts will be masked in Critical Sections as those
                 * are at the same preemption priority. This may appear confusing as
                 * 4 is higher (numerically lower) priority than
                 * configMAX_SYSCALL_INTERRUPT_PRIORITY and therefore, should not
                 * have been masked. Instead, if we set configMAX_SYSCALL_INTERRUPT_PRIORITY
                 * to 4, this confusion does not happen and the behaviour remains the same.
                 *
                 * The following assert ensures that the sub-priority bit in the
                 * configMAX_SYSCALL_INTERRUPT_PRIORITY is clear to avoid the above mentioned
                 * confusion. */
                configASSERT( ( configMAX_SYSCALL_INTERRUPT_PRIORITY & 0x1U ) == 0U );
                ulMaxPRIGROUPValue = 0;
            }
            else
            {
                ulMaxPRIGROUPValue = portMAX_PRIGROUP_BITS - ulImplementedPrioBits;
            }

            /* Shift the priority group value back to its position within the AIRCR
             * register. */
            ulMaxPRIGROUPValue <<= portPRIGROUP_SHIFT;
            ulMaxPRIGROUPValue &= portPRIORITY_GROUP_MASK;
        }
        #endif /* #if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) ) */

        #if ( configENABLE_MPU == 1 )
        {
            /* Setup the Memory Protection Unit (MPU). */
            prvSetupMPU();
        }
        #endif /* configENABLE_MPU */

        if( ucPrimaryCoreNum == get_core_num() )
        {
            /* Start the timer that generates the tick ISR.  Interrupts are disabled
             * here already. */
            vPortSetupTimerInterrupt();

            /* Make PendSV and SysTick the lowest priority interrupts, and make SVCall
             * the highest priority. */
            portNVIC_SHPR3_REG |= portNVIC_SYSTICK_PRI;
            #if ( configUSE_DYNAMIC_EXCEPTION_HANDLERS == 1 )
                exception_set_exclusive_handler( SYSTICK_EXCEPTION, SysTick_Handler );
            #endif
        }
        /* Make PendSV and SysTick the lowest priority interrupts, and make SVCall
         * the highest priority. */
        portNVIC_SHPR3_REG |= portNVIC_PENDSV_PRI;
        portNVIC_SHPR2_REG = 0;

        #if ( configUSE_DYNAMIC_EXCEPTION_HANDLERS == 1 )
        exception_set_exclusive_handler( PENDSV_EXCEPTION, PendSV_Handler );
        exception_set_exclusive_handler( SVCALL_EXCEPTION, SVC_Handler );
        #endif

        /* Initialize the critical nesting count ready for the first task. */
        ulCriticalNestings[portGET_CORE_ID()] = 0;

        /* Install Doorbell handler to receive interrupt from other core */
        uint32_t irq_num = multicore_doorbell_irq_num(cDoorbellNum);
        irq_set_priority( irq_num, portMIN_INTERRUPT_PRIORITY );
        irq_set_exclusive_handler( irq_num, prvDoorbellInterruptHandler );
        irq_set_enabled( irq_num, 1 );

        #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )
        {
            xSchedulerRunning = pdTRUE;
        }
        #endif /* ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) ) */

        /* Start the first task. */
        vStartFirstTask();

        /* Should never get here as the tasks will now be executing. Call the task
         * exit error function to prevent compiler warnings about a static function
         * not being called in the case that the application writer overrides this
         * functionality by defining configTASK_RETURN_ADDRESS. Call
         * vTaskSwitchContext() so link time optimization does not remove the
         * symbol. */
        vTaskSwitchContext( portGET_CORE_ID() );
        prvTaskExitError();

        /* Should not get here. */
        return 0;
    }

    static void prvDisableInterruptsAndPortStartSchedulerOnCore( void )
    {
        portDISABLE_INTERRUPTS();
        xPortStartSchedulerOnCore();
    }

    BaseType_t xPortStartScheduler( void )
    {
        configASSERT( ucPrimaryCoreNum == INVALID_PRIMARY_CORE_NUM );

        /* No one else should use these! */
        spin_lock_claim( configSMP_SPINLOCK_0 );
        spin_lock_claim( configSMP_SPINLOCK_1 );

        // claim same number of both cores for simplicity
        cDoorbellNum = (int8_t)multicore_doorbell_claim_unused(0b11, true);
        multicore_doorbell_clear_current_core(cDoorbellNum);
        multicore_doorbell_clear_other_core(cDoorbellNum);

        ucPrimaryCoreNum = configTICK_CORE;
        configASSERT( get_core_num() == 0 ); /* we must be started on core 0 */
        multicore_reset_core1();
        multicore_launch_core1( prvDisableInterruptsAndPortStartSchedulerOnCore );
        xPortStartSchedulerOnCore();

        /* Should not get here! */
        return 0;
    }

#else /* if ( configNUMBER_OF_CORES != 1 ) */
    BaseType_t xPortStartScheduler( void ) /* PRIVILEGED_FUNCTION */
    {
        /* An application can install FreeRTOS interrupt handlers in one of the
         * following ways:
         * 1. Direct Routing - Install the functions SVC_Handler and PendSV_Handler
         *    for SVCall and PendSV interrupts respectively.
         * 2. Indirect Routing - Install separate handlers for SVCall and PendSV
         *    interrupts and route program control from those handlers to
         *    SVC_Handler and PendSV_Handler functions.
         *
         * Applications that use Indirect Routing must set
         * configCHECK_HANDLER_INSTALLATION to 0 in their FreeRTOSConfig.h. Direct
         * routing, which is validated here when configCHECK_HANDLER_INSTALLATION
         * is 1, should be preferred when possible. */
        #if ( configCHECK_HANDLER_INSTALLATION == 1 && configUSE_DYNAMIC_EXCEPTION_HANDLERS == 0)
        {
            const portISR_t * const pxVectorTable = portSCB_VTOR_REG;

            /* Validate that the application has correctly installed the FreeRTOS
             * handlers for SVCall and PendSV interrupts. We do not check the
             * installation of the SysTick handler because the application may
             * choose to drive the RTOS tick using a timer other than the SysTick
             * timer by overriding the weak function vPortSetupTimerInterrupt().
             *
             * Assertion failures here indicate incorrect installation of the
             * FreeRTOS handlers. For help installing the FreeRTOS handlers, see
             * https://www.FreeRTOS.org/FAQHelp.html.
             *
             * Systems with a configurable address for the interrupt vector table
             * can also encounter assertion failures or even system faults here if
             * VTOR is not set correctly to point to the application's vector table. */
            configASSERT( pxVectorTable[ portVECTOR_INDEX_SVC ] == SVC_Handler );
            configASSERT( pxVectorTable[ portVECTOR_INDEX_PENDSV ] == PendSV_Handler );
        }
        #endif /* configCHECK_HANDLER_INSTALLATION */

        #if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) )
        {
            volatile uint32_t ulImplementedPrioBits = 0;
            volatile uint8_t ucMaxPriorityValue;

            /* Determine the maximum priority from which ISR safe FreeRTOS API
             * functions can be called. ISR safe functions are those that end in
             * "FromISR". FreeRTOS maintains separate thread and ISR API functions to
             * ensure interrupt entry is as fast and simple as possible.
             *
             * First, determine the number of priority bits available. Write to all
             * possible bits in the priority setting for SVCall. */
            portNVIC_SHPR2_REG = 0xFF000000;

            /* Read the value back to see how many bits stuck. */
            ucMaxPriorityValue = ( uint8_t ) ( ( portNVIC_SHPR2_REG & 0xFF000000 ) >> 24 );

            /* Use the same mask on the maximum system call priority. */
            ucMaxSysCallPriority = configMAX_SYSCALL_INTERRUPT_PRIORITY & ucMaxPriorityValue;

            /* Check that the maximum system call priority is nonzero after
             * accounting for the number of priority bits supported by the
             * hardware. A priority of 0 is invalid because setting the BASEPRI
             * register to 0 unmasks all interrupts, and interrupts with priority 0
             * cannot be masked using BASEPRI.
             * See https://www.FreeRTOS.org/RTOS-Cortex-M3-M4.html */
            configASSERT( ucMaxSysCallPriority );

            /* Check that the bits not implemented in hardware are zero in
             * configMAX_SYSCALL_INTERRUPT_PRIORITY. */
            configASSERT( ( configMAX_SYSCALL_INTERRUPT_PRIORITY & ( uint8_t ) ( ~( uint32_t ) ucMaxPriorityValue ) ) == 0U );

            /* Calculate the maximum acceptable priority group value for the number
             * of bits read back. */
            while( ( ucMaxPriorityValue & portTOP_BIT_OF_BYTE ) == portTOP_BIT_OF_BYTE )
            {
                ulImplementedPrioBits++;
                ucMaxPriorityValue <<= ( uint8_t ) 0x01;
            }

            if( ulImplementedPrioBits == 8 )
            {
                /* When the hardware implements 8 priority bits, there is no way for
                 * the software to configure PRIGROUP to not have sub-priorities. As
                 * a result, the least significant bit is always used for sub-priority
                 * and there are 128 preemption priorities and 2 sub-priorities.
                 *
                 * This may cause some confusion in some cases - for example, if
                 * configMAX_SYSCALL_INTERRUPT_PRIORITY is set to 5, both 5 and 4
                 * priority interrupts will be masked in Critical Sections as those
                 * are at the same preemption priority. This may appear confusing as
                 * 4 is higher (numerically lower) priority than
                 * configMAX_SYSCALL_INTERRUPT_PRIORITY and therefore, should not
                 * have been masked. Instead, if we set configMAX_SYSCALL_INTERRUPT_PRIORITY
                 * to 4, this confusion does not happen and the behaviour remains the same.
                 *
                 * The following assert ensures that the sub-priority bit in the
                 * configMAX_SYSCALL_INTERRUPT_PRIORITY is clear to avoid the above mentioned
                 * confusion. */
                configASSERT( ( configMAX_SYSCALL_INTERRUPT_PRIORITY & 0x1U ) == 0U );
                ulMaxPRIGROUPValue = 0;
            }
            else
            {
                ulMaxPRIGROUPValue = portMAX_PRIGROUP_BITS - ulImplementedPrioBits;
            }

            /* Shift the priority group value back to its position within the AIRCR
             * register. */
            ulMaxPRIGROUPValue <<= portPRIGROUP_SHIFT;
            ulMaxPRIGROUPValue &= portPRIORITY_GROUP_MASK;
        }
        #endif /* #if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) ) */

        /* Make PendSV and SysTick the lowest priority interrupts, and make SVCall
         * the highest priority. */
        portNVIC_SHPR3_REG |= portNVIC_PENDSV_PRI;
        portNVIC_SHPR3_REG |= portNVIC_SYSTICK_PRI;
        portNVIC_SHPR2_REG = 0;

        #if ( configENABLE_MPU == 1 )
        {
            /* Setup the Memory Protection Unit (MPU). */
            prvSetupMPU();
        }
        #endif /* configENABLE_MPU */

        #if ( configUSE_DYNAMIC_EXCEPTION_HANDLERS == 1 )
        {
            exception_set_exclusive_handler(PENDSV_EXCEPTION, PendSV_Handler);
            exception_set_exclusive_handler(SYSTICK_EXCEPTION, SysTick_Handler);
            exception_set_exclusive_handler(SVCALL_EXCEPTION, SVC_Handler);
        }
        #endif


        /* Start the timer that generates the tick ISR. Interrupts are disabled
         * here already. */
        vPortSetupTimerInterrupt();

        /* Initialize the critical nesting count ready for the first task. */
        ulCriticalNesting = 0;

        #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )
        {
            xSchedulerRunning = pdTRUE;
        }
        #endif /* ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) ) */

        ucPrimaryCoreNum = get_core_num();
        #if ( LIB_PICO_MULTICORE == 1 )
            #if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )
                // claim same number of both cores for simplicity
                cDoorbellNum = (int8_t) multicore_doorbell_claim_unused(0b11, true);
                multicore_doorbell_clear_current_core(cDoorbellNum);
                multicore_doorbell_clear_other_core(cDoorbellNum);
                uint32_t irq_num = multicore_doorbell_irq_num(cDoorbellNum);
                irq_set_priority( irq_num, portMIN_INTERRUPT_PRIORITY );
                irq_set_exclusive_handler( irq_num, prvDoorbellInterruptHandler );
                irq_set_enabled( irq_num, 1 );
            #endif
        #endif

        /* Start the first task. */
        vStartFirstTask();

        /* Should never get here as the tasks will now be executing. Call the task
         * exit error function to prevent compiler warnings about a static function
         * not being called in the case that the application writer overrides this
         * functionality by defining configTASK_RETURN_ADDRESS. Call
         * vTaskSwitchContext() so link time optimization does not remove the
         * symbol. */
        vTaskSwitchContext();
        prvTaskExitError();

        /* Should not get here. */
        return 0;
    }
#endif /* if ( configNUMBER_OF_CORES > 1 ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* Return an unprivileged task's system call stack to the privileged heap. Reached from
 * portCLEAN_UP_TCB(), i.e. as prvDeleteTCB()'s first action -- the one point at which the task is
 * provably gone, long after it stopped executing. A privileged task has none and this is a no-op for
 * it. Idempotent: the pointer is cleared, so a second call finds nothing.
 *
 * The declaration carries PRIVILEGED_FUNCTION, which portmacro.h cannot: it is parsed from
 * portable.h, before mpu_wrappers.h has defined that macro. Unlike vPortCleanUpTCB() below -- whose
 * override may live in unprivileged text -- this one is the port's own and belongs in privileged
 * flash; mpu_text_report.cmake fails the link otherwise. */
void vPortFreeSystemCallStack( void * pxTCB ) PRIVILEGED_FUNCTION;

void vPortFreeSystemCallStack( void * pxTCB ) /* PRIVILEGED_FUNCTION */
{
    xMPU_SETTINGS * pxSettings = xTaskGetMPUSettings( ( TaskHandle_t ) pxTCB );
    uint32_t ulUnused = 0UL;

    if( pxSettings->xSystemCallStackInfo.pulSystemCallStackBuffer != NULL )
    {
        /* The high-water mark, kept in the TCB for the consumer's hook, which runs after this
         * (portCLEAN_UP_TCB()). The run grows downwards from its top, so the words never reached
         * are the ones from index 0 upwards. */
        while( ( ulUnused < pxSettings->xSystemCallStackInfo.ulSystemCallStackWords ) &&
               ( pxSettings->xSystemCallStackInfo.pulSystemCallStackBuffer[ ulUnused ] == portSYSTEM_CALL_STACK_FILL_WORD ) )
        {
            ulUnused++;
        }

        pxSettings->xSystemCallStackInfo.ulSystemCallStackUnusedWordsAtFree = ulUnused;

        vPortFree( pxSettings->xSystemCallStackInfo.pulSystemCallStackBuffer );

        pxSettings->xSystemCallStackInfo.pulSystemCallStackBuffer = NULL;
        pxSettings->xSystemCallStackInfo.ulSystemCallStackWords = 0UL;
        pxSettings->xSystemCallStackInfo.pulSystemCallStack = NULL;
        pxSettings->xSystemCallStackInfo.pulSystemCallStackLimit = NULL;
    }
}
/*-----------------------------------------------------------*/

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

#ifdef portCLEAN_UP_TCB_HOOK

/* Weak default for the per-task cleanup hook declared in portmacro.h, so a consumer with nothing to
 * release when a task dies links without providing one. An override need not sit in
 * privileged flash -- privileged code may execute the unprivileged text region. */
__attribute__( ( weak ) ) void vPortCleanUpTCB( void * pxTCB,
                                                uint32_t ulSerial,
                                                void * const * pvTlsPointers,
                                                BaseType_t xPrivileged ) /* PRIVILEGED_FUNCTION */
{
    ( void ) pxTCB;
    ( void ) ulSerial;
    ( void ) pvTlsPointers;
    ( void ) xPrivileged;
}
/*-----------------------------------------------------------*/

#endif /* portCLEAN_UP_TCB_HOOK */

void vPortEndScheduler( void ) /* PRIVILEGED_FUNCTION */
{
    /* Not implemented in ports where there is nothing to return to.
     * Artificially force an assert. */
    configASSERT( portGET_CORE_ID() == 1000UL );
}
/*-----------------------------------------------------------*/

#if ( configENABLE_MPU == 1 )

/* Reports whether the task's own configurable regions already cover [ ulStackStart, ulStackEnd ]
 * with read/write access.
 *
 * The write permission matters: a stack covered only by a read-only region is not covered at all,
 * and dropping its own region would fault on the first push. Device memory is excluded -- a stack 
 * there is a configuration error, not something to silently accept.
 *
 * The masks mirror what the region loop below does to the same values, so the test sees the region
 * as the MPU will: RBAR rounds the base down, RLAR rounds the limit down. */
    static BaseType_t prvStackIsCoveredByTaskRegion( const struct xMEMORY_REGION * const xRegions,
                                                     uint32_t ulStackStart,
                                                     uint32_t ulStackEnd ) PRIVILEGED_FUNCTION;

    static BaseType_t prvStackIsCoveredByTaskRegion( const struct xMEMORY_REGION * const xRegions,
                                                     uint32_t ulStackStart,
                                                     uint32_t ulStackEnd )
    {
        BaseType_t xCovered = pdFALSE;
        uint32_t ulRegionBase, ulRegionLimit;
        int32_t lIndex;

        if( xRegions != NULL )
        {
            for( lIndex = 0; lIndex < ( int32_t ) portNUM_CONFIGURABLE_REGIONS; lIndex++ )
            {
                if( xRegions[ lIndex ].ulLengthInBytes == 0UL )
                {
                    continue;
                }

                if( ( xRegions[ lIndex ].ulParameters & ( tskMPU_REGION_READ_ONLY | tskMPU_REGION_DEVICE_MEMORY ) ) != 0UL )
                {
                    continue;
                }

                ulRegionBase = ( ( uint32_t ) xRegions[ lIndex ].pvBaseAddress ) & portMPU_RBAR_ADDRESS_MASK;
                ulRegionLimit = ( ( uint32_t ) xRegions[ lIndex ].pvBaseAddress + xRegions[ lIndex ].ulLengthInBytes - 1 ) & portMPU_RLAR_ADDRESS_MASK;

                if( ( ulStackStart >= ulRegionBase ) && ( ulStackEnd <= ulRegionLimit ) )
                {
                    xCovered = pdTRUE;
                    break;
                }
            }
        }

        return xCovered;
    }
/*-----------------------------------------------------------*/

/* Never reset and never reused; see xMPU_SETTINGS in portmacrocommon.h for why a wrapping counter
 * would be the one failure mode that matters. At one task per millisecond -- far beyond anything
 * this port sees -- wrapping would take seven weeks of continuous task creation. */
    PRIVILEGED_DATA static uint32_t ulNextTaskSerial = 0;

/* The source of xMPU_SETTINGS::ulRegionGeneration. Starts above 0, which no core's MPU is recorded as
 * holding, and only counts up -- the same argument as for the serial above. */
    PRIVILEGED_DATA static uint32_t ulNextRegionGeneration = 0;

    #if ( ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )

/* Head of the list of every task's settings, see xMPU_SETTINGS::pxNextTaskSettings. Changed and
 * walked only inside a critical section. */
        PRIVILEGED_DATA static xMPU_SETTINGS * pxPortTaskSettingsList = NULL;

    #endif

    void vPortStoreTaskMPUSettings( xMPU_SETTINGS * xMPUSettings,
                                    const struct xMEMORY_REGION * const xRegions,
                                    StackType_t * pxBottomOfStack,
                                    configSTACK_DEPTH_TYPE uxStackDepth )
    {
        uint32_t ulRegionStartAddress, ulRegionEndAddress, ulRegionNumber;
        int32_t lIndex = 0;

        /* RP2350 fork: the regions are encoded here first, checked, and only then stored -- see the
         * end of the function. */
        MPURegionSettings_t xNewRegions[ portTOTAL_NUM_REGIONS ];

        #if defined( __ARMCC_VERSION )

            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __privileged_sram_start__;
            extern uint32_t * __privileged_sram_end__;
        #else
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __privileged_sram_start__[];
            extern uint32_t __privileged_sram_end__[];
        #endif /* defined( __ARMCC_VERSION ) */

        /* RP2350 fork: the creation call encodes the stack region below; any later call keeps it. */
        if( uxStackDepth == 0 )
        {
            xNewRegions[ 0 ] = xMPUSettings->xRegionsSettings[ 0 ];
        }

        /* Setup MAIR0. */
        xMPUSettings->ulMAIR0 = ( ( portMPU_NORMAL_MEMORY_BUFFERABLE_CACHEABLE << portMPU_MAIR_ATTR0_POS ) & portMPU_MAIR_ATTR0_MASK );
        xMPUSettings->ulMAIR0 |= ( ( portMPU_DEVICE_MEMORY_nGnRE << portMPU_MAIR_ATTR1_POS ) & portMPU_MAIR_ATTR1_MASK );

        /* This function is called automatically when the task is created - in
         * which case the stack region parameters will be valid. At all other
         * times the stack parameters will not be valid and it is assumed that
         * the stack region has already been configured. */
        if( uxStackDepth > 0 )
        {
            /* The creation call, and the only one: stamp the task's lineage here. We run in the
             * creating task's context -- prvInitialiseNewTask() calls us synchronously -- so the
             * current TCB is the parent by definition. Before the scheduler has run there is no
             * current TCB and the parent serial stays 0. The counter is atomic rather than guarded
             * by a critical section because that is all it needs: two cores may create tasks at the
             * same time, and the only requirement is that no two tasks get the same number. */
            const xMPU_SETTINGS * pxParentSettings = NULL;

            xMPUSettings->ulTaskSerial = __atomic_add_fetch( &ulNextTaskSerial, 1UL, __ATOMIC_RELAXED );

            #if ( configUSE_MPU_WRAPPERS_V1 == 0 )
                xMPUSettings->ulDeletePending = 0UL;
                xMPUSettings->ulPriorityCeiling = prvPortChildPriorityCeiling();
            #endif

            if( xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED )
            {
                pxParentSettings = xTaskGetMPUSettings( NULL );
            }

            xMPUSettings->ulParentSerial = ( pxParentSettings != NULL ) ? pxParentSettings->ulTaskSerial : 0UL;

            #if ( ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )
            {
                /* The child starts with what its creator could reach. Here and not after the create
                 * call returns: the task is not on a ready list yet, whereas on two cores it can be
                 * running before xTaskCreate*() is back -- a grant after that is one the child may
                 * already have needed. A privileged creator holds an empty list (the wrappers grant
                 * only unprivileged tasks), so this adds nothing there. The wrapper still grants the
                 * child its own index once the create returns.
                 *
                 * Copy and link share one critical section with every revocation
                 * (vPortRevokeAccessToKernelObjectFromAllTasks()): a slot freed before it is gone
                 * from the creator's list and so from the copy, one freed after it finds the child on
                 * the list. Without the link the child would be in neither place the revocation looks
                 * until its create wrapper stores it in the kernel object pool. */
                taskENTER_CRITICAL();
                {
                    if( pxParentSettings != NULL )
                    {
                        ( void ) memcpy( xMPUSettings->ulAccessControlList, pxParentSettings->ulAccessControlList, sizeof( xMPUSettings->ulAccessControlList ) );
                    }

                    xMPUSettings->pxNextTaskSettings = pxPortTaskSettingsList;
                    pxPortTaskSettingsList = xMPUSettings;
                }
                taskEXIT_CRITICAL();
            }
            #endif

            ulRegionStartAddress = ( uint32_t ) pxBottomOfStack;
            ulRegionEndAddress = ( uint32_t ) pxBottomOfStack + ( uxStackDepth * ( configSTACK_DEPTH_TYPE ) sizeof( StackType_t ) ) - 1;

            /* If the stack is within the privileged SRAM, do not protect it
             * using a separate MPU region. This is needed because privileged
             * SRAM is already protected using an MPU region and ARMv8-M does
             * not allow overlapping MPU regions.
             *
             * The same applies when one of the task's own configurable regions 
             * already covers the stack -- see prvStackIsCoveredByTaskRegion()
             * above for why that is the normal case rather than an exotic one. */
            if( ( ( ulRegionStartAddress >= ( uint32_t ) __privileged_sram_start__ ) &&
                  ( ulRegionEndAddress <= ( uint32_t ) __privileged_sram_end__ ) ) ||
                ( prvStackIsCoveredByTaskRegion( xRegions, ulRegionStartAddress, ulRegionEndAddress ) != pdFALSE ) )
            {
                xNewRegions[ 0 ].ulRBAR = 0;
                xNewRegions[ 0 ].ulRLAR = 0;
            }
            else
            {
                /* Define the region that allows access to the stack. */
                ulRegionStartAddress &= portMPU_RBAR_ADDRESS_MASK;
                ulRegionEndAddress &= portMPU_RLAR_ADDRESS_MASK;

                xNewRegions[ 0 ].ulRBAR = ( ulRegionStartAddress ) |
                                                             ( portMPU_REGION_NON_SHAREABLE ) |
                                                             ( portMPU_REGION_READ_WRITE ) |
                                                             ( portMPU_REGION_EXECUTE_NEVER );

                xNewRegions[ 0 ].ulRLAR = ( ulRegionEndAddress ) |
                                                             ( portMPU_RLAR_ATTR_INDEX0 ) |
                                                             ( portMPU_RLAR_REGION_ENABLE );
            }
        }

        /* User supplied configurable regions. */
        for( ulRegionNumber = 1; ulRegionNumber <= portNUM_CONFIGURABLE_REGIONS; ulRegionNumber++ )
        {
            /* If xRegions is NULL i.e. the task has not specified any MPU
             * region, the else part ensures that all the configurable MPU
             * regions are invalidated. */
            if( ( xRegions != NULL ) && ( xRegions[ lIndex ].ulLengthInBytes > 0UL ) )
            {
                /* Translate the generic region definition contained in xRegions
                 * into the ARMv8 specific MPU settings that are then stored in
                 * xMPUSettings. */
                ulRegionStartAddress = ( ( uint32_t ) xRegions[ lIndex ].pvBaseAddress ) & portMPU_RBAR_ADDRESS_MASK;
                ulRegionEndAddress = ( uint32_t ) xRegions[ lIndex ].pvBaseAddress + xRegions[ lIndex ].ulLengthInBytes - 1;
                ulRegionEndAddress &= portMPU_RLAR_ADDRESS_MASK;

                /* Start address. */
                xNewRegions[ ulRegionNumber ].ulRBAR = ( ulRegionStartAddress ) |
                                                                          ( portMPU_REGION_NON_SHAREABLE );

                /* RO/RW. */
                if( ( xRegions[ lIndex ].ulParameters & tskMPU_REGION_READ_ONLY ) != 0 )
                {
                    xNewRegions[ ulRegionNumber ].ulRBAR |= ( portMPU_REGION_READ_ONLY );
                }
                else
                {
                    xNewRegions[ ulRegionNumber ].ulRBAR |= ( portMPU_REGION_READ_WRITE );
                }

                /* XN. */
                if( ( xRegions[ lIndex ].ulParameters & tskMPU_REGION_EXECUTE_NEVER ) != 0 )
                {
                    xNewRegions[ ulRegionNumber ].ulRBAR |= ( portMPU_REGION_EXECUTE_NEVER );
                }

                /* End Address. */
                xNewRegions[ ulRegionNumber ].ulRLAR = ( ulRegionEndAddress ) |
                                                                          ( portMPU_RLAR_REGION_ENABLE );

                /* PXN. */
                #if ( portARMV8M_MINOR_VERSION >= 1 )
                {
                    if( ( xRegions[ lIndex ].ulParameters & tskMPU_REGION_PRIVILEGED_EXECUTE_NEVER ) != 0 )
                    {
                        xNewRegions[ ulRegionNumber ].ulRLAR |= ( portMPU_RLAR_PRIVILEGED_EXECUTE_NEVER );
                    }
                }
                #endif /* portARMV8M_MINOR_VERSION >= 1 */

                /* Normal memory/ Device memory. */
                if( ( xRegions[ lIndex ].ulParameters & tskMPU_REGION_DEVICE_MEMORY ) != 0 )
                {
                    /* Attr1 in MAIR0 is configured as device memory. */
                    xNewRegions[ ulRegionNumber ].ulRLAR |= portMPU_RLAR_ATTR_INDEX1;
                }
                else
                {
                    /* Attr0 in MAIR0 is configured as normal memory. */
                    xNewRegions[ ulRegionNumber ].ulRLAR |= portMPU_RLAR_ATTR_INDEX0;
                }
            }
            else
            {
                /* Invalidate the region. */
                xNewRegions[ ulRegionNumber ].ulRBAR = 0UL;
                xNewRegions[ ulRegionNumber ].ulRLAR = 0UL;
            }

            lIndex++;
        }

        /* RP2350 fork: three properties the isolation rests on, checked on every store and not as an
         * assertion -- configASSERT() is empty in a release build. Each violation is a programming
         * error of privileged code: a creation on an unprivileged task's behalf validates its regions
         * before it gets here.
         *
         * 1. The settings lie in the privileged RAM region. They hold the regions, the privilege flag
         *    and the lineage; anywhere else an unprivileged task may be able to write them.
         * 2. No region of the task overlaps the privileged RAM region. An ARMv8-M MPU faults every
         *    access to an address two enabled regions cover, privileged ones included, so while the
         *    task ran, the kernel's own data would fault.
         * 3. The stack region overlaps none of the task's configurable regions, for the same reason:
         *    the first push of the task would fault. A creation leaves the stack region out where a
         *    region covers the stack (prvStackIsCoveredByTaskRegion()); a later
         *    vTaskAllocateMPURegions() keeps the stack region it has, and must not add one over it. */
        {
            const uint32_t ulPrivilegedStart = ( uint32_t ) __privileged_sram_start__;
            const uint32_t ulPrivilegedEnd = ( uint32_t ) __privileged_sram_end__;
            uint32_t ulFirst, ulLast;

            if( ( ( uint32_t ) xMPUSettings < ulPrivilegedStart ) ||
                ( ( ( uint32_t ) xMPUSettings + sizeof( xMPU_SETTINGS ) - 1UL ) > ulPrivilegedEnd ) )
            {
                panic( "MPU: task settings outside the privileged RAM region" );
            }

            for( ulRegionNumber = 0; ulRegionNumber < portTOTAL_NUM_REGIONS; ulRegionNumber++ )
            {
                if( ( xNewRegions[ ulRegionNumber ].ulRLAR & portMPU_RLAR_REGION_ENABLE ) == 0UL )
                {
                    continue;
                }

                ulFirst = portEXTRACT_FIRST_ADDRESS_FROM_RBAR( xNewRegions[ ulRegionNumber ].ulRBAR );
                ulLast = portEXTRACT_LAST_ADDRESS_FROM_RLAR( xNewRegions[ ulRegionNumber ].ulRLAR );

                if( ( ulFirst <= ulPrivilegedEnd ) && ( ulLast >= ulPrivilegedStart ) )
                {
                    panic( "MPU: task region overlaps the privileged RAM region" );
                }

                if( ( ulRegionNumber > 0UL ) &&
                    ( ( xNewRegions[ 0 ].ulRLAR & portMPU_RLAR_REGION_ENABLE ) != 0UL ) &&
                    ( ulFirst <= portEXTRACT_LAST_ADDRESS_FROM_RLAR( xNewRegions[ 0 ].ulRLAR ) ) &&
                    ( ulLast >= portEXTRACT_FIRST_ADDRESS_FROM_RBAR( xNewRegions[ 0 ].ulRBAR ) ) )
                {
                    panic( "MPU: task region overlaps the task's stack region" );
                }
            }
        }

        /* RP2350 fork: store, then give the encoding a new generation, which is what makes a restore
         * path program it (xMPU_SETTINGS::ulRegionGeneration). In the creation call the task is on no
         * list yet and nothing reads the settings. A later call changes a task that may be switched in
         * on either core meanwhile, and a restore path reading the pairs halfway through the copy would
         * program a mixture of the old regions and the new. With the scheduler suspended no core
         * switches tasks; a restore path that returns to a task running anyway programs the pairs only
         * once the generation has changed, and the barrier orders the pairs before it. */
        if( uxStackDepth > 0 )
        {
            ( void ) memcpy( xMPUSettings->xRegionsSettings, xNewRegions, sizeof( xNewRegions ) );
            xMPUSettings->ulRegionGeneration = __atomic_add_fetch( &ulNextRegionGeneration, 1UL, __ATOMIC_RELAXED );
        }
        else
        {
            vTaskSuspendAll();
            {
                ( void ) memcpy( xMPUSettings->xRegionsSettings, xNewRegions, sizeof( xNewRegions ) );
                __asm volatile ( "dmb" ::: "memory" );
                xMPUSettings->ulRegionGeneration = __atomic_add_fetch( &ulNextRegionGeneration, 1UL, __ATOMIC_RELAXED );
            }
            ( void ) xTaskResumeAll();
        }
    }
/*-----------------------------------------------------------*/

/* The inverse of the loop above, for the calling task.
 *
 * vPortStoreTaskMPUSettings() translates a MemoryRegion_t table into RBAR/RLAR pairs and the table
 * is not kept anywhere afterwards -- the TCB holds only the encoded form. A task that wants to give
 * a *new* task the regions it holds itself therefore has nothing to pass to xTaskCreateRestricted(),
 * and that is what an unprivileged task creating a child needs.
 *
 * The round trip is exact rather than approximate. Every field below is written by the loop above
 * from the same masks, and the two address masks are the 32-byte granule the hardware enforces, so
 * re-encoding what this returns reproduces the RBAR/RLAR pair bit for bit. The one value that is not
 * simply masked back is the length: RLAR holds the *last* address with its low five bits implied,
 * which portEXTRACT_LAST_ADDRESS_FROM_RLAR() fills in, so the length comes out rounded up to the
 * granule -- which is what the region actually covers.
 *
 * The stack region (index 0) is deliberately not reported: it describes the *parent's* stack and
 * handing it to a child would give the child write access to it. The child gets a stack region of
 * its own from the loop above, or none when its stack falls inside one of the regions returned here
 * (prvStackIsCoveredByTaskRegion()).
 */
    void vPortGetCurrentTaskMPURegions( struct xMEMORY_REGION * pxRegions ) /* PRIVILEGED_FUNCTION */
    {
        const xMPU_SETTINGS * pxMpuSettings = xTaskGetMPUSettings( NULL ); /* Calling task's MPU settings. */
        uint32_t ulRegionNumber;

        for( ulRegionNumber = 1; ulRegionNumber <= portNUM_CONFIGURABLE_REGIONS; ulRegionNumber++ )
        {
            const uint32_t ulRBAR = pxMpuSettings->xRegionsSettings[ ulRegionNumber ].ulRBAR;
            const uint32_t ulRLAR = pxMpuSettings->xRegionsSettings[ ulRegionNumber ].ulRLAR;
            struct xMEMORY_REGION * pxRegion = &pxRegions[ ulRegionNumber - 1 ];

            if( ( ulRLAR & portMPU_RLAR_REGION_ENABLE ) != portMPU_RLAR_REGION_ENABLE )
            {
                /* Disabled: a zero length is what vPortStoreTaskMPUSettings() reads as "no region". */
                pxRegion->pvBaseAddress = NULL;
                pxRegion->ulLengthInBytes = 0UL;
                pxRegion->ulParameters = 0UL;
                continue;
            }

            pxRegion->pvBaseAddress = ( void * ) portEXTRACT_FIRST_ADDRESS_FROM_RBAR( ulRBAR );
            pxRegion->ulLengthInBytes = ( portEXTRACT_LAST_ADDRESS_FROM_RLAR( ulRLAR ) -
                                          portEXTRACT_FIRST_ADDRESS_FROM_RBAR( ulRBAR ) ) + 1UL;
            pxRegion->ulParameters = 0UL;

            if( ( ulRBAR & portMPU_RBAR_ACCESS_PERMISSIONS_MASK ) == portMPU_REGION_READ_ONLY )
            {
                pxRegion->ulParameters |= tskMPU_REGION_READ_ONLY;
            }

            if( ( ulRBAR & portMPU_REGION_EXECUTE_NEVER ) != 0UL )
            {
                pxRegion->ulParameters |= tskMPU_REGION_EXECUTE_NEVER;
            }

            #if ( portARMV8M_MINOR_VERSION >= 1 )
                if( ( ulRLAR & portMPU_RLAR_PRIVILEGED_EXECUTE_NEVER ) != 0UL )
                {
                    pxRegion->ulParameters |= tskMPU_REGION_PRIVILEGED_EXECUTE_NEVER;
                }
            #endif /* portARMV8M_MINOR_VERSION >= 1 */

            if( ( ulRLAR & portMPU_RLAR_ATTR_INDEX1 ) != 0UL )
            {
                pxRegion->ulParameters |= tskMPU_REGION_DEVICE_MEMORY;
            }
        }
    }

#endif /* configENABLE_MPU */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* A buffer of length 0 is refused for an unprivileged task: ulBufferLength - 1 wraps to
 * 0xFFFFFFFF, so the overflow test fails for any address above 0, and at address 0 nothing spans
 * the resulting range. Upstream behaviour, kept. A caller that allows an empty transfer skips the
 * check for it rather than asking about zero bytes.
 *
 * RP2350 fork: noinline, so that xPortIsAuthorizedToAccessBufferFromWrapper() below calls this one
 * copy instead of carrying a second one of its own. */
    BaseType_t xPortIsAuthorizedToAccessBuffer( const void * pvBuffer,
                                                uint32_t ulBufferLength,
                                                uint32_t ulAccessRequested ) __attribute__( ( noinline ) ) PRIVILEGED_FUNCTION;

    BaseType_t xPortIsAuthorizedToAccessBuffer( const void * pvBuffer,
                                                uint32_t ulBufferLength,
                                                uint32_t ulAccessRequested ) /* PRIVILEGED_FUNCTION */

    {
        /* The read-only flash fallback below needs the bounds of the region that
         * prvSetupMPU() programs into portUNPRIVILEGED_FLASH_REGION. */
        #if defined( __ARMCC_VERSION )

            /* Declaration when these variable are defined in code instead of being
             * exported from linker scripts. */
            extern uint32_t * __syscalls_flash_start__;
            extern uint32_t * __unprivileged_flash_end__;
        #else
            /* Declaration when these variable are exported from linker scripts. */
            extern uint32_t __syscalls_flash_start__[];
            extern uint32_t __unprivileged_flash_end__[];
        #endif /* defined( __ARMCC_VERSION ) */

        uint32_t i, ulBufferStartAddress, ulBufferEndAddress;
        BaseType_t xAccessGranted = pdFALSE;
        const xMPU_SETTINGS * xTaskMpuSettings = xTaskGetMPUSettings( NULL ); /* Calling task's MPU settings. */

        if( xSchedulerRunning == pdFALSE )
        {
            /* Grant access to all the kernel objects before the scheduler
            * is started. It is necessary because there is no task running
            * yet and therefore, we cannot use the permissions of any
            * task. */
            xAccessGranted = pdTRUE;
        }
        else if( ( xTaskMpuSettings->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) == portTASK_IS_PRIVILEGED_FLAG )
        {
            xAccessGranted = pdTRUE;
        }
        else
        {
            if( portADD_UINT32_WILL_OVERFLOW( ( ( uint32_t ) pvBuffer ), ( ulBufferLength - 1UL ) ) == pdFALSE )
            {
                ulBufferStartAddress = ( uint32_t ) pvBuffer;
                ulBufferEndAddress = ( ( ( uint32_t ) pvBuffer ) + ulBufferLength - 1UL );

                for( i = 0; i < portTOTAL_NUM_REGIONS; i++ )
                {
                    /* Is the MPU region enabled? */
                    if( ( xTaskMpuSettings->xRegionsSettings[ i ].ulRLAR & portMPU_RLAR_REGION_ENABLE ) == portMPU_RLAR_REGION_ENABLE )
                    {
                        if( portIS_ADDRESS_WITHIN_RANGE( ulBufferStartAddress,
                                                         portEXTRACT_FIRST_ADDRESS_FROM_RBAR( xTaskMpuSettings->xRegionsSettings[ i ].ulRBAR ),
                                                         portEXTRACT_LAST_ADDRESS_FROM_RLAR( xTaskMpuSettings->xRegionsSettings[ i ].ulRLAR ) ) &&
                            portIS_ADDRESS_WITHIN_RANGE( ulBufferEndAddress,
                                                         portEXTRACT_FIRST_ADDRESS_FROM_RBAR( xTaskMpuSettings->xRegionsSettings[ i ].ulRBAR ),
                                                         portEXTRACT_LAST_ADDRESS_FROM_RLAR( xTaskMpuSettings->xRegionsSettings[ i ].ulRLAR ) ) &&
                            portIS_AUTHORIZED( ulAccessRequested,
                                               prvGetRegionAccessPermissions( xTaskMpuSettings->xRegionsSettings[ i ].ulRBAR ) ) )
                        {
                            xAccessGranted = pdTRUE;
                            break;
                        }
                    }
                }

                /* Read-only access to the unprivileged flash is granted even though it
                 * is not one of the task's own regions.
                 *
                 * The loop above walks xRegionsSettings[] only, i.e. the regions configured per
                 * task. The regions prvSetupMPU() programs globally are invisible to it, and
                 * one of them -- portUNPRIVILEGED_FLASH_REGION -- is portMPU_REGION_READ_ONLY, so
                 * the MPU already lets an unprivileged task read every byte of it. Refusing a
                 * pointer into it here is therefore a false negative: the caller can memcpy the
                 * same bytes into a buffer of its own and pass that instead.
                 *
                 * Three limits are deliberate:
                 *  - Read only. A write request fails portIS_AUTHORIZED against a read-only
                 *    permission, which matches how the region is programmed.
                 *  - The unprivileged flash only. portPRIVILEGED_FLASH_REGION covers
                 *    __privileged_functions_start__..__privileged_functions_end__ and is
                 *    privileged-read-only; granting it would turn any syscall that copies a buffer
                 *    out into a disclosure primitive for privileged code.
                 *  - The 0x10000000 mapping only. The linker symbols describe that alias, so a
                 *    pointer into an XIP alias window is still refused -- as it must be, since the
                 *    region does not cover those addresses either.
                 *
                 * It runs after the loop, so the common case -- a buffer in the task's own stack or
                 * heap -- pays nothing for it. */
                if( ( xAccessGranted == pdFALSE ) &&
                    ( portIS_AUTHORIZED( ulAccessRequested, tskMPU_READ_PERMISSION ) ) &&
                    portIS_ADDRESS_WITHIN_RANGE( ulBufferStartAddress,
                                                 ( uint32_t ) __syscalls_flash_start__,
                                                 ( uint32_t ) __unprivileged_flash_end__ ) &&
                    portIS_ADDRESS_WITHIN_RANGE( ulBufferEndAddress,
                                                 ( uint32_t ) __syscalls_flash_start__,
                                                 ( uint32_t ) __unprivileged_flash_end__ ) )
                {
                    xAccessGranted = pdTRUE;
                }
            }
        }

        return xAccessGranted;
    }

#endif /* #if ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    /* RP2350 fork: the buffer check the kernel's own MPU_<API>Impl wrappers use -- and nothing else.
     * mpu_wrappers_v2_smp.c points their calls here by renaming xPortIsAuthorizedToAccessBuffer while
     * the upstream file is compiled; every other caller keeps the strict check above.
     *
     * Why it exists: application system call code runs privileged on the calling task's system call
     * stack and calls kernel APIs from there. Each MPU_<API>() builds its parameter block on that
     * stack, and blocking or copying APIs take buffers in it as well. The system call stack lives in
     * the TCB, i.e. in the privileged heap and in none of the task's regions, so for an unprivileged
     * task the strict check refused it -- and xTaskNotifyWait() inside a file system call returned
     * pdFAIL at once instead of blocking.
     *
     * Additionally granted: the calling task's own system call stack, and only while that task is
     * inside an APPLICATION system call. During a kernel system call -- the only way an unprivileged
     * task reaches an MPU_<API>Impl with pointers of its own choosing -- the flag is clear and the
     * check is exactly the strict one, so a task cannot aim a kernel API at its own saved frames.
     * The application system calls validate every task pointer with the strict check before handing
     * it on (pico-frtos/docs/mpu-port.md, "The privileged heap"). */
    BaseType_t xPortIsAuthorizedToAccessBufferFromWrapper( const void * pvBuffer,
                                                           uint32_t ulBufferLength,
                                                           uint32_t ulAccessRequested ) PRIVILEGED_FUNCTION;

    BaseType_t xPortIsAuthorizedToAccessBufferFromWrapper( const void * pvBuffer,
                                                           uint32_t ulBufferLength,
                                                           uint32_t ulAccessRequested ) /* PRIVILEGED_FUNCTION */
    {
        BaseType_t xAccessGranted = xPortIsAuthorizedToAccessBuffer( pvBuffer, ulBufferLength, ulAccessRequested );

        if( ( xAccessGranted == pdFALSE ) && ( xSchedulerRunning != pdFALSE ) && ( ulBufferLength > 0UL ) )
        {
            const xMPU_SETTINGS * xTaskMpuSettings = xTaskGetMPUSettings( NULL );

            if( ( ( xTaskMpuSettings->ulTaskFlags & portTASK_IN_APP_SYSTEM_CALL_FLAG ) == portTASK_IN_APP_SYSTEM_CALL_FLAG ) &&
                ( portADD_UINT32_WILL_OVERFLOW( ( ( uint32_t ) pvBuffer ), ( ulBufferLength - 1UL ) ) == pdFALSE ) )
            {
                const uint32_t ulStackStart = ( uint32_t ) xTaskMpuSettings->xSystemCallStackInfo.pulSystemCallStackBuffer;
                const uint32_t ulStackEnd = ulStackStart + ( xTaskMpuSettings->xSystemCallStackInfo.ulSystemCallStackWords * ( uint32_t ) sizeof( uint32_t ) ) - 1UL;

                /* A privileged task has no system call stack, and the range would then be a
                 * one-element window at address 0 -- so the grant is skipped outright. It cannot be
                 * reached anyway: the flag this branch tests is only set on the SVC path. */
                if( ( xTaskMpuSettings->xSystemCallStackInfo.pulSystemCallStackBuffer != NULL ) &&
                    portIS_ADDRESS_WITHIN_RANGE( ( uint32_t ) pvBuffer, ulStackStart, ulStackEnd ) &&
                    portIS_ADDRESS_WITHIN_RANGE( ( ( uint32_t ) pvBuffer ) + ulBufferLength - 1UL, ulStackStart, ulStackEnd ) )
                {
                    xAccessGranted = pdTRUE;
                }
            }
        }

        return xAccessGranted;
    }

#endif /* #if ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

BaseType_t xPortIsInsideInterrupt( void )
{
    uint32_t ulCurrentInterrupt;
    BaseType_t xReturn;

    /* Obtain the number of the currently executing interrupt. Interrupt Program
     * Status Register (IPSR) holds the exception number of the currently-executing
     * exception or zero for Thread mode.*/
    __asm volatile ( "mrs %0, ipsr" : "=r" ( ulCurrentInterrupt )::"memory" );

    if( ulCurrentInterrupt == 0 )
    {
        xReturn = pdFALSE;
    }
    else
    {
        xReturn = pdTRUE;
    }

    return xReturn;
}
/*-----------------------------------------------------------*/

#if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) )

    portHOT_FUNCTION( vPortValidateInterruptPriority )
    void vPortValidateInterruptPriority( void )
    {
        uint32_t ulCurrentInterrupt;
        uint8_t ucCurrentPriority;

        /* Obtain the number of the currently executing interrupt. */
        __asm volatile ( "mrs %0, ipsr" : "=r" ( ulCurrentInterrupt )::"memory" );

        /* Is the interrupt number a user defined interrupt? */
        if( ulCurrentInterrupt >= portFIRST_USER_INTERRUPT_NUMBER )
        {
            /* Look up the interrupt's priority. */
            ucCurrentPriority = pcInterruptPriorityRegisters[ ulCurrentInterrupt ];

            /* The following assertion will fail if a service routine (ISR) for
             * an interrupt that has been assigned a priority above
             * configMAX_SYSCALL_INTERRUPT_PRIORITY calls an ISR safe FreeRTOS API
             * function. ISR safe FreeRTOS API functions must *only* be called
             * from interrupts that have been assigned a priority at or below
             * configMAX_SYSCALL_INTERRUPT_PRIORITY.
             *
             * Numerically low interrupt priority numbers represent logically high
             * interrupt priorities, therefore the priority of the interrupt must
             * be set to a value equal to or numerically *higher* than
             * configMAX_SYSCALL_INTERRUPT_PRIORITY.
             *
             * Interrupts that use the FreeRTOS API must not be left at their
             * default priority of zero as that is the highest possible priority,
             * which is guaranteed to be above configMAX_SYSCALL_INTERRUPT_PRIORITY,
             * and therefore also guaranteed to be invalid.
             *
             * FreeRTOS maintains separate thread and ISR API functions to ensure
             * interrupt entry is as fast and simple as possible.
             *
             * The following links provide detailed information:
             * https://www.FreeRTOS.org/RTOS-Cortex-M3-M4.html
             * https://www.FreeRTOS.org/FAQHelp.html */
            configASSERT( ucCurrentPriority >= ucMaxSysCallPriority );
        }

        /* Priority grouping: The interrupt controller (NVIC) allows the bits
         * that define each interrupt's priority to be split between bits that
         * define the interrupt's pre-emption priority bits and bits that define
         * the interrupt's sub-priority. For simplicity all bits must be defined
         * to be pre-emption priority bits. The following assertion will fail if
         * this is not the case (if some bits represent a sub-priority).
         *
         * If the application only uses CMSIS libraries for interrupt
         * configuration then the correct setting can be achieved on all Cortex-M
         * devices by calling NVIC_SetPriorityGrouping( 0 ); before starting the
         * scheduler. Note however that some vendor specific peripheral libraries
         * assume a non-zero priority group setting, in which cases using a value
         * of zero will result in unpredictable behaviour. */
        configASSERT( ( portAIRCR_REG & portPRIORITY_GROUP_MASK ) <= ulMaxPRIGROUPValue );
    }

#endif /* #if ( ( configASSERT_DEFINED == 1 ) && ( portHAS_ARMV8M_MAIN_EXTENSION == 1 ) ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )

    void vPortGrantAccessToKernelObject( TaskHandle_t xInternalTaskHandle,
                                         int32_t lInternalIndexOfKernelObject ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulAccessControlListEntryIndex, ulAccessControlListEntryBit;
        xMPU_SETTINGS * xTaskMpuSettings;

        ulAccessControlListEntryIndex = ( ( uint32_t ) lInternalIndexOfKernelObject / portACL_ENTRY_SIZE_BITS );
        ulAccessControlListEntryBit = ( ( uint32_t ) lInternalIndexOfKernelObject % portACL_ENTRY_SIZE_BITS );

        xTaskMpuSettings = xTaskGetMPUSettings( xInternalTaskHandle );

        /* RP2350 fork: inside a critical section, like every other write to the list -- see
         * vPortRevokeAccessToKernelObjectFromAllTasks(). */
        taskENTER_CRITICAL();
        {
            xTaskMpuSettings->ulAccessControlList[ ulAccessControlListEntryIndex ] |= ( 1U << ulAccessControlListEntryBit );
        }
        taskEXIT_CRITICAL();
    }

#endif /* #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )

    void vPortRevokeAccessToKernelObject( TaskHandle_t xInternalTaskHandle,
                                          int32_t lInternalIndexOfKernelObject ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulAccessControlListEntryIndex, ulAccessControlListEntryBit;
        xMPU_SETTINGS * xTaskMpuSettings;

        ulAccessControlListEntryIndex = ( ( uint32_t ) lInternalIndexOfKernelObject / portACL_ENTRY_SIZE_BITS );
        ulAccessControlListEntryBit = ( ( uint32_t ) lInternalIndexOfKernelObject % portACL_ENTRY_SIZE_BITS );

        xTaskMpuSettings = xTaskGetMPUSettings( xInternalTaskHandle );

        taskENTER_CRITICAL();
        {
            xTaskMpuSettings->ulAccessControlList[ ulAccessControlListEntryIndex ] &= ~( 1U << ulAccessControlListEntryBit );
        }
        taskEXIT_CRITICAL();
    }

#endif /* #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )

/* See portmacrocommon.h, whose declaration cannot carry PRIVILEGED_FUNCTION yet (it is parsed before
 * mpu_wrappers.h). The caller holds the critical section; taking it here as well keeps the list
 * consistent should one ever call without, and nests at the cost of a counter. */
    void vPortRevokeAccessToKernelObjectFromAllTasks( int32_t lInternalIndexOfKernelObject ) PRIVILEGED_FUNCTION;

    void vPortRevokeAccessToKernelObjectFromAllTasks( int32_t lInternalIndexOfKernelObject ) /* PRIVILEGED_FUNCTION */
    {
        const uint32_t ulAccessControlListEntryIndex = ( ( uint32_t ) lInternalIndexOfKernelObject / portACL_ENTRY_SIZE_BITS );
        const uint32_t ulAccessControlListEntryMask = ~( 1U << ( ( uint32_t ) lInternalIndexOfKernelObject % portACL_ENTRY_SIZE_BITS ) );
        xMPU_SETTINGS * pxSettings;

        taskENTER_CRITICAL();
        {
            for( pxSettings = pxPortTaskSettingsList; pxSettings != NULL; pxSettings = pxSettings->pxNextTaskSettings )
            {
                pxSettings->ulAccessControlList[ ulAccessControlListEntryIndex ] &= ulAccessControlListEntryMask;
            }
        }
        taskEXIT_CRITICAL();
    }
/*-----------------------------------------------------------*/

/* taskENTER_CRITICAL_FROM_ISR() / taskEXIT_CRITICAL_FROM_ISR() for a caller that may be a task.
 *
 * The ISR-lock-only critical section is what the lists below need (see vPortUnlinkTaskSettings()),
 * but vTaskEnterCriticalFromISR() reads the core number *before* it raises BASEPRI. An ISR cannot
 * change cores in between; a task can. Switched out there, it resumes on the other core with the
 * first core's number, takes the ISR lock and the nesting count in that core's name, and its exit --
 * which reads the number again, correctly -- releases nothing: the ISR lock stays held, owned by a
 * core that does not know it, and the next full critical section on either core deadlocks against
 * the task lock. Raising BASEPRI first keeps the caller on its core from the read to the exit, and
 * the kernel keeps all of the lock and nesting bookkeeping. In an ISR the outer mask is a no-op.
 *
 * The outer mask is restored separately rather than handed to the exit, because the exit restores
 * nothing while the scheduler is not running. */
    static portFORCE_INLINE UBaseType_t prvPortEnterIsrLockCritical( UBaseType_t * puxInnerStatus )
    {
        const UBaseType_t uxOuterStatus = portSET_INTERRUPT_MASK_FROM_ISR();

        *puxInnerStatus = taskENTER_CRITICAL_FROM_ISR();

        return uxOuterStatus;
    }

    static portFORCE_INLINE void prvPortExitIsrLockCritical( UBaseType_t uxOuterStatus,
                                                             UBaseType_t uxInnerStatus )
    {
        taskEXIT_CRITICAL_FROM_ISR( uxInnerStatus );
        portCLEAR_INTERRUPT_MASK_FROM_ISR( uxOuterStatus );
    }
/*-----------------------------------------------------------*/

    #ifdef configPICO_ADDRESS_WAIT_NOTIFY_INDEX

/* Head of the list of the tasks with an address recorded, see xMPU_SETTINGS::pxNextAddressWaiter.
 * Changed only inside a critical section; uxPortAddressWake() also reads it without one, for its
 * empty-list test. */
        PRIVILEGED_DATA static xMPU_SETTINGS * volatile pxPortAddressWaiters = NULL;

/* Count pxCounter up or down by one, never below 0, and publish the result to its mirror. Inside a
 * critical section that holds the ISR lock -- every caller does, so the read-modify-write is one. */
        static void prvPortAddressWaitCount( PortAddressWaitCounter_t * pxCounter,
                                             BaseType_t xUp ) PRIVILEGED_FUNCTION;

        static void prvPortAddressWaitCount( PortAddressWaitCounter_t * pxCounter,
                                             BaseType_t xUp ) /* PRIVILEGED_FUNCTION */
        {
            if( pxCounter != NULL )
            {
                if( xUp != pdFALSE )
                {
                    pxCounter->ulCount++;
                }
                else if( pxCounter->ulCount > 0UL )
                {
                    pxCounter->ulCount--;
                }

                if( pxCounter->pulMirror != NULL )
                {
                    *( pxCounter->pulMirror ) = pxCounter->ulCount;
                }
            }
        }

/* Take pxSettings off the waiter list if it is on it, and count it out. Inside a critical section
 * only. */
        static void prvPortAddressWaiterUnlink( xMPU_SETTINGS * pxSettings ) PRIVILEGED_FUNCTION;

        static void prvPortAddressWaiterUnlink( xMPU_SETTINGS * pxSettings ) /* PRIVILEGED_FUNCTION */
        {
            xMPU_SETTINGS * volatile * ppxLink;

            if( pxSettings->pvAddressWait != NULL )
            {
                for( ppxLink = &pxPortAddressWaiters; *ppxLink != NULL; ppxLink = &( ( *ppxLink )->pxNextAddressWaiter ) )
                {
                    if( *ppxLink == pxSettings )
                    {
                        *ppxLink = pxSettings->pxNextAddressWaiter;
                        break;
                    }
                }

                pxSettings->pvAddressWait = NULL;
                prvPortAddressWaitCount( pxSettings->pxAddressWaitCounter, pdFALSE );
                pxSettings->pxAddressWaitCounter = NULL;
            }
        }

    #endif /* configPICO_ADDRESS_WAIT_NOTIFY_INDEX */
/*-----------------------------------------------------------*/

/* Reached from portCLEAN_UP_TCB(), i.e. as prvDeleteTCB()'s first action, right before the TCB --
 * and the list nodes inside it -- are freed.
 *
 * Only the ISR lock, not the task lock. Every other user of the list -- the link in
 * vPortStoreTaskMPUSettings(), the walk in vPortRevokeAccessToKernelObjectFromAllTasks() -- runs in
 * a full critical section and so holds the ISR lock as well, which is all the exclusion needs. The
 * task lock is what vTaskSuspendAll() holds for the whole suspension on SMP, and this runs in the
 * idle task for every task that deleted itself: taking it here would make each cleanup win that lock
 * a second time against a creator that suspends the scheduler around every create, and the idle
 * task falls behind a loop that spawns short-lived tasks, with their stacks still allocated. */
    void vPortUnlinkTaskSettings( void * pxTCB ) PRIVILEGED_FUNCTION;

    void vPortUnlinkTaskSettings( void * pxTCB ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( ( TaskHandle_t ) pxTCB );
        xMPU_SETTINGS ** ppxLink;
        UBaseType_t uxOuterStatus;
        UBaseType_t uxInnerStatus;

        uxOuterStatus = prvPortEnterIsrLockCritical( &uxInnerStatus );
        {
            for( ppxLink = &pxPortTaskSettingsList; *ppxLink != NULL; ppxLink = &( ( *ppxLink )->pxNextTaskSettings ) )
            {
                if( *ppxLink == pxSettings )
                {
                    *ppxLink = pxSettings->pxNextTaskSettings;
                    break;
                }
            }

            #ifdef configPICO_ADDRESS_WAIT_NOTIFY_INDEX
            {
                /* A task deleted in an address wait, or after a prepare its compare made moot. */
                prvPortAddressWaiterUnlink( pxSettings );
            }
            #endif
        }
        prvPortExitIsrLockCritical( uxOuterStatus, uxInnerStatus );
    }
/*-----------------------------------------------------------*/

    #ifdef configPICO_ADDRESS_WAIT_NOTIFY_INDEX

        #if ( configUSE_TASK_NOTIFICATIONS != 1 )
            #error "configPICO_ADDRESS_WAIT_NOTIFY_INDEX requires configUSE_TASK_NOTIFICATIONS"
        #endif

        #if ( configPICO_ADDRESS_WAIT_NOTIFY_INDEX >= configTASK_NOTIFICATION_ARRAY_ENTRIES )
            #error "configPICO_ADDRESS_WAIT_NOTIFY_INDEX is outside configTASK_NOTIFICATION_ARRAY_ENTRIES"
        #endif

/* Not shared with the pico_sync interop: a pico_sync waiter that timed out with its node taken waits
 * for exactly the one notification that is on its way (prvPortSyncWait()), and a wake from here
 * would end that wait early and leave the real one to end a later wait. */
        #if ( configSUPPORT_PICO_SYNC_INTEROP == 1 ) && ( configPICO_ADDRESS_WAIT_NOTIFY_INDEX == configPICO_SYNC_NOTIFY_INDEX )
            #error "configPICO_ADDRESS_WAIT_NOTIFY_INDEX must differ from configPICO_SYNC_NOTIFY_INDEX"
        #endif

/* The TCB that holds pxSettings. xMPU_SETTINGS is the TCB's second member, right after the top of
 * stack pointer -- tasks.c requires it, and the context switch code reads it at that offset too. */
        static inline TaskHandle_t prvPortTaskOfSettings( xMPU_SETTINGS * pxSettings )
        {
            return ( TaskHandle_t ) ( ( uint8_t * ) pxSettings - sizeof( StackType_t * ) );
        }
/*-----------------------------------------------------------*/

/* See portmacrocommon.h for the protocol. The notification is cleared and the address published in
 * one critical section, which every wake walk excludes: a walk before it finds no address and
 * happened before the caller's load, one after it leaves a notification that this clear can no
 * longer take away. The barrier at the end orders the list entry before the caller's load, for the
 * wake that tests the list head without the critical section. */
        void vPortAddressWaitPrepare( const void * pvAddress,
                                      PortAddressWaitCounter_t * pxCounter ) portPRIVILEGED_HOT_FUNCTION( vPortAddressWaitPrepare );

        void vPortAddressWaitPrepare( const void * pvAddress,
                                      PortAddressWaitCounter_t * pxCounter ) /* PRIVILEGED_FUNCTION */
        {
            xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( NULL );

            taskENTER_CRITICAL();
            {
                ( void ) ulTaskNotifyValueClearIndexed( NULL, configPICO_ADDRESS_WAIT_NOTIFY_INDEX, ~0UL );

                if( pxSettings->pvAddressWait == NULL )
                {
                    pxSettings->pxNextAddressWaiter = pxPortAddressWaiters;
                    pxPortAddressWaiters = pxSettings;
                }
                else
                {
                    /* A prepare its compare made moot: that wait is over, and so is its count. */
                    prvPortAddressWaitCount( pxSettings->pxAddressWaitCounter, pdFALSE );
                }

                pxSettings->pvAddressWait = pvAddress;
                pxSettings->pxAddressWaitCounter = pxCounter;

                /* Before the barrier, like the list entry: a reader of the count that stores its value
                 * first and finds 0 then woke before the caller's load of the value. */
                prvPortAddressWaitCount( pxCounter, pdTRUE );
                __asm volatile ( "dmb" ::: "memory" );
            }
            taskEXIT_CRITICAL();
        }
/*-----------------------------------------------------------*/

/* A notification left over by a walk that read the address just before it is cleared here ends the
 * task's next block early, unless the prepare before it clears it first -- which it does. */
        BaseType_t xPortAddressWaitBlock( TickType_t xTicksToWait ) portPRIVILEGED_HOT_FUNCTION( xPortAddressWaitBlock );

        BaseType_t xPortAddressWaitBlock( TickType_t xTicksToWait ) /* PRIVILEGED_FUNCTION */
        {
            xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( NULL );
            UBaseType_t uxOuterStatus;
            UBaseType_t uxInnerStatus;
            uint32_t ulNotified;

            ulNotified = ulTaskNotifyTakeIndexed( configPICO_ADDRESS_WAIT_NOTIFY_INDEX, pdTRUE, xTicksToWait );

            uxOuterStatus = prvPortEnterIsrLockCritical( &uxInnerStatus );
            {
                prvPortAddressWaiterUnlink( pxSettings );
            }
            prvPortExitIsrLockCritical( uxOuterStatus, uxInnerStatus );

            return ( ulNotified != 0UL ) ? pdTRUE : pdFALSE;
        }
/*-----------------------------------------------------------*/

/* The walk covers the waiter list only, whose nodes lie in the tasks' settings, never on a stack. An
 * empty list ends the wake before the critical section: the barrier orders the caller's store of the
 * value before the load of the head (portmacrocommon.h has the argument). The critical section is the
 * one vPortUnlinkTaskSettings() takes before the TCB is freed, so a task found here is alive until
 * its notification is delivered -- and delivered with the lock held, through the FromISR variant for
 * the reason prvPortSyncNotify() gives: its critical section nests the ISR lock and never takes the
 * task lock.
 *
 * A task claimed for deletion is skipped. vTaskDelete() takes a task off its lists without resetting
 * its notification state, and a notify between that and portCLEAN_UP_TCB() would put a task that
 * still reads "waiting" back onto a ready list. Every delete goes through the claim in
 * mpu_wrappers_v2_smp.c, which marks the task CLAIMED inside this lock's critical section first. */
        UBaseType_t uxPortAddressWake( const void * pvAddress ) portPRIVILEGED_HOT_FUNCTION( uxPortAddressWake );

        UBaseType_t uxPortAddressWake( const void * pvAddress ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xHigherPriorityTaskWoken = pdFALSE;
            UBaseType_t uxOuterStatus;
            UBaseType_t uxInnerStatus;
            UBaseType_t uxWoken = 0;
            xMPU_SETTINGS * pxSettings;

            __asm volatile ( "dmb" ::: "memory" );

            if( pxPortAddressWaiters == NULL )
            {
                return 0;
            }

            uxOuterStatus = prvPortEnterIsrLockCritical( &uxInnerStatus );
            {
                for( pxSettings = pxPortAddressWaiters; pxSettings != NULL; pxSettings = pxSettings->pxNextAddressWaiter )
                {
                    if( ( pxSettings->pvAddressWait == pvAddress ) &&
                        ( pxSettings->ulDeletePending != portTASK_DELETE_CLAIMED ) )
                    {
                        vTaskNotifyGiveIndexedFromISR( prvPortTaskOfSettings( pxSettings ), configPICO_ADDRESS_WAIT_NOTIFY_INDEX,
                                                       &xHigherPriorityTaskWoken );
                        uxWoken++;
                    }
                }
            }
            prvPortExitIsrLockCritical( uxOuterStatus, uxInnerStatus );

            portYIELD_FROM_ISR( xHigherPriorityTaskWoken );

            return uxWoken;
        }
/*-----------------------------------------------------------*/

    #endif /* configPICO_ADDRESS_WAIT_NOTIFY_INDEX */

/* See portmacrocommon.h. The same critical section as every other user of the list, so a task in its
 * creation call is counted and one whose control block is about to be freed is either counted or
 * already gone. */
    UBaseType_t uxPortCountChildren( uint32_t ulParentSerial ) PRIVILEGED_FUNCTION;

    UBaseType_t uxPortCountChildren( uint32_t ulParentSerial ) /* PRIVILEGED_FUNCTION */
    {
        const xMPU_SETTINGS * pxSettings;
        UBaseType_t uxCount = 0;

        taskENTER_CRITICAL();
        {
            for( pxSettings = pxPortTaskSettingsList; pxSettings != NULL; pxSettings = pxSettings->pxNextTaskSettings )
            {
                if( pxSettings->ulParentSerial == ulParentSerial )
                {
                    uxCount++;
                }
            }
        }
        taskEXIT_CRITICAL();

        return uxCount;
    }
/*-----------------------------------------------------------*/

/* See portmacrocommon.h. The same critical section as uxPortCountChildren() and every list write. */
    void vPortReparentChildren( uint32_t ulFromSerial,
                                uint32_t ulToSerial ) PRIVILEGED_FUNCTION;

    void vPortReparentChildren( uint32_t ulFromSerial,
                                uint32_t ulToSerial ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * pxSettings;

        if( ulFromSerial == 0UL )
        {
            return;
        }

        taskENTER_CRITICAL();
        {
            for( pxSettings = pxPortTaskSettingsList; pxSettings != NULL; pxSettings = pxSettings->pxNextTaskSettings )
            {
                if( pxSettings->ulParentSerial == ulFromSerial )
                {
                    pxSettings->ulParentSerial = ulToSerial;
                }
            }
        }
        taskEXIT_CRITICAL();
    }
/*-----------------------------------------------------------*/

#endif /* #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/* See portmacrocommon.h. The claim calls this inside its critical section for a task it has just
 * marked PENDING and not claimed, so the task is alive until the notifications are delivered -- the
 * same guarantee uxPortAddressWake() rests on -- and both go through the FromISR variant for the
 * reason prvPortSyncNotify() gives.
 *
 * The pico_sync one can stand in for the notification a waiter that timed out with its node taken
 * collects (prvPortSyncWait()), and the real one then ends a later wait early. That is a spurious
 * return, which every SDK primitive re-checks for, on a task that is on its way out. */
    void vPortTaskDeleteKick( TaskHandle_t xTask ) PRIVILEGED_FUNCTION;

    void vPortTaskDeleteKick( TaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
    {
        #if ( ( configENABLE_ACCESS_CONTROL_LIST == 1 ) && defined( configPICO_ADDRESS_WAIT_NOTIFY_INDEX ) )
        {
            if( xTaskGetMPUSettings( xTask )->pvAddressWait != NULL )
            {
                vTaskNotifyGiveIndexedFromISR( xTask, configPICO_ADDRESS_WAIT_NOTIFY_INDEX, NULL );
            }
        }
        #endif

        #if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )
        {
            vTaskNotifyGiveIndexedFromISR( xTask, configPICO_SYNC_NOTIFY_INDEX, NULL );
        }
        #endif
    }
/*-----------------------------------------------------------*/

    BaseType_t xPortTaskDeletePending( void ) portPRIVILEGED_HOT_FUNCTION( xPortTaskDeletePending );

    BaseType_t xPortTaskDeletePending( void ) /* PRIVILEGED_FUNCTION */
    {
        return ( __atomic_load_n( &( xTaskGetMPUSettings( NULL )->ulDeletePending ), __ATOMIC_RELAXED ) != 0UL ) ? pdTRUE : pdFALSE;
    }
/*-----------------------------------------------------------*/

/* See portmacrocommon.h. ulTaskFlags is written by its own task only -- here in thread mode, in
 * vSystemCallEnter() and ulSystemCallExit() from its own SVCs -- so the read-modify-write cannot lose
 * an update; the deleter on the other core only reads it. */
    BaseType_t xPortTaskEnterAbortableWait( void ) PRIVILEGED_FUNCTION;

    BaseType_t xPortTaskEnterAbortableWait( void ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( NULL );

        pxSettings->ulTaskFlags |= portTASK_WAIT_ABORTABLE_FLAG;
        __atomic_thread_fence( __ATOMIC_SEQ_CST );

        if( __atomic_load_n( &( pxSettings->ulDeletePending ), __ATOMIC_RELAXED ) != 0UL )
        {
            pxSettings->ulTaskFlags &= ( ~portTASK_WAIT_ABORTABLE_FLAG );
            return pdFALSE;
        }

        return pdTRUE;
    }
/*-----------------------------------------------------------*/

    void vPortTaskLeaveAbortableWait( void ) PRIVILEGED_FUNCTION;

    void vPortTaskLeaveAbortableWait( void ) /* PRIVILEGED_FUNCTION */
    {
        xTaskGetMPUSettings( NULL )->ulTaskFlags &= ( ~portTASK_WAIT_ABORTABLE_FLAG );
    }
/*-----------------------------------------------------------*/

/* See portmacrocommon.h. The delete is the one prvPortParkTaskForDelete() makes: the task claims
 * itself, or waits for the deleter that claimed it first. */
    static void prvPortNoDeleteSectionCheck( const xMPU_SETTINGS * pxSettings ) PRIVILEGED_FUNCTION;

    static void prvPortNoDeleteSectionCheck( const xMPU_SETTINGS * pxSettings ) /* PRIVILEGED_FUNCTION */
    {
        __atomic_thread_fence( __ATOMIC_SEQ_CST );

        if( ( __atomic_load_n( &( pxSettings->ulDeletePending ), __ATOMIC_RELAXED ) != 0UL ) &&
            ( ( pxSettings->ulTaskFlags & portTASK_IN_APP_SYSTEM_CALL_FLAG ) == 0UL ) )
        {
            MPU_vTaskDelete( NULL );
        }
    }
/*-----------------------------------------------------------*/

    void vPortTaskEnterNoDeleteSection( void ) PRIVILEGED_FUNCTION;

    void vPortTaskEnterNoDeleteSection( void ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( NULL );
        const uint32_t ulDepth = pxSettings->ulNoDeleteDepth;

        __atomic_store_n( &( pxSettings->ulNoDeleteDepth ), ulDepth + 1UL, __ATOMIC_RELAXED );

        /* Nested: a mark set since the outermost enter is the outermost leave's to act on. */
        if( ulDepth == 0UL )
        {
            prvPortNoDeleteSectionCheck( pxSettings );
        }
    }
/*-----------------------------------------------------------*/

    void vPortTaskLeaveNoDeleteSection( void ) PRIVILEGED_FUNCTION;

    void vPortTaskLeaveNoDeleteSection( void ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( NULL );
        const uint32_t ulDepth = pxSettings->ulNoDeleteDepth;

        configASSERT( ulDepth != 0UL );

        if( ulDepth != 0UL )
        {
            __atomic_store_n( &( pxSettings->ulNoDeleteDepth ), ulDepth - 1UL, __ATOMIC_RELAXED );

            if( ulDepth == 1UL )
            {
                prvPortNoDeleteSectionCheck( pxSettings );
            }
        }
    }

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
/*-----------------------------------------------------------*/

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )

        BaseType_t xPortIsAuthorizedToAccessKernelObject( int32_t lInternalIndexOfKernelObject ) /* PRIVILEGED_FUNCTION */
        {
            uint32_t ulAccessControlListEntryIndex, ulAccessControlListEntryBit;
            BaseType_t xAccessGranted = pdFALSE;
            const xMPU_SETTINGS * xTaskMpuSettings;

            if( xSchedulerRunning == pdFALSE )
            {
                /* Grant access to all the kernel objects before the scheduler
                 * is started. It is necessary because there is no task running
                 * yet and therefore, we cannot use the permissions of any
                 * task. */
                xAccessGranted = pdTRUE;
            }
            else
            {
                xTaskMpuSettings = xTaskGetMPUSettings( NULL ); /* Calling task's MPU settings. */

                ulAccessControlListEntryIndex = ( ( uint32_t ) lInternalIndexOfKernelObject / portACL_ENTRY_SIZE_BITS );
                ulAccessControlListEntryBit = ( ( uint32_t ) lInternalIndexOfKernelObject % portACL_ENTRY_SIZE_BITS );

                if( ( xTaskMpuSettings->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) == portTASK_IS_PRIVILEGED_FLAG )
                {
                    xAccessGranted = pdTRUE;
                }
                else if( ( xTaskMpuSettings->ulTaskFlags & portTASK_IN_APP_SYSTEM_CALL_FLAG ) == portTASK_IN_APP_SYSTEM_CALL_FLAG )
                {
                    /* RP2350 fork: framework code inside an APPLICATION system call. It runs
                     * privileged on the caller's behalf and uses kernel objects of its own -- a
                     * driver task it notifies, a queue it posts to -- which the caller's list has no
                     * reason to hold, and should not. The handle comes from that code, not from the
                     * task; an application system call that takes a handle from its caller checks it
                     * itself (pico_frtos_task_delete_child(), pico_frtos_stream_buffer_delete()).
                     * During a KERNEL system call the flag is clear, so the list below decides
                     * exactly where an unprivileged task picks the handle. Same split as
                     * xPortIsAuthorizedToAccessBufferFromWrapper(). */
                    xAccessGranted = pdTRUE;
                }
                else
                {
                    if( ( xTaskMpuSettings->ulAccessControlList[ ulAccessControlListEntryIndex ] & ( 1U << ulAccessControlListEntryBit ) ) != 0 )
                    {
                        xAccessGranted = pdTRUE;
                    }
                }
            }

            return xAccessGranted;
        }

    #else /* #if ( configENABLE_ACCESS_CONTROL_LIST == 1 ) */

        BaseType_t xPortIsAuthorizedToAccessKernelObject( int32_t lInternalIndexOfKernelObject ) /* PRIVILEGED_FUNCTION */
        {
            ( void ) lInternalIndexOfKernelObject;

            /* If Access Control List feature is not used, all the tasks have
             * access to all the kernel objects. */
            return pdTRUE;
        }

    #endif /* #if ( configENABLE_ACCESS_CONTROL_LIST == 1 ) */

#endif /* #if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) ) */
/*-----------------------------------------------------------*/
#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 ) || ( configSUPPORT_PICO_TIME_INTEROP == 1 )
/* Whole ticks until t, rounded up. Clamped to portMAX_DELAY - 1: portMAX_DELAY itself means "no
 * timeout" to the kernel, and a wider value would be cut to its low bits. A clamped wait ends
 * before t, which both callers tolerate: the timed lock reports "not reached" to an SDK loop that
 * re-checks the deadline, and the SDK busy-waits whatever a sleep leaves of it. */
    static TickType_t prvGetTicksToWaitBefore( absolute_time_t t )
    {
        const int64_t xDelay = absolute_time_diff_us( get_absolute_time(), t );
        const uint32_t ulTickPeriod = 1000000 / configTICK_RATE_HZ;
        uint64_t ullTicks;

        if( xDelay <= 0 )
        {
            return 0;
        }

        ullTicks = ( ( ( uint64_t ) xDelay - 1U ) / ulTickPeriod ) + 1U;

        if( ullTicks >= ( uint64_t ) portMAX_DELAY )
        {
            return portMAX_DELAY - 1U;
        }

        return ( TickType_t ) ullTicks;
    }
#endif /* if ( configSUPPORT_PICO_SYNC_INTEROP == 1 ) || ( configSUPPORT_PICO_TIME_INTEROP == 1 ) */

#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )

/* DIVERGENCE from the plain port: a task's owner id is its serial, not its TCB address. Two reasons:
 * A TCB address is reused as soon as the task is deleted and its memory freed, so a task that dies
 * holding a recursive lock leaves an owner id behind that the next task allocated at the same address
 * will recognise as its own -- it then re-enters that lock and may release it. The serial is never 
 * reused (see ulNextTaskSerial). And the id is handed to unprivileged code through the 
 * pico_frtos_lock_owner_id() system call.
 *
 * Bit 31 keeps the two id spaces apart: serials count up from 1, and so do the substitutes below
 * (core number before the scheduler, core + exception * 2 in handler mode), which top out far below
 * it. LOCK_INVALID_OWNER_ID is all ones and would take 2^31 task creations to reach. */
    #define portLOCK_OWNER_ID_TASK_BIT    ( 0x80000000UL )

    portHOT_FUNCTION( ulPortLockGetCurrentOwnerId )
    uint32_t ulPortLockGetCurrentOwnerId()
    {
        if( portIS_FREE_RTOS_CORE() )
        {
            uint32_t exception = __get_current_exception();

            if( !exception )
            {
                return xTaskGetMPUSettings( NULL )->ulTaskSerial | portLOCK_OWNER_ID_TASK_BIT;
            }

            /* Bit 31 clear, so these can't be confused with a task's id (see above) */
            /* We make all exception handler/core combinations distinct owners */
            return get_core_num() + exception * 2;
        }

        /* Bit 31 clear, so this can't be confused with a task's id (see above) */
        return get_core_num();
    }

/* The list of spin lock ulLockNum that the primitive pxLockCore waits and notifies on. The address is
 * only hashed, never dereferenced: a Fibonacci multiply mixes the low address bits, in which
 * neighbouring primitives differ, into bits 16 and up. */
    static inline uint32_t prvPortSyncListIndex( uint32_t ulLockNum,
                                                 const struct lock_core * pxLockCore )
    {
        const uint32_t ulHash = ( ( uint32_t ) ( uintptr_t ) pxLockCore * 0x9E3779B1UL ) >> 16;

        return ( ulLockNum * configPICO_SYNC_WAIT_LISTS_PER_LOCK ) +
               ( ulHash % configPICO_SYNC_WAIT_LISTS_PER_LOCK );
    }

/* Link this task into wait list ulList. Called with the list's spin lock held, so the enqueue is
 * atomic with respect to the caller's condition check and to any notify. */
    static inline void prvPortSyncEnqueue( uint32_t ulList,
                                           PortSyncWaiter_t * pxWaiter,
                                           const struct lock_core * pxLockCore )
    {
        pxWaiter->xTask = xTaskGetCurrentTaskHandle();
        pxWaiter->pxLockCore = pxLockCore;
        pxWaiter->pxNext = pxPortSyncWaitLists[ ulList ];
        pxPortSyncWaitLists[ ulList ] = pxWaiter;
    }

/* Remove this task's node again, if a notify has not already taken it. Called with the spin lock
 * held. Must run before the waiter returns: the node is stack-allocated, and leaving it linked
 * would expose a notifier to a dead frame. Returns pdFALSE if a notifier had taken it, i.e. a
 * notification for this node is committed, if not yet delivered. */
    static inline BaseType_t prvPortSyncDequeue( uint32_t ulList,
                                                 PortSyncWaiter_t * pxWaiter )
    {
        PortSyncWaiter_t ** ppxLink = &pxPortSyncWaitLists[ ulList ];

        while( *ppxLink != NULL )
        {
            if( *ppxLink == pxWaiter )
            {
                *ppxLink = pxWaiter->pxNext;
                return pdTRUE;
            }

            ppxLink = &( ( *ppxLink )->pxNext );
        }

        return pdFALSE;
    }

/* Mask PendSV, and with it every context switch on this core, without touching any interrupt above
 * the kernel's own priority: portMIN_INTERRUPT_PRIORITY is the level PendSV and SysTick run at.
 * BASEPRI_MAX only ever raises the mask, so an ISR or a caller that already masks more keeps its
 * level. The output is early-clobber so it cannot share a register with the input -- the trap
 * described at the inline mask helpers in portmacro.h. */
    static inline uint32_t prvPortSyncMaskPreemption( void )
    {
        uint32_t ulOriginal;

        __asm volatile (
            "   mrs %0, basepri         \n"
            "   msr basepri_max, %1     \n"
            "   isb                     \n"
            : "=&r" ( ulOriginal ) : "r" ( portMIN_INTERRUPT_PRIORITY ) : "memory"
            );

        return ulOriginal;
    }

    static inline void prvPortSyncRestorePreemption( uint32_t ulOriginal )
    {
        __asm volatile ( "msr basepri, %0" ::"r" ( ulOriginal ) : "memory" );
    }

/**
 * @brief Wake the tasks waiting on pxLockCore, and release the spin lock while doing so.
 *
 * Entered with pxSpinLock held (ulSave is the caller's saved interrupt state) and returns with it
 * released. Handles are copied out under the lock and the notifications are sent with it dropped:
 * notifying under an SDK spin lock would take a kernel lock beneath it, an ordering that exists
 * nowhere else in this port. Dropping the lock is also what makes the node lifetime work — once a
 * handle is copied, the notifier never dereferences the node again, so the woken task is free to
 * return and reclaim its frame.
 *
 * Only the list pxLockCore hashes to is walked, and only waiters whose pxLockCore matches are taken;
 * foreign waiters that merely share the striped spin lock and the hash stay linked and asleep (see
 * the note on PortSyncWaiter_t). pxLockCore NULL means "wake every waiter on every list of this lock"
 * and exists for the cross-core path, which is handed a lock *number* out of a bitmask and cannot
 * name the primitive.
 *
 * A copied handle stays valid until it is delivered because the task it names cannot be freed in
 * between: each pass counts itself in ulPortSyncNotifiesInFlight[] before it takes a node, and
 * vPortSyncCleanUpTask() waits for the count to drain. Two choices keep that wait short and free of
 * deadlock. The window between unlock and delivery runs with PendSV masked, so this task cannot be
 * switched out inside it -- a cleanup waiting on it always waits for code that is running, on the
 * other core. And the notifications go through the FromISR variant in task context too: its
 * critical section takes only the kernel's ISR lock, never the task lock that vTaskSuspendAll()
 * holds for the whole suspension on SMP, so a cleanup in a task that suspended the scheduler cannot
 * be what the notifier waits for. The FromISR variant also restores BASEPRI rather than clearing it,
 * which keeps the PendSV mask up across the batch.
 */
    static void prvPortSyncNotify( spin_lock_t * pxSpinLock,
                                   uint32_t ulLockNum,
                                   const struct lock_core * pxLockCore,
                                   uint32_t ulSave )
    {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        BaseType_t xMoreWaiters;
        /* The lists to walk: the primitive's own, or for NULL every list of the lock. */
        uint32_t ulList = ( pxLockCore != NULL ) ? prvPortSyncListIndex( ulLockNum, pxLockCore )
                                                 : ( ulLockNum * configPICO_SYNC_WAIT_LISTS_PER_LOCK );
        const uint32_t ulLastList = ( pxLockCore != NULL ) ? ulList
                                                           : ( ulList + configPICO_SYNC_WAIT_LISTS_PER_LOCK - 1U );

        do
        {
            TaskHandle_t xBatch[ portPICO_SYNC_NOTIFY_BATCH ];
            PortSyncWaiter_t ** ppxLink = &pxPortSyncWaitLists[ ulList ];
            PortSyncWaiter_t * pxRest;
            UBaseType_t uxCount = 0;
            UBaseType_t i;
            uint32_t ulOriginalMask;

            /* Counted before the first node leaves the list. Sequentially consistent, so the count is
             * visible to vPortSyncCleanUpTask() no later than the unlink is -- the cleanup may read a
             * list head without taking the lock. */
            ( void ) __atomic_add_fetch( &ulPortSyncNotifiesInFlight[ ulLockNum ], 1UL, __ATOMIC_SEQ_CST );

            while( ( uxCount < portPICO_SYNC_NOTIFY_BATCH ) && ( *ppxLink != NULL ) )
            {
                PortSyncWaiter_t * pxWaiter = *ppxLink;

                if( ( pxLockCore == NULL ) || ( pxWaiter->pxLockCore == pxLockCore ) )
                {
                    /* Unlink; ppxLink now addresses the successor, so it must not advance. */
                    *ppxLink = pxWaiter->pxNext;
                    xBatch[ uxCount++ ] = pxWaiter->xTask;
                }
                else
                {
                    ppxLink = &( pxWaiter->pxNext );
                }
            }

            /* "More waiters" must mean more *matching* ones. "List not empty" would spin this loop
             * forever the moment a foreign waiter shares the list: the next pass would take nothing
             * and find the list non-empty again. Everything before ppxLink has already been taken or
             * skipped, so scanning from there is enough. With this list done, the NULL case moves on
             * to the next non-empty list of the lock. */
            xMoreWaiters = pdFALSE;

            for( pxRest = *ppxLink; pxRest != NULL; pxRest = pxRest->pxNext )
            {
                if( ( pxLockCore == NULL ) || ( pxRest->pxLockCore == pxLockCore ) )
                {
                    xMoreWaiters = pdTRUE;
                    break;
                }
            }

            while( ( xMoreWaiters == pdFALSE ) && ( ulList < ulLastList ) )
            {
                ulList++;

                if( pxPortSyncWaitLists[ ulList ] != NULL )
                {
                    xMoreWaiters = pdTRUE;
                }
            }

            ulOriginalMask = prvPortSyncMaskPreemption();
            spin_unlock( pxSpinLock, ulSave );

            for( i = 0; i < uxCount; i++ )
            {
                vTaskNotifyGiveIndexedFromISR( xBatch[ i ], configPICO_SYNC_NOTIFY_INDEX,
                                               &xHigherPriorityTaskWoken );
            }

            ( void ) __atomic_sub_fetch( &ulPortSyncNotifiesInFlight[ ulLockNum ], 1UL, __ATOMIC_RELEASE );
            prvPortSyncRestorePreemption( ulOriginalMask );

            if( xMoreWaiters != pdFALSE )
            {
                ulSave = spin_lock_blocking( pxSpinLock );
            }
        } while( xMoreWaiters != pdFALSE );

        /* In task context as well: it pends PendSV, which is what the kernel's own notify would have
         * done for a woken task that is to run on this core. */
        portYIELD_FROM_ISR( xHigherPriorityTaskWoken );
    }

/**
 * @brief Block on ulLockNum's wait list, having been enqueued under its spin lock.
 *
 * The spin lock must be held on entry and is released here; it is re-taken briefly afterwards to
 * unlink. Returns pdTRUE if a notification arrived, pdFALSE on timeout.
 *
 * pxKey names the primitive and is only ever compared, never dereferenced; pxSpinLock is the lock
 * the caller holds. They arrive separately so that nothing here reads the spin lock pointer out of
 * the primitive a second time -- see vPortLockInternalSpinUnlockWithWaitOn().
 */
    portHOT_FUNCTION( prvPortSyncWait )
    static BaseType_t prvPortSyncWait( const struct lock_core * pxKey,
                                       spin_lock_t * pxSpinLock,
                                       uint32_t ulLockNum,
                                       uint32_t ulSave,
                                       TickType_t xTicksToWait )
    {
        const uint32_t ulList = prvPortSyncListIndex( ulLockNum, pxKey );
        PortSyncWaiter_t xWaiter;
        uint32_t ulNotified;
        BaseType_t xLinked;

        prvPortSyncEnqueue( ulList, &xWaiter, pxKey );
        spin_unlock( pxSpinLock, ulSave );

        /* Clear-on-exit: a surplus count would only cause a spurious return later, which the SDK
         * contract permits, but resetting keeps it from accumulating. Nothing is lost by it — the
         * caller re-checks its condition under the spin lock and comes back if it must. */
        ulNotified = ulTaskNotifyTakeIndexed( configPICO_SYNC_NOTIFY_INDEX, pdTRUE, xTicksToWait );

        ulSave = spin_lock_blocking( pxSpinLock );
        xLinked = prvPortSyncDequeue( ulList, &xWaiter );
        spin_unlock( pxSpinLock, ulSave );

        /* Timed out, but a notifier took the node in the meantime: its notification is committed and
         * arrives shortly (prvPortSyncNotify() delivers with PendSV masked). Collect it here, so it
         * does not end a later wait of this task before anything happened there. */
        if( ( ulNotified == 0 ) && ( xLinked == pdFALSE ) )
        {
            ulNotified = ulTaskNotifyTakeIndexed( configPICO_SYNC_NOTIFY_INDEX, pdTRUE, portMAX_DELAY );
        }

        return ( ulNotified != 0 ) ? pdTRUE : pdFALSE;
    }

/* See portmacro.h. Runs as the first action of prvDeleteTCB(), outside any kernel critical section,
 * for a task that is no longer running and can no longer enqueue itself.
 *
 * A list head is read without its lock first, and the lock is taken only for a list that holds
 * anything. The deleted task's node, if any, was linked before the task last blocked, so it shows up
 * here; and skipping empty lists keeps this off every hardware spin lock that never carries waiters --
 * the kernel's own among them, whose task lock this core holds while the scheduler is suspended.
 *
 * The wait for the in-flight counts is a plain spin. A pass that is counted is running on the other
 * core with PendSV masked (see prvPortSyncNotify()), needs nothing this side holds, and drops its
 * count within a handful of notifications. It is never on this core: a pass cannot be switched out,
 * and an ISR that runs one has finished before the interrupted code resumes. */
    void vPortSyncCleanUpTask( void * pxTCB ) PRIVILEGED_FUNCTION;

    void vPortSyncCleanUpTask( void * pxTCB ) /* PRIVILEGED_FUNCTION */
    {
        uint32_t ulLockNum;
        uint32_t ulList;

        for( ulList = 0; ulList < ( NUM_SPIN_LOCKS * configPICO_SYNC_WAIT_LISTS_PER_LOCK ); ulList++ )
        {
            if( __atomic_load_n( &pxPortSyncWaitLists[ ulList ], __ATOMIC_RELAXED ) != NULL )
            {
                spin_lock_t * pxSpinLock = spin_lock_instance( ulList / configPICO_SYNC_WAIT_LISTS_PER_LOCK );
                uint32_t ulSave = spin_lock_blocking( pxSpinLock );
                PortSyncWaiter_t ** ppxLink = &pxPortSyncWaitLists[ ulList ];

                while( *ppxLink != NULL )
                {
                    if( ( *ppxLink )->xTask == ( TaskHandle_t ) pxTCB )
                    {
                        *ppxLink = ( *ppxLink )->pxNext;
                    }
                    else
                    {
                        ppxLink = &( ( *ppxLink )->pxNext );
                    }
                }

                spin_unlock( pxSpinLock, ulSave );
            }
        }

        /* Pairs with the sequentially consistent count in prvPortSyncNotify(): a list head read
         * above as already emptied implies the count of the pass that emptied it is visible below. */
        __atomic_thread_fence( __ATOMIC_SEQ_CST );

        for( ulLockNum = 0; ulLockNum < NUM_SPIN_LOCKS; ulLockNum++ )
        {
            while( __atomic_load_n( &ulPortSyncNotifiesInFlight[ ulLockNum ], __ATOMIC_ACQUIRE ) != 0UL )
            {
            }
        }
    }

/* The three SDK interop hooks come in two shapes. The `...On` variants take the primitive's
 * identity (pxKey, only ever compared) and the spin lock it is guarded by (pxSpinLock, the one
 * actually operated) as separate arguments, and read neither out of the other. The SDK-shaped
 * functions after them are thin wrappers that read pxLock->spin_lock exactly once.
 *
 * DIVERGENCE from the plain port, and the reason is the MPU. pico_sync is reachable from an
 * unprivileged task through application system calls (pico-utils/pico/mpu_syscalls.c), and there
 * the lock_core lives in memory that task -- and every other task in its zone -- can write. The
 * system call validates the spin lock pointer once, into a local; if this code then fetched it
 * again from the lock_core, a second task could swap it in between and have privileged code unlock
 * (store 0 to) an address of its choosing. So the validated pointer is passed in, and the lock_core
 * address is kept only as the wait-list key, which never has to be trusted: at worst a foreign key
 * wakes nobody, or wakes a task that re-checks its condition and blocks again. */
    portHOT_FUNCTION( vPortLockInternalSpinUnlockWithWaitOn )
    void vPortLockInternalSpinUnlockWithWaitOn( const struct lock_core * pxKey,
                                                spin_lock_t * pxSpinLock,
                                                uint32_t ulSave )
    {
        configASSERT( !portCHECK_IF_IN_ISR() );
        configASSERT( pxSpinLock );

        if( !portIS_FREE_RTOS_CORE() )
        {
            spin_unlock( pxSpinLock, ulSave );
            __wfe();
        }
        else
        {
            /* The requirement (from the SDK) on this implementation is that this method
             * should always wake up from a corresponding call to vPortLockInternalSpinUnlockWithNotify
             * that happens after this method is called.
             *
             * The moment we unlock the spin lock, other tasks can run, so we must be sure that a
             * notify occurring from here on cannot be missed. Holding interrupts off until the task
             * has actually blocked cannot achieve that, because the kernel wait call re-enables
             * them at points of its own.
             *
             * The mechanism below needs no such hold: this task is already linked into the
             * lock's wait list, and it was linked there under the very spin lock the caller used to
             * test its condition. A notify racing with us therefore either has not yet taken the
             * lock — in which case it will find us on the list — or has already taken us off it and
             * incremented our notification value, in which case the wait below returns at once.
             * There is no window in between, because a task notification is per-task state rather
             * than a bit shared with unrelated waiters. */
            ( void ) prvPortSyncWait( pxKey, pxSpinLock, spin_lock_get_num( pxSpinLock ),
                                      ulSave, portMAX_DELAY );
        }
    }

    portHOT_FUNCTION( vPortLockInternalSpinUnlockWithNotifyOn )
    void vPortLockInternalSpinUnlockWithNotifyOn( const struct lock_core * pxKey,
                                                  spin_lock_t * pxSpinLock,
                                                  uint32_t ulSave )
    {
        uint32_t ulLockNum = spin_lock_get_num( pxSpinLock );

        if( portIS_FREE_RTOS_CORE() )
        {
            #if LIB_PICO_MULTICORE
                /* signal an event in case a regular core is waiting */
                __sev();
            #endif

            /* Takes the waiters off the list while the lock is still held and releases it before
             * notifying, so a notify can neither miss a waiter that enqueued under this lock nor
             * touch a node after its owner has been woken. */
            prvPortSyncNotify( pxSpinLock, ulLockNum, pxKey, ulSave );
        }
        else
        {
            __sev();
            #if ( configNUMBER_OF_CORES == 1 )
                if( pxCrossCoreSpinLock != pxSpinLock )
                {
                    spin_lock_unsafe_blocking( pxCrossCoreSpinLock );
                    ulCrossCoreLockMask |= ( 1u << ulLockNum );
                    spin_unlock_unsafe( pxCrossCoreSpinLock );
                }
                else
                {
                    ulCrossCoreLockMask |= ( 1u << ulLockNum );
                }

                /* This causes a doorbell irq on the other (FreeRTOS) core, which will notify the
                 * waiters of every lock flagged in the mask */
                if ( cDoorbellNum >= 0 )
                {
                    multicore_doorbell_set_other_core(cDoorbellNum);
                }
            #endif /* configNUMBER_OF_CORES == 1 */
            spin_unlock( pxSpinLock, ulSave );
        }
    }

    portHOT_FUNCTION( xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeoutOn )
    bool xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeoutOn( const struct lock_core * pxKey,
                                                                   spin_lock_t * pxSpinLock,
                                                                   uint32_t ulSave,
                                                                   absolute_time_t uxUntil )
    {
        configASSERT( !portCHECK_IF_IN_ISR() );
        configASSERT( pxSpinLock );

        /* note no need to check LIB_PICO_MULTICORE, as this is always returns true if that is not defined */
        if( !portIS_FREE_RTOS_CORE() )
        {
            spin_unlock( pxSpinLock, ulSave );
            return best_effort_wfe_or_timeout( uxUntil );
        }
        else
        {
            configASSERT( portIS_FREE_RTOS_CORE() );

            TickType_t uxTicksToWait = prvGetTicksToWaitBefore( uxUntil );
            BaseType_t xBlocked = pdFALSE;

            if( uxTicksToWait )
            {
                /* Same wait-list mechanism as vPortLockInternalSpinUnlockWithWaitOn(); see there.
                 * Only the bound differs. */
                ( void ) prvPortSyncWait( pxKey, pxSpinLock, spin_lock_get_num( pxSpinLock ),
                                          ulSave, uxTicksToWait );
                xBlocked = pdTRUE;
            }
            else
            {
                spin_unlock( pxSpinLock, ulSave );
            }

            if( time_reached( uxUntil ) )
            {
                return true;
            }
            else
            {
                /* Yield only if we did not block, so as not to hog the core. When uxTicksToWait was
                 * non-zero, prvPortSyncWait() has already given up the core and come back on a
                 * notification, and a yield would add a full PendSV round trip that switches to
                 * nobody. */
                if( xBlocked == pdFALSE )
                {
                    portYIELD();
                }

                /* We aren't sure if we've reached the timeout yet; the caller will check */
                return false;
            }
        }
    }

    void vPortLockInternalSpinUnlockWithWait( struct lock_core * pxLock,
                                              uint32_t ulSave )
    {
        vPortLockInternalSpinUnlockWithWaitOn( pxLock, pxLock->spin_lock, ulSave );
    }

    void vPortLockInternalSpinUnlockWithNotify( struct lock_core * pxLock,
                                                uint32_t ulSave )
    {
        vPortLockInternalSpinUnlockWithNotifyOn( pxLock, pxLock->spin_lock, ulSave );
    }

    bool xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeout( struct lock_core * pxLock,
                                                                 uint32_t ulSave,
                                                                 absolute_time_t uxUntil )
    {
        return xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeoutOn( pxLock, pxLock->spin_lock, ulSave, uxUntil );
    }

    #if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )
        /* runs before main */
        static void __attribute__( ( constructor ) ) prvRuntimeInitializer( void )
        {
            /* This must be done even before the scheduler is started, as the spin lock
             * is used by the overrides of the SDK wait/notify primitives */
            #if ( configNUMBER_OF_CORES == 1 )
                pxCrossCoreSpinLock = spin_lock_instance( next_striped_spin_lock_num() );
            #endif /* configNUMBER_OF_CORES == 1 */

            /* The wait lists need no construction — they are statically zero-initialised, and
             * there is no kernel object to create before the scheduler exists. */
        }
    #endif /* if ( configSUPPORT_PICO_SYNC_INTEROP == 1 ) */
#endif /* configSUPPORT_PICO_SYNC_INTEROP */

#if ( configSUPPORT_PICO_TIME_INTEROP == 1 )
    void xPortSyncInternalYieldUntilBefore( absolute_time_t t )
    {
        TickType_t uxTicksToWait = prvGetTicksToWaitBefore( t );

        if( uxTicksToWait )
        {
            vTaskDelay( uxTicksToWait );
        }
    }
#endif /* configSUPPORT_PICO_TIME_INTEROP */

/*-----------------------------------------------------------*/

#if ( configNUMBER_OF_CORES != 1 )
    portHOT_FUNCTION( vYieldCore )
    void vYieldCore( int xCoreID )
    {
        /* Remove warning if configASSERT is not defined.
         * xCoreID is not used in this function due to this is a dual-core system. The yielding core must be different from the current core. */
        ( void ) xCoreID;

        configASSERT( xCoreID != ( int ) portGET_CORE_ID() );

    #if ( configNUMBER_OF_CORES != 1 )

        /* will cause interrupt on other core if not already pending */
        configASSERT( cDoorbellNum >= 0);
        multicore_doorbell_set_other_core(cDoorbellNum);
    #endif
    }
#endif // ( configNUMBER_OF_CORES != 1 )

/*-----------------------------------------------------------*/
