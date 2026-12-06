// 스노우볼 내부 눈 물리 (snowglobe/physics.py 의 C++ 이식). 스노우볼마다 독립 인스턴스.
// 장식 윤곽(Obstacle)은 Python 이 만들어 넘기고(catalog/model 의존), 눈송이 상태와 쌓임 배열은 C++ 이 가진다.
// 난수: 원본은 전역 random 의 random() 만 쓴다 -> 같은 시드의 PyRandom 으로 같은 열을 낸다.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "pyrandom.hpp"

namespace cw {

namespace globe {
// 종류별: (공기저항 k, 종단속도 vt, 관성 반응, 펄럭임 세기, 펄럭임 주파수, 기본 반지름, 반발)
constexpr double PARAMS[3][7] = {
    {2.2, 11.0, 0.30, 5.0, 2.0, 1.0, 0.25},
    {1.5, 7.5, 0.18, 9.0, 1.2, 2.0, 0.35},
    {3.4, 6.0, 0.55, 12.0, 5.0, 1.0, 0.50},
};
constexpr double ACC_MAX = 1800.0, RELEASE_ACC = 110.0, ENERGY_TAU = 1.6, ENERGY_REF = 700.0, AIR_TAU = 1.15,
                 AIR_COUPLE = 0.55, AIR_MAX = 170.0, PILE_K = 0.8, PILE_MAX = 9.0, AUTO_DUR = 1.7, AUTO_ACC = 820.0,
                 AUTO_COOLDOWN = 0.7, FLAKE_COLLIDE_ENERGY = 0.12;
constexpr int PILE_BINS = 4;
constexpr int NEIGH[5][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}, {1, -1}};
}  // namespace globe

struct GFlake {
    double x = 0, y = 0, vx = 0, vy = 0;
    int kind = 0;
    double lane = 0, ph = 0;
    bool rest = false;
    int surf = -1, col = 0, bin = 0;
};

struct GObstacle {
    double x0 = 0, x1 = 0, cx = 0, ay = 0, depth = 0, top = 0, hh = 0, hw = 0;
    bool has_profile = false;
    std::vector<double> pu, pv;     // 윤곽선 (u, v) 점들
    std::vector<double> cols;

    static double roof_v(const std::vector<double>& pu, const std::vector<double>& pv, double u) {
        u = u < -1.0 ? -1.0 : (u > 1.0 ? 1.0 : u);
        double best = 0.0;
        for (size_t i = 0; i + 1 < pu.size(); i++) {
            double u0 = pu[i], v0 = pv[i], u1 = pu[i + 1], v1 = pv[i + 1];
            if (u1 <= u0) continue;
            if (u0 <= u && u <= u1) {
                double v = v0 + (v1 - v0) * (u - u0) / (u1 - u0);
                if (v > best) best = v;
            }
        }
        return best;
    }
    double roof(double x) const {
        if (!has_profile) return top;
        double u = hw > 0 ? (x - cx) / hw : 0.0;
        return ay - roof_v(pu, pv, u) * hh;
    }
};

class GlobeCore {
public:
    // catalog 상수 (생성 시 Python 이 넘긴다)
    int GW; double GX, GY, GRX, GRY, SCX, SCY, WALL_R;

    PyRandom rng;
    std::vector<GFlake> flakes;
    std::vector<GObstacle> obstacles;
    std::vector<double> pile[globe::PILE_BINS];
    double air_x = 0, air_y = 0, energy = 0, size = 1.0, speed = 1.0;
    int rest_count = 0;
    double auto_t = 0, cool = 0, shake_strength = 1.0;
    int auto_dir = 1;
    long long version = 1;

    GlobeCore(uint64_t seed, int gw, double gx, double gy, double grx, double gry, double scx, double scy, double wall_r)
        : GW(gw), GX(gx), GY(gy), GRX(grx), GRY(gry), SCX(scx), SCY(scy), WALL_R(wall_r), rng(seed) {
        for (auto& p : pile) p.assign((size_t)gw + 2, 0.0);
    }

