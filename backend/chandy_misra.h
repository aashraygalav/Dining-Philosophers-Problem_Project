#ifndef CHANDY_MISRA_H
#define CHANDY_MISRA_H

#include "philosopher.h"

/* Initialize forks (dirty, acyclic precedence) and mutex/condvar state */
int  cm_init(sim_context_t *ctx);

/* Thread entry point for a philosopher running Chandy-Misra */
void *cm_philosopher_thread(void *arg);

/* Broadcast condition variables to wake waiting threads on cooperative shutdown */
void cm_wake_all(sim_context_t *ctx);

/* Verify post-run invariants and destroy mutexes / condition variables */
void cm_cleanup(sim_context_t *ctx);

#endif /* CHANDY_MISRA_H */
