#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int fd[2];
  char events[8];
  int n = 0;

  if (pipe(fd) < 0) {
    printf("FAIL: pipe\n");
    exit(1);
  }

  for (int i = 0; i < 2; i++) {
    int pid = fork();
    if (pid < 0) {
      printf("FAIL: fork\n");
      exit(1);
    }
    if (pid == 0) {
      char start = (i == 0) ? 'A' : 'B';
      char end = (i == 0) ? 'a' : 'b';
      close(fd[0]);

      write(fd[1], &start, 1);
      int t = uptime();
      volatile uint64 x = 0;
      while (uptime() - t < 30)
        x++;
      write(fd[1], &end, 1);

      close(fd[1]);
      exit(0);
    }
  }

  close(fd[1]);
  wait(0);
  wait(0);

  while (n < 4) {
    int r = read(fd[0], &events[n], 4 - n);
    if (r <= 0)
      break;
    n += r;
  }
  close(fd[0]);

  printf("Q3 event order: ");
  for (int i = 0; i < n; i++)
    printf("%c", events[i]);
  printf("\n");

  if (n == 4 && events[0] == 'A' && events[1] == 'a' &&
      events[2] == 'B' && events[3] == 'b') {
    printf("PASS: Q3 FCFS non-preemptive order observed (AaBb)\n");
  } else {
    printf("FAIL: expected AaBb; observed event count=%d\n", n);
    exit(1);
  }

  exit(0);
}
