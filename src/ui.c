/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
#include "ui.h"
#include "session.h"
#include "display_input.h"
#include <xxwidgets/xxwidgets_combobox.h>
#include <xxwidgets/xxwidgets_debugger_xxemul.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <sys/ioctl.h>
#include <unistd.h>
#endif
#ifndef CXEMULATOR_VERSION
#define CXEMULATOR_VERSION "0.1.0"
#endif
#define DEMO_HEX "b8 2a 00 00 00 83 c0 01 f4"
static const char *const architecture_names[] = {"x86-16", "x86-32", "x86-64", "arm-a32", "arm-t32", "arm-a64", "m68k"};
static const char *const format_names[] = {"raw", "macho64", "macho32", "elf64", "elf32", "pe64", "pe32", "com", "mz", "hunk"};
enum {
    ARCHITECTURE_COUNT = sizeof(architecture_names) / sizeof(architecture_names[0]),
    FORMAT_COUNT = sizeof(format_names) / sizeof(format_names[0])
};

typedef struct ui_options {
    const char *path, *hex, *workdir;
    int architecture, format, smoke;
} ui_options;
typedef struct emulator_ui {
    xxwidgets_app *app;
    xxwidgets_widget *window, *architecture, *format, *hex, *load_hex, *path, *browse, *load_file, *workdir;
    xxwidgets_widget *step, *run, *pause, *breakpoint, *reset, *quit, *status, *output;
    xxwidgets_widget *display_button, *display_window, *display_canvas;
    xxemul_devices *devices;
    uint32_t *display_pixels;
    size_t display_capacity;
    uint64_t display_generation;
    int display_open, display_layout_pending, dos_run, dos_waiting;
    int smoke;
    xxwidgets_widget *visibility[4];
    xxwidgets_debugger *view;
    cxe_session *session;
    xxwidgets_debugger_xxemul *adapter;
    const xxwidgets_debugger_session *target;
    int running, failed, refresh, output_dirty, layout_pending;
    int *actions;
    size_t action_count, action_capacity;
    char message[768], output_text[768];
    size_t output_size;
} emulator_ui;
enum {
    ACTION_LOAD_HEX = 1,
    ACTION_LOAD_FILE,
    ACTION_BROWSE,
    ACTION_STEP,
    ACTION_RUN,
    ACTION_PAUSE,
    ACTION_BREAKPOINT,
    ACTION_RESET,
    ACTION_QUIT,
    ACTION_DISPLAY,
    ACTION_DISPLAY_HIDE,
    ACTION_VISIBILITY = 20
};

static int name_index(const char *name, const char *const *names, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(name, names[i])) return (int)i;
    return -1;
}
static int parse_options(int argc, char **argv, ui_options *options)
{
    memset(options, 0, sizeof(*options));
    options->architecture = 1;
    options->workdir = "";
    for (int i = 1, positional = 0; i < argc; ++i) {
        const char *arg = argv[i];
        if (!positional && !strcmp(arg, "--")) {
            positional = 1;
            continue;
        }
        if (!positional && (!strcmp(arg, "--help") || !strcmp(arg, "-h"))) {
            printf(
                "CXEmulator %s - native / terminal debugger\nUsage: %s [OPTIONS] [FILE]\n"
                "  --arch NAME       x86-16, x86-32 (default), x86-64, arm-a32, arm-t32, arm-a64, m68k (68000)\n"
                "  --hex BYTES       Load raw instruction bytes\n"
                "  --file FILE       Load a file in the selected format\n"
                "  --format NAME     raw (default), macho64, macho32, elf64, elf32, pe64, pe32, com, mz, hunk (amiga)\n"
                "  Hunk files are auto-detected when the selected format is raw.\n"
                "  --emulate FILE    Load a macOS Mach-O64 executable (alias for --format macho64 --file)\n"
                "  --workdir DIR     Guest working directory. DOS defaults to the program directory.\n"
                "                    Other formats default to the current directory.\n"
                "  --smoke-test      Existing load/step/run/reset interface check\n"
                "  --version | --help\n\n"
                "F7: step | F5: run | F6: pause | F9: breakpoint at PC\n"
                "Ctrl+O: open | Ctrl+R: reset | Ctrl+Q: quit\n"
                "TUI minimum: 80x24. The default opens the EAX=42; add 1; halt demo.\n",
                CXEMULATOR_VERSION, argv[0]);
            return 1;
        }
        if (!positional && !strcmp(arg, "--version")) {
            printf("CXEmulator %s\n", CXEMULATOR_VERSION);
            return 1;
        }
        if (!positional && !strcmp(arg, "--smoke-test")) {
            options->smoke = 1;
            continue;
        }
        if (!positional && (!strcmp(arg, "--arch") || !strcmp(arg, "--hex") || !strcmp(arg, "--file") || !strcmp(arg, "--emulate") || !strcmp(arg, "--format") ||
                            !strcmp(arg, "--workdir"))) {
            if (++i == argc) {
                fprintf(stderr, "Missing value for %s\n", arg);
                return -1;
            }
            if (!strcmp(arg, "--arch")) {
                options->architecture = name_index(!strcmp(argv[i], "68000") ? "m68k" : argv[i], architecture_names, ARCHITECTURE_COUNT);
                if (options->architecture < 0) goto invalid;
            } else if (!strcmp(arg, "--format")) {
                options->format = name_index(!strcmp(argv[i], "amiga") ? "hunk" : argv[i], format_names, FORMAT_COUNT);
                if (options->format < 0) goto invalid;
            } else if (!strcmp(arg, "--workdir")) options->workdir = argv[i];
            else if (!strcmp(arg, "--hex")) {
                if (options->hex || options->path) goto invalid;
                options->hex = argv[i];
            } else {
                if (options->hex || options->path) goto invalid;
                options->path = argv[i];
                if (!strcmp(arg, "--emulate")) options->format = 1;
            }
        } else if (!positional && arg[0] == '-') goto invalid;
        else {
            if (options->path || options->hex) goto invalid;
            options->path = arg;
        }
        continue;
    invalid:
        fprintf(stderr, "Invalid argument: %s (use --help)\n", arg);
        return -1;
    }
    if (options->hex && options->format) {
        fputs("--hex requires --format raw\n", stderr);
        return -1;
    }
    return 0;
}

