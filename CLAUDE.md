# CLAUDE.md

## What this repository is

A **fork of FreeRTOS' Community-Supported-Ports** repo (upstream
`FreeRTOS/FreeRTOS-Kernel-Community-Supported-Ports`). `main` tracks upstream unmodified, `rp2350_ntz`
carries the plain-port fixes below, and the MPU variant plus the later port changes are stacked on top
of it (§ "Commit order"). The consumer pins a commit, not a branch.

It is a **collection of vendored port sources, not a buildable project** — no top-level build, no test
suite, no CI. Every directory is individually licensed (`LICENSE.md` per port; the root `LICENSE.md` is
only a default for contributions after 2025-11-04).

**Only `GCC/RP2350_ARM_NTZ` and its MPU twin `GCC/RP2350_ARM_NTZ_MPU` are modified.** Every other port
is carried along with upstream — do not touch it, and do not "fix" it while working on the RP2350 port.

The mechanisms below are documented in the source comments of `non_secure/port.c` / `portmacro.h`;
this file keeps where each change lives, what breaks without it and the traps.

## Plain-port fixes (`rp2350_ntz`, `GCC/RP2350_ARM_NTZ/non_secure/`)

1. **`freertos_sdk_config.h` — `extern "C"` guards** around the SDK-interop hooks
   (`ulPortLockGetCurrentOwnerId`, `xPortSyncInternalYieldUntilBefore`, …). `library.cmake` feeds the
   header into *every* TU via `PICO_CONFIG_RTOS_ADAPTER_HEADER`; without the guards C++ TUs mangle the
   names and the link fails.
2. **`portasm.c` — `.ltorg` after `SVC_Handler`.** Without an explicit literal pool the assembler defers
   `ldr r1, =vPortSVCHandler_C` to the end of the section, which under whole-image LTO lands out of
   Thumb-2 `ldr` range → *"Error: offset out of range"* (same class as the SDK's
   `pico_thread_local-ltorg-lto.patch`).
3. **`port.c` — pico_sync interop on per-lock wait lists and direct task notifications.** Upstream
   parks waiters on one event group (`spin_lock_get_num() % 24`, bits consumed with
   `xClearOnExit = pdTRUE`): a colliding waiter can clear another's bit between its `spin_unlock()` and
   its `xEventGroupWaitBits()`, and with `portMAX_DELAY` the notification is lost for good. Symptom: a
   task in `eBlocked` on the *suspended* list (wake tick 0) whose semaphore holds a free permit.
   Upstream's RP2040 port and the raspberrypi fork's RP2350 port carry the same code. No arrangement of
   a shared bit closes the window; the fork links a stack node into a wait list *under the spin lock the
   caller tested its condition with*, then waits on a per-task notification counter.
   - A notifier copies the task handles out under the lock and notifies with it released
     (`prvPortSyncNotify()`); it never dereferences a node after publishing it. Notifying unlocked also
     keeps the *striped → SMP* lock ordering out of the port.
   - The index is `configPICO_SYNC_NOTIFY_INDEX` (`rp2040_config.h`, default: the last array entry).
     **It must be free on every task** — malloc and stdio can block in an SDK primitive; the consumer
     sizes `configTASK_NOTIFICATION_ARRAY_ENTRIES` accordingly.
   - The ISR notify path uses `vTaskNotifyGiveIndexedFromISR()`; upstream's
     `xEventGroupSetBitsFromISR()` defers through the timer queue and drops the wake when it is full.
   - Untested: the `configNUMBER_OF_CORES == 1` cross-core branch (`uxCrossCoreEventBits`, a per-lock
     mask) is compiled out on this SMP build.
4. **`portmacro.h` — BASEPRI mask helpers inlined.** `ulSetInterruptMask()`/`vClearInterruptMask()` are
   `__asm` bodies in `portasm.c` that LTO can never inline — through them every critical section pays a
   `bl` into flash. Upstream keeps them out of line for its MPU build; the plain port requires
   `configENABLE_MPU 0`. Two traps:
   - Under SMP the `_FROM_ISR` macros come from `portmacrocommon.h`, included *before* this block; without
     the explicit `#undef` the change misses `vTaskEnterCritical()`, where most calls are.
   - The new priority must be an `"i"` immediate in its **own output register**, as in the ARMv7-M
     port. As an `"r"` input the compiler may share it with the `"=r"` output
     (`movs r3,#16 / mrs r3,BASEPRI / msr BASEPRI,r3`) — every critical section then runs with
     interrupts enabled.
