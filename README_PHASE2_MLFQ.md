# xv6-RISC-V Phase 2: MLFQ Scheduler

This package implements the Phase 2 MLFQ requirements from the supplied OS project PDF (pages 9–13). The CFS section is marked as a bonus in the assignment and is not included here.

## Scheduling policies

- **Q1 (highest priority):** Round Robin. A process is preempted after `RR_QUANTUM` = 5 timer ticks.
- **Q2:** Approximate SJF. Runnable processes are sorted by ascending `burst_time` (ties: earlier queue-entry tick, then PID). In that order, each candidate is accepted when an LCG-generated value in `[0, 99]` is less than or equal to its `confidence`; the final candidate is always selected.
- **Q3 (lowest priority):** FCFS by the most recent `queue_entry_tick`. Timer interrupts do not preempt a Q3 process. It leaves the CPU when it exits or voluntarily blocks (for example, `sleep`).
- **Priority:** Q1 > Q2 > Q3.
- **New processes:** start in Q3. `init` and `sh` are placed in Q1.
- **Aging:** every 800 ticks spent RUNNABLE in Q3 promotes a process to Q2; another 800 RUNNABLE ticks in Q2 promotes it to Q1. Waiting time is counted only while RUNNABLE and reset on dispatch, promotion, or CPU relinquish/re-entry.

The LCG uses `a=1103515245`, `c=12345`, and `m=2^31`, with a lock protecting its shared state.

## Build and run

Use the normal RISC-V GCC/binutils toolchain installed in the course Docker image:

```sh
make clean
make qemu SCHEDULER=MLFQ CPUS=1
```

For the multi-core check:

```sh
make clean
make qemu SCHEDULER=MLFQ CPUS=3
```

The default scheduler remains RR:

```sh
make clean
make qemu SCHEDULER=RR CPUS=1
```

`SCHEDULER` is selected at compile time through the Makefile's `-DSCHEDULER_...` define. Clean before switching scheduler values so stale object files are not reused.

## User programs

- `ps`: displays PID, PPID, state, size, queue, waiting time, burst estimate, confidence, and name.
- `pstest`: existing Phase 1 `getprocs` regression test.
- `mlfqtest`: creates CPU-bound child workloads with different burst/confidence estimates and prints process-table snapshots. Run it from the xv6 shell:

```sh
mlfqtest
ps
```

For Q2 experiments, a process can set its own estimate with:

```c
setburst(burst_time, confidence); // burst_time > 0, confidence 0..100
```

This helper is exposed as system call 24; `getprocs` remains system call 23.

## Notes

- `waiting_time`, `queue_entry_tick`, `queue`, `burst_time`, `confidence`, and `quantum_ticks` are protected by each process's `p->lock`.
- The RNG state has a separate lock.
- The scheduler revalidates a selected process under `p->lock` before changing it to RUNNING, which prevents two CPUs from dispatching the same process.
- Run both the single-core and multi-core configurations. The source was compile-checked in this environment, but QEMU was unavailable here, so runtime scheduling behavior still needs to be tested in the course Docker environment.
