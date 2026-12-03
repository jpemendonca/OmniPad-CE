#ifndef KLOG_PARSE_H
#define KLOG_PARSE_H

#include "util.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define KLOG_PAD_TYPE 22    /* the type the system gives the virtual DualSense */

static inline const char *klog_find_word(const char *line, const char *word)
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

/* Returns the number after a "subType:22" or "deviceType=22" field, or -1 if the line has none. */
static inline long klog_field(const char *line, const char *name)
{
    const char *p = klog_find_word(line, name);
    if (!p) return -1;
    p += strlen(name);
    while (*p == ' ' || *p == ':' || *p == '=') p++;
    return strtol(p, NULL, 0);
}

/* Returns the id of the virtual pad a kernel log line says was added, or 0. Two system processes write
 * the line, as "[DeviceId:0x..][type:1][subType:22" and as "deviceId=0x.. deviceType=22". After rest mode
 * only the second came, and its id was cut two letters short and lost (report AQDP). A lower-case line
 * with no type is ignored: it could be any device. */
static inline uint64_t klog_added_device_id(const char *line)
{
    if (!strstr(line, "DEVICE_ADDED") && !strstr(line, "device_added") && !strstr(line, "DeviceAdded")) return 0;

    long type = klog_field(line, "subType");
    if (type < 0) type = klog_field(line, "subtype");
    if (type < 0) type = klog_field(line, "SubType");
    if (type < 0) type = klog_field(line, "deviceType");
    if (type >= 0 && type != KLOG_PAD_TYPE) return 0;

    const char *p = klog_find_word(line, "DeviceId");
    if (p) return hex_to_u64(p + strlen("DeviceId"));
    p = klog_find_word(line, "deviceId");
    if (p) return type == KLOG_PAD_TYPE ? hex_to_u64(p + strlen("deviceId")) : 0;
    p = klog_find_word(line, "dev_id");
    return p ? hex_to_u64(p + strlen("dev_id")) : 0;
}

#endif /* KLOG_PARSE_H */
