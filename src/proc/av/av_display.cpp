// license:BSD-3-Clause

#include "av_display.h"
#include "av_audio.h"
#include "av_draw.h"
#include "av_files.h"
#include "av_scene.h"
#include "av_video.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace vpmu_proc {

namespace {

double now_s()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

struct av_display::impl {
	log_fn log;
	send_fn send;
	frame_fn frame;
	av_files files;
	std::unique_ptr<av_scene> scene;
	std::unique_ptr<av_draw> draw;
	std::mutex audio_mu;              // the sound, which PinMAME's sound thread mixes
	std::unique_ptr<av_audio> audio;
	std::string sound_log;
	bool v171 = false;   // the maker's display program is 1.7.1 or later
	std::thread thread;
	std::atomic<bool> quit { false };
	mutable std::mutex mu;   // the inbox, the counts
	std::vector<std::string> inbox;
	uint64_t connections = 0, messages = 0, bad = 0, frames = 0, ticks = 0, callbacks = 0, slow = 0;
	bool told_gpu = false;
	int told_slow = 0;   // slow frames noted, with what they did (the first few)
	double started = 0;
	double draw_total = 0, draw_max = 0;
	std::string last_scene, last_draw, last_audio;

	void note(const std::string &s) { if (log) log(s); }

	// the sound goes before the scene it plays from
	void drop_audio()
	{
		std::unique_ptr<av_audio> old;
		{
			std::lock_guard<std::mutex> lk(audio_mu);
			old.swap(audio);
		}
	}

	bool load(std::string &error)
	{
		drop_audio();
		draw.reset();
		scene.reset(new av_scene(files, [this](const std::string &s) { note(s); }));
		scene->audio = [this](const std::string &id, const json &cmd) {
			if (audio) audio->command(id, cmd);
		};
		scene->send_event = [this](const json &j) {
			{
				std::lock_guard<std::mutex> lk(mu);
				++callbacks;
			}
			if (send) send(j.dump());
		};
		draw.reset(new av_draw(*scene, files, v171));
		scene->on_show = [this](av_obj *o) { draw->shown(o); };
		scene->on_hide = [this](av_obj *o) { draw->hidden(o); };
		scene->on_video = [this](av_obj *o) { draw->video(o); };
		scene->uncover = [this](av_scene::kids_t &kids, double w, double h) { draw->uncover(kids, w, h); };
		scene->size = [this](av_obj *o, double &w, double &h) { draw->size(o, w, h); };
		const double t = now_s();
		if (!scene->load_root(error)) return false;
		char b[64];
		snprintf(b, sizeof b, "display: definitions read in %.2f s", now_s() - t);
		note(b);
		std::unique_ptr<av_audio> a(new av_audio(files, *scene, [this](const std::string &s) { note(s); }, sound_log, v171));
		std::lock_guard<std::mutex> lk(audio_mu);
		audio = std::move(a);
		return true;
	}