    GFlake make_flake(int kind) {
        GFlake f;
        f.kind = kind;
        f.lane = rng.random();
        f.bin = std::min(globe::PILE_BINS - 1, (int)(f.lane * globe::PILE_BINS));
        f.ph = rng.random() * 6.283;
        return f;
    }

    double land_y(double x, double lane) const {
        double dx = (x - GX) / (GRX * 0.96);
        double s = std::sqrt(std::max(0.0, 1.0 - dx * dx));
        return GY + (lane * 2.0 - 1.0) * GRY * 0.92 * s;
    }

    // ------------------------------------------------------------ 설정
    void configure(double size_, double speed_, const int target[3], bool initial) {
        ++version;
        size = size_;
        speed = speed_;
        bool removed = false;
        for (int k = 0; k < 3; k++) {
            int have = 0;
            for (const auto& f : flakes) if (f.kind == k) have++;
            int diff = target[k] - have;
            if (diff > 0) {
                for (int q = 0; q < diff; q++) {
                    GFlake f = make_flake(k);
                    if (initial) spawn_resting(f); else spawn_falling(f);
                    flakes.push_back(f);
                }
            } else if (diff < 0) {
                int need = -diff;
                std::vector<size_t> idx;                    // 종류 k 의 눈송이, 떠 있는 것(rest=false)부터 (안정 정렬)
                for (size_t i = 0; i < flakes.size(); i++) if (flakes[i].kind == k && !flakes[i].rest) idx.push_back(i);
                for (size_t i = 0; i < flakes.size(); i++) if (flakes[i].kind == k && flakes[i].rest) idx.push_back(i);
                std::vector<char> drop(flakes.size(), 0);
                for (int q = 0; q < need && (size_t)q < idx.size(); q++) drop[idx[(size_t)q]] = 1;
                size_t w = 0;
                for (size_t i = 0; i < flakes.size(); i++)
                    if (!drop[i]) { if (w != i) flakes[w] = flakes[i]; w++; }
                flakes.resize(w);
                removed = true;
            }
        }
        if (removed) rebuild_piles();
        recount();
    }

    void set_obstacles(std::vector<GObstacle>&& obs) {
        ++version;
        obstacles = std::move(obs);
        for (auto& f : flakes) {
            if (f.rest && f.surf >= 0) { f.rest = false; f.vx = f.vy = 0.0; }
        }
        rebuild_piles();
        recount();
    }

    void spawn_resting(GFlake& f) {
        f.x = GX + (rng.random() * 2 - 1) * GRX * 0.96;
        f.y = land_y(f.x, f.lane);
        rest_ground(f);
    }
    void spawn_falling(GFlake& f) {
        double a = rng.random() * 6.283;
        double r = std::sqrt(rng.random()) * 30.0;
        f.x = SCX + std::cos(a) * r;
        f.y = std::max(SCY - 28.0, SCY - 20.0 + std::sin(a) * r * 0.7);
        f.vx = (rng.random() - 0.5) * 8;
        f.vy = rng.random() * 6;
        f.rest = false;
    }
    void recount() {
        rest_count = 0;
        for (const auto& f : flakes) if (f.rest) rest_count++;
    }

