#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/pinfo.h"
#include "user/user.h"

#define NWORKERS 4
#define AGING_TICKS 810
#define Q2_AGING_WAIT 1200

static struct pinfo table[NPROC];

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

static void
print_field(const char *str, int width)
{
  int i;
  int len = strlen(str);

  printf("%s", str);

  for(i = len; i < width; i++)
    printf(" ");
}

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
  int release[2];
  int result[2];
  int ready[2];

  int bursts[NWORKERS] = {2, 8, 15, 4};
  int confs[NWORKERS] = {100, 100, 100, 100};

  char tokens[NWORKERS] = {'R', 'R', 'R', 'R'};
  char ready_token;

  int i, pid, status;
  int selected_burst;

  printf("\nMLFQ Q3 -> Q2 -> Q1 AGING TEST\n");
  printf("Recommended configuration: CPUS=1\n");

  if(pipe(release) < 0 ||
     pipe(result) < 0 ||
     pipe(ready) < 0){
    printf("pipe failed\n");
    exit(1);
  }

  for(i = 0; i < NWORKERS; i++){
    pid = fork();

    if(pid < 0){
      printf("fork failed\n");
      exit(1);
    }

    if(pid == 0){
      char token;

      close(ready[0]);
      close(release[1]);
      close(result[0]);

      if(setburst(bursts[i], confs[i]) < 0){
        printf("setburst failed\n");
        exit(1);
      }

      printf("Worker pid=%d burst=%d confidence=%d\n",
             getpid(), bursts[i], confs[i]);

      if(write(ready[1], "R", 1) != 1)
        exit(1);

      if(read(release[0], &token, 1) != 1)
        exit(1);

      close(release[0]);
      close(ready[1]);

      /*
       * Report the first execution order.
       */
      if(write(result[1], &bursts[i], sizeof(int)) != sizeof(int))
        exit(1);

      /*
       * Workers must remain alive.
       * This gives them time to undergo Q2 -> Q1 aging.
       */
      if(i == 0){
        burn_ticks(Q2_AGING_WAIT);

        show_snapshot("SNAPSHOT 3: Workers after Q2 -> Q1 Aging");
      } else {
        burn_ticks(Q2_AGING_WAIT + 200);
      }

      close(result[1]);
      exit(0);
    }
  }

  close(ready[1]);
  close(release[0]);
  close(result[1]);

  printf("\nWaiting for workers to configure...\n");

  for(i = 0; i < NWORKERS; i++){
    if(read(ready[0], &ready_token, 1) != 1){
      printf("ready pipe read failed\n");
      exit(1);
    }
  }

  close(ready[0]);

  printf("All workers are ready.\n");

  show_snapshot("SNAPSHOT 1: Initial workers in Q3");

  if(write(release[1], tokens, NWORKERS) != NWORKERS){
    printf("release failed\n");
    exit(1);
  }

  close(release[1]);

  printf("\nWaiting for Q3 -> Q2 Aging...\n");

  burn_ticks(AGING_TICKS);

  show_snapshot("SNAPSHOT 2: Workers promoted to Q2");

  printf("\nACTUAL Q2 SJF EXECUTION ORDER:\n");
  printf("Burst Time: ");

  for(i = 0; i < NWORKERS; i++){
    if(read(result[0], &selected_burst, sizeof(int)) != sizeof(int)){
      printf("\nresult pipe read failed\n");
      exit(1);
    }

    printf("%d", selected_burst);

    if(i != NWORKERS - 1)
      printf(" -> ");
  }

  printf("\n");

  close(result[0]);

  for(i = 0; i < NWORKERS; i++)
    wait(&status);

  printf("\nExpected SJF order: 2 -> 4 -> 8 -> 15\n");
  printf("Q3 -> Q2 -> Q1 Aging test finished.\n");

  exit(0);
}