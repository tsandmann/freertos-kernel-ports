# Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
#
# SPDX-License-Identifier: BSD-3-Clause

# Called after the Raspberry Pi Pico SDK has been initialized to add our libraries

# The kernel's hot path -- the blocking hand-off between two tasks and the context switch -- in SRAM
# instead of privileged flash, where every privileged function of an object shares one input section
# and the XIP cache misses on it. About 9.5 KB of SRAM. The system call boundary stays in flash. tasks.c
# and list.c are then compiled through tasks_mpu.c and list_mpu.c, port.c marks its own functions;
# see non_secure/port_hot_path.h.
option(PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM "MPU port: run the kernel's hand-off and context-switch path from SRAM" ON)
if(PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM)
    set(_port_kernel_tasks_source ${CMAKE_CURRENT_LIST_DIR}/non_secure/tasks_mpu.c)
    set(_port_kernel_list_source ${CMAKE_CURRENT_LIST_DIR}/non_secure/list_mpu.c)
    set(_port_kernel_hot_path_in_ram 1)
else()
    set(_port_kernel_tasks_source ${FREERTOS_KERNEL_PATH}/tasks.c)
    set(_port_kernel_list_source ${FREERTOS_KERNEL_PATH}/list.c)
    set(_port_kernel_hot_path_in_ram 0)
endif()

add_library(FreeRTOS-Kernel-Core INTERFACE)
target_sources(FreeRTOS-Kernel-Core INTERFACE
        ${FREERTOS_KERNEL_PATH}/croutine.c
        ${FREERTOS_KERNEL_PATH}/event_groups.c
        ${_port_kernel_list_source}
        ${FREERTOS_KERNEL_PATH}/queue.c
        ${FREERTOS_KERNEL_PATH}/stream_buffer.c
        ${_port_kernel_tasks_source}
        ${FREERTOS_KERNEL_PATH}/timers.c
        )
target_include_directories(FreeRTOS-Kernel-Core INTERFACE ${FREERTOS_KERNEL_PATH}/include)

if (PICO_SDK_VERSION_STRING VERSION_GREATER_EQUAL "1.3.2")
    target_compile_definitions(FreeRTOS-Kernel-Core INTERFACE
            PICO_CONFIG_RTOS_ADAPTER_HEADER=${CMAKE_CURRENT_LIST_DIR}/non_secure/freertos_sdk_config.h)
endif()

add_library(FreeRTOS-Kernel INTERFACE)
# MPU variant of the RP2350 SMP port. Beyond port.c/portasm.c this needs the two halves of the
# MPU wrappers: mpu_wrappers_v2.c holds the C wrappers that demote/promote privilege around every
# kernel entry point, mpu_wrappers_v2_asm.c the naked SVC trampolines they are reached through.
# Both are required -- with configUSE_MPU_WRAPPERS_V1 == 0 every public API name is redirected to
# its MPU_ counterpart by mpu_wrappers.h, so leaving them out is an undefined-reference link error
# rather than a silent downgrade. Same file list as the kernel's own GCC_ARM_CM33_NTZ_NONSECURE
# port in FreeRTOS-Kernel/portable/CMakeLists.txt.
target_sources(FreeRTOS-Kernel INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/non_secure/port.c
        ${CMAKE_CURRENT_LIST_DIR}/non_secure/portasm.c
        ${CMAKE_CURRENT_LIST_DIR}/non_secure/mpu_wrappers_v2_asm.c
        # NOT ${FREERTOS_KERNEL_PATH}/portable/Common/mpu_wrappers_v2.c: mpu_wrappers_v2_smp.c
        # #includes that file and appends the SMP task-API wrappers upstream never wrote (see its
        # header comment). Adding the upstream file here as well is a duplicate-symbol link error.
        ${CMAKE_CURRENT_LIST_DIR}/non_secure/mpu_wrappers_v2_smp.c
)

target_include_directories(FreeRTOS-Kernel INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/non_secure
        ${FREERTOS_CONFIG_FILE_DIRECTORY})

target_link_libraries(FreeRTOS-Kernel INTERFACE
        FreeRTOS-Kernel-Core
        pico_base_headers
        hardware_clocks
        hardware_exception
        pico_multicore
)

target_compile_definitions(FreeRTOS-Kernel INTERFACE
        LIB_FREERTOS_KERNEL=1
        FREE_RTOS_KERNEL_SMP=1
        # Marker for consumers (and for pico_framework.cmake, which sets the matching
        # configENABLE_MPU/configUSE_MPU_WRAPPERS_V1 in FreeRTOSConfig.h). The kernel config itself
        # stays in FreeRTOSConfig.h -- defining it from two places is how the two get out of step.
        PICO_FRTOS_MPU=1
        # Absolute path to the kernel's mpu_wrappers_v2.c for the #include in mpu_wrappers_v2_smp.c.
        # Passed as a define rather than an include directory so the kernel root stays off the
        # search path; same idiom as PICO_CONFIG_RTOS_ADAPTER_HEADER above.
        PORT_MPU_WRAPPERS_V2_SOURCE=${FREERTOS_KERNEL_PATH}/portable/Common/mpu_wrappers_v2.c
        # The hot path switch above, for port_hot_path.h, and the kernel sources tasks_mpu.c and
        # list_mpu.c include -- the same idiom again.
        PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM=${_port_kernel_hot_path_in_ram}
        PORT_KERNEL_TASKS_SOURCE=${FREERTOS_KERNEL_PATH}/tasks.c
        PORT_KERNEL_LIST_SOURCE=${FREERTOS_KERNEL_PATH}/list.c
)
unset(_port_kernel_tasks_source)
unset(_port_kernel_list_source)
unset(_port_kernel_hot_path_in_ram)

