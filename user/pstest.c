
#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

static struct pinfo procs[NPROC];

static void
assert_true(int cond, const char *msg)
{
  if (!cond) {
    printf("FAIL: %s\n", msg);
    exit(1);
  }
}

static const struct pinfo *
find_proc(const struct pinfo *arr, int n, int pid)
{
  for (int i = 0; i < n; i++) {
    if (arr[i].pid == pid)
      return &arr[i];
  }

  return 0;
}

static void
test_invalid_args(void)
{
  char *top = sbrk(0);

  assert_true(getprocs(0, 10) == -1,
              "NULL buf should return -1");

  assert_true(getprocs(procs, 0) == -1,
              "max == 0 should return -1");

  assert_true(getprocs(procs, -1) == -1,
              "max < 0 should return -1");

  assert_true(getprocs((struct pinfo *)0xdeadbeefUL, 10) == -1,
              "unmapped buf should return -1");

  assert_true(getprocs((struct pinfo *)0x10UL, 10) == -1,
              "read-only text buf should return -1");

  if (top != SBRK_ERROR &&
      (uint64)top >= sizeof(struct pinfo)) {

    struct pinfo *edge =
        (struct pinfo *)(top - sizeof(struct pinfo) / 2);

    assert_true(getprocs(edge, NPROC) == -1,
                "buf crossing p->sz should return -1");
  }

  printf("PASS: invalid arguments\n");
}

static void
test_max_bounds(void)
{
  struct pinfo small[4];

  int total = getprocs(procs, NPROC);

  assert_true(total >= 3 && total < NPROC,
              "total procs should be between 3 and NPROC");

  memset(small, 0, sizeof(small));

  small[2].pid = 0x12345678;

  assert_true(getprocs(small, 2) == 2,
              "max=2 should return 2");

  assert_true(small[2].pid == 0x12345678,
              "max=2 must not write past 2 entries");

  memset(small, 0, sizeof(small));

  small[1].pid = 0x76543210;

  assert_true(getprocs(small, 1) == 1,
              "max=1 should return 1");

  assert_true(small[1].pid == 0x76543210,
              "max=1 must not write past 1 entry");

  printf("PASS: max < total (%d) and max > total (%d)\n",
         2, NPROC);
}

