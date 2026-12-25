## Overview

This directory is the **MPU variant** of the RP2350 SMP port in the sibling directory
[`RP2350_ARM_NTZ`](../RP2350_ARM_NTZ). It is a fork, not a wrapper: the non-MPU port stays the
default and is unaffected by anything here, and an upstream merge has to be carried into both
directories.

What differs from the sibling port:

 * `portasm.c`: the `configENABLE_MPU == 1` branch of `vRestoreContextOfFirstTask()` and
   `PendSV_Handler()` is SMP-aware. Upstream reads `pxCurrentTCB`, which does not exist under
   `configNUMBER_OF_CORES > 1`; both now index `pxCurrentTCBs[]` by the CPUID, and
   `vTaskSwitchContext()` is called with the core number in `r0`. Same literal-pool pattern the
   non-MPU branch already used.
 * `portasm.c` / `portmacrocommon.h` / `port.c`: the DCP (double coprocessor) accumulator is saved
   and restored in the MPU branch too. The non-MPU branch keeps it on the task stack; the MPU branch
   stores the context in the TCB, so the six words are appended to `MAX_CONTEXT_SIZE`
   (`portDCP_CONTEXT_SIZE`) and written between the task's `r4-r11` and the hardware-saved frame.
   Without this every context switch corrupts in-flight `double` arithmetic.
 * `portmacro.h`: in an MPU build `ulPortSetInterruptMaskInline()` / `vPortClearInterruptMaskInline()`
   are inlined only in units that define `MPU_WRAPPERS_INCLUDED_FROM_API_FILE` while they include the
   kernel headers, i.e. the kernel's and the port's own, whose code lies in privileged flash. Every
   other unit calls the out-of-line `ulSetInterruptMask()` / `vClearInterruptMask()` from `portasm.c`
   in the `privileged_functions` section: the hardware ignores an unprivileged `msr basepri` without a
   fault, while the call faults. A consumer unit that defines the macro must never run unprivileged.
 * `portasm.c`: `PendSV_Handler()` skips the MPU reprogramming when `vTaskSwitchContext()` hands
   back the task that was just switched out -- the MPU still holds its regions.
 * `portmacrocommon.h` / `port.c` / `portasm.c`: **the region layout**. Fixed regions 0-3
   (`prvSetupMPU()`): syscall plus unprivileged flash, the Non-secure SIO mirror, privileged SRAM,
   and the read-only RAM below; then the task's stack as region 4 and three configurable regions
   5-7. The stack region sits at a multiple of four so that it and the configurable regions are one
   block in the TCB and one `MPU_RBAR_A1..A3` alias burst in both restore paths -- the alias index
   replaces the low two bits of `MPU_RNR`, so a burst from any other RNR overwrites fixed regions.
 * `portmacrocommon.h` / `port.c` / `portasm.c`: **read-only RAM for every task**, opt-in through
   `configENABLE_UNPRIVILEGED_READ_ONLY_RAM`. Fixed region 3 covers
   `__unprivileged_ro_ram_start__ .. __unprivileged_ro_ram_end__` (the last byte; an empty run
   leaves it disabled) read only for both privilege levels, for state that unprivileged code reads
   and that no task may write. Armv8-M has no "privileged write, unprivileged read" encoding, so the
   RAM is written only with the MPU off: both restore paths call the consumer's
   `vApplicationUnprivilegedReadOnlyRamHook()` after programming the incoming task's regions and
   before enabling the MPU -- at the first task on each core and on every switch to a different task.
   Handler mode, interrupts enabled, no access to the MPU; it has to stay a handful of stores.
 * `port.c` / `portmacro.h`: `vApplicationInvalidSVCHook()` -- called from the `default:` branch of
   `vPortSVCHandler_C()` with the SVC number and the caller's PC. The weak default in `port.c` does
   nothing; a consumer overrides it to make a stray SVC loud in a release build, where
   `configASSERT()` is empty.
 * `portmacro.h`: no `portSTACK_LIMIT_PADDING`. The DCP words live in the TCB (above), and
   `stack_macros.h` compiles the kernel's stack check out for every MPU port.
 * `portmacro.h`: `portSIO_BASE` -- the base address `portasm.c` reads the CPUID from. Defaults to
   the secure `SIO_BASE`; a Non-secure build would point it at `SIO_NONSEC_BASE`.
 * `portmacro.h` / `port.c`: `portCLEAN_UP_TCB()` -- `prvDeleteTCB()`'s first action, the one
   moment at which a task is provably gone (for a self-deleted task it runs in the idle task). It
   runs the pico_sync cleanup (`vPortSyncCleanUpTask()`), the port's own halves (settings unlink,
   system call stack), and last the consumer hook
   `vPortCleanUpTCB( pxTCB, pxTCB->xMPUSettings.ulTaskSerial, pxTCB->pvThreadLocalStoragePointers, xPrivileged )`
   -- the TLS argument is NULL without TLS slots, `xPrivileged` is `portTASK_IS_PRIVILEGED_FLAG`,
   which only task creation writes. The TCB is the internal handle, not the pool index the wrappers
   take; the serial is the identity that is never reissued. The non-MPU port calls the same hook with
   a serial of 0 and `pdTRUE`. The weak default in `port.c` does nothing; a consumer overrides it to
   release what it holds on behalf of a dying task. `portmacro.h` also carries the marker
   `portCLEAN_UP_TCB_HOOK`, because `#ifdef portCLEAN_UP_TCB` discriminates nothing: `FreeRTOS.h`
   defines that macro as a no-op in every build where no port did.
 * `port.c`: `vPortStoreTaskMPUSettings()` skips a task's own stack region when one of the task's
   configurable regions already covers the stack with read/write access
   (`prvStackIsCoveredByTaskRegion()`). Upstream knows only one such case -- a stack inside the
   privileged SRAM region -- and skips it for exactly the same reason: overlapping MPU regions are
   UNPREDICTABLE on Armv8-M. The general case is not exotic here but the norm. FreeRTOS allocates
   task stacks with `pvPortMallocStack()`, which without `configSTACK_ALLOCATION_FROM_SEPARATE_HEAP`
   is `pvPortMalloc()`, i.e. the shared C heap -- and that heap is precisely the region an
   unprivileged task has to be given, because the application's working state lives there. Note what
   it costs: while a stack sits inside a shared region it is writable by every task holding that
   region, so stacks are not isolated from one another. The framework's
   `PICO_FRTOS_MPU_STACK_ARENA` moves task stacks out of the heap, at which point each one gets its
   region back. Full rationale in `pico-frtos/docs/mpu-port.md`.
 * `mpu_wrappers_v2_smp.c` / `mpu_wrappers_smp.h`: `MPU_xPortResolveTaskHandle()` -- the handle
   resolver the file already used internally, now exported. Under wrappers v2 a task handle that
   crossed an `MPU_<API>()` boundary is an index into `xKernelObjectPool`, and privileged code that
   reaches past the wrapper layer has to convert it back. `xTaskGetMPUSettings()` is the case that
   asked for it: handed a pool index it dereferences a small integer and returns nonsense rather
   than failing.
 * `portmacrocommon.h` / `port.c` / `portasm.c`: an **application system call window**. The kernel's
   own system calls occupy SVC numbers 0 to `NUM_SYSTEM_CALLS - 1` and this port's occupy 128
   upwards, leaving a free window in between; `portFIRST_APP_SYSTEM_CALL` and
   `portNUM_APP_SYSTEM_CALLS` lend it to the application. `SVC_Handler` compares against
   `portLAST_APP_SYSTEM_CALL + 1` instead of `NUM_SYSTEM_CALLS`, and `vSystemCallEnter()` picks
   `uxAppSystemCallImplementations[]` instead of `uxSystemCallImplementations[]` for a number in that
   window. Everything else -- the entry point check against `__syscalls_flash_*`, the system call
   stack, the privilege raise, the exit through `vRequestSystemCallExit` -- is upstream's, unchanged.
   The port supplies only the mechanism; the table has a weak all-zeros default here, and a zero
   entry is rejected by the check upstream already applies to a disabled kernel API. What forced it:
   picolibc's heap bookkeeping sits in `privileged_data`, so an unprivileged task cannot call
   `malloc()`/`free()` without a privilege boundary, and libstdc++ calls `free()` at the exit of
   every `std::thread`. The application side lives in `pico-frtos/pico-utils/pico/mpu_syscalls.c`;
   full rationale in `pico-frtos/docs/mpu-syscalls.md`. The port's own SVC numbers started at 100
   and were moved to 128 once the framework had filled all thirty slots the smaller gap left; they
   are referred to symbolically everywhere, so widening the window is exactly that one edit.
 * `port.c` / `portmacrocommon.h`: `vPortGetCurrentTaskMPURegions()` -- the inverse of
   `vPortStoreTaskMPUSettings()`, which keeps no copy of the `MemoryRegion_t` table it encodes into
   RBAR/RLAR pairs. A task that has to give a new task the regions it holds itself has nothing to
   pass to `xTaskCreateRestricted()` without it, which is what an unprivileged task creating a child
   needs; the round trip is exact because both directions use the same masks. The stack region is
   deliberately not reported -- it describes the *parent's* stack.
 * `port.c`: `xPortIsAuthorizedToAccessBuffer()` also grants **read-only access to the unprivileged
   flash**. Upstream walks the calling task's own `xRegionsSettings[]` and nothing else, so it never
   sees the regions `prvSetupMPU()` programs globally -- one of which is read-only *for both
   privilege levels* and covers `.rodata`. Refusing a pointer into it is a false negative: the
   caller can copy the same bytes into its own buffer and pass that, so the check buys a copy rather
   than isolation, and whether a `const` argument arrives as the caller's pointer or as a copy can
   depend on the workload. Read requests only, the unprivileged range only (privileged flash stays
   refused, or a syscall that copies a buffer out would disclose privileged code), and the
   0x10000000 mapping only. It runs after the region loop, so a buffer in the task's own stack or
   heap pays nothing.
 * `mpu_wrappers_v2_smp.c` / `mpu_wrappers_smp.h` (**new files, no upstream counterpart**): the MPU
   wrappers for the SMP task API. FreeRTOS V11.3.0 added `xTaskCreateAffinitySet()`,
   `vTaskCoreAffinitySet()` and `vTaskCoreAffinityGet()` without extending the MPU wrapper layer --
   neither `mpu_wrappers.h` nor `mpu_wrappers_v2.c` mentions them, nor the two restricted
   `AffinitySet` forms `task.h` declares alongside them, and neither contains a single
   occurrence of `configNUMBER_OF_CORES`. Under `configUSE_MPU_WRAPPERS_V1 == 0` a task created
   through those entry points therefore never enters `xKernelObjectPool`, and every wrapper that has
   to map its TCB back to an external handle returns NULL -- `xTaskGetCurrentTaskHandle()` included.
   The file `#include`s the upstream `mpu_wrappers_v2.c` to reach its `static` pool helpers and
   appends the six missing wrappers -- the four above plus `xTaskCreateRestrictedAffinitySet()` and
   `xTaskCreateRestrictedStaticAffinitySet()`, the pair an unprivileged task pinned to a core is
   created through -- a resolver that also accepts the internal handles upstream leaks out of
   `uxTaskGetSystemState()`, and `MPU_vPortRegisterKernelTasks()` for the kernel's own idle and timer
   tasks. Full analysis in the file header.
 * `mpu_wrappers_v2_smp.c`: unless `portFORCE_TASK_PRIVILEGE` is 0, the task-creation wrappers OR
   `portPRIVILEGE_BIT` into `uxPriority`. Neither the pico-sdk nor the lwIP it vendors knows that
   bit, and both create tasks: `MPU_xTaskCreate()` *rejects* the missing bit (lwIP's
   `sys_thread_new()` then panics with "task creation failed") while `MPU_xTaskCreateStatic()` does
   not check it and creates an unprivileged task that faults on its first global. Forcing has to
   happen in the wrapper, not in `pxPortInitialiseStack()`, which runs only after the rejection.
   `xTaskCreateRestricted[Static]()` is deliberately left alone -- it neither checks nor forces the
   bit, and it is the only entry point taking a MemoryRegion_t table, so unprivileged tasks go
   through it and do not need this switch turned off. Set the macro to 0 only if omitting the bit in
   a plain `xTaskCreate()` should mean "unprivileged"; every SDK task above then loses privilege too.
 * `mpu_wrappers_v2_smp.c`: the four privileged task-creation wrappers (`MPU_xTaskCreate()`,
   `MPU_xTaskCreateStatic()` and their `AffinitySet` forms) create with the scheduler suspended and
   store the pool slot before resuming it. Upstream stores it after the create returns, so a task the
   scheduler starts at once -- a higher priority one on the creator's core, or one the other core
   picks up -- runs before its slot exists and gets NULL from `xTaskGetCurrentTaskHandle()`.
 * `mpu_wrappers_v2_smp.c` / `mpu_wrappers_smp.h` / `port.c` / `portmacrocommon.h`: **a create in two
   halves, and work a delete may not cut off**. `MPU_xPortRegisterCreatedTask()` is the second half of
   `MPU_xTaskCreateRestricted()` -- pool slot and the task's access to itself -- for privileged code
   that creates through the raw kernel API and registers the task only once it has finished with it;
   until then no external handle names the task, so no delete and no lineage search reaches it. With
   the scheduler suspended across the whole create, on SMP the task lock is held for all of it and
   the other core spins for it with interrupts masked. `vPortTaskEnterNoDeleteSection()` /
   `vPortTaskLeaveNoDeleteSection()` (nesting, `xMPU_SETTINGS::ulNoDeleteDepth`) bracket privileged
   work that would leave something behind if its task died halfway: `MPU_xPortTaskDeleteSettled()`
   treats a task inside the bracket like one inside an application system call -- marks it, kicks
   it, reports it busy -- and the task deletes itself where its outermost bracket ends, or at an
   outermost enter that finds the mark. `MPU_vTaskDelete()` on another task's handle does not wait,
   as upstream's does not.
 * `mpu_wrappers_v2_smp.c`: a replacement for `MPU_xTimerDelete()`, which FreeRTOS V11.3.1 added.
   Upstream frees the timer's pool slot as soon as the delete command is queued. The timer daemon,
   though, handles expired timers before it drains its queue, so a timer that expires in between
   reaches `MPU_TimerCallback()` with a handle the pool no longer holds: `configASSERT( lIndex != -1 )`,
   or a call through `xKernelObjectPool[ -1 ]` without assertions. The pico-sdk's
   `async_context_freertos_deinit()` deletes an armed timer without stopping it and is exposed to this.
   The replacement queues a pended function call behind the delete that frees the slot in the daemon.
   If that call does not fit into the queue, it falls back to upstream's immediate free.
 * `portmacro.h` / `mpu_wrappers_v2_smp.c` / `mpu_wrappers_smp.h`: **kernel object pool statistics**,
   off unless `FreeRTOSConfig.h` sets `portKERNEL_OBJECT_POOL_STATS` to 1. The creation trace hooks (`traceTASK_CREATE`,
   `traceQUEUE_CREATE`, `traceTIMER_CREATE`, `traceEVENT_GROUP_CREATE`, `traceSTREAM_BUFFER_CREATE`)
   sample `xKernelObjectPool`. `MPU_vPortGetKernelObjectPoolStats()` reports the slots in use and the
   peak since boot, which is the figure `configPROTECTED_KERNEL_OBJECT_POOL_SIZE` is chosen by. The
   count cannot sit where a slot is taken: `MPU_GetFreeIndexInKernelObjectPool()` is `static` upstream
   and cannot be renamed apart from its call sites. A hook the application's config already defines
   is left alone.
 * `portmacro.h`: redirects the four SMP task API names to their `MPU_` counterparts -- what
   `mpu_wrappers.h` does for every other API and omits for these.
 * `library.cmake`: compiles `mpu_wrappers_v2_asm.c` and, **instead of**
   `FreeRTOS-Kernel/portable/Common/mpu_wrappers_v2.c`, the file `mpu_wrappers_v2_smp.c` (compiling
   both is a duplicate-symbol link error). Defines `PICO_FRTOS_MPU=1` and passes the upstream
   wrapper's path as `PORT_MPU_WRAPPERS_V2_SOURCE`.
 * `port_hot_path.h` / `tasks_mpu.c` / `list_mpu.c` / `port.c` / `portasm.h` /
   `mpu_wrappers_v2_smp.c` / `library.cmake`: **the kernel's hand-off path in SRAM**, the CMake
   option `PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM` (default ON). All privileged code otherwise runs
   from flash through the XIP cache, and every `PRIVILEGED_FUNCTION` of an object shares one input
   section, so no linker script can keep the hot functions apart from the cold ones. The critical
   sections, the SMP yield, scheduler suspension, notifications, the tick, the task selection, the
   three list operations, the context switch (`PendSV_Handler()`), the two notification system
   calls of an unprivileged hand-off (`MPU_xTaskGenericNotifyImpl()`,
   `MPU_ulTaskGenericNotifyTakeImpl()`) and the port's pico_sync interop, address wait and doorbell
   go to `.time_critical.freertos.<name>` sections instead, which the pico-sdk's linker scripts
   place in SRAM -- about 9.5 KB. `port.c` marks its functions directly (`portHOT_FUNCTION()`,
   `portPRIVILEGED_HOT_FUNCTION()`), `portasm.h` the context switch; the kernel's `tasks.c` and
   `list.c` are compiled through `tasks_mpu.c` and `list_mpu.c`, which make `PRIVILEGED_FUNCTION`
   empty, re-declare the hot functions with their section and include the original source
   (`PORT_KERNEL_TASKS_SOURCE`, `PORT_KERNEL_LIST_SOURCE`); `mpu_wrappers_v2_smp.c` does the same
   around its include of the upstream wrappers. Their cold functions then arrive as `.text.<name>`
   of those objects, which the linker script must place in privileged flash like the original
   objects. A consumer whose own code runs on the path -- application system calls, the TLS hooks
   -- marks it with the same two macros. The system call boundary -- `vSystemCallEnter()`,
   `ulSystemCallExit()`, `vRequestSystemCallExit()`, `vPortSVCHandler_C()` and the buffer checks --
   stays `PRIVILEGED_FUNCTION`: SRAM code lies in no MPU region, so unprivileged tasks cannot write
   it, but privileged code and DMA can. OFF compiles the kernel sources directly.

The linker script needs to export `__privileged_functions_start__/_end__`,
`__syscalls_flash_start__/_end__`, `__unprivileged_flash_start__/_end__` and
`__privileged_sram_start__/_end__`, with `configENABLE_UNPRIVILEGED_READ_ONLY_RAM` also
`__unprivileged_ro_ram_start__/_end__`; `pico-framework/linker/mpu/` in pico-frtos provides them as
pico-sdk linker-script overrides. See `pico-frtos/docs/mpu-port.md`.

Everything below applies to both ports.

It supports:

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

For this MPU variant they must be specified as follows -- everything runs in the secure state, at
two privilege levels:

```c
#define configENABLE_MPU                        1
#define configUSE_MPU_WRAPPERS_V1               0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
/* Cortex-M33: 8 regions, 4 of them fixed by prvSetupMPU(), 1 for the task's stack, 3 configurable per task. */
#define configTOTAL_MPU_REGIONS                 8
#define configSYSTEM_CALL_STACK_SIZE            128
#define configPROTECTED_KERNEL_OBJECT_POOL_SIZE 64
```

(The sibling non-MPU port requires `configENABLE_MPU 0` instead.)

`configSYSTEM_CALL_STACK_SIZE` is the default only. An unprivileged task's system call stack is
allocated when it is created, with the size its creator set through
`ulPortSetChildSystemCallStackWords()` (`portmacrocommon.h`), 0 meaning the default; a privileged task
has none.

