#ifndef JSON_H
#define JSON_H

#include <stddef.h>

/* A small JSON reader. obj points at an object's '{'; only its own keys are looked at, not nested ones. */

/* The start of key's value in obj, or NULL. */
const char *json_get(const char *obj, const char *key);

/* Copies key's string value, unescaped. Returns 1 if key holds a string. */
int json_str(const char *obj, const char *key, char *out, size_t n);

/* Walks an array: pass the '[' first, then the returned pointer. Sets *item to the next element's
 * start. Returns NULL when there are no more elements. */
const char *json_next(const char *p, const char **item);

/* Unescapes the string at p (its opening quote) into out. Returns 1 if p is a string. */
int json_str_at(const char *p, char *out, size_t n);

#endif /* JSON_H */
