// The "Record motion" page: records how you move in a game with a real headset (a Quest on
// SteamVR), and the Joy-Cons or PS4 controllers held along with it, so Parallax's arms can be
// built from real movements. You can't see this page while you play, so it reads the steps out.
#include "launcher.h"

#include <initguid.h>
#include <sapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <algorithm>
#include <cmath>

#include "vrsetup.h"

namespace {
constexpr UINT32 kBg = 0x0E1116, kPanel = 0x1B2230, kPanelHover = 0x252F42, kInk = 0xF2F4F8, kMuted = 0x8C96A8;
constexpr UINT32 kTeal = 0x2EC4B6, kCoral = 0xFF6B57, kYellow = 0xF4B942;

struct Step { const char* name; int seconds; const wchar_t* title; const wchar_t* spoken; };
constexpr Step kSteps[] = {
    {"rest", 8, L"Rest", L"Recording. Hold your hands how you rest them when you play."},
    {"walk", 14, L"Walk slowly", L"Walk forward slowly, with small swings."},
    {"run", 14, L"Run", L"Now run, as fast as you can."},
    {"glide", 14, L"Run, then glide", L"Get some speed, then stop swinging and glide. Do that a few times."},
    {"turn", 14, L"Turn", L"Run in circles, both ways. Then run backward."},
    {"jump", 16, L"Jump", L"Jump. Small jumps first, then as high as you can."},
    {"climb", 30, L"Climb", L"Climb a tree or a wall, all the way up."},
    {"branch", 22, L"Branches and walls", L"Jump between branches, or from wall to wall."},
    {"tag", 12, L"Tag", L"Reach out and tag, like someone is right in front of you."},
    {"tight", 16, L"Small spaces", L"Squeeze through a small space."},
    {"free", 180, L"Play", L"Great. Now play however you like for three minutes. Go anywhere: caves, mall, jungle, desert."},
};
constexpr int kStepCount = sizeof(kSteps) / sizeof(kSteps[0]);
constexpr int kTotal = [] {
    int s = 0;
    for (const Step& k : kSteps) s += k.seconds;
    return s;
}();
constexpr double kReady = 5;      // s between Start and the first step
constexpr double kLostFor = 20;   // s without the headset: you've finished, so save

D2D1_RECT_F rect(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }

std::string base64(const std::vector<uint8_t>& v) {
    static constexpr char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s;
    s.reserve(v.size() * 4 / 3 + 4);
    for (size_t i = 0; i < v.size(); i += 3) {
        const uint32_t n = v[i] << 16 | (i + 1 < v.size() ? v[i + 1] << 8 : 0) | (i + 2 < v.size() ? v[i + 2] : 0);
        s += k[n >> 18];
        s += k[n >> 12 & 63];
        s += i + 1 < v.size() ? k[n >> 6 & 63] : '=';
        s += i + 2 < v.size() ? k[n & 63] : '=';
    }
    return s;
}
}  // namespace

void Launcher::openQuest() {
    quest_ = QuestPage{};
    quest_.open = true;
    vr_.stop();  // our own virtual headset is out of the way while a real one plays
    questLog_.connect();
    refreshVrStatus();
    page_ = PageQuest;
    scroll_ = 0;
}

void Launcher::closeQuest() {
    if (quest_.recording) finishQuest(false);
    quest_.open = false;
    questLog_.disconnect();
    if (voice_) voice_->Release();
    voice_ = nullptr;
}

// Read out through the PC's sound output, which is the headset while it's connected.
void Launcher::say(const std::wstring& s) {
    if (!voice_ && FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, reinterpret_cast<void**>(&voice_)))) voice_ = nullptr;
    if (!voice_ || FAILED(voice_->Speak(s.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML, nullptr))) MessageBeep(MB_ICONASTERISK);
}

void Launcher::questCommand(int id) {
    if (id == IdQuestClose) {
        page_ = PageVr, scroll_ = 0;  // paint() closes it
    } else if (id == IdQuestVoice) {
        say(L"Hello. I'll tell you what to do while you're wearing the headset.");
    } else if (id == IdQuestSwitch) {
        if (vrsetup::steamVrRunning()) {
            MessageBoxW(hwnd_, L"Close SteamVR first, then click this again.", L"Parallax", MB_OK | MB_ICONINFORMATION);
            return;
        }
        std::wstring error;
        const bool toQuest = vrsetup::isInstalled();
        if (!(toQuest ? vrsetup::uninstall(error) : vrsetup::install(error))) MessageBoxW(hwnd_, error.c_str(), L"Parallax", MB_OK | MB_ICONWARNING);
        else showToast(toQuest ? L"SteamVR will use your real headset now." : L"SteamVR will use Parallax's virtual headset again.");
        refreshVrStatus();
    } else if (id == IdQuestStart) {
        if (quest_.recording) {
            finishQuest(true);
            return;
        }
        const QuestLog::Status q = questLog_.status();
        if (!q.headset || q.parallax) {
            showToast(L"Connect your headset first (steps 1 and 2).");
            return;
        }
        quest_.recording = true;
        quest_.headset = q.name;
        quest_.step = -1;
        quest_.lost = 0;
        quest_.marks.clear();
        quest_.begin = JoyCons::nowSeconds();
        joycons_.startRecording();
        questLog_.startRecording(quest_.begin);
        say(L"Get ready.");
    }
}

