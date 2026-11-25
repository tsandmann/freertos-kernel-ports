/*
 * FreeRTOS Kernel <DEVELOPMENT BRANCH>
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
 * for the MPU build, where they must be naked PRIVILEGED_FUNCTIONs -- and this port does not support
 * that build at all (configENABLE_MPU/configENABLE_TRUSTZONE must be 0, see the port README), so the
 * cost buys nothing here. The kernel's own ARMv7-M port inlines the identical operation.
 * Same instructions and the same barriers as portasm.c, only without the call. */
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

#ifdef configUSE_DCP_SAVE_RESTORE
#define portUSE_DCP_SAVE_RESTORE configUSE_DCP_SAVE_RESTORE
#elif (LIB_PICO_DOUBLE_PICO/* || LIB_PICO_FLOAT_PICO*/) // todo we don't use DCP in float yet
#define portUSE_DCP_SAVE_RESTORE 1
#endif

#if portUSE_DCP_SAVE_RESTORE
#define portSTACK_LIMIT_PADDING 6
#endif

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

/* Per-task cleanup: prvDeleteTCB() (tasks.c) calls portCLEAN_UP_TCB() as its first action, before it
 * frees the stack and the TCB. A task deleted while it waits in an SDK pico_sync primitive still has
 * its wait node linked -- on the stack about to be freed -- and may have a notify on its way to it;
 * vPortSyncCleanUpTask() in port.c unlinks the node and waits for the notify. Taken as void * so that
 * portmacro.h needs no kernel type. */
#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )

    void vPortSyncCleanUpTask( void * pxTCB );

    #define portSYNC_CLEAN_UP_TASK( pxTCB )    vPortSyncCleanUpTask( ( void * ) ( pxTCB ) )

#else

    #define portSYNC_CLEAN_UP_TASK( pxTCB )    do {} while( 0 )

#endif

/* The consumer's per-task cleanup hook, called last, in whichever task deletes: the deleter, or the
 * idle task for a task that deleted itself. It is the one point at which a task is provably gone. It
 * is handed the TCB (the task's handle, about to be freed), a serial of 0 -- this port has no task
 * serial, the MPU variant passes its creation serial in the same place -- the task's FreeRTOS TLS
 * array, NULL when configNUM_THREAD_LOCAL_STORAGE_POINTERS is 0, and pdTRUE for the privilege, since
 * every task of this port runs privileged. The macro reads both out of the
 * TCB; it expands inside tasks.c, where TCB_t is complete. The hook must not block. The weak default
 * in port.c does nothing. */
#if ( defined( configNUM_THREAD_LOCAL_STORAGE_POINTERS ) && ( configNUM_THREAD_LOCAL_STORAGE_POINTERS > 0 ) )

    #define portTCB_TLS_POINTERS( pxTCB )    ( ( void * const * ) ( pxTCB )->pvThreadLocalStoragePointers )

#else

    #define portTCB_TLS_POINTERS( pxTCB )    ( ( void * const * ) NULL )

#endif

void vPortCleanUpTCB( void * pxTCB,
                      uint32_t ulSerial,
                      void * const * pvTlsPointers,
                      BaseType_t xPrivileged );

#define portCLEAN_UP_TCB( pxTCB )                                                            \
    do {                                                                                     \
        portSYNC_CLEAN_UP_TASK( pxTCB );                                                     \
        vPortCleanUpTCB( ( void * ) ( pxTCB ), 0UL, portTCB_TLS_POINTERS( pxTCB ), pdTRUE ); \
    } while( 0 )

/* Separate marker for consumers, because #ifdef portCLEAN_UP_TCB tells them nothing: FreeRTOS.h
 * defines it as a ( void ) no-op when no port did, so it is set in *every* build. */
#define portCLEAN_UP_TCB_HOOK    1

/* Task lineage: every task records the creation serial of the task that created it, as the MPU
 * variant does in vPortStoreTaskMPUSettings(). The serial is the kernel's own uxTCBNumber -- one
 * counter, bumped for every task created and never handed out twice until it wraps -- and the
 * creator's is kept in uxTaskNumber, which nothing in the kernel reads (vTaskSetTaskNumber() would
 * overwrite it). prvAddNewTaskToReadyList() expands this in its critical section, after the counter
 * is set and while the creator is still the running task on this core; before the scheduler runs
 * there is no creator and the field stays 0. Both fields exist only with configUSE_TRACE_FACILITY;
 * without it there is no lineage, and portTASK_LINEAGE stays undefined so a consumer can tell. */
#if defined( configUSE_TRACE_FACILITY ) && ( configUSE_TRACE_FACILITY == 1 )

    #define portSETUP_TCB( pxTCB )                                                                     \
    ( ( pxTCB )->uxTaskNumber = ( xSchedulerRunning != pdFALSE ) ?                                     \
                                ( ( const TCB_t * ) xTaskGetCurrentTaskHandle() )->uxTCBNumber : 0U )

    #define portTASK_LINEAGE    1

#endif

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* PORTMACRO_H */
