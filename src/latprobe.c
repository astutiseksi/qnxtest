/*
 * latprobe.c — QNX scheduling / IPC latency probe for qnxtest.
 *
 * Measures the two latencies a real-time developer cares about on a QNX
 * target, using only QNX-specific mechanisms:
 *
 *   Probe A — timer wakeup latency.
 *     A CLOCK_MONOTONIC timer delivers a SIGEV_PULSE every 2 ms to a
 *     channel this process owns. The main thread blocks in MsgReceive()
 *     at a real-time SCHED_FIFO priority and timestamps each wakeup with
 *     ClockCycles(). Reported latency is the delay past the scheduled
 *     wakeup instant (phase-locked to the first pulse, so timer-arming
 *     overhead cancels out).
 *
 *   Probe B — inter-thread pulse delivery latency.
 *     A receiver thread at a higher FIFO priority blocks in MsgReceive().
 *     The sender stamps ClockCycles() into a shared variable and calls
 *     MsgSendPulse(); the receiver timestamps its wakeup. The difference
 *     is the pure QNX message-passing wakeup latency.
 *
 * Cycle counts are converted to nanoseconds with the cycle counter
 * frequency published by the kernel in the system page
 * (SYSPAGE_ENTRY(qtime)->cycles_per_sec) — no wall-clock guesses.
 *
 * Output is machine-parseable:
 *
 *     LATPROBE_CPS <cycles_per_second>
 *     LATPROBE_TIMER period_ns=<n> samples=<n> min_ns=<n> avg_ns=<n> max_ns=<n> overruns=<n>
 *     LATPROBE_PULSE samples=<n> min_ns=<n> avg_ns=<n> max_ns=<n>
 *     LATPROBE_RESULT PASS|FAIL
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <semaphore.h>
#include <pthread.h>
#include <sched.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>

#define PULSE_CODE_TIMER (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_CODE_IPC   (_PULSE_CODE_MINAVAIL + 2)

#define TIMER_PERIOD_NS  2000000L   /* 2 ms */
#define TIMER_SAMPLES    500
#define IPC_SAMPLES      2000
#define PRIO_SENDER      40
#define PRIO_RECEIVER    50

static uint64_t g_cps;              /* cycles per second, from the syspage */

static uint64_t cycles_to_ns(uint64_t cycles)
{
    return (uint64_t)((cycles * 1000000000ULL) / g_cps);
}

struct stats {
    uint64_t min, max, sum;
    int      n;
};

static void stats_add(struct stats *s, uint64_t v)
{
    if (s->n == 0 || v < s->min)
        s->min = v;
    if (s->n == 0 || v > s->max)
        s->max = v;
    s->sum += v;
    s->n++;
}

static void set_self_fifo(int prio)
{
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = prio;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}

/* ------------------------------------------------------------------ */
/* Probe B: inter-thread MsgSendPulse delivery latency                 */
/* ------------------------------------------------------------------ */

static int            g_ipc_chid = -1;
static volatile uint64_t g_send_cycles;
static sem_t          g_ready;
static struct stats   g_ipc_stats;

static void *receiver_main(void *unused)
{
    struct _pulse pulse;
    int i;

    (void)unused;
    set_self_fifo(PRIO_RECEIVER);

    for (i = 0; i < IPC_SAMPLES; i++) {
        int rcvid;
        /* Tell the sender we are about to block in MsgReceive(). */
        sem_post(&g_ready);
        rcvid = MsgReceive(g_ipc_chid, &pulse, sizeof(pulse), NULL);
        if (rcvid == 0 && pulse.code == PULSE_CODE_IPC) {
            uint64_t now = ClockCycles();
            stats_add(&g_ipc_stats, now - g_send_cycles);
        }
    }
    return NULL;
}

