#ifndef PHILOSOPHER_H
#define PHILOSOPHER_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#define MAX_PHILOSOPHERS 120
#define MIN_PHILOSOPHERS 2

typedef enum {
    ALGO_RESOURCE_HIERARCHY = 0,
    ALGO_CHANDY_MISRA       = 1
} algo_t;

typedef enum {
    MODE_DURATION = 0,
    MODE_MEALS    = 1
} sim_mode_t;

typedef enum {
    STATE_THINKING = 0,
    STATE_HUNGRY   = 1,
    STATE_WAITING  = 2,
    STATE_EATING   = 3,
    STATE_DONE     = 4
} phil_state_t;

typedef enum {
    RUN_RUNNING  = 0,
    RUN_PAUSED   = 1,
    RUN_STOPPING = 2
} run_mode_t;

typedef struct {
    algo_t      algo;
    int         num_philosophers;
    sim_mode_t  mode;
    long long   duration_ms;
    long long   target_meals;
    long long   think_us;
    long long   eat_us;
    int         random_think;
    double      starvation_threshold_ms;
    long long   snapshot_ms;
    int         stream_output;
    int         interactive;
    long long   max_log_events;
    unsigned int seed;
    char        log_csv_path[512];
    char        summary_json_path[512];
} sim_config_t;

typedef struct {
    int                  id;
    struct sim_context  *ctx;
    pthread_t            thread;
    pthread_mutex_t      stat_mtx;

    phil_state_t    state;
    long long       meals;
    long long       total_wait_ns;
    long long       max_wait_ns;
    long long       last_wait_ns;
    long long       last_eat_end_ns;
    long long       max_eat_gap_ns;
    long long       hungry_since_ns;

    int             held_fork_1;
    int             held_fork_2;
    int             waiting_fork;
    unsigned int    rng_state;
} philosopher_t;

typedef struct {
    int  owner;         /* Philosopher ID owning fork, or -1 if free (RH mode) */
    int  dirty;         /* 1 = dirty, 0 = clean (meaningful in Chandy-Misra) */
    int  request_by;    /* Philosopher ID requesting fork, or -1 */
    int  owner_eating;  /* 1 if owner is currently eating */
} fork_snapshot_t;

typedef struct sim_context {
    sim_config_t     cfg;
    philosopher_t   *phils;
    int              num_phils;

    long long        start_ns;
    long long        end_ns;

    /* Cooperative pause / step / stop control */
    pthread_mutex_t  ctrl_mtx;
    pthread_cond_t   ctrl_cond;
    run_mode_t       run_mode;
    long long        step_credits;
    long long        total_paused_ns;
    long long        pause_started_ns;
    int              active_threads;

    /* Deadlock & safety invariants */
    pthread_mutex_t  diag_mtx;
    long long        last_progress_ns;
    int              deadlock_detected;
    long long        invariant_violations;
    long long        transfers_count;
    long long        acquisitions_count;
    long long        releases_count;

    /* Strategy-specific opaque state pointer */
    void            *algo_state;

    /* Snapshot query function provided by active strategy */
    void (*snapshot_forks_fn)(struct sim_context *ctx, fork_snapshot_t *out);
} sim_context_t;

/* Monotonic clock in nanoseconds */
long long sim_now_ns(void);

/* Wall-clock formatted timestamp HH:MM:SS.mmm */
void sim_wall_time_str(char *buf, size_t buf_sz);

/* Sleep for target microseconds while remaining interruptible on STOP */
void sim_sleep_us(sim_context_t *ctx, long long us);

/* Thread-safe pseudo-random microseconds in [0, max_us] */
long long sim_rand_us(philosopher_t *p, long long max_us);

/* Cooperative checkpoint called ONLY when philosopher holds NO active eat locks */
int sim_checkpoint(sim_context_t *ctx);

/* Control transitions */
void sim_request_pause(sim_context_t *ctx);
void sim_request_resume(sim_context_t *ctx);
void sim_request_step(sim_context_t *ctx, long long credits);
void sim_request_stop(sim_context_t *ctx);
int  sim_is_stopping(sim_context_t *ctx);

/* Philosopher state updates (thread-safe per-philosopher mutex) */
void sim_set_state(sim_context_t *ctx, int phil_id, phil_state_t st,
                   int f1, int f2, int waiting_f);
void sim_record_meal_start(sim_context_t *ctx, int phil_id, long long hungry_ns);
void sim_record_meal_end(sim_context_t *ctx, int phil_id);
void sim_record_invariant_violation(sim_context_t *ctx);
void sim_record_acquisition(sim_context_t *ctx);
void sim_record_release(sim_context_t *ctx);
void sim_record_transfer(sim_context_t *ctx);

const char *phil_state_name(phil_state_t st);
const char *algo_name(algo_t algo);

#endif /* PHILOSOPHER_H */
