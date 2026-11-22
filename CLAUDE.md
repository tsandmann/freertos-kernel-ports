# CLAUDE.md

## What this repository is

A **fork of FreeRTOS' Community-Supported-Ports** repo.
Upstream is `FreeRTOS/FreeRTOS-Kernel-Community-Supported-Ports`; the `main` branch tracks it
unmodified, `rp2350_ntz` carries the fixes to the plain port listed below, and the MPU variant plus the
later port fixes are stacked on top of it (§ "Commit order"). The consumer pins a commit, not a branch.

It is a **collection of vendored port sources, not a buildable project** — there is no top-level
build, no test suite, and no CI. Every directory is individually licensed (`LICENSE.md` per port; the
root `LICENSE.md` is only a default for contributions after 2025-11-04).

Ports present: `GCC/{RP2350_ARM_NTZ, RP2350_RISC-V, RISC-V, RISC-V_XUANTIE_C908,
RISC-V_RV32_SMP_QEMU_VIRT, CORTEX_A9_Zynq7000, CORTEX_A53_64-bit_UltraScale_MPSoC, TriCore_38xa,
MSP430FR5969}`, `CCRH/RH850_F1KM_S4`, `CCS/C2000_C28x`, `Z88DK/Z180`, `RISC-V_RV32_MPU`.

**Only `GCC/RP2350_ARM_NTZ` and its MPU twin `GCC/RP2350_ARM_NTZ_MPU` are modified.** Everything else is dead weight
carried along with upstream — do not touch it, and do not "fix" it while working on the RP2350 port.

## Local modifications (the reason this fork exists)

Eight fixes on top of upstream, all in `GCC/RP2350_ARM_NTZ/non_secure/` (plus a README tweak).

1. **`freertos_sdk_config.h` — `extern "C"` guards.** The port declares its SDK-interop hooks
   (`ulPortLockGetCurrentOwnerId`, `xPortSyncInternalYieldUntilBefore`, …) without linkage guards.
   `library.cmake` feeds this header into *every* TU via `PICO_CONFIG_RTOS_ADAPTER_HEADER`, so
   without the guard C++ TUs mangle the names and the link fails.
2. **`portasm.c` — `.ltorg` after `SVC_Handler`.** The handler ends with
   `ldr r1, =vPortSVCHandler_C` / `bx r1`; without an explicit literal pool the assembler defers it
   to the end of the section, which under whole-image LTO lands beyond the Thumb-2 `ldr` literal
   range → *"Error: offset out of range"*. Same class of bug as the SDK's
   `pico_thread_local-ltorg-lto.patch`.
3. **`port.c` — the pico_sync interop dropped notifications; now uses per-lock wait lists.**
   Upstream parks waiters on one event group that maps every SDK spin lock onto ≤ 24 bits
   (`spin_lock_get_num() % 24`) and *consumes* the bit (`xClearOnExit = pdTRUE`). Between a waiter's
   `spin_unlock()` and its `xEventGroupWaitBits()` a colliding waiter can be woken and clear that
   bit, dropping this waiter's notification. With `portMAX_DELAY` the loss is permanent: the SDK
   primitive keeps the permit it already handed over (`sem->permits` stays 1) while the task sleeps
   forever. Symptom: a task in `eBlocked` on the *suspended* list (wake tick 0) whose semaphore held
   a free permit.

   **The bit is shared state, so no arrangement of it closes the window** — a task cannot enqueue
   itself on the event group while still holding the spin lock under which it checked the caller's
   condition.

   The port keeps **wait lists keyed on the spin lock** and parks each waiter on a **direct task
   notification**. A notification is per-task state with a
   counter, not a shared bit, so the window disappears: the waiter links a stack-allocated node into
   the list *under the very spin lock the caller used to test its condition*, releases it, and only
   then waits — a notify landing in between has already bumped the counter, so
   `ulTaskNotifyTakeIndexed()` returns at once. Node lifetime is handled by copying the task handles
   out under the lock and notifying with it released (`prvPortSyncNotify()`): a notifier never
   dereferences a node after publishing it, and a waiter that returns unlinks under the lock first.
   A waiter that is deleted while it waits never returns — fix 8 covers that case. Notifying with
   the lock released also keeps the *striped → SMP* lock ordering out of the port.
   The index is `configPICO_SYNC_NOTIFY_INDEX` (`rp2040_config.h`, defaults to the last array
   entry). **It must be free on every task**, since malloc and stdio can block in an SDK primitive —
   the consumer sets `configTASK_NOTIFICATION_ARRAY_ENTRIES` accordingly.

   The ISR notify path uses `vTaskNotifyGiveIndexedFromISR()`. Upstream's
   `xEventGroupSetBitsFromISR()` goes through `xTimerPendFunctionCallFromISR()`, which defers the
   wake-up to the timer service task and drops it silently when the timer queue is full.

   **Not a regression of this port** — the same code is in the RP2040 port of the upstream kernel
   and in the raspberrypi fork's RP2350 port, introduced in kernel commit `fb6e5f026`
   (2024-07-31, *"RP2040 Updates: … Fix SDK pico_sync…"*), which dropped the older ports' deferred
   interrupt enable. 

   **Untested path:** the `configNUMBER_OF_CORES == 1` cross-core branch (`uxCrossCoreEventBits`
   became a per-lock mask) is compile-time excluded on this SMP build.