static int probe_ipc(int coid)
{
    pthread_t th;
    int i;

    memset(&g_ipc_stats, 0, sizeof(g_ipc_stats));
    sem_init(&g_ready, 0, 0);

    if (pthread_create(&th, NULL, receiver_main, NULL) != 0)
        return -1;

    for (i = 0; i < IPC_SAMPLES; i++) {
        sem_wait(&g_ready);                 /* receiver is (about to be) blocked */
        g_send_cycles = ClockCycles();
        if (MsgSendPulse(coid, PRIO_RECEIVER, PULSE_CODE_IPC, i) == -1) {
            pthread_join(th, NULL);
            return -1;
        }
    }
    pthread_join(th, NULL);
    return g_ipc_stats.n == IPC_SAMPLES ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* Probe A: periodic timer pulse wakeup latency                        */
/* ------------------------------------------------------------------ */

static int probe_timer(int chid, int coid, int *overruns_out)
{
    struct sigevent ev;
    struct itimerspec it;
    timer_t tid;
    struct stats st;
    uint64_t period_cycles;
    uint64_t t_first = 0;
    int got = 0, overruns = 0, consecutive_miss = 0;

    memset(&st, 0, sizeof(st));
    *overruns_out = 0;

    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, PULSE_CODE_TIMER, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1)
        return -1;

    memset(&it, 0, sizeof(it));
    it.it_value.tv_nsec = TIMER_PERIOD_NS;
    it.it_interval.tv_nsec = TIMER_PERIOD_NS;
    period_cycles = (uint64_t)TIMER_PERIOD_NS * g_cps / 1000000000ULL;

    if (timer_settime(tid, 0, &it, NULL) == -1) {
        timer_delete(tid);
        return -1;
    }

    /* Collect TIMER_SAMPLES + 1 pulses: the first one only sets the
     * phase reference and is not counted in the statistics. */
    while (got < TIMER_SAMPLES + 1) {
        struct _pulse pulse;
        int rcvid;

        /* Never block forever: time out after 20 missed periods. */
        {
            uint64_t timeout_ns = 20ULL * (uint64_t)TIMER_PERIOD_NS;
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL,
                         &timeout_ns, NULL);
        }
        rcvid = MsgReceive(chid, &pulse, sizeof(pulse), NULL);
        if (rcvid == -1) {
            if (errno == ETIMEDOUT && ++consecutive_miss < 10)
                continue;
            timer_delete(tid);
            return -1;
        }
        if (rcvid != 0 || pulse.code != PULSE_CODE_TIMER)
            continue;
        consecutive_miss = 0;

        {
            uint64_t now = ClockCycles();
            if (got == 0) {
                t_first = now;              /* phase reference only */
            } else {
                uint64_t expected = t_first + (uint64_t)got * period_cycles;
                int64_t late = (int64_t)(now - expected);
                if (late < 0)
                    late = 0;
                if ((uint64_t)late > 10 * period_cycles)
                    overruns++;
                stats_add(&st, (uint64_t)late);
            }
        }
        got++;
    }

    timer_delete(tid);
    *overruns_out = overruns;

    printf("LATPROBE_TIMER period_ns=%ld samples=%d min_ns=%llu avg_ns=%llu max_ns=%llu overruns=%d\n",
           TIMER_PERIOD_NS, st.n,
           (unsigned long long)cycles_to_ns(st.min),
           (unsigned long long)cycles_to_ns(st.n ? st.sum / st.n : 0),
           (unsigned long long)cycles_to_ns(st.max),
           overruns);
    fflush(stdout);
    return 0;
}

/* ------------------------------------------------------------------ */

int main(void)
{
    int chid, coid;
    int overruns = 0;
    int rc_timer, rc_ipc;

    printf("LATPROBE_BEGIN\n");
    fflush(stdout);

    g_cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    printf("LATPROBE_CPS %llu\n", (unsigned long long)g_cps);
    fflush(stdout);
    if (g_cps == 0) {
        printf("LATPROBE_RESULT FAIL\n");
        return 1;
    }

    /* Run the measurements at a real-time priority, like a control loop. */
    set_self_fifo(PRIO_SENDER);

    chid = ChannelCreate(0);
    if (chid == -1) {
        perror("ChannelCreate");
        printf("LATPROBE_RESULT FAIL\n");
        return 1;
    }
    coid = ConnectAttach(ND_LOCAL_NODE, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) {
        perror("ConnectAttach");
        printf("LATPROBE_RESULT FAIL\n");
        return 1;
    }
    g_ipc_chid = chid;

    rc_timer = probe_timer(chid, coid, &overruns);
    if (rc_timer != 0)
        printf("LATPROBE_TIMER_ERROR errno=%d\n", errno);

    rc_ipc = probe_ipc(coid);
    if (rc_ipc == 0) {
        printf("LATPROBE_PULSE samples=%d min_ns=%llu avg_ns=%llu max_ns=%llu\n",
               g_ipc_stats.n,
               (unsigned long long)cycles_to_ns(g_ipc_stats.min),
               (unsigned long long)cycles_to_ns(g_ipc_stats.n ? g_ipc_stats.sum / g_ipc_stats.n : 0),
               (unsigned long long)cycles_to_ns(g_ipc_stats.max));
    } else {
        printf("LATPROBE_PULSE_ERROR samples=%d\n", g_ipc_stats.n);
    }
    fflush(stdout);

    printf("LATPROBE_RESULT %s\n", (rc_timer == 0 && rc_ipc == 0) ? "PASS" : "FAIL");
    fflush(stdout);
    return (rc_timer == 0 && rc_ipc == 0) ? 0 : 1;
}
