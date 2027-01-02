// #define FIB_HASH 7// ============================================================================
// martin_bench.cpp — Directory Index / File Map
// ============================================================================
// Kept as ONE translation unit on purpose: all bench templates, static globals
// and build commands (CMake / Makefile / single-file cl) stay unchanged.
//
// Navigation for AI / human readers:
//   Grep regex 'sec-[0-9]{2}\]'  -> list the 10 top-level sections with line numbers.
//   Grep regex 'case-[0-9]{2}\]' -> list the 17 benchmark cases with line numbers.
// (Index and notes below intentionally avoid the closing bracket in the tag.)
//
// Top-level sections:
//   sec-01  System & project includes
//   sec-02  Config, results, console output & warmup helper
//   sec-03  Map headers, globals, verification/RSS helpers & default hash
//   sec-04  Map registry (MB_MAP_LIST) & runtime map/case enablement policy
//   sec-05  RNG (sfc64 / MRNG selection) & wall-clock timer (now2sec)
//   sec-06  Workload implementations (bench_* + their local helpers)
//   sec-07  Case wrappers (MBWrap_*), dispatchers, case registry (MB_CASE_LIST),
//           run_case / runTest
//   sec-08  CLI map selection helpers (checkSet / toggleMapGroup)
//   sec-09  Result aggregation & report export (aggregate, HTML, per-case CSV)
//   sec-10  CLI usage text & main() (argument parsing, run loop, file export)
//
// Cases in sec-06 (implementation order differs from case-number order; the
// authoritative number -> function mapping is MB_CASE_LIST in sec-07):
//   case-01 bench_IterateIntegers          case-10 bench_GameOfLife
//   case-02 bench_randomFindString         case-11 bench_AccidentallyQuadratic
//   case-03 bench_randomEraseString        case-12 bench_InsertEraseContinue
//   case-04 bench_copy                     case-13 bench_InsertEraseBegin
//   case-05 bench_randomFind               case-14 bench_CreateInsert
//   case-06 bench_insert                   case-15 bench_udb3
//   case-07 bench_randomInsertErase        case-16 bench_HoleFragmentation
//   case-08 bench_randomDistinct2          case-17 bench_HashClustered
//   case-09 bench_knucleotide
//   Application-scenario cases:
//   case-18 bench_wordFreq (word counting)   case-19 bench_hashJoin (dim/fact join)
//   case-20 bench_gameAoi (game AOI spatial grid)
// ============================================================================

// ============================================================================
// [sec-01] System & Project Includes
// ============================================================================
#include "util.h"
#include <cmath>
#include <sstream>
#include <fstream>
#include <iomanip>
#include <ctime>
#include <numeric>
#include <thread>
#include <algorithm>
#include <filesystem>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <limits>

#ifndef _WIN32
#include <sys/resource.h>
#include <sched.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#endif

// ============================================================================
// [sec-02] Config, Results, Console Output & Warmup Helper
// ============================================================================

// Output format options
enum class OutputFormat {
    Text, // Default printf output
    CSV,  // CSV format for analysis
    JSON, // JSON format for visualization
    HTML  // Standalone HTML report with charts
};

static bool parse_size_arg(const std::string& s, size_t& out) {
    if (s.empty() || s[0] == '-')
        return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0' ||
        v > static_cast<unsigned long long>(std::numeric_limits<size_t>::max()))
        return false;
    out = static_cast<size_t>(v);
    return true;
}

static bool parse_int_arg(const std::string& s, int& out) {
    if (s.empty())
        return false;
    errno = 0;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0' || v < INT_MIN || v > INT_MAX)
        return false;
    out = static_cast<int>(v);
    return true;
}

static bool parse_float_arg(const std::string& s, float& out) {
    if (s.empty())
        return false;
    errno = 0;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (errno != 0 || end == s.c_str() || *end != '\0')
        return false;
    out = v;
    return true;
}

// Data-size presets (--mode): multiply every case's base workload sizes.
// Powers of two keep structural ratios (e.g. table load around power-of-two
// capacities) intact.
static constexpr float kScaleFast = 1.0f / 32.0f;
static constexpr float kScaleNormal = 1.0f / 8.0f;
static constexpr float kScaleFull = 1.0f;

// Benchmark configuration structure
struct BenchConfig {
    size_t warmup_iterations = 1000;  // Warmup iterations before timing
    int benchmark_iterations = 1;     // Number of benchmark runs (for averaging)
    float max_load_factor = 7.0f / 8; // Default max load factor
    bool enable_reserve = true;       // Whether to reserve before insert
    float data_scale = kScaleNormal;  // Workload size factor (fast/normal/full)
    std::string data_mode = "normal"; // Preset label for config output/report
    OutputFormat output_format = OutputFormat::HTML; // Extra export format (text console is always printed)
    std::string output_file = "mbench_results.html"; // All-case results file (empty = off)
    bool output_file_explicit = false;              // Whether --output was passed
    std::string output_dir = "";  // Directory for one CSV per case (empty = off)
    std::string lf_ignored_maps;  // Selected maps whose max_load_factor setter is a no-op
};

// Benchmark result structure
struct BenchResult {
    std::string test_name;
    std::string hash_map_name;
    double time_sec;
    double time_stddev = 0.0; // Standard deviation (if multiple runs)
    double time_median = 0.0; // Median over repeated runs (global --iter)
    size_t operations = 0;
    double throughput = 0.0; // Operations per second
    float load_factor = 0.0f;
    size_t map_size = 0;
    size_t memory_bytes = 0;
    int case_number = 0; // 1-based case index, used for --output-dir grouping
    bool adversarial = false; // extreme erase/iteration pattern, excluded from overall ranking
};

// Global configuration
static BenchConfig g_config;
static std::vector<BenchResult> g_results;

// Scale a base workload size by --mode/--scale. min_value keeps very small
// scales from degenerating a loop or table to zero/one elements.
static size_t scaled_count(size_t base, size_t min_value = 1) {
    const double v = static_cast<double>(base) * static_cast<double>(g_config.data_scale);
    size_t out = v < 1.0 ? 0 : static_cast<size_t>(v + 0.5);
    if (out < min_value)
        out = min_value;
    return out;
}

// For quadratic workloads (N^2 visits/copies or a product of two sizes), scale
// the dimension by sqrt(scale) so total work stays linear in data_scale.
static size_t scaled_sqrt_count(size_t base, size_t min_value = 1) {
    const double s = std::sqrt(static_cast<double>(g_config.data_scale));
    const double v = static_cast<double>(base) * s;
    size_t out = v < 1.0 ? 0 : static_cast<size_t>(v + 0.5);
    if (out < min_value)
        out = min_value;
    return out;
}

// Output formatter
class ResultOutput {
public:
    static void output_text(const BenchResult& r) {
        if (r.time_stddev > 0) {
            printf("    %20s: %8.3f s (median=%8.3f stddev=%8.3f) ops=%zu throughput=%7.2f M/s\n",
                   r.hash_map_name.c_str(), r.time_sec, r.time_median, r.time_stddev, r.operations,
                   r.throughput / 1000000.0);
        } else {
            printf("    %20s: %8.3f s ops=%zu throughput=%7.2f M/s\n", r.hash_map_name.c_str(), r.time_sec,
                   r.operations, r.throughput / 1000000.0);
        }
    }

    static void output_csv_header() {
        printf("Test,HashMap,Time,Median,StdDev,Operations,Throughput,LoadFactor,MapSize,MemBytes\n");
    }

    static void output_csv(const BenchResult& r) {
        printf("%s,%s,%.6f,%.6f,%.6f,%zu,%.2f,%.2f,%zu,%zu\n", r.test_name.c_str(), r.hash_map_name.c_str(),
               r.time_sec, r.time_median, r.time_stddev, r.operations, r.throughput, r.load_factor, r.map_size,
               r.memory_bytes);
    }

    static void output_json_header() { printf("[\n"); }

    static void output_json(const BenchResult& r, bool is_last) {
        printf("  {\n");
        printf("    \"test\": \"%s\",\n", r.test_name.c_str());
        printf("    \"hashmap\": \"%s\",\n", r.hash_map_name.c_str());
        printf("    \"time\": %.6f,\n", r.time_sec);
        printf("    \"stddev\": %.6f,\n", r.time_stddev);
        printf("    \"median\": %.6f,\n", r.time_median);
        printf("    \"operations\": %zu,\n", r.operations);
        printf("    \"throughput\": %.2f,\n", r.throughput);
        printf("    \"load_factor\": %.2f,\n", r.load_factor);
        printf("    \"map_size\": %zu,\n", r.map_size);
        printf("    \"memory_bytes\": %zu\n", r.memory_bytes);
        printf("  }%s\n", is_last ? "" : ",");
    }

    static void output_json_footer() { printf("]\n"); }

    static void output_all(const std::vector<BenchResult>& results, OutputFormat format) {
        if (format == OutputFormat::CSV) {
            output_csv_header();
            for (const auto& r : results) {
                output_csv(r);
            }
        } else if (format == OutputFormat::JSON) {
            output_json_header();
            for (size_t i = 0; i < results.size(); ++i) {
                output_json(results[i], i == results.size() - 1);
            }
            output_json_footer();
        } else {
            for (const auto& r : results) {
                output_text(r);
            }
        }
    }
};

// Warmup helper function
template <typename HMAP, typename RNG> static void do_warmup(HMAP& hmap, RNG& rng, size_t iterations) {
    for (size_t i = 0; i < iterations; ++i) {
        hmap[static_cast<int>(rng())] = 0;
    }
    hmap.clear();
}

// ============================================================================
// [sec-03] Map Headers, Globals, Verification/RSS Helpers & Default Hash
// ============================================================================
// Optional compile-time toggles (uncomment to experiment):
// #define EMH_ITER_SAFE 1
// #define EMH_STATIS 1
// #define EMH_WYHASH64 1
// #define EMH_PACK_TAIL 16
// #define EMH_HIGH_LOAD 123456
// #define EMH_QUADRATIC 1
// #define AVX2_EHASH 1
// #define EMH_PSL_LINEAR 1
// #include "wyhash.h"
// #include "FHashTable/fhash_table.h"

// emhash & emilib headers
#include "emhash/hash_table5.hpp"
#include "emhash/hash_table6.hpp"
#include "emhash/hash_table7.hpp"
#include "emhash/hash_table8.hpp"
#include "emhash/hash_table9.hpp"
#include "emilib/emihmap1.hpp"
#include "emilib/emihmap1m.hpp"
#include "emilib/emihmap2.hpp"
#include "emilib/emihmap3.hpp"
#include "emilib/emihmap4.hpp"

// Third-party comparison headers
#include "martin/unordered_dense.h"
#if HAVE_BOOST
#include <boost/unordered/unordered_flat_map.hpp>
#endif
#if HAVE_INDIVI
#include "indivi/flat_umap.h"
#include "indivi/flat_wmap.h"
#endif

// Fixed seed: reproducible run-to-run. All cases derive their RNG streams
// from RND, so numbers are directly comparable across runs and maps.
static constexpr uint64_t RND = UINT64_C(123);
static float max_lf = 7.0f / 8;

static int g_check_errors = 0;

// Runtime checksum verification: unlike assert(), survives -DNDEBUG, so the
// DCE-prevention guarantees and workload validation hold in release builds.
static inline void verify(bool ok, const char* what) {
    if (!ok) {
        printf("  !! CHECK FAILED: %s\n", what);
        ++g_check_errors;
    }
}

// Cross-map workload consistency. Deterministic workloads (fixed seeds) must
// produce identical results on every correct map: the first map run records
// the value, every later map verifies against it. This catches maps that
// silently drop, overwrite or duplicate entries without needing precomputed
// per-case constants.
static std::map<std::string, uint64_t> g_expected;
static inline void check_consistent(const std::string& what, uint64_t v) {
    auto it = g_expected.find(what);
    if (it == g_expected.end())
        g_expected.emplace(what, v);
    else if (it->second != v) {
        printf("  !! CHECK FAILED: %s (expected %llu, got %llu)\n", what.c_str(), (unsigned long long)it->second,
               (unsigned long long)v);
        ++g_check_errors;
    }
}

// Current RSS of the process (NOT peak-so-far): before/after deltas must
// reflect the live map. ru_maxrss on Linux is a monotonic peak and always
// reports the high-water mark, so deltas for later maps would read 0.
static size_t current_rss_bytes() {
#ifndef _WIN32
    FILE* f = fopen("/proc/self/statm", "r");
    if (!f)
        return 0;
    long long total_pages = 0, resident_pages = 0;
    if (fscanf(f, "%lld %lld", &total_pages, &resident_pages) != 2)
        resident_pages = 0;
    fclose(f);
    return (size_t)resident_pages * (size_t)sysconf(_SC_PAGESIZE);
#else
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return (size_t)pmc.WorkingSetSize; // current working set
    return 0;
#endif
}

// Unified hash function for every case so timings are comparable across
// sections. One -D override (ABSL_HASH / STD_HASH / FIB_HASH / A_HASH)
// switches all cases at once; the old per-case divergent fallbacks are gone.
// FIB_HASH is integer-only (Int64Hasher does arithmetic on the key), so the
// string sections keep std::hash there instead of failing to compile.
#if FIB_HASH
template <typename T, bool = std::is_integral<T>::value>
struct default_hash_impl;
template <typename T> struct default_hash_impl<T, true> : Int64Hasher<T> {};
template <typename T> struct default_hash_impl<T, false> : std::hash<T> {};
template <typename T> struct default_hash : default_hash_impl<T> {};
#elif ABSL_HASH
template <typename T> struct default_hash : absl::Hash<T> {};
#elif A_HASH
template <typename T> struct default_hash : Axxhasher<T> {};
#elif STD_HASH
template <typename T> struct default_hash : std::hash<T> {};
#elif CXX17
template <typename T> struct default_hash : ankerl::unordered_dense::hash<T> {};
#else
template <typename T> struct default_hash : std::hash<T> {};
#endif

// ============================================================================
// [sec-04] Map Registry (MB_MAP_LIST) & Runtime Map/Case Policy
// ============================================================================
// One entry per benchmarked table:
//   X(id, display, template, enabled_by_default, unique_copy)
//     id             stable CLI/compile-time name ("emhash9", "boost", ...)
//     display        name written to CSV/JSON and printed at startup
//     template       fully-qualified class template; instantiated as
//                    template<Key, Value, Hash>
//     enabled_default 1 = in the default suite, 0 = only when explicitly selected
//     unique_copy    1 = copy phase uses insert_unique(k, v) (emhash5-9 fast path)
//
// Adding a map no longer requires touching 15 case bodies or an 800-line
// runTest(): add one X() line here and a selector character in the legacy flag
// parser (mb_toggle_for_char).
//
// Compile-time trimming: -DMB_ONE_MAP=emhash9 (or its registry index) keeps
// ONLY that map in the tuple of instantiated types.  The others still appear
// in the enum/table but MB_MAP_ENABLED is 0, so dispatch skips them at compile
// time (if constexpr) and their templates are never instantiated.
#ifndef MB_ONE_MAP
#define MB_ONE_MAP
#endif
// -DMB_ONE_MAP=emhash9 arrives unquoted; stringify it after one expansion so
// both `-DMB_ONE_MAP=emhash9` and `-DMB_ONE_MAP="\"emhash9\""` work.
#define MB_STR_(x) #x
#define MB_STR(x) MB_STR_(x)
#define MB_ONE_MAP_S MB_STR(MB_ONE_MAP)

#define MB_MAP_LIST(X)                                                                                                 \
    X(emhash5, "emhash5", emhash5::HashMap, 0, 1)                                                                      \
    X(emhash6, "emhash6", emhash6::HashMap, 0, 1)                                                                      \
    X(emhash7, "emhash7", emhash7::HashMap, 1, 1)                                                                      \
    X(emhash8, "emhash8", emhash8::HashMap, 1, 1)                                                                      \
    X(emhash9, "emhash9", emhash9::HashMap, 1, 1)                                                                      \
    X(ankerl, "martin dense", ankerl::unordered_dense::map, 1, 0)                                                      \
    X(emilib1, "emilib1", emilib1::HashMap, 0, 0)                                                                       \
    X(emilib1m, "emilib1m", emilib1m::HashMap, 0, 0)                                                                   \
    X(emilib2, "emilib2", emilib2::HashMap, 1, 0)                                                                      \
    X(emilib3, "emilib3", emilib3::HashMap, 1, 0)                                                                      \
    X(emilib4, "emilib4", emilib4::HashMap, 1, 0)                                                                      \
    MB_MAP_BOOST(X)                                                                                                    \
    MB_MAP_INDIVI(X)                                                                                                   \
    MB_MAP_ABSL(X)

#if HAVE_BOOST
#define MB_MAP_BOOST(X) X(boost, "boost flat", boost::unordered_flat_map, 1, 0)
#else
#define MB_MAP_BOOST(X)
#endif
#if HAVE_INDIVI
#define MB_MAP_INDIVI(X)                                                                                               \
    X(flat_u, "indivi_umap", indivi::flat_umap, 1, 0)                                                                  \
    X(flat_w, "indivi_wmap", indivi::flat_wmap, 0, 0)
#else
#define MB_MAP_INDIVI(X)
#endif
#if ABSL_HMAP
#define MB_MAP_ABSL(X) X(absl, "absl flat", absl::flat_hash_map, 1, 0)
#else
#define MB_MAP_ABSL(X)
#endif

// Registry indices (stable order; used by -DMB_ONE_MAP=<index>).
enum : int {
#define MB_ENUM(id, disp, tmpl, def, uniq) MB_IDX_##id,
    MB_MAP_LIST(MB_ENUM)
#undef MB_ENUM
        MB_MAP_COUNT
};

static constexpr bool mb_one_map_str_equal(const char* a, const char* b) {
    while (*a && *b) {
        if (*a != *b)
            return false;
        ++a;
        ++b;
    }
    return *a == *b;
}
static constexpr int mb_one_map_index(const char* s) {
    if (*s < '0' || *s > '9')
        return -1;
    int v = 0;
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return v;
}
// Compile-time selected flag.  Empty MB_ONE_MAP -> every map selected;
// otherwise match either the id string or the numeric registry index.
static constexpr bool mb_one_map_is(const char* name, int index) {
    return MB_ONE_MAP_S[0] == '\0' || mb_one_map_str_equal(MB_ONE_MAP_S, name) ||
           mb_one_map_index(MB_ONE_MAP_S) == index;
}
#define MB_MAP_ENABLED(id) mb_one_map_is(#id, MB_IDX_##id)

