// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem: the display's videos on the graphics card (Windows; part of av_video.cpp, which alone
// includes it). Windows' decoders (H.264, VP9) run on a Direct3D 11 device all videos share; the card's video
// processor turns each picture into RGB at the size it is shown at, and only that is read back: decoding, colours
// and scaling cost the processor next to nothing. Anything the card does not do (no decoder for the file, a driver
// that stops) leaves the video to the decoder that runs on the processor. Its functions are looked up at run time,
// as Media Foundation's are. VPMU_PROC_AV_GPU=0 (environment): never used.

#ifndef VPMU_PROC_AV_VIDEO_GPU_H
#define VPMU_PROC_AV_VIDEO_GPU_H

#include <d3d11.h>
#include <d3d10.h>
#include <dxgi.h>

#include <map>

namespace vpmu_proc {

namespace {

std::string gpu_hr(const char *what, HRESULT hr)
{
	char b[160];
	snprintf(b, sizeof b, "%s (0x%08lX)", what, (unsigned long)hr);
	return b;
}

class gpu_device {
public:
	ID3D11Device *d = nullptr;
	ID3D11DeviceContext *x = nullptr;
	ID3D11VideoDevice *vd = nullptr;
	ID3D11VideoContext *vx = nullptr;
	IMFDXGIDeviceManager *manager = nullptr;

	gpu_device() = default;
	gpu_device(const gpu_device &) = delete;
	gpu_device &operator=(const gpu_device &) = delete;
	~gpu_device()
	{
		release(manager);
		release(vx);
		release(vd);
		release(x);
		release(d);
	}

	// the videos' device, made when the first asks (Media Foundation started); null: none, name() says why
	static std::shared_ptr<gpu_device> get()
	{
		std::lock_guard<std::mutex> lk(mu());
		state &s = st();
		if (s.dev || s.off) return s.dev;
		const char *e = getenv("VPMU_PROC_AV_GPU");
		std::string why;
		if (e && std::string(e) == "0") why = "VPMU_PROC_AV_GPU=0";
		else {
			auto n = std::make_shared<gpu_device>();
			std::string named;
			why = n->open(named);
			if (why.empty()) {
				s.dev = n;
				set_name(named);
				return n;
			}
		}
		s.off = true;
		set_name("none (" + why + ")");
		return nullptr;
	}
	// it stopped (its driver was reset): the next video makes a new one, twice at most
	static void lost(const std::shared_ptr<gpu_device> &was, const std::string &why)
	{
		std::lock_guard<std::mutex> lk(mu());
		state &s = st();
		if (s.dev != was) return;
		s.dev.reset();
		if (++s.losses > 2) {
			s.off = true;
			set_name("none (it stopped: " + why + ")");
		}
	}
	// no video is open and none will be for now
	static void put_away()
	{
		std::lock_guard<std::mutex> lk(mu());
		st().dev.reset();
		st().off = false;
		st().losses = 0;
	}
	// its name; never waits for a device that is being made (0.2 s: the display asks each frame)
	static std::string name()
	{
		state &s = st();
		std::lock_guard<std::mutex> lk(s.name_mu);
		return s.name;
	}

private:
	struct state {
		std::shared_ptr<gpu_device> dev;
		bool off = false;
		int losses = 0;
		std::mutex name_mu;
		std::string name;   // under name_mu, the rest under mu()
	};
	static void set_name(const std::string &n)
	{
		state &s = st();
		std::lock_guard<std::mutex> lk(s.name_mu);
		s.name = n;
	}
	static std::mutex &mu()
	{
		static std::mutex m;
		return m;
	}
	static state &st()
	{
		static state *s = new state;   // left when the program ends: a device is not put away while its library unloads
		return *s;
	}

