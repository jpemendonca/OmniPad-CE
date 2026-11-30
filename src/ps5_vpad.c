#include "ps5_vpad.h"
#include "remap.h"
#include "ps_gate.h"
#include "ui_text.h"
#include "shellui_inject.h"
#include "log.h"
#include "rest.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <ctype.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <pthread.h>

#define VIRTUAL_DEVICE_DUALSENSE 3
#define T_IDENTIFY               3000   /* ms to wait for DEVICE_ADDED */
#define T_AMBIGUITY               300   /* ms after match before committing */
#define LINE_MAX_LEN             1024

#ifdef __PROSPERO__
extern int32_t sceUserServiceInitialize(void *params);
extern int32_t sceUserServiceGetInitialUser(int32_t *user);
extern int32_t sceUserServiceGetForegroundUser(int32_t *user);
extern int32_t sceUserServiceGetLoginUserIdList(int32_t list[4]);
extern int32_t sceUserServiceGetUserStatus(int32_t user_id, int32_t *status);
extern int32_t scePadInit(void);
extern int32_t scePadGetHandle(int32_t user_id, int32_t port_type, int32_t index);
extern int32_t scePadSetProcessPrivilege(int32_t privilege);
extern int32_t scePadVirtualDeviceAddDevice(void *param, int32_t deviceType);
extern int32_t scePadVirtualDeviceInsertData(int32_t handle, const void *data);
extern int32_t scePadVirtualDeviceDeleteDevice(int32_t handle);
/* Fills 64 bytes with what the system set on a virtual pad (libScePad +0xae40, ioctl 0x80684830) */
extern int32_t scePadVirtualDeviceGetRemoteSetting(int32_t handle, void *out);
extern uint64_t sceKernelGetProcessTime(void);
#endif

typedef int32_t (*mbus_bind_fn)(uint64_t device_id, int32_t user);
typedef int32_t (*mbus_disconnect_fn)(uint64_t device_id);
typedef int32_t (*mbus_unbind_fn)(uint64_t device_id, int32_t user);

typedef struct {
    vpad_status_t   status;
    int             remove_when_found;
    int32_t         handle;
    int32_t         alt_handle;
    uint64_t        device_id;
    int32_t         user_id;
    pad_conn_type_t conn_type;
    char            name[64];
    uint8_t         battery_level;
    uint8_t         battery_charging;
    uint8_t         battery_known;
    uint32_t        packets_injected;
    long            connected_time;
    long            last_update_time;
    pad_state_t     pad_state;      /* Latch state for continuous 250Hz injection */
    uint32_t        last_raw_buttons;
    uint32_t        raw_buttons_seen; /* pressed since vpad_take_raw_seen last read them */
    pad_state_t     last_input;     /* Last report from the controller, kept even before the slot is ready */
    long            last_input_time;
    uint32_t        inputs_received;
    int             consecutive_insert_errors;
    int             ps_pending_on_ready;
} internal_slot_t;

static internal_slot_t g_slots[MAX_SLOTS];
static pthread_mutex_t g_vpad_mutex = PTHREAD_MUTEX_INITIALIZER;
static mbus_bind_fn g_bind = NULL;
static mbus_disconnect_fn g_disconnect = NULL;
static mbus_unbind_fn g_unbind = NULL;
static int g_ready = 0;
static int32_t g_active_user = -1;

/* Log reader state */
static int g_pending = -1;
static long g_t_add = 0, g_t_match = 0;
static int g_matches = 0;
static uint64_t g_match_dev = 0;
static int g_klog_handle = -1;
static int g_log_fd = -1;
static int g_log_is_dev = 0;
static char g_line[LINE_MAX_LEN];
static size_t g_line_len = 0;

static inline int plausible_handle(int32_t h)
{
    return h > 0 && h < 64;
}



static void mbus_disconnect_device(uint64_t device_id, int32_t user_id)
{
    (void)user_id;
    if (device_id == 0) return;
#ifdef __PROSPERO__
    if (g_disconnect) {
        int32_t r = g_disconnect(device_id);
        log_line("vpad: local sceMbusDisconnectDevice(0x%llx) -> %d",
                 (unsigned long long)device_id, (int)r);
    }
    int r_remote = shellui_remote_disconnect_device(device_id);
    log_line("vpad: remote shellui disconnect(0x%llx) -> %d",
             (unsigned long long)device_id, r_remote);
#else
    (void)device_id;
#endif
}

static void purge_all_virtual_pads(void)
{
#ifdef __PROSPERO__
    int32_t list[4] = {-1, -1, -1, -1};
    sceUserServiceGetLoginUserIdList(list);

    for (int u = 0; u < 4; u++) {
        if (list[u] <= 0) continue;
        for (int idx = 0; idx < 4; idx++) {
            int h = scePadGetHandle(list[u], VIRTUAL_DEVICE_DUALSENSE, idx);
            if (h > 0) {
                log_line("vpad: sweeping user 0x%08x virtual pad handle %d", (unsigned)list[u], h);
                scePadVirtualDeviceDeleteDevice(h);
            }
        }
    }
#endif
}

