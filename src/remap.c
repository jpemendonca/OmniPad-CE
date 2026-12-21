#include "remap.h"

#include "log.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define MAX_COMBO 3
#define RULES_TEXT 448   /* room for REMAP_MAX_RULES of the longest rule, dead zones, and swipe config */
#define OFF_NAME   "none" /* a rule's target that turns its source off */
#define DEADZONE_MAX 99
#define SWIPE_DURATION_MS 180
#define SWIPE_TAP_MS       60
#define SWIPE_STICK_ON     76
#define SWIPE_STICK_OFF    45
#define TOUCH_MAX_X      1920
#define TOUCH_CENTER_X    960
#define TOUCH_CENTER_Y    471
#define TOUCH_TOP_Y       180
#define TOUCH_BOTTOM_Y    760
#define TOUCH_LEFT_X      360
#define TOUCH_RIGHT_X    1560

typedef struct {
    uint32_t from, to;
    int      nfrom;
} rule_t;

typedef struct {
    uint16_t vid, pid;
    int      nrules;
    rule_t   rules[REMAP_MAX_RULES];
    uint8_t  deadzone[2];   /* left and right stick, percent of the travel; 0 = off */
    uint32_t swipe_btn;     /* trigger button for touchpad swipes; 0 = off */
    uint8_t  swipe_axis;    /* SWIPE_AXIS_DPAD, SWIPE_AXIS_LEFT, SWIPE_AXIS_RIGHT */
} pad_rules_t;

static const char *const k_deadzones[2] = { "deadzone_left", "deadzone_right" };
static const char *const k_swipe_axes[3] = { "dpad", "left", "right" };

static const struct { const char *name; uint32_t bit; } k_buttons[] = {
    { "cross", PAD_BTN_CROSS }, { "circle", PAD_BTN_CIRCLE }, { "square", PAD_BTN_SQUARE },
    { "triangle", PAD_BTN_TRIANGLE }, { "l1", PAD_BTN_L1 }, { "r1", PAD_BTN_R1 },
    { "l2", PAD_BTN_L2 }, { "r2", PAD_BTN_R2 }, { "l3", PAD_BTN_L3 }, { "r3", PAD_BTN_R3 },
    { "options", PAD_BTN_OPTIONS }, { "create", PAD_BTN_CREATE }, { "touchpad", PAD_BTN_TOUCHPAD },
    { "ps", PAD_BTN_PS }, { "up", PAD_DPAD_UP }, { "down", PAD_DPAD_DOWN },
    { "left", PAD_DPAD_LEFT }, { "right", PAD_DPAD_RIGHT },
};
#define NBUTTONS (sizeof k_buttons / sizeof k_buttons[0])

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pad_rules_t g_pads[REMAP_MAX_PADS];
static int g_npads;
static atomic_int g_active;
static char g_path[256];

static uint32_t button_by_name(const char *s, size_t n)
{
    for (size_t i = 0; i < NBUTTONS; i++)
        if (strlen(k_buttons[i].name) == n && strncmp(k_buttons[i].name, s, n) == 0) return k_buttons[i].bit;
    return 0;
}

static const char *button_name(uint32_t bit)
{
    if (bit == 0) return OFF_NAME;
    for (size_t i = 0; i < NBUTTONS; i++) if (k_buttons[i].bit == bit) return k_buttons[i].name;
    return "?";
}

/* Reads "a+b=c". "a=none" turns a off, for a pad whose worn trigger presses itself (issue 20).
 * PS is refused as a source: it is how a user reaches the profile screen, and a rule must never
 * be able to take it away. */