struct MapInfo {
    const char* id;
    const char* display;
    bool enabled_default;
    bool compiled; // false when compiled out by MB_ONE_MAP
    bool unique_copy;
};

static const MapInfo g_map_info[] = {
#define MB_INFO(id, disp, tmpl, def, uniq) {#id, disp, def != 0, MB_MAP_ENABLED(id), uniq != 0},
    MB_MAP_LIST(MB_INFO)
#undef MB_INFO
};

// Runtime enablement: defaults from the registry, then legacy character flags
// toggle ids by name.
static std::map<std::string_view, std::string_view> show_name;
static std::set<std::string> g_explicit_map_ids;

// Adversarial stress cases: extreme erase(begin())/iterator-erase patterns that
// degrade to near-hang on some tables and are not representative of normal map
// usage. They are skipped by default and only run when explicitly selected with
// -b/-e (e.g. -b12e13).
static bool is_adversarial_case(int case_no) {
    return case_no == 12 || case_no == 13 || case_no == 16 || case_no == 17;
}

// Per-case upstream exclusions.  Cases 12/13 deliberately omitted some tables
// (slow erase(begin()) paths, emilib4 API/behavior differences); keep the
// default suite identical to the hand-written runTest.  An explicit --maps=id
// request overrides the exclusion so users can still probe those tables.
static bool mb_case_default_allows(int case_no, const char* id) {
    const std::string_view s(id);
    if (case_no == 12) { // InsertEraseContinue: no absl/boost/indivi/emilib4
        return s != "absl" && s != "boost" && s != "flat_u" && s != "flat_w" && s != "emilib4";
    }
    if (case_no == 13) { // InsertEraseBegin: same set, also no absl/indivi
        return s != "absl" && s != "boost" && s != "flat_u" && s != "flat_w" && s != "emilib4";
    }
    return true;
}

static void init_show_name() {
    const bool single_map = MB_ONE_MAP_S[0] != '\0';
    for (const auto& m : g_map_info) {
        if (m.compiled && (m.enabled_default || single_map))
            show_name.emplace(m.id, m.display);
    }
}

static const MapInfo* find_map_info(const char* id) {
    for (const auto& m : g_map_info)
        if (std::string_view(m.id) == id)
            return &m;
    return nullptr;
}

static bool map_enabled(const char* id) {
    const MapInfo* m = find_map_info(id);
    if (!m || !m->compiled)
        return false;
    return show_name.find(id) != show_name.end();
}

// Every bench case gets the display name from the dispatcher, eliminating
// typeid demangling/prefix matching (which was order-sensitive for emilib1m).
static thread_local const char* g_current_map_name = nullptr;
static thread_local int g_current_case = 0;

// ============================================================================
// [sec-05] RNG (sfc64 / MRNG Selection) & Wall-Clock Timer (now2sec)
// ============================================================================
#ifndef RT
#define RT 2 // 2 wyrand 1 sfc64 3 RomuDuoJr 4 Lehmer64 5 mt19937_64
#endif

#if RT == 1
#define MRNG sfc64
#elif RT == 2
#define MRNG WyRand
#elif RT == 3
#define MRNG RomuDuoJr
#else
#define MRNG Lehmer64
#endif

// this is probably the fastest high quality 64bit random number generator that exists.
// Implements Small Fast Counting v4 RNG from PractRand.
#if defined(__SIZEOF_INT128__)
// GCC/Clang extension; __extension__ keeps -Wpedantic quiet about __int128 in
// the 64x64->128 multiply below.
__extension__ typedef unsigned __int128 emh_uint128_t;
#endif

class sfc64 {
public:
    using result_type = uint64_t;

    // no copy ctors so we don't accidentally get the same random again
    sfc64(sfc64 const&) = delete;
    sfc64& operator=(sfc64 const&) = delete;

    sfc64(sfc64&&) = default;
    sfc64& operator=(sfc64&&) = default;

    sfc64(std::array<uint64_t, 4> const& state) : m_a(state[0]), m_b(state[1]), m_c(state[2]), m_counter(state[3]) {}

    static constexpr uint64_t(min)() { return (std::numeric_limits<uint64_t>::min)(); }
    static constexpr uint64_t(max)() { return (std::numeric_limits<uint64_t>::max)(); }

    sfc64() : sfc64(UINT64_C(0x853c49e6748fea9b)) {}

    sfc64(uint64_t seed) : m_a(seed), m_b(seed), m_c(seed), m_counter(1) {
        for (int i = 0; i < 12; ++i) {
            operator()();
        }
    }

    void seed() { *this = sfc64{std::random_device{}()}; }

    uint64_t operator()() noexcept {
        auto const tmp = m_a + m_b + m_counter++;
        m_a = m_b ^ (m_b >> right_shift);
        m_b = m_c + (m_c << left_shift);
        m_c = rotl(m_c, (int)rotation) + tmp;
        return tmp;
    }

    // this is a bit biased, but for our use case that's not important.
    uint64_t operator()(uint64_t boundExcluded) noexcept {
#ifdef __SIZEOF_INT128__
        return static_cast<uint64_t>(
            (static_cast<emh_uint128_t>(operator()()) * static_cast<emh_uint128_t>(boundExcluded)) >> 64u);
#elif _WIN32
        uint64_t high;
        uint64_t a = operator()();
        _umul128(a, boundExcluded, &high);
        return high;
#endif
    }

    std::array<uint64_t, 4> state() const { return {m_a, m_b, m_c, m_counter}; }

    void state(std::array<uint64_t, 4> const& s) {
        m_a = s[0];
        m_b = s[1];
        m_c = s[2];
        m_counter = s[3];
    }

private:
    template <typename T> T rotl(T const x, uint32_t k) { return (x << k) | (x >> (8 * sizeof(T) - k)); }

    static constexpr int rotation = 24;
    static constexpr int right_shift = 11;
    static constexpr int left_shift = 3;
    uint64_t m_a;
    uint64_t m_b;
    uint64_t m_c;
    uint64_t m_counter;
};

static inline double now2sec() {
#if _WIN32
    FILETIME ft;
#if _WIN32_WINNT >= 0x0602
    GetSystemTimePreciseAsFileTime(&ft);
#else
    GetSystemTimeAsFileTime(&ft);
#endif /* Windows 8  */

    /* `t := (low + high * 0x1p32) / 10000`  */
    double t = (double)ft.dwLowDateTime + (double)ft.dwHighDateTime * 0x1p32;

    /* 11644473600000 is number of milliseconds from 1601-01-01T00:00:00Z
     * (the NT epoch) to 1970-01-01T00:00:00Z (the Unix Epoch).  */
    return (t / 10000'000 - 11644473600);
#elif __linux__
    // Wall clock (monotonic), not CPU time: Windows/Unix branches use wall
    // clock too, and only wall clock is comparable across platforms.
    struct timespec ts = {0, 0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
#elif __unix__
    struct timeval start;
    gettimeofday(&start, NULL);
    return start.tv_sec + start.tv_usec / 1000000.0;
#else
    auto tp = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::microseconds>(tp).count() / 1000000.0;
#endif
}

// ============================================================================
// [sec-06] Workload Implementations (bench_* + Local Helpers)
// ============================================================================
// Each case carries a case-NN anchor matching its case number in MB_CASE_LIST.
// Small file-local helpers sit directly above the case that uses them.

// ----------------------------------------------------------------------------
// [case-06] bench_insert
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_insert() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    HMAP hmap;
    printf("    %20s:\n", map_name);

#if X86_64 || __MAC__
    uint32_t maxn = static_cast<uint32_t>(scaled_count(8000000, 3000000));
#else
    uint32_t maxn = static_cast<uint32_t>(scaled_count(3000000, 3000000));
#endif

    hmap.max_load_factor(g_config.max_load_factor);
    for (int i = 0; i < 3; i++) {
        auto nows = now2sec();
        {
            uint64_t RNDI = static_cast<uint64_t>(RND) + UINT64_C(15) + static_cast<uint64_t>(i);

            // Warmup phase - warm up cache before actual benchmark
            if (g_config.warmup_iterations > 0) {
                MRNG warmup_rng(RNDI + 1000);
                do_warmup(hmap, warmup_rng, g_config.warmup_iterations);
            }

            {
                if (g_config.enable_reserve)
                    hmap.reserve(maxn / 2);
                const size_t rss_before = current_rss_bytes();
                auto ts = now2sec();
                // Uniform workload for every map: operator[] dedupes, while
                // emilib's insert_unique skips the duplicate lookup entirely
                // (caller-asserted-unique fast path), so mixing the two made
                // maps run different workloads and diverge in final size.
                MRNG rng(RNDI);
                for (size_t n = 0; n < maxn; ++n)
                    hmap[static_cast<int>(rng())];

                const double insert_t = now2sec() - ts;
                printf("                (lf=%.2f) insert %7.2f", hmap.load_factor(), insert_t);
                fflush(stdout);

                // Record result for CSV/JSON output
                {
                    BenchResult r;
                    r.test_name = "insert";
                    r.hash_map_name = map_name;
                    r.time_sec = insert_t;
                    r.operations = maxn;
                    r.throughput = maxn / r.time_sec;
                    r.load_factor = hmap.load_factor();
                    r.map_size = static_cast<size_t>(hmap.size());
                    r.memory_bytes = current_rss_bytes() - rss_before;
                    g_results.push_back(r);
                }
            }
            {
                auto ts = now2sec();
                MRNG rng(RNDI);
                for (size_t n = 0; n < maxn * 9 / 10; ++n)
                    hmap.erase(static_cast<int>(rng()));
                const double erase_t = now2sec() - ts;
                printf(", remove 90%% %7.2f", erase_t);
                fflush(stdout);
                // erase attempts target the same key stream as inserts;
                // duplicates in the stream leave a small remainder.
                verify((size_t)hmap.size() < maxn, "insert/erase90 sanity");

                // Record result
                {
                    BenchResult r;
                    r.test_name = "erase_90pct";
                    r.hash_map_name = map_name;
                    r.time_sec = erase_t;
                    r.operations = maxn * 9 / 10;
                    r.throughput = static_cast<double>(r.operations) / r.time_sec;
                    r.load_factor = hmap.load_factor();
                    // Survivor count distinguishes the 1M/10M/100M tiers in
                    // the aggregation group key (deterministic across maps).
                    r.map_size = static_cast<size_t>(hmap.size());
                    g_results.push_back(r);
                }
            }
            {
                auto ts = now2sec();
                MRNG rng(RNDI + 1);
                for (size_t n = 0; n < maxn; ++n)
                    (void)hmap.emplace(static_cast<int>(rng()), 0);
                const double reinsert_t = now2sec() - ts;
                printf(", reinsert %7.2f", reinsert_t);

                // Same RNG stream for every map, so the final size is
                // deterministic; a map that mis-inserts will diverge here.
                check_consistent("insert reinsert size " + std::to_string(maxn), (uint64_t)hmap.size());

                // Record result
                {
                    BenchResult r;
                    r.test_name = "reinsert";
                    r.hash_map_name = map_name;
                    r.time_sec = reinsert_t;
                    r.operations = maxn;
                    r.throughput = maxn / r.time_sec;
                    r.load_factor = hmap.load_factor();
                    r.map_size = static_cast<size_t>(hmap.size());
                    g_results.push_back(r);
                }
            }
            {
                auto ts = now2sec();
                hmap.clear();
                const double clear_t = now2sec() - ts;
                printf(", clear %8.3f", clear_t);
            }
        }
        printf(" %.2fM, total %7.2f s\n", maxn / 1000000.0, now2sec() - nows);
        maxn *= 2;
    }
}

// ----------------------------------------------------------------------------
// [case-11] bench_AccidentallyQuadratic
// ----------------------------------------------------------------------------
template <typename HMAP, bool unique = false> static void bench_AccidentallyQuadratic() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    auto nows = now2sec();
    sfc64 rng(12345);

    const size_t n_insert = scaled_count(10'000'000, 1'000'000);
    HMAP hmap;
    hmap.max_load_factor(max_lf);
    for (size_t n = 0; n < n_insert; ++n) {
        hmap[static_cast<int>(rng())];
    }
    double t_insert = now2sec() - nows;
    if (n_insert == 10'000'000)
        verify(9988513 == hmap.size(), "AccidentallyQuadratic distinct count");
    else
        check_consistent("AccidentallyQuadratic distinct count " + std::to_string(n_insert), hmap.size());

    // bench.beginMeasure("iterate");
    uint64_t sum = 0;
    for (auto const& kv : hmap) {
        sum += (uint64_t)kv.first + (uint64_t)kv.second;
    }
    double t_iterate = now2sec() - nows - t_insert;
    if (n_insert == 10'000'000)
        verify(sum == UINT64_C(18446739465311920326), "AccidentallyQuadratic iteration sum");
    else
        check_consistent("AccidentallyQuadratic iteration sum " + std::to_string(n_insert), sum);

#if CXX17
    //    bench.beginMeasure("iterate & copy");
    HMAP map2;
    for (auto const& kv : hmap) {
        if constexpr (unique)
            map2.insert_unique(kv.first, kv.second);
        else
            map2.emplace(kv.first, kv.second);
    }
    double t_copy = now2sec() - nows - t_insert - t_iterate;
    verify(hmap.size() == map2.size(), "AccidentallyQuadratic copy size");
#endif
    const double total_t = now2sec() - nows;
    printf(" insert %7.2f, iterate %6.2f, copy %7.2f, total %7.2f s\n", t_insert, t_iterate,
#if CXX17
           t_copy,
#else
           0.0,
#endif
           total_t);
    {
        BenchResult r;
        r.test_name = "AccidentallyQuadratic";
        r.hash_map_name = map_name;
        r.time_sec = total_t;
        r.operations = n_insert + 2 * hmap.size(); // insert + iterate + copy
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = hmap.size();
        r.load_factor = hmap.load_factor();
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-13] bench_InsertEraseBegin
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_InsertEraseBegin() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    size_t max_n = scaled_count(1000000, 125000);
    auto nows = now2sec();
    size_t total_ops = 0;
    size_t last_size = 0;

    for (uint64_t i = 0; i < 3; ++i) {
        auto starts = now2sec();
        HMAP hmap;
        hmap.max_load_factor(max_lf);
        MRNG rng(987654321ull + i * i * i);

        // benchmark randomly inserting & erasing begin
        for (size_t j = 0; j < max_n / 5; ++j) {
            (void)hmap.emplace((int64_t)rng(), 0);
            ++total_ops;
        }

        for (size_t j = 0; j < max_n; ++j) {
            hmap.erase(hmap.begin());
            (void)hmap.emplace((int64_t)rng(), 0);
            total_ops += 2;
        }

        last_size = hmap.size();
        printf("\n                %.2f loadf = %.2f mapsize = %d time %7.2f s", ((double)max_n / 1000000.0),
               hmap.load_factor(), (int)hmap.size(), now2sec() - starts);
        // NOTE: no cross-map size check here -- erase(begin()) targets depend on
        // iteration order, so the surviving key set legitimately differs per map.
        max_n *= 5;
    }

    const double elapsed = now2sec() - nows;
    printf(", total %7.2f s\n", elapsed);
    {
        BenchResult r;
        r.test_name = "InsertEraseBegin";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = total_ops;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = last_size;
        r.adversarial = true;
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-12] bench_InsertEraseContinue
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_InsertEraseContinue() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    size_t max_n = scaled_count(400000, 130000);
    auto nows = now2sec();
    size_t total_ops = 0;
    size_t last_size = 0;

    for (uint64_t i = 0; i < 3; ++i) {
        auto starts = now2sec();
        HMAP hmap;
        hmap.max_load_factor(max_lf);
        // hmap.reserve((std::size_t)(max_n * .));
        MRNG rng(2345ull + i * i * i);

        // benchmark randomly inserting & erasing begin
        for (size_t j = 0; j < max_n / 3; ++j) {
            (void)hmap.emplace((int)rng(), 0);
            ++total_ops;
        }

        auto key = hmap.begin()->first;
        for (size_t j = max_n; j > 0; j--) {
            auto it = hmap.find(key);
            if (it == hmap.end()) {
                it = hmap.begin();
                key = it->first;
            }

            if constexpr (std::is_void_v<decltype(hmap.erase(it))>) {
                hmap.erase(it);
                if (++it != hmap.end())
                    key = it->first;
            } else {
                it = hmap.erase(it);
                if (it != hmap.end())
                    key = it->first;
            }

            (void)hmap.emplace((int)rng(), 0);
            total_ops += 3;
        }

        last_size = hmap.size();
        printf("\n                %.2f loadf = %.2f mapsize = %d time %7.2f", ((double)max_n / 1000000.0),
               hmap.load_factor(), (int)hmap.size(), now2sec() - starts);
        // NOTE: no cross-map size check here -- find/begin erase targets depend on
        // iteration order, so the surviving key set legitimately differs per map
        // (verified: h7=6498905 vs emilib2=6498733 at the 19.6M tier).
        max_n *= 7;
    }

    const double elapsed = now2sec() - nows;
    printf(", total %7.2f s\n", elapsed);
    {
        BenchResult r;
        r.test_name = "InsertEraseContinue";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = total_ops;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = last_size;
        r.adversarial = true;
        g_results.push_back(r);
    }
}

// Helpers for case-07 bench_randomInsertErase
template <typename T> struct as_bits_t {
    T value;
};

template <typename T> as_bits_t<T> as_bits(T value) {
    return as_bits_t<T>{value};
}

template <typename T> std::ostream& operator<<(std::ostream& os, as_bits_t<T> const& t) {
    os << std::bitset<sizeof(t.value) * 8>(t.value);
    return os;
}

template <class RandomIt, class URBG> static void rshuffle(RandomIt first, RandomIt last, URBG&& g) {
    typedef typename std::iterator_traits<RandomIt>::difference_type diff_t;
    typedef std::uniform_int_distribution<diff_t> distr_t;
    typedef typename distr_t::param_type param_t;

    distr_t D;
    diff_t n = last - first;
    for (diff_t i = n - 1; i > 0; --i) {
        using std::swap;
        swap(first[i], first[D(g, param_t(0, i))]);
    }
}