5. **`port.c` — the timed pico_sync wait yields only when it did not block.**
   `xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeout()` yields only for `uxTicksToWait == 0`
   without blocking; after `prvPortSyncWait()` the core has already been given up, and a yield on the
   success path is a PendSV round trip to nobody. Not a correctness fix — callers re-check under the
   lock either way.
6. **`port.c` — a notify wakes only waiters on the same primitive.** `sem_init()`, `mutex_init()` and
   `queue_init()` share eight striped spin locks (`next_striped_spin_lock_num()`, round-robin across
   the firmware, so sharing is re-rolled by any edit), and each wake of a foreign waiter costs a full
   block/wake round on the notifier's core. Waiters record their `lock_core` and the notify skips
   non-matching nodes — safe because every SDK primitive pairs wait and notify on the same `lock_core`.
   **`xMoreWaiters` means more *matching* waiters**; counting foreign ones makes the notify loop spin
   forever. The cross-core path passes `NULL` ("wake all"): it only has lock numbers.
7. **`port.c` / `README.md` — `configUSE_TICKLESS_IDLE 1` compiles and drives the SysTick backend.** The
   tickless constants come from `clock_get_hz(clk_sys)` (this port defines neither
   `configSYSTICK_CLOCK_HZ` nor `configCPU_CLOCK_HZ`); the compensation ratio is 1. A non-tick-core
   early-out heads `vPortSuppressTicksAndSleep()` (only `configTICK_CORE` owns a SysTick), which stays
   `__attribute__((weak))` so a consumer replaces the whole backend with a strong symbol. **Consumer
   responsibility:** the kernel's `prvGetExpectedIdleTime()` is dead under SMP (the N idle tasks sit permanently in
   the idle-priority ready list, so its `length > 1` test always yields 0), so the consumer computes an SMP-aware expected idle time and
   calls `portSUPPRESS_TICKS_AND_SLEEP()` from an idle hook.
8. **`port.c` / `portmacro.h` — a task deleted inside a pico_sync wait.** `portCLEAN_UP_TCB()` calls
   `vPortSyncCleanUpTask()`, which unlinks the task's nodes under each list's lock and then waits until
   no notify pass is in flight (`ulPortSyncNotifiesInFlight[]`). That wait stays a short spin because a
   pass delivers with **PendSV masked** (`basepri_max` at `portMIN_INTERRUPT_PRIORITY`) and always
   through **`vTaskNotifyGiveIndexedFromISR()`**, whose critical section takes only the ISR lock —
   `xTaskNotifyGive()` would take the task lock `vTaskSuspendAll()` holds on SMP and deadlock a cleanup
   in a suspending task. A waiter that timed out but finds its node taken collects the committed
   notification first, so it cannot end a later wait.

## GCC/RP2350_ARM_NTZ_MPU — the MPU variant

A **fork** of `GCC/RP2350_ARM_NTZ/`, selected by the consumer's build configuration
(`configENABLE_MPU 1`, wrappers v2); the plain port stays the default. Every upstream merge has to be
carried into both directories. The MPU code path comes from upstream's `ARM_CM33_NTZ` port; the twin
wires it up and makes it SMP. User-facing description and configuration: `GCC/RP2350_ARM_NTZ_MPU/README.md`.

- **`non_secure/mpu_wrappers_v2_smp.c` / `mpu_wrappers_smp.h`** have no upstream counterpart. As of
  V11.3.1 the SMP task API has no MPU wrapper layer (`xTaskCreateAffinitySet()` & co. bypass the kernel
  object pool, so every handle-returning wrapper yields NULL for such a task). The file `#include`s
  upstream's `mpu_wrappers_v2.c` (its pool helpers are `static`), appends the missing wrappers and is
  compiled **instead of** it — so the kernel submodule stays bit-identical to its tag. Analysis: the
  file's header comment.
