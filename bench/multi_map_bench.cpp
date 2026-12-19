// Multi-map benchmark modeled on unordered_dense's README graphs:
// build, 50%-hit find, fixed-size churn, iteration and peak RSS, for uint64_t
// and 24-byte string keys across std/UDM/emhash/emilib/boost maps.
//
// The runner starts one child process per map and round so code layout and
// allocator state are not shared between rivals. Each child measures five
// sizes across one octave and prints the five values plus their geometric
// mean. All maps use their own default hash, matching the "what a caller gets"
// comparison rather than a shared-hash index-only comparison.
//
// Build: cmake --build build --target udm_bench
// Usage: udm_bench [--base 1000000] [--ops 10000000] [--rounds 3]
//                  [--workloads build,find,churn,iterate,memory]
//                  [--keys u64,str] [--maps all|name,...] [--csv FILE]
//        udm_bench --list-maps

#include "emhash/hash_table5.hpp"
#include "emhash/hash_table6.hpp"
#include "emhash/hash_table7.hpp"
#include "emhash/hash_table8.hpp"
#include "emhash/hash_table9.hpp"
#include "emilib/emihmap1.hpp"
#include "emilib/emihmap2.hpp"
#include "emilib/emihmap3.hpp"
#include "emilib/emihmap4.hpp"
#include "martin/unordered_dense.h"

#if defined(__has_include)
#if __has_include("boost/unordered/unordered_flat_map.hpp")
#define UDM_HAVE_BOOST_FLAT 1
#include "boost/unordered/unordered_flat_map.hpp"
#endif
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#define UDM_POPEN _popen
#define UDM_PCLOSE _pclose
#else
#include <sys/resource.h>
#include <unistd.h>
#define UDM_POPEN popen
#define UDM_PCLOSE pclose
#endif

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    std::size_t base = 1'000'000;
    std::size_t ops = 10'000'000;
    int rounds = 3;
    std::string workloads = "build,find,churn,iterate,memory";
    std::string keys = "u64,str";
    std::string maps;
    std::string csv;
    std::string one;
    std::string key = "u64";
    std::string workload;
    bool list_maps = false;
};

struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed = 123456789) : state(seed) {}
    uint64_t operator()() {
        state += 0x9e3779b97f4a7c15ULL;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }
};

template <typename K> struct KeyTraits;

template <> struct KeyTraits<uint64_t> {
    static uint64_t present(uint64_t v) { return v & 0x7fffffffffffffffULL; }
    static uint64_t miss(uint64_t v) { return v | 0x8000000000000000ULL; }
};

template <> struct KeyTraits<std::string> {
    static std::string present(uint64_t v) { return make('p', v); }
    static std::string miss(uint64_t v) { return make('m', v); }

private:
    static std::string make(char tag, uint64_t v) {
        std::string s(24, 'x');
        s[0] = tag;
        std::memcpy(s.data() + 1, &v, sizeof(v));
        return s;
    }
};

struct StdMap {
    template <typename K> using type = std::unordered_map<K, std::size_t>;
    static constexpr const char* name = "std";
};
struct UdmMap {
    template <typename K> using type = ankerl::unordered_dense::map<K, std::size_t>;
    static constexpr const char* name = "udm";
};
#ifdef UDM_HAVE_BOOST_FLAT
struct BoostMap {
    template <typename K> using type = boost::unordered_flat_map<K, std::size_t>;
    static constexpr const char* name = "boost-flat";
};
#endif
struct Emhash5Map {
    template <typename K> using type = emhash5::HashMap<K, std::size_t>;
    static constexpr const char* name = "emhash5";
};
struct Emhash6Map {
    template <typename K> using type = emhash6::HashMap<K, std::size_t>;
    static constexpr const char* name = "emhash6";
};
struct Emhash7Map {
    template <typename K> using type = emhash7::HashMap<K, std::size_t>;
    static constexpr const char* name = "emhash7";
};
struct Emhash8Map {
    template <typename K> using type = emhash8::HashMap<K, std::size_t>;
    static constexpr const char* name = "emhash8";
};
struct Emhash9Map {
    template <typename K> using type = emhash9::HashMap<K, std::size_t>;
    static constexpr const char* name = "emhash9";
};
struct Emilib1Map {
    template <typename K> using type = emilib1::HashMap<K, std::size_t>;
    static constexpr const char* name = "emilib1";
};
struct Emilib2Map {
    template <typename K> using type = emilib2::HashMap<K, std::size_t>;
    static constexpr const char* name = "emilib2";
};
struct Emilib3Map {
    template <typename K> using type = emilib3::HashMap<K, std::size_t>;
    static constexpr const char* name = "emilib3";
};
struct Emilib4Map {
    template <typename K> using type = emilib4::HashMap<K, std::size_t>;
    static constexpr const char* name = "emilib4";
};

