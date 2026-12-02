#include "chandy_misra.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    pthread_mutex_t mtx;
    pthread_cond_t  cond;
    int             owner;
    bool            dirty;
    int             request_by;
    bool            owner_eating;
} cm_fork_t;

typedef struct {
    cm_fork_t forks[MAX_PHILOSOPHERS];
    int       num_forks;
} cm_state_t;

static void cm_snapshot_forks(sim_context_t *ctx, fork_snapshot_t *out) {
    cm_state_t *st = (cm_state_t *)ctx->algo_state;
    int n = st->num_forks;
    for (int i = 0; i < n; i++) {
        pthread_mutex_lock(&st->forks[i].mtx);
        out[i].owner = st->forks[i].owner;
        out[i].dirty = st->forks[i].dirty ? 1 : 0;
        out[i].request_by = st->forks[i].request_by;
        out[i].owner_eating = st->forks[i].owner_eating ? 1 : 0;
        pthread_mutex_unlock(&st->forks[i].mtx);
    }
}

int cm_init(sim_context_t *ctx) {
    cm_state_t *st = (cm_state_t *)calloc(1, sizeof(cm_state_t));
    if (!st) {
        return -1;
    }
    int n = ctx->num_phils;
    st->num_forks = n;

    for (int f = 0; f < n; f++) {
        /* Philosopher i uses left = i and right = (i + 1) % n, so fork f sits between (f - 1 + n) % n and f */
        int u = (f - 1 + n) % n;
        int v = f;
        pthread_mutex_init(&st->forks[f].mtx, NULL);
        pthread_cond_init(&st->forks[f].cond, NULL);
        /*
         * Chandy-Misra acyclic initialization:
         * Every fork starts DIRTY and is held by the lower-ID neighbor min(u, v).
         * Precedence graph edges (holder clean -> peer, or peer -> holder dirty)
         * form a strict DAG with P_{N-1} as initial source and P0 as initial sink.
         */
        st->forks[f].owner = (u < v) ? u : v;
        st->forks[f].dirty = true;
        st->forks[f].request_by = -1;
        st->forks[f].owner_eating = false;
    }

    ctx->algo_state = st;
    ctx->snapshot_forks_fn = cm_snapshot_forks;
    return 0;
}

/*
 * Ensures philosopher `phil_id` owns fork `f` upon returning 1 (or 0 on shutdown).
 * Only locks `forks[f].mtx`; never holds another fork mutex across cond_wait.
 */
static int cm_ensure_fork(sim_context_t *ctx, cm_state_t *st, int phil_id,
                          int f, int other_f) {
    cm_fork_t *fk = &st->forks[f];
    int logged_request = 0;

    pthread_mutex_lock(&fk->mtx);
    while (!sim_is_stopping(ctx)) {
        if (fk->owner == phil_id) {
            pthread_mutex_unlock(&fk->mtx);
            return 1;
        }

        int current_owner = fk->owner;
        if (fk->request_by != phil_id) {
            fk->request_by = phil_id;
            if (!logged_request) {
                logged_request = 1;
                logger_log(ctx, phil_id, EVT_REQUEST_FORK, f, current_owner,
                           STATE_WAITING, "Sent request token for fork");
            }
        }

        if (fk->dirty && !fk->owner_eating) {
            /*
             * Holder is not eating and fork is DIRTY:
             * Requester has precedence over holder; clean fork and transfer ownership.
             */
            int prev_owner = fk->owner;
            if (prev_owner == phil_id) {
                logger_log(ctx, phil_id, EVT_ERROR, f, prev_owner, STATE_WAITING,
                           "INV1: prev_owner == phil_id in cm_ensure_fork");
                sim_record_invariant_violation(ctx);
            }
            fk->dirty = false;
            fk->owner = phil_id;
            fk->request_by = -1;
            pthread_mutex_unlock(&fk->mtx);

            sim_record_transfer(ctx);
            sim_record_acquisition(ctx);
            logger_log(ctx, phil_id, EVT_CLEAN_FORK, f, prev_owner,
                       STATE_WAITING, "Cleaned dirty fork upon transfer");
            logger_log(ctx, phil_id, EVT_TRANSFER_FORK, f, prev_owner,
                       STATE_WAITING, "Transferred fork ownership");
            return 1;
        }

        /* Fork is CLEAN (holder has priority) or holder is actively EATING: wait safely */
        int is_eating = fk->owner_eating;
        sim_set_state(ctx, phil_id, STATE_WAITING, -1, -1, f);
        logger_log(ctx, phil_id, EVT_WAITING, f, current_owner, STATE_WAITING,
                   is_eating ? "Waiting: owner currently eating"
                             : "Waiting: fork is clean (owner retains priority)");
        (void)other_f;
        pthread_cond_wait(&fk->cond, &fk->mtx);
    }
    pthread_mutex_unlock(&fk->mtx);
    return 0;
}

