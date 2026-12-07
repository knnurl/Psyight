// Node firmware updates (output/node_update.h): the hashing against the standard vectors, the
// password proof against Python's (tools/ota.py), the protocol against a stand-in for the node's
// service (firmware/node-esp32/src/ota.c), and finding the newest build. A real node: skipped.

#include "output/node_update.h"
#include "output/sha256.h"
#include "output/tcp_socket.h"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

using namespace psyight;

namespace {

std::string hex_of(std::string_view text) {
    return hex_lower(
        sha256(std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size())));
}

Result<void> send_text(TcpConnection &c, const std::string &text) {
    return c.send_all(std::span(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()),
                      2000);
}

// The node's side, as src/ota.c: hello, check the proof, OK, take the image, check its SHA-256.
struct FakeNode {
    std::string password = kNodeUpdateDefaultPassword;
    bool corrupt = false;
    std::vector<std::uint8_t> received;
    std::string said;

    void serve(TcpListener &listener) {
        Result<std::unique_ptr<TcpConnection>> c = listener.accept(5000);
        REQUIRE(c.ok());
        TcpConnection &s = *c.value();
        const std::string nonce = "00112233445566778899aabbccddeeff";
        REQUIRE(send_text(s, "PSYIGHT-OTA 1 " + nonce + "\n").ok());
        Result<std::string> line = tcp_read_line(s, 5000);
        REQUIRE(line.ok());
        const std::string &l = line.value();
        const size_t a = l.find(' ');
        const size_t b = l.find(' ', a + 1);
        const size_t size = std::stoul(l.substr(0, a));
        const std::string sha = l.substr(a + 1, b - a - 1);
        const std::string proof = l.substr(b + 1);
        if (proof != node_update_proof(password, nonce, size, sha)) {
            said = "ERR wrong password";
            (void)send_text(s, said + "\n");
            return;
        }
        REQUIRE(send_text(s, "OK\n").ok());
        std::vector<std::uint8_t> buffer(4096);
        while (received.size() < size) {
            Result<size_t> n = s.receive(buffer, 5000);
            REQUIRE(n.ok());
            received.insert(received.end(), buffer.begin(),
                            buffer.begin() + static_cast<std::ptrdiff_t>(n.value()));
        }
        if (corrupt) {
            received[10] ^= 0xFF;
        }
        said = hex_lower(sha256(received)) == sha ? "DONE" : "ERR checksum mismatch";
        (void)send_text(s, said + "\n");
    }
};

std::vector<std::uint8_t> fake_image(size_t size) {
    std::vector<std::uint8_t> image(size);
    for (size_t i = 0; i < size; ++i) {
        image[i] = static_cast<std::uint8_t>(i * 31u + 7u);
    }
    image[0] = 0xE9; // An ESP32 app image's magic.
    return image;
}

} // namespace

