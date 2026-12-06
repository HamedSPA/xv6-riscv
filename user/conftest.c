#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

#define NWORKERS 3
#define AGING_TICKS 830

static void
burn_ticks(int ticks)
{
  int start = uptime();
  while(uptime() - start < ticks)
    ;
}

int
main(void)
{
  int release_pipe[2];
  int result_pipe[2];
  int bursts[NWORKERS] = {2, 8, 15};
  int confidences[NWORKERS] = {0, 50, 100};
  int i, pid, selected = -1, status;
  char tokens[NWORKERS] = {'x', 'x', 'x'};

  if(pipe(release_pipe) < 0 || pipe(result_pipe) < 0){
    printf("conftest: pipe failed\n");
    exit(1);
  }

  printf("Confidence test: candidates are ordered by burst:\n");
  printf("  burst=2 conf=0, burst=8 conf=50, burst=15 conf=100\n");

  for(i = 0; i < NWORKERS; i++){
    pid = fork();
    if(pid < 0){
      printf("conftest: fork failed\n");
      exit(1);
    }
    if(pid == 0){
      char token;
      int conf = confidences[i];

      close(release_pipe[1]);
      close(result_pipe[0]);

      if(setburst(bursts[i], conf) < 0){
        printf("conftest: setburst failed for conf=%d\n", conf);
        exit(1);
      }

      if(read(release_pipe[0], &token, 1) != 1)
        exit(1);

      // Report only after this worker has actually been dispatched.
      write(result_pipe[1], &conf, sizeof(conf));
      exit(0);
    }
  }

  close(release_pipe[0]);
  close(result_pipe[1]);

  // This child is queued after the workers. They first set their metadata
  // and sleep on release_pipe. The blocker wakes them, then occupies Q3
  // long enough for their RUNNABLE waiting time to promote them to Q2.
  pid = fork();
  if(pid < 0){
    printf("conftest: blocker fork failed\n");
    exit(1);
  }
  if(pid == 0){
    close(result_pipe[0]);
    write(release_pipe[1], tokens, NWORKERS);
    burn_ticks(AGING_TICKS);
    exit(0);
  }

  close(release_pipe[1]);

  // The first result identifies the first Q2 candidate selected.
  if(read(result_pipe[0], &selected, sizeof(selected)) != sizeof(selected)){
    printf("conftest: failed to read selected confidence\n");
    exit(1);
  }

  printf("FIRST SELECTED CONFIDENCE = %d\n", selected);
  printf("Interpretation: conf=0 is rare, conf=50 is intermediate,\n");
  printf("and conf=100 is the fallback candidate. Run repeatedly\n");
  printf("and count the first-selected confidence values.\n");

  for(i = 0; i < NWORKERS + 1; i++)
    wait(&status);

  close(result_pipe[0]);
  exit(0);
}
