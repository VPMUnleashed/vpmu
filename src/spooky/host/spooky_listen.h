// spooky_listen -- spooky_host.exe --listen: what a player says to the game, heard with Windows' own speech recogniser.
//
// A cabinet of Beetlejuice's has a microphone and a program beside the game which listens to it; the game opens a line to
// that program (127.0.0.1:12346), tells it when to listen, and takes the words it hears as text lines, which it matches
// against its own list of phrases itself. This is that program's part: a process of its own, which the library starts once
// the game opens the line and stops with the game, so nothing in the recogniser can take the game with it. The line runs
// through the library's link, not through the port.
//
// The recogniser is Windows' desktop one (SAPI), which works on this computer alone and comes with Windows in English (or
// with its English speech pack). It hears for the game's own phrases (the file the game keeps them in) and the few
// sentences the game knows beside them. Free speech is listened for next to them, because without it any sound at all is
// made into one of the phrases. Of free speech the game gets what is one of its phrases too, and out of a longer sentence
// the name it waits for alone; the rest is dropped here, unwritten: nothing else of what is said in the room leaves this
// process. The recogniser's learning is off.
//
// The microphone is Windows' default one, open from when the game asks to listen until a ball is in play, which the
// library tells (k_ball), or the game ends: the game itself never says stop. When it asks with a ball in play, for the
// start of a mode, that is for k_ball_ms at most. Without a microphone, without a recogniser, or when
// Windows' privacy setting keeps the microphone from programs, the game hears nothing and its action button does what the
// voice would; all three are looked at again each time the game asks.
//
// A line of its own to the library, for its log ("the microphone is open: ..."), starts with k_note; the library keeps
// it from the game.
//
//   SPOOKY_HOST_LISTEN       port#token: the library's link
//   SPOOKY_HOST_PHRASES      the game's file of phrases (JSON; every text in it is one)
//   SPOOKY_HOST_PHRASES_MORE "*BEETLEJUICE;WHAT IS YOUR NAME;...": the game's sentences that are not in its file; with a *
//                            the name that counts in the middle of free speech too
//   SPOOKY_HOST_LISTEN_WAV   a bench: "15*said.wav", a WAV file heard instead of the microphone, 15 s after the game asks
//   SPOOKY_HOST_TRACE=1      a bench: the log has the free speech of a WAV file too, never a microphone's
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <mmsystem.h>
#include <sapi.h>
#include <sperror.h>

#include <cstdlib>
#include <cwctype>
#include <set>
#include <string>
#include <vector>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winmm.lib")

namespace spooky_listen {

using log_fn = void (*)(const char* fmt, ...);
// spooky_pinmame.cpp has these too
constexpr char k_note[] = "VPMU:";                                 // the start of a line for the library's log
constexpr char k_ball[] = "VPMU:BALL", k_no_ball[] = "VPMU:NONE";   // from the library: a ball is in play, or none is
constexpr ULONGLONG k_ball_ms = 90000;

template <class T> void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

inline std::string narrow(const wchar_t* w) {
    const int n = w ? WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr) : 0;
    std::string s(n > 1 ? size_t(n) - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

inline std::wstring setting(const wchar_t* name) {
    wchar_t buf[4096];
    const DWORD n = GetEnvironmentVariableW(name, buf, 4096);
    return n && n < 4096 ? std::wstring(buf, n) : std::wstring();
}

// every text of a JSON file, in capitals: the game's phrases, the ones it knows them by and the ways to say them
inline std::set<std::wstring> phrases_of(const std::string& json) {
    std::set<std::wstring> out;
    for (size_t i = 0; i < json.size(); i++) {
        if (json[i] != '"') continue;
        std::string utf8;
        std::wstring text;
        auto flush = [&] {
            const int n = utf8.empty() ? 0 : MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
            const size_t at = text.size();
            text.resize(at + size_t(n));
            if (n) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), &text[at], n);
            utf8.clear();
        };
        for (i++; i < json.size() && json[i] != '"'; i++) {
            if (json[i] != '\\' || i + 1 >= json.size()) utf8 += json[i];
            else if (json[++i] == 'u' && i + 4 < json.size()) {
                flush();
                text += wchar_t(strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16));
                i += 4;
            }
            else utf8 += strchr("bfnrt", json[i]) ? ' ' : json[i];
        }
        flush();
        for (wchar_t& c : text) c = wchar_t(towupper(c));
        if (text.find_first_not_of(L' ') != std::wstring::npos) out.insert(text);
    }
    return out;
}

