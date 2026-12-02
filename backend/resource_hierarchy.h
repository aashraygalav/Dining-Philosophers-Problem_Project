#ifndef RESOURCE_HIERARCHY_H
#define RESOURCE_HIERARCHY_H

#include "philosopher.h"

/* Initialize POSIX semaphores and strategy state for Dijkstra's Resource Hierarchy */
int  rh_init(sim_context_t *ctx);

/* Thread entry point for a philosopher running Resource Hierarchy */
void *rh_philosopher_thread(void *arg);

/* Wake any threads blocked in sem_wait during cooperative shutdown */
void rh_wake_all(sim_context_t *ctx);

/* Verify post-run invariants (all forks released) and destroy semaphores */
void rh_cleanup(sim_context_t *ctx);

#endif /* RESOURCE_HIERARCHY_H */
