// license:BSD-3-Clause

// Deflate64 (zip method 9), as Cactus Canyon 1.1.7's software is packed: zlib's contrib/infback9 (ext/infback9).
// inflateBack9 pulls its input and pushes its output through callbacks, so it runs on a thread of its own and the
// reader takes the output from a short queue: the decoder and the build work side by side, and a paused build
// holds the decoder too (the queue fills). Closing the stream (a pass ends, Stop) ends the thread.

#include "source.h"

#include "zlib.h"
#include "infback9.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace rombuild
{

namespace
{

class Inflate64Stream final : public Stream
{
public:
   explicit Inflate64Stream(std::unique_ptr<File> f) : m_file(std::move(f)), m_in(1 << 20), m_window(1 << 16)
   {
      std::memset(&m_z, 0, sizeof(m_z));
      if (inflateBack9Init(&m_z, m_window.data()) != Z_OK)
         throw BuildError("zlib could not start.");
      m_thread = std::thread([this] { run(); });
   }

   ~Inflate64Stream() override
   {
      {
         std::lock_guard<std::mutex> lock(m_m);
         m_abort = true;
      }
      m_cv.notify_all();
      m_thread.join();
      inflateBack9End(&m_z);
   }

   size_t read(uint8_t* b, size_t n) override
   {
      size_t done = 0;
      std::unique_lock<std::mutex> lock(m_m);
      while (done < n)
      {
         m_cv.wait(lock, [this] { return !m_queue.empty() || m_ended; });
         if (m_queue.empty())
            break;   // the stream ended: what is here is all (a read past it says so)
         const std::vector<uint8_t>& front = m_queue.front();
         const size_t take = std::min(n - done, front.size() - m_front_at);
         std::memcpy(b + done, front.data() + m_front_at, take);
         done += take;
         m_front_at += take;
         if (m_front_at == front.size())
         {
            m_queue.pop_front();
            m_front_at = 0;
            m_cv.notify_all();
         }
      }
      if (done == 0 && !m_error.empty())
         throw InvalidData(m_error);
      return done;
   }

private:
   static constexpr size_t queue_chunks = 16;   // at most 1 MB unpacked waiting (the decoder hands 64 KB at most)

   static unsigned in(void* d, z_const unsigned char** buf)
   {
      Inflate64Stream* s = static_cast<Inflate64Stream*>(d);
      if (s->m_abort)
         return 0;
      try
      {
         const size_t got = s->m_file->read(s->m_in.data(), s->m_in.size());
         *buf = s->m_in.data();
         return static_cast<unsigned>(got);
      }
      catch (const std::exception& e)
      {
         s->m_read_error = e.what();
         return 0;
      }
   }

   static int out(void* d, unsigned char* buf, unsigned len)
   {
      Inflate64Stream* s = static_cast<Inflate64Stream*>(d);
      std::unique_lock<std::mutex> lock(s->m_m);
      s->m_cv.wait(lock, [s] { return s->m_queue.size() < queue_chunks || s->m_abort; });
      if (s->m_abort)
         return 1;
      try
      {
         s->m_queue.emplace_back(buf, buf + len);
      }
      catch (const std::exception&)
      {
         s->m_read_error = "Not enough memory to unpack the image.";
         return 1;
      }
      s->m_cv.notify_all();
      return 0;
   }

   void run()
   {
      const int r = inflateBack9(&m_z, in, this, out, this);
      std::lock_guard<std::mutex> lock(m_m);
      if (!m_read_error.empty())
         m_error = m_read_error;
      else if (r == Z_DATA_ERROR)
         m_error = "The compressed data is damaged" + (m_z.msg ? " (" + std::string(m_z.msg) + ")" : std::string()) + ".";
      else if (r == Z_MEM_ERROR)
         m_error = "Not enough memory to unpack the image.";
      // else Z_STREAM_END, or Z_BUF_ERROR: the data ended before the stream did, or the stream was closed
      m_ended = true;
      m_cv.notify_all();
   }

   std::unique_ptr<File> m_file;
   std::vector<uint8_t> m_in, m_window;
   z_stream m_z;
   std::mutex m_m;
   std::condition_variable m_cv;
   std::deque<std::vector<uint8_t>> m_queue;   // the decoder's output, not read yet
   size_t m_front_at = 0;                      // how much of the queue's first chunk was read
   std::atomic<bool> m_abort{ false };
   bool m_ended = false;
   std::string m_error, m_read_error;          // m_read_error: the decoder's thread only, until it ends
   std::thread m_thread;                       // last: started when all the rest is there
};

} // namespace

std::unique_ptr<Stream> open_inflate64(std::unique_ptr<File> f)
{
   return std::make_unique<Inflate64Stream>(std::move(f));
}

} // namespace rombuild
