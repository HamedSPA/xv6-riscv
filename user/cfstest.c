#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/pinfo.h"
#include "user/user.h"

#define DEFAULT_DURATION 120

struct child_result {
  int idx;
  int pid;
  int nice;
  uint64 count;
};

static struct pinfo table[NPROC];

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
print_ratio_x100(uint64 num, uint64 den)
{
  if (den == 0) {
    printf("N/A");
    return;
  }
  uint64 scaled = (num * (uint64)100 + den / 2) / den;
  uint64 whole = scaled / 100;
  uint64 frac = scaled % 100;
  printf("%lu.%s%lu", whole, frac < 10 ? "0" : "", frac);
}

static void
test_setnice_validation(void)
{
  int self = getpid();
  const struct pinfo *pi;
  int n;

  printf("\n[Test 1] setnice validation & weight mapping\n");

  assert_true(setnice(self, -21) == -1, "nice -21 must fail");
  assert_true(setnice(self, 20) == -1, "nice 20 must fail");
  assert_true(setnice(-1, 0) == -1, "pid -1 must fail");
  assert_true(setnice(0, 0) == -1, "pid 0 must fail");
  assert_true(setnice(99999, 0) == -1, "non-existent pid must fail");

  int test_nices[] = {-20, -5, 0, 5, 10, 19};
  int expected_weights[] = {88761, 3121, 1024, 335, 110, 15};
  int count = sizeof(test_nices) / sizeof(test_nices[0]);

  for (int i = 0; i < count; i++) {
    assert_true(setnice(self, test_nices[i]) == 0, "valid setnice failed");
    n = getprocs(table, NPROC);
    assert_true(n > 0, "getprocs failed");
    pi = find_proc(table, n, self);
    assert_true(pi != 0, "self not found in getprocs");
    assert_true(pi->nice == test_nices[i], "nice mismatch in pinfo");
    assert_true(pi->weight == expected_weights[i], "weight mismatch in pinfo");
  }

  assert_true(setnice(self, 0) == 0, "restore nice 0");
  printf("PASS: setnice validation & weight table\n");
}

static void
run_cpu_share_experiment(const char *label, const int *nices, int nchildren,
                         int duration)
{
  int gate[2];
  int ready[2];
  int res[2];
  int pids[8];
  struct child_result results[8];
  memset(results, 0, sizeof(results));

  assert_true(nchildren <= 8, "too many children");
  assert_true(pipe(gate) == 0, "gate pipe");
  assert_true(pipe(ready) == 0, "ready pipe");
  assert_true(pipe(res) == 0, "res pipe");

  printf("\n[%s] (%d children, duration=%d ticks)\n",
         label, nchildren, duration);

  for (int i = 0; i < nchildren; i++) {
    int pid = fork();
    assert_true(pid >= 0, "fork failed");
    if (pid == 0) {
      close(gate[1]);
      close(ready[0]);
      close(res[0]);

      char ack = 'R';
      write(ready[1], &ack, 1);
      close(ready[1]);

      // Wait until parent sets nice values and sends shared end_tick.
      int end_tick = 0;
      read(gate[0], &end_tick, sizeof(end_tick));
      close(gate[0]);

      uint64 count = 0;
      while (uptime() < end_tick) {
        for (volatile int k = 0; k < 256; k++)
          ;
        count++;
      }

      struct child_result r;
      r.idx = i;
      r.pid = getpid();
      r.nice = nices[i];
      r.count = count;
      write(res[1], &r, sizeof(r));
      close(res[1]);
      exit(0);
    }
    pids[i] = pid;
  }

  close(gate[0]);
  close(ready[1]);
  close(res[1]);

  // Wait for all children to reach the gate, then configure nice values.
  for (int i = 0; i < nchildren; i++) {
    char ack;
    assert_true(read(ready[0], &ack, 1) == 1, "ready read");
  }
  close(ready[0]);

  for (int i = 0; i < nchildren; i++) {
    assert_true(setnice(pids[i], nices[i]) == 0, "parent setnice child");
  }

  // Release all children simultaneously with a common deadline.
  int end_tick = uptime() + duration;
  for (int i = 0; i < nchildren; i++) {
    assert_true(write(gate[1], &end_tick, sizeof(end_tick)) == sizeof(end_tick),
                "gate write");
  }
  close(gate[1]);

  // Halfway through, snapshot process table to inspect live vruntime & weights.
  pause(duration / 2);
  int n = getprocs(table, NPROC);
  printf("Mid-run snapshot:\n");
  for (int i = 0; i < nchildren; i++) {
    const struct pinfo *pi = find_proc(table, n, pids[i]);
    if (pi) {
      printf("  pid=%d nice=%d weight=%d vruntime=%lu\n",
             pi->pid, pi->nice, pi->weight, pi->vruntime);
    }
  }

  for (int i = 0; i < nchildren; i++) {
    struct child_result r;
    assert_true(read(res[0], &r, sizeof(r)) == sizeof(r), "result read");
    results[r.idx] = r;
  }
  close(res[0]);

  for (int i = 0; i < nchildren; i++) {
    wait(0);
  }

  uint64 base = results[nchildren - 1].count;
  printf("Results (ratio relative to last child nice=%d):\n",
         results[nchildren - 1].nice);
  for (int i = 0; i < nchildren; i++) {
    printf("  child %d (pid=%d, nice=%d): count=%lu  ratio=",
           i, results[i].pid, results[i].nice, results[i].count);
    print_ratio_x100(results[i].count, base);
    printf("x\n");
  }
}