template <class ForwardIt, class T> static void iotas(ForwardIt first, ForwardIt last, T value) {
    while (first != last) {
        *first++ = value;
        ++value;
    }
}

// ----------------------------------------------------------------------------
// [case-07] bench_randomInsertErase
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_randomInsertErase() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    HMAP hmap;
    printf("    %20s:", map_name);

    auto nows = now2sec();
    double erase1 = 0, erase2 = 0;
    size_t total_ops = 0;
    size_t final_size = 0;

    if (1) {
        uint32_t min_n = static_cast<uint32_t>(scaled_count(900000, 170000));
        uint32_t max_loop = min_n << 5;
        hmap.max_load_factor(max_lf);
        for (uint64_t j = 0; j < 5; ++j) {
            const uint64_t rndj = RND + 6 + j;
            MRNG rng(rndj);
            MRNG rng2(rndj);
            // each iteration, set 4 new random bits.
            // std::cout << (i + 1) << ". " << as_bits(bitMask) << std::endl;
            auto maxn = min_n * (50 + j * 9) / 100;
            for (size_t i = 0; i < maxn / 8; ++i) {
                (void)hmap.emplace(rng(), 0);
                ++total_ops;
            }

            // auto ts = now2sec();
            maxn = max_loop * 10 / (10 + 4 * j);
            // benchmark randomly inserting & erasing
            for (size_t i = 0; i < maxn; ++i) {
                (void)hmap.emplace(rng(), 0);
                hmap.erase(rng2());
                total_ops += 2;
            }
            //            printf("    %8u %2d M time %.3f s hmap size %8d loadf = %.2f\n",
            //                    maxn, int(min_n / 1000000), now2sec() - ts, (int)hmap.size(), hmap.load_factor());
            min_n *= 2;
            hmap.clear();
        }

        erase1 = now2sec() - nows;
    }

    {
        HMAP map2;
        map2.max_load_factor(max_lf);
        std::vector<int> bits(64, 0);
        iotas(bits.begin(), bits.end(), 0);
        sfc64 rng(999);

#if 0
        for (auto &v : bits) v = rng();
#else
        rshuffle(bits.begin(), bits.end(), rng);
#endif

        nows = now2sec();
        uint64_t bitMask = 0;
        auto bitsIt = bits.begin();
        // size_t const expectedFinalSizes[] = {7, 127, 2084, 32722, 524149, 8367491};
        size_t const max_n = scaled_count(18000000, 3400000);

        for (int i = 0; i < 6; ++i) {
            for (int b = 0; b < 4; ++b) {
                bitMask |= UINT64_C(1) << *bitsIt++;
            }

            //            auto ts = now2sec();
            for (size_t j = 0; j < max_n; ++j) {
                (void)map2.emplace(rng() & bitMask, 0);
                map2.erase(rng() & bitMask);
                total_ops += 2;
            }
            //            printf("    %02d bits  %2d M time %.3f s hmap size %d loadf = %.2f\n",
            //                    int(std::bitset<64>(bitMask).count()), int(max_n / 1000000), now2sec() - ts,
            //                    (int)map2.size(), map2.load_factor());
        }
        // Key stream is fixed, so the churn-steady-state size is deterministic.
        check_consistent("randomInsertErase final size", map2.size());
        final_size = map2.size();
        erase2 = now2sec() - nows;
    }

    printf(" erase time %7.2f + %7.2f, total %7.2f s\n", erase1, erase2, erase1 + erase2);
    {
        BenchResult r;
        r.test_name = "randomInsertErase";
        r.hash_map_name = map_name;
        r.time_sec = erase1 + erase2;
        r.operations = total_ops;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = final_size;
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-14] bench_CreateInsert
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_CreateInsert() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    const std::array<size_t, 6> base_counts = {100, 1000, 10000, 100000, 1000000, 10000000};
    std::array<size_t, 6> counts;
    for (size_t i = 0; i < counts.size(); ++i)
        counts[i] = scaled_count(base_counts[i], i + 1 == counts.size() ? 2800000 : 1);

    MRNG rng(213 + RND);
    auto nows = now2sec(), erase1 = 0.;
    size_t res = 0;
    size_t total_ops = 0;
    for (size_t i = 0; i < counts.size(); ++i) {
        size_t count = counts[i];
        size_t repeats = counts.back() / count;
        total_ops += repeats * count;
        HMAP hmap;
        hmap.max_load_factor(max_lf);

        for (size_t j = 0; j < repeats; ++j) {
            for (size_t n = 0; n < count; ++n)
                hmap[static_cast<int>(rng())];
            res += (size_t)hmap.size();
        }
    }
    erase1 = now2sec() - nows;
    nows = now2sec();

    MRNG rng2(213 + RND);
    for (size_t i = 0; i < counts.size(); ++i) {
        size_t count = counts[i];
        size_t repeats = counts.back() / count;
        HMAP hmap;
        hmap.max_load_factor(max_lf);

        for (size_t j = 0; j < repeats; ++j) {
            for (size_t n = 0; n < count; ++n)
                hmap[static_cast<int>(rng2())];
            res += (size_t)hmap.size();
            hmap.clear();
        }
    }

    verify(res != 0, "CreateInsert res");
    check_consistent("CreateInsert size sum", (uint64_t)res);
    auto erase2 = now2sec() - nows;
    printf(" CreateInsert/InsertCreate %7.2f + %7.2f, total %7.2f s\n", erase1, erase2, erase1 + erase2);
    {
        BenchResult r;
        r.test_name = "CreateInsert";
        r.hash_map_name = map_name;
        r.time_sec = erase1 + erase2;
        r.operations = total_ops * 2;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = 0;
        g_results.push_back(r);
    }
}

// Helpers for case-15 bench_udb3
static inline uint32_t udb_hash32(uint32_t key) {
#if 0
    key += ~(key << 15);
    key ^=  (key >> 10);
    key +=  (key << 3);
    key ^=  (key >> 6);
    key += ~(key << 11);
    key ^=  (key >> 16);
    return key;
#else
    uint64_t x = key;
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (uint32_t)x;
#endif
}

static inline uint32_t udb_get_key(const uint32_t n, const uint32_t x) {
#if 0
    return udb_hash32(x % (n>>2));
#else
    return (uint32_t)((x % (n >> 2)) * 0x45D9F3B);
#endif
}

static uint64_t splitmix64(uint64_t& x) {
    uint64_t z = (x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

struct Hash32 {
    // using is_avalanching = void;
    inline size_t operator()(const uint32_t x) const { return x; }
};

static constexpr uint32_t x0 = (uint32_t)RND;

// ----------------------------------------------------------------------------
// [case-15] bench_udb3
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_udb3() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    const auto nows = now2sec();
    constexpr uint32_t n_cp = 11;
    const uint32_t N = static_cast<uint32_t>(scaled_count(100000000, 22000000));
    uint32_t n0 = static_cast<uint32_t>(scaled_count(10000000, 100));
    if (n0 >= N)
        n0 = N / 2;
    const uint32_t step = (N - n0) / (n_cp - 1);
    const uint32_t last_n = n0 + (n_cp - 1) * step;

    HMAP h;
    h.max_load_factor(max_lf);
    uint64_t z = 0, x = x0;
    for (uint32_t j = 0, i = 0, n = n0; j < n_cp; ++j, n += step) {
        // Alternate insert/update and emplace+erase segments so both paths run
        // even with the default odd seed.
        const bool del_mode = ((x0 + j) % 2 == 0);
        for (; i < n; ++i) {
            const uint64_t y = splitmix64(x);
            const uint32_t key = udb_get_key(n, (uint32_t)y);
            if (del_mode) {
                auto p = h.emplace(key, i);
                if (!p.second)
                    h.erase(p.first);
                z += p.second;
            } else {
                z += ++h[key];
            }
        }
    }

    const double elapsed = now2sec() - nows;
    printf(" z = %d loadf = %.2f, total %7.2f s\n", (int)z, h.load_factor(), elapsed);
    verify(z > 0, "udb3 z > 0");
    check_consistent("udb3 z", z);
    {
        BenchResult r;
        r.test_name = "udb3";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = last_n;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.load_factor = h.load_factor();
        r.map_size = h.size();
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-08] bench_randomDistinct2
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_randomDistinct2() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    HMAP hmap;
    printf("    %20s:", map_name);

#if X86_64 || __MAC__
    const size_t n = scaled_count(50000000, 9000000);
#else
    const size_t n = scaled_count(50000000, 5000000);
#endif
    auto nows = now2sec();
    MRNG rng(RND + 786512);

    hmap.max_load_factor(max_lf);
    [[maybe_unused]] int checksum;
    {
        // auto ts = now2sec();
        checksum = 0;
        size_t const max_rng = n / 20;
        for (size_t i = 0; i < n; ++i) {
            checksum += ++hmap[static_cast<int>(rng(max_rng))];
        }
        //        printf("     05%% distinct %.3f s loadf = %.2f, size = %d\n", now2sec() - ts, hmap.load_factor(),
        //        (int)hmap.size());
        if (RND == 123 && n == 50000000)
            verify(549953097 == checksum, "distinct 05% checksum");
        else
            check_consistent("distinct 05% checksum", static_cast<uint64_t>(checksum));
    }

    {
        hmap.clear();
        // auto ts = now2sec();
        checksum = 0;
        size_t const max_rng = n / 4;
        for (size_t i = 0; i < n; ++i) {
            checksum += ++hmap[static_cast<int>(rng(max_rng))];
        }
        //        printf("     25%% distinct %.3f s loadf = %.2f, size = %d\n", now2sec() - ts, hmap.load_factor(),
        //        (int)hmap.size());
        if (RND == 123 && n == 50000000)
            verify(149998262 == checksum, "distinct 25% checksum");
        else
            check_consistent("distinct 25% checksum", static_cast<uint64_t>(checksum));
    }

    {
        hmap.clear();
        // auto ts = now2sec();
        checksum = 0;
        size_t const max_rng = n / 2;
        for (size_t i = 0; i < n; ++i) {
            checksum += ++hmap[static_cast<int>(rng(max_rng))];
        }
        //        printf("     50%% distinct %.3f s loadf = %.2f, size = %d\n", now2sec() - ts, hmap.load_factor(),
        //        (int)hmap.size());
        if (RND == 123 && n == 50000000)
            verify(99994827 == checksum, "distinct 50% checksum");
        else
            check_consistent("distinct 50% checksum", static_cast<uint64_t>(checksum));
    }

    {
        hmap.clear();
        // auto ts = now2sec();
        checksum = 0;
        for (size_t i = 0; i < n; ++i) {
            checksum += ++hmap[static_cast<int>(rng())];
        }
        //        printf("    100%% distinct %.3f s loadf = %.2f, size = %d\n", now2sec() - ts, hmap.load_factor(),
        //        (int)hmap.size());
        if (RND == 123 && n == 50000000)
            verify(50290416 == checksum, "distinct 100% checksum");
        else
            check_consistent("distinct 100% checksum", static_cast<uint64_t>(checksum));
    }
    // #endif

    const double elapsed = now2sec() - nows;
    printf(" time %7.2f s\n", elapsed);
    {
        BenchResult r;
        r.test_name = "randomDistinct2";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = n * 4;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.load_factor = hmap.load_factor();
        r.map_size = hmap.size();
        g_results.push_back(r);
    }
}

#define CODE_FOR_NUCLEOTIDE(nucleotide) (" \0 \1\3  \2"[nucleotide & 0x7])

// Helpers for case-09 bench_knucleotide
template <typename HMAP> static size_t kcount(const std::vector<char>& poly, const std::string& oligo) {

    HMAP hmap;
    hmap.max_load_factor(max_lf);

    uint64_t key = 0;
    const uint64_t mask = ((uint64_t)1 << 2 * oligo.size()) - 1;

    // For the first several nucleotides we only need to append them to key in
    // preparation for the insertion of complete oligonucleotides to hmap.
    for (size_t i = 0; i < oligo.size() - 1; ++i)
        key = (key << 2 & mask) | (uint64_t)poly[i];

    // Add all the complete oligonucleotides of oligo.size() to
    // hmap and update the count for each oligonucleotide.
    for (size_t i = oligo.size() - 1; i < poly.size(); ++i) {
        key = (key << 2 & mask) | (uint64_t)poly[i];
        ++hmap[key];
    }

    // Generate the key for oligonucleotide.
    key = 0;
    for (size_t i = 0; i < oligo.size(); ++i) {
        key = (key << 2) | (uint64_t)CODE_FOR_NUCLEOTIDE(oligo[i]);
    }

    if (oligo == "GGT")
        printf(" (lf=%.2f) ", hmap.load_factor());

    return hmap[key];
}

static int state = 42;
static inline int fasta_next() {
    static constexpr int IM = 139968, IA = 3877, IC = 29573;

    state = (state * IA + IC) % IM;
    float p = (float)state * (1.0f / IM);
    return (p >= 0.3029549426680f) + (p >= 0.5009432431601f) + (p >= 0.6984905497992f);
}

// ----------------------------------------------------------------------------
// [case-09] bench_knucleotide
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_knucleotide() {
    const size_t n = scaled_count(50000000, 8100000);

    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    state = static_cast<int>(RND);
    for (size_t i = 0; i < n * 3; ++i)
        (void)fasta_next();

    std::vector<char> poly(n * 5);
    for (size_t i = 0; i < poly.size(); ++i) {
        poly[i] = (char)fasta_next();
    }

    auto nows = now2sec();
    size_t ans = 0;
    ans += kcount<HMAP>(poly, "GGTATTTTAATTTATAGT");
    ans += kcount<HMAP>(poly, "GGTATTTTAATT");
    ans += kcount<HMAP>(poly, "GGTATT");
    ans += kcount<HMAP>(poly, "GGTA");
    ans += kcount<HMAP>(poly, "GGT");
    const double elapsed = now2sec() - nows;
    printf(" ans = %d time %7.2f s\n", (int)ans, elapsed);
    verify(ans > 0, "knucleotide ans > 0");
    check_consistent("knucleotide ans", (uint64_t)ans);
    {
        // Each kcount does one ++hmap[key] per window plus one final lookup.
        const size_t oligo_lens[] = {18, 12, 6, 4, 3};
        size_t total_ops = 0;
        for (size_t len : oligo_lens)
            total_ops += poly.size() - len + 2;
        BenchResult r;
        r.test_name = "knucleotide";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = total_ops;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = 0;
        g_results.push_back(r);
    }
}

// Helpers for case-10 bench_GameOfLife
class vec2 {
    uint32_t m_xy;

public:
    constexpr vec2(uint16_t x, uint16_t y) : m_xy{static_cast<uint32_t>(x) << 16U | y} {}

    constexpr explicit vec2(uint32_t xy) : m_xy(xy) {}

    [[nodiscard]] constexpr auto pack() const -> uint32_t { return m_xy; };

    [[nodiscard]] constexpr auto add_x(uint16_t x) const -> vec2 {
        return vec2{m_xy + (static_cast<uint32_t>(x) << 16U)};
    }

    [[nodiscard]] constexpr auto add_y(uint16_t y) const -> vec2 {
        return vec2{(m_xy & 0xffff0000) | ((m_xy + y) & 0xffff)};
    }

    template <typename Op> constexpr void for_each_surrounding(Op&& op) const {
        uint32_t v = m_xy;

        uint32_t upper = (v & 0xffff0000U);
        uint32_t l1 = (v - 1) & 0xffffU;
        uint32_t l2 = v & 0xffffU;
        uint32_t l3 = (v + 1) & 0xffffU;

        op((upper - 0x10000) | l1);
        op((upper - 0x10000) | l2);
        op((upper - 0x10000) | l3);

        op(upper | l1);
        // op(upper | l2);
        op(upper | l3);

        op((upper + 0x10000) | l1);
        op((upper + 0x10000) | l2);
        op((upper + 0x10000) | l3);
    }
};

#include "has_member.hpp"
template <typename HMAP>
static void game_of_life(const char* name, size_t nsteps, size_t finalPopulation, HMAP& map1,
                         std::vector<vec2> cells, size_t* ops_out = nullptr, bool check_exact = true) {
    auto add_op = [&](size_t n = 1) {
        if (ops_out)
            *ops_out += n;
    };
    map1.clear();
    auto map2 = map1;

    for (auto& v : cells) {
        v = v.add_x(UINT16_MAX / 2).add_y(UINT16_MAX / 2);
        map1[v.pack()] = true;
        add_op();
        v.for_each_surrounding([&](uint32_t xy) {
            (void)map1.emplace(xy, false);
            add_op();
        });
    }

    auto* m1 = &map1;
    auto* m2 = &map2;
    for (size_t i = 0; i < nsteps; ++i) {
        for (auto const& kv : *m1) {
            auto const& pos = kv.first;
            const auto alive = kv.second;
            int neighbors = 0;
            vec2{pos}.for_each_surrounding([&](uint32_t xy) {
                auto x = m1->find(xy);
                add_op();
                if (x != m1->end()) {
                    neighbors += x->second;
                }
            });
            if ((alive && neighbors == 2) || neighbors == 3) {
                (*m2)[pos] = true;
                add_op();
                vec2{pos}.for_each_surrounding([&](uint32_t xy) {
                    (void)m2->emplace(xy, false);
                    add_op();
                });
            }
        }
        m1->clear();
        std::swap(m1, m2);
    }

    [[maybe_unused]] size_t count = 0;
    for (auto const& kv : *m1) {
        count += kv.second;
    }
    if (check_exact) {
        verify(finalPopulation == count, "GameOfLife final population");
    } else {
        verify(count > 0, "GameOfLife non-empty");
        check_consistent(std::string("GameOfLife ") + name + " final population", static_cast<uint64_t>(count));
    }
}

// ----------------------------------------------------------------------------
// [case-10] bench_GameOfLife
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_GameOfLife() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    HMAP hmap;
    hmap.max_load_factor(max_lf);
    size_t total_ops = 0;
    const bool full_scale = g_config.data_scale == kScaleFull;
    const double game_factor = std::pow(static_cast<double>(g_config.data_scale), 0.65);
    auto steps_of = [game_factor](size_t base) {
        const double v = static_cast<double>(base) * game_factor;
        size_t out = v < 1.0 ? 0 : static_cast<size_t>(v + 0.5);
        return out < 1 ? 1 : out;
    };
    auto stastabilizing = now2sec();
    {
        // https://conwaylife.com/wiki/R-pentomino
        game_of_life("R-pentomino", steps_of(1103), 116, hmap,
                     {{1, 0}, {2, 0}, {0, 1}, {1, 1}, {1, 2}}, &total_ops, full_scale);

        // https://conwaylife.com/wiki/Acorn
        game_of_life("Acorn", steps_of(5206), 633, hmap,
                     {{1, 0}, {3, 1}, {0, 2}, {1, 2}, {4, 2}, {5, 2}, {6, 2}}, &total_ops, full_scale);

        // https://conwaylife.com/wiki/Jaydot
        game_of_life("Jaydot", steps_of(6929), 1124, hmap,
                     {{1, 0}, {2, 0}, {0, 1}, {1, 1}, {2, 1}, {1, 3}, {1, 4}, {2, 4}, {0, 5}}, &total_ops,
                     full_scale);

        // https://conwaylife.com/wiki/Bunnies
        game_of_life("Bunnies", steps_of(17332), 1744, hmap,
                     {{0, 0}, {6, 0}, {2, 1}, {6, 1}, {2, 2}, {5, 2}, {7, 2}, {1, 3}, {3, 3}}, &total_ops,
                     full_scale);

        const double stabilize_t = now2sec() - stastabilizing;
        printf(" stastabilizing = %7.2f", stabilize_t);
    }

    auto grow = now2sec();
    {
        auto map1 = hmap;
        // https://conwaylife.com/wiki/Gotts_dots
        game_of_life("Gotts dots", steps_of(2000), 4599, map1,
                     {
                         {0, 0},    {0, 1},    {0, 2},                                                           // 1
                         {4, 11},   {5, 12},   {6, 13},   {7, 12},   {8, 11},                                    // 2
                         {9, 13},   {9, 14},   {9, 15},                                                          // 3
                         {185, 24}, {186, 25}, {186, 26}, {186, 27}, {185, 27}, {184, 27}, {183, 27}, {182, 26}, // 4
                         {179, 28}, {180, 29}, {181, 29}, {179, 30},                                             // 5
                         {182, 32}, {183, 31}, {184, 31}, {185, 31}, {186, 31}, {186, 32}, {186, 33}, {185, 34}, // 6
                         {175, 35}, {176, 36}, {170, 37}, {176, 37}, {171, 38}, {172, 38}, {173, 38}, {174, 38},
                         {175, 38}, {176, 38}, // 7
                     }, &total_ops, full_scale);

        // https://conwaylife.com/wiki/Puffer_2
        game_of_life("Puffer 2", steps_of(2000), 7400, map1,
                     {
                         {1, 0}, {2, 0}, {3, 0},  {15, 0}, {16, 0}, {17, 0}, // line 0
                         {0, 1}, {3, 1}, {14, 1}, {17, 1},                   // line 1
                         {3, 2}, {8, 2}, {9, 2},  {10, 2}, {17, 2},          // line 2
                         {3, 3}, {8, 3}, {11, 3}, {17, 3},                   // line 3
                         {2, 4}, {7, 4}, {16, 4},                            // line 4
                     }, &total_ops, full_scale);
    }

    const double grow_t = now2sec() - grow;
    const double total_t = now2sec() - stastabilizing;
    printf(", grow = %7.2f, total %7.2f s\n", grow_t, total_t);
    {
        BenchResult r;
        r.test_name = "GameOfLife";
        r.hash_map_name = map_name;
        r.time_sec = total_t;
        r.operations = total_ops;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = 0;
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-04] bench_copy
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_copy() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    size_t result = 0;
    sfc64 rng(987);

    const int KN = static_cast<int>(scaled_sqrt_count(1, 1));
    const int KL = static_cast<int>(scaled_sqrt_count(20000, 700));
    const size_t source_n = scaled_sqrt_count(60000, 60000);
    HMAP mapSource(scaled_count(1250, 16));
    mapSource.max_load_factor(max_lf);
    uint64_t rememberKey = 0;
    for (size_t i = 0; i < source_n; ++i) {
        auto key = rng();
        if (i == source_n / 2) {
            rememberKey = key;
        }
        mapSource[key] = (int)i;
    }

    auto nows = now2sec();
    size_t total_ops = 0;
    HMAP mapForCopy = mapSource;
    total_ops += mapSource.size();
    for (int n = 0; n < KL; ++n) {
        HMAP m = mapForCopy;
        total_ops += mapForCopy.size() + 1; // copy elements + m[rememberKey] lookup
        result += (size_t)m.size() + (size_t)m[rememberKey];
        for (int i = 0; i < KN; i++) { // with different load factor
            mapForCopy[rng()] = (int)rng();
            ++total_ops;
        }
    }
    //    assert(result == 300019900);
    auto copyt = now2sec();

    mapForCopy = mapSource;
    total_ops += mapSource.size();
    HMAP m;
    for (int n = 0; n < KL; ++n) {
        m = mapForCopy;
        total_ops += mapForCopy.size() + 1; // copy elements + m[rememberKey] lookup
        result += (size_t)m.size() + (size_t)m[rememberKey];
        for (int i = 0; i < KN; i++) {
            mapForCopy[rng()] = (int)rng();
            ++total_ops;
        }
    }
    //    assert(result == 600039800);
    const double assign_t = now2sec() - copyt;
    const double total_t = copyt - nows + assign_t;
    check_consistent("copy result", result);
    printf("result = %d copy = %7.2f, assign = %7.2f s\n", int(result), copyt - nows, assign_t);
    {
        BenchResult r;
        r.test_name = "copy";
        r.hash_map_name = map_name;
        r.time_sec = total_t;
        r.operations = total_ops;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.load_factor = mapSource.load_factor();
        r.map_size = mapSource.size();
        g_results.push_back(r);
    }
}

