#include "session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

/* Keep checks active in Release builds; never place side effects in assert. */
#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #condition); \
        return 0; \
    } \
} while (0)

static int test_session_lifecycle(void)
{
    cxe_session *session = cxe_create();
    char before[8192], after[8192], tiny[2] = {'X', 'Y'};
    CHECK(session != NULL);
    CHECK(!cxe_loaded(session));
    CHECK(!cxe_halted(session));
    CHECK(!cxe_step(session) && cxe_error(session)[0]);
    CHECK(!cxe_run(session, 10) && cxe_error(session)[0]);
    CHECK(!cxe_reset(session) && cxe_error(session)[0]);
    CHECK(cxe_load_hex(session, "x86-32", "b8 2a 00 00 00 83 c0 01 f4"));
    cxe_render(session, before, sizeof(before));
    CHECK(strstr(before, "mov") != NULL);
    CHECK(cxe_step(session));
    cxe_render(session, after, sizeof(after));
    CHECK(strstr(after, "RAX=000000000000002a") != NULL);
    CHECK(strstr(after, "Executed: 1") != NULL);
    CHECK(cxe_run(session, 10));
    CHECK(cxe_halted(session));
    cxe_render(session, after, sizeof(after));
    CHECK(strstr(after, "RAX=000000000000002b") != NULL);
    CHECK(strstr(after, "Executed: 3") != NULL);
    CHECK(cxe_step(session));
    cxe_render(session, after, sizeof(after));
    CHECK(strstr(after, "Executed: 3") != NULL);
    CHECK(cxe_reset(session));
    CHECK(!cxe_halted(session));
    cxe_render(session, after, sizeof(after));
    CHECK(strcmp(before, after) == 0);
    cxe_render(session, tiny, 1);
    CHECK(tiny[0] == '\0' && tiny[1] == 'Y');
    cxe_render(session, NULL, 0);
    cxe_destroy(session);
    cxe_destroy(NULL);
    return 1;
}

static int test_validation_and_atomic_load(void)
{
    static const char *const malformed[] = {"", " \t\n", "0", "0x90", "9 0", "9g", "90,cc", "90 z1"};
    cxe_session *session = cxe_create();
    char report[8192], saved_error[256];
    size_t i;
    CHECK(session != NULL);
    CHECK(cxe_load_hex(session, "x86-64", "B805000000 83C003 CC"));
    CHECK(cxe_step(session));
    for (i = 0; i < sizeof(malformed) / sizeof(malformed[0]); ++i) {
        CHECK(!cxe_load_hex(session, "x86-64", malformed[i]));
        CHECK(cxe_error(session)[0] != '\0');
        snprintf(saved_error, sizeof(saved_error), "%s", cxe_error(session));
        cxe_render(session, report, sizeof(report));
        CHECK(strcmp(saved_error, cxe_error(session)) == 0);
        CHECK(strstr(report, "RAX=0000000000000005") != NULL);
        CHECK(strstr(report, "Executed: 1") != NULL);
    }
    CHECK(!cxe_load_hex(session, "bogus", "90"));
    CHECK(!cxe_load_hex(session, NULL, "90"));
    CHECK(!cxe_load_hex(session, "x86-32", NULL));
    CHECK(!cxe_load_file(session, "x86-32", "CXEmulator-file-that-does-not-exist/no.bin"));
    CHECK(cxe_run(session, 100));
    CHECK(cxe_error(session)[0] == '\0');
    cxe_render(session, report, sizeof(report));
    CHECK(strstr(report, "RAX=0000000000000008") != NULL);
    CHECK(cxe_halted(session));
    cxe_destroy(session);
    return 1;
}

