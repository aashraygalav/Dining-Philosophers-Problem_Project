#include "resource_hierarchy.h"
#include "logger.h"
#include <errno.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    sem_t           forks[MAX_PHILOSOPHERS];
    pthread_mutex_t vis_mtx[MAX_PHILOSOPHERS];
    int             fork_owner[MAX_PHILOSOPHERS];
    int             num_forks;
} rh_state_t;

static void rh_snapshot_forks(sim_context_t *ctx, fork_snapshot_t *out) {
    rh_state_t *st = (rh_state_t *)ctx->algo_state;
    int n = st->num_forks;
    for (int i = 0; i < n; i++) {
        pthread_mutex_lock(&st->vis_mtx[i]);
        int owner = st->fork_owner[i];
        pthread_mutex_unlock(&st->vis_mtx[i]);

        out[i].owner = owner;
        out[i].dirty = 0; /* Dirty/clean state applies only to Chandy-Misra */
        out[i].request_by = -1;
        out[i].owner_eating = (owner >= 0) ? 1 : 0;
    }
}

static void rh_set_fork_owner(rh_state_t *st, int fork_id, int owner, sim_context_t *ctx) {
    pthread_mutex_lock(&st->vis_mtx[fork_id]);
    if (owner >= 0 && st->fork_owner[fork_id] != -1) {
        /* Invariant 1: No simultaneous ownership of the same fork */
        sim_record_invariant_violation(ctx);
    }
    st->fork_owner[fork_id] = owner;
    pthread_mutex_unlock(&st->vis_mtx[fork_id]);
}

static int rh_sem_wait_interruptible(sem_t *sem) {
    while (sem_wait(sem) != 0) {
        if (errno == EINTR) {
            continue;
        }
        return -1;
    }
    return 0;
}

int rh_init(sim_context_t *ctx) {
    rh_state_t *st = (rh_state_t *)calloc(1, sizeof(rh_state_t));
    if (!st) {
        return -1;
    }
    st->num_forks = ctx->num_phils;

    for (int i = 0; i < st->num_forks; i++) {
        if (sem_init(&st->forks[i], 0, 1) != 0) {
            for (int j = 0; j < i; j++) {
                sem_destroy(&st->forks[j]);
                pthread_mutex_destroy(&st->vis_mtx[j]);
            }
            free(st);
            return -1;
        }
        pthread_mutex_init(&st->vis_mtx[i], NULL);
        st->fork_owner[i] = -1;
    }

    ctx->algo_state = st;
    ctx->snapshot_forks_fn = rh_snapshot_forks;
    return 0;
}

