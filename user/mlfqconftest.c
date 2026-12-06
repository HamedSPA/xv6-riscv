
#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/param.h"
#include "kernel/pinfo.h"
#include "user/user.h"

#define NWORKERS 4
#define AGING_TICKS 810
#define TEST_TICKS 400

static struct pinfo table[NPROC];

int bursts[NWORKERS] = {2, 4, 8, 15};

static char *
state_name(int state)
{
  switch(state){
  case USED:     return "USED";
  case SLEEPING: return "SLEEPING";
  case RUNNABLE: return "RUNNABLE";
  case RUNNING:  return "RUNNING";
  case ZOMBIE:   return "ZOMBIE";
  default:       return "UNUSED";
  }
}

// Print a string with fixed column width.
static void
print_field(const char *str, int width)
{
  int i;
  int len = strlen(str);

  printf("%s", str);

  for(i = len; i < width; i++)
    printf(" ");
}

// Print an integer with fixed column width.
static void
print_number(int value, int width)
{
  char buf[16];
  char temp[16];
  int i = 0;
  int k = 0;
  int j;

  if(value == 0){
    buf[i++] = '0';
  } else {
    if(value < 0){
      buf[i++] = '-';
      value = -value;
    }

    while(value > 0){
      temp[k++] = '0' + (value % 10);
      value /= 10;
    }

    while(k > 0)
      buf[i++] = temp[--k];
  }

  buf[i] = '\0';

  printf("%s", buf);

  for(j = i; j < width; j++)
    printf(" ");
}

// Display process information in an aligned table.
static void
show_snapshot(char *label)
{
  int n, i;

  n = getprocs(table, NPROC);

  printf("\n============================================================\n");
  printf("                    %s\n", label);
  printf("============================================================\n");

  if(n < 0){
    printf("getprocs failed\n");
    return;
  }

  print_field("PID", 7);
  print_field("STATE", 12);
  print_field("QUEUE", 9);
  print_field("WAIT", 9);
  print_field("BURST", 9);
  print_field("CONF", 9);
  print_field("NAME", 12);

  printf("\n");
  printf("------------------------------------------------------------\n");

  for(i = 0; i < n; i++){
    print_number(table[i].pid, 7);
    print_field(state_name(table[i].state), 12);
    print_number(table[i].queue, 9);
    print_number((int)table[i].waiting_time, 9);
    print_number(table[i].burst_time, 9);
    print_number(table[i].confidence, 9);
    print_field(table[i].name, 12);

    printf("\n");
  }

  printf("============================================================\n");
}

static void
burn_ticks(int ticks)
{
  int start = uptime();
  volatile uint64 work = 0;

  while(uptime() - start < ticks)
    work++;
}

int
main(void)
{
  int ready[2];
  int release[2];
  int done[2];
  int finish[2];

  int i;
  char token = 'R';

  printf("\n");
  printf("====================================\n");
  printf(" MLFQ Q2 PROBABILISTIC SJF TEST\n");
  printf("====================================\n");

  printf("Workers: %d\n", NWORKERS);
  printf("Confidence: 50 for all workers\n");
  printf("Aging duration: %d ticks\n", AGING_TICKS);
  printf("Test duration: %d ticks\n\n", TEST_TICKS);

  if(pipe(ready) < 0 ||
     pipe(release) < 0 ||
     pipe(done) < 0 ||
     pipe(finish) < 0) {
    printf("pipe creation failed\n");
    exit(1);
  }

  // Create four workers.
  for(i = 0; i < NWORKERS; i++) {
    int pid = fork();

    if(pid < 0) {
      printf("fork failed\n");
      exit(1);
    }

    if(pid == 0) {
      int start;
      volatile uint64 work = 0;
      char msg;

      close(ready[0]);
      close(release[1]);
      close(done[0]);
      close(finish[1]);

      // Configure this worker.
      if(setburst(bursts[i], 50) < 0) {
        printf("setburst failed\n");
        exit(1);
      }

      printf("Worker PID=%d Burst=%d Confidence=50\n",
             getpid(), bursts[i]);

      // Notify parent that configuration is complete.
      if(write(ready[1], &token, 1) != 1)
        exit(1);

      // Wait until all workers are configured.
      if(read(release[0], &msg, 1) != 1)
        exit(1);

      close(ready[1]);
      close(release[0]);

      // Start workload after being scheduled in Q2.
      start = uptime();

      while(uptime() - start < TEST_TICKS)
        work++;

      // Notify parent that workload is complete.
      if(write(done[1], &token, 1) != 1)
        exit(1);

      close(done[1]);

      // Stay alive until parent finishes.
      read(finish[0], &msg, 1);

      close(finish[0]);
      exit(0);
    }
  }

  // Parent closes unused pipe ends.
  close(ready[1]);
  close(release[0]);
  close(done[1]);
  close(finish[0]);

  // Wait until all workers configure their Burst Times.
  printf("\nWaiting for workers to configure...\n");

  for(i = 0; i < NWORKERS; i++) {
    if(read(ready[0], &token, 1) != 1) {
      printf("ready pipe error\n");
      exit(1);
    }
  }

  close(ready[0]);

  printf("All workers configured.\n");

  // Snapshot 1: Workers are sleeping in Q3.
  show_snapshot("SNAPSHOT 1: Workers configured in Q3");

  // Release all workers.
  for(i = 0; i < NWORKERS; i++) {
    if(write(release[1], &token, 1) != 1) {
      printf("release pipe error\n");
      exit(1);
    }
  }

  close(release[1]);

  printf("All workers released.\n");
  printf("Workers are waiting in Q3...\n");

  // Parent occupies CPU while workers wait in Q3.
  // Workers should be promoted to Q2 after aging.
  burn_ticks(AGING_TICKS);

  printf("\nAging period completed.\n");

  // Snapshot 2: Workers should now be promoted to Q2.
  show_snapshot("SNAPSHOT 2: Workers promoted to Q2");

  // Parent blocks here and allows Q2 workers to execute.
  printf("Waiting for workers to finish...\n");

  for(i = 0; i < NWORKERS; i++) {
    if(read(done[0], &token, 1) != 1) {
      printf("done pipe error\n");
      exit(1);
    }
  }

  close(done[0]);

  printf("\nAll workers completed their workload.\n");
  printf("Q2 dispatch statistics were printed by the kernel.\n");

  // Allow workers to exit.
  for(i = 0; i < NWORKERS; i++) {
    if(write(finish[1], &token, 1) != 1) {
      printf("finish pipe error\n");
      exit(1);
    }
  }

  close(finish[1]);

  for(i = 0; i < NWORKERS; i++)
    wait(0);

  printf("\n====================================\n");
  printf("MLFQ Q2 PROBABILISTIC SJF TEST FINISHED\n");
  printf("====================================\n");

  exit(0);
}