// Reads out the next step when it's time, and stops at the end.
void Launcher::updateQuest() {
    if (!quest_.recording) return;
    const double now = JoyCons::nowSeconds(), at = now - quest_.begin - kReady;
    if (questLog_.status().headset) quest_.lost = 0;
    else if (quest_.lost == 0) quest_.lost = now;
    if (at >= kTotal || (quest_.lost > 0 && now - quest_.lost > kLostFor)) {
        finishQuest(true);
        return;
    }
    int step = -1;
    for (int i = 0, from = 0; i < kStepCount; from += kSteps[i++].seconds)
        if (at >= from) step = i;
    if (step == quest_.step) return;
    quest_.step = step;
    quest_.marks += std::string(" ") + kSteps[step].name + " " + std::to_string(int((now - quest_.begin) * 1000));
    say(kSteps[step].spoken);
}

void Launcher::finishQuest(bool speak) {
    quest_.recording = false;
    const std::vector<uint8_t> moves = questLog_.stopRecording(), pads = joycons_.stopRecording();
    if (moves.size() < QuestLog::kEntry * 60) {
        showToast(L"Too short, nothing saved.");
        return;
    }
    const std::string out = "Parallax headset recording 1 (movements and buttons only)\nheadset " + quest_.headset + "\nsteps_ms" + quest_.marks +
                            "\ncalibration" + joycons_.calibrationText() + "\nmoves " + base64(moves) + "\npads " + base64(pads) + "\n";
    PWSTR dl = nullptr;
    bool ok = false;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl))) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t b[80];
        const bool both = pads.size() > 54 * 100;
        swprintf(b, 80, L"quest-recording-%ls%02d%02d-%02d%02d%02d.txt", both ? L"with-controllers-" : L"", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        HANDLE f = CreateFileW((std::wstring(dl) + L"\\" + b).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wrote = 0;
            ok = WriteFile(f, out.data(), DWORD(out.size()), &wrote, nullptr) && wrote == out.size();
            CloseHandle(f);
        }
        if (ok) quest_.saved = b;
    }
    CoTaskMemFree(dl);
    showToast(ok ? L"Saved in Downloads: " + quest_.saved : std::wstring(L"Couldn't save the recording in Downloads."));
    if (speak) say(ok ? L"All done, and saved. Thank you! You can take the headset off." : L"Sorry, the recording couldn't be saved.");
}