static void
test_children_and_ps(void)
{
  int parent_pid = getpid();

  int pfd[2];
  int busy_gate[2];

  int sleep1;
  int sleep2;
  int busy;
  int ps_pid;

  int n;
  int ready = 0;

  const struct pinfo *pi;

  char token;

  assert_true(pipe(pfd) == 0, "sleep pipe");
  assert_true(pipe(busy_gate) == 0, "busy gate pipe");

  // --------------------------------------------------
  // Child 1: waits in read(), therefore SLEEPING.
  // --------------------------------------------------

  sleep1 = fork();

  assert_true(sleep1 >= 0, "fork sleep1");

  if (sleep1 == 0) {
    char c;

    close(pfd[1]);

    close(busy_gate[0]);
    close(busy_gate[1]);

    read(pfd[0], &c, 1);

    close(pfd[0]);

    exit(0);
  }

  // --------------------------------------------------
  // Child 2: waits in read(), therefore SLEEPING.
  // --------------------------------------------------

  sleep2 = fork();

  assert_true(sleep2 >= 0, "fork sleep2");

  if (sleep2 == 0) {
    char c;

    close(pfd[1]);

    close(busy_gate[0]);
    close(busy_gate[1]);

    read(pfd[0], &c, 1);

    close(pfd[0]);

    exit(0);
  }

  // --------------------------------------------------
  // Child 3: waits for parent's signal.
  // It stays alive during the snapshot and ps test.
  // --------------------------------------------------

  busy = fork();

  assert_true(busy >= 0, "fork busy");

  if (busy == 0) {
    volatile uint64 acc = 0;

    close(pfd[0]);
    close(pfd[1]);

    close(busy_gate[1]);

    // Wait until parent releases this child.
    if (read(busy_gate[0], &token, 1) != 1)
      exit(1);

    close(busy_gate[0]);

    // Simulate CPU-intensive work.
    int start = uptime();

    while (uptime() - start < 30)
      acc++;

    exit(0);
  }

  // --------------------------------------------------
  // Parent closes unused descriptors.
  // --------------------------------------------------

  close(pfd[0]);
  close(busy_gate[0]);

  // --------------------------------------------------
  // Wait until sleep1 and sleep2 are SLEEPING.
  // --------------------------------------------------

  printf("Waiting for sleeping children...\n");

  for (int tries = 0; tries < 100; tries++) {

    n = getprocs(procs, NPROC);

    const struct pinfo *p1 =
        find_proc(procs, n, sleep1);

    const struct pinfo *p2 =
        find_proc(procs, n, sleep2);

    if (p1 && p1->state == SLEEPING &&
        p2 && p2->state == SLEEPING) {

      ready = 1;
      break;
    }

    pause(1);
  }

  assert_true(ready,
              "sleeping children did not reach SLEEPING");

  // --------------------------------------------------
  // Snapshot validation.
  // --------------------------------------------------

  n = getprocs(procs, NPROC);

  assert_true(n >= 6,
              "expected init, sh, parent and 3 children");

  // Check init.
  pi = find_proc(procs, n, 1);

  assert_true(pi != 0 && pi->ppid == 0,
              "init should have ppid 0");

  // Check parent.
  pi = find_proc(procs, n, parent_pid);

  assert_true(pi != 0 &&
                  pi->state == RUNNING &&
                  strcmp(pi->name, "pstest") == 0,
              "parent pstest should be RUNNING");

  // Check sleep1.
  pi = find_proc(procs, n, sleep1);

  assert_true(pi != 0 &&
                  pi->ppid == parent_pid &&
                  pi->state == SLEEPING &&
                  pi->sz > 0 &&
                  strcmp(pi->name, "pstest") == 0,
              "sleep1 should be SLEEPING with correct ppid");

  // Check sleep2.
  pi = find_proc(procs, n, sleep2);

  assert_true(pi != 0 &&
                  pi->ppid == parent_pid &&
                  pi->state == SLEEPING &&
                  pi->sz > 0 &&
                  strcmp(pi->name, "pstest") == 0,
              "sleep2 should be SLEEPING with correct ppid");

  // Check busy child.
  // It is intentionally SLEEPING on busy_gate here.
  pi = find_proc(procs, n, busy);

  assert_true(pi != 0 &&
                  pi->ppid == parent_pid &&
                  pi->state == SLEEPING &&
                  pi->sz > 0 &&
                  strcmp(pi->name, "pstest") == 0,
              "busy child should be SLEEPING with correct ppid");

  printf("PASS: forked children PID/PPID/state/name\n");

  // --------------------------------------------------
  // Run ps while all three children are still alive.
  // --------------------------------------------------

  printf("\n--- ps output with active children ---\n");

  ps_pid = fork();

  assert_true(ps_pid >= 0, "fork ps");

  if (ps_pid == 0) {
    char *argv[] = {"ps", 0};

    close(pfd[1]);
    close(busy_gate[1]);

    exec("ps", argv);

    fprintf(2, "exec ps failed\n");

    exit(1);
  }

  wait(0);

  printf("--------------------------------------\n");

  // --------------------------------------------------
  // Release sleeping children.
  // Closing pfd[1] makes their read() return 0.
  // --------------------------------------------------

  close(pfd[1]);

  // --------------------------------------------------
  // Release busy child and let it finish.
  // --------------------------------------------------

  assert_true(write(busy_gate[1], "B", 1) == 1,
              "release busy child");

  close(busy_gate[1]);

  // Reap all three children.
  for (int i = 0; i < 3; i++)
    wait(0);

  printf("PASS: child cleanup and wait\n");
}

static void
test_zombie_state(void)
{
  int parent_pid = getpid();

  int zpid = fork();

  assert_true(zpid >= 0, "fork zombie");

  if (zpid == 0)
    exit(0);

  // Give child time to exit.
  pause(2);

  int n = getprocs(procs, NPROC);

  assert_true(n > 0, "getprocs with zombie");

  const struct pinfo *pi =
      find_proc(procs, n, zpid);

  assert_true(pi != 0 &&
                  pi->ppid == parent_pid &&
                  pi->state == ZOMBIE,
              "exited child should appear as ZOMBIE before wait");

  wait(0);

  printf("PASS: zombie state\n");
}

int
main(void)
{
  test_invalid_args();

  test_max_bounds();

  test_children_and_ps();

  test_zombie_state();

  printf("\nALL PSTEST CHECKS PASSED\n");

  exit(0);
}