// the name of Windows' default microphone, as its sound settings have it
inline std::string microphone_name() {
    static const PROPERTYKEY friendly_name = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
    IMMDeviceEnumerator* devices = nullptr;
    IMMDevice* device = nullptr;
    IPropertyStore* properties = nullptr;
    PROPVARIANT name;
    PropVariantInit(&name);
    std::string out = "Windows' default one";
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices)))
     && SUCCEEDED(devices->GetDefaultAudioEndpoint(eCapture, eConsole, &device)) && SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))
     && SUCCEEDED(properties->GetValue(friendly_name, &name)) && name.vt == VT_LPWSTR)
        out = narrow(name.pwszVal);
    PropVariantClear(&name);
    drop(properties);
    drop(device);
    drop(devices);
    return out;
}

// ------------------------------------------------------------------------------------------ the recogniser
// what the game wants to hear
struct vocabulary {
    std::set<std::wstring> phrases;
    std::wstring name;   // also counted in the middle of free speech; empty: none
};

struct phrase_heard {
    std::wstring text;
    ULONGLONG began;   // GetTickCount64 when it was said, about
};

class ear {
public:
    explicit ear(log_fn log, bool trace) : m_log(log), m_trace(trace) {}
    ~ear() { close(); }

    bool open() const { return m_recognizer != nullptr; }
    HANDLE event() const { return m_event; }

    // the microphone opened and the recogniser on it; false with why
    bool start(const vocabulary& words, const std::wstring& wav, std::string& why) {
        close();
        m_words = words;
        m_show = m_trace && !wav.empty();
        if (build(words.phrases, wav, why)) return true;
        close();
        return false;
    }

    void close() {
        if (m_recognizer) m_recognizer->SetRecoState(SPRST_INACTIVE);
        drop(m_speech);
        drop(m_grammar);
        drop(m_context);
        m_event = nullptr;   // the context's
        drop(m_input);
        drop(m_recognizer);
    }

    // the phrases heard since the last call; false: it stopped hearing (the microphone is gone)
    bool heard(std::vector<phrase_heard>& phrases) {
        bool on = true;
        SPEVENT e;
        ULONG n = 0;
        while (m_context && m_context->GetEvents(1, &e, &n) == S_OK && n) {
            if (e.eEventId == SPEI_END_SR_STREAM) on = false;
            else if (e.eEventId == SPEI_RECOGNITION) take(reinterpret_cast<ISpRecoResult*>(e.lParam), phrases);
            if (e.elParamType == SPET_LPARAM_IS_OBJECT || e.elParamType == SPET_LPARAM_IS_TOKEN) reinterpret_cast<IUnknown*>(e.lParam)->Release();
            else if (e.elParamType == SPET_LPARAM_IS_POINTER || e.elParamType == SPET_LPARAM_IS_STRING) CoTaskMemFree(reinterpret_cast<void*>(e.lParam));
        }
        return on;
    }

private:
    static constexpr ULONGLONG k_phrases = 1, k_speech = 2;   // the two grammars
    // less sure than this is a guess. The name in free speech was picked out of all the words there are: 30 minutes of
    // games' sound had none at any sureness, a fast voice's true ones are at 0.28 and up
    static constexpr float k_sure = 0.5f, k_sure_name = 0.25f;

    static bool failed(HRESULT hr, const char* what, std::string& why) {
        if (SUCCEEDED(hr)) return false;
        char e[160];
        snprintf(e, sizeof e, "%s (%08lx)", what, (unsigned long)hr);
        why = e;
        return true;
    }