static int test_bounds(void)
{
    cxe_session *session = cxe_create();
    char report[8192];
    char *large = (char *)malloc((CXE_MAX_CODE_SIZE + 1u) * 2u + 1u);
    CHECK(session != NULL && large != NULL);
    CHECK(cxe_load_hex(session, "x86-32", "eb fe"));
    CHECK(cxe_run(session, 7));
    CHECK(!cxe_halted(session));
    cxe_render(session, report, sizeof(report));
    CHECK(strstr(report, "instruction limit reached") != NULL);
    CHECK(strstr(report, "Executed: 7") != NULL);
    CHECK(!cxe_run(session, 0));
    CHECK(!cxe_run(session, CXE_MAX_RUN_STEPS + 1));
    CHECK(!cxe_run(session, UINT64_MAX));
    memset(large, '9', (CXE_MAX_CODE_SIZE + 1u) * 2u);
    large[(CXE_MAX_CODE_SIZE + 1u) * 2u] = '\0';
    CHECK(!cxe_load_hex(session, "x86-32", large));
    large[(CXE_MAX_CODE_SIZE_16 + 1u) * 2u] = '\0';
    CHECK(!cxe_load_hex(session, "x86-16", large));
    cxe_render(session, report, sizeof(report));
    CHECK(strstr(report, "Executed: 7") != NULL);
    free(large);
    CHECK(cxe_load_hex(session, "x86-32", "90"));
    CHECK(cxe_run(session, 100));
    CHECK(cxe_halted(session));
    cxe_render(session, report, sizeof(report));
    CHECK(strstr(report, "end of code") != NULL);
    CHECK(strstr(report, "Executed: 1") != NULL);
    CHECK(cxe_load_hex(session, "x86-32", "b8 01"));
    CHECK(!cxe_step(session));
    cxe_render(session, report, sizeof(report));
    CHECK(strstr(report, "Executed: 0") != NULL);
    CHECK(cxe_load_hex(session, "x86-32", "eb 7f"));
    CHECK(!cxe_run(session, 100));
    CHECK(strstr(cxe_error(session), "outside the loaded program") != NULL);
    /* Guest data accesses cannot escape the private RAM region. */
    CHECK(cxe_load_hex(session, "x86-32", "a1 00 00 40 00"));
    CHECK(!cxe_run(session, 100));
    CHECK(strstr(cxe_error(session), "address fault") != NULL);
    cxe_destroy(session);
    return 1;
}

static int test_reset_restores_code(void)
{
    cxe_session *session = cxe_create();
    char before[8192], after[8192];
    CHECK(session != NULL);
    /* mov byte ptr [rip-7], 0xcc overwrites the first opcode; then int3. */
    CHECK(cxe_load_hex(session, "x86-64", "c6 05 f9 ff ff ff cc cc"));
    cxe_render(session, before, sizeof(before));
    CHECK(strstr(before, "mov") != NULL);
    CHECK(cxe_run(session, 10));
    CHECK(cxe_halted(session));
    CHECK(cxe_reset(session));
    cxe_render(session, after, sizeof(after));
    CHECK(strcmp(before, after) == 0);
    cxe_destroy(session);
    return 1;
}

static int test_architectures(void)
{
    static const struct { const char *arch; const char *hex; } samples[] = {
        {"x86-16", "90 f4"}, {"x86-32", "90 f4"}, {"x86-64", "90 f4"},
        {"arm-a32", "00 f0 20 e3"}, {"arm-t32", "00 bf"}, {"arm-a64", "1f 20 03 d5"}
    };
    cxe_session *session = cxe_create();
    size_t i;
    CHECK(session != NULL);
    for (i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        CHECK(cxe_load_hex(session, samples[i].arch, samples[i].hex));
        CHECK(cxe_run(session, 10));
        CHECK(cxe_halted(session));
    }
    cxe_destroy(session);
    return 1;
}

