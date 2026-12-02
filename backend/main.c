#include "philosopher.h"
#include "resource_hierarchy.h"
#include "chandy_misra.h"
#include "logger.h"
#include "statistics.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <poll.h>
#include <unistd.h>
#endif

static sim_context_t *g_signal_ctx = NULL;

static void handle_sigint(int sig) {
    (void)sig;
    if (g_signal_ctx) {
        sim_request_stop(g_signal_ctx);
        if (g_signal_ctx->cfg.algo == ALGO_CHANDY_MISRA) {
            cm_wake_all(g_signal_ctx);
        } else {
            rh_wake_all(g_signal_ctx);
        }
    }
}

static int stdin_line_ready(int timeout_ms) {
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == NULL) {
        return 0;
    }
    DWORD ftype = GetFileType(h);
    if (ftype == FILE_TYPE_PIPE) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL)) {
            return -1; /* Pipe closed / EOF */
        }
        if (avail > 0) {
            return 1;
        }
        Sleep((DWORD)timeout_ms);
        return 0;
    }
    DWORD res = WaitForSingleObject(h, (DWORD)timeout_ms);
    return (res == WAIT_OBJECT_0) ? 1 : 0;
#else
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int rc = poll(&pfd, 1, timeout_ms);
    if (rc > 0) {
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            if (!(pfd.revents & POLLIN)) {
                return -1;
            }
        }
        return 1;
    }
    return 0;
#endif
}

static int read_stdin_line_unbuffered(char *buf, size_t buf_sz) {
    size_t pos = 0;
    while (pos + 1 < buf_sz) {
        char ch = 0;
#ifdef _WIN32
        int n = _read(0, &ch, 1);
#else
        ssize_t n = read(STDIN_FILENO, &ch, 1);
#endif
        if (n <= 0) {
            if (pos == 0) return -1;
            break;
        }
        if (ch == '\n') {
            break;
        }
        buf[pos++] = ch;
    }
    buf[pos] = '\0';
    return (int)pos;
}

static void *stdin_control_thread(void *arg) {
    sim_context_t *ctx = (sim_context_t *)arg;
    char line[128];

    while (!sim_is_stopping(ctx)) {
        int ready = stdin_line_ready(40);
        if (ready < 0) {
            break;
        }
        if (ready == 0) {
            continue;
        }
        if (read_stdin_line_unbuffered(line, sizeof(line)) < 0) {
            break;
        }
        /* Strip trailing whitespace */
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
            line[--len] = '\0';
        }
        if (strcmp(line, "PAUSE") == 0) {
            sim_request_pause(ctx);
            logger_emit_control(ctx, "paused", "Simulation paused cooperatively at safe checkpoints");
            logger_emit_snapshot(ctx);
        } else if (strcmp(line, "RESUME") == 0) {
            sim_request_resume(ctx);
            logger_emit_control(ctx, "resumed", "Simulation resumed");
            logger_emit_snapshot(ctx);
        } else if (strncmp(line, "STEP", 4) == 0) {
            long long credits = 1;
            if (line[4] == ' ') {
                long long parsed = atoll(line + 5);
                if (parsed > 0 && parsed <= 100) credits = parsed;
            }
            sim_request_step(ctx, credits);
            logger_emit_control(ctx, "step", "Executed single-step credit");
        } else if (strcmp(line, "STOP") == 0 || strcmp(line, "QUIT") == 0) {
            logger_emit_control(ctx, "stopping", "Stop requested via control channel");
            sim_request_stop(ctx);
            if (ctx->cfg.algo == ALGO_CHANDY_MISRA) {
                cm_wake_all(ctx);
            } else {
                rh_wake_all(ctx);
            }
            break;
        }
    }
    return NULL;
}

static void *snapshot_thread_fn(void *arg) {
    sim_context_t *ctx = (sim_context_t *)arg;
    long long interval_us = ctx->cfg.snapshot_ms * 1000LL;
    if (interval_us < 20000LL) interval_us = 20000LL;

    while (!sim_is_stopping(ctx)) {
        logger_emit_snapshot(ctx);
        pthread_mutex_lock(&ctx->ctrl_mtx);
        int active = ctx->active_threads;
        pthread_mutex_unlock(&ctx->ctrl_mtx);
        if (active <= 0) {
            break;
        }
        sim_sleep_us(ctx, interval_us);
    }
    return NULL;
}