static void vpad_recycle_slot_locked(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return;
    internal_slot_t *s = &g_slots[slot];
    int32_t old_h = s->handle;
    int32_t old_alt = s->alt_handle;
    uint64_t old_dev = s->device_id;
    int32_t old_uid = s->user_id;
    char saved_name[64];
    pad_conn_type_t saved_type = s->conn_type;
    int pending_ps = s->ps_pending_on_ready;
    snprintf(saved_name, sizeof(saved_name), "%s", s->name);

#ifdef __PROSPERO__
    if (old_dev > 0) {
        mbus_disconnect_device(old_dev, old_uid);
    }
    if (old_h > 0) {
        scePadVirtualDeviceDeleteDevice(old_h);
    }
    if (old_alt > 0 && old_alt != old_h) {
        scePadVirtualDeviceDeleteDevice(old_alt);
    }
#endif

    s->status = VP_QUEUED;
    s->handle = -1;
    s->alt_handle = -1;
    s->device_id = 0;
    s->user_id = -1;
    s->consecutive_insert_errors = 0;
    s->ps_pending_on_ready = pending_ps;
    s->conn_type = saved_type;
    snprintf(s->name, sizeof(s->name), "%s", saved_name);
    pad_state_neutral(&s->pad_state);

    log_line("vpad: slot %d recycled (old h=%d dev=0x%llx uid=0x%08x) -> QUEUED for re-registration",
             slot + 1, old_h, (unsigned long long)old_dev, (unsigned)old_uid);
}

static int is_user_logged_in(int32_t uid)
{
    if (uid <= 0) return 0;
#ifdef __PROSPERO__
    int32_t status = 0;
    if (sceUserServiceGetUserStatus(uid, &status) == 0) {
        return status == 1; /* SCE_USER_SERVICE_USER_STATUS_LOGGED_IN */
    }
#endif
    return 0;
}

static int32_t get_user_id_for_slot(int slot)
{
#ifdef __PROSPERO__
    int32_t fg_user = -1;
    sceUserServiceGetForegroundUser(&fg_user);

    int32_t list[4] = {-1, -1, -1, -1};
    sceUserServiceGetLoginUserIdList(list);

    int32_t init_user = -1;
    sceUserServiceGetInitialUser(&init_user);

    /* Check if the foreground user already has an active physical DualSense */
    int native_pad_on_fg = 0;
    if (fg_user > 0 && is_user_logged_in(fg_user)) {
        int h_native = scePadGetHandle(fg_user, 0, 0);
        if (h_native > 0) native_pad_on_fg = 1;
    }

    /* Slot 0:
     * If a native controller is already active on the foreground user,
     * assign Slot 0 to list[1] (Player 2) so it does not hijack the DualSense!
     * If no native controller on fg_user, Slot 0 takes fg_user (Player 1).
     */
    if (slot == 0) {
        if (native_pad_on_fg && list[1] > 0 && is_user_logged_in(list[1])) {
            log_line("vpad: slot 0 -> user 0x%08x (Player 2, native pad active on fg 0x%08x)",
                     (unsigned)list[1], (unsigned)fg_user);
            return list[1];
        }
        if (fg_user > 0 && is_user_logged_in(fg_user)) {
            log_line("vpad: slot 0 assigned to active foreground user 0x%08x", (unsigned)fg_user);
            return fg_user;
        }
        if (list[0] > 0 && is_user_logged_in(list[0])) {
            log_line("vpad: slot 0 assigned to login user list[0] 0x%08x", (unsigned)list[0]);
            return list[0];
        }
        if (init_user > 0 && is_user_logged_in(init_user)) {
            log_line("vpad: slot 0 assigned to initial user 0x%08x", (unsigned)init_user);
            return init_user;
        }
        log_line("vpad: slot 0 no user logged in — interactive profile assignment required");
        return -1;
    }

    /* Multi-slot (Slots 1..3):
     * If native pad is on foreground user, shift indexes by 1: Slot 1 -> list[2], Slot 2 -> list[3]...
     * Otherwise: Slot 1 -> list[1], Slot 2 -> list[2]...
     */
    int target_idx = native_pad_on_fg ? (slot + 1) : slot;
    if (target_idx < 4 && list[target_idx] > 0 && is_user_logged_in(list[target_idx])) {
        log_line("vpad: slot %d assigned to login user 0x%08x (index %d)",
                 slot, (unsigned)list[target_idx], target_idx);
        return list[target_idx];
    }
#endif
    return -1;
}

static int scan_vpad_handle(int32_t user_id, int slot)
{
    (void)slot;
#ifdef __PROSPERO__
    int users[4];
    int count = 0;
    int foreground = 0;
    if (user_id > 0) users[count++] = user_id;
    if (sceUserServiceGetForegroundUser(&foreground) == 0 && foreground > 0 && foreground != user_id)
        users[count++] = foreground;
    users[count++] = 1;
    users[count++] = 0x10000000;

    for (int u = 0; u < count; u++) {
        for (int idx = 0; idx < 4; idx++) {
            int h = scePadGetHandle(users[u], VIRTUAL_DEVICE_DUALSENSE, idx);
            if (plausible_handle(h)) return h;
            h = scePadGetHandle(users[u], 0, idx);
            if (plausible_handle(h)) return h;
        }
    }
#else
    (void)user_id;
#endif
    return -1;
}