- The same file exports, for privileged consumer code, `MPU_xPortResolveTaskHandle()` and
  `MPU_uxPortGetSystemState()`: no validation, in no system call table, in privileged flash.
  `port.c`'s `vPortFreeSystemCallStack()` is privileged for the same reason and, unlike
  `vPortCleanUpTCB()`, not a hook a consumer may override.
- **`portFORCE_TASK_PRIVILEGE`** (default 1): the task-creation wrappers OR `portPRIVILEGE_BIT` into
  `uxPriority`. The pico-sdk and its lwIP create tasks without the bit, which `MPU_xTaskCreate()`
  rejects and `MPU_xTaskCreateStatic()` silently turns unprivileged. `xTaskCreateRestricted[Static]()`
  neither checks nor forces the bit and is the only entry taking a `MemoryRegion_t` table, so
  unprivileged tasks go through it and the switch stays on. Off only if a plain `xTaskCreate()`
  without the bit should mean "unprivileged" — which costs every SDK task its privilege.

### Commit order

The fork is a stack; a rebase onto a newer upstream re-applies it in this order (a step may be several
commits). Where a step touches the plain port, it says so.

1. `rp2350_ntz` — the eight plain-port fixes above.
2. **The MPU variant**: the `GCC/RP2350_ARM_NTZ_MPU` directory as a fork of the plain port, then the SMP
   wrappers, the application system calls, the region layout and the task lineage, each its own commit.
