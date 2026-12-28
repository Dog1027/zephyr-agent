#ifndef SELFTEST_H
#define SELFTEST_H

#include "crash.h"

/* Runs or, after one of the deliberate crashes, continues the runtime test */
void selftest_run(const struct crash_info *crash);

#endif