# LTO vs. inline assembly: the system call layer is reached only from naked __asm bodies --
# mpu_wrappers_v2_asm.c branches to MPU_<API>Impl, portasm.c's SVC_Handler to vSystemCallEnter /
# ulSystemCallExit. GCC's LTO cannot see references made from assembly, so the linker plugin resolves
# those definitions as "defined in IR, referenced from IR only" and GCC is free to give them local
# names. The functions survive; their symbols do not, and the link fails with "undefined reference"
# plus "Unknown destination type (ARM/Thumb)" from every trampoline.
#
# -u tells the linker the symbol is wanted from outside the IR, which flips the plugin's resolution
# and keeps the external name. The list is derived from the wrapper source itself rather than
# written out here, so a kernel update that adds or renames a system call needs no edit.
#
# The regex reads the source text, not the preprocessed result, so it also names system calls whose
# INCLUDE_/configUSE_ switch is off and which therefore have no definition anywhere. Those stay in the
# final image as undefined symbols (three of them in this project). Harmless -- -u only records the
# reference, no code path reaches them -- but worth knowing before `nm` surprises someone.
#
# Cheaper than the alternatives: -fno-lto would have to reach two INTERFACE sources that CMake
# recompiles once per consuming target (14 directories in this project), and __attribute__
# ((externally_visible)) would mean patching the vendored kernel's mpu_wrappers_v2.c.
file(READ ${CMAKE_CURRENT_LIST_DIR}/non_secure/mpu_wrappers_v2_asm.c _mpu_wrappers_asm_source)
string(REGEX MATCHALL "MPU_[A-Za-z0-9_]*Impl" _mpu_asm_referenced_symbols "${_mpu_wrappers_asm_source}")
# The consumer's override of the fast-path hook (portmacrocommon.h) is reached the same way, from the
# unprivileged branch of MPU_xTaskGetCurrentTaskHandle().
list(APPEND _mpu_asm_referenced_symbols vSystemCallEnter ulSystemCallExit xApplicationUnprivilegedGetCurrentTaskHandle)
list(REMOVE_DUPLICATES _mpu_asm_referenced_symbols)
list(TRANSFORM _mpu_asm_referenced_symbols PREPEND "-Wl,-u,")
target_link_options(FreeRTOS-Kernel INTERFACE ${_mpu_asm_referenced_symbols})
unset(_mpu_wrappers_asm_source)
unset(_mpu_asm_referenced_symbols)

add_library(FreeRTOS-Kernel-Static INTERFACE)
target_compile_definitions(FreeRTOS-Kernel-Static INTERFACE
        configSUPPORT_STATIC_ALLOCATION=1
        configKERNEL_PROVIDED_STATIC_MEMORY=1
        )

target_link_libraries(FreeRTOS-Kernel-Static INTERFACE FreeRTOS-Kernel)

add_library(FreeRTOS-Kernel-Heap1 INTERFACE)
target_sources(FreeRTOS-Kernel-Heap1 INTERFACE ${FREERTOS_KERNEL_PATH}/portable/MemMang/heap_1.c)
target_link_libraries(FreeRTOS-Kernel-Heap1 INTERFACE FreeRTOS-Kernel)

add_library(FreeRTOS-Kernel-Heap2 INTERFACE)
target_sources(FreeRTOS-Kernel-Heap2 INTERFACE ${FREERTOS_KERNEL_PATH}/portable/MemMang/heap_2.c)
target_link_libraries(FreeRTOS-Kernel-Heap2 INTERFACE FreeRTOS-Kernel)

add_library(FreeRTOS-Kernel-Heap3 INTERFACE)
target_sources(FreeRTOS-Kernel-Heap3 INTERFACE ${FREERTOS_KERNEL_PATH}/portable/MemMang/heap_3.c)
target_link_libraries(FreeRTOS-Kernel-Heap3 INTERFACE FreeRTOS-Kernel)

add_library(FreeRTOS-Kernel-Heap4 INTERFACE)
target_sources(FreeRTOS-Kernel-Heap4 INTERFACE ${FREERTOS_KERNEL_PATH}/portable/MemMang/heap_4.c)
target_link_libraries(FreeRTOS-Kernel-Heap4 INTERFACE FreeRTOS-Kernel)

add_library(FreeRTOS-Kernel-Heap5 INTERFACE)
target_sources(FreeRTOS-Kernel-Heap5 INTERFACE ${FREERTOS_KERNEL_PATH}/portable/MemMang/heap_5.c)
target_link_libraries(FreeRTOS-Kernel-Heap5 INTERFACE FreeRTOS-Kernel)
