#include <common/defines.h>

/* Upstream final interface (used by driver/clock.c). */
void enable_timer();
void disable_timer();

/* Existing Lab3 interface (used by main.c / local timer.c). */
void timer_init(u64 interval_ms);
void timer_init_percpu(void);
extern u64 ticks;
