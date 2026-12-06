// 데스크톱 눈 물리 코어 (snow/physics.py + matter.py + melt.py + bodies.py 의 C++ 이식).
// 수식·상수·연산 순서·난수 소비 순서를 원본 Python 과 같게 유지한다 (같은 시드 -> 같은 궤적을 목표로 한다).
// 표면/눈더미는 Python 쪽 키 대신 정수 id 로 구분한다 (id < 0: 바닥(ground, 모니터 번호 = -id-1), id > 0: 창 표면).
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "pyrandom.hpp"

namespace cw {

constexpr double INF = std::numeric_limits<double>::infinity();
constexpr double BUCKET = 64.0;
constexpr double EDGE_CAP = 3.0;
constexpr double GRAVITY = 1500.0;
constexpr size_t RESERVOIR_MAX = 3000;
constexpr double RESERVOIR_BIN = 24.0;
constexpr double FLUSH_BUDGET = 0.0015;
constexpr double MERGE_MAX = 8.0;
constexpr size_t MAX_PARCELS = 4000;
constexpr int MISS_GRACE = 2;
constexpr double MELT_TICK = 0.25;
constexpr double REF_AREA = 1920.0 * 1080.0;
constexpr double SLOPE = 1.5;
constexpr double V140_CAP_BASE = 2.0, V140_CAP_SPAN = 14.0, CAP_SCALE = 2.0;
constexpr double WIND_MAX_PX = 520.0;
constexpr double TIER_WEIGHTS[4] = {0.50, 0.30, 0.15, 0.05};
constexpr double TEMP_GRAVITY = 500.0, TEMP_DRAG = 0.8, TEMP_GRACE = 0.25;
constexpr int TEMP_MAX = 700;
constexpr int MAX_PILE_CELLS = 2000000;      // 눈더미 한 개의 열 수 상한 (정상 사용은 수천 개). 넘으면 예외 -> Python 쪽 오류 처리로 넘어간다

inline void need_finite(double v, const char* what) {
    if (!std::isfinite(v)) throw std::invalid_argument(std::string("non-finite value: ") + what);
}
inline int checked_cols(int n) {
    if (n > MAX_PILE_CELLS) throw std::length_error("pile too wide");
    return n < 1 ? 1 : n;
}

struct TierParam { double lo, hi, drag, amount; int cols; };
constexpr TierParam TIER_PARAMS[5] = {
    {0, 0, 0, 0, 0},
    {45.0, 75.0, 2.6, 0.5, 1},
    {70.0, 100.0, 1.9, 1.0, 2},
    {95.0, 130.0, 1.4, 2.0, 3},
    {120.0, 160.0, 1.0, 3.6, 4},
};

inline double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

struct Flake {
    double x = 0, y = 0, vx = 0, vy = 0;
    int tier = 1;
    double drag = 2.0, term = 60.0, phase = 0, freq = 0, sway = 0, spin = 0, angle = 0;
    int alpha = 2;
    bool collide = true;
    double amount = 0.5;
    int cols = 1;
    bool temp = false;
    double age = 0.0;
    double carry = 0.0;
};
using FlakeP = std::shared_ptr<Flake>;

struct Spill { int side; double amount; };

struct Pile {
    int id;
    double left, top, cell;
    std::vector<double> cells;
    std::vector<std::pair<double, double>> segments;
    bool closed = false;
    double wvx = 0, wvy = 0, t_prev = 0, rem = 0;
    int miss = 0;
    double peak = 0;
    double maxh = INF;
    double phase;

    Pile(int id_, double left_, double top_, double width, double cell_)
        : id(id_), left(left_), top(top_), cell(cell_) {
        int n = checked_cols(ifloordiv(width, cell_));
        cells.assign((size_t)n, 0.0);
        phase = pile_phase(left_, top_);
    }
    double right() const { return left + (double)cells.size() * cell; }
    bool visible_at(double x) const {
        for (const auto& s : segments)
            if (s.first <= x && x < s.second) return true;
        return false;
    }
};

struct Params {
    double enabled = 1, amount = 220, speed = 1.0, size = 1.0, accumulate = 50, melt = 25, accumulate_rate = 50,
           max_height = 100, wrap = 1, wind_dir = 90, wind_strength = 15, max_particles = 1500, blizzard = 0.0,
           gust_on = 0, gust_strength = 0.7, gust_interval = 25.0, temperature = 0.0, cursor_on = 0,
           cursor_strength = 0.6, cursor_radius = 120.0, cursor_gain = 0.5, flake_react = 0.6, pile_react = 0.6,
           inertia = 0.6, friction = 0.5, collision = 0.5, swirl = 0.5, chain = 0.5, spread = 0.5, win_slip = 0.5,
           win_fall = 0.5, cell = 3;
};

struct Rect { double left = 0, top = 0, right = 1920, bottom = 1080; double width() const { return right - left; } double height() const { return bottom - top; } };

struct SurfIn { int id; double left, top, right; std::vector<std::pair<double, double>> segs; };
struct Surf { int id; double left, top, right; };

class SnowCore {
public:
    Params P;
    Rect bounds;
    PyRandom rng;

