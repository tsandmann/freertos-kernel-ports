/*
 * FreeRTOS Kernel V11.3.0
 * Copyright (C) 2021 Amazon.com, Inc. or its affiliates.  All Rights Reserved.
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
 */

/*
 * MPU wrappers (v2) for the SMP task API -- the part upstream FreeRTOS V11.3.0 does not provide.
 * ====================================================================================
 *
 * Upstream added the SMP task API (xTaskCreateAffinitySet(), vTaskCoreAffinitySet(), ...) without
 * extending the MPU wrapper layer: neither mpu_wrappers.h nor mpu_wrappers_v2.c mentions any of
 * those names, and neither file contains a single occurrence of configNUMBER_OF_CORES.
 *
 * Why this file exists in this form
 * ---------------------------------
 * The pool helpers (MPU_GetFreeIndexInKernelObjectPool(), MPU_StoreTaskHandleAtIndex(), ...) are
 * static to mpu_wrappers_v2.c, so the additions have to share its translation unit. Including the
 * upstream .c here and appending to it keeps third_party/FreeRTOS-Kernel bit-identical to its
 * V11.3.0 tag.
 *
 * The four wrappers below are privileged direct wrappers, not system calls -- the same class as
 * upstream's MPU_xTaskCreate() / MPU_xTaskCreateStatic() / MPU_vTaskPrioritySet(), which is why
 * they need no SVC number, no naked trampoline in mpu_wrappers_v2_asm.c and no change to
 * vSystemCallEnter(). Task creation and affinity changes are privileged operations; an
 * unprivileged caller faults on the privileged_functions region, exactly as it does for
 * xTaskCreate() upstream.
 *
 * MAINTENANCE: coupled to the kernel version, like any patch would be. On a kernel bump, re-check
 * that MPU_GetFreeIndexInKernelObjectPool(), MPU_SetIndexFreeInKernelObjectPool(),
 * MPU_StoreTaskHandleAtIndex(), MPU_GetTaskHandleAtIndex(), IS_EXTERNAL_INDEX_VALID() and
 * CONVERT_TO_EXTERNAL_INDEX() still exist with these semantics, and re-diff the bodies below
 * against their upstream models. Base version: FreeRTOS-Kernel V11.3.0.
 *
 * Since V11.3.1 the same applies to MPU_xTimerDelete(), MPU_GetTimerHandleAtIndex() and
 * xKernelObjectPool[].xInternalObjectHandle, which the timer-delete replacement and the pool
 * statistics at the end of this file rely on. Once upstream frees the slot only after the daemon
 * has run the delete, the replacement and its rename go.
 *
 * The same again for the four delete wrappers replaced below -- MPU_vTaskDelete(),
 * MPU_vQueueDelete(), MPU_vEventGroupDelete(), MPU_vStreamBufferDelete() -- and for
 * MPU_GetIndexForTaskHandle(), MPU_GetQueueHandleAtIndex(), MPU_GetEventGroupHandleAtIndex() and
 * MPU_GetStreamBufferHandleAtIndex(): re-diff each replacement against its upstream model. All
 * four exist because upstream frees a slot without clearing its bit in the access control lists of
 * other tasks, and MPU_vTaskDelete() also because resolving, freeing and deleting are three separate
 * steps there -- see prvPortReleaseIndex() and prvPortTaskTryClaim().
 */

/* PORT_MPU_WRAPPERS_V2_SOURCE is the absolute path to the kernel's own mpu_wrappers_v2.c, handed
 * over by library.cmake. Same idiom the pico-sdk uses for PICO_CONFIG_RTOS_ADAPTER_HEADER, which
 * this port already passes the same way -- it avoids putting the kernel root on the include path. */
#ifndef PORT_MPU_WRAPPERS_V2_SOURCE
    #error "PORT_MPU_WRAPPERS_V2_SOURCE is not defined -- library.cmake of this port must set it."
#endif

#define portSMP_STRINGIFY_( x )    #x
#define portSMP_STRINGIFY( x )     portSMP_STRINGIFY_( x )

/* Upstream's MPU_xTaskGetIdleTaskHandleImpl() (mpu_wrappers_v2.c) calls xTaskGetIdleTaskHandle(),
 * which the kernel declares only for configNUMBER_OF_CORES == 1 -- under SMP the API is
 * xTaskGetIdleTaskHandleForCore(). Another spot where the v2 wrappers were never taught about SMP.
 * Mapping the single-core spelling onto core 0 lets the upstream wrapper compile and gives it a
 * defined meaning. The macro is function-like and stays inside this translation unit, and
 * mpu_wrappers.h's own object-like #define of the same name is inactive here because
 * MPU_WRAPPERS_INCLUDED_FROM_API_FILE is defined while it is parsed -- so the two never collide.
 * Nothing in this project calls xTaskGetIdleTaskHandle(); the mapping exists to keep the build
 * whole, not as an API promise. */
#if ( ( INCLUDE_xTaskGetIdleTaskHandle == 1 ) && ( configNUMBER_OF_CORES > 1 ) )
    #define xTaskGetIdleTaskHandle()    xTaskGetIdleTaskHandleForCore( 0 )
#endif

/* Rename the two upstream task-creation wrappers so this file can put its own in front of them --
 * see the portFORCE_TASK_PRIVILEGE block below for why. The renames must be in effect while the
 * upstream file is parsed so that its definitions and their prototypes in mpu_prototypes.h agree;
 * they are internal aliases and do not leave this translation unit. xTaskCreateRestricted() and
 * xTaskCreateRestrictedStatic() are deliberately NOT renamed: creating an unprivileged task is
 * exactly what they are for. */
#define MPU_xTaskCreate          MPU_xTaskCreateUnforced_
#define MPU_xTaskCreateStatic    MPU_xTaskCreateStaticUnforced_

/* Same technique for three handle-consuming wrappers, for a different reason: they only accept an
 * external handle, but privileged framework code legitimately holds internal ones (see
 * prvPortResolveTaskHandle() below). The replacements resolve either spelling.
 *
 * Note the asymmetry this creates for the two ...Impl ones, and that it is intentional: the naked
 * trampoline in mpu_wrappers_v2_asm.c is compiled without these macros and so branches to the
 * replacement for a PRIVILEGED caller, while uxSystemCallImplementations[] -- initialised inside the
 * upstream file, where the macros are active -- keeps pointing at the strict original for the
 * UNPRIVILEGED SVC path. That is the behaviour we want: an unprivileged task must never be holding a
 * raw TCB pointer in the first place, so there is nothing to be tolerant about. */
#define MPU_pcTaskGetName                       MPU_pcTaskGetNameStrict_
#define MPU_uxTaskGetStackHighWaterMarkImpl     MPU_uxTaskGetStackHighWaterMarkStrict_
#define MPU_uxTaskGetStackHighWaterMark2Impl    MPU_uxTaskGetStackHighWaterMark2Strict_

/* And once more for a correctness fix: upstream's MPU_xTimerDelete() frees the pool slot before the
 * timer daemon has run the delete, see the replacement below. */
#define MPU_xTimerDelete                        MPU_xTimerDeleteEager_

/* And for the access control list and for an atomic task delete, see prvPortReleaseIndex() and
 * prvPortTaskTryClaim() below. */
#define MPU_vTaskDelete                         MPU_vTaskDeleteUnclaimed_
#define MPU_vQueueDelete                        MPU_vQueueDeleteUnrevoked_
#define MPU_vEventGroupDelete                   MPU_vEventGroupDeleteUnrevoked_
#define MPU_vStreamBufferDelete                 MPU_vStreamBufferDeleteUnrevoked_

/* And for the buffer check: the upstream wrappers alone use the variant that also accepts the calling
 * task's own system call stack during an application system call, see
 * xPortIsAuthorizedToAccessBufferFromWrapper() in port.c. Every other caller keeps the strict
 * upstream check under its upstream name. */
#define xPortIsAuthorizedToAccessBuffer         xPortIsAuthorizedToAccessBufferFromWrapper

/* And for three system calls: two hand an unprivileged caller raw TCB pointers, the third scans the
 * kernel object pool on every call. See the replacements below. */
#define MPU_xTaskGetIdleTaskHandleImpl          MPU_xTaskGetIdleTaskHandleRaw_
#define MPU_uxTaskGetSystemStateImpl            MPU_uxTaskGetSystemStateRaw_
#define MPU_xTaskGetCurrentTaskHandleImpl       MPU_xTaskGetCurrentTaskHandleScan_

/* And for the timer callback, which upstream finds its index for by a scan of the pool: the
 * replacements register every timer in usPortTimerIndexHash[] below. */
#define MPU_xTimerCreate                        MPU_xTimerCreateUnhashed_
#define MPU_xTimerCreateStatic                  MPU_xTimerCreateStaticUnhashed_

/* And for the system call table itself. Upstream defines it as PRIVILEGED_DATA, i.e. writable RAM;
 * it is a list of addresses an unprivileged SVC jumps to. The upstream definition keeps a name
 * nothing refers to, and the table vSystemCallEnter() reads is the const one below, in flash. The
 * original stays in the image -- it shares this object's one privileged_data section with the kernel
 * object pool, so --gc-sections cannot drop it alone -- but unused, which the consumer's link can
 * check. */
#define uxSystemCallImplementations             prvUpstreamSystemCallImplementations_unused

/* The hot path in SRAM (port_hot_path.h): the two notification system calls the blocking hand-off of
 * an unprivileged task enters. Upstream declares each with PRIVILEGED_FUNCTION right before its
 * definition, and a second section would conflict with the one given here, so the upstream file is
 * parsed with PRIVILEGED_FUNCTION empty -- the same as tasks_mpu.c does for tasks.c. Its other
 * functions arrive as .text.<name> of this object then, which the consumer's linker script claims
 * into privileged flash together with privileged_functions. Its headers come first, in upstream's
 * order and with the renames above in effect, so that their own PRIVILEGED_FUNCTION declarations
 * keep the section. */
#if ( PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM == 1 )
    #define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
    #include "FreeRTOS.h"
    #include "task.h"
    #include "queue.h"
    #include "timers.h"
    #include "event_groups.h"
    #include "stream_buffer.h"
    #include "mpu_prototypes.h"
    #include "mpu_syscall_numbers.h"
    #undef MPU_WRAPPERS_INCLUDED_FROM_API_FILE
    #include "port_hot_path.h"

    #if ( configUSE_TASK_NOTIFICATIONS == 1 )
        BaseType_t MPU_xTaskGenericNotifyImpl( const xTaskGenericNotifyParams_t * pxParams ) portHOT_FUNCTION( MPU_xTaskGenericNotifyImpl );
        uint32_t MPU_ulTaskGenericNotifyTakeImpl( UBaseType_t uxIndexToWaitOn,
                                                  BaseType_t xClearCountOnExit,
                                                  TickType_t xTicksToWait ) portHOT_FUNCTION( MPU_ulTaskGenericNotifyTakeImpl );
    #endif

    #pragma push_macro( "PRIVILEGED_FUNCTION" )
    #undef PRIVILEGED_FUNCTION
    #define PRIVILEGED_FUNCTION
#endif /* PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM */

#include portSMP_STRINGIFY( PORT_MPU_WRAPPERS_V2_SOURCE )

#if ( PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM == 1 )
    #pragma pop_macro( "PRIVILEGED_FUNCTION" )
#endif

#undef MPU_xTaskCreate
#undef MPU_xTaskCreateStatic
#undef MPU_pcTaskGetName
#undef MPU_uxTaskGetStackHighWaterMarkImpl
#undef MPU_uxTaskGetStackHighWaterMark2Impl
#undef MPU_xTimerDelete
#undef MPU_vTaskDelete
#undef MPU_vQueueDelete
#undef MPU_vEventGroupDelete
#undef MPU_vStreamBufferDelete
#undef xPortIsAuthorizedToAccessBuffer
#undef MPU_xTaskGetIdleTaskHandleImpl
#undef MPU_uxTaskGetSystemStateImpl
#undef MPU_xTaskGetCurrentTaskHandleImpl
#undef MPU_xTimerCreate
#undef MPU_xTimerCreateStatic
#undef uxSystemCallImplementations

/* Set portFORCE_TASK_PRIVILEGE to 0 in FreeRTOSConfig.h only if omitting portPRIVILEGE_BIT in a plain
 * xTaskCreate() should mean "unprivileged". */