    // Windows' recogniser for English, the US one before others; its language in lang
    static HRESULT english(ISpObjectToken** token, LANGID& lang) {
        ISpObjectTokenCategory* category = nullptr;
        IEnumSpObjectTokens* tokens = nullptr;
        ISpDataKey* attributes = nullptr;
        LPWSTR languages = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&category));
        if (SUCCEEDED(hr)) hr = category->SetId(SPCAT_RECOGNIZERS, FALSE);
        if (SUCCEEDED(hr)) hr = category->EnumTokens(L"Language=9", L"Language=409", &tokens);
        if (SUCCEEDED(hr) && tokens->Next(1, token, nullptr) != S_OK) hr = SPERR_NOT_FOUND;
        lang = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
        if (SUCCEEDED(hr) && SUCCEEDED((*token)->OpenKey(L"Attributes", &attributes)) && SUCCEEDED(attributes->GetStringValue(L"Language", &languages)))
            if (const LANGID l = LANGID(wcstoul(languages, nullptr, 16)); PRIMARYLANGID(l) == LANG_ENGLISH && SUBLANGID(l)) lang = l;
        CoTaskMemFree(languages);
        drop(attributes);
        drop(tokens);
        drop(category);
        return hr;
    }

    bool build(const std::set<std::wstring>& phrases, const std::wstring& wav, std::string& why) {
        ISpObjectToken* token = nullptr;
        LANGID lang = 0;
        HRESULT hr = english(&token, lang);
        if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_recognizer));
        if (SUCCEEDED(hr)) hr = m_recognizer->SetRecognizer(token);
        drop(token);
        if (failed(hr, "Windows has no speech recogniser for English", why)) return false;
        ISpProperties* properties = nullptr;
        if (SUCCEEDED(m_recognizer->QueryInterface(IID_PPV_ARGS(&properties)))) {   // it learns nothing of who speaks
            properties->SetPropertyNum(SPPROP_ADAPTATION_ON, 0);
            properties->SetPropertyNum(SPPROP_PERSISTED_BACKGROUND_ADAPTATION, 0);
        }
        drop(properties);
        if (wav.empty()) {
            if (!waveInGetNumDevs()) { why = "no microphone"; return false; }
            ISpMMSysAudio* microphone = nullptr;
            hr = CoCreateInstance(CLSID_SpMMAudioIn, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&microphone));
            if (SUCCEEDED(hr)) hr = microphone->SetDeviceId(WAVE_MAPPER);
            m_input = microphone;
        } else {
            ISpStream* file = nullptr;
            hr = CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&file));
            if (SUCCEEDED(hr)) hr = file->BindToFile(wav.c_str(), SPFM_OPEN_READONLY, nullptr, nullptr, 0);
            m_input = file;
        }
        if (SUCCEEDED(hr)) hr = m_recognizer->SetInput(m_input, TRUE);
        if (failed(hr, "the microphone does not open", why)) return false;
        const ULONGLONG events = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_END_SR_STREAM);
        hr = m_recognizer->CreateRecoContext(&m_context);
        if (SUCCEEDED(hr)) hr = m_context->SetNotifyWin32Event();
        if (SUCCEEDED(hr)) hr = m_context->SetInterest(events, events);
        if (SUCCEEDED(hr)) hr = phrase_grammar(phrases, lang);
        if (failed(hr, "the recogniser does not take the game's phrases", why)) return false;
        m_event = m_context->GetNotifyEventHandle();
        hr = speech_grammar();
        if (FAILED(hr)) m_log("[listen] no free speech beside the phrases (%08lx): noise may pass for one", (unsigned long)hr);
        hr = m_grammar->SetRuleState(L"said", nullptr, SPRS_ACTIVE);
        return !failed(hr, "the microphone does not start", why);
    }

    // one to three of the phrases in a breath: a name said three times is one text, as the cabinet's program has it
    HRESULT phrase_grammar(const std::set<std::wstring>& phrases, LANGID lang) {
        HRESULT hr = m_context->CreateGrammar(k_phrases, &m_grammar);
        if (SUCCEEDED(hr)) hr = m_grammar->ResetGrammar(lang);
        SPSTATEHANDLE phrase = nullptr, said = nullptr, once = nullptr, twice = nullptr;
        if (SUCCEEDED(hr)) hr = m_grammar->GetRule(L"phrase", 2, SPRAF_Dynamic, TRUE, &phrase);
        int left_out = 0;
        if (SUCCEEDED(hr))
            for (const std::wstring& p : phrases)
                if (FAILED(m_grammar->AddWordTransition(phrase, nullptr, p.c_str(), L" ", SPWT_LEXICAL, 1, nullptr))) left_out++;
        if (left_out) m_log("[listen] %d of the phrases cannot be listened for", left_out);
        if (SUCCEEDED(hr)) hr = m_grammar->GetRule(L"said", 1, SPRAF_TopLevel | SPRAF_Active | SPRAF_Dynamic, TRUE, &said);
        if (SUCCEEDED(hr)) hr = m_grammar->CreateNewState(said, &once);
        if (SUCCEEDED(hr)) hr = m_grammar->CreateNewState(said, &twice);
        if (SUCCEEDED(hr)) hr = m_grammar->AddRuleTransition(said, once, phrase, 1, nullptr);
        if (SUCCEEDED(hr)) hr = m_grammar->AddWordTransition(once, nullptr, nullptr, nullptr, SPWT_LEXICAL, 1, nullptr);
        if (SUCCEEDED(hr)) hr = m_grammar->AddRuleTransition(once, twice, phrase, 1, nullptr);
        if (SUCCEEDED(hr)) hr = m_grammar->AddWordTransition(twice, nullptr, nullptr, nullptr, SPWT_LEXICAL, 1, nullptr);
        if (SUCCEEDED(hr)) hr = m_grammar->AddRuleTransition(twice, nullptr, phrase, 1, nullptr);
        if (SUCCEEDED(hr)) hr = m_grammar->Commit(0);
        return hr;
    }

    // free speech beside the phrases: a sound that is none of them has somewhere to go
    HRESULT speech_grammar() {
        HRESULT hr = m_context->CreateGrammar(k_speech, &m_speech);
        if (SUCCEEDED(hr)) hr = m_speech->LoadDictation(nullptr, SPLO_STATIC);
        if (SUCCEEDED(hr)) hr = m_speech->SetDictationState(SPRS_ACTIVE);
        return hr;
    }

    // what the game gets of a text heard as free speech: the name, as often as it is in there, or all of it when that is
    // one of its phrases; empty: nothing
    std::wstring of_speech(const std::wstring& text, float sure) const {
        std::wstring names;
        const std::wstring in = L" " + text + L" ", name = L" " + m_words.name + L" ";
        if (!m_words.name.empty() && sure >= k_sure_name)
            for (size_t at = 0; (at = in.find(name, at)) != std::wstring::npos; at += name.size() - 1) names += names.empty() ? m_words.name : L" " + m_words.name;
        return !names.empty() ? names : sure >= k_sure && m_words.phrases.count(text) ? text : std::wstring();
    }

    void take(ISpRecoResult* result, std::vector<phrase_heard>& phrases) {
        SPPHRASE* phrase = nullptr;
        LPWSTR words = nullptr;
        if (SUCCEEDED(result->GetPhrase(&phrase)) && SUCCEEDED(result->GetText(ULONG(SP_GETWHOLEPHRASE), ULONG(SP_GETWHOLEPHRASE), FALSE, &words, nullptr)) && words) {
            const float sure = phrase->Rule.SREngineConfidence;
            std::wstring text(words);
            for (wchar_t& c : text) c = c == L':' || c < L' ' ? L' ' : wchar_t(towupper(c));   // ':' is the line's own mark
            const bool speech = phrase->ullGrammarID != k_phrases;
            if (speech && m_show) m_log("[listen] free speech: \"%s\" (%.2f)", narrow(text.c_str()).c_str(), sure);
            if (speech) text = of_speech(text, sure);
            if (!text.empty()) m_log("[listen] heard \"%s\" (%.2f%s)", narrow(text.c_str()).c_str(), sure, speech ? ", in free speech" : "");
            SPRECORESULTTIMES times{};
            ULONGLONG ago = phrase->ulAudioSizeTime / 10000;
            if (SUCCEEDED(result->GetResultTimes(&times)) && times.dwTickCount && GetTickCount() - times.dwTickCount < 60000) ago = GetTickCount() - times.dwTickCount;
            if (!text.empty() && (speech || sure >= k_sure)) phrases.push_back({ text, GetTickCount64() - ago });
        }
        CoTaskMemFree(words);
        CoTaskMemFree(phrase);
    }

    log_fn m_log;
    bool m_trace, m_show = false;   // m_show: free speech into the log
    vocabulary m_words;
    ISpRecognizer* m_recognizer = nullptr;
    IUnknown* m_input = nullptr;
    ISpRecoContext* m_context = nullptr;
    ISpRecoGrammar* m_grammar = nullptr;
    ISpRecoGrammar* m_speech = nullptr;
    HANDLE m_event = nullptr;
};