static int parse_rule(const char *s, size_t n, rule_t *r)
{
    const char *eq = memchr(s, '=', n);
    const char *p = s;

    if (!eq) return 0;
    size_t to_len = (size_t)(s + n - eq - 1);
    int off = to_len == strlen(OFF_NAME) && strncmp(eq + 1, OFF_NAME, to_len) == 0;
    r->to = off ? 0 : button_by_name(eq + 1, to_len);
    r->from = 0;
    r->nfrom = 0;
    if (!r->to && !off) return 0;
    while (p < eq) {
        const char *plus = memchr(p, '+', (size_t)(eq - p));
        const char *end = plus ? plus : eq;
        uint32_t bit = button_by_name(p, (size_t)(end - p));
        if (!bit || bit == PAD_BTN_PS || (r->from & bit) || r->nfrom == MAX_COMBO) return 0;
        r->from |= bit;
        r->nfrom++;
        p = plus ? plus + 1 : eq;
        if (plus && p == eq) return 0;
    }
    if (!r->nfrom || (r->nfrom == 1 && r->from == r->to)) return 0;
    return 1;
}

/* Reads "deadzone_left=N" or "deadzone_right=N", N from 0 to DEADZONE_MAX. Returns 1 and sets
 * the zone, 0 if the text is not a dead zone, -1 if it is one with a bad value or a second time,
 * as a button listed twice is refused. `seen` holds a bit per stick already read. */
static int parse_deadzone(const char *s, size_t n, pad_rules_t *out, unsigned *seen)
{
    for (int i = 0; i < 2; i++) {
        size_t k = strlen(k_deadzones[i]);
        if (n < k + 1 || strncmp(s, k_deadzones[i], k) != 0 || s[k] != '=') continue;
        if (n == k + 1 || n > k + 3 || (*seen & (1u << i))) return -1;
        int pct = 0;
        for (size_t j = k + 1; j < n; j++) {
            if (s[j] < '0' || s[j] > '9') return -1;
            pct = pct * 10 + (s[j] - '0');
        }
        if (pct > DEADZONE_MAX) return -1;
        out->deadzone[i] = (uint8_t)pct;
        *seen |= 1u << i;
        return 1;
    }
    return 0;
}

/* Reads "swipe_btn=<button>" or "swipe_axis=<dpad|left|right>". Returns 1 if matched,
 * 0 if not a swipe key, -1 if invalid or duplicated. PS is refused as swipe_btn. */
static int parse_swipe(const char *s, size_t n, pad_rules_t *out, unsigned *seen)
{
    const char *bk = "swipe_btn=";
    const char *ak = "swipe_axis=";
    size_t bl = strlen(bk), al = strlen(ak);

    if (n >= bl && strncmp(s, bk, bl) == 0) {
        if (*seen & 1u) return -1;
        uint32_t bit = button_by_name(s + bl, n - bl);
        if (!bit || bit == PAD_BTN_PS) return -1;
        out->swipe_btn = bit;
        *seen |= 1u;
        return 1;
    }
    if (n >= al && strncmp(s, ak, al) == 0) {
        if (*seen & 2u) return -1;
        for (uint8_t i = 0; i < 3; i++) {
            size_t kl = strlen(k_swipe_axes[i]);
            if (n - al == kl && strncmp(s + al, k_swipe_axes[i], kl) == 0) {
                out->swipe_axis = i;
                *seen |= 2u;
                return 1;
            }
        }
        return -1;
    }
    return 0;
}

static int has_rules(const pad_rules_t *pad)
{
    return pad->nrules || pad->deadzone[0] || pad->deadzone[1] || pad->swipe_btn;
}

/* Radial dead zone: inside it the stick rests at the centre, outside it the rest of the travel
 * is stretched back to the full range, so the stick still reaches its edge and does not jump at
 * the border. A full diagonal comes out on the circle, about 218 per axis instead of 255. */
static float deadzone_sqrt(float v)
{
    float r = v > 1.0f ? v : 1.0f;
    for (int i = 0; i < 16; i++) r = 0.5f * (r + v / r);   /* Newton: the payload links no libm */
    return r;
}