TEST_CASE("node update: SHA-256 and HMAC-SHA256 match the standard vectors") {
    CHECK(hex_of("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(hex_of("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string million(1000000, 'a');
    CHECK(hex_of(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    // RFC 4231 test case 2.
    CHECK(hex_lower(hmac_sha256("Jefe", "what do ya want for nothing?")) ==
          "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    // A key longer than the block is hashed first (RFC 4231 test case 6).
    CHECK(hex_lower(hmac_sha256(std::string(131, '\xaa'),
                                "Test Using Larger Than Block-Size Key - Hash Key First")) ==
          "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

TEST_CASE("node update: the password proof is the one tools/ota.py sends") {
    // Python: hmac.new(b"psyight-node", b"<nonce>:820752:<sha256('abc')>", sha256).hexdigest()
    CHECK(node_update_proof("psyight-node", "00112233445566778899aabbccddeeff", 820752,
                            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") ==
          "0c59b9d17b7dd8fba3d9f0cf270d065043a04a0866bfb02cd3ec7c06e824e2d0");
    CHECK(node_firmware_slot("abc (Dec  7 2026 22:52:12), slot ota_1, on trial") == "ota_1");
    CHECK(node_firmware_slot("abc (Dec  7 2026 22:52:12), slot ota_0") == "ota_0");
    CHECK(node_firmware_slot("") == "");
    CHECK(node_firmware_on_trial("x, slot ota_1, on trial"));
    CHECK_FALSE(node_firmware_on_trial("x, slot ota_1"));
    CHECK(check_node_image(fake_image(1000)).ok());
    std::vector<std::uint8_t> not_esp32 = fake_image(1000);
    not_esp32[0] = 0x7F; // An ELF file, say.
    CHECK_FALSE(check_node_image(not_esp32).ok());
    CHECK_FALSE(check_node_image(fake_image(0x1e0001)).ok());
}

TEST_CASE("node update: the protocol against a stand-in node: sent whole, refused, corrupted") {
    const std::vector<std::uint8_t> image = fake_image(300000);
    const auto run = [&](FakeNode &node, const std::string &password) {
        Result<std::unique_ptr<TcpListener>> listener = tcp_listen({127, 0, 0, 1});
        REQUIRE(listener.ok());
        std::thread t([&] { node.serve(*listener.value()); });
        Result<std::unique_ptr<TcpConnection>> c =
            tcp_connect({{127, 0, 0, 1}, listener.value()->port()}, 2000);
        REQUIRE(c.ok());
        NodeUpdateProgress progress;
        const Result<void> r = send_node_firmware(*c.value(), image, password, &progress, 5000);
        t.join();
        if (r.ok()) {
            CHECK(progress.sent.load() == static_cast<long long>(image.size()));
            CHECK(progress.stage.load() == NodeUpdateStage::checking);
        }
        return r;
    };
    FakeNode good;
    CHECK(run(good, "psyight-node").ok());
    CHECK(good.received == image);
    CHECK(good.said == "DONE");

    FakeNode wrong;
    const Result<void> refused = run(wrong, "guess");
    REQUIRE_FALSE(refused.ok());
    CHECK(refused.error().message.find("wrong password") != std::string::npos);
    CHECK(wrong.received.empty());

    FakeNode corrupt;
    corrupt.corrupt = true;
    const Result<void> mismatch = run(corrupt, "psyight-node");
    REQUIRE_FALSE(mismatch.ok());
    CHECK(mismatch.error().message.find("checksum") != std::string::npos);

    // Nothing listening: refused, not a hang.
    Result<std::unique_ptr<TcpListener>> closed = tcp_listen({127, 0, 0, 1});
    REQUIRE(closed.ok());
    const std::uint16_t port = closed.value()->port();
    closed.value().reset();
    CHECK_FALSE(tcp_connect({{127, 0, 0, 1}, port}, 2000).ok());
}

TEST_CASE("node update: the newest node build is found from the app's folder") {
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / "psyight_newest_firmware_test";
    std::filesystem::remove_all(root);
    const std::filesystem::path builds = root / "firmware" / "node-esp32" / ".pio" / "build";
    std::filesystem::create_directories(builds / "esp32dev");
    std::filesystem::create_directories(builds / "ota");
    std::filesystem::create_directories(root / "app" / "build" / "release");
    CHECK_FALSE(newest_node_firmware(root / "app" / "build" / "release").has_value());
    std::ofstream(builds / "esp32dev" / "firmware.bin") << "old";
    std::filesystem::last_write_time(builds / "esp32dev" / "firmware.bin",
                                     std::filesystem::file_time_type::clock::now() -
                                         std::chrono::hours(1));
    std::ofstream(builds / "ota" / "firmware.bin") << "new";
    const auto found = newest_node_firmware(root / "app" / "build" / "release");
    REQUIRE(found.has_value());
    CHECK(found->parent_path().filename() == "ota");
    std::filesystem::remove_all(root);
}

// On a real ESP32 node, skipped in CI: PSYIGHT_TEST_NODE names its address; the image is this
// checkout's newest build. The node restarts into it (the show pauses about 3 s).
//   psyight_tests -tc="node update: a real node*" --no-skip
TEST_CASE("node update: a real node takes the newest build and confirms it" * doctest::skip()) {
    char *value = nullptr;
    size_t length = 0;
    std::string address;
    if (_dupenv_s(&value, &length, "PSYIGHT_TEST_NODE") == 0 && value != nullptr) {
        address = value;
    }
    std::free(value);
    const auto node = parse_ipv4(address);
    REQUIRE_MESSAGE(node.has_value(), "set PSYIGHT_TEST_NODE to the node's address");
    const auto bin = newest_node_firmware(PSYIGHT_TESTS_DIR);
    REQUIRE(bin.has_value());
    std::ifstream file(*bin, std::ios::binary);
    const std::vector<std::uint8_t> image((std::istreambuf_iterator<char>(file)),
                                          std::istreambuf_iterator<char>());
    const auto start = std::chrono::steady_clock::now();
    NodeUpdateProgress progress;
    const NodeUpdateResult r =
        update_node_firmware(*node, image, kNodeUpdateDefaultPassword, &progress);
    MESSAGE(bin->string()
            << ": " << r.message << " Before: " << r.firmware_before
            << "; after: " << r.firmware_after << "; "
            << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
            << " s");
    CHECK(r.ok);
    CHECK(node_firmware_slot(r.firmware_after) != node_firmware_slot(r.firmware_before));
}
