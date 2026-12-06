#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define NWORKERS 6
#define WORK_TICKS 120
#define EVENTS (NWORKERS * 2)

struct event {
  int worker;
  int kind;       // 0 = START, 1 = END
  int tick;
};

static void
burn_ticks(int ticks)
{
  int start = uptime();
  while(uptime() - start < ticks)
    ;
}

static int
read_event(int fd, struct event *ev)
{
  char *p = (char *)ev;
  int left = sizeof(*ev);
  int n;

  while(left > 0){
    n = read(fd, p, left);
    if(n <= 0)
      return -1;
    p += n;
    left -= n;
  }
  return 0;
}

int
main(void)
{
  int p[2];
  int i, pid, start, end, status;
  struct event events[EVENTS];
  int seen[ NWORKERS ][2];
  int j, k;

  for(i = 0; i < NWORKERS; i++)
    for(j = 0; j < 2; j++)
      seen[i][j] = -1;

  if(pipe(p) < 0){
    printf("multicputest: pipe failed\n");
    exit(1);
  }

  start = uptime();
  for(i = 0; i < NWORKERS; i++){
    pid = fork();
    if(pid < 0){
      printf("multicputest: fork failed\n");
      exit(1);
    }
    if(pid == 0){
      struct event ev;

      close(p[0]);

      ev.worker = i;
      ev.kind = 0;
      ev.tick = uptime();
      if(write(p[1], &ev, sizeof(ev)) != sizeof(ev))
        exit(1);

      burn_ticks(WORK_TICKS);

      ev.kind = 1;
      ev.tick = uptime();
      if(write(p[1], &ev, sizeof(ev)) != sizeof(ev))
        exit(1);

      close(p[1]);
      exit(0);
    }
  }

  close(p[1]);

  // Each worker writes two small records. The parent collects all records
  // before printing, preventing concurrent printf output from interleaving.
  for(i = 0; i < EVENTS; i++){
    if(read_event(p[0], &events[i]) < 0){
      printf("multicputest: event read failed\n");
      exit(1);
    }
    if(events[i].worker >= 0 && events[i].worker < NWORKERS &&
       (events[i].kind == 0 || events[i].kind == 1))
      seen[events[i].worker][events[i].kind] = events[i].tick;
  }

  for(i = 0; i < NWORKERS; i++)
    wait(&status);

  end = uptime();

  printf("\nMULTICPU RESULTS (sorted by worker ID)\n");
  printf("Worker  START  END  DURATION\n");
  for(i = 0; i < NWORKERS; i++){
    if(seen[i][0] >= 0 && seen[i][1] >= 0)
      printf("%d       %d     %d   %d\n", i, seen[i][0],
             seen[i][1], seen[i][1] - seen[i][0]);
    else
      printf("%d       MISSING EVENT\n", i);
  }

  printf("Total elapsed ticks: %d\n", end - start);

  // Count how many recorded intervals overlap at any observed start tick.
  // This is a useful concurrency indicator, not a CPU-affinity measurement.
  k = 0;
  for(i = 0; i < NWORKERS; i++){
    int active = 0;
    int t = seen[i][0];
    if(t < 0)
      continue;
    for(j = 0; j < NWORKERS; j++){
      if(seen[j][0] >= 0 && seen[j][1] >= 0 &&
         seen[j][0] <= t && seen[j][1] > t)
        active++;
    }
    if(active > k)
      k = active;
  }
  printf("Maximum overlapping worker intervals: %d\n", k);

  close(p[0]);
  exit(0);
}