static uint8_t deadzone_axis(float n)
{
    int v = 128 + (int)(n * 127.0f + (n >= 0.0f ? 0.5f : -0.5f));
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void deadzone_apply(uint8_t *x, uint8_t *y, int pct)
{
    float nx = ((int)*x - 128) / 127.0f, ny = ((int)*y - 128) / 127.0f;
    float d = pct / 100.0f, m2 = nx * nx + ny * ny;

    if (m2 <= d * d) {
        *x = 128;
        *y = 128;
        return;
    }
    float m = deadzone_sqrt(m2);
    float k = (m - d) / (1.0f - d);
    if (k > 1.0f) k = 1.0f;
    *x = deadzone_axis(nx * k / m);
    *y = deadzone_axis(ny * k / m);
}

/* Longer combos come first: L3+R3 must win over a rule for L3 alone. */
static void insert_rule(pad_rules_t *out, const rule_t *r)
{
    int i = out->nrules++;
    while (i > 0 && out->rules[i - 1].nfrom < r->nfrom) {
        out->rules[i] = out->rules[i - 1];
        i--;
    }
    out->rules[i] = *r;
}

static int parse_rules(const char *text, pad_rules_t *out)
{
    const char *p = text;

    out->nrules = 0;
    unsigned zones_seen = 0, swipe_seen = 0;

    out->deadzone[0] = out->deadzone[1] = 0;
    out->swipe_btn = 0;
    out->swipe_axis = SWIPE_AXIS_DPAD;
    while (*p) {
        const char *comma = strchr(p, ',');
        size_t n = comma ? (size_t)(comma - p) : strlen(p);
        int dz = parse_deadzone(p, n, out, &zones_seen);
        if (dz < 0) return 0;
        int sw = dz ? 0 : parse_swipe(p, n, out, &swipe_seen);
        if (sw < 0) return 0;
        if (!dz && !sw) {
            rule_t r;
            if (out->nrules == REMAP_MAX_RULES || !parse_rule(p, n, &r)) return 0;
            for (int i = 0; i < out->nrules; i++) if (out->rules[i].from == r.from) return 0;
            insert_rule(out, &r);
        }
        if (!comma) break;
        p = comma + 1;
        if (!*p) return 0;
    }
    if (!out->swipe_btn) out->swipe_axis = SWIPE_AXIS_DPAD;
    return 1;
}

static void format_rules(const pad_rules_t *pad, char *out, size_t n)
{
    size_t len = 0;

    out[0] = 0;
    for (int i = 0; i < pad->nrules; i++) {
        const rule_t *r = &pad->rules[i];
        int first = 1;
        if (i) len += (size_t)snprintf(out + len, n - len, ",");
        for (size_t b = 0; b < NBUTTONS; b++) {
            if (!(r->from & k_buttons[b].bit)) continue;
            len += (size_t)snprintf(out + len, n - len, "%s%s", first ? "" : "+", k_buttons[b].name);
            first = 0;
        }
        len += (size_t)snprintf(out + len, n - len, "=%s", button_name(r->to));
    }
    for (int i = 0; i < 2; i++) {
        if (!pad->deadzone[i]) continue;
        len += (size_t)snprintf(out + len, n - len, "%s%s=%u", len ? "," : "", k_deadzones[i], pad->deadzone[i]);
    }
    if (pad->swipe_btn) {
        len += (size_t)snprintf(out + len, n - len, "%sswipe_btn=%s", len ? "," : "", button_name(pad->swipe_btn));
        if (pad->swipe_axis != SWIPE_AXIS_DPAD && pad->swipe_axis < 3)
            len += (size_t)snprintf(out + len, n - len, ",swipe_axis=%s", k_swipe_axes[pad->swipe_axis]);
    }
}

static pad_rules_t *find_pad(uint16_t vid, uint16_t pid)
{
    for (int i = 0; i < g_npads; i++) if (g_pads[i].vid == vid && g_pads[i].pid == pid) return &g_pads[i];
    return NULL;
}

static void set_locked(uint16_t vid, uint16_t pid, const pad_rules_t *rules)
{
    pad_rules_t *pad = find_pad(vid, pid);

    if (!has_rules(rules)) {
        if (pad) *pad = g_pads[--g_npads];
    } else {
        if (!pad) pad = &g_pads[g_npads++];
        *pad = *rules;
        pad->vid = vid;
        pad->pid = pid;
    }
    atomic_store(&g_active, g_npads > 0);
}

static int save_locked(void)
{
    char tmp[sizeof g_path + 4];
    FILE *f;

    if (!g_path[0]) return 1;
    snprintf(tmp, sizeof tmp, "%s.tmp", g_path);
    f = fopen(tmp, "w");
    if (!f) {
        log_line("remap: cannot write %s", tmp);
        return 0;
    }
    for (int i = 0; i < g_npads; i++) {
        char text[RULES_TEXT];
        format_rules(&g_pads[i], text, sizeof text);
        fprintf(f, "%04x:%04x %s\n", g_pads[i].vid, g_pads[i].pid, text);
    }
    if (fclose(f) != 0 || rename(tmp, g_path) != 0) {
        log_line("remap: cannot save %s", g_path);
        return 0;
    }
    return 1;
}

void remap_init(const char *path)
{
    char line[RULES_TEXT + 16];
    FILE *f;

    pthread_mutex_lock(&g_lock);
    g_npads = 0;
    atomic_store(&g_active, 0);
    snprintf(g_path, sizeof g_path, "%s", path);
    f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        unsigned vid, pid;
        char text[RULES_TEXT];
        pad_rules_t rules;
        if (sscanf(line, "%x:%x %447s", &vid, &pid, text) != 3 || !parse_rules(text, &rules) ||
            (!find_pad((uint16_t)vid, (uint16_t)pid) && g_npads == REMAP_MAX_PADS)) {
            log_line("remap: line ignored: %s", line);
            continue;
        }
        set_locked((uint16_t)vid, (uint16_t)pid, &rules);
    }
    if (f) fclose(f);
    if (g_npads) log_line("remap: rules for %d controller model(s)", g_npads);
    pthread_mutex_unlock(&g_lock);
}