// Helpers for case-02 bench_randomFindString and case-03 bench_randomEraseString
template <typename HMAP> static size_t runInsertEraseString(size_t max_n, size_t string_length, uint32_t bitMask) {
    MRNG rng(RND + 4);

    size_t verifier = 0;
    std::stringstream ss;
    ss << string_length << " bytes" << std::dec;

    std::string str(string_length, 'x');
    // Write the last 4-byte word so comparison takes a while, using memcpy to
    // avoid strict-aliasing/alignment UB.
    const size_t tail_offset = (string_length / 4 - 1) * sizeof(uint32_t);
    auto setTail = [&](uint32_t v) { std::memcpy(str.data() + tail_offset, &v, sizeof(v)); };

    HMAP hmap;
    hmap.max_load_factor(max_lf);

    //    auto ts = now2sec();
    for (size_t i = 0; i < max_n; ++i) {
        setTail(uint32_t(rng() & bitMask));
#if 0
        // create an entry.
        hmap[str] = 0;
        setTail(rng() & bitMask);
        auto it = hmap.find(str);
        if (it != hmap.end()) {
            ++verifier;
            hmap.erase(it);
        }
#else
        (void)hmap.emplace(str, 0);
        setTail(uint32_t(rng() & bitMask));
        verifier += (size_t)hmap.erase(str);
#endif
    }

    //    printf("%4zd bytes time %.2f, loadf = %.2f %d\n", string_length, now2sec() - ts, hmap.load_factor(),
    //    (int)hmap.size());
    return verifier;
}

template <typename HMAP>
static uint64_t randomFindInternalString(size_t numRandom, size_t const length, size_t numInserts,
                                         size_t numFindsPerInsert) {
    size_t constexpr NumTotal = 4;

    size_t const numFindsPerIter = numFindsPerInsert * NumTotal;

    sfc64 rng(RND + 3);

    size_t num_found = 0;

    std::array<bool, NumTotal> insertRandom = {false};
    for (size_t i = 0; i < numRandom; ++i) {
        insertRandom[i] = true;
    }

    sfc64 anotherUnrelatedRng(987654321);
    auto const anotherUnrelatedRngInitialState = anotherUnrelatedRng.state();
    sfc64 findRng(anotherUnrelatedRngInitialState);

    std::string str(length, 'y');
    // Use memcpy for the mutable tail word to avoid strict-aliasing/alignment UB.
    const size_t tail_offset = (length / 4 - 1) * sizeof(uint32_t);
    auto setTail = [&](uint32_t v) { std::memcpy(str.data() + tail_offset, &v, sizeof(v)); };

    HMAP hmap;
    hmap.max_load_factor(max_lf);
    {
        size_t i = 0;
        size_t findCount = 0;

        do {
            // insert NumTotal entries: some random, some sequential.
            std::shuffle(insertRandom.begin(), insertRandom.end(), rng);
            for (bool isRandomToInsert : insertRandom) {
                auto val = anotherUnrelatedRng();
                if (isRandomToInsert) {
                    setTail((uint32_t)rng());
                } else {
                    setTail(uint32_t(val));
                }
                hmap[str] = 1;
                ++i;
            }

            // the actual benchmark code which sohould be as fast as possible
            for (size_t j = 0; j < numFindsPerIter; ++j) {
                if (++findCount > i) {
                    findCount = 0;
                    findRng.state(anotherUnrelatedRngInitialState);
                }
                setTail((uint32_t)findRng());
                auto it = hmap.find(str);
                if (it != hmap.end()) {
                    num_found += it->second;
                }
            }
        } while (i < numInserts);
    }

    return num_found;
}

// ----------------------------------------------------------------------------
// [case-02] bench_randomFindString
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_randomFindString() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    auto nows = now2sec();
    auto now1 = nows, now2 = nows;
    uint64_t total_hits = 0;
    const size_t n1 = scaled_sqrt_count(300000, 65000);
    const size_t f1 = scaled_sqrt_count(60, 13);
    const size_t n2 = scaled_sqrt_count(60000, 13000);
    const size_t f2 = scaled_sqrt_count(600, 130);
    if (1) {
        total_hits += randomFindInternalString<HMAP>(4, 13, n1, f1);
        total_hits += randomFindInternalString<HMAP>(3, 13, n1, f1);
        total_hits += randomFindInternalString<HMAP>(2, 13, n1, f1);
        total_hits += randomFindInternalString<HMAP>(1, 13, n1, f1);
        total_hits += randomFindInternalString<HMAP>(0, 13, n1, f1);
        now1 = now2sec();
    }

    {
        total_hits += randomFindInternalString<HMAP>(4, 100, n2, f2);
        total_hits += randomFindInternalString<HMAP>(3, 100, n2, f2);
        total_hits += randomFindInternalString<HMAP>(2, 100, n2, f2);
        total_hits += randomFindInternalString<HMAP>(1, 100, n2, f2);
        total_hits += randomFindInternalString<HMAP>(0, 100, n2, f2);
        now2 = now2sec();
    }
    // Fixed find stream: every correct map must observe the same hit count.
    verify(total_hits > 0, "randomFindString hits > 0");
    check_consistent("randomFindString hits", total_hits);
    printf(" %7.2f + %7.2f, total %7.2f s\n", now1 - nows, now2 - now1, now2 - nows);
    {
        BenchResult r;
        r.test_name = "randomFindString";
        r.hash_map_name = map_name;
        r.time_sec = now2 - nows;
        // 5 calls per group; each loop inserts 4 entries then does f*4 finds.
        const size_t ops1 = ((n1 + 3) / 4) * 4 * (1 + f1);
        const size_t ops2 = ((n2 + 3) / 4) * 4 * (1 + f2);
        r.operations = (ops1 + ops2) * 5;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = 0;
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-03] bench_randomEraseString
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_randomEraseString() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    auto nows = now2sec();
    uint64_t total_erased = 0;
    const size_t n7 = scaled_count(6000000, 1000);
    const size_t n13 = scaled_count(6000000, 1000);
    const size_t n100 = scaled_count(3600000, 1000);
    const size_t n200 = scaled_count(2400000, 1000);
    const size_t n1000 = scaled_count(1800000, 1000);
    const size_t n24 = scaled_count(3000000, 1000);
    total_erased += runInsertEraseString<HMAP>(n7, 7, 0xfffff);
    total_erased += runInsertEraseString<HMAP>(n7, 8, 0xfffff);
    total_erased += runInsertEraseString<HMAP>(n13, 13, 0xfffff);
    total_erased += runInsertEraseString<HMAP>(n24, 24, 0xfffff);
    total_erased += runInsertEraseString<HMAP>(n100, 100, 0x4ffff);
    total_erased += runInsertEraseString<HMAP>(n200, 200, 0x3ffff);
    total_erased += runInsertEraseString<HMAP>(n1000, 1000, 0x7ffff);

    const double elapsed = now2sec() - nows;
    // Insert/erase streams are fixed: the successful-erase count must agree
    // across maps (a map that drops or duplicates entries diverges here).
    verify(total_erased > 0, "randomEraseString erased > 0");
    check_consistent("randomEraseString erased", total_erased);

    printf("time %7.2f s\n", elapsed);
    {
        BenchResult r;
        r.test_name = "randomEraseString";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = n7 * 2 + n13 + n24 + n100 + n200 + n1000;
        r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
        r.map_size = 0;
        g_results.push_back(r);
    }
}

// Helper for case-05 bench_randomFind
template <typename HMAP>
static uint64_t randomFindInternal(size_t numRandom, uint64_t bitMask, const size_t numInserts,
                                   const size_t numFindsPerInsert) {
    size_t constexpr NumTotal = 4;

    size_t const numFindsPerIter = numFindsPerInsert * NumTotal;

    sfc64 rng(RND + 2);

    size_t num_found = 0;
    HMAP hmap;
    hmap.max_load_factor(max_lf);
    std::array<bool, NumTotal> insertRandom = {false};
    for (size_t i = 0; i < numRandom; ++i) {
        insertRandom[i] = true;
    }

    sfc64 anotherUnrelatedRng(987654321);
    auto const anotherUnrelatedRngInitialState = anotherUnrelatedRng.state();
    sfc64 findRng(anotherUnrelatedRngInitialState);

    {
        size_t i = 0;
        size_t findCount = 0;

        do {
            // insert NumTotal entries: some random, some sequential.
            std::shuffle(insertRandom.begin(), insertRandom.end(), rng);
            for (bool isRandomToInsert : insertRandom) {
                const auto val = anotherUnrelatedRng();
                if (isRandomToInsert) {
                    hmap[rng() & bitMask] = static_cast<size_t>(1);
                } else {
                    hmap[val & bitMask] = static_cast<size_t>(1);
                }
            }
            i += insertRandom.size();

            // the actual benchmark code which sohould be as fast as possible
            for (size_t j = 0; j < numFindsPerIter; ++j) {
                if (++findCount > i) {
                    findCount = 0;
                    findRng.state(anotherUnrelatedRngInitialState);
                }
                num_found += (size_t)hmap.count(findRng() & bitMask);
            }
        } while (i < numInserts);
    }

    // Sink both the find outcome and the final size: returning only hmap.size()
    // let gcc prove the count() loop side-effect-free and delete it entirely
    // (small maps' count fully inlines), reporting 0.00s for cached stages.
    return num_found ^ (uint64_t)hmap.size() << 32;
}

// ----------------------------------------------------------------------------
// [case-01] bench_IterateIntegers
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_IterateIntegers() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    HMAP hmap;
    hmap.max_load_factor(max_lf);
    printf("    %20s:", map_name);

    const size_t num_iters = scaled_sqrt_count(50000, 5000);
    uint64_t result = 0;

    // Warmup phase
    if (g_config.warmup_iterations > 0) {
        MRNG warmup_rng(999);
        for (size_t n = 0; n < g_config.warmup_iterations / 10; ++n) {
            hmap[warmup_rng()] = n;
            for (const auto& keyVal : hmap) {
                (void)keyVal;
                result += 1;
            }
        }
        hmap.clear();
        result = 0;
    }

    // Single pass: repetition/statistics are handled globally in main
    // (--iter=N repeats the whole suite, results aggregated to best/median).
    const int reps = 1;
    double t_add = 1e30, t_remove = 1e30;
    std::vector<double> rep_times;
    for (int rep = 0; rep < reps; ++rep) {
        hmap.clear();
        result = 0;

        auto ts = now2sec();
        {
            MRNG rng(123);
            for (size_t n = 0; n < num_iters; ++n) {
                hmap[rng()] = n;
                for (const auto& keyVal : hmap)
                    result += keyVal.second;
            }
        }
        if (num_iters == 50000)
            verify(result == 20833333325000ull, "IterateIntegers insert checksum");
        else
            check_consistent("IterateIntegers insert checksum", result);
        t_add = std::min(t_add, now2sec() - ts);

        auto ts1 = now2sec();
        {
            MRNG rng(123);
            for (size_t n = 0; n < num_iters; ++n) {
                hmap.erase(rng());
                for (auto const& keyVal : hmap)
                    result += keyVal.second;
            }
        }
        // final result = insert sum 20833333325000 + erase-phase sum 41665416675000
        if (num_iters == 50000)
            verify(result == 62498750000000ull, "IterateIntegers erase checksum");
        else
            check_consistent("IterateIntegers erase checksum", result);
        t_remove = std::min(t_remove, now2sec() - ts1);
        rep_times.push_back((now2sec() - ts) + (now2sec() - ts1));
    }

    double t_sd = 0.0;
    if (rep_times.size() > 1) {
        const double mean = std::accumulate(rep_times.begin(), rep_times.end(), 0.0) / rep_times.size();
        double sq = 0.0;
        for (double t : rep_times)
            sq += (t - mean) * (t - mean);
        t_sd = std::sqrt(sq / (rep_times.size() - 1));
    }
    printf("result = %llu, time add/removing = %7.2f, %7.2f (best of %d)\n",
           (unsigned long long)result, t_add, t_remove, reps);

    // Record result for CSV/JSON output
    {
        BenchResult r;
        r.test_name = "IterateIntegers";
        r.hash_map_name = map_name;
        r.time_sec = t_add + t_remove;
        r.time_stddev = t_sd;
        // insert/erase calls + every visited element in both full-scan phases:
        // N(N+1)/2 + N(N-1)/2 = N^2 element visits, plus 2N map updates.
        r.operations = static_cast<size_t>(num_iters) * num_iters + 2 * num_iters;
        r.throughput = static_cast<double>(r.operations) / r.time_sec;
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-05] bench_randomFind
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_randomFind(size_t numInserts, size_t numFindsPerInsert) {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    static constexpr auto lower32bit = UINT64_C(0x00000000FFFFFFFF);
    static constexpr auto upper32bit = UINT64_C(0xFFFFFFFF00000000);
    static constexpr auto mediu32bit = UINT64_C(0x0000FFFFFFFF0000);

    // Warmup phase - warm up cache before actual benchmark
    if (g_config.warmup_iterations > 0) {
        HMAP warmup_map;
        MRNG warmup_rng(RND + 1000);
        for (size_t i = 0; i < g_config.warmup_iterations; ++i) {
            warmup_map[warmup_rng()] = i;
            (void)warmup_map.find(warmup_rng());
        }
    }

    auto ts = now2sec();
    uint64_t sum = 0;

    sum += randomFindInternal<HMAP>(4, lower32bit, numInserts, numFindsPerInsert);
    sum += randomFindInternal<HMAP>(3, upper32bit, numInserts, numFindsPerInsert);
    sum += randomFindInternal<HMAP>(2, mediu32bit, numInserts, numFindsPerInsert);

    sum += randomFindInternal<HMAP>(1, upper32bit, numInserts, numFindsPerInsert);
    sum += randomFindInternal<HMAP>(0, lower32bit, numInserts, numFindsPerInsert);

    // Distinct counts are stream-determined; every correct map must agree.
    check_consistent("randomFind distinct n=" + std::to_string(numInserts), sum);

    auto elapsed = now2sec() - ts;
    printf(" nums = %zd, time %7.2f s\n", numInserts, elapsed);

    // Record result for CSV/JSON output
    {
        BenchResult r;
        r.test_name = "randomFind";
        r.hash_map_name = map_name;
        r.time_sec = elapsed;
        r.operations = numInserts * numFindsPerInsert * 5;
        r.throughput = static_cast<double>(r.operations) / r.time_sec;
        r.map_size = numInserts;
        g_results.push_back(r);
    }
}

