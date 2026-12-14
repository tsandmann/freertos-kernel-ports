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
 * The kernel's hot path in SRAM -- PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM (library.cmake).
 * ====================================================================================
 *
 * Under this port all privileged code sits in flash and runs through the 16 KB XIP cache. Every
 * PRIVILEGED_FUNCTION of an object shares one input section, so the linker cannot order the hot
 * functions of tasks.c apart from its cold ones, and a blocking hand-off between two tasks misses the
 * cache on the scheduler, the critical sections, the notifications and the pico_sync interop alike.
 * The marked functions go to `.time_critical.freertos.<name>` instead, which the SDK's linker
 * scripts -- and any MPU layout built on them -- place in SRAM: about 9.5 KB that the hand-off then
 * runs from without a single cache miss.
 *
 * What stays in flash on purpose: the system call boundary. vSystemCallEnter(), ulSystemCallExit(),
 * vRequestSystemCallExit(), vPortSVCHandler_C() and the buffer checks the wrappers call stay
 * PRIVILEGED_FUNCTION. SRAM code lies in no MPU region, so an unprivileged task cannot write it, but
 * privileged code and DMA can, and the checks cost nothing measurable where they are.
 *
 * port.c marks its functions directly, portasm.h the context switch (PendSV_Handler()). The kernel's
 * tasks.c and list.c cannot be edited, so with the option on library.cmake compiles them through
 * tasks_mpu.c and list_mpu.c, which re-declare the hot functions with the section before including
 * the original source; mpu_wrappers_v2_smp.c does the same for the two notification system calls of
 * the upstream wrappers. Consumer code on the same path -- application system calls, the TLS hooks
 * the context switch calls -- uses the same macros, so the one option moves the whole path.
 *
 * portHOT_FUNCTION( name )             for a function without PRIVILEGED_FUNCTION.
 * portPRIVILEGED_HOT_FUNCTION( name )  for a function that is PRIVILEGED_FUNCTION when the option is
 *                                      off.
 */

#ifndef PORT_HOT_PATH_H
#define PORT_HOT_PATH_H

#ifndef PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM
    #error "PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM is not defined -- library.cmake of this port must set it."
#endif

#if ( PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM == 1 )
    #define portHOT_FUNCTION( name )               __attribute__( ( section( ".time_critical.freertos." #name ) ) )
    #define portPRIVILEGED_HOT_FUNCTION( name )    portHOT_FUNCTION( name )
#else
    #define portHOT_FUNCTION( name )
    #define portPRIVILEGED_HOT_FUNCTION( name )    PRIVILEGED_FUNCTION
#endif

/* For tasks_mpu.c and list_mpu.c, which include a kernel source by the absolute path library.cmake
 * passes as a define -- the idiom of PORT_MPU_WRAPPERS_V2_SOURCE in mpu_wrappers_v2_smp.c. */
#define portHOT_PATH_STRINGIFY_( x )    #x
#define portHOT_PATH_STRINGIFY( x )     portHOT_PATH_STRINGIFY_( x )

#endif /* PORT_HOT_PATH_H */
