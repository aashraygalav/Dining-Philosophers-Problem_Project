#include "philosopher.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#endif

long long sim_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + (long long)ts.tv_nsec;
}

void sim_wall_time_str(char *buf, size_t buf_sz) {
    struct timespec ts;
    struct tm tm_info;
    time_t sec;
    long ms;

    clock_gettime(CLOCK_REALTIME, &ts);
    sec = ts.tv_sec;
    ms = ts.tv_nsec / 1000000L;

#ifdef _WIN32
    localtime_s(&tm_info, &sec);
#else
    localtime_r(&sec, &tm_info);
#endif

    snprintf(buf, buf_sz, "%02d:%02d:%02d.%03ld",
             tm_info.tm_hour, tm_info.tm_min, tm_info.tm_sec, ms);
}

void sim_sleep_us(sim_context_t *ctx, long long us) {
    if (us <= 0) {
        return;
    }

    if (us <= 20000LL) {
        struct timespec req;
        req.tv_sec = (time_t)(us / 1000000LL);
        req.tv_nsec = (long)((us % 1000000LL) * 1000LL);
        nanosleep(&req, NULL);
        return;
    }

    long long remaining = us;
    while (remaining > 0) {
        if (ctx != NULL && sim_is_stopping(ctx)) {
            break;
        }
        long long chunk = (remaining > 20000LL) ? 20000LL : remaining;
        struct timespec req;
        req.tv_sec = (time_t)(chunk / 1000000LL);
        req.tv_nsec = (long)((chunk % 1000000LL) * 1000LL);
        nanosleep(&req, NULL);
        remaining -= chunk;
    }
}

long long sim_rand_us(philosopher_t *p, long long max_us) {
    if (max_us <= 0) {
        return 0;
    }
    p->rng_state = p->rng_state * 1664525u + 1013904223u;
    return (long long)(p->rng_state % (unsigned int)(max_us + 1));
}

int sim_checkpoint(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->ctrl_mtx);
    while (ctx->run_mode == RUN_PAUSED && ctx->step_credits <= 0) {
        pthread_cond_wait(&ctx->ctrl_cond, &ctx->ctrl_mtx);
    }
    if (ctx->run_mode == RUN_STOPPING) {
        pthread_mutex_unlock(&ctx->ctrl_mtx);
        return 0;
    }
    if (ctx->run_mode == RUN_PAUSED && ctx->step_credits > 0) {
        ctx->step_credits--;
    }
    pthread_mutex_unlock(&ctx->ctrl_mtx);
    return 1;
}

void sim_request_pause(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->ctrl_mtx);
    if (ctx->run_mode == RUN_RUNNING) {
        ctx->run_mode = RUN_PAUSED;
        ctx->pause_started_ns = sim_now_ns();
    }
    pthread_mutex_unlock(&ctx->ctrl_mtx);
}

void sim_request_resume(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->ctrl_mtx);
    if (ctx->run_mode == RUN_PAUSED) {
        long long now = sim_now_ns();
        if (ctx->pause_started_ns > 0) {
            ctx->total_paused_ns += (now - ctx->pause_started_ns);
            ctx->pause_started_ns = 0;
        }
        ctx->step_credits = 0;
        ctx->run_mode = RUN_RUNNING;
        pthread_cond_broadcast(&ctx->ctrl_cond);
    }
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->last_progress_ns = sim_now_ns();
    pthread_mutex_unlock(&ctx->diag_mtx);
}

void sim_request_step(sim_context_t *ctx, long long credits) {
    if (credits <= 0) {
        credits = 1;
    }
    pthread_mutex_lock(&ctx->ctrl_mtx);
    if (ctx->run_mode == RUN_PAUSED) {
        ctx->step_credits += credits;
        /* Signal enough threads to consume credits */
        pthread_cond_broadcast(&ctx->ctrl_cond);
    }
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->last_progress_ns = sim_now_ns();
    pthread_mutex_unlock(&ctx->diag_mtx);
}

