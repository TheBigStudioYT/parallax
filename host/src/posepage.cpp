// The "My poses" page: a gorilla shows each direction, you hold whatever pose is comfortable
// for it, and see what the gorilla does with it. Then a small test space to try it in.
//
// It saves by itself when you hold still, because your hands are in front of the camera (or
// full of controllers), not on the mouse.
#include "launcher.h"

#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
constexpr UINT32 kBg = 0x0E1116, kPanel = 0x1B2230, kPanelHover = 0x252F42, kInk = 0xF2F4F8, kMuted = 0x8C96A8;
constexpr UINT32 kTeal = 0x2EC4B6, kCoral = 0xFF6B57, kYellow = 0xF4B942;
constexpr UINT32 kStage = 0x161D2A;  // behind the camera picture and the gorilla (not see-through)

constexpr double kReadTime = 1.0;     // s to look at the gorilla before a pose can save
constexpr double kStillTime = 0.4;    // s of holding still before the countdown starts
constexpr double kHoldTime = 1.5;     // s of countdown, all of it averaged
constexpr double kCheckTime = 4.0;    // s to watch the result before going on
constexpr double kLostTime = 0.35;    // s without seeing a hand before it counts as lost
constexpr float kStill = 0.035f;      // PoseMap::distance: still
constexpr float kDifferent = 0.06f;   // ... and a different pose
constexpr float kClear = 0.35f;       // PoseMap::clarity needed
constexpr size_t kReportMax = 3 * 1000 * 1000;

struct PoseText { const wchar_t *name, *title, *hint; };
constexpr PoseText kPoseText[PoseMap::kPoses + 1] = {
    {L"Rest", L"Rest: hands at your sides, elbows bent", L"How you'll hold your hands when you're not moving them. Get comfortable, with both hands in the picture."},
    {L"Forward", L"Forward: reach out in front", L"Copy the gorilla, or use any arm pose that feels like \u201Creach forward\u201D to you."},
    {L"Back", L"Back: hands pulled back", L"Where your hands end up after a push. Keep them where the camera sees them."},
    {L"Left", L"Left: both hands to your left", L"Any comfortable pose works, as long as it's not the same as another one."},
    {L"Right", L"Right: both hands to your right", L"Any comfortable pose works, as long as it's not the same as another one."},
    {L"Up", L"Up: hands high", L"For climbing and grabbing. You don't have to stretch: pick what you can do again and again."},
    {L"Down", L"Down: hands on the ground", L"This is the ground you push off from. Don't go so low that the camera loses your hands."},
    {L"Try it", L"Try it: run to the yellow posts", L"Pull both hands back while they're low to push off, then swing them forward. Raise your hands and look around too."},
};

D2D1_RECT_F rect(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
double nowSeconds() { return JoyCons::nowSeconds(); }
}  // namespace

void Launcher::openPoses() {
    if (!mocap_.running()) {
        cameraNames_ = Mocap::cameras();
        camerasListed_ = true;
        if (cameraNames_.empty()) { showToast(L"No webcam found."); return; }
        if (!mocap_.start(mocapCamera_)) { showToast(mocap_.status()); return; }
    }
    pose_ = PoseSetup{};
    pose_.startedVr = !vr_.running();
    if (pose_.startedVr && !vr_.start(hwnd_)) { showToast(L"Couldn't start the controls."); return; }
    pose_.open = true;
    vr_.setGorillaMode(true);
    pose_.map = poses_;
    page_ = PagePoses;
    scroll_ = 0;
    // Set up before: straight to the test space, where any pose can be changed.
    poseGoto(poses_.has(0, PoseMap::Rest) ? int(PoseMap::kPoses) : 0);
}

// The same test space for the motion controllers: no webcam, nothing to set up.
void Launcher::openArmTest() {
    pose_ = PoseSetup{};
    pose_.startedVr = !vr_.running();
    if (pose_.startedVr && !vr_.start(hwnd_)) { showToast(L"Couldn't start the controls."); return; }
    pose_.open = pose_.arms = true;
    vr_.setTestSpace(true);
    vr_.setGorillaMode(true);
    pose_.map = poses_;
    pose_.step = PoseMap::kPoses;
    page_ = PagePoses;
    scroll_ = 0;
}

void Launcher::closePoses() {
    pose_.open = false;
    vr_.setTestSpace(false);
    vr_.setPoses(poses_, posesOn_);  // what was saved, not what was being tried
    vr_.setGorillaMode(gorillaSetting_ == 1 || (gorillaSetting_ == 0 && gorillaRunning_));
    if (pose_.startedVr) vr_.stop();
}

const wchar_t* Launcher::armStyleName() const {
    if (armStyle_ == VrControl::kArmsReal) return L"Arms: real";
    if (armStyle_ == VrControl::kArmsTurning) return L"Arms: turning";
    return joycons_.kind() == JoyCons::kKindPs4 ? L"Arms: classic" : L"Arms: copy moves";
}

// Leaving with poses that aren't saved?
void Launcher::leavePoses() {
    if (!pose_.open || !pose_.changed || !pose_.map.has(0, PoseMap::Rest)) return;
    if (MessageBoxW(hwnd_, L"Keep the poses you just set up?", L"My poses", MB_YESNO | MB_ICONQUESTION) == IDYES)
        poseCommand(IdPoseSave);
    pose_.changed = false;
}

void Launcher::poseGoto(int step) {
    pose_.step = std::clamp(step, 0, int(PoseMap::kPoses));
    pose_.phase = PoseSetup::Show;
    pose_.since = nowSeconds();
    pose_.recent.clear();
    pose_.held.clear();
    pose_.problem.clear();
    vr_.setTestSpace(pose_.step == PoseMap::kPoses);
    pose_.farthest = 0;
    vr_.setPoses(pose_.map, pose_.map.has(0, PoseMap::Rest));
}