static void print_usage(const char *prog) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "  --algo <hierarchy|chandy_misra>   Synchronization strategy (default: hierarchy)\n"
        "  --philosophers <N>                Number of philosophers 2..120 (default: 5)\n"
        "  --mode <duration|meals>           Run mode (default: duration)\n"
        "  --duration-ms <ms>                Run duration in ms for duration mode (default: 3000)\n"
        "  --target-meals <M>                Target meals per philosopher for meals mode (default: 10)\n"
        "  --think-us <us>                   Think duration (or max random think) in us (default: 200)\n"
        "  --eat-us <us>                     Eat duration in us (default: 200)\n"
        "  --random-think <0|1>              Random think in [0, think-us] (default: 1)\n"
        "  --starvation-ms <ms>              Starvation warning threshold in ms (default: 250.0)\n"
        "  --snapshot-ms <ms>                Live stream snapshot interval in ms (default: 60)\n"
        "  --max-log-events <K>              Max CSV log rows (0 = unlimited, default: 50000)\n"
        "  --log-csv <path>                  Output CSV event log path\n"
        "  --summary-json <path>             Output JSON summary path\n"
        "  --seed <int>                      RNG seed (default: 42)\n"
        "  --stream                          Stream NDJSON snapshots & events to stdout\n"
        "  --interactive                     Listen for PAUSE/RESUME/STEP/STOP commands on stdin\n",
        prog);
}