    // ---- 상태
    std::vector<Flake> flakes;
    std::vector<FlakeP> parcels;
    struct Res { double x, y, vx, vy, m; };
    std::vector<Res> reservoir;
    std::vector<std::unique_ptr<Pile>> piles;                 // 삽입 순서 유지 (Python dict 와 같다)
    std::unordered_map<int, Pile*> pile_by_id;
    std::vector<Surf> surfaces;                                // 삽입 순서 유지
    std::vector<std::pair<double, double>> monitors_flat;      // (l,t,r,b) 4개씩
    std::vector<double> monitors;                              // l,t,r,b 반복
    std::vector<double> floors;                                // NaN = None
    double mass_added = 0, mass_melted = 0, mass_lost = 0, mass_ext = 0;
    double t_ = 0, melt_acc = 0;
    bool eff_set = false;
    double eff_wind = 0, wx_now = 0, maxpx = 0, pvx = 0, pvy = 0, cvx = 0, cvy = 0, omega = 0, cur_ang = 0;
    bool has_cur_ang = false, has_cur = false;
    double cur_x = 0, cur_y = 0;
    int ntemp = 0;
    struct Gust { bool active = false; double t0 = 0, dur = 0, amp = 0, ux = 0, uy = 0; } gust;
    bool gust_next_set = false;
    double gust_next = 0;
    std::vector<std::pair<double, double>> gust_events;
    double perf[5] = {0, 0, 0, 0, 0};
    double pstat[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    long long version = 1;          // 데이터가 바뀔 때마다 증가 (Python 쪽 캐시 무효화용)
    long long struct_version = 1;   // 눈더미 목록이 바뀔 때마다 증가
    std::map<std::pair<double, double>, FlakeP> spawned;

    // 충돌 버킷
    long long bk_min = 0;
    std::vector<std::vector<Pile*>> bk;
    bool has_buckets = false;

    explicit SnowCore(uint64_t seed) : rng(seed) { sync_ground(); }

    // ------------------------------------------------------------------ 설정
    void set_param(const std::string& name, double v) {
        double* p = param_ptr(name);
        if (!p) throw std::invalid_argument(name);
        need_finite(v, name.c_str());
        *p = v;
    }
    double* param_ptr(const std::string& n) {
#define PP(f) if (n == #f) return &P.f;
        PP(enabled) PP(amount) PP(speed) PP(size) PP(accumulate) PP(melt) PP(accumulate_rate) PP(max_height) PP(wrap)
        PP(wind_dir) PP(wind_strength) PP(max_particles) PP(blizzard) PP(gust_on) PP(gust_strength) PP(gust_interval)
        PP(temperature) PP(cursor_on) PP(cursor_strength) PP(cursor_radius) PP(cursor_gain) PP(flake_react)
        PP(pile_react) PP(inertia) PP(friction) PP(collision) PP(swirl) PP(chain) PP(spread) PP(win_slip) PP(win_fall)
        PP(cell)
#undef PP
        return nullptr;
    }
    void configure_done() { fit_count(); rebuild_buckets(); ++version; }

    void set_bounds(double l, double t, double r, double b) {
        need_finite(l, "bounds"); need_finite(t, "bounds"); need_finite(r, "bounds"); need_finite(b, "bounds");
        bounds.left = l; bounds.top = t; bounds.right = r; bounds.bottom = b;
        if (monitors.empty()) sync_ground();
        fit_count();
        ++version;
    }

    double max_cells() const {
        return (V140_CAP_BASE + P.accumulate / 100.0 * V140_CAP_SPAN) * CAP_SCALE * (P.max_height / 100.0);
    }

    int target_count() const {
        if (!(P.enabled != 0.0)) return 0;
        double area = std::max(1.0, bounds.width() * bounds.height());
        double base = P.amount;
        if (P.blizzard > 0) base = std::max(base, 150.0) * (1.0 + 1.3 * P.blizzard);
        long long v = toll(base * area / REF_AREA);
        long long cap = toll(P.max_particles);
        long long r = std::min(cap, v);
        return (int)std::max(0LL, r);
    }

    // ------------------------------------------------------------------ 바람
    void wind_vector(double& wx, double& wy) const {
        double th = P.wind_dir * (PI / 180.0);
        double s = P.wind_strength / 100.0;
        double mag = s * WIND_MAX_PX;
        wx = std::sin(th) * mag;
        wy = -std::cos(th) * mag * 0.6;
    }
    static void dir_vec(double deg, double& ux, double& uy) {
        double th = deg * (PI / 180.0);
        ux = std::sin(th);
        uy = -std::cos(th) * 0.6;
    }

    double trigger_gust(bool has_strength, double strength, bool has_dir, double direction) {
        double amp = has_strength ? strength : P.gust_strength * rng.uniform(0.85, 1.1);
        amp = std::max(0.05, std::min(1.0, amp));
        if (!has_dir) direction = P.wind_dir + rng.uniform(-35, 35);
        double ux, uy;
        dir_vec(direction, ux, uy);
        double dur = rng.uniform(2.2, 3.6) * (0.8 + 0.5 * amp);
        gust.active = true; gust.t0 = t_; gust.dur = dur; gust.amp = amp; gust.ux = ux; gust.uy = uy;
        gust_events.emplace_back(amp, direction);
        return amp;
    }
    double gust_envelope() {
        if (!gust.active) return 0.0;
        double u = (t_ - gust.t0) / gust.dur;
        if (u >= 1.0) { gust.active = false; return 0.0; }
        double s = std::sin(PI * std::pow(u, 0.6));
        return std::pow(s, 2.0) * gust.amp;
    }

    // ------------------------------------------------------------------ 눈송이
    Flake new_flake(bool anywhere) {
        Flake f;
        double x = rng.random();
        double pick = rng.random();
        double acc = 0.0;
        int tier = 1;
        for (int i = 0; i < 4; i++) {
            acc += TIER_WEIGHTS[i];
            if (pick <= acc) { tier = i + 1; break; }
        }
        const TierParam& tp = TIER_PARAMS[tier];
        f.tier = tier;
        f.term = rng.uniform(tp.lo, tp.hi);
        f.drag = tp.drag * rng.uniform(0.85, 1.15);
        f.amount = tp.amount;
        f.cols = tp.cols;
        f.alpha = tier == 1 ? 0 : (tier == 2 ? 1 : 2);
        f.collide = tier > 1 ? true : (rng.random() < 0.3);
        f.phase = rng.uniform(0, TAU);
        f.freq = rng.uniform(0.6, 1.8);
        f.sway = rng.uniform(8, 26) / (0.6 + 0.4 * tier);
        f.spin = rng.uniform(-2.2, 2.2) / (0.5 + 0.5 * tier);
        f.angle = rng.uniform(0, TAU);
        const Rect& b = bounds;
        f.x = b.left + x * b.width();
        f.y = anywhere ? rng.uniform(b.top, b.bottom) : b.top - rng.uniform(4, 60);
        f.vy = f.term * 0.8;
        f.vx = 0.0;
        return f;
    }

    void fit_count() {
        int target = target_count();
        int normal = 0;
        for (const auto& f : flakes) if (!f.temp) normal++;
        while (normal < target) { flakes.push_back(new_flake(true)); normal++; }
        if (normal > target) {
            int drop = normal - target;
            std::vector<Flake> keep;
            keep.reserve(flakes.size());
            for (size_t i = flakes.size(); i-- > 0;) {
                if (drop > 0 && !flakes[i].temp) { drop--; continue; }
                keep.push_back(flakes[i]);
            }
            std::reverse(keep.begin(), keep.end());
            flakes.swap(keep);
        }
    }

    void reset() {
        ++version; ++struct_version;
        flakes.clear();
        piles.clear(); pile_by_id.clear();
        parcels.clear(); reservoir.clear();
        mass_added = mass_ext; mass_melted = 0.0; mass_lost = 0.0;
        std::vector<Surf> old = surfaces;
        for (const auto& s : old) {
            if (s.id < 0) {
                erase_surface(s.id);
            } else {
                add_pile(new Pile(s.id, s.left, s.top, s.right - s.left, P.cell));
            }
        }
        sync_ground();
        fit_count();
    }

    void clear_piles() {
        ++version;
        for (auto& p : piles) std::fill(p->cells.begin(), p->cells.end(), 0.0);
        parcels.clear(); reservoir.clear();
        mass_added = mass_ext; mass_melted = 0.0; mass_lost = 0.0;
    }

    // ------------------------------------------------------------------ 눈더미/표면 컨테이너
    Pile* find_pile(int id) const {
        auto it = pile_by_id.find(id);
        return it == pile_by_id.end() ? nullptr : it->second;
    }
    Pile* add_pile(Pile* p) {
        ++struct_version;
        auto it = pile_by_id.find(p->id);
        if (it != pile_by_id.end()) {                       // 같은 키로 다시 넣으면 dict 처럼 자리는 그대로, 값만 교체
            for (auto& u : piles) if (u->id == p->id) { u.reset(p); break; }
            it->second = p;
            return p;
        }
        piles.emplace_back(p);
        pile_by_id[p->id] = p;
        return p;
    }
    std::unique_ptr<Pile> take_pile(int id) {
        ++struct_version;
        for (size_t i = 0; i < piles.size(); i++) {
            if (piles[i]->id == id) {
                std::unique_ptr<Pile> out = std::move(piles[i]);
                piles.erase(piles.begin() + (long)i);
                pile_by_id.erase(id);
                return out;
            }
        }
        return nullptr;
    }
    Surf* find_surface(int id) {
        for (auto& s : surfaces) if (s.id == id) return &s;
        return nullptr;
    }
    void erase_surface(int id) {
        for (size_t i = 0; i < surfaces.size(); i++)
            if (surfaces[i].id == id) { surfaces.erase(surfaces.begin() + (long)i); return; }
    }
    void upsert_surface(int id, double l, double t, double r) {
        Surf* s = find_surface(id);
        if (s) { s->left = l; s->top = t; s->right = r; }
        else surfaces.push_back({id, l, t, r});
    }

    void rebuild_buckets() {
        double cap = max_cells();
        for (auto& p : piles) p->maxh = cap;
        bk.clear();
        has_buckets = false;
        if (P.accumulate <= 0) return;
        long long lo = 0, hi = -1;
        bool first = true;
        for (const auto& s : surfaces) {
            long long k = llfloordiv(s.top, BUCKET);
            if (first) { lo = hi = k; first = false; }
            else { lo = std::min(lo, k); hi = std::max(hi, k); }
        }
        if (first) return;
        bk_min = lo;
        bk.assign((size_t)(hi - lo + 1), {});
        for (const auto& s : surfaces) {
            Pile* p = find_pile(s.id);
            if (!p) continue;
            long long k = llfloordiv(s.top, BUCKET);
            bk[(size_t)(k - lo)].push_back(p);
        }
        has_buckets = true;
    }
    const std::vector<Pile*>* bucket_at(long long k) const {
        if (!has_buckets) return nullptr;
        long long i = k - bk_min;
        if (i < 0 || i >= (long long)bk.size()) return nullptr;
        const auto& v = bk[(size_t)i];
        return v.empty() ? nullptr : &v;
    }

    // ------------------------------------------------------------------ 질량 장부
    double total_mass() const {
        double m = 0.0;
        for (const auto& p : piles) { double s = 0.0; for (double c : p->cells) s += c; m += s; }
        for (const auto& f : parcels) m += f->carry;
        for (const auto& r : reservoir) m += r.m;
        return m;
    }
    double mass_balance() const { return total_mass() + mass_ext - (mass_added - mass_melted - mass_lost); }

    void refresh_peaks() {
        double mx = 0.0;
        for (auto& p : piles) {
            double pk = 0.0;
            if (!p->cells.empty()) pk = *std::max_element(p->cells.begin(), p->cells.end());
            p->peak = pk;
            if (pk > mx) mx = pk;
        }
        maxpx = std::max(mx, max_cells()) * P.cell;
    }

    // ------------------------------------------------------------------ 더미 규칙 (v1.4.0)
    void relax(Pile& pile, int start, bool use_maxh, double maxh_in, int limit, std::vector<Spill>& spill) {
        double maxh = use_maxh ? maxh_in : pile.maxh;
        std::vector<double>& h = pile.cells;
        int n = (int)h.size();
        std::vector<int>& stack = relax_stack_;        // 호출마다 새로 할당하지 않는다 (relax 는 재진입하지 않는다)
        stack.clear();
        stack.push_back(start);
        int it = 0;
        while (!stack.empty() && it < limit) {
            it++;
            int i = stack.back(); stack.pop_back();
            if (i < 0 || i >= n) continue;
            if (h[i] > maxh) {
                spill.push_back({0, h[i] - maxh});
                h[i] = maxh;
            }
            for (int d = -1; d <= 1; d += 2) {
                int j = i + d;
                if (0 <= j && j < n) {
                    double diff = h[i] - h[j];
                    if (diff > SLOPE) {
                        double m = (diff - SLOPE) * 0.5;
                        h[i] -= m;
                        h[j] += m;
                        stack.push_back(j);
                    }
                } else if (h[i] > EDGE_CAP && !pile.closed) {
                    spill.push_back({d, h[i] - EDGE_CAP});
                    h[i] = EDGE_CAP;
                }
            }
        }
    }

    // ------------------------------------------------------------------ 덩어리
    static int tier_of_mass(double m) { return m < 0.5 ? 1 : (m < 1.2 ? 2 : (m < 3.0 ? 3 : 4)); }

    void emit_parcel(double x, double y, double vx, double vy, double mass, bool merge = false) {
        if (mass <= 1e-9) return;
        if (merge) {
            auto it = spawned.find({x, y});
            if (it != spawned.end()) {
                Flake* g = it->second.get();
                if (g->x == x && g->y == y && g->carry + mass <= MERGE_MAX) {
                    g->carry += mass;
                    g->tier = g->carry < 0.5 ? 1 : (g->carry < 1.2 ? 2 : (g->carry < 3.0 ? 3 : 4));
                    return;
                }
            }
            if (spawned.size() > 256) spawned.clear();
        }
        if (parcels.size() >= MAX_PARCELS) {
            reservoir.push_back({x, y, vx, vy, mass});
            if (reservoir.size() > RESERVOIR_MAX * 2) compact_reservoir();
            return;
        }
        auto f = std::make_shared<Flake>();
        f->carry = mass;
        f->x = x; f->y = y; f->vx = vx; f->vy = vy;
        f->collide = true;
        f->spin = rng.uniform(-6.0, 6.0);
        f->angle = rng.uniform(0.0, TAU);
        f->tier = tier_of_mass(mass);
        parcels.push_back(f);
        if (merge) spawned[{x, y}] = f;
    }

    void compact_reservoir() {
        struct B { double x, y, vx, vy, m; };
        std::vector<B> bins;
        std::unordered_map<long long, size_t> idx;
        for (const auto& r : reservoir) {
            long long k = llfloordiv(r.x, RESERVOIR_BIN);
            auto it = idx.find(k);
            if (it == idx.end()) {
                idx[k] = bins.size();
                bins.push_back({r.x * r.m, r.y * r.m, r.vx * r.m, r.vy * r.m, r.m});
            } else {
                B& b = bins[it->second];
                b.x += r.x * r.m; b.y += r.y * r.m; b.vx += r.vx * r.m; b.vy += r.vy * r.m; b.m += r.m;
            }
        }
        reservoir.clear();
        for (const auto& b : bins)
            if (b.m > 0.0) reservoir.push_back({b.x / b.m, b.y / b.m, b.vx / b.m, b.vy / b.m, b.m});
    }

    int flush_reservoir() {
        double deadline = now_s() + FLUSH_BUDGET;
        int n = 0;
        while (!reservoir.empty() && parcels.size() < MAX_PARCELS && n < 60) {
            Res r = reservoir.back(); reservoir.pop_back();
            emit_parcel(r.x, r.y, r.vx, r.vy, r.m);
            n++;
            if (!(n & 7) && now_s() > deadline) break;
        }
        return n;
    }

    void spill_to_parcels(Pile& pile, const std::vector<Spill>& spill) {
        double cell = pile.cell;
        for (const auto& sp : spill) {
            int side = sp.side;
            double amount = sp.amount;
            if (amount <= 1e-9) continue;
            if (side == 0) {
                if (pile.closed || amount < 0.3) { mass_lost += amount; continue; }
                side = rng.random() < 0.5 ? -1 : 1;
            }
            double x = side < 0 ? pile.left - cell * 0.5 : pile.right() + cell * 0.5;
            emit_parcel(x, pile.top - EDGE_CAP * cell, side * 40.0 + pile.wvx * 0.5, 20.0 + rng.uniform(0, 30), amount, true);
        }
    }

    void deposit(Pile& pile, int c, double mass, int cols) {
        int n = (int)pile.cells.size();
        cols = std::max(1, cols);
        int c0 = c - (cols - 1) / 2;
        double per = mass / cols;
        std::vector<int> idx;
        for (int i = c0; i < c0 + cols; i++) {
            int j = i < 0 ? 0 : (i >= n ? n - 1 : i);
            pile.cells[(size_t)j] += per;
            idx.push_back(j);
        }
        std::vector<Spill> spill;
        for (int j : idx) relax(pile, j, false, 0.0, 40, spill);
        if (!spill.empty()) spill_to_parcels(pile, spill);
    }

    // ------------------------------------------------------------------ 덩어리 비행 / 착지
    Pile* probe(double x, double y0, double y1, int& col_out) {
        if (!has_buckets) return nullptr;
        long long a = llfloordiv(y0, BUCKET), b = llfloordiv(y1 + maxpx, BUCKET);
        for (long long k = a; k <= b; k++) {
            const auto* keys = bucket_at(k);
            if (!keys) continue;
            for (Pile* pile : *keys) {
                int c = ifloordiv(x - pile->left, pile->cell);
                if (c < 0 || c >= (int)pile->cells.size() || !pile->visible_at(x)) continue;
                double top = pile->top - pile->cells[(size_t)c] * pile->cell;
                if (y0 <= top && top <= y1) { col_out = c; return pile; }
            }
        }
        return nullptr;
    }

    void step_parcels(double dt, double wx, double wy) {
        (void)wy;
        double t0 = now_s();
        size_t nres = reservoir.size();
        int nflush = nres ? flush_reservoir() : 0;
        double t1 = now_s();
        if (parcels.empty()) {
            pstat[0] = (t1 - t0) * 1000.0; pstat[1] = 0; pstat[2] = 0; pstat[3] = 0; pstat[4] = 0;
            pstat[5] = (double)nres; pstat[6] = nflush; pstat[7] = 0; pstat[8] = 0;
            return;
        }
        const Rect& b = bounds;
        std::vector<FlakeP> keep;
        double air = std::exp(-0.12 * dt);
        std::vector<FlakeP> cur;
        cur.swap(parcels);                       // parcels 는 이제 '이번 프레임에 새로 생긴 덩어리' (fresh)
        size_t n0 = cur.size();
        keep.reserve(n0);
        double t_imp = 0, t_land = 0;
        int nimp = 0, nland = 0;
        for (auto& fp : cur) {
            Flake& f = *fp;
            double m = f.carry;
            double wf = 1.0 / (1.0 + m * 1.5);
            f.vx += (wx * wf - f.vx) * (1.0 - std::exp(-0.9 * wf * dt));
            f.vx *= air;
            f.vy += GRAVITY * dt;
            if (f.vy > 2600.0) f.vy = 2600.0;
            double py = f.y;
            f.x += f.vx * dt;
            f.y += f.vy * dt;
            f.angle += f.spin * dt;
            if (f.x < b.left) { f.x = b.left; f.vx = std::fabs(f.vx) * 0.25; }
            else if (f.x > b.right) { f.x = b.right; f.vx = -std::fabs(f.vx) * 0.25; }
            if (f.vy > 0) {
                int col = 0;
                Pile* hit = probe(f.x, py, f.y, col);
                if (hit) {
                    double ta = now_s();
                    impact(*hit, col, f);
                    t_imp += now_s() - ta;
                    nimp++;
                    continue;
                }
                if (f.y >= floor_at(f.x) + 4) {
                    double ta = now_s();
                    land_on_ground(f);
                    t_land += now_s() - ta;
                    nland++;
                    continue;
                }
            }
            keep.push_back(fp);
        }
        keep.insert(keep.end(), parcels.begin(), parcels.end());
        parcels.swap(keep);
        double t2 = now_s();
        pstat[0] = (t1 - t0) * 1000.0; pstat[1] = (t2 - t1 - t_imp - t_land) * 1000.0; pstat[2] = t_imp * 1000.0;
        pstat[3] = t_land * 1000.0; pstat[4] = (double)n0; pstat[5] = (double)nres; pstat[6] = nflush;
        pstat[7] = nimp; pstat[8] = nland;
    }

    void land_on_ground(Flake& f) {
        sync_ground_if_needed();
        Pile* best = nullptr;
        double bd = INF;
        for (auto& pp : piles) {
            Pile* pile = pp.get();
            if (pile->id >= 0) continue;
            if (pile->left <= f.x && f.x <= pile->right()) { best = pile; bd = 0.0; break; }
            double d = std::min(std::fabs(f.x - pile->left), std::fabs(f.x - pile->right()));
            if (d < bd) { best = pile; bd = d; }
        }
        if (!best) {
            reservoir.push_back({f.x, floor_at(f.x) - 8.0, 0.0, 0.0, f.carry});
            return;
        }
        int c = ifloordiv(f.x - best->left, best->cell);
        c = std::max(0, std::min((int)best->cells.size() - 1, c));
        impact(*best, c, f);
    }

    void impact(Pile& pile, int c, Flake& f) {
        double m = f.carry;
        int cols = std::max(1, std::min(9, toi(std::sqrt(m) * 1.6) + 1));
        deposit(pile, c, m, cols);
    }

    // ------------------------------------------------------------------ 커서
    void set_cursor(bool has_pos, double px, double py, double dt) {
        if (has_pos) { need_finite(px, "cursor"); need_finite(py, "cursor"); }
        if (!std::isfinite(dt)) dt = 0.0;
        ++version;
        if (!has_pos || !(P.cursor_on != 0.0)) {
            has_cur = false;
            cvx = cvy = 0.0;
            pvx = pvy = 0.0;
            has_cur_ang = false;
            omega *= 0.8;
            return;
        }
        if (has_cur && dt > 1e-4) {
            double nvx = (px - cur_x) / dt;
            double nvy = (py - cur_y) / dt;
            double psp = std::hypot(nvx, nvy);
            if (psp > 6000.0) { nvx = nvx * 6000.0 / psp; nvy = nvy * 6000.0 / psp; }
            pvx += (nvx - pvx) * 0.6;
            pvy += (nvy - pvy) * 0.6;
            double ivx = (px - cur_x) / dt;
            double ivy = (py - cur_y) / dt;
            double lim = 6000.0;
            ivx = std::max(-lim, std::min(lim, ivx));
            ivy = std::max(-lim, std::min(lim, ivy));
            double k = std::min(1.0, dt * 14.0);
            cvx += (ivx - cvx) * k;
            cvy += (ivy - cvy) * k;
            double sp = std::hypot(cvx, cvy);
            if (sp > 150.0) {
                double ang = std::atan2(cvy, cvx);
                if (has_cur_ang) {
                    double d = pymod(ang - cur_ang + PI, TAU) - PI;
                    double turn = std::max(-1.0, std::min(1.0, d / dt / 6.0));
                    omega += (turn - omega) * std::min(1.0, dt * 6.0);
                }
                cur_ang = ang;
                has_cur_ang = true;
            } else {
                has_cur_ang = false;
                omega *= std::max(0.0, 1.0 - dt * 4.0);
            }
        }
        has_cur = true;
        cur_x = px; cur_y = py;
    }

    void push_one(Flake& f, bool heavy, double cx, double cy, double r, double r2, double k, double swirl, double speed,
                  double ax, double ay) {
        double dx = f.x - cx;
        double dy = f.y - cy;
        double d2 = dx * dx + dy * dy;
        if (d2 > r2) return;
        double d = std::sqrt(d2) + 1e-6;
        double fall = 1.0 - d / r;
        double inv_m = heavy ? 1.0 / (1.0 + f.carry * 2.0) : 1.0 / (0.6 + 0.4 * f.tier);
        double push = k * fall * fall * inv_m;
        double rs = speed * 0.25;
        double tan = swirl * speed * 0.5;
        f.vx += (ax + dx / d * rs - dy / d * tan) * push;
        f.vy += (ay + dy / d * rs + dx / d * tan) * push;
        f.spin += (cvx * 0.01 + swirl * 4.0) * push;
        if (f.vx > 3200.0) f.vx = 3200.0; else if (f.vx < -3200.0) f.vx = -3200.0;
        if (f.vy > 3200.0) f.vy = 3200.0; else if (f.vy < -3200.0) f.vy = -3200.0;
    }

    void cursor_push(double dt) {
        double cx = cur_x, cy = cur_y;
        double speed = std::hypot(cvx, cvy);
        double r = P.cursor_radius;
        if (speed < 40.0 && std::fabs(omega) < 0.05) return;
        double r2 = r * r;
        double gain = 1.0 + P.cursor_gain * 2.0 * std::min(speed, 3000.0) / 1000.0;
        double k = P.cursor_strength * P.flake_react * 1.7 * std::min(1.0, dt * 10.0) * gain;
        if (k <= 0.0) return;
        double swirl = P.swirl * std::max(-1.0, std::min(1.0, omega * 2.0));
        double ax = cvx * 0.9, ay = cvy * 0.9;
        for (auto& f : flakes) push_one(f, false, cx, cy, r, r2, k, swirl, speed, ax, ay);
        for (auto& f : parcels) push_one(*f, true, cx, cy, r, r2, k, swirl, speed, ax, ay);
    }

    bool spawn_temp(double x, double y, double vx, double vy, int tier) {
        if (ntemp >= TEMP_MAX) return false;
        ntemp++;
        Flake f = new_flake(false);
        f.tier = tier;
        f.alpha = tier == 2 ? 1 : 0;
        f.collide = true;
        f.temp = true;
        f.x = x; f.y = y; f.vx = vx; f.vy = vy;
        flakes.push_back(f);
        return true;
    }
    int choice4() {  // rng.choice((1, 2, 2, 3))
        static const int c[4] = {1, 2, 2, 3};
        return c[rng.randbelow(4)];
    }
    int choice3() {  // rng.choice((1, 2, 2))
        static const int c[3] = {1, 2, 2};
        return c[rng.randbelow(3)];
    }

    void cursor_plow(double dt) {
        if (piles.empty()) return;
        double cvx_ = pvx, cvy_ = pvy;
        double speed = std::hypot(cvx_, cvy_);
        if (speed < 60.0) return;
        double cx = cur_x, cy = cur_y;
        double r = P.cursor_radius;
        double k = std::min(1.0, dt * 10.0);
        double strength = P.cursor_strength;
        double sf = std::min(speed, 3000.0) / 1000.0;
        int sgn = cvx_ >= 0 ? 1 : -1;
        double maxh = max_cells();
        double maxpx_ = maxh * P.cell;
        int spawned_n = 0;
        std::vector<Spill> spill;
        for (size_t pi = 0; pi < piles.size(); pi++) {
            Pile& pile = *piles[pi];
            if (cx < pile.left - r || cx > pile.right() + r || cy < pile.top - maxpx_ - r || cy > pile.top + r) continue;
            double cell = pile.cell;
            std::vector<double>& cells = pile.cells;
            int n = (int)cells.size();
            int c0 = std::max(0, ifloordiv(cx - r - pile.left, cell));
            int c1 = std::min(n - 1, ifloordiv(cx + r - pile.left, cell));
            for (int i = c0; i <= c1; i++) {
                double h = cells[(size_t)i];
                if (h < 0.3) continue;
                double x = pile.left + i * cell + cell * 0.5;
                if (!pile.visible_at(x)) continue;
                double ytop = pile.top - h * cell;
                double dx = x - cx, dy = (ytop + h * cell * 0.5) - cy;
                double d = std::hypot(dx, dy);
                if (d > r) continue;
                double fall = std::pow(1.0 - d / r, 2.0);
                double take = std::min(h, fall * strength * (0.6 + 0.8 * sf) * k * 3.0);
                if (take < 0.05) continue;
                cells[(size_t)i] = h - take;
                double rest = take;
                if (rng.random() < 0.6) {
                    int j = i + sgn * rng.randint(1, 3);
                    if (0 <= j && j < n) {
                        cells[(size_t)j] += take * 0.5;
                        rest -= take * 0.5;
                        spill.clear();
                        relax(pile, j, true, maxh, 10, spill);
                        if (!spill.empty()) spill_to_parcels(pile, spill);
                    }
                }
                mass_lost += rest;
                if (rest > 0.2 && spawned_n < 14) {
                    double ux, uy;
                    if (d > 0.5) { ux = dx / d; uy = dy / d; } else { ux = 0.0; uy = -1.0; }
                    double fvy = std::min(cvy_ * 0.5 + uy * speed * 0.4 - 60.0, -60.0 - 0.12 * speed);
                    double svx = cvx_ * 0.5 + ux * speed * 0.4;
                    int tier = choice3();
                    if (spawn_temp(x, ytop - P.cell, svx, fvy, tier)) spawned_n++;
                    else { cells[(size_t)i] += rest; mass_lost -= rest; }
                }
                spill.clear();
                relax(pile, i, true, maxh, 8, spill);
                if (!spill.empty()) spill_to_parcels(pile, spill);
            }
        }
    }

    // ------------------------------------------------------------------ 소프트 캡 / 착지
    double soft_cap(const Pile& pile, int i, double maxh) const {
        double wave = 0.5 + 0.25 * std::sin(i * 0.05 + pile.phase) + 0.25 * std::sin(i * 0.17 + pile.phase * 1.7);
        double cap = maxh * (0.82 + 0.18 * wave);
        if (!pile.closed) {
            int edge = std::min(i, (int)pile.cells.size() - 1 - i);
            cap = std::min(cap, EDGE_CAP + 0.8 * edge);
        }
        return cap;
    }

    void deposit_soft(Pile& pile, int i, double amount, double maxh, std::vector<Spill>& spill) {
        double h = pile.cells[(size_t)i];
        double cap = soft_cap(pile, i, maxh);
        if (h >= cap) {
            if (h > maxh) relax(pile, i, true, maxh, 60, spill);
            return;
        }
        double add = amount * (1.0 - std::pow(h / cap, 4.0));
        pile.cells[(size_t)i] = h + add;
        mass_added += add;
        relax(pile, i, true, maxh, 60, spill);
    }

    void land(Pile& pile, int c, Flake& f) {
        double rate = (0.5 + P.accumulate / 50.0) * (P.accumulate_rate / 50.0);
        if (P.temperature > 5) rate *= 1.0 - 0.6 * std::min(1.0, (P.temperature - 5.0) / 25.0);
        double wx = wx_now;
        double wn = std::min(1.0, std::fabs(wx) / WIND_MAX_PX);
        rate *= 1.0 - 0.3 * wn;
        double drift = 0.35 * wn;
        double total = f.amount * rate;
        int cols = f.cols;
        double per = total * (1.0 - drift) / cols;
        int n = (int)pile.cells.size();
        int c0 = c - (cols - 1) / 2;
        double maxh = max_cells();
        std::vector<Spill> spill;
        for (int i = c0; i < c0 + cols; i++)
            if (0 <= i && i < n) deposit_soft(pile, i, per, maxh, spill);
        if (drift > 0.0) {
            int j = c + (wx >= 0 ? 1 : -1) * rng.randint(1 + cols / 2, 3 + cols / 2);
            if (0 <= j && j < n) deposit_soft(pile, j, total * drift, maxh, spill);
        }
        std::vector<double>& h = pile.cells;
        int jend = std::min(n - 1, c0 + cols + 2);
        for (int j = std::max(0, c0 - 2); j < jend; j++) {
            double d = h[(size_t)j] - h[(size_t)j + 1];
            if (d > 0.4 || d < -0.4) {
                double m = d * 0.2;
                h[(size_t)j] -= m;
                h[(size_t)j + 1] += m;
            }
        }
        if (!spill.empty()) spill_to_parcels(pile, spill);
    }

    void respawn(Flake& f) {
        const Rect& b = bounds;
        f.x = b.left + rng.random() * b.width();
        f.y = b.top - rng.uniform(2, 50);
        if (!(P.wrap != 0.0)) {
            double wn = std::min(1.0, std::fabs(wx_now) / WIND_MAX_PX);
            if (wn > 0.1 && rng.random() < 0.6 * wn) {
                f.x = wx_now > 0 ? b.left - rng.uniform(2, 50) : b.right + rng.uniform(2, 50);
                f.y = b.top + rng.random() * b.height();
            }
        }
        f.vx = 0.0;
        f.vy = f.term * 0.8;
        f.collide = f.tier > 1 ? true : (rng.random() < 0.3);
    }

    // ------------------------------------------------------------------ 바람에 날림 / 돌풍
    std::vector<Pile*> nonground_piles() {
        std::vector<Pile*> keys;
        for (auto& p : piles) if (p->id >= 0) keys.push_back(p.get());
        return keys;
    }

    void wind_blow(double dt, double wx, double wy) {
        double s = eff_set ? eff_wind : P.wind_strength;
        if (s <= 55 || piles.empty()) return;
        double rate = std::pow((s - 55) / 45.0, 1.5);
        auto keys = nonground_piles();
        if (keys.empty()) return;
        int count = toi(rate * dt * 90 + rng.random());
        double maxh = max_cells();
        std::vector<Spill> spill;
        for (int q = 0; q < count; q++) {
            Pile& pile = *keys[rng.randbelow((uint32_t)keys.size())];
            int n = (int)pile.cells.size();
            if (n == 0) continue;
            int i = rng.randrange(n);
            if (pile.cells[(size_t)i] < 0.6) continue;
            double x = pile.left + i * pile.cell;
            if (!pile.visible_at(x)) continue;
            double take = std::min(pile.cells[(size_t)i], rng.uniform(0.6, 1.4));
            pile.cells[(size_t)i] -= take;
            mass_lost += take;
            spill.clear();
            relax(pile, i, true, maxh, 8, spill);
            if (!spill.empty()) spill_to_parcels(pile, spill);
            if ((double)flakes.size() < P.max_particles * 1.1 + 50) {
                Flake f = new_flake(false);
                int tiers[4] = {1, 2, 2, 3};
                f.tier = tiers[rng.randbelow(4)];
                f.collide = false;
                f.x = x;
                f.y = pile.top - pile.cells[(size_t)i] * pile.cell - P.cell;
                f.vx = wx * 1.2;
                f.vy = -50.0 + wy * 0.3;
                flakes.push_back(f);
            }
        }
    }

    void gust_blow(double dt, double env, double gx, double gy) {
        if (piles.empty()) return;
        auto keys = nonground_piles();
        if (keys.empty()) return;
        int sgn = gx >= 0 ? 1 : -1;
        double maxh = max_cells();
        int count = toi(env * dt * 420 + rng.random());
        std::vector<Spill> spill;
        for (int q = 0; q < count; q++) {
            Pile& pile = *keys[rng.randbelow((uint32_t)keys.size())];
            int n = (int)pile.cells.size();
            if (n == 0) continue;
            int i = rng.randrange(n);
            double h = pile.cells[(size_t)i];
            if (h < 0.4) continue;
            double x = pile.left + i * pile.cell;
            if (!pile.visible_at(x)) continue;
            double take = std::min(h, rng.uniform(0.5, 1.6) * (0.5 + env));
            pile.cells[(size_t)i] -= take;
            if (rng.random() < 0.55) {
                int j = i + sgn * rng.randint(1, 6);
                if (0 <= j && j < n) {
                    pile.cells[(size_t)j] += take * 0.8;
                    mass_lost += take * 0.2;
                    spill.clear();
                    relax(pile, j, true, maxh, 10, spill);
                    if (!spill.empty()) spill_to_parcels(pile, spill);
                    continue;
                }
            }
            mass_lost += take;
            double y = pile.top - pile.cells[(size_t)i] * pile.cell - P.cell;
            double svx = gx * rng.uniform(0.8, 1.3);
            double svy = gy * 0.3 - rng.uniform(20, 90);
            int tier = choice4();
            if (!spawn_temp(x, y, svx, svy, tier)) {
                pile.cells[(size_t)i] += take;
                mass_lost -= take;
            }
        }
    }

    // ------------------------------------------------------------------ 융해
    double melt_rate() const { return melt_rate_for(P.temperature, P.melt); }
    static double melt_rate_for(double temperature, double melt) {
        double cold = std::max(0.0, std::min(1.0, (temperature + 10.0) / 10.0));
        return melt / 100.0 * 0.06 * cold + std::max(0.0, temperature) / 30.0 * 0.10;
    }
    void melt_step(double dt) {
        double base = melt_rate();
        if (base <= 0) return;
        double amount = base * dt;
        double melted = 0.0;
        for (auto& pile : piles) {
            for (double& cv : pile->cells) {
                double v = cv;
                if (v > 0.0) {
                    double nv = v - amount * (0.4 + std::min(v, 6.0) * 0.2);
                    if (nv <= 0.02) nv = 0.0;
                    cv = nv;
                    melted += v - nv;
                }
            }
        }
        if (melted > 0.0) mass_melted += melted;
    }

    // ------------------------------------------------------------------ 한 프레임
    void step(double dt) {
        if (!(P.enabled != 0.0) || dt <= 0 || !std::isfinite(dt)) return;      // NaN/무한대 시간은 무시 (원본은 NaN 이 퍼지지만 네이티브는 안전하게 건너뜀)
        ++version;
        dt = std::min(dt, 0.1);
        ntemp = 0;
        for (const auto& f : flakes) if (f.temp) ntemp++;
        t_ += dt;
        double t = t_;
        const Rect b = bounds;
        double wx, wy;
        wind_vector(wx, wy);
        double gustf = 1.0 + 0.30 * std::sin(t * 0.7) + 0.18 * std::sin(t * 1.9 + 1.3);
        wx *= gustf;
        wy *= gustf;
        double bz = P.blizzard;
        if (bz > 0) {
            double bux, buy;
            dir_vec(P.wind_dir, bux, buy);
            wx += bux * bz * 720.0;
            wy += buy * bz * 720.0;
        }
        if (P.gust_on != 0.0) {
            if (!gust_next_set) {
                gust_next = t + rng.uniform(3.0, std::max(4.0, P.gust_interval));
                gust_next_set = true;
            } else if (t >= gust_next && !gust.active) {
                trigger_gust(false, 0, false, 0);
                double iv = std::max(5.0, P.gust_interval);
                gust_next = t + std::max(iv * 0.4, std::min(iv * 2.5, rng.expovariate(1.0 / iv)));
            }
        }
        double genv = gust_envelope();
        double gx, gy;
        if (genv > 0 && gust.active) {
            double gmag = genv * 1700.0;
            gx = gust.ux * gmag;
            gy = gust.uy * gmag;
            wx += gx;
            wy += gy;
        } else {
            gx = gy = 0.0;
        }
        double eff = std::min(100.0, P.wind_strength + bz * 60.0 + genv * 45.0);
        eff_wind = eff; eff_set = true;
        double sp = P.speed * (1.0 + 1.6 * bz);
        double turb = 70.0 * bz;
        wx_now = wx;
        double w_span = b.width() + 120.0;
        double h_span = b.height() + 120.0;
        bool acc_on = P.accumulate > 0 && has_buckets;
        double _t0 = now_s();
        refresh_peaks();
        double _t1 = now_s();
        double calm = 1.0 - 0.5 * eff / 100.0;
        if (P.cursor_on != 0.0 && has_cur) {
            cursor_push(dt);
            cursor_plow(dt);
        }

        double temp_d = std::exp(-TEMP_DRAG * dt);
        size_t nfl = flakes.size();
        dead_.assign(nfl, 0);
        bool any_dead = false;
        const double mpx = maxpx;
        for (size_t fi = 0; fi < nfl; fi++) {
            Flake& f = flakes[fi];
            if (f.temp) {
                f.age += dt;
                f.vy += TEMP_GRAVITY * dt;
                f.vx = wx + (f.vx - wx) * temp_d;
                f.vy = wy + (f.vy - wy) * temp_d;
            } else {
                double d = std::exp(-f.drag * dt);
                f.vy += f.term * f.drag * sp * dt;
                double tx = wx + std::sin(t * f.freq + f.phase) * f.sway * calm;
                if (turb != 0.0) tx += std::sin(t * f.freq * 3.1 + f.phase * 2.0) * turb;
                f.vx = tx + (f.vx - tx) * d;
                f.vy = wy + (f.vy - wy) * d;
            }
            if (f.vx > 1400.0) f.vx = 1400.0;
            else if (f.vx < -1400.0) f.vx = -1400.0;
            double py = f.y;
            f.x += f.vx * dt;
            f.y += f.vy * dt;
            f.angle += f.spin * dt;

            bool landed = false;
            if (acc_on && f.collide && f.vy > 0 && (!f.temp || f.age > TEMP_GRACE)) {
                long long k0 = llfloordiv(py, BUCKET), k1 = llfloordiv(f.y + mpx, BUCKET);
                for (long long k = k0; k <= k1; k++) {
                    const auto* keys = bucket_at(k);
                    if (!keys) continue;
                    for (Pile* pile : *keys) {
                        int c = ifloordiv(f.x - pile->left, pile->cell);
                        if (c < 0 || c >= (int)pile->cells.size() || !pile->visible_at(f.x)) continue;
                        double top = pile->top - pile->cells[(size_t)c] * pile->cell;
                        if (py <= top && top <= f.y) {
                            land(*pile, c, f);
                            landed = true;
                            break;
                        }
                    }
                    if (landed) break;
                }
            }
            if (landed) {
                if (f.temp) { dead_[fi] = 1; any_dead = true; }
                else respawn(f);
                continue;
            }

            if (f.x < b.left - 60 || f.x > b.right + 60) {
                if (P.wrap != 0.0) {
                    f.x += (f.x < b.left - 60) ? w_span : -w_span;
                } else if (f.temp) {
                    dead_[fi] = 1; any_dead = true;
                    continue;
                } else {
                    respawn(f);
                    continue;
                }
            }
            if (f.y > floor_at(f.x) + 20) {
                if (f.temp) { dead_[fi] = 1; any_dead = true; }
                else respawn(f);
            } else if (f.y < b.top - 80) {
                if (f.temp) { dead_[fi] = 1; any_dead = true; }
                else f.y += h_span;
            }
        }
        if (any_dead) {
            size_t w = 0;
            for (size_t i = 0; i < nfl; i++)
                if (!dead_[i]) { if (w != i) flakes[w] = flakes[i]; w++; }
            flakes.resize(w);
        }
        double _t2 = now_s();
        wind_blow(dt, wx, wy);
        if (genv > 0.05 && gust.active) gust_blow(dt, genv, gx, gy);
        double _t3 = now_s();
        step_parcels(dt, wx, wy);
        double _t4 = now_s();
        melt_acc += dt;
        if (melt_acc >= MELT_TICK) {
            melt_step(melt_acc);
            melt_acc = 0.0;
        }
        double _t5 = now_s();
        perf[0] = (_t1 - _t0) * 1000.0; perf[1] = (_t2 - _t1) * 1000.0; perf[2] = (_t3 - _t2) * 1000.0;
        perf[3] = (_t4 - _t3) * 1000.0; perf[4] = (_t5 - _t4) * 1000.0;
    }

    // ------------------------------------------------------------------ 바닥 / 모니터
    void set_monitors(const std::vector<double>& rects, const std::vector<double>& fl) {
        for (double v : rects) need_finite(v, "monitor");
        for (double v : fl) if (!std::isnan(v)) need_finite(v, "floor");
        for (size_t i = 0; i + 3 < rects.size(); i += 4) checked_cols(ifloordiv(rects[i + 2] - rects[i], P.cell));
        ++version;
        monitors = rects;
        floors = fl;
        sync_ground();
    }
    bool set_floors(const std::vector<double>& fl) {
        for (double v : fl) if (!std::isnan(v)) need_finite(v, "floor");
        if (fl.size() * 4 != monitors.size()) return false;
        bool same = fl.size() == floors.size();
        if (same) {
            for (size_t i = 0; i < fl.size(); i++) {
                bool an = std::isnan(fl[i]), bn = std::isnan(floors[i]);
                if (an != bn || (!an && fl[i] != floors[i])) { same = false; break; }
            }
        }
        if (same) return false;
        ++version;
        floors = fl;
        sync_ground();
        return true;
    }
    double floor_of(size_t i) const {
        if (i < floors.size() && !std::isnan(floors[i])) return floors[i];
        return i * 4 + 3 < monitors.size() ? monitors[i * 4 + 3] : bounds.bottom;
    }
    double floor_at(double x) const {
        size_t nm = monitors.size() / 4;
        if (nm == 0) return bounds.bottom;
        size_t best = 0;
        double bd = INF;
        for (size_t i = 0; i < nm; i++) {
            double l = monitors[i * 4], r = monitors[i * 4 + 2];
            if (l <= x && x < r) return floor_of(i);
            double d = std::min(std::fabs(x - l), std::fabs(x - r));
            if (d < bd) { best = i; bd = d; }
        }
        return floor_of(best);
    }

    void sync_ground_if_needed() {
        for (const auto& p : piles) if (p->id < 0) return;
        sync_ground();
    }

    void sync_ground() {
        ++version;
        std::vector<double> rects = monitors;
        if (rects.empty()) rects = {bounds.left, bounds.top, bounds.right, bounds.bottom};
        size_t nm = rects.size() / 4;
        double cell = P.cell;
        std::vector<int> want;
        for (size_t i = 0; i < nm; i++) {
            double l = rects[i * 4], bt = rects[i * 4 + 3], r = rects[i * 4 + 2];
            if (!monitors.empty()) bt = floor_of(i);
            int id = -(int)i - 1;
            want.push_back(id);
            upsert_surface(id, l, bt, r);
            int n_new = checked_cols(ifloordiv(r - l, cell));
            Pile* pile = find_pile(id);
            if (!pile) {
                pile = add_pile(new Pile(id, l, bt, r - l, cell));
                pile->closed = true;
                pile->t_prev = t_;
            } else {
                if (pile->cell != cell) rescale_pile(*pile);
                if ((size_t)n_new < pile->cells.size()) {
                    double tail = 0.0;
                    for (size_t q = (size_t)n_new; q < pile->cells.size(); q++) tail += pile->cells[q];
                    pile->cells.resize((size_t)n_new);
                    pile->cells.back() += tail;
                } else if ((size_t)n_new > pile->cells.size()) {
                    pile->cells.resize((size_t)n_new, 0.0);
                }
                pile->left = l; pile->top = bt;
            }
            pile->segments.assign(1, {l, r});
        }
        std::vector<int> drop;
        for (const auto& p : piles)
            if (p->id < 0 && std::find(want.begin(), want.end(), p->id) == want.end()) drop.push_back(p->id);
        for (int id : drop) {
            auto p = take_pile(id);
            release_pile(*p);
            erase_surface(id);
        }
        rebuild_buckets();
    }

    void rescale_pile(Pile& pile) {
        double old_cell = pile.cell, new_cell = P.cell;
        if (old_cell == new_cell || pile.cells.empty()) { pile.cell = new_cell; return; }
        double width = (double)pile.cells.size() * old_cell;
        int n = checked_cols(ifloordiv(width, new_cell));
        int on = (int)pile.cells.size();
        double ratio = old_cell / new_cell;
        std::vector<double> nc((size_t)n);
        for (int i = 0; i < n; i++) {
            int src = std::min(on - 1, ifloordiv(i * new_cell, old_cell));
            nc[(size_t)i] = pile.cells[(size_t)src] * ratio;
        }
        pile.cells.swap(nc);
        pile.cell = new_cell;
        mass_added = total_mass() + mass_ext + mass_melted;
    }

    // ------------------------------------------------------------------ 창과 눈의 관계
    void set_surfaces(const std::vector<SurfIn>& infos) {
        for (const auto& s : infos) {                // 먼저 모두 검사한다 (일부만 반영되는 것을 막는다)
            need_finite(s.left, "surface"); need_finite(s.top, "surface"); need_finite(s.right, "surface");
            for (const auto& g : s.segs) { need_finite(g.first, "segment"); need_finite(g.second, "segment"); }
            checked_cols(ifloordiv(s.right - s.left, P.cell));
        }
        ++version;
        double now = t_;
        std::vector<int> keep;
        for (const auto& s : infos) {
            keep.push_back(s.id);
            upsert_surface(s.id, s.left, s.top, s.right);
            Pile* pile = find_pile(s.id);
            if (!pile) {
                pile = add_pile(new Pile(s.id, s.left, s.top, s.right - s.left, P.cell));
                pile->t_prev = now;
            } else {
                pile->miss = 0;
                if (pile->cell != P.cell) rescale_pile(*pile);
                move_pile(*pile, s, now);
            }
            pile->segments = s.segs;
        }
        std::vector<int> gone;
        for (const auto& p : piles)
            if (p->id >= 0 && std::find(keep.begin(), keep.end(), p->id) == keep.end()) gone.push_back(p->id);
        for (int id : gone) {
            Pile* pile = find_pile(id);
            pile->miss += 1;
            if (pile->miss >= MISS_GRACE) {
                auto p = take_pile(id);
                release_pile(*p);
                erase_surface(id);
            }
        }
        rebuild_buckets();
    }

    void move_pile(Pile& pile, const SurfIn& s, double now) {
        double cell = P.cell;
        double dt = now - pile.t_prev;
        pile.t_prev = now;
        double old_left = pile.left;
        double dxl = s.left - old_left;
        double dyt = s.top - pile.top;
        int n_old = (int)pile.cells.size();
        double swidth = s.right - s.left;
        int n_new = checked_cols(ifloordiv(swidth, cell));
        if (std::fabs(dxl) < 0.5 && std::fabs(dyt) < 0.5 && n_new == n_old) {
            pile.wvx *= 0.5;
            pile.wvy *= 0.5;
            pile.left = s.left; pile.top = s.top;
            return;
        }
        dt = std::max(dt, 1e-3);
        double lim = 9000.0;
        double vx = std::max(-lim, std::min(lim, dxl / dt));
        double vy = std::max(-lim, std::min(lim, dyt / dt));
        double pvx_ = pile.wvx, pvy_ = pile.wvy;
        double acc = std::hypot(vx - pvx_, vy - pvy_) / dt;
        bool resize = std::fabs(swidth - n_old * cell) > 2 * cell;
        double sp = std::max(std::fabs(vx), std::fabs(vy));
        double wf = 0.2 + 1.6 * P.win_fall;
        double vdrop = 800.0 / wf;
        double adrop = 30000.0 / wf;
        double drop = std::max((sp - vdrop) / (vdrop * 1.2), (acc - adrop) / (adrop * 1.5));
        drop = resize ? 0.0 : std::max(0.0, std::min(1.0, drop));
        double slip = resize ? 1.0 : std::min(1.0, P.win_slip * (0.18 + std::fabs(vx) / 1200.0));
        double total = slip * dxl / cell + pile.rem;
        int sh = toi(total);                         // int(): 0 쪽으로 버림
        pile.rem = total - sh;
        const std::vector<double> old = pile.cells;
        std::vector<double> nc((size_t)n_new, 0.0);
        double follow = 1.0 - slip;
        std::vector<std::pair<double, double>> fallen;
        for (int i = 0; i < n_old; i++) {
            double h = old[(size_t)i];
            if (h <= 0.0) continue;
            int k = i - sh;
            if (0 <= k && k < n_new) nc[(size_t)k] += h;
            else fallen.emplace_back(old_left + i * cell + cell * 0.5 + follow * dxl, h);
        }
        if (!fallen.empty()) {
            size_t g = std::max<size_t>(1, fallen.size() / 40 + 1);
            for (size_t s0 = 0; s0 < fallen.size(); s0 += g) {
                size_t e = std::min(fallen.size(), s0 + g);
                double mass = 0.0, sx = 0.0;
                for (size_t q = s0; q < e; q++) mass += fallen[q].second;
                for (size_t q = s0; q < e; q++) sx += fallen[q].first * fallen[q].second;
                double x = sx / mass;
                double evx = pvx_ * 0.7 + rng.uniform(-40, 40);
                double evy = pvy_ * 0.7 + rng.uniform(-20, 20);
                emit_parcel(x, s.top - EDGE_CAP * cell, evx, evy, mass);
            }
        }
        if (drop > 0.0) shed(nc, s.left, s.top, drop, pvx_, pvy_);
        pile.cells.swap(nc);
        pile.left = s.left; pile.top = s.top;
        pile.wvx = pvx_ + (vx - pvx_) * 0.6;
        pile.wvy = pvy_ + (vy - pvy_) * 0.6;
    }

    void shed(std::vector<double>& cells, double left, double top, double frac, double vx, double vy) {
        double cell = P.cell;
        size_t n = cells.size();
        std::vector<size_t> active;
        for (size_t i = 0; i < n; i++) if (cells[i] > 0.05) active.push_back(i);
        if (active.empty()) return;
        size_t g = std::max<size_t>(1, active.size() / 60 + 1);
        double jit = 40.0 + 80.0 * frac;
        for (size_t s0 = 0; s0 < active.size(); s0 += g) {
            size_t e = std::min(active.size(), s0 + g);
            double mass = 0.0, sx = 0.0, peak = 0.0;
            for (size_t q = s0; q < e; q++) {
                size_t i = active[q];
                double m = cells[i] * frac;
                cells[i] -= m;
                mass += m;
                sx += (left + (double)i * cell + cell * 0.5) * m;
                if (cells[i] + m > peak) peak = cells[i] + m;
            }
            if (mass > 1e-9) {
                double evx = vx + rng.uniform(-jit, jit);
                double evy = vy + rng.uniform(-jit, jit * 0.5);
                emit_parcel(sx / mass, top - peak * cell - cell, evx, evy, mass);
            }
        }
    }

    void release_pile(Pile& pile) {
        shed(pile.cells, pile.left, pile.top, 1.0, pile.wvx * 0.9, pile.wvy * 0.9);
        double rest = 0.0;
        for (double c : pile.cells) rest += c;
        if (rest > 1e-9)
            emit_parcel(pile.left + (double)pile.cells.size() * P.cell * 0.5, pile.top - P.cell, 0.0, 0.0, rest);
        pile.cells.clear();
    }

    // ------------------------------------------------------------------ 눈덩이/눈사람 연결 (bodies.py)
    double take_snow(Pile& pile, int c0, int c1, double frac, double min_h) {
        ++version;
        int n = (int)pile.cells.size();
        if (n == 0 || frac <= 0.0) return 0.0;
        c0 = std::max(0, c0);
        c1 = std::min(n - 1, c1);
        frac = std::min(1.0, frac);
        double taken = 0.0;
        for (int c = c0; c <= c1; c++) {
            double h = pile.cells[(size_t)c];
            if (h < min_h) continue;
            double t = h * frac;
            pile.cells[(size_t)c] = h - t;
            taken += t;
        }
        if (taken > 0.0) {
            mass_ext += taken;
            std::vector<Spill> spill;
            int cs[4] = {c0 - 1, c0, c1, c1 + 1};
            for (int c : cs) if (0 <= c && c < n) relax(pile, c, false, 0.0, 8, spill);
            if (!spill.empty()) spill_to_parcels(pile, spill);
        }
        return taken;
    }

    void push_snow(Pile& pile, int c, double amount) {
        ++version;
        int n = (int)pile.cells.size();
        if (!(0 <= c && c < n) || amount == 0.0) return;
        int j = c + (amount > 0 ? 1 : -1);
        if (!(0 <= j && j < n)) return;
        double m = pile.cells[(size_t)c] * std::min(0.35, std::fabs(amount) * 0.3);
        if (m <= 0.0) return;
        pile.cells[(size_t)c] -= m;
        pile.cells[(size_t)j] += m;
        std::vector<Spill> spill;
        int ks[2] = {c, j};
        for (int k : ks) relax(pile, k, false, 0.0, 8, spill);
        if (!spill.empty()) spill_to_parcels(pile, spill);
    }

    void spawn_external(double mass) { ++version; mass_ext += mass; mass_added += mass; }
    void discard_external(double mass) { ++version; mass_ext -= mass; mass_added -= mass; }
    void melt_external(double dm) { ++version; mass_ext -= dm; mass_melted += dm; }

private:
    std::vector<char> dead_;
    std::vector<int> relax_stack_;
};

}  // namespace cw