void Launcher::poseCommand(int id) {
    if (id == IdPoses) { openPoses(); return; }
    if (id == IdPosesUse) {
        posesOn_ = !posesOn_;
        vr_.setPoses(poses_, posesOn_);
        saveSettings();
        return;
    }
    if (id == IdArmTest) { openArmTest(); return; }
    if (id == IdArmStyle || id == IdArmTurn || id == IdArmSit) {
        if (id == IdArmStyle) armStyle_ = (armStyle_ + 2) % 3;  // real, turning, the older ones
        else if (id == IdArmSit) sitting_ = !sitting_;
        else turnGain_ = (turnGain_ + 1) % kTurnGainCount;
        vr_.setTurnArms(armStyle_, kTurnGains[turnGain_], layers_, sitting_);
        saveSettings();
        return;
    }
    if (id == IdArmRecenter) { vr_.recenter(); return; }
    if (id >= IdLayerReach && id <= IdLayerPower) {
        bool& on = id == IdLayerReach ? layers_.reach : id == IdLayerJump ? layers_.jump : id == IdLayerClimb ? layers_.climb : layers_.power;
        on = !on;
        vr_.setTurnArms(armStyle_, kTurnGains[turnGain_], layers_, sitting_);
        saveSettings();
        return;
    }
    if (!pose_.open) return;
    const bool testing = pose_.step == PoseMap::kPoses;
    if (id >= IdPoseStep) poseGoto(id - IdPoseStep);
    else if (id == IdPoseBack) leavePoses(), page_ = PageVr, scroll_ = 0;  // paint() closes it
    else if (id == IdPoseNext) poseGoto(pose_.step + 1);
    else if (id == IdPoseRedo) {
        if (testing) { pose_.map = PoseMap{}; poseGoto(0); }
        else poseGoto(pose_.step);
    } else if (id == IdPoseSkip) {
        for (int h = 0; h < 2; ++h) pose_.map.clear(h, PoseMap::Pose(pose_.step));
        poseGoto(pose_.step + 1);
    } else if (id >= IdTestRun && id <= IdTestTunnel) {
        pose_.test = GorillaSim::Mode(id - IdTestRun);
        vr_.setTestSpace(true, pose_.test);
        pose_.farthest = 0;
    } else if (id == IdPoseReset) {
        vr_.setTestSpace(true, pose_.test);
        pose_.farthest = 0;
    } else if (id == IdPoseReport) {
        savePoseReport();
    } else if (id == IdPoseSave) {
        poses_ = pose_.map;
        posesOn_ = pose_.saved = true;
        pose_.changed = false;
        saveSettings();
        showToast(L"Saved. Your hands use these poses in games now.");
    }
}

// Reads new camera frames, and saves the pose once both hands hold still.
void Launcher::updatePoses() {
    PoseSetup& s = pose_;
    const double now = nowSeconds();
    Mocap::Hand hand[2];
    mocap_.hands(hand);
    bool fresh = false;
    for (int h = 0; h < 2; ++h)
        if (hand[h].seen && hand[h].at > s.seenAt[h]) {
            s.seenAt[h] = hand[h].at;
            s.look[h] = PoseMap::measure(hand[h].pts, mocap_.aspect());
            fresh = true;
        }
    const bool both = now - s.seenAt[0] < kLostTime && now - s.seenAt[1] < kLostTime;

    if (s.step == PoseMap::kPoses) {
        float at[2][3], ground = 0;
        if (vr_.handsNow(at, ground)) {
            s.sim = vr_.testSpace();
            s.farthest = std::max(s.farthest, std::hypot(s.sim.body[0], s.sim.body[2]));
            if (s.arms && s.report.size() < kReportMax) {
                char b[256];
                std::snprintf(b, sizeof(b), "%.3f", now);
                s.report += b;
                for (int h = 0; h < 2; ++h) {
                    const JoyCons::State j = joycons_.state(h);
                    std::snprintf(b, sizeof(b), " | %d %08x %.4f %.4f %.4f %.4f %.1f %.1f > %.3f %.3f %.3f %d", int(j.connected), unsigned(j.buttons),
                                  double(j.rot[0]), double(j.rot[1]), double(j.rot[2]), double(j.rot[3]), double(vr_.armAngle(h)), double(vr_.armHeading(h)),
                                  double(at[h][0]), double(at[h][1]), double(at[h][2]), int(s.sim.touch[h]));
                    s.report += b;
                }
                std::snprintf(b, sizeof(b), " | %.2f %.2f %.2f\n", double(s.sim.body[0]), double(s.sim.body[1]), double(s.sim.body[2]));
                s.report += b;
            } else if (fresh && s.report.size() < kReportMax) {
                char b[256];
                std::snprintf(b, sizeof(b), "%.3f", now);
                s.report += b;
                for (int h = 0; h < 2; ++h) {
                    std::snprintf(b, sizeof(b), " | %.3f %.4f %.4f %.4f %.4f > %.3f %.3f %.3f %d", now - s.seenAt[h], double(s.look[h][0]),
                                  double(s.look[h][1]), double(s.look[h][2]), double(s.look[h][3]), double(at[h][0]), double(at[h][1]),
                                  double(at[h][2]), int(s.sim.touch[h]));
                    s.report += b;
                }
                std::snprintf(b, sizeof(b), " | %.2f %.2f %.2f | %.0f\n", double(s.sim.body[0]), double(s.sim.body[1]), double(s.sim.body[2]),
                              double(mocap_.fps()));
                s.report += b;
            }
        }
        return;
    }

    const auto pose = PoseMap::Pose(s.step);
    if (s.phase == PoseSetup::Check) {
        if (s.problem.empty() && now - s.since > kCheckTime) poseGoto(s.step + 1);
        return;
    }
    if (!both) {  // a hand went out of the picture: start again
        s.recent.clear();
        s.held.clear();
        s.phase = PoseSetup::Show;
        return;
    }
    if (!fresh) return;
    s.recent.push_back({now, {s.look[0], s.look[1]}});
    while (now - s.recent.front().at > kStillTime) s.recent.erase(s.recent.begin());

    bool still = s.recent.size() >= 4 && now - s.recent.front().at > kStillTime * 0.6;
    for (int h = 0; h < 2 && still; ++h)
        for (const auto& r : s.recent) still &= PoseMap::distance(r.look[h], s.look[h]) < kStill;

    if (s.phase == PoseSetup::Show) {
        // Not while you're still in the pose before.
        bool moved = pose == PoseMap::Rest;
        for (int h = 0; h < 2 && !moved; ++h)
            moved = PoseMap::distance(s.look[h], s.map.look(h, PoseMap::Rest)) > kDifferent &&
                    (s.step < 2 || !s.map.has(h, PoseMap::Pose(s.step - 1)) ||
                     PoseMap::distance(s.look[h], s.map.look(h, PoseMap::Pose(s.step - 1))) > kDifferent);
        if (still && moved && now - s.since > kReadTime) {
            s.phase = PoseSetup::Hold;
            s.since = now;
            s.held.clear();
        }
        return;
    }
    // Hold.
    if (!still) {
        s.phase = PoseSetup::Show;
        s.since = now - kReadTime;
        return;
    }
    s.held.push_back(s.recent.back());
    if (now - s.since < kHoldTime) return;
    for (int h = 0; h < 2; ++h) {
        PoseMap::Look mean{};
        for (const auto& r : s.held)
            for (size_t i = 0; i < mean.size(); ++i) mean[i] += r.look[h][i] / float(s.held.size());
        s.map.set(h, pose, mean);
    }
    float clear = 1;
    for (int h = 0; h < 2; ++h) clear = std::min(clear, s.map.clarity(h, pose));
    if (clear < kClear)
        s.problem = L"To the camera this looks too much like rest, or like your other poses, so they'd get mixed up. "
                    L"Try a bigger move, or a different pose for this direction.";
    s.phase = PoseSetup::Check;
    s.since = now;
    s.changed = true, s.saved = false;
    vr_.setPoses(s.map, true);
}

