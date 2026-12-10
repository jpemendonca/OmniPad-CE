/* Self-update (src/update.c): versions, GitHub's answer, the SHA-256 and the file check. What
 * the PC cannot run: the HTTPS requests and the hand-over to the loader, which need the PS5. */
#include "log.h"
#include "sha256.h"
#include "update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    log_close();
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", g_root);
    if (system(cmd) != 0) printf("cleanup failed\n");
    printf("test_update: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