// ----------------------------------------------------------------------------
// [case-16] bench_HoleFragmentation
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_HoleFragmentation() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    // Sizes chosen so both power-of-two tables (cap 524288/1048576/...)
    // and emilib4's coarser capacity steps (491519/983039/...) end near
    // 0.81-0.87 load before the 5% hole removal.
    size_t max_n = scaled_count(2000000, 2000000);
    auto nows = now2sec();
    for (int tier = 0; tier < 3; ++tier) {
        auto starts = now2sec();
        HMAP hmap;
        hmap.max_load_factor(max_lf);
        // Reserve half: tables grow once to the target power-of-two capacity,
        // landing at ~87% load before the 5% hole removal.
        hmap.reserve(max_n / 2);
        MRNG rng(RND + 900 + tier * 131);
        std::vector<uint64_t> keys;
        keys.reserve(max_n);
        size_t tier_ops = 0;
        for (size_t i = 0; i < max_n; ++i) {
            const uint64_t key = rng() & UINT64_C(0x7FFFFFFFFFFFFFFF);
            keys.push_back(key);
            (void)hmap.emplace(key, static_cast<int>(i));
            ++tier_ops;
        }

        // Scatter ~5% holes across the near-full table, then keep the table size
        // fixed while randomly erasing live keys and inserting new ones. This
        // creates the "mostly full local neighborhood with isolated holes"
        // pattern that degrades prefix/quadratic probing far more than
        // sequential erase(). Miss lookups below exercise the fragmented chains.
        const size_t hole_n = max_n / 20;
        for (size_t i = 0; i < hole_n; ++i) {
            const size_t j = i + static_cast<size_t>(rng() % (max_n - i));
            std::swap(keys[i], keys[j]);
            (void)hmap.erase(keys[i]);
            ++tier_ops;
        }
        const size_t live_n = max_n - hole_n;
        const size_t churn_iters = max_n;
        for (size_t i = 0; i < churn_iters; ++i) {
            const size_t idx = hole_n + static_cast<size_t>(rng() % live_n);
            (void)hmap.erase(keys[idx]);
            ++tier_ops;
            const uint64_t new_key = rng() & UINT64_C(0x7FFFFFFFFFFFFFFF);
            (void)hmap.emplace(new_key, static_cast<int>(i));
            ++tier_ops;
            keys[idx] = new_key;
        }

        // Guaranteed-absent keys (top bit set) probe the fragmented table.
        size_t miss_hits = 0;
        for (size_t i = 0; i < max_n; ++i) {
            const uint64_t miss_key = rng() | UINT64_C(0x8000000000000000);
            miss_hits += hmap.count(miss_key);
            ++tier_ops;
        }
        verify(miss_hits == 0, "HoleFragmentation miss found");
        check_consistent("HoleFragmentation miss hits", static_cast<uint64_t>(miss_hits));

        const double tier_elapsed = now2sec() - starts;
        const size_t tier_size = hmap.size();
        const float tier_lf = hmap.load_factor();
        const std::string ck = "HoleFragmentation size n=" + std::to_string(max_n);
        check_consistent(ck, static_cast<uint64_t>(tier_size));
        printf("\n                %.2fM loadf = %.2f mapsize = %d miss_hits = %d time %7.2f s",
               static_cast<double>(max_n) / 1000000.0, tier_lf, static_cast<int>(tier_size),
               static_cast<int>(miss_hits), tier_elapsed);
        {
            BenchResult r;
            r.test_name = "HoleFragmentation";
            r.hash_map_name = map_name;
            r.time_sec = tier_elapsed;
            r.operations = tier_ops;
            r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
            r.load_factor = tier_lf;
            r.map_size = tier_size;
            r.adversarial = true;
            g_results.push_back(r);
        }
        max_n *= 2;
    }
    printf(", total %7.2f s\n", now2sec() - nows);
}

// Hash functor for the adversarial clustered/collision case:
// - clustered-phase keys (top tag bit clear, low 8 bits zero) pass through so
//   tables with weak internal mixing see the clustered pattern;
// - collision-phase keys carry an independent high-bit tag and collapse to 256
//   hash values, creating long collision chains while staying below 8-bit
//   probe-offset metadata limits (e.g. emilib2's offset < 255).
static constexpr uint64_t kAdversarialClusterTag = UINT64_C(1) << 63;

struct AdversarialClusterHash {
    size_t operator()(uint64_t key) const noexcept {
        if (key & kAdversarialClusterTag)
            return static_cast<size_t>((key >> 32) & 0xFF);
        return static_cast<size_t>(key);
    }
};

// ----------------------------------------------------------------------------
// [case-17] bench_HashClustered (helpers: AdversarialClusterHash above)
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_HashClustered() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    auto nows = now2sec();

    // Phase 1: keys share the low 8 bits (identity/low-bit hash sees 16x
    // group/bucket clustering); hits and misses stay inside that cluster.
    {
        auto t0 = now2sec();
        HMAP hmap;
        hmap.max_load_factor(max_lf);
        MRNG rng(RND + 2001);
        const size_t n = scaled_count(3500000, 3500000);
        size_t ops = 0;
        size_t found = 0;
        for (size_t i = 0; i < n; ++i) {
            (void)hmap.emplace(static_cast<uint64_t>(i) << 8, static_cast<int>(i));
            ++ops;
        }
        for (size_t i = 0; i < 2 * n; ++i) {
            const uint64_t key = static_cast<uint64_t>(rng() % n) << 8;
            found += hmap.count(key);
            ++ops;
        }
        for (size_t i = 0; i < 2 * n; ++i) {
            const uint64_t key = static_cast<uint64_t>(n + rng() % n) << 8;
            found += hmap.count(key);
            ++ops;
        }
        const double elapsed = now2sec() - t0;
        const size_t size = hmap.size();
        const float lf = hmap.load_factor();
        verify(found == 2 * n, "HashClustered clustered found count");
        check_consistent("HashClustered clustered found", static_cast<uint64_t>(found));
        check_consistent("HashClustered clustered size", static_cast<uint64_t>(size));
        printf("\n                clustered n=%d found=%d time %7.2f s", (int)n, (int)found, elapsed);
        {
            BenchResult r;
            r.test_name = "HashClustered-clustered";
            r.hash_map_name = map_name;
            r.time_sec = elapsed;
            r.operations = ops;
            r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
            r.load_factor = lf;
            r.map_size = size;
            r.adversarial = true;
            g_results.push_back(r);
        }
    }

    // Phase 2: 256-way collision clusters via AdversarialClusterHash (~32 keys
    // per hash value at n=8192): long probe chains without exceeding 8-bit
    // probe-offset metadata limits (e.g. emilib2's offset < 255).
    {
        auto t0 = now2sec();
        HMAP hmap;
        hmap.max_load_factor(max_lf);
        MRNG rng(RND + 2002);
        const size_t n = 8192;
        size_t ops = 0;
        size_t found = 0;
        for (size_t i = 0; i < n; ++i) {
            (void)hmap.emplace((static_cast<uint64_t>(i) << 32) | kAdversarialClusterTag, static_cast<int>(i));
            ++ops;
        }
        const int passes = static_cast<int>(scaled_count(512, 512));
        for (int pass = 0; pass < passes; ++pass) {
            for (size_t i = 0; i < 2 * n; ++i) {
                const uint64_t key = (static_cast<uint64_t>(rng() % n) << 32) | kAdversarialClusterTag;
                found += hmap.count(key);
                ++ops;
            }
            for (size_t i = 0; i < 2 * n; ++i) {
                const uint64_t key = (static_cast<uint64_t>(n + rng() % n) << 32) | kAdversarialClusterTag;
                found += hmap.count(key);
                ++ops;
            }
        }
        const double elapsed = now2sec() - t0;
        const size_t size = hmap.size();
        const float lf = hmap.load_factor();
        verify(found == static_cast<size_t>(passes) * 2 * n, "HashClustered collision found count");
        check_consistent("HashClustered collision found", static_cast<uint64_t>(found));
        check_consistent("HashClustered collision size", static_cast<uint64_t>(size));
        printf(", collision n=%d found=%d time %7.2f s", (int)n, (int)found, elapsed);
        {
            BenchResult r;
            r.test_name = "HashClustered-collision";
            r.hash_map_name = map_name;
            r.time_sec = elapsed;
            r.operations = ops;
            r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
            r.load_factor = lf;
            r.map_size = size;
            r.adversarial = true;
            g_results.push_back(r);
        }
    }

    printf(", total %7.2f s\n", now2sec() - nows);
}

// ----------------------------------------------------------------------------
// [case-18] bench_wordFreq
// Scenario: word/token frequency counting on a Zipf-skewed token stream (search
// query / log analytics). Heavy-hitter updates plus long-tail insertions on
// short SSO string keys; only the counting runs inside the timed region.
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_wordFreq() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    const size_t kVocab = scaled_count(150000, 150000);
    const size_t kEvents = scaled_count(44000000, 44000000);
    MRNG rng(RND + 18001);

    // Build vocabulary outside the timer: first 4 chars encode the index in
    // base-26 (unique for i < 26^4), plus 0..9 random letters -> length 4..13.
    std::vector<std::string> words(kVocab);
    for (size_t i = 0; i < kVocab; ++i) {
        std::string w;
        uint32_t v = static_cast<uint32_t>(i);
        for (int k = 0; k < 4; ++k) {
            w.push_back(static_cast<char>('a' + (v % 26)));
            v /= 26;
        }
        const size_t extra = static_cast<size_t>(rng(10));
        for (size_t k = 0; k < extra; ++k)
            w.push_back(static_cast<char>('a' + rng(26)));
        words[i] = std::move(w);
    }

    // Skewed token stream: discrete Zipf(s=1.1) rank sampling via inverse CDF
    // (natural-language text: a few heavy hitters plus a long tail).
    constexpr double kZipfS = 1.1;
    const double v_term = std::pow(static_cast<double>(kVocab), 1.0 - kZipfS);
    std::vector<uint32_t> stream(kEvents);
    for (size_t i = 0; i < kEvents; ++i) {
        const double u = static_cast<double>(rng() >> 11) * (1.0 / 9007199254740992.0);
        const double a = 1.0 - u * (1.0 - v_term);
        const double r = std::pow(a, 1.0 / (1.0 - kZipfS));
        size_t rank = static_cast<size_t>(r);
        if (rank < 1)
            rank = 1;
        if (rank > kVocab)
            rank = kVocab;
        stream[i] = static_cast<uint32_t>(rank - 1);
    }

    HMAP hmap;
    hmap.max_load_factor(max_lf);
    if (g_config.enable_reserve)
        hmap.reserve(kVocab);

    const auto nows = now2sec();
    for (size_t i = 0; i < kEvents; ++i) {
        ++hmap[words[stream[i]]];
    }
    const double elapsed = now2sec() - nows;

    // Order-independent aggregation: sum of counts is exact regardless of map
    // iteration order; weighted hash catches any silently dropped/merged key.
    uint64_t sum_counts = 0, weighted = 0;
    for (const auto& kv : hmap) {
        sum_counts += static_cast<uint64_t>(kv.second);
        weighted += static_cast<uint64_t>(kv.second) *
                    static_cast<uint64_t>(kv.first.size() * 131 + static_cast<unsigned char>(kv.first[0]));
    }
    verify(sum_counts == static_cast<uint64_t>(kEvents), "wordFreq total token count");
    check_consistent("wordFreq weighted checksum", weighted);

    printf(" distinct = %zu time %7.2f s\n", static_cast<size_t>(hmap.size()), elapsed);
    BenchResult r;
    r.test_name = "wordFreq";
    r.hash_map_name = map_name;
    r.time_sec = elapsed;
    r.operations = kEvents;
    r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
    r.load_factor = hmap.load_factor();
    r.map_size = hmap.size();
    g_results.push_back(r);
}

// ----------------------------------------------------------------------------
// [case-19] bench_hashJoin
// Scenario: star-schema hash join in an analytics database. Build a 500K-row
// dimension hash table, then probe it with 8M fact rows (50% hot-item skew,
// 15% other hits, 35% dangling foreign keys) and accumulate order aggregates.
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_hashJoin() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    const size_t kDimRows = scaled_count(500000, 500000);
    const size_t kFactRows = scaled_count(90000000, 90000000);
    const size_t kHotRows = std::min<size_t>(scaled_count(5000, 5000), kDimRows);

    std::vector<uint64_t> dim_keys(kDimRows), dim_vals(kDimRows);
    uint64_t dim_state = RND + 19001;
    for (size_t i = 0; i < kDimRows; ++i) {
        const uint64_t k = splitmix64(dim_state);
        dim_keys[i] = k;
        dim_vals[i] = k % 10007 + 1; // deterministic integer price in [1, 10007]
    }

    MRNG rng(RND + 19002);
    std::vector<uint64_t> fact_keys(kFactRows);
    uint64_t miss_state = RND + 777777;
    for (size_t i = 0; i < kFactRows; ++i) {
        const uint64_t bucket = rng(100);
        if (bucket < 50) {
            fact_keys[i] = dim_keys[rng(kHotRows)]; // hot items
        } else if (bucket < 65) {
            fact_keys[i] = dim_keys[rng(kDimRows)]; // regular dimension hits
        } else {
            fact_keys[i] = splitmix64(miss_state); // non-matching foreign key
        }
    }

    HMAP hmap;
    hmap.max_load_factor(max_lf);
    if (g_config.enable_reserve)
        hmap.reserve(kDimRows);

    const auto nows = now2sec();
    for (size_t i = 0; i < kDimRows; ++i) {
        (void)hmap.emplace(dim_keys[i], dim_vals[i]);
    }
    uint64_t matched = 0, revenue = 0;
    for (size_t i = 0; i < kFactRows; ++i) {
        auto it = hmap.find(fact_keys[i]);
        if (it != hmap.end()) {
            ++matched;
            revenue += static_cast<uint64_t>(it->second) * static_cast<uint64_t>(i % 13 + 1);
        }
    }
    const double elapsed = now2sec() - nows;

    verify(matched > 0 && matched < kFactRows, "hashJoin partial hit rate");
    verify((size_t)hmap.size() == kDimRows, "hashJoin build size");
    check_consistent("hashJoin matched rows", matched);
    check_consistent("hashJoin revenue checksum", revenue);

    printf(" hit = %.1f%% time %7.2f s\n", 100.0 * static_cast<double>(matched) / static_cast<double>(kFactRows),
           elapsed);
    BenchResult r;
    r.test_name = "hashJoin";
    r.hash_map_name = map_name;
    r.time_sec = elapsed;
    r.operations = kDimRows + kFactRows;
    r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
    r.load_factor = hmap.load_factor();
    r.map_size = hmap.size();
    g_results.push_back(r);
}

