/*
 * Host-only unit tests for the file-backed NVS shim
 * (sim/host_shim/src/nvs_shim.c). No ESP-IDF dependency -- compiles and
 * runs with plain cc/clang, mirroring this repo's existing test_host
 * style (components/peerlink/test_host/test_peerlink_identity.c).
 *
 * Covers tests/plans/sim-harness-two-device-steps1-2.md group E.
 *
 * Run with:
 *   cc -std=c11 -Wall -Wextra -I../include \
 *      ../src/nvs_shim.c test_nvs_shim.c \
 *      -o /tmp/test_nvs_shim && /tmp/test_nvs_shim
 */

#include "nvs.h"
#include "nvs_flash.h"
#include "peerlink_sim_config.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                  \
    } while (0)

static char g_base_dir[256];

/* peerlink_sim_set_nvs_dir() stores the raw pointer it's given rather
 * than copying it -- safe at its real call site (main.c hands it either
 * an argv element or a buffer local to main() itself, both alive for the
 * whole process), but NOT safe from a short-lived helper: a stack buffer
 * declared in this function would dangle the instant it returns, and a
 * later sibling call's stack frame reusing that same memory would then
 * silently redirect the shim at garbage/stale bytes. Static storage here
 * keeps this test's chosen path alive exactly as long as production's own
 * call site keeps its own -- one buffer is sufficient since the shim only
 * ever tracks one "current" directory globally, same as production. */
static char g_scratch_path[512];

static void set_scratch_dir(const char *subdir)
{
    snprintf(g_scratch_path, sizeof(g_scratch_path), "%s/%s", g_base_dir, subdir);
    peerlink_sim_set_nvs_dir(g_scratch_path);
}

/* Key-not-found -> ESP_ERR_NVS_NOT_FOUND. */
static void test_get_blob_not_found(void)
{
    set_scratch_dir("not_found");
    nvs_handle_t h;
    CHECK(nvs_open("ns", NVS_READWRITE, &h) == ESP_OK);

    uint8_t buf[32];
    size_t len = sizeof(buf);
    esp_err_t err = nvs_get_blob(h, "nope", buf, &len);
    CHECK(err == ESP_ERR_NVS_NOT_FOUND);
    nvs_close(h);
}

/* A stored blob shorter than the caller's buffer: ESP_OK, *length updated
 * to the actual (shorter) stored size, data matches. */
static void test_get_blob_short_stored_returns_ok_with_actual_length(void)
{
    set_scratch_dir("short_blob");
    nvs_handle_t h;
    CHECK(nvs_open("ns", NVS_READWRITE, &h) == ESP_OK);

    const uint8_t stored[4] = {0x11, 0x22, 0x33, 0x44};
    CHECK(nvs_set_blob(h, "k", stored, sizeof(stored)) == ESP_OK);
    CHECK(nvs_commit(h) == ESP_OK);

    uint8_t buf[10];
    size_t len = sizeof(buf); /* caller's buffer is bigger than the 4-byte blob */
    esp_err_t err = nvs_get_blob(h, "k", buf, &len);
    CHECK(err == ESP_OK);
    CHECK(len == sizeof(stored));
    CHECK(memcmp(buf, stored, sizeof(stored)) == 0);
    nvs_close(h);
}

/* A stored blob too large for the caller's buffer: an error distinct from
 * not-found, and *length reports the real stored size. */
