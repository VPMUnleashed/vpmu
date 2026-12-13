// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the pictures of an lcdnode screen (Batman 66's Villain Vision), read
// from disk on a thread of their own. The board holds 3,325 stills (766 MB as PPM) and runs them at up
// to 30 a second; a hard disk takes 5 ms for one, at times over 300, which the emulation must not wait
// for. So: the still shown and the next AHEAD of its run are read in the background, and KEEP stay in
// memory (15 MB at 320x240). What a still is and how it is read is the caller's (the loader).

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

class spike2_tv_stills
{
public:
	static const uint32_t AHEAD = 16; // over half a second of the fastest run Batman's program has
	static const size_t KEEP = 64;

	struct picture
	{
		std::vector<uint8_t> rgb; // empty: there is none
		std::string problem;      // why, for the log
	};
	typedef std::function<picture(uint32_t still)> loader;

	explicit spike2_tv_stills(loader load) : m_load(std::move(load)), m_thread([this] { work(); }) {}
	~spike2_tv_stills()
	{
		{
			const std::lock_guard<std::mutex> lock(m_lock);
			m_quit = true;
		}
		m_wake.notify_all();
		m_thread.join();
	}
	spike2_tv_stills(const spike2_tv_stills &) = delete;
	spike2_tv_stills &operator=(const spike2_tv_stills &) = delete;

	// the still shown now, of a run that ends at `last`: its picture, or null while it is being read.
	// Never waits for the disk
	std::shared_ptr<const picture> get(uint32_t still, uint32_t last)
	{
		std::shared_ptr<const picture> now;
		bool wanted = false;
		{
			const std::lock_guard<std::mutex> lock(m_lock);
			m_want.clear(); // what an earlier run still wanted no longer matters
			const uint32_t ahead = last > still ? (last - still < AHEAD ? last - still : AHEAD) : 0;
			for (uint32_t i = 0; i <= ahead; i++) {
				const auto it = m_have.find(still + i);
				if (it == m_have.end()) {
					if (!m_loading || m_loading_still != still + i) m_want.push_back(still + i);
					continue;
				}
				it->second.used = ++m_clock;
				if (!i) now = it->second.data;
			}
			wanted = !m_want.empty();
		}
		if (wanted) m_wake.notify_one();
		return now;
	}

	size_t held()
	{
		const std::lock_guard<std::mutex> lock(m_lock);
		return m_have.size();
	}

private:
	struct entry
	{
		std::shared_ptr<const picture> data;
		uint64_t used = 0; // m_clock when it was last wanted
	};

	void work()
	{
		std::unique_lock<std::mutex> lock(m_lock);
		for (;;) {
			m_wake.wait(lock, [this] { return m_quit || !m_want.empty(); });
			if (m_quit) return;
			const uint32_t still = m_want.front();
			m_want.pop_front();
			m_loading = true;
			m_loading_still = still;
			lock.unlock();
			auto data = std::make_shared<const picture>(m_load(still));
			lock.lock();
			m_loading = false;
			entry &e = m_have[still];
			e.data = std::move(data);
			e.used = ++m_clock;
			while (m_have.size() > KEEP) {
				auto oldest = m_have.begin();
				for (auto it = m_have.begin(); it != m_have.end(); ++it)
					if (it->second.used < oldest->second.used) oldest = it;
				m_have.erase(oldest);
			}
		}
	}

	const loader m_load;
	std::mutex m_lock;
	std::condition_variable m_wake;
	std::deque<uint32_t> m_want;          // to read, the most urgent first
	std::map<uint32_t, entry> m_have;     // still number -> its picture
	uint64_t m_clock = 0;
	uint32_t m_loading_still = 0;
	bool m_loading = false, m_quit = false;
	std::thread m_thread;                 // last: it uses all of the above
};
