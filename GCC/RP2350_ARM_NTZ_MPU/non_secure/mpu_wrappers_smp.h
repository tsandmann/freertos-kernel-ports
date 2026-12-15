/*
 * Copyright (c) 2026 Timo Sandmann
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * @file    mpu_wrappers_smp.h
 * @brief   Port-level MPU entry points that have no upstream counterpart
 * @author  Timo Sandmann
 *
 * Include AFTER FreeRTOS.h. Only meaningful when the MPU variant of this port is built
 * (configENABLE_MPU == 1 with configUSE_MPU_WRAPPERS_V1 == 0); the declaration compiles away
 * otherwise, so consumers do not need their own #if around the include.
 *
 * The implementation and the full analysis of the upstream gap live in mpu_wrappers_v2_smp.c.
 */

#ifndef MPU_WRAPPERS_SMP_H
#define MPU_WRAPPERS_SMP_H

/* *INDENT-OFF* */
#ifdef __cplusplus
    extern "C" {
#endif
/* *INDENT-ON* */

#if ( ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) )

/**
 * @brief Enters the kernel's own tasks into xKernelObjectPool.
 *
 * The per-core idle tasks and the timer service task are created inside tasks.c / timers.c, i.e.
 * with MPU_WRAPPERS_INCLUDED_FROM_API_FILE defined, so they go through the raw kernel API and no
 * MPU_<API>() wrapper ever gives them a pool index. Under wrappers v2 that makes them invisible to
 * every handle-returning wrapper: xTaskGetHandle("IDLE0") comes back NULL rather than as a handle.
 *
 * Call this once from a privileged context after the scheduler has started (the idle and timer tasks
 * do not exist before that) and before the first attempt to look one of those tasks up by name.
 * Calling it more than once is harmless -- already registered tasks are skipped.
 */
    void MPU_vPortRegisterKernelTasks( void ) PRIVILEGED_FUNCTION;

/**
 * @brief Maps a task handle from application code onto the internal TCB pointer.
 *
 * Under wrappers v2 a task handle that crossed an MPU_<API>() boundary is an *index* into
 * xKernelObjectPool, not a TCB pointer. Every wrapped API converts it back on the way in, so this is
 * invisible -- until privileged code calls an API that has no wrapper. xTaskGetMPUSettings() is one:
 * handed a pool index it silently dereferences a small integer and returns nonsense rather than
 * failing. Anything reaching past the wrapper layer has to resolve the handle first.
 *
 * Accepts both spellings (pool index and raw TCB pointer -- MPU_uxPortGetSystemState() hands out the
 * latter) and
 * returns NULL for anything that is neither.
 */
    TaskHandle_t MPU_xPortResolveTaskHandle( TaskHandle_t xTask ) PRIVILEGED_FUNCTION;

/**
 * @brief Gives a task the raw kernel API created a kernel object pool slot, the way the creation
 * wrappers do once their create call returns.
 *
 * For privileged code that creates a task past the wrappers -- xTaskCreateRestricted*() called with
 * MPU_WRAPPERS_INCLUDED_FROM_API_FILE defined -- so that the task stays out of the pool until the
 * caller has finished with it: nothing that takes an external handle (a delete, a lineage search) can
 * reach a task without a slot. An unprivileged task is granted access to itself, as by upstream's
 * MPU_xTaskCreateRestricted().
 *
 * @param xInternalTaskHandle The TCB, not yet in the pool.
 * @return The task's external handle, or NULL when the pool is full; the task is then still the
 *         caller's to delete.
 *
 * Privileged callers only. Suspends the scheduler for the slot, which nests.
 */
    TaskHandle_t MPU_xPortRegisterCreatedTask( TaskHandle_t xInternalTaskHandle ) PRIVILEGED_FUNCTION;

/**
 * @brief The task-list snapshot for privileged code, without the wrapper's buffer check.
 *
 * MPU_uxTaskGetSystemState() checks that @p pxTaskStatusArray is writable *by the calling task* --
 * xPortIsAuthorizedToAccessBufferFromWrapper(), i.e. the task's own regions plus its system call
 * stack -- and returns 0 when it is not. That is the right question for an unprivileged caller
 * handing in a buffer of its own, and the wrong one for privileged framework code whose buffer is a
 * privileged object in the first place: a TaskStatus_t array holds raw TCB pointers, so privileged
 * memory is exactly where it belongs, and there it fails the check. The snapshot then comes back
 * empty with no error, which is how a status report loses its task list and a fault report its task
 * names.
 *
 * So this exists for the same reason MPU_xPortResolveTaskHandle() does: privileged code that has to
 * reach past the wrapper layer. It forwards to the kernel function unchanged -- which is all
 * MPU_uxTaskGetSystemStateImpl() does once its check passes, so the array is identical either way.
 *
 * @note PRIVILEGED code only, and it validates nothing. An unprivileged caller cannot reach it (the
 *       symbol is in privileged flash and is in no system call table), and a privileged caller is
 *       inside the trust boundary. A buffer that an unprivileged task supplied must be checked with
 *       xPortIsAuthorizedToAccessBuffer() *before* it gets here, like everywhere else.
 */
    UBaseType_t MPU_uxPortGetSystemState( TaskStatus_t * const pxTaskStatusArray,
                                          const UBaseType_t uxArraySize,
                                          configRUN_TIME_COUNTER_TYPE * const pulTotalRunTime ) PRIVILEGED_FUNCTION;

    #if ( INCLUDE_vTaskDelete == 1 )

/**
 * @brief Delete a task, but never inside an application system call.
 *
 * vTaskDelete() on a task that is inside an application system call cuts privileged work off
 * halfway: a file operation whose worker still writes into the caller's buffers, a lock held on the
 * caller's behalf, a session nobody closes. This marks the task instead (PENDING), and the mark parks
 * it where the call ends (ulSystemCallExit()) or where its next one would begin (vSystemCallEnter());
 * a parked task deletes itself. A task outside any application system call is deleted at once. The
 * checks below and the claim on the task are made in one critical section, so of two callers that
 * meet on one task exactly one deletes it, and a slot handed to a new task meanwhile is not mistaken
 * for the old one.
 *
 * While it waits, up to @p xSettleTicks, the call kicks the task every tick: an address wait and a
 * pico_sync wait get a notification (vPortTaskDeleteKick()), and a wait between
 * xPortTaskEnterAbortableWait() and vPortTaskLeaveAbortableWait() is ended with xTaskAbortDelay().
 * Other waits are left alone -- code outside such a bracket may rely on a portMAX_DELAY wait
 * returning only with success -- so a call that blocks there keeps the task until it returns by
 * itself. Once the budget is spent the call gives up and reports that; the mark stays.
 *
 * A privileged task never enters a system call through the SVC, so it is deleted at once -- unless
 * the calling task is unprivileged, which is refused: an unprivileged task may be the recorded
 * creator of a privileged one that privileged code made on its behalf, and must not end it.
 *
 * @param xTask External handle (kernel object pool index), as returned by the create wrappers.
 * @param ulSerial Non-zero: the task must still have this creation serial.
 * @param ulParentSerial Non-zero: the task must have been created by the task with this serial.
 * @param xSettleTicks How long to wait for an application system call to end; 0 does not wait.
 *
 * @return pdPASS if the task is deleted -- by this call, or by itself after this call marked it;
 *         portTASK_DELETE_DEFERRED if it is still inside its call when the budget is spent, and
 *         deletes itself once the call ends; pdFAIL if there was no such task, it failed a check, or
 *         another caller had already claimed it.
 *
 * @note Privileged task context only, with the scheduler running and not suspended: it blocks in
 *       vTaskDelay() while it waits.
 */
        BaseType_t MPU_xPortTaskDeleteSettled( TaskHandle_t xTask,
                                               uint32_t ulSerial,
                                               uint32_t ulParentSerial,
                                               TickType_t xSettleTicks ) PRIVILEGED_FUNCTION;

/**
 * @brief One task created by the task with serial @p ulParentSerial that a delete may still claim.
 *
 * The search half of deleting a task's whole lineage: the caller deletes what this returns, hands the
 * dead task's children to the lineage's root with vPortReparentChildren(), and asks again until NULL.
 * Serials are never reused, so the children of a task already gone are still recognised by its serial.
 *
 * Skipped: a task marked for deletion (PENDING or CLAIMED) -- it is on its way out, and offering it
 * again would only spend another settle budget on it -- and a privileged task while the calling task
 * is unprivileged, which MPU_xPortTaskDeleteSettled() would refuse.
 *
 * @param ulParentSerial The creator's serial; 0 finds nothing.
 * @param pulSerial Out, when a task is found: its serial, for MPU_xPortTaskDeleteSettled().
 *
 * @return The task's external handle, or NULL.
 *
 * @note Privileged callers only. One walk of the kernel object pool in a critical section.
 */
        TaskHandle_t MPU_xPortTaskFindChild( uint32_t ulParentSerial,
                                             uint32_t * pulSerial ) PRIVILEGED_FUNCTION;

    #endif /* INCLUDE_vTaskDelete */

    #if ( portKERNEL_OBJECT_POOL_STATS == 1 )

/**
 * @brief Reports how many of the configPROTECTED_KERNEL_OBJECT_POOL_SIZE kernel object pool slots
 * are in use.
 *
 * Only built with portKERNEL_OBJECT_POOL_STATS set to 1 (portmacro.h). The call samples the pool
 * itself, so *puxPeak is never below *puxUsed.
 *
 * @param puxUsed Receives the number of occupied slots now.
 * @param puxPeak Receives the largest number of occupied slots seen since boot. It is sampled when
 *                a kernel object is created and on every call to this function.
 */
        void MPU_vPortGetKernelObjectPoolStats( UBaseType_t * puxUsed,
                                                UBaseType_t * puxPeak ) PRIVILEGED_FUNCTION;

    #endif /* portKERNEL_OBJECT_POOL_STATS */

#else /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

/* No kernel object pool without wrappers v2, so there is nothing to register: task handles are
 * plain TCB pointers and every task is reachable by name. Defined as a no-op macro so callers can
 * stay free of #ifdefs. */
    #define MPU_vPortRegisterKernelTasks()    do {} while( 0 )

/* Task handles are plain TCB pointers without wrappers v2, so resolving one is the identity. */
    #define MPU_xPortResolveTaskHandle( xTask )    ( xTask )

/* Without a pool a task's handle is its TCB, which is all registering it would give. */
    #define MPU_xPortRegisterCreatedTask( xInternalTaskHandle )    ( xInternalTaskHandle )

/* Without wrappers v2 there is no wrapper in front of the kernel API and therefore no buffer check
 * to reach past: the call is the kernel function. */
    #define MPU_uxPortGetSystemState( pxTaskStatusArray, uxArraySize, pulTotalRunTime ) \
    uxTaskGetSystemState( ( pxTaskStatusArray ), ( uxArraySize ), ( pulTotalRunTime ) )

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* MPU_WRAPPERS_SMP_H */
