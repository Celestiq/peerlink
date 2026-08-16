/*
 * File-backed key/value stub implementing nvs.h/nvs_flash.h. See nvs.h's
 * header comment for the semantics this replicates from real ESP-IDF NVS.
 *
 * Model: a fixed pool of open "handles", each holding a namespace and a
 * small list of pending (uncommitted) set/erase ops keyed by name.
 * nvs_get_blob always reads the last *committed* file on disk, never a
 * pending op -- so writes only become visible after nvs_commit(), matching
 * real NVS's write-then-commit contract. nvs_commit() applies pending ops
 * in call order: a set writes to "<path>.tmp" then rename()s over the
 * final path (atomic), an erase unlink()s it.
 */

#include "nvs.h"
#include "nvs_flash.h"
#include "peerlink_sim_config.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NVS_SIM_MAX_HANDLES 8
#define NVS_SIM_MAX_PENDING 8
#define NVS_SIM_NAME_MAX 64
#define NVS_SIM_PATH_MAX 768

const char *g_peerlink_sim_nvs_dir = "./peerlink_sim_data/nvs";

void peerlink_sim_set_nvs_dir(const char *dir)
{
    g_peerlink_sim_nvs_dir = dir;
}

typedef struct {
    char key[NVS_SIM_NAME_MAX];
    int is_delete;
    uint8_t *data;
    size_t len;
} pending_op_t;

typedef struct {
    int in_use;
    char ns[NVS_SIM_NAME_MAX];
    pending_op_t pending[NVS_SIM_MAX_PENDING];
    int pending_count;
} handle_slot_t;

static handle_slot_t s_handles[NVS_SIM_MAX_HANDLES];

static void ensure_dir_exists(const char *dir)
{
    /* Best-effort mkdir -p over the (short, caller-controlled) path. */
    char tmp[NVS_SIM_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0700);
            *p = '/';
        }
    }
    mkdir(tmp, 0700);
}

static handle_slot_t *get_slot(nvs_handle_t handle)
{
    if (handle == 0 || handle > NVS_SIM_MAX_HANDLES) {
        return NULL;
    }
    handle_slot_t *slot = &s_handles[handle - 1];
    return slot->in_use ? slot : NULL;
}

static void blob_path(char *out, size_t outsz, const char *ns, const char *key)
{
    snprintf(out, outsz, "%s/%s__%s.nvsblob", g_peerlink_sim_nvs_dir, ns, key);
}

