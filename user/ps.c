#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

static struct pinfo procs[NPROC];

static const char *
state_name(int state)
{
  static const char *states[] = {
    [UNUSED]   = "UNUSED",
    [USED]     = "USED",
    [SLEEPING] = "SLEEPING",
    [RUNNABLE] = "RUNNABLE",
    [RUNNING]  = "RUNNING",
    [ZOMBIE]   = "ZOMBIE",
  };
  int nstates = sizeof(states) / sizeof(states[0]);

  if (state >= 0 && state < nstates && states[state])
    return states[state];
  return "UNKNOWN";
}

static void
print_spaces(int count)
{
  for (int i = 0; i < count; i++)
    printf(" ");
}

static void
print_str_col(const char *s, int width)
{
  int len = strlen(s);
  printf("%s", s);
  print_spaces(len < width ? width - len : 1);
}

static void
print_u64_col(uint64 val, int width)
{
  int len = 1;
  uint64 tmp = val;

  while (tmp >= 10) {
    tmp /= 10;
    len++;
  }
  printf("%lu", val);
  print_spaces(len < width ? width - len : 1);
}

#ifdef SCHEDULER_CFS
static void
print_int_col(int val, int width)
{
  int len = 0;
  int tmp = val;

  if (tmp <= 0) {
    len = 1;
    tmp = -tmp;
  }
  while (tmp > 0) {
    tmp /= 10;
    len++;
  }
  printf("%d", val);
  print_spaces(len < width ? width - len : 1);
}
#endif

int
main(int argc, char *argv[])
{
  int n = getprocs(procs, NPROC);
  if (n < 0) {
    fprintf(2, "ps: getprocs failed\n");
    exit(1);
  }

  print_str_col("PID", 6);
  print_str_col("PPID", 6);
  print_str_col("STATE", 10);
  print_str_col("SIZE", 8);
#ifdef SCHEDULER_CFS
  print_str_col("NICE", 7);
  print_str_col("WEIGHT", 8);
  print_str_col("VRUNTIME", 12);
#else
  print_str_col("QUEUE", 7);
  print_str_col("WAIT", 8);
  print_str_col("BURST", 7);
  print_str_col("CONF", 6);
#endif
  printf("NAME\n");

  for (int i = 0; i < n; i++) {
    print_u64_col((uint64)procs[i].pid, 6);
    print_u64_col((uint64)procs[i].ppid, 6);
    print_str_col(state_name(procs[i].state), 10);
    print_u64_col(procs[i].sz, 8);
#ifdef SCHEDULER_CFS
    print_int_col(procs[i].nice, 7);
    print_u64_col((uint64)procs[i].weight, 8);
    print_u64_col(procs[i].vruntime, 12);
#else
    print_u64_col((uint64)procs[i].queue, 7);
    print_u64_col(procs[i].waiting_time, 8);
    print_u64_col((uint64)procs[i].burst_time, 7);
    print_u64_col((uint64)procs[i].confidence, 6);
#endif
    printf("%s\n", procs[i].name);
  }

  exit(0);
}
