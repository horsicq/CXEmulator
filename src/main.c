/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#include "session.h"
#include "program.h"

#include <xxdebugscript/xxdebugscript_xxemul.h>

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#ifndef CXEMULATOR_VERSION
#define CXEMULATOR_VERSION "0.1.0"
#endif

static void print_usage(FILE *stream, const char *program)
{
    fprintf(stream,
            "CXEmulator %s - console emulator\n"
            "Usage: %s [--arch ARCH] [--steps N] (--hex BYTES | FILE)\n"
            "       %s --format FORMAT [--workdir DIR] [--steps N] [--trace] FILE [GUEST_ARGS...]\n"
            "       %s --script PATH [--script-options OPTIONS] [--format FORMAT] [--workdir DIR] FILE [GUEST_ARGS...]\n"
            "       %s --help | --version\n\n"
            "  --arch ARCH   x86-16, x86-32 (default), x86-64, arm-a32, arm-t32, arm-a64, m68k (68000)\n"
            "  --hex BYTES   Hex byte pairs, compact or separated by whitespace\n"
            "  --format FMT  elf64, elf32, pe64, pe32, macho64, macho32, com, mz, hunk (amiga)\n"
            "  --workdir DIR Guest working directory in image mode. Defaults to the current directory.\n"
            "                DOS without --script defaults to the program directory.\n"
            "  --trace       Write each emulated instruction to stderr (image mode only)\n"
            "  --steps N     Positive instruction limit; default 1000 raw / 1000000 image\n"
            "  --script PATH Run an xxdebugscript .ds file against a DOS, PE, ELF, or supported Mach-O image\n"
            "  --script-options OPTIONS  Script option assignments, for example 'OUTFILE=unpacked.exe'\n"
            "  Hunk files are detected by their 000003F3 header without --format.\n"
            "  FILE          Input file; use -- before a path beginning with '-'\n\n"
            "In image mode all arguments after FILE are passed to the guest program.\n"
            "Raw programs start at zero and stop on halt, end of code, or the limit.\n"
            "Raw input limit: 1 MiB (56 KiB for x86-16); maximum %" PRIu64
            " steps.\n"
            "Image mode loads executable segments using the selected process backend.\n"
            "Darwin runtime: arm64/arm64e Mach-O64, including universal binaries.\n"
            "Guest file access is confined to --workdir; macho32 execution is unavailable.\n"
            "Darwin interprets main/application code and models supported libc++/libSystem\n"
            "imports; dyld and the full macOS runtime are not emulated.\n"
            "Guest output uses stdout/stderr; emulator summaries and traces use stderr.\n"
            "Image mode returns the guest exit code, 124 at the limit, or 1 on error.\n"
            "Examples:\n"
            "  %s --arch x86-32 --hex 'b8 2a 00 00 00 83 c0 01 f4'\n"
            "  %s --format elf64 --trace hello.elf\n"
            "  %s --format macho64 --trace hello-macos-arm64\n"
            "  %s --format hunk hello.hunk\n"
            "  %s --arch m68k --hex '70 2a 52 80 4e 72 27 00'\n",
            CXEMULATOR_VERSION, program, program, program, program, CXE_MAX_RUN_STEPS, program, program, program, program, program);
}

static int parse_limit(const char *text, uint64_t *limit)
{
    uint64_t value = 0;
    const unsigned char *cursor = (const unsigned char *)text;
    if (*cursor == '\0') return 0;
    for (; *cursor != '\0'; ++cursor) {
        unsigned digit;
        if (*cursor < '0' || *cursor > '9') return 0;
        digit = (unsigned)(*cursor - '0');
        if (value > (UINT64_MAX - digit) / 10u) return 0;
        value = value * 10u + digit;
    }
    if (value == 0) return 0;
    *limit = value;
    return 1;
}

static int valid_arch(const char *name)
{
    return strcmp(name, "x86-16") == 0 || strcmp(name, "x86-32") == 0 || strcmp(name, "x86-64") == 0 || strcmp(name, "arm-a32") == 0 || strcmp(name, "arm-t32") == 0 ||
           strcmp(name, "arm-a64") == 0 || strcmp(name, "m68k") == 0 || strcmp(name, "68000") == 0;
}

