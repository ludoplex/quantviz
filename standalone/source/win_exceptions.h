/* Lets Windows DLLs raise and catch their own exceptions inside an APE. */
#pragma once
#include <stdio.h>

/* Call first in main(). Does nothing on other systems. */
void win_exceptions_init(void);

/* Raises an exception that Windows catches itself. Returns 0 if Cosmopolitan did not turn it into a
 * signal. Does nothing on other systems. */
int win_exceptions_selftest(FILE *out);
