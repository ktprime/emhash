// UDM 官方负载下的 emhash9 A/B 基准测试
// 工作负载逻辑一字不差复用 scripts/ab/maps.h
// 用法：./emhash9_bench <variant_tag> <workload> <size> [rounds]
//   variant_tag: 用于打印的标签（BASE / XOR）
//   workload:    churn | build | build_reserved | hit | miss | half | bump
//   size:        pools 的初始 n
//   rounds:      每个点的重复次数（默认 5）
#include "udm_workloads.hpp"

#include <emhash/hash_table9.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// same_hash —— UDM 官方做法：所有 map 都给同一个 hash，这样比较的是索引实现而不是 hash 函数
// emhash9 默认 hasher 是 detail::hash<KeyT>（有 is_avalanching，内部用 hash_int）
template <typename Key>
struct same_hash : emhash9::detail::hash<Key> {};

using Map = stl_like<emhash9::HashMap<std::uint64_t, std::size_t, same_hash<std::uint64_t>>>;
using Key = std::uint64_t;
using Val = std::size_t;

// 每个工作负载的 ns/op，带 checksum 验证正确性
struct bench_result {
    double ns_per_op;
    std::size_t checksum;
};

// 取数组中位数
static double median_ns(std::vector<double>& times_ns) {
    std::stable_sort(times_ns.begin(), times_ns.end());
    auto n = times_ns.size();
    if (n % 2 == 1) return times_ns[n / 2];
    return (times_ns[n / 2 - 1] + times_ns[n / 2]) / 2.0;
}

// pools 预生成：默认 RNG 随机；加 --contig 则用连续整数
// 连续整数键 = hash_int 高位相关 → home_of 改进的目标场景
static std::size_t g_present_off = present_range;
static std::size_t g_absent_off  = absent_range;
static std::size_t g_spare_off   = spare_range;
static bool g_contiguous = false;

static auto make_pools(std::size_t n) -> pools<Key> {
    if (!g_contiguous) {
        return pools<Key>(n); // UDM 官方：RNG 直接输出
    }
    // 连续整数键：present = 0..n-1, absent = n..2n-1, spare = 2n..3n-1
    auto p = pools<Key>(0); // 先用空 pools 构造，然后手动填充
    p.present.clear(); p.absent.clear(); p.spare.clear();
    p.present.reserve(n); p.absent.reserve(n); p.spare.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        p.present.push_back(static_cast<Key>(g_present_off + i));
        p.absent.push_back(static_cast<Key>(g_absent_off + i));
        p.spare.push_back(static_cast<Key>(g_spare_off + i));
    }
    return p;
}

static bench_result run_one_workload(
    std::string const& workload,
    std::size_t n,
    std::size_t rounds) {

    // pools 预生成（计时区域外）
    auto p = make_pools(n);
    bench_minimal::doNotOptimizeAway(p);

    // 操作次数：churn/lookup 固定批次 size，build 就是 n 次 insert
    constexpr std::size_t churn_batch = 20000;
    constexpr std::size_t lookup_batch = 20000;

    std::vector<double> all_ns;
    all_ns.reserve(rounds);

    std::size_t last_checksum = 0;

    for (std::size_t r = 0; r < rounds; ++r) {
        auto m = Map{};
        // 预 fill（计时区域外）—— 除了 build 类工作负载
        if (workload != "build" && workload != "build_reserved") {
            fill(m, p);
        }

        auto t0 = std::chrono::steady_clock::now();

        if (workload == "build") {
            auto cks = build<Map, Key>(p);
            bench_minimal::doNotOptimizeAway(cks);
            last_checksum = cks; // build 返回的是 size()
        } else if (workload == "build_reserved") {
            auto cks = build_reserved<Map, Key>(p);
            bench_minimal::doNotOptimizeAway(cks);
            last_checksum = cks;
        } else if (workload == "churn") {
            auto present_copy = p.present;
            auto spare_copy = p.spare;
            bench_minimal::Rng rng(7);
            std::size_t tick = r * churn_batch; // 每次轮次 tick 都推进（避免同序列）
            churn(m, present_copy, spare_copy, rng, churn_batch, tick);
            last_checksum = m.size(); // churn 保持 size 不变
        } else if (workload == "hit" || workload == "miss" || workload == "half") {
            auto st = lookup_state{};
            auto what = workload == "hit" ? asking::hits
                        : workload == "miss" ? asking::misses
                        : asking::half;
            auto cks = lookups(m, p, st, what, lookup_batch);
            bench_minimal::doNotOptimizeAway(cks);
            last_checksum = cks;
        } else if (workload == "bump") {
            auto st = lookup_state{};
            auto cks = bump_present(m, p, st, lookup_batch);
            bench_minimal::doNotOptimizeAway(cks);
            last_checksum = cks;
        }

        auto t1 = std::chrono::steady_clock::now();
        double elapsed_ns = std::chrono::duration<double, std::nano>(t1 - t0).count();

        std::size_t ops_count = 0;
        if (workload == "build" || workload == "build_reserved") ops_count = n;
        else if (workload == "churn") ops_count = churn_batch;
        else ops_count = lookup_batch;

        all_ns.push_back(elapsed_ns / static_cast<double>(ops_count));
    }

    return {median_ns(all_ns), last_checksum};
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr,
            "用法: %s [--contig] <TAG> <WORKLOAD> <SIZE> [ROUNDS]\n"
            "  --contig   用连续整数键（默认: UDM 官方 RNG 随机键）\n"
            "  TAG        BASE / XOR 等，用于打印\n"
            "  WORKLOAD   churn | build | hit | miss | half | bump\n"
            "  SIZE       pools 的初始 entry 数\n"
            "  ROUNDS     每个点的重复次数（默认 5）\n",
            argv[0]);
        return 1;
    }

    int argi = 1;
    if (std::string(argv[argi]) == "--contig") {
        g_contiguous = true;
        ++argi;
    }
    std::string tag = argv[argi];
    std::string workload = argv[argi + 1];
    std::size_t n = static_cast<std::size_t>(std::strtoull(argv[argi + 2], nullptr, 10));
    std::size_t rounds = (argc > argi + 3) ? static_cast<std::size_t>(std::strtoull(argv[argi + 3], nullptr, 10)) : 5;

    // 单次计时可能噪声大，先 warmup 一次再开始计时轮
    auto warmup = run_one_workload(workload, n, 1);
    bench_minimal::doNotOptimizeAway(warmup.ns_per_op);

    auto result = run_one_workload(workload, n, rounds);

    // 输出一行：TAG WORKLOAD SIZE NS_PER_OP CHECKSUM ROUNDS
    std::printf("%-8s %-15s n=%-8zu median=%.2f ns/op  checksum=%zu  rounds=%zu\n",
                tag.c_str(), workload.c_str(), n, result.ns_per_op, result.checksum, rounds);
    return 0;
}