#ifndef portFORCE_TASK_PRIVILEGE
    #define portFORCE_TASK_PRIVILEGE    1
#endif

/* From here on MPU_WRAPPERS_INCLUDED_FROM_API_FILE is undefined again (the included file drops it
 * after pulling in the kernel headers) and task.h has already been parsed without the MPU renames.
 * Calls to xTaskCreateAffinitySet() & co. below therefore reach the real kernel functions, which is
 * exactly what these wrappers need. */

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/*-----------------------------------------------------------*/

/**
 * @brief Maps a task handle coming from application code onto the internal TCB pointer.
 *
 * Accepts both spellings a caller can legitimately be holding under wrappers v2:
 *
 *  - an external handle, i.e. an index into xKernelObjectPool -- what every MPU_<API>() wrapper
 *    hands out, and the only form upstream's own wrappers accept;
 *  - an internal TCB pointer, because privileged code holds those: MPU_uxPortGetSystemState() hands
 *    out the kernel's TaskStatus_t array unchanged, so TaskStatus_t::xHandle is a raw pointer there.
 *    Rejecting them would make the affinity of every task read back as 0 in such a caller's
 *    statistics.
 *
 * The internal form is only accepted after MPU_GetIndexForTaskHandle() confirms the pointer belongs
 * to a registered kernel object, so an arbitrary pointer is still rejected. That check is what makes
 * the tolerance safe; on top of it, every caller of this helper is a privileged-only wrapper, which
 * unprivileged code cannot reach in the first place.
 */
    static TaskHandle_t prvPortResolveTaskHandle( TaskHandle_t xTask ) PRIVILEGED_FUNCTION;

    static TaskHandle_t prvPortResolveTaskHandle( TaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
    {
        TaskHandle_t xInternalTaskHandle = NULL;
        int32_t lIndex;

        /* NULL names the calling task to every caller of this helper, and it resolves to itself.
         * MPU_GetIndexForTaskHandle() below asserts on it. */
        if( xTask == NULL )
        {
            return NULL;
        }

        lIndex = ( int32_t ) xTask;

        if( IS_EXTERNAL_INDEX_VALID( lIndex ) != pdFALSE )
        {
            xInternalTaskHandle = MPU_GetTaskHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );
        }
        else if( MPU_GetIndexForTaskHandle( xTask ) != -1 )
        {
            xInternalTaskHandle = xTask;
        }
        else
        {
            /* Neither a valid pool index nor a registered kernel object. */
        }

        return xInternalTaskHandle;
    }

/*-----------------------------------------------------------*/

/**
 * @brief Free a kernel object pool slot, and with it every task's right to the object that held it.
 *
 * Upstream's MPU_SetIndexFreeInKernelObjectPool() clears the slot and nothing else. The slot is handed
 * out again by the next create, and a task whose access control list still has its bit would reach
 * the new object -- whatever it is and whoever created it. So every path on which a slot that was
 * ever handed out is freed comes through here: the four delete replacements below and the timer
 * daemon's deferred free. What upstream frees on its own is only the slot of a create that failed,
 * which never held a handle anyone could have been granted.
 *
 * Revocation and free share one critical section, and every write to an access control list takes
 * one too (vPortGrantAccessToKernelObject(), the inheriting copy in vPortStoreTaskMPUSettings()), so
 * no grant can land between the two and outlive the free.
 */
    #if ( configUSE_TIMERS == 1 )

/**
 * @brief Internal timer handle -> kernel object pool index, for the timer callback.
 *
 * Every expiry of every timer reaches its application callback through the wrapper's own callback,
 * which upstream (MPU_TimerCallback()) finds the slot for by scanning the whole pool. This is an
 * open-addressing table with linear probing over the timers' internal handles instead, holding the
 * internal index plus one (0 = empty): small, fixed, and in privileged RAM. It is an index, never an
 * authority -- every hit is checked against the pool, and a miss falls back to upstream's scan -- so a
 * table that is full (more timers than slots), or that a lookup reads while another core rewrites
 * it, costs only the scan.
 *
 * Entries are made by the create replacements once the pool holds the timer, and removed in
 * prvPortReleaseIndex(), in the critical section that frees the slot -- so every entry names a live
 * slot, which the removal below relies on. The timer ID stays the application's.
 *
 * Queues, semaphores, event groups and stream buffers keep upstream's scan: their wrappers take the
 * external handle, which is the index itself, and look up an internal handle only where the kernel
 * hands one back (a mutex holder, a queue set member), which is no hot path.
 */
        #ifndef portTIMER_INDEX_HASH_BITS
            #define portTIMER_INDEX_HASH_BITS    5
        #endif
        #define portTIMER_INDEX_HASH_SIZE        ( 1UL << portTIMER_INDEX_HASH_BITS )
        #define portTIMER_INDEX_HASH_MASK        ( portTIMER_INDEX_HASH_SIZE - 1UL )

        PRIVILEGED_DATA static uint16_t usPortTimerIndexHash[ portTIMER_INDEX_HASH_SIZE ];

        static uint32_t prvPortTimerIndexHome( const void * pvInternalHandle ) PRIVILEGED_FUNCTION;

/* Fibonacci hashing of the handle; its low three bits are alignment and carry nothing. */
        static uint32_t prvPortTimerIndexHome( const void * pvInternalHandle ) /* PRIVILEGED_FUNCTION */
        {
            return ( ( ( ( uint32_t ) pvInternalHandle ) >> 3 ) * 0x9E3779B1UL ) >> ( 32U - portTIMER_INDEX_HASH_BITS );
        }

/*-----------------------------------------------------------*/

        static void prvPortTimerIndexInsert( TimerHandle_t xInternalTimerHandle,
                                             int32_t lIndex ) PRIVILEGED_FUNCTION;

        static void prvPortTimerIndexInsert( TimerHandle_t xInternalTimerHandle,
                                             int32_t lIndex ) /* PRIVILEGED_FUNCTION */
        {
            const uint32_t ulHome = prvPortTimerIndexHome( xInternalTimerHandle );
            uint32_t i;

            taskENTER_CRITICAL();
            {
                for( i = 0; i < portTIMER_INDEX_HASH_SIZE; i++ )
                {
                    const uint32_t ulSlot = ( ulHome + i ) & portTIMER_INDEX_HASH_MASK;

                    if( usPortTimerIndexHash[ ulSlot ] == 0U )
                    {
                        __atomic_store_n( &usPortTimerIndexHash[ ulSlot ], ( uint16_t ) ( lIndex + 1 ), __ATOMIC_RELAXED );
                        break;
                    }
                }
            }
            taskEXIT_CRITICAL();
        }

/*-----------------------------------------------------------*/

/* Inside the critical section that frees the slot, before the pool forgets the handle. Deletion by
 * backward shift (Knuth's algorithm R): an entry behind the hole moves into it unless its home lies
 * cyclically between the hole and itself, so no probe sequence is left broken and no tombstones are
 * needed. Every entry names a live slot, so its home can be recomputed from the pool. */
        static void prvPortTimerIndexRemove( int32_t lIndex ) PRIVILEGED_FUNCTION;

        static void prvPortTimerIndexRemove( int32_t lIndex ) /* PRIVILEGED_FUNCTION */
        {
            const uint32_t ulHome = prvPortTimerIndexHome( xKernelObjectPool[ lIndex ].xInternalObjectHandle );
            uint32_t i, ulHole = portTIMER_INDEX_HASH_SIZE, ulNext, ulNextHome;

            for( i = 0; i < portTIMER_INDEX_HASH_SIZE; i++ )
            {
                const uint32_t ulSlot = ( ulHome + i ) & portTIMER_INDEX_HASH_MASK;

                if( usPortTimerIndexHash[ ulSlot ] == 0U )
                {
                    break;
                }

                if( usPortTimerIndexHash[ ulSlot ] == ( uint16_t ) ( lIndex + 1 ) )
                {
                    ulHole = ulSlot;
                    break;
                }
            }

            if( ulHole == portTIMER_INDEX_HASH_SIZE )
            {
                return; /* Never entered: the table was full when the timer was created. */
            }

            __atomic_store_n( &usPortTimerIndexHash[ ulHole ], ( uint16_t ) 0U, __ATOMIC_RELAXED );
            ulNext = ulHole;

            for( i = 1; i < portTIMER_INDEX_HASH_SIZE; i++ )
            {
                ulNext = ( ulNext + 1UL ) & portTIMER_INDEX_HASH_MASK;

                if( usPortTimerIndexHash[ ulNext ] == 0U )
                {
                    break;
                }

                ulNextHome = prvPortTimerIndexHome( xKernelObjectPool[ usPortTimerIndexHash[ ulNext ] - 1U ].xInternalObjectHandle );

                if( ( ( ulNext - ulNextHome ) & portTIMER_INDEX_HASH_MASK ) >= ( ( ulNext - ulHole ) & portTIMER_INDEX_HASH_MASK ) )
                {
                    __atomic_store_n( &usPortTimerIndexHash[ ulHole ], usPortTimerIndexHash[ ulNext ], __ATOMIC_RELAXED );
                    __atomic_store_n( &usPortTimerIndexHash[ ulNext ], ( uint16_t ) 0U, __ATOMIC_RELAXED );
                    ulHole = ulNext;
                }
            }
        }

/*-----------------------------------------------------------*/

        static int32_t prvPortTimerIndex( TimerHandle_t xInternalTimerHandle ) PRIVILEGED_FUNCTION;

        static int32_t prvPortTimerIndex( TimerHandle_t xInternalTimerHandle ) /* PRIVILEGED_FUNCTION */
        {
            const uint32_t ulHome = prvPortTimerIndexHome( xInternalTimerHandle );
            uint32_t i;

            for( i = 0; i < portTIMER_INDEX_HASH_SIZE; i++ )
            {
                const uint16_t usEntry = __atomic_load_n( &usPortTimerIndexHash[ ( ulHome + i ) & portTIMER_INDEX_HASH_MASK ], __ATOMIC_RELAXED );

                if( usEntry == 0U )
                {
                    break;
                }

                if( MPU_GetTimerHandleAtIndex( ( int32_t ) usEntry - 1 ) == xInternalTimerHandle )
                {
                    return ( int32_t ) usEntry - 1;
                }
            }

            return MPU_GetIndexForTimerHandle( xInternalTimerHandle );
        }

    #endif /* configUSE_TIMERS */

/*-----------------------------------------------------------*/

/**
 * @brief The kernel object pool index of a task, by its internal handle; -1 if it has none.
 *
 * O(1) once xMPU_SETTINGS::ulExternalHandle holds the answer, upstream's scan of the pool until then.
 * The cached value is checked against the pool before it is used, so it never decides on its own.
 *
 * @param xStoreCache pdTRUE to fill the cache after a scan. Only for a task that cannot be deleted
 * meanwhile -- the caller itself, an idle task, or with the scheduler suspended: the store writes into
 * the task's TCB.
 */
    static int32_t prvPortTaskIndex( TaskHandle_t xInternalTaskHandle,
                                     BaseType_t xStoreCache ) PRIVILEGED_FUNCTION;

    static int32_t prvPortTaskIndex( TaskHandle_t xInternalTaskHandle,
                                     BaseType_t xStoreCache ) /* PRIVILEGED_FUNCTION */
    {
        xMPU_SETTINGS * const pxSettings = xTaskGetMPUSettings( xInternalTaskHandle );
        const int32_t lCached = ( int32_t ) __atomic_load_n( &( pxSettings->ulExternalHandle ), __ATOMIC_RELAXED );
        int32_t lIndex;

        if( ( IS_EXTERNAL_INDEX_VALID( lCached ) != pdFALSE ) &&
            ( MPU_GetTaskHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( lCached ) ) == xInternalTaskHandle ) )
        {
            lIndex = CONVERT_TO_INTERNAL_INDEX( lCached );
        }
        else
        {
            lIndex = MPU_GetIndexForTaskHandle( xInternalTaskHandle );

            if( ( lIndex != -1 ) && ( xStoreCache != pdFALSE ) )
            {
                __atomic_store_n( &( pxSettings->ulExternalHandle ), ( uint32_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex ), __ATOMIC_RELAXED );
            }
        }

        return lIndex;
    }