static int find_pending(handle_slot_t *slot, const char *key)
{
    for (int i = 0; i < slot->pending_count; i++) {
        if (strcmp(slot->pending[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

static int committed_file_exists(const char *ns, const char *key)
{
    char path[NVS_SIM_PATH_MAX];
    blob_path(path, sizeof(path), ns, key);
    struct stat st;
    return stat(path, &st) == 0;
}

esp_err_t nvs_open(const char *namespace_name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle)
{
    (void)open_mode;
    ensure_dir_exists(g_peerlink_sim_nvs_dir);

    for (int i = 0; i < NVS_SIM_MAX_HANDLES; i++) {
        if (!s_handles[i].in_use) {
            s_handles[i].in_use = 1;
            snprintf(s_handles[i].ns, sizeof(s_handles[i].ns), "%s", namespace_name);
            s_handles[i].pending_count = 0;
            *out_handle = (nvs_handle_t)(i + 1);
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out_value, size_t *length)
{
    handle_slot_t *slot = get_slot(handle);
    if (slot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char path[NVS_SIM_PATH_MAX];
    blob_path(path, sizeof(path), slot->ns, key);

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return ESP_ERR_NVS_NOT_FOUND;
    }

    fseek(f, 0, SEEK_END);
    long stored = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (stored < 0) {
        fclose(f);
        return ESP_FAIL;
    }
    size_t stored_len = (size_t)stored;

    if (out_value == NULL) {
        *length = stored_len;
        fclose(f);
        return ESP_OK;
    }

    if (stored_len > *length) {
        *length = stored_len;
        fclose(f);
        return ESP_ERR_NVS_INVALID_LENGTH;
    }

    size_t n = stored_len > 0 ? fread(out_value, 1, stored_len, f) : 0;
    fclose(f);
    if (n != stored_len) {
        return ESP_FAIL;
    }
    *length = stored_len;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length)
{
    handle_slot_t *slot = get_slot(handle);
    if (slot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t *copy = NULL;
    if (length > 0) {
        copy = malloc(length);
        if (copy == NULL) {
            return ESP_ERR_NO_MEM;
        }
        memcpy(copy, value, length);
    }

    int idx = find_pending(slot, key);
    if (idx < 0) {
        if (slot->pending_count >= NVS_SIM_MAX_PENDING) {
            free(copy);
            return ESP_ERR_NO_MEM;
        }
        idx = slot->pending_count++;
        snprintf(slot->pending[idx].key, sizeof(slot->pending[idx].key), "%s", key);
    } else {
        free(slot->pending[idx].data);
    }
    slot->pending[idx].is_delete = 0;
    slot->pending[idx].data = copy;
    slot->pending[idx].len = length;
    return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
    handle_slot_t *slot = get_slot(handle);
    if (slot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    int idx = find_pending(slot, key);
    int have_pending_set = (idx >= 0 && !slot->pending[idx].is_delete);
    int have_committed = committed_file_exists(slot->ns, key);
    if (!have_pending_set && !have_committed) {
        return ESP_ERR_NVS_NOT_FOUND;
    }

    if (idx < 0) {
        if (slot->pending_count >= NVS_SIM_MAX_PENDING) {
            return ESP_ERR_NO_MEM;
        }
        idx = slot->pending_count++;
        snprintf(slot->pending[idx].key, sizeof(slot->pending[idx].key), "%s", key);
    } else {
        free(slot->pending[idx].data);
    }
    slot->pending[idx].is_delete = 1;
    slot->pending[idx].data = NULL;
    slot->pending[idx].len = 0;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    handle_slot_t *slot = get_slot(handle);
    if (slot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    ensure_dir_exists(g_peerlink_sim_nvs_dir);

    for (int i = 0; i < slot->pending_count; i++) {
        pending_op_t *op = &slot->pending[i];
        char path[NVS_SIM_PATH_MAX];
        blob_path(path, sizeof(path), slot->ns, op->key);

        if (op->is_delete) {
            remove(path); /* ENOENT tolerated -- nothing to remove */
        } else {
            char tmp[NVS_SIM_PATH_MAX + 4];
            snprintf(tmp, sizeof(tmp), "%s.tmp", path);
            FILE *f = fopen(tmp, "wb");
            if (f == NULL) {
                return ESP_FAIL;
            }
            size_t n = op->len > 0 ? fwrite(op->data, 1, op->len, f) : 0;
            fclose(f);
            if (n != op->len) {
                remove(tmp);
                return ESP_FAIL;
            }
            if (rename(tmp, path) != 0) {
                remove(tmp);
                return ESP_FAIL;
            }
        }
        free(op->data);
        op->data = NULL;
    }
    slot->pending_count = 0;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    handle_slot_t *slot = get_slot(handle);
    if (slot == NULL) {
        return;
    }
    /* Uncommitted pending ops are discarded, same as real flash writes
     * that never reached nvs_commit(). */
    for (int i = 0; i < slot->pending_count; i++) {
        free(slot->pending[i].data);
    }
    slot->pending_count = 0;
    slot->in_use = 0;
}

esp_err_t nvs_flash_init(void)
{
    ensure_dir_exists(g_peerlink_sim_nvs_dir);
    return ESP_OK;
}

esp_err_t nvs_flash_erase(void)
{
    DIR *d = opendir(g_peerlink_sim_nvs_dir);
    if (d == NULL) {
        return ESP_OK; /* nothing to erase */
    }
    struct dirent *entry;
    while ((entry = readdir(d)) != NULL) {
        size_t nlen = strlen(entry->d_name);
        if (nlen > 8 && strcmp(entry->d_name + nlen - 8, ".nvsblob") == 0) {
            char path[NVS_SIM_PATH_MAX];
            snprintf(path, sizeof(path), "%s/%s", g_peerlink_sim_nvs_dir, entry->d_name);
            remove(path);
        }
    }
    closedir(d);
    return ESP_OK;
}
