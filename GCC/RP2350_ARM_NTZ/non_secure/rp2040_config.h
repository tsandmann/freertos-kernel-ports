/*
 * FreeRTOS Kernel <DEVELOPMENT BRANCH>
 * Copyright (C) 2020 Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * Copyright (c) 2021 Raspberry Pi (Trading) Ltd.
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
 */

#ifndef RP2040_CONFIG_H
#define RP2040_CONFIG_H

/* *INDENT-OFF* */
#ifdef __cplusplus
    extern "C" {
#endif
/* *INDENT-ON* */

/* configUSE_DYNAMIC_EXCEPTION_HANDLERS == 1 means set the exception handlers dynamically on cores
 * that need them in case the user has set up distinct vector table offsets per core
 */
#ifndef configUSE_DYNAMIC_EXCEPTION_HANDLERS
    #if defined( PICO_NO_RAM_VECTOR_TABLE ) && ( PICO_NO_RAM_VECTOR_TABLE == 1 )
        #define configUSE_DYNAMIC_EXCEPTION_HANDLERS    0
    #else
        #define configUSE_DYNAMIC_EXCEPTION_HANDLERS    1
    #endif
#endif

/* configSUPPORT_PICO_SYNC_INTEROP == 1 means that SDK pico_sync
 * sem/mutex/queue etc. will work correctly when called from FreeRTOS tasks
 */
#ifndef configSUPPORT_PICO_SYNC_INTEROP
    #if LIB_PICO_SYNC
        #define configSUPPORT_PICO_SYNC_INTEROP    1
    #endif
#endif

/* configSUPPORT_PICO_SYNC_INTEROP == 1 means that SDK pico_time
 * sleep_ms/sleep_us/sleep_until will work correctly when called from FreeRTOS
 * tasks, and will actually block at the FreeRTOS level
 */
#ifndef configSUPPORT_PICO_TIME_INTEROP
    #if LIB_PICO_TIME
        #define configSUPPORT_PICO_TIME_INTEROP    1
    #endif
#endif

#if ( configNUMBER_OF_CORES > 1 )

/* configTICK_CORE indicates which core should handle the SysTick
 * interrupts */
    #ifndef configTICK_CORE
        #define configTICK_CORE    0
    #endif
#endif

#if (configNUMBER_OF_CORES != 1)
/* This SMP port requires two spin locks, which are claimed from the SDK.
 * the spin lock numbers to be used are defined statically and defaulted here
 * to the values nominally set aside for RTOS by the SDK */
#ifndef configSMP_SPINLOCK_0
    #define configSMP_SPINLOCK_0    PICO_SPINLOCK_ID_OS1
#endif

#ifndef configSMP_SPINLOCK_1
    #define configSMP_SPINLOCK_1    PICO_SPINLOCK_ID_OS2
#endif
#endif

#if ( configSUPPORT_PICO_SYNC_INTEROP == 1 )

/* The pico_sync interop parks waiting tasks on a direct task notification. The index it uses must
 * not be used for anything else on a task that can block in an SDK synchronisation primitive
 * (pico_sync mutexes/semaphores/queues, sleep_*), which in practice means any task at all — pick a
 * free index and size configTASK_NOTIFICATION_ARRAY_ENTRIES accordingly. Defaults to the last
 * entry of the array. */
    #ifndef configPICO_SYNC_NOTIFY_INDEX
        #define configPICO_SYNC_NOTIFY_INDEX    ( configTASK_NOTIFICATION_ARRAY_ENTRIES - 1 )
    #endif

    #if ( configUSE_TASK_NOTIFICATIONS != 1 )
        #error "configSUPPORT_PICO_SYNC_INTEROP requires configUSE_TASK_NOTIFICATIONS"
    #endif

    #if ( configPICO_SYNC_NOTIFY_INDEX >= configTASK_NOTIFICATION_ARRAY_ENTRIES )
        #error "configPICO_SYNC_NOTIFY_INDEX is outside configTASK_NOTIFICATION_ARRAY_ENTRIES"
    #endif

/* The interop's wait lists per hardware spin lock. A waiter goes on the list a hash of its
 * primitive's lock_core address selects, and a notify walks only that list -- with the SDK's spin
 * lock held and interrupts disabled. More lists shorten that walk where unrelated primitives share
 * a striped spin lock; each costs one pointer per spin lock (NUM_SPIN_LOCKS of them). */
    #ifndef configPICO_SYNC_WAIT_LISTS_PER_LOCK
        #define configPICO_SYNC_WAIT_LISTS_PER_LOCK    4
    #endif

#endif /* configSUPPORT_PICO_SYNC_INTEROP */

/* *INDENT-OFF* */
#ifdef __cplusplus
    }
#endif
/* *INDENT-ON* */

#endif /* ifndef RP2040_CONFIG_H */