void sim_request_stop(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->ctrl_mtx);
    if (ctx->run_mode == RUN_PAUSED && ctx->pause_started_ns > 0) {
        ctx->total_paused_ns += (sim_now_ns() - ctx->pause_started_ns);
        ctx->pause_started_ns = 0;
    }
    ctx->run_mode = RUN_STOPPING;
    pthread_cond_broadcast(&ctx->ctrl_cond);
    pthread_mutex_unlock(&ctx->ctrl_mtx);
}

int sim_is_stopping(sim_context_t *ctx) {
    int stopping;
    pthread_mutex_lock(&ctx->ctrl_mtx);
    stopping = (ctx->run_mode == RUN_STOPPING);
    pthread_mutex_unlock(&ctx->ctrl_mtx);
    return stopping;
}

void sim_set_state(sim_context_t *ctx, int phil_id, phil_state_t st,
                   int f1, int f2, int waiting_f) {
    philosopher_t *p = &ctx->phils[phil_id];
    pthread_mutex_lock(&p->stat_mtx);
    p->state = st;
    p->held_fork_1 = f1;
    p->held_fork_2 = f2;
    p->waiting_fork = waiting_f;
    if (st == STATE_HUNGRY && p->hungry_since_ns == 0) {
        p->hungry_since_ns = sim_now_ns();
    } else if (st == STATE_THINKING || st == STATE_DONE) {
        p->hungry_since_ns = 0;
    }
    pthread_mutex_unlock(&p->stat_mtx);
}

void sim_record_meal_start(sim_context_t *ctx, int phil_id, long long hungry_ns) {
    long long now = sim_now_ns();
    long long wait_ns = (now > hungry_ns) ? (now - hungry_ns) : 0;
    philosopher_t *p = &ctx->phils[phil_id];

    pthread_mutex_lock(&p->stat_mtx);
    p->meals++;
    p->last_wait_ns = wait_ns;
    p->total_wait_ns += wait_ns;
    if (wait_ns > p->max_wait_ns) {
        p->max_wait_ns = wait_ns;
    }
    if (p->last_eat_end_ns > 0 && now > p->last_eat_end_ns) {
        long long gap = now - p->last_eat_end_ns;
        if (gap > p->max_eat_gap_ns) {
            p->max_eat_gap_ns = gap;
        }
    }
    p->hungry_since_ns = 0;
    pthread_mutex_unlock(&p->stat_mtx);

    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->last_progress_ns = now;
    pthread_mutex_unlock(&ctx->diag_mtx);
}

void sim_record_meal_end(sim_context_t *ctx, int phil_id) {
    long long now = sim_now_ns();
    philosopher_t *p = &ctx->phils[phil_id];
    pthread_mutex_lock(&p->stat_mtx);
    p->last_eat_end_ns = now;
    pthread_mutex_unlock(&p->stat_mtx);
}

void sim_record_invariant_violation(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->invariant_violations++;
    pthread_mutex_unlock(&ctx->diag_mtx);
}

void sim_record_acquisition(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->acquisitions_count++;
    pthread_mutex_unlock(&ctx->diag_mtx);
}

void sim_record_release(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->releases_count++;
    pthread_mutex_unlock(&ctx->diag_mtx);
}

void sim_record_transfer(sim_context_t *ctx) {
    pthread_mutex_lock(&ctx->diag_mtx);
    ctx->transfers_count++;
    pthread_mutex_unlock(&ctx->diag_mtx);
}

const char *phil_state_name(phil_state_t st) {
    switch (st) {
        case STATE_THINKING: return "THINKING";
        case STATE_HUNGRY:   return "HUNGRY";
        case STATE_WAITING:  return "WAITING";
        case STATE_EATING:   return "EATING";
        case STATE_DONE:     return "DONE";
        default:             return "UNKNOWN";
    }
}

const char *algo_name(algo_t algo) {
    return (algo == ALGO_CHANDY_MISRA) ? "chandy_misra" : "hierarchy";
}