4. **`portmacro.h` — the BASEPRI mask helpers are inlined.** `portDISABLE_INTERRUPTS()` and the
   `_FROM_ISR` mask macros routed through `ulSetInterruptMask()` / `vClearInterruptMask()`, which
   `portasm.c` defines as `__asm` bodies ending in their own `bx lr` — **LTO can never inline
   those**, so every critical section paid a `bl` into flash plus the return. They are
   out-of-line only for the MPU build, which this port does not support (`configENABLE_MPU 0` is
   required — that is the *NTZ*). The kernel's own ARMv7-M port inlines the same operation.

   Two traps:
   - Under SMP the `_FROM_ISR` macros come from `portmacrocommon.h`, which `portmacro.h` includes
     *before* this block, and only the single-core branch overrides them. Without an explicit
     `#undef` the change misses `vTaskEnterCritical()` — where most of the calls are.
   - The operand form is load-bearing: the new priority must be an `"i"` immediate in its **own
     output register**, as in the ARMv7-M port. Passing it as an `"r"` input lets the compiler
     share a register with the `"=r"` output (inputs count as consumed once an output is written,
     and the `mrs` writes before the `msr` reads), which yields
     `movs r3,#16 / mrs r3,BASEPRI / msr BASEPRI,r3` — the old value restored instead of the mask
     raised, so every critical section runs with interrupts enabled.

5. **`port.c` — the timed pico_sync wait no longer yields on the success path.**
   `xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeout()` ended with an unconditional
   `portYIELD()` ("we do not want to hog the core") on the branch taken when the wait returned
   *early*, i.e. on every successful timed acquire — after `prvPortSyncWait()` had already given up
   the core and been scheduled back. Where the woken task is the only runnable one at its priority
   that is a full PendSV round trip switching to nobody. Now it yields only when `uxTicksToWait` 
   was zero and no blocking happened, which is the case the comment was about. 
   Not a correctness fix — callers loop and re-check under the spin lock either way.

6. **`port.c` — the pico_sync wait list no longer cross-wakes unrelated primitives.**
   The list fix 3 introduced is keyed on the spin-lock *number*, and `prvPortSyncNotify()` woke
   everything on it. One list per spin lock is not one list per primitive: `sem_init()`,
   `mutex_init()` and `queue_init()` all draw from `next_striped_spin_lock_num()`, which hands out
   **eight** locks (`PICO_SPINLOCK_ID_STRIPED_FIRST..LAST`) round-robin across the whole firmware, so
   which primitives share one is decided by construction order and is re-rolled by any edit anywhere.

   A release on one primitive therefore woke every task blocked on every *other* primitive on that
   stripe. Each re-checks its own condition, fails and blocks again — and since the SDK's acquire
   paths are `do { … } while (true)` loops, that is a full extra block/wake round each, run on the
   notifier's core.

   Waiters record the `lock_core` they wait on and the notify skips non-matching nodes. Safe
   because every SDK primitive pairs wait and notify on the same `lock_core` (`&sem->core`,
   `&mtx->core`, `&q->core`, `&sleep_notifier`) — stricter than the SDK's own default (a global
   `__sev()`), never looser. **`xMoreWaiters` had to change meaning** to "more *matching* waiters",
   otherwise a foreign waiter makes the notify loop spin forever. The cross-core path passes `NULL`
   ("wake all"): it is handed lock numbers out of a bitmask and cannot name a primitive.