template <typename... Ms> struct MapList {
    static std::vector<std::string> names() { return {Ms::name...}; }

    template <typename F> static bool find(const std::string& name, F&& f) {
        bool found = false;
        (void)std::initializer_list<int>{0, ((!found && name == Ms::name) ? (f(Ms{}), found = true, 0) : 0)...};
        return found;
    }
};
using AllMaps =
    MapList<StdMap, UdmMap,
#ifdef UDM_HAVE_BOOST_FLAT
            BoostMap,
#endif
            Emhash5Map, Emhash6Map, Emhash7Map, Emhash8Map, Emhash9Map, Emilib1Map, Emilib2Map, Emilib3Map, Emilib4Map>;

std::vector<std::string> split(const std::string& text) {
    std::vector<std::string> out;
    std::string item;
    std::stringstream ss(text);
    while (std::getline(ss, item, ','))
        if (!item.empty())
            out.push_back(item);
    return out;
}

template <typename F> bool with_map(const std::string& name, F&& f) {
    return AllMaps::find(name, std::forward<F>(f));
}

long peak_rss_kib() {
#if defined(_WIN32)
    return 0;
#else
    struct rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
#if defined(__APPLE__)
    return static_cast<long>(ru.ru_maxrss / 1024);
#else
    return ru.ru_maxrss;
#endif
#endif
}

template <typename Spec, typename Key> double one_size(const Options& opt, std::size_t n) {
    using Map = typename Spec::template type<Key>;
    using Traits = KeyTraits<Key>;

    std::vector<Key> keys;
    keys.reserve(n);
    Rng rng(42);
    for (std::size_t i = 0; i < n; ++i)
        keys.push_back(Traits::present(rng()));

    if (opt.workload == "memory") {
        const long before = peak_rss_kib();
        auto map = std::make_unique<Map>();
        map->reserve(n);
        for (const auto& k : keys)
            map->try_emplace(k, 1);
        const long after = peak_rss_kib();
        return static_cast<double>(std::max(0L, after - before)) * 1024.0 / static_cast<double>(n);
    }

    if (opt.workload == "build") {
        const std::size_t builds = std::max<std::size_t>(1, opt.ops / n);
        std::size_t acc = 0;
        auto total = Clock::duration::zero();
        for (std::size_t b = 0; b < builds; ++b) {
            auto map = std::make_unique<Map>();
            map->reserve(n);
            const auto t0 = Clock::now();
            for (const auto& k : keys)
                map->try_emplace(k, 1);
            const auto t1 = Clock::now();
            total += t1 - t0;
            acc += map->size();
            map.reset(); // destruction is deliberately outside the timed region
        }
        if (acc == 0)
            std::abort();
        return std::chrono::duration<double, std::nano>(total).count() / static_cast<double>(builds * n);
    }

    auto map = std::make_unique<Map>();
    map->reserve(n);
    for (const auto& k : keys)
        map->try_emplace(k, 1);

    if (opt.workload == "find") {
        const std::size_t ops = opt.ops;
        std::size_t acc = 0;
        Rng miss_rng(7);
        auto t0 = Clock::now();
        for (std::size_t i = 0; i < ops; ++i) {
            if (i & 1U) {
                const auto& k = keys[(i * 7193 + (i >> 7)) % n];
                auto it = map->find(k);
                acc += it == map->end() ? 0 : it->second;
            } else {
                const auto k = Traits::miss(miss_rng());
                auto it = map->find(k);
                acc += it == map->end() ? 0 : it->second;
            }
        }
        auto t1 = Clock::now();
        if (acc == 0)
            std::abort();
        return std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(ops);
    }

    if (opt.workload == "churn") {
        std::vector<Key> live = keys;
        const std::size_t ops = opt.ops;
        uint64_t next_unique = 1;
        std::size_t acc = 0;
        auto t0 = Clock::now();
        for (std::size_t i = 0; i < ops; ++i) {
            const std::size_t slot = i % n;
            map->erase(live[slot]);
            // Miss-tagged keys cannot collide with the initial present-key set.
            live[slot] = Traits::miss(next_unique++);
            map->try_emplace(live[slot], 1);
            acc += map->size();
        }
        auto t1 = Clock::now();
        if (acc == 0)
            std::abort();
        return std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(ops);
    }

    const std::size_t sweeps = std::max<std::size_t>(1, opt.ops / n);
    std::size_t acc = 0;
    auto t0 = Clock::now();
    for (std::size_t s = 0; s < sweeps; ++s) {
        for (const auto& kv : *map)
            acc += static_cast<std::size_t>(kv.second);
    }
    auto t1 = Clock::now();
    if (acc == 0)
        std::abort();
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(sweeps * n);
}