int remap_active(void)
{
    return atomic_load(&g_active);
}

void remap_apply(pad_state_t *st)
{
    const uint32_t in = st->buttons;
    uint32_t drop = 0, add = 0, used = 0;
    uint8_t l2 = st->l2, r2 = st->r2;

    pthread_mutex_lock(&g_lock);
    const pad_rules_t *pad = find_pad(st->vid, st->pid);
    for (int i = 0; pad && i < pad->nrules; i++) {
        const rule_t *r = &pad->rules[i];
        /* A trigger with a rule of its own leaves its axis, or a light touch under the digital
         * threshold would still reach the game */
        if (r->from == PAD_BTN_L2) l2 = 0;
        if (r->from == PAD_BTN_R2) r2 = 0;
    }
    for (int i = 0; pad && i < pad->nrules; i++) {
        const rule_t *r = &pad->rules[i];
        uint8_t level = r->from == PAD_BTN_L2 ? st->l2 : r->from == PAD_BTN_R2 ? st->r2 : 255;
        int analog = r->from == PAD_BTN_L2 || r->from == PAD_BTN_R2;
        int on = (in & r->from) == r->from && !(used & r->from);
        if (on) {
            used |= r->from;
            drop |= r->from;
            add |= r->to;
        }
        /* One trigger onto the other carries its travel, also below the digital threshold */
        if (on || analog) {
            if (r->to == PAD_BTN_L2 && level > l2) l2 = level;
            if (r->to == PAD_BTN_R2 && level > r2) r2 = level;
        }
    }
    const int dz_left = pad ? pad->deadzone[0] : 0, dz_right = pad ? pad->deadzone[1] : 0;
    pthread_mutex_unlock(&g_lock);
    if (!pad) return;
    st->buttons = (in & ~drop) | add;
    st->l2 = l2;
    st->r2 = r2;
    if (dz_left) deadzone_apply(&st->lx, &st->ly, dz_left);
    if (dz_right) deadzone_apply(&st->rx, &st->ry, dz_right);
}