    // ------------------------------------------------------------ 쌓임
    static void add_pile(std::vector<double>& arr, int col, double amount) {
        int n = (int)arr.size();
        static const int offs[3] = {-1, 0, 1};
        static const double ws[3] = {0.25, 0.5, 0.25};
        for (int q = 0; q < 3; q++) {
            int i = col + offs[q];
            if (0 <= i && i < n) arr[(size_t)i] = std::min(globe::PILE_MAX, arr[(size_t)i] + amount * ws[q]);
        }
    }
    void rest_ground(GFlake& f) {
        int col = std::max(0, std::min(GW, toi(f.x)));
        double h = pile[f.bin][(size_t)col];
        f.y = land_y(f.x, f.lane) - h;
        f.rest = true; f.surf = -1; f.col = col;
        f.vx = f.vy = 0.0;
        add_pile(pile[f.bin], col, globe::PILE_K);
        rest_count++;
    }
    void rest_roof(GFlake& f, int oi, GObstacle& ob, double ry, int idx) {
        f.y = ry - 0.4;
        f.rest = true; f.surf = oi; f.col = idx;
        f.vx = f.vy = 0.0;
        add_pile(ob.cols, idx, globe::PILE_K);
        rest_count++;
    }
    void rebuild_piles() {
        for (auto& arr : pile) std::fill(arr.begin(), arr.end(), 0.0);
        for (auto& ob : obstacles) std::fill(ob.cols.begin(), ob.cols.end(), 0.0);
        for (auto& f : flakes) {
            if (!f.rest) continue;
            if (f.surf < 0) add_pile(pile[f.bin], f.col, globe::PILE_K);
            else if (f.surf < (int)obstacles.size()) add_pile(obstacles[(size_t)f.surf].cols, f.col, globe::PILE_K);
            else f.rest = false;
        }
    }

    // ------------------------------------------------------------ 흔들기
    bool auto_shake() {
        if (auto_t > 0 || cool > 0) return false;
        auto_t = globe::AUTO_DUR;
        auto_dir = rng.randbelow(2) == 0 ? -1 : 1;     // random.choice((-1, 1))
        ++version;
        return true;
    }
    bool shaking() const { return auto_t > 0; }

    void auto_accel(double dt, double& ax, double& ay) {
        if (auto_t <= 0) { ax = ay = 0.0; return; }
        double u = 1.0 - auto_t / globe::AUTO_DUR;
        double env = std::sin(PI * u);
        double ph = u * 6.283 * 3.5;
        auto_t -= dt;
        if (auto_t <= 0) { auto_t = 0.0; cool = globe::AUTO_COOLDOWN; }
        ax = auto_dir * std::sin(ph) * env * globe::AUTO_ACC;
        ay = std::cos(ph * 0.7) * env * globe::AUTO_ACC * 0.45;
    }

    void wake(double mag) {
        double s = std::max(0.15, std::min(1.0, (mag - globe::RELEASE_ACC) / 1200.0 + 0.15));
        for (auto& f : flakes) {
            if (!f.rest) continue;
            f.rest = false;
            if (rng.random() < s * 1.4) {
                f.vy = -(8 + rng.random() * 55) * s;
                f.vx = (rng.random() - 0.5) * 70 * s;
            } else {
                f.vx = f.vy = 0.0;
            }
        }
        rebuild_piles();
        rest_count = 0;
    }

    bool idle() const {
        return rest_count >= (int)flakes.size() && std::fabs(air_x) < 0.8 && std::fabs(air_y) < 0.8 && energy < 0.01 &&
               auto_t <= 0 && cool <= 0;
    }

