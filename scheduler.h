#ifndef SCHEDULER_H
#define SCHEDULER_H

#define MAX_PROC   64
#define MAX_CPU    16
#define MAX_SLICES 4096

typedef struct {
    int pid, arrival, burst, priority;      /* inputs (priority: 1 = highest) */
    int remaining, start, finish;           /* simulation state               */
    int waiting, turnaround, response;      /* results                        */
    int last_cpu, ready_since, on_cpu;
} Process;

typedef struct { int cpu, pid, start, end; } Slice;

typedef struct {
    Slice  slices[MAX_SLICES];
    int    nslices;
    int    makespan;
    int    ncpu;
    int    preemptions;
    int    cpu_busy[MAX_CPU];
    double avg_wait, avg_tat, avg_resp, util, throughput, fairness;
} Result;

typedef enum {
    ALGO_AQAS = 0, ALGO_FCFS, ALGO_RR, ALGO_SJF, ALGO_SRTF, ALGO_PRIORITY,
    ALGO_COUNT
} Algo;

const char *algo_name(Algo a);
void run_schedule(Process *ps, int n, int ncpu, Algo algo, int rr_quantum, Result *res);

#endif
