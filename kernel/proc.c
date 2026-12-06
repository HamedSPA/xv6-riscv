#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"


struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

#ifdef SCHEDULER_MLFQ
static struct spinlock rng_lock;
static uint64 rng_state = 1;
static int rr_last[NCPU];
#endif

// Linux-compatible nice [-20, 19] -> weight table (nice 0 => 1024).
static const int cfs_prio_to_weight[40] = {
  /* -20 */ 88761, 71755, 56483, 46273, 36291,
  /* -15 */ 29154, 23254, 18705, 14949, 11916,
  /* -10 */  9548,  7620,  6100,  4904,  3906,
  /*  -5 */  3121,  2501,  1991,  1586,  1277,
  /*   0 */  1024,   820,   655,   526,   423,
  /*   5 */   335,   272,   215,   172,   137,
  /*  10 */   110,    87,    70,    56,    45,
  /*  15 */    36,    29,    23,    18,    15,
};

static int
cfs_nice_to_weight(int nice)
{
  if (nice < CFS_NICE_MIN)
    nice = CFS_NICE_MIN;
  if (nice > CFS_NICE_MAX)
    nice = CFS_NICE_MAX;
  return cfs_prio_to_weight[nice - CFS_NICE_MIN];
}

#ifdef SCHEDULER_CFS
// Return the minimum vruntime across all RUNNABLE or RUNNING processes.
// Must be called with no p->lock held.
static uint64
cfs_min_vruntime(void)
{
  struct proc *p;
  uint64 min_vr = 0;
  int found = 0;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE || p->state == RUNNING) {
      if (!found || p->vruntime < min_vr) {
        min_vr = p->vruntime;
        found = 1;
      }
    }
    release(&p->lock);
  }
  return found ? min_vr : 0;
}
#endif

// Read the global tick counter without nesting tickslock under p->lock.
static uint64
mlfq_ticks(void)
{
  uint t;
  acquire(&tickslock);
  t = ticks;
  release(&tickslock);
  return t;
}

#ifdef SCHEDULER_MLFQ
static uint
mlfq_random100(void)
{
  uint64 x;
  acquire(&rng_lock);
  // LCG: x(n+1) = (1103515245*x(n) + 12345) mod 2^31.
  rng_state = (1103515245ULL * rng_state + 12345ULL) & 0x7fffffffULL;
  x = rng_state;
  release(&rng_lock);
  return (uint)(x % 100);
}
#endif

