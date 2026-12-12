/* Self-update (src/update.c): versions, GitHub's answer, the SHA-256, the file check, and
 * start-up handoff over a local TCP fake elfldr. What the PC cannot run: the HTTPS requests. */
#include "log.h"
#include "sha256.h"
#include "update.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int failures, checks;
static char g_root[256];

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static const char *k_release =
    "{\"tag_name\":\"v1.8.0\",\"name\":\"1.8.0\",\"body\":\"notes\",\"author\":{\"name\":\"x\"},\"assets\":["
    "{\"name\":\"payloads.json\",\"browser_download_url\":\"https://github.com/o/r/releases/download/v1.8.0/payloads.json\",\"digest\":\"sha256:00\"},"
    "{\"name\":\"OmniPad-CE.elf\",\"size\":599896,\"uploader\":{\"name\":\"y\"},"
    "\"digest\":\"sha256:20EB94631A785F6D88048E96E4695C24887E9307FD4A6910333FF864613AC31B\","
    "\"browser_download_url\":\"https://github.com/o/r/releases/download/v1.8.0/OmniPad-CE.elf\"}]}";

static void hex(const unsigned char *in, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", in[i]);
}

static void sum_of(const void *data, size_t n, char out[65])
{
    sha256_t h;
    unsigned char sum[32];
    sha256_init(&h);
    sha256_update(&h, data, n);
    sha256_final(&h, sum);
    hex(sum, sizeof(sum), out);
}