static void test_get_blob_too_large_returns_distinct_error(void)
{
    set_scratch_dir("too_large");
    nvs_handle_t h;
    CHECK(nvs_open("ns", NVS_READWRITE, &h) == ESP_OK);

    const uint8_t stored[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(nvs_set_blob(h, "k", stored, sizeof(stored)) == ESP_OK);
    CHECK(nvs_commit(h) == ESP_OK);

    uint8_t buf[4];
    size_t len = sizeof(buf); /* smaller than the 8-byte stored blob */
    esp_err_t err = nvs_get_blob(h, "k", buf, &len);
    CHECK(err == ESP_ERR_NVS_INVALID_LENGTH);
    CHECK(err != ESP_ERR_NVS_NOT_FOUND);
    CHECK(len == sizeof(stored));
    nvs_close(h);
}

/* nvs_set_blob without nvs_commit is not visible to a fresh nvs_open +
 * nvs_get_blob (matches the write-then-commit contract). */
static void test_uncommitted_write_not_visible(void)
{
    set_scratch_dir("uncommitted");
    nvs_handle_t h1;
    CHECK(nvs_open("ns", NVS_READWRITE, &h1) == ESP_OK);
    const uint8_t v[3] = {9, 9, 9};
    CHECK(nvs_set_blob(h1, "k", v, sizeof(v)) == ESP_OK);
    /* deliberately no nvs_commit(h1) */

    nvs_handle_t h2; /* a second, independent handle == "a fresh nvs_open" */
    CHECK(nvs_open("ns", NVS_READWRITE, &h2) == ESP_OK);
    uint8_t buf[8];
    size_t len = sizeof(buf);
    esp_err_t err = nvs_get_blob(h2, "k", buf, &len);
    CHECK(err == ESP_ERR_NVS_NOT_FOUND); /* uncommitted write must not leak through */

    nvs_close(h1);
    nvs_close(h2);
}

/* nvs_set_blob + nvs_commit is durably visible to a subsequent fresh
 * nvs_open + nvs_get_blob. */
static void test_commit_makes_write_durably_visible(void)
{
    set_scratch_dir("commit_visible");
    nvs_handle_t h1;
    CHECK(nvs_open("ns", NVS_READWRITE, &h1) == ESP_OK);
    const uint8_t v[5] = {5, 4, 3, 2, 1};
    CHECK(nvs_set_blob(h1, "k", v, sizeof(v)) == ESP_OK);
    CHECK(nvs_commit(h1) == ESP_OK);
    nvs_close(h1); /* simulates end of that "process"/handle lifetime */

    nvs_handle_t h2; /* fresh open, same on-disk state -- simulates a
                         restart reading the same --data-dir */
    CHECK(nvs_open("ns", NVS_READWRITE, &h2) == ESP_OK);
    uint8_t buf[8];
    size_t len = sizeof(buf);
    esp_err_t err = nvs_get_blob(h2, "k", buf, &len);
    CHECK(err == ESP_OK);
    CHECK(len == sizeof(v));
    CHECK(memcmp(buf, v, sizeof(v)) == 0);
    nvs_close(h2);
}

/* nvs_erase_key on a key with no committed value and no pending write:
 * real ESP-IDF NVS returns ESP_ERR_NVS_NOT_FOUND here too (not ESP_OK) --
 * it's peerlink_reset_identity()'s own caller-side tolerance
 * (`err == ESP_ERR_NVS_NOT_FOUND -> err = ESP_OK`) that turns this into
 * overall success, not the raw nvs_erase_key call. This shim matches that
 * real-NVS return code rather than papering over it. */
static void test_erase_nonexistent_key_returns_not_found(void)
{
    set_scratch_dir("erase_nonexistent");
    nvs_handle_t h;
    CHECK(nvs_open("ns", NVS_READWRITE, &h) == ESP_OK);
    esp_err_t err = nvs_erase_key(h, "never-set");
    CHECK(err == ESP_ERR_NVS_NOT_FOUND);
    nvs_close(h);
}

/* nvs_erase_key on an existing (committed) key succeeds, and the key is
 * gone after commit. */
static void test_erase_existing_key_removes_it(void)
{
    set_scratch_dir("erase_existing");
    nvs_handle_t h;
    CHECK(nvs_open("ns", NVS_READWRITE, &h) == ESP_OK);
    const uint8_t v[2] = {7, 7};
    CHECK(nvs_set_blob(h, "k", v, sizeof(v)) == ESP_OK);
    CHECK(nvs_commit(h) == ESP_OK);

    CHECK(nvs_erase_key(h, "k") == ESP_OK);
    CHECK(nvs_commit(h) == ESP_OK);

    uint8_t buf[8];
    size_t len = sizeof(buf);
    CHECK(nvs_get_blob(h, "k", buf, &len) == ESP_ERR_NVS_NOT_FOUND);
    nvs_close(h);
}

/* Two different --data-dir values (simulating two devices) never see each
 * other's stored identity. */
static void test_two_data_dirs_are_isolated(void)
{
    char dir_a[512], dir_b[512];
    snprintf(dir_a, sizeof(dir_a), "%s/device_a", g_base_dir);
    snprintf(dir_b, sizeof(dir_b), "%s/device_b", g_base_dir);

    peerlink_sim_set_nvs_dir(dir_a);
    nvs_handle_t ha;
    CHECK(nvs_open("peerlink", NVS_READWRITE, &ha) == ESP_OK);
    const uint8_t seed_a[4] = {0xAA, 0xAA, 0xAA, 0xAA};
    CHECK(nvs_set_blob(ha, "privkey", seed_a, sizeof(seed_a)) == ESP_OK);
    CHECK(nvs_commit(ha) == ESP_OK);
    nvs_close(ha);

    peerlink_sim_set_nvs_dir(dir_b);
    nvs_handle_t hb;
    CHECK(nvs_open("peerlink", NVS_READWRITE, &hb) == ESP_OK);
    uint8_t buf[8];
    size_t len = sizeof(buf);
    /* device B must not see device A's identity blob */
    CHECK(nvs_get_blob(hb, "privkey", buf, &len) == ESP_ERR_NVS_NOT_FOUND);
    nvs_close(hb);

    /* Switching back to dir_a still finds A's own data -- isolation, not
       just "B can't see A" but "A's own data survived the switch". */
    peerlink_sim_set_nvs_dir(dir_a);
    nvs_handle_t ha2;
    CHECK(nvs_open("peerlink", NVS_READWRITE, &ha2) == ESP_OK);
    len = sizeof(buf);
    CHECK(nvs_get_blob(ha2, "privkey", buf, &len) == ESP_OK);
    CHECK(len == sizeof(seed_a));
    CHECK(memcmp(buf, seed_a, sizeof(seed_a)) == 0);
    nvs_close(ha2);
}

int main(void)
{
    char tmpl[] = "/tmp/peerlink_sim_nvs_test_XXXXXX";
    char *dir = mkdtemp(tmpl);
    if (dir == NULL) {
        fprintf(stderr, "mkdtemp failed\n");
        return 1;
    }
    snprintf(g_base_dir, sizeof(g_base_dir), "%s", dir);

    test_get_blob_not_found();
    test_get_blob_short_stored_returns_ok_with_actual_length();
    test_get_blob_too_large_returns_distinct_error();
    test_uncommitted_write_not_visible();
    test_commit_makes_write_durably_visible();
    test_erase_nonexistent_key_returns_not_found();
    test_erase_existing_key_removes_it();
    test_two_data_dirs_are_isolated();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0 ? 1 : 0;
}