static int open_kernel_log(void)
{
    /* Try local klog server (port 3232, kstuff-1.13) first */
    int server_errno = 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) server_errno = errno;
    if (fd >= 0) {
        struct sockaddr_in sin;
        memset(&sin, 0, sizeof(sin));
        sin.sin_family = AF_INET;
        sin.sin_port = htons(3232);
        sin.sin_addr.s_addr = inet_addr("127.0.0.1");
        if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0) {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
            g_log_is_dev = 0;
            log_line("vpad: reading the kernel log from the klog server (port 3232)");
            return fd;
        }
        server_errno = errno;
        close(fd);
    }

    /* Fallback directly to FreeBSD /dev/klog */
    fd = open("/dev/klog", O_RDONLY | O_NONBLOCK);
    if (fd >= 0) {
        g_log_is_dev = 1;
        log_line("vpad: reading the kernel log from /dev/klog");
        return fd;
    }

    /* EBUSY: /dev/klog has one reader, and another payload or log viewer had it. Without the kernel
     * log no device id is found, and on the profile screen the slot fails (report DFCE). */
    int dev_errno = errno;
    log_line("vpad: unable to open the klog server (errno=%d) or /dev/klog (errno=%d)%s", server_errno, dev_errno,
             dev_errno == EBUSY ? ": another program is reading the kernel log" : "");
    return -1;
}

static void close_kernel_log(void)
{
    if (g_log_fd >= 0) {
        close(g_log_fd);
        g_log_fd = -1;
    }
    g_line_len = 0;
}

static const char *find_word(const char *line, const char *word)
{
    size_t wlen = strlen(word);
    const char *p = line;
    while ((p = strstr(p, word)) != NULL) {
        if (p == line || !( (p[-1] >= 'A' && p[-1] <= 'Z') ||
                             (p[-1] >= 'a' && p[-1] <= 'z') ||
                             (p[-1] >= '0' && p[-1] <= '9') ||
                              p[-1] == '_')) {
            return p;
        }
        p += wlen;
    }
    return NULL;
}

static int parse_klog_handle(const char *line)
{
    const char *p = strstr(line, "Open Pad");
    if (!p) p = strstr(line, "open pad");
    if (p) {
        const char *r = strstr(p, "ret=");
        if (r) {
            int h = (int)strtol(r + 4, NULL, 0);
            if (plausible_handle(h)) return h;
        }
    }
    return -1;
}

static uint64_t parse_device_id_from_klog(const char *line)
{
    if (!strstr(line, "DEVICE_ADDED") && !strstr(line, "device_added") && !strstr(line, "DeviceAdded"))
        return 0;

    const char *st = strstr(line, "subType");
    if (!st) st = strstr(line, "subtype");
    if (!st) st = strstr(line, "SubType");
    if (st) {
        st += 7;
        while (*st == ' ' || *st == ':' || *st == '=') st++;
        if (strncmp(st, "22", 2) != 0 && strncmp(st, "0x16", 4) != 0) {
            return 0;
        }
    }

    const char *p = find_word(line, "DeviceId");
    if (!p) p = find_word(line, "deviceId");
    if (!p) p = find_word(line, "dev_id");
    if (!p) return 0;

    p += (p[0] == 'd' && p[1] == 'e' && p[2] == 'v') ? 6 : 8;
    while (*p == ' ' || *p == ':' || *p == '=' ) p++;
    return hex_to_u64(p);
}

/* What the kernel log said during an identification, for reports where no device id was found */
#define KLOG_SHOWN_MAX 40
static int g_klog_lines, g_klog_shown;

static void show_klog_line(const char *line)
{
    g_klog_lines++;
    /* Our own lines reach the kernel log too (log.c): shown again, they nested "klog: [OmniPad] klog:"
     * up to four deep and took the 40 lines meant for the system's (issue 15) */
    if (strstr(line, "[OmniPad]")) return;
    if (g_klog_shown >= KLOG_SHOWN_MAX) return;
    if (!strcasestr(line, "pad") && !strcasestr(line, "device")) return;
    g_klog_shown++;
    log_line("klog: %.160s", line);
}

static void poll_kernel_log(void)
{
    char buf[512];
    for (int r = 0; r < 8 && g_log_fd >= 0; r++) {
        ssize_t n = read(g_log_fd, buf, sizeof(buf));
        if (n <= 0) break;
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] != '\n' && g_line_len < sizeof(g_line) - 1) {
                g_line[g_line_len++] = buf[i];
                continue;
            }
            g_line[g_line_len] = '\0';
            g_line_len = 0;
            show_klog_line(g_line);

            int kh = parse_klog_handle(g_line);
            if (kh > 0 && g_klog_handle <= 0) {
                g_klog_handle = kh;
                log_line("vpad: captured Open Pad handle %d from klog", kh);
            }

            uint64_t dev = parse_device_id_from_klog(g_line);
            if (dev && g_pending >= 0) {
                if (g_matches == 0) {
                    g_match_dev = dev;
                    g_t_match = now_ms();
                }
                if (g_matches == 0 || dev != g_match_dev)
                    g_matches++;
            }
        }
    }
}

int vpad_init(void)
{
    if (g_ready) return 1;

    if (!elevate_privileges()) {
        log_line("vpad: failed to elevate privileges");
        return 0;
    }

#ifdef __PROSPERO__
    sceUserServiceInitialize(NULL);

    void *mbus = dlopen("/system/common/lib/libSceMbus.sprx", RTLD_NOW | RTLD_GLOBAL);
    if (!mbus) mbus = dlopen("libSceMbus.sprx", RTLD_NOW | RTLD_GLOBAL);
    if (mbus) {
        g_bind = (mbus_bind_fn)dlsym(mbus, "sceMbusBindDeviceWithUserId");
        g_disconnect = (mbus_disconnect_fn)dlsym(mbus, "sceMbusDisconnectDevice");
        g_unbind = (mbus_unbind_fn)dlsym(mbus, "sceMbusUnbindDeviceWithUserId");
        if (!g_unbind) g_unbind = (mbus_unbind_fn)dlsym(mbus, "sceMbusUnbindDevice");
        log_line("vpad: libSceMbus loaded: bind=%p, disconnect=%p, unbind=%p",
                 (void*)g_bind, (void*)g_disconnect, (void*)g_unbind);
    }

    if (!g_bind) {
        log_line("vpad: local libSceMbus unavailable, SceShellCore remote injection will be used");
    }

    int r = scePadInit();
    if (r != 0) {
        log_line("vpad: scePadInit returned 0x%08x", (unsigned)r);
        return 0;
    }

    /* Start with process privilege 1 to manage virtual pads */
    scePadSetProcessPrivilege(1);

    /* Purge any lingering zombie virtual pads from previous crashes or unplugs */
    purge_all_virtual_pads();
#endif

    g_active_user = get_user_id_for_slot(0);
    log_line("vpad: initialized successfully, default user 0x%08x", (unsigned)g_active_user);
    g_ready = 1;
    return 1;
}