	std::string open(std::string &named)
	{
		const HMODULE lib = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!lib || !plat) return "no Direct3D 11";
		const auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void *>(GetProcAddress(lib, "D3D11CreateDevice")));
		const auto create_manager = reinterpret_cast<HRESULT (WINAPI *)(UINT *, IMFDXGIDeviceManager **)>(
			reinterpret_cast<void *>(GetProcAddress(plat, "MFCreateDXGIDeviceManager")));
		if (!create || !create_manager) return "no Direct3D 11 for videos";
		HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
			nullptr, 0, D3D11_SDK_VERSION, &d, nullptr, &x);
		if (FAILED(hr)) return gpu_hr("no Direct3D 11 device that decodes videos", hr);
		ID3D10Multithread *mt = nullptr;
		if (FAILED(d->QueryInterface(IID_PPV_ARGS(&mt)))) return "its device is for one thread only";
		mt->SetMultithreadProtected(TRUE);   // each video's thread, and Media Foundation's own, use it
		mt->Release();
		if (FAILED(d->QueryInterface(IID_PPV_ARGS(&vd))) || FAILED(x->QueryInterface(IID_PPV_ARGS(&vx)))) return "its driver decodes no videos";
		UINT token = 0;
		hr = create_manager(&token, &manager);
		if (SUCCEEDED(hr)) hr = manager->ResetDevice(d, token);
		if (FAILED(hr)) return gpu_hr("Media Foundation does not take its device", hr);
		named = "a graphics card";
		IDXGIDevice *xd = nullptr;
		IDXGIAdapter *ad = nullptr;
		DXGI_ADAPTER_DESC desc {};
		// its work goes first: well under a millisecond a picture, which behind each of the table's own frames would come
		// too late on a card the table keeps fully busy
		if (SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&xd)))) xd->SetGPUThreadPriority(7);
		if (xd && SUCCEEDED(xd->GetAdapter(&ad)) && SUCCEEDED(ad->GetDesc(&desc))) {
			char n[256] = {};
			WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, n, sizeof n - 1, nullptr, nullptr);
			if (n[0]) named = n;
		}
		release(ad);
		release(xd);
		return std::string();
	}
};

// a codec the card turned down for the first few videos is not asked for again
class gpu_codecs {
public:
	static bool worth_it(uint32_t fourcc)
	{
		std::lock_guard<std::mutex> lk(mu());
		return failed()[fourcc] < 3;
	}
	static void result(uint32_t fourcc, bool ok)
	{
		std::lock_guard<std::mutex> lk(mu());
		int &n = failed()[fourcc];
		if (ok) n = -1000000;   // it does: a file it turns down later is that file's own
		else n++;
	}

private:
	static std::mutex &mu()
	{
		static std::mutex m;
		return m;
	}
	static std::map<uint32_t, int> &failed()
	{
		static std::map<uint32_t, int> m;
		return m;
	}
};