    // ------------------------------------------------------------ 한 걸음
    void step(double dt, double ax, double ay) {
        using namespace globe;
        if (!std::isfinite(dt)) return;
        dt = std::min(std::max(dt, 0.0), 0.05);
        if (dt <= 0) return;
        ++version;
        if (cool > 0) cool = std::max(0.0, cool - dt);
        double aax, aay;
        auto_accel(dt, aax, aay);
        double strength = std::max(0.5, std::min(2.0, shake_strength));
        ax = std::max(-ACC_MAX, std::min(ACC_MAX, (ax + aax) * strength));
        ay = std::max(-ACC_MAX, std::min(ACC_MAX, (ay + aay) * strength));
        double mag = std::hypot(ax, ay);
        energy = std::max(energy * std::exp(-dt / ENERGY_TAU), std::min(1.5, mag / ENERGY_REF));
        if (energy < 0.01 && mag < 1.0) energy = 0.0;
        if (mag > RELEASE_ACC && rest_count) wake(mag);
        double decay = std::exp(-dt / AIR_TAU);
        air_x = std::max(-AIR_MAX, std::min(AIR_MAX, (air_x - ax * AIR_COUPLE * dt) * decay));
        air_y = std::max(-AIR_MAX, std::min(AIR_MAX, (air_y - ay * AIR_COUPLE * dt) * decay));
        if (rest_count >= (int)flakes.size() && energy == 0.0 && std::fabs(air_x) < 0.8 && std::fabs(air_y) < 0.8) {
            air_x = air_y = 0.0;
            return;
        }

        double sp = speed, sz = size, en = energy;
        double scx = SCX, scy = SCY, wall = WALL_R;
        active.clear();
        double airx = air_x, airy = air_y;
        double flut_k = 0.5 + sp * 0.5;
        bool noisy = en > 0.02;
        const int gw = GW;
        const double gx = GX, gy = GY;
        const double gx_den = GRX * 0.96, gry = GRY;
        const bool has_obs = !obstacles.empty();
        for (auto& f : flakes) {
            if (f.rest) continue;
            int kind = f.kind;
            const double* pr = PARAMS[kind];
            double k = pr[0], vt = pr[1], react = pr[2], flut = pr[3], ffreq = pr[4], r0 = pr[5], rest_c = pr[6];
            double r = r0 * (kind != 2 ? sz : 1.0);
            double py = f.y;
            double g = vt * k * sp;
            f.vx += ((airx - f.vx) * k - ax * react) * dt;
            f.vy += (g + (airy - f.vy) * k - ay * react) * dt;
            f.ph += dt * ffreq * (1.0 + en);
            f.vx += std::sin(f.ph) * flut * dt * flut_k;
            if (noisy) {
                f.vx += (rng.random() - 0.5) * en * 140.0 * dt;
                f.vy += (rng.random() - 0.5) * en * 110.0 * dt;
            }
            f.x += f.vx * dt;
            f.y += f.vy * dt;

            double dx = f.x - scx, dy = f.y - scy;
            double lim = wall - r;
            double d2 = dx * dx + dy * dy;
            if (d2 > lim * lim) {
                double d = std::sqrt(d2);
                double nx = dx / d, ny = dy / d;
                f.x = scx + nx * lim;
                f.y = scy + ny * lim;
                double vn = f.vx * nx + f.vy * ny;
                if (vn > 0) {
                    f.vx -= (1.0 + rest_c) * vn * nx;
                    f.vy -= (1.0 + rest_c) * vn * ny;
                }
                f.vx *= 0.94;
                f.vy *= 0.94;
            }

            double fx = f.x;
            double ldx = (fx - gx) / gx_den;
            double ly = gy + (f.lane * 2.0 - 1.0) * gry * 0.92 * std::sqrt(std::max(0.0, 1.0 - ldx * ldx));
            bool landed = false;
            if (f.vy >= -2.0 || f.y > ly - 12) {
                if (has_obs) {
                    for (size_t oi = 0; oi < obstacles.size(); oi++) {
                        GObstacle& ob = obstacles[oi];
                        if (fx < ob.x0 || fx > ob.x1 || std::fabs(ly - ob.ay) > ob.depth) continue;
                        int idx = std::max(0, std::min((int)ob.cols.size() - 1, toi(fx - ob.x0)));
                        double ry = ob.roof(fx) - ob.cols[(size_t)idx];
                        if (f.y >= ry) {
                            if (py <= ry + 2.0 && f.vy >= 0) {
                                rest_roof(f, (int)oi, ob, ry, idx);
                                landed = true;
                            } else if (f.y - ry <= 8.0) {
                                f.y = ry - 0.5;
                                f.vy = std::min(f.vy, 0.0) * 0.3;
                                f.vx *= 0.6;
                            }
                            break;
                        }
                    }
                }
                if (!landed) {
                    int col = std::max(0, std::min(gw, toi(fx)));
                    if (f.y >= ly - pile[f.bin][(size_t)col]) {
                        rest_ground(f);
                        landed = true;
                    }
                }
            }
            if (!landed) active.push_back(&f);
        }
        if (en > FLAKE_COLLIDE_ENERGY && active.size() > 1) collide();
    }

