/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#include "session.h"

#include <cdisasm/cdisasm.h>
#include <xxemul/xxemul.h>
#include <xxfclib/io/xx_io.h>

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cxe_architecture {
    const char *name;
    xxemul_arch arch;
    xxemul_mode mode;
};

static const struct cxe_architecture architectures[] = {{"x86-16", XXEMUL_ARCH_X86, XXEMUL_MODE_X86_16},   {"x86-32", XXEMUL_ARCH_X86, XXEMUL_MODE_X86_32},
                                                        {"x86-64", XXEMUL_ARCH_X86, XXEMUL_MODE_X86_64},   {"arm-a32", XXEMUL_ARCH_ARM, XXEMUL_MODE_ARM_A32},
                                                        {"arm-t32", XXEMUL_ARCH_ARM, XXEMUL_MODE_ARM_T32}, {"arm-a64", XXEMUL_ARCH_ARM, XXEMUL_MODE_ARM_A64},
                                                        {"m68k", XXEMUL_ARCH_M68K, XXEMUL_MODE_M68K_68000}};

struct cxe_session {
    xxemul *emulator;
    const struct cxe_architecture *architecture;
    unsigned char *original;
    size_t size;
    uint64_t executed;
    xxemul_status status;
    int end_of_code;
    char error[256];
    char *image_path, *image_workdir;
    const char *image_format;
    xxemul_output_callback output;
    void *output_context;
};

static int fail(cxe_session *session, const char *format, ...)
{
    if (session != NULL) {
        va_list args;
        va_start(args, format);
        vsnprintf(session->error, sizeof(session->error), format, args);
        va_end(args);
    }
    return 0;
}

static const struct cxe_architecture *find_arch(const char *name)
{
    size_t i;
    if (name == NULL) return NULL;
    if (!strcmp(name, "68000")) name = "m68k";
    for (i = 0; i < sizeof(architectures) / sizeof(architectures[0]); ++i) {
        if (strcmp(name, architectures[i].name) == 0) return &architectures[i];
    }
    return NULL;
}

static size_t max_code(const struct cxe_architecture *arch)
{
    return arch->mode == XXEMUL_MODE_X86_16 ? CXE_MAX_CODE_SIZE_16 : CXE_MAX_CODE_SIZE;
}

static xxemul *make_emulator(const struct cxe_architecture *arch, const unsigned char *bytes, size_t size, xxemul_status *status)
{
    xxemul_config config = {0};
    xxemul *emulator;
    config.arch = arch->arch;
    config.mode = arch->mode;
    config.code = bytes;
    config.code_size = size;
    /* Leave room for the stack; 16-bit SP must fit in 16 bits. */
    config.region_size = arch->mode == XXEMUL_MODE_X86_16 ? 65520u : 2u * CXE_MAX_CODE_SIZE;
    emulator = xxemul_create(&config, status);
    if (emulator && arch->arch == XXEMUL_ARCH_M68K) {
        xxemul_m68k_state state;
        /* Raw MC68000 programs start in reset-like supervisor mode so STOP
         * is usable without an OS. Image startup supplies its own state. */
        *status = xxemul_get_m68k_state(emulator, &state);
        if (*status == XXEMUL_STATUS_OK) {
            state.sr = XXEMUL_M68K_SR_S | XXEMUL_M68K_SR_IPL_MASK;
            *status = xxemul_set_m68k_state(emulator, &state);
        }
        if (*status != XXEMUL_STATUS_OK) {
            xxemul_destroy(emulator);
            return NULL;
        }
    }
    return emulator;
}

/* On success the session takes ownership of bytes. */
static int replace_program(cxe_session *session, const struct cxe_architecture *arch, unsigned char *bytes, size_t size)
{
    xxemul_status status;
    xxemul *next = make_emulator(arch, bytes, size, &status);
    if (next == NULL) return fail(session, "Cannot load program: %s", xxemul_status_string(status));
    xxemul_set_output_callback(next, session->output, session->output_context);
    xxemul_destroy(session->emulator);
    free(session->original);
    free(session->image_path);
    free(session->image_workdir);
    session->image_path = session->image_workdir = NULL;
    session->image_format = NULL;
    session->emulator = next;
    session->architecture = arch;
    session->original = bytes;
    session->size = size;
    session->executed = 0;
    session->status = XXEMUL_STATUS_OK;
    session->end_of_code = 0;
    session->error[0] = '\0';
    return 1;
}