int vpad_add(int slot, pad_conn_type_t type, const char *name)
{
    if (!g_ready || slot < 0 || slot >= MAX_SLOTS || rest_quiet()) return 0;

    pthread_mutex_lock(&g_vpad_mutex);
    if (g_slots[slot].status != VP_FREE && g_slots[slot].status != VP_FAILED) {
        pthread_mutex_unlock(&g_vpad_mutex);
        return 0;
    }

    memset(&g_slots[slot], 0, sizeof(internal_slot_t));
    g_slots[slot].last_raw_buttons = 0;
    g_slots[slot].raw_buttons_seen = 0;
    pad_state_neutral(&g_slots[slot].last_input);  /* sticks centred until the first report */
    g_slots[slot].status = VP_QUEUED;
    g_slots[slot].handle = -1;
    g_slots[slot].alt_handle = -1;
    g_slots[slot].conn_type = type;
    if (name) snprintf(g_slots[slot].name, sizeof(g_slots[slot].name), "%s", name);
    g_slots[slot].connected_time = now_ms();
    pad_state_neutral(&g_slots[slot].pad_state);

#ifdef __PROSPERO__
    /* Ensure process privilege is active when a controller connects */
    scePadSetProcessPrivilege(1);
#endif
    pthread_mutex_unlock(&g_vpad_mutex);

    const char *conn_str = "Unknown";
    if (type == CONN_USB_WIRED) conn_str = "USB";
    else if (type == CONN_USB_DONGLE_24G) conn_str = "2.4G Dongle";
    else if (type == CONN_BLUETOOTH_CLASSIC || type == CONN_BLUETOOTH_LE) conn_str = "Bluetooth";
    else if (type == CONN_NETWORK_STREAM) conn_str = "LAN";

    log_line("vpad: slot %d queued (%s via %s)", slot,
             g_slots[slot].name, conn_str);
    return 1;
}

static void start_identification(int slot)
{
    struct {
        int32_t size;
        int32_t user_id;
        int32_t pad[6];
    } param;
    const int32_t sentinel = 0x7EADBEEF;

    memset(&param, 0, sizeof(param));
    param.size = (int32_t)sizeof(param);
    g_slots[slot].user_id = get_user_id_for_slot(slot);
    param.user_id = (g_slots[slot].user_id > 0) ? g_slots[slot].user_id : 1;
    for (int i = 0; i < 6; i++) param.pad[i] = sentinel;
    elevate_privileges();

#ifdef __PROSPERO__
    int priv_r = scePadSetProcessPrivilege(1);
    if (priv_r != 0) {
        log_line("vpad: scePadSetProcessPrivilege(1) returned 0x%08x", (unsigned)priv_r);
    }
#endif

    g_log_fd = open_kernel_log();
    if (g_log_fd >= 0) {
        /* Drain klog backlog before adding device */
        char drain[1024];
        while (read(g_log_fd, drain, sizeof(drain)) > 0);
        g_line_len = 0;
    } else {
        log_line("vpad: slot %d warning: klog unavailable, proceeding directly", slot);
    }

    g_matches = 0;
    g_match_dev = 0;
    g_klog_handle = -1;
    g_klog_lines = 0;
    g_klog_shown = 0;

    int32_t ret = 0;
#ifdef __PROSPERO__
    ret = scePadVirtualDeviceAddDevice(&param, VIRTUAL_DEVICE_DUALSENSE);
#endif
    log_line("vpad: slot %d AddDevice -> 0x%08x", slot, (unsigned)ret);

    int handle = -1;
    if (plausible_handle(ret)) {
        handle = ret;
    } else {
        /* Check if kernel output the allocated handle into param.pad[i] */
        for (int i = 0; i < 6; i++) {
            if (param.pad[i] != sentinel && plausible_handle(param.pad[i])) {
                handle = param.pad[i];
                log_line("vpad: slot %d handle found in param.pad[%d]: %d", slot, i, handle);
                break;
            }
        }
    }

    /* If local add failed with non-pending error, try SceShellCore remote VDA */
    if (handle <= 0 && (uint32_t)ret != 0x803B0006u) {
        int code = 0;
        int remote_h = shellcore_vda(&code);
        if (plausible_handle(remote_h)) {
            handle = remote_h;
            log_line("vpad: slot %d remote SceShellCore AddDevice returned handle %d", slot, handle);
        }
    }

    if (handle <= 0) {
        log_line("vpad: slot %d no handle from AddDevice, pad[] = %d %d %d %d %d %d", slot,
                 param.pad[0], param.pad[1], param.pad[2], param.pad[3], param.pad[4], param.pad[5]);
    }

    g_slots[slot].handle = handle;
    g_slots[slot].alt_handle = -1;

    if (g_log_fd >= 0) {
        g_pending = slot;
        g_t_add = now_ms();
        g_slots[slot].status = VP_PENDING;

        if ((uint32_t)ret == 0x803B0006u) {
            log_line("vpad: slot %d assignment pending (0x803B0006), awaiting device_id to complete MBus bind", slot);
        }
    } else {
        if (handle <= 0) {
            handle = scan_vpad_handle(g_slots[slot].user_id, slot);
            g_slots[slot].handle = handle;
        }
        if (handle > 0) {
            g_slots[slot].status = VP_READY;
            log_line("vpad: slot %d ready without klog (handle %d)", slot, handle);
            notify_ps5(ui_text(UI_PAD_CONNECTED),
                       g_slots[slot].name[0] ? g_slots[slot].name : ui_text(UI_CONTROLLER), slot + 2);
        } else {
            g_slots[slot].status = VP_FAILED;
            log_line("vpad: slot %d failed: no klog and no handle found", slot);
        }
    }
}