/* Terminal text is always escaped ASCII, including guest output and paths in diagnostics. */
static size_t escaped_byte(unsigned char byte, char result[5])
{
    if (byte >= 32 && byte < 127) {
        result[0] = (char)byte;
        return 1;
    }
    if (byte == '\n' || byte == '\r' || byte == '\t') {
        result[0] = '\\';
        result[1] = byte == '\n' ? 'n' : byte == '\r' ? 'r' : 't';
        return 2;
    }
    snprintf(result, 5, "\\x%02X", (unsigned)byte);
    return 4;
}
static void status_text(emulator_ui *ui, const char *text)
{
    char safe[sizeof(ui->message)];
    size_t used = 0;
    if (!text) text = "";
    while (*text) {
        char piece[5];
        size_t count = escaped_byte((unsigned char)*text++, piece);
        if (count >= sizeof(safe) - used) break;
        memcpy(safe + used, piece, count);
        used += count;
    }
    safe[used] = 0;
    if (strcmp(safe, ui->message)) {
        memcpy(ui->message, safe, used + 1u);
        if (ui->status) (void)xxwidgets_widget_set_text(ui->status, ui->message);
    }
}
static void guest_output(void *context, int stream, const void *bytes, size_t size)
{
    emulator_ui *ui = context;
    const unsigned char *data = bytes;
    (void)stream;
    for (size_t i = 0; i < size; ++i) {
        char piece[5];
        size_t count = escaped_byte(data[i], piece);
        if (ui->output_size + count >= sizeof(ui->output_text)) {
            size_t remove = ui->output_size / 2u;
            memmove(ui->output_text, ui->output_text + remove, ui->output_size - remove);
            ui->output_size -= remove;
        }
        memcpy(ui->output_text + ui->output_size, piece, count);
        ui->output_size += count;
    }
    ui->output_text[ui->output_size] = 0;
    ui->output_dirty = 1;
}
static void provider_error(emulator_ui *ui, xxwidgets_status status)
{
    const char *message = ui->target && ui->target->ops->error_message ? ui->target->ops->error_message(ui->target->context) : NULL;
    status_text(ui, message && *message ? message : xxwidgets_status_string(status));
}
static void queue_action(emulator_ui *ui, int action)
{
    if (ui->action_count == ui->action_capacity) {
        size_t capacity = ui->action_capacity ? ui->action_capacity * 2u : 16u;
        int *actions;
        if (capacity < ui->action_capacity || capacity > SIZE_MAX / sizeof(*actions)) {
            ui->failed = 1;
            ui->running = 0;
            return;
        }
        actions = realloc(ui->actions, capacity * sizeof(*actions));
        if (!actions) {
            ui->failed = 1;
            ui->running = 0;
            return;
        }
        ui->actions = actions;
        ui->action_capacity = capacity;
    }
    ui->actions[ui->action_count++] = action;
}
static int next_action(emulator_ui *ui)
{
    int action;
    if (!ui->action_count) return 0;
    action = ui->actions[0];
    --ui->action_count;
    memmove(ui->actions, ui->actions + 1, ui->action_count * sizeof(*ui->actions));
    return action;
}
static char *control_text(xxwidgets_widget *widget)
{
    size_t size = 0;
    xxwidgets_status status = xxwidgets_widget_get_text(widget, NULL, 0, &size);
    if (status != XXWIDGETS_OK && status != XXWIDGETS_BUFFER_TOO_SMALL) return NULL;
    char *text = malloc(size ? size : 1);
    if (text && xxwidgets_widget_get_text(widget, text, size ? size : 1, NULL) != XXWIDGETS_OK) {
        free(text);
        return NULL;
    }
    return text;
}
static int selection(xxwidgets_widget *widget, int count)
{
    int selected = -1;
    if (xxwidgets_widget_get_value(widget, &selected) != XXWIDGETS_OK || selected < 0 || selected >= count) return -1;
    return selected;
}
static int set_choices(xxwidgets_widget *widget, const char *const *names, size_t count)
{
    wchar_t wide[FORMAT_COUNT][24];
    xx_str_w_s strings[FORMAT_COUNT] = {0};
    xx_meta_string records[FORMAT_COUNT] = {0};
    if (count > FORMAT_COUNT) return 0;
    for (size_t i = 0; i < count; ++i) {
        size_t length = strlen(names[i]);
        if (length >= 24) return 0;
        for (size_t j = 0; j <= length; ++j) wide[i][j] = (wchar_t)(unsigned char)names[i][j];
        strings[i].data = wide[i];
        strings[i].length = length;
        strings[i].capacity = length + 1;
        strings[i].is_view = 1;
        records[i].meta_string = &strings[i];
        records[i].var.type = XX_VAR_TYPE_UINT64;
        records[i].var.val.u64 = i;
    }
    return xxwidgets_combobox_set_records(widget, records, count) == XXWIDGETS_OK;
}

static void layout(emulator_ui *ui)
{
    xxwidgets_rect b;
    if (!ui->view || xxwidgets_widget_get_rect(ui->window, &b) != XXWIDGETS_OK) return;
    if (b.width < 78) b.width = 78;
    if (b.height < 22) b.height = 22;
    (void)xxwidgets_widget_set_rect(ui->hex, (xxwidgets_rect){5, 1, b.width - 19, 1});
    (void)xxwidgets_widget_set_rect(ui->load_hex, (xxwidgets_rect){b.width - 13, 1, 12, 1});
    (void)xxwidgets_widget_set_rect(ui->path, (xxwidgets_rect){5, 2, b.width - 33, 1});
    (void)xxwidgets_widget_set_rect(ui->browse, (xxwidgets_rect){b.width - 27, 2, 12, 1});
    (void)xxwidgets_widget_set_rect(ui->load_file, (xxwidgets_rect){b.width - 13, 2, 12, 1});
    (void)xxwidgets_widget_set_rect(ui->workdir, (xxwidgets_rect){9, 3, b.width - 10, 1});
    (void)xxwidgets_widget_set_rect(ui->quit, (xxwidgets_rect){b.width - 9, 4, 8, 1});
    (void)xxwidgets_debugger_set_rect(ui->view, (xxwidgets_rect){1, 6, b.width - 2, b.height - 9});
    (void)xxwidgets_widget_set_rect(ui->output, (xxwidgets_rect){1, b.height - 2, b.width - 2, 1});
    (void)xxwidgets_widget_set_rect(ui->status, (xxwidgets_rect){1, b.height - 1, b.width - 2, 1});
}

