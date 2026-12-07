#include "ota.h"

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"

#include <stdio.h>
#include <string.h>

#define TRIAL_CONFIRM_MS 10000u
#define TRIAL_GIVE_UP_MS 120000u
#define CHUNK 4096

static const char *TAG = "ota";
static char s_password[65] = OTA_DEFAULT_PASSWORD;
static volatile bool s_busy;
static bool s_trial_done;

void ota_set_password(const char *password) {
    strncpy(s_password, password, sizeof(s_password) - 1);
    s_password[sizeof(s_password) - 1] = '\0';
}

bool ota_busy(void) { return s_busy; }

static void hex(const uint8_t *bytes, size_t n, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
    out[2 * n] = '\0';
}

static void reply(int s, const char *text) { send(s, text, strlen(text), 0); }

/* One line, up to '\n' (not kept); false on timeout, close or overflow. */
static bool read_line(int s, char *line, size_t capacity) {
    size_t used = 0;
    for (;;) {
        char c;
        if (recv(s, &c, 1, 0) != 1) {
            return false;
        }
        if (c == '\n') {
            line[used] = '\0';
            return true;
        }
        if (used + 1 >= capacity) {
            return false;
        }
        line[used++] = c;
    }
}

static void serve(int s) {
    uint8_t nonce_bytes[16];
    esp_fill_random(nonce_bytes, sizeof(nonce_bytes));
    char nonce[33];
    hex(nonce_bytes, sizeof(nonce_bytes), nonce);
    char line[200];
    snprintf(line, sizeof(line), "PSYIGHT-OTA 1 %s\n", nonce);
    reply(s, line);

    if (!read_line(s, line, sizeof(line))) {
        return;
    }
    unsigned long size = 0;
    char sha_hex[65] = {0};
    char mac_hex[65] = {0};
    if (sscanf(line, "%lu %64s %64s", &size, sha_hex, mac_hex) != 3 || strlen(sha_hex) != 64) {
        reply(s, "ERR bad request\n");
        return;
    }
    /* The password: HMAC-SHA256 over "nonce:size:sha256". */
    char message[140];
    snprintf(message, sizeof(message), "%s:%lu:%s", nonce, size, sha_hex);
    uint8_t mac[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t *)s_password,
                    strlen(s_password), (const uint8_t *)message, strlen(message), mac);
    char want[65];
    hex(mac, sizeof(mac), want);
    unsigned diff = 0;
    for (int i = 0; i < 64; ++i) {
        diff |= (unsigned)(want[i] ^ mac_hex[i]);
    }
    if (diff != 0) {
        reply(s, "ERR wrong password\n");
        ESP_LOGW(TAG, "update refused: wrong password");
        return;
    }
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    if (slot == NULL) {
        reply(s, "ERR no update slot (flash the OTA partition table over USB once)\n");
        return;
    }
    if (size == 0 || size > slot->size) {
        reply(s, "ERR image size\n");
        return;
    }
    ESP_LOGI(TAG, "receiving %lu bytes into %s", size, slot->label);
    esp_ota_handle_t handle;
    if (esp_ota_begin(slot, size, &handle) != ESP_OK) { /* Erases the slot: a few seconds. */
        reply(s, "ERR could not erase the slot\n");
        return;
    }
    reply(s, "OK\n");
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    static uint8_t buffer[CHUNK];
    unsigned long received = 0;
    bool ok = true;
    while (received < size) {
        const size_t want_bytes = size - received < CHUNK ? size - received : CHUNK;
        const int n = recv(s, buffer, want_bytes, 0);
        if (n <= 0) {
            ok = false;
            break;
        }
        mbedtls_sha256_update(&sha, buffer, (size_t)n);
        if (esp_ota_write(handle, buffer, (size_t)n) != ESP_OK) {
            ok = false;
            break;
        }
        received += (unsigned long)n;
    }
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    char got[65];
    hex(digest, sizeof(digest), got);
    if (!ok) {
        esp_ota_abort(handle);
        reply(s, "ERR the image did not arrive whole\n");
        return;
    }
    if (strcmp(got, sha_hex) != 0) {
        esp_ota_abort(handle);
        reply(s, "ERR checksum mismatch\n");
        return;
    }
    if (esp_ota_end(handle) != ESP_OK) { /* Checks the image itself. */
        reply(s, "ERR not a valid image for this chip\n");
        return;
    }
    if (esp_ota_set_boot_partition(slot) != ESP_OK) {
        reply(s, "ERR could not select the new image\n");
        return;
    }
    ESP_LOGI(TAG, "update written to %s: rebooting", slot->label);
    reply(s, "DONE\n");
    shutdown(s, SHUT_WR);
    vTaskDelay(pdMS_TO_TICKS(300)); /* Let the reply leave. */
    esp_restart();
}

static void ota_task(void *arg) {
    (void)arg;
    const int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(OTA_PORT)};
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listener, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(listener, 1) < 0) {
        ESP_LOGE(TAG, "no OTA service on port %d", OTA_PORT);
        vTaskDelete(NULL);
    }
    for (;;) {
        const int s = accept(listener, NULL, NULL);
        if (s < 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        const struct timeval timeout = {.tv_sec = 30, .tv_usec = 0};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        s_busy = true;
        serve(s);
        s_busy = false;
        close(s);
    }
}

void ota_start(const char *password, int core) {
    if (password != NULL && password[0] != '\0') {
        ota_set_password(password);
    }
    xTaskCreatePinnedToCore(ota_task, "ota", 6144, NULL, 3, NULL, core);
}

void ota_check_trial(bool network_up, uint32_t uptime_ms) {
    if (s_trial_done) {
        return;
    }
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        s_trial_done = true; /* Not on trial: flashed over USB, or already confirmed. */
        return;
    }
    if (network_up && uptime_ms >= TRIAL_CONFIRM_MS) {
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "new firmware confirmed");
        s_trial_done = true;
    } else if (uptime_ms >= TRIAL_GIVE_UP_MS) {
        ESP_LOGE(TAG, "new firmware has no network after %u s: back to the previous one",
                 (unsigned)(TRIAL_GIVE_UP_MS / 1000));
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

void ota_describe(char *text, int capacity) {
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    esp_ota_get_state_partition(running, &state);
    snprintf(text, (size_t)capacity, "%s (%s %s), slot %s%s", app->version, app->date, app->time,
             running != NULL ? running->label : "?",
             state == ESP_OTA_IMG_PENDING_VERIFY ? ", on trial" : "");
}
