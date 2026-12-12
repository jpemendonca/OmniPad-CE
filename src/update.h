#ifndef UPDATE_H
#define UPDATE_H

#include <stddef.h>
#include <stdint.h>

/* Version marker compiled into the binary so an older copy can read this build's version. */
const char *upd_version_marker(void);

/* Checks <state_dir>/update/OmniPad-CE.elf on start-up. If it is a valid newer OmniPad ELF,
 * sends it to elfldr on 127.0.0.1:9021 and returns 1 so the caller exits without booting.
 * Removes obsolete staged files older than ANYPAD_VERSION. Returns 0 to continue booting. */
int upd_handoff(const char *state_dir);

/* Same as upd_handoff with explicit current version and loopback TCP port. */
int upd_handoff_to(const char *state_dir, const char *current_version, uint16_t port);

/* Starts the thread that looks for a newer release on GitHub (PS5 only). busy says whether a
 * controller is in use; an update is refused while it is. */
void upd_init(const char *state_dir, int (*busy)(void));

/* Stops that thread. */
void upd_stop(void);

/* Writes "update":{current,latest,available,state,error,loaded,total} for /api/state and returns
 * its length. state: idle, checking, downloading, launching, manual (no loader to start it), error. */
int upd_json(char *out, size_t n);

/* Downloads the newer release now and starts it. Returns 0 with err set when there is none, or
 * with err "busy" while a controller is in use. */
int upd_start(char *err, size_t errn);

/* Compares two versions ("v1.2.0", "1.10.3-label"): <0, 0 or >0. Labels are not compared. */
int upd_version_cmp(const char *a, const char *b);

/* Reads GitHub's latest release: its tag, and the link and SHA-256 (64 hex) of the payload asset.
 * Returns 1, or 0 with err set. */
int upd_parse_release(const char *json, char *tag, size_t tn, char *url, size_t un, char *sha, size_t sn,
                      char *err, size_t errn);

/* 1 when the file at path is an ELF of a plausible size whose SHA-256 is sha (hex); 0 with err set. */
int upd_file_ok(const char *path, const char *sha, char *err, size_t errn);

#endif /* UPDATE_H */