static int dos_image(const emulator_ui *ui)
{
    return xxemul_display_get_mode(cxe_engine(ui->session)) != 0xffu;
}

static void display_input(xxwidgets_widget *widget, const xxwidgets_display_input *input, void *context)
{
    emulator_ui *ui = context;
    (void)widget;
    if (dos_image(ui) && !cxe_halted(ui->session)) cxe_display_queue_input(ui->devices, input);
}

static void layout_display(emulator_ui *ui)
{
    int width, height;
    if (xxwidgets_window_get_client_size(ui->display_window, &width, &height) == XXWIDGETS_OK && width > 0 && height > 0) {
        (void)xxwidgets_widget_set_frame(ui->display_canvas, (xxwidgets_rect){0, 0, width, height});
    }
}

static xxwidgets_status prepare_display(emulator_ui *ui)
{
    xxwidgets_status status;
    if (ui->display_canvas) return XXWIDGETS_OK;
    ui->devices = xxemul_devices_create();
    if (!ui->devices) return XXWIDGETS_OUT_OF_MEMORY;
    xxwidgets_app_set_create_hidden(ui->app, 1);
    status = xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, "CXEmulator - DOS Display (Right Ctrl releases input)",
                                    (xxwidgets_rect){20, 4, 80, 30}, &ui->display_window);
    xxwidgets_app_set_create_hidden(ui->app, 0);
    if (status != XXWIDGETS_OK) goto failed;
    status = xxwidgets_widget_create(ui->app, ui->display_window, XXWIDGETS_CANVAS, "", (xxwidgets_rect){0, 0, 80, 30}, &ui->display_canvas);
    if (status != XXWIDGETS_OK) goto failed;
    status = xxwidgets_widget_set_frame(ui->display_window, (xxwidgets_rect){0, 0, XXEMUL_DISPLAY_WIDTH, XXEMUL_DISPLAY_HEIGHT});
    if (status != XXWIDGETS_OK) goto failed;
    layout_display(ui);
    xxwidgets_display_mode mode = XXWIDGETS_DISPLAY_DISABLED;
    if (xxwidgets_display_supports_mode(ui->display_canvas, XXWIDGETS_DISPLAY_RELATIVE)) mode = XXWIDGETS_DISPLAY_RELATIVE;
    else if (xxwidgets_display_supports_mode(ui->display_canvas, XXWIDGETS_DISPLAY_ABSOLUTE)) mode = XXWIDGETS_DISPLAY_ABSOLUTE;
    else if (xxwidgets_display_supports_mode(ui->display_canvas, XXWIDGETS_DISPLAY_KEYBOARD)) mode = XXWIDGETS_DISPLAY_KEYBOARD;
    uint32_t capabilities = XXEMUL_DEVICE_VIDEO;
    if (mode != XXWIDGETS_DISPLAY_DISABLED) {
        xxwidgets_display_config capture = {.on_input = display_input, .user_data = ui, .mode = mode, .capture_on_click = 1};
        status = xxwidgets_display_configure(ui->display_canvas, &capture);
        if (status != XXWIDGETS_OK) goto failed;
        capabilities |= XXEMUL_DEVICE_KEYBOARD;
        if (mode == XXWIDGETS_DISPLAY_RELATIVE) capabilities |= XXEMUL_DEVICE_MOUSE_RELATIVE;
        if (mode == XXWIDGETS_DISPLAY_ABSOLUTE) capabilities |= XXEMUL_DEVICE_MOUSE_ABSOLUTE;
    }
    xxemul_devices_set_caps(ui->devices, capabilities);
    return XXWIDGETS_OK;

failed:
    if (ui->display_window) (void)xxwidgets_widget_destroy(ui->display_window);
    ui->display_window = ui->display_canvas = NULL;
    xxemul_devices_destroy(ui->devices);
    ui->devices = NULL;
    return status;
}

static xxwidgets_status show_display(emulator_ui *ui)
{
    if (!ui->display_button || !dos_image(ui)) return XXWIDGETS_UNAVAILABLE;
    xxwidgets_status status = prepare_display(ui);
    if (status != XXWIDGETS_OK) return status;
    const uint32_t caps = xxemul_devices_get_caps(ui->devices);
    if (xxemul_dos_set_mouse_enabled(cxe_engine(ui->session), (caps & (XXEMUL_DEVICE_MOUSE_RELATIVE | XXEMUL_DEVICE_MOUSE_ABSOLUTE)) != 0) != XXEMUL_STATUS_OK) {
        return XXWIDGETS_PLATFORM_ERROR;
    }
    if (!ui->smoke) status = xxwidgets_widget_set_visible(ui->display_window, 1);
    ui->display_open = status == XXWIDGETS_OK;
    return status;
}

static void close_display(emulator_ui *ui)
{
    if (!ui->display_open) return;
    (void)xxwidgets_display_capture(ui->display_canvas, 0);
    (void)xxwidgets_widget_set_visible(ui->display_window, 0);
    ui->display_open = 0;
}

static int update_display(emulator_ui *ui)
{
    if (!ui->display_open || !dos_image(ui)) return 1;
    if (ui->display_layout_pending) {
        ui->display_layout_pending = 0;
        layout_display(ui);
    }
    xxemul_video_frame frame;
    if (xxemul_dos_publish_video(cxe_engine(ui->session), ui->devices) != XXEMUL_STATUS_OK || !xxemul_devices_get_frame(ui->devices, &frame)) return 0;
    if (frame.generation == ui->display_generation) return 1;
    unsigned width, height;
    if (xxemul_video_frame_output_size(&frame, &width, &height) != XXEMUL_STATUS_OK) return 0;
    const size_t count = (size_t)width * height;
    if (ui->display_capacity < count) {
        uint32_t *pixels = realloc(ui->display_pixels, count * sizeof(*pixels));
        if (!pixels) return 0;
        ui->display_pixels = pixels;
        ui->display_capacity = count;
    }
    if (xxemul_video_render_argb(&frame, ui->display_pixels, width, NULL, NULL) != XXEMUL_STATUS_OK) return 0;
    for (size_t i = 0; i < count; ++i) {
        const uint32_t argb = ui->display_pixels[i];
        ui->display_pixels[i] = (argb << 8u) | (argb >> 24u);
    }
    if (xxwidgets_display_set_frame(ui->display_canvas, width, height, frame.aspect_width, frame.aspect_height, ui->display_pixels) != XXWIDGETS_OK) return 0;
    ui->display_generation = frame.generation;
    return 1;
}

