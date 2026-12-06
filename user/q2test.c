#include "kernel/types.h"
#include "user/user.h"

#define NWORK 3
#define BLOCK_TICKS 830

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
  int fd[2];
  int bursts[NWORK] = {2, 8, 15};
  int blocker;

  if (pipe(fd) < 0) {
    printf("FAIL: pipe\n");
    exit(1);
  }

  // Configure each worker BEFORE waking it. Each worker blocks on the pipe
  // after setting its burst estimate and confidence.
  for (int i = 0; i < NWORK; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("FAIL: fork Q2 worker\n");
      close(fd[0]); close(fd[1]);
      exit(1);
    }
    if (pid == 0) {
      char token;
      close(fd[1]);
      if (setburst(bursts[i], 100) < 0) {
        printf("FAIL: setburst burst=%d\n", bursts[i]);
        exit(1);
      }
      if (read(fd[0], &token, 1) != 1) {
        printf("FAIL: worker pipe read\n");
        exit(1);
      }
      close(fd[0]);
      printf("Q2 SELECTED burst=%d pid=%d tick=%d\n",
             bursts[i], getpid(), uptime());
      exit(0);
    }
  }

  blocker = fork();
  if (blocker < 0) {
    printf("FAIL: fork blocker\n");
    close(fd[0]); close(fd[1]);
    exit(1);
  }
  if (blocker == 0) {
    char tokens[NWORK] = {'x', 'y', 'z'};
    close(fd[0]);
    if (write(fd[1], tokens, NWORK) != NWORK) {
      printf("FAIL: blocker pipe write\n");
      exit(1);
    }
    close(fd[1]);
    // The Q3 blocker is non-preemptive. All workers remain RUNNABLE and
    // should age from Q3 to Q2 before this process exits.
    burn(BLOCK_TICKS);
    printf("Q2 blocker END tick=%d\n", uptime());
    exit(0);
  }

  close(fd[0]); close(fd[1]);
  int reaped;
  do {
    reaped = wait(0);
  } while (reaped >= 0 && reaped != blocker);
  for (int i = 0; i < NWORK; i++)
    wait(0);

  printf("Expected Q2 SJF order with confidence=100: 2, 8, 15.\n");
  exit(0);
}
