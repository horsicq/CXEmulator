#ifndef CX_RETRO_GUEST_MACHINE_H
#define CX_RETRO_GUEST_MACHINE_H

#include <stddef.h>
#include <stdint.h>
#include <xxemul/xxemul_devices.h>
#ifdef CX_NATIVE_WIN16
#include <xxemul/xxemul_win16.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

enum { GUEST_VGA_WIDTH = 640, GUEST_VGA_HEIGHT = 480 };
#ifdef CX_RETRO_DOS
enum { GUEST_DOS_AUDIO_CLOCKS_PER_INSTRUCTION = 3 };
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WIN16)
enum { GUEST_DOS_FIRST_MOUNT = 'D', GUEST_DOS_LAST_MOUNT = 'Z' };
#endif

typedef struct guest_machine guest_machine;

#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_LINUX) || \
    defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_OS2)
#define CX_RETRO_DEBUG_TARGET 1
#endif

typedef struct guest_options {
    const char *path;
    const char *workdir;
    const char *format;
    int enable_display;
    int argc;
    const char *const *argv;
#ifdef CX_NATIVE_WINDOWS
    const char *registry_file;
    const char *native_dlls[16];
    size_t native_dll_count;
    int registry_in_memory;
    int administrator;
    int native_amd64;
#endif
#ifdef CX_NATIVE_WIN16
    xxemul_win16_profile win16_profile;
#endif
#ifdef CX_NATIVE_ANDROID
    const char *entry;
    const char *native_abi;
    const char *resource_locale;
    float resource_density;
    int smoke_test;
    /* Optional observer called before each native JNI instruction (--trace). */
    void (*native_trace)(void *context, xxemul *cpu);
    void *native_trace_context;
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WIN16)
    const char *mounts[GUEST_DOS_LAST_MOUNT - GUEST_DOS_FIRST_MOUNT + 1];
#endif
#ifdef CX_RETRO_DOS
#define GUEST_MAX_FLOPPY_MEDIA 16u
    const char *floppies[2][GUEST_MAX_FLOPPY_MEDIA];
    size_t floppy_count[2];
    uint32_t load_address;
    uint32_t dpmi_memory_mib;
    int no_8087;
    int enable_pointer;
    int enable_audio;
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_OS2)
    const char *environment[32];
    size_t environment_count;
#endif
} guest_options;

typedef void (*guest_output)(void *context, int stream, const void *bytes, size_t size);

typedef enum guest_result {
    GUEST_RUNNING,
    GUEST_WAITING,
    GUEST_EXITED,
    GUEST_FAILED
} guest_result;

guest_machine *guest_open(const guest_options *options, guest_output output,
                          void *context, char *error, size_t error_size);
void guest_close(guest_machine *guest);
guest_result guest_run(guest_machine *guest, size_t instructions, uint64_t *executed);
int guest_exit_code(const guest_machine *guest);
const char *guest_error(const guest_machine *guest);
#ifdef CX_RETRO_DEBUG_TARGET
xxemul *guest_debug_target(guest_machine *guest, xxemul_image_format *format, uint64_t *entry);
#endif
#ifdef CX_RETRO_GUEST_CPU
/* Borrowed CPU core for the instruction trace and the Disassembly view, valid
 * until the next guest_run or guest_close; NULL when the guest has no native
 * CPU state. Only read and disassemble through it; run with guest_run. */
xxemul *guest_cpu(guest_machine *guest);
#endif
#ifdef CX_RETRO_DOS
int guest_select_floppy(guest_machine *machine, unsigned drive, unsigned disk);
#endif
int guest_key(guest_machine *guest, uint8_t ascii, uint8_t scan_code);
#ifdef CX_NATIVE_WIN16
int guest_win16_dialog(const guest_machine *guest, xxemul_win16_dialog *dialog);
int guest_win16_resource_dialog(const guest_machine *guest, xxemul_win16_resource_dialog *dialog);
int guest_win16_dialog_control(const guest_machine *guest, uint16_t index, xxemul_win16_dialog_control *control);
xxemul_status guest_win16_dialog_click(guest_machine *guest, uint16_t id);
xxemul_status guest_win16_dialog_click_at(guest_machine *guest, uint16_t index, uint16_t x, uint16_t y);
int guest_win16_dialog_check_state(const guest_machine *guest, uint16_t id, uint16_t *state);
const char *guest_win16_dialog_list_item(const guest_machine *guest, uint16_t id, uint16_t row, int *selected);
xxemul_status guest_win16_dialog_set_text(guest_machine *guest, uint16_t id, const char *text);
xxemul_status guest_win16_dialog_select(guest_machine *guest, uint16_t id, const char *text);
#endif
#ifdef CX_RETRO_DOS
/* Read the DOS 80x25 interleaved video text cells in modes 02h and 03h. */
int guest_text(guest_machine *guest, uint8_t *cells, size_t size);
size_t guest_audio_read(guest_machine *guest, int16_t *samples, size_t frames);
void guest_audio_discard(guest_machine *guest);
void guest_audio_idle(guest_machine *guest, size_t instructions);
#endif
#ifdef CX_RETRO_NATIVE
const char *guest_format_names(void);
#endif
#ifdef CX_NATIVE_ANDROID
/* Android resource view geometry in display pixels, available after publishing a frame. */
int guest_android_view_geometry(const guest_machine *guest, uint32_t id, unsigned *x, unsigned *y, unsigned *width, unsigned *height);
/* Returns a borrowed UTF-8 string valid until the view is changed or guest closes. */
size_t guest_android_view_count(const guest_machine *guest);
int guest_android_view_info(const guest_machine *guest, size_t index, uint32_t *id, const char **text, int *checked,
                            unsigned *x, unsigned *y, unsigned *width, unsigned *height);
xxemul_status guest_publish_video(guest_machine *guest, xxemul_devices *devices);
uint32_t guest_device_caps(const guest_machine *guest);
xxemul_status guest_device_input(guest_machine *guest, const xxemul_input_event *event);
#endif
#if defined(CX_RETRO_DOS) || (defined(CX_RETRO_NATIVE) && !defined(CX_NATIVE_ANDROID))
uint32_t guest_device_caps(const guest_machine *guest);
xxemul_status guest_device_input(guest_machine *guest, const xxemul_input_event *event);
xxemul_status guest_publish_video(guest_machine *guest, xxemul_devices *devices);
#endif
#ifdef CX_NATIVE_WINDOWS
xxemul_status guest_windows_ui_snapshot(guest_machine *guest, xxemul_windows_gui_object *objects,
                                        size_t capacity, size_t *count);
xxemul_status guest_windows_ui_input(guest_machine *guest, const char *uuid, const xxemul_input_event *event);
xxemul_status guest_windows_ui_type_text(guest_machine *guest, const char *uuid, const char *text);
xxemul_status guest_windows_ui_activate(guest_machine *guest, const char *uuid);
xxemul_status guest_windows_ui_request_close(guest_machine *guest, const char *uuid);
xxemul_status guest_windows_ui_set_check_state(guest_machine *guest, const char *uuid, unsigned state);
xxemul_status guest_windows_export_registry(guest_machine *guest, const char *guest_directory);
#endif

#ifdef __cplusplus
}
#endif

#endif