static void pump_dos_input(emulator_ui *ui)
{
    if (!ui->devices || !dos_image(ui)) return;
    int typed = 0;
    xxemul_input_event event;
    while (xxemul_devices_peek_input(ui->devices, &event)) {
        const xxemul_status status = xxemul_dos_device_input(cxe_engine(ui->session), &event);
        if (status == XXEMUL_STATUS_LIMIT_REACHED) break;
        (void)xxemul_devices_pop_input(ui->devices, &event);
        if (status == XXEMUL_STATUS_OK && (event.type == XXEMUL_INPUT_TEXT || (event.type == XXEMUL_INPUT_KEY && event.pressed))) typed = 1;
    }
    if (typed && ui->dos_waiting && xxwidgets_debugger_session_resume(ui->target, 0) == XXWIDGETS_OK) {
        ui->dos_waiting = 0;
        ui->refresh = 1;
        status_text(ui, "Running. Right Ctrl releases input.");
    }
}
static int terminal_available(void)
{
#ifdef _WIN32
    DWORD input, output;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &input) && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &output);
#else
    const char *term = getenv("TERM");
    return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && (!term || strcmp(term, "dumb"));
#endif
}
static void terminal_size(int *columns, int *rows)
{
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        *columns = info.srWindow.Right - info.srWindow.Left + 1;
        *rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    }
#else
    struct winsize size;
    if (!ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) && size.ws_col && size.ws_row) {
        *columns = size.ws_col;
        *rows = size.ws_row;
    }
#endif
}
static void terminal_resize(emulator_ui *ui)
{
    int columns = 120, rows = 42;
    xxwidgets_rect rect;
    terminal_size(&columns, &rows);
    if (columns < 80 || rows < 24) return;
    if (xxwidgets_widget_get_rect(ui->window, &rect) == XXWIDGETS_OK && (rect.width != columns - 2 || rect.height != rows - 2)) {
        (void)xxwidgets_widget_set_rect(ui->window, (xxwidgets_rect){0, 0, columns - 2, rows - 2});
        ui->layout_pending = 1;
    }
}
static void event_handler(xxwidgets_app *app, const xxwidgets_event *event, void *context)
{
    emulator_ui *ui = context;
    (void)app;
    if (ui->display_window && event->widget == ui->display_window) {
        if (event->type == XXWIDGETS_EVENT_CLOSE) queue_action(ui, ACTION_DISPLAY_HIDE);
        if (event->type == XXWIDGETS_EVENT_RESIZE) ui->display_layout_pending = 1;
        return;
    }
    if (event->type == XXWIDGETS_EVENT_CLOSE && event->widget == ui->window) {
        queue_action(ui, ACTION_QUIT);
        return;
    }
    if (event->type == XXWIDGETS_EVENT_RESIZE && event->widget == ui->window) {
        ui->layout_pending = 1;
        return;
    }
    if (!ui->view) return;
    if (event->type == XXWIDGETS_EVENT_DRAG) {
        (void)xxwidgets_debugger_handle_event(ui->view, event);
        return;
    }
    if (event->type == XXWIDGETS_EVENT_CHANGE || event->type == XXWIDGETS_EVENT_CLICK)
        for (unsigned pane = 0; pane < 4; ++pane)
            if (event->widget == ui->visibility[pane]) {
                queue_action(ui, ACTION_VISIBILITY + (int)pane);
                return;
            }
    if (event->type == XXWIDGETS_EVENT_SHORTCUT && event->widget == ui->window) queue_action(ui, event->value);
    else if (event->type == XXWIDGETS_EVENT_CLICK) {
        if (event->widget == ui->load_hex) queue_action(ui, ACTION_LOAD_HEX);
        else if (event->widget == ui->load_file) queue_action(ui, ACTION_LOAD_FILE);
        else if (event->widget == ui->browse) queue_action(ui, ACTION_BROWSE);
        else if (event->widget == ui->step) queue_action(ui, ACTION_STEP);
        else if (event->widget == ui->run) queue_action(ui, ACTION_RUN);
        else if (event->widget == ui->pause) queue_action(ui, ACTION_PAUSE);
        else if (event->widget == ui->breakpoint) queue_action(ui, ACTION_BREAKPOINT);
        else if (event->widget == ui->reset) queue_action(ui, ACTION_RESET);
        else if (event->widget == ui->display_button) queue_action(ui, ACTION_DISPLAY);
        else if (event->widget == ui->quit) queue_action(ui, ACTION_QUIT);
    } else if (event->type == XXWIDGETS_EVENT_ACTIVATE) {
        if (event->widget == ui->hex) queue_action(ui, ACTION_LOAD_HEX);
        else if (event->widget == ui->path) queue_action(ui, ACTION_LOAD_FILE);
    }
}

/* Loads are prepared independently, so a failed load keeps the old CPU,
 * logical breakpoints and borrowed adapter valid. */
