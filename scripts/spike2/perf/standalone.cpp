// Windows x64 callback-only VPMU host. Separate config and NVRAM in cwd.
#include "libpinmame.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <windows.h>
using namespace std;
using C = chrono::steady_clock;
static C::time_point t0;
double now() { return chrono::duration<double>(C::now() - t0).count(); }
std::atomic<int> live{0}, frames{0}, samples{0};
thread_local double audio_at = -1;
thread_local unsigned long long audio_cycles = 0;
struct Entry {
    double time;
    bool changed;
    int audio;
    DWORD thread;
    double audio_at;
    unsigned long long span_cycles;
};
static Entry trace[16000];
static void frame(int i, void *buf, PinmameDisplayLayout *, void *) {
    if (i)
        return;
    double ts = now();
    unsigned long long cyc = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cyc);
    int n = frames.load();
    if (n < 16000)
        trace[n] = {ts, buf != nullptr, samples.load(), GetCurrentThreadId(), audio_at, cyc - audio_cycles};
    frames++;
    audio_at = -1;
}
static void logmsg(PINMAME_LOG_LEVEL level, const char *fmt, va_list va, void *) {
    char str[2048];
    vsnprintf(str, sizeof str, fmt, va);
    if (int(level) == 2 || strstr(str, "frames run") || strstr(str, "counters:") || strstr(str, "[spike2]"))
        fprintf(stderr, "%.4f %s\n", now(), str);
}
double cpu() {
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    auto f = [](FILETIME a) { return (a.dwHighDateTime * 4294967296. + a.dwLowDateTime) * 1e-7; };
    return f(k) + f(u);
}
static double ft(FILETIME t) { return (t.dwHighDateTime * 4294967296. + t.dwLowDateTime) * 1e-7; }
static double systemBusy() {
    FILETIME idle, k, u;
    GetSystemTimes(&idle, &k, &u);
    return ft(k) + ft(u) - ft(idle);
}
int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "trace ABS_DLL ABS_ROM_DIR SET SECONDS (use an isolated working directory)\n");
        return 9;
    }
    t0 = C::now();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    string dll = argv[1], rom = argv[2], name = argv[3];
    int secs = atoi(argv[4]);
    if (!filesystem::path(dll).is_absolute() || !filesystem::path(rom).is_absolute() ||
        secs < 1 || secs > 240 || filesystem::exists("seconds.csv") || filesystem::exists("frames.csv"))
        return 9;
    auto path = filesystem::current_path().string() + "\\";
    filesystem::create_directories("nvram");
    filesystem::create_directories("cfg");
    SetDllDirectoryA(filesystem::path(dll).parent_path().string().c_str());
    auto h = LoadLibraryA(dll.c_str());
    if (!h) {
        fprintf(stderr, "load error %ld\n", GetLastError());
        return 8;
    }