3. **SVC privilege gate** (upstream PR #1475, V11.3.1), both ports: `vPortSVCHandler_C()` honours
   `portSVC_START_SCHEDULER` and the other privileged-only SVCs only from a PC inside
   `__privileged_functions_start__`/`_end__`. A no-op in the plain port (`configENABLE_MPU == 0`),
   carried there to keep the trees diffable. After 2 (needs the MPU linker symbols).
4. **Timer delete deferred free + pool statistics** — `mpu_wrappers_v2_smp.c` replaces V11.3.1's
   `MPU_xTimerDelete()`, which frees the pool slot before the timer daemon processed the delete; adds
   the opt-in `portKERNEL_OBJECT_POOL_STATS`. Needs the V11.3.1 kernel.
5. **Buffer check during an application system call** — `xPortIsAuthorizedToAccessBufferFromWrapper()`
   and `portTASK_IN_APP_SYSTEM_CALL_FLAG`; only the `MPU_<API>Impl` functions use it, and it also
   accepts the calling task's own system call stack, only inside an application system call. Needed
   once the TCB (and the system call stack) lives in privileged memory.
6. **`MPU_uxPortGetSystemState()`** — the task-list snapshot without the wrapper's buffer check: its
   `TaskStatus_t` array holds raw TCB pointers, belongs in privileged memory and failed a check made
   against the *caller's* rights with an empty result and no error.
7. **System call stack on demand** — `xSYSTEM_CALL_STACK_INFO` holds a pointer plus a length;
   `vPortStoreTaskMPUSettings()` allocates only for `xRunPrivileged == pdFALSE` and only when the
   pointer is NULL (`vTaskAllocateMPURegions()` re-enters it); `vPortFreeSystemCallStack()` releases it
   from `portCLEAN_UP_TCB()`; `vSystemCallEnter()` refuses a call without a stack; the wrapper buffer check (5) takes its range from
   pointer and length. After 5.
8. **pico_sync interop with a validated spin lock, serial owner ids** —
   `vPortLockInternalSpinUnlockWithWaitOn()`, `…WithNotifyOn()`,
   `xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeoutOn()` take `lock_core` and spin lock
   separately, so the consumer's syscalls validate the spin lock once and it is not re-read behind
   them. `ulPortLockGetCurrentOwnerId()` returns `ulTaskSerial | 0x80000000` — never reused, no
   privileged address leaks. The plain port keeps the TCB address, so a task deleted while holding a
   `recursive_mutex` leaves its owner id to the next task at the same address.
9. **Access control list: application system calls and inheritance** (`configENABLE_ACCESS_CONTROL_LIST
   = 1`) — `xPortIsAuthorizedToAccessKernelObject()` also grants while
   `portTASK_IN_APP_SYSTEM_CALL_FLAG` is set; `vPortStoreTaskMPUSettings()` copies the creator's list in
   the creation call, before the task is on a ready list. After 5 and 2.
10. **Footprint and context-switch cost** — `PendSV_Handler()` skips MPU programming when the same task
    comes back; the `default:` SVC branch calls the weak `vApplicationInvalidSVCHook()`;
    `vSystemCallEnter()` clamps the diagnostic padding by the aligned
    `pulSystemCallStack`..`pulSystemCallStackLimit` distance, not the buffer length; no
    `portSTACK_LIMIT_PADDING` in the MPU variant. After 7.
11. **Deletion, slot reuse, FPU frame at system call exit** (+ plain fix 8 carried over) — replaced
    `MPU_vTaskDelete()`, `MPU_vQueueDelete()`, `MPU_vEventGroupDelete()`, `MPU_vStreamBufferDelete()`:
    every freed slot goes through `prvPortReleaseIndex()`, clearing it in every task's ACL in the same
    critical section; a task delete claims atomically; an unprivileged deleter is refused a privileged
    target. `MPU_xPortTaskDeleteSettled()` waits for the target to leave its application system call, and
    `vSystemCallEnter()` parks a marked task. `port.c` keeps every task's settings on a list for the
    revocation walk, every list write in a critical section. `ulSystemCallExit()` restores the entry frame size and drops FP state a call entered without.
    After 5, 7, 9.
12. **Address wait** (opt-in, `configPICO_ADDRESS_WAIT_NOTIFY_INDEX`) — `vPortAddressWaitPrepare()`,
    `xPortAddressWaitBlock()`, `uxPortAddressWake()`: futex-style, FromISR notify on a dedicated index,
    own waiter list; the wake returns before the lock when the list is empty (the prepare's barrier
    makes that safe).
13. **Per-task cleanup hook, both ports** — `vPortCleanUpTCB(TCB, serial, TLS array, privileged)` is
    called last in `portCLEAN_UP_TCB()` in every configuration (plain port: serial 0, `pdTRUE`; TLS NULL
    without slots), with a weak default and `portCLEAN_UP_TCB_HOOK`.
14. **No delete inside an application system call** — `MPU_xPortTaskDeleteSettled()` marks a task inside
    one PENDING, kicks it every tick (`vPortTaskDeleteKick()`: address wait, pico_sync, and
    `xTaskAbortDelay()` under `vTaskSuspendAll()` for tasks inside the opt-in
    `xPortTaskEnterAbortableWait()`/`vPortTaskLeaveAbortableWait()` bracket) and returns
    `portTASK_DELETE_DEFERRED` when the budget is spent; `ulSystemCallExit()` parks a marked task
    (`prvPortParkTaskForDelete()` → `MPU_vTaskDelete(NULL)`). **An abort makes any `portMAX_DELAY` wait
    return early** — code outside the bracket does not expect that. Also `xPortTaskDeletePending()`,
    `uxPortCountChildren()`. After 11, 12.
15. **ISR-lock critical sections entered from a task** — `vTaskEnterCriticalFromISR()` reads the core
    number before raising BASEPRI, so a task switched out in between books the ISR lock under the other
    core and later deadlocks both cores. `prvPortEnterIsrLockCritical()` / `prvPortExitIsrLockCritical()`
    raise BASEPRI first. **Every ISR-lock-only section a task can reach goes through the pair.**
    After 11, 12.
16. **Address-wait counters** — `vPortAddressWaitPrepare()` takes an optional
    `PortAddressWaitCounter_t`; the port counts the task in under its lock and out wherever it leaves the
    waiter list (end of `xPortAddressWaitBlock()`, next prepare, `vPortUnlinkTaskSettings()`), never
    below 0, and mirrors the count. After 12, 15.
17. **Task lineage for a whole-lineage delete, both ports** — plain port: `portSETUP_TCB()` in
    `prvAddNewTaskToReadyList()` stores the creator's `uxTCBNumber` in `uxTaskNumber` (needs
    `configUSE_TRACE_FACILITY`); MPU: `ulParentSerial`, `MPU_xPortTaskFindChild()`,
    `vPortReparentChildren()`. A lineage delete keeps no list: delete, hand the dead task's children to
    the root, search again. After 11, 14.
