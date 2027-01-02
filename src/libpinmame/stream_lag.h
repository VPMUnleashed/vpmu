// license:BSD-3-Clause

// A host plays our sound stream from a queue, in order and in real time (VPX 10.9: up to one second). What once stays in
// that queue stays there: every sound after it plays that much later until the game ends. The machine itself adds at most
// 0.1 s (TIME_FENCE_MAX_CATCHUP, cpuexec.c), which also carries the sound over a short stall. More comes from a sound
// device that started late, stood still or runs slower than the PC's clock: only the host sees that, and newer ones tell
// (GetAudioStreamMsg). With a host that does not, what it holds is reckoned from what was sent and the time since.
// When for a whole second it never was below STREAM_LAG_MAX, the next blocks are left out until STREAM_LAG_KEEP is held,
// and what goes on is faded into. Used on the host's main thread only.

#pragma once

#include <algorithm>
#include <vector>

static constexpr double STREAM_LAG_MAX = 0.14;   // s
static constexpr double STREAM_LAG_KEEP = 0.09;  // s, of the lowest the queue was at
static constexpr double STREAM_LAG_FADE = 0.005; // s

class StreamLag final
{
public:
   void Reset() { *this = StreamLag(); }

   // The next block, of <frames> frames, at <now> (s). <held>: the frames the host holds, < 0 if it does not tell.
   // Returns false if the block is to be left out, else it may have been changed
   template <typename T> bool Next(T* block, const unsigned int frames, const unsigned int channels, const double rate, const double now, const double held)
   {
      if (frames == 0 || channels == 0 || rate <= 0.)
         return true;
      if (!m_started)
      {
         m_started = true;
         m_since = now;
      }
      else
         m_held = std::max(0., m_held - (now - m_last) * rate);
      m_last = now;
      if (held >= 0.)
         m_held = held;

      m_low = m_low < 0. ? m_held : std::min(m_low, m_held);
      if (now - m_since >= 1.)
      {
         if (m_low > STREAM_LAG_MAX * rate)
            m_skip = m_low - STREAM_LAG_KEEP * rate;
         m_low = -1.;
         m_since = now;
      }

      const unsigned int fade = std::min(frames, static_cast<unsigned int>(STREAM_LAG_FADE * rate));
      if (m_skip >= frames)
      {
         if (m_tail.empty()) // how what the host has would have gone on
            for (unsigned int i = 0; i < fade * channels; i++)
               m_tail.push_back(static_cast<float>(block[i]));
         m_skip -= frames;
         m_left += frames;
         return false;
      }
      m_skip = 0.;
      if (!m_tail.empty())
      {
         const unsigned int n = std::min(fade, static_cast<unsigned int>(m_tail.size() / channels));
         for (unsigned int i = 0; i < n; i++)
         {
            const float in = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
            for (unsigned int c = 0; c < channels; c++)
            {
               T& s = block[i * channels + c];
               s = static_cast<T>(m_tail[i * channels + c] * (1.f - in) + static_cast<float>(s) * in);
            }
         }
         m_tail.clear();
         m_low = -1.; // measured anew
         m_since = now;
      }
      if (m_held + frames > rate) // VPX drops all it holds then
         m_held = 0.;
      m_held += frames;
      return true;
   }

   double LeftOut() const { return m_left; } // frames, in all

private:
   bool m_started = false;
   double m_last = 0., m_since = 0.;
   double m_held = 0.;
   double m_low = -1.;
   double m_skip = 0.;
   double m_left = 0.;
   std::vector<float> m_tail;
};