extern void forkret(void);
static void freeproc(struct proc *p);

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;

  for (p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if (pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int)(p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;

  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
#ifdef SCHEDULER_MLFQ
  initlock(&rng_lock, "mlfq_rng");
  rng_state = 1;
  for (int i = 0; i < NCPU; i++)
    rr_last[i] = NPROC - 1;
#endif
  for (p = proc; p < &proc[NPROC]; p++) {
    initlock(&p->lock, "proc");
    p->state = UNUSED;
    p->kstack = KSTACK((int)(p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu *
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc *
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;

  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc *
allocproc(void)
{
  struct proc *p;
  uint64 now = mlfq_ticks();

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;

  // New processes begin in the lowest-priority MLFQ queue.
  p->queue = MLFQ_Q3;
  p->queue_entry_tick = now;
  p->waiting_time = 0;
  p->burst_time = 2;
  p->confidence = 50;
  p->quantum_ticks = 0;
  p->q2_select_count = 0;

  // Default CFS parameters: nice = 0, weight = 1024.
  p->nice = CFS_DEFAULT_NICE;
  p->weight = CFS_DEFAULT_WEIGHT;
  p->vruntime = 0;
  p->cfs_slice = CFS_MIN_GRAN;

  // Allocate a trapframe page.
  if ((p->trapframe = (struct trapframe *)kalloc()) == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if (p->pagetable == 0) {
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if (p->trapframe)
    kfree((void *)p->trapframe);
  p->trapframe = 0;
  if (p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  p->sz = 0;
  p->pid = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
  p->queue = MLFQ_Q3;
  p->queue_entry_tick = 0;
  p->waiting_time = 0;
  p->burst_time = 2;
  p->confidence = 50;
  p->quantum_ticks = 0;
  p->nice = CFS_DEFAULT_NICE;
  p->weight = CFS_DEFAULT_WEIGHT;
  p->vruntime = 0;
  p->cfs_slice = CFS_MIN_GRAN;
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if (pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if (mappages(pagetable, TRAMPOLINE, PGSIZE, (uint64)trampoline,
               PTE_R | PTE_X) < 0) {
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if (mappages(pagetable, TRAPFRAME, PGSIZE, (uint64)(p->trapframe),
               PTE_R | PTE_W) < 0) {
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;

  p->cwd = namei("/");

  // init is the only process created at boot and is exempt from Q3.
  p->queue = MLFQ_Q1;
  p->waiting_time = 0;
  p->quantum_ticks = 0;
  p->state = RUNNABLE;

  release(&p->lock);
}

// Grow or shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->sz;
  if (n > 0) {
    if (sz + n > TRAPFRAME) {
      return -1;
    }
    if ((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if (n < 0) {
    sz = uvmdealloc(p->pagetable, sz, sz + n);
  }
  p->sz = sz;
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if ((np = allocproc()) == 0) {
    return -1;
  }

  // Copy user memory from parent to child.
  if (uvmcopy(p->pagetable, np->pagetable, p->sz) < 0) {
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for (i = 0; i < NOFILE; i++)
    if (p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  uint64 now = mlfq_ticks();
#ifdef SCHEDULER_CFS
  uint64 min_vr = cfs_min_vruntime();
#endif
  acquire(&np->lock);
  np->queue_entry_tick = now;
  np->waiting_time = 0;
  np->quantum_ticks = 0;
#ifdef SCHEDULER_CFS
  if (min_vr > np->vruntime)
    np->vruntime = min_vr;
#endif
  np->state = RUNNABLE;
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for (pp = proc; pp < &proc[NPROC]; pp++) {
    if (pp->parent == p) {
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if (p == initproc)
    panic("init exiting");

  // Close all open files.
  for (int fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd]) {
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);

  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for (;;) {
    // Scan through table looking for exited children.
    havekids = 0;
    for (pp = proc; pp < &proc[NPROC]; pp++) {
      if (pp->parent == p) {
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if (pp->state == ZOMBIE) {
          // Found one.
          pid = pp->pid;
          if (addr != 0 &&
              copyout(p->pagetable, p->sz, addr, (char *)&pp->xstate,
                      sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          pp->parent = 0;
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if (!havekids || killed(p)) {
      release(&wait_lock);
      return -1;
    }

    // Wait for a child to exit.
    sleep_prepare(p); //DOC: wait-sleep
    release(&wait_lock);
    sleep();
    acquire(&wait_lock);
  }
}

#ifdef SCHEDULER_MLFQ
struct mlfq_candidate {
  struct proc *p;
  int burst;
  int confidence;
  uint64 entered;
  int pid;
};

static struct proc *
mlfq_pick_q1(int cpu, int *chosen_index)
{
  int start = (rr_last[cpu] + 1) % NPROC;
  for (int off = 0; off < NPROC; off++) {
    int idx = (start + off) % NPROC;
    struct proc *p = &proc[idx];
    acquire(&p->lock);
    int ok = p->state == RUNNABLE && p->queue == MLFQ_Q1;
    release(&p->lock);
    if (ok) {
      *chosen_index = idx;
      return p;
    }
  }
  return 0;
}

static struct proc *
mlfq_pick_q2(void)
{
  struct mlfq_candidate a[NPROC];
  int n = 0;
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->queue == MLFQ_Q2) {
      a[n].p = p;
      a[n].burst = p->burst_time;
      a[n].confidence = p->confidence;
      a[n].entered = p->queue_entry_tick;
      a[n].pid = p->pid;
      n++;
    }
    release(&p->lock);
  }
  // Stable insertion sort by burst, then queue-entry time, then PID.
  for (int i = 1; i < n; i++) {
    struct mlfq_candidate v = a[i];
    int j = i - 1;
    while (j >= 0 && (a[j].burst > v.burst ||
           (a[j].burst == v.burst && a[j].entered > v.entered) ||
           (a[j].burst == v.burst && a[j].entered == v.entered && a[j].pid > v.pid))) {
      a[j + 1] = a[j];
      j--;
    }
    a[j + 1] = v;
  }
  for (int i = 0; i < n; i++) {
    if (i == n - 1 || (int)mlfq_random100() <= a[i].confidence)
      return a[i].p;
  }
  return 0;
}

static struct proc *
mlfq_pick_q3(void)
{
  struct proc *best = 0;
  uint64 oldest = ~(uint64)0;
  int bestpid = 0x7fffffff;
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE && p->queue == MLFQ_Q3 &&
        (best == 0 || p->queue_entry_tick < oldest ||
         (p->queue_entry_tick == oldest && p->pid < bestpid))) {
      best = p;
      oldest = p->queue_entry_tick;
      bestpid = p->pid;
    }
    release(&p->lock);
  }
  return best;
}

static struct proc *
mlfq_pick_next(int cpu, int *q1idx)
{
  struct proc *p = mlfq_pick_q1(cpu, q1idx);
  if (p) return p;
  p = mlfq_pick_q2();
  if (p) return p;
  return mlfq_pick_q3();
}
#elif defined(SCHEDULER_CFS)
static struct proc *
cfs_pick_next(uint64 *total_weight_out)
{
  struct proc *best = 0;
  uint64 best_vr = 0;
  int best_pid = 0;
  uint64 total_weight = 0;

  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE || p->state == RUNNING) {
      total_weight += (uint64)p->weight;
    }
    if (p->state == RUNNABLE) {
      if (best == 0 || p->vruntime < best_vr ||
          (p->vruntime == best_vr && p->pid < best_pid)) {
        best = p;
        best_vr = p->vruntime;
        best_pid = p->pid;
      }
    }
    release(&p->lock);
  }
  *total_weight_out = total_weight;
  return best;
}
#endif

// Per-CPU process scheduler. Selection is compile-time configurable.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();
  c->proc = 0;
  for (;;) {
    intr_on();
    intr_off();
    int found = 0;
#ifdef SCHEDULER_MLFQ
    int q1idx = -1;
    p = mlfq_pick_next(cpuid(), &q1idx);
    if (p) {
      acquire(&p->lock);
      // Revalidate after taking the lock: another CPU may have won it.
      if (p->state == RUNNABLE && p->queue >= MLFQ_Q1 && p->queue <= MLFQ_Q3) {
        if (p->queue == MLFQ_Q1 && q1idx >= 0)
          rr_last[cpuid()] = q1idx;
        if(p->queue == MLFQ_Q2) {
          p->q2_select_count++;

          printk("Q2_DISPATCH PID=%d BURST=%d COUNT=%d\n",
                p->pid,
                p->burst_time,
                p->q2_select_count);
}    
        p->state = RUNNING;
        p->waiting_time = 0;
        p->quantum_ticks = 0;
        c->proc = p;
        swtch(&c->context, &p->context);
        mycpu()->intena = 0;
        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
#elif defined(SCHEDULER_CFS)
    int retry_immediately = 0;
    uint64 total_weight = 0;
    p = cfs_pick_next(&total_weight);
    if (p) {
      acquire(&p->lock);
      // Revalidate after taking the lock: another CPU may have dispatched p.
      if (p->state == RUNNABLE) {
        uint64 w = (uint64)p->weight;
        if (total_weight < w)
          total_weight = w;
        uint64 slice = (CFS_PERIOD * w) / total_weight;
        if (slice < CFS_MIN_GRAN)
          slice = CFS_MIN_GRAN;
        p->cfs_slice = (int)slice;
        p->quantum_ticks = 0;
        p->state = RUNNING;
        c->proc = p;
        swtch(&c->context, &p->context);
        mycpu()->intena = 0;
        c->proc = 0;
        found = 1;
      } else {
        retry_immediately = 1;
      }
      release(&p->lock);
    }
    if (!found && !retry_immediately)
      asm volatile("wfi");
    continue;
#else
    for (p = proc; p < &proc[NPROC]; p++) {
      acquire(&p->lock);
      if (p->state == RUNNABLE) {
        p->state = RUNNING;
        c->proc = p;
        swtch(&c->context, &p->context);
        mycpu()->intena = 0;
        c->proc = 0;
        found = 1;
      }
      release(&p->lock);
    }
#endif
    if (!found)
      asm volatile("wfi");
  }
}

// Called once per global clock tick (on CPU 0). Only RUNNABLE time ages.
void
mlfq_clock_tick(void)
{
#ifdef SCHEDULER_MLFQ
  uint64 now = mlfq_ticks();
  for (struct proc *p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state == RUNNABLE) {
      p->waiting_time++;
      if ((p->queue == MLFQ_Q2 || p->queue == MLFQ_Q3) &&
          p->waiting_time >= MLFQ_AGING_TICKS) {
        p->queue--;
        p->waiting_time = 0;
        p->queue_entry_tick = now;
        p->quantum_ticks = 0;
      }
    }
    release(&p->lock);
  }
#endif
}

// Decide whether a timer interrupt should preempt the current process.
int
scheduler_tick(void)
{
#ifdef SCHEDULER_MLFQ
  struct proc *p = myproc();
  int should = 0;
  if (p == 0) return 0;
  acquire(&p->lock);
  if (p->state == RUNNING) {
    if (p->queue == MLFQ_Q1) {
      p->quantum_ticks++;
      if (p->quantum_ticks >= RR_QUANTUM)
        should = 1;
    } else if (p->queue == MLFQ_Q2) {
      // Q2 is timer-preemptible; this also lets newly-ready Q1 tasks run.
      should = 1;
    }
    // Q3 is intentionally non-preemptive on timer interrupts.
  }
  release(&p->lock);
  return should;
#elif defined(SCHEDULER_CFS)
  struct proc *p = myproc();
  int should = 0;
  if (p == 0) return 0;
  acquire(&p->lock);
  if (p->state == RUNNING) {
    p->vruntime += (1024ULL * CFS_VRUNTIME_SCALE) / (uint64)p->weight;
    p->quantum_ticks++;
    if (p->quantum_ticks >= p->cfs_slice)
      should = 1;
  }
  release(&p->lock);
  return should;
#else
  return 1;
#endif
}

// Set the caller's estimated CPU burst and confidence for Q2 experiments.
int
ksetburst(int burst, int confidence)
{
  struct proc *p = myproc();
  if (burst <= 0 || confidence < 0 || confidence > 100)
    return -1;
  acquire(&p->lock);
  p->burst_time = burst;
  p->confidence = confidence;
  release(&p->lock);
  return 0;
}

// Set the nice value (and derived CFS weight) for process pid.
int
ksetnice(int pid, int nice)
{
  struct proc *p;
  if (pid <= 0 || nice < CFS_NICE_MIN || nice > CFS_NICE_MAX)
    return -1;

  int w = cfs_nice_to_weight(nice);
  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED && p->state != ZOMBIE && p->pid == pid) {
      p->nice = nice;
      p->weight = w;
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if (!holding(&p->lock))
    panic("sched p->lock");
  if (mycpu()->noff != 1)
    panic("sched locks");
  if (p->state == RUNNING)
    panic("sched RUNNING");
  if (intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  uint64 now = mlfq_ticks();
  acquire(&p->lock);
  p->queue_entry_tick = now;
  p->waiting_time = 0;
  p->state = RUNNABLE;
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    first = 0;

    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){"/init", 0});
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Register current process as waiting for wakeups on chan.
void
sleep_prepare(void *chan)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (chan == 0)
    panic("sleep_prepare: zero chan");
  p->chan = chan;
  release(&p->lock);
}

// Put the thread to sleep.  Assumes sleep_prepare() was called before.
// If the channel registered by sleep_prepare() has been woken up in
// the meantime, do not go to sleep, and instead return immediately.
void
sleep(void)
{
  struct proc *p = myproc();

  acquire(&p->lock);
  if (p->chan != 0) {
    p->state = SLEEPING;
    sched();
  }
  release(&p->lock);
}

// Wake up all processes sleeping on channel chan.
void
wakeup(void *chan)
{
  struct proc *p;
  uint64 now = mlfq_ticks();
#ifdef SCHEDULER_CFS
  uint64 min_vr = cfs_min_vruntime();
#endif

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->chan == chan) {
      // If the process is waiting for wakeups on this channel,
      // signal that the wakeup happened by clearing p->chan.
      p->chan = 0;

      // If this waiting process has gotten so far as to actually
      // go to sleep, also set it back to RUNNING.
      if (p->state == SLEEPING) {
        p->queue_entry_tick = now;
        p->waiting_time = 0;
        p->quantum_ticks = 0;
#ifdef SCHEDULER_CFS
        if (min_vr > p->vruntime)
          p->vruntime = min_vr;
#endif
        p->state = RUNNABLE;
      }
    }
    release(&p->lock);
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;
  uint64 now = mlfq_ticks();
#ifdef SCHEDULER_CFS
  uint64 min_vr = cfs_min_vruntime();
#endif

  if (pid == 0)
    return -1;

  for (p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if (p->pid == pid) {
      p->killed = 1;
      if (p->state == SLEEPING) {
        // Wake process from sleep().
        p->queue_entry_tick = now;
        p->waiting_time = 0;
        p->quantum_ticks = 0;
#ifdef SCHEDULER_CFS
        if (min_vr > p->vruntime)
          p->vruntime = min_vr;
#endif
        p->state = RUNNABLE;
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;

  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if (user_dst) {
    return copyout(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if (user_src) {
    return copyin(p->pagetable, p->sz, dst, src, len);
  } else {
    memmove(dst, (char *)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
    // clang-format off
    [UNUSED]    = "unused",
    [USED]      = "used",
    [SLEEPING]  = "sleep ",
    [RUNNABLE]  = "runble",
    [RUNNING]   = "run   ",
    [ZOMBIE]    = "zombie"
    // clang-format on
  };
  struct proc *p;
  char *state;

  printk("\n");
  for (p = proc; p < &proc[NPROC]; p++) {
    if (p->state == UNUSED)
      continue;
    if (p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
#ifdef SCHEDULER_CFS
    printk("%d %s nice=%d weight=%d vruntime=%lu %s",
           p->pid, state, p->nice, p->weight, p->vruntime, p->name);
#else
    printk("%d %s %s", p->pid, state, p->name);
#endif
    printk("\n");
  }
}

// Copy process info for up to max non-UNUSED processes to user address addr.
// Returns the number of processes written, or -1 on invalid arguments or error.
int
kgetprocs(uint64 addr, int max)
{
  struct proc *p;
  struct pinfo *tmp;
  struct proc *cur = myproc();
  int limit, max_per_page, count = 0;

  if (addr == 0 || max <= 0)
    return -1;

  // Allocate temporary buffer on the heap rather than the 4KB kernel stack
  // so future extensions to struct pinfo never risk kernel stack overflow.
  tmp = (struct pinfo *)kalloc();
  if (tmp == 0)
    return -1;
  memset(tmp, 0, PGSIZE);

  max_per_page = PGSIZE / sizeof(struct pinfo);
  limit = max < NPROC ? max : NPROC;
  if (limit > max_per_page)
    limit = max_per_page;

  // Hold wait_lock before p->lock (matching kwait) so p->parent stays valid.
  acquire(&wait_lock);
  for (p = proc; p < &proc[NPROC] && count < limit; p++) {
    acquire(&p->lock);
    if (p->state != UNUSED) {
      struct pinfo *pi = &tmp[count++];
      pi->pid = p->pid;
      pi->ppid = p->parent ? p->parent->pid : 0;
      pi->state = p->state;
      pi->sz = p->sz;
      pi->queue = p->queue;
      pi->waiting_time = p->waiting_time;
      pi->burst_time = p->burst_time;
      pi->confidence = p->confidence;
      pi->q2_select_count = p->q2_select_count;
      pi->nice = p->nice;
      pi->weight = p->weight;
      pi->vruntime = p->vruntime;
      safestrcpy(pi->name, p->name, sizeof(pi->name));
    }
    release(&p->lock);
  }
  release(&wait_lock);

  // Copy out after releasing all locks since copyout may fault or block.
  if (count > 0 &&
      copyout(cur->pagetable, cur->sz, addr, (char *)tmp,
              (uint64)count * sizeof(struct pinfo)) < 0) {
    kfree(tmp);
    return -1;
  }

  kfree(tmp);
  return count;
}
