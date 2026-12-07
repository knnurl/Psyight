#include "led.h"

#include "driver/rmt_tx.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <stdatomic.h>
#include <string.h>

#define RESOLUTION_HZ 10000000u /* 0.1 us per tick. */
#define LATCH_US 300

static const char *TAG = "led";
static const int kGpio[LED_LANES] = {2, 4, 16, 17}; /* DOUT1 to DOUT4 (J11 to J14). */
static rmt_channel_handle_t s_channel[LED_LANES];
static rmt_encoder_handle_t s_encoder[LED_LANES]; /* An encoder keeps state: one per channel. */
static uint8_t s_buffer[LED_LANES][NODE_LANE_BYTES]; /* What the RMT reads while it sends. */
static uint8_t s_mask;
static atomic_int s_pending; /* Lanes still sending the current frame. */
static volatile int64_t s_done_us;
static volatile uint32_t s_frames;

static bool IRAM_ATTR on_done(rmt_channel_handle_t channel, const rmt_tx_done_event_data_t *event,
                              void *context) {
    (void)channel;
    (void)event;
    (void)context;
    if (atomic_fetch_sub(&s_pending, 1) == 1) { /* The frame's last lane. */
        s_done_us = esp_timer_get_time();
        ++s_frames;
    }
    return false;
}

int led_lane_gpio(int lane) { return lane >= 0 && lane < LED_LANES ? kGpio[lane] : -1; }

static void release(int lane) {
    if (s_channel[lane] != NULL) {
        rmt_disable(s_channel[lane]);
        rmt_del_channel(s_channel[lane]);
        s_channel[lane] = NULL;
    }
}

bool led_configure(uint8_t mask) {
    mask &= (uint8_t)((1u << LED_LANES) - 1u);
    for (int l = 0; l < LED_LANES; ++l) {
        release(l);
    }
    s_mask = 0;
    int count = 0;
    for (int l = 0; l < LED_LANES; ++l) {
        count += (mask >> l) & 1u;
    }
    const size_t symbols = count <= 2 ? 256 : 128; /* The RMT's 512 shared out. */
    const rmt_bytes_encoder_config_t bits = {
        .bit0 = {.level0 = 1, .duration0 = 4, .level1 = 0, .duration1 = 8},
        .bit1 = {.level0 = 1, .duration0 = 8, .level1 = 0, .duration1 = 4},
        .flags.msb_first = 1,
    };
    const rmt_tx_event_callbacks_t callbacks = {.on_trans_done = on_done};
    bool ok = true;
    for (int l = 0; l < LED_LANES; ++l) {
        if (((mask >> l) & 1u) == 0) {
            continue;
        }
        const rmt_tx_channel_config_t channel = {
            .gpio_num = kGpio[l],
            .clk_src = RMT_CLK_SRC_DEFAULT,
            .resolution_hz = RESOLUTION_HZ,
            .mem_block_symbols = symbols,
            .trans_queue_depth = 2,
        };
        if (rmt_new_tx_channel(&channel, &s_channel[l]) != ESP_OK) {
            ESP_LOGE(TAG, "no RMT channel on GPIO %d", kGpio[l]);
            s_channel[l] = NULL;
            ok = false;
            continue;
        }
        if (s_encoder[l] == NULL && rmt_new_bytes_encoder(&bits, &s_encoder[l]) != ESP_OK) {
            release(l);
            ok = false;
            continue;
        }
        rmt_tx_register_event_callbacks(s_channel[l], &callbacks, NULL);
        if (rmt_enable(s_channel[l]) != ESP_OK) {
            release(l);
            ok = false;
            continue;
        }
        s_mask |= (uint8_t)(1u << l);
    }
    atomic_store(&s_pending, 0);
    s_done_us = esp_timer_get_time();
    return ok;
}

uint8_t led_mask(void) { return s_mask; }

bool led_ready(void) {
    return atomic_load(&s_pending) == 0 && esp_timer_get_time() - s_done_us >= LATCH_US;
}

bool led_send(const uint8_t lanes[NODE_LANES][NODE_LANE_BYTES], const uint16_t pixels[NODE_LANES]) {
    if (!led_ready() || s_mask == 0) {
        return false;
    }
    size_t length[LED_LANES] = {0};
    int sending = 0;
    for (int l = 0; l < LED_LANES; ++l) {
        if (((s_mask >> l) & 1u) != 0 && pixels[l] > 0) {
            length[l] = (size_t)pixels[l] * 3u;
            if (length[l] > NODE_LANE_BYTES) {
                length[l] = NODE_LANE_BYTES;
            }
            memcpy(s_buffer[l], lanes[l], length[l]);
            ++sending;
        }
    }
    if (sending == 0) {
        return false;
    }
    atomic_store(&s_pending, sending);
    const rmt_transmit_config_t once = {.loop_count = 0};
    for (int l = 0; l < LED_LANES; ++l) {
        if (length[l] == 0) {
            continue;
        }
        if (rmt_transmit(s_channel[l], s_encoder[l], s_buffer[l], length[l], &once) != ESP_OK) {
            /* This lane will not call back: count it done. */
            if (atomic_fetch_sub(&s_pending, 1) == 1) {
                s_done_us = esp_timer_get_time();
            }
        }
    }
    return true;
}

uint32_t led_frames(void) { return s_frames; }
