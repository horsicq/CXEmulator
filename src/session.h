#ifndef CXEMULATOR_SESSION_H
#define CXEMULATOR_SESSION_H

#include <stddef.h>
#include <stdint.h>
#include <xxemul/xxemul.h>

/* Raw programs start at address zero, with private guest RAM. */
#define CXE_MAX_CODE_SIZE (1024u * 1024u)
#define CXE_MAX_CODE_SIZE_16 (56u * 1024u)
#define CXE_MAX_RUN_STEPS UINT64_C(1000000)

typedef struct cxe_session cxe_session;

cxe_session *cxe_create(void);
void cxe_destroy(cxe_session *session);
/* Architectures: x86-16, x86-32, x86-64, arm-a32, arm-t32, arm-a64, m68k (68000).
 * Hex accepts complete byte pairs, compact or separated by ASCII whitespace.
 * Failed loads preserve the previous program and CPU state. */
int cxe_load_hex(cxe_session *session, const char *arch, const char *hex);
/* Hunk files are detected before raw loading, with working directory ".".
 * Detection returns a static format name, or NULL for other/unreadable files. */
const char *cxe_detect_image_format(const char *path);
int cxe_load_file(cxe_session *session, const char *arch, const char *path);
/* Image format names match the console: macho64/macho32, pe64/pe32,
 * elf64/elf32, com/mz, hunk/amiga. The guest receives path as argv[0]. */
int cxe_load_image(cxe_session *session, const char *format, const char *path, const char *workdir);
/* Recreate a source session into another session. Raw bytes are copied;
 * executable images are reloaded from their saved path and working directory. */
int cxe_reload(cxe_session *destination, const cxe_session *source);
void cxe_set_output(cxe_session *, xxemul_output_callback, void *context);
xxemul *cxe_engine(cxe_session *session); /* Borrowed; invalidated by successful load/reset. */
int cxe_image_loaded(const cxe_session *session);
size_t cxe_code_size(const cxe_session *session);
/* Read-only execution guard: 1 = instruction ready, 2 = halt/end of raw code,
 * 0 = invalid/incomplete instruction (see cxe_error). Does not execute. */
int cxe_prepare_instruction(cxe_session *session);
int cxe_reset(cxe_session *session);
int cxe_step(cxe_session *session);
/* Halt, end of code, and instruction limit are successful outcomes. */
int cxe_run(cxe_session *session, uint64_t limit);
int cxe_loaded(const cxe_session *session);
int cxe_halted(const cxe_session *session);
const char *cxe_error(const cxe_session *session);
void cxe_render(cxe_session *session, char *buffer, size_t capacity);

#endif
