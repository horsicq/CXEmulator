/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#include "program.h"

#include <xxemul/xxemul.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

struct output_state {
    int failed;
};

static xxemul_image_format image_format(const char *name)
{
    static const struct {
        const char *name;
        xxemul_image_format format;
    } formats[] = {{"elf64", XXEMUL_IMAGE_ELF64},     {"elf32", XXEMUL_IMAGE_ELF32},     {"pe64", XXEMUL_IMAGE_PE64}, {"pe32", XXEMUL_IMAGE_PE32},
                   {"macho64", XXEMUL_IMAGE_MACHO64}, {"macho32", XXEMUL_IMAGE_MACHO32}, {"com", XXEMUL_IMAGE_COM},   {"mz", XXEMUL_IMAGE_MZ},
                   {"hunk", XXEMUL_IMAGE_AMIGA_HUNK}, {"amiga", XXEMUL_IMAGE_AMIGA_HUNK}};
    size_t i;
    if (name == NULL) return 0;
    for (i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
        if (strcmp(name, formats[i].name) == 0) return formats[i].format;
    }
    return 0;
}

int cxe_program_format_valid(const char *format)
{
    return image_format(format) != 0;
}

static void explain_macho_runtime(xxemul_image_format format)
{
    if (format == XXEMUL_IMAGE_MACHO32 || format == XXEMUL_IMAGE_MACHO64) {
        fputs(
            "Darwin execution requires a thin arm64 Mach-O64 image with supported "
            "libc++/libSystem imports. Mach-O32 and other CPU architectures "
            "are not supported by this process backend.\n",
            stderr);
    }
}

static void guest_output(void *context, int stream, const void *bytes, size_t size)
{
    struct output_state *output = (struct output_state *)context;
    FILE *destination = stream == 2 ? stderr : stdout;
    if (size != 0 && fwrite(bytes, 1, size, destination) != size) output->failed = 1;
    if (fflush(destination) != 0) output->failed = 1;
}

static xxemul_status run_with_trace(xxemul *emulator, uint64_t limit, uint64_t *executed, struct output_state *output)
{
    while (*executed < limit) {
        uint64_t address = 0;
        char instruction[256] = {0};
        const char *symbol;
        xxemul_step_info info = {0};
        xxemul_status status;
        xxemul_get_current_address(emulator, &address);
        xxemul_format_current(emulator, instruction, sizeof(instruction));
        symbol = xxemul_symbol_name(emulator, address);
        fprintf(stderr, "trace #%-6" PRIu64 " 0x%016" PRIx64 ": %s%s%s\n", *executed + 1, address, instruction[0] ? instruction : "<no instruction>",
                symbol != NULL ? "  " : "", symbol != NULL ? symbol : "");
        status = xxemul_step(emulator, &info);
        if (status == XXEMUL_STATUS_OK || (status == XXEMUL_STATUS_HALTED && info.size != 0)) ++*executed;
        if (output->failed) return XXEMUL_STATUS_IO_ERROR;
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_LIMIT_REACHED;
}

int cxe_run_program(const char *format_name, const char *path, const char *workdir, uint64_t instruction_limit, int trace, int guest_argc, const char *const *guest_argv)
{
    xxemul_image_format format = image_format(format_name);
    xxemul_status status;
    xxemul *emulator;
    const char *fallback_argv[1];
    struct output_state output = {0};
    uint64_t executed = 0, address = 0;
    unsigned transitions = 0;
    int result;
    if (format == 0 || path == NULL || path[0] == '\0' || instruction_limit == 0) {
        fputs("Invalid executable run options.\n", stderr);
        return 1;
    }
    if (!workdir || !*workdir) workdir = (format == XXEMUL_IMAGE_COM || format == XXEMUL_IMAGE_MZ) ? NULL : ".";
    emulator = xxemul_create_image_file(format, path, &status);
    if (emulator == NULL) {
        fprintf(stderr, "Cannot load %s executable '%s': %s\n", format_name, path, xxemul_status_string(status));
        explain_macho_runtime(format);
        return 1;
    }
    status = xxemul_set_output_callback(emulator, guest_output, &output);
    fallback_argv[0] = path;
    if (guest_argc == 0) {
        guest_argc = 1;
        guest_argv = fallback_argv;
    }
    if (status == XXEMUL_STATUS_OK) {
        status = xxemul_start_process(emulator, format, path, workdir, guest_argc, guest_argv);
    }
    if (status != XXEMUL_STATUS_OK) {
        const char *error = xxemul_process_error(emulator);
        fprintf(stderr, "Cannot start guest process: %s\n", xxemul_status_string(status));
        if (error != NULL && error[0] != '\0') fprintf(stderr, "Guest process: %s\n", error);
        explain_macho_runtime(format);
        xxemul_destroy(emulator);
        return 1;
    }
    for (;;) {
        if (executed == instruction_limit) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            break;
        }
        if (trace) {
            status = run_with_trace(emulator, instruction_limit, &executed, &output);
        } else {
            uint64_t count = 0;
            status = xxemul_run(emulator, instruction_limit - executed, &count);
            executed += count;
        }
        if (output.failed) {
            status = XXEMUL_STATUS_IO_ERROR;
            break;
        }
        if (status == XXEMUL_STATUS_HALTED && (format == XXEMUL_IMAGE_ELF32 || format == XXEMUL_IMAGE_ELF64)) {
            xxemul_status next_status;
            xxemul *next = xxemul_create_exec_successor(emulator, &next_status);
            if (next != NULL) {
                if (transitions == 8u) {
                    xxemul_destroy(next);
                    fputs("Guest exceeded the limit of 8 exec transitions.\n", stderr);
                    status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
                    break;
                }
                xxemul_destroy(emulator);
                emulator = next;
                ++transitions;
                if (trace) fprintf(stderr, "trace: guest exec transition %u\n", transitions);
                continue;
            }
            if (next_status != XXEMUL_STATUS_INVALID_ARGUMENT) status = next_status;
        }
        break;
    }
    xxemul_get_current_address(emulator, &address);
    fprintf(stderr, "stop: %s after %" PRIu64 " instructions at 0x%016" PRIx64 "\n", xxemul_status_string(status), executed, address);
    if (status == XXEMUL_STATUS_HALTED) {
        result = xxemul_process_exit_code(emulator);
        /* The public API exposes the recorded code, but has no separate
         * OS-exit predicate: plain HLT also yields HALTED. */
        fprintf(stderr, "guest exit code reported by xxemul: %d\n", result);
    } else {
        result = status == XXEMUL_STATUS_LIMIT_REACHED ? 124 : 1;
        if (output.failed) fputs("Cannot write guest output to the host stream.\n", stderr);
        if (status != XXEMUL_STATUS_LIMIT_REACHED) {
            char instruction[256] = {0};
            const char *error = xxemul_process_error(emulator);
            const char *symbol = xxemul_symbol_name(emulator, address);
            if (error != NULL && error[0] != '\0') fprintf(stderr, "Guest process: %s\n", error);
            xxemul_format_current(emulator, instruction, sizeof(instruction));
            if (instruction[0] || symbol != NULL) {
                fprintf(stderr, "Stopped at: %s%s%s\n", instruction[0] ? instruction : "<no instruction>", symbol != NULL ? "  " : "", symbol != NULL ? symbol : "");
            }
        }
    }
    xxemul_destroy(emulator);
    return result;
}
