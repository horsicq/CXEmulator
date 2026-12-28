#include "com_kind.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(const char *name, const uint8_t *code, size_t size, int cpm)
{
    if (com_is_cpm(code, size) != cpm) {
        fprintf(stderr, "%s: expected %s\n", name, cpm ? "CP/M" : "DOS");
        ++failures;
    }
}

#define CHECK(name, code, cpm) check(name, code, sizeof(code), cpm)

int main(void)
{
    /* MVI C,9; LXI D,109h; CALL 5; RET; text */
    static const uint8_t cpm_hello[] = {0x0e, 0x09, 0x11, 0x09, 0x01, 0xcd, 0x05, 0x00, 0xc9, 'h', 'i', '$'};
    /* the same with INT 21h bytes in the text */
    static const uint8_t cpm_data[] = {0x0e, 0x09, 0x11, 0x09, 0x01, 0xcd, 0x05, 0x00, 0xc9, 0xcd, 0x21, '$'};
    /* a call of a CP/M subroutine at 121h has the bytes of INT 21h */
    static const uint8_t cpm_call[0x30] = {0x31, 0x00, 0x20, 0xcd, 0x21, 0x01, 0xc3, 0x00, 0x00, [0x21] = 0x0e, 0x0c, 0xcd, 0x05, 0x00, 0xc9};
    static const uint8_t cpm_stack[] = {0x2a, 0x06, 0x00, 0xf9, 0xc3, 0x00, 0x00}; /* LHLD 6; SPHL; JMP 0 */
    static const uint8_t cpm_jump[] = {0xc3, 0x03, 0x01, 0x0e, 0x00, 0xcd, 0x05, 0x00};
    /* the mover of Microsoft's linker, and the same with another loop */
    static const uint8_t cpm_mover[] = {0x21, 0xab, 0x41, 0x01, 0xbc, 0x04, 0x11, 0x80, 0x01, 0x09, 0xeb, 0x09, 0x03, 0x7e, 0x12, 0x2b, 0x1b, 0x0b, 0x78, 0xb1, 0xc2, 0x0d, 0x01, 0xc3, 0xab, 0x41};
    static const uint8_t no_mover[] = {0x21, 0xab, 0x41, 0x01, 0xbc, 0x04, 0x11, 0x80, 0x01, 0x09, 0xeb, 0x09, 0x03, 0x7e, 0x12, 0x23, 0x1b, 0x0b, 0x78, 0xb1, 0xc2, 0x0d, 0x01, 0xc3, 0xab, 0x41};
    /* MOV AH,9; MOV DX,10Ch; INT 21h; MOV AX,4C00h; INT 21h; text */
    static const uint8_t dos_hello[] = {0xb4, 0x09, 0xba, 0x0c, 0x01, 0xcd, 0x21, 0xb8, 0x00, 0x4c, 0xcd, 0x21, 'h', 'i', '$'};
    /* the same with CALL 5 bytes in the text */
    static const uint8_t dos_data[] = {0xb4, 0x09, 0xba, 0x0c, 0x01, 0xcd, 0x21, 0xb8, 0x00, 0x4c, 0xcd, 0x21, 0xcd, 0x05, 0x00, '$'};
    static const uint8_t dos_jump[] = {0xe9, 0x03, 0x00, 0xcd, 0x05, 0x00, 0xb4, 0x4c, 0xcd, 0x21};
    static const uint8_t dos_short[] = {0xcd, 0x20};
    static const uint8_t dos_return[] = {0xc3}; /* RET alone: nothing tells it apart */
    static const uint8_t neither[] = {0x90, 0x90, 0x90, 0x90, 0xeb, 0xfe};
    static uint8_t noise[0x10000];
    uint32_t seed = 1;
    size_t i, round;

    CHECK("cpm_hello", cpm_hello, 1);
    CHECK("cpm_data", cpm_data, 1);
    CHECK("cpm_call", cpm_call, 1);
    CHECK("cpm_stack", cpm_stack, 1);
    CHECK("cpm_jump", cpm_jump, 1);
    CHECK("cpm_mover", cpm_mover, 1);
    CHECK("no_mover", no_mover, 0);
    check("cut mover", cpm_mover, 23, 0);
    CHECK("dos_hello", dos_hello, 0);
    CHECK("dos_data", dos_data, 0);
    CHECK("dos_jump", dos_jump, 0);
    CHECK("dos_short", dos_short, 0);
    CHECK("dos_return", dos_return, 0);
    CHECK("neither", neither, 0);
    check("nothing", NULL, 0, 0);

    /* a CP/M program that shows DOS users a message: EX DE,HL; INC B; EX DE,HL; JP */
    memset(noise, 0, sizeof(noise));
    memcpy(noise, "\xeb\x04\xeb\xc3\x20\x01\xb4\x09\xcd\x21\xcd\x20", 12);
    for (i = 0; i < 100; ++i) memcpy(noise + 0x20 + i * 5, "\x0e\x02\xcd\x05\x00", 5);
    memcpy(noise + 0x20 + 500, "\xc3\x00\x00", 3);
    check("message", noise, 0x400, 1);

    /* any bytes and any size must end */
    for (round = 0; round < 400; ++round) {
        for (i = 0; i < sizeof(noise); ++i) {
            seed = seed * 1103515245u + 12345u;
            noise[i] = (uint8_t)(seed >> 16);
        }
        (void)com_is_cpm(noise, round < 200 ? round : sizeof(noise) - (round - 200) * 300);
    }
    if (failures) return 1;
    puts("com kind: ok");
    return 0;
}
