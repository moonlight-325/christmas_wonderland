// Python 호환 난수/부동소수 의미 (CPython 3.x 의 random.Random / float 연산과 같은 결과를 내도록 옮긴 것).
//  - PyRandom: MT19937. random.Random(int) 와 같은 시드 -> 같은 random(), uniform(), randint(), randrange(), choice(), expovariate() 열.
//  - fdiv / pymod: float // float, float % float (CPython float_floor_div / float_rem 과 동일한 보정)
//  - pyhash_pile_phase: hash((round(left), round(top))) % 628 (CPython 64비트 tuple hash)
#pragma once
#include <cmath>
#include <cstdint>

namespace cw {

constexpr double TAU = 6.283185307179586;   // math.tau
constexpr double PI = 3.141592653589793;    // math.pi

class PyRandom {
public:
    PyRandom() { seed(0); }
    explicit PyRandom(uint64_t s) { seed(s); }

    // random.Random(seed) (seed >= 0 인 정수)
    void seed(uint64_t s) {
        uint32_t key[2];
        int len = 1;
        key[0] = (uint32_t)(s & 0xffffffffu);
        key[1] = (uint32_t)(s >> 32);
        if (key[1] != 0) len = 2;
        init_by_array(key, len);
    }

    uint32_t genrand() {
        static const uint32_t mag01[2] = {0u, 0x9908b0dfu};
        uint32_t y;
        if (mti >= N) {
            int kk;
            for (kk = 0; kk < N - M; kk++) {
                y = (mt[kk] & UPPER) | (mt[kk + 1] & LOWER);
                mt[kk] = mt[kk + M] ^ (y >> 1) ^ mag01[y & 1u];
            }
            for (; kk < N - 1; kk++) {
                y = (mt[kk] & UPPER) | (mt[kk + 1] & LOWER);
                mt[kk] = mt[kk + (M - N)] ^ (y >> 1) ^ mag01[y & 1u];
            }
            y = (mt[N - 1] & UPPER) | (mt[0] & LOWER);
            mt[N - 1] = mt[M - 1] ^ (y >> 1) ^ mag01[y & 1u];
            mti = 0;
        }
        y = mt[mti++];
        y ^= (y >> 11);
        y ^= (y << 7) & 0x9d2c5680u;
        y ^= (y << 15) & 0xefc60000u;
        y ^= (y >> 18);
        return y;
    }

    double random() {
        uint32_t a = genrand() >> 5, b = genrand() >> 6;
        return (a * 67108864.0 + b) * (1.0 / 9007199254740992.0);
    }
    double uniform(double a, double b) { return a + (b - a) * random(); }

    // Random._randbelow_with_getrandbits(n)  (n >= 1)
    uint32_t randbelow(uint32_t n) {
        int k = 0;
        for (uint32_t t = n; t; t >>= 1) k++;      // n.bit_length()
        uint32_t r = getrandbits(k);
        while (r >= n) r = getrandbits(k);
        return r;
    }
    int randrange(int n) { return (int)randbelow((uint32_t)n); }                 // randrange(n)
    int randint(int a, int b) { return a + (int)randbelow((uint32_t)(b + 1 - a)); }  // randint(a, b)
    double expovariate(double lambd) { return -std::log(1.0 - random()) / lambd; }

private:
    static constexpr int N = 624, M = 397;
    static constexpr uint32_t UPPER = 0x80000000u, LOWER = 0x7fffffffu;
    uint32_t mt[N];
    int mti = N + 1;

    uint32_t getrandbits(int k) { return k <= 0 ? 0u : (genrand() >> (32 - k)); }

    void init_genrand(uint32_t s) {
        mt[0] = s;
        for (mti = 1; mti < N; mti++) mt[mti] = 1812433253u * (mt[mti - 1] ^ (mt[mti - 1] >> 30)) + (uint32_t)mti;
    }
    void init_by_array(const uint32_t* key, int len) {
        init_genrand(19650218u);
        int i = 1, j = 0;
        for (int k = (N > len ? N : len); k; k--) {
            mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1664525u)) + key[j] + (uint32_t)j;
            i++; j++;
            if (i >= N) { mt[0] = mt[N - 1]; i = 1; }
            if (j >= len) j = 0;
        }
        for (int k = N - 1; k; k--) {
            mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1566083941u)) - (uint32_t)i;
            i++;
            if (i >= N) { mt[0] = mt[N - 1]; i = 1; }
        }
        mt[0] = 0x80000000u;
        mti = N;
    }
};

// CPython float_floor_div / float_rem 와 같은 보정
inline double floordiv(double vx, double wx) {
    double mod = std::fmod(vx, wx);
    double div = (vx - mod) / wx;
    if (mod != 0.0) {
        if ((wx < 0) != (mod < 0)) div -= 1.0;
    }
    double fl;
    if (div != 0.0) {
        fl = std::floor(div);
        if (div - fl > 0.5) fl += 1.0;
    } else {
        fl = std::copysign(0.0, vx / wx);
    }
    return fl;
}
inline double pymod(double vx, double wx) {
    double mod = std::fmod(vx, wx);
    if (mod != 0.0) {
        if ((wx < 0) != (mod < 0)) mod += wx;
    } else {
        mod = std::copysign(0.0, wx);
    }
    return mod;
}


// 포화 변환: NaN -> 0, 범위를 넘으면 끝값. (double -> 정수 변환의 미정의 동작을 막는다. 정상 범위에서는 (long long)/(int) 와 같다)
inline long long toll(double v) {
    if (v != v) return 0;
    if (v >= 4.0e18) return (long long)4000000000000000000LL;
    if (v <= -4.0e18) return -(long long)4000000000000000000LL;
    return (long long)v;
}
inline int toi(double v) {
    if (v != v) return 0;
    if (v >= 2.0e9) return 2000000000;
    if (v <= -2.0e9) return -2000000000;
    return (int)v;
}
inline long long llfloordiv(double a, double b) { return toll(floordiv(a, b)); }
inline int ifloordiv(double a, double b) { return toi(floordiv(a, b)); }

// ---- hash((round(left), round(top))) % 628 / 100.0  (CPython >= 3.8, 64비트)
inline uint64_t rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
inline int64_t pyhash_int(long long v) {
    const uint64_t P = (1ULL << 61) - 1;
    bool neg = v < 0;
    uint64_t a = neg ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
    a %= P;
    int64_t h = neg ? -(int64_t)a : (int64_t)a;
    if (h == -1) h = -2;
    return h;
}
inline int64_t pyhash_tuple2(int64_t h0, int64_t h1) {
    const uint64_t X1 = 11400714785074694791ULL, X2 = 14029467366897019727ULL, X5 = 2870177450012600261ULL;
    uint64_t acc = X5;
    uint64_t lane = (uint64_t)h0;
    acc += lane * X2; acc = rotl64(acc, 31); acc *= X1;
    lane = (uint64_t)h1;
    acc += lane * X2; acc = rotl64(acc, 31); acc *= X1;
    acc += (uint64_t)2 ^ (X5 ^ 3527539ULL);
    if (acc == (uint64_t)-1) return 1546275796;
    return (int64_t)acc;
}
inline double pile_phase(double left, double top) {
    long long a = (long long)std::nearbyint(left), b = (long long)std::nearbyint(top);   // round(): 짝수쪽 반올림
    int64_t h = pyhash_tuple2(pyhash_int(a), pyhash_int(b));
    int64_t m = h % 628;
    if (m < 0) m += 628;
    return (double)m / 100.0;
}

}  // namespace cw
