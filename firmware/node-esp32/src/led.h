/* WS2812 output on up to four GPIOs through the RMT peripheral (ESP-IDF's RMT TX driver and its
 * bytes encoder): at 10 MHz a 0 bit is high 0.4 us then low 0.8 us, a 1 bit high 0.8 us then low
 * 0.4 us, most significant bit first, with at least 300 us low between frames.
 *
 * Lanes 0 to 3 are the node board's outputs DOUT1 to DOUT4 (connectors J11 to J14, through its
 * 74AHCT245): GPIO2, GPIO4, GPIO16 and GPIO17 (hardware/node-power-board). Lanes 4 to 7 of the
 * shared configuration have no pin here and are ignored. Every active lane starts its frame at
 * the same time; the next frame waits until all have finished and the latch gap has passed.
 *
 * The classic ESP32's RMT has no DMA: it refills its memory from an interrupt, and a late refill
 * glitches the strip. Its 512 symbols of memory are shared out among the active lanes (256 each
 * for one or two, 128 each for three or four: fewer refills), and the channels must be created
 * from a task on the core the WiFi does not use, where their interrupts then run. */
#ifndef PSY_LED_H
#define PSY_LED_H

#include "node_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LED_LANES 4

/* The GPIO of lane 0 to 3, or -1. */
int led_lane_gpio(int lane);
/* (Re)creates the channels for the lanes in `mask` (bits 0 to 3; higher bits are ignored). Call
 * from the LED task, between frames (led_ready()). Returns false if a channel did not start. */
bool led_configure(uint8_t mask);
uint8_t led_mask(void); /* The lanes running. */
/* Every lane idle and past the latch gap. */
bool led_ready(void);
/* Starts a frame on every running lane: `pixels[l]` pixels of lanes[l] (copied: the caller's
 * buffers may change at once). */
bool led_send(const uint8_t lanes[NODE_LANES][NODE_LANE_BYTES], const uint16_t pixels[NODE_LANES]);
uint32_t led_frames(void);

#endif