    // 격자 이웃 검사 (원본과 같은 순서: 격자는 처음 나타난 순서, 이웃은 NEIGH 순서)
    void collide() {
        using namespace globe;
        const double cell = 5.0;
        grid_idx.clear();
        gcells.clear();
        for (GFlake* f : active) {
            long long cx = llfloordiv(f->x, cell), cy = llfloordiv(f->y, cell);
            uint64_t key = ((uint64_t)(uint32_t)(int32_t)cx << 32) | (uint32_t)(int32_t)cy;
            auto it = grid_idx.find(key);
            if (it == grid_idx.end()) {
                grid_idx.emplace(key, gcells.size());
                gcells.emplace_back();
                gcells.back().cx = (int)cx;
                gcells.back().cy = (int)cy;
                gcells.back().v.push_back(f);
            } else {
                gcells[it->second].v.push_back(f);
            }
        }
        double sz = size;
        double rad[3] = {PARAMS[0][5] * sz, PARAMS[1][5] * sz, PARAMS[2][5] * 1.0};
        double mr = std::max(rad[0], std::max(rad[1], rad[2]));
        double far_ = mr + mr;
        double far2 = far_ * far_;
        for (size_t ci = 0; ci < gcells.size(); ci++) {
            int cx = gcells[ci].cx, cy = gcells[ci].cy;
            for (const auto& o : NEIGH) {
                int ox = o[0], oy = o[1];
                int ncx = cx + ox, ncy = cy + oy;
                uint64_t key = ((uint64_t)(uint32_t)(int32_t)ncx << 32) | (uint32_t)(int32_t)ncy;
                auto it = grid_idx.find(key);
                if (it == grid_idx.end()) continue;
                bool same = ox == 0 && oy == 0;
                const std::vector<GFlake*>& lst = gcells[ci].v;
                const std::vector<GFlake*>& other = gcells[it->second].v;
                for (size_t i = 0; i < lst.size(); i++) {
                    GFlake* a = lst[i];
                    double ax = a->x, ay = a->y;
                    int ka = a->kind;
                    for (size_t j = same ? i + 1 : 0; j < other.size(); j++) {
                        GFlake* b = other[j];
                        double dx = b->x - ax, dy = b->y - ay;
                        double d2 = dx * dx + dy * dy;
                        if (d2 >= far2) continue;
                        double rr = rad[ka] + rad[b->kind];
                        if (d2 >= rr * rr || d2 < 1e-6) continue;
                        double d = std::sqrt(d2);
                        double nx = dx / d, ny = dy / d;
                        double push = (rr - d) * 0.5;
                        a->x -= nx * push;
                        a->y -= ny * push;
                        b->x += nx * push;
                        b->y += ny * push;
                        ax = a->x; ay = a->y;
                        double rv = (b->vx - a->vx) * nx + (b->vy - a->vy) * ny;
                        if (rv < 0) {
                            double imp = -rv * 0.45;
                            a->vx -= nx * imp;
                            a->vy -= ny * imp;
                            b->vx += nx * imp;
                            b->vy += ny * imp;
                        }
                    }
                }
            }
        }
    }

    // 렌더링용 스냅샷: 깊이 = 장식 윗면의 눈이면 그 장식 앞, 아니면 land_y
    double depth_of(const GFlake& f) const {
        if (f.rest && 0 <= f.surf && f.surf < (int)obstacles.size()) return obstacles[(size_t)f.surf].ay + 0.5;
        return land_y(f.x, f.lane);
    }

private:
    struct GCell { int cx = 0, cy = 0; std::vector<GFlake*> v; };
    std::vector<GFlake*> active;
    std::unordered_map<uint64_t, size_t> grid_idx;
    std::vector<GCell> gcells;
};

}  // namespace cw
