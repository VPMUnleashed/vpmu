// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: the video decoder (av_video.h) on Linux, FFmpeg's. A video's thread and the frames it keeps
// ahead are here; what touches FFmpeg is in av_ffmpeg.cpp, compiled once for each version of FFmpeg that
// cmake/proc.cmake lists. When the first video plays, the oldest of them this system has is taken; one that has none plays
// no videos (a video then says why), and VPMU's library loads without them all the same.

#include "av_video_ffmpeg.h"
#include "av_draw.h"

#if defined(VPMU_PROC_FFMPEG) && !defined(_WIN32)

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace vpmu_proc {

// the versions of FFmpeg VPMU was built for, oldest first: a line VPMU_FF(7) each (cmake/proc.cmake writes the file)
#define VPMU_FF(v) extern const ff_build ff_build_##v;
#include "vpmu_ffmpeg_builds.h"
#undef VPMU_FF

namespace {

#define VPMU_FF(v) &ff_build_##v,
const ff_build *const k_builds[] = {
#include "vpmu_ffmpeg_builds.h"
};
#undef VPMU_FF

// the version of FFmpeg that decodes, looked for once; none: why not, for each
struct ff_choice {
	const ff_build *build = nullptr;
	std::string error;

	ff_choice()
	{
		std::string names, whys;
		const size_t n = sizeof k_builds / sizeof *k_builds;
		for (size_t i = 0; i < n; i++) {
			const std::string why = k_builds[i]->missing();
			if (why.empty()) {
				build = k_builds[i];
				return;
			}
			const std::string v = std::to_string(k_builds[i]->version);
			names += (!i ? "" : i + 1 < n ? ", " : " or ") + v;
			whys += "FFmpeg " + v + ": " + why + "; ";
		}
		error = "this system has no FFmpeg " + names + " to decode videos with (" + whys
			+ "its libavformat, libavcodec, libavutil and libswscale packages add it)";
	}
};

// the decoders' threads still running: a video that is put away does not wait for its thread (it may be opening
// the file), which ends on its own; the display waits for them all when it stops (av_video::wait_all)
std::mutex g_live_mu;
std::condition_variable g_live_cv;
int g_live = 0;

class ff_decoder : private ff_job {
public:
	ff_decoder(const av_blob &file, bool loop, int yuv_w, int yuv_h, bool see_through) : ff_job(file, loop, yuv_w, yuv_h, see_through) {}
	static void start(const std::shared_ptr<ff_decoder> &self)
	{
		{
			std::lock_guard<std::mutex> lk(g_live_mu);
			g_live++;
		}
		std::thread([self] {
			self->run();
			std::lock_guard<std::mutex> lk(g_live_mu);
			g_live--;
			g_live_cv.notify_all();
		}).detach();
	}
	void quit()
	{
		{
			std::lock_guard<std::mutex> lk(m_mu);
			m_quit = true;
		}
		m_cv.notify_all();
	}
	double fps() const { return m_fps.load(); }
	double duration() const { return m_duration.load(); }
	std::string note() const
	{
		std::lock_guard<std::mutex> lk(m_mu);
		return m_note;
	}
	void size(int &w, int &h) const
	{
		w = m_pw.load();
		h = m_ph.load();
	}
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error, int wait_ms)
	{
		std::unique_lock<std::mutex> lk(m_mu);
		if (wait_ms > 0) m_cv.wait_for(lk, std::chrono::milliseconds(wait_ms), [this] { return !m_q.empty() || m_done || m_quit; });
		if (!m_q.empty()) {
			frame = m_q.front().frame;
			pass_start = m_q.front().pass_start;
			m_q.pop_front();
			m_cv.notify_all();
			return 1;
		}
		if (m_done) {
			error = m_error;
			return -1;
		}
		return 0;
	}

private:
	struct item {
		std::shared_ptr<const av_bitmap> frame;
		bool pass_start;
	};

	void run()
	{
		static const ff_choice ffmpeg;
		const std::string error = ffmpeg.build ? ffmpeg.build->decode(*this) : ffmpeg.error;
		std::lock_guard<std::mutex> lk(m_mu);
		m_error = error;
		m_done = true;
		m_cv.notify_all();
	}

	// ff_job: what the half with FFmpeg decodes
	bool room() override
	{
		std::unique_lock<std::mutex> lk(m_mu);
		m_cv.wait(lk, [this] { return m_quit || m_q.size() < 4; });
		return !m_quit;
	}
	void take(const std::shared_ptr<const av_bitmap> &frame, bool pass_start) override
	{
		std::lock_guard<std::mutex> lk(m_mu);
		m_q.push_back(item { frame, pass_start });
		m_cv.notify_all();
	}
	void set_rate(double fps) override { m_fps = fps; }
	void set_duration(double seconds) override { m_duration = seconds; }
	void set_size(int w, int h) override
	{
		m_pw = w;
		m_ph = h;
	}
	void set_note(const std::string &text) override
	{
		std::lock_guard<std::mutex> lk(m_mu);
		m_note = text;
	}

	mutable std::mutex m_mu;
	std::condition_variable m_cv;
	std::deque<item> m_q;
	bool m_quit = false, m_done = false;
	std::string m_error, m_note;
	std::atomic<double> m_fps { 0.0 }, m_duration { 0.0 };
	std::atomic<int> m_pw { 0 }, m_ph { 0 };
};

class ff_video : public av_video {
public:
	explicit ff_video(std::shared_ptr<ff_decoder> d) : m_d(std::move(d)) {}
	~ff_video() override { m_d->quit(); }
	double fps() const override { return m_d->fps(); }
	double duration() const override { return m_d->duration(); }
	void size(int &w, int &h) const override { m_d->size(w, h); }
	std::string note() const override { return m_d->note(); }
	int next(std::shared_ptr<const av_bitmap> &frame, bool &pass_start, std::string &error, int wait_ms) override
	{
		return m_d->next(frame, pass_start, error, wait_ms);
	}

private:
	std::shared_ptr<ff_decoder> m_d;
};

} // namespace

std::unique_ptr<av_video> av_video::open(const av_blob &file, const std::string &, bool loop, int yuv_w, int yuv_h, bool see_through)
{
	if (!file || yuv_w < 0 || yuv_h < 0 || (yuv_w & 1) || (yuv_h & 1) || !yuv_w != !yuv_h) return nullptr;
	auto d = std::make_shared<ff_decoder>(file, loop, yuv_w, yuv_h, see_through);
	ff_decoder::start(d);
	return std::unique_ptr<av_video>(new ff_video(d));
}

std::string av_video::gpu() { return std::string(); }

bool av_video::wait_all(int ms)
{
	std::unique_lock<std::mutex> lk(g_live_mu);
	return g_live_cv.wait_for(lk, std::chrono::milliseconds(ms), [] { return g_live == 0; });
}

} // namespace vpmu_proc

#endif