void remap_swipe_reset(remap_swipe_state_t *sw)
{
    if (!sw) return;
    memset(sw, 0, sizeof(*sw));
}

static uint8_t swipe_stick_dir(uint8_t x, uint8_t y, uint8_t prev)
{
    int dx = (int)x - 128, dy = (int)y - 128;
    int ax = dx < 0 ? -dx : dx;
    int ay = dy < 0 ? -dy : dy;
    int th = prev ? SWIPE_STICK_OFF : SWIPE_STICK_ON;

    if (ax < th && ay < th) return SWIPE_NONE;
    if (ax >= ay) return dx < 0 ? SWIPE_LEFT : SWIPE_RIGHT;
    return dy < 0 ? SWIPE_UP : SWIPE_DOWN;
}

static uint8_t swipe_dpad_dir(uint32_t buttons)
{
    if (buttons & PAD_DPAD_UP) return SWIPE_UP;
    if (buttons & PAD_DPAD_DOWN) return SWIPE_DOWN;
    if (buttons & PAD_DPAD_LEFT) return SWIPE_LEFT;
    if (buttons & PAD_DPAD_RIGHT) return SWIPE_RIGHT;
    return SWIPE_NONE;
}

void remap_swipe_input(pad_state_t *st, remap_swipe_state_t *sw, long now_ms)
{
    if (!st || !sw) return;

    pthread_mutex_lock(&g_lock);
    const pad_rules_t *pad = find_pad(st->vid, st->pid);
    uint32_t btn = pad ? pad->swipe_btn : 0;
    uint8_t axis = pad ? pad->swipe_axis : SWIPE_AXIS_DPAD;
    pthread_mutex_unlock(&g_lock);

    if (!btn) {
        sw->held = 0;
        sw->used = 0;
        sw->last_dir = SWIPE_NONE;
        return;
    }

    int held = (st->buttons & btn) != 0;
    if (held) {
        if (!sw->held) {
            sw->held = 1;
            sw->used = 0;
            sw->last_dir = SWIPE_NONE;
        }
        /* Suppress trigger button while held; if no swipe fires, release sends a brief tap */
        st->buttons &= ~btn;
        if (btn == PAD_BTN_L2) st->l2 = 0;
        if (btn == PAD_BTN_R2) st->r2 = 0;

        uint8_t dir = SWIPE_NONE;
        if (axis == SWIPE_AXIS_DPAD) {
            dir = swipe_dpad_dir(st->buttons);
            if (dir || sw->used)
                st->buttons &= ~(PAD_DPAD_UP | PAD_DPAD_DOWN | PAD_DPAD_LEFT | PAD_DPAD_RIGHT);
        } else if (axis == SWIPE_AXIS_LEFT) {
            dir = swipe_stick_dir(st->lx, st->ly, sw->last_dir);
            if (dir || sw->used) { st->lx = 128; st->ly = 128; }
        } else {
            dir = swipe_stick_dir(st->rx, st->ry, sw->last_dir);
            if (dir || sw->used) { st->rx = 128; st->ry = 128; }
        }

        if (dir && dir != sw->last_dir) {
            sw->used = 1;
            sw->swipe_dir = dir;
            sw->swipe_start_ms = now_ms;
            sw->touch_id = (uint8_t)((sw->touch_id % 127) + 1);
            sw->tap_end_ms = 0;
            sw->tap_btn = 0;
        }
        sw->last_dir = dir;
    } else if (sw->held) {
        sw->held = 0;
        sw->last_dir = SWIPE_NONE;
        if (!sw->used) {
            sw->tap_btn = btn;
            sw->tap_end_ms = now_ms + SWIPE_TAP_MS;
        }
        sw->used = 0;
    }
}

