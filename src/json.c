#include "json.h"

#include <string.h>

static const char *ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* Past the value at p, or NULL if it is malformed */
static const char *skip(const char *p)
{
    p = ws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++)
            if (*p == '\\' && p[1]) p++;
        return *p == '"' ? p + 1 : NULL;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                p = skip(p);
                if (!p) return NULL;
                continue;
            }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') {
                if (--depth == 0) return p + 1;
            }
            p++;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n' && *p != '\t') p++;
    return p;
}

const char *json_get(const char *obj, const char *key)
{
    char name[128];
    const char *p = ws(obj);
    if (!p || *p != '{') return NULL;
    p = ws(p + 1);
    while (p && *p == '"') {
        if (!json_str_at(p, name, sizeof(name))) return NULL;
        p = ws(skip(p));
        if (!p || *p != ':') return NULL;
        const char *val = ws(p + 1);
        if (strcmp(name, key) == 0) return val;
        p = ws(skip(val));
        if (!p || *p != ',') return NULL;
        p = ws(p + 1);
    }
    return NULL;
}

static void put_utf8(char *out, size_t n, size_t *o, unsigned cp)
{
    unsigned char b[4];
    size_t k = 0;
    if (cp < 0x80) b[k++] = (unsigned char)cp;
    else if (cp < 0x800) {
        b[k++] = (unsigned char)(0xC0 | (cp >> 6));
        b[k++] = (unsigned char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        b[k++] = (unsigned char)(0xE0 | (cp >> 12));
        b[k++] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        b[k++] = (unsigned char)(0x80 | (cp & 0x3F));
    } else {
        b[k++] = (unsigned char)(0xF0 | (cp >> 18));
        b[k++] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        b[k++] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        b[k++] = (unsigned char)(0x80 | (cp & 0x3F));
    }
    for (size_t i = 0; i < k && *o + 1 < n; i++) out[(*o)++] = (char)b[i];
}

static unsigned hex4(const char *p)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0xFFFFFFFFu;
    }
    return v;
}

int json_str_at(const char *p, char *out, size_t n)
{
    size_t o = 0;
    p = ws(p);
    if (!p || *p != '"' || n == 0) return 0;
    for (p++; *p && *p != '"'; p++) {
        char c = *p;
        if (c == '\\') {
            c = *++p;
            switch (c) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'u': {
                unsigned cp = hex4(p + 1);
                if (cp == 0xFFFFFFFFu) return 0;
                p += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && p[1] == '\\' && p[2] == 'u') {
                    unsigned lo = hex4(p + 3);
                    if (lo >= 0xDC00 && lo < 0xE000) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                }
                put_utf8(out, n, &o, cp);
                continue;
            }
            case 0: return 0;
            default: break;
            }
        }
        if (o + 1 < n) out[o++] = c;
    }
    out[o] = 0;
    return *p == '"';
}

int json_str(const char *obj, const char *key, char *out, size_t n)
{
    const char *v = json_get(obj, key);
    if (n) out[0] = 0;
    return v && json_str_at(v, out, n);
}

const char *json_next(const char *p, const char **item)
{
    p = ws(p);
    if (!p) return NULL;
    if (*p == '[' || *p == ',') p = ws(p + 1);
    if (!p || !*p || *p == ']') return NULL;
    *item = p;
    return skip(p);
}
