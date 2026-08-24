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
 * MPU wrappers (v2) for the SMP task API -- the part FreeRTOS V11.3.0 does not provide.
 * ====================================================================================
 *
 * Upstream added the SMP task API (xTaskCreateAffinitySet(), vTaskCoreAffinitySet(), ...) without
 * extending the MPU wrapper layer: neither mpu_wrappers.h nor mpu_wrappers_v2.c mentions any of
 * those names, and neither file contains a single occurrence of configNUMBER_OF_CORES. There is no
 * #error guarding the combination either -- it simply compiles and then misbehaves.
 *
 * The failure is silent and remote from its cause. Under configUSE_MPU_WRAPPERS_V1 == 0 a task
 * handle handed to application code is not a TCB pointer but an index into xKernelObjectPool, and
 * only the MPU_<API>() wrappers ever populate that pool. A task created through the unwrapped SMP
 * entry points therefore runs correctly but has no pool index, so every later wrapper call that has
 * to map its TCB back to an external handle yields NULL -- xTaskGetCurrentTaskHandle() included.
 * Observed consequence on this port: the pico-sdk's
 *
 *     hard_assert( xSemaphoreGetMutexHolder( self->lock_mutex ) != xTaskGetCurrentTaskHandle() )
 *
 * in async_context_freertos_execute_sync() fires during cyw43 bring-up, because an unheld mutex and
 * an unregistered caller both come back as NULL and the two therefore compare equal.
 *
 * Why this file exists in this form
 * ---------------------------------
 * The pool helpers (MPU_GetFreeIndexInKernelObjectPool(), MPU_StoreTaskHandleAtIndex(), ...) are
 * static to mpu_wrappers_v2.c, so the additions have to share its translation unit. Including the
 * upstream .c here and appending to it keeps third_party/FreeRTOS-Kernel bit-identical to its
 * V11.3.0 tag -- that submodule tracks upstream FreeRTOS and cannot carry local commits. The
 * alternative, patching the kernel tree, would have meant a patch re-applied on every checkout and
 * in CI. library.cmake compiles this file INSTEAD OF the upstream one; compiling both is a
 * duplicate-symbol link error, which is the intended way to notice a botched build change.
 *
 * The four wrappers below are privileged direct wrappers, not system calls -- the same class as
 * upstream's MPU_xTaskCreate() / MPU_xTaskCreateStatic() / MPU_vTaskPrioritySet(), which is why
 * they need no SVC number, no naked trampoline in mpu_wrappers_v2_asm.c and no change to
 * vSystemCallEnter(). Task creation and affinity changes are privileged operations; an
 * unprivileged caller faults on the privileged_functions region, exactly as it does for
 * xTaskCreate() upstream.
 *
 * KNOWN GAP (Stufe B): xTaskCreateRestrictedAffinitySet() and xTaskCreateRestrictedStaticAffinitySet()
 * (task.h, guarded by portUSING_MPU_WRAPPERS) are unwrapped for the same reason and are not covered
 * here -- nothing calls them yet. They will be needed as soon as unprivileged tasks get a core
 * affinity. See docs/mpu-port.md.
 *
 * MAINTENANCE: coupled to the kernel version, like any patch would be. On a kernel bump, re-check
 * that MPU_GetFreeIndexInKernelObjectPool(), MPU_SetIndexFreeInKernelObjectPool(),
 * MPU_StoreTaskHandleAtIndex(), MPU_GetTaskHandleAtIndex(), IS_EXTERNAL_INDEX_VALID() and
 * CONVERT_TO_EXTERNAL_INDEX() still exist with these semantics, and re-diff the bodies below
 * against their upstream models. Base version: FreeRTOS-Kernel V11.3.0.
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

#include portSMP_STRINGIFY( PORT_MPU_WRAPPERS_V2_SOURCE )

#undef MPU_xTaskCreate
#undef MPU_xTaskCreateStatic
#undef MPU_pcTaskGetName
#undef MPU_uxTaskGetStackHighWaterMarkImpl
#undef MPU_uxTaskGetStackHighWaterMark2Impl