18. **Read-only RAM region, one-burst layout** — fixed region 3 is
    `portUNPRIVILEGED_READ_ONLY_RAM_REGION` (read-only for both levels), the stack region is 4, the
    configurable regions 5–7, so both restore paths program the per-task block in one burst from
    RNR = 4. Both call `vApplicationUnprivilegedReadOnlyRamHook()` with the MPU off, after the bursts —
    the only moment that RAM is writable. After 10.
19. **System call boundary, handles, restore fast path**:
    - A refused SVC faults instead of returning behind its `svc`; one from handler mode keeps the
      exception number in the rewritten xPSR.
    - `xMPU_SETTINGS::ulRegionGeneration` vs. `ulPortProgrammedRegionGeneration[core]`: a restore path
      programs the MPU only on a change.
    - `vPortStoreTaskMPUSettings()` panics on settings outside region 2, a region over region 2 or a
      configurable region over the stack region, and stores later changes under `vTaskSuspendAll()`;
      `prvSetupMPU()` panics unless `ACCESSCTRL.GPIO_NSMASK0/1` is 0.
    - `portmacro.h` inlines the BASEPRI mask in every unit defining
      `MPU_WRAPPERS_INCLUDED_FROM_API_FILE`; `prvTaskExitError()` calls `ulSetInterruptMask()` by name.
    - The strict `xPortIsAuthorizedToAccessBuffer()` is `noinline`; the ACL is `ceil(pool / 32)` words.
    - `mpu_wrappers_v2_smp.c`: a const copy of `uxSystemCallImplementations`; replaced
      `MPU_xTaskGetCurrentTaskHandleImpl()`, `MPU_xTaskGetIdleTaskHandleImpl()`,
      `MPU_uxTaskGetSystemStateImpl()`, `MPU_xTimerCreate[Static]()` (index via
      `usPortTimerIndexHash[]`); kernel tasks registered under one suspension.
    - `mpu_wrappers_v2_asm.c`'s unprivileged `MPU_xTaskGetCurrentTaskHandle()` branches to the weak
      `xApplicationUnprivilegedGetCurrentTaskHandle()` (default
      `MPU_xTaskGetCurrentTaskHandleSystemCall()`); `xPortGetCurrentTaskExternalHandle()` is the cache
      read for a consumer override.

    After 10, 11, 18.
20. **pico_sync wait lists per primitive, recursive-lock record, plain-port stack and tick fixes** (both
    ports unless noted) — `pxPortSyncWaitLists[]` holds `configPICO_SYNC_WAIT_LISTS_PER_LOCK` lists per
    spin lock, picked by a Fibonacci hash of the `lock_core` address (`prvPortSyncListIndex()`);
    `vPortRecursiveLock()` stays `static inline` (every critical section takes both kernel locks);
    `configTICK_CORE < configNUMBER_OF_CORES`; `prvGetTicksToWaitBefore()` rounds up without adding to
    the `int64_t` delay and clamps to `portMAX_DELAY - 1`; plain port only: `PendSV_Handler()` saves and
    restores the six DCP words only at or above PSPLIM, `portSTACK_LIMIT_PADDING` covering them. After 8, 11.
21. **System call stack size per task** — `ulChildSystemCallStackWords`, set by
    `ulPortSetChildSystemCallStackWords()` for the calling task (a port static before the scheduler);
    `pxPortInitialiseStack()` sizes a new unprivileged task's system call stack from the creator's value
    (0 = `configSYSTEM_CALL_STACK_SIZE`). Read in the creator's context, not inherited; what a creator
    may ask for is the consumer's policy. After 7.
22. **System call stack fill and high-water mark at release** — `pxPortInitialiseStack()` fills a fresh
    system call stack with `portSYSTEM_CALL_STACK_FILL_WORD` (`portmacrocommon.h`);
    `vPortFreeSystemCallStack()` counts the untouched words into
    `xSYSTEM_CALL_STACK_INFO::ulSystemCallStackUnusedWordsAtFree` before freeing, so the consumer's
    `vPortCleanUpTCB()`, called afterwards in `portCLEAN_UP_TCB()`, can read it (`UINT32_MAX` while the
    run exists and for a task without one). The order in `portCLEAN_UP_TCB()` stays. After 7.