cxe_session *cxe_create(void)
{
    return (cxe_session *)calloc(1, sizeof(cxe_session));
}

void cxe_destroy(cxe_session *session)
{
    if (session == NULL) return;
    xxemul_destroy(session->emulator);
    free(session->original);
    free(session->image_path);
    free(session->image_workdir);
    free(session);
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_space(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

int cxe_load_hex(cxe_session *session, const char *arch_name, const char *hex)
{
    const struct cxe_architecture *arch = find_arch(arch_name);
    const unsigned char *cursor = (const unsigned char *)hex;
    size_t size = 0, i = 0;
    unsigned char *bytes;
    if (session == NULL) return 0;
    if (arch == NULL) return fail(session, "Unknown architecture: %s", arch_name != NULL ? arch_name : "(null)");
    if (hex == NULL) return fail(session, "Hex input is required");
    while (*cursor != '\0') {
        if (hex_space(*cursor)) {
            ++cursor;
            continue;
        }
        if (hex_digit(cursor[0]) < 0 || cursor[1] == '\0' || hex_digit(cursor[1]) < 0) {
            return fail(session, "Expected a complete hex byte at character %zu", (size_t)(cursor - (const unsigned char *)hex) + 1u);
        }
        if (++size > max_code(arch)) return fail(session, "Program exceeds the %zu-byte limit for %s", max_code(arch), arch->name);
        cursor += 2;
    }
    if (size == 0) return fail(session, "Hex input is empty");
    bytes = (unsigned char *)malloc(size);
    if (bytes == NULL) return fail(session, "Out of memory");
    cursor = (const unsigned char *)hex;
    while (*cursor != '\0') {
        if (hex_space(*cursor)) {
            ++cursor;
            continue;
        }
        bytes[i++] = (unsigned char)((hex_digit(cursor[0]) << 4) | hex_digit(cursor[1]));
        cursor += 2;
    }
    if (!replace_program(session, arch, bytes, size)) {
        free(bytes);
        return 0;
    }
    return 1;
}

const char *cxe_detect_image_format(const char *path)
{
    unsigned char magic[4];
    size_t offset = 0;
    xx_io_device *file;
    if (!path || !*path) return NULL;
    file = xx_io_file_open(path, "rb");
    if (!file) return NULL;
    while (offset < sizeof(magic)) {
        ssize_t count = xx_io_read(file, magic + offset, sizeof(magic) - offset);
        if (count <= 0) break;
        offset += (size_t)count;
    }
    xx_io_close(file);
    return offset == sizeof(magic) && !memcmp(magic, "\x00\x00\x03\xf3", sizeof(magic)) ? "hunk" : NULL;
}

int cxe_load_file(cxe_session *session, const char *arch_name, const char *path)
{
    const struct cxe_architecture *arch = find_arch(arch_name);
    xx_io_device *file;
    int64_t length;
    size_t offset = 0;
    unsigned char *bytes;
    const char *format;
    if (session == NULL) return 0;
    format = cxe_detect_image_format(path);
    if (format) return cxe_load_image(session, format, path, ".");
    if (arch == NULL) return fail(session, "Unknown architecture: %s", arch_name != NULL ? arch_name : "(null)");
    if (path == NULL || *path == '\0') return fail(session, "A raw binary file path is required");
    file = xx_io_file_open(path, "rb");
    if (file == NULL) return fail(session, "Cannot open file: %.180s", path);
    length = xx_io_total_size(file);
    if (length <= 0 || (uint64_t)length > max_code(arch)) {
        xx_io_close(file);
        return fail(session, "File size must be between 1 and %zu bytes for %s", max_code(arch), arch->name);
    }
    bytes = (unsigned char *)malloc((size_t)length);
    if (bytes == NULL) {
        xx_io_close(file);
        return fail(session, "Out of memory");
    }
    while (offset < (size_t)length) {
        ssize_t count = xx_io_read(file, bytes + offset, (size_t)length - offset);
        if (count <= 0) {
            free(bytes);
            xx_io_close(file);
            return fail(session, "Cannot read complete file: %.180s", path);
        }
        offset += (size_t)count;
    }
    xx_io_close(file);
    if (!replace_program(session, arch, bytes, (size_t)length)) {
        free(bytes);
        return 0;
    }
    return 1;
}

int cxe_reset(cxe_session *session)
{
    xxemul_status status;
    xxemul *next;
    if (!cxe_loaded(session)) return fail(session, "Load a program first");
    if (session->image_format) return cxe_load_image(session, session->image_format, session->image_path, session->image_workdir);
    next = make_emulator(session->architecture, session->original, session->size, &status);
    if (next == NULL) return fail(session, "Cannot reset: %s", xxemul_status_string(status));
    xxemul_set_output_callback(next, session->output, session->output_context);
    xxemul_destroy(session->emulator);
    session->emulator = next;
    session->status = XXEMUL_STATUS_OK;
    session->executed = 0;
    session->end_of_code = 0;
    session->error[0] = '\0';
    return 1;
}

static char *copy_string(const char *text)
{
    size_t size = strlen(text) + 1u;
    char *copy = malloc(size);
    if (copy) memcpy(copy, text, size);
    return copy;
}

int cxe_load_image(cxe_session *session, const char *format, const char *path, const char *workdir)
{
    static const struct {
        const char *name;
        xxemul_image_format value;
    } formats[] = {{"macho64", XXEMUL_IMAGE_MACHO64}, {"macho32", XXEMUL_IMAGE_MACHO32}, {"pe64", XXEMUL_IMAGE_PE64}, {"pe32", XXEMUL_IMAGE_PE32},
                   {"elf64", XXEMUL_IMAGE_ELF64},     {"elf32", XXEMUL_IMAGE_ELF32},     {"com", XXEMUL_IMAGE_COM},   {"mz", XXEMUL_IMAGE_MZ},
                   {"hunk", XXEMUL_IMAGE_AMIGA_HUNK}, {"amiga", XXEMUL_IMAGE_AMIGA_HUNK}};
    size_t index;
    xxemul_status status;
    xxemul *next;
    char *saved_path, *saved_workdir;
    const struct cxe_architecture *architecture = NULL;
    if (!session || !format || !path || !*path) return fail(session, "Select an image format and file");
    for (index = 0; index < sizeof(formats) / sizeof(formats[0]); ++index)
        if (!strcmp(format, formats[index].name)) break;
    if (index == sizeof(formats) / sizeof(formats[0])) return fail(session, "Unknown image format: %s", format);
    if (!workdir || !*workdir) {
        const xxemul_image_format selected = formats[index].value;
        workdir = (selected == XXEMUL_IMAGE_COM || selected == XXEMUL_IMAGE_MZ) ? NULL : ".";
    }
    saved_path = copy_string(path);
    saved_workdir = workdir ? copy_string(workdir) : NULL;
    if (!saved_path || (workdir && !saved_workdir)) {
        free(saved_path);
        free(saved_workdir);
        return fail(session, "Out of memory");
    }
    next = xxemul_create_image_file(formats[index].value, saved_path, &status);
    if (next) {
        const char *argv[] = {saved_path};
        status = xxemul_set_output_callback(next, session->output, session->output_context);
        if (status == XXEMUL_STATUS_OK) status = xxemul_start_process(next, formats[index].value, saved_path, saved_workdir, 1, argv);
        for (size_t i = 0; i < sizeof(architectures) / sizeof(architectures[0]); ++i)
            if (architectures[i].arch == xxemul_get_arch(next) && architectures[i].mode == xxemul_get_mode(next)) architecture = &architectures[i];
    }
    if (!next || status != XXEMUL_STATUS_OK || !architecture) {
        const char *detail = next ? xxemul_process_error(next) : NULL;
        fail(session, "Cannot load image: %s%s%s", xxemul_status_string(status), detail && *detail ? ": " : "", detail ? detail : "");
        xxemul_destroy(next);
        free(saved_path);
        free(saved_workdir);
        return 0;
    }
    xxemul_destroy(session->emulator);
    free(session->original);
    free(session->image_path);
    free(session->image_workdir);
    session->emulator = next;
    session->original = NULL;
    session->size = 0;
    session->architecture = architecture;
    session->image_path = saved_path;
    session->image_workdir = saved_workdir;
    session->image_format = formats[index].name;
    session->executed = 0;
    session->end_of_code = 0;
    session->status = XXEMUL_STATUS_OK;
    session->error[0] = 0;
    return 1;
}

int cxe_reload(cxe_session *destination, const cxe_session *source)
{
    unsigned char *copy;
    if (!destination || destination == source || !cxe_loaded(source)) return fail(destination, "Load a program first");
    if (source->image_format) return cxe_load_image(destination, source->image_format, source->image_path, source->image_workdir);
    copy = malloc(source->size);
    if (!copy) return fail(destination, "Out of memory");
    memcpy(copy, source->original, source->size);
    if (!replace_program(destination, source->architecture, copy, source->size)) {
        free(copy);
        return 0;
    }
    return 1;
}

void cxe_set_output(cxe_session *session, xxemul_output_callback callback, void *context)
{
    if (!session) return;
    session->output = callback;
    session->output_context = context;
    if (session->emulator) xxemul_set_output_callback(session->emulator, callback, context);
}

xxemul *cxe_engine(cxe_session *session)
{
    return session ? session->emulator : NULL;
}
int cxe_image_loaded(const cxe_session *session)
{
    return session && session->image_format != NULL;
}
size_t cxe_code_size(const cxe_session *session)
{
    return session ? session->size : 0;
}

/* Never decode an incomplete instruction using zero padding after the input.
 * Read live memory so self-modifying code is handled correctly. */
static int complete_instruction(cxe_session *session, uint64_t address)
{
    unsigned char code[15];
    size_t available = session->size - (size_t)address;
    xxemul_mode mode = xxemul_get_mode(session->emulator);
    uint32_t decoded;
    if (available > sizeof(code)) available = sizeof(code);
    if (xxemul_read_memory(session->emulator, address, code, available) != XXEMUL_STATUS_OK) return 0;
    if (session->architecture->arch == XXEMUL_ARCH_X86) {
        cdisasm_x86_decode_flags flags;
        cdisasm_x86_mode decode_mode = mode == XXEMUL_MODE_X86_16 ? CDISASM_X86_MODE_16 : mode == XXEMUL_MODE_X86_32 ? CDISASM_X86_MODE_32 : CDISASM_X86_MODE_64;
        cdisasm_instruction instruction;
        if (available >= 15u) return 1;
        if (cdisasm_x86_cpu_decode_flag_mask(CDISASM_CPU_X86, decode_mode, &flags) != CDISASM_STATUS_OK) return 0;
        decoded = cdisasm_x86_decode(CDISASM_CPU_X86, decode_mode, code, available, address, &flags, &instruction);
    } else if (session->architecture->arch == XXEMUL_ARCH_M68K) {
        cdisasm_m68k_instruction instruction;
        decoded = cdisasm_m68k_decode(CDISASM_M68K_CPU_68000, 0, code, available, address, NULL, &instruction);
    } else {
        cdisasm_arm_mode decode_mode = mode == XXEMUL_MODE_ARM_A32 ? CDISASM_ARM_MODE_A32 : mode == XXEMUL_MODE_ARM_T32 ? CDISASM_ARM_MODE_T32 : CDISASM_ARM_MODE_A64;
        cdisasm_arm_instruction instruction;
        if (available >= 4u) return 1;
        decoded = cdisasm_arm_decode(CDISASM_ARM_CPU_ANY, decode_mode, code, available, address, NULL, &instruction);
    }
    return decoded != 0;
}

int cxe_prepare_instruction(cxe_session *session)
{
    uint64_t address = 0;
    if (!cxe_loaded(session)) return fail(session, "Load a program first");
    if (cxe_halted(session)) return 2;
    if (cxe_image_loaded(session)) return 1;
    if (xxemul_get_current_address(session->emulator, &address) != XXEMUL_STATUS_OK || address > session->size) {
        session->status = XXEMUL_STATUS_ADDRESS_FAULT;
        return fail(session, "Instruction address 0x%" PRIx64 " is outside the loaded program", address);
    }
    if (address == session->size) {
        session->status = XXEMUL_STATUS_HALTED;
        session->end_of_code = 1;
        return 2;
    }
    if (!complete_instruction(session, address)) {
        session->status = XXEMUL_STATUS_DECODE_ERROR;
        return fail(session, "Invalid or incomplete instruction at 0x%" PRIx64, address);
    }
    return 1;
}

int cxe_step(cxe_session *session)
{
    xxemul_step_info info;
    uint64_t address = 0;
    int ready = cxe_prepare_instruction(session);
    if (ready != 1) return ready == 2;
    session->error[0] = '\0';
    xxemul_get_current_address(session->emulator, &address);
    session->status = xxemul_step(session->emulator, &info);
    if (session->status == XXEMUL_STATUS_OK || (session->status == XXEMUL_STATUS_HALTED && info.size != 0)) {
        if (session->executed != UINT64_MAX) ++session->executed;
    }
    if (session->status != XXEMUL_STATUS_OK && session->status != XXEMUL_STATUS_HALTED) {
        return fail(session, "Execution at 0x%" PRIx64 ": %s", address, xxemul_status_string(session->status));
    }
    if (!cxe_image_loaded(session) && session->status == XXEMUL_STATUS_OK && xxemul_get_current_address(session->emulator, &address) == XXEMUL_STATUS_OK &&
        address == session->size) {
        session->status = XXEMUL_STATUS_HALTED;
        session->end_of_code = 1;
    }
    return 1;
}

int cxe_run(cxe_session *session, uint64_t limit)
{
    uint64_t i;
    if (!cxe_loaded(session)) return fail(session, "Load a program first");
    if (limit == 0 || limit > CXE_MAX_RUN_STEPS) {
        return fail(session, "Instruction limit must be between 1 and %" PRIu64, CXE_MAX_RUN_STEPS);
    }
    for (i = 0; i < limit; ++i) {
        if (!cxe_step(session)) return 0;
        if (cxe_halted(session)) return 1;
    }
    session->status = XXEMUL_STATUS_LIMIT_REACHED;
    return 1;
}

int cxe_loaded(const cxe_session *session)
{
    return session != NULL && session->emulator != NULL;
}

int cxe_halted(const cxe_session *session)
{
    return cxe_loaded(session) && (session->end_of_code || xxemul_is_halted(session->emulator));
}

const char *cxe_error(const cxe_session *session)
{
    return session != NULL ? session->error : "No session";
}

static void append(char *buffer, size_t capacity, size_t *used, const char *format, ...)
{
    int count;
    va_list args;
    if (*used >= capacity) return;
    va_start(args, format);
    count = vsnprintf(buffer + *used, capacity - *used, format, args);
    va_end(args);
    if (count > 0) *used += (size_t)count < capacity - *used ? (size_t)count : capacity - *used;
}

void cxe_render(cxe_session *session, char *buffer, size_t capacity)
{
    size_t used = 0, i;
    char instruction[256] = {0};
    uint64_t address = 0;
    if (buffer == NULL || capacity == 0) return;
    buffer[0] = '\0';
    if (!cxe_loaded(session)) {
        append(buffer, capacity, &used, "No program loaded. Load raw bytes or a binary file.\n");
        if (cxe_error(session)[0]) append(buffer, capacity, &used, "Error: %s\n", cxe_error(session));
        return;
    }
    append(buffer, capacity, &used, "Architecture: %s    Code: %zu bytes    RAM: %zu bytes\n", session->architecture->name, session->size,
           xxemul_get_region_size(session->emulator));
    append(buffer, capacity, &used, "Status: %s%s    Executed: %" PRIu64 "\n", xxemul_status_string(session->status), session->end_of_code ? " (end of code)" : "",
           session->executed);
    if (!cxe_halted(session) && xxemul_get_current_address(session->emulator, &address) == XXEMUL_STATUS_OK &&
        (cxe_image_loaded(session) || (address < session->size && complete_instruction(session, address)))) {
        xxemul_format_current(session->emulator, instruction, sizeof(instruction));
    }
    append(buffer, capacity, &used, "Current: %s\n", instruction[0] ? instruction : "(none)");
    if (session->architecture->arch == XXEMUL_ARCH_X86) {
        static const char *const names[16] = {"RAX", "RCX", "RDX", "RBX", "RSP", "RBP", "RSI", "RDI", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"};
        xxemul_x86_state state;
        size_t count = session->architecture->mode == XXEMUL_MODE_X86_64 ? 16u : 8u;
        if (xxemul_get_x86_state(session->emulator, &state) == XXEMUL_STATUS_OK) {
            append(buffer, capacity, &used, "IP =%016" PRIx64 "  FLAGS=%016" PRIx64 "\n", state.ip, state.flags);
            for (i = 0; i < count; ++i) append(buffer, capacity, &used, "%-3s=%016" PRIx64 "%s", names[i], state.gpr[i], i % 2 ? "\n" : "  ");
        }
    } else if (session->architecture->arch == XXEMUL_ARCH_M68K) {
        xxemul_m68k_state state;
        if (xxemul_get_m68k_state(session->emulator, &state) == XXEMUL_STATUS_OK) {
            append(buffer, capacity, &used, "PC =%08" PRIx32 "  SR=%04x  T=%u S=%u IPL=%u X=%u N=%u Z=%u V=%u C=%u\n", state.pc, (unsigned)state.sr,
                   !!(state.sr & XXEMUL_M68K_SR_T), !!(state.sr & XXEMUL_M68K_SR_S), (state.sr & XXEMUL_M68K_SR_IPL_MASK) >> 8, !!(state.sr & XXEMUL_M68K_SR_X),
                   !!(state.sr & XXEMUL_M68K_SR_N), !!(state.sr & XXEMUL_M68K_SR_Z), !!(state.sr & XXEMUL_M68K_SR_V), !!(state.sr & XXEMUL_M68K_SR_C));
            for (i = 0; i < 8u; ++i) append(buffer, capacity, &used, "D%zu =%08" PRIx32 "  A%zu =%08" PRIx32 "\n", i, state.d[i], i, state.a[i]);
            append(buffer, capacity, &used, "USP=%08" PRIx32 "  SSP=%08" PRIx32 "\n", state.usp, state.ssp);
        }
    } else {
        xxemul_arm_state state;
        size_t count = session->architecture->mode == XXEMUL_MODE_ARM_A64 ? 31u : 15u;
        if (xxemul_get_arm_state(session->emulator, &state) == XXEMUL_STATUS_OK) {
            append(buffer, capacity, &used, "PC =%016" PRIx64 "  SP =%016" PRIx64 "  PSTATE=%08" PRIx32 "\n", state.pc, state.sp, state.pstate);
            for (i = 0; i < count; ++i) {
                uint64_t value = count == 15u && i == 13u ? state.sp : state.gpr[i];
                append(buffer, capacity, &used, "%c%-2zu=%016" PRIx64 "%s", count == 31u ? 'X' : 'R', i, value, i % 2 || i + 1 == count ? "\n" : "  ");
            }
        }
    }
    if (session->error[0]) append(buffer, capacity, &used, "Error: %s\n", session->error);
}