void Launcher::drawQuest(float x0, float w, float h) {
    updateQuest();
    const float top = -scroll_;
    auto button = [&](const D2D1_RECT_F& b, const std::wstring& label, int id, bool primary) {
        const bool hot = hover_ == id;
        fill(b, hot ? (primary ? kTeal : kPanelHover) : primary ? kPanelHover : kBg, 18);
        text(label, b, fBodyCenter_, hot && primary ? kBg : kInk);
        addHit(b, id);
    };
    text(L"Record motion", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(L"Play with your real headset, and Parallax learns how arms really move.", rect(x0, top + 76, x0 + w, top + 104), fBody_, kMuted);
    button(rect(x0 + w - 120, top + 36, x0 + w, top + 72), L"Close", IdQuestClose, false);

    const QuestLog::Status q = questLog_.status();
    const JoyCons::State pad[2] = {joycons_.state(0), joycons_.state(1)};
    const bool ours = vrInstalled_;
    float y = top + 118;
    auto row = [&](float height, bool done, const std::wstring& title, const std::wstring& body) {
        const D2D1_RECT_F r = rect(x0, y, x0 + w, y + height);
        fill(r, kPanel, 14);
        fill(rect(r.left, r.top + 14, r.left + 5, r.bottom - 14), done ? kTeal : kYellow, 2);
        text(title, rect(r.left + 24, r.top + 10, r.right - 230, r.top + 36), fHeading_, kInk);
        text(body, rect(r.left + 24, r.top + 40, r.right - 230, r.bottom - 6), fSmallWrap_, kMuted);
        y += height + 10;
        return r;
    };

    D2D1_RECT_F r = row(84, !ours, L"1.  Let SteamVR use your real headset",
                        ours ? L"Parallax's virtual headset is on right now, so SteamVR would ignore your Quest. Close SteamVR and click Use my Quest."
                             : L"Ready. When you've finished recording, close SteamVR and click Back to Parallax to play without a headset again.");
    button(rect(r.right - 206, r.top + 22, r.right - 24, r.top + 60), ours ? L"Use my Quest" : L"Back to Parallax", IdQuestSwitch, ours);

    std::wstring seen;
    if (!q.problem.empty()) seen = std::wstring(q.problem.begin(), q.problem.end());
    else if (!q.steamVr) seen = L"Waiting for SteamVR. On the Quest, open the free Steam Link app, connect to this PC, then start Gorilla Tag from Steam.";
    else if (q.parallax) seen = L"SteamVR is showing Parallax's virtual headset, not a real one. Do step 1, then start SteamVR again.";
    else {
        seen = L"Connected: " + std::wstring(q.name.begin(), q.name.end()) + L".  Headset: " + (q.headset ? L"tracked" : L"not tracked (put it on)") +
               L".  Left: " + (q.left ? L"tracked" : L"not seen") + L".  Right: " + (q.right ? L"tracked" : L"not seen") + L".";
    }
    row(84, q.headset && q.left && q.right && !q.parallax, L"2.  Connect the Quest", seen);

    const int pads = pad[0].connected + pad[1].connected;
    row(84, true, L"3.  Your Joy-Cons or PS4 controllers (second recording only)",
        pads ? std::to_wstring(pads) + L" connected: they'll be recorded too. Hold each one together with the Quest controller in the same hand, pointing the "
                                       L"same way, so they can't move against each other. Use the wrist straps."
             : L"None connected. Do your first recording like this: just play normally. Then connect them to this laptop and record once more.");

    const D2D1_RECT_F c = rect(x0, y, x0 + w, y + 190);
    fill(c, kPanel, 14);
    fill(rect(c.left, c.top + 14, c.left + 5, c.bottom - 14), quest_.recording ? kCoral : kTeal, 2);
    const float right = c.right - 24;
    button(rect(right - 182, c.top + 18, right, c.top + 60), quest_.recording ? L"Stop and save" : L"Start recording", IdQuestStart, true);
    button(rect(right - 182, c.top + 70, right, c.top + 104), L"Test the voice", IdQuestVoice, false);
    const float left = c.left + 24, end = right - 206;
    if (quest_.recording) {
        const double at = JoyCons::nowSeconds() - quest_.begin - kReady;
        const int i = std::max(quest_.step, 0);
        text(quest_.step < 0 ? L"Get ready\u2026" : kSteps[i].title, rect(left, c.top + 14, end, c.top + 42), fHeading_, kInk);
        text(quest_.step < 0 ? L"" : kSteps[i].spoken, rect(left, c.top + 46, end, c.top + 84), fSmallWrap_, kInk);
        const D2D1_RECT_F bar = rect(left, c.top + 96, end, c.top + 104);
        fill(bar, kBg, 4);
        fill(rect(bar.left, bar.top, bar.left + (bar.right - bar.left) * float(std::clamp(at / kTotal, 0.01, 1.0)), bar.bottom), kCoral, 4);
        const int leftOver = std::max(0, int(kTotal - at));
        wchar_t b[96];
        swprintf(b, 96, L"%d:%02d left", leftOver / 60, leftOver % 60);
        text(b, rect(left, c.top + 112, end, c.top + 134), fSmall_, kMuted);
        if (!q.headset) text(L"I can't see the headset. It saves by itself if it's off for 20 seconds.", rect(left, c.top + 140, end, c.top + 176), fSmallWrap_, kCoral);
    } else {
        text(L"4.  Record", rect(left, c.top + 14, end, c.top + 42), fHeading_, kInk);
        wchar_t b[512];
        swprintf(b, 512,
                 L"Get into Gorilla Tag first, in the jungle, then click Start and play for %d minutes %d seconds. A voice tells you what to do: rest, walk, "
                 L"run, glide, turn, jump, climb, tag, small spaces, then three minutes of anything. It saves by itself.\n\nOnly movements and buttons "
                 L"are saved: no pictures, no sound. Clear some space around you first.",
                 kTotal / 60, kTotal % 60);
        text(b, rect(left, c.top + 46, end, c.top + 150), fSmallWrap_, kMuted);
        if (!quest_.saved.empty()) text(L"Saved in Downloads: " + quest_.saved, rect(left, c.top + 156, right, c.top + 180), fSmall_, kTeal);
    }
    y += 190;
    maxScroll_ = std::max(0.0f, y + 24 + scroll_ - h);
}