/*-----------------------------------------------------------*/

    static void prvPortReleaseIndex( int32_t lIndex ) PRIVILEGED_FUNCTION;

    static void prvPortReleaseIndex( int32_t lIndex ) /* PRIVILEGED_FUNCTION */
    {
        taskENTER_CRITICAL();
        {
            #if ( configUSE_TIMERS == 1 )
                if( xKernelObjectPool[ lIndex ].ulKernelObjectType == KERNEL_OBJECT_TYPE_TIMER )
                {
                    prvPortTimerIndexRemove( lIndex );
                }
            #endif

            #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )
                vPortRevokeAccessToKernelObjectFromAllTasks( lIndex );
            #endif

            MPU_SetIndexFreeInKernelObjectPool( lIndex );
        }
        taskEXIT_CRITICAL();
    }

/*-----------------------------------------------------------*/

/* See mpu_wrappers_smp.h. A thin export of the helper above, for privileged framework code that has
 * to reach an unwrapped kernel API -- xTaskGetMPUSettings() being the case that asked for it -- with
 * a handle it received from a wrapper, i.e. a pool index. */
    TaskHandle_t MPU_xPortResolveTaskHandle( TaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
    {
        return prvPortResolveTaskHandle( xTask );
    }

/*-----------------------------------------------------------*/

    static void prvPortRegisterKernelTask( TaskHandle_t xInternalTaskHandle ) PRIVILEGED_FUNCTION;

/* The test for an existing slot, the reservation and the store happen with the scheduler suspended,
 * so that two callers registering the same task cannot both find it missing and give it two slots.
 * Suspension rather than a critical section, because MPU_GetFreeIndexInKernelObjectPool() suspends the
 * scheduler itself -- which nests -- and on SMP the suspension holds the task lock, so it excludes
 * every other reservation and every free as well. */
    static void prvPortRegisterKernelTask( TaskHandle_t xInternalTaskHandle ) /* PRIVILEGED_FUNCTION */
    {
        int32_t lIndex;

        if( xInternalTaskHandle == NULL )
        {
            return;
        }

        vTaskSuspendAll();
        {
            if( MPU_GetIndexForTaskHandle( xInternalTaskHandle ) == -1 )
            {
                lIndex = MPU_GetFreeIndexInKernelObjectPool();

                if( lIndex != -1 )
                {
                    MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );
                }
            }
        }
        ( void ) xTaskResumeAll();
    }

/*-----------------------------------------------------------*/

/* See mpu_wrappers_smp.h for what this is for and when it has to run. */
    void MPU_vPortRegisterKernelTasks( void ) /* PRIVILEGED_FUNCTION */
    {
        #if ( INCLUDE_xTaskGetIdleTaskHandle == 1 )
            BaseType_t xCoreID;

            for( xCoreID = 0; xCoreID < ( BaseType_t ) configNUMBER_OF_CORES; xCoreID++ )
            {
                prvPortRegisterKernelTask( xTaskGetIdleTaskHandleForCore( xCoreID ) );
            }
        #endif /* INCLUDE_xTaskGetIdleTaskHandle */

        #if ( configUSE_TIMERS == 1 )
            prvPortRegisterKernelTask( xTimerGetTimerDaemonTaskHandle() );
        #endif /* configUSE_TIMERS */
    }

/*-----------------------------------------------------------*/

/* See mpu_wrappers_smp.h. The second half of MPU_xTaskCreateRestricted(), after its create call. */
    TaskHandle_t MPU_xPortRegisterCreatedTask( TaskHandle_t xInternalTaskHandle ) /* PRIVILEGED_FUNCTION */
    {
        TaskHandle_t xExternalTaskHandle = NULL;
        int32_t lIndex;

        if( xInternalTaskHandle != NULL )
        {
            lIndex = MPU_GetFreeIndexInKernelObjectPool();

            if( lIndex != -1 )
            {
                MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );

                #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )
                {
                    /* By default, an unprivileged task has access to itself. */
                    if( ( xTaskGetMPUSettings( xInternalTaskHandle )->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) == 0UL )
                    {
                        vPortGrantAccessToKernelObject( xInternalTaskHandle, lIndex );
                    }
                }
                #endif

                xExternalTaskHandle = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
            }
        }

        return xExternalTaskHandle;
    }

/*-----------------------------------------------------------*/

/*-----------------------------------------------------------*/

/* Handle-tolerant replacements for three wrappers the framework feeds internal handles. */

    #if ( INCLUDE_uxTaskGetStackHighWaterMark == 1 )

        UBaseType_t MPU_uxTaskGetStackHighWaterMarkImpl( TaskHandle_t xTask ) PRIVILEGED_FUNCTION;

        UBaseType_t MPU_uxTaskGetStackHighWaterMarkImpl( TaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = prvPortResolveTaskHandle( xTask );
            UBaseType_t uxReturn = 0;

            if( ( xTask == NULL ) || ( xInternalTaskHandle != NULL ) )
            {
                uxReturn = uxTaskGetStackHighWaterMark( xInternalTaskHandle );
            }

            return uxReturn;
        }

    #endif /* INCLUDE_uxTaskGetStackHighWaterMark */
/*-----------------------------------------------------------*/

    #if ( INCLUDE_uxTaskGetStackHighWaterMark2 == 1 )

        configSTACK_DEPTH_TYPE MPU_uxTaskGetStackHighWaterMark2Impl( TaskHandle_t xTask ) PRIVILEGED_FUNCTION;

        configSTACK_DEPTH_TYPE MPU_uxTaskGetStackHighWaterMark2Impl( TaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = prvPortResolveTaskHandle( xTask );
            configSTACK_DEPTH_TYPE uxReturn = 0;

            if( ( xTask == NULL ) || ( xInternalTaskHandle != NULL ) )
            {
                uxReturn = uxTaskGetStackHighWaterMark2( xInternalTaskHandle );
            }

            return uxReturn;
        }

    #endif /* INCLUDE_uxTaskGetStackHighWaterMark2 */
/*-----------------------------------------------------------*/

    char * MPU_pcTaskGetName( TaskHandle_t xTaskToQuery ) PRIVILEGED_FUNCTION;

    char * MPU_pcTaskGetName( TaskHandle_t xTaskToQuery ) /* PRIVILEGED_FUNCTION */
    {
        TaskHandle_t xInternalTaskHandle = prvPortResolveTaskHandle( xTaskToQuery );
        char * pcReturn = NULL;

        if( ( xTaskToQuery == NULL ) || ( xInternalTaskHandle != NULL ) )
        {
            pcReturn = pcTaskGetName( xInternalTaskHandle );
        }

        return pcReturn;
    }

/*-----------------------------------------------------------*/

/* The four privileged creation wrappers below -- MPU_xTaskCreate(), MPU_xTaskCreateStatic() and
 * their AffinitySet forms -- create with the scheduler suspended and store the pool slot before
 * resuming it. Otherwise a task the scheduler starts at once (a higher priority one on the creator's
 * core, or one the other core picks up) runs before its slot exists, and xTaskGetCurrentTaskHandle()
 * returns NULL to it. The suspension nests with the one MPU_GetFreeIndexInKernelObjectPool() takes,
 * and the yield the create asks for happens in xTaskResumeAll(). */

    #if ( configSUPPORT_DYNAMIC_ALLOCATION == 1 )

        BaseType_t MPU_xTaskCreate( TaskFunction_t pvTaskCode,
                                    const char * const pcName,
                                    const configSTACK_DEPTH_TYPE uxStackDepth,
                                    void * pvParameters,
                                    UBaseType_t uxPriority,
                                    TaskHandle_t * pxCreatedTask ) PRIVILEGED_FUNCTION;

        BaseType_t MPU_xTaskCreate( TaskFunction_t pvTaskCode,
                                    const char * const pcName,
                                    const configSTACK_DEPTH_TYPE uxStackDepth,
                                    void * pvParameters,
                                    UBaseType_t uxPriority,
                                    TaskHandle_t * pxCreatedTask ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xReturn;

            #if ( portFORCE_TASK_PRIVILEGE == 1 )
                uxPriority |= portPRIVILEGE_BIT;
            #endif

            vTaskSuspendAll();
            {
                xReturn = MPU_xTaskCreateUnforced_( pvTaskCode, pcName, uxStackDepth, pvParameters, uxPriority, pxCreatedTask );
            }
            ( void ) xTaskResumeAll();

            return xReturn;
        }

    #endif /* configSUPPORT_DYNAMIC_ALLOCATION */
/*-----------------------------------------------------------*/

    #if ( configSUPPORT_STATIC_ALLOCATION == 1 )

        TaskHandle_t MPU_xTaskCreateStatic( TaskFunction_t pxTaskCode,
                                            const char * const pcName,
                                            const configSTACK_DEPTH_TYPE uxStackDepth,
                                            void * const pvParameters,
                                            UBaseType_t uxPriority,
                                            StackType_t * const puxStackBuffer,
                                            StaticTask_t * const pxTaskBuffer ) PRIVILEGED_FUNCTION;

        TaskHandle_t MPU_xTaskCreateStatic( TaskFunction_t pxTaskCode,
                                            const char * const pcName,
                                            const configSTACK_DEPTH_TYPE uxStackDepth,
                                            void * const pvParameters,
                                            UBaseType_t uxPriority,
                                            StackType_t * const puxStackBuffer,
                                            StaticTask_t * const pxTaskBuffer ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xReturn;

            #if ( portFORCE_TASK_PRIVILEGE == 1 )
                uxPriority |= portPRIVILEGE_BIT;
            #endif

            vTaskSuspendAll();
            {
                xReturn = MPU_xTaskCreateStaticUnforced_( pxTaskCode, pcName, uxStackDepth, pvParameters, uxPriority,
                                                          puxStackBuffer, pxTaskBuffer );
            }
            ( void ) xTaskResumeAll();

            return xReturn;
        }

    #endif /* configSUPPORT_STATIC_ALLOCATION */
/*-----------------------------------------------------------*/

    #if ( ( configSUPPORT_DYNAMIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )

        BaseType_t MPU_xTaskCreateAffinitySet( TaskFunction_t pxTaskCode,
                                               const char * const pcName,
                                               const configSTACK_DEPTH_TYPE uxStackDepth,
                                               void * const pvParameters,
                                               UBaseType_t uxPriority,
                                               UBaseType_t uxCoreAffinityMask,
                                               TaskHandle_t * const pxCreatedTask ) PRIVILEGED_FUNCTION;

/* Model: MPU_xTaskCreate() in mpu_wrappers_v2.c, plus the affinity mask. */
        BaseType_t MPU_xTaskCreateAffinitySet( TaskFunction_t pxTaskCode,
                                               const char * const pcName,
                                               const configSTACK_DEPTH_TYPE uxStackDepth,
                                               void * const pvParameters,
                                               UBaseType_t uxPriority,
                                               UBaseType_t uxCoreAffinityMask,
                                               TaskHandle_t * const pxCreatedTask ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xReturn = pdFAIL;
            int32_t lIndex;
            TaskHandle_t xInternalTaskHandle = NULL;

            #if ( portFORCE_TASK_PRIVILEGE == 1 )
                uxPriority |= portPRIVILEGE_BIT;
            #endif

            vTaskSuspendAll();

            lIndex = MPU_GetFreeIndexInKernelObjectPool();

            if( lIndex != -1 )
            {
                /* As for xTaskCreate(), this entry point can only create privileged tasks in the
                 * MPU port -- an unprivileged task needs xTaskCreateRestrictedAffinitySet(). */
                if( ( uxPriority & portPRIVILEGE_BIT ) != 0 )
                {
                    xReturn = xTaskCreateAffinitySet( pxTaskCode, pcName, uxStackDepth, pvParameters,
                                                      uxPriority, uxCoreAffinityMask, &( xInternalTaskHandle ) );

                    if( ( xReturn == pdPASS ) && ( xInternalTaskHandle != NULL ) )
                    {
                        MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );

                        if( pxCreatedTask != NULL )
                        {
                            *pxCreatedTask = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                        }
                    }
                    else
                    {
                        MPU_SetIndexFreeInKernelObjectPool( lIndex );
                    }
                }
                else
                {
                    /* Deliberate deviation from upstream MPU_xTaskCreate(), which returns here
                     * without releasing the index it just reserved and so leaks one pool slot per
                     * rejected call. */
                    MPU_SetIndexFreeInKernelObjectPool( lIndex );
                }
            }

            ( void ) xTaskResumeAll();

            return xReturn;
        }

    #endif /* ( configSUPPORT_DYNAMIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) */