/* Stufe A of the MPU roll-out ("MPU on, every task privileged") is not reachable through
 * portPRIVILEGE_BIT alone, because the pico-sdk and the libraries it vendors know nothing about that
 * bit and create tasks of their own without it:
 *
 *   lwip/src/api/tcpip.c:674 -> sys_thread_new()          -> xTaskCreate()                 (prio 14)
 *   pico_async_context/async_context_freertos.c:124/148   -> xTaskCreateStatic()/xTaskCreate()
 *   pico_flash/flash.c:151/155                            -> xTaskCreate[Static]AffinitySet()
 *
 * The two failure modes differ and both were observed on hardware during cyw43_arch_init():
 *
 *  - MPU_xTaskCreate() *rejects* a missing bit and returns pdFAIL, so lwIP's tcpip thread is never
 *    created and lwIP calls panic( "task creation failed" ).
 *  - MPU_xTaskCreateStatic() does not check the bit at all, so the async-context task is created
 *    UNPRIVILEGED and faults on the first global it touches -- seen as DACCVIOL at an lwIP variable,
 *    escalated to a double fault.
 *
 * Forcing the bit in the wrappers fixes both at once, and it has to happen here rather than deeper
 * in the port: pxPortInitialiseStack() runs only after MPU_xTaskCreate() has already decided to
 * reject. Every creation path from application or SDK code goes through a wrapper, so the coverage
 * is complete; the kernel's own idle and timer tasks set the bit themselves.
 *
 * xTaskCreateRestricted() and xTaskCreateRestrictedStatic() are NOT affected: creating an
 * unprivileged task is what they are for, and they are the only entry points that take a
 * MemoryRegion_t table -- which an unprivileged task cannot do without. Unprivileged tasks therefore
 * do not need this switch turned off; it can stay on as a safety net for third-party code.
 *
 * Set portFORCE_TASK_PRIVILEGE to 0 in FreeRTOSConfig.h only if omitting portPRIVILEGE_BIT in a plain
 * xTaskCreate() should mean "unprivileged". Every SDK-created task listed above then loses its
 * privilege as collateral -- rejection for the dynamic ones, an unprivileged task with no region
 * table for the static ones -- so each would have to be dealt with individually first.
 */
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
 *  - an internal TCB pointer, because upstream leaks those: MPU_uxTaskGetSystemStateImpl() forwards
 *    the TaskStatus_t array unchanged, so TaskStatus_t::xHandle is a raw pointer, and
 *    MPU_xTaskGetIdleTaskHandleImpl() returns one directly. Rejecting them would make the affinity
 *    of every task read back as 0 in the framework's run-time statistics.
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

/* See mpu_wrappers_smp.h. A thin export of the helper above, for privileged framework code that has
 * to reach an unwrapped kernel API -- xTaskGetMPUSettings() being the case that asked for it -- with
 * a handle it received from a wrapper, i.e. a pool index. */
    TaskHandle_t MPU_xPortResolveTaskHandle( TaskHandle_t xTask ) /* PRIVILEGED_FUNCTION */
    {
        return prvPortResolveTaskHandle( xTask );
    }

/*-----------------------------------------------------------*/

    static void prvPortRegisterKernelTask( TaskHandle_t xInternalTaskHandle ) PRIVILEGED_FUNCTION;

    static void prvPortRegisterKernelTask( TaskHandle_t xInternalTaskHandle ) /* PRIVILEGED_FUNCTION */
    {
        int32_t lIndex;

        if( ( xInternalTaskHandle != NULL ) && ( MPU_GetIndexForTaskHandle( xInternalTaskHandle ) == -1 ) )
        {
            lIndex = MPU_GetFreeIndexInKernelObjectPool();

            if( lIndex != -1 )
            {
                MPU_StoreTaskHandleAtIndex( lIndex, xInternalTaskHandle );
            }
        }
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

/*-----------------------------------------------------------*/

/* Handle-tolerant replacements for three wrappers the framework feeds internal handles.
 *
 * Where those come from: MPU_uxTaskGetSystemStateImpl() forwards the TaskStatus_t array unchanged, so
 * TaskStatus_t::xHandle is a raw TCB pointer; and pxGetTaskFromStack() (pico-utils' addition inside
 * tasks.c) returns one by construction. Both feed the fault handler's diagnostics --
 * print_stack_usage() calls uxTaskGetStackHighWaterMark( xHandle ), and HardFault_HandlerC() calls
 * pcTaskGetName( pxGetTaskFromStack( sp ) ). Upstream's wrappers reject anything that is not a valid
 * pool index, which is not an error but a silent wrong answer: every task reports "Stack free: 0
 * bytes" and the active-task name comes out empty. Both were observed exactly that way on hardware.
 *
 * Leaving TaskStatus_t::xHandle as the raw pointer is deliberate -- converting it in
 * uxTaskGetSystemState() would work too, but it would turn the TCB address in the crash dump into a
 * small pool index and cost the ability to cross-reference it against pxCurrentTCBs[]. */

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
            #if ( portFORCE_TASK_PRIVILEGE == 1 )
                uxPriority |= portPRIVILEGE_BIT;
            #endif

            return MPU_xTaskCreateUnforced_( pvTaskCode, pcName, uxStackDepth, pvParameters, uxPriority, pxCreatedTask );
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
            #if ( portFORCE_TASK_PRIVILEGE == 1 )
                uxPriority |= portPRIVILEGE_BIT;
            #endif

            return MPU_xTaskCreateStaticUnforced_( pxTaskCode, pcName, uxStackDepth, pvParameters, uxPriority,
                                                   puxStackBuffer, pxTaskBuffer );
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

            return xExternalTaskHandle;
        }

    #endif /* ( configSUPPORT_STATIC_ALLOCATION == 1 ) && ( configNUMBER_OF_CORES > 1 ) && ( configUSE_CORE_AFFINITY == 1 ) */
/*-----------------------------------------------------------*/

/* The restricted pair below is what stage B runs on: xTaskCreateRestricted[Static]() is the only
 * kernel entry point that takes a MemoryRegion_t table, and the AffinitySet spellings are the only
 * ones that also pin the task to a core. Upstream wraps the two plain forms (mpu_wrappers_v2.c:1771
 * and :1817) but not these, for the same reason it misses the four above: the SMP task API arrived
 * in V11.3.0 and the wrapper layer was not extended with it.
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

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */
