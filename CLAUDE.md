# CLAUDE.md

A **fork of FreeRTOS' Community-Supported-Ports** repo (upstream `FreeRTOS/FreeRTOS-Kernel-Community-Supported-Ports`). `main` tracks upstream unmodified, `rp2350_ntz` carries the plain-port fixes, and the MPU variant plus the later port changes are stacked on top (§ "Commit order"). The consumer pins a commit, not a branch.

It is a **collection of vendored port sources, not a buildable project**: no build, no tests, no CI. A change is only verified by a full LTO build of the consumer.

**Only `GCC/RP2350_ARM_NTZ` and its MPU twin `GCC/RP2350_ARM_NTZ_MPU` are modified.** Do not touch any other port, and do not "fix" one while working on these.

The mechanisms are documented in the source comments of `non_secure/`, the MPU twin's features and configuration in `GCC/RP2350_ARM_NTZ_MPU/README.md`. This file keeps where each change lives, what breaks without it and the traps.

## Conventions

- **Treat everything as vendored.** Prefer the smallest possible diff against upstream; what could live in the consumer should live there. Every line added here is re-applied on the next upstream sync.
- Vendored code keeps FreeRTOS/Amazon formatting and C89-style comments. Do not add a `.clang-format`.
- Fork tags are `<kernel version>_<fork revision>`: a rebase onto a newer upstream bumps the suffix, a kernel-pin move changes the prefix and restarts the suffix.

## The port

Supported are only `configENABLE_TRUSTZONE=0` with `configRUN_FREERTOS_SECURE_ONLY=1`, and `configENABLE_MPU=0` in the plain port, `1` (wrappers v2) in the twin. Requires kernel ≥ V11.2.0 (SMP lock macros take `xCoreID`) and pico-sdk ≥ 2.0.0.

- `non_secure/port.c`, `portasm.c` are the port proper; `portmacro.h`, `portmacrocommon.h`, `portasm.h` and `mpu_wrappers_v2_asm.c` are vendored from the kernel's ARMv8-M port.
- `non_secure/rp2040_config.h` holds the port-level knobs, distinct from the consumer's `FreeRTOSConfig.h`.
- `non_secure/freertos_sdk_config.h` is injected into every SDK TU and makes `pico_sync` and `sleep_*` interoperate with tasks.
- `library.cmake` defines the INTERFACE targets; its kernel source list is the one that counts.

**Wiring**: the consumer sets `FREERTOS_KERNEL_PATH` and `FREERTOS_PORT_PATH`, calls `add_subdirectory(${FREERTOS_PORT_PATH} FreeRTOS-Kernel)` and appends its config directory to `FreeRTOS-Kernel`'s INTERFACE includes. Never rely on the port's own `FREERTOS_KERNEL_PATH` fallback, which assumes the port sits *inside* the kernel tree; the bundled `*_import.cmake` files are unused.

## Plain-port fixes (`rp2350_ntz`, `GCC/RP2350_ARM_NTZ/non_secure/`)

1. **`freertos_sdk_config.h`: `extern "C"` guards** around the SDK-interop hooks. The header reaches *every* TU, and without the guards C++ ones mangle the names and the link fails.
2. **`portasm.c`: `.ltorg` after `SVC_Handler`**, or under whole-image LTO the literal lands out of `ldr` range (*"Error: offset out of range"*).
3. **`port.c`: pico_sync interop on per-lock wait lists and direct task notifications.** Upstream parks waiters on one event group, where a colliding waiter can clear another's bit between its unlock and its wait: with `portMAX_DELAY` the wake is lost for good (symptom: a task on the *suspended* list whose semaphore holds a free permit). No arrangement of a shared bit closes that window. The fork links a stack node into a wait list *under the spin lock the caller tested its condition with* and waits on a notification.
   - A notifier copies the handles out under the lock, notifies with it released (`prvPortSyncNotify()`) and never dereferences a node after publishing it.
   - `configPICO_SYNC_NOTIFY_INDEX` (default: the last array entry) **must be free on every task**, since malloc and stdio can block in an SDK primitive.
   - The ISR path uses `vTaskNotifyGiveIndexedFromISR()`; `xEventGroupSetBitsFromISR()` drops the wake when the timer queue is full.
   - Untested: the `configNUMBER_OF_CORES == 1` cross-core branch.
4. **`portmacro.h`: BASEPRI mask helpers inlined**, because LTO can never inline the `__asm` bodies in `portasm.c`. Two traps:
   - Under SMP the `_FROM_ISR` macros come from `portmacrocommon.h`, included *before* this block; without the `#undef` the change misses `vTaskEnterCritical()`.
   - The new priority must be an `"i"` immediate in its **own output register**. As an `"r"` input it may share the `"=r"` output, and every critical section then runs with interrupts enabled.
5. **`port.c`: the timed pico_sync wait yields only when it did not block.** Saves a PendSV round trip, not a correctness fix.
6. **`port.c`: a notify wakes only waiters on the same primitive** (they record their `lock_core`), because primitives share eight striped spin locks. **`xMoreWaiters` means more *matching* waiters**; counting foreign ones makes the notify loop spin forever. The cross-core path passes `NULL` ("wake all").
7. **`port.c` / `README.md`: `configUSE_TICKLESS_IDLE 1` compiles and drives the SysTick backend**, which stays `__attribute__((weak))` for the consumer to replace. The kernel's `prvGetExpectedIdleTime()` always yields 0 under SMP, so the consumer computes the idle time and calls `portSUPPRESS_TICKS_AND_SLEEP()` from an idle hook.
8. **`port.c` / `portmacro.h`: a task deleted inside a pico_sync wait.** `vPortSyncCleanUpTask()` unlinks its nodes and waits until no notify pass is in flight. That wait stays short only because a pass runs with **PendSV masked** and always notifies through **`vTaskNotifyGiveIndexedFromISR()`**: `xTaskNotifyGive()` would take the task lock and deadlock a cleanup in a suspending task.

## The MPU variant (`GCC/RP2350_ARM_NTZ_MPU`)

A **fork** of the plain port's directory: every upstream merge has to be carried into both.

- **`mpu_wrappers_v2_smp.c`** `#include`s upstream's `mpu_wrappers_v2.c`, whose pool helpers are `static`, and is compiled **instead of** it, so the kernel submodule stays bit-identical to its tag. It adds the wrappers upstream lacks for the SMP task API.
- `MPU_xPortResolveTaskHandle()`, `MPU_uxPortGetSystemState()` and `vPortFreeSystemCallStack()` are for privileged code only: no validation, in no system call table. The last is not a hook a consumer may override.
- **`portFORCE_TASK_PRIVILEGE` stays 1**: the pico-sdk and its lwIP create tasks without `portPRIVILEGE_BIT`. Unprivileged tasks go through `xTaskCreateRestricted[Static]()`, which neither checks nor forces the bit.

### Commit order

The fork is a stack; a rebase onto a newer upstream re-applies it in this order. A step may be several commits. "Both" = it touches the plain port too.

1. `rp2350_ntz`: the eight fixes above.
2. **The MPU variant**: the directory as a fork of the plain port, then SMP wrappers, application system calls, region layout and task lineage, each its own commit.
3. **SVC privilege gate** (upstream PR #1475, V11.3.1), both: privileged-only SVCs only from a PC in privileged flash. A no-op in the plain port, carried to keep the trees diffable. After 2.
4. **Timer delete deferred free, pool statistics**: replaced `MPU_xTimerDelete()`. Needs the V11.3.1 kernel.
5. **Buffer check during an application system call**: `xPortIsAuthorizedToAccessBufferFromWrapper()`, only for the `MPU_<API>Impl` functions. It accepts the caller's system call stack, only inside such a call.
6. **`MPU_uxPortGetSystemState()`**: the task-list snapshot without the buffer check, which would judge a privileged array by the *caller's* rights and return an empty result without an error.
7. **System call stack on demand**. Three details make it safe: `vPortStoreTaskMPUSettings()` allocates only for `xRunPrivileged == pdFALSE` and only when the pointer is NULL, because `vTaskAllocateMPURegions()` re-enters it; `vPortFreeSystemCallStack()` releases it from `portCLEAN_UP_TCB()`; `vSystemCallEnter()` refuses a call without a stack. After 5.
8. **pico_sync interop with a validated spin lock, serial owner ids**: the `…On()` variants take `lock_core` and spin lock separately, so the spin lock is not re-read behind the consumer's validation. The owner id is `ulTaskSerial | 0x80000000`, never reused. The plain port keeps the TCB address, so a task deleted while it holds a `recursive_mutex` leaves its owner id to the next task at that address.
9. **Access control list**: application system calls count as authorised, and a task inherits its creator's list *in* the creation call, before it can run. After 2, 5.
10. **Footprint and context-switch cost**: no MPU programming when the same task comes back, `vApplicationInvalidSVCHook()`, no `portSTACK_LIMIT_PADDING`. After 7.
11. **Deletion, slot reuse, FPU frame at system call exit**: replaced `MPU_v{Task,Queue,EventGroup,StreamBuffer}Delete()`. Every freed slot goes through `prvPortReleaseIndex()`, which clears it in every task's ACL in the same critical section; a task delete claims atomically; an unprivileged deleter is refused a privileged target. After 5, 7, 9.
12. **Address wait** (opt-in, `configPICO_ADDRESS_WAIT_NOTIFY_INDEX`). A wake may skip the lock on an empty list only because of the prepare's barrier.
13. **Per-task cleanup hook**, both: `vPortCleanUpTCB()` is called last in `portCLEAN_UP_TCB()`, with the marker `portCLEAN_UP_TCB_HOOK`.
14. **No delete inside an application system call**: `MPU_xPortTaskDeleteSettled()` marks, kicks and defers; the task deletes itself at the boundary. **An abort makes any `portMAX_DELAY` wait return early**, so only waits in the opt-in `xPortTaskEnterAbortableWait()` bracket are aborted. After 11, 12.
15. **ISR-lock critical sections entered from a task**: `vTaskEnterCriticalFromISR()` reads the core number before raising BASEPRI, and a task switched out in between later deadlocks both cores. **Every ISR-lock-only section a task can reach goes through `prvPortEnterIsrLockCritical()` / `prvPortExitIsrLockCritical()`.** After 11, 12.
16. **Address-wait counters** (`PortAddressWaitCounter_t`): counted out wherever a task leaves the waiter list, never below 0. After 12, 15.
17. **Task lineage for a whole-lineage delete**, both: the plain port stores the creator's `uxTCBNumber` in `uxTaskNumber` (needs `configUSE_TRACE_FACILITY`), the twin has `ulParentSerial`. The delete keeps no list: delete, hand the children to the root, search again. After 11, 14.
18. **Read-only RAM region, one-burst layout**: fixed region 3, the stack region 4, the configurable ones 5–7, programmed in one burst from RNR = 4. Both restore paths call `vApplicationUnprivilegedReadOnlyRamHook()` with the MPU off, the only moment that RAM is writable. After 10.
19. **System call boundary, handles, restore fast path**. After 10, 11, 18.
    - A refused SVC faults instead of returning behind its `svc`.
    - A restore path programs the MPU only when `ulRegionGeneration` changed, so whatever changes a task's regions has to bump it.
    - `vPortStoreTaskMPUSettings()` panics on settings outside region 2 and on overlapping regions, `prvSetupMPU()` unless `ACCESSCTRL.GPIO_NSMASK0/1` is 0.
    - The BASEPRI mask is inlined in units that define `MPU_WRAPPERS_INCLUDED_FROM_API_FILE`, and only there; such a unit must never run unprivileged. `prvTaskExitError()` therefore calls `ulSetInterruptMask()` by name.
    - The strict `xPortIsAuthorizedToAccessBuffer()` is `noinline`.
    - `xTaskGetCurrentTaskHandle()` has an unprivileged fast path for the consumer: weak `xApplicationUnprivilegedGetCurrentTaskHandle()`.
20. **pico_sync wait lists per primitive, recursive-lock record, stack and tick fixes**, both unless noted: `configPICO_SYNC_WAIT_LISTS_PER_LOCK` lists per spin lock, picked by a hash of the `lock_core` address; `vPortRecursiveLock()` stays `static inline`; `prvGetTicksToWaitBefore()` clamps to `portMAX_DELAY - 1`; plain port only: `PendSV_Handler()` touches the DCP words only at or above PSPLIM. After 8, 11.
21. **System call stack size per task**: `ulPortSetChildSystemCallStackWords()`, read in the creator's context, not inherited. After 7.
22. **System call stack high-water mark at release**: counted in `vPortFreeSystemCallStack()`, read by the consumer's `vPortCleanUpTCB()`. The order in `portCLEAN_UP_TCB()` stays. After 7.
23. **Pool slot before the first run**: the four privileged creation wrappers create under `vTaskSuspendAll()`, or a task that runs at once gets NULL from `xTaskGetCurrentTaskHandle()`. After 2.
24. **Priority ceiling per task**: `ulPortSetChildPriorityCeiling()`, stamped at creation, 0 = none. The port only carries the number. After 17, 21.
25. **Kernel hand-off path in SRAM** (`PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM`, default ON): `port_hot_path.h`, `tasks_mpu.c`, `list_mpu.c`. The system call boundary stays `PRIVILEGED_FUNCTION`. **On a kernel bump re-check the signatures in `tasks_mpu.c` and the two `Impl` declarations in `mpu_wrappers_v2_smp.c`**; the consumer's linker script must claim the wrapper objects into privileged flash. After 12, 15.
26. **Create in two halves, no-delete section**: `MPU_xPortRegisterCreatedTask()`, `vPortTaskEnterNoDeleteSection()` / `vPortTaskLeaveNoDeleteSection()`. A task inside the bracket counts as busy and deletes itself at the outermost leave; inside an application system call both leave it to the boundary. After 14, 23.

## Rules

Flashing and testing on hardware must not be done by claude, it's always done manually by the user. Claude must never create commits automatically or on its own initiative; the only exception is an explicit request via the `commit-staged` skill (`/commit-staged`). Pushing, staging, unstaging and stashing are never allowed under any circumstances.

When debugging, verify a hypothesis against actual traces or measurements before implementing a fix; avoid invasive changes based on unconfirmed theories, and check for regressions (e.g., the consumer's build and test suite) after each fix.

Do not add speculative assertions, static_asserts, or restrictive constraints (e.g., priority ordering) unless explicitly required by the spec or requested.

Code comments and documentation describe **only the current state**. Never record history in them: no "until version x", "before xx.yy. this was …", "changed because of a bug on …", "as found in review X", "formerly", "no longer", "now" in the sense of "since the last change". The history belongs in git; a comment or doc explains what is and why, never what was.

Dependencies point in one direction only: a consumer project knows this fork, never the other way round. Code, comments and documentation in this repository must never mention, reference or describe a project that embeds it — no consumer names, paths, symbols or use cases; say "the consumer" instead.