static int test_m68k(void)
{
    cxe_session *session = cxe_create(), *copy = cxe_create();
    xxemul_m68k_state state;
    char before[8192], after[8192];
    static const char *const truncated[] = {"70", "4e 72", "4e 72 27", "23 fc 12 34 56 78 00 00 01"};
    size_t i;
    CHECK(session && copy);
    CHECK(cxe_load_hex(session, "m68k", "70 2a 52 80 4e 72 27 00"));
    CHECK(xxemul_get_arch(cxe_engine(session)) == XXEMUL_ARCH_M68K);
    CHECK(xxemul_get_mode(cxe_engine(session)) == XXEMUL_MODE_M68K_68000);
    cxe_render(session, before, sizeof(before));
    CHECK(strstr(before, "moveq") && strstr(before, "SR=2700"));
    CHECK(cxe_step(session));
    CHECK(xxemul_get_m68k_state(cxe_engine(session), &state) == XXEMUL_STATUS_OK && state.d[0] == 42 && state.pc == 2);
    CHECK(cxe_run(session, 10) && cxe_halted(session));
    CHECK(xxemul_get_m68k_state(cxe_engine(session), &state) == XXEMUL_STATUS_OK && state.d[0] == 43 && state.pc == 8);
    cxe_render(session, after, sizeof(after));
    CHECK(strstr(after, "D0 =0000002b") && strstr(after, "A7 =") && strstr(after, "USP=") && strstr(after, "SSP="));
    CHECK(strstr(after, "T=0 S=1 IPL=7 X=0 N=0 Z=0 V=0 C=0"));
    CHECK(cxe_reload(copy, session));
    cxe_render(copy, after, sizeof(after));
    CHECK(!strcmp(before, after));
    CHECK(cxe_reset(session));
    cxe_render(session, after, sizeof(after));
    CHECK(!strcmp(before, after));
    for (i = 0; i < sizeof(truncated) / sizeof(truncated[0]); ++i) {
        CHECK(cxe_load_hex(session, "68000", truncated[i]));
        CHECK(!cxe_step(session) && strstr(cxe_error(session), "incomplete"));
        CHECK(xxemul_get_m68k_state(cxe_engine(session), &state) == XXEMUL_STATUS_OK && state.pc == 0);
    }
    /* A ten-byte 68000 instruction must be decoded in full and store big endian. */
    CHECK(cxe_load_hex(session, "68000", "23 fc 12 34 56 78 00 00 01 00"));
    CHECK(cxe_run(session, 10) && cxe_halted(session));
    {
        unsigned char bytes[4];
        CHECK(xxemul_read_memory(cxe_engine(session), 0x100, bytes, sizeof(bytes)) == XXEMUL_STATUS_OK);
        CHECK(!memcmp(bytes, "\x12\x34\x56\x78", sizeof(bytes)));
    }
    cxe_destroy(copy);
    cxe_destroy(session);
    return 1;
}

static void capture_output(void *context, int stream, const void *bytes, size_t size)
{
    char *output = context;
    size_t used = strlen(output);
    (void)stream;
    if (size > 255u - used) size = 255u - used;
    memcpy(output + used, bytes, size);
    output[used + size] = 0;
}