#define API(n)                                                                                               \
    auto n = (decltype(&::Pinmame##n))GetProcAddress(h, "Pinmame" #n);                                       \
    if (!n) {                                                                                                \
        fprintf(stderr, "missing " #n "\n");                                                                 \
        return 7;                                                                                            \
    }
    API(SetConfig);
    API(SetPath);
    API(IsGameRomsetAvailable);
    API(SetSolenoidMask);
    API(SetHandleKeyboard);
    API(SetHandleMechanics);
    API(Run);
    API(Stop);
    API(GetMaxLamps);
    API(GetChangedLamps);
    API(SetSwitch);
    API(GetChangedSolenoids);
    API(GetMaxSolenoids);
#undef API
    PinmameConfig cfg{PINMAME_AUDIO_FORMAT_FLOAT, 48000, {}};
    if (path.size() >= sizeof cfg.vpmPath)
        return 5;
    memcpy(const_cast<char *>(cfg.vpmPath), path.c_str(), path.size() + 1);
    cfg.cb_OnStateUpdated = [](int s, void *) { live = s; };
    cfg.cb_OnDisplayAvailable = [](int i, int count, PinmameDisplayLayout *l, void *) {
        fprintf(stderr, "LCD %d of %d, %dx%d depth %d\n", i, count, l->width, l->height, l->depth);
    };
    cfg.cb_OnDisplayUpdated = frame;
    cfg.cb_OnAudioAvailable = [](PinmameAudioInfo *a, void *) { return a->samplesPerFrame; };
    cfg.cb_OnAudioUpdated = [](void *, int n, void *) {
        samples += n;
        QueryThreadCycleTime(GetCurrentThread(), &audio_cycles);
        audio_at = now();
        return n;
    };
    cfg.cb_OnSolenoidUpdated = [](PinmameSolenoidState *s, void *) {
        if (s->state && (s->solNo == 33 || s->solNo == 1))
            fprintf(stderr, "%.3f solenoid %d=%d\n", now(), s->solNo, s->state);
    };
    cfg.cb_OnLogMessage = logmsg;
    SetConfig(&cfg);
    SetPath(PINMAME_FILE_TYPE_ROMS, rom.c_str());
    int av = IsGameRomsetAvailable(name.c_str());
    fprintf(stderr, "set=%s available=%d\n", name.c_str(), av);
    if (av != 1)
        return 6;
    SetHandleKeyboard(0);
    SetHandleMechanics(0);
    SetSolenoidMask(2, 2);
    vector<PinmameSolenoidState> coils(GetMaxSolenoids()+1);
    vector<PinmameLampState> lamps(GetMaxLamps() + 1);
    struct Edge {
        double ts;
        int sw, on;
    };
    // Interlock, coin 1, Start and action button in scripts/spike2/spike2.vbs.
    struct Cabinet { int door, coin, start, action; };
    Cabinet cab{1024,96,93,90};
    const auto title = name.substr(0,name.find('_'));
    if (title == "aiq" || title == "godzilla") cab = {125,76,73,70};
    if (title == "iron" || title == "swars") cab = {124,76,73,70};
    if (title == "bksor") cab = {1025,106,103,100};
    if (title == "bm66") cab = {124,85,82,79};
    if (title == "dpool") cab = {124,86,83,80};
    if (title == "gotg") cab = {124,90,84,80};
    if (title == "jb60") cab = {1024,101,98,95};
    if (title == "lz") cab = {124,91,88,85};
    if (title == "venom") cab = {1024,106,103,100};
    fprintf(stderr, "switches door=%d coin=%d start=%d action=%d\n", cab.door, cab.coin, cab.start, cab.action);
    vector<Edge> plan{{.5, cab.door, 1}};
    auto pulse = [&](double t, int n, double d = .15) {
        plan.push_back({t, n, 1});
        plan.push_back({t + d, n, 0});
    };
    for (int i = 0; i < 8; i++)
        pulse(30 + i * .6, cab.coin);
    pulse(37, cab.start, .3);
    for (int i=0;i<82;i++) pulse(37.45+i*.20, i%2 ? 10 : 9, .096);
    pulse(41, cab.action, .25);
    stable_sort(plan.begin(),plan.end(),[](const Edge &a,const Edge &b){return a.ts<b.ts;});
    t0 = C::now();
    double startcpu = cpu();
    int s = Run(name.c_str());
    fprintf(stderr, "Run status %d\n", s);
    if (s)
        return 2;
    unsigned step = 0;
    double due = 1;
    HANDLE worker = nullptr;
    int polls = 0, hits = 0;
    double polldur = 0, peak = 0;
    FILE *out = fopen("seconds.csv", "w");
    if (!out) {
        Stop();
        return 3;
    }
    fprintf(out, "sec,cpu_s,frames,samples,polls,hits,poll_ms,peak_ms,edges,worker_s,busy_s\n");
    while (now() < secs) {
        Sleep(2);
        double t = now();
        if (live) {
            while (step < plan.size() && t >= plan[step].ts) {
                auto v = plan[step++];
                SetSwitch(v.sw, v.on);
            }
            GetChangedSolenoids(coils.data());
            double b = now();
            hits += max(0, GetChangedLamps(lamps.data()));
            double ms = 1000 * (now() - b);
            polldur += ms;
            peak = max(peak, ms);
            polls++;
        }
        if (t >= due) {
            if (!worker && frames > 2)
                worker = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, trace[0].thread);
            FILETIME ct{}, et{}, kt{}, ut{};
            if (worker)
                GetThreadTimes(worker, &ct, &et, &kt, &ut);
            double wc = (kt.dwLowDateTime + double(ut.dwLowDateTime) +
                         (kt.dwHighDateTime + ut.dwHighDateTime) * 4294967296.) *
                        1e-7;
            fprintf(out, "%.4f,%.4f,%d,%d,%d,%d,%.4f,%.4f,%u,%.4f,%.4f\n", t, cpu() - startcpu, frames.load(),
                    samples.load(), polls, hits, polldur, peak, step, wc, systemBusy());
            fflush(out);
            due++;
            peak = 0;
        }
    }
    fclose(out);
    if (worker)
        CloseHandle(worker);
    Stop();
    out = fopen("frames.csv", "w");
    if (!out)
        return 3;
    fprintf(out, "sec,changed,samples,tid,audio_at,span_cycles\n");
    for (int j = 0; j < frames && j < 16000; j++) {
        auto f = trace[j];
        fprintf(out, "%.7f,%d,%d,%lu,%.7f,%llu\n", f.time, int(f.changed), f.audio, f.thread, f.audio_at,
                f.span_cycles);
    }
    fclose(out);
    fprintf(stderr, "done frames=%d\n", frames.load());
    return frames == 0 || frames >= 16000 ? 4 : 0;
}