	void run()
	{
		std::string error;
		if (!load(error)) {
			note("display: " + error + "; the screen stays black");
			return;
		}
		const int W = scene->width(), H = scene->height();
		std::vector<uint32_t> canvas(size_t(W) * size_t(H));
		// a frame, as the display program makes one: what the game sent, the ticks, the drawing. A drawing between two
		// frames only takes videos on (faster ones than its frames stay smooth)
		const double dt = av_scene::tick_ms / 1000.0;
		double next = now_s();   // when a tick is due: the last one's time and dt, so that a late one is made up for
		bool connected_once = false;
		while (!quit) {
			const double l0 = now_s();
			const bool due = l0 >= next;
			std::vector<std::string> lines;
			if (due) {
				std::lock_guard<std::mutex> lk(mu);
				lines.swap(inbox);
			}
			for (const std::string &line : lines) {
				if (line.empty()) {
					// the game connected: a second time (it started over) the scene does too
					if (connected_once) {
						note("display: the game connected again: the scene starts over");
						if (!load(error)) { note("display: " + error); return; }
					}
					connected_once = true;
					continue;
				}
				try {
					const json msg = json::parse(line);
					if (msg.is_object() && msg.contains("vpmu")) {   // from the game's host, not the game
						const json &v = msg["vpmu"];
						if (v.is_object() && v.contains("masterVolume") && v["masterVolume"].is_number()) {
							const double vol = v["masterVolume"].get<double>();
							if (audio) audio->set_master(vol);
							char b[80];
							snprintf(b, sizeof b, "display: the game's master volume: %.0f%%", vol * 100.0);
							note(b);
						}
						continue;
					}
					scene->handle(msg);
				} catch (const std::exception &e) {
					std::lock_guard<std::mutex> lk(mu);
					if (bad++ == 0) note(std::string("display: a message is not JSON: ") + e.what());
				}
			}
			const double t = now_s();
			int n = 0;
			while (due && t >= next && n < 4) {
				scene->tick();
				next += dt;
				n++;
			}
			if (n == 4) next = std::max(next, t);   // far behind: not made up for
			const double a0 = now_s();
			if (audio) audio->update();
			const double d0 = now_s();
			const bool watch = told_slow < 12;
			const std::string before = watch ? draw->describe() : std::string();
			const bool fresh = draw->draw(canvas.data(), W, H);
			const double d1 = now_s();
			if (frame && fresh) frame(canvas.data(), W, H);   // the same picture again is not handed over: hosts skip it
			if (!told_gpu) {
				const std::string g = av_video::gpu();
				if (!g.empty()) {
					told_gpu = true;
					note("display: the videos' graphics card: " + g);
				}
			}
			const double took = now_s() - d0;
			if (watch && (took > 0.15 || d0 - l0 > 0.15)) {
				told_slow++;
				char b[200];
				snprintf(b, sizeof b, "display: a slow frame at %.1f s: messages + ticks %.0f ms, sound %.0f ms, drawing %.0f ms, to PinMAME %.0f ms; drawn before: ",
					t - started, 1000 * (a0 - l0), 1000 * (d0 - a0), 1000 * (d1 - d0), 1000 * (now_s() - d1));
				note(b + before + "; after: " + draw->describe());
			}
			{
				std::lock_guard<std::mutex> lk(mu);
				ticks += uint64_t(n);
				frames++;
				draw_total += took;
				draw_max = std::max(draw_max, took);
				if (took > 0.05) slow++;
				if ((frames & 63) == 1) {
					char b[96];
					snprintf(b, sizeof b, "%zu objects, %zu shown", scene->objects(), scene->visible());
					last_scene = b;
					last_draw = draw->describe();
					if (audio) last_audio = audio->describe();
				}
			}
			const double e = now_s(), until = std::min(next, l0 + dt / 2);
			if (e < until) std::this_thread::sleep_for(std::chrono::duration<double>(until - e));
		}
	}
};

av_display::av_display(log_fn log) : m(new impl)
{
	m->log = std::move(log);
}

av_display::~av_display()
{
	stop();
}

bool av_display::start(const std::string &zip, const std::string &inside, const std::string &folder, const std::string &sound_log, send_fn send, frame_fn frame, std::string &error)
{
	stop();
	if (!zip.empty() ? !m->files.open_zip(zip, inside, error) : !m->files.open_folder(folder, error)) return false;
	m->sound_log = sound_log;
	if (!sound_log.empty()) std::remove(sound_log.c_str());   // one a run; a game that connects again adds to it
	m->send = std::move(send);
	m->frame = std::move(frame);
	m->quit = false;
	m->note("display: VPMU draws the game's screen from " + m->files.describe());
	m->started = now_s();
	m->thread = std::thread([this] { m->run(); });
	return true;
}

void av_display::maker_version(const std::string &version)
{
	// 1.7.1 (Galactic Tank Force's) aligns a text's lines with SDL_ttf as the text is justified, 1.1.3 (Hot Wheels')
	// starts each at the left; an empty container hides nothing in 1.7.1. Versions between them are not known
	int major = 0, minor = 0, patch = 0;
	sscanf(version.c_str(), "%d.%d.%d", &major, &minor, &patch);
	m->v171 = major > 1 || (major == 1 && (minor > 7 || (minor == 7 && patch >= 1)));
}

void av_display::stop()
{
	m->quit = true;
	if (m->thread.joinable()) {
		m->thread.join();
		if (m->audio) {
			std::lock_guard<std::mutex> lk(m->mu);
			m->last_audio = m->audio->describe();
		}
		m->drop_audio();
		m->draw.reset();   // its videos: their decoders end on their own
		m->scene.reset();
		if (!av_video::wait_all(5000)) m->note("display: a video decoder still runs after 5 s");
		m->note(describe());
	}
}

bool av_display::sound(int16_t *left, int16_t *right, int frames)
{
	std::lock_guard<std::mutex> lk(m->audio_mu);
	return m->audio && m->audio->mix(left, right, frames);
}

void av_display::message(const std::string &line)
{
	std::lock_guard<std::mutex> lk(m->mu);
	if (line.empty()) m->connections++;
	else m->messages++;
	m->inbox.push_back(line);
}

std::string av_display::describe() const
{
	std::lock_guard<std::mutex> lk(m->mu);
	char b[240];
	snprintf(b, sizeof b, "display drawn by VPMU: %llu frames (%.1f ms a frame, at most %.0f ms, %llu over 50 ms), %llu ticks; %llu messages (%llu not JSON), %llu frame callbacks sent",
		(unsigned long long)m->frames, m->frames ? 1000.0 * m->draw_total / double(m->frames) : 0.0, 1000.0 * m->draw_max,
		(unsigned long long)m->slow, (unsigned long long)m->ticks, (unsigned long long)m->messages, (unsigned long long)m->bad, (unsigned long long)m->callbacks);
	return std::string(b) + "; " + m->last_scene + "; " + m->last_draw + (m->last_audio.empty() ? "" : "; " + m->last_audio);
}

} // namespace vpmu_proc