static void
test_sleep_wakeup_fairness(void)
{
  int gate[2];
  int res[2];
  struct child_result results[2];
  memset(results, 0, sizeof(results));

  printf("\n[Test 4] Sleep/wakeup min_vruntime fairness\n");
  assert_true(pipe(gate) == 0, "gate pipe");
  assert_true(pipe(res) == 0, "res pipe");

  for (int i = 0; i < 2; i++) {
    int pid = fork();
    assert_true(pid >= 0, "fork failed");
    if (pid == 0) {
      close(gate[1]);
      close(res[0]);
      int end_tick = 0;
      read(gate[0], &end_tick, sizeof(end_tick));
      close(gate[0]);

      if (i == 1) {
        // Sleep while child 0 accumulates vruntime.
        pause(40);
      }

      uint64 count = 0;
      while (uptime() < end_tick) {
        for (volatile int k = 0; k < 256; k++)
          ;
        count++;
      }

      struct child_result r;
      r.idx = i;
      r.pid = getpid();
      r.nice = 0;
      r.count = count;
      write(res[1], &r, sizeof(r));
      close(res[1]);
      exit(0);
    }
  }

  close(gate[0]);
  close(res[1]);
  int end_tick = uptime() + 100;
  for (int i = 0; i < 2; i++) {
    assert_true(write(gate[1], &end_tick, sizeof(end_tick)) == sizeof(end_tick),
                "sleep gate write");
  }
  close(gate[1]);

  for (int i = 0; i < 2; i++) {
    struct child_result r;
    assert_true(read(res[0], &r, sizeof(r)) == sizeof(r), "sleep test read");
    results[r.idx] = r;
  }
  close(res[0]);
  wait(0);
  wait(0);

  printf("  steady child (pid=%d): count=%lu\n", results[0].pid, results[0].count);
  printf("  sleeper child (pid=%d): count=%lu\n", results[1].pid, results[1].count);
  // Both had nice=0 and ran for 60 ticks after wakeup; steady ran 40 ticks solo first.
  // Crucially, steady child must not be starved to 0 after sleeper wakes up.
  assert_true(results[0].count > 0 && results[1].count > 0,
              "both children must make progress");
  printf("PASS: sleep/wakeup fairness\n");
}

int
main(int argc, char *argv[])
{
  int duration = DEFAULT_DURATION;
  if (argc > 1) {
    int d = atoi(argv[1]);
    if (d > 10)
      duration = d;
  }

  printf("=== CFS / Scheduler Test (duration=%d ticks) ===\n", duration);

  test_setnice_validation();

  int pair_nices[2] = {0, 5};
  run_cpu_share_experiment("Test 2: nice 0 vs nice 5 (expected ~3.06x)",
                           pair_nices, 2, duration);

  int multi_nices[4] = {-5, 0, 5, 10};
  run_cpu_share_experiment("Test 3: 4 children nice -5, 0, 5, 10",
                           multi_nices, 4, duration);

  test_sleep_wakeup_fairness();

  printf("\nALL CFSTEST CHECKS COMPLETED\n");
  exit(0);
}