// one video's pictures from the card's memory: RGB at a size asked for. A few are on their way at once: a card busy
// with the table takes a frame or two of the table's to answer, and a video must not wait that long for each picture
class gpu_reader {
public:
	explicit gpu_reader(std::shared_ptr<gpu_device> dev) : m_dev(std::move(dev))
	{
		m_timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS);   // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803)
	}
	~gpu_reader()
	{
		drop();
		for (slot &b : m_slots) release(b.back);
		if (m_timer) CloseHandle(m_timer);
	}
	gpu_reader(const gpu_reader &) = delete;
	gpu_reader &operator=(const gpu_reader &) = delete;

	const std::shared_ptr<gpu_device> &device() const { return m_dev; }

	static constexpr int k_most = 3;   // on their way at once
	int sent() const { return m_sent; }

	// the sample's picture (its part) sent to be made w x h, 0xFFRRGGBB (sent() < k_most); full: its colours'
	// range; hd: by BT.709's matrix, else by BT.601's. Empty: sent
	std::string send(IMFSample *s, const RECT &part, int w, int h, bool full, bool hd)
	{
		IMFMediaBuffer *mb = nullptr;
		IMFDXGIBuffer *xb = nullptr;
		ID3D11Texture2D *tex = nullptr;
		UINT slice = 0;
		HRESULT hr = s->GetBufferByIndex(0, &mb);
		if (SUCCEEDED(hr)) hr = mb->QueryInterface(IID_PPV_ARGS(&xb));
		if (SUCCEEDED(hr)) hr = xb->GetResource(IID_PPV_ARGS(&tex));
		if (SUCCEEDED(hr)) hr = xb->GetSubresourceIndex(&slice);
		std::string error;
		if (FAILED(hr)) error = "the card does not decode this file";
		else error = convert(tex, slice, part, w, h, full, hd);
		release(tex);
		release(xb);
		release(mb);
		return error;
	}

	// the first one sent, into px (its w x h): got false: not back yet (wait: it is waited for). Empty: no trouble
	std::string take(uint32_t *px, bool wait, bool &got)
	{
		got = false;
		slot &b = m_slots[m_first];
		gpu_device &g = *m_dev;
		// asked again each half millisecond, not waited for in Map: that spins, and holds the device all videos share
		D3D11_MAPPED_SUBRESOURCE map {};
		HRESULT hr;
		for (const ULONGLONG t0 = GetTickCount64();;) {
			hr = g.x->Map(b.back, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
			if (hr != DXGI_ERROR_WAS_STILL_DRAWING) break;
			if (!wait) return std::string();
			if (GetTickCount64() - t0 > 2000) break;
			pause();
		}
		if (FAILED(hr) || !map.pData) return gpu_hr("the picture does not come back from the card", hr);
		for (int y = 0; y < b.h; y++) {
			const uint32_t *row = reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(map.pData) + size_t(y) * map.RowPitch);
			uint32_t *out = px + size_t(y) * size_t(b.w);
			for (int i = 0; i < b.w; i++) out[i] = row[i] | 0xFF000000u;
		}
		g.x->Unmap(b.back, 0);
		m_first = (m_first + 1) % k_most;
		m_sent--;
		got = true;
		return std::string();
	}