void *cm_philosopher_thread(void *arg) {
    philosopher_t *p = (philosopher_t *)arg;
    sim_context_t *ctx = p->ctx;
    cm_state_t *st = (cm_state_t *)ctx->algo_state;
    int id = p->id;
    int n = ctx->num_phils;

    int left = id;
    int right = (id + 1) % n;
    /* Ascending lock ordering for internal multi-fork mutex checks (lo < hi) */
    int lo = (left < right) ? left : right;
    int hi = (left > right) ? left : right;

    logger_log(ctx, id, EVT_THREAD_START, -1, -1, STATE_THINKING,
               "Thread started (Chandy-Misra dirty/clean protocol)");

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

        /* Cooperative pause / step / stop checkpoint while not eating */
        if (!sim_checkpoint(ctx)) {
            break;
        }
        if (ctx->cfg.mode == MODE_MEALS && p->meals >= ctx->cfg.target_meals) {
            break;
        }

        /* 2. Become HUNGRY */
        long long hungry_ns = sim_now_ns();
        sim_set_state(ctx, id, STATE_HUNGRY, -1, -1, -1);
        logger_log(ctx, id, EVT_HUNGRY, -1, -1, STATE_HUNGRY, "Became hungry");

        int ready_to_eat = 0;
        while (!sim_is_stopping(ctx)) {
            if (!cm_ensure_fork(ctx, st, id, left, right)) {
                break;
            }
            if (!cm_ensure_fork(ctx, st, id, right, left)) {
                break;
            }

            /*
             * Atomically verify simultaneous ownership of BOTH forks using
             * consistent ascending lock ordering (lo < hi) to prevent internal deadlock.
             */
            pthread_mutex_lock(&st->forks[lo].mtx);
            pthread_mutex_lock(&st->forks[hi].mtx);
            if (st->forks[left].owner == id && st->forks[right].owner == id) {
                if (st->forks[lo].owner_eating || st->forks[hi].owner_eating) {
                    logger_log(ctx, id, EVT_ERROR, lo, hi, STATE_WAITING,
                               "INV2: owner_eating already true before eating");
                    sim_record_invariant_violation(ctx);
                }
                st->forks[lo].owner_eating = true;
                st->forks[hi].owner_eating = true;
                ready_to_eat = 1;
                pthread_mutex_unlock(&st->forks[hi].mtx);
                pthread_mutex_unlock(&st->forks[lo].mtx);
                break;
            }
            /*
             * If the first fork was still DIRTY and a neighbor requested it while we
             * waited for the second fork, ownership transferred cleanly; retry loop.
             */
            pthread_mutex_unlock(&st->forks[hi].mtx);
            pthread_mutex_unlock(&st->forks[lo].mtx);
        }

        if (!ready_to_eat || sim_is_stopping(ctx)) {
            /* Ensure owner_eating is not left true if we exited right after setting it */
            if (ready_to_eat) {
                pthread_mutex_lock(&st->forks[lo].mtx);
                pthread_mutex_lock(&st->forks[hi].mtx);
                st->forks[lo].owner_eating = false;
                st->forks[hi].owner_eating = false;
                pthread_cond_broadcast(&st->forks[lo].cond);
                pthread_cond_broadcast(&st->forks[hi].cond);
                pthread_mutex_unlock(&st->forks[hi].mtx);
                pthread_mutex_unlock(&st->forks[lo].mtx);
            }
            break;
        }

        /* 3. Enter EATING */
        sim_record_meal_start(ctx, id, hungry_ns);
        sim_set_state(ctx, id, STATE_EATING, left, right, -1);
        logger_log(ctx, id, EVT_EATING, -1, -1, STATE_EATING,
                   "Entered EATING with both forks");

        sim_sleep_us(ctx, ctx->cfg.eat_us);
        sim_record_meal_end(ctx, id);

        /*
         * 4. Finish EATING: mark held forks DIRTY, then serve any deferred requests
         *    by cleaning and transferring requested forks in ascending lock order (lo < hi).
         */
        int xfer_to_lo = -1;
        int xfer_to_hi = -1;

        pthread_mutex_lock(&st->forks[lo].mtx);
        pthread_mutex_lock(&st->forks[hi].mtx);

        if (st->forks[lo].owner != id || st->forks[hi].owner != id) {
            logger_log(ctx, id, EVT_ERROR, lo, hi, STATE_EATING,
                       "INV3: lost fork ownership while eating");
            sim_record_invariant_violation(ctx);
        }

        st->forks[lo].owner_eating = false;
        st->forks[lo].dirty = true;
        if (st->forks[lo].request_by != -1) {
            xfer_to_lo = st->forks[lo].request_by;
            st->forks[lo].request_by = -1;
            st->forks[lo].dirty = false;
            st->forks[lo].owner = xfer_to_lo;
            pthread_cond_broadcast(&st->forks[lo].cond);
        }

        st->forks[hi].owner_eating = false;
        st->forks[hi].dirty = true;
        if (st->forks[hi].request_by != -1) {
            xfer_to_hi = st->forks[hi].request_by;
            st->forks[hi].request_by = -1;
            st->forks[hi].dirty = false;
            st->forks[hi].owner = xfer_to_hi;
            pthread_cond_broadcast(&st->forks[hi].cond);
        }

        pthread_mutex_unlock(&st->forks[hi].mtx);
        pthread_mutex_unlock(&st->forks[lo].mtx);

        logger_log(ctx, id, EVT_DIRTY_FORK, left, -1, STATE_THINKING,
                   "Finished meal; fork became dirty");
        logger_log(ctx, id, EVT_DIRTY_FORK, right, -1, STATE_THINKING,
                   "Finished meal; fork became dirty");

        if (xfer_to_lo != -1) {
            sim_record_transfer(ctx);
            sim_record_release(ctx);
            logger_log(ctx, id, EVT_TRANSFER_FORK, lo, xfer_to_lo, STATE_THINKING,
                       "Cleaned dirty fork and yielded to deferred requester");
        }
        if (xfer_to_hi != -1) {
            sim_record_transfer(ctx);
            sim_record_release(ctx);
            logger_log(ctx, id, EVT_TRANSFER_FORK, hi, xfer_to_hi, STATE_THINKING,
                       "Cleaned dirty fork and yielded to deferred requester");
        }
    }

    sim_set_state(ctx, id, STATE_DONE, -1, -1, -1);
    logger_log(ctx, id, EVT_THREAD_EXIT, -1, -1, STATE_DONE, "Thread exiting cleanly");

    pthread_mutex_lock(&ctx->ctrl_mtx);
    ctx->active_threads--;
    pthread_cond_broadcast(&ctx->ctrl_cond);
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    return NULL;
}

