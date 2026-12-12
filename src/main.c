#include "version.h"
#include "pad_types.h"
#include "ps5_vpad.h"
#include "usb_hotplug.h"
#include "bt_adapter.h"
#include "remap.h"
#include "launcher.h"
#include "web.h"
#include "tcp_stream.h"
#include "shellui_inject.h"
#include "log.h"
#include "ui_text.h"
#include "rest.h"
#include "update.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>

#ifdef __PROSPERO__
#include <ps5/kernel.h>
#endif

#define STATE_DIR   "/data/anypad"
#define LOG_PATH    STATE_DIR "/anypad.log"
#define STOP_FLAG   STATE_DIR "/stop"

static volatile sig_atomic_t g_running = 1;

static void handle_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

/* The console's LAN address, for the start notification: the first IPv4 interface that is up
 * and not loopback */
static int local_ipv4(char *out, size_t n)
{
    struct ifaddrs *list, *ifa;
    int found = 0;
    if (getifaddrs(&list) != 0) return 0;
    for (ifa = list; ifa && !found; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
        found = inet_ntop(AF_INET, &((struct sockaddr_in *)ifa->ifa_addr)->sin_addr, out, (socklen_t)n) != NULL;
    }
    freeifaddrs(list);
    return found;
}

/* An update restarts OmniPad, and every controller drops for a few seconds: it waits until none
 * is connected (maintainer, 10 Dec) */
static int controller_connected(void)
{
    for (int i = 0; i < MAX_SLOTS; i++)
        if (!vpad_slot_is_free(i)) return 1;
    return 0;
}

static void check_flags(void)
{
    if (access(STOP_FLAG, F_OK) == 0) {
        unlink(STOP_FLAG);
        log_line("main: stop flag detected, shutting down");
        g_running = 0;
    }
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    mkdir("/data", 0755);
    mkdir("/user/data", 0755);
    mkdir(STATE_DIR, 0755);
    log_init(LOG_PATH);

    log_line("==================================================");
    log_line("%s v%s (Build %d) [%s]", ANYPAD_NAME, ANYPAD_VERSION, ANYPAD_BUILD, upd_version_marker());
    log_line("%s", ANYPAD_DESCRIPTION);
    log_line("==================================================");

    /* If a newer OmniPad ELF was staged by a previous self-update, hand off to it now before
     * touching the stop flag, pid file, subsystems or notifications. */
    if (upd_handoff(STATE_DIR)) {
        log_close();
        return 0;
    }

    /* Signal any running previous instance to terminate */
    log_line("main: Terminating any previous instances...");
    for (int k = 0; k < 4; k++) {
        int sfd = open(STOP_FLAG, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (sfd >= 0) close(sfd);
        usleep(100000);
    }
    unlink(STOP_FLAG);
    usleep(100000);

    /* Kill previous PID if recorded */
    int pfd = open(STATE_DIR "/omnipad.pid", O_RDONLY);
    if (pfd >= 0) {
        char pbuf[32];
        ssize_t pr = read(pfd, pbuf, sizeof(pbuf) - 1);
        close(pfd);
        if (pr > 0) {
            pbuf[pr] = '\0';
            pid_t old_pid = (pid_t)atoi(pbuf);
            if (old_pid > 1 && old_pid != getpid()) {
                log_line("main: Terminating stale PID %d", (int)old_pid);
                kill(old_pid, SIGTERM);
                usleep(50000);
            }
        }
    }

    /* Record our PID */
    pfd = open(STATE_DIR "/omnipad.pid", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (pfd >= 0) {
        char pbuf[32];
        int plen = snprintf(pbuf, sizeof(pbuf), "%d\n", (int)getpid());
        write(pfd, pbuf, (size_t)plen);
        close(pfd);
    }

#ifdef __PROSPERO__
    uint32_t fw = kernel_get_fw_version();
    log_line("main: PS5 system detected, raw FW version 0x%08x (%x.%02x)",
             fw, (fw >> 24) & 0xFF, (fw >> 16) & 0xFF);
    if (fw > ANYPAD_MAX_FW) {
        log_line("main: WARNING - FW 0x%08x exceeds tested 13.60 maximum", fw);
    }
#else
    log_line("main: Running in host simulation/standalone mode");
#endif

    /* 1. Elevate credentials */
    if (!elevate_privileges()) {
        log_line("main: Warning: unable to elevate credentials");
    }

    /* 2. Initialize Virtual DualSense subsystem */
    remap_init(STATE_DIR "/remap.txt");

    if (!vpad_init()) {
        log_line("main: Fatal: vpad_init failed");
        return 1;
    }

    /* 3. Initialize USB Hotplug subsystem (2.4G Dongles & USB Cables) */
    if (!usb_hotplug_init()) {
        log_line("main: Warning: usb_hotplug_init failed (USB disabled)");
    }

    /* 3b. Our own USB Bluetooth adapter, for wireless pads (the internal radio stays with the DualSense) */
    bt_adapter_init();

    /* 4. Initialize Web Dashboard */
    if (!web_init(ANYPAD_DEFAULT_PORT)) {
        log_line("main: Warning: web_init failed");
    }

    /* 4a. A newer release on GitHub, installed when the user asks on the dashboard */
    upd_init(STATE_DIR, controller_connected);

    /* 4b. OmniPad tile in the Media tab, opening the dashboard on the console itself */
    launcher_install(ANYPAD_DEFAULT_PORT);

    /* 5. Initialize TCP frame testing stream */
    tcp_stream_init(ANYPAD_TCP_STREAM_PORT);

    /* The one sign most people see that the payload really started */
    char ip[INET_ADDRSTRLEN];
    if (local_ipv4(ip, sizeof(ip)))
        notify_ps5(ui_text(UI_RUNNING_IP),
                   ANYPAD_VERSION, ip, ANYPAD_DEFAULT_PORT);
    else
        notify_ps5(ui_text(UI_RUNNING),
                   ANYPAD_VERSION);
    log_line("main: All subsystems initialized. Entering event loop.");

    long last_tick = now_ms();
    while (g_running) {
        long now = now_ms();

        /* A loop that ticks every 4 ms going silent for seconds means the console was suspended:
         * mark it, so the log shows what happened right after waking up */
        if (now - last_tick > 3000) {
            if (rest_gaps_held()) {
                log_line("main: loop was stopped for %ld ms by an adapter USB reset", now - last_tick);
            } else {
                log_line("main: loop was stopped for %ld ms (rest mode?), resuming", now - last_tick);
                rest_signal("main loop was stopped");
            }
        }
        last_tick = now;

        /* After rest mode every controller starts over, as the console's own pads do: a
         * Bluetooth pad is dropped and calls back on PS, a USB pad comes back on its next input */
        if (rest_take_resume()) {
            log_line("main: rest mode over, releasing every controller");
            for (int i = 0; i < MAX_SLOTS; i++) vpad_remove(i);
            bt_adapter_drop_pads();
        }

        vpad_poll(now);
        usb_hotplug_poll(now);
        tcp_stream_poll(now);

        check_flags();
        usleep(4000); /* ~250 Hz loop tick */
    }

    log_line("main: Shutting down OmniPad CE...");
    tcp_stream_cleanup();
    upd_stop();
    web_cleanup();
    bt_adapter_cleanup();
    usb_hotplug_cleanup();
    vpad_cleanup_all();
    log_close();

    return 0;
}
