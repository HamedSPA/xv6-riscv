#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/pinfo.h"
#include "user/user.h"

#define NWORK 3
#define STAGE_TICKS 810

static struct pinfo table[NPROC];

static void
burn(int ticks)
{
  int start = uptime();
  volatile uint64 x = 0;
  while (uptime() - start < ticks)
    x++;
}

static void
show_children(int parent_pid, int self_pid, char *label, int expected_queue)
{
  int n = getprocs(table, NPROC);
  int found = 0, matched = 0;

  printf("\n%s (expected queue=%d)\n", label, expected_queue);
  if (n < 0) {
    printf("FAIL: getprocs returned %d\n", n);
    return;
  }
  for (int i = 0; i < n; i++) {
    if (table[i].ppid == parent_pid && table[i].pid != self_pid) {
      printf("pid=%d state=%d queue=%d waiting=%d\n",
             table[i].pid, table[i].state, table[i].queue,
             (int)table[i].waiting_time);
      found++;
      if (table[i].queue == expected_queue)
        matched++;
    }
  }
  printf("Found=%d, in expected queue=%d\n", found, matched);
}

int
main(void)
{
  int parent_pid = getpid();
  int workers[NWORK];
  int blocker = fork();

  if (blocker < 0) {
    printf("FAIL: fork aging blocker\n");
    exit(1);
  }
  if (blocker == 0) {
    int self = getpid();
    // Workers are forked after the blocker and wait RUNNABLE behind it.
    burn(STAGE_TICKS);
    show_children(parent_pid, self,
                  "AGING checkpoint 1: after ~810 RUNNABLE ticks", 2);
    burn(STAGE_TICKS);
    show_children(parent_pid, self,
                  "AGING checkpoint 2: after ~1620 RUNNABLE ticks", 1);
    exit(0);
  }

  for (int i = 0; i < NWORK; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("FAIL: fork aging worker\n");
      kill(blocker);
      for (int j = 0; j < i; j++) kill(workers[j]);
      exit(1);
    }
    if (pid == 0) {
      volatile uint64 x = 0;
      while (1) x++;
    }
    workers[i] = pid;
  }

  // Only the blocker can exit while the workers are intentionally infinite.
  int reaped;
  do {
    reaped = wait(0);
  } while (reaped >= 0 && reaped != blocker);

  // Reap the workers cleanly instead of hanging forever in wait().
  for (int i = 0; i < NWORK; i++) kill(workers[i]);
  for (int i = 0; i < NWORK; i++) wait(0);

  printf("Aging test finished. Expected promotion: Q3 -> Q2 at ~800,\n");
  printf("then Q2 -> Q1 after another ~800 RUNNABLE ticks.\n");
  exit(0);
}