template <typename Spec, typename Key> void child(const Options& opt) {
    if (opt.workload == "memory") {
        const std::size_t n = static_cast<std::size_t>(opt.base * std::pow(2.0, 4.0 / 5.0));
        const double bytes = one_size<Spec, Key>(opt, n);
        std::printf(" %.4f geomean %.4f\n", bytes, bytes);
        return;
    }

    double log_sum = 0;
    for (int i = 0; i < 5; ++i) {
        const std::size_t n =
            static_cast<std::size_t>(static_cast<double>(opt.base) * std::pow(2.0, static_cast<double>(i) / 5.0));
        // Timed workloads get one discarded warm-up at each size.
        const double value = ([&] {
            (void)one_size<Spec, Key>(opt, n);
            return one_size<Spec, Key>(opt, n);
        })();
        std::printf(" %.4f", value);
        log_sum += std::log(std::max(value, 1e-12));
    }
    std::printf(" geomean %.4f\n", std::exp(log_sum / 5.0));
}

} // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](const char* name) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", name);
                std::exit(2);
            }
            return std::string(argv[++i]);
        };
        if (a == "--base")
            opt.base = std::stoull(need("--base"));
        else if (a == "--ops")
            opt.ops = std::stoull(need("--ops"));
        else if (a == "--rounds")
            opt.rounds = std::stoi(need("--rounds"));
        else if (a == "--workloads")
            opt.workloads = need("--workloads");
        else if (a == "--keys")
            opt.keys = need("--keys");
        else if (a == "--maps")
            opt.maps = need("--maps");
        else if (a == "--csv")
            opt.csv = need("--csv");
        else if (a == "--one")
            opt.one = need("--one");
        else if (a == "--key")
            opt.key = need("--key");
        else if (a == "--workload")
            opt.workload = need("--workload");
        else if (a == "--list-maps")
            opt.list_maps = true;
        else if (a == "--help" || a == "-h") {
            std::printf("usage: udm_bench [--base N] [--ops N] [--rounds N] "
                        "[--workloads list] [--keys u64,str] [--maps list] [--csv FILE]\n");
            return 0;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", a.c_str());
            return 2;
        }
    }

    std::vector<std::string> names = AllMaps::names();
    if (opt.list_maps) {
        for (const auto& name : names)
            std::printf("%s\n", name.c_str());
        return 0;
    }

    if (!opt.one.empty()) {
        return with_map(opt.one,
                        [&](auto spec) {
                            using Spec = decltype(spec);
                            if (opt.key == "u64")
                                child<Spec, uint64_t>(opt);
                            else
                                child<Spec, std::string>(opt);
                        })
                   ? 0
                   : 2;
    }

    const auto selected = opt.maps.empty() || opt.maps == "all" ? names : split(opt.maps);
    std::ofstream csv;
    if (!opt.csv.empty()) {
        csv.open(opt.csv);
        csv << "key,workload,map,base,round,geomean_ns_per_op_or_byte\n";
    }
    std::cout << "key,workload,map,base,round,geomean\n";

    for (const auto& key : split(opt.keys)) {
        for (const auto& work : split(opt.workloads)) {
            for (const auto& name : selected) {
                for (int round = 0; round < opt.rounds; ++round) {
                    std::ostringstream cmd;
                    cmd << '"' << argv[0] << "\" --one " << name << " --key " << key << " --workload " << work
                        << " --base " << opt.base << " --ops " << opt.ops;
                    FILE* pipe = UDM_POPEN(cmd.str().c_str(), "r");
                    if (!pipe)
                        return 1;
                    char buf[256]{};
                    std::string output;
                    while (std::fgets(buf, sizeof(buf), pipe))
                        output += buf;
                    const int rc = UDM_PCLOSE(pipe);
                    if (rc != 0) {
                        std::cerr << "child failed: " << name << '/' << work << " rc=" << rc << '\n';
                        return 1;
                    }
                    std::istringstream lines(output);
                    std::string token;
                    double geomean = 0;
                    while (lines >> token) {
                        if (token == "geomean")
                            lines >> geomean;
                    }
                    std::cout << key << ',' << work << ',' << name << ',' << opt.base << ',' << round << ','
                              << std::fixed << std::setprecision(3) << geomean << '\n';
                    if (csv)
                        csv << key << ',' << work << ',' << name << ',' << opt.base << ',' << round << ',' << geomean
                            << '\n';
                }
            }
        }
    }
    return 0;
}