static void finish_identification(long now)
{
    internal_slot_t *s = &g_slots[g_pending];
    int slot = g_pending;

    if (g_matches == 0 && now - g_t_add < T_IDENTIFY) return;
    if (g_matches == 1 && now - g_t_match < T_AMBIGUITY && now - g_t_add < T_IDENTIFY) return;

    g_pending = -1;
    close_kernel_log();

    if (g_matches == 1) {
        s->device_id = g_match_dev;
    } else {
        log_line("vpad: slot %d device_id not uniquely resolved in klog (%d matches, %d lines read)",
                 slot, g_matches, g_klog_lines);
    }

    /* Handle resolution:
     * 1. If s->handle is not plausible, check klog handle.
     * 2. If still not plausible, scan via scePadGetHandle.
     * 3. Set alt_handle if device_id <= 0x7FFFFFFF.
     */
    if (!plausible_handle(s->handle)) {
        if (plausible_handle(g_klog_handle)) {
            s->handle = g_klog_handle;
            log_line("vpad: slot %d using klog handle %d", slot, s->handle);
        } else {
            int sc = scan_vpad_handle(s->user_id, slot);
            if (plausible_handle(sc)) {
                s->handle = sc;
                log_line("vpad: slot %d resolved via scePadGetHandle: %d", slot, s->handle);
            }
        }
    }

    if (s->device_id > 0 && s->device_id <= 0x7FFFFFFF) {
        /* On FW 13.60, the device_id in system log is the exact handle InsertData accepts */
        s->alt_handle = s->handle;
        s->handle = (int32_t)s->device_id;
        log_line("vpad: slot %d using device_id as primary handle: %d (alt: %d)",
                 slot, s->handle, s->alt_handle);
    }

    if (s->remove_when_found) {
#ifdef __PROSPERO__
        if (s->handle > 0) scePadVirtualDeviceDeleteDevice(s->handle);
        if (s->alt_handle > 0 && s->alt_handle != s->handle) scePadVirtualDeviceDeleteDevice(s->alt_handle);
#endif
        memset(s, 0, sizeof(*s));
        return;
    }

    s->status = VP_READY;
    s->consecutive_insert_errors = 0;
    notify_ps5(ui_text(UI_PAD_CONNECTED),
               s->name[0] ? s->name : ui_text(UI_CONTROLLER), slot + 2);

    /* Bind device to user in SceShellUI only if the user is confirmed logged in */
    if (s->device_id > 0 && s->user_id > 0 && is_user_logged_in(s->user_id)) {
        int32_t bound = -1;
        if (g_bind) bound = g_bind(s->device_id, s->user_id);
        if (bound != 0) bound = shellui_remote_bind_device(s->device_id, s->user_id);
        log_line("vpad: slot %d MBus bind dev 0x%llx user 0x%08x -> %d",
                 slot, (unsigned long long)s->device_id, (unsigned)s->user_id, (int)bound);
    } else {
        log_line("vpad: slot %d no logged-in user at sync time — skipping MBus bind to leave profile picker clean", slot);
    }

    /* ALWAYS trigger PS button inside SceShellUI to ensure profile dialog activation */
    if (s->handle > 0) {
        log_line("vpad: slot %d activating handle %d via ShellUI PS button", slot + 1, s->handle);
        shellui_press_ps_button(s->handle);
    }
    s->ps_pending_on_ready = 0;

    if (s->handle <= 0) {
        log_line("vpad: slot %d HAS NO HANDLE: its input cannot reach the console (dev 0x%llx, user 0x%08x)",
                 slot, (unsigned long long)s->device_id, (unsigned)s->user_id);
    } else {
        log_line("vpad: slot %d ready (handle %d, alt %d, dev 0x%llx, user 0x%08x)",
                 slot, s->handle, s->alt_handle, (unsigned long long)s->device_id, (unsigned)s->user_id);
    }
}

void vpad_poll(long now)
{
    if (!g_ready || rest_quiet()) return;

    pthread_mutex_lock(&g_vpad_mutex);
    if (g_pending >= 0) {
        poll_kernel_log();
        finish_identification(now);
        pthread_mutex_unlock(&g_vpad_mutex);
    } else {
        /* Check if we need to start an identification */
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (g_slots[i].status == VP_QUEUED) {
                start_identification(i);
                break;
            }
        }
        pthread_mutex_unlock(&g_vpad_mutex);
    }

