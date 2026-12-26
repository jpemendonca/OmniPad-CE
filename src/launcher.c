#include "launcher.h"
#include "log.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* The tile is an app with no executable: a param.json in the Media category
 * (applicationCategoryType 65536) whose deeplinkUri the console opens in its browser,
 * plus an icon. Registered with sceAppInstUtil, as ps5-web-file-manager (owendswang)
 * does after ftpsrv and websrv. */

#define LAUNCHER_TITLE_ID "OMNP00001"
#define LAUNCHER_DIR      "/user/app/" LAUNCHER_TITLE_ID
#define LAUNCHER_APPMETA  "/user/appmeta/" LAUNCHER_TITLE_ID

#ifdef __PROSPERO__
#include <ps5/kernel.h>
#include "launcher_icon.h"

#define AUTHID_SYSTEM    0x4801000000000013ULL
#define ERR_ALREADY_INIT ((int)0x80B21161U)

int sceAppInstUtilInitialize(void);
int sceAppInstUtilAppInstallAll(void *);

static void *resolve_appinst(const char *nid)
{
    uint32_t handle = 0;
    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) != 0) return NULL;
    return (void *)kernel_dynlib_resolve(-1, handle, nid);
}

static int init_appinst(void)
{
    int err = sceAppInstUtilInitialize();
    return err == ERR_ALREADY_INIT ? 0 : err;
}

static int app_is_installed(void)
{
    int (*exists)(const char *, int *) = (int (*)(const char *, int *))resolve_appinst("kUT4RpxclMQ");
    if (exists) {
        int e = 0;
        if (exists(LAUNCHER_TITLE_ID, &e) == 0) return e != 0;
    }
    struct stat st;
    return stat(LAUNCHER_APPMETA, &st) == 0 && S_ISDIR(st.st_mode);
}

/* 1 when path holds exactly data */
static int same_content(const char *path, const void *data, size_t len)
{
    static char old[256 * 1024];
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(old, 1, sizeof(old), f);
    fclose(f);
    return n == len && memcmp(old, data, len) == 0;
}

/* Writes path only when its content differs, so an unchanged tile is not re-registered */
static int write_if_changed(const char *path, const void *data, size_t len, int *changed)
{
    if (same_content(path, data, len)) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = 0;
    if (ok) *changed = 1;
    return ok ? 0 : -1;
}

/* An installed tile keeps the link it was installed with: a new param.json is taken only after
 * an uninstall */
static void unregister_app(void)
{
    int (*uninstall)(const char *) = (int (*)(const char *))resolve_appinst("Sx4TTyrQccE");
    if (!uninstall) {
        log_line("launcher: sceAppInstUtilAppUnInstall not found, the old tile keeps its link");
        return;
    }
    int err = uninstall(LAUNCHER_TITLE_ID);
    if (err) {
        uint64_t mine = kernel_get_ucred_authid(-1);
        if (mine && mine != AUTHID_SYSTEM) {
            kernel_set_ucred_authid(-1, AUTHID_SYSTEM);
            err = uninstall(LAUNCHER_TITLE_ID);
            kernel_set_ucred_authid(-1, mine);
        }
    }
    log_line("launcher: old tile removed to take the new link (0x%08x)", (unsigned)err);
}

static int register_once(const char **method)
{
    int (*install_title_dir)(const char *, const char *, void *) =
        (int (*)(const char *, const char *, void *))resolve_appinst("Wudg3Xe3heE");
    if (install_title_dir) {
        int err = install_title_dir(LAUNCHER_TITLE_ID, "/user/app/", NULL);
        *method = "AppInstallTitleDir";
        if (err == 0) return 0;
        log_line("launcher: AppInstallTitleDir failed (0x%08x), trying AppInstallAll", (unsigned)err);
    }
    *method = "AppInstallAll";
    return sceAppInstUtilAppInstallAll(NULL);
}

int launcher_install(int port)
{
    char param[512];
    int len = snprintf(param, sizeof(param),
        "{\n"
        "  \"applicationCategoryType\": 65536,\n"
        "  \"titleId\": \"%s\",\n"
        "  \"deeplinkUri\": \"http://127.0.0.1:%d/start\",\n"
        "  \"localizedParameters\": {\n"
        "    \"defaultLanguage\": \"en-US\",\n"
        "    \"en-US\": { \"titleName\": \"OmniPad\" },\n"
        "    \"pt-BR\": { \"titleName\": \"OmniPad\" }\n"
        "  }\n"
        "}\n", LAUNCHER_TITLE_ID, port);

    int init_err = init_appinst();
    /* The uninstall takes the tile's files with it, so it goes before the files are written
     * (PS5, 16 Nov) */
    struct stat st;
    if (!init_err && stat(LAUNCHER_DIR "/sce_sys/param.json", &st) == 0 &&
        !same_content(LAUNCHER_DIR "/sce_sys/param.json", param, (size_t)len)) {
        unregister_app();
    }

    if ((mkdir("/user/app", 0700) && errno != EEXIST) ||
        (mkdir(LAUNCHER_DIR, 0755) && errno != EEXIST) ||
        (mkdir(LAUNCHER_DIR "/sce_sys", 0755) && errno != EEXIST)) {
        log_line("launcher: cannot create %s (%s)", LAUNCHER_DIR, strerror(errno));
        return 0;
    }
    int changed = 0;
    if (write_if_changed(LAUNCHER_DIR "/sce_sys/param.json", param, (size_t)len, &changed) != 0 ||
        write_if_changed(LAUNCHER_DIR "/sce_sys/icon0.png", LAUNCHER_ICON, LAUNCHER_ICON_LEN, &changed) != 0) {
        log_line("launcher: cannot write the tile files (%s)", strerror(errno));
        return 0;
    }
    /* Registered on every start, as the reference does: a tile removed from the home
     * screen comes back even when its files were left in place */
    const char *method = "init";
    int err = init_err;
    if (!err) err = register_once(&method);
    if (err) {
        uint64_t mine = kernel_get_ucred_authid(-1);
        if (mine && mine != AUTHID_SYSTEM) {
            int (*term)(void) = (int (*)(void))resolve_appinst("kLLazhNh6d4");
            log_line("launcher: %s failed (0x%08x) with current rights, retrying with system rights",
                     method, (unsigned)err);
            kernel_set_ucred_authid(-1, AUTHID_SYSTEM);
            if (term && !init_err) term();
            err = init_appinst();
            if (!err) err = register_once(&method);
            else method = "init";
            kernel_set_ucred_authid(-1, mine);
        }
    }
    if (err) {
        if (app_is_installed()) {
            log_line("launcher: %s returned 0x%08x, but the tile is already registered (opens http://127.0.0.1:%d/start)",
                     method, (unsigned)err, port);
            return 1;
        }
        log_line("launcher: registering the tile failed at %s (0x%08x)", method, (unsigned)err);
        return 0;
    }
    log_line("launcher: OmniPad tile %s in the Media tab via %s (opens http://127.0.0.1:%d/start)",
             changed ? "installed" : "checked", method, port);
    return 1;
}

#else

int launcher_install(int port)
{
    (void)port;
    return 1;
}

#endif
