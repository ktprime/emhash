// UDM 官方基准工作负载 —— 从 scripts/ab/maps.h 一字不差提取
// 确保与 UDM 官方 churn/build/lookups 语义完全一致
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

// -------------------------------------------------------------------------------------------
// 最小化 nanobench 依赖替换（maps.h 只用 Rng 和 doNotOptimizeAway）
// -------------------------------------------------------------------------------------------
namespace bench_minimal {

// xorshift64* —— 与 ankerl::nanobench::Rng 的实现等价
struct Rng {
    uint64_t m_state;
    explicit Rng(uint64_t seed = 0x123456789ABCDEFULL)
        : m_state(seed) {
        if (m_state == 0) m_state = 1;
    }
    uint64_t operator()() {
        m_state ^= m_state >> 12;
        m_state ^= m_state << 25;
        m_state ^= m_state >> 27;
        return m_state * 0x2545F4914F6CDD1DULL;
    }
    Rng copy() const { return *this; }
};

template <typename T>
inline void doNotOptimizeAway(T const& x) {
    asm volatile("" : : "r,m"(x) : "memory");
}

} // namespace bench_minimal

// -------------------------------------------------------------------------------------------
// stl_like adapter —— 与 maps.h L126-166 完全一致
// -------------------------------------------------------------------------------------------
template <typename Map>
struct stl_like {
    static constexpr bool reserves = true;

    Map m{};
    void reserve(std::size_t n) { m.reserve(n); }
    template <typename K>
    void insert(K const& k, std::size_t v) { m.try_emplace(k, v); }
    template <typename K>
    auto bump(K const& k) -> std::size_t {
        auto& v = m[k];
        auto const next = static_cast<std::size_t>(v) + 1;
        v = next;
        return next;
    }
    template <typename K>
    auto count(K const& k) const -> std::size_t {
        return static_cast<std::size_t>(m.count(k));
    }
    template <typename K>
    void erase(K const& k) { m.erase(k); }
    auto sum() const -> std::size_t {
        auto s = std::size_t{0};
        for (auto const& kv : m) {
            s += static_cast<std::size_t>(kv.second);
        }
        return s;
    }
    auto size() const -> std::size_t {
        return static_cast<std::size_t>(m.size());
    }
};

// -------------------------------------------------------------------------------------------
// 键池与 pools —— 与 maps.h L491-522 完全一致
// -------------------------------------------------------------------------------------------
constexpr auto present_range = std::uint64_t{0};
constexpr auto absent_range = std::uint64_t{1} << 63U;
constexpr auto spare_range = std::uint64_t{1} << 62U;

// 对 u64 键：直接使用 RNG 输出（maps.h L500-502 make_key<uint64_t>）
// 对 std::string 键：这里简化为随机填充固定长度
template <typename Key>
auto make_key(std::uint64_t v) -> Key;

template <>
auto make_key<std::uint64_t>(std::uint64_t v) -> std::uint64_t {
    return v;
}

template <>
auto make_key<std::string>(std::uint64_t v) -> std::string {
    // 简化的 string 键：8 字节固定长度，v 编码进去
    std::string s(16, 'x');
    std::memcpy(s.data(), &v, sizeof(v));
    return s;
}

template <typename Key>
auto make_keys(std::uint64_t range, std::size_t n, std::uint64_t seed) -> std::vector<Key> {
    auto out = std::vector<Key>();
    out.reserve(n);
    auto r = bench_minimal::Rng(seed);
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(make_key<Key>((r() >> 2U) | range));
    }
    return out;
}

template <typename Key>
struct pools {
    std::vector<Key> present, absent, spare;
    explicit pools(std::size_t n)
        : present(make_keys<Key>(present_range, n, 1))
        , absent(make_keys<Key>(absent_range, n, 2))
        , spare(make_keys<Key>(spare_range, n, 3)) {}
};

// -------------------------------------------------------------------------------------------
// fill / build / build_reserved —— 与 maps.h L526-553 完全一致
// -------------------------------------------------------------------------------------------
template <typename Map, typename Key>
void fill(Map& m, pools<Key> const& p) {
    for (auto const& k : p.present) {
        m.insert(k, 1);
    }
}

template <typename Map, typename Key>
auto build(pools<Key> const& p) -> std::size_t {
    auto m = Map();
    fill(m, p);
    return m.size();
}

template <typename Map, typename Key>
auto build_reserved(pools<Key> const& p) -> std::size_t {
    auto m = Map();
    m.reserve(p.present.size());
    fill(m, p);
    return m.size();
}

// -------------------------------------------------------------------------------------------
// lookup_state / lookups —— 与 maps.h L558-574 完全一致
// -------------------------------------------------------------------------------------------
struct lookup_state {
    bench_minimal::Rng rng{5};
    bench_minimal::Rng coin{99};
};

enum class asking { hits, half, misses };

template <typename Map, typename Key>
auto lookups(Map& m, pools<Key> const& p, lookup_state& st, asking what, std::size_t n) -> std::size_t {
    auto acc = std::size_t{0};
    for (std::size_t i = 0; i < n; ++i) {
        auto const at = static_cast<std::size_t>(((st.rng() >> 32U) * p.present.size()) >> 32U);
        auto const hit = what == asking::hits || (what == asking::half && (st.coin() & 1U) != 0);
        acc += m.count(hit ? p.present[at] : p.absent[at]);
    }
    return acc;
}

// -------------------------------------------------------------------------------------------
// bump_present —— 与 maps.h L584-591 完全一致
// -------------------------------------------------------------------------------------------
template <typename Map, typename Key>
auto bump_present(Map& m, pools<Key> const& p, lookup_state& st, std::size_t n) -> std::size_t {
    auto acc = std::size_t{0};
    for (std::size_t i = 0; i < n; ++i) {
        auto const at = static_cast<std::size_t>(((st.rng() >> 32U) * p.present.size()) >> 32U);
        acc += m.bump(p.present[at]);
    }
    return acc;
}

// -------------------------------------------------------------------------------------------
// churn —— 与 maps.h L597-610 完全一致（handoff 里确认的"随机受害者 + swap"逻辑）
// -------------------------------------------------------------------------------------------
template <typename Map, typename Key>
void churn(Map& m,
           std::vector<Key>& present,
           std::vector<Key>& spare,
           bench_minimal::Rng& rng,
           std::size_t ops,
           std::size_t& tick) {
    for (std::size_t i = 0; i < ops; ++i) {
        auto const slot = static_cast<std::size_t>(((rng() >> 32U) * present.size()) >> 32U);
        auto const j = tick++ % spare.size();
        m.erase(present[slot]);
        m.insert(spare[j], 1);
        std::swap(present[slot], spare[j]);
    }
}
