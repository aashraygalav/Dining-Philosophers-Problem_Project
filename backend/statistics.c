#include "statistics.h"
#include "logger.h"
#include <stdio.h>
#include <string.h>

void statistics_compute(sim_context_t *ctx, sim_summary_t *out) {
    memset(out, 0, sizeof(*out));
    int n = ctx->num_phils;

    long long total_meals = 0;
    long long min_meals = -1;
    long long max_meals = 0;
    long long sum_wait_ns = 0;
    long long max_wait_ns = 0;
    long long max_gap_ns = 0;
    double sum_x = 0.0;
    double sum_x2 = 0.0;

    long long ref_now = (ctx->end_ns > 0) ? ctx->end_ns : sim_now_ns();

    for (int i = 0; i < n; i++) {
        philosopher_t *p = &ctx->phils[i];
        pthread_mutex_lock(&p->stat_mtx);
        long long m = p->meals;
        long long tw = p->total_wait_ns;
        long long mw = p->max_wait_ns;
        long long mg = p->max_eat_gap_ns;
        long long last_eat = p->last_eat_end_ns;
        long long hungry_since = p->hungry_since_ns;
        pthread_mutex_unlock(&p->stat_mtx);

        if (last_eat > 0 && ref_now > last_eat) {
            long long tail_gap = ref_now - last_eat;
            if (tail_gap > mg) mg = tail_gap;
        } else if (last_eat == 0 && ctx->start_ns > 0 && ref_now > ctx->start_ns) {
            long long tail_gap = ref_now - ctx->start_ns;
            if (tail_gap > mg) mg = tail_gap;
        }
        if (hungry_since > 0 && ref_now > hungry_since) {
            long long active_wait = ref_now - hungry_since;
            if (active_wait > mw && m == 0) {
                mw = active_wait;
            }
        }

        total_meals += m;
        if (min_meals < 0 || m < min_meals) min_meals = m;
        if (m > max_meals) max_meals = m;
        sum_wait_ns += tw;
        if (mw > max_wait_ns) max_wait_ns = mw;
        if (mg > max_gap_ns) max_gap_ns = mg;

        sum_x += (double)m;
        sum_x2 += (double)m * (double)m;
    }

    if (min_meals < 0) min_meals = 0;

    long long paused = 0;
    pthread_mutex_lock(&ctx->ctrl_mtx);
    paused = ctx->total_paused_ns;
    if (ctx->run_mode == RUN_PAUSED && ctx->pause_started_ns > 0 && ref_now > ctx->pause_started_ns) {
        paused += (ref_now - ctx->pause_started_ns);
    }
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    long long active_ns = ref_now - ctx->start_ns - paused;
    if (active_ns < 1000LL) active_ns = 1000LL;

    pthread_mutex_lock(&ctx->diag_mtx);
    out->deadlock_detected = ctx->deadlock_detected;
    out->invariant_violations = ctx->invariant_violations;
    out->transfers_count = ctx->transfers_count;
    out->acquisitions_count = ctx->acquisitions_count;
    out->releases_count = ctx->releases_count;
    pthread_mutex_unlock(&ctx->diag_mtx);

    out->total_meals = total_meals;
    out->min_meals = min_meals;
    out->max_meals = max_meals;
    out->mean_wait_ms = (total_meals > 0) ? ((double)sum_wait_ns / (double)total_meals) / 1e6 : 0.0;
    out->max_wait_ms = (double)max_wait_ns / 1e6;
    out->max_eat_gap_ms = (double)max_gap_ns / 1e6;
    out->jains_fairness_index = (sum_x2 > 0.0) ? (sum_x * sum_x) / ((double)n * sum_x2) : 0.0;

    if (min_meals > 0) {
        out->ratio_valid = 1;
        out->max_min_ratio = (double)max_meals / (double)min_meals;
    } else {
        out->ratio_valid = 0;
        out->max_min_ratio = 0.0;
    }

    out->elapsed_sec = (double)active_ns / 1e9;
    out->throughput_meals_per_sec = (double)total_meals / out->elapsed_sec;
    out->all_philosophers_ate = (min_meals > 0) ? 1 : 0;
    out->threshold_exceeded = (out->max_wait_ms > ctx->cfg.starvation_threshold_ms) ? 1 : 0;

    /* Empirical verification classification */
    if (out->deadlock_detected) {
        snprintf(out->verification_status, sizeof(out->verification_status), "NOT VERIFIED");
        snprintf(out->verification_reason, sizeof(out->verification_reason),
                 "Deadlock watchdog triggered during execution.");
    } else if (out->invariant_violations > 0) {
        snprintf(out->verification_status, sizeof(out->verification_status), "NOT VERIFIED");
        snprintf(out->verification_reason, sizeof(out->verification_reason),
                 "Synchronization invariant violation detected (%lld).", out->invariant_violations);
    } else if (!out->all_philosophers_ate) {
        snprintf(out->verification_status, sizeof(out->verification_status), "NOT VERIFIED");
        snprintf(out->verification_reason, sizeof(out->verification_reason),
                 "At least one philosopher completed 0 meals during this run (min_meals = 0).");
    } else if (out->threshold_exceeded) {
        snprintf(out->verification_status, sizeof(out->verification_status), "WARNING");
        snprintf(out->verification_reason, sizeof(out->verification_reason),
                 "Max wait %.3f ms exceeded configured threshold (%.3f ms).",
                 out->max_wait_ms, ctx->cfg.starvation_threshold_ms);
    } else if (out->ratio_valid && out->min_meals >= 5 && out->max_min_ratio > 1.5) {
        snprintf(out->verification_status, sizeof(out->verification_status), "WARNING");
        snprintf(out->verification_reason, sizeof(out->verification_reason),
                 "All philosophers ate without exceeding wait threshold, but meal imbalance ratio is %.2fx.",
                 out->max_min_ratio);
    } else {
        snprintf(out->verification_status, sizeof(out->verification_status), "PASS");
        snprintf(out->verification_reason, sizeof(out->verification_reason),
                 "No deadlock observed, all %d philosophers ate, max wait %.3f ms <= %.3f ms threshold.",
                 n, out->max_wait_ms, ctx->cfg.starvation_threshold_ms);
    }
}

