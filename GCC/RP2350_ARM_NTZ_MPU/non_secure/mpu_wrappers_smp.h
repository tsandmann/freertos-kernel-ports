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
 * Accepts both spellings (pool index and raw TCB pointer -- upstream leaks the latter in places) and
 * returns NULL for anything that is neither.
 */
    TaskHandle_t MPU_xPortResolveTaskHandle( TaskHandle_t xTask ) PRIVILEGED_FUNCTION;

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

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* MPU_WRAPPERS_SMP_H */