// ------------------------------------------------------------------------------------------------ the line
class listener {
public:
    explicit listener(log_fn log, bool trace) : m_log(log), m_trace(trace), m_ear(log, trace), m_wav(setting(L"SPOOKY_HOST_LISTEN_WAV")) {
        if (const size_t star = m_wav.find(L'*'); star != std::wstring::npos) {
            m_wav_after = 1000ull * wcstoul(m_wav.c_str(), nullptr, 10);
            m_wav.erase(0, star + 1);
        }
    }

    int run() {
        const std::string at = narrow(setting(L"SPOOKY_HOST_LISTEN").c_str());
        const size_t hash = at.find('#');
        if (hash == std::string::npos || !connect_to(atoi(at.c_str()), at.substr(hash + 1) + "\n")) {
            m_log("[listen] no line to the game (%s, wsa %d)", at.empty() ? "none given" : "refused", WSAGetLastError());
            return 1;
        }
        const HANDLE data = WSACreateEvent();
        WSAEventSelect(m_line, data, FD_READ | FD_CLOSE);
        for (bool up = true; up;) {
            HANDLE on[2] = { data, m_ear.event() };
            const DWORD w = WaitForMultipleObjects(m_ear.open() ? 2 : 1, on, FALSE, m_again || m_until ? 1000 : INFINITE);
            if (w == WAIT_OBJECT_0) {
                WSAResetEvent(data);
                up = receive();
            } else if (w == WAIT_OBJECT_0 + 1) hear();
            else if (w == WAIT_FAILED) break;
            if (up && m_again && GetTickCount64() >= m_again) listen();
            if (up && m_until && GetTickCount64() >= m_until) stop(" (a ball is in play)");
        }
        m_ear.close();
        m_log("[listen] the line to the game is closed: so is the microphone");
        closesocket(m_line);
        WSACloseEvent(data);
        return 0;
    }

private:
    bool connect_to(int port, const std::string& hello) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(u_short(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        m_line = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (m_line == INVALID_SOCKET || connect(m_line, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        BOOL nd = TRUE;
        setsockopt(m_line, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nd), sizeof nd);
        return send(m_line, hello.data(), int(hello.size()), 0) == int(hello.size());
    }

    void say(const std::string& line) {
        const std::string out = line + "\r\n";
        send(m_line, out.data(), int(out.size()), 0);   // a line that is gone is seen by receive
    }

    // the game's words, which come with nothing between them; false: the line is closed
    bool receive() {
        for (;;) {
            char buf[1024];
            const int n = recv(m_line, buf, int(sizeof buf), 0);
            if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) break;
            if (n <= 0) return false;
            m_in.append(buf, size_t(n));
        }
        static const char* const words[] = { "SPEECH_COMMAND:ENABLE", "SPEECH_COMMAND:DISABLE", "SEND_RAW:ENABLE", "SEND_RAW:DISABLE", k_ball, k_no_ball };
        for (;;) {
            size_t first = std::string::npos;
            int which = -1;
            for (int i = 0; i < 6; i++)
                if (const size_t k = m_in.find(words[i]); k < first) { first = k; which = i; }
            if (which < 0) break;
            m_in.erase(0, first + strlen(words[which]));
            std::string answer = words[which];
            if (m_trace) m_log("[listen] told %s", words[which]);
            answer[answer.find(':')] = '_';
            const bool on = !(which & 1);
            if (which >= 4) {   // the library's own: no answer
                m_ball = on;
                if (on) stop(" (a ball is in play)");
                else m_until = 0;
                continue;
            }
            if (which >= 2) {
                if (on && !m_send) m_send_from = GetTickCount64();
                m_send = on;
            } else if (on) {
                if (m_wav.empty()) listen();
                else m_again = GetTickCount64() + m_wav_after;
                m_until = m_ball ? GetTickCount64() + k_ball_ms : 0;
            } else stop("");
            say("ACK:" + answer);
        }
        if (m_in.size() > 32) m_in.erase(0, m_in.size() - 32);   // the start of a word at most
        return true;
    }

    // the game wants to hear: the microphone on, with the phrases as the game has them now
    void listen() {
        m_again = 0;
        const std::wstring file = setting(L"SPOOKY_HOST_PHRASES");
        std::string json;
        if (FILE* f = file.empty() ? nullptr : _wfopen(file.c_str(), L"rb")) {
            char buf[4096];
            for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) json.append(buf, n);
            fclose(f);
        }
        if (m_ear.open() && json == m_json) return;
        vocabulary words{ phrases_of(json), L"" };
        const std::wstring more = setting(L"SPOOKY_HOST_PHRASES_MORE");
        for (size_t at = 0; at < more.size();) {
            size_t end = more.find(L';', at);
            if (end == std::wstring::npos) end = more.size();
            const bool name = more[at] == L'*';
            const std::wstring phrase = more.substr(at + name, end - at - name);
            if (name) words.name = phrase;
            if (!phrase.empty()) words.phrases.insert(phrase);
            at = end + 1;
        }
        std::string why;
        const bool was_open = m_ear.open();
        if (words.phrases.empty()) why = "the game has no phrases";
        else if (m_ear.start(words, m_wav, why)) {
            m_log("[listen] listening for %zu phrases", words.phrases.size());
            if (!was_open) note("the microphone is open: " + (m_wav.empty() ? microphone_name() : "the file " + narrow(m_wav.c_str())));
            m_json = json;
            m_why.clear();
            m_opened = GetTickCount64();
            return;
        }
        nothing(why);
    }

