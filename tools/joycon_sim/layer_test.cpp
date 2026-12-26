// The arm layers (turnarm.h) in the test space's rules, faster than real time, on any system:
//   g++ -std=gnu++20 -O2 -Ihost/src tools/joycon_sim/layer_test.cpp host/src/turnarm.cpp -o layer_test
#include "gorillasim.h"
#include "realarm.h"
#include "turnarm.h"
#include <cstdio>
#include <functional>
struct Pad { float tip = 0, turn = 0, thrust = 0, down = 0; bool trig = true; };  // degrees, m/s
bool realArms = false;
// What VrControl does for real arms: the controller's turn (tip and heading in degrees) -> a place.
void real(TurnArm::Input& in, int h) {
    in.real = realArms; if (!realArms) return;
    const float p = -in.tip / 2, y = -in.heading / 2, q[4] = {std::cos(y) * std::cos(p), std::cos(y) * std::sin(p), std::sin(y) * std::cos(p), -std::sin(y) * std::sin(p)}; float b[4];
    const RealGain g = realGain(in.gain, in.sitting); in.push = g.push; biggerTurn(q, g.turn, b); const float w = b[0], x = b[1], yy = b[2], z = b[3];
    const float F[3] = {-2 * (x * z + w * yy), -2 * (yy * z - w * x), -(1 - 2 * (x * x + yy * yy))}, U[3] = {2 * (x * yy - w * z), 1 - 2 * (x * x + z * z), 2 * (yy * z + w * x)}; realArm(h, F, U, in.place);
}
bool sitting = false;  // the pretend player is at a table
// Climbers take hold while pointing up, and then keep the trigger held.
bool climbPress(int h, float t, float tip) { static bool on[2]; if (t < .05f) on[h] = false; on[h] |= t > .4f + .3f * h && (!realArms || tip < -20); return on[h]; }
const GorillaSim* now;  // what the pretend player sees
struct Result { GorillaSim sim; float up = 0, back = 0, farOut = 0, turnedBack = 0, straight = 0, ahead = 0, brushed = 0; int jumps = 0; };  // straight: degrees at the elbow
Result run(GorillaSim::Mode mode, ArmLayers on, double seconds, const std::function<Pad(int, float)>& pads, FILE* out = nullptr, float at = 0) {  // at: metres nearer the wall, and staying there
    static Result r; r = Result{GorillaSim(mode)}; TurnArm arm[2]; JumpSense sense; float hand[2][3] = {}; double jump = -10, next = 0; float power = 0;
    r.sim.body[2] = -at;
    const float dt = .0035f, ground = realArms ? .31f : .2f; now = &r.sim /* only used while running */; bool first = true, was[2] = {}, touched[2] = {};
    for (double t = 0; t < seconds; t += dt) {
        float down[2]; bool held = true;
        for (int h = 0; h < 2; ++h) {
            const Pad p = pads(h, float(t)); TurnArm::Input in; in.tip = p.tip / 57.3f, in.heading = p.turn / 57.3f, in.thrust = p.thrust, in.pressing = p.trig, in.gorilla = true, in.on = on; in.sitting = sitting; in.touched = touched[h]; touched[h] = false; in.otherHolds = arm[1 - h].grips(); if (realArms) in.ground = ground; real(in, h);
            arm[h].update(h, in, dt); down[h] = sitting ? JumpSense::flickSpeed(arm[h].tipRate) : p.down; held &= p.trig;
            const float to[3] = {arm[h].side, arm[h].y, -arm[h].ahead}; for (int i = 0; i < 3; ++i) hand[h][i] += (to[i] - hand[h][i]) * (first ? 1 : 1 - std::exp(-60 * dt));
            r.farOut = std::max(r.farOut, arm[h].ahead); r.ahead += arm[h].ahead * dt / float(2 * seconds);
            if (t - jump > .3) { const float d = std::hypot(arm[h].side - (h ? .22f : -.22f), arm[h].y - .82f, arm[h].ahead); r.straight = std::max(r.straight, 114.6f * std::asin(std::min(1.f, d / .88f))); }
        }
        first = false;
        if (on.jump) if (const float p = sense.update(down, held, t, realArms && !sitting ? 2.0f : 1.5f); p > 0) jump = t, power = p, ++r.jumps;
        if (const double j = t - jump; j < .115) {  // as in vrcontrol.cpp
            const float depth = .16f + .19f * power, f = std::clamp(float((j - .045) / .07), 0.f, 1.f);
            for (int h = 0; h < 2; ++h) { const float to[3] = {h ? .24f : -.24f, ground - .015f - depth * f, -.1f + .35f * depth * f}; for (int i = 0; i < 3; ++i) hand[h][i] += (to[i] - hand[h][i]) * (f > 0 ? 1 : 1 - std::exp(-70 * dt)); }
        }
        if (t >= next) { next += 1 / 90.0;
            if (at == 0 && mode == GorillaSim::Climb && r.sim.body[1] < .02f && !r.sim.touch[0] && !r.sim.touch[1]) r.sim.speed[2] = -1.5f;  // steps up to the wall
            const float z = r.sim.body[2]; r.sim.step(hand, ground, 1 / 90.f); for (int h = 0; h < 2; ++h) { if (r.sim.touch[h] && !was[h]) touched[h] = true; was[h] = r.sim.touch[h]; if (r.sim.touch[h] && !arm[h].holding) r.brushed += 1 / 90.f; } r.up = std::max(r.up, r.sim.speed[1]); r.back = std::max(r.back, r.sim.speed[2]); r.turnedBack = std::max(r.turnedBack, r.sim.body[2] - z);
            if (out) fprintf(out, "%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%.3f,%.3f,%.3f,%.1f,%.1f\n", t, r.sim.body[0], r.sim.body[1], r.sim.body[2], hand[0][0], hand[0][1], hand[0][2], hand[1][0], hand[1][1], hand[1][2], r.sim.hits, r.sim.target[0], r.sim.target[1], r.sim.target[2], pads(0, float(t)).tip, pads(1, float(t)).tip); }
    }
    return r;
}
// The five scenes of layer_video.py.
void scenes(const char* folder) {
    const ArmLayers all; auto file = [&](const char* n) { char b[300]; snprintf(b, sizeof(b), "%s/%s.csv", folder, n); return fopen(b, "w"); };
    auto save = [&](const char* n, GorillaSim::Mode m, double s, const std::function<Pad(int, float)>& f) { FILE* o = file(n); run(m, all, s, f, o); fclose(o); };
    auto swing = [](float t, int h, float hz, float amp, float mid) { return mid - amp * std::cos(6.2832f * hz * t + 3.1416f * h); };
    save("1run", GorillaSim::Run, 9, [=](int h, float t) { Pad p; p.tip = t < 3 ? swing(t, h, .8f, 15, 28) : t < 6 ? swing(t - 3, h, 1.4f, 32, 28) : 28 - 32 * std::cos(3.1416f * h) * std::exp(-4 * (t - 6)); return p; });
    save("2jump", GorillaSim::Run, 6, [=](int h, float t) { Pad p; p.tip = t < 2 ? swing(t, h, 1.1f, 28, 28) : 8; for (float s : {2.6f, 4.2f}) if (t > s && t < s + .25f) p.down = (s < 3 ? 2.2f : 4.f) * std::sin(3.1416f * (t - s) / .25f), p.tip = 8 + 30 * std::sin(3.1416f * (t - s) / .25f); return p; });
    save("3climb", GorillaSim::Climb, 9, [=](int h, float t) { Pad p; p.tip = swing(t, h, .9f, 35, -25); p.turn = 6 * std::sin(1.9f * t + h); p.trig = climbPress(h, t, p.tip); return p; });
    save("4tag", GorillaSim::Tag, 7, [=](int h, float t) { Pad p; p.trig = false; const float u = std::fmod(t + .45f * h, .9f); p.thrust = u < .36f ? 2 * std::sin(6.2832f * u / .36f) : 0; p.tip = (now->target[1] - now->body[1] < .5f ? -14.f : -21.f); return p; });
    save("5tunnel", GorillaSim::Tunnel, 7, [=](int h, float t) { Pad p; p.tip = swing(t, h, .9f, 25, 30); p.turn = -now->body[0] * 60 + 7 * std::sin(1.9f * t + h); return p; });
}
int main(int argc, char** argv) {
    if (argc > 1 && argv[1][0] == 'r' && !argv[1][1]) realArms = true;
    else if (argc > 1) { if (argc > 2) realArms = true; scenes(argv[1]); return 0; }
    const ArmLayers all; sitting = false; ArmLayers noPower; noPower.power = false;
    puts("swings a second:   speed without / with speed-based push (m/s)");
    for (float hz : {.3f, .5f, .7f, .9f, 1.1f, 1.3f, 1.6f, 2.f, 2.5f}) {
        auto walk = [=](int h, float t) { Pad p; p.tip = 30 - 40 * std::cos(6.2832f * hz * t + 3.1416f * h); return p; };
        const Result a = run(GorillaSim::Run, noPower, 12, walk), b = run(GorillaSim::Run, all, 12, walk);
        printf("  %.1f   %.1f / %.1f    backward %.2f, up %.2f\n", hz, -a.sim.body[2] / 12, -b.sim.body[2] / 12, b.back, b.up);
    }
    for (int big = 0; big < 2; ++big) for (float hz : {.4f, .6f, .8f, 1.f, 1.3f, 1.6f}) {  // with wobbly hands, 5 different ones
        const float mid = big ? -25.f : -15.f, amp = big ? 35.f : 28.f;  // up to 60 degrees, or a comfortable 43
        double sum[2] = {0, 0}, least = 99;
        for (int seed = 0; seed < 5; ++seed) {
            auto climb = [=](int h, float t) { Pad p; const float a = 6.2832f * hz * t + 3.1416f * h, k = seed + 2.f * h;
                p.tip = mid - amp * std::cos(a) + 1.5f * std::sin(23 * t + k) + .5f * std::sin(51 * t + k); p.turn = 9 * std::sin(1.9f * t + k) + 5 * std::sin(3.7f * t + 2 * k); p.trig = climbPress(h, t, p.tip); return p; };
            ArmLayers off; off.climb = false; const float a = run(GorillaSim::Climb, off, 10, climb).sim.highest, b = run(GorillaSim::Climb, all, 10, climb).sim.highest;
            sum[0] += a / 5, sum[1] += b / 5, least = std::min(least, double(b));
        }
        printf("climbing, up to %.0f degrees, %.1f swings a second, 10 s: %.1f m without, %.1f m with the climb layer (worst %.1f; wall %.0f m)\n", amp - mid, hz, sum[0], sum[1], least, GorillaSim::kWallTop);
    }
    for (float v : {1.f, 1.5f, 2.5f}) {  // punches by turns: out and back in 0.36 s, every 0.9 s
        auto punch = [=](int h, float t) { Pad p; p.trig = false; const float u = std::fmod(t + .45f * h, .9f); p.thrust = u < .36f ? v * std::sin(6.2832f * u / .36f) : 0; p.tip = (now->target[1] - now->body[1] < .5f ? (realArms ? -6.f : -14.f) : (realArms ? -27.f : -21.f)) + 3 * std::sin(5 * t); return p; };
        ArmLayers off; off.reach = false; const Result a = run(GorillaSim::Tag, off, 10, punch), b = run(GorillaSim::Tag, all, 10, punch);
        printf("punching at %.1f m/s: reaches %.2f m, %d tags; without the layer %.2f m, %d tags\n", v, b.farOut, b.sim.hits, a.farOut, a.sim.hits);
    }
    for (float v : {1.2f, 1.8f, 2.8f, 4.f}) {
        const Result b = run(GorillaSim::Run, all, 4, [=](int, float t) { Pad p; p.tip = 5; p.down = t > 1 && t < 1.25f ? v * std::sin(3.1416f * (t - 1) / .25f) : 0; return p; });
        printf("slam at %.1f m/s: %d jump(s), %.2f m high, %.1f m along, %.2f backward\n", v, b.jumps, b.sim.highest, -b.sim.body[2], b.back);
    }
    // Reaching up: how high above the head (1.1 m) each angle gets you.
    auto heights = [&](const char* how, bool trig) {
        printf("%s, pointing up", how);
        for (float up : {0.f, 10.f, 20.f, 30.f, 40.f, 50.f, 60.f, 80.f}) {
            TurnArm a; TurnArm::Input in; in.gorilla = true; in.on = all; in.sitting = sitting;
            for (int i = 0; i < 400; ++i) { in.tip = -up / 57.3f * std::min(1.f, i / 100.f), in.pressing = trig && i > 120; real(in, 1); a.update(1, in, .0035f); }
            printf("  %.0f: %+.0f", up, 100 * (a.y - 1.1f));
        }
        puts(" cm from the head");
    };
    for (float up : {25.f, 35.f, 45.f, 60.f}) {  // point up, then press: where does the hand go?
        TurnArm a; TurnArm::Input in; in.gorilla = true; in.on = all; float y0 = 0, x0 = 0;
        for (int i = 0; i < 300; ++i) { in.tip = -up / 57.3f * std::min(1.f, i / 60.f); in.pressing = i >= 200; if (i == 199) y0 = a.y, x0 = a.ahead; real(in, 1); a.update(1, in, .0035f); if (i == 230) printf("pointing %.0f up, 0.1 s after pressing: hand moved %+.0f cm up, %+.0f cm forward (now %+.0f cm from the head, %.0f ahead)\n", up, 100 * (a.y - y0), 100 * (a.ahead - x0), 100 * (a.y - 1.1f), 100 * a.ahead); }
    }
    heights("no trigger", false); heights("trigger", true); sitting = true; heights("sitting, no trigger", false); heights("sitting, trigger", true); sitting = false;
    // Your list.
    for (float amp : {10.f, 15.f, 20.f, 30.f}) {
        const Result e = run(GorillaSim::Run, all, 10, [=](int h, float t) { Pad p; p.tip = 28 - amp * std::cos(6.2832f * 1.2f * t + 3.1416f * h); return p; });
        printf("easy swings of %.0f degrees either way: %.1f m/s, backward %.2f; elbow at most %.0f degrees, hands on average %.2f m ahead\n", amp, -e.sim.body[2] / 10, e.back, e.straight, e.ahead);
    }
    for (bool trig : {false, true}) {  // after 3 s of running: stop swinging, triggers held or not
        float at3 = 0; const Result g = run(GorillaSim::Run, all, 5, [&](int h, float t) { Pad p; if (t < 3) at3 = now->body[2]; p.tip = t < 3 ? 30 - 40 * std::cos(6.2832f * 1.3f * t + 3.1416f * h) : 30; p.trig = t < 3 || trig; return p; });
        printf("stop swinging, triggers %s: glides on %.1f m, backward %.2f\n", trig ? "still held" : "let go", at3 - g.sim.body[2], g.back);
    }
    {   // no trigger: waving about anywhere must never hold or move you
        const auto wave = [](int h, float t) { Pad p; p.trig = false; p.tip = 20 + 60 * std::sin(2.3f * t + 2 * h) + 20 * std::sin(5.1f * t); p.turn = 35 * std::sin(1.7f * t + h); return p; };
        for (auto m : {GorillaSim::Run, GorillaSim::Climb, GorillaSim::Tunnel}) { const float at = m == GorillaSim::Climb ? .2f : 0; const Result g = run(m, all, 15, wave, nullptr, at); printf("waving without triggers, %s: touching %.2f s of 15, moved %.2f m\n", m == GorillaSim::Run ? "open floor" : m == GorillaSim::Climb ? "35 cm from a wall" : "tunnel entrance", g.brushed, std::hypot(g.sim.body[0], g.sim.body[2] + at)); }
    }
    for (float hz : {.7f, 1.3f, 2.f}) {
        const Result g = run(GorillaSim::Tunnel, all, 12, [=](int h, float t) { Pad p; const float a = 6.2832f * hz * t + 3.1416f * h; p.tip = 30 - 35 * std::cos(a); p.turn = -now->body[0] * 60 + 9 * std::sin(1.9f * t + h); return p; });
        printf("90 cm tunnel at %.1f swings a second: %s, %.1f m in 12 s, hands brushed it for %.2f s, backward %.2f\n", hz, g.sim.body[2] < GorillaSim::kTunnelTo ? "through" : "NOT through", -g.sim.body[2], g.brushed, g.back);
    }
    // Sitting: small swings around 9 degrees below level, with shaky hands.
    puts("sitting at a table (standing with the same small swings):");
    auto shake = [](float t, int h) { return .35f * std::sin(38 * t + 2 * h) + .2f * std::sin(61 * t + h); };
    for (float amp : {3.f, 5.f, 8.f, 11.f, 14.f}) for (float hz : {1.3f}) {
        auto small = [=](int h, float t) { Pad p; p.tip = 9 - amp * std::cos(6.2832f * hz * t + 3.1416f * h) + shake(t, h); p.turn = shake(t, h + 5); return p; };
        sitting = true; const Result a = run(GorillaSim::Run, all, 10, small); sitting = false; const Result b = run(GorillaSim::Run, all, 10, small);
        printf("  %2.0f degrees either way: %.1f m/s (%.1f), backward %.2f, jumps %d, elbow at most %.0f\n", amp, -a.sim.body[2] / 10, -b.sim.body[2] / 10, a.back, a.jumps, a.straight);
    }
    sitting = true;
    for (float hz : {.6f, 1.f, 1.6f, 2.4f}) { const Result a = run(GorillaSim::Run, all, 10, [=](int h, float t) { Pad p; p.tip = 9 - 10 * std::cos(6.2832f * hz * t + 3.1416f * h) + shake(t, h); return p; }); printf("  10 degrees, %.1f swings a second: %.1f m/s, jumps %d\n", hz, -a.sim.body[2] / 10, a.jumps); }
    for (float at : {0.f, 9.f, 18.f}) { const Result a = run(GorillaSim::Run, all, 10, [=](int h, float t) { Pad p; p.tip = at + shake(t, h); return p; }); printf("  holding still at %.0f degrees, triggers held, shaky hands: moved %.2f m, jumps %d\n", at, std::hypot(a.sim.body[0], a.sim.body[2]), a.jumps); }
    for (float hz : {1.3f, 2.f}) { const Result a = run(GorillaSim::Run, all, 10, [=](int h, float t) { Pad p; p.tip = 9 - 11 * std::cos(6.2832f * hz * t) + shake(t, h); return p; }); printf("  both hands swinging together, %.1f a second: %.1f m/s, false jumps %d\n", hz, -a.sim.body[2] / 10, a.jumps); }
    for (float deg : {10.f, 18.f, 28.f}) { const Result a = run(GorillaSim::Run, all, 4, [=](int h, float t) { Pad p; const float u = (t - 1) / .16f; p.tip = 9 + shake(t, h) - (u > 0 && u < 1 ? deg * std::sin(3.1416f * u / 2) : u >= 1 ? deg * std::exp(-3 * (u - 1)) : 0); return p; }); printf("  flicking both wrists up %.0f degrees: %d jump(s), %.2f m high\n", deg, a.jumps, a.sim.highest); }
    for (float hz : {.6f, 1.f}) { const Result a = run(GorillaSim::Climb, all, 10, [=](int h, float t) { Pad p; p.tip = -14 - 13 * std::cos(6.2832f * hz * t + 3.1416f * h) + shake(t, h); p.trig = climbPress(h, t, p.tip); return p; }); printf("  climbing with 13 degrees either way, %.1f a second: %.1f m\n", hz, a.sim.highest); }
    { const Result a = run(GorillaSim::Tunnel, all, 12, [=](int h, float t) { Pad p; p.tip = 9 - 10 * std::cos(6.2832f * 1.2f * t + 3.1416f * h) + shake(t, h); p.turn = -now->body[0] * 60; return p; }); printf("  tunnel: %s, hands brushed it %.2f s\n", a.sim.body[2] < GorillaSim::kTunnelTo ? "through" : "NOT through", a.brushed); }
    { const Result a = run(GorillaSim::Tag, all, 10, [=](int h, float t) { Pad p; p.trig = false; const float u = std::fmod(t + .45f * h, .9f); p.thrust = u < .3f ? .8f * std::sin(6.2832f * u / .3f) : 0; p.tip = now->target[1] - now->body[1] < .5f ? (realArms ? -2.f : -9.f) : (realArms ? -9.f : -14.f); return p; }); printf("  8 cm punches: %d tags in 10 s\n", a.sim.hits); }
    sitting = false;
    const Result s = run(GorillaSim::Run, all, 5, [](int h, float t) { Pad p; p.turn = 35 * std::sin(8 * t + h); return p; });
    printf("only twisting: moved %.2f m\n", std::hypot(s.sim.body[0], s.sim.body[2]));
}