7. **`port.c` / `README.md` — `configUSE_TICKLESS_IDLE 1` now compiles and drives the SysTick
   backend.** The inherited generic ARMv8-M `vPortSetupTimerInterrupt()` computed the tickless
   constants from `configSYSTICK_CLOCK_HZ` / `configCPU_CLOCK_HZ`, and this port defines neither
   (the regular tick path loads the SysTick straight from `clock_get_hz(clk_sys)`), so tickless
   never built. The three run-time variables are now derived from `clock_get_hz(clk_sys)` too; since
   the SysTick runs from the core clock, the stopped-timer compensation ratio collapses to 1. Also
   adds a non-tick-core early-out at the top of `vPortSuppressTicksAndSleep()` (only `configTICK_CORE`
   owns a SysTick). The function stays `__attribute__((weak))`, so the consumer replaces the whole
   SysTick backend with its own free-running-timer version purely by defining a strong symbol. 
   Independent of the other fixes.

   **Still a consumer responsibility, not fixed here:** the kernel's own `prvGetExpectedIdleTime()`
   is dead under SMP (the N idle tasks live permanently in the idle-priority ready list, so its
   `length > 1` test always yields 0). A consumer must compute an SMP-aware expected idle time and
   call `portSUPPRESS_TICKS_AND_SLEEP()` from an idle hook — the kernel never enters the low-power
   path on its own.

8. **`port.c` / `portmacro.h` — a task deleted inside a pico_sync wait.** Its wait node lies on the
   stack the kernel is about to free, and a notifier may already hold its handle with the lock
   released. `portCLEAN_UP_TCB()` calls
   `vPortSyncCleanUpTask()`, which unlinks the task's nodes from every non-empty wait list under
   that list's lock and then waits until no notify pass is in flight
   (`ulPortSyncNotifiesInFlight[]`, counted under the lock before a pass takes a node). Two details
   keep that wait a short spin without deadlock: a pass delivers with **PendSV masked**
   (`basepri_max` at `portMIN_INTERRUPT_PRIORITY`, nothing above it), so it cannot be switched out
   between unlock and delivery; and it always notifies through **`vTaskNotifyGiveIndexedFromISR()`**,
   whose critical section takes only the ISR lock — `xTaskNotifyGive()` would take the task lock that
   `vTaskSuspendAll()` holds for the whole suspension on SMP, so a cleanup in a task that suspended
   the scheduler would wait for a notifier waiting for it. A waiter that timed out but finds its node
   taken collects the committed notification before it returns, so it cannot end a later wait.

## GCC/RP2350_ARM_NTZ_MPU — the MPU variant

`GCC/RP2350_ARM_NTZ_MPU/` is a **fork** of `GCC/RP2350_ARM_NTZ/`, selected by the consumer's
build configuration. The non-MPU port stays the default and is untouched by it; the price is that
every future upstream merge has to be carried into both directories.

The MPU code path itself was already present in the fork's ancestor -- it comes from upstream's
`ARM_CM33_NTZ` port -- but unwired and single-core.

Two files in it have no upstream counterpart at all: `non_secure/mpu_wrappers_v2_smp.c` and
`non_secure/mpu_wrappers_smp.h`. FreeRTOS' SMP task API still comes without an MPU wrapper layer as of
V11.3.1 -- `mpu_wrappers.h` and `mpu_wrappers_v2.c` do not contain a single occurrence of
`configNUMBER_OF_CORES`, so `xTaskCreateAffinitySet()` and friends bypass the kernel object pool and
every handle-returning wrapper then yields NULL for such a task. `mpu_wrappers_v2_smp.c` `#include`s
the upstream `mpu_wrappers_v2.c` (whose pool helpers are `static`) and appends the missing wrappers;
`library.cmake` compiles it **instead of** the upstream file. That keeps
`third_party/FreeRTOS-Kernel` bit-identical to its V11.3.1 tag -- it is a submodule on upstream
FreeRTOS and cannot carry local commits. The full analysis is in that file's header comment.