static int load_candidate(emulator_ui *ui, int action)
{
    cxe_session *candidate = cxe_create();
    xxwidgets_debugger_xxemul *adapter = NULL;
    int ok = 0;
    char *input = NULL, *workdir = NULL;
    if (!candidate) {
        status_text(ui, "Out of memory");
        return 0;
    }
    cxe_set_output(candidate, guest_output, ui);
    if (action == ACTION_RESET) ok = cxe_reload(candidate, ui->session);
    else {
        int arch = selection(ui->architecture, ARCHITECTURE_COUNT), format = selection(ui->format, FORMAT_COUNT);
        input = control_text(action == ACTION_LOAD_HEX ? ui->hex : ui->path);
        workdir = control_text(ui->workdir);
        if (input && workdir && arch >= 0 && format >= 0) {
            if (action == ACTION_LOAD_HEX) ok = cxe_load_hex(candidate, architecture_names[arch], input);
            else if (!format) {
                const char *detected = cxe_detect_image_format(input);
                ok = detected ? cxe_load_image(candidate, detected, input, workdir) : cxe_load_file(candidate, architecture_names[arch], input);
            } else ok = cxe_load_image(candidate, format_names[format], input, workdir);
        }
    }
    free(input);
    free(workdir);
    if (!ok) {
        status_text(ui, *cxe_error(candidate) ? cxe_error(candidate) : "Cannot read load options");
        cxe_destroy(candidate);
        return 0;
    }
    xxwidgets_status status = xxwidgets_debugger_xxemul_create(cxe_engine(candidate), cxe_image_loaded(candidate) ? 1000 : 1, &adapter);
    if (status != XXWIDGETS_OK) {
        status_text(ui, xxwidgets_status_string(status));
        cxe_destroy(candidate);
        return 0;
    }
    close_display(ui);
    if (ui->devices) xxemul_devices_reset_input(ui->devices);
    ui->display_generation = 0;
    ui->dos_run = ui->dos_waiting = 0;
    xxwidgets_debugger_xxemul_destroy(ui->adapter);
    cxe_destroy(ui->session);
    ui->session = candidate;
    ui->adapter = adapter;
    ui->target = xxwidgets_debugger_xxemul_session(adapter);
    ui->output_size = 0;
    ui->output_text[0] = 0;
    ui->output_dirty = 1;
    ui->refresh = 1;
    (void)xxwidgets_debugger_clear(ui->view);
    status_text(ui, action == ACTION_RESET ? "Reset. F7: step | F5: run" : "Loaded. F7: step | F5: run | F9: breakpoint at PC");
    if (ui->display_button) {
        const int show = dos_image(ui);
        (void)xxwidgets_widget_set_enabled(ui->display_button, show);
        (void)xxwidgets_widget_set_visible(ui->display_button, show);
        if (show) {
            status = show_display(ui);
            if (status != XXWIDGETS_OK) status_text(ui, xxwidgets_status_string(status));
        }
    }
    return 1;
}
static int ready(emulator_ui *ui)
{
    int result = cxe_prepare_instruction(ui->session);
    if (result != 1) status_text(ui, result == 2 ? "End of execution. Reset to start again." : cxe_error(ui->session));
    return result;
}
static int perform_action(emulator_ui *ui, int action)
{
    xxwidgets_status status = XXWIDGETS_OK;
    xxwidgets_debugger_session_state state = XXWIDGETS_DEBUGGER_SESSION_EMPTY;
    if (action == ACTION_QUIT) {
        ui->running = 0;
        return 1;
    }
    if (action == ACTION_DISPLAY_HIDE) {
        close_display(ui);
        return 1;
    }
    if (action == ACTION_DISPLAY) {
        status = show_display(ui);
        if (status != XXWIDGETS_OK) status_text(ui, xxwidgets_status_string(status));
        return status == XXWIDGETS_OK;
    }
    if (action >= ACTION_VISIBILITY && action < ACTION_VISIBILITY + 4) {
        unsigned pane = (unsigned)(action - ACTION_VISIBILITY);
        int visible;
        status = xxwidgets_widget_get_value(ui->visibility[pane], &visible);
        if (status == XXWIDGETS_OK) status = xxwidgets_debugger_set_panel_visible(ui->view, (xxwidgets_debugger_control_id)pane, visible);
        if (status != XXWIDGETS_OK) status_text(ui, xxwidgets_status_string(status));
        ui->refresh = 1;
        return status == XXWIDGETS_OK;
    }
    if (action == ACTION_BROWSE) {
        char *path = NULL;
        int accepted = 0;
        if (!xxwidgets_file_dialog_available(ui->app)) {
            status_text(ui, "Enter a path in File and select its format, then Load file.");
            (void)xxwidgets_widget_focus(ui->path);
            return 1;
        }
        status = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN, "Open executable or raw code", NULL, &path, &accepted);
        if (status != XXWIDGETS_OK) {
            status_text(ui, xxwidgets_status_string(status));
            free(path);
            return 0;
        }
        if (!accepted) {
            free(path);
            return 1;
        }
        status = xxwidgets_widget_set_text(ui->path, path);
        free(path);
        if (status != XXWIDGETS_OK) {
            status_text(ui, xxwidgets_status_string(status));
            return 0;
        }
        action = ACTION_LOAD_FILE;
    }
    if (action == ACTION_LOAD_HEX || action == ACTION_LOAD_FILE || action == ACTION_RESET) return load_candidate(ui, action);
    if (!ui->target) {
        status_text(ui, "Load a program first");
        return 0;
    }
    status = xxwidgets_debugger_session_get_state(ui->target, &state);
    if (status != XXWIDGETS_OK) {
        provider_error(ui, status);
        return 0;
    }
    if (action == ACTION_PAUSE) {
        ui->dos_run = ui->dos_waiting = 0;
        if (ui->display_open) (void)xxwidgets_display_capture(ui->display_canvas, 0);
        status = xxwidgets_debugger_session_interrupt(ui->target);
        if (status == XXWIDGETS_OK) status_text(ui, "Paused.");
    } else if (state != XXWIDGETS_DEBUGGER_SESSION_STOPPED) {
        status_text(ui, state == XXWIDGETS_DEBUGGER_SESSION_RUNNING ? "Pause execution first." : "Execution finished. Reset to start again.");
        return 0;
    } else if (action == ACTION_STEP || action == ACTION_RUN) {
        ui->dos_waiting = 0;
        pump_dos_input(ui);
        int available = ready(ui);
        if (available != 1) {
            ui->refresh = 1;
            return available == 2;
        }
        status = action == ACTION_STEP ? xxwidgets_debugger_session_step(ui->target, 0) : xxwidgets_debugger_session_resume(ui->target, 0);
        ui->dos_run = action == ACTION_RUN && status == XXWIDGETS_OK && dos_image(ui);
        if (status == XXWIDGETS_OK) status_text(ui, action == ACTION_STEP ? "Executed one instruction." : "Running. F6: pause");
    } else if (action == ACTION_BREAKPOINT) {
        xxwidgets_debugger_target target;
        size_t count = 0;
        uint64_t id = 0;
        xxwidgets_debugger_session_breakpoint *items = NULL;
        status = xxwidgets_debugger_session_get_target(ui->target, 0, &target);
        if (status == XXWIDGETS_OK) status = xxwidgets_debugger_session_list_breakpoints(ui->target, NULL, 0, &count);
        if (status == XXWIDGETS_OK && count) {
            if (count > 4096) status = XXWIDGETS_UNAVAILABLE;
            else {
                items = calloc(count, sizeof(*items));
                if (!items) status = XXWIDGETS_OUT_OF_MEMORY;
            }
            if (status == XXWIDGETS_OK) status = xxwidgets_debugger_session_list_breakpoints(ui->target, items, count, &count);
        }
        if (status == XXWIDGETS_OK) {
            for (size_t i = 0; i < count; ++i)
                if (items[i].address == target.pc) {
                    id = items[i].id;
                    break;
                }
            if (id) {
                status = xxwidgets_debugger_session_remove_breakpoint(ui->target, id);
                if (status == XXWIDGETS_OK) status_text(ui, "Breakpoint removed.");
            } else {
                status = xxwidgets_debugger_session_set_breakpoint(ui->target, target.pc, &id);
                if (status == XXWIDGETS_OK) status_text(ui, "Breakpoint set at PC.");
            }
        }
        free(items);
    }
    if (status != XXWIDGETS_OK) provider_error(ui, status);
    ui->refresh = 1;
    return status == XXWIDGETS_OK;
}