void cm_wake_all(sim_context_t *ctx) {
    cm_state_t *st = (cm_state_t *)ctx->algo_state;
    if (!st) {
        return;
    }
    for (int i = 0; i < st->num_forks; i++) {
        pthread_mutex_lock(&st->forks[i].mtx);
        pthread_cond_broadcast(&st->forks[i].cond);
        pthread_mutex_unlock(&st->forks[i].mtx);
    }
}

void cm_cleanup(sim_context_t *ctx) {
    cm_state_t *st = (cm_state_t *)ctx->algo_state;
    if (!st) {
        return;
    }
    int n = st->num_forks;
    for (int f = 0; f < n; f++) {
        int u = (f - 1 + n) % n;
        int v = f;
        int owner = st->forks[f].owner;
        /* Invariant 6: Fork must remain owned by one of its two adjacent philosophers */
        if ((owner != u && owner != v) || st->forks[f].owner_eating) {
            logger_log(ctx, owner, EVT_ERROR, f, -1, STATE_DONE,
                       "Invalid fork owner or active eat lock left at cleanup");
            sim_record_invariant_violation(ctx);
        }
        pthread_cond_destroy(&st->forks[f].cond);
        pthread_mutex_destroy(&st->forks[f].mtx);
    }
    free(st);
    ctx->algo_state = NULL;
}