static void test_sha256_knownVectors_matchFips(void)
{
    /* arrange */
    static char million[1000000];
    char empty[65], abc[65], two_blocks[65], many[65];
    memset(million, 'a', sizeof(million));

    /* act */
    sum_of("", 0, empty);
    sum_of("abc", 3, abc);
    sum_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, two_blocks);
    sum_of(million, sizeof(million), many);

    /* assert */
    CHECK(!strcmp(empty, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "the empty input gives the FIPS sum, got %s", empty);
    CHECK(!strcmp(abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "\"abc\" gives the FIPS sum, got %s", abc);
    CHECK(!strcmp(two_blocks, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "56 bytes, padded into two blocks, give the FIPS sum, got %s", two_blocks);
    CHECK(!strcmp(many, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "a million 'a' give the FIPS sum, got %s", many);
}

static void test_upd_version_cmp_numbers_compareAsNumbers(void)
{
    /* act */
    int ten = upd_version_cmp("v1.10.0", "1.9.9");
    int v = upd_version_cmp("1.7.4", "v1.7.4");
    int label = upd_version_cmp("1.7.4-test", "1.7.4");
    int test_build = upd_version_cmp("1.7.4", "1.6.99-test");
    int missing = upd_version_cmp("1.7", "1.7.1");

    /* assert */
    CHECK(ten > 0, "1.10.0 is newer than 1.9.9, got %d", ten);
    CHECK(v == 0, "a leading v does not count, got %d", v);
    CHECK(label == 0, "a label is not compared, got %d", label);
    CHECK(test_build > 0, "a release is newer than a test build labelled one below it, got %d", test_build);
    CHECK(missing < 0, "a missing number is 0, got %d", missing);
}

static void test_upd_parse_release_githubAnswer_findsThePayloadAsset(void)
{
    /* arrange */
    char tag[64], url[512], sha[65], err[192] = "";

    /* act */
    int ok = upd_parse_release(k_release, tag, sizeof(tag), url, sizeof(url), sha, sizeof(sha), err, sizeof(err));

    /* assert */
    CHECK(ok, "a release with the ELF and its digest is read (%s)", err);
    CHECK(ok && !strcmp(tag, "v1.8.0"), "the tag is read, got %s", tag);
    CHECK(ok && strstr(url, "/OmniPad-CE.elf") != NULL, "the ELF's link is taken, not another asset's, got %s", url);
    CHECK(ok && !strcmp(sha, "20eb94631a785f6d88048e96e4695c24887e9307fd4a6910333ff864613ac31b"), "the SHA-256 is read in lower case, got %s", sha);
}

static void test_upd_parse_release_noDigestOrNoAsset_isRefused(void)
{
    /* arrange */
    char tag[64], url[512], sha[65], err[192] = "";
    const char *no_digest = "{\"tag_name\":\"v1.8.0\",\"assets\":[{\"name\":\"OmniPad-CE.elf\","
                            "\"browser_download_url\":\"https://github.com/o/r/releases/download/v1.8.0/OmniPad-CE.elf\"}]}";
    const char *no_asset = "{\"tag_name\":\"v1.8.0\",\"assets\":[]}";

    /* act */
    int a = upd_parse_release(no_digest, tag, sizeof(tag), url, sizeof(url), sha, sizeof(sha), err, sizeof(err));
    int b = upd_parse_release(no_asset, tag, sizeof(tag), url, sizeof(url), sha, sizeof(sha), err, sizeof(err));

    /* assert */
    CHECK(!a, "a release without a SHA-256 is not used");
    CHECK(!b && strstr(err, "no OmniPad-CE.elf"), "a release without the ELF says so, got '%s'", err);
}

static void test_upd_file_ok_magicSizeAndSum_areChecked(void)
{
    /* arrange */
    char path[300], err[192] = "", sum[65];
    static unsigned char data[200 * 1024];
    snprintf(path, sizeof(path), "%s/p.elf", g_root);
    memset(data, 0x5a, sizeof(data));
    memcpy(data, "\x7f" "ELF", 4);
    FILE *f = fopen(path, "wb");
    fwrite(data, 1, sizeof(data), f);
    fclose(f);
    sum_of(data, sizeof(data), sum);

    /* act */
    int good = upd_file_ok(path, sum, err, sizeof(err));
    int wrong_sum = upd_file_ok(path, "0000000000000000000000000000000000000000000000000000000000000000", err, sizeof(err));
    data[0] = 'X';
    f = fopen(path, "wb");
    fwrite(data, 1, sizeof(data), f);
    fclose(f);
    int not_elf = upd_file_ok(path, sum, err, sizeof(err));
    f = fopen(path, "wb");
    fwrite("\x7f" "ELF", 1, 4, f);
    fclose(f);
    int tiny = upd_file_ok(path, sum, err, sizeof(err));

    /* assert */
    CHECK(good, "an ELF with the right SHA-256 is accepted");
    CHECK(!wrong_sum, "a wrong SHA-256 is refused");
    CHECK(!not_elf, "a file that is not an ELF is refused");
    CHECK(!tiny && strstr(err, "wrong size"), "a file too small for OmniPad is refused, got '%s'", err);
}

static void test_upd_json_beforeAnyCheck_saysIdleAndNothingNewer(void)
{
    /* arrange */
    char out[600];

    /* act */
    int n = upd_json(out, sizeof(out));

    /* assert */
    CHECK(n > 0 && n < (int)sizeof(out), "the update object fits, %d bytes", n);
    CHECK(strstr(out, "\"available\":false") && strstr(out, "\"state\":\"idle\""), "nothing is offered before GitHub answered: %s", out);
}

typedef struct {
    int listen_fd;
    uint16_t port;
    pthread_t thr;
    int accepted;
    size_t bytes;
    char sha[65];
} fake_elfldr_t;

static void *fake_elfldr_run(void *arg)
{
    fake_elfldr_t *srv = (fake_elfldr_t *)arg;
    struct timeval tv;
    tv.tv_sec = 2;
    tv.tv_usec = 0;
    setsockopt(srv->listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int c = accept(srv->listen_fd, NULL, NULL);
    if (c >= 0) {
        srv->accepted = 1;
        sha256_t h;
        unsigned char sum[32], buf[16384];
        sha256_init(&h);
        ssize_t n;
        while ((n = recv(c, buf, sizeof(buf), 0)) > 0) {
            sha256_update(&h, buf, (size_t)n);
            srv->bytes += (size_t)n;
        }
        sha256_final(&h, sum);
        hex(sum, sizeof(sum), srv->sha);
        srv->sha[64] = 0;
        close(c);
    }
    return NULL;
}

static int fake_elfldr_start(fake_elfldr_t *srv)
{
    memset(srv, 0, sizeof(*srv));
    srv->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (srv->listen_fd < 0) return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(srv->listen_fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(srv->listen_fd, 1) != 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
        return 0;
    }
    socklen_t alen = sizeof(a);
    if (getsockname(srv->listen_fd, (struct sockaddr *)&a, &alen) != 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
        return 0;
    }
    srv->port = ntohs(a.sin_port);
    if (pthread_create(&srv->thr, NULL, fake_elfldr_run, srv) != 0) {
        close(srv->listen_fd);
        srv->listen_fd = -1;
        return 0;
    }
    return 1;
}

static void fake_elfldr_stop(fake_elfldr_t *srv)
{
    /* Join first: the whole file can sit in the socket buffers before accept() runs, and closing the
     * listener then loses it. accept() gives up by itself after 2 s. */
    pthread_join(srv->thr, NULL);
    close(srv->listen_fd);
    srv->listen_fd = -1;
}

static uint16_t unused_loopback_port(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    uint16_t port = 1;
    socklen_t alen = sizeof(a);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) == 0 && getsockname(s, (struct sockaddr *)&a, &alen) == 0)
        port = ntohs(a.sin_port);
    close(s);
    return port;
}

static void make_state_dir(char *state_dir, size_t cap, const char *name)
{
    char up[320];
    snprintf(state_dir, cap, "%s/%s", g_root, name);
    mkdir(state_dir, 0755);
    snprintf(up, sizeof(up), "%s/update", state_dir);
    mkdir(up, 0755);
}

static void write_staged_elf(const char *state_dir, int with_sig, const char *marker, size_t marker_off, char sha_out[65])
{
    static unsigned char data[132 * 1024];
    char path[320];
    memset(data, 0x42, sizeof(data));
    memcpy(data, "\x7f" "ELF", 4);
    if (with_sig) memcpy(data + 128, "OmniPad CE", 11);
    /* Place a bare prefix literal before the real marker, as the compiled scanner has */
    memcpy(data + 256, "omnipad-version:", 17);
    if (marker) {
        size_t mlen = strlen(marker) + 1;
        memcpy(data + marker_off, marker, mlen);
    }
    snprintf(path, sizeof(path), "%s/update/OmniPad-CE.elf", state_dir);
    FILE *f = fopen(path, "wb");
    fwrite(data, 1, sizeof(data), f);
    fclose(f);
    if (sha_out) sum_of(data, sizeof(data), sha_out);
}

static void write_staged_version_txt(const char *state_dir, const char *ver)
{
    char path[320];
    snprintf(path, sizeof(path), "%s/update/version.txt", state_dir);
    FILE *f = fopen(path, "wb");
    fprintf(f, "%s\n", ver);
    fclose(f);
}

static void test_upd_handoff_emptyDir_returnsZero(void)
{
    /* arrange */
    char dir[300];
    make_state_dir(dir, sizeof(dir), "ho_empty");

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", unused_loopback_port());

    /* assert */
    CHECK(r == 0, "an empty update directory does not hand off, got %d", r);
}

static void test_upd_handoff_markerCrossing64kBoundary_sendsElfAndKeepsFile(void)
{
    /* arrange */
    char dir[300], elf_path[320], want_sha[65];
    fake_elfldr_t srv;
    make_state_dir(dir, sizeof(dir), "ho_boundary");
    /* Put "omnipad-version:1.9.0" across the 65536-byte chunk boundary */
    write_staged_elf(dir, 1, "omnipad-version:1.9.0", 65536 - 10, want_sha);
    snprintf(elf_path, sizeof(elf_path), "%s/update/OmniPad-CE.elf", dir);
    CHECK(fake_elfldr_start(&srv), "fake elfldr listens on loopback");

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", srv.port);
    fake_elfldr_stop(&srv);

    /* assert */
    CHECK(r == 1, "a newer staged ELF with a boundary-crossing marker hands off, got %d", r);
    CHECK(srv.accepted && srv.bytes == 132 * 1024, "fake elfldr received the full ELF (%zu bytes)", srv.bytes);
    CHECK(strcmp(srv.sha, want_sha) == 0, "fake elfldr received the exact ELF bytes");
    CHECK(access(elf_path, F_OK) == 0, "the staged ELF is kept after handoff for future reboots");
}

static void test_upd_handoff_versionTxtFallback_sendsElfWhenNoMarker(void)
{
    /* arrange */
    char dir[300], want_sha[65];
    fake_elfldr_t srv;
    make_state_dir(dir, sizeof(dir), "ho_fallback");
    write_staged_elf(dir, 1, NULL, 0, want_sha);
    write_staged_version_txt(dir, "1.9.0");
    CHECK(fake_elfldr_start(&srv), "fake elfldr listens on loopback");

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", srv.port);
    fake_elfldr_stop(&srv);

    /* assert */
    CHECK(r == 1, "an older release without a binary marker falls back to version.txt, got %d", r);
    CHECK(srv.accepted && strcmp(srv.sha, want_sha) == 0, "fake elfldr received the fallback ELF");
}

static void test_upd_handoff_sameVersionAndMarkerPriority_avoidsLoop(void)
{
    /* arrange */
    char dir[300], elf_path[320];
    make_state_dir(dir, sizeof(dir), "ho_same");
    /* Marker says 1.7.4 while stale version.txt says 1.9.0: marker wins and avoids a loop */
    write_staged_elf(dir, 1, "omnipad-version:1.7.4", 1024, NULL);
    write_staged_version_txt(dir, "1.9.0");
    snprintf(elf_path, sizeof(elf_path), "%s/update/OmniPad-CE.elf", dir);

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", unused_loopback_port());

    /* assert */
    CHECK(r == 0, "running the same version as the staged marker does not loop, got %d", r);
    CHECK(access(elf_path, F_OK) == 0, "the staged ELF stays on disk when versions match");
}

static void test_upd_handoff_olderStaged_removesObsoleteFiles(void)
{
    /* arrange */
    char dir[300], elf_path[320], ver_path[320];
    make_state_dir(dir, sizeof(dir), "ho_older");
    write_staged_elf(dir, 1, "omnipad-version:1.7.0", 1024, NULL);
    write_staged_version_txt(dir, "1.7.0");
    snprintf(elf_path, sizeof(elf_path), "%s/update/OmniPad-CE.elf", dir);
    snprintf(ver_path, sizeof(ver_path), "%s/update/version.txt", dir);

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", unused_loopback_port());

    /* assert */
    CHECK(r == 0, "an older staged ELF does not hand off, got %d", r);
    CHECK(access(elf_path, F_OK) != 0, "an older staged ELF is deleted");
    CHECK(access(ver_path, F_OK) != 0, "an older version.txt is deleted");
}

static void test_upd_handoff_foreignElf_isIgnored(void)
{
    /* arrange */
    char dir[300], elf_path[320];
    make_state_dir(dir, sizeof(dir), "ho_foreign");
    write_staged_elf(dir, 0, "omnipad-version:9.9.9", 1024, NULL);
    write_staged_version_txt(dir, "9.9.9");
    snprintf(elf_path, sizeof(elf_path), "%s/update/OmniPad-CE.elf", dir);

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", unused_loopback_port());

    /* assert */
    CHECK(r == 0, "an ELF without OmniPad's signature is ignored, got %d", r);
    CHECK(access(elf_path, F_OK) == 0, "a foreign ELF is left untouched");
}

static void test_upd_handoff_loaderUnavailable_returnsZeroAndKeepsFile(void)
{
    /* arrange */
    char dir[300], elf_path[320];
    make_state_dir(dir, sizeof(dir), "ho_noloader");
    write_staged_elf(dir, 1, "omnipad-version:1.9.0", 1024, NULL);
    snprintf(elf_path, sizeof(elf_path), "%s/update/OmniPad-CE.elf", dir);

    /* act */
    int r = upd_handoff_to(dir, "1.7.4", unused_loopback_port());

    /* assert */
    CHECK(r == 0, "when no loader answers, handoff returns 0 so boot continues, got %d", r);
    CHECK(access(elf_path, F_OK) == 0, "the staged ELF is kept when the loader is unavailable");
}

int main(void)
{
    char tmpl[] = "/tmp/omnipad_update_XXXXXX", logp[300], cmd[300];
    if (!mkdtemp(tmpl)) return 1;
    snprintf(g_root, sizeof(g_root), "%s", tmpl);
    snprintf(logp, sizeof(logp), "%s/log.txt", g_root);
    log_init(logp);
    test_sha256_knownVectors_matchFips();
    test_upd_version_cmp_numbers_compareAsNumbers();
    test_upd_parse_release_githubAnswer_findsThePayloadAsset();
    test_upd_parse_release_noDigestOrNoAsset_isRefused();
    test_upd_file_ok_magicSizeAndSum_areChecked();
    test_upd_json_beforeAnyCheck_saysIdleAndNothingNewer();
    test_upd_handoff_emptyDir_returnsZero();
    test_upd_handoff_markerCrossing64kBoundary_sendsElfAndKeepsFile();
    test_upd_handoff_versionTxtFallback_sendsElfWhenNoMarker();
    test_upd_handoff_sameVersionAndMarkerPriority_avoidsLoop();
    test_upd_handoff_olderStaged_removesObsoleteFiles();
    test_upd_handoff_foreignElf_isIgnored();
    test_upd_handoff_loaderUnavailable_returnsZeroAndKeepsFile();
    log_close();
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_root);
    if (system(cmd) != 0) printf("cleanup failed\n");
    printf("test_update: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
