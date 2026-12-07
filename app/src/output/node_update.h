// Updating the ESP32 node's firmware over the network, from Preflight > Node setup: the node's
// update service (firmware/node-esp32/src/ota.h, TCP 3232) spoken as tools/ota.py speaks it.
//   node: "PSYIGHT-OTA 1 <nonce>"; app: "<size> <sha256> <HMAC-SHA256(password,
//   nonce:size:sha256)>"; node: "OK" (after erasing its other slot) or "ERR ..."; app: the image;
//   node: "DONE" (then restarts into it) or "ERR ...".
// The node runs the new image on trial and confirms it once its network is up (10 s), or goes
// back to the previous one; update_node_firmware waits for that and reports which.
// The STM32 node has no update service (its ST-LINK USB is the way in).
#pragma once

#include "core/result.h"
#include "output/tcp_socket.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace psyight {

inline constexpr std::uint16_t kNodeUpdatePort = 3232;
inline constexpr const char *kNodeUpdateDefaultPassword = "psyight-node";

enum class NodeUpdateStage { connecting, erasing, sending, checking, restarting, confirming };

// Written by the update's thread, read by the GUI.
struct NodeUpdateProgress {
    std::atomic<NodeUpdateStage> stage{NodeUpdateStage::connecting};
    std::atomic<long long> sent{0};
    std::atomic<long long> total{0};
};

struct NodeUpdateResult {
    bool ok = false;             // Written, and the node runs it confirmed.
    std::string message;         // What happened, for the operator.
    std::string firmware_before; // The node's "firmware" line before and after ("" unknown).
    std::string firmware_after;
};

// The password proof: HMAC-SHA256(password, "nonce:size:sha256_hex"), lower-case hex.
std::string node_update_proof(std::string_view password, std::string_view nonce, size_t size,
                              std::string_view sha256_hex);

// An ESP32 app image (first byte 0xE9) that fits a slot (1,966,080 bytes).
Result<void> check_node_image(std::span<const std::uint8_t> image);

// The protocol over an open connection; returns once the node has said DONE.
Result<void> send_node_firmware(TcpConnection &connection, std::span<const std::uint8_t> image,
                                std::string_view password, NodeUpdateProgress *progress = nullptr,
                                int erase_timeout_ms = 60000);

// The whole update, blocking (off the GUI thread): reads the node's firmware line, sends the
// image, then asks the node (UDP 6455) until it reports the new image confirmed, at most
// confirm_timeout_ms.
NodeUpdateResult update_node_firmware(const std::array<std::uint8_t, 4> &node,
                                      std::span<const std::uint8_t> image,
                                      const std::string &password,
                                      NodeUpdateProgress *progress = nullptr,
                                      int confirm_timeout_ms = 60000);

// The newest ESP32 node build in this checkout: firmware/node-esp32/.pio/build/*/firmware.bin
// in `start` or a folder above it (the app runs from app/build/...).
std::optional<std::filesystem::path> newest_node_firmware(std::filesystem::path start);

// "ota_1" from a firmware line ("... slot ota_1, on trial"); "" when absent.
std::string node_firmware_slot(std::string_view firmware);
bool node_firmware_on_trial(std::string_view firmware);

} // namespace psyight
