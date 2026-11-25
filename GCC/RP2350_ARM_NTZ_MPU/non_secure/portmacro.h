/*
 * FreeRTOS Kernel V11.3.0
 * Copyright (C) 2021 Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * Copyright (c) 2024 Raspberry Pi (Trading) Ltd.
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

#ifndef PORTMACRO_H
#define PORTMACRO_H

/* *INDENT-OFF* */
#ifdef __cplusplus
    extern "C" {
#endif
/* *INDENT-ON* */

#include "pico.h"
#include "hardware/sync.h"

/*-----------------------------------------------------------
 * Port specific definitions.
 *
 * The settings in this file configure FreeRTOS correctly for the given hardware
 * and compiler.
 *
 * These settings should not be altered.
 *------------------------------------------------------------------------------
 */

/**
 * Architecture specifics.
 */
#define portARCH_NAME                    "Cortex-M33"
#define portHAS_ARMV8M_MAIN_EXTENSION    1
#define portARMV8M_MINOR_VERSION         0
#define portDONT_DISCARD                 __attribute__( ( used ) )
/*-----------------------------------------------------------*/

/* Base address portasm.c reads the CPUID from. Secure SIO by default; a Non-secure build would
 * have to point this at SIO_NONSEC_BASE. Kept as a macro so that seam stays visible and cheap. */
#ifndef portSIO_BASE
#define portSIO_BASE SIO_BASE
#endif

/*-----------------------------------------------------------*/

#ifdef configUSE_DCP_SAVE_RESTORE
#define portUSE_DCP_SAVE_RESTORE configUSE_DCP_SAVE_RESTORE
#elif (LIB_PICO_DOUBLE_PICO/* || LIB_PICO_FLOAT_PICO*/) // todo we don't use DCP in float yet
#define portUSE_DCP_SAVE_RESTORE 1
#endif

/* ARMv8-M common port configurations. */
#include "portmacrocommon.h"
/*-----------------------------------------------------------*/

#ifndef configENABLE_MVE
    #define configENABLE_MVE    0
#elif( configENABLE_MVE != 0 )
    #error configENABLE_MVE must be left undefined, or defined to 0 for the Cortex-M33.
#endif
/*-----------------------------------------------------------*/

/**
 * @brief Critical section management.
 */

/* ulSetInterruptMask()/vClearInterruptMask() in portasm.c are __asm bodies that end in their own
 * "bx lr", so no amount of LTO can inline them: every critical section, every taskENTER_CRITICAL()
 * and every portDISABLE_INTERRUPTS() pays a bl into flash plus the return. They are written that way
 * for the MPU build, where they must live in the privileged_functions section -- an inline copy
 * would land in whatever section its caller sits in, and an unprivileged caller's "msr basepri" is
 * silently ignored by the hardware, so the critical section would simply not happen. Out of line, the
 * same caller faults on the call instead.
 *
 * That objection holds for code that may run unprivileged, and the kernel's and the port's own
 * translation units are not such code: the consumer's linker script places their functions in
 * privileged flash, which an unprivileged task cannot execute. The one exception, prvTaskExitError(),
 * calls ulSetInterruptMask() by name for exactly this reason. Those
 * units, and only those, define MPU_WRAPPERS_INCLUDED_FROM_API_FILE while they include the kernel
 * headers, so they get the inline copies, as the non-MPU build does everywhere; every other unit
 * keeps the out-of-line portasm.c versions. That covers vTaskEnterCritical() and its siblings in
 * tasks.c, where most critical sections end up. A consumer unit that defines the macro for itself
 * gets the inline copies too, and must then never run unprivileged.
 * Same instructions and the same barriers as portasm.c, only without the call. */
#if ( configENABLE_MPU == 0 ) || defined( MPU_WRAPPERS_INCLUDED_FROM_API_FILE )

portFORCE_INLINE static uint32_t ulPortSetInterruptMaskInline( void )
{
    uint32_t ulOriginalBASEPRI, ulNewBASEPRI;

    __asm volatile
    (
        "   mrs %0, basepri                                 \n"
        "   mov %1, %2                                      \n"
        "   msr basepri, %1                                 \n"
        "   dsb                                             \n"
        "   isb                                             \n"
        : "=r" ( ulOriginalBASEPRI ), "=r" ( ulNewBASEPRI )
        : "i" ( configMAX_SYSCALL_INTERRUPT_PRIORITY )
        : "memory"
    );

    return ulOriginalBASEPRI;
}

portFORCE_INLINE static void vPortClearInterruptMaskInline( uint32_t ulMask )
{
    __asm volatile
    (
        "   msr basepri, %0                                 \n"
        "   dsb                                             \n"
        "   isb                                             \n"
        ::"r" ( ulMask ) : "memory"
    );
}

#else /* ( configENABLE_MPU == 0 ) || defined( MPU_WRAPPERS_INCLUDED_FROM_API_FILE ) */

/* Code that may run unprivileged routes both through the out-of-line portasm.c versions, which
 * portmacrocommon.h already declares as PRIVILEGED_FUNCTIONs. */
    #define ulPortSetInterruptMaskInline()          ulSetInterruptMask()
    #define vPortClearInterruptMaskInline( state )  vClearInterruptMask( state )

#endif /* ( configENABLE_MPU == 0 ) || defined( MPU_WRAPPERS_INCLUDED_FROM_API_FILE ) */

#define portSET_INTERRUPT_MASK()        ulPortSetInterruptMaskInline()
#define portCLEAR_INTERRUPT_MASK(state) vPortClearInterruptMaskInline( state )
#define portDISABLE_INTERRUPTS()        portSET_INTERRUPT_MASK()
#define portENABLE_INTERRUPTS()         portCLEAR_INTERRUPT_MASK( 0 )

#if ( configNUMBER_OF_CORES == 1 )
    #define portSET_INTERRUPT_MASK_FROM_ISR()         ulPortSetInterruptMaskInline()
    #define portCLEAR_INTERRUPT_MASK_FROM_ISR( x )    vPortClearInterruptMaskInline( x )
    #define portENTER_CRITICAL()                      vPortEnterCritical()
    #define portEXIT_CRITICAL()                       vPortExitCritical()
#else /* ( configNUMBER_OF_CORES == 1 ) */
    /* SMP enabled */
    #undef portENTER_CRITICAL
    #undef portEXIT_CRITICAL

    /* portmacrocommon.h (included above) routes these to the out-of-line portasm.c versions, and
     * under SMP they are the hot ones: vTaskEnterCritical()/vTaskExitCritical() use them on every
     * critical section. Same reasoning as ulPortSetInterruptMaskInline() above. */
    #undef portSET_INTERRUPT_MASK_FROM_ISR
    #undef portCLEAR_INTERRUPT_MASK_FROM_ISR
    #define portSET_INTERRUPT_MASK_FROM_ISR()         ulPortSetInterruptMaskInline()
    #define portCLEAR_INTERRUPT_MASK_FROM_ISR( x )    vPortClearInterruptMaskInline( x )

    extern void vTaskEnterCritical( void );
    extern void vTaskExitCritical( void );
    extern UBaseType_t vTaskEnterCriticalFromISR( void );
    extern void vTaskExitCriticalFromISR( UBaseType_t uxSavedInterruptStatus );

    #define portENTER_CRITICAL()               vTaskEnterCritical()
    #define portEXIT_CRITICAL()                vTaskExitCritical()
    #define portENTER_CRITICAL_FROM_ISR()      vTaskEnterCriticalFromISR()
    #define portEXIT_CRITICAL_FROM_ISR( x )    vTaskExitCriticalFromISR( x )
#endif /* if ( configNUMBER_OF_CORES != 1 ) */

/*-----------------------------------------------------------*/

/* Exception handlers */
#if ( configUSE_DYNAMIC_EXCEPTION_HANDLERS == 0 )
/* We only need to override the SDK's weak functions if we want to replace them at compile time */
#define SVC_Handler        isr_svcall
#define PendSV_Handler     isr_pendsv
#define SysTick_Handler    isr_systick
#endif

/*-----------------------------------------------------------*/

/* Multi-core */
#define portMAX_CORE_COUNT    2

/* Check validity of number of cores specified in config */
#if ( configNUMBER_OF_CORES < 1 || portMAX_CORE_COUNT < configNUMBER_OF_CORES )
#error "Invalid number of cores specified in config!"
#endif

#if ( configTICK_CORE < 0 || configTICK_CORE >= configNUMBER_OF_CORES )
#error "Invalid tick core specified in config!"
#endif
/* FreeRTOS core id is always zero based, so always 0 if we're running on only one core */
#if configNUMBER_OF_CORES != 1
#define portGET_CORE_ID()    get_core_num()
#else
#define portGET_CORE_ID()    0
#endif

#define portCHECK_IF_IN_ISR()                                 \
    ( {                                                       \
        uint32_t ulIPSR;                                      \
        __asm volatile ( "mrs %0, IPSR" : "=r" ( ulIPSR )::); \
        ( ( uint8_t ) ulIPSR ) > 0; } )

void vYieldCore( int xCoreID );
#define portYIELD_CORE( a )                  vYieldCore( a )

/*-----------------------------------------------------------*/

/* Critical nesting count management. */
#if configNUMBER_OF_CORES == 1
#define portGET_CRITICAL_NESTING_COUNT( xCoreID )          ulCriticalNesting
#else
extern volatile uint32_t ulCriticalNestings[ configNUMBER_OF_CORES ];
#define portGET_CRITICAL_NESTING_COUNT( xCoreID )          ( ulCriticalNestings[ ( xCoreID ) ] )
#define portSET_CRITICAL_NESTING_COUNT( xCoreID, x )       ( ulCriticalNestings[ ( xCoreID ) ] = ( x ) )
#define portINCREMENT_CRITICAL_NESTING_COUNT( xCoreID )    ( ulCriticalNestings[ ( xCoreID ) ]++ )
#define portDECREMENT_CRITICAL_NESTING_COUNT( xCoreID )    ( ulCriticalNestings[ ( xCoreID ) ]-- )
#endif
/*-----------------------------------------------------------*/

/* Critical section management. */
#define portCRITICAL_NESTING_IN_TCB    0

#define portRTOS_SPINLOCK_COUNT    2

/* The owner and recursion record of the two kernel spin locks: one per image, defined in port.c.
 * vPortRecursiveLock() is inline because every critical section takes and releases both locks; its
 * record must not be, or every translation unit that expands the lock macros would keep one of
 * its own. */
extern volatile uint8_t ucOwnedByCore[ portMAX_CORE_COUNT ][ portRTOS_SPINLOCK_COUNT ];
extern volatile uint8_t ucRecursionCountByLock[ portRTOS_SPINLOCK_COUNT ];

/* Note this is a single method with uxAcquire parameter; it is always called with a compile
 * time constant for uxAcquire, and the compiler should do the right thing! */
static inline void vPortRecursiveLock( BaseType_t xCoreID,
                                       uint32_t ulLockNum,
                                       spin_lock_t * pxSpinLock,
                                       BaseType_t uxAcquire )
{
    configASSERT( ulLockNum < portRTOS_SPINLOCK_COUNT );

    if( uxAcquire )
    {
        if (!spin_try_lock_unsafe(pxSpinLock)) {
            if( ucOwnedByCore[ xCoreID ][ ulLockNum ] )
            {
                configASSERT( ucRecursionCountByLock[ ulLockNum ] != 255u );
                ucRecursionCountByLock[ ulLockNum ]++;
                return;
            }
            spin_lock_unsafe_blocking(pxSpinLock);
        }
        configASSERT( ucRecursionCountByLock[ ulLockNum ] == 0 );
        ucRecursionCountByLock[ ulLockNum ] = 1;
        ucOwnedByCore[ xCoreID ][ ulLockNum ] = 1;
    }
    else
    {
        configASSERT( ( ucOwnedByCore[ xCoreID ] [ulLockNum ] ) != 0 );
        configASSERT( ucRecursionCountByLock[ ulLockNum ] != 0 );

        if( !--ucRecursionCountByLock[ ulLockNum ] )
        {
            ucOwnedByCore[ xCoreID ] [ ulLockNum ] = 0;
            spin_unlock_unsafe(pxSpinLock);
        }
    }
}

#if ( configNUMBER_OF_CORES == 1 )
    #define portGET_ISR_LOCK( xCoreID )
    #define portRELEASE_ISR_LOCK( xCoreID )
    #define portGET_TASK_LOCK( xCoreID )
    #define portRELEASE_TASK_LOCK( xCoreID )
#else /* configNUMBER_OF_CORES == 1 */
    #define portGET_ISR_LOCK( xCoreID )         vPortRecursiveLock( ( xCoreID ), 0, spin_lock_instance( configSMP_SPINLOCK_0 ), pdTRUE )
    #define portRELEASE_ISR_LOCK( xCoreID )     vPortRecursiveLock( ( xCoreID ), 0, spin_lock_instance( configSMP_SPINLOCK_0 ), pdFALSE )
    #define portGET_TASK_LOCK( xCoreID )        vPortRecursiveLock( ( xCoreID ), 1, spin_lock_instance( configSMP_SPINLOCK_1 ), pdTRUE )
    #define portRELEASE_TASK_LOCK( xCoreID )    vPortRecursiveLock( ( xCoreID ), 1, spin_lock_instance( configSMP_SPINLOCK_1 ), pdFALSE )
#endif /* configNUMBER_OF_CORES == 1 */

/*-----------------------------------------------------------*/

/* Per-task cleanup hook.
 *
 * prvDeleteTCB() (tasks.c) calls portCLEAN_UP_TCB() as its very first action -- upstream's own
 * comment there says it is "used by ports/demos that want to allocate and clean RAM statically".
 * That is the one point at which a task is provably gone: for a task that deleted itself it runs in
 * the idle task, long after the task stopped executing. Immediately afterwards the kernel frees the
 * TCB and, for tskSTATICALLY_ALLOCATED_STACK_ONLY, leaves the stack alone.
 *
 * The consumer's hook, vPortCleanUpTCB(), is handed four things, all read straight out of the TCB:
 * the TCB itself, the task's creation serial, its FreeRTOS TLS array and whether it was created
 * privileged. The macro expands inside
 * tasks.c, where TCB_t is complete; upstream's TriCore port reaches into the TCB the same way. The
 * TCB is the *internal* handle -- under wrappers v2 not the pool index the MPU_<API>() wrappers take,
 * so it identifies the task but cannot be passed back into the task API. The serial
 * (xMPU_SETTINGS::ulTaskSerial in portmacrocommon.h) is the identity that is never reissued, and the
 * TLS array the one per-task store that survives the task's execution; it is NULL when
 * configNUM_THREAD_LOCAL_STORAGE_POINTERS is 0. The privilege is portTASK_IS_PRIVILEGED_FLAG, which
 * only task creation writes: what a consumer needs to tell a pointer an unprivileged task could have
 * planted in its TLS array from one privileged code put there.
 *
 * The hook runs last, after the port's own halves below, in whichever task deletes: the deleter, or
 * the idle task for a task that deleted itself. It must not block.
 *
 * The non-MPU port calls the same hook, with a serial of 0 and every task privileged. See
 * RP2350_ARM_NTZ_MPU/README.md. */
/* The port's own half of the cleanup, which is not the consumer's hook and must run whether or not
 * there is one: an unprivileged task owns a system call stack from the privileged heap (see
 * xSYSTEM_CALL_STACK_INFO in portmacrocommon.h) and this is where it goes back. Taken as void * so
 * that portmacro.h needs no kernel type; the macro expands in tasks.c, where TCB_t is complete. */
#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    /* No PRIVILEGED_FUNCTION here, for the reason given at vPortCleanUpTCB() below. */
    void vPortFreeSystemCallStack( void * pxTCB );

    #define portFREE_SYSTEM_CALL_STACK( pxTCB )    vPortFreeSystemCallStack( ( void * ) ( pxTCB ) )

#else

    #define portFREE_SYSTEM_CALL_STACK( pxTCB )    do {} while( 0 )

#endif

/* The pico_sync wait node of a task deleted while it waits sits on that task's stack -- inside an
 * application system call, on its system call stack -- and a notify may be on its way to it.
 * vPortSyncCleanUpTask() unlinks the node and waits for the notify, so it runs before either stack is
 * freed -- and before the consumer hook, which may release the task stack itself. */
#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && ( configENABLE_ACCESS_CONTROL_LIST == 1 ) )

    /* Takes the task's settings off the list a slot revocation walks (xMPU_SETTINGS in
     * portmacrocommon.h) before the TCB that holds them is freed. No PRIVILEGED_FUNCTION here, for the
     * reason given at vPortCleanUpTCB() below. */
    void vPortUnlinkTaskSettings( void * pxTCB );

    #define portUNLINK_TASK_SETTINGS( pxTCB )    vPortUnlinkTaskSettings( ( void * ) ( pxTCB ) )

#else

    #define portUNLINK_TASK_SETTINGS( pxTCB )    do {} while( 0 )

#endif

#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )

    /* No PRIVILEGED_FUNCTION here, for the reason given at vPortCleanUpTCB() below. */
    void vPortSyncCleanUpTask( void * pxTCB );

    #define portSYNC_CLEAN_UP_TASK( pxTCB )    vPortSyncCleanUpTask( ( void * ) ( pxTCB ) )

#else

    #define portSYNC_CLEAN_UP_TASK( pxTCB )    do {} while( 0 )

#endif

#if ( defined( configNUM_THREAD_LOCAL_STORAGE_POINTERS ) && ( configNUM_THREAD_LOCAL_STORAGE_POINTERS > 0 ) )

    #define portTCB_TLS_POINTERS( pxTCB )    ( ( void * const * ) ( pxTCB )->pvThreadLocalStoragePointers )

#else

    #define portTCB_TLS_POINTERS( pxTCB )    ( ( void * const * ) NULL )

#endif

#if ( configENABLE_MPU == 1 )

    /* No PRIVILEGED_FUNCTION here: portmacro.h is parsed from portable.h, before mpu_wrappers.h has
     * defined that macro. The definition in port.c carries the placement. */
    void vPortCleanUpTCB( void * pxTCB,
                          uint32_t ulSerial,
                          void * const * pvTlsPointers,
                          BaseType_t xPrivileged );

    #define portTCB_IS_PRIVILEGED( pxTCB ) \
    ( ( ( ( pxTCB )->xMPUSettings.ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) != 0UL ) ? pdTRUE : pdFALSE )

    #define portCLEAN_UP_TCB( pxTCB )                                                                   \
    do {                                                                                                \
        portSYNC_CLEAN_UP_TASK( pxTCB );                                                                \
        portUNLINK_TASK_SETTINGS( pxTCB );                                                              \
        portFREE_SYSTEM_CALL_STACK( pxTCB );                                                            \
        vPortCleanUpTCB( ( void * ) ( pxTCB ), ( pxTCB )->xMPUSettings.ulTaskSerial,                    \
                         portTCB_TLS_POINTERS( pxTCB ), portTCB_IS_PRIVILEGED( pxTCB ) );               \
    } while( 0 )

    /* Separate marker for consumers, because #ifdef portCLEAN_UP_TCB tells them nothing: FreeRTOS.h
     * defines it as a ( void ) no-op when no port did, so it is set in *every* build. */
    #define portCLEAN_UP_TCB_HOOK        1

#endif

/*-----------------------------------------------------------*/

/* Invalid-SVC hook, MPU port only.
 *
 * vPortSVCHandler_C() calls it from its default: branch, i.e. for an SVC number that is neither a
 * system call, nor the system call exit, nor one of the port's own SVCs -- a direct "svc #n" from
 * code, or a corrupted return into the middle of an instruction stream. configASSERT() already sits
 * in that branch, but it is empty in a release build, and the SVC then simply returns to its caller.
 * The hook is the release-build report: the port's weak default does nothing, a consumer overrides it
 * to halt or count. Runs in handler mode at the SVC's priority, with the SVC number and the stacked
 * PC of the caller.
 *
 * Only for privileged code and handler mode. An unprivileged task's unknown number, and every system
 * call vSystemCallEnter() or ulSystemCallExit() refuses, does not come here: the SVC returns into
 * vPortRejectedSystemCall() and faults the task (portREJECTED_SYSTEM_CALL_UDF in portmacrocommon.h). */
#if ( configENABLE_MPU == 1 )

    /* No PRIVILEGED_FUNCTION here, for the reason given at vPortCleanUpTCB() above. */
    void vApplicationInvalidSVCHook( uint8_t ucSVCNumber,
                                     uint32_t ulPC );

#endif

/*-----------------------------------------------------------*/

/* Kernel object pool statistics, MPU port only.
 *
 * Under wrappers v2 every task, queue, semaphore, timer, event group and stream buffer created through
 * an MPU_<API>() wrapper occupies one of configPROTECTED_KERNEL_OBJECT_POOL_SIZE slots, and creation
 * fails with NULL once they are gone. With portKERNEL_OBJECT_POOL_STATS set to 1 the creation trace
 * hooks sample the pool, and MPU_vPortGetKernelObjectPoolStats() (mpu_wrappers_smp.h) reports the
 * current count and the peak since boot -- the figure a pool size is chosen by.
 *
 * Set it in FreeRTOSConfig.h; it defaults to 0 when not set there. The cost is one scan of the pool
 * per kernel object created, inside a critical section.
 *
 * The hooks are defined here because portable.h pulls portmacro.h in before FreeRTOS.h supplies
 * its empty defaults. A hook the application's FreeRTOSConfig.h already defines is left as it is,
 * and objects of that kind then raise the peak only at the next sample. */
#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

    #ifndef portKERNEL_OBJECT_POOL_STATS
        #define portKERNEL_OBJECT_POOL_STATS    0
    #endif

    #if ( portKERNEL_OBJECT_POOL_STATS == 1 )

        /* No PRIVILEGED_FUNCTION here, for the reason given at vPortCleanUpTCB() above. */
        void vPortKernelObjectPoolSample( void );

        /* traceQUEUE_CREATE covers mutexes, semaphores and queue sets as well: all of them are
         * initialised through prvInitialiseNewQueue(). */
        #ifndef traceTASK_CREATE
            #define traceTASK_CREATE( pxNewTCB )                                   vPortKernelObjectPoolSample()
        #endif
        #ifndef traceQUEUE_CREATE
            #define traceQUEUE_CREATE( pxNewQueue )                                vPortKernelObjectPoolSample()
        #endif
        #ifndef traceTIMER_CREATE
            #define traceTIMER_CREATE( pxNewTimer )                                vPortKernelObjectPoolSample()
        #endif
        #ifndef traceEVENT_GROUP_CREATE
            #define traceEVENT_GROUP_CREATE( xEventGroup )                         vPortKernelObjectPoolSample()
        #endif
        #ifndef traceSTREAM_BUFFER_CREATE
            #define traceSTREAM_BUFFER_CREATE( pxStreamBuffer, xStreamBufferType )    vPortKernelObjectPoolSample()
        #endif

    #endif /* portKERNEL_OBJECT_POOL_STATS */

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

/*-----------------------------------------------------------*/

/* MPU wrappers for the SMP task API.
 *
 * mpu_wrappers.h redirects every public kernel API name to its MPU_<API> counterpart, but it was
 * never extended for the SMP task API -- xTaskCreateAffinitySet() and friends are absent from it,
 * so application code reaches the raw kernel functions and the resulting tasks never enter
 * xKernelObjectPool. Everything that later has to map such a task back to an external handle then
 * yields NULL, xTaskGetCurrentTaskHandle() included. mpu_wrappers_v2_smp.c in this directory
 * carries the missing wrappers and its header comment has the full analysis.
 *
 * The redirection belongs here rather than in a header of our own because portable.h pulls
 * portmacro.h in before mpu_wrappers.h (portable.h:105), i.e. before task.h is parsed -- which is
 * what lets these macros rename task.h's declarations, exactly as mpu_wrappers.h renames the ones
 * it covers. Guard and mechanism are copied from mpu_wrappers.h; MPU_WRAPPERS_INCLUDED_FROM_API_FILE
 * is what keeps tasks.c (and mpu_wrappers_v2_smp.c itself) seeing the real functions.
 *
 * The guards match task.h's own guards for each declaration, so a configuration that does not
 * declare one does not get a dangling rename for it either. */
#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && !defined( MPU_WRAPPERS_INCLUDED_FROM_API_FILE ) )

    #if ( ( configSUPPORT_DYNAMIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )
        #define xTaskCreateAffinitySet          MPU_xTaskCreateAffinitySet
    #endif

    #if ( ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )
        #define xTaskCreateStaticAffinitySet    MPU_xTaskCreateStaticAffinitySet
    #endif

    #if ( ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )
        #define vTaskCoreAffinitySet            MPU_vTaskCoreAffinitySet
        #define vTaskCoreAffinityGet            MPU_vTaskCoreAffinityGet
    #endif

    /* The restricted pair: the entry points a task needs to be created unprivileged AND pinned to a
     * core, i.e. what stage B uses. mpu_wrappers.h renames the two plain restricted forms but knows
     * nothing of the AffinitySet spellings either. */
    #if ( ( configSUPPORT_DYNAMIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )
        #define xTaskCreateRestrictedAffinitySet          MPU_xTaskCreateRestrictedAffinitySet
    #endif

    #if ( ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )
        #define xTaskCreateRestrictedStaticAffinitySet    MPU_xTaskCreateRestrictedStaticAffinitySet
    #endif

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) && !MPU_WRAPPERS_INCLUDED_FROM_API_FILE */

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* PORTMACRO_H */