/*-----------------------------------------------------------*/

    #if ( ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )

        TaskHandle_t MPU_xTaskCreateStaticAffinitySet( TaskFunction_t pxTaskCode,
                                                       const char * const pcName,
                                                       const configSTACK_DEPTH_TYPE uxStackDepth,
                                                       void * const pvParameters,
                                                       UBaseType_t uxPriority,
                                                       StackType_t * const puxStackBuffer,
                                                       StaticTask_t * const pxTaskBuffer,
                                                       UBaseType_t uxCoreAffinityMask ) PRIVILEGED_FUNCTION;

/* Model: MPU_xTaskCreateStatic() in mpu_wrappers_v2.c, plus the affinity mask. */
        TaskHandle_t MPU_xTaskCreateStaticAffinitySet( TaskFunction_t pxTaskCode,
                                                       const char * const pcName,
                                                       const configSTACK_DEPTH_TYPE uxStackDepth,
                                                       void * const pvParameters,
                                                       UBaseType_t uxPriority,
                                                       StackType_t * const puxStackBuffer,
                                                       StaticTask_t * const pxTaskBuffer,
                                                       UBaseType_t uxCoreAffinityMask ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xExternalTaskHandle = NULL;
            TaskHandle_t xInternalTaskHandle = NULL;
            int32_t lIndex;

            #if ( portFORCE_TASK_PRIVILEGE == 1 )
                uxPriority |= portPRIVILEGE_BIT;
            #endif

            vTaskSuspendAll();

            lIndex = MPU_GetFreeIndexInKernelObjectPool();

            if( lIndex != -1 )
            {
                xInternalTaskHandle = xTaskCreateStaticAffinitySet( pxTaskCode, pcName, uxStackDepth, pvParameters,
                                                                    uxPriority, puxStackBuffer, pxTaskBuffer,
                                                                    uxCoreAffinityMask );

                if( xInternalTaskHandle != NULL )
                {
                    MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );

                    #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )
                    {
                        /* By default, an unprivileged task has access to itself. */
                        if( ( uxPriority & portPRIVILEGE_BIT ) == 0 )
                        {
                            vPortGrantAccessToKernelObject( xInternalTaskHandle, lIndex );
                        }
                    }
                    #endif

                    xExternalTaskHandle = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                }
                else
                {
                    MPU_SetIndexFreeInKernelObjectPool( lIndex );
                }
            }

            ( void ) xTaskResumeAll();

            return xExternalTaskHandle;
        }

    #endif /* ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) */
/*-----------------------------------------------------------*/

/* xTaskCreateRestricted[Static]() is the only kernel entry point that takes a MemoryRegion_t table, 
 * and the AffinitySet spellings are the only ones that also pin the task to a core. 
 * Upstream wraps the two plain forms (mpu_wrappers_v2.c:1771 and :1817) but not these, for the same
 * reason it misses the four above: the SMP task API arrived in V11.3.0 and the wrapper layer was not 
 * extended with it.
 *
 * Unlike MPU_xTaskCreate() and its siblings, these deliberately do NOT apply
 * portFORCE_TASK_PRIVILEGE. Creating an unprivileged task is exactly their purpose, so
 * pxTaskDefinition->uxPriority is taken as delivered -- see the portFORCE_TASK_PRIVILEGE block
 * above, which makes the same exception for the two plain restricted forms.
 *
 * Note the parameter order: task.h puts uxCoreAffinityMask BETWEEN the definition and the out
 * parameter here, whereas xTaskCreateAffinitySet() appends it before pxCreatedTask. That is
 * upstream's inconsistency, mirrored rather than corrected so the rename in portmacro.h stays a
 * plain one. */

    #if ( ( configSUPPORT_DYNAMIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )

        BaseType_t MPU_xTaskCreateRestrictedAffinitySet( const TaskParameters_t * const pxTaskDefinition,
                                                         UBaseType_t uxCoreAffinityMask,
                                                         TaskHandle_t * pxCreatedTask ) PRIVILEGED_FUNCTION;

/* Model: MPU_xTaskCreateRestricted() in mpu_wrappers_v2.c, plus the affinity mask. */
        BaseType_t MPU_xTaskCreateRestrictedAffinitySet( const TaskParameters_t * const pxTaskDefinition,
                                                         UBaseType_t uxCoreAffinityMask,
                                                         TaskHandle_t * pxCreatedTask ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xReturn = pdFAIL;
            int32_t lIndex;
            TaskHandle_t xInternalTaskHandle = NULL;

            lIndex = MPU_GetFreeIndexInKernelObjectPool();

            if( lIndex != -1 )
            {
                xReturn = xTaskCreateRestrictedAffinitySet( pxTaskDefinition, uxCoreAffinityMask,
                                                            &( xInternalTaskHandle ) );

                if( ( xReturn == pdPASS ) && ( xInternalTaskHandle != NULL ) )
                {
                    MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );

                    #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )
                    {
                        /* By default, an unprivileged task has access to itself. */
                        if( ( pxTaskDefinition->uxPriority & portPRIVILEGE_BIT ) == 0 )
                        {
                            vPortGrantAccessToKernelObject( xInternalTaskHandle, lIndex );
                        }
                    }
                    #endif

                    if( pxCreatedTask != NULL )
                    {
                        *pxCreatedTask = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                    }
                }
                else
                {
                    MPU_SetIndexFreeInKernelObjectPool( lIndex );
                }
            }

            return xReturn;
        }

    #endif /* ( configSUPPORT_DYNAMIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) */
/*-----------------------------------------------------------*/

    #if ( ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )

        BaseType_t MPU_xTaskCreateRestrictedStaticAffinitySet( const TaskParameters_t * const pxTaskDefinition,
                                                               UBaseType_t uxCoreAffinityMask,
                                                               TaskHandle_t * pxCreatedTask ) PRIVILEGED_FUNCTION;

/* Model: MPU_xTaskCreateRestrictedStatic() in mpu_wrappers_v2.c, plus the affinity mask. */
        BaseType_t MPU_xTaskCreateRestrictedStaticAffinitySet( const TaskParameters_t * const pxTaskDefinition,
                                                               UBaseType_t uxCoreAffinityMask,
                                                               TaskHandle_t * pxCreatedTask ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xReturn = pdFAIL;
            int32_t lIndex;
            TaskHandle_t xInternalTaskHandle = NULL;

            lIndex = MPU_GetFreeIndexInKernelObjectPool();

            if( lIndex != -1 )
            {
                xReturn = xTaskCreateRestrictedStaticAffinitySet( pxTaskDefinition, uxCoreAffinityMask,
                                                                  &( xInternalTaskHandle ) );

                if( ( xReturn == pdPASS ) && ( xInternalTaskHandle != NULL ) )
                {
                    MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );

                    #if ( configENABLE_ACCESS_CONTROL_LIST == 1 )
                    {
                        /* By default, an unprivileged task has access to itself. */
                        if( ( pxTaskDefinition->uxPriority & portPRIVILEGE_BIT ) == 0 )
                        {
                            vPortGrantAccessToKernelObject( xInternalTaskHandle, lIndex );
                        }
                    }
                    #endif

                    if( pxCreatedTask != NULL )
                    {
                        *pxCreatedTask = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                    }
                }
                else
                {
                    MPU_SetIndexFreeInKernelObjectPool( lIndex );
                }
            }

            return xReturn;
        }

    #endif /* ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) */
/*-----------------------------------------------------------*/

    #if ( ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) )

        void MPU_vTaskCoreAffinitySet( const TaskHandle_t xTask,
                                       UBaseType_t uxCoreAffinityMask ) PRIVILEGED_FUNCTION;

/* Model: MPU_vTaskPrioritySet() in mpu_wrappers_v2.c. A NULL handle means "the calling task" and is
 * passed straight through, exactly as upstream does. */
        void MPU_vTaskCoreAffinitySet( const TaskHandle_t xTask,
                                       UBaseType_t uxCoreAffinityMask ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = NULL;

            if( xTask == NULL )
            {
                vTaskCoreAffinitySet( xTask, uxCoreAffinityMask );
            }
            else
            {
                xInternalTaskHandle = prvPortResolveTaskHandle( xTask );

                if( xInternalTaskHandle != NULL )
                {
                    vTaskCoreAffinitySet( xInternalTaskHandle, uxCoreAffinityMask );
                }
            }
        }

/*-----------------------------------------------------------*/

        UBaseType_t MPU_vTaskCoreAffinityGet( ConstTaskHandle_t xTask ) PRIVILEGED_FUNCTION;

/* Named vTaskCoreAffinityGet() upstream despite returning a value; the wrapper keeps the name so
 * the mpu_wrappers.h-style redirection in portmacro.h stays a plain rename. */
        UBaseType_t MPU_vTaskCoreAffinityGet( ConstTaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = NULL;
            UBaseType_t uxReturn = 0;

            if( xTask == NULL )
            {
                uxReturn = vTaskCoreAffinityGet( xTask );
            }
            else
            {
                xInternalTaskHandle = prvPortResolveTaskHandle( ( TaskHandle_t ) xTask );

                if( xInternalTaskHandle != NULL )
                {
                    uxReturn = vTaskCoreAffinityGet( xInternalTaskHandle );
                }
            }

            return uxReturn;
        }

    #endif /* ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) */
/*-----------------------------------------------------------*/

/* Deferred-free replacement for upstream's MPU_xTimerDelete() (new in V11.3.1).
 *
 * Upstream frees the pool slot as soon as tmrCOMMAND_DELETE is queued. The timer daemon, however,
 * processes expired timers before it drains its queue (prvTimerTask(): prvProcessTimerOrBlockTask()
 * ahead of prvProcessReceivedCommands()), and on SMP it may be doing so on the other core at that
 * very moment. A timer that expires in between reaches MPU_TimerCallback(), which looks its internal
 * handle up in xKernelObjectPool, no longer finds it and fails configASSERT( lIndex != -1 ) -- or,
 * without assertions, calls through xKernelObjectPool[ -1 ]. Before V11.3.1 the slot was never freed,
 * which leaked it but had no window. The pico-sdk's async_context_freertos_deinit() is the exposed
 * caller: it deletes a timer that is usually armed, without stopping it first.
 *
 * The replacement queues the delete exactly as upstream does and then a pended function call that
 * frees the slot. The daemon's queue is FIFO, so the free runs after the delete, in the daemon's own
 * context, and nothing can expire in between any more. If that second command does not fit into the
 * queue within xTicksToWait, the slot is freed right away as upstream does: a slot left occupied
 * would keep the deleted timer's handle and callback, and a new timer allocated at the same address
 * would then be dispatched to the stale callback -- a worse failure than the narrow window. */
    #if ( ( configUSE_TIMERS == 1 ) && ( INCLUDE_xTimerPendFunctionCall == 1 ) )

        static void prvPortFreeTimerIndex( void * pvUnused,
                                           uint32_t ulInternalIndex ) PRIVILEGED_FUNCTION;

        static void prvPortFreeTimerIndex( void * pvUnused,
                                           uint32_t ulInternalIndex ) /* PRIVILEGED_FUNCTION */
        {
            ( void ) pvUnused;

            prvPortReleaseIndex( ( int32_t ) ulInternalIndex );
        }

/*-----------------------------------------------------------*/

        BaseType_t MPU_xTimerDelete( TimerHandle_t xTimer,
                                     TickType_t xTicksToWait ) PRIVILEGED_FUNCTION;

        BaseType_t MPU_xTimerDelete( TimerHandle_t xTimer,
                                     TickType_t xTicksToWait ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xReturn = pdFALSE;
            TimerHandle_t xInternalTimerHandle = NULL;
            int32_t lIndex;

            lIndex = ( int32_t ) xTimer;

            if( IS_EXTERNAL_INDEX_VALID( lIndex ) != pdFALSE )
            {
                xInternalTimerHandle = MPU_GetTimerHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );

                if( xInternalTimerHandle != NULL )
                {
                    xReturn = xTimerGenericCommandFromTask( xInternalTimerHandle,
                                                            tmrCOMMAND_DELETE,
                                                            0U,   /* xOptionalValue */
                                                            NULL, /* pxHigherPriorityTaskWoken */
                                                            xTicksToWait );

                    if( xReturn != pdFALSE )
                    {
                        if( xTimerPendFunctionCall( prvPortFreeTimerIndex, NULL,
                                                    ( uint32_t ) CONVERT_TO_INTERNAL_INDEX( lIndex ),
                                                    xTicksToWait ) == pdFALSE )
                        {
                            prvPortReleaseIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );
                        }
                    }
                }
            }

            return xReturn;
        }

    #endif /* ( configUSE_TIMERS == 1 ) && ( INCLUDE_xTimerPendFunctionCall == 1 ) */