static int parse_args(int argc, char **argv, sim_config_t *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->algo = ALGO_RESOURCE_HIERARCHY;
    cfg->num_philosophers = 5;
    cfg->mode = MODE_DURATION;
    cfg->duration_ms = 3000;
    cfg->target_meals = 10;
    cfg->think_us = 200;
    cfg->eat_us = 200;
    cfg->random_think = 1;
    cfg->starvation_threshold_ms = 250.0;
    cfg->snapshot_ms = 60;
    cfg->max_log_events = 50000;
    cfg->seed = 42;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--algo") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "hierarchy") == 0 || strcmp(v, "resource_hierarchy") == 0) {
                cfg->algo = ALGO_RESOURCE_HIERARCHY;
            } else if (strcmp(v, "chandy_misra") == 0 || strcmp(v, "chandy-misra") == 0) {
                cfg->algo = ALGO_CHANDY_MISRA;
            } else {
                fprintf(stderr, "Error: unknown --algo '%s'\n", v);
                return -1;
            }
        } else if (strcmp(argv[i], "--philosophers") == 0 && i + 1 < argc) {
            cfg->num_philosophers = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "duration") == 0) cfg->mode = MODE_DURATION;
            else if (strcmp(v, "meals") == 0) cfg->mode = MODE_MEALS;
            else {
                fprintf(stderr, "Error: unknown --mode '%s'\n", v);
                return -1;
            }
        } else if (strcmp(argv[i], "--duration-ms") == 0 && i + 1 < argc) {
            cfg->duration_ms = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--target-meals") == 0 && i + 1 < argc) {
            cfg->target_meals = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--think-us") == 0 && i + 1 < argc) {
            cfg->think_us = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--eat-us") == 0 && i + 1 < argc) {
            cfg->eat_us = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--random-think") == 0 && i + 1 < argc) {
            cfg->random_think = atoi(argv[++i]) ? 1 : 0;
        } else if (strcmp(argv[i], "--starvation-ms") == 0 && i + 1 < argc) {
            cfg->starvation_threshold_ms = atof(argv[++i]);
        } else if (strcmp(argv[i], "--snapshot-ms") == 0 && i + 1 < argc) {
            cfg->snapshot_ms = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--max-log-events") == 0 && i + 1 < argc) {
            cfg->max_log_events = atoll(argv[++i]);
        } else if (strcmp(argv[i], "--log-csv") == 0 && i + 1 < argc) {
            snprintf(cfg->log_csv_path, sizeof(cfg->log_csv_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--summary-json") == 0 && i + 1 < argc) {
            snprintf(cfg->summary_json_path, sizeof(cfg->summary_json_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            cfg->seed = (unsigned int)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--stream") == 0) {
            cfg->stream_output = 1;
        } else if (strcmp(argv[i], "--interactive") == 0) {
            cfg->interactive = 1;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            exit(0);
        } else {
            fprintf(stderr, "Error: unknown or incomplete option '%s'\n", argv[i]);
            return -1;
        }
    }

    if (cfg->num_philosophers < MIN_PHILOSOPHERS || cfg->num_philosophers > MAX_PHILOSOPHERS) {
        fprintf(stderr, "Error: --philosophers must be between %d and %d\n",
                MIN_PHILOSOPHERS, MAX_PHILOSOPHERS);
        return -1;
    }
    if (cfg->mode == MODE_DURATION && (cfg->duration_ms < 50 || cfg->duration_ms > 300000)) {
        fprintf(stderr, "Error: --duration-ms must be between 50 and 300000\n");
        return -1;
    }
    if (cfg->mode == MODE_MEALS && (cfg->target_meals < 1 || cfg->target_meals > 1000000)) {
        fprintf(stderr, "Error: --target-meals must be between 1 and 1000000\n");
        return -1;
    }
    if (cfg->think_us < 0 || cfg->eat_us < 0 || cfg->think_us > 5000000 || cfg->eat_us > 5000000) {
        fprintf(stderr, "Error: --think-us and --eat-us must be between 0 and 5000000\n");
        return -1;
    }
    if (cfg->starvation_threshold_ms <= 0.0) {
        fprintf(stderr, "Error: --starvation-ms must be positive\n");
        return -1;
    }
    return 0;
}

static void check_deadlock_watchdog(sim_context_t *ctx, long long watchdog_ns) {
    pthread_mutex_lock(&ctx->ctrl_mtx);
    run_mode_t rmode = ctx->run_mode;
    int active = ctx->active_threads;
    pthread_mutex_unlock(&ctx->ctrl_mtx);

    if (rmode != RUN_RUNNING || active <= 0) {
        return;
    }

    long long now = sim_now_ns();
    pthread_mutex_lock(&ctx->diag_mtx);
    long long since_progress = now - ctx->last_progress_ns;
    pthread_mutex_unlock(&ctx->diag_mtx);

    if (since_progress > watchdog_ns) {
        int all_waiting = 1;
        for (int i = 0; i < ctx->num_phils; i++) {
            pthread_mutex_lock(&ctx->phils[i].stat_mtx);
            phil_state_t st = ctx->phils[i].state;
            pthread_mutex_unlock(&ctx->phils[i].stat_mtx);
            if (st == STATE_THINKING || st == STATE_EATING) {
                all_waiting = 0;
                break;
            }
        }
        if (all_waiting) {
            pthread_mutex_lock(&ctx->diag_mtx);
            ctx->deadlock_detected = 1;
            pthread_mutex_unlock(&ctx->diag_mtx);
            logger_log(ctx, -1, EVT_ERROR, -1, -1, STATE_WAITING,
                       "Deadlock watchdog triggered: no progress across all waiting threads");
            sim_request_stop(ctx);
            if (ctx->cfg.algo == ALGO_CHANDY_MISRA) cm_wake_all(ctx);
            else rh_wake_all(ctx);
        }
    }
}

int main(int argc, char **argv) {
    sim_config_t cfg;
    if (parse_args(argc, argv, &cfg) != 0) {
        print_usage(argv[0]);
        return 1;
    }

    if (logger_init(cfg.log_csv_path, cfg.max_log_events, cfg.stream_output) != 0) {
        fprintf(stderr, "Error: cannot open CSV log file '%s'\n", cfg.log_csv_path);
        return 1;
    }

    philosopher_t phils[MAX_PHILOSOPHERS];
    memset(phils, 0, sizeof(phils));

    sim_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.cfg = cfg;
    ctx.phils = phils;
    ctx.num_phils = cfg.num_philosophers;
    ctx.run_mode = RUN_RUNNING;
    ctx.active_threads = cfg.num_philosophers;

    pthread_mutex_init(&ctx.ctrl_mtx, NULL);
    pthread_cond_init(&ctx.ctrl_cond, NULL);
    pthread_mutex_init(&ctx.diag_mtx, NULL);

    for (int i = 0; i < ctx.num_phils; i++) {
        phils[i].id = i;
        phils[i].ctx = &ctx;
        phils[i].state = STATE_THINKING;
        phils[i].held_fork_1 = -1;
        phils[i].held_fork_2 = -1;
        phils[i].waiting_fork = -1;
        phils[i].rng_state = cfg.seed ^ (unsigned int)(i * 2654435761u + 1u);
        pthread_mutex_init(&phils[i].stat_mtx, NULL);
    }

    int init_rc = (cfg.algo == ALGO_CHANDY_MISRA) ? cm_init(&ctx) : rh_init(&ctx);
    if (init_rc != 0) {
        fprintf(stderr, "Error: failed to initialize synchronization primitives\n");
        logger_close();
        return 1;
    }

    g_signal_ctx = &ctx;
    signal(SIGINT, handle_sigint);
    signal(SIGTERM, handle_sigint);

    ctx.start_ns = sim_now_ns();
    ctx.last_progress_ns = ctx.start_ns;
    for (int i = 0; i < ctx.num_phils; i++) {
        phils[i].last_eat_end_ns = ctx.start_ns;
    }

    pthread_t stdin_tid;
    int stdin_started = 0;
    if (cfg.interactive) {
        if (pthread_create(&stdin_tid, NULL, stdin_control_thread, &ctx) == 0) {
            stdin_started = 1;
        }
    }

    pthread_t snap_tid;
    int snap_started = 0;
    if (cfg.stream_output) {
        if (pthread_create(&snap_tid, NULL, snapshot_thread_fn, &ctx) == 0) {
            snap_started = 1;
        }
    }

    void *(*entry_fn)(void *) = (cfg.algo == ALGO_CHANDY_MISRA)
                                    ? cm_philosopher_thread
                                    : rh_philosopher_thread;

    int created_count = 0;
    for (int i = 0; i < ctx.num_phils; i++) {
        if (pthread_create(&phils[i].thread, NULL, entry_fn, &phils[i]) != 0) {
            fprintf(stderr, "Error: pthread_create failed at philosopher %d\n", i);
            sim_request_stop(&ctx);
            if (cfg.algo == ALGO_CHANDY_MISRA) cm_wake_all(&ctx);
            else rh_wake_all(&ctx);
            break;
        }
        created_count++;
    }

    /* Deadlock watchdog threshold: generous bound relative to think + eat cycle */
    long long cycle_ns = (cfg.think_us + cfg.eat_us) * 1000LL;
    long long watchdog_ns = (cycle_ns * 20LL > 8000000000LL) ? cycle_ns * 20LL : 8000000000LL;

    if (created_count == ctx.num_phils) {
        if (cfg.mode == MODE_DURATION) {
            long long target_ns = cfg.duration_ms * 1000000LL;
            while (!sim_is_stopping(&ctx)) {
                long long now = sim_now_ns();
                long long paused = 0;
                pthread_mutex_lock(&ctx.ctrl_mtx);
                paused = ctx.total_paused_ns;
                if (ctx.run_mode == RUN_PAUSED && ctx.pause_started_ns > 0) {
                    paused += (now - ctx.pause_started_ns);
                }
                pthread_mutex_unlock(&ctx.ctrl_mtx);

                if ((now - ctx.start_ns - paused) >= target_ns) {
                    break;
                }
                check_deadlock_watchdog(&ctx, watchdog_ns);
                sim_sleep_us(NULL, 10000);
            }
        } else {
            /* MODE_MEALS: wait until all threads complete target meals or STOP is requested */
            while (!sim_is_stopping(&ctx)) {
                pthread_mutex_lock(&ctx.ctrl_mtx);
                int active = ctx.active_threads;
                pthread_mutex_unlock(&ctx.ctrl_mtx);
                if (active <= 0) {
                    break;
                }
                check_deadlock_watchdog(&ctx, watchdog_ns);
                sim_sleep_us(NULL, 10000);
            }
        }
    }

    /* Cooperative shutdown: set stop flag, wake any blocked threads, join all threads */
    sim_request_stop(&ctx);
    if (cfg.algo == ALGO_CHANDY_MISRA) {
        cm_wake_all(&ctx);
    } else {
        rh_wake_all(&ctx);
    }

    for (int i = 0; i < created_count; i++) {
        pthread_join(phils[i].thread, NULL);
    }

    ctx.end_ns = sim_now_ns();

    if (snap_started) {
        pthread_join(snap_tid, NULL);
    }
    if (stdin_started) {
        pthread_join(stdin_tid, NULL);
    }

    /* Emit final snapshot with remaining events before summary */
    if (cfg.stream_output) {
        logger_emit_snapshot(&ctx);
    }

    if (cfg.algo == ALGO_CHANDY_MISRA) {
        cm_cleanup(&ctx);
    } else {
        rh_cleanup(&ctx);
    }

    sim_summary_t summary;
    statistics_compute(&ctx, &summary);
    statistics_write_json_file(&ctx, &summary, cfg.summary_json_path);

    char json_out[65536];
    statistics_format_json(&ctx, &summary, json_out, sizeof(json_out));
    printf("%s\n", json_out);
    fflush(stdout);

    for (int i = 0; i < ctx.num_phils; i++) {
        pthread_mutex_destroy(&phils[i].stat_mtx);
    }
    pthread_mutex_destroy(&ctx.diag_mtx);
    pthread_cond_destroy(&ctx.ctrl_cond);
    pthread_mutex_destroy(&ctx.ctrl_mtx);

    logger_close();
    return 0;
}