#ifdef __PROSPERO__
    /* Dynamic profile sync: detect when a user logs in and resolve active libScePad handle */
    static long s_last_user_sync = 0;
    if (now - s_last_user_sync > 500) {
        s_last_user_sync = now;
        for (int i = 0; i < MAX_SLOTS; i++) {
            pthread_mutex_lock(&g_vpad_mutex);
            if (g_slots[i].status == VP_READY) {
                int32_t fg = -1;
                if (sceUserServiceGetForegroundUser(&fg) == 0 && fg > 0 && is_user_logged_in(fg)) {
                    if (g_slots[i].user_id <= 0 || (i == 0 && g_slots[i].user_id != fg)) {
                        g_slots[i].user_id = fg;
                        log_line("vpad: slot %d profile sync: user 0x%08x logged in", i, (unsigned)fg);
                    }
                    /* Scan libScePad handle for this user */
                    int h_user = scePadGetHandle(g_slots[i].user_id, VIRTUAL_DEVICE_DUALSENSE, 0);
                    if (plausible_handle(h_user) && h_user != g_slots[i].handle) {
                        log_line("vpad: slot %d dynamically synchronized with libScePad user handle %d (alt was %d, handle %d)",
                                 i, h_user, g_slots[i].alt_handle, g_slots[i].handle);
                        g_slots[i].alt_handle = g_slots[i].handle;
                        g_slots[i].handle = h_user;
                    }
                }
            }
            pthread_mutex_unlock(&g_vpad_mutex);
        }
    }
#endif


    /* Continuous 250Hz injection of the last known state for all READY pads */
    for (int i = 0; i < MAX_SLOTS; i++) {
        pthread_mutex_lock(&g_vpad_mutex);
        if (g_slots[i].status == VP_READY && (g_slots[i].handle > 0 || g_slots[i].alt_handle > 0)) {
            /* Reset latched state to neutral if no updates received for > 500ms (avoids stuck buttons on sleep).
             * USB and Bluetooth pads are skipped: many only report on change, so a held button sends
             * nothing new, and an unplug or a dropped link already removes the slot. */
            pad_conn_type_t ct = g_slots[i].conn_type;
            int own_link = ct == CONN_USB_WIRED || ct == CONN_USB_DONGLE_24G ||
                           ct == CONN_BLUETOOTH_CLASSIC || ct == CONN_BLUETOOTH_LE;
            if (!own_link && now - g_slots[i].last_update_time > 500) {
                pad_state_neutral(&g_slots[i].pad_state);
            }

            if (g_slots[i].handle <= 0 && g_slots[i].alt_handle > 0) {
                g_slots[i].handle = g_slots[i].alt_handle;
                g_slots[i].alt_handle = -1;
            }
            PadData d;
            uint64_t pad_time = 0;
#ifdef __PROSPERO__
            pad_time = sceKernelGetProcessTime();
            if (pad_time > 1000) pad_time -= 1000;
#else
            pad_time = (uint64_t)now * 1000ULL;
#endif
            pad_data_from_state(&d, &g_slots[i].pad_state, pad_time);

            int32_t handle = g_slots[i].handle;
            int32_t alt_handle = g_slots[i].alt_handle;
            g_slots[i].packets_injected++;
            pthread_mutex_unlock(&g_vpad_mutex);

#ifdef __PROSPERO__
            int r = scePadVirtualDeviceInsertData(handle, &d);
            if (r != 0 && alt_handle > 0) {
                int r2 = scePadVirtualDeviceInsertData(alt_handle, &d);
                if (r2 == 0) {
                    /* alt_handle accepted! Switch handles dynamically */
                    pthread_mutex_lock(&g_vpad_mutex);
                    g_slots[i].handle = alt_handle;
                    g_slots[i].alt_handle = handle;
                    g_slots[i].consecutive_insert_errors = 0;
                    pthread_mutex_unlock(&g_vpad_mutex);
                    log_line("vpad: slot %d switched to alt_handle %d (primary %d failed 0x%08x)",
                             i, alt_handle, handle, (unsigned)r);
                    r = 0;
                }
            }

            pthread_mutex_lock(&g_vpad_mutex);
            if (r == 0) {
                g_slots[i].consecutive_insert_errors = 0;
            } else {
                g_slots[i].consecutive_insert_errors++;
                static long s_last_insert_err[MAX_SLOTS] = {0};
                if (now - s_last_insert_err[i] > 3000) {
                    s_last_insert_err[i] = now;
                    log_line("vpad: slot %d InsertData(h=%d) error 0x%08x (fails: %d)",
                             i, handle, (unsigned)r, g_slots[i].consecutive_insert_errors);
                }
                /* If handle fails repeatedly for > 250 consecutive ticks (~1000ms), handle is dead */
                if (g_slots[i].consecutive_insert_errors >= 250) {
                    log_line("vpad: slot %d persistent InsertData error (0x%08x) — recycling virtual device",
                             i + 1, (unsigned)r);
                    vpad_recycle_slot_locked(i);
                }
            }
            pthread_mutex_unlock(&g_vpad_mutex);
#else
            (void)handle; (void)alt_handle;
#endif
        } else {
            pthread_mutex_unlock(&g_vpad_mutex);
        }
    }
}