void Launcher::savePoseReport() {
    char head[512];
    std::snprintf(head, sizeof(head),
                  "Parallax hands report 1 (positions only, no pictures)\naspect %.3f fps %.1f gain %.2f reach-index %d drop-index %d arm-drop %.2f joycons %d%d\nposes ",
                  double(mocap_.aspect()), double(mocap_.fps()), double(mocapGain_), vrReach_, vrDrop_, double(vr_.armDrop()),
                  int(joycons_.state(0).connected), int(joycons_.state(1).connected));
    char arms[256];
    std::snprintf(arms, sizeof(arms), "Parallax arms report 1\nps4 %d turning %d turn %.2f arm-drop %.2f\ntime | per hand: on buttons w x y z angle heading > x y z touching | body\n",
                  int(joycons_.kind() == JoyCons::kKindPs4), armStyle_, double(kTurnGains[turnGain_]), double(vr_.armDrop()));
    const std::string out = pose_.arms ? arms + pose_.report : head + pose_.map.save() + "\ntime | per hand: age across down near turn > x y z touching | body | fps\n" + pose_.report;
    PWSTR dl = nullptr;
    std::wstring name;
    bool ok = false;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl))) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t b[64];
        swprintf(b, 64, pose_.arms ? L"arms-report-%02d%02d-%02d%02d%02d.txt" : L"hands-report-%02d%02d-%02d%02d%02d.txt", t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        name = b;
        HANDLE f = CreateFileW((std::wstring(dl) + L"\\" + name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wrote = 0;
            ok = WriteFile(f, out.data(), DWORD(out.size()), &wrote, nullptr) && wrote == out.size();
            CloseHandle(f);
        }
    }
    CoTaskMemFree(dl);
    showToast(ok ? L"Saved in Downloads: " + name : std::wstring(L"Couldn't save the report in Downloads."));
}