static int test_amiga_hunk(void)
{
    /* Unit B's GNU as -m68000 fixture: Write, PutStr, VPrintf, RTS exit 23. */
    static const unsigned char hello[] = {
        0x00, 0x00, 0x03, 0xf3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1f,
        0x00, 0x00, 0x03, 0xe9, 0x00, 0x00, 0x00, 0x1f, 0x2c, 0x78, 0x00, 0x04,
        0x43, 0xfa, 0x00, 0x4e, 0x70, 0x00, 0x4e, 0xae, 0xfd, 0xd8, 0x4a, 0x80,
        0x67, 0x00, 0x00, 0x3e, 0x2c, 0x40, 0x4e, 0xae, 0xff, 0xc4, 0x22, 0x00,
        0x41, 0xfa, 0x00, 0x42, 0x24, 0x08, 0x76, 0x06, 0x4e, 0xae, 0xff, 0xd0,
        0x0c, 0x80, 0x00, 0x00, 0x00, 0x06, 0x66, 0x00, 0x00, 0x20, 0x41, 0xfa,
        0x00, 0x2c, 0x22, 0x08, 0x4e, 0xae, 0xfc, 0x4c, 0x41, 0xfa, 0x00, 0x29,
        0x22, 0x08, 0x41, 0xfa, 0x00, 0x2e, 0x24, 0x08, 0x4e, 0xae, 0xfc, 0x46,
        0x70, 0x17, 0x4e, 0x75, 0x70, 0x63, 0x4e, 0x75, 0x64, 0x6f, 0x73, 0x2e,
        0x6c, 0x69, 0x62, 0x72, 0x61, 0x72, 0x79, 0x00, 0x48, 0x65, 0x6c, 0x6c,
        0x6f, 0x0a, 0x00, 0x25, 0x6c, 0x64, 0x20, 0x25, 0x30, 0x38, 0x6c, 0x78,
        0x0a, 0x00, 0xff, 0xff, 0xff, 0xef, 0x00, 0x00, 0x00, 0x2a, 0x00, 0x00,
        0x00, 0x00, 0x03, 0xf2,
    };
    char directory[512], path[600], output[256] = {0}, rendered[8192];
    cxe_session *session = cxe_create(), *copy = cxe_create();
    xxemul *saved;
    xxemul_m68k_state state;
    FILE *file;
    CHECK(session && copy);
#ifdef _WIN32
    {
        char temporary[MAX_PATH];
        CHECK(GetTempPathA(sizeof(temporary), temporary) != 0);
        CHECK(GetTempFileNameA(temporary, "cxe", 0, directory) != 0);
        CHECK(DeleteFileA(directory) && CreateDirectoryA(directory, NULL));
    }
#else
    snprintf(directory, sizeof(directory), "%s/cxe-hunk-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    CHECK(mkdtemp(directory) != NULL);
#endif
    snprintf(path, sizeof(path), "%s/hello.hunk", directory);
    file = fopen(path, "wb");
    CHECK(file && fwrite(hello, 1, sizeof(hello), file) == sizeof(hello));
    CHECK(fclose(file) == 0);
    CHECK(cxe_detect_image_format(path) && !strcmp(cxe_detect_image_format(path), "hunk"));
    cxe_set_output(session, capture_output, output);
    CHECK(cxe_load_image(session, "hunk", path, directory));
    CHECK(cxe_image_loaded(session));
    CHECK(xxemul_get_m68k_state(cxe_engine(session), &state) == XXEMUL_STATUS_OK);
    CHECK(state.pc == 0x200008 && state.d[0] == 1);
    cxe_render(session, rendered, sizeof(rendered));
    CHECK(strstr(rendered, "Architecture: m68k") && !strstr(rendered, "Current: (none)"));
    CHECK(cxe_run(session, 1000) && cxe_halted(session));
    CHECK(!strcmp(output, "Hello\nHello\n-17 0000002a\n"));
    CHECK(xxemul_process_exit_code(cxe_engine(session)) == 23);
    CHECK(cxe_reset(session) && !cxe_halted(session));
    CHECK(cxe_reload(copy, session) && cxe_image_loaded(copy));
    output[0] = 0;
    CHECK(cxe_load_image(session, "amiga", path, directory));
    CHECK(cxe_run(session, 1000) && !strcmp(output, "Hello\nHello\n-17 0000002a\n"));
    /* UI raw/default selection and console detection ignore the raw CPU. */
    CHECK(cxe_load_file(session, "x86-32", path) && cxe_image_loaded(session));
    saved = cxe_engine(session);
    file = fopen(path, "wb");
    CHECK(file && fwrite(hello, 1, 4, file) == 4 && fclose(file) == 0);
    CHECK(!cxe_load_file(session, "m68k", path) && cxe_engine(session) == saved);
    CHECK(!cxe_load_image(session, "hunk", path, directory) && cxe_engine(session) == saved);
    /* Non-Hunk files keep their existing raw-loading behavior. */
    file = fopen(path, "wb");
    CHECK(file && fwrite("\x70\x2a", 1, 2, file) == 2 && fclose(file) == 0);
    CHECK(cxe_detect_image_format(path) == NULL);
    CHECK(cxe_load_file(session, "m68k", path) && !cxe_image_loaded(session));
    CHECK(cxe_run(session, 10) && cxe_halted(session));
    CHECK(remove(path) == 0);
#ifdef _WIN32
    CHECK(RemoveDirectoryA(directory));
#else
    CHECK(rmdir(directory) == 0);
#endif
    cxe_destroy(copy);
    cxe_destroy(session);
    return 1;
}

int main(void)
{
    if (!test_session_lifecycle() || !test_validation_and_atomic_load() ||
        !test_bounds() || !test_reset_restores_code() || !test_architectures() || !test_m68k() || !test_amiga_hunk()) return 1;
    puts("CXEmulator session tests passed.");
    return 0;
}