void vpad_remove(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return;
    if (rest_quiet()) return;   /* released when the quiet period ends */

    pthread_mutex_lock(&g_vpad_mutex);
    internal_slot_t *s = &g_slots[slot];
    if (s->status == VP_PENDING) {
        s->remove_when_found = 1;
        pthread_mutex_unlock(&g_vpad_mutex);
        return;
    }

    int32_t handle = s->handle;
    int32_t alt_handle = s->alt_handle;
    uint64_t dev_id = s->device_id;
    int32_t uid = s->user_id;
    int had_device = (s->status != VP_FREE);
    memset(s, 0, sizeof(*s));
    pthread_mutex_unlock(&g_vpad_mutex);

#ifdef __PROSPERO__
    if (had_device) {
        if (dev_id > 0) {
            mbus_disconnect_device(dev_id, uid);
        }
        if (handle > 0) {
            int del_r = scePadVirtualDeviceDeleteDevice(handle);
            log_line("vpad: slot %d delete handle %d -> %d", slot, handle, del_r);
        }
        if (alt_handle > 0 && alt_handle != handle) {
            int del_alt = scePadVirtualDeviceDeleteDevice(alt_handle);
            log_line("vpad: slot %d delete alt_handle %d -> %d", slot, alt_handle, del_alt);
        }
        log_line("vpad: slot %d removed (handle %d, dev 0x%llx, uid 0x%08x)",
                 slot, handle, (unsigned long long)dev_id, (unsigned)uid);
        notify_ps5(ui_text(UI_PAD_DISCONNECTED),
                   slot + 2);
    }
#endif
}

int vpad_is_live(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return 0;
    return g_slots[slot].status == VP_READY;
}

int vpad_slot_is_free(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return 0;
    return g_slots[slot].status == VP_FREE;
}

void vpad_update(int slot, const pad_state_t *st)
{
    if (!st || slot < 0 || slot >= MAX_SLOTS || rest_quiet()) return;

    const uint32_t raw_buttons = st->buttons;
    pad_state_t mapped;
    if (remap_active()) {
        mapped = *st;
        remap_apply(&mapped);
        st = &mapped;
    }

    static uint32_t s_prev_btn[MAX_SLOTS] = {0};
    uint32_t prev = s_prev_btn[slot];
    int ps_pressed = (st->buttons & PAD_BTN_PS) && !(prev & PAD_BTN_PS);
    s_prev_btn[slot] = st->buttons;

    pthread_mutex_lock(&g_vpad_mutex);
    vpad_status_t status = g_slots[slot].status;
    int32_t handle = g_slots[slot].handle;
    int32_t uid = g_slots[slot].user_id;

    if (ps_pressed) {
        if (status == VP_READY && handle > 0) {
            static ps_gate_t s_ps_gate[MAX_SLOTS];
            if (ps_gate_allow(&s_ps_gate[slot], now_ms())) {
                log_line("vpad: physical PS button pressed on slot %d (handle %d, user 0x%08x)",
                         slot + 1, handle, (unsigned)uid);
                pthread_mutex_unlock(&g_vpad_mutex);
                int delivered = shellui_press_ps_button(handle) >= 0;
                pthread_mutex_lock(&g_vpad_mutex);
                if (!delivered) ps_gate_failed(&s_ps_gate[slot], now_ms());
            }
        } else if (status == VP_QUEUED || status == VP_PENDING) {
            log_line("vpad: slot %d PS pressed while identifying — queuing pending press", slot + 1);
            g_slots[slot].ps_pending_on_ready = 1;
        }
    }

    if (g_slots[slot].status != VP_FREE) {
        g_slots[slot].last_input = *st;
        g_slots[slot].last_raw_buttons = raw_buttons;
        g_slots[slot].raw_buttons_seen |= raw_buttons;
        g_slots[slot].last_input_time = now_ms();
        g_slots[slot].inputs_received++;
    }

    if (g_slots[slot].status != VP_READY || (g_slots[slot].handle <= 0 && g_slots[slot].alt_handle <= 0)) {
        pthread_mutex_unlock(&g_vpad_mutex);
        return;
    }

    g_slots[slot].battery_level = st->battery_level;
    g_slots[slot].battery_charging = st->battery_charging;
    g_slots[slot].battery_known = st->battery_known;
    g_slots[slot].last_update_time = now_ms();

    /* Latch state; vpad_poll handles continuous 250Hz injection */
    g_slots[slot].pad_state = *st;
    pthread_mutex_unlock(&g_vpad_mutex);
}

void vpad_press_ps_button(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return;

    /* vpad_update sends the press to SceShellUI, and also holds it on the virtual pad for 100 ms */
    pad_state_t st;
    pad_state_neutral(&st);
    st.buttons = PAD_BTN_PS;
    vpad_update(slot, &st);
    usleep(100000);
    pad_state_neutral(&st);
    vpad_update(slot, &st);
    log_line("vpad: Synthesized PS button pressed on slot %d", slot + 1);
}

uint32_t vpad_take_raw_seen(int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return 0;
    pthread_mutex_lock(&g_vpad_mutex);
    uint32_t seen = g_slots[slot].raw_buttons_seen;
    g_slots[slot].raw_buttons_seen = 0;
    pthread_mutex_unlock(&g_vpad_mutex);
    return seen;
}

#ifdef __PROSPERO__
static uint8_t g_remote_seen[MAX_SLOTS][VPAD_REMOTE_LEN];
static int g_remote_logged[MAX_SLOTS];
#endif