// ----------------------------------------------------------------------------
// [case-20] bench_gameAoi
// Scenario: MMO game-server area of interest (AOI) spatial hash grid. 250K
// units live in a map keyed by packed grid cell (x<<16|y) -> unit count.
// Each tick every unit takes a pre-generated one-cell step: look up/decrement
// (or key-erase) the old cell, increment the new cell via operator[], then
// scan the 3x3 neighborhood cells to count visible units (AOI broadcast).
// ----------------------------------------------------------------------------
template <typename HMAP> static void bench_gameAoi() {
    const char* map_name = g_current_map_name;
    if (!map_name)
        return;
    printf("    %20s:", map_name);

    const uint32_t kGridW = 1250;
    const uint32_t kGridH = 1250;
    const size_t kUnits = scaled_count(720000, 720000);
    constexpr int kTicks = 20;
    constexpr uint32_t kHotSpots = 8;

    MRNG rng(RND + 20001);
    uint32_t hot_x[kHotSpots], hot_y[kHotSpots];
    for (uint32_t h = 0; h < kHotSpots; ++h) {
        hot_x[h] = static_cast<uint32_t>(rng(kGridW));
        hot_y[h] = static_cast<uint32_t>(rng(kGridH));
    }
    std::vector<uint32_t> pos_x(kUnits), pos_y(kUnits);
    for (size_t i = 0; i < kUnits; ++i) {
        // 75% of units cluster near towns/battlefields, 25% roam uniformly.
        if (rng(4) != 0) {
            const uint32_t h = static_cast<uint32_t>(rng(kHotSpots));
            int x = static_cast<int>(hot_x[h]) + static_cast<int>(rng(129)) - 64;
            int y = static_cast<int>(hot_y[h]) + static_cast<int>(rng(129)) - 64;
            if (x < 0)
                x = 0;
            else if (x >= static_cast<int>(kGridW))
                x = static_cast<int>(kGridW) - 1;
            if (y < 0)
                y = 0;
            else if (y >= static_cast<int>(kGridH))
                y = static_cast<int>(kGridH) - 1;
            pos_x[i] = static_cast<uint32_t>(x);
            pos_y[i] = static_cast<uint32_t>(y);
        } else {
            pos_x[i] = static_cast<uint32_t>(rng(kGridW));
            pos_y[i] = static_cast<uint32_t>(rng(kGridH));
        }
    }
    // Pre-generate one-step moves (dx,dy in -1..1) outside the timed region.
    MRNG move_rng(RND + 20002);
    std::vector<uint8_t> moves(static_cast<size_t>(kTicks) * kUnits);
    for (auto& mv : moves)
        mv = static_cast<uint8_t>(move_rng(9));

    HMAP hmap;
    hmap.max_load_factor(max_lf);
    if (g_config.enable_reserve)
        hmap.reserve(kUnits);
    for (size_t i = 0; i < kUnits; ++i) {
        ++hmap[(pos_x[i] << 16) | pos_y[i]];
    }

    size_t ops = 0;
    uint64_t visible_total = 0;
    const auto nows = now2sec();
    for (int tick = 0; tick < kTicks; ++tick) {
        const uint8_t* tick_moves = moves.data() + static_cast<size_t>(tick) * kUnits;
        for (size_t i = 0; i < kUnits; ++i) {
            const uint32_t old_key = (pos_x[i] << 16) | pos_y[i];
            auto it = hmap.find(old_key);
            ++ops;
            if (it != hmap.end()) {
                if (it->second == 1) {
                    hmap.erase(old_key);
                    ++ops;
                } else {
                    --it->second;
                }
            }

            const uint8_t mv = tick_moves[i];
            const int dx = static_cast<int>(mv % 3) - 1;
            const int dy = static_cast<int>(mv / 3) - 1;
            int nx = static_cast<int>(pos_x[i]) + dx;
            int ny = static_cast<int>(pos_y[i]) + dy;
            if (nx < 0)
                nx = 0;
            else if (nx >= static_cast<int>(kGridW))
                nx = static_cast<int>(kGridW) - 1;
            if (ny < 0)
                ny = 0;
            else if (ny >= static_cast<int>(kGridH))
                ny = static_cast<int>(kGridH) - 1;
            pos_x[i] = static_cast<uint32_t>(nx);
            pos_y[i] = static_cast<uint32_t>(ny);
            ++hmap[(pos_x[i] << 16) | pos_y[i]];
            ++ops;

            // 3x3 AOI neighborhood scan around the moved unit.
            uint64_t around = 0;
            for (int ox = -1; ox <= 1; ++ox) {
                const int cx = nx + ox;
                if (cx < 0 || cx >= static_cast<int>(kGridW))
                    continue;
                for (int oy = -1; oy <= 1; ++oy) {
                    const int cy = ny + oy;
                    if (cy < 0 || cy >= static_cast<int>(kGridH))
                        continue;
                    const uint32_t ck = (static_cast<uint32_t>(cx) << 16) | static_cast<uint32_t>(cy);
                    auto nit = hmap.find(ck);
                    ++ops;
                    if (nit != hmap.end())
                        around += nit->second;
                }
            }
            visible_total += around;
        }
    }
    const double elapsed = now2sec() - nows;

    // Final consistency: every unit must still be represented in exactly one
    // cell, and all maps must produce the same AOI visibility checksum.
    uint64_t cell_sum = 0;
    for (const auto& kv : hmap)
        cell_sum += kv.second;
    verify(cell_sum == static_cast<uint64_t>(kUnits), "gameAoi unit count preserved");
    check_consistent("gameAoi visible checksum", visible_total);

    printf(" cells = %zu visible = %llu time %7.2f s\n", static_cast<size_t>(hmap.size()),
           static_cast<unsigned long long>(visible_total), elapsed);
    BenchResult r;
    r.test_name = "gameAoi";
    r.hash_map_name = map_name;
    r.time_sec = elapsed;
    r.operations = ops;
    r.throughput = r.time_sec > 0 ? static_cast<double>(r.operations) / r.time_sec : 0;
    r.load_factor = hmap.load_factor();
    r.map_size = hmap.size();
    g_results.push_back(r);
}

// ============================================================================
// [sec-07] Case Wrappers, Dispatchers, Case Registry & run_case / runTest
// ============================================================================
// Each case declares its key/value/hash types once in MB_CASE_LIST below. The
// dispatcher then walks the map registry, instantiating bench_fn<Map<Key, Val,
// Hash>> for every enabled map (replacing ~800 lines of hand-written lists).
//
// MB_CASE_LIST kinds:
//   SIMPLE  fn<Map>()
//   UNIQ    fn<Map, unique_copy>() from the map registry's unique_copy flag
//   CUSTOM  fn() handles its own size tiers (see run_case_randomFind)
//
// Adding a workload: write bench_xxx<Map>() in sec-06, add one MBWrap_* line and
// one X() row in MB_CASE_LIST below. Its number determines -b<N>e<M> selection
// and the per-case CSV file name.

// Map type constructor.  Every registered template takes exactly <K,V,H>.
#define MB_MAP_TYPE(id, key, val, hash) MB_MAP_TMPL_##id(key, val, hash)
#define MB_MAP_TMPL_emhash5(K, V, H) emhash5::HashMap<K, V, H>
#define MB_MAP_TMPL_emhash6(K, V, H) emhash6::HashMap<K, V, H>
#define MB_MAP_TMPL_emhash7(K, V, H) emhash7::HashMap<K, V, H>
#define MB_MAP_TMPL_emhash8(K, V, H) emhash8::HashMap<K, V, H>
#define MB_MAP_TMPL_emhash9(K, V, H) emhash9::HashMap<K, V, H>
#define MB_MAP_TMPL_ankerl(K, V, H) ankerl::unordered_dense::map<K, V, H>
#define MB_MAP_TMPL_emilib1(K, V, H) emilib1::HashMap<K, V, H>
#define MB_MAP_TMPL_emilib1m(K, V, H) emilib1m::HashMap<K, V, H>
#define MB_MAP_TMPL_emilib2(K, V, H) emilib2::HashMap<K, V, H>
#define MB_MAP_TMPL_emilib3(K, V, H) emilib3::HashMap<K, V, H>
#define MB_MAP_TMPL_emilib4(K, V, H) emilib4::HashMap<K, V, H>
#if HAVE_BOOST
#define MB_MAP_TMPL_boost(K, V, H) boost::unordered_flat_map<K, V, H>
#endif
#if HAVE_INDIVI
#define MB_MAP_TMPL_flat_u(K, V, H) indivi::flat_umap<K, V, H>
#define MB_MAP_TMPL_flat_w(K, V, H) indivi::flat_wmap<K, V, H>
#endif
#if ABSL_HMAP
#define MB_MAP_TMPL_absl(K, V, H) absl::flat_hash_map<K, V, H>
#endif

// Function templates cannot be passed as template-template arguments, so each
// case gets a zero-cost struct wrapper.  Dispatch then calls Bench<Map>::run().
#define MB_WRAP_SIMPLE(fn)                                                                                             \
    template <typename Map> struct MBWrap_##fn {                                                                       \
        static void run() { fn<Map>(); }                                                                               \
    }
#define MB_WRAP_SIZED(fn)                                                                                              \
    template <typename Map> struct MBWrap_##fn {                                                                       \
        static void run(size_t inserts, size_t finds) { fn<Map>(inserts, finds); }                                     \
    }
#define MB_WRAP_UNIQ(fn)                                                                                               \
    template <typename Map, bool Unique> struct MBWrap_##fn {                                                          \
        static void run() { fn<Map, Unique>(); }                                                                       \
    }

MB_WRAP_SIMPLE(bench_IterateIntegers);
MB_WRAP_SIMPLE(bench_randomFindString);
MB_WRAP_SIMPLE(bench_randomEraseString);
MB_WRAP_SIMPLE(bench_copy);
MB_WRAP_SIMPLE(bench_insert);
MB_WRAP_SIMPLE(bench_randomInsertErase);
MB_WRAP_SIMPLE(bench_randomDistinct2);
MB_WRAP_SIMPLE(bench_knucleotide);
MB_WRAP_SIMPLE(bench_GameOfLife);
MB_WRAP_SIMPLE(bench_InsertEraseContinue);
MB_WRAP_SIMPLE(bench_InsertEraseBegin);
MB_WRAP_SIMPLE(bench_CreateInsert);
MB_WRAP_SIMPLE(bench_udb3);
MB_WRAP_SIMPLE(bench_HoleFragmentation);
MB_WRAP_SIMPLE(bench_HashClustered);
MB_WRAP_SIMPLE(bench_wordFreq);
MB_WRAP_SIMPLE(bench_hashJoin);
MB_WRAP_SIMPLE(bench_gameAoi);
MB_WRAP_SIZED(bench_randomFind);
MB_WRAP_UNIQ(bench_AccidentallyQuadratic);

#undef MB_WRAP_SIMPLE
#undef MB_WRAP_SIZED
#undef MB_WRAP_UNIQ

