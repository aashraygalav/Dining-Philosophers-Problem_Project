#ifndef LOGGER_H
#define LOGGER_H

#include "philosopher.h"

#define RECENT_EVENT_RING 256

typedef enum {
    EVT_THREAD_START = 0,
    EVT_THREAD_EXIT,
    EVT_THINKING,
    EVT_HUNGRY,
    EVT_WAITING,
    EVT_ACQUIRE_FORK,
    EVT_EATING,
    EVT_RELEASE_FORK,
    EVT_REQUEST_FORK,
    EVT_CLEAN_FORK,
    EVT_TRANSFER_FORK,
    EVT_DIRTY_FORK,
    EVT_CONTROL,
    EVT_ERROR
} event_type_t;

typedef struct {
    long long    seq;
    double       elapsed_ms;
    char         wall_time[24];
    int          phil_id;
    event_type_t type;
    int          fork_id;
    int          peer_id;
    phil_state_t state;
    char         detail[160];
} log_event_t;

int  logger_init(const char *csv_path, long long max_events, int stream_stdout);
void logger_close(void);

void logger_log(sim_context_t *ctx, int phil_id, event_type_t type,
                int fork_id, int peer_id, phil_state_t state,
                const char *detail);

void logger_emit_snapshot(sim_context_t *ctx);
void logger_emit_control(sim_context_t *ctx, const char *action, const char *msg);
long long logger_total_events(void);
int logger_is_csv_truncated(void);
const char *event_type_name(event_type_t type);

#endif /* LOGGER_H */