The same file carries the exports for privileged consumer code that has to reach a kernel function
the wrapper layer would otherwise answer wrongly: `MPU_xPortResolveTaskHandle()` and 
`MPU_uxPortGetSystemState()`. Both validate nothing and neither is in a system call table; they live
in privileged flash, so unprivileged code cannot execute them. `port.c`'s
`vPortFreeSystemCallStack()` is privileged for the same reason, and unlike `vPortCleanUpTCB()` it is
not a hook a consumer may override.

A second lever, for an MPU build in which every task is meant to stay privileged, lives in the same file: `portFORCE_TASK_PRIVILEGE` (default 1) makes the
task-creation wrappers OR `portPRIVILEGE_BIT` into `uxPriority`. Neither the pico-sdk nor its vendored
lwIP is MPU-aware, and they create tasks without the bit -- which `MPU_xTaskCreate()` rejects outright
and `MPU_xTaskCreateStatic()` silently turns into an unprivileged task. "MPU on, every task
privileged" is therefore not reachable through the bit alone. `xTaskCreateRestricted[Static]()` is not
affected -- it neither checks nor forces the bit and is the only entry point taking a MemoryRegion_t
table, so unprivileged tasks go through it and the switch can stay on. Turn it off only if omitting
the bit in a plain `xTaskCreate()` should mean "unprivileged", which costs every SDK task its
privilege as well.

### Commit order

The fork is a stack, and a rebase onto a newer upstream re-applies it in this order:

1. `rp2350_ntz` — the eight fixes above, plain port only.
2. The MPU variant: the `GCC/RP2350_ARM_NTZ_MPU` directory as a fork of the plain port, then the SMP
   wrappers, the application system calls, the region layout and the task lineage, each a commit of its
   own.
3. **"Add privilege checks for SVC handlers in RP2350 ports"** — the SVC gate from upstream PR #1475
   (V11.3.1): `vPortSVCHandler_C()` only honours `portSVC_START_SCHEDULER` and the other
   privileged-only SVCs from a PC inside `__privileged_functions_start__`/`_end__`. It touches both
   ports; in the plain one `configENABLE_MPU == 0` makes it a no-op, and it is carried there only to
   keep the two trees diffable. Needs the MPU linker symbols, so it goes after step 2.
