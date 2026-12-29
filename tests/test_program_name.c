/* The program name may leave out .com. Run: test EMULATOR */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

/* A CP/M program that prints one letter. */
static void write_program(const char *path, char letter)
{
    unsigned char code[] = {0x0e, 0x02, 0x1e, 0, 0xcd, 0x05, 0x00, 0xc9}; /* call 2: print E */
    FILE *file = fopen(path, "wb");
    code[3] = (unsigned char)letter;
    if (!file || fwrite(code, 1, sizeof(code), file) != sizeof(code)) ++failures;
    if (file) fclose(file);
}

/* Runs NAME and compares the first letter of the output; 0 stands for a failed start. */
static void expect(const char *emulator, const char *name, char letter)
{
    static const char output[] = "cxprog_output.txt";
    char command[2048];
    int status;
    int first = EOF;
    FILE *file;
#ifdef _WIN32
    snprintf(command, sizeof(command), "\"\"%s\" --format cpm %s >%s 2>nul\"", emulator, name, output);
#else
    snprintf(command, sizeof(command), "\"%s\" --format cpm %s >%s 2>/dev/null", emulator, name, output);
#endif
    status = system(command);
    file = fopen(output, "rb");
    if (file) {
        first = fgetc(file);
        fclose(file);
    }
    remove(output);
    if (letter ? status != 0 || first != letter : status == 0) {
        fprintf(stderr, "%s: status %d, output %d\n", name, status, first);
        ++failures;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    write_program("cxprog1.com", 'a');
    write_program("CXPROG2.COM", 'b');
    write_program("cxprog3", 'c');
    write_program("cxprog3.com", 'd');
    expect(argv[1], "cxprog1", 'a');
    expect(argv[1], "cxprog1.com", 'a');
    expect(argv[1], "./cxprog1", 'a');
    expect(argv[1], "CXPROG2", 'b');
    expect(argv[1], "cxprog3", 'c'); /* a file of that very name goes first */
    expect(argv[1], "cxprog4", 0);
    expect(argv[1], "cxprog1.txt", 0);
    remove("cxprog1.com");
    remove("CXPROG2.COM");
    remove("cxprog3");
    remove("cxprog3.com");
    if (failures) return 1;
    puts("program name: ok");
    return 0;
}