int vpad_read_remote(int slot, uint8_t out[VPAD_REMOTE_LEN])
{
    if (slot < 0 || slot >= MAX_SLOTS || !out) return 0;
    memset(out, 0, VPAD_REMOTE_LEN);
    pthread_mutex_lock(&g_vpad_mutex);
    int32_t handle = g_slots[slot].status == VP_READY ? g_slots[slot].handle : -1;
    pthread_mutex_unlock(&g_vpad_mutex);
    if (handle <= 0) return 0;
#ifdef __PROSPERO__
    /* Layout read from the disassembly of FW 11.40: bytes 3-4 look like the two motors, 5-7 the light
     * bar, 9-32 the trigger effect. Not yet seen on the PS5: every change is logged until it is. */
    int ret = scePadVirtualDeviceGetRemoteSetting(handle, out);
    pthread_mutex_lock(&g_vpad_mutex);
    int log_it = g_remote_logged[slot] < (ret == 0 ? 200 : 3);
    if (ret == 0 && memcmp(g_remote_seen[slot], out, VPAD_REMOTE_LEN) == 0) log_it = 0;
    if (log_it) {
        g_remote_logged[slot]++;
        if (ret == 0) memcpy(g_remote_seen[slot], out, VPAD_REMOTE_LEN);
    }
    pthread_mutex_unlock(&g_vpad_mutex);
    if (ret != 0) {
        if (log_it) log_line("vpad: slot %d GetRemoteSetting(%d) -> 0x%08x", slot, handle, (unsigned)ret);
        return 0;
    }
    if (log_it) {
        char hex[VPAD_REMOTE_LEN * 2 + 1];
        for (int i = 0; i < VPAD_REMOTE_LEN; i++) snprintf(hex + i * 2, 3, "%02x", out[i]);
        log_line("vpad: slot %d remote setting %s", slot, hex);
    }
    return 1;
#else
    return 0;
#endif
}

int vpad_get_feedback(int slot, vpad_feedback_t *out)
{
    uint8_t r[VPAD_REMOTE_LEN];
    if (!out || !vpad_read_remote(slot, r)) return 0;
    /* Trigger block at 9: a mask, then L2's effect and R2's, in the order scePadSetTriggerEffect
     * packs them (+0x5bd0). The motors moved at 3-4 in GTA 6 (PS5, 30 Nov). */
    out->large = r[3];
    out->small = r[4];
    memcpy(out->l2_effect, r + 10, TRIGGER_EFFECT_LEN);
    memcpy(out->r2_effect, r + 10 + TRIGGER_EFFECT_LEN, TRIGGER_EFFECT_LEN);
    return 1;
}

void vpad_get_slot_info(int slot, vpad_slot_info_t *out)
{
    if (slot < 0 || slot >= MAX_SLOTS || !out) return;
    pthread_mutex_lock(&g_vpad_mutex);
    out->status = g_slots[slot].status;
    out->handle = g_slots[slot].handle;
    out->alt_handle = g_slots[slot].alt_handle;
    out->device_id = g_slots[slot].device_id;
    out->user_id = g_slots[slot].user_id;
    out->conn_type = g_slots[slot].conn_type;
    snprintf(out->name, sizeof(out->name), "%s", g_slots[slot].name);
    out->battery_level = g_slots[slot].battery_level;
    out->battery_charging = g_slots[slot].battery_charging;
    out->battery_known = g_slots[slot].battery_known;
    out->packets_injected = g_slots[slot].packets_injected;
    out->connected_time = g_slots[slot].connected_time;
    out->last_update_time = g_slots[slot].last_update_time;
    out->last_input = g_slots[slot].last_input;
    out->last_raw_buttons = g_slots[slot].last_raw_buttons;
    out->last_input_time = g_slots[slot].last_input_time;
    out->inputs_received = g_slots[slot].inputs_received;
    pthread_mutex_unlock(&g_vpad_mutex);
}

int vpad_rebind_user(int slot, int32_t user_id)
{
    if (slot < 0 || slot >= MAX_SLOTS) return 0;
    pthread_mutex_lock(&g_vpad_mutex);
    internal_slot_t *s = &g_slots[slot];
    if (s->status != VP_READY) {
        pthread_mutex_unlock(&g_vpad_mutex);
        return 0;
    }

    int32_t target_user = user_id;
#ifdef __PROSPERO__
    if (target_user <= 0) {
        /* Cycle to next logged in user */
        int32_t list[4] = {-1, -1, -1, -1};
        if (sceUserServiceGetLoginUserIdList(list) == 0) {
            /* If current user is list[0], switch to list[1] (if logged in), else list[0] */
            if (s->user_id == list[0] && list[1] > 0) {
                target_user = list[1];
            } else if (s->user_id == list[1] && list[2] > 0) {
                target_user = list[2];
            } else if (list[0] > 0) {
                target_user = list[0];
            }
        }
        if (target_user <= 0) {
            sceUserServiceGetForegroundUser(&target_user);
        }
    }
#else
    if (target_user <= 0) target_user = 0x12611170;
#endif
    if (target_user <= 0) target_user = 0x10000000 + slot;

    s->user_id = target_user;
    uint64_t dev_id = s->device_id;
    int32_t handle = s->handle;
    pthread_mutex_unlock(&g_vpad_mutex);

    log_line("vpad: Rebinding slot %d to user 0x%08x (dev 0x%llx)",
             slot, (unsigned)target_user, (unsigned long long)dev_id);

    int bound = -1;
    if (dev_id > 0) {
        if (g_bind) bound = g_bind(dev_id, target_user);
        if (bound != 0) bound = shellui_remote_bind_device(dev_id, target_user);
    }
    if (handle > 0) {
        shellui_press_ps_button(handle);
    }

    log_line("vpad: slot %d bound to profile 0x%08x", slot, (unsigned)target_user);
    return 1;
}

void vpad_cleanup_all(void)
{
    for (int i = 0; i < MAX_SLOTS; i++) {
        vpad_remove(i);
    }
    restore_privileges();
    g_ready = 0;
}