static xxdebugscript_format debugger_format(const char *format)
{
    if (format == NULL) return XXDEBUGSCRIPT_FORMAT_AUTO;
    if (strcmp(format, "com") == 0) return XXDEBUGSCRIPT_FORMAT_COM;
    if (strcmp(format, "mz") == 0) return XXDEBUGSCRIPT_FORMAT_MZ;
    if (strcmp(format, "pe32") == 0) return XXDEBUGSCRIPT_FORMAT_PE32;
    if (strcmp(format, "pe64") == 0) return XXDEBUGSCRIPT_FORMAT_PE64;
    if (strcmp(format, "elf32") == 0) return XXDEBUGSCRIPT_FORMAT_ELF32;
    if (strcmp(format, "elf64") == 0) return XXDEBUGSCRIPT_FORMAT_ELF64;
    if (strcmp(format, "macho32") == 0) return XXDEBUGSCRIPT_FORMAT_MACHO32;
    if (strcmp(format, "macho64") == 0) return XXDEBUGSCRIPT_FORMAT_MACHO64;
    return XXDEBUGSCRIPT_FORMAT_AUTO;
}

static int run_debugger_script(const char *script_path, const char *options, xxdebugscript_format format,
                               const char *path, const char *workdir, int guest_argc, const char *const *guest_argv)
{
    xxdebug_script *script = xxdebug_script_new_emul(NULL, path);
    if (script == NULL) {
        fputs("Cannot create debugger script session.\n", stderr);
        return 1;
    }
    const char *error = NULL;
    int result = 1;
    xxdebug_script_set_launch(script, format, 0, guest_argc, guest_argv, workdir);
    if (options != NULL && !xxdebug_script_set_options(script, options, &error)) {
        fprintf(stderr, "Script options: %s\n", error ? error : "invalid value");
    } else if (!xxdebug_script_run_file(script, script_path, &error)) {
        fprintf(stderr, "Script error: %s\n", error ? error : "unknown error");
    } else {
        fprintf(stderr, "Script completed with guest exit code %d.\n", xxdebug_script_exit_code(script));
        result = 0;
    }
    xxdebug_script_free(script);
    return result;
}