// A gorilla seen from behind and a little to the right, so forward, sideways and up all show.
// hand / goal: metres, y up, z back; ground: the floor's height there; body: how far it moved.
void Launcher::drawGorilla(const D2D1_RECT_F& view, const float hand[2][3], float ground, const float body[3],
                           const bool touch[2], const float (*goal)[3], const GorillaSim* test) {
    const bool posts = test && test->mode == GorillaSim::Run;
    struct P { float x, y, z; };
    fill(view, kStage, 12);
    target_->PushAxisAlignedClip(view, D2D1_ANTIALIAS_MODE_ALIASED);

    const float cy = std::cos(0.62f), sy = std::sin(0.62f), cp = std::cos(0.38f), sp = std::sin(0.38f);
    const float zoom = std::min(view.right - view.left, view.bottom - view.top) * (test ? 1.7f : 2.0f), away = test ? 3.4f : 2.9f;
    const float mx = (view.left + view.right) / 2, my = view.top + (view.bottom - view.top) * 0.50f;
    const float lift = body[1];
    auto project = [&](P p, D2D1_POINT_2F& out) {  // p: relative to the gorilla, floor at y = 0
        const float y = p.y - 0.50f;
        const float x1 = p.x * cy - p.z * sy, z1 = -p.x * sy - p.z * cy;  // z1: away from us
        const float y2 = y * cp + z1 * sp, z2 = -y * sp + z1 * cp;
        const float d = away + z2;
        if (d < 0.4f) return 0.0f;
        out = D2D1::Point2F(mx + zoom * x1 / d, my - zoom * y2 / d);
        return d;
    };
    auto line = [&](P a, P b, float wide, UINT32 rgb, float alpha = 1) {
        D2D1_POINT_2F pa, pb;
        const float da = project(a, pa), db = project(b, pb);
        if (!da || !db) return;
        brush_->SetColor(D2D1::ColorF(rgb, alpha));
        target_->DrawLine(pa, pb, brush_, wide * zoom * 2 / (da + db), round_);
    };
    auto ball = [&](P p, float r, UINT32 rgb, float alpha = 1, float squash = 1) {
        D2D1_POINT_2F c;
        const float d = project(p, c);
        if (!d) return;
        brush_->SetColor(D2D1::ColorF(rgb, alpha));
        target_->FillEllipse(D2D1::Ellipse(c, r * zoom / d, r * zoom / d * squash), brush_);
    };

    // The floor slides under the gorilla as it moves.
    const float gx = body[0] - std::floor(body[0] / 0.5f) * 0.5f, gz = body[2] - std::floor(body[2] / 0.5f) * 0.5f;
    for (int i = -12; i <= 12; ++i) {
        line({i * 0.5f - gx, -lift, -6}, {i * 0.5f - gx, -lift, 1.5f}, 0.006f, 0x3A4660, 0.8f);
        if (i <= 3) line({-6, -lift, i * 0.5f - gz}, {6, -lift, i * 0.5f - gz}, 0.006f, 0x3A4660, 0.8f);
    }
    if (posts)
        for (int far_ = 4; far_ >= 0; --far_)
            for (int side = -1; side <= 1; side += 2) {
                const float z = (std::floor(body[2] / 3.0f) - float(far_)) * 3.0f - body[2], x = side * 1.3f - body[0];
                if (z > 0.9f) continue;
                line({x, -lift, z}, {x, 0.7f - lift, z}, 0.05f, kYellow, 0.9f);
                ball({x, 0.78f - lift, z}, 0.07f, kYellow);
            }

    if (test && test->mode == GorillaSim::Climb) {
        // The wall, as a grid with its top edge marked.
        const float z = GorillaSim::kWall - body[2], tall = GorillaSim::kWallTop;
        D2D1_POINT_2F corner[4];
        if (project({-1.4f, -lift, z}, corner[0]) && project({1.4f, -lift, z}, corner[1]) && project({1.4f, tall - lift, z}, corner[2]) &&
            project({-1.4f, tall - lift, z}, corner[3])) {
            ID2D1PathGeometry* shape = nullptr;
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(d2d_->CreatePathGeometry(&shape)) && SUCCEEDED(shape->Open(&sink))) {
                sink->BeginFigure(corner[0], D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLines(corner + 1, 3);
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                brush_->SetColor(D2D1::ColorF(0x2C3A52));
                target_->FillGeometry(shape, brush_);
            }
            if (sink) sink->Release();
            if (shape) shape->Release();
        }
        for (int i = 0; i <= 8; ++i) line({-1.4f, i * 0.5f - lift, z}, {1.4f, i * 0.5f - lift, z}, i == 8 ? 0.05f : 0.012f, i == 8 ? kYellow : 0x4A5B7C);
        for (int i = 0; i <= 4; ++i) line({-1.4f + 0.7f * i, -lift, z}, {-1.4f + 0.7f * i, tall - lift, z}, 0.012f, 0x4A5B7C);
    }
    if (test && test->mode == GorillaSim::Tunnel) {
        // Arches, so the gorilla shows through: far ones first.
        const float half = GorillaSim::kTunnelHalf, high = GorillaSim::kTunnelTop - lift;
        for (int i = 16; i >= 0; --i) {
            const float z = GorillaSim::kTunnelFrom - 0.75f * float(i) - body[2], l = -half - body[0], r = half - body[0];
            if (z > 0.8f) continue;
            const float seen = z > -0.3f ? 0.35f : 0.9f;
            line({l, -lift, z}, {l, high, z}, 0.035f, i % 16 ? 0x4A5B7C : kYellow, seen);
            line({l, high, z}, {r, high, z}, 0.035f, i % 16 ? 0x4A5B7C : kYellow, seen);
            line({r, -lift, z}, {r, high, z}, 0.035f, i % 16 ? 0x4A5B7C : kYellow, seen);
        }
    }
    if (test && test->mode == GorillaSim::Tag) {
        const P at = {test->target[0] - body[0], test->target[1] - body[1], test->target[2] - body[2]};
        ball({at.x, -lift, at.z}, 0.09f, 0x000000, 0.4f, 0.4f);
        ball(at, 0.15f, kYellow, 0.35f);
        ball(at, 0.10f, kYellow);
    }

    const float shoulderY = 0.68f, reach = 0.44f;
    ball({0, -lift, 0.02f}, 0.24f, 0x000000, 0.35f, 0.4f);  // shadows show how high things are
    P at[2], elbow[2], shoulder[2];
    for (int h = 0; h < 2; ++h) {
        at[h] = {hand[h][0], hand[h][1] - ground, hand[h][2]};
        shoulder[h] = {h == 0 ? -0.19f : 0.19f, shoulderY, 0};
        ball({at[h].x, -lift, at[h].z}, 0.07f, 0x000000, 0.4f, 0.4f);
        // Two equal bones; the elbow points back, out and down.
        const P d = {at[h].x - shoulder[h].x, at[h].y - shoulder[h].y, at[h].z - shoulder[h].z};
        const float len = std::max(0.01f, std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
        const float bone = std::max(reach, len * 0.505f);
        const float bend = std::sqrt(std::max(0.0f, bone * bone - len * len / 4));
        P out = {h == 0 ? -0.5f : 0.5f, -0.35f, 0.8f};
        const float along = (out.x * d.x + out.y * d.y + out.z * d.z) / (len * len);
        out = {out.x - d.x * along, out.y - d.y * along, out.z - d.z * along};
        const float ol = std::max(0.01f, std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z));
        elbow[h] = {shoulder[h].x + d.x / 2 + out.x / ol * bend, shoulder[h].y + d.y / 2 + out.y / ol * bend,
                    shoulder[h].z + d.z / 2 + out.z / ol * bend};
    }
    constexpr UINT32 kFur = 0x5B4A42, kFurLight = 0x75625A, kFace = 0xB79A88;
    auto arm = [&](int h) {
        line(shoulder[h], elbow[h], 0.13f, kFurLight);
        ball(elbow[h], 0.062f, kFurLight);
        line(elbow[h], at[h], 0.11f, kFurLight);
        ball(shoulder[h], 0.075f, kFurLight);
        if (touch[h]) ball(at[h], 0.13f, h == 0 ? kTeal : kCoral, 0.35f);
        ball(at[h], 0.075f, h == 0 ? kTeal : kCoral);
    };
    // Seen from behind on the right: the left arm and anything far in front come first.
    const bool front[2] = {at[0].z < -0.12f, at[1].z < -0.12f};
    arm(0);
    if (front[1]) arm(1);
    ball({0, 0.36f, 0.04f}, 0.17f, kFur);
    ball({0, 0.48f, 0.02f}, 0.19f, kFur);
    ball({0, 0.62f, 0}, 0.21f, kFur);
    ball({0, 0.86f, -0.15f}, 0.09f, kFace);  // mostly hidden: it looks away from us
    ball({0, 0.88f, -0.03f}, 0.14f, kFur);
    ball({0, 0.97f, 0.01f}, 0.09f, kFur);
    for (int e = -1; e <= 1; e += 2) ball({e * 0.14f, 0.88f, -0.03f}, 0.035f, kFace);
    if (!front[0]) arm(0);
    if (!front[1]) arm(1);
    if (goal)
        for (int h = 0; h < 2; ++h) {
            D2D1_POINT_2F c;
            const float d = project({goal[h][0], goal[h][1] - ground, goal[h][2]}, c);
            if (!d) continue;
            brush_->SetColor(D2D1::ColorF(h == 0 ? kTeal : kCoral, 0.9f));
            target_->DrawEllipse(D2D1::Ellipse(c, 0.11f * zoom / d, 0.11f * zoom / d), brush_, 2.5f);
        }

    target_->PopAxisAlignedClip();
}