    // the game hears nothing: said once for each reason
    void nothing(const std::string& why) {
        if (why != m_why) note("the game hears nobody, its action button answers: " + why);
        m_why = why;
    }

    void stop(const char* why) {
        m_again = m_until = 0;
        closed(why);
    }

    void closed(const char* why) {
        if (m_ear.open()) note(std::string("the microphone is closed") + why);
        m_ear.close();
    }

    // a line for the library's log, and ours
    void note(const std::string& line) {
        m_log("[listen] %s", line.c_str());
        say(k_note + line);
    }

    void hear() {
        std::vector<phrase_heard> phrases;
        const bool on = m_ear.heard(phrases);
        for (const phrase_heard& p : phrases)   // while the game talks itself it does not want to hear: nor what began then
            if (m_send && (p.began + 300 >= m_send_from || !m_wav.empty())) say("RAWDATA:" + narrow(p.text.c_str()));
        if (on) return;
        if (!m_wav.empty()) closed(" (the file is at its end)");
        else if (GetTickCount64() - m_opened < 3000) {   // refused as soon as it was opened: Windows' privacy setting, a program that has it alone
            m_ear.close();
            nothing("Windows does not give the microphone");
        } else {   // unplugged, or the game was paused for long: once more
            closed(" (it stopped)");
            m_again = GetTickCount64() + 1000;
        }
    }

    log_fn m_log;
    bool m_trace;
    ear m_ear;
    std::wstring m_wav;
    ULONGLONG m_wav_after = 0;
    SOCKET m_line = INVALID_SOCKET;
    std::string m_in, m_json, m_why;
    bool m_send = true, m_ball = false;
    ULONGLONG m_send_from = 0;   // since when the game takes what is heard
    ULONGLONG m_opened = 0;
    ULONGLONG m_again = 0;       // when to try the microphone again, 0: not
    ULONGLONG m_until = 0;       // when to close it though the game did not say so, 0: not
};

inline int run(log_fn log, bool trace) {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int rc;
    {
        listener l(log, trace);
        rc = l.run();
    }
    if (SUCCEEDED(hr)) CoUninitialize();
    return rc;
}

}  // namespace spooky_listen