int main(int argc, char **argv)
{
    const char *program = argc > 0 ? argv[0] : "CXEmulator";
    const char *arch = "x86-32", *hex = NULL, *path = NULL;
    const char *format = NULL, *workdir = NULL;
    const char *script = NULL, *script_options = NULL;
    uint64_t limit = 1000;
    int index, positional = 0, arch_set = 0, limit_set = 0, trace = 0, detected = 0, ok;
    int guest_argc = 0;
    const char *const *guest_argv = NULL;
    cxe_session *session;
    char report[8192];

    for (index = 1; index < argc; ++index) {
        const char *arg = argv[index];
        if (!positional && (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0)) {
            print_usage(stdout, program);
            return 0;
        }
        if (!positional && strcmp(arg, "--version") == 0) {
            puts(CXEMULATOR_VERSION);
            return 0;
        }
        if (!positional && strcmp(arg, "--") == 0) {
            positional = 1;
            continue;
        }
        if (!positional && strcmp(arg, "--trace") == 0) {
            if (trace) {
                fputs("--trace must appear once.\n", stderr);
                return 2;
            }
            trace = 1;
            continue;
        }
        if (!positional &&
            (strcmp(arg, "--arch") == 0 || strcmp(arg, "--hex") == 0 || strcmp(arg, "--steps") == 0 || strcmp(arg, "--format") == 0 || strcmp(arg, "--workdir") == 0 ||
             strcmp(arg, "--script") == 0 || strcmp(arg, "--script-options") == 0)) {
            if (++index == argc) {
                fprintf(stderr, "%s requires a value.\n", arg);
                return 2;
            }
            if (strcmp(arg, "--arch") == 0) {
                if (arch_set || !valid_arch(argv[index])) {
                    fprintf(stderr, "Invalid or repeated --arch: %s\n", argv[index]);
                    return 2;
                }
                arch = argv[index];
                arch_set = 1;
            } else if (strcmp(arg, "--hex") == 0) {
                if (hex != NULL || path != NULL) {
                    fputs("Provide exactly one --hex value or raw binary file.\n", stderr);
                    return 2;
                }
                hex = argv[index];
            } else if (strcmp(arg, "--format") == 0) {
                if (format != NULL || !cxe_program_format_valid(argv[index])) {
                    fprintf(stderr, "Invalid or repeated --format: %s\n", argv[index]);
                    fputs("Formats: elf64, elf32, pe64, pe32, macho64, macho32, com, mz, hunk (amiga).\n", stderr);
                    return 2;
                }
                format = argv[index];
            } else if (strcmp(arg, "--workdir") == 0) {
                if (workdir != NULL) {
                    fputs("--workdir accepts one directory.\n", stderr);
                    return 2;
                }
                workdir = argv[index];
            } else if (strcmp(arg, "--script") == 0) {
                if (script != NULL || argv[index][0] == '\0') {
                    fputs("--script requires one nonempty path.\n", stderr);
                    return 2;
                }
                script = argv[index];
            } else if (strcmp(arg, "--script-options") == 0) {
                if (script_options != NULL) {
                    fputs("--script-options must appear once.\n", stderr);
                    return 2;
                }
                script_options = argv[index];
            } else {
                if (limit_set || !parse_limit(argv[index], &limit)) {
                    fprintf(stderr, "--steps must appear once with an integer between 1 and %" PRIu64 ".\n", UINT64_MAX);
                    return 2;
                }
                limit_set = 1;
            }
        } else if (!positional && arg[0] == '-') {
            fprintf(stderr, "Unknown option: %s. Use --help for usage.\n", arg);
            return 2;
        } else {
            if (path != NULL || hex != NULL) {
                fputs("Provide exactly one --hex value or raw binary file.\n", stderr);
                return 2;
            }
            path = arg;
            if (format == NULL && script == NULL) {
                format = cxe_detect_image_format(path);
                detected = format != NULL;
            }
            if (format != NULL || script != NULL) {
                guest_argc = argc - index;
                guest_argv = (const char *const *)(argv + index);
                break;
            }
        }
    }
    if (script != NULL) {
        xxdebugscript_format script_format = debugger_format(format);
        if (path == NULL || path[0] == '\0' || arch_set || hex != NULL || limit_set || trace) {
            fputs("--script requires FILE and conflicts with --arch, --hex, --steps, and --trace.\n", stderr);
            return 2;
        }
        if (format != NULL && script_format == XXDEBUGSCRIPT_FORMAT_AUTO) {
            fprintf(stderr, "The debugger script adapter does not support format '%s'.\n", format);
            return 2;
        }
        return run_debugger_script(script, script_options, script_format, path, workdir, guest_argc, guest_argv);
    }
    if (script_options != NULL) {
        fputs("--script-options requires --script.\n", stderr);
        return 2;
    }
    if (format != NULL) {
        if ((arch_set && !detected) || hex != NULL || path == NULL || path[0] == '\0') {
            fputs("--format requires FILE and cannot be combined with --arch or --hex.\n", stderr);
            return 2;
        }
        return cxe_run_program(format, path, workdir, limit_set ? limit : UINT64_C(1000000), trace, guest_argc, guest_argv);
    }
    if (workdir != NULL || trace) {
        fputs("--workdir and --trace require an executable image.\n", stderr);
        return 2;
    }
    if (limit > CXE_MAX_RUN_STEPS) {
        fprintf(stderr, "Raw mode supports at most %" PRIu64 " instructions per run.\n", CXE_MAX_RUN_STEPS);
        return 2;
    }
    if (hex == NULL && path == NULL) {
        print_usage(argc == 1 ? stdout : stderr, program);
        return argc == 1 ? 0 : 2;
    }
    session = cxe_create();
    if (session == NULL) {
        fputs("Cannot create session: out of memory.\n", stderr);
        return 1;
    }
    ok = hex != NULL ? cxe_load_hex(session, arch, hex) : cxe_load_file(session, arch, path);
    if (!ok) {
        fprintf(stderr, "%s\n", cxe_error(session));
        cxe_destroy(session);
        return 1;
    }
    ok = cxe_run(session, limit);
    cxe_render(session, report, sizeof(report));
    fputs(report, stdout);
    if (!ok) fprintf(stderr, "%s\n", cxe_error(session));
    cxe_destroy(session);
    return ok ? 0 : 1;
}
