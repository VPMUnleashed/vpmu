// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem, the display of an American Pinball game: the display's files (its assets folder), read
// where they lie. In a set that is one file they are entries of the set's zip, which VPMU's ROM builder stores
// uncompressed: the zip is mapped once, read-only, and a file is a pointer into it. In a folder of the user's own
// (a set VPMU did not make), a file is read whole when first asked for. Portable.

#ifndef VPMU_PROC_AV_FILES_H
#define VPMU_PROC_AV_FILES_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace vpmu_proc {

// a file's bytes; `hold` keeps them there while the blob is kept
struct av_blob {
	const uint8_t *data = nullptr;
	size_t size = 0;
	std::shared_ptr<const void> hold;
	explicit operator bool() const { return data != nullptr; }
};

class av_files {
public:
	av_files();
	~av_files();
	av_files(const av_files &) = delete;
	av_files &operator=(const av_files &) = delete;

	// the set's zip, with the assets folder inside it ("game/hw/hotWheels/assets/")
	bool open_zip(const std::string &zip, const std::string &prefix, std::string &error);
	// a folder holding the assets
	bool open_folder(const std::string &folder, std::string &error);
	// a file below the assets folder ("defs/attract.json"): its bytes, or an empty blob
	av_blob get(const std::string &rel);
	bool exists(const std::string &rel);
	// what it reads from, for the log
	std::string describe() const;

private:
	struct impl;
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