/*-----------------------------------------------------------*/

/* Delete replacements. Each releases its slot through prvPortReleaseIndex() instead of
 * MPU_SetIndexFreeInKernelObjectPool(); the queue, event group and stream buffer ones are otherwise
 * their upstream models. */

    void MPU_vQueueDelete( QueueHandle_t xQueue ) PRIVILEGED_FUNCTION;

/* Model: MPU_vQueueDelete() in mpu_wrappers_v2.c. Semaphores and mutexes are queues and come here
 * too. */
    void MPU_vQueueDelete( QueueHandle_t xQueue ) /* PRIVILEGED_FUNCTION */
    {
        QueueHandle_t xInternalQueueHandle = NULL;
        int32_t lIndex;

        lIndex = ( int32_t ) xQueue;

        if( IS_EXTERNAL_INDEX_VALID( lIndex ) != pdFALSE )
        {
            xInternalQueueHandle = MPU_GetQueueHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );

            if( xInternalQueueHandle != NULL )
            {
                vQueueDelete( xInternalQueueHandle );
                prvPortReleaseIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );
            }
        }
    }

/*-----------------------------------------------------------*/

    #if ( configUSE_EVENT_GROUPS == 1 )

        void MPU_vEventGroupDelete( EventGroupHandle_t xEventGroup ) PRIVILEGED_FUNCTION;

/* Model: MPU_vEventGroupDelete() in mpu_wrappers_v2.c. */
        void MPU_vEventGroupDelete( EventGroupHandle_t xEventGroup ) /* PRIVILEGED_FUNCTION */
        {
            EventGroupHandle_t xInternalEventGroupHandle = NULL;
            int32_t lIndex;

            lIndex = ( int32_t ) xEventGroup;

            if( IS_EXTERNAL_INDEX_VALID( lIndex ) != pdFALSE )
            {
                xInternalEventGroupHandle = MPU_GetEventGroupHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );

                if( xInternalEventGroupHandle != NULL )
                {
                    vEventGroupDelete( xInternalEventGroupHandle );
                    prvPortReleaseIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );
                }
            }
        }

    #endif /* configUSE_EVENT_GROUPS */
/*-----------------------------------------------------------*/

    #if ( configUSE_STREAM_BUFFERS == 1 )

        void MPU_vStreamBufferDelete( StreamBufferHandle_t xStreamBuffer ) PRIVILEGED_FUNCTION;

/* Model: MPU_vStreamBufferDelete() in mpu_wrappers_v2.c, with one deliberate deviation: the slot is
 * released only if it holds a stream buffer. Upstream releases it whatever it holds, so a queue's or a
 * task's index passed in here would free that object's slot while the object lives on. */
        void MPU_vStreamBufferDelete( StreamBufferHandle_t xStreamBuffer ) /* PRIVILEGED_FUNCTION */
        {
            StreamBufferHandle_t xInternalStreamBufferHandle = NULL;
            int32_t lIndex;

            lIndex = ( int32_t ) xStreamBuffer;

            if( IS_EXTERNAL_INDEX_VALID( lIndex ) != pdFALSE )
            {
                xInternalStreamBufferHandle = MPU_GetStreamBufferHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );

                if( xInternalStreamBufferHandle != NULL )
                {
                    vStreamBufferDelete( xInternalStreamBufferHandle );
                    prvPortReleaseIndex( CONVERT_TO_INTERNAL_INDEX( lIndex ) );
                }
            }
        }

    #endif /* configUSE_STREAM_BUFFERS */
/*-----------------------------------------------------------*/

    #if ( INCLUDE_vTaskDelete == 1 )

/* Outcomes of prvPortTaskTryClaim(). GONE: no task at the index any more, a later task in its slot,
 * or the task already claimed -- in each case the task asked for is on its way out or deleted. */
        #define portTASK_CLAIM_TAKEN      ( 0 )
        #define portTASK_CLAIM_BUSY       ( 1 )
        #define portTASK_CLAIM_REFUSED    ( 2 )
        #define portTASK_CLAIM_GONE       ( 3 )

/**
 * @brief Take the right to delete a task, atomically with every check that decides it.
 *
 * Upstream's MPU_vTaskDelete() resolves the handle, frees the slot and deletes the task as three
 * separate steps. Two callers that meet -- a parent deleting its child while the child deletes
 * itself on the other core, a shutdown hard kill against a task's own epilogue -- can then both
 * delete the same task, which unbalances the kernel's termination list, or one of them can free a
 * slot that has meanwhile been handed to a new task. Here the slot is resolved, the task checked and
 * the claim made in one critical section, and exactly one caller wins: the claim marks the task
 * CLAIMED (xMPU_SETTINGS::ulDeletePending) and releases its slot, so a second caller finds either no
 * task at the index or a claimed one.
 *
 * @param xTask External handle (kernel object pool index), as upstream's MPU_vTaskDelete() takes it.
 * A privileged task is refused when the calling task is unprivileged, whatever the other checks say.
 * An unprivileged task can be the creator of a privileged one -- privileged code on the far side of
 * one of its application system calls created it on its behalf -- and the parent check alone would
 * let it end privileged work halfway. Read from the task flags, so it does not depend on which
 * caller passes which serial.
 *
 * @param ulParentSerial Non-zero: the task must have been created by the task with this serial.
 * @param pulSerial In: non-zero means the task must have this serial -- a slot handed to a new task
 *        since the caller looked fails it. Out: the task's serial.
 * @param xWaitForAppSystemCall pdTRUE: do not claim a task that is inside an application system call
 *        or a vPortTaskEnterNoDeleteSection() bracket; mark it PENDING instead, kick it
 *        (vPortTaskDeleteKick()) and report BUSY. The mark parks it when that call ends
 *        (ulSystemCallExit()) or the next one begins (vSystemCallEnter()), or deletes it where its
 *        outermost bracket ends (vPortTaskLeaveNoDeleteSection()). The caller may wait and ask again.
 *        A task never waits for itself.
 * @param pxInternalTaskHandle Out, on TAKEN: the TCB to hand to vTaskDelete().
 */
        static BaseType_t prvPortTaskTryClaim( TaskHandle_t xTask,
                                               uint32_t ulParentSerial,
                                               uint32_t * pulSerial,
                                               BaseType_t xWaitForAppSystemCall,
                                               TaskHandle_t * pxInternalTaskHandle ) PRIVILEGED_FUNCTION;

        static BaseType_t prvPortTaskTryClaim( TaskHandle_t xTask,
                                               uint32_t ulParentSerial,
                                               uint32_t * pulSerial,
                                               BaseType_t xWaitForAppSystemCall,
                                               TaskHandle_t * pxInternalTaskHandle ) /* PRIVILEGED_FUNCTION */
        {
            BaseType_t xResult = portTASK_CLAIM_REFUSED;
            TaskHandle_t xInternalTaskHandle;
            xMPU_SETTINGS * pxSettings;
            int32_t lIndex;

            lIndex = ( int32_t ) xTask;

            if( IS_EXTERNAL_INDEX_VALID( lIndex ) != pdFALSE )
            {
                lIndex = CONVERT_TO_INTERNAL_INDEX( lIndex );

                taskENTER_CRITICAL();
                {
                    xInternalTaskHandle = MPU_GetTaskHandleAtIndex( lIndex );

                    if( xInternalTaskHandle == NULL )
                    {
                        xResult = portTASK_CLAIM_GONE;
                    }
                    else
                    {
                        pxSettings = xTaskGetMPUSettings( xInternalTaskHandle );

                        if( ( pxSettings->ulDeletePending == portTASK_DELETE_CLAIMED ) ||
                            ( ( *pulSerial != 0UL ) && ( pxSettings->ulTaskSerial != *pulSerial ) ) )
                        {
                            xResult = portTASK_CLAIM_GONE;
                        }
                        else if( ( ( ( pxSettings->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) == 0UL ) ||
                                   ( ( xTaskGetMPUSettings( NULL )->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) != 0UL ) ) &&
                                 ( ( ulParentSerial == 0UL ) || ( pxSettings->ulParentSerial == ulParentSerial ) ) )
                        {
                            *pulSerial = pxSettings->ulTaskSerial;

                            /* Published before the flag is read, against vSystemCallEnter(), which
                             * publishes the flag before it reads this -- see there. */
                            pxSettings->ulDeletePending = portTASK_DELETE_PENDING;
                            __atomic_thread_fence( __ATOMIC_SEQ_CST );

                            if( ( xWaitForAppSystemCall != pdFALSE ) &&
                                ( xInternalTaskHandle != xTaskGetCurrentTaskHandle() ) &&
                                ( ( ( pxSettings->ulTaskFlags & portTASK_IN_APP_SYSTEM_CALL_FLAG ) != 0UL ) ||
                                  ( __atomic_load_n( &( pxSettings->ulNoDeleteDepth ), __ATOMIC_RELAXED ) != 0UL ) ) )
                            {
                                xResult = portTASK_CLAIM_BUSY;

                                /* A call that sleeps in an address wait or a pico_sync wait would
                                 * hold the deleter for its whole timeout; woken, it re-checks, and
                                 * the waits that look at the mark give up and leave the call. */
                                vPortTaskDeleteKick( xInternalTaskHandle );
                            }
                            else
                            {
                                pxSettings->ulDeletePending = portTASK_DELETE_CLAIMED;
                                prvPortReleaseIndex( lIndex );
                                *pxInternalTaskHandle = xInternalTaskHandle;
                                xResult = portTASK_CLAIM_TAKEN;
                            }
                        }
                    }
                }
                taskEXIT_CRITICAL();
            }

            return xResult;
        }

/*-----------------------------------------------------------*/

/* The NULL form of MPU_vTaskDelete(). The calling task claims itself like any other caller would --
 * it may lose, to a deleter that claimed it first. Then that deleter is about to delete it, and
 * deleting it here as well is exactly the double delete the claim exists to prevent, so the task
 * waits for it instead. A task outside the kernel object pool (a kernel task nobody registered)
 * claims itself without a slot to release. */
        static void prvPortTaskDeleteSelf( void ) PRIVILEGED_FUNCTION;

        static void prvPortTaskDeleteSelf( void ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = xTaskGetCurrentTaskHandle();
            xMPU_SETTINGS * pxSettings = xTaskGetMPUSettings( xInternalTaskHandle );
            BaseType_t xClaimed = pdFALSE;
            int32_t lIndex;

            taskENTER_CRITICAL();
            {
                if( pxSettings->ulDeletePending != portTASK_DELETE_CLAIMED )
                {
                    pxSettings->ulDeletePending = portTASK_DELETE_CLAIMED;
                    lIndex = MPU_GetIndexForTaskHandle( xInternalTaskHandle );

                    if( lIndex != -1 )
                    {
                        prvPortReleaseIndex( lIndex );
                    }

                    xClaimed = pdTRUE;
                }
            }
            taskEXIT_CRITICAL();

            if( xClaimed == pdFALSE )
            {
                for( ; ; )
                {
                    #if ( INCLUDE_vTaskSuspend == 1 )
                        vTaskSuspend( NULL );
                    #else
                        vTaskDelay( portMAX_DELAY );
                    #endif
                }
            }

            vTaskDelete( xInternalTaskHandle );
        }

/*-----------------------------------------------------------*/

        void MPU_vTaskDelete( TaskHandle_t pxTaskToDelete ) PRIVILEGED_FUNCTION;

