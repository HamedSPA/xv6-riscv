#ifndef PINFO_H
#define PINFO_H

enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

struct pinfo {
  int pid;
  int ppid;
  int state;
  uint64 sz;
  char name[16];
};

#endif // PINFO_H
