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

/*
 * The kernel's tasks.c with its hot path in SRAM -- see port_hot_path.h. Compiled instead of tasks.c
 * when PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM is on (library.cmake).
 *
 * A function that task.h declares PRIVILEGED_FUNCTION cannot be given a second section: GCC keeps the
 * first and warns. So PRIVILEGED_FUNCTION is empty in this translation unit, the hot functions are
 * re-declared with their SRAM section before tasks.c is parsed, and every other function lands in a
 * `.text.<name>` section of this object -- which the consumer's linker script places in privileged
 * flash by object, as it places tasks.c's privileged_functions section. PRIVILEGED_DATA is untouched.
 *
 * The set is the blocking hand-off between two tasks and the context switch: critical sections, the
 * SMP yield, scheduler suspension, notifications, the tick, the task selection and the two lookups
 * the port makes on every switch and system call.
 *
 * MAINTENANCE: on a kernel bump, re-check each signature below against tasks.c and task.h; a mismatch
 * is a compile error, a function that no longer exists a warning for the statics and nothing for the
 * rest.
 */

#ifndef PORT_KERNEL_TASKS_SOURCE
    #error "PORT_KERNEL_TASKS_SOURCE is not defined -- library.cmake of this port must set it."
#endif

#include <stdlib.h>
#include <string.h>

#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#undef PRIVILEGED_FUNCTION
#define PRIVILEGED_FUNCTION
#include "task.h"
#include "port_hot_path.h"

struct tskTaskControlBlock;

/* Critical sections and the SMP yield path. */
#if ( configNUMBER_OF_CORES > 1 )
    void vTaskEnterCritical( void ) portHOT_FUNCTION( vTaskEnterCritical );
    UBaseType_t vTaskEnterCriticalFromISR( void ) portHOT_FUNCTION( vTaskEnterCriticalFromISR );
    void vTaskExitCritical( void ) portHOT_FUNCTION( vTaskExitCritical );
    void vTaskExitCriticalFromISR( UBaseType_t uxSavedInterruptStatus ) portHOT_FUNCTION( vTaskExitCriticalFromISR );
    void vTaskYieldWithinAPI( void ) portHOT_FUNCTION( vTaskYieldWithinAPI );
    static void prvYieldForTask( const struct tskTaskControlBlock * pxTCB ) portHOT_FUNCTION( prvYieldForTask );
    static void prvCheckForRunStateChange( void ) portHOT_FUNCTION( prvCheckForRunStateChange );
#endif

/* Scheduler suspension. */
void vTaskSuspendAll( void ) portHOT_FUNCTION( vTaskSuspendAll );
BaseType_t xTaskResumeAll( void ) portHOT_FUNCTION( xTaskResumeAll );

/* Notifications: the port's pico_sync interop and address wait block and wake through them. */
BaseType_t xTaskGenericNotify( TaskHandle_t xTaskToNotify,
                               UBaseType_t uxIndexToNotify,
                               uint32_t ulValue,
                               eNotifyAction eAction,
                               uint32_t * pulPreviousNotificationValue ) portHOT_FUNCTION( xTaskGenericNotify );
BaseType_t xTaskGenericNotifyFromISR( TaskHandle_t xTaskToNotify,
                                      UBaseType_t uxIndexToNotify,
                                      uint32_t ulValue,
                                      eNotifyAction eAction,
                                      uint32_t * pulPreviousNotificationValue,
                                      BaseType_t * pxHigherPriorityTaskWoken ) portHOT_FUNCTION( xTaskGenericNotifyFromISR );
void vTaskGenericNotifyGiveFromISR( TaskHandle_t xTaskToNotify,
                                    UBaseType_t uxIndexToNotify,
                                    BaseType_t * pxHigherPriorityTaskWoken ) portHOT_FUNCTION( vTaskGenericNotifyGiveFromISR );
uint32_t ulTaskGenericNotifyTake( UBaseType_t uxIndexToWaitOn,
                                  BaseType_t xClearCountOnExit,
                                  TickType_t xTicksToWait ) portHOT_FUNCTION( ulTaskGenericNotifyTake );
uint32_t ulTaskGenericNotifyValueClear( TaskHandle_t xTask,
                                        UBaseType_t uxIndexToClear,
                                        uint32_t ulBitsToClear ) portHOT_FUNCTION( ulTaskGenericNotifyValueClear );

/* Blocking, the tick and the task selection. */
static void prvAddCurrentTaskToDelayedList( TickType_t xTicksToWait,
                                            const BaseType_t xCanBlockIndefinitely ) portHOT_FUNCTION( prvAddCurrentTaskToDelayedList );
BaseType_t xTaskIncrementTick( void ) portHOT_FUNCTION( xTaskIncrementTick );
#if ( configNUMBER_OF_CORES > 1 )
    void vTaskSwitchContext( BaseType_t xCoreID ) portHOT_FUNCTION( vTaskSwitchContext );
    static void prvSelectHighestPriorityTask( BaseType_t xCoreID ) portHOT_FUNCTION( prvSelectHighestPriorityTask );
#else
    void vTaskSwitchContext( void ) portHOT_FUNCTION( vTaskSwitchContext );
#endif

/* The port's lookups on every context switch and system call. */
TaskHandle_t xTaskGetCurrentTaskHandle( void ) portHOT_FUNCTION( xTaskGetCurrentTaskHandle );
xMPU_SETTINGS * xTaskGetMPUSettings( TaskHandle_t xTask ) portHOT_FUNCTION( xTaskGetMPUSettings );

#include portHOT_PATH_STRINGIFY( PORT_KERNEL_TASKS_SOURCE )