/* Model: MPU_vTaskDelete() in mpu_wrappers_v2.c -- same handles accepted, same silence on a handle
 * that names no task -- with the claim of prvPortTaskTryClaim() between lookup and delete. It does
 * not wait for an application system call to end; MPU_xPortTaskDeleteSettled() is the form that
 * does. */
        void MPU_vTaskDelete( TaskHandle_t pxTaskToDelete ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = NULL;
            uint32_t ulSerial = 0UL;

            if( pxTaskToDelete == NULL )
            {
                prvPortTaskDeleteSelf();
            }
            else if( prvPortTaskTryClaim( pxTaskToDelete, 0UL, &ulSerial, pdFALSE, &xInternalTaskHandle ) == portTASK_CLAIM_TAKEN )
            {
                vTaskDelete( xInternalTaskHandle );
            }
        }

/*-----------------------------------------------------------*/

/* End the blocked state of a task the claim reported BUSY, if it waits where an abort is handled
 * (portTASK_WAIT_ABORTABLE_FLAG). xTaskAbortDelay() suspends the scheduler, which SMP does not allow
 * inside a critical section, so it cannot run in the claim; the task is looked up again here instead,
 * with the scheduler suspended. That holds the task lock, which every claim and the critical section
 * of every delete take as well: a task found unclaimed under it stays alive until the abort is done.
 * xTask has passed the claim's index check. */
        static void prvPortTaskAbortWait( TaskHandle_t xTask,
                                          uint32_t ulSerial ) PRIVILEGED_FUNCTION;

        static void prvPortTaskAbortWait( TaskHandle_t xTask,
                                          uint32_t ulSerial ) /* PRIVILEGED_FUNCTION */
        {
            #if ( INCLUDE_xTaskAbortDelay == 1 )
            TaskHandle_t xInternalTaskHandle;
            const xMPU_SETTINGS * pxSettings;

            vTaskSuspendAll();
            {
                xInternalTaskHandle = MPU_GetTaskHandleAtIndex( CONVERT_TO_INTERNAL_INDEX( ( int32_t ) xTask ) );

                if( xInternalTaskHandle != NULL )
                {
                    pxSettings = xTaskGetMPUSettings( xInternalTaskHandle );

                    if( ( pxSettings->ulTaskSerial == ulSerial ) &&
                        ( pxSettings->ulDeletePending == portTASK_DELETE_PENDING ) &&
                        ( ( pxSettings->ulTaskFlags & portTASK_WAIT_ABORTABLE_FLAG ) != 0UL ) )
                    {
                        ( void ) xTaskAbortDelay( xInternalTaskHandle );
                    }
                }
            }
            ( void ) xTaskResumeAll();
            #else /* INCLUDE_xTaskAbortDelay */
            /* Without xTaskAbortDelay() an abortable wait ends only when it would have anyway. */
            ( void ) xTask;
            ( void ) ulSerial;
            #endif /* INCLUDE_xTaskAbortDelay */
        }

/*-----------------------------------------------------------*/

/* See mpu_wrappers_smp.h. Every round kicks the task again -- in the claim, and here through
 * prvPortTaskAbortWait() -- because a kick that lands before the task has blocked is lost. */
        BaseType_t MPU_xPortTaskDeleteSettled( TaskHandle_t xTask,
                                               uint32_t ulSerial,
                                               uint32_t ulParentSerial,
                                               TickType_t xSettleTicks ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = NULL;
            BaseType_t xWasBusy = pdFALSE;
            BaseType_t xResult;

            xResult = prvPortTaskTryClaim( xTask, ulParentSerial, &ulSerial, pdTRUE, &xInternalTaskHandle );

            while( xResult == portTASK_CLAIM_BUSY )
            {
                xWasBusy = pdTRUE;

                /* Before the budget test, so that a call with no budget still ends an abortable
                 * wait and the task leaves its call on its own. */
                prvPortTaskAbortWait( xTask, ulSerial );

                if( xSettleTicks == 0U )
                {
                    /* Still inside its call. The mark stays: the task parks and deletes itself when
                     * the call ends. */
                    return portTASK_DELETE_DEFERRED;
                }

                vTaskDelay( 1 );
                xSettleTicks--;

                xResult = prvPortTaskTryClaim( xTask, ulParentSerial, &ulSerial, pdTRUE, &xInternalTaskHandle );
            }

            if( xResult == portTASK_CLAIM_TAKEN )
            {
                vTaskDelete( xInternalTaskHandle );

                return pdPASS;
            }

            /* Gone after BUSY: the task left its call, parked and deleted itself, because this call
             * marked it -- or another deleter claimed it meanwhile. Either way it is on its way out,
             * which is what was asked for. The serial was pinned by the first round, so a later task
             * in the slot reads as gone too, never as the one to delete. */
            if( ( xResult == portTASK_CLAIM_GONE ) && ( xWasBusy != pdFALSE ) )
            {
                return pdPASS;
            }

            return pdFAIL;
        }

/*-----------------------------------------------------------*/

/* See mpu_wrappers_smp.h. The pool rather than the port's settings list: what the caller needs is an
 * external handle, and only the pool index is one. One walk in a critical section, the same that every
 * claim takes, so a task found here is neither half created nor half released. */
        TaskHandle_t MPU_xPortTaskFindChild( uint32_t ulParentSerial,
                                             uint32_t * pulSerial ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xFound = NULL;
            TaskHandle_t xInternalTaskHandle;
            const xMPU_SETTINGS * pxSettings;
            BaseType_t xCallerPrivileged;
            int32_t lIndex;

            if( ulParentSerial == 0UL )
            {
                return NULL; /* 0 is "no creator", which every kernel task has */
            }

            taskENTER_CRITICAL();
            {
                xCallerPrivileged = ( ( xTaskGetMPUSettings( NULL )->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) != 0UL ) ? pdTRUE : pdFALSE;

                for( lIndex = 0; ( lIndex < ( int32_t ) configPROTECTED_KERNEL_OBJECT_POOL_SIZE ) && ( xFound == NULL ); lIndex++ )
                {
                    xInternalTaskHandle = MPU_GetTaskHandleAtIndex( lIndex );

                    if( xInternalTaskHandle != NULL )
                    {
                        pxSettings = xTaskGetMPUSettings( xInternalTaskHandle );

                        /* The claim's privilege rule, so a task it would refuse is never offered. */
                        if( ( pxSettings->ulParentSerial == ulParentSerial ) &&
                            ( pxSettings->ulDeletePending == 0UL ) &&
                            ( ( ( pxSettings->ulTaskFlags & portTASK_IS_PRIVILEGED_FLAG ) == 0UL ) || ( xCallerPrivileged != pdFALSE ) ) )
                        {
                            *pulSerial = pxSettings->ulTaskSerial;
                            xFound = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                        }
                    }
                }
            }
            taskEXIT_CRITICAL();

            return xFound;
        }

    #endif /* INCLUDE_vTaskDelete */
/*-----------------------------------------------------------*/

/* Kernel object pool statistics, see portKERNEL_OBJECT_POOL_STATS in portmacro.h.
 *
 * A slot is only ever taken in MPU_GetFreeIndexInKernelObjectPool(), which is static to the upstream
 * file and cannot be renamed apart from its call sites, so the count cannot sit where the slot is
 * taken. It sits in the kernel's creation trace hooks instead: every MPU_<API>Create() wrapper takes
 * its slot before it calls into the kernel, so the scan below already sees the new object. Kernel
 * objects created without a wrapper fire the hooks too and merely cause a redundant scan. */
/* See mpu_wrappers_smp.h. A plain forward, and that is the whole point: by this line
 * MPU_WRAPPERS_INCLUDED_FROM_API_FILE is undefined and task.h has been parsed without the MPU
 * renames, so the name below is the kernel's own function and not MPU_uxTaskGetSystemState(). */
    UBaseType_t MPU_uxPortGetSystemState( TaskStatus_t * const pxTaskStatusArray,
                                          const UBaseType_t uxArraySize,
                                          configRUN_TIME_COUNTER_TYPE * const pulTotalRunTime ) /* PRIVILEGED_FUNCTION */
    {
        return uxTaskGetSystemState( pxTaskStatusArray, uxArraySize, pulTotalRunTime );
    }

/*-----------------------------------------------------------*/

    #if ( portKERNEL_OBJECT_POOL_STATS == 1 )

        PRIVILEGED_DATA static UBaseType_t uxKernelObjectPoolPeak = 0;

        static UBaseType_t prvPortCountKernelObjects( void ) PRIVILEGED_FUNCTION;

        static UBaseType_t prvPortCountKernelObjects( void ) /* PRIVILEGED_FUNCTION */
        {
            UBaseType_t uxUsed = 0;
            int32_t i;

            for( i = 0; i < configPROTECTED_KERNEL_OBJECT_POOL_SIZE; i++ )
            {
                if( xKernelObjectPool[ i ].xInternalObjectHandle != NULL )
                {
                    uxUsed++;
                }
            }

            return uxUsed;
        }

/*-----------------------------------------------------------*/

/* Returns the current count and raises the peak to it. The critical section keeps two cores from
 * losing each other's update of the peak; the scan is 128 loads. */
        static UBaseType_t prvPortSampleKernelObjectPool( void ) PRIVILEGED_FUNCTION;

        static UBaseType_t prvPortSampleKernelObjectPool( void ) /* PRIVILEGED_FUNCTION */
        {
            UBaseType_t uxUsed;

            taskENTER_CRITICAL();
            {
                uxUsed = prvPortCountKernelObjects();

                if( uxUsed > uxKernelObjectPoolPeak )
                {
                    uxKernelObjectPoolPeak = uxUsed;
                }
            }
            taskEXIT_CRITICAL();

            return uxUsed;
        }

/*-----------------------------------------------------------*/

        void vPortKernelObjectPoolSample( void ) PRIVILEGED_FUNCTION;

        void vPortKernelObjectPoolSample( void ) /* PRIVILEGED_FUNCTION */
        {
            ( void ) prvPortSampleKernelObjectPool();
        }

/*-----------------------------------------------------------*/

/* See mpu_wrappers_smp.h. Sampling here as well covers the slots that MPU_vPortRegisterKernelTasks()
 * takes without going through a creation hook. */
        void MPU_vPortGetKernelObjectPoolStats( UBaseType_t * puxUsed,
                                                UBaseType_t * puxPeak ) /* PRIVILEGED_FUNCTION */
        {
            UBaseType_t uxUsed = prvPortSampleKernelObjectPool();

            *puxUsed = uxUsed;
            *puxPeak = uxKernelObjectPoolPeak;
        }

    #endif /* portKERNEL_OBJECT_POOL_STATS */
/*-----------------------------------------------------------*/

/* Replacement for upstream's MPU_xTaskGetCurrentTaskHandleImpl(): the same answer, with the index
 * from the task's own cache instead of a scan of the pool -- the system call every unprivileged task
 * makes most. The calling task is alive while it asks, so the cache may be filled. */
    #if ( ( INCLUDE_xTaskGetCurrentTaskHandle == 1 ) || ( configUSE_RECURSIVE_MUTEXES == 1 ) )

        TaskHandle_t MPU_xTaskGetCurrentTaskHandleImpl( void ) PRIVILEGED_FUNCTION;

        TaskHandle_t MPU_xTaskGetCurrentTaskHandleImpl( void ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = xTaskGetCurrentTaskHandle();
            TaskHandle_t xExternalTaskHandle = NULL;
            int32_t lIndex;

            if( xInternalTaskHandle != NULL )
            {
                lIndex = prvPortTaskIndex( xInternalTaskHandle, pdTRUE );

                if( lIndex != -1 )
                {
                    xExternalTaskHandle = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                }
            }

            return xExternalTaskHandle;
        }

    #endif /* ( INCLUDE_xTaskGetCurrentTaskHandle == 1 ) || ( configUSE_RECURSIVE_MUTEXES == 1 ) */
/*-----------------------------------------------------------*/

