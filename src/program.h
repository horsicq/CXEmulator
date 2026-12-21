#ifndef CXEMULATOR_PROGRAM_H
#define CXEMULATOR_PROGRAM_H

#include <stdint.h>

int cxe_program_format_valid(const char *format);
/* Guest output goes to stdout/stderr; emulator diagnostics go to stderr.
 * Returns the reported guest exit code, 124 on instruction limit, or 1 on error. */
int cxe_run_program(const char *format, const char *path, const char *workdir, uint64_t instruction_limit, int trace, int guest_argc, const char *const *guest_argv);

#endif
