#include "logger.h"
#include "statistics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_log_mtx = PTHREAD_MUTEX_INITIALIZER;
static FILE           *g_csv_fp = NULL;
static long long       g_max_events = 0;
static long long       g_seq = 0;
static long long       g_csv_rows = 0;
static int             g_csv_truncated = 0;
static int             g_stream_stdout = 0;

static log_event_t     g_ring[RECENT_EVENT_RING];
static int             g_ring_count = 0;
static long long       g_events_dropped_stream = 0;

static void json_escape(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (!src || dst_sz == 0) {
        if (dst_sz > 0) dst[0] = '\0';
        return;
    }
    for (size_t i = 0; src[i] != '\0' && j + 2 < dst_sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 2 >= dst_sz) break;
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c == '\n') {
            if (j + 2 >= dst_sz) break;
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else if (c == '\r') {
            continue;
        } else if (c >= 32) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

int logger_init(const char *csv_path, long long max_events, int stream_stdout) {
    pthread_mutex_lock(&g_log_mtx);
    g_seq = 0;
    g_csv_rows = 0;
    g_csv_truncated = 0;
    g_max_events = max_events;
    g_stream_stdout = stream_stdout;
    g_ring_count = 0;
    g_events_dropped_stream = 0;

    if (g_csv_fp != NULL) {
        fclose(g_csv_fp);
        g_csv_fp = NULL;
    }

    if (csv_path != NULL && csv_path[0] != '\0') {
        g_csv_fp = fopen(csv_path, "w");
        if (!g_csv_fp) {
            pthread_mutex_unlock(&g_log_mtx);
            return -1;
        }
        setvbuf(g_csv_fp, NULL, _IOFBF, 65536);
        fprintf(g_csv_fp,
                "seq,elapsed_ms,wall_time,philosopher,event_type,fork_id,peer_id,state,detail\n");
    }
    pthread_mutex_unlock(&g_log_mtx);
    return 0;
}

void logger_close(void) {
    pthread_mutex_lock(&g_log_mtx);
    if (g_csv_fp != NULL) {
        fflush(g_csv_fp);
        fclose(g_csv_fp);
        g_csv_fp = NULL;
    }
    pthread_mutex_unlock(&g_log_mtx);
}

const char *event_type_name(event_type_t type) {
    switch (type) {
        case EVT_THREAD_START:  return "THREAD_START";
        case EVT_THREAD_EXIT:   return "THREAD_EXIT";
        case EVT_THINKING:      return "THINKING";
        case EVT_HUNGRY:        return "HUNGRY";
        case EVT_WAITING:       return "WAITING";
        case EVT_ACQUIRE_FORK:  return "ACQUIRE_FORK";
        case EVT_EATING:        return "EATING";
        case EVT_RELEASE_FORK:  return "RELEASE_FORK";
        case EVT_REQUEST_FORK:  return "REQUEST_FORK";
        case EVT_CLEAN_FORK:    return "CLEAN_FORK";
        case EVT_TRANSFER_FORK: return "TRANSFER_FORK";
        case EVT_DIRTY_FORK:    return "DIRTY_FORK";
        case EVT_CONTROL:       return "CONTROL";
        case EVT_ERROR:         return "ERROR";
        default:                return "UNKNOWN";
    }
}

void logger_log(sim_context_t *ctx, int phil_id, event_type_t type,
                int fork_id, int peer_id, phil_state_t state,
                const char *detail) {
    long long now = sim_now_ns();
    double elapsed_ms = (ctx && ctx->start_ns > 0) ? (double)(now - ctx->start_ns) / 1e6 : 0.0;
    char wall[24];
    sim_wall_time_str(wall, sizeof(wall));

    pthread_mutex_lock(&g_log_mtx);
    g_seq++;
    long long seq = g_seq;

    if (g_csv_fp != NULL) {
        if (g_max_events <= 0 || g_csv_rows < g_max_events) {
            char phil_buf[16];
            char fork_buf[16];
            char peer_buf[16];
            if (phil_id >= 0) snprintf(phil_buf, sizeof(phil_buf), "P%d", phil_id);
            else snprintf(phil_buf, sizeof(phil_buf), "SYS");
            if (fork_id >= 0) snprintf(fork_buf, sizeof(fork_buf), "F%d", fork_id);
            else snprintf(fork_buf, sizeof(fork_buf), "-");
            if (peer_id >= 0) snprintf(peer_buf, sizeof(peer_buf), "P%d", peer_id);
            else snprintf(peer_buf, sizeof(peer_buf), "-");

            /* Replace commas in detail with semicolons for clean CSV */
            char clean_detail[160];
            size_t k = 0;
            if (detail) {
                for (size_t i = 0; detail[i] != '\0' && k + 1 < sizeof(clean_detail); i++) {
                    char ch = detail[i];
                    clean_detail[k++] = (ch == ',' || ch == '\n' || ch == '\r') ? ';' : ch;
                }
            }
            clean_detail[k] = '\0';

            fprintf(g_csv_fp, "%lld,%.3f,%s,%s,%s,%s,%s,%s,%s\n",
                    seq, elapsed_ms, wall, phil_buf, event_type_name(type),
                    fork_buf, peer_buf, phil_state_name(state), clean_detail);
            g_csv_rows++;
        } else {
            g_csv_truncated = 1;
        }
    }

    if (g_stream_stdout) {
        if (g_ring_count < RECENT_EVENT_RING) {
            log_event_t *ev = &g_ring[g_ring_count++];
            ev->seq = seq;
            ev->elapsed_ms = elapsed_ms;
            snprintf(ev->wall_time, sizeof(ev->wall_time), "%s", wall);
            ev->phil_id = phil_id;
            ev->type = type;
            ev->fork_id = fork_id;
            ev->peer_id = peer_id;
            ev->state = state;
            snprintf(ev->detail, sizeof(ev->detail), "%s", detail ? detail : "");
        } else {
            /* Keep most recent events in sliding shift */
            memmove(&g_ring[0], &g_ring[1], sizeof(log_event_t) * (RECENT_EVENT_RING - 1));
            log_event_t *ev = &g_ring[RECENT_EVENT_RING - 1];
            ev->seq = seq;
            ev->elapsed_ms = elapsed_ms;
            snprintf(ev->wall_time, sizeof(ev->wall_time), "%s", wall);
            ev->phil_id = phil_id;
            ev->type = type;
            ev->fork_id = fork_id;
            ev->peer_id = peer_id;
            ev->state = state;
            snprintf(ev->detail, sizeof(ev->detail), "%s", detail ? detail : "");
            g_events_dropped_stream++;
        }
    }
    pthread_mutex_unlock(&g_log_mtx);
}

void logger_emit_snapshot(sim_context_t *ctx) {
    if (!g_stream_stdout) {
        return;
    }

    int n = ctx->num_phils;
    fork_snapshot_t forks[MAX_PHILOSOPHERS];
    if (ctx->snapshot_forks_fn) {
        ctx->snapshot_forks_fn(ctx, forks);
    } else {
        for (int i = 0; i < n; i++) {
            forks[i].owner = -1;
            forks[i].dirty = 0;
            forks[i].request_by = -1;
            forks[i].owner_eating = 0;
        }
    }

    /* Snapshot philosopher states safely outside log_mtx */
    phil_state_t st[MAX_PHILOSOPHERS];
    long long meals[MAX_PHILOSOPHERS];
    double avg_w[MAX_PHILOSOPHERS];
    double max_w[MAX_PHILOSOPHERS];
    int f1[MAX_PHILOSOPHERS];
    int f2[MAX_PHILOSOPHERS];
    int wf[MAX_PHILOSOPHERS];

    for (int i = 0; i < n; i++) {
        philosopher_t *p = &ctx->phils[i];
        pthread_mutex_lock(&p->stat_mtx);
        st[i] = p->state;
        meals[i] = p->meals;
        avg_w[i] = (p->meals > 0) ? ((double)p->total_wait_ns / (double)p->meals) / 1e6 : 0.0;
        max_w[i] = (double)p->max_wait_ns / 1e6;
        f1[i] = p->held_fork_1;
        f2[i] = p->held_fork_2;
        wf[i] = p->waiting_fork;
        pthread_mutex_unlock(&p->stat_mtx);
    }

    sim_summary_t sum;
    statistics_compute(ctx, &sum);

    run_mode_t rmode;
    pthread_mutex_lock(&ctx->ctrl_mtx);
    rmode = ctx->run_mode;
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    /* Grab buffered events and copy quickly under g_log_mtx */
    log_event_t local_ev[RECENT_EVENT_RING];
    int ev_count = 0;
    long long dropped = 0;

    pthread_mutex_lock(&g_log_mtx);
    ev_count = g_ring_count;
    if (ev_count > 0) {
        memcpy(local_ev, g_ring, sizeof(log_event_t) * (size_t)ev_count);
    }
    g_ring_count = 0;
    dropped = g_events_dropped_stream;
    g_events_dropped_stream = 0;

    printf("{\"type\":\"snapshot\",\"algo\":\"%s\",\"n\":%d,\"run_mode\":\"%s\","
           "\"elapsed_ms\":%.2f,\"total_meals\":%lld,\"min_meals\":%lld,\"max_meals\":%lld,"
           "\"mean_wait_ms\":%.4f,\"max_wait_ms\":%.4f,\"jain\":%.6f,\"throughput\":%.2f,"
           "\"ratio\":%.4f,\"ratio_valid\":%s,\"deadlock_detected\":%s,"
           "\"acquisitions\":%lld,\"releases\":%lld,\"transfers\":%lld,"
           "\"invariant_violations\":%lld,\"events_dropped\":%lld,",
           algo_name(ctx->cfg.algo), n,
           (rmode == RUN_PAUSED) ? "paused" : (rmode == RUN_STOPPING ? "stopping" : "running"),
           sum.elapsed_sec * 1000.0,
           sum.total_meals, sum.min_meals, sum.max_meals,
           sum.mean_wait_ms, sum.max_wait_ms, sum.jains_fairness_index,
           sum.throughput_meals_per_sec,
           sum.max_min_ratio, sum.ratio_valid ? "true" : "false",
           sum.deadlock_detected ? "true" : "false",
           sum.acquisitions_count, sum.releases_count, sum.transfers_count,
           sum.invariant_violations, dropped);

    printf("\"philosophers\":[");
    for (int i = 0; i < n; i++) {
        printf("%s{\"id\":%d,\"state\":\"%s\",\"meals\":%lld,\"avg_wait_ms\":%.3f,"
               "\"max_wait_ms\":%.3f,\"f1\":%d,\"f2\":%d,\"waiting_fork\":%d}",
               (i > 0) ? "," : "", i, phil_state_name(st[i]), meals[i],
               avg_w[i], max_w[i], f1[i], f2[i], wf[i]);
    }
    printf("],\"forks\":[");
    for (int i = 0; i < n; i++) {
        printf("%s{\"id\":%d,\"owner\":%d,\"dirty\":%s,\"request_by\":%d,\"owner_eating\":%s}",
               (i > 0) ? "," : "", i, forks[i].owner,
               forks[i].dirty ? "true" : "false",
               forks[i].request_by,
               forks[i].owner_eating ? "true" : "false");
    }
    printf("],\"events\":[");
    for (int i = 0; i < ev_count; i++) {
        char esc[320];
        json_escape(local_ev[i].detail, esc, sizeof(esc));
        printf("%s{\"seq\":%lld,\"elapsed_ms\":%.3f,\"wall_time\":\"%s\","
               "\"phil_id\":%d,\"event_type\":\"%s\",\"fork_id\":%d,\"peer_id\":%d,"
               "\"state\":\"%s\",\"detail\":\"%s\"}",
               (i > 0) ? "," : "",
               local_ev[i].seq, local_ev[i].elapsed_ms, local_ev[i].wall_time,
               local_ev[i].phil_id, event_type_name(local_ev[i].type),
               local_ev[i].fork_id, local_ev[i].peer_id,
               phil_state_name(local_ev[i].state), esc);
    }
    printf("]}\n");
    fflush(stdout);
    pthread_mutex_unlock(&g_log_mtx);
}

void logger_emit_control(sim_context_t *ctx, const char *action, const char *msg) {
    logger_log(ctx, -1, EVT_CONTROL, -1, -1, STATE_THINKING, msg);
    if (!g_stream_stdout) {
        return;
    }
    char esc[256];
    json_escape(msg ? msg : "", esc, sizeof(esc));
    pthread_mutex_lock(&g_log_mtx);
    printf("{\"type\":\"control\",\"action\":\"%s\",\"message\":\"%s\"}\n",
           action ? action : "", esc);
    fflush(stdout);
    pthread_mutex_unlock(&g_log_mtx);
}

long long logger_total_events(void) {
    long long v;
    pthread_mutex_lock(&g_log_mtx);
    v = g_seq;
    pthread_mutex_unlock(&g_log_mtx);
    return v;
}

int logger_is_csv_truncated(void) {
    int v;
    pthread_mutex_lock(&g_log_mtx);
    v = g_csv_truncated;
    pthread_mutex_unlock(&g_log_mtx);
    return v;
}
