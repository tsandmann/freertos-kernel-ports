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
 * every handle-returning wrapper: xTaskGetHandle( "IDLE0" ) comes back NULL rather than as a handle.
 *
 * That failure is worse than a missing feature, because NULL is a meaningful task handle -- it means
 * "the calling task". Code along the lines of
 *
 *     vTaskCoreAffinitySet( xTaskGetHandle( "IDLE0" ), 1 );
 *
 * therefore does not fail; it silently pins the caller instead of the idle task.
 *
 * Call this once from a privileged context after the scheduler has started (the idle and timer tasks
 * do not exist before that) and before the first attempt to look one of those tasks up by name.
 * Calling it more than once is harmless -- already registered tasks are skipped.
 */
    void MPU_vPortRegisterKernelTasks( void ) PRIVILEGED_FUNCTION;

#else /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

/* No kernel object pool without wrappers v2, so there is nothing to register: task handles are
 * plain TCB pointers and every task is reachable by name. Defined as a no-op macro so callers can
 * stay free of #ifdefs. */
    #define MPU_vPortRegisterKernelTasks()    do {} while( 0 )

#endif /* ( configENABLE_MPU == 1 ) && ( configUSE_MPU_WRAPPERS_V1 == 0 ) */

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* MPU_WRAPPERS_SMP_H */