23. **Pool slot before the first run** — `mpu_wrappers_v2_smp.c`'s four privileged creation wrappers
    (`MPU_xTaskCreate[Static]()`, `MPU_xTaskCreate[Static]AffinitySet()`) create under
    `vTaskSuspendAll()` and store the slot before `xTaskResumeAll()`; otherwise a task that runs at
    once gets NULL from `xTaskGetCurrentTaskHandle()`. The restricted forms are unchanged. After 2.
24. **Priority ceiling per task** — `ulPriorityCeiling`, stamped in `vPortStoreTaskMPUSettings()`'s
    creation call from the creator's `ulChildPriorityCeiling` (a port static before the scheduler), which
    `ulPortSetChildPriorityCeiling()` sets for the calling task; `ulPortGetPriorityCeiling()` reads the
    caller's own. 0 = none. The port only carries the number — what it allows is the consumer's policy,
    applied where the consumer creates a task for an unprivileged caller. After 17, 21.
25. **Kernel hand-off path in SRAM** (`PICO_FRTOS_MPU_KERNEL_HOT_PATH_IN_RAM`, default ON) —
    `non_secure/port_hot_path.h` defines `portHOT_FUNCTION()` / `portPRIVILEGED_HOT_FUNCTION()`;
    `port.c` marks its hot functions, `portasm.h` `PendSV_Handler()`; `tasks_mpu.c` / `list_mpu.c`
    replace `tasks.c` / `list.c` in `library.cmake`, empty `PRIVILEGED_FUNCTION`, re-declare the hot
    kernel functions with the section and `#include` the original via `PORT_KERNEL_TASKS_SOURCE` /
    `PORT_KERNEL_LIST_SOURCE`; `mpu_wrappers_v2_smp.c` does the same around the upstream wrappers for
    `MPU_xTaskGenericNotifyImpl()` / `MPU_ulTaskGenericNotifyTakeImpl()` (`push_macro`/`pop_macro`, so
    its own functions keep the section). The system call boundary stays `PRIVILEGED_FUNCTION`.
    **On a kernel bump re-check the signatures in `tasks_mpu.c` and the two `Impl` declarations**; the
    consumer's linker script must claim the wrapper objects into privileged flash. After 12, 15.

26. **Create in two halves, no-delete section** — `MPU_xPortRegisterCreatedTask()` in
    `mpu_wrappers_v2_smp.c` (pool slot + self grant for a task created past the wrappers, NULL when the
    pool is full); `vPortTaskEnterNoDeleteSection()` / `vPortTaskLeaveNoDeleteSection()` in `port.c`
    with the depth counter `xMPU_SETTINGS::ulNoDeleteDepth`: `prvPortTaskTryClaim()` answers BUSY for a
    task inside the bracket, as for one inside an application system call, and the outermost leave (or
    an outermost enter that finds the mark) deletes the task through `MPU_vTaskDelete( NULL )`; inside
    an application system call both leave it to the boundary. Same barrier pairing as the system call
    flag. What a consumer holds a task off its cores with until it is registered is the consumer's.
    After 14, 23.

Fork tags are `<kernel version>_<fork revision>`: a rebase onto a newer upstream bumps the suffix, a
kernel-pin move changes the prefix and restarts the suffix.

## GCC/RP2350_ARM_NTZ architecture

An SMP FreeRTOS port for the RP2350's dual Cortex-M33F, derived from the kernel's ARMv8-M port plus
Raspberry Pi's RP2040 SMP layer. `configENABLE_MPU=0`, `configENABLE_TRUSTZONE=0`,
`configRUN_FREERTOS_SECURE_ONLY=1` are the only supported combination (*NTZ* = no TrustZone; the
`_MPU` twin takes `configENABLE_MPU=1`). Requires kernel ≥ V11.2.0 (SMP lock macros take `xCoreID`) and
pico-sdk ≥ 2.0.0.