private:
	struct slot {
		ID3D11Texture2D *back = nullptr;   // the processor reads it
		int w = 0, h = 0;
	};

	// half a millisecond; without such a timer Sleep's, up to 16
	void pause()
	{
		LARGE_INTEGER due;
		due.QuadPart = -5000;
		if (m_timer && SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(m_timer, 20);
		else Sleep(1);
	}

	void drop()
	{
		release(m_out_view);
		release(m_out);
		release(m_vp);
		release(m_en);
	}

	std::string sized(const D3D11_TEXTURE2D_DESC &in, int w, int h)
	{
		if (m_vp && in.Width == m_iw && in.Height == m_ih && w == m_w && h == m_h) return std::string();
		drop();
		gpu_device &g = *m_dev;
		D3D11_VIDEO_PROCESSOR_CONTENT_DESC c {};
		c.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
		c.InputFrameRate = c.OutputFrameRate = DXGI_RATIONAL { 30, 1 };
		c.InputWidth = in.Width;
		c.InputHeight = in.Height;
		c.OutputWidth = UINT(w);
		c.OutputHeight = UINT(h);
		c.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
		HRESULT hr = g.vd->CreateVideoProcessorEnumerator(&c, &m_en);
		if (SUCCEEDED(hr)) hr = g.vd->CreateVideoProcessor(m_en, 0, &m_vp);
		if (FAILED(hr)) return gpu_hr("the card's video processor does not start", hr);
		D3D11_TEXTURE2D_DESC t {};
		t.Width = UINT(w);
		t.Height = UINT(h);
		t.MipLevels = t.ArraySize = 1;
		t.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		t.SampleDesc.Count = 1;
		t.Usage = D3D11_USAGE_DEFAULT;
		t.BindFlags = D3D11_BIND_RENDER_TARGET;
		hr = g.d->CreateTexture2D(&t, nullptr, &m_out);
		D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ov {};
		ov.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
		if (SUCCEEDED(hr)) hr = g.vd->CreateVideoProcessorOutputView(m_out, m_en, &ov, &m_out_view);
		if (FAILED(hr)) return gpu_hr("no picture of its size in the card's memory", hr);
		// the pictures as they are: no sharpening or upscaling a driver adds to films
		g.vx->VideoProcessorSetStreamAutoProcessingMode(m_vp, 0, FALSE);
		g.vx->VideoProcessorSetStreamFrameFormat(m_vp, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
		m_iw = in.Width;
		m_ih = in.Height;
		m_w = w;
		m_h = h;
		return std::string();
	}

	std::string convert(ID3D11Texture2D *tex, UINT slice, const RECT &part, int w, int h, bool full, bool hd)
	{
		gpu_device &g = *m_dev;
		slot &b = m_slots[(m_first + m_sent) % k_most];
		D3D11_TEXTURE2D_DESC in {};
		tex->GetDesc(&in);
		const std::string e = sized(in, w, h);
		if (!e.empty()) return e;
		HRESULT hr = S_OK;
		if (!b.back || b.w != w || b.h != h) {
			release(b.back);
			D3D11_TEXTURE2D_DESC t {};
			m_out->GetDesc(&t);
			t.Usage = D3D11_USAGE_STAGING;
			t.BindFlags = 0;
			t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			hr = g.d->CreateTexture2D(&t, nullptr, &b.back);
			if (FAILED(hr)) return gpu_hr("no memory for the picture's way back", hr);
			b.w = w;
			b.h = h;
		}
		D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC iv {};
		iv.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
		iv.Texture2D.ArraySlice = slice;
		ID3D11VideoProcessorInputView *view = nullptr;
		hr = g.vd->CreateVideoProcessorInputView(tex, m_en, &iv, &view);
		if (FAILED(hr)) return gpu_hr("the card's video processor does not take the picture", hr);
		D3D11_VIDEO_PROCESSOR_COLOR_SPACE cs {};
		cs.YCbCr_Matrix = hd ? 1 : 0;
		cs.Nominal_Range = full ? D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255 : D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
		D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgb {};
		rgb.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
		const RECT to { 0, 0, w, h };
		g.vx->VideoProcessorSetStreamColorSpace(m_vp, 0, &cs);
		g.vx->VideoProcessorSetOutputColorSpace(m_vp, &rgb);
		g.vx->VideoProcessorSetStreamSourceRect(m_vp, 0, TRUE, &part);
		g.vx->VideoProcessorSetStreamDestRect(m_vp, 0, TRUE, &to);
		g.vx->VideoProcessorSetOutputTargetRect(m_vp, TRUE, &to);
		D3D11_VIDEO_PROCESSOR_STREAM st {};
		st.Enable = TRUE;
		st.pInputSurface = view;
		hr = g.vx->VideoProcessorBlt(m_vp, m_out_view, 0, 1, &st);
		view->Release();
		if (FAILED(hr)) return gpu_hr("the card's video processor stopped", hr);
		g.x->CopyResource(b.back, m_out);
		g.x->Flush();
		m_sent++;
		return std::string();
	}

	std::shared_ptr<gpu_device> m_dev;
	HANDLE m_timer = nullptr;
	ID3D11VideoProcessorEnumerator *m_en = nullptr;
	ID3D11VideoProcessor *m_vp = nullptr;
	ID3D11Texture2D *m_out = nullptr;
	slot m_slots[k_most];
	int m_first = 0, m_sent = 0;
	ID3D11VideoProcessorOutputView *m_out_view = nullptr;
	UINT m_iw = 0, m_ih = 0;
	int m_w = 0, m_h = 0;
};

} // namespace

} // namespace vpmu_proc

#endif