// Your controllers' arms from the side, the gorilla, and the test space.
void Launcher::drawArmTest(float x0, float w, float h) {
    PoseSetup& s = pose_;
    const float top = -scroll_;
    const bool ps4 = joycons_.kind() == JoyCons::kKindPs4;
    auto button = [&](const D2D1_RECT_F& b, const std::wstring& label, int id, bool primary) {
        const bool hot = hover_ == id;
        fill(b, hot ? (primary ? kTeal : kPanelHover) : primary ? kPanelHover : kPanel, 18);
        text(label, b, fBodyCenter_, hot && primary ? kBg : kInk);
        addHit(b, id);
    };
    text(L"Test my arms", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(L"Turn your controllers and watch your arms. The gorilla moves by Gorilla Tag's rules.", rect(x0, top + 76, x0 + w, top + 104), fBody_, kMuted);
    button(rect(x0 + w - 120, top + 36, x0 + w, top + 72), L"Close", IdPoseBack, false);

    const JoyCons::State pad[2] = {joycons_.state(0), joycons_.state(1)};
    float y = top + 116;
    {   // What to test, and the layers on top of turning.
        const float bw = std::min(88.0f, (w - 8 * 8) / 9), lw = (w - 24 - 4 * (bw + 8) - 3 * 8) / 4;
        const wchar_t* tests[4] = {L"Run", L"Climb", L"Tag", L"Tunnel"};
        for (int i = 0; i < 4; ++i) {
            const D2D1_RECT_F r = rect(x0 + float(i) * (bw + 8), y, x0 + float(i) * (bw + 8) + bw, y + 34);
            const bool on = int(s.test) == i;
            fill(r, on || hover_ == IdTestRun + i ? kPanelHover : kPanel, 10);
            if (on) fill(rect(r.left + 12, r.bottom - 5, r.right - 12, r.bottom - 2), kTeal, 1.5f);
            text(tests[i], r, fBodyCenter_, on ? kInk : kMuted);
            addHit(r, IdTestRun + i);
        }
        const wchar_t* names[4] = {L"Reach", L"Jump", L"Climb", L"Speed push"};
        const bool ons[4] = {layers_.reach, layers_.jump, layers_.climb, layers_.power};
        for (int i = 0; i < 4 && turnArms(); ++i) {
            const float l = x0 + 4 * (bw + 8) + 24 + float(i) * (lw + 8);
            const D2D1_RECT_F r = rect(l, y, l + lw, y + 34);
            fill(r, hover_ == IdLayerReach + i ? kPanelHover : kPanel, 17);
            text(std::wstring(names[i]) + (ons[i] ? L": on" : L": off"), r, fBodyCenter_, ons[i] ? kTeal : kMuted);
            addHit(r, IdLayerReach + i);
        }
        y += 46;
    }
    const float gap = 16, dials = std::min(300.0f, (w - gap) * 0.34f), ph = std::clamp(h - 452.0f, 250.0f, 460.0f);
    const float each = (ph - 12) / 2;
    float hand[2][3] = {}, ground = 0;
    vr_.handsNow(hand, ground);
    for (int k = 0; k < 2; ++k) {
        const D2D1_RECT_F box = rect(x0, y + float(k) * (each + 12), x0 + dials, y + float(k) * (each + 12) + each);
        fill(box, kStage, 12);
        const UINT32 color = k == 0 ? kTeal : kCoral;
        text(k == 0 ? L"Left arm, from the side" : L"Right arm, from the side", rect(box.left + 14, box.top + 8, box.right - 10, box.top + 28), fSmall_, kInk);
        const float arm = std::min(each * 0.50f, dials * 0.36f);
        const D2D1_POINT_2F from = D2D1::Point2F((box.left + box.right) / 2, box.top + each * 0.36f);
        const float floor = from.y + arm / 1.25f;
        brush_->SetColor(D2D1::ColorF(0x3A4660));
        target_->DrawLine(D2D1::Point2F(box.left + 14, floor), D2D1::Point2F(box.right - 14, floor), brush_, 2);
        text(L"back", rect(box.left + 14, floor + 4, box.left + 70, floor + 22), fSmall_, kMuted);
        text(L"front", rect(box.right - 46, floor + 4, box.right - 8, floor + 22), fSmall_, kMuted);
        if (!pad[k].connected) {
            text(L"not connected", rect(box.left + 14, box.bottom - 24, box.right - 14, box.bottom - 4), fSmall_, kCoral);
            continue;
        }
        if (turnArms()) {
            const int turned = int(std::lround(vr_.armHeading(k)));
            const std::wstring way = std::abs(turned) < 8 ? L"points ahead" : L"points " + std::to_wstring(std::abs(turned)) + (turned > 0 ? L"\u00B0 right" : L"\u00B0 left");
            text(way, rect(box.right - 110, box.top + 8, box.right - 6, box.top + 28), fSmall_, std::abs(turned) > 30 ? kYellow : kMuted);
        }
        const float angle = vr_.armAngle(k) / 57.29578f;
        D2D1_POINT_2F to = D2D1::Point2F(from.x + arm * std::cos(angle), std::min(from.y + arm * std::sin(angle), floor));
        if (armStyle_ == VrControl::kArmsReal) {  // where the hand really is
            const float shoulder = 0.82f, scale = (floor - from.y) / std::max(0.2f, shoulder - ground);
            to = D2D1::Point2F(std::clamp(from.x - hand[k][2] * scale, box.left + 12, box.right - 12),
                               std::clamp(from.y + (shoulder - hand[k][1]) * scale, box.top + 30, floor));
        }
        brush_->SetColor(D2D1::ColorF(0x75625A));
        target_->DrawLine(from, to, brush_, 12, round_);
        target_->FillEllipse(D2D1::Ellipse(from, 10, 10), brush_);
        brush_->SetColor(D2D1::ColorF(color));
        target_->FillEllipse(D2D1::Ellipse(to, 9, 9), brush_);
        if (s.sim.touch[k]) {
            brush_->SetColor(D2D1::ColorF(color, 0.35f));
            target_->FillEllipse(D2D1::Ellipse(to, 17, 17), brush_);
        }
    }
    const D2D1_RECT_F ape = rect(x0 + dials + gap, y, x0 + w, y + ph);
    drawGorilla(ape, hand, ground, s.sim.body, s.sim.touch, nullptr, &s.sim);
    wchar_t b[96];
    if (s.test == GorillaSim::Climb) swprintf(b, 96, L"%.1f m up  (best %.1f m, the top is %.0f m)", double(s.sim.body[1]), double(s.sim.highest), double(GorillaSim::kWallTop));
    else if (s.test == GorillaSim::Tag) swprintf(b, 96, L"Tagged: %d", s.sim.hits);
    else swprintf(b, 96, L"%.1f m    %.1f m/s", double(std::hypot(s.sim.body[0], s.sim.body[2])), double(s.sim.pace));
    text(b, rect(ape.left + 14, ape.top + 8, ape.right - 14, ape.top + 30), fSmall_, kInk);
    y += ph + 12;

    const D2D1_RECT_F card = rect(x0, y, x0 + w, y + 244);
    fill(card, kPanel, 14);
    const float right = card.right - 24, bl = right - 190;
    text(s.test == GorillaSim::Tunnel ? L"Run through the tunnel" : s.test == GorillaSim::Climb ? L"Climb over the wall" : s.test == GorillaSim::Tag ? L"Tag the yellow ball" : L"Run and jump", rect(card.left + 24, card.top + 14, bl - 16, card.top + 42), fHeading_, kInk);
    const bool any = pad[0].connected || pad[1].connected;
    const uint32_t triggers[2] = {pad[0].buttons & JoyCons::kZL, pad[1].buttons & JoyCons::kZR};
    std::wstring status, how;
    UINT32 color = kTeal;
    const wchar_t* both = ps4 ? L"L2 and R2" : L"ZL and ZR";
    if (!any) status = ps4 ? L"No PS4 controller connected. Pair one, or plug it in." : L"No Joy-Con connected. Press a button on one to wake it.", color = kCoral;
    else if (s.test == GorillaSim::Tag) status = L"Point at the ball and punch.";
    else if (!triggers[0] && !triggers[1]) status = std::wstring(L"Hold ") + both + (s.test == GorillaSim::Climb ? L" while pointing up." : L", then swing by turns."), color = kYellow;
    else status = s.test == GorillaSim::Climb ? L"Pull one down while the other reaches up." : L"Good. Keep the triggers held and keep swinging.";
    if (turnArms() && pad[0].connected && pad[1].connected && std::fabs(vr_.armHeading(0) - vr_.armHeading(1)) > 35)
        status = L"Your hands point different ways. Hold both forward, side by side, and click Recenter.", color = kYellow;
    text(status, rect(card.left + 24, card.top + 46, bl - 16, card.top + 70), fBodyStrong_, color);
    if (!turnArms()) how = L"The turning arms are off: this shows the older ones. Switch at the right to compare.";
    else if (s.test == GorillaSim::Climb)
        how = L"1. Run up to the wall.\n2. Point a controller up, then press and hold its trigger: that hand holds on to what's in front. Do the same with the other.\n3. Pull one down "
              L"while the other goes up, over and over.\n\nIn the game your hands feel for the wall with the controller's buzz. That needs the "
              L"new driver: Virtual headset, card 1, Update driver. Trees and corners are easier than flat walls.";
    else if (s.test == GorillaSim::Tunnel)
        how = L"It's 90 cm wide and just high enough.\n1. Hold both level, pointing at the screen, and click Recenter.\n2. Run straight in, small "
              L"swings are enough. Your hands stay tucked in and only touch the ground while you pull.\n3. Point both a little left or right to "
              L"stay in the middle.";
    else if (s.test == GorillaSim::Tag)
        how = L"Your elbow stays bent, so the ball is just out of reach.\n1. Let go of the triggers.\n2. Point at the ball. The arm hangs a bit "
              L"lower than the controller, so aim a little above it.\n3. Punch straight at it, quickly, and pull back. Slow moves don't count: the "
              L"sensors can't feel them.";
    else
        how = L"1. Hold both level, pointing at the screen, and click Recenter (or press Capture on a Joy-Con, the touchpad on a PS4 "
              L"controller).\n2. Hold the triggers. Tip one down and toward you while the other comes back up. Small swings are enough; slow ones creep, fast ones "
              L"launch.\n3. Point left or right to steer.\n4. Slam both hands down together to jump: harder = higher.\nWithout a trigger your hands "
              L"never hold on to anything.";
    if (turnArms() && sitting_) {
        if (s.test == GorillaSim::Run || s.test == GorillaSim::Tunnel)
            how = L"Sitting: rest your elbows or wrists where it's comfortable, and only turn your wrists.\n1. Hold both level, pointing at the screen, and "
                  L"click Recenter.\n2. Hold the triggers and rock your wrists up and down by turns, about 10 degrees each way. Faster and bigger = "
                  L"faster.\n3. Point left or right to steer.\n4. Flick both wrists up together to jump, so there's no table to hit.\nToo quick or too "
                  L"slow? Change Arm turn.";
        else if (s.test == GorillaSim::Climb)
            how = L"Sitting: small moves are enough.\n1. Run up to the wall.\n2. Tip both controllers up a little (15 degrees) and hold the triggers.\n3. Rock "
                  L"one down while the other goes up, over and over.";
        else
            how = L"Sitting: a short, quick poke is enough.\n1. Let go of the triggers.\n2. Point at the ball; the arm hangs lower than the controller, so aim "
                  L"above it.\n3. Poke 5 to 10 cm toward it and pull back.";
    }
    text(how, rect(card.left + 24, card.top + 76, bl - 16, card.bottom - 8), fSmallWrap_, kMuted);
    button(rect(bl, card.top + 12, right, card.top + 44), L"Recenter", IdArmRecenter, true);
    swprintf(b, 96, L"Arm turn %.4gx", double(kTurnGains[turnGain_]));
    button(rect(bl, card.top + 50, right, card.top + 82), b, IdArmTurn, false);
    button(rect(bl, card.top + 88, right, card.top + 120), armStyleName(), IdArmStyle, false);
    button(rect(bl, card.top + 126, right, card.top + 158), sitting_ ? L"Mode: sitting" : L"Mode: standing", IdArmSit, false);
    button(rect(bl, card.top + 164, right, card.top + 196), L"Back to the start", IdPoseReset, false);
    button(rect(bl, card.top + 202, right, card.top + 234), L"Save a report", IdPoseReport, false);
    maxScroll_ = std::max(0.0f, y + 244 + 24 + scroll_ - h);
}

void Launcher::drawPoses(float x0, float w, float h) {
    updatePoses();
    if (pose_.arms) { drawArmTest(x0, w, h); return; }
    PoseSetup& s = pose_;
    const double now = nowSeconds();
    const bool testing = s.step == PoseMap::kPoses;
    const float top = -scroll_;
    auto button = [&](const D2D1_RECT_F& b, const std::wstring& label, int id, bool primary) {
        const bool hot = hover_ == id;
        fill(b, hot ? (primary ? kTeal : kPanelHover) : primary ? kPanelHover : kPanel, 18);
        text(label, b, fBodyCenter_, hot && primary ? kBg : kInk);
        addHit(b, id);
    };
    text(L"My poses", rect(x0, top + 28, x0 + w - 140, top + 76), fTitle_, kInk);
    text(L"Teach Parallax how you like to move. The gorilla shows what the game will get.", rect(x0, top + 76, x0 + w, top + 104), fBody_, kMuted);
    button(rect(x0 + w - 120, top + 36, x0 + w, top + 72), L"Close", IdPoseBack, false);

    // The steps. Click one to do it again.
    float y = top + 114;
    const int steps = PoseMap::kPoses + 1;
    const float gap = 8, cw = (w - gap * float(steps - 1)) / float(steps);
    for (int i = 0; i < steps; ++i) {
        const D2D1_RECT_F r = rect(x0 + float(i) * (cw + gap), y, x0 + float(i) * (cw + gap) + cw, y + 34);
        const bool done = i < PoseMap::kPoses && s.map.has(0, PoseMap::Pose(i));
        fill(r, i == s.step || hover_ == IdPoseStep + i ? kPanelHover : kPanel, 10);
        if (i == s.step) fill(rect(r.left + 12, r.bottom - 5, r.right - 12, r.bottom - 2), kTeal, 1.5f);
        text((done ? L"\u2713 " : L"") + std::wstring(kPoseText[i].name), r, fBodyCenter_, i == s.step ? kInk : done ? kTeal : kMuted);
        if (i == 0 || s.map.has(0, PoseMap::Rest)) addHit(r, IdPoseStep + i);
    }
    y += 46;

    // You, and the gorilla.
    const float half = (w - 16) / 2;
    const float ph = std::clamp(h - 420.0f, 250.0f, half * 0.85f);
    const D2D1_RECT_F you = rect(x0, y, x0 + half, y + ph), ape = rect(x0 + half + 16, y, x0 + w, y + ph);
    fill(you, kStage, 12);
    drawCamera(you, false);
    float hand[2][3] = {}, goal[2][3], ground = 0;
    vr_.handsNow(hand, ground);
    std::wstring label;
    if (testing) {
        const float body[3] = {s.sim.body[0], s.sim.body[1], s.sim.body[2]};
        drawGorilla(ape, hand, ground, body, s.sim.touch, nullptr, &s.sim);
        wchar_t b[96];
        swprintf(b, 96, L"%.1f m from the start  (farthest %.1f m)", double(std::hypot(body[0], body[2])), double(s.farthest));
        label = b;
    } else {
        const PoseMap::Blend full = PoseMap::goal(PoseMap::Pose(s.step));
        for (int k = 0; k < 2; ++k) vr_.posePlace(k, full, goal[k]);
        const float none[3] = {0, 0, 0};
        const bool touch[2] = {false, false};
        if (s.phase == PoseSetup::Check) {
            drawGorilla(ape, hand, ground, none, touch, goal, nullptr);
            label = L"This is you now. Rings = the full pose";
        } else {  // from rest into the pose, hold it, and again
            const float t = float(std::fmod(now, 2.4));
            const float u = std::clamp(t < 1.9f ? t / 0.7f : (2.4f - t) / 0.5f, 0.0f, 1.0f), e = u * u * (3 - 2 * u);
            for (int k = 0; k < 2; ++k) vr_.posePlace(k, {full.right * e, full.up * e, full.back * e}, hand[k]);
            drawGorilla(ape, hand, ground, none, touch, goal, nullptr);
            label = L"The gorilla shows this direction";
        }
    }
    text(label, rect(ape.left + 14, ape.top + 8, ape.right - 14, ape.top + 30), fSmall_, kInk);
    const bool seen[2] = {now - s.seenAt[0] < kLostTime, now - s.seenAt[1] < kLostTime};
    text(L"You", rect(you.left + 14, you.top + 8, you.right - 14, you.top + 30), fSmall_, kInk);
    y += ph + 12;

    // What to do now.
    const D2D1_RECT_F card = rect(x0, y, x0 + w, y + 176);
    fill(card, kPanel, 14);
    const float right = card.right - 24, bl = right - 190;
    text(kPoseText[s.step].title, rect(card.left + 24, card.top + 14, bl - 16, card.top + 42), fHeading_, kInk);
    std::wstring status, more = kPoseText[s.step].hint;
    UINT32 color = kYellow;
    float progress = -1;
    if (!mocap_.running()) status = mocap_.status().empty() ? L"The camera is off." : mocap_.status(), color = kCoral;
    else if (!seen[0] && !seen[1]) status = L"I can't see your hands. Sit back a little, or turn on a light.", color = kCoral;
    else if (!seen[0]) status = L"I can't see your left hand. Bring it into the picture.", color = kCoral;
    else if (!seen[1]) status = L"I can't see your right hand. Bring it into the picture.", color = kCoral;
    else if (testing) status = s.saved ? L"Saved. Play as long as you like, or change any pose above." : L"Feels right? Keep it. If one direction is off, click its name above and redo it.", color = kTeal;
    else if (s.phase == PoseSetup::Hold) status = L"Hold it\u2026", progress = float((now - s.since) / kHoldTime), color = kTeal;
    else if (s.phase == PoseSetup::Check && !s.problem.empty()) status = L"This one won't work well.", more = s.problem, color = kCoral;
    else if (s.phase == PoseSetup::Check) {
        status = L"Got it! Move your hands and watch the gorilla. Next one soon\u2026";
        progress = float((now - s.since) / kCheckTime), color = kTeal;
    } else status = L"Get into the pose and hold still. It saves by itself.";
    if (s.phase == PoseSetup::Check && !seen[0] && !seen[1] && !s.problem.empty()) more = s.problem;
    text(status, rect(card.left + 24, card.top + 46, bl - 16, card.top + 70), fBodyStrong_, color);
    if (progress >= 0) {
        const D2D1_RECT_F bar = rect(card.left + 24, card.top + 76, bl - 40, card.top + 84);
        fill(bar, kBg, 4);
        fill(rect(bar.left, bar.top, bar.left + (bar.right - bar.left) * std::clamp(progress, 0.03f, 1.0f), bar.bottom), color, 4);
    }
    text(more, rect(card.left + 24, card.top + 92, bl - 16, card.top + 134), fSmallWrap_, kMuted);
    wchar_t cam[160];
    const float fps = mocap_.fps();
    swprintf(cam, 160, L"Camera: %.0f pictures a second%ls", double(fps), fps > 1 && fps < 22 ? L" (slow: more light usually makes it faster and smoother)" : L"");
    text(cam, rect(card.left + 24, card.top + 142, bl - 16, card.bottom - 10), fSmall_, fps > 1 && fps < 22 ? kYellow : kMuted);

    if (testing) {
        button(rect(bl, card.top + 14, right, card.top + 48), s.saved ? L"Saved \u2713" : L"Keep these poses", IdPoseSave, !s.saved);
        button(rect(bl, card.top + 54, right, card.top + 86), L"Back to the start", IdPoseReset, false);
        button(rect(bl, card.top + 92, right, card.top + 124), L"Set up all again", IdPoseRedo, false);
        button(rect(bl, card.top + 130, right, card.top + 162), L"Save a report", IdPoseReport, false);
    } else if (s.phase == PoseSetup::Check) {
        button(rect(bl, card.top + 20, right, card.top + 58), s.problem.empty() ? L"Next" : L"Keep it anyway", IdPoseNext, s.problem.empty());
        button(rect(bl, card.top + 68, right, card.top + 106), L"Retry this pose", IdPoseRedo, !s.problem.empty());
    } else {
        if (s.step > 0) button(rect(bl, card.top + 20, right, card.top + 58), L"Skip this one", IdPoseSkip, false);
        if (s.step > 0) button(rect(bl, card.top + 68, right, card.top + 106), L"Go to the test", int(IdPoseStep) + int(PoseMap::kPoses), false);
    }
    maxScroll_ = std::max(0.0f, y + 176 + 24 + scroll_ - h);
}
