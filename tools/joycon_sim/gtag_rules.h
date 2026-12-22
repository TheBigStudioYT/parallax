// A copy of Gorilla Tag's movement rules (GorillaLocomotion, MIT), driven by the poses the
// SteamVR driver reads. Needs a global VrControl `vr` with its private members visible.
#pragma once
float body[3], vel[3], last[2][3]; bool touch[2]; float hist[12][3]; int hi; float air;
float backMax, upMax;
void step(float dt) {
    float hp[2][3]; bool any = false; float mv[3] = {0, 0, 0}; int n = 0;
    float ground = 1.1f - vr.handDrop_ - vr.armDrop_;
    for (int h = 0; h < 2; ++h) {
        for (int i = 0; i < 3; ++i) hp[h][i] = vr.shared_->hands[h].pose.pos[i] + body[i];
        bool below = hp[h][1] - 2 * 9.8f * dt * dt < ground;  // the game looks a little further down too
        if (below && touch[h]) { for (int i = 0; i < 3; ++i) mv[i] += last[h][i] - hp[h][i]; n++; any = true; }
        else if (below) { mv[1] += ground - hp[h][1]; n++; any = true; }
    }
    if (n == 2) for (float& m : mv) m /= 2;
    float v[3];
    if (any) { for (int i = 0; i < 3; ++i) body[i] += mv[i], v[i] = mv[i] / dt; air = 0; }
    else { vel[1] -= 9.8f * dt; for (int i = 0; i < 3; ++i) body[i] += vel[i] * dt, v[i] = vel[i]; if (body[1] < 0) body[1] = 0, vel[1] = 0; }
    for (int i = 0; i < 3; ++i) hist[hi][i] = v[i]; hi = (hi + 1) % 12;
    for (int h = 0; h < 2; ++h) { for (int i = 0; i < 3; ++i) last[h][i] = vr.shared_->hands[h].pose.pos[i] + body[i];
        bool below = last[h][1] - 2 * 9.8f * dt * dt < ground; touch[h] = below; if (below) last[h][1] = ground; }
    if (any) { float a[3] = {0, 0, 0}; for (auto& x : hist) for (int i = 0; i < 3; ++i) a[i] += x[i] / 12;
        float m = std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]); for (int i = 0; i < 3; ++i) vel[i] = m > 0.4f ? std::min(1.1f*m, 6.5f) * a[i] / m : 0; }
    backMax = std::max(backMax, vel[2]); upMax = std::max(upMax, vel[1]);
}
