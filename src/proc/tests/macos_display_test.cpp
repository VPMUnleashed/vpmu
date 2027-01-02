// license:BSD-3-Clause
// Test the real display/link with generated assets and a local synthetic client.
#include "../av/av_display.h"
#include "../proc_av.h"

#include <arpa/inet.h>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace vpmu_proc;

static void check(bool result, const std::string &message)
{
    if (!result) throw std::runtime_error(message);
}

struct socket_guard {
    int fd = -1;
    ~socket_guard() { if (fd >= 0) close(fd); }
};

static std::string line_from(int fd)
{
    std::string line;
    char ch;
    while (line.size() < 1024) {
        check(recv(fd, &ch, 1, 0) == 1, "receive from synthetic display link");
        if (ch == '\n') return line;
        if (ch != '\r') line += ch;
    }
    throw std::runtime_error("unexpectedly long display message");
}

static void send_message(int fd, const std::string &line)
{
    const std::string message = line + "\r\n";
    size_t sent = 0;
    while (sent < message.size()) {
        const ssize_t n = send(fd, message.data() + sent, message.size() - sent, 0);
        check(n > 0, "send to synthetic display link");
        sent += size_t(n);
    }
}

static void run(const std::string &assets, bool zip)
{
    std::mutex mu;
    std::condition_variable changed;
    bool blue_composited = false, green_composited = false;
    uint32_t last_clear = 0, last_half = 0, last_solid = 0;
    av_display display([](const std::string &s) { std::fprintf(stderr, "%s\n", s.c_str()); });
    av_link link([](const std::string &s) { std::fprintf(stderr, "%s\n", s.c_str()); });
    struct stop_guard {
        av_link &link;
        av_display &display;
        ~stop_guard() { link.stop(); display.stop(); }
    } stop{link, display};
    std::string error;
    display.maker_version("1.7.1");
    check(display.start(zip ? assets : "", zip ? "game/tank/assets/" : "", zip ? "" : assets, "",
        [&](const std::string &message) { return link.send(message); },
        [&](int screen, const uint32_t *pixels, int width, int height) {
            if (screen != 0 || width != 16 || height != 16) return;
            const uint32_t clear = pixels[8 * 16 + 1], half = pixels[8 * 16 + 7], solid = pixels[8 * 16 + 14];
            const auto red = [](uint32_t p) { return (p >> 16) & 255; };
            const auto green = [](uint32_t p) { return (p >> 8) & 255; };
            const auto blue = [](uint32_t p) { return p & 255; };
            const bool red_video = red(solid) > 200 && green(solid) < 40 && blue(solid) < 40 && red(half) > 80 && red(half) < 160;
            std::lock_guard<std::mutex> lock(mu);
            last_clear = clear; last_half = half; last_solid = solid;
            blue_composited |= red_video && blue(clear) > 200 && red(clear) < 30 && green(clear) < 30 && blue(half) > 80 && blue(half) < 160;
            green_composited |= red_video && green(clear) > 200 && red(clear) < 30 && blue(clear) < 30 && green(half) > 80 && green(half) < 160;
            changed.notify_all();
        }, error), "start display: " + error);
    check(link.start(0, "1.7.1", "", [&](const std::string &line) { display.message(line); }, error), "start link: " + error);
    socket_guard client;
    client.fd = socket(AF_INET, SOCK_STREAM, 0);
    check(client.fd >= 0, "create synthetic client socket");
    int one = 1;
    setsockopt(client.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    timeval timeout { 5, 0 };
    setsockopt(client.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(uint16_t(link.port()));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(connect(client.fd, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0, "connect synthetic client");
    check(line_from(client.fd).find("1.7.1") != std::string::npos, "display link version greeting");
    check(link.send(R"({"syntheticReply":true})"), "send to synthetic client");
    check(line_from(client.fd).find("syntheticReply") != std::string::npos, "receive synthetic reply");
    {
        std::unique_lock<std::mutex> lock(mu);
        check(changed.wait_for(lock, std::chrono::seconds(10), [&] { return blue_composited; }), "alpha video over blue background");
    }
    send_message(client.fd, R"({"setAttribute":{"id":"background","fillColor":[0,255,0]}})");
    send_message(client.fd, R"({"setAttribute":{"id":"beep","play":true}})");
    {
        std::unique_lock<std::mutex> lock(mu);
        const bool ok = changed.wait_for(lock, std::chrono::seconds(10), [&] { return green_composited; });
        if (!ok) std::fprintf(stderr, "last pixels: clear=%08x half=%08x solid=%08x\n", last_clear, last_half, last_solid);
        check(ok, "TCP scene update and alpha video over green background");
    }
    int16_t left[16] = {}, right[16] = {};
    bool sound = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (display.sound(left, right, 16)) { sound = left[0] > 0 && right[0] < 0; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(sound, "TCP-triggered synthetic stereo sound");
    close(client.fd);
    client.fd = -1;
    link.stop();
    display.stop();
    std::printf("synthetic %s: TCP, alpha compositing, update, sound and stop passed\n", zip ? "ZIP" : "folder");
}

int main(int argc, char **argv)
{
    try {
        check(argc == 3, "usage: macos_display_test <assets-directory> <assets-zip>");
        run(argv[1], false);
        run(argv[2], true);
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