/* Replacement for upstream's MPU_xTaskGetIdleTaskHandleImpl(), which returns the idle task's TCB
 * address -- to an unprivileged caller, a pointer into privileged memory. This one returns the
 * external handle, as MPU_xTaskGetHandle() does, and like that one grants no access: the handle names
 * the task, the access control list still decides what the caller may do with it. NULL for an idle
 * task outside the pool (MPU_vPortRegisterKernelTasks() not called yet). Core 0's idle task under SMP,
 * see the xTaskGetIdleTaskHandle() mapping at the top of this file. */
    #if ( INCLUDE_xTaskGetIdleTaskHandle == 1 )

        TaskHandle_t MPU_xTaskGetIdleTaskHandleImpl( void ) PRIVILEGED_FUNCTION;

        TaskHandle_t MPU_xTaskGetIdleTaskHandleImpl( void ) /* PRIVILEGED_FUNCTION */
        {
            TaskHandle_t xInternalTaskHandle = xTaskGetIdleTaskHandle();
            TaskHandle_t xExternalTaskHandle = NULL;
            int32_t lIndex;

            if( xInternalTaskHandle != NULL )
            {
                lIndex = prvPortTaskIndex( xInternalTaskHandle, pdTRUE );

                if( lIndex != -1 )
                {
                    xExternalTaskHandle = ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                }
            }

            return xExternalTaskHandle;
        }

    #endif /* INCLUDE_xTaskGetIdleTaskHandle */
/*-----------------------------------------------------------*/

/* Replacement for upstream's MPU_uxTaskGetSystemStateImpl(), which forwards the kernel's
 * TaskStatus_t array as it is: every xHandle in it a TCB address. This one checks the buffers exactly
 * as upstream does (it calls it), then rewrites each xHandle into the task's external handle, NULL
 * for a task outside the pool, without granting anything. Both steps run with the scheduler suspended,
 * which on SMP holds the task lock: no task listed can be deleted and freed before its entry is
 * rewritten. What it cannot prevent is a task on the other core that shares the caller's buffer
 * reading an entry between the two steps. Privileged code that needs the raw array uses
 * MPU_uxPortGetSystemState(). */
    #if ( configUSE_TRACE_FACILITY == 1 )

        UBaseType_t MPU_uxTaskGetSystemStateImpl( TaskStatus_t * pxTaskStatusArray,
                                                  UBaseType_t uxArraySize,
                                                  configRUN_TIME_COUNTER_TYPE * pulTotalRunTime ) PRIVILEGED_FUNCTION;

        UBaseType_t MPU_uxTaskGetSystemStateImpl( TaskStatus_t * pxTaskStatusArray,
                                                  UBaseType_t uxArraySize,
                                                  configRUN_TIME_COUNTER_TYPE * pulTotalRunTime ) /* PRIVILEGED_FUNCTION */
        {
            UBaseType_t uxReturn, x;
            int32_t lIndex;

            vTaskSuspendAll();
            {
                uxReturn = MPU_uxTaskGetSystemStateRaw_( pxTaskStatusArray, uxArraySize, pulTotalRunTime );

                for( x = 0; x < uxReturn; x++ )
                {
                    lIndex = prvPortTaskIndex( pxTaskStatusArray[ x ].xHandle, pdTRUE );
                    pxTaskStatusArray[ x ].xHandle = ( lIndex != -1 ) ? ( TaskHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex ) : NULL;
                }
            }
            ( void ) xTaskResumeAll();

            return uxReturn;
        }

    #endif /* configUSE_TRACE_FACILITY */
/*-----------------------------------------------------------*/

    #if ( configUSE_TIMERS == 1 )

/* Replacement for upstream's MPU_TimerCallback(): the same dispatch, with the index from
 * usPortTimerIndexHash[]. Not finding the timer at all cannot happen while the deferred free above
 * holds (the slot outlives every expiry), and is ignored rather than dispatched through index -1. */
        static void prvPortTimerCallback( TimerHandle_t xInternalHandle ) PRIVILEGED_FUNCTION;

        static void prvPortTimerCallback( TimerHandle_t xInternalHandle ) /* PRIVILEGED_FUNCTION */
        {
            const int32_t lIndex = prvPortTimerIndex( xInternalHandle );
            TimerCallbackFunction_t pxApplicationCallBack;

            configASSERT( lIndex != -1 );

            if( lIndex != -1 )
            {
                pxApplicationCallBack = ( TimerCallbackFunction_t ) xKernelObjectPool[ lIndex ].pvKernelObjectData;
                pxApplicationCallBack( ( TimerHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex ) );
            }
        }

/*-----------------------------------------------------------*/

        #if ( configSUPPORT_DYNAMIC_ALLOCATION == 1 )

            TimerHandle_t MPU_xTimerCreate( const char * const pcTimerName,
                                            const TickType_t xTimerPeriodInTicks,
                                            const BaseType_t xAutoReload,
                                            void * const pvTimerID,
                                            TimerCallbackFunction_t pxCallbackFunction ) PRIVILEGED_FUNCTION;

