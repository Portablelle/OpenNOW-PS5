#include "stream/WebSocketClient.hpp"
#include "random.hpp"
#include <cassert>
#include <chrono>
#include <cstring>
#include <thread>

extern "C" void console_curl_setup(CURL*) {}

namespace opennow {
bool randomBytes(void* output, std::size_t length) noexcept {
    std::memset(output, 0xf1, length);
    return true;
}
}

int main(int argc, char** argv) {
    assert(argc == 3);
    WebSocketClient client(argv[1]);
    client.set_custom_headers({"Origin: https://play.geforcenow.com",
        "Sec-WebSocket-Protocol: x-nv-sessionid.fixture-session"});
    const bool large = !std::strcmp(argv[2], "large");
    const bool tooLarge = !std::strcmp(argv[2], "too-large");
    if (large)
        client.set_max_incoming_message(1024 * 1024);
    if (large || tooLarge) {
        assert(client.connect());
        std::vector<std::string> messages;
        client.set_on_message([&](const std::string& message) { messages.push_back(message); });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (messages.size() < 2 && client.is_connected() && std::chrono::steady_clock::now() < deadline) {
            client.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (tooLarge) {
            // Default limit unchanged for WebRTC signaling.
            assert(messages.empty() && !client.is_connected());
            assert(client.get_last_error() == "Incoming WebSocket frame is too large");
            return 0;
        }
        assert(messages.size() == 2);
        assert(messages[0] == std::string(200000, 'd'));
        assert(messages[1] == std::string(50000, 'a') + std::string(50000, 'b') + std::string(50000, 'c'));
        client.disconnect();
        return 0;
    }
    if (std::strcmp(argv[2], "success")) {
        assert(!client.connect());
        assert(client.get_last_error() == argv[2]);
        return 0;
    }
    assert(client.connect());
    std::vector<std::string> messages;
    client.set_on_message([&](const std::string& message) { messages.push_back(message); });
    client.send_message("{\"client\":1}");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (messages.size() < 2 && client.is_connected() && std::chrono::steady_clock::now() < deadline) {
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    assert((messages == std::vector<std::string>{"{\"text\":1}", "{\"binary\":1}"}));
    // Closing still writes a waiting frame, and the count survives the socket.
    assert(client.send_message("{\"last\":1}"));
    const auto last = client.frames_queued();
    client.disconnect();
    client.close();
    assert(client.frames_written() >= last);
    assert(!client.send_message("{}"));
}