void statistics_format_json(sim_context_t *ctx, const sim_summary_t *sum,
                            char *buf, size_t buf_sz) {
    size_t pos = 0;
    int n = ctx->num_phils;

    pos += (size_t)snprintf(buf + pos, (pos < buf_sz) ? buf_sz - pos : 0,
        "{\"type\":\"complete\",\"algo\":\"%s\",\"num_philosophers\":%d,"
        "\"mode\":\"%s\",\"duration_ms\":%lld,\"target_meals\":%lld,"
        "\"think_us\":%lld,\"eat_us\":%lld,\"random_think\":%s,"
        "\"starvation_threshold_ms\":%.3f,"
        "\"total_meals\":%lld,\"min_meals\":%lld,\"max_meals\":%lld,"
        "\"mean_wait_ms\":%.4f,\"max_wait_ms\":%.4f,\"max_eat_gap_ms\":%.4f,"
        "\"jains_fairness_index\":%.6f,\"max_min_ratio\":%.4f,\"ratio_valid\":%s,"
        "\"elapsed_sec\":%.6f,\"throughput_meals_per_sec\":%.2f,"
        "\"all_philosophers_ate\":%s,\"deadlock_detected\":%s,"
        "\"threshold_exceeded\":%s,\"invariant_violations\":%lld,"
        "\"acquisitions\":%lld,\"releases\":%lld,\"transfers\":%lld,"
        "\"total_events_logged\":%lld,\"csv_truncated\":%s,"
        "\"verification_status\":\"%s\",\"verification_reason\":\"%s\","
        "\"per_philosopher\":[",
        algo_name(ctx->cfg.algo), n,
        (ctx->cfg.mode == MODE_MEALS) ? "meals" : "duration",
        ctx->cfg.duration_ms, ctx->cfg.target_meals,
        ctx->cfg.think_us, ctx->cfg.eat_us,
        ctx->cfg.random_think ? "true" : "false",
        ctx->cfg.starvation_threshold_ms,
        sum->total_meals, sum->min_meals, sum->max_meals,
        sum->mean_wait_ms, sum->max_wait_ms, sum->max_eat_gap_ms,
        sum->jains_fairness_index, sum->max_min_ratio,
        sum->ratio_valid ? "true" : "false",
        sum->elapsed_sec, sum->throughput_meals_per_sec,
        sum->all_philosophers_ate ? "true" : "false",
        sum->deadlock_detected ? "true" : "false",
        sum->threshold_exceeded ? "true" : "false",
        sum->invariant_violations,
        sum->acquisitions_count, sum->releases_count, sum->transfers_count,
        logger_total_events(), logger_is_csv_truncated() ? "true" : "false",
        sum->verification_status, sum->verification_reason);

    for (int i = 0; i < n && pos < buf_sz; i++) {
        philosopher_t *p = &ctx->phils[i];
        pthread_mutex_lock(&p->stat_mtx);
        long long m = p->meals;
        double total_w = (double)p->total_wait_ns / 1e6;
        double avg_w = (m > 0) ? total_w / (double)m : 0.0;
        double max_w = (double)p->max_wait_ns / 1e6;
        long long mg = p->max_eat_gap_ns;
        if (p->last_eat_end_ns > 0 && ctx->end_ns > p->last_eat_end_ns) {
            long long tail = ctx->end_ns - p->last_eat_end_ns;
            if (tail > mg) mg = tail;
        } else if (p->last_eat_end_ns == 0 && ctx->end_ns > ctx->start_ns) {
            long long tail = ctx->end_ns - ctx->start_ns;
            if (tail > mg) mg = tail;
        }
        double max_gap_ms = (double)mg / 1e6;
        pthread_mutex_unlock(&p->stat_mtx);

        pos += (size_t)snprintf(buf + pos, (pos < buf_sz) ? buf_sz - pos : 0,
            "%s{\"id\":%d,\"meals\":%lld,\"total_wait_ms\":%.4f,"
            "\"avg_wait_ms\":%.4f,\"max_wait_ms\":%.4f,\"max_eat_gap_ms\":%.4f}",
            (i > 0) ? "," : "", i, m, total_w, avg_w, max_w, max_gap_ms);
    }

    snprintf(buf + pos, (pos < buf_sz) ? buf_sz - pos : 0, "]}");
}

int statistics_write_json_file(sim_context_t *ctx, const sim_summary_t *sum,
                               const char *path) {
    if (!path || path[0] == '\0') {
        return 0;
    }
    char buf[65536];
    statistics_format_json(ctx, sum, buf, sizeof(buf));
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return -1;
    }
    fprintf(fp, "%s\n", buf);
    fclose(fp);
    return 0;
}
