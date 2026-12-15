#include <string.h>
#include "scheduler.h"

#define AGING_FACTOR   0.5
#define PRIO_WEIGHT    2.0
#define AFFINITY_BONUS 1.5

const char *algo_name(Algo a)
{
    static const char *names[ALGO_COUNT] = {
        "AQAS (ours)", "FCFS", "Round Robin", "SJF", "SRTF", "Priority"
    };
    return (a >= 0 && a < ALGO_COUNT) ? names[a] : "?";
}

static int is_ready(const Process *p, int t)
{
    return p->arrival <= t && p->remaining > 0 && !p->on_cpu;
}

/* AQAS score: lower is better */
static double score(const Process *p, int t, int cpu)
{
    double s = p->remaining + PRIO_WEIGHT * p->priority
             - AGING_FACTOR * (t - p->ready_since);
    if (p->last_cpu == cpu) s -= AFFINITY_BONUS;
    return s;
}

/* is process a strictly better choice than b for this algorithm? */
static int better(const Process *a, const Process *b, int t, int cpu, Algo al)
{
    switch (al) {
    case ALGO_AQAS:
        return score(a, t, cpu) < score(b, t, cpu) - 1e-9;
    case ALGO_SJF:
    case ALGO_SRTF:
        if (a->remaining != b->remaining) return a->remaining < b->remaining;
        return a->ready_since < b->ready_since;
    case ALGO_PRIORITY:
        if (a->priority != b->priority) return a->priority < b->priority;
        return a->ready_since < b->ready_since;
    default:                                   /* FCFS / RR = FIFO */
        return a->ready_since < b->ready_since;
    }
}

static int pick(Process *ps, int n, int t, int cpu, Algo a)
{
    int best = -1;
    for (int i = 0; i < n; i++) {
        if (!is_ready(&ps[i], t)) continue;
        if (best < 0 || better(&ps[i], &ps[best], t, cpu, a)) best = i;
    }
    return best;
}

static int quantum_for(Process *ps, int n, int t, int ncpu, Algo a, int rrq, int idx)
{
    if (a == ALGO_RR) return rrq;
    if (a != ALGO_AQAS) return 1 << 30;        /* non-quantum algorithms */

    int waiting = 0;
    for (int i = 0; i < n; i++) if (is_ready(&ps[i], t)) waiting++;
    int q = 6 - waiting / ncpu;                /* dynamic quantum        */
    if (q < 2) q = 2;
    if (ps[idx].priority <= 2) q += 1;         /* urgent jobs: bigger slice */
    if (ps[idx].remaining <= q + 1) q = ps[idx].remaining;
    return q;
}

static void add_slice(Result *r, int cpu, int pid, int s, int e)
{
    if (r->nslices >= MAX_SLICES || e <= s) return;
    r->slices[r->nslices++] = (Slice){cpu, pid, s, e};
}

void run_schedule(Process *ps, int n, int ncpu, Algo algo, int rrq, Result *res)
{
    int running[MAX_CPU], qleft[MAX_CPU], sstart[MAX_CPU];
    int done = 0, t = 0;

    memset(res, 0, sizeof(*res));
    if (ncpu < 1) ncpu = 1;
    if (ncpu > MAX_CPU) ncpu = MAX_CPU;
    if (rrq < 1) rrq = 1;
    res->ncpu = ncpu;

    for (int i = 0; i < n; i++) {
        ps[i].remaining   = ps[i].burst;
        ps[i].start       = -1;
        ps[i].finish      = 0;
        ps[i].last_cpu    = -1;
        ps[i].ready_since = ps[i].arrival;
        ps[i].on_cpu      = 0;
    }
    for (int c = 0; c < ncpu; c++) { running[c] = -1; qleft[c] = 0; sstart[c] = 0; }

    while (done < n && t < 100000) {
        /* ---- dispatch / preemption decisions ---- */
        for (int c = 0; c < ncpu; c++) {
            int r = running[c];

            int check = 0;
            if (r >= 0) {
                if (algo == ALGO_SRTF) check = 1;
                else if ((algo == ALGO_AQAS || algo == ALGO_RR) && qleft[c] <= 0) check = 1;
            }

            if (check) {
                int cand = pick(ps, n, t, c, algo);
                int swap = 0;
                if (cand >= 0) {
                    if (algo == ALGO_RR) swap = 1;
                    else if (algo == ALGO_SRTF)
                        swap = ps[cand].remaining < ps[r].remaining;
                    else {                              /* AQAS */
                        Process tmp = ps[r];
                        tmp.ready_since = t;            /* it is not waiting now */
                        swap = score(&ps[cand], t, c) < score(&tmp, t, c) - 1e-9;
                    }
                }
                if (swap) {
                    add_slice(res, c, ps[r].pid, sstart[c], t);
                    ps[r].on_cpu = 0;
                    ps[r].ready_since = t;
                    running[c] = -1;
                    res->preemptions++;
                } else if (algo != ALGO_SRTF) {
                    qleft[c] = quantum_for(ps, n, t, ncpu, algo, rrq, r);
                }
            }

            if (running[c] < 0) {
                int nx = pick(ps, n, t, c, algo);
                if (nx >= 0) {
                    running[c] = nx;
                    ps[nx].on_cpu = 1;
                    ps[nx].last_cpu = c;
                    if (ps[nx].start < 0) ps[nx].start = t;
                    sstart[c] = t;
                    qleft[c] = quantum_for(ps, n, t, ncpu, algo, rrq, nx);
                }
            }
        }

        /* ---- execute one time unit ---- */
        for (int c = 0; c < ncpu; c++) {
            int r = running[c];
            if (r < 0) continue;
            ps[r].remaining--;
            qleft[c]--;
            res->cpu_busy[c]++;
            if (ps[r].remaining == 0) {
                ps[r].finish = t + 1;
                add_slice(res, c, ps[r].pid, sstart[c], t + 1);
                ps[r].on_cpu = 0;
                running[c] = -1;
                done++;
            }
        }
        t++;
    }

    /* ---- metrics ---- */
    double w = 0, tat = 0, rs = 0, sx = 0, sx2 = 0;
    int busy = 0;
    for (int i = 0; i < n; i++) {
        ps[i].turnaround = ps[i].finish - ps[i].arrival;
        ps[i].waiting    = ps[i].turnaround - ps[i].burst;
        ps[i].response   = ps[i].start - ps[i].arrival;
        w += ps[i].waiting; tat += ps[i].turnaround; rs += ps[i].response;
        double x = (double)ps[i].turnaround / (ps[i].burst > 0 ? ps[i].burst : 1);
        sx += x; sx2 += x * x;                 /* slowdown for Jain's index */
    }
    for (int c = 0; c < ncpu; c++) busy += res->cpu_busy[c];

    res->makespan   = t;
    res->avg_wait   = n ? w / n : 0;
    res->avg_tat    = n ? tat / n : 0;
    res->avg_resp   = n ? rs / n : 0;
    res->util       = t ? 100.0 * busy / ((double)t * ncpu) : 0;
    res->throughput = t ? (double)n / t : 0;
    res->fairness   = (n && sx2 > 0) ? (sx * sx) / (n * sx2) : 1.0;
}
