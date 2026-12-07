/* Firmware over the network, so a node in its box needs no USB cable: a TCP service on port 3232
 * that writes a new image into the other app slot and boots it. From firmware/node-esp32:
 *
 *     pio run -e ota -t upload --upload-port <node address>
 *
 * (tools/ota.py, the sender, is what that runs.) One update at a time:
 *   node:   "PSYIGHT-OTA 1 <nonce, 32 hex>\n"
 *   sender: "<size> <sha256 of the image, hex> <HMAC-SHA256(password, nonce:size:sha256), hex>\n"
 *   node:   "OK\n" (or "ERR <why>\n" and closes)
 *   sender: the image, size bytes
 *   node:   "DONE\n" and reboots into it, or "ERR <why>\n" (the running firmware stays).
 * The password never crosses the network; the default is "psyight-node", changed with
 * "set ota_password <password>" then "save".
 *
 * A new image runs on trial (the bootloader's app rollback): it is confirmed once the node has
 * run 10 s with its network up (joined, or its own access point open); if it crashes or hangs
 * first, or has no network after 120 s, the bootloader returns to the previous image. */
#ifndef PSY_OTA_H
#define PSY_OTA_H

#include <stdbool.h>
#include <stdint.h>

#define OTA_PORT 3232
#define OTA_DEFAULT_PASSWORD "psyight-node"

/* Starts the service on core `core` with the password (copied). */
void ota_start(const char *password, int core);
/* Replaces the password used for the next update. */
void ota_set_password(const char *password);
bool ota_busy(void);
/* Call about once a second: confirms or rolls back an image on trial (see above). */
void ota_check_trial(bool network_up, uint32_t uptime_ms);
/* "1.2.3 (Nov 30 2026 12:00:00), slot ota_0, confirmed" for the get reply. */
void ota_describe(char *text, int capacity);

#endif