static int pump_execution(emulator_ui *ui)
{
    if (!ui->target) return 1;
    for (unsigned slice = 0; slice < (cxe_image_loaded(ui->session) ? 1u : 1000u); ++slice) {
        xxwidgets_debugger_session_state state;
        xxwidgets_debugger_session_event event;
        xxwidgets_status status = xxwidgets_debugger_session_get_state(ui->target, &state);
        if (status != XXWIDGETS_OK) {
            provider_error(ui, status);
            return 0;
        }
        if (state == XXWIDGETS_DEBUGGER_SESSION_RUNNING && !cxe_image_loaded(ui->session)) {
            int available = cxe_prepare_instruction(ui->session);
            if (available != 1) {
                char message[256];
                snprintf(message, sizeof(message), "%s", available == 2 ? "End of loaded raw code. Reset to start again." : cxe_error(ui->session));
                status = xxwidgets_debugger_session_interrupt(ui->target);
                if (status == XXWIDGETS_OK) status = xxwidgets_debugger_session_poll(ui->target, 0, &event);
                status_text(ui, message);
                ui->refresh = 1;
                return status == XXWIDGETS_OK;
            }
        }
        status = xxwidgets_debugger_session_poll(ui->target, 0, &event);
        if (status != XXWIDGETS_OK) {
            provider_error(ui, status);
            ui->refresh = 1;
            return 0;
        }
        if (event.kind != XXWIDGETS_DEBUGGER_EVENT_NONE) {
            if (event.backend_kind == XXEMUL_STATUS_INPUT_REQUIRED && ui->devices && dos_image(ui)) {
                ui->dos_waiting = ui->dos_run;
                status_text(ui, ui->dos_waiting ? "Waiting for DOS keyboard input." : "Waiting for DOS keyboard input. Press F7 after typing.");
            } else if (event.backend_kind != XXEMUL_STATUS_OK && event.backend_kind != XXEMUL_STATUS_BREAKPOINT && event.backend_kind != XXEMUL_STATUS_HALTED)
                provider_error(ui, XXWIDGETS_UNAVAILABLE);
            else if (event.backend_kind == XXEMUL_STATUS_HALTED) {
                char text[96];
                if (cxe_image_loaded(ui->session)) snprintf(text, sizeof(text), "Finished. Guest exit code: %d", event.exit_code);
                else snprintf(text, sizeof(text), "Execution halted. Reset to start again.");
                status_text(ui, text);
            } else if (event.breakpoint_id) status_text(ui, "Breakpoint hit. F7: step | F5: continue");
            if (event.backend_kind != XXEMUL_STATUS_INPUT_REQUIRED) {
                ui->dos_run = ui->dos_waiting = 0;
                if (ui->display_open) (void)xxwidgets_display_capture(ui->display_canvas, 0);
            }
            ui->refresh = 1;
            return 1;
        }
        if (state != XXWIDGETS_DEBUGGER_SESSION_RUNNING) break;
    }
    return 1;
}
static int refresh_view(emulator_ui *ui)
{
    xxwidgets_debugger_session_state state = XXWIDGETS_DEBUGGER_SESSION_EMPTY;
    xxwidgets_debugger_target target;
    xxwidgets_debugger_refresh_options options = {0};
    xxwidgets_debugger_session_error error;
    xxwidgets_status status;
    int empty_disasm = 0;
    if (!ui->refresh) return 1;
    ui->refresh = 0;
    if (ui->target) {
        status = xxwidgets_debugger_session_get_state(ui->target, &state);
        if (status != XXWIDGETS_OK) {
            provider_error(ui, status);
            return 0;
        }
    }
    int stopped = state == XXWIDGETS_DEBUGGER_SESSION_STOPPED;
    int runnable = stopped && !cxe_halted(ui->session);
    (void)xxwidgets_widget_set_enabled(ui->step, runnable);
    (void)xxwidgets_widget_set_enabled(ui->run, runnable);
    (void)xxwidgets_widget_set_enabled(ui->pause, state == XXWIDGETS_DEBUGGER_SESSION_RUNNING);
    (void)xxwidgets_widget_set_enabled(ui->breakpoint, stopped);
    (void)xxwidgets_widget_set_enabled(ui->reset, ui->target != NULL);
    if (!ui->target || state == XXWIDGETS_DEBUGGER_SESSION_RUNNING) return 1;
    status = xxwidgets_debugger_session_get_target(ui->target, 0, &target);
    if (status != XXWIDGETS_OK) {
        provider_error(ui, status);
        return 0;
    }
    options.instruction_count = 16;
    options.memory_size = 128;
    options.stack_count = 4;
    uint64_t base = xxemul_get_region_address(cxe_engine(ui->session));
    size_t size = xxemul_get_region_size(cxe_engine(ui->session));
    size_t word = xxwidgets_debugger_arch_word_size(target.cpu.arch);
    if (target.sp >= base && target.sp - base <= size) {
        uint64_t remaining = size - (target.sp - base);
        if (remaining < word * 4u) {
            size_t preceding = target.sp - base < word * 4u ? (size_t)(target.sp - base) : word * 4u;
            options.has_stack_address = 1;
            options.stack_address = target.sp - preceding;
            options.stack_count = (preceding + (size_t)remaining) / word;
            if (!options.stack_count) options.stack_count = 1;
            if (options.stack_count > 8) options.stack_count = 8;
        }
    }
    if (!cxe_image_loaded(ui->session)) {
        size_t count = 0, code = cxe_code_size(ui->session);
        uint64_t at = target.pc;
        char instruction[256];
        uint32_t length;
        while (at < code && count < 16 && xxwidgets_debugger_session_disassemble(ui->target, 0, at, instruction, sizeof(instruction), &length) == XXWIDGETS_OK &&
               length <= code - at) {
            ++count;
            at += length;
        }
        options.instruction_count = count ? count : 1;
        empty_disasm = !count;
        options.has_memory_address = 1;
        options.memory_address = 0;
        options.memory_size = code < 128 ? code : 128;
    }
    status = xxwidgets_debugger_refresh_session(ui->view, ui->target, 0, &options, &error);
    if (empty_disasm) {
        (void)xxwidgets_debugger_set_disassembly(ui->view, NULL, 0);
        (void)xxwidgets_debugger_set_pane_status(ui->view, XXWIDGETS_DEBUGGER_CONTROL_DISASM, "end of loaded code");
    }
    /* Provider read errors are already visible on the affected pane heading.
     * Keep the action/stop diagnostic until the next explicit action. */
    if (status != XXWIDGETS_OK && status != error.status) {
        status_text(ui, xxwidgets_status_string(status));
        return 0;
    }
    return 1;
}
static int tick(emulator_ui *ui)
{
    if (ui->layout_pending) {
        ui->layout_pending = 0;
        layout(ui);
    }
    pump_dos_input(ui);
    if (!pump_execution(ui) || !refresh_view(ui)) return 0;
    if (!update_display(ui)) {
        status_text(ui, "Cannot update the DOS display.");
        return 0;
    }
    if (ui->output_dirty) {
        char text[800];
        snprintf(text, sizeof(text), "Output: %s", ui->output_text);
        if (xxwidgets_widget_set_text(ui->output, text) != XXWIDGETS_OK) return 0;
        ui->output_dirty = 0;
    }
    return 1;
}
static int smoke_test(emulator_ui *ui, int demo)
{
    xxwidgets_debugger_target initial, reset;
    xxwidgets_debugger_session_state state;
    if (!ui->target || xxwidgets_debugger_session_get_target(ui->target, 0, &initial) != XXWIDGETS_OK ||
        !xxwidgets_debugger_registers_count(xxwidgets_debugger_control(ui->view, XXWIDGETS_DEBUGGER_CONTROL_REGISTERS)))
        return 0;
    if (!perform_action(ui, ACTION_STEP) || !tick(ui) || !perform_action(ui, ACTION_RUN)) return 0;
    for (unsigned i = 0; i < 1000; ++i) {
        if (!tick(ui) || xxwidgets_debugger_session_get_state(ui->target, &state) != XXWIDGETS_OK) return 0;
        if (state != XXWIDGETS_DEBUGGER_SESSION_RUNNING) break;
    }
    if (demo && !cxe_halted(ui->session)) return 0;
    if (ui->display_button && dos_image(ui) && !ui->display_generation) return 0;
    if (!perform_action(ui, ACTION_RESET) || !tick(ui) || xxwidgets_debugger_session_get_target(ui->target, 0, &reset) != XXWIDGETS_OK) return 0;
    return initial.pc == reset.pc && initial.sp == reset.sp && !memcmp(&initial.cpu, &reset.cpu, sizeof(initial.cpu));
}

