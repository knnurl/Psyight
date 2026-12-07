#include "output/node_update.h"

#include "output/node_setup.h"
#include "output/sha256.h"

#include <chrono>
#include <thread>
#include <vector>

namespace psyight {

namespace {

constexpr size_t kSlotBytes = 0x1e0000; // firmware/node-esp32/partitions.csv.
constexpr int kLineTimeoutMs = 10000;
constexpr int kSendTimeoutMs = 15000;
constexpr int kGetTimeoutMs = 700;

void set_stage(NodeUpdateProgress *p, NodeUpdateStage stage) {
    if (p != nullptr) {
        p->stage.store(stage, std::memory_order_release);
    }
}

// The node's "firmware" line, "" when it does not answer or has none.
std::string firmware_line(UdpSocket &socket, const std::array<std::uint8_t, 4> &node) {
    Result<std::string> reply = node_request(socket, node, "get", kGetTimeoutMs);
    if (!reply) {
        return {};
    }
    const auto settings = parse_node_settings(reply.value());
    const auto it = settings.find("firmware");
    return it == settings.end() ? std::string() : it->second;
}

} // namespace

std::string node_update_proof(std::string_view password, std::string_view nonce, size_t size,
                              std::string_view sha256_hex) {
    const std::string message =
        std::string(nonce) + ":" + std::to_string(size) + ":" + std::string(sha256_hex);
    return hex_lower(hmac_sha256(password, message));
}

Result<void> check_node_image(std::span<const std::uint8_t> image) {
    if (image.empty() || image[0] != 0xE9) {
        return Error{"not an ESP32 firmware image (firmware.bin from firmware/node-esp32)"};
    }
    if (image.size() > kSlotBytes) {
        return Error{"the image is larger than the node's app slot"};
    }
    return {};
}

std::string node_firmware_slot(std::string_view firmware) {
    const size_t at = firmware.find("slot ");
    if (at == std::string_view::npos) {
        return {};
    }
    std::string slot(firmware.substr(at + 5));
    const size_t end = slot.find_first_of(", ");
    return end == std::string::npos ? slot : slot.substr(0, end);
}

bool node_firmware_on_trial(std::string_view firmware) {
    return firmware.find("on trial") != std::string_view::npos;
}

Result<void> send_node_firmware(TcpConnection &connection, std::span<const std::uint8_t> image,
                                std::string_view password, NodeUpdateProgress *progress,
                                int erase_timeout_ms) {
    Result<std::string> hello = tcp_read_line(connection, kLineTimeoutMs);
    if (!hello) {
        return hello.error();
    }
    const std::string &h = hello.value();
    const std::string prefix = "PSYIGHT-OTA 1 ";
    if (h.rfind(prefix, 0) != 0 || h.size() <= prefix.size()) {
        return Error{"not a Psyight node's update service: \"" + h + "\""};
    }
    const std::string nonce = h.substr(prefix.size());
    const std::string digest = hex_lower(sha256(image));
    const std::string request = std::to_string(image.size()) + " " + digest + " " +
                                node_update_proof(password, nonce, image.size(), digest) + "\n";
    if (Result<void> r = connection.send_all(
            std::span(reinterpret_cast<const std::uint8_t *>(request.data()), request.size()),
            kSendTimeoutMs);
        !r) {
        return r;
    }
    set_stage(progress, NodeUpdateStage::erasing);
    Result<std::string> answer = tcp_read_line(connection, erase_timeout_ms);
    if (!answer) {
        return answer.error();
    }
    if (answer.value() != "OK") {
        return Error{"the node said: " + answer.value()};
    }
    set_stage(progress, NodeUpdateStage::sending);
    if (progress != nullptr) {
        progress->total.store(static_cast<long long>(image.size()), std::memory_order_release);
    }
    constexpr size_t kChunk = 4096;
    for (size_t at = 0; at < image.size(); at += kChunk) {
        const auto part = image.subspan(at, std::min(kChunk, image.size() - at));
        if (Result<void> r = connection.send_all(part, kSendTimeoutMs); !r) {
            return r;
        }
        if (progress != nullptr) {
            progress->sent.store(static_cast<long long>(at + part.size()),
                                 std::memory_order_release);
        }
    }
    set_stage(progress, NodeUpdateStage::checking);
    Result<std::string> done = tcp_read_line(connection, erase_timeout_ms);
    if (!done) {
        return done.error();
    }
    if (done.value() != "DONE") {
        return Error{"the node said: " + done.value()};
    }
    return {};
}

NodeUpdateResult update_node_firmware(const std::array<std::uint8_t, 4> &node,
                                      std::span<const std::uint8_t> image,
                                      const std::string &password, NodeUpdateProgress *progress,
                                      int confirm_timeout_ms) {
    NodeUpdateResult out;
    if (Result<void> ok = check_node_image(image); !ok) {
        out.message = ok.error().message;
        return out;
    }
    set_stage(progress, NodeUpdateStage::connecting);
    Result<std::unique_ptr<UdpSocket>> socket = open_udp_socket();
    if (socket) {
        out.firmware_before = firmware_line(*socket.value(), node);
    }
    Result<std::unique_ptr<TcpConnection>> connection = tcp_connect({node, kNodeUpdatePort}, 5000);
    if (!connection) {
        out.message = connection.error().message +
                      ". This node takes no updates over the network: the STM32 node never "
                      "does, and an ESP32 node needs its first OTA-capable firmware over USB.";
        return out;
    }
    if (Result<void> sent = send_node_firmware(*connection.value(), image, password, progress);
        !sent) {
        out.message =
            "Update failed: " + sent.error().message + ". The node keeps the firmware it had.";
        return out;
    }
    connection.value().reset();
    // The node restarts into the image (about 3 s), then confirms it once its network is up.
    set_stage(progress, NodeUpdateStage::restarting);
    std::this_thread::sleep_for(std::chrono::seconds(4));
    set_stage(progress, NodeUpdateStage::confirming);
    const std::string before_slot = node_firmware_slot(out.firmware_before);
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(confirm_timeout_ms);
    while (std::chrono::steady_clock::now() < deadline && socket) {
        const std::string now = firmware_line(*socket.value(), node);
        if (!now.empty()) {
            out.firmware_after = now;
            const std::string slot = node_firmware_slot(now);
            if (!node_firmware_on_trial(now) && (before_slot.empty() || slot != before_slot)) {
                out.ok = true;
                out.message = "Updated: the node runs the new firmware, confirmed.";
                return out;
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
    if (out.firmware_after.empty()) {
        out.message = "Written, but the node has not answered since its restart. Look at it, and "
                      "read it again in a minute: if the new firmware failed, it goes back to "
                      "the previous one by itself.";
    } else if (node_firmware_on_trial(out.firmware_after)) {
        out.message = "Written; the new firmware is still on trial (it confirms once the node's "
                      "network is up, else goes back to the previous one).";
    } else {
        out.message = "The node went back to its previous firmware: the new one failed its trial "
                      "(a crash, a hang or no network).";
    }
    return out;
}

std::optional<std::filesystem::path> newest_node_firmware(std::filesystem::path start) {
    std::error_code error;
    start = std::filesystem::absolute(start, error);
    std::optional<std::filesystem::path> best;
    std::filesystem::file_time_type best_time{};
    for (std::filesystem::path dir = start; !dir.empty(); dir = dir.parent_path()) {
        const std::filesystem::path builds = dir / "firmware" / "node-esp32" / ".pio" / "build";
        if (std::filesystem::is_directory(builds, error)) {
            for (const auto &entry : std::filesystem::directory_iterator(builds, error)) {
                const std::filesystem::path bin = entry.path() / "firmware.bin";
                if (std::filesystem::is_regular_file(bin, error)) {
                    const auto t = std::filesystem::last_write_time(bin, error);
                    if (!best || t > best_time) {
                        best = bin;
                        best_time = t;
                    }
                }
            }
            return best;
        }
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return best;
}

} // namespace psyight
