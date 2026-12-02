#ifndef STATISTICS_H
#define STATISTICS_H

#include "philosopher.h"

typedef struct {
    long long total_meals;
    long long min_meals;
    long long max_meals;
    double    mean_wait_ms;
    double    max_wait_ms;
    double    max_eat_gap_ms;
    double    jains_fairness_index;
    double    max_min_ratio;
    int       ratio_valid;
    double    elapsed_sec;
    double    throughput_meals_per_sec;
    int       all_philosophers_ate;
    int       deadlock_detected;
    int       threshold_exceeded;
    long long invariant_violations;
    long long transfers_count;
    long long acquisitions_count;
    long long releases_count;
    char      verification_status[32]; /* "PASS", "WARNING", "NOT VERIFIED" */
    char      verification_reason[256];
} sim_summary_t;

void statistics_compute(sim_context_t *ctx, sim_summary_t *out);
void statistics_format_json(sim_context_t *ctx, const sim_summary_t *sum,
                            char *buf, size_t buf_sz);
int  statistics_write_json_file(sim_context_t *ctx, const sim_summary_t *sum,
                                const char *path);

#endif /* STATISTICS_H */
