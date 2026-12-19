// license:BSD-3-Clause
// Decode one clip from stdin without writing media to disk. Compare every byte
// of each I420 picture and its PTS, including the last frames after a flush.
#include "spike2_set.h"
#include "spike2_video.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#ifdef VIDEO_REFERENCE
#define spike2_clip reference_clip
#include "reference_video.h"
#undef spike2_clip
#else
using reference_clip = spike2_clip;
#endif

// This host holds the whole compressed sample in memory.
void spike2_set::read_ahead(const uint8_t *, size_t) {}

static void check(bool ok, const char *message) {
    if (!ok) {
        std::fprintf(stderr, "video-check: %s\n", message);
        std::exit(1);
    }
}

int main(int argc, char **argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _putenv_s("VPMU_VIDEO_AHEAD", "0");
#else
    setenv("VPMU_VIDEO_AHEAD", "0", 1);
#endif
    const unsigned depth = argc == 2 ? unsigned(std::atoi(argv[1])) : 2;
    std::vector<uint8_t> bytes;
    uint8_t buf[65536];
    while (size_t n = std::fread(buf, 1, sizeof(buf), stdin))
        bytes.insert(bytes.end(), buf, buf + n);

    std::string error;
    reference_clip sync;
    spike2_clip worker;
    check(sync.open(bytes.data(), bytes.size(), error), "invalid reference clip");
    check(worker.open(bytes.data(), bytes.size(), error), "invalid worker clip");
    check(sync.frames() == worker.frames() && sync.picture_bytes() == worker.picture_bytes(),
          "different stream metadata");
    check(worker.start_ahead(depth), "worker unavailable");
    std::vector<uint8_t> ref(sync.picture_bytes()), test(worker.picture_bytes());
    unsigned pictures = 0, waits = 0;
    auto compare = [&](size_t limit) {
        for (size_t i = 0; i < limit; ++i) {
            uint64_t a = 0, b = 0;
            const bool expected = sync.decode_next(ref.data(), a);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            spike2_clip::result result;
            while ((result = worker.poll_next(test.data(), b)) == spike2_clip::result::pending) {
                check(std::chrono::steady_clock::now() < deadline, "decoder timeout");
                ++waits;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            check(expected == (result == spike2_clip::result::picture), "different EOS");
            if (!expected) return i;
            check(a == b, "different timestamp");
            check(ref == test, "different pixels");
            ++pictures;
        }
        return limit;
    };
    const size_t n = compare(sync.frames() + 1);
    check(n > 0 && n == sync.frames(), "frame count differs from track");
    // Seek after EOS, change target while paused, resume, then seek in flight.
    const uint64_t mid = sync.duration_ns() / 2;
    worker.pause_ahead();
    worker.seek(0);
    worker.seek(mid);
    sync.seek(mid);
    check(worker.start_ahead(depth), "resume failed");
    compare(9);
    worker.seek(mid / 2);
    worker.seek(0);
    sync.seek(0);
    check(compare(12) == std::min<size_t>(12, n), "rewind failed");
    // Retirement while there is still work may not block the emulation thread.
    worker.seek(mid);
    worker.request_stop();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!worker.stopped()) {
        check(std::chrono::steady_clock::now() < deadline, "worker did not stop");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::printf("%u,%u,%zu,%u,%u\n", worker.width(), worker.height(), n, pictures, waits);
}