Every task also carries a priority ceiling for the tasks it creates on its own behalf
(`xMPU_SETTINGS::ulPriorityCeiling`, read with `ulPortGetPriorityCeiling()`), stamped at creation from
the value its creator set through `ulPortSetChildPriorityCeiling()` and written by nothing afterwards.
The port only carries the number; the consumer decides what it allows.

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
- With `configPICO_ADDRESS_WAIT_NOTIFY_INDEX` defined (wrappers v2 and the access control list
  required), the port provides an address wait: `vPortAddressWaitPrepare()`,
  `xPortAddressWaitBlock()` and `uxPortAddressWake()` (`portmacrocommon.h`). A task records the
  address it waits on in its own `xMPU_SETTINGS`, compares the value itself and sleeps on a direct
  task notification at that index; a wake walks the list of every task's settings. No waiter list
  and no node on any stack, so it serves privileged and unprivileged waiters alike, and the address
  is never dereferenced. The index is reserved on every task like the `pico_sync` one and must
  differ from it; set the `pico_sync` index explicitly then, since its default is the last entry. A
  settle delete (`MPU_xPortTaskDeleteSettled()`) ends an address wait of its target, and a wake
  skips a task already claimed for deletion. A prepare may name a `PortAddressWaitCounter_t`: the
  port counts the task in until it leaves the waiter list again -- after its block, at its next
  prepare, or when it is deleted -- and copies the count to a mirror for readers that may not read the
  counter itself, so a caller can skip a wake when nobody waits
- `xPortIsAuthorizedToAccessBuffer()` refuses a buffer of length 0 for an unprivileged task
  (`ulBufferLength - 1` wraps). Upstream behaviour; a system call that allows an empty transfer has
  to skip the check for it
- There is no TrustZone version
- `configUSE_MPU_WRAPPERS_V1 1` is untested here; the fork was written for the v2 wrappers
- Only `configTOTAL_MPU_REGIONS 8` is exercised. The 16-region path in `portasm.c` is upstream code
  and compiles, but the RP2350's Cortex-M33 is configured with 8 regions
