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
 * The kernel's list.c with the three list operations of every block and wake in SRAM -- the same
 * technique as tasks_mpu.c, see there and port_hot_path.h. Compiled instead of list.c when
 * PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM is on (library.cmake).
 */

#ifndef PORT_KERNEL_LIST_SOURCE
    #error "PORT_KERNEL_LIST_SOURCE is not defined -- library.cmake of this port must set it."
#endif

#include <stdlib.h>

#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "FreeRTOS.h"
#undef PRIVILEGED_FUNCTION
#define PRIVILEGED_FUNCTION
#include "list.h"
#include "port_hot_path.h"

void vListInsert( List_t * const pxList,
                  ListItem_t * const pxNewListItem ) portHOT_FUNCTION( vListInsert );
void vListInsertEnd( List_t * const pxList,
                     ListItem_t * const pxNewListItem ) portHOT_FUNCTION( vListInsertEnd );
UBaseType_t uxListRemove( ListItem_t * const pxItemToRemove ) portHOT_FUNCTION( uxListRemove );

#include portHOT_PATH_STRINGIFY( PORT_KERNEL_LIST_SOURCE )
