#include "trigger_feedback.h"
#include "log.h"
#include "rest.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* The virtual pad's output has twelve separate destinations.
 * Field 5 has a side mask and two 11-byte effects, L2 first. See SPECS.md. */
typedef struct {
    uint32_t device, reserved;
    void *field[12];
} output_request_t;

typedef struct {
    uint32_t state[2];
    uint8_t mode, flags[2], reserved;
} trigger_packet_t;

_Static_assert(sizeof(output_request_t) == 104 && offsetof(output_request_t, field) == 8, "pad output ABI");
_Static_assert(sizeof(trigger_packet_t) == 12 && offsetof(trigger_packet_t, mode) == 8, "trigger ABI");

#ifdef __PROSPERO__
extern int32_t scePadVirtualDeviceInsertTriggerInternalState(int32_t device, const trigger_packet_t *packet);
#endif

typedef struct {
    uint8_t mode;
    unsigned zones;
} effect_t;

typedef struct {
    int32_t device;
    long connected_at, next_read, next_refresh, next_log;
    int disabled, seen, active;
    effect_t effect[2];
    trigger_packet_t sent;
    unsigned changes;
} feedback_t;

static feedback_t slots[MAX_SLOTS];
static int output_fd = -1;

#ifdef __PROSPERO__
static int read_effects(int32_t device, uint8_t block[24])
{
    if (output_fd < 0) output_fd = open("/dev/hid", O_RDONLY);
    if (output_fd < 0) return errno ? errno : EIO;

    /* Read only the virtual device already receiving this slot's input.
     * Use the known output request layout, not a guessed libScePad wrapper. */
    uint64_t fields[12][4] = {{0}};
    output_request_t request = { .device = (uint32_t)device };
    for (int i = 0; i < 12; ++i) request.field[i] = fields[i];
    if (ioctl(output_fd, 0x80684830UL, &request) != 0) return errno ? errno : EIO;
    memcpy(block, fields[4], 24);
    return 0;
}

static int send_state(int32_t device, const trigger_packet_t *packet)
{
    return scePadVirtualDeviceInsertTriggerInternalState(device, packet);
}
#else
/* Host tests supply the two operations without opening a device. */
extern int read_effects(int32_t device, uint8_t block[24]);
extern int send_state(int32_t device, const trigger_packet_t *packet);
#endif

static unsigned effect_state(effect_t effect, uint8_t travel)
{
    if (!effect.zones) return 0;
    unsigned zone = ((unsigned)travel * 10) >> 8;
    unsigned here = 1u << zone;
    int engaged = travel >= 8 && (effect.zones & here);
    switch (effect.mode) {
    case 0x21: return engaged ? 2 : 1;   /* feedback */
    case 0x26: return engaged ? 7 : 6;   /* vibration */
    case 0x25: {                         /* weapon: start and break points */
        unsigned start = effect.zones & (0u - effect.zones);
        unsigned end = effect.zones ^ start;
        if (!end || (end & (end - 1))) return 0;
        if (travel < 8 || here < start) return 3;
        return here < end ? 4 : 5;
    }
    default: return 0;
    }
}

static void update_effects(feedback_t *s, const uint8_t block[24])
{
    /* A one-sided command must leave the other trigger alone. */
    for (unsigned i = 0; i < 2; ++i) {
        if (!(block[0] & (1u << i))) continue;
        const uint8_t *p = block + 1 + 11 * i;
        s->effect[i].mode = p[0];
        s->effect[i].zones = p[1] | ((p[2] & 3u) << 8);
    }
}

void trigger_feedback_poll(int slot, int32_t id, long connected_at, long now, uint8_t l2, uint8_t r2)
{
    if (slot < 0 || slot >= MAX_SLOTS || id <= 0 || rest_quiet()) return;
    feedback_t *s = &slots[slot];
    if (s->device != id || s->connected_at != connected_at) {
        *s = (feedback_t){ .device = id, .connected_at = connected_at };
        log_line("trigger: slot %d virtual device %d, virtual trigger feedback enabled", slot, id);
    }
    if (s->disabled) return;
    if (now >= s->next_read) {
        uint8_t block[24] = {0};
        int rc = read_effects(id, block);
        if (rc || (block[0] & ~3u)) {
            /* If an active command disappeared with the reader, release it once. */
            int clear_rc = 0;
            if (s->active && !rest_quiet()) {
                trigger_packet_t clear = {0};
                clear_rc = send_state(id, &clear);
            }
            log_line("trigger: slot %d output read %d mask %#x clear %#x, regular input only",
                     slot, rc, block[0], (unsigned)clear_rc);
            s->disabled = 1;
            return;
        }
        s->next_read = now + 10;
        update_effects(s, block);
        if (!s->seen) {
            log_line("trigger: slot %d output mask %#x modes %02x/%02x", slot, block[0], block[1], block[12]);
            s->seen = 1;
        }
    }
    /* Internal status words are experimental. Keep the unverified trailing fields zero. */
    trigger_packet_t packet = { .state = {effect_state(s->effect[0], l2), effect_state(s->effect[1], r2)} };
    int active = packet.state[0] || packet.state[1];
    int changed = packet.state[0] != s->sent.state[0] || packet.state[1] != s->sent.state[1];
    if ((changed || (active && now >= s->next_refresh)) && !rest_quiet()) {
        int rc = send_state(id, &packet);
        if (rc) {
            log_line("trigger: slot %d insert error %#x states %u/%u, regular input only",
                     slot, (unsigned)rc, packet.state[0], packet.state[1]);
            s->disabled = 1;
            return;
        }
        s->sent = packet;
        s->next_refresh = now + 100;
        s->changes += changed;
    }
    if (s->active != active || (changed && now >= s->next_log) ||
        ((active || l2 >= 30 || r2 >= 30) && now >= s->next_log + 4800)) {
        log_line("trigger: slot %d modes %02x/%02x zones %03x/%03x travel %u/%u states %u/%u changes %u",
                 slot, s->effect[0].mode, s->effect[1].mode, s->effect[0].zones, s->effect[1].zones,
                 l2, r2, s->sent.state[0], s->sent.state[1], s->changes);
        s->next_log = now + 200;
    }
    s->active = active;
}

void trigger_feedback_close(void)
{
    if (output_fd >= 0) close(output_fd);
    output_fd = -1;
    memset(slots, 0, sizeof(slots));
}