4. **"RP2350 MPU: timer delete deferred-free fix and pool statistics"** — `mpu_wrappers_v2_smp.c`
   replaces V11.3.1's `MPU_xTimerDelete()`, which frees the pool slot before the timer daemon has
   processed the delete (an expired timer's callback then finds no slot), and adds the opt-in
   `portKERNEL_OBJECT_POOL_STATS`. Depends on the V11.3.1 kernel: the replaced function only exists
   there.
5. **Buffer check for the wrappers during an application system call** — `port.c` gains
   `xPortIsAuthorizedToAccessBufferFromWrapper()` and the task flag `portTASK_IN_APP_SYSTEM_CALL_FLAG`;
   `mpu_wrappers_v2_smp.c` renames `xPortIsAuthorizedToAccessBuffer` to it while the upstream wrappers
   are compiled, so only the `MPU_<API>Impl` functions use it. It additionally accepts the calling
   task's own system call stack, and only during an application system call. Needed once the TCB --
   and with it the system call stack -- lives in privileged memory. 
6. **`MPU_uxPortGetSystemState()`** — `mpu_wrappers_smp.h`/`mpu_wrappers_v2_smp.c` gain the task-list
   snapshot without the wrapper's buffer check, beside `MPU_xPortResolveTaskHandle()`. The buffer that
   check asks about is a `TaskStatus_t` array, which holds raw TCB pointers and therefore belongs in
   privileged memory — where it fails a check made against the *calling* task's rights, so the
   snapshot came back empty with no error at all. Depends on step 5 only for the shape of the problem,
   not for the code.
7. **The system call stack on demand** — `portmacrocommon.h` turns `xSYSTEM_CALL_STACK_INFO`'s inline
   `ulSystemCallStackBuffer[]` into a pointer plus a length; `port.c` allocates it in
   `vPortStoreTaskMPUSettings()` only for `xRunPrivileged == pdFALSE` and releases it through a new
   `vPortFreeSystemCallStack()` that `portCLEAN_UP_TCB()` calls beside the consumer hook. 
   Three details carry it: the allocation is skipped when the pointer is already non-NULL, because
   `vTaskAllocateMPURegions()` re-enters this function for an existing task ; `vSystemCallEnter()`
   gained a fifth condition and refuses a call without a stack rather than writing an exception frame
   through NULL; and `xPortIsAuthorizedToAccessBufferFromWrapper()` takes its range from the pointer
   and the stored length. Depends on step 5 for that last one.
8. **pico_sync interop with a validated spin lock, and serial owner ids** — `port.c` gains
   `vPortLockInternalSpinUnlockWithWaitOn()`, `…WithNotifyOn()` and
   `xPortLockInternalSpinUnlockWithBestEffortWaitOrTimeoutOn()`, which take the primitive's
   `lock_core` address and its spin lock separately; the three SDK hooks became wrappers that read
   `pxLock->spin_lock` once. The consumer's pico_sync system calls validate the spin lock pointer out
   of unprivileged memory and must not have it re-read behind them. Same commit: 
   `ulPortLockGetCurrentOwnerId()` returns `ulTaskSerial | 0x80000000` for a task instead of its TCB
   address — never reused, so a lock stranded by a deleted task is not inherited by the next task at
   the same address, and no privileged address reaches unprivileged code through the owner-id system
   call. The plain port keeps the TCB address, and with it the gap the serial closes: a task deleted
   while it holds a `recursive_mutex` leaves its owner id behind for the next task allocated at the same
   address.
9. **Access control list: application system calls and inheritance** — for consumers with
   `configENABLE_ACCESS_CONTROL_LIST = 1`. `xPortIsAuthorizedToAccessKernelObject()` also grants while
   `portTASK_IN_APP_SYSTEM_CALL_FLAG` is set: consumer code inside an application system call uses
   kernel objects of its own on the caller's behalf, and the list decides only where an unprivileged
   task picked the handle, i.e. in a kernel system call. `vPortStoreTaskMPUSettings()` copies the
   creating task's list into the new one in its creation call, beside the lineage stamp -- before the
   task is on a ready list, which a grant after `xTaskCreate*()` returns cannot guarantee on two cores.
   Depends on step 5 (the flag) and on the task lineage of step 2 (the same creation call).
10. **Footprint and context-switch cost** — three independent pieces, MPU variant only.
    `PendSV_Handler()` keeps the outgoing TCB in `r4` across `vTaskSwitchContext()` and branches past
    the MPU programming when the same task comes back. `vPortSVCHandler_C()`'s `default:` branch
    calls the weak `vApplicationInvalidSVCHook()`. `vSystemCallEnter()` clamps the diagnostic padding
    by the distance between `pulSystemCallStack` and `pulSystemCallStackLimit` rather than by the
    buffer length -- both are aligned inwards, so a clamp by the length would let the frame copy land
    below the buffer. Also drops the MPU variant's `portSTACK_LIMIT_PADDING`, which no MPU build reads.
    Depends on step 7 for the pointer pair.
11. **Deletion, slot reuse and the FPU frame at system call exit** — MPU variant, plus plain-port
    fix 8 carried over. `mpu_wrappers_v2_smp.c` replaces upstream's `MPU_vTaskDelete()`,
    `MPU_vQueueDelete()`, `MPU_vEventGroupDelete()` and `MPU_vStreamBufferDelete()`: every freed slot
    goes through `prvPortReleaseIndex()`, which clears its bit in every task's access control list in
    the same critical section, and a task delete claims the task atomically; an unprivileged deleter is
    refused a privileged target, its own recorded child included. `MPU_xPortTaskDeleteSettled()`
    waits for the task to leave its application system call first; `vSystemCallEnter()` parks a marked task
    instead of entering the next one. `port.c` keeps every task's settings on a list
    for the revocation walk, takes the critical section around every list write, and `ulSystemCallExit()` 
    copies back the frame size the call was entered with and drops the implementation's FP state when a call
    entered without one. Depends on steps 5, 7 and 9.
12. **Address wait** — MPU variant, opt-in through `configPICO_ADDRESS_WAIT_NOTIFY_INDEX`.
    `xMPU_SETTINGS` gains `pvAddressWait`; `port.c` gains `vPortAddressWaitPrepare()`,
    `xPortAddressWaitBlock()` and `uxPortAddressWake()`, a futex-style wait that notifies through
    the FromISR variant on a dedicated notification index. The tasks with an address recorded form a
    list of their own; the wake walks only that list under the ISR lock, and returns
    before the lock when it is empty -- a barrier and one load, safe because the prepare orders its
    list entry before the caller's load of the value with a barrier of its own.
13. **Per-task cleanup hook in both ports** — `vPortCleanUpTCB()` takes the TCB, the task serial, the
    TLS array and the task's privilege and is called last in `portCLEAN_UP_TCB()`, in every
    configuration of both ports: the MPU variant passes `xMPUSettings.ulTaskSerial` and
    `portTASK_IS_PRIVILEGED_FLAG`, the plain port 0 and `pdTRUE`, and the TLS argument is NULL without
    TLS slots. The plain port's macro becomes a sequence of the pico_sync cleanup and the hook,
    and gains the weak default and `portCLEAN_UP_TCB_HOOK`.
14. **No delete inside an application system call** — MPU variant only. `MPU_xPortTaskDeleteSettled()`
    never claims a task that is inside one: it marks it PENDING, kicks it every tick while it waits, and
    returns `portTASK_DELETE_DEFERRED` once the budget is spent, leaving the mark. `ulSystemCallExit()`
    parks a marked task as `vSystemCallEnter()` does -- the exit SVC's frame is pointed at
    `prvPortParkTaskForDelete()` -- and the park deletes the task through `MPU_vTaskDelete(NULL)`
    rather than waiting for a deleter that may have given up. The claim gains the outcome GONE, which
    the settled delete reads as success after a BUSY round. The kick is `vPortTaskDeleteKick()` (address
    wait and pico_sync notifications, replacing `vPortAddressWaitKick()`), plus `xTaskAbortDelay()`
    under `vTaskSuspendAll()` -- not allowed in the claim's critical section on SMP -- for a task between
    `xPortTaskEnterAbortableWait()` and `vPortTaskLeaveAbortableWait()`, the opt-in
    `portTASK_WAIT_ABORTABLE_FLAG`; an abort makes any `portMAX_DELAY` wait return early, which code
    outside such a bracket does not expect. Also `xPortTaskDeletePending()` and
    `uxPortCountChildren()`. Depends on steps 11 and 12.
15. **ISR-lock critical sections entered from a task** — MPU variant only. `vPortUnlinkTaskSettings()`,
    `xPortAddressWaitBlock()` and `uxPortAddressWake()` take the ISR lock alone and run in task context
    as well, but `vTaskEnterCriticalFromISR()` reads the core number before it raises BASEPRI: a task
    switched out in between takes the ISR lock and the nesting count in the other core's name, its exit
    releases nothing, and the next full critical section deadlocks the two cores against the task lock.
    `prvPortEnterIsrLockCritical()` / `prvPortExitIsrLockCritical()` raise BASEPRI first and restore it
    last, the kernel keeps the bookkeeping. Every new ISR-lock-only section that a task can reach goes
    through the pair. Depends on steps 11 and 12.
16. **Address-wait counters** — MPU variant only. `vPortAddressWaitPrepare()` takes an optional
    `PortAddressWaitCounter_t`: the port counts the task in under its lock and out wherever it takes it
    off the waiter list -- the end of `xPortAddressWaitBlock()`, the task's next prepare, 
    `vPortUnlinkTaskSettings()` for a deleted task -- never below 0, and copies the count to the mirror
    after every change. The caller decides what a counter stands for; the port only counts. 
    Depends on steps 12 and 15.
17. **Task lineage for a whole-lineage delete** — both variants. The plain port's `portmacro.h`
    gains `portSETUP_TCB()`, which `prvAddNewTaskToReadyList()` expands in its critical section while
    the creator is still the running task: the creator's `uxTCBNumber` goes into the new task's
    `uxTaskNumber`, the kernel's unread trace field, so the plain port keeps the same record the MPU
    variant keeps in `ulParentSerial` -- only with `configUSE_TRACE_FACILITY`, which both fields need.
    The MPU variant gains `MPU_xPortTaskFindChild()` and `vPortReparentChildren()`. Together they let 
    the consumer delete a lineage without remembering it: delete, hand the dead task's children to the
    root, search again. Depends on steps 11 and 14 for the claim and its PENDING mark.
18. **Read-only RAM region and the one-burst layout** — MPU variant only. Fixed region 3 is
    `portUNPRIVILEGED_READ_ONLY_RAM_REGION`, read only for both levels; the stack region moves to 4 and
    the configurable regions to 5-7, so both restore paths program the per-task block in one alias 
    burst from RNR = 4. Both paths call `vApplicationUnprivilegedReadOnlyRamHook()` with the MPU off,
    after the bursts and before the enable -- the only moment that RAM is writable. 
    Independent of the other steps except for the restore-path shape of step 10.
19. **System call boundary, handles and the restore fast path** — MPU variant only.
    - *Refused SVCs fault.* A refused SVC does not return behind its `svc`. One taken in handler mode
      keeps the exception number in the rewritten xPSR, which a return to handler mode requires.
    - *Restore fast path.* `xMPU_SETTINGS::ulRegionGeneration` comes from one counter in
      `vPortStoreTaskMPUSettings()`, and a restore path programs the MPU only when it differs from
      `ulPortProgrammedRegionGeneration[core]`.
    - *Region checks.* `vPortStoreTaskMPUSettings()` encodes into a local array, panics on settings
      outside region 2, a region over region 2 or a configurable region over the stack region, and
      stores a later change under `vTaskSuspendAll()`. `prvSetupMPU()` panics if
      `ACCESSCTRL.GPIO_NSMASK0/1` is not 0.
    - *Inline BASEPRI.* `portmacro.h` inlines the BASEPRI mask in every unit that defines
      `MPU_WRAPPERS_INCLUDED_FROM_API_FILE`. `prvTaskExitError()` calls `ulSetInterruptMask()` by name.
    - *Small items.* The strict `xPortIsAuthorizedToAccessBuffer()` is `noinline`, and the access control
      list is exactly `ceil(pool / 32)` words.
    - *`mpu_wrappers_v2_smp.c`.*
      - Renames upstream's writable `uxSystemCallImplementations` out of the way and defines a const
        copy.
      - Replaces `MPU_xTaskGetCurrentTaskHandleImpl()`, `MPU_xTaskGetIdleTaskHandleImpl()` and
        `MPU_uxTaskGetSystemStateImpl()`, and `MPU_xTimerCreate[Static]()`, whose callback finds its index through
        `usPortTimerIndexHash[]`.
      - Registers kernel tasks under one suspension.
    - *Fast-path hook.* `mpu_wrappers_v2_asm.c`'s unprivileged `MPU_xTaskGetCurrentTaskHandle()`
      branches to the weak `xApplicationUnprivilegedGetCurrentTaskHandle()`, whose default is
      `MPU_xTaskGetCurrentTaskHandleSystemCall()`; `xPortGetCurrentTaskExternalHandle()` is the cache
      read for a consumer override.

    Depends on steps 10, 11 and 18.
20. **pico_sync wait lists per primitive, one recursive-lock record, plain-port stack and tick
    fixes** — both variants unless noted.
    - *Wait lists.* `pxPortSyncWaitLists[]` holds `configPICO_SYNC_WAIT_LISTS_PER_LOCK` lists per spin
      lock, and `prvPortSyncListIndex()` picks one by a Fibonacci hash of the `lock_core` address.
    - *Recursive lock record.* `vPortRecursiveLock()` stays `static inline` in `portmacro.h`, because every
      critical section takes and releases both kernel locks.
    - *Tick core.* `configTICK_CORE` must be below `configNUMBER_OF_CORES`.
    - *Timed waits.* `prvGetTicksToWaitBefore()` rounds up without adding to the `int64_t` delay and
      clamps to `portMAX_DELAY - 1`.
    - *DCP state, plain port only.* `PendSV_Handler()` stores the six DCP words below the saved context
      only if they stay at or above PSPLIM, and restores them under the same condition; an overflow
      there is reported by the kernel's stack check, whose `portSTACK_LIMIT_PADDING` is those six words.

    Depends on steps 8 and 11 for the shape of the pico_sync code.
21. **System call stack size per task** — MPU variant only. `xMPU_SETTINGS` gains
    `ulChildSystemCallStackWords`, set by `ulPortSetChildSystemCallStackWords()` for the calling task
    (before the scheduler runs, a port static stands in for it); `pxPortInitialiseStack()` sizes a new
    unprivileged task's system call stack from the creator's value, 0 meaning
    `configSYSTEM_CALL_STACK_SIZE`. Read in the creator's context, like the lineage stamp; not
    inherited -- a new task starts at 0. What a creator may ask for on an unprivileged task's behalf is
    the consumer's policy. Depends on step 7.

Fork tags are `<kernel version>_<fork revision>`: a rebase onto a newer upstream bumps the suffix, a
kernel-pin move changes the prefix and restarts the suffix.

## GCC/RP2350_ARM_NTZ architecture

An SMP FreeRTOS port for the RP2350's dual Cortex-M33F, derived from the kernel's ARMv8-M port plus
Raspberry Pi's RP2040 SMP layer. `configENABLE_MPU=0`, `configENABLE_TRUSTZONE=0`,
`configRUN_FREERTOS_SECURE_ONLY=1` are the only supported combination (hence *NTZ*). Requires
kernel ≥ V11.2.0 (SMP lock macros take `xCoreID`) and pico-sdk ≥ 2.0.0.

- `non_secure/port.c`, `portasm.c` — the port proper. `LIB_PICO_MULTICORE` gates the multicore paths;
  `portGET_CORE_ID()` maps to `get_core_num()` when `configNUMBER_OF_CORES != 1`.
- `non_secure/rp2040_config.h` — port-level knobs (`configSUPPORT_PICO_SYNC_INTEROP`,
  `configSUPPORT_PICO_TIME_INTEROP`, `configTICK_CORE`, `configSMP_SPINLOCK_0/1`,
  `configUSE_DYNAMIC_EXCEPTION_HANDLERS`, `configPICO_SYNC_NOTIFY_INDEX`,
  `configPICO_SYNC_WAIT_LISTS_PER_LOCK`). Distinct from the consumer's `FreeRTOSConfig.h`.
- `non_secure/freertos_sdk_config.h` — injected into every SDK TU; this is what makes SDK
  `pico_sync` primitives and `sleep_*` interoperate with FreeRTOS tasks.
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
`add_subdirectory(${FREERTOS_PORT_PATH} FreeRTOS-Kernel)`, then appends its config directory
to `FreeRTOS-Kernel`'s INTERFACE includes so every TU sees the consumer's `FreeRTOSConfig.h`. 
The port's own `FREERTOS_KERNEL_PATH` fallback (`${CMAKE_CURRENT_LIST_DIR}/../../../../..`) assumes 
the port sits *inside* the kernel tree at `portable/ThirdParty/Community-Supported-Ports/` and is wrong
for this layout — never rely on it. The bundled `pico_sdk_import.cmake` / `FreeRTOS_Kernel_import.cmake`
are likewise unused here.

Building and flashing happens exclusively from the consuming project. Nothing in this repository can be
compiled standalone, so a change here is only verified by a full LTO build of the consumer.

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