/* Model: MPU_xTimerCreate() in mpu_wrappers_v2.c, with prvPortTimerCallback() and the hash entry. */
            TimerHandle_t MPU_xTimerCreate( const char * const pcTimerName,
                                            const TickType_t xTimerPeriodInTicks,
                                            const BaseType_t xAutoReload,
                                            void * const pvTimerID,
                                            TimerCallbackFunction_t pxCallbackFunction ) /* PRIVILEGED_FUNCTION */
            {
                TimerHandle_t xInternalTimerHandle = NULL;
                TimerHandle_t xExternalTimerHandle = NULL;
                int32_t lIndex;

                lIndex = MPU_GetFreeIndexInKernelObjectPool();

                if( lIndex != -1 )
                {
                    xInternalTimerHandle = xTimerCreate( pcTimerName, xTimerPeriodInTicks, xAutoReload, pvTimerID, prvPortTimerCallback );

                    if( xInternalTimerHandle != NULL )
                    {
                        MPU_StoreTimerHandleAtIndex( lIndex, xInternalTimerHandle, pxCallbackFunction );
                        prvPortTimerIndexInsert( xInternalTimerHandle, lIndex );
                        xExternalTimerHandle = ( TimerHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                    }
                    else
                    {
                        MPU_SetIndexFreeInKernelObjectPool( lIndex );
                    }
                }

                return xExternalTimerHandle;
            }

        #endif /* configSUPPORT_DYNAMIC_ALLOCATION */
/*-----------------------------------------------------------*/

        #if ( configSUPPORT_STATIC_ALLOCATION == 1 )

            TimerHandle_t MPU_xTimerCreateStatic( const char * const pcTimerName,
                                                  const TickType_t xTimerPeriodInTicks,
                                                  const BaseType_t xAutoReload,
                                                  void * const pvTimerID,
                                                  TimerCallbackFunction_t pxCallbackFunction,
                                                  StaticTimer_t * pxTimerBuffer ) PRIVILEGED_FUNCTION;

/* Model: MPU_xTimerCreateStatic() in mpu_wrappers_v2.c, with prvPortTimerCallback() and the hash
 * entry. */
            TimerHandle_t MPU_xTimerCreateStatic( const char * const pcTimerName,
                                                  const TickType_t xTimerPeriodInTicks,
                                                  const BaseType_t xAutoReload,
                                                  void * const pvTimerID,
                                                  TimerCallbackFunction_t pxCallbackFunction,
                                                  StaticTimer_t * pxTimerBuffer ) /* PRIVILEGED_FUNCTION */
            {
                TimerHandle_t xInternalTimerHandle = NULL;
                TimerHandle_t xExternalTimerHandle = NULL;
                int32_t lIndex;

                lIndex = MPU_GetFreeIndexInKernelObjectPool();

                if( lIndex != -1 )
                {
                    xInternalTimerHandle = xTimerCreateStatic( pcTimerName, xTimerPeriodInTicks, xAutoReload, pvTimerID, prvPortTimerCallback, pxTimerBuffer );

                    if( xInternalTimerHandle != NULL )
                    {
                        MPU_StoreTimerHandleAtIndex( lIndex, xInternalTimerHandle, pxCallbackFunction );
                        prvPortTimerIndexInsert( xInternalTimerHandle, lIndex );
                        xExternalTimerHandle = ( TimerHandle_t ) CONVERT_TO_EXTERNAL_INDEX( lIndex );
                    }
                    else
                    {
                        MPU_SetIndexFreeInKernelObjectPool( lIndex );
                    }
                }

                return xExternalTimerHandle;
            }

        #endif /* configSUPPORT_STATIC_ALLOCATION */

    #endif /* configUSE_TIMERS */
/*-----------------------------------------------------------*/

/**
 * @brief The system call table vSystemCallEnter() dispatches the kernel's numbers through.
 *
 * Upstream's table entry for entry, as V11.3.1 defines it in mpu_wrappers_v2.c, but const, so that it
 * lies in flash rather than in RAM that a fault or a stray privileged write could change -- it is the
 * list of addresses an unprivileged SVC jumps to. The entries this file replaces point at the
 * replacements, except the two stack high-water-mark ones: those keep pointing at upstream's strict
 * originals, as the upstream table did (see the renames at the top).
 *
 * MAINTENANCE: on a kernel bump, re-diff this list against upstream's -- order, entries and
 * conditions. An entry missing at the end is zero-filled, and vSystemCallEnter() refuses a zero entry,
 * so a shortfall shows up as refused calls rather than as a build error.
 */
    const UBaseType_t uxSystemCallImplementations[ NUM_SYSTEM_CALLS ] =
    {
        #if ( configUSE_TASK_NOTIFICATIONS == 1 )
            ( UBaseType_t ) MPU_xTaskGenericNotifyImpl,                     /* SYSTEM_CALL_xTaskGenericNotify. */
            ( UBaseType_t ) MPU_xTaskGenericNotifyWaitImpl,                 /* SYSTEM_CALL_xTaskGenericNotifyWait. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGenericNotify. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGenericNotifyWait. */
        #endif

        #if ( configUSE_TIMERS == 1 )
            ( UBaseType_t ) MPU_xTimerGenericCommandFromTaskImpl,           /* SYSTEM_CALL_xTimerGenericCommandFromTask. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTimerGenericCommandFromTask. */
        #endif

        #if ( configUSE_EVENT_GROUPS == 1 )
            ( UBaseType_t ) MPU_xEventGroupWaitBitsImpl,                    /* SYSTEM_CALL_xEventGroupWaitBits. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xEventGroupWaitBits. */
        #endif

        /* The system calls above this line take 5 parameters. */

        #if ( INCLUDE_xTaskDelayUntil == 1 )
            ( UBaseType_t ) MPU_xTaskDelayUntilImpl,                        /* SYSTEM_CALL_xTaskDelayUntil. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskDelayUntil. */
        #endif

        #if ( INCLUDE_xTaskAbortDelay == 1 )
            ( UBaseType_t ) MPU_xTaskAbortDelayImpl,                        /* SYSTEM_CALL_xTaskAbortDelay. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskAbortDelay. */
        #endif

        #if ( INCLUDE_vTaskDelay == 1 )
            ( UBaseType_t ) MPU_vTaskDelayImpl,                             /* SYSTEM_CALL_vTaskDelay. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTaskDelay. */
        #endif

        #if ( INCLUDE_uxTaskPriorityGet == 1 )
            ( UBaseType_t ) MPU_uxTaskPriorityGetImpl,                      /* SYSTEM_CALL_uxTaskPriorityGet. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_uxTaskPriorityGet. */
        #endif

        #if ( INCLUDE_eTaskGetState == 1 )
            ( UBaseType_t ) MPU_eTaskGetStateImpl,                          /* SYSTEM_CALL_eTaskGetState. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_eTaskGetState. */
        #endif

        #if ( configUSE_TRACE_FACILITY == 1 )
            ( UBaseType_t ) MPU_vTaskGetInfoImpl,                           /* SYSTEM_CALL_vTaskGetInfo. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTaskGetInfo. */
        #endif

        #if ( INCLUDE_xTaskGetIdleTaskHandle == 1 )
            ( UBaseType_t ) MPU_xTaskGetIdleTaskHandleImpl,                 /* SYSTEM_CALL_xTaskGetIdleTaskHandle. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGetIdleTaskHandle. */
        #endif

        #if ( INCLUDE_vTaskSuspend == 1 )
            ( UBaseType_t ) MPU_vTaskSuspendImpl,                           /* SYSTEM_CALL_vTaskSuspend. */
            ( UBaseType_t ) MPU_vTaskResumeImpl,                            /* SYSTEM_CALL_vTaskResume. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTaskSuspend. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTaskResume. */
        #endif

        ( UBaseType_t ) MPU_xTaskGetTickCountImpl,                          /* SYSTEM_CALL_xTaskGetTickCount. */
        ( UBaseType_t ) MPU_uxTaskGetNumberOfTasksImpl,                     /* SYSTEM_CALL_uxTaskGetNumberOfTasks. */

        #if ( configGENERATE_RUN_TIME_STATS == 1 )
            ( UBaseType_t ) MPU_ulTaskGetRunTimeCounterImpl,                /* SYSTEM_CALL_ulTaskGetRunTimeCounter. */
            ( UBaseType_t ) MPU_ulTaskGetRunTimePercentImpl,                /* SYSTEM_CALL_ulTaskGetRunTimePercent. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_ulTaskGetRunTimeCounter. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_ulTaskGetRunTimePercent. */
        #endif

        #if ( ( configGENERATE_RUN_TIME_STATS == 1 ) && ( INCLUDE_xTaskGetIdleTaskHandle == 1 ) )
            ( UBaseType_t ) MPU_ulTaskGetIdleRunTimePercentImpl,            /* SYSTEM_CALL_ulTaskGetIdleRunTimePercent. */
            ( UBaseType_t ) MPU_ulTaskGetIdleRunTimeCounterImpl,            /* SYSTEM_CALL_ulTaskGetIdleRunTimeCounter. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_ulTaskGetIdleRunTimePercent. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_ulTaskGetIdleRunTimeCounter. */
        #endif

        #if ( configUSE_APPLICATION_TASK_TAG == 1 )
            ( UBaseType_t ) MPU_vTaskSetApplicationTaskTagImpl,             /* SYSTEM_CALL_vTaskSetApplicationTaskTag. */
            ( UBaseType_t ) MPU_xTaskGetApplicationTaskTagImpl,             /* SYSTEM_CALL_xTaskGetApplicationTaskTag. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTaskSetApplicationTaskTag. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGetApplicationTaskTag. */
        #endif

        #if ( configNUM_THREAD_LOCAL_STORAGE_POINTERS != 0 )
            ( UBaseType_t ) MPU_vTaskSetThreadLocalStoragePointerImpl,      /* SYSTEM_CALL_vTaskSetThreadLocalStoragePointer. */
            ( UBaseType_t ) MPU_pvTaskGetThreadLocalStoragePointerImpl,     /* SYSTEM_CALL_pvTaskGetThreadLocalStoragePointer. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTaskSetThreadLocalStoragePointer. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_pvTaskGetThreadLocalStoragePointer. */
        #endif

        #if ( configUSE_TRACE_FACILITY == 1 )
            ( UBaseType_t ) MPU_uxTaskGetSystemStateImpl,                   /* SYSTEM_CALL_uxTaskGetSystemState. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_uxTaskGetSystemState. */
        #endif

        #if ( INCLUDE_uxTaskGetStackHighWaterMark == 1 )
            ( UBaseType_t ) MPU_uxTaskGetStackHighWaterMarkStrict_,         /* SYSTEM_CALL_uxTaskGetStackHighWaterMark. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_uxTaskGetStackHighWaterMark. */
        #endif

        #if ( INCLUDE_uxTaskGetStackHighWaterMark2 == 1 )
            ( UBaseType_t ) MPU_uxTaskGetStackHighWaterMark2Strict_,        /* SYSTEM_CALL_uxTaskGetStackHighWaterMark2. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_uxTaskGetStackHighWaterMark2. */
        #endif

        #if ( ( INCLUDE_xTaskGetCurrentTaskHandle == 1 ) || ( configUSE_MUTEXES == 1 ) )
            ( UBaseType_t ) MPU_xTaskGetCurrentTaskHandleImpl,              /* SYSTEM_CALL_xTaskGetCurrentTaskHandle. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGetCurrentTaskHandle. */
        #endif

        #if ( INCLUDE_xTaskGetSchedulerState == 1 )
            ( UBaseType_t ) MPU_xTaskGetSchedulerStateImpl,                 /* SYSTEM_CALL_xTaskGetSchedulerState. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGetSchedulerState. */
        #endif

        ( UBaseType_t ) MPU_vTaskSetTimeOutStateImpl,                       /* SYSTEM_CALL_vTaskSetTimeOutState. */
        ( UBaseType_t ) MPU_xTaskCheckForTimeOutImpl,                       /* SYSTEM_CALL_xTaskCheckForTimeOut. */

        #if ( configUSE_TASK_NOTIFICATIONS == 1 )
            ( UBaseType_t ) MPU_ulTaskGenericNotifyTakeImpl,                /* SYSTEM_CALL_ulTaskGenericNotifyTake. */
            ( UBaseType_t ) MPU_xTaskGenericNotifyStateClearImpl,           /* SYSTEM_CALL_xTaskGenericNotifyStateClear. */
            ( UBaseType_t ) MPU_ulTaskGenericNotifyValueClearImpl,          /* SYSTEM_CALL_ulTaskGenericNotifyValueClear. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_ulTaskGenericNotifyTake. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTaskGenericNotifyStateClear. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_ulTaskGenericNotifyValueClear. */
        #endif

        ( UBaseType_t ) MPU_xQueueGenericSendImpl,                          /* SYSTEM_CALL_xQueueGenericSend. */
        ( UBaseType_t ) MPU_uxQueueMessagesWaitingImpl,                     /* SYSTEM_CALL_uxQueueMessagesWaiting. */
        ( UBaseType_t ) MPU_uxQueueSpacesAvailableImpl,                     /* SYSTEM_CALL_uxQueueSpacesAvailable. */
        ( UBaseType_t ) MPU_xQueueReceiveImpl,                              /* SYSTEM_CALL_xQueueReceive. */
        ( UBaseType_t ) MPU_xQueuePeekImpl,                                 /* SYSTEM_CALL_xQueuePeek. */
        ( UBaseType_t ) MPU_xQueueSemaphoreTakeImpl,                        /* SYSTEM_CALL_xQueueSemaphoreTake. */

        #if ( ( configUSE_MUTEXES == 1 ) && ( INCLUDE_xSemaphoreGetMutexHolder == 1 ) )
            ( UBaseType_t ) MPU_xQueueGetMutexHolderImpl,                   /* SYSTEM_CALL_xQueueGetMutexHolder. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xQueueGetMutexHolder. */
        #endif

        #if ( configUSE_RECURSIVE_MUTEXES == 1 )
            ( UBaseType_t ) MPU_xQueueTakeMutexRecursiveImpl,               /* SYSTEM_CALL_xQueueTakeMutexRecursive. */
            ( UBaseType_t ) MPU_xQueueGiveMutexRecursiveImpl,               /* SYSTEM_CALL_xQueueGiveMutexRecursive. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xQueueTakeMutexRecursive. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xQueueGiveMutexRecursive. */
        #endif

        #if ( configUSE_QUEUE_SETS == 1 )
            ( UBaseType_t ) MPU_xQueueSelectFromSetImpl,                    /* SYSTEM_CALL_xQueueSelectFromSet. */
            ( UBaseType_t ) MPU_xQueueAddToSetImpl,                         /* SYSTEM_CALL_xQueueAddToSet. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xQueueSelectFromSet. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xQueueAddToSet. */
        #endif

        #if configQUEUE_REGISTRY_SIZE > 0
            ( UBaseType_t ) MPU_vQueueAddToRegistryImpl,                    /* SYSTEM_CALL_vQueueAddToRegistry. */
            ( UBaseType_t ) MPU_vQueueUnregisterQueueImpl,                  /* SYSTEM_CALL_vQueueUnregisterQueue. */
            ( UBaseType_t ) MPU_pcQueueGetNameImpl,                         /* SYSTEM_CALL_pcQueueGetName. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vQueueAddToRegistry. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vQueueUnregisterQueue. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_pcQueueGetName. */
        #endif

        #if ( configUSE_TIMERS == 1 )
            ( UBaseType_t ) MPU_pvTimerGetTimerIDImpl,                      /* SYSTEM_CALL_pvTimerGetTimerID. */
            ( UBaseType_t ) MPU_vTimerSetTimerIDImpl,                       /* SYSTEM_CALL_vTimerSetTimerID. */
            ( UBaseType_t ) MPU_xTimerIsTimerActiveImpl,                    /* SYSTEM_CALL_xTimerIsTimerActive. */
            ( UBaseType_t ) MPU_xTimerGetTimerDaemonTaskHandleImpl,         /* SYSTEM_CALL_xTimerGetTimerDaemonTaskHandle. */
            ( UBaseType_t ) MPU_pcTimerGetNameImpl,                         /* SYSTEM_CALL_pcTimerGetName. */
            ( UBaseType_t ) MPU_vTimerSetReloadModeImpl,                    /* SYSTEM_CALL_vTimerSetReloadMode. */
            ( UBaseType_t ) MPU_xTimerGetReloadModeImpl,                    /* SYSTEM_CALL_xTimerGetReloadMode. */
            ( UBaseType_t ) MPU_uxTimerGetReloadModeImpl,                   /* SYSTEM_CALL_uxTimerGetReloadMode. */
            ( UBaseType_t ) MPU_xTimerGetPeriodImpl,                        /* SYSTEM_CALL_xTimerGetPeriod. */
            ( UBaseType_t ) MPU_xTimerGetExpiryTimeImpl,                    /* SYSTEM_CALL_xTimerGetExpiryTime. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_pvTimerGetTimerID. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTimerSetTimerID. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTimerIsTimerActive. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTimerGetTimerDaemonTaskHandle. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_pcTimerGetName. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vTimerSetReloadMode. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTimerGetReloadMode. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_uxTimerGetReloadMode. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTimerGetPeriod. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xTimerGetExpiryTime. */
        #endif

        #if ( configUSE_EVENT_GROUPS == 1 )
            ( UBaseType_t ) MPU_xEventGroupClearBitsImpl,                   /* SYSTEM_CALL_xEventGroupClearBits. */
            ( UBaseType_t ) MPU_xEventGroupSetBitsImpl,                     /* SYSTEM_CALL_xEventGroupSetBits. */
            ( UBaseType_t ) MPU_xEventGroupSyncImpl,                        /* SYSTEM_CALL_xEventGroupSync. */

            #if ( configUSE_TRACE_FACILITY == 1 )
                ( UBaseType_t ) MPU_uxEventGroupGetNumberImpl,              /* SYSTEM_CALL_uxEventGroupGetNumber. */
                ( UBaseType_t ) MPU_vEventGroupSetNumberImpl,               /* SYSTEM_CALL_vEventGroupSetNumber. */
            #else
                ( UBaseType_t ) 0,                                          /* SYSTEM_CALL_uxEventGroupGetNumber. */
                ( UBaseType_t ) 0,                                          /* SYSTEM_CALL_vEventGroupSetNumber. */
            #endif
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xEventGroupClearBits. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xEventGroupSetBits. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xEventGroupSync. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_uxEventGroupGetNumber. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_vEventGroupSetNumber. */
        #endif

        #if ( configUSE_STREAM_BUFFERS == 1 )
            ( UBaseType_t ) MPU_xStreamBufferSendImpl,                      /* SYSTEM_CALL_xStreamBufferSend. */
            ( UBaseType_t ) MPU_xStreamBufferReceiveImpl,                   /* SYSTEM_CALL_xStreamBufferReceive. */
            ( UBaseType_t ) MPU_xStreamBufferIsFullImpl,                    /* SYSTEM_CALL_xStreamBufferIsFull. */
            ( UBaseType_t ) MPU_xStreamBufferIsEmptyImpl,                   /* SYSTEM_CALL_xStreamBufferIsEmpty. */
            ( UBaseType_t ) MPU_xStreamBufferSpacesAvailableImpl,           /* SYSTEM_CALL_xStreamBufferSpacesAvailable. */
            ( UBaseType_t ) MPU_xStreamBufferBytesAvailableImpl,            /* SYSTEM_CALL_xStreamBufferBytesAvailable. */
            ( UBaseType_t ) MPU_xStreamBufferSetTriggerLevelImpl,           /* SYSTEM_CALL_xStreamBufferSetTriggerLevel. */
            ( UBaseType_t ) MPU_xStreamBufferNextMessageLengthBytesImpl     /* SYSTEM_CALL_xStreamBufferNextMessageLengthBytes. */
        #else
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferSend. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferReceive. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferIsFull. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferIsEmpty. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferSpacesAvailable. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferBytesAvailable. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferSetTriggerLevel. */
            ( UBaseType_t ) 0,                                              /* SYSTEM_CALL_xStreamBufferNextMessageLengthBytes. */
        #endif

    };
/*-----------------------------------------------------------*/

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
