#ifndef PINFO_H
#define PINFO_H

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

struct pinfo {
  int pid;
  int ppid;
  int state;
  uint64 sz;
  char name[16];
  int queue;
  uint64 waiting_time;
  int burst_time;
  int confidence;
  int q2_select_count;
  int nice;
  int weight;
  uint64 vruntime;
};

#endif // PINFO_H