int cxemulator_ui_run(int argc, char **argv, xxwidgets_backend backend)
{
    ui_options options;
    int parsed = parse_options(argc, argv, &options);
    if (parsed) return parsed > 0 ? 0 : 2;
    int demo = !options.path && !options.hex && (options.architecture == 1 || options.smoke) && !options.format;
    if (demo) {
        options.hex = DEMO_HEX;
        options.architecture = 1;
    }
    int columns = 120, rows = 42;
    if (backend == XXWIDGETS_BACKEND_TUI) {
        if (!terminal_available()) {
            fputs("CXEmulator TUI requires an interactive terminal.\n", stderr);
            return 1;
        }
        terminal_size(&columns, &rows);
        if (columns < 80 || rows < 24) {
            fputs("CXEmulator TUI requires at least 80x24.\n", stderr);
            return 1;
        }
    }
    emulator_ui ui = {0};
    ui.running = 1;
    ui.refresh = 1;
    ui.smoke = options.smoke;
    ui.session = cxe_create();
    if (!ui.session) return 1;
    int exit_code = 1;
    xxwidgets_config config = {backend, event_handler, &ui};
    xxwidgets_status result = xxwidgets_app_create(&config, &ui.app);
    if (result != XXWIDGETS_OK) goto cleanup;
    result = xxwidgets_widget_create(ui.app, NULL, XXWIDGETS_WINDOW, "CXEmulator - Debugger", (xxwidgets_rect){0, 0, columns - 2, rows - 2}, &ui.window);
    if (result != XXWIDGETS_OK) goto cleanup;
    if (options.smoke) (void)xxwidgets_widget_set_visible(ui.window, 0);
    (void)xxwidgets_window_set_minimum_size(ui.window, 78, 22);
    xxwidgets_widget *label = NULL;
#define CONTROL(member, kind, text, x, y, w)                                                                       \
    do {                                                                                                           \
        result = xxwidgets_widget_create(ui.app, ui.window, kind, text, (xxwidgets_rect){x, y, w, 1}, &ui.member); \
        if (result != XXWIDGETS_OK) goto cleanup;                                                                  \
    } while (0)
#define LABEL(text, x, y, w)                                                                                              \
    do {                                                                                                                  \
        result = xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_LABEL, text, (xxwidgets_rect){x, y, w, 1}, &label); \
        if (result != XXWIDGETS_OK) goto cleanup;                                                                         \
    } while (0)
    LABEL("Arch", 1, 0, 4);
    CONTROL(architecture, XXWIDGETS_COMBOBOX, "", 5, 0, 13);
    LABEL("Format", 20, 0, 6);
    CONTROL(format, XXWIDGETS_COMBOBOX, "", 27, 0, 12);
    LABEL("F7 step / F5 run / F6 pause / F9 BP", 41, 0, 35);
    LABEL("Hex", 1, 1, 4);
    CONTROL(hex, XXWIDGETS_EDIT, options.hex ? options.hex : "", 5, 1, 90);
    CONTROL(load_hex, XXWIDGETS_BUTTON, "Load hex", 100, 1, 12);
    LABEL("File", 1, 2, 4);
    CONTROL(path, XXWIDGETS_EDIT, options.path ? options.path : "", 5, 2, 80);
    CONTROL(browse, XXWIDGETS_BUTTON, "Browse", 86, 2, 12);
    CONTROL(load_file, XXWIDGETS_BUTTON, "Load file", 100, 2, 12);
    LABEL("Workdir", 1, 3, 7);
    CONTROL(workdir, XXWIDGETS_EDIT, options.workdir, 9, 3, 102);
    CONTROL(step, XXWIDGETS_BUTTON, "Step F7", 1, 4, 9);
    CONTROL(run, XXWIDGETS_BUTTON, "Run F5", 11, 4, 8);
    CONTROL(pause, XXWIDGETS_BUTTON, "Pause F6", 20, 4, 10);
    CONTROL(breakpoint, XXWIDGETS_BUTTON, "BP at PC F9", 31, 4, 13);
    CONTROL(reset, XXWIDGETS_BUTTON, "Reset", 45, 4, 9);
    if (backend == XXWIDGETS_BACKEND_NATIVE) {
        CONTROL(display_button, XXWIDGETS_BUTTON, "Display", 55, 4, 10);
        (void)xxwidgets_widget_set_enabled(ui.display_button, 0);
        (void)xxwidgets_widget_set_visible(ui.display_button, 0);
    }
    CONTROL(quit, XXWIDGETS_BUTTON, "Quit", 103, 4, 8);
    CONTROL(output, XXWIDGETS_LABEL, "Output:", 1, 38, 110);
    CONTROL(status, XXWIDGETS_LABEL, "Load code or an executable to begin.", 1, 39, 110);