- `non_secure/port.c`, `portasm.c` — the port proper. `LIB_PICO_MULTICORE` gates the multicore paths;
  `portGET_CORE_ID()` maps to `get_core_num()` when `configNUMBER_OF_CORES != 1`.
- `non_secure/rp2040_config.h` — port-level knobs (`configSUPPORT_PICO_SYNC_INTEROP`,
  `configSUPPORT_PICO_TIME_INTEROP`, `configTICK_CORE`, `configSMP_SPINLOCK_0/1`,
  `configUSE_DYNAMIC_EXCEPTION_HANDLERS`, `configPICO_SYNC_NOTIFY_INDEX`,
  `configPICO_SYNC_WAIT_LISTS_PER_LOCK`). Distinct from the consumer's `FreeRTOSConfig.h`.
- `non_secure/freertos_sdk_config.h` — injected into every SDK TU; makes SDK `pico_sync` primitives and
  `sleep_*` interoperate with FreeRTOS tasks.
- `library.cmake` — defines the INTERFACE targets `FreeRTOS-Kernel-Core`, `FreeRTOS-Kernel`
  (adds `FREE_RTOS_KERNEL_SMP=1`, links `pico_multicore`/`hardware_clocks`/`hardware_exception`),
  `FreeRTOS-Kernel-Static`, and `FreeRTOS-Kernel-Heap1..5`. Kernel sources come from
  `${FREERTOS_KERNEL_PATH}`, port sources from this directory.
- `CMakeLists.txt` — runs `library.cmake` either immediately (SDK already initialised) or via
  `PICO_SDK_POST_LIST_FILES`.
- `mpu_wrappers_v2_asm.c`, `portmacro.h`, `portmacrocommon.h`, `portasm.h` — vendored from the kernel's
  ARMv8-M port.

### How the consumer wires it up

The consumer sets `FREERTOS_KERNEL_PATH` and `FREERTOS_PORT_PATH` explicitly, calls
`add_subdirectory(${FREERTOS_PORT_PATH} FreeRTOS-Kernel)`, then appends its config directory to
`FreeRTOS-Kernel`'s INTERFACE includes so every TU sees its `FreeRTOSConfig.h`. The port's own
`FREERTOS_KERNEL_PATH` fallback (`${CMAKE_CURRENT_LIST_DIR}/../../../../..`) assumes the port sits
*inside* the kernel tree and is wrong for this layout — never rely on it. The bundled
`pico_sdk_import.cmake` / `FreeRTOS_Kernel_import.cmake` are likewise unused.

Building and flashing happens exclusively from the consuming project: a change here is only verified by
a full LTO build of the consumer.

## Conventions

- **Treat everything as vendored.** Prefer the smallest possible diff against upstream; a local fix
  that could live in the consumer instead of here should live there. Every line added here is a line
  to re-apply on the next upstream sync.
- Vendored code keeps FreeRTOS/Amazon formatting and C89-style comments — match the surrounding file.
- Do not add a `.clang-format` to this repo.

## Rules

Flashing and testing on hardware must not be done by claude, it's always done manually by the user. Claude must never create commits automatically or on its own initiative; the only exception is an explicit request via the `commit-staged` skill (`/commit-staged`). Pushing, staging, unstaging and stashing are never allowed under any circumstances.

When debugging, verify a hypothesis against actual traces or measurements before implementing a fix; avoid invasive changes based on unconfirmed theories, and check for regressions (e.g., the consumer's build and test suite) after each fix.

Do not add speculative assertions, static_asserts, or restrictive constraints (e.g., priority ordering) unless explicitly required by the spec or requested.

Code comments and documentation describe **only the current state**. Never record history in them: no "until version x", "before xx.yy. this was …", "changed because of a bug on …", "as found in review X", "formerly", "no longer", "now" in the sense of "since the last change". The history belongs in git; a comment or doc explains what is and why, never what was.

Dependencies point in one direction only: a consumer project knows this fork, never the other way round. Code, comments and documentation in this repository must never mention, reference or describe a project that embeds it — no consumer names, paths, symbols or use cases; say "the consumer" instead.
