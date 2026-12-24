/* Loaded into the program by LD_PRELOAD. Each time libdecor wants to read what the desktop has sent, it is held up until SDL's
 * thread for the pointer has read it. Writes a line to the file LATE names each time. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct wl_display;
typedef int Call(struct wl_display *);

static void hold_up(struct wl_display *display, void *wayland)
{
    static int times;
    const struct timespec while_it_reads = {0, 300 * 1000 * 1000};
    const char *name = getenv("LATE");
    int file;
    if (times++ >= 20) return;
    ((Call *)dlsym(wayland, "wl_display_flush"))(display);
    nanosleep(&while_it_reads, NULL);
    if (!name || (file = open(name, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644)) < 0) return;
    if (write(file, "late\n", 5) != 5) abort();
    close(file);
}

int wl_display_prepare_read(struct wl_display *display)
{
    static void *wayland;
    Dl_info caller;
    if (!wayland && !(wayland = dlopen("libwayland-client.so.0", RTLD_LAZY))) abort();
    if (dladdr(__builtin_return_address(0), &caller) && caller.dli_fname && strstr(caller.dli_fname, "libdecor")) hold_up(display, wayland);
    return ((Call *)dlsym(wayland, "wl_display_prepare_read"))(display);
}
