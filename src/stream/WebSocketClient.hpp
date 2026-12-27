#pragma once

#include <string>
#include <vector>
#include <functional>
#include <cstdint>
#include <curl/curl.h>
#include "websocket_write_queue.hpp"

class WebSocketClient {
public:
    using MessageCallback = std::function<void(const std::string&)>;
    // Diagnostic observer: called for every complete incoming frame (opcode, payload size, FIN).
    using FrameCallback = std::function<void(uint8_t, size_t, bool)>;

    WebSocketClient(const std::string& url);
    ~WebSocketClient();

    bool connect();
    void disconnect();
    // Last disconnect() pass, then the socket closes: nothing is written afterwards.
    void close();
    void poll();
    // False if not queued.
    bool send_message(const std::string& msg);
    // Control-frame ping (the classic NVST RTSP channel's 2 s keepalive). False if not queued.
    bool send_ping(const uint8_t* payload, size_t length);

    void set_on_message(MessageCallback cb) { on_message_ = cb; }
    void set_on_frame(FrameCallback cb) { on_frame_ = cb; }
    // Largest incoming message (after reassembling fragments). Default 64 KiB for WebRTC
    // signaling; the classic NVST RTSP channel raises it for DESCRIBE (upstream allows 4 MiB).
    void set_max_incoming_message(size_t bytes) { max_incoming_ = bytes; }
    void set_custom_headers(const std::vector<std::string>& headers) { custom_headers_ = headers; }
    bool is_connected() const { return connected_; }
    // Outgoing frames written to the socket, and those plus the ones still queued. Kept after a loss.
    uint64_t frames_written() const { return tx_queue_.written(); }
    uint64_t frames_queued() const { return tx_queue_.queued(); }
    std::string get_last_error() const { return last_error_; }

private:
    std::string url_;
    std::vector<std::string> custom_headers_;
    CURL* curl_ = nullptr;
    MessageCallback on_message_;
    FrameCallback on_frame_;
    size_t max_incoming_ = 64 * 1024;
    bool connected_ = false;
    bool closing_ = false;
    std::string last_error_;
    std::string pending_receive_error_;
    std::vector<uint8_t> rx_buffer_;
    std::string fragmented_message_;
    uint8_t fragmented_opcode_ = 0;
    opennow::websocket::WriteQueue tx_queue_;

    void close_transport();
    bool drain_outgoing();
    bool send_handshake(const uint8_t* data, size_t length);
    bool send_frame(uint8_t opcode, const uint8_t* payload, size_t length);
};