int remap_swipe_frame(remap_swipe_state_t *sw, long now_ms, uint32_t *buttons,
                      uint8_t *touch_down, uint16_t *touch_x, uint16_t *touch_y, uint8_t *touch_id)
{
    if (!sw) return SWIPE_NONE;

    if (sw->tap_btn) {
        if (now_ms < sw->tap_end_ms) {
            if (buttons) *buttons |= sw->tap_btn;
        } else {
            sw->tap_btn = 0;
            sw->tap_end_ms = 0;
        }
    }

    if (!sw->swipe_dir) return SWIPE_NONE;
    long elapsed = now_ms - sw->swipe_start_ms;
    if (elapsed < 0 || elapsed >= SWIPE_DURATION_MS) {
        sw->swipe_dir = SWIPE_NONE;
        return SWIPE_NONE;
    }

    /* Quadratic ease-out from edge-near start to opposite edge */
    float t = (float)elapsed / (float)SWIPE_DURATION_MS;
    float e = 1.0f - (1.0f - t) * (1.0f - t);
    float x = TOUCH_CENTER_X, y = TOUCH_CENTER_Y;
    if (sw->swipe_dir == SWIPE_UP)         y = TOUCH_BOTTOM_Y + (TOUCH_TOP_Y - TOUCH_BOTTOM_Y) * e;
    else if (sw->swipe_dir == SWIPE_DOWN)  y = TOUCH_TOP_Y + (TOUCH_BOTTOM_Y - TOUCH_TOP_Y) * e;
    else if (sw->swipe_dir == SWIPE_LEFT)  x = TOUCH_RIGHT_X + (TOUCH_LEFT_X - TOUCH_RIGHT_X) * e;
    else if (sw->swipe_dir == SWIPE_RIGHT) x = TOUCH_LEFT_X + (TOUCH_RIGHT_X - TOUCH_LEFT_X) * e;

    if (touch_down) *touch_down = 1;
    if (touch_x) *touch_x = (uint16_t)(x < 0 ? 0 : x > TOUCH_MAX_X ? TOUCH_MAX_X : x + 0.5f);
    if (touch_y) *touch_y = (uint16_t)(y < 0 ? 0 : y > 942 ? 942 : y + 0.5f);
    if (touch_id) *touch_id = sw->touch_id ? sw->touch_id : 1;
    return sw->swipe_dir;
}

int remap_set(uint16_t vid, uint16_t pid, const char *rules)
{
    pad_rules_t parsed;
    int ok;

    if (!parse_rules(rules, &parsed)) {
        log_line("remap: rules not understood for %04x:%04x: %s", vid, pid, rules);
        return 0;
    }
    pthread_mutex_lock(&g_lock);
    if (has_rules(&parsed) && !find_pad(vid, pid) && g_npads == REMAP_MAX_PADS) {
        pthread_mutex_unlock(&g_lock);
        log_line("remap: no room for %04x:%04x", vid, pid);
        return 0;
    }
    set_locked(vid, pid, &parsed);
    ok = save_locked();
    pthread_mutex_unlock(&g_lock);
    log_line("remap: %04x:%04x now has %d rule(s), dead zones left %u%% right %u%%, swipe %s/%s", vid, pid,
             parsed.nrules, parsed.deadzone[0], parsed.deadzone[1],
             parsed.swipe_btn ? button_name(parsed.swipe_btn) : "off",
             parsed.swipe_axis < 3 ? k_swipe_axes[parsed.swipe_axis] : "?");
    return ok;
}

int remap_json(char *out, int n)
{
    int len = snprintf(out, (size_t)n, "{\"pads\":[");

    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_npads && len < n; i++) {
        char text[RULES_TEXT];
        format_rules(&g_pads[i], text, sizeof text);
        len += snprintf(out + len, (size_t)(n - len), "%s{\"vid\":%u,\"pid\":%u,\"rules\":\"%s\"}",
                        i ? "," : "", g_pads[i].vid, g_pads[i].pid, text);
    }
    pthread_mutex_unlock(&g_lock);
    if (len < n) len += snprintf(out + len, (size_t)(n - len), "]}");
    return len;
}
