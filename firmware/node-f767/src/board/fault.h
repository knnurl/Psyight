/* Faults: HardFault, and the MemManage, BusFault, UsageFault and NMI handlers that share it. The
 * handler records where the core was and what the fault status registers said, then resets at
 * once (the watchdog would take 4 s). The record lives in RAM that start-up does not clear
 * (.noinit), so it survives the reset but not a power cycle: printed at the next start, and
 * readable over the network (config command "fault") until another fault replaces it. */
#ifndef PSY_FAULT_H
#define PSY_FAULT_H

#include <stddef.h>
#include <stdint.h>

void fault_report_boot(void); /* At start-up: prints the record when a fault caused this start. */
/* The record as one line of text ("fault none" without one); returns its length. */
size_t fault_describe(char *out, size_t capacity);

#endif
