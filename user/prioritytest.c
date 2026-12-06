#include "kernel/types.h"
#include "user/user.h"

#define AGE_TICKS 1650
#define WORK_TICKS 20

static void
burn(int ticks)
{
  int start = uptime();
  volatile uint64 x = 0;
  while (uptime() - start < ticks)
    x++;
}

int
main(void)
{
  int blocker = fork();
  if (blocker < 0) {
    printf("FAIL: fork blocker\n");
    exit(1);
  }

  if (blocker == 0) {
    burn(AGE_TICKS);

    // Create a fresh Q3 process only after the older workers have had
    // enough RUNNABLE time to age toward Q1.
    int late = fork();
    if (late < 0)
      exit(1);
    if (late == 0) {
      printf("PRIORITY: fresh Q3 child START pid=%d tick=%d\n",
             getpid(), uptime());
      burn(WORK_TICKS);
      printf("PRIORITY: fresh Q3 child END pid=%d\n", getpid());
      exit(0);
    }

    printf("PRIORITY: blocker exits; aged workers should have higher priority\n");
    exit(0);
  }

  for (int i = 0; i < 2; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("FAIL: fork aged worker\n");
      kill(blocker);
      exit(1);
    }
    if (pid == 0) {
      printf("PRIORITY: aged worker %d START pid=%d tick=%d\n",
             i, getpid(), uptime());
      burn(WORK_TICKS);
      printf("PRIORITY: aged worker %d END pid=%d\n", i, getpid());
      exit(0);
    }
  }

  wait(0);
  wait(0);
  wait(0);
  printf("Priority observation finished. Compare aged-worker start lines\n");
  printf("with the fresh Q3 child's start line.\n");
  exit(0);
}
