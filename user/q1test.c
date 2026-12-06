#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/pinfo.h"
#include "user/user.h"

#define NWORK 3
#define BLOCK_TICKS 1650
#define WORK_TICKS 35

static struct pinfo info[NPROC];

static void
burn(int ticks)
{
  int start = uptime();
  volatile uint64 x = 0;
  while (uptime() - start < ticks)
    x++;
}

static void
show_workers(int *pids, int n)
{
  int count = getprocs(info, NPROC);
  printf("\nQ1 snapshot: PID STATE QUEUE WAIT\n");
  if (count < 0) {
    printf("getprocs failed\n");
    return;
  }
  for (int i = 0; i < n; i++) {
    for (int j = 0; j < count; j++) {
      if (info[j].pid == pids[i]) {
        printf("%d %d %d %d\n", info[j].pid, info[j].state,
               info[j].queue, (int)info[j].waiting_time);
        break;
      }
    }
  }
}

int
main(void)
{
  int pids[NWORK];
  int blocker = fork();

  if (blocker < 0) {
    printf("FAIL: fork blocker\n");
    exit(1);
  }

  if (blocker == 0) {
    // Older Q3 process keeps the CPU while the workers accumulate
    // RUNNABLE waiting time and should age from Q3 to Q2 to Q1.
    burn(BLOCK_TICKS);
    printf("Blocker finished after %d ticks\n", BLOCK_TICKS);
    exit(0);
  }

  for (int i = 0; i < NWORK; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("FAIL: fork worker\n");
      kill(blocker);
      exit(1);
    }
    if (pid == 0) {
      printf("Q1 worker %d START pid=%d tick=%d\n",
             i, getpid(), uptime());
      burn(WORK_TICKS);
      printf("Q1 worker %d END   pid=%d tick=%d\n",
             i, getpid(), uptime());
      exit(0);
    }
    pids[i] = pid;
  }

  // Parent sleeps. The blocker runs first in Q3; workers wait behind it.
  wait(0);
  show_workers(pids, NWORK);

  for (int i = 0; i < NWORK; i++)
    wait(0);

  printf("Q1 RR observation finished. Check whether worker execution interleaves.\n");
  exit(0);
}