void *rh_philosopher_thread(void *arg) {
    philosopher_t *p = (philosopher_t *)arg;
    sim_context_t *ctx = p->ctx;
    rh_state_t *st = (rh_state_t *)ctx->algo_state;
    int id = p->id;
    int n = ctx->num_phils;

    int left = id;
    int right = (id + 1) % n;
    /* Dijkstra's asymmetric resource ordering: always acquire lower-numbered fork first */
    int first = (left < right) ? left : right;
    int second = (left > right) ? left : right;

    logger_log(ctx, id, EVT_THREAD_START, -1, -1, STATE_THINKING,
               "Thread started (Resource Hierarchy)");

    while (!sim_is_stopping(ctx)) {
        if (ctx->cfg.mode == MODE_MEALS && p->meals >= ctx->cfg.target_meals) {
            break;
        }

        /* 1. Think */
        sim_set_state(ctx, id, STATE_THINKING, -1, -1, -1);
        logger_log(ctx, id, EVT_THINKING, -1, -1, STATE_THINKING, "Thinking");
        long long t_us = ctx->cfg.random_think
                             ? sim_rand_us(p, ctx->cfg.think_us)
                             : ctx->cfg.think_us;
        sim_sleep_us(ctx, t_us);

        /* Cooperative pause / step / stop checkpoint while holding ZERO forks */
        if (!sim_checkpoint(ctx)) {
            break;
        }
        if (ctx->cfg.mode == MODE_MEALS && p->meals >= ctx->cfg.target_meals) {
            break;
        }

        /* 2. Become HUNGRY and start monotonic wait timer */
        long long hungry_ns = sim_now_ns();
        sim_set_state(ctx, id, STATE_HUNGRY, -1, -1, first);
        logger_log(ctx, id, EVT_HUNGRY, first, -1, STATE_HUNGRY,
                   "Became hungry; requesting lower-numbered fork");

        /* 3. Acquire lower-numbered fork (first) */
        sim_set_state(ctx, id, STATE_WAITING, -1, -1, first);
        logger_log(ctx, id, EVT_WAITING, first, -1, STATE_WAITING,
                   "Waiting for lower-numbered fork");

        if (rh_sem_wait_interruptible(&st->forks[first]) != 0) {
            sim_record_invariant_violation(ctx);
            break;
        }
        if (sim_is_stopping(ctx)) {
            sem_post(&st->forks[first]);
            break;
        }
        rh_set_fork_owner(st, first, id, ctx);
        sim_record_acquisition(ctx);
        sim_set_state(ctx, id, STATE_WAITING, first, -1, second);
        logger_log(ctx, id, EVT_ACQUIRE_FORK, first, -1, STATE_WAITING,
                   "Acquired lower-numbered fork");

        /* 4. Acquire higher-numbered fork (second) */
        logger_log(ctx, id, EVT_WAITING, second, -1, STATE_WAITING,
                   "Waiting for higher-numbered fork");

        if (rh_sem_wait_interruptible(&st->forks[second]) != 0) {
            sim_record_invariant_violation(ctx);
            rh_set_fork_owner(st, first, -1, ctx);
            sem_post(&st->forks[first]);
            sim_record_release(ctx);
            break;
        }
        if (sim_is_stopping(ctx)) {
            sem_post(&st->forks[second]);
            rh_set_fork_owner(st, first, -1, ctx);
            sem_post(&st->forks[first]);
            sim_record_release(ctx);
            logger_log(ctx, id, EVT_RELEASE_FORK, first, -1, STATE_THINKING,
                       "Released lower-numbered fork on shutdown");
            break;
        }

        /* Invariant check: first < second and both owned exclusively by id */
        if (first >= second) {
            sim_record_invariant_violation(ctx);
        }
        rh_set_fork_owner(st, second, id, ctx);
        sim_record_acquisition(ctx);
        logger_log(ctx, id, EVT_ACQUIRE_FORK, second, -1, STATE_EATING,
                   "Acquired higher-numbered fork");

        /* 5. Enter EATING */
        sim_record_meal_start(ctx, id, hungry_ns);
        sim_set_state(ctx, id, STATE_EATING, first, second, -1);
        logger_log(ctx, id, EVT_EATING, -1, -1, STATE_EATING,
                   "Entered EATING with both forks");

        sim_sleep_us(ctx, ctx->cfg.eat_us);
        sim_record_meal_end(ctx, id);

        /* 6. Release higher-numbered fork, then lower-numbered fork */
        rh_set_fork_owner(st, second, -1, ctx);
        sem_post(&st->forks[second]);
        sim_record_release(ctx);
        logger_log(ctx, id, EVT_RELEASE_FORK, second, -1, STATE_THINKING,
                   "Released higher-numbered fork");

        rh_set_fork_owner(st, first, -1, ctx);
        sem_post(&st->forks[first]);
        sim_record_release(ctx);
        logger_log(ctx, id, EVT_RELEASE_FORK, first, -1, STATE_THINKING,
                   "Released lower-numbered fork");
    }

    sim_set_state(ctx, id, STATE_DONE, -1, -1, -1);
    logger_log(ctx, id, EVT_THREAD_EXIT, -1, -1, STATE_DONE, "Thread exiting cleanly");

    pthread_mutex_lock(&ctx->ctrl_mtx);
    ctx->active_threads--;
    pthread_cond_broadcast(&ctx->ctrl_cond);
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    return NULL;
}

void rh_wake_all(sim_context_t *ctx) {
    rh_state_t *st = (rh_state_t *)ctx->algo_state;
    if (!st) {
        return;
    }
    /* At most 2 adjacent threads can block on each fork semaphore; posting twice wakes any waiter */
    for (int i = 0; i < st->num_forks; i++) {
        sem_post(&st->forks[i]);
        sem_post(&st->forks[i]);
    }
}

void rh_cleanup(sim_context_t *ctx) {
    rh_state_t *st = (rh_state_t *)ctx->algo_state;
    if (!st) {
        return;
    }
    for (int i = 0; i < st->num_forks; i++) {
        if (st->fork_owner[i] != -1) {
            /* Invariant 3: Every acquired resource must eventually be released */
            sim_record_invariant_violation(ctx);
        }
        sem_destroy(&st->forks[i]);
        pthread_mutex_destroy(&st->vis_mtx[i]);
    }
    free(st);
    ctx->algo_state = NULL;
}