#undef LABEL
#undef CONTROL
    if (!set_choices(ui.architecture, architecture_names, ARCHITECTURE_COUNT) || !set_choices(ui.format, format_names, FORMAT_COUNT)) {
        result = XXWIDGETS_PLATFORM_ERROR;
        goto cleanup;
    }
    result = xxwidgets_widget_set_value(ui.architecture, options.architecture);
    if (result != XXWIDGETS_OK) goto cleanup;
    result = xxwidgets_widget_set_value(ui.format, options.format);
    if (result != XXWIDGETS_OK) goto cleanup;
    result = xxwidgets_debugger_create(ui.window, (xxwidgets_rect){1, 6, columns - 4, rows - 11}, &ui.view);
    if (result != XXWIDGETS_OK) goto cleanup;
    const char *pane_names[] = {"Disasm", "Registers", "Hex", "Stack"};
    for (unsigned pane = 0; pane < 4; ++pane) {
        result = xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_CHECKBOX, pane_names[pane], (xxwidgets_rect){1 + (int)pane * 16, 5, 15, 1}, &ui.visibility[pane]);
        if (result != XXWIDGETS_OK) goto cleanup;
        result = xxwidgets_widget_set_value(ui.visibility[pane], 1);
        if (result != XXWIDGETS_OK) goto cleanup;
    }
    const xxwidgets_shortcut shortcuts[] = {{"F7", ACTION_STEP},       {"F5", ACTION_RUN},       {"F6", ACTION_PAUSE},   {"F9", ACTION_BREAKPOINT},
                                            {"Ctrl+O", ACTION_BROWSE}, {"Ctrl+R", ACTION_RESET}, {"Ctrl+Q", ACTION_QUIT}};
    result = xxwidgets_window_set_shortcuts(ui.window, shortcuts, sizeof(shortcuts) / sizeof(*shortcuts));
    if (result != XXWIDGETS_OK) goto cleanup;
    layout(&ui);
    if (options.path || options.hex) {
        if (!perform_action(&ui, options.path ? ACTION_LOAD_FILE : ACTION_LOAD_HEX) && options.smoke) goto cleanup;
    }
    if (!tick(&ui)) goto cleanup;
    if (options.smoke) {
        exit_code = smoke_test(&ui, demo) ? 0 : 1;
        goto cleanup;
    }
    (void)xxwidgets_widget_focus(ui.target ? ui.step : ui.hex);
    exit_code = 0;
    while (ui.running) {
        if (backend == XXWIDGETS_BACKEND_TUI) terminal_resize(&ui);
        result = xxwidgets_app_poll(ui.app, 16);
        if (result != XXWIDGETS_OK) {
            exit_code = 1;
            break;
        }
        while (ui.running && ui.action_count) {
            (void)perform_action(&ui, next_action(&ui));
            /* Consume synchronous stop events before another queued command. */
            if (!tick(&ui)) {
                ui.failed = 1;
                ui.running = 0;
            }
        }
        if (ui.running && !tick(&ui)) {
            ui.failed = 1;
            ui.running = 0;
        }
    }
    if (ui.failed) exit_code = 1;
cleanup:
    if (result != XXWIDGETS_OK) fprintf(stderr, "CXEmulator: %s\n", xxwidgets_status_string(result));
    if (options.smoke && exit_code) fprintf(stderr, "CXEmulator UI smoke failed: %s\n", ui.message);
    if (ui.display_window) (void)xxwidgets_widget_destroy(ui.display_window);
    xxemul_devices_destroy(ui.devices);
    free(ui.display_pixels);
    xxwidgets_debugger_xxemul_destroy(ui.adapter);
    cxe_destroy(ui.session);
    if (ui.view) (void)xxwidgets_debugger_destroy(ui.view);
    if (ui.window) (void)xxwidgets_widget_destroy(ui.window);
    if (ui.app) (void)xxwidgets_app_destroy(ui.app);
    free(ui.actions);
    if (options.smoke && !exit_code) printf("CXEmulator %s smoke: load, step, run, reset passed\n", backend == XXWIDGETS_BACKEND_TUI ? "TUI" : "GUI");
    return exit_code;
}

#ifdef _WIN32
int cxemulator_ui_windows_arguments(int *argc, char ***argv)
{
    int count = 0;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!wide) return 0;
    char **values = calloc((size_t)count + 1, sizeof(*values));
    if (!values) {
        LocalFree(wide);
        return 0;
    }
    for (int i = 0; i < count; ++i) {
        int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, NULL, 0, NULL, NULL);
        if (!size || !(values[i] = malloc((size_t)size)) || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, values[i], size, NULL, NULL)) {
            cxemulator_ui_free_arguments(count, values);
            LocalFree(wide);
            return 0;
        }
    }
    LocalFree(wide);
    *argc = count;
    *argv = values;
    return 1;
}

void cxemulator_ui_free_arguments(int argc, char **argv)
{
    if (!argv) return;
    for (int i = 0; i < argc; ++i) free(argv[i]);
    free(argv);
}
#endif
