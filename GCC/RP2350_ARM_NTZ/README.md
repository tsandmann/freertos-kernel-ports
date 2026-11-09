## Overview

This directory provides an SMP FreeRTOS-Kernel port that can be used with the Raspberry Pi Pico SDK on RP2350. It supports:

 * Simple CMake INTERFACE libraries, to provide the FreeRTOS-Kernel and also the individual allocator types, without copying code into the user's project.
 * Running the FreeRTOS-Kernel and tasks on either core 0 or core 1, or both.
 * Use of SDK synchronization primitives (such as mutexes, semaphores, queues from pico_sync) between FreeRTOS tasks and code executing on a non FreeRTOS core, or in IRQ handlers.

Note that whilst this SMP version can be run on just a single (either) core, it is probably
more efficient to use the non SMP version in the main FreeRTOS-Kernel branch in that case.

## Using this port

You can copy [FreeRTOS_Kernel_import.cmake](FreeRTOS_Kernel_import.cmake) into your project, and
add the following in your `CMakeLists.txt`:

```cmake
include(FreeRTOS_Kernel_import.cmake)
```

This will locate the FreeRTOS kernel if it is a direct sub-module of your project, or if you provide the
`FREERTOS_KERNEL_PATH` variable in your environment or via `-DFREERTOS_KERNEL_PATH=/path/to/FreeRTOS-Kernel` on the CMake command line.

**NOTE:** If you are using version 1.3.1 or older of the Raspberry Pi Pico SDK then this line must appear before the
`pico_sdk_init()` and will cause FreeRTOS to be included/required in all RP2040 targets in your project. After this SDK
version, you can include the FreeRTOS-Kernel support later in your CMake build (possibly in a subdirectory) and the
FreeRTOS-Kernel support will only apply to those targets which explicitly include FreeRTOS support.

As an alternative to the `import` statement above, you can just add this directory directly via thw following (with
the same placement restrictions related to the Raspberry Pi Pico SDK version above):

```cmake
add_subdirectory(path/to/this/directory FreeRTOS-Kernel)
```
## FreeRTOS configuration for Armv8-M

The following standard FreeRTOS ARM options are required for RP2350"

These three options must be specified as follows, as only RP2040-like FreeRTOS implementation only is supported currently; running in at a single privilege level in the secure statea.

```c
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
```

You can set the following to enable save/restore of FPU state (you should set this is you are using floating point operations)

```c
#define configENABLE_FPU                        1
```

As of right now this is the only value of configMAX_SYSCALL_INTERRUPT_PRIORITY that has been tested

```c
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16
```

## Advanced Configuration

Some additional `config` options are defined [here](include/rp2040_config.h) which control some low level implementation details.

## Known Limitations

- Tickless idle (`configUSE_TICKLESS_IDLE 1`) now compiles and drives the SysTick backend: the
  generic ARMv8-M `vPortSetupTimerInterrupt()` referenced `configSYSTICK_CLOCK_HZ` /
  `configCPU_CLOCK_HZ`, neither of which this port defines, so it previously failed to build. The
  constants are now derived from `clock_get_hz(clk_sys)`, the same source the runtime SysTick LOAD
  uses. Note that under SMP the kernel's own `prvGetExpectedIdleTime()` returns 0 (the idle tasks
  live permanently in the idle-priority ready list), so the kernel never enters the low-power path
  on its own — a consumer must supply an SMP-aware expected-idle-time and call
  `portSUPPRESS_TICKS_AND_SLEEP()` from an idle hook itself. `vPortSuppressTicksAndSleep()` returns
  immediately when called on a non-tick core, and is `__attribute__((weak))` so a consumer can
  replace the SysTick backend with its own (e.g. a free-running hardware timer) without a further
  port change. Note the ordering constraint any such replacement inherits: interrupts must stay
  masked from the `wfi` until `vTaskStepTick()` has accounted the suppressed ticks. An ISR taken
  before that point reads an `xTickCount` still frozen at the start of the sleep, which silently
  corrupts every `...FromISR()` timestamp it takes — most visibly `xTimerResetFromISR()`, whose
  command time the daemon compares against the timer period in `prvInsertTimerInActiveList()`: a
  stale-by-one-period command is taken for one that expired while queued, and the callback runs
  immediately instead of after the period. This port drops the brief unmask upstream has after the
  `wfi` for exactly that reason
- The `pico_sync` interop parks waiting tasks on a direct task notification, using
  `configPICO_SYNC_WAIT_LISTS_PER_LOCK` wait lists per spin lock (default 4), one of which a
  hash of the primitive's address selects. The index is `configPICO_SYNC_NOTIFY_INDEX` (see
  [include/rp2040_config.h](include/rp2040_config.h)); it defaults to the last entry of the
  notification array and must not be used for anything else on a task that can block in an
  SDK synchronisation primitive — which in practice means any task, as `malloc` and stdio
  can reach one. Size `configTASK_NOTIFICATION_ARRAY_ENTRIES` accordingly
- There is no TrustZone version
- There is no support for enabling MPU for user/handler mode within FreeRTOS