// Run one map for a simple case.  MB_MAP_ENABLED(id) is a constant expression:
// when MB_ONE_MAP is set, every other branch is discarded before the Map type
// is named, so its benchmark template is never instantiated.
template <typename Key, typename Val, typename Hash, template <typename> class Bench>
static void dispatch_simple(const char* title) {
    puts(title);
#define MB_DISPATCH_CALL(id, disp, tmpl, def, uniq)                                                                    \
    if constexpr (MB_MAP_ENABLED(id)) {                                                                                \
        if (map_enabled(#id) &&                                                                                        \
            (g_explicit_map_ids.count(#id) || mb_case_default_allows(g_current_case, #id))) {                          \
            using MBMap = MB_MAP_TMPL_##id(Key, Val, Hash);                                                            \
            g_current_map_name = disp;                                                                                 \
            Bench<MBMap>::run();                                                                                       \
        }                                                                                                              \
    }
    MB_MAP_LIST(MB_DISPATCH_CALL)
#undef MB_DISPATCH_CALL
    g_current_map_name = nullptr;
}

template <typename Key, typename Val, typename Hash, template <typename, bool> class Bench>
static void dispatch_uniq(const char* title) {
    puts(title);
#define MB_DISPATCH_CALL(id, disp, tmpl, def, uniq)                                                                    \
    if constexpr (MB_MAP_ENABLED(id)) {                                                                                \
        if (map_enabled(#id) &&                                                                                        \
            (g_explicit_map_ids.count(#id) || mb_case_default_allows(g_current_case, #id))) {                          \
            using MBMap = MB_MAP_TMPL_##id(Key, Val, Hash);                                                            \
            g_current_map_name = disp;                                                                                 \
            Bench<MBMap, uniq != 0>::run();                                                                            \
        }                                                                                                              \
    }
    MB_MAP_LIST(MB_DISPATCH_CALL)
#undef MB_DISPATCH_CALL
    g_current_map_name = nullptr;
}

template <typename Key, typename Val, typename Hash, template <typename> class Bench>
static void dispatch_sized(const char* title, size_t num_inserts, size_t num_finds) {
#define MB_DISPATCH_CALL(id, disp, tmpl, def, uniq)                                                                    \
    if constexpr (MB_MAP_ENABLED(id)) {                                                                                \
        if (map_enabled(#id) &&                                                                                        \
            (g_explicit_map_ids.count(#id) || mb_case_default_allows(g_current_case, #id))) {                          \
            using MBMap = MB_MAP_TMPL_##id(Key, Val, Hash);                                                            \
            g_current_map_name = disp;                                                                                 \
            Bench<MBMap>::run(num_inserts, num_finds);                                                                 \
        }                                                                                                              \
    }
    MB_MAP_LIST(MB_DISPATCH_CALL)
#undef MB_DISPATCH_CALL
    g_current_map_name = nullptr;
}

// Case registry, in legacy order (numbers 1-15 are part of the CLI contract:
// -b6e8 and per-case CSV prefixes rely on them).
//   X(number, csv_name, fn, kind, key, value, hash, title)
// kind:
//   SIMPLE  fn<Map>()
//   UNIQ    fn<Map, true/false>() according to the map registry's unique_copy
//   CUSTOM  fn() handles its own size tiers (see run_case_randomFind)
// Adding a workload: add its MBWrap_* wrapper above and one X() row here; the
// startup list, switch dispatch and CSV file naming all derive from this table.
static void run_case_randomFind();

#define MB_CASE_LIST(X)                                                                                                \
    X(1, "bench_IterateIntegers", bench_IterateIntegers, SIMPLE, uint64_t, uint64_t, default_hash<uint64_t>,           \
      "\nbench_IterateIntegers:")                                                                                     \
    X(2, "bench_randomFindString", bench_randomFindString, SIMPLE, std::string, size_t,                               \
      default_hash<std::string>, "\nbench_randomFindString:")                                                         \
    X(3, "bench_randomEraseString", bench_randomEraseString, SIMPLE, std::string, int,                                \
      default_hash<std::string>, "\nbench_randomEraseString:")                                                        \
    X(4, "bench_copy", bench_copy, SIMPLE, uint64_t, int, default_hash<uint64_t>, "\nbench_copy:")                     \
    X(5, "bench_randomFind", run_case_randomFind, CUSTOM, size_t, size_t, default_hash<size_t>, "")                    \
    X(6, "bench_insert", bench_insert, SIMPLE, int, int, default_hash<int>, "\nbench_insert:")                         \
    X(7, "bench_randomInsertErase", bench_randomInsertErase, SIMPLE, uint64_t, int, default_hash<uint64_t>,            \
      "\nbench_randomInsertErase:")                                                                                   \
    X(8, "bench_randomDistinct2", bench_randomDistinct2, SIMPLE, int, int, default_hash<int>,                          \
      "\nbench_randomDistinct2:")                                                                                     \
    X(9, "bench_knucleotide", bench_knucleotide, SIMPLE, uint64_t, uint32_t, default_hash<uint64_t>,                   \
      "\nbench_knucleotide:")                                                                                         \
    X(10, "bench_GameOfLife", bench_GameOfLife, SIMPLE, uint32_t, bool, default_hash<uint32_t>,                        \
      "\nbench_GameOfLife:")                                                                                          \
    X(11, "bench_AccidentallyQuadratic", bench_AccidentallyQuadratic, UNIQ, int, int, default_hash<int>,                \
      "\nbench_AccidentallyQuadratic (10M int insert.copy.iterator):")                                                \
    X(12, "bench_InsertEraseContinue", bench_InsertEraseContinue, SIMPLE, int, int, default_hash<int>,                 \
      "\nbench_InsertEraseContinue:")                                                                                 \
    X(13, "bench_InsertEraseBegin", bench_InsertEraseBegin, SIMPLE, int64_t, int, default_hash<int64_t>,               \
      "\nbench_InsertEraseBegin:")                                                                                    \
    X(14, "bench_CreateInsert", bench_CreateInsert, SIMPLE, int, int, default_hash<int>,                                \
      "\nbench_CreateInsert:")                                                                                        \
    X(15, "bench_udb3", bench_udb3, SIMPLE, uint32_t, uint32_t, default_hash<int>, "\nbench_udb3:")               \
    X(16, "bench_HoleFragmentation", bench_HoleFragmentation, SIMPLE, uint64_t, int, default_hash<uint64_t>,      \
      "\nbench_HoleFragmentation:")                                                                                \
    X(17, "bench_HashClustered", bench_HashClustered, SIMPLE, uint64_t, int, AdversarialClusterHash,               \
      "\nbench_HashClustered:")                                                                                       \
    X(18, "bench_wordFreq", bench_wordFreq, SIMPLE, std::string, size_t, default_hash<std::string>,                 \
      "\nbench_wordFreq:")                                                                                            \
    X(19, "bench_hashJoin", bench_hashJoin, SIMPLE, uint64_t, uint64_t, default_hash<uint64_t>,                     \
      "\nbench_hashJoin:")                                                                                            \
    X(20, "bench_gameAoi", bench_gameAoi, SIMPLE, uint32_t, uint32_t, default_hash<uint32_t>,                       \
      "\nbench_gameAoi:")

struct CaseInfo {
    int number;
    const char* name;
};

static const CaseInfo g_cases[] = {
#define MB_CASE_ROW(num, name, fn, kind, key, val, hash, title) {num, name},
    MB_CASE_LIST(MB_CASE_ROW)
#undef MB_CASE_ROW
};
static constexpr int MB_CASE_COUNT = int(sizeof(g_cases) / sizeof(g_cases[0]));

static void run_case_randomFind() {
    using hash_func = default_hash<size_t>;
    puts("\nbench_randomFind:");
    // Fixed seed: the 6 workload sizes must not vary run to run, otherwise
    // numbers are not reproducible or comparable.
    MRNG rng(RND);
    const size_t numInserts[] = {
        scaled_sqrt_count((size_t)rng() % 15 + 15, 25),               scaled_sqrt_count((size_t)rng() % 154 + 154, 91),
        scaled_sqrt_count((size_t)rng() % 1543 + 1543, 1090),         scaled_sqrt_count((size_t)rng() % 15432 + 15432, 12700),
        scaled_sqrt_count((size_t)rng() % 154321 + 154321, 127000),   scaled_sqrt_count((size_t)rng() % 1543211 + 1543211, 1270000)};
    const size_t numFindsPerInsert[] = {scaled_sqrt_count(2800000, 1000000), scaled_sqrt_count(750000, 270000),
                                        scaled_sqrt_count(67000, 24000),    scaled_sqrt_count(5000, 1800),
                                        scaled_sqrt_count(220, 80),         scaled_sqrt_count(2, 2)};
    for (size_t i = 0; i < sizeof(numInserts) / sizeof(numInserts[0]); ++i) {
        dispatch_sized<size_t, size_t, hash_func, MBWrap_bench_randomFind>("", numInserts[i],
                                                                           numFindsPerInsert[i]);
        putchar('\n');
    }
}

#define MB_RUN_SIMPLE(fn, key, val, hash, title)                                                                       \
    dispatch_simple<key, val, hash, MBWrap_##fn>(title)
#define MB_RUN_UNIQ(fn, key, val, hash, title)                                                                         \
    dispatch_uniq<key, val, hash, MBWrap_##fn>(title)
#define MB_RUN_CUSTOM(fn, key, val, hash, title) fn()

static void run_case(int n) {
    g_current_case = n;
    const size_t first_result = g_results.size();
    switch (n) {
#define MB_CASE_DISPATCH(num, name, fn, kind, key, val, hash, title)                                                   \
    case num:                                                                                                          \
        MB_RUN_##kind(fn, key, val, hash, title);                                                                      \
        break;
        MB_CASE_LIST(MB_CASE_DISPATCH)
#undef MB_CASE_DISPATCH
    }
    for (size_t i = first_result; i < g_results.size(); ++i)
        g_results[i].case_number = n;
}

#undef MB_RUN_SIMPLE
#undef MB_RUN_UNIQ
#undef MB_RUN_CUSTOM
#undef MB_CASE_LIST

static void runTest(int sflags, int eflags, bool include_adversarial) {
    const auto start = now2sec();
    for (int n = 1; n <= MB_CASE_COUNT; ++n) {
        if (sflags <= n && eflags >= n) {
            if (is_adversarial_case(n) && !include_adversarial)
                continue;
            run_case(n);
        }
    }
    printf("\ntime %7.2f s\n", now2sec() - start);
}

// ============================================================================
// [sec-08] CLI Map Selection Helpers (checkSet / toggleMapGroup)
// ============================================================================
static void checkSet(const std::string_view& map_name) {
    const MapInfo* info = find_map_info(std::string(map_name).c_str());
    if (!info || !info->compiled)
        return; // unknown id or compiled out by MB_ONE_MAP
    // Store the registry's stable string literal, not the caller's temporary:
    // callers build ids like std::string("emilib") + c, whose storage dies at
    // the end of the statement and would leave a dangling string_view key.
    const std::string_view id(info->id);
    if (show_name.count(id) == 1)
        show_name.erase(id);
    else
        show_name.emplace(id, info->display);
}

// Toggle a group of related maps together: enable all members unless every one
// is already enabled, in which case disable all. Toggling each map separately
// with checkSet() would only swap maps whose default states differ (flat_u is
// on by default, flat_w is off), so -i could never enable or disable both.
static void toggleMapGroup(std::initializer_list<const char*> map_names) {
    bool all_enabled = true;
    for (const char* map_name : map_names) {
        const MapInfo* info = find_map_info(map_name);
        if (!info || !info->compiled || show_name.count(info->id) == 0) {
            all_enabled = false;
            break;
        }
    }
    for (const char* map_name : map_names) {
        const MapInfo* info = find_map_info(map_name);
        if (!info || !info->compiled)
            continue;
        const std::string_view id(info->id);
        if (all_enabled)
            show_name.erase(id);
        else
            show_name.emplace(id, info->display);
    }
}

// Case names come from g_cases (in sec-07), so the startup list, -b/-e numbering
// and per-case CSV names cannot drift apart.

// ============================================================================
// [sec-09] Result Aggregation & Report Export (HTML / Per-Case CSV)
// ============================================================================
// Collapse repeated suite runs (--iter=N) and normalize single-run rows: one
// record per (test, map, size, operations) group. time_sec = best (least-noise
// estimator for comparisons), plus median and stddev over all reps. Both
// map_size and operations are part of the key so size-tiered cases (randomFind
// tiers, insert 1M/10M/100M) stay separate.
static void aggregate_results() {
    std::map<std::string, std::pair<BenchResult, std::vector<double>>> groups;
    std::vector<std::string> order;
    for (const auto& r : g_results) {
        std::string key = std::to_string(r.case_number) + "|" + r.test_name + "|" + r.hash_map_name + "|" +
                          std::to_string(r.map_size) + "|" + std::to_string(r.operations);
        auto it = groups.find(key);
        if (it == groups.end()) {
            groups.emplace(key, std::make_pair(r, std::vector<double>{r.time_sec}));
            order.push_back(key);
        } else {
            it->second.second.push_back(r.time_sec);
        }
    }

    std::vector<BenchResult> aggregated;
    aggregated.reserve(order.size());
    for (const auto& key : order) {
        BenchResult rec = groups[key].first;
        std::vector<double>& times = groups[key].second;
        std::sort(times.begin(), times.end());
        rec.time_sec = times.front();
        rec.time_median = (times.size() % 2 == 1) ? times[times.size() / 2]
                                                  : 0.5 * (times[times.size() / 2 - 1] + times[times.size() / 2]);
        double mean = std::accumulate(times.begin(), times.end(), 0.0) / times.size();
        double sq = 0.0;
        for (double t : times)
            sq += (t - mean) * (t - mean);
        rec.time_stddev = times.size() > 1 ? std::sqrt(sq / (times.size() - 1)) : 0.0;
        if (rec.time_sec > 0 && rec.operations > 0)
            rec.throughput = rec.operations / rec.time_sec;
        aggregated.push_back(rec);
    }
    g_results.swap(aggregated);
}

static std::string html_escape(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += c; break;
        }
    }
    return out;
}

static std::string compact_count(size_t value) {
    char buf[32];
    if (value >= 1000000 && value % 1000000 == 0)
        snprintf(buf, sizeof(buf), "%zuM", value / 1000000);
    else if (value >= 1000 && value % 1000 == 0)
        snprintf(buf, sizeof(buf), "%zuK", value / 1000);
    else
        snprintf(buf, sizeof(buf), "%zu", value);
    return buf;
}

static std::string group_label(const BenchResult& r) {
    std::string label = r.test_name;
    if (r.operations > 0 || r.map_size > 0) {
        label += " (";
        bool first = true;
        if (r.operations > 0) {
            label += "ops=" + compact_count(r.operations);
            first = false;
        }
        if (r.map_size > 0) {
            if (!first)
                label += ", ";
            label += "size=" + compact_count(r.map_size);
        }
        label += ")";
    }
    return label;
}

// Write a self-contained HTML comparison report: one horizontal bar chart per
// workload group (bar length = relative speed vs the fastest map) plus an
// overall geometric-mean ranking.
static bool write_html_report(const std::string& path) {
    if (g_results.empty())
        return false;

    std::map<std::string, std::vector<const BenchResult*>> groups;
    std::vector<std::string> order;
    std::set<std::string> all_maps;
    for (const auto& r : g_results) {
        const std::string key = std::to_string(r.case_number) + "|" + r.test_name + "|" +
                                std::to_string(r.map_size) + "|" + std::to_string(r.operations);
        if (groups.find(key) == groups.end())
            order.push_back(key);
        groups[key].push_back(&r);
        all_maps.insert(r.hash_map_name);
    }

    struct Summary {
        double log_ratio = 0.0; // sum of log(case geometric mean), one term per case
        int groups = 0;         // regular groups participated (coverage)
        int cases = 0;          // regular cases participated (ranking denominator)
        int wins = 0;           // case-level wins
    };
    std::map<std::string, Summary> summary;

    std::ofstream out(path);
    if (!out.is_open())
        return false;
    auto fixed2 = [](double v) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.2f", v);
        return std::string(buf);
    };
    out << std::fixed << std::setprecision(4);
    out << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
           "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
           "<title>mbench comparison</title>\n<style>\n"
           ":root{color-scheme:light dark;--bg:#f6f8fa;--card:#fff;--fg:#1f2328;--muted:#59636e;"
           "--track:#e7ecf2;--bar:#3b82f6;--best:#16a34a;--border:#d0d7de}\n"
           "@media (prefers-color-scheme:dark){:root{--bg:#0d1117;--card:#161b22;--fg:#e6edf3;"
           "--muted:#8b949e;--track:#21262d;--bar:#58a6ff;--best:#3fb950;--border:#30363d}}\n"
           "*{box-sizing:border-box}body{margin:0;padding:24px;background:var(--bg);color:var(--fg);"
           "font:14px/1.45 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}"
           "h1{font-size:22px;margin:0 0 6px}h2{font-size:16px;margin:0 0 4px}"
           ".meta{color:var(--muted);font-size:12px;margin-bottom:16px}"
           ".grid{display:grid;gap:16px;grid-template-columns:repeat(auto-fit,minmax(560px,1fr))}"
           ".card{background:var(--card);border:1px solid var(--border);border-radius:10px;padding:14px 16px}"
           ".card.wide{grid-column:1/-1}.sub{color:var(--muted);font-size:12px;margin-bottom:10px}"
           ".row{display:grid;grid-template-columns:minmax(110px,170px) 1fr auto minmax(180px,240px);"
           "gap:10px;align-items:center;margin:5px 0}"
           ".name{overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
           ".track{height:16px;background:var(--track);border-radius:4px;overflow:hidden}"
           ".bar{height:100%;background:var(--bar);border-radius:4px;min-width:2px}"
           ".bar.best{background:var(--best)}.bar.partial{background:#f59e0b}"
           ".badge{display:inline-block;padding:1px 6px;border-radius:999px;background:#dc2626;color:#fff;"
           "font-size:11px;font-weight:600;vertical-align:middle}"
           ".coef{font-variant-numeric:tabular-nums;font-weight:700;font-size:16px;line-height:1;color:var(--muted);"
           "background:var(--track);border:1px solid var(--border);border-radius:6px;padding:4px 9px;"
           "min-width:70px;text-align:center;white-space:nowrap}"
           ".coef.top3{color:var(--best);border-color:var(--best);"
           "background:color-mix(in srgb,var(--best) 12%,var(--track))}"
           ".val{font-variant-numeric:tabular-nums;color:var(--muted);font-size:12px;text-align:right}\n"
           "</style>\n</head>\n<body>\n";
    out << "<h1>mbench comparison</h1>\n<div class=\"meta\">mode=" << html_escape(g_config.data_mode)
        << " scale=" << g_config.data_scale << " · max_load_factor=" << g_config.max_load_factor
        << (g_config.lf_ignored_maps.empty() ? "" : " (ignored by: " + html_escape(g_config.lf_ignored_maps) + ")")
        << " · iterations=" << g_config.benchmark_iterations << " · warmup=" << g_config.warmup_iterations
        << " · rows=" << g_results.size() << "</div>\n<div class=\"grid\">\n";

    std::vector<std::string> regular_order, stress_order;
    for (const auto& key : order) {
        const auto& rows = groups[key];
        if (!rows.empty() && rows.front()->adversarial)
            stress_order.push_back(key);
        else
            regular_order.push_back(key);
    }

    auto render_group = [&](const std::string& key) {
        auto rows = groups[key];
        std::sort(rows.begin(), rows.end(), [](const BenchResult* a, const BenchResult* b) {
            if (a->time_sec != b->time_sec)
                return a->time_sec < b->time_sec;
            return a->hash_map_name < b->hash_map_name;
        });
        const double best = rows.front()->time_sec;
        const double max_ratio = best > 0 ? rows.back()->time_sec / best : 0.0;
        const BenchResult& sample = *rows.front();
        std::set<std::string> present;
        for (const BenchResult* rp : rows)
            present.insert(rp->hash_map_name);
        std::string missing;
        for (const auto& map_name : all_maps) {
            if (present.count(map_name) == 0) {
                if (!missing.empty())
                    missing += ", ";
                missing += map_name;
            }
        }

        out << "<section class=\"card\"><h2>Case " << sample.case_number << ": "
            << html_escape(group_label(sample));
        if (sample.adversarial)
            out << " <span class=\"badge\">stress</span>";
        out << "</h2><div class=\"sub\">bar = log-scaled slowdown relative to fastest; "
               "coefficient right after bar = slowdown relative to fastest (first = 1.00×); "
               "value = time · throughput";
        if (!missing.empty())
            out << " · not run: " << html_escape(missing);
        out << "</div>\n";
        for (size_t rank = 0; rank < rows.size(); ++rank) {
            const BenchResult& r = *rows[rank];
            const double ratio = best > 0 ? r.time_sec / best : 0.0;
            const double width_pct =
                max_ratio > 0 ? 100.0 * std::log(1.0 + ratio) / std::log(1.0 + max_ratio) : 0.0;
            out << "<div class=\"row\"><div class=\"name\" title=\"" << html_escape(r.hash_map_name) << "\">"
                << html_escape(r.hash_map_name) << "</div><div class=\"track\"><div class=\"bar"
                << (ratio <= 1.0000001 ? " best" : "") << "\" style=\"width:" << width_pct << "%\"></div></div>"
                << "<div class=\"coef" << (rank < 3 ? " top3" : "") << "\">" << fixed2(ratio)
                << "×</div><div class=\"val\">" << r.time_sec << " s · " << (r.throughput / 1000000.0)
                << " M/s</div></div>\n";
        }
        out << "</section>\n";
    };

    for (const auto& key : regular_order)
        render_group(key);
    if (!stress_order.empty()) {
        out << "<section class=\"card wide\"><h2>Adversarial / stress cases</h2><div class=\"sub\">extreme "
               "erase(begin)/iterator-erase patterns; shown separately and excluded from the overall "
               "ranking</div></section>\n";
        for (const auto& key : stress_order)
            render_group(key);
    }

    // Aggregate per case first so every regular case carries equal weight in the
    // overall ranking; multi-tier cases (e.g. randomFind 6 tiers) contribute one
    // case-level geometric mean instead of N separate groups.
    struct CaseAccum {
        double log_ratio = 0.0;
        int groups = 0;
    };
    std::map<std::string, std::map<int, CaseAccum>> per_case;
    std::map<int, int> case_group_totals;
    for (const auto& key : regular_order) {
        auto rows = groups[key];
        std::sort(rows.begin(), rows.end(), [](const BenchResult* a, const BenchResult* b) {
            if (a->time_sec != b->time_sec)
                return a->time_sec < b->time_sec;
            return a->hash_map_name < b->hash_map_name;
        });
        const int case_no = rows.front()->case_number;
        case_group_totals[case_no]++;
        const double best = rows.front()->time_sec;
        for (const BenchResult* rp : rows) {
            const double ratio = best > 0 ? rp->time_sec / best : 0.0;
            if (ratio > 0) {
                auto& ca = per_case[rp->hash_map_name][case_no];
                ca.log_ratio += std::log(ratio);
                ca.groups++;
            }
        }
    }

    std::map<int, double> best_case_geo;
    for (const auto& mc : per_case) {
        Summary& s = summary[mc.first];
        for (const auto& cg : mc.second) {
            const CaseAccum& ca = cg.second;
            const double case_geo = std::exp(ca.log_ratio / std::max(1, ca.groups));
            s.log_ratio += std::log(case_geo);
            s.cases++;
            s.groups += ca.groups;
            if (ca.groups >= case_group_totals[cg.first]) {
                auto it = best_case_geo.find(cg.first);
                if (it == best_case_geo.end() || case_geo < it->second)
                    best_case_geo[cg.first] = case_geo;
            }
        }
    }
    for (const auto& mc : per_case) {
        Summary& s = summary[mc.first];
        for (const auto& cg : mc.second) {
            const CaseAccum& ca = cg.second;
            if (ca.groups < case_group_totals[cg.first])
                continue;
            const double case_geo = std::exp(ca.log_ratio / std::max(1, ca.groups));
            auto it = best_case_geo.find(cg.first);
            if (it != best_case_geo.end() && case_geo <= it->second * 1.000001)
                s.wins++;
        }
    }

    const int total_groups = static_cast<int>(regular_order.size());
    const int total_cases = static_cast<int>(case_group_totals.size());
    std::vector<std::pair<std::string, Summary>> full, partial;
    for (const auto& kv : summary) {
        if (kv.second.groups >= total_groups && kv.second.cases >= total_cases)
            full.push_back(kv);
        else
            partial.push_back(kv);
    }
    auto geo_of = [](const Summary& s) { return std::exp(s.log_ratio / std::max(1, s.cases)); };
    auto by_geo = [&](const auto& a, const auto& b) { return geo_of(a.second) < geo_of(b.second); };
    std::sort(full.begin(), full.end(), by_geo);
    std::sort(partial.begin(), partial.end(), by_geo);

    auto render_ranking = [&](const std::vector<std::pair<std::string, Summary>>& ranked, const char* title,
                              const char* note, bool partial_section) {
        if (ranked.empty())
            return;
        const double best_geo = geo_of(ranked.front().second);
        const double max_geo = geo_of(ranked.back().second);
        out << "<section class=\"card wide\"><h2>" << title << "</h2><div class=\"sub\">" << note << " (coverage = "
            << "participated / " << total_groups << " regular groups, " << total_cases << " regular cases)</div>\n";
        for (size_t rank = 0; rank < ranked.size(); ++rank) {
            const auto& kv = ranked[rank];
            const double geo = geo_of(kv.second);
            const double coefficient = best_geo > 0 ? geo / best_geo : 0.0;
            const double width_pct =
                max_geo > 0 ? 100.0 * std::log(1.0 + geo) / std::log(1.0 + max_geo) : 0.0;
            const bool is_best = !partial_section && geo <= best_geo * 1.000001;
            out << "<div class=\"row\"><div class=\"name\">" << html_escape(kv.first)
                << "</div><div class=\"track\"><div class=\"bar"
                << (is_best ? " best" : (partial_section ? " partial" : "")) << "\" style=\"width:" << width_pct
                << "%\"></div></div><div class=\"coef" << (rank < 3 ? " top3" : "") << "\">" << fixed2(coefficient)
                << "×</div><div class=\"val\">avg slowdown " << geo << "× · " << kv.second.wins << "/"
                << kv.second.cases << " cases won · coverage " << kv.second.groups << "/" << total_groups
                << "</div></div>\n";
        }
        out << "</section>\n";
    };

    render_ranking(full, "Overall ranking",
                   "each regular case weighted equally (multi-tier cases aggregated first); geometric mean "
                   "slowdown across cases (stress cases excluded); bar = log-scaled geometric mean slowdown; "
                   "coefficient right after bar = relative to first place (first = 1.00×)",
                   false);
    if (!partial.empty()) {
        render_ranking(partial, full.empty() ? "Overall (partial coverage)" : "Partial coverage (not ranked)",
                       full.empty()
                           ? "no map ran every regular group; average is over participated cases only"
                           : "did not run every regular group; average is over participated cases only",
                       true);
    }

    out << "</div>\n</body>\n</html>\n";
    return true;
}

// Per-case result files: write the same aggregated rows as the main results
// file, one file per case under --output-dir. Appending keeps earlier runs.
static void write_per_case_results() {
    if (g_config.output_dir.empty() || g_results.empty())
        return;

    std::error_code ec;
    std::filesystem::create_directories(g_config.output_dir, ec);

    std::map<int, std::vector<const BenchResult*>> by_case;
    for (const auto& r : g_results)
        by_case[r.case_number].push_back(&r);

    for (const auto& entry : by_case) {
        const int case_no = entry.first;
        const char* case_name =
            (case_no >= 1 && case_no <= MB_CASE_COUNT) ? g_cases[case_no - 1].name : "unknown";
        char path[512];
        snprintf(path, sizeof(path), "%s/%02d_%s.csv", g_config.output_dir.c_str(), case_no, case_name);

        const bool new_file = !std::filesystem::exists(path, ec);
        std::ofstream fout(path, std::ios::app);
        if (!fout.is_open()) {
            fprintf(stderr, "!! cannot write %s\n", path);
            continue;
        }
        if (new_file)
            fout << "Test,HashMap,Time,Median,StdDev,Operations,Throughput,LoadFactor,MapSize,MemBytes\n";
        fout << std::fixed << std::setprecision(6);
        for (const BenchResult* rp : entry.second) {
            const auto& r = *rp;
            fout << r.test_name << ',' << r.hash_map_name << ',' << r.time_sec << ',' << r.time_median << ','
                 << r.time_stddev << ',' << r.operations << ',' << r.throughput << ',' << r.load_factor << ','
                 << r.map_size << ',' << r.memory_bytes << '\n';
        }
    }
}

// ============================================================================
// [sec-10] CLI Usage Text & main() (Argument Parsing, Run Loop, File Export)
// ============================================================================
static void print_usage() {
    puts("usage: ./mbench [short-options] [long-options]");
    printf("  -b<n>e<m>        run cases n..m (default 1..%d; stress cases 12/13/16/17 only run when selected via -b/-e)\n",
           MB_CASE_COUNT);
    puts("  -<digit>         toggle emhash5..9 / emilib1..4 (e.g. -56x1)");
    puts("  -m -a -x -i      toggle martin dense / absl / emilib1m / indivi group");
    puts("  -b               toggle boost flat when not followed by a digit");
    puts("  -l<n>            max load factor n/10 (e.g. -l8 => 0.8)");
    puts("  --maps=a,b,c     run only these registry ids (see --list-maps)");
    puts("  --list-maps      list registry ids and default/compile state");
    puts("  --warmup=N       warmup iterations before timing (default 1000)");
    puts("  --no-warmup      same as --warmup=0");
    puts("  --iter=N         repeat whole suite N times; report best/median/stddev");
    puts("  --lf=N           max load factor: tenths (8) or fraction (0.8)");
    puts("  --mode=fast|normal|full  workload scale preset: fast=1/32, normal=1/8 (default), full=1");
    puts("  --scale=F        custom workload scale in (0, 1]; overrides --mode (e.g. 0.05)");
    puts("  --no-reserve     skip reserve() in the insert benchmark");
    puts("  --format=html|csv|json|text  extra export format (default html; text = console only)");
    puts("  --output=FILE    export file (default mbench_results_<YYYYMMDD_HHMMSS>.<format>; empty disables)");
    puts("  --output-dir=DIR append one CSV per case under DIR");
    puts("  -h, --help       print this help and exit");
    puts("       -DMB_ONE_MAP=<id|index> at compile time instantiates one map only");
    puts("all test cases:");
    for (int i = 0; i < MB_CASE_COUNT; i++)
        printf("    %2d %s%s\n", g_cases[i].number, g_cases[i].name,
               is_adversarial_case(g_cases[i].number) ? "  [stress: opt-in with -b/-e]" : "");
    puts("-------------------------------------------------------------------------");
}

int main(int argc, char* argv[]) {
    srand((unsigned int)time(0));
    printInfo(nullptr);
    init_show_name();

    // Pin to one core (skip core 0, which also services IRQs): removes
    // migration and cache-invalidation noise from per-map comparisons.
    {
        // Prefer core 1: core 0 also services IRQs; on 1-core machines use 0.
        const unsigned ncpu = std::thread::hardware_concurrency();
        const unsigned core = ncpu > 1 ? 1 : 0;
#if defined(_WIN32)
        if (SetProcessAffinityMask(GetCurrentProcess(), (DWORD_PTR)1ull << core))
            printf("pinned to CPU core %u of %u\n", core, ncpu);
#else
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(core, &set);
        if (sched_setaffinity(0, sizeof(set), &set) == 0)
            printf("pinned to CPU core %u of %u\n", core, ncpu);
#endif
    }

    print_usage();

    int sflags = 1, eflags = MB_CASE_COUNT;
    bool explicit_case_selection = false;
    bool lf_explicit = false;

    // Parse command line arguments
    for (int arg_idx = 1; arg_idx < argc; arg_idx++) {
        const char* arg = argv[arg_idx];

        if (std::string(arg) == "--help" || std::string(arg) == "-h")
            return 0;

        // Parse long options (--warmup, --iter, --format, etc.)
        if (arg[0] == '-' && arg[1] == '-') {
            std::string opt(arg);
            if (opt.find("--warmup=") == 0) {
                if (!parse_size_arg(opt.substr(9), g_config.warmup_iterations)) {
                    fprintf(stderr, "!! invalid --warmup value '%s'\n", opt.c_str() + 9);
                    return 1;
                }
            } else if (opt.find("--iter=") == 0) {
                if (!parse_int_arg(opt.substr(7), g_config.benchmark_iterations)) {
                    fprintf(stderr, "!! invalid --iter value '%s'\n", opt.c_str() + 7);
                    return 1;
                }
            } else if (opt.find("--format=") == 0) {
                std::string fmt = opt.substr(9);
                if (fmt == "csv")
                    g_config.output_format = OutputFormat::CSV;
                else if (fmt == "json")
                    g_config.output_format = OutputFormat::JSON;
                else if (fmt == "html")
                    g_config.output_format = OutputFormat::HTML;
                else if (fmt == "text")
                    g_config.output_format = OutputFormat::Text;
                else {
                    fprintf(stderr, "!! invalid --format '%s' (expected csv, json, html or text)\n", fmt.c_str());
                    return 1;
                }
            } else if (opt.find("--output=") == 0) {
                g_config.output_file = opt.substr(9);
                g_config.output_file_explicit = true;
            } else if (opt.find("--output-dir=") == 0) {
                g_config.output_dir = opt.substr(13);
            } else if (opt.find("--lf=") == 0) {
                const std::string value = opt.substr(5);
                float lf;
                if (!parse_float_arg(value, lf)) {
                    fprintf(stderr, "!! invalid --lf value '%s'\n", value.c_str());
                    return 1;
                }
                // Accept both tenths (8 => 0.8) and fractions (0.8).
                if (value.find('.') == std::string::npos)
                    lf /= 10.0f;
                if (!(lf > 0.0f && lf <= 1.0f)) {
                    fprintf(stderr, "!! --lf value must be in (0, 1] (got '%s')\n", value.c_str());
                    return 1;
                }
                g_config.max_load_factor = lf;
                lf_explicit = true;
            } else if (opt.find("--mode=") == 0) {
                const std::string mode = opt.substr(7);
                if (mode == "fast") {
                    g_config.data_scale = kScaleFast;
                    g_config.data_mode = "fast";
                } else if (mode == "normal") {
                    g_config.data_scale = kScaleNormal;
                    g_config.data_mode = "normal";
                } else if (mode == "full") {
                    g_config.data_scale = kScaleFull;
                    g_config.data_mode = "full";
                } else {
                    fprintf(stderr, "!! invalid --mode '%s' (expected fast, normal or full)\n", mode.c_str());
                    return 1;
                }
            } else if (opt.find("--scale=") == 0) {
                const std::string value = opt.substr(8);
                float scale = 0.0f;
                if (!parse_float_arg(value, scale) || !(scale > 0.0f && scale <= 1.0f)) {
                    fprintf(stderr, "!! invalid --scale '%s' (must be in (0, 1])\n", value.c_str());
                    return 1;
                }
                g_config.data_scale = scale;
                g_config.data_mode = "custom";
            } else if (opt == "--no-reserve") {
                g_config.enable_reserve = false;
            } else if (opt == "--no-warmup") {
                g_config.warmup_iterations = 0;
            } else if (opt.find("--maps=") == 0) {
                // Replace the default-enabled set with an explicit id list.
                // Unknown ids and maps compiled out by MB_ONE_MAP are reported.
                show_name.clear();
                g_explicit_map_ids.clear();
                std::string list = opt.substr(7);
                size_t start = 0;
                while (start <= list.size()) {
                    size_t comma = list.find(',', start);
                    std::string id = list.substr(start, comma == std::string::npos ? std::string::npos
                                                                                    : comma - start);
                    if (!id.empty()) {
                        const MapInfo* m = find_map_info(id.c_str());
                        if (!m) {
                            fprintf(stderr, "!! unknown map id '%s' (see --list-maps)\n", id.c_str());
                        } else if (!m->compiled) {
                            fprintf(stderr, "!! map '%s' was compiled out (MB_ONE_MAP=%s)\n", id.c_str(),
                                    MB_ONE_MAP_S);
                        } else {
                            show_name.emplace(m->id, m->display);
                            g_explicit_map_ids.insert(m->id);
                        }
                    }
                    if (comma == std::string::npos)
                        break;
                    start = comma + 1;
                }
            } else if (opt == "--list-maps") {
                puts("registry maps (* = enabled by default, c = compiled in):");
                for (const auto& m : g_map_info) {
                    printf("  %2d %-10s %-20s %s%s\n", int(&m - g_map_info), m.id, m.display,
                           m.enabled_default ? "*" : " ", m.compiled ? "c" : "-");
                }
                return 0;
            } else {
                fprintf(stderr, "!! unknown option '%s' (try --help)\n", arg);
                return 1;
            }
            continue;
        }

        // Parse short options (legacy format)
        int i = 0;
        for (char c = arg[0]; c != '\0'; c = arg[++i]) {
            if (c == '-')
                continue;
            if (c > '4' && c <= '9') {
                auto map_name = std::string("emhash") + c;
                checkSet(map_name);
            } else if (c == 'm') {
                checkSet("ankerl");
            } else if (c == 'a')
                checkSet("absl");
            else if (c >= '1' && c <= '4') {
                auto map_name = std::string("emilib") + c;
                checkSet(map_name);
            }
            else if (c == 'x')
                checkSet("emilib1m");
            else if (c == 'i')
                toggleMapGroup({"flat_u", "flat_w"});
            else if (c == 'b') {
                if (isdigit(static_cast<unsigned char>(arg[i + 1]))) {
                    sflags = atoi(&arg[++i]);
                    if (isdigit(static_cast<unsigned char>(arg[i + 1]))) i++;
                    explicit_case_selection = true;
                }
                else
                    checkSet("boost");
            } else if (c == 'e') {
                if (isdigit(static_cast<unsigned char>(arg[i + 1]))) {
                    eflags = atoi(&arg[++i]);
                    if (isdigit(static_cast<unsigned char>(arg[i + 1]))) i++;
                    explicit_case_selection = true;
                }
            } else if (c == 'l') {
                if (!isdigit(static_cast<unsigned char>(arg[i + 1]))) {
                    fprintf(stderr, "!! -l requires a digit (e.g. -l8)\n");
                    return 1;
                }
                const int tenths = atoi(&arg[++i]);
                if (tenths <= 0 || tenths > 10) {
                    fprintf(stderr, "!! -l must be in 1..10 (tenths of max load factor)\n");
                    return 1;
                }
                g_config.max_load_factor = tenths / 10.0f;
                lf_explicit = true;
            } else {
                fprintf(stderr, "!! unknown option '-%c' (try --help)\n", c);
                return 1;
            }
        }
    }

    if (show_name.empty()) {
        fprintf(stderr, "!! no maps enabled (use --list-maps or --help)\n");
        return 1;
    }

    g_config.lf_ignored_maps.clear();
    for (const auto& m : show_name) {
        const std::string id(m.first);
        if (id == "absl" || id == "boost" || id == "flat_u" || id == "flat_w") {
            if (!g_config.lf_ignored_maps.empty())
                g_config.lf_ignored_maps += ", ";
            g_config.lf_ignored_maps += id;
        }
    }

    if (!g_config.output_file_explicit) {
        std::time_t now = std::time(nullptr);
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &now);
#else
        localtime_r(&now, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
        const std::string base = std::string("mbench_results_") + stamp;
        switch (g_config.output_format) {
        case OutputFormat::HTML: g_config.output_file = base + ".html"; break;
        case OutputFormat::CSV: g_config.output_file = base + ".csv"; break;
        case OutputFormat::JSON: g_config.output_file = base + ".json"; break;
        case OutputFormat::Text: g_config.output_file.clear(); break; // console text only
        }
    }


    // Sync legacy max_lf with g_config
    max_lf = g_config.max_load_factor;

    printf("test with config: mode=%s scale=%.4g, max_load_factor=%.3f, warmup=%zu, iterations=%d, format=%s, reserve=%s",
            g_config.data_mode.c_str(), g_config.data_scale,
            g_config.max_load_factor, g_config.warmup_iterations, g_config.benchmark_iterations,
            g_config.output_format == OutputFormat::CSV    ? "csv"
            : g_config.output_format == OutputFormat::JSON ? "json"
            : g_config.output_format == OutputFormat::HTML ? "html"
            : "text",
            g_config.enable_reserve ? "yes" : "no");
    if (!g_config.lf_ignored_maps.empty())
        printf(", lf_ignored=%s", g_config.lf_ignored_maps.c_str());
    putchar('\n');
    printf("random seed: %d\n", (int)RND);
    puts("all test hashmap:");
    for (const auto& m : show_name)
        printf("%10s %20s\n", m.first.data(), m.second.data());
    if (lf_explicit && !g_config.lf_ignored_maps.empty())
        fprintf(stderr, "!! warning: max_load_factor is ignored by: %s\n", g_config.lf_ignored_maps.c_str());
    if (MB_ONE_MAP_S[0] != '\0')
        fprintf(stderr,
                "!! note: single-map build (%s): cross-map consistency checks are inactive; only built-in absolute "
                "checks apply\n",
                MB_ONE_MAP_S);
    puts("-------------------------------------------------------------------------");

    const int suite_reps = g_config.benchmark_iterations > 0 ? g_config.benchmark_iterations : 1;
    for (int rep = 0; rep < suite_reps; ++rep) {
        if (suite_reps > 1)
            printf("\n=== repetition %d/%d ===\n", rep + 1, suite_reps);
        runTest(sflags, eflags, explicit_case_selection);
    }
    aggregate_results();
    write_per_case_results();

    // Text summary is always printed to the console; --format selects the
    // additional export file (html by default).
    if (!g_results.empty()) {
        puts("\n=== Benchmark Results (best/median/stddev) ===");
        ResultOutput::output_all(g_results, OutputFormat::Text);
    }

    // Always write the extra export file (default mbench_results.html) so the
    // whole run can be charted by external tools. --format=csv/json/html picks
    // the format; --output=FILE renames it, --output= (empty) disables it.
    if (!g_config.output_file.empty() && !g_results.empty()) {
        if (g_config.output_format == OutputFormat::HTML) {
            if (write_html_report(g_config.output_file))
                printf("HTML report written to: %s (%zu rows)\n", g_config.output_file.c_str(), g_results.size());
            else
                fprintf(stderr, "!! cannot write %s\n", g_config.output_file.c_str());
        } else {
            std::ofstream fout(g_config.output_file);
            if (!fout.is_open()) {
                fprintf(stderr, "!! cannot write %s\n", g_config.output_file.c_str());
            } else {
                fout << std::fixed << std::setprecision(6);
                if (g_config.output_format == OutputFormat::JSON) {
                    fout << "[\n";
                    for (size_t i = 0; i < g_results.size(); ++i) {
                        const auto& r = g_results[i];
                        fout << "  {\n";
                        fout << "    \"test\": \"" << r.test_name << "\",\n";
                        fout << "    \"hashmap\": \"" << r.hash_map_name << "\",\n";
                        fout << "    \"time\": " << r.time_sec << ",\n";
                        fout << "    \"median\": " << r.time_median << ",\n";
                        fout << "    \"stddev\": " << r.time_stddev << ",\n";
                        fout << "    \"operations\": " << r.operations << ",\n";
                        fout << "    \"throughput\": " << r.throughput << ",\n";
                        fout << "    \"load_factor\": " << r.load_factor << ",\n";
                        fout << "    \"map_size\": " << r.map_size << ",\n";
                        fout << "    \"memory_bytes\": " << r.memory_bytes << "\n";
                        fout << "  }" << (i == g_results.size() - 1 ? "" : ",") << "\n";
                    }
                    fout << "]\n";
                } else {
                    fout << "Test,HashMap,Time,Median,StdDev,Operations,Throughput,LoadFactor,MapSize,MemBytes\n";
                    for (const auto& r : g_results) {
                        fout << r.test_name << ',' << r.hash_map_name << ',' << r.time_sec << ',' << r.time_median
                            << ',' << r.time_stddev << ',' << r.operations << ',' << r.throughput << ','
                            << r.load_factor << ',' << r.map_size << ',' << r.memory_bytes << '\n';
                    }
                }
                fout.close();
                printf("Results written to: %s (%zu rows)\n", g_config.output_file.c_str(), g_results.size());
            }
        }
    }

    if (!g_config.output_dir.empty())
        printf("Per-case CSV written to: %s\n", g_config.output_dir.c_str());

    if (g_check_errors) {
        printf("\n*** %d checksum check(s) FAILED -- results are suspect ***\n", g_check_errors);
        puts("---------------------------- FAILED ------------------------------------");
        return 1;
    }
    puts("---------------------------- all pass -----------------------------------");
    return 0;
}
