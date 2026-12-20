# 2026-12-19 优化记录：emhash7 迭代器热路径与 emhash9 home 分布

> 本轮优化围绕两个已落地改动展开：`emhash7` 迭代器（commit `bf47af68`）和 `emhash9` home 分布（commit `64114c0d`）。同时记录了同轮被 A/B 否决/回退的方向，以及配套的验证工具与数据口径，便于后续对照。

## 0. 验证环境与口径

- 环境：WSL2 Ubuntu 22.04，`g++-16` / `clang++-20`，`-O3 -march=native -DNDEBUG`。
- 正确性门禁：
  - `scripts/ci_local.sh`：26 个 `FAST_TESTS` 构建 + 运行（另含 `debug_all_maps`）；
  - `scripts/asan_smoke.sh`：clang++-20 ASan/UBSan 跑 `FAST_TESTS`；
  - `bench/framework` 的 `bench_single` 单 map 单工作负载二进制 + `ab.sh` 交替配对 A/B；
  - `bench/udm_ab/emhash9_bench.cpp`：复用 UDM 官方 churn/build/lookups 负载，`run_emhash9_bench.sh` 做交替 7 轮中位数对比；
  - `mbench`（`bench/martin_bench.cpp`）冒烟，36 个测点 checksum 比对。
- 噪声口径：同轮成对交替 A/B 的比值和胜场优先于跨时间绝对值；单点耗时受机器负载/频率影响，±10% 内的波动不作为收益证据。

## 1. 已落地：emhash7 迭代器热路径优化（`bf47af68`）

**问题**：`hash_table7` 迭代器懒初始化（`_from == -1` 表示未初始化），首次 `++` 需要走 `init()` 分支；自增/定位空槽的每个热循环还带分支提示缺失与 `_from / SIZE_BIT * sizeof(size_t)` 形式的位图地址换算。

**改动**：
- `goto_next_element()` 的 `_bmask != 0` 与 `operator++` 的懒初始化判断分别加 `EMH_LIKELY` / `EMH_UNLIKELY`；
- 位图地址换算简化为 `(_from >> 3)`（`SIZE_BIT == 64` 时等价于原 `/ 64 * 8`）；
- `begin()` / `cbegin()` 在 `defined(__clang__)` 下对首字非空的情况预初始化 `_from = 0`、`_bmask = bmask`，直接跳过首次 `++` 的懒初始化分支；gcc 保持原懒初始化代码路径（见下）。

**A/B 结果**：
- clang：全部 6 个测试用例无回退，`IterateIntegers` min 提升约 14.8%、median 提升约 20.8%，6 用例几何均值约 +3.1%；
- gcc：迭代器通用简化总体处于噪声范围，`IterateIntegers` 略偏负；因此预初始化 `begin/cbegin` 快路径用 `#if defined(__clang__)` 限定，gcc 不启用；
- 正确性：`test_iterators` 等测试通过，clang/gcc 双编译器本地门禁通过。

**同轮否决的 emhash7 变体**：
- **容量检查推迟到探测后/仅新增 key 时**：把扩容检查从哈希/探测前移走会拖慢插入，测试中插入性能回退，已回退；
- **给迭代器加 `EMH_INLINE`**：在 gcc 上代码生成变差，出现稳定性能回退，已去掉；
- **main-bit 去重复 hash**：插入路径省去一次 hash 重算需要维护额外掩码/标志，`int`/`uint64_t` 与字符串场景收益均为负，已全部回退。

## 2. 已落地：emhash9 home 分布修复（`64114c0d`）

**问题**：`hash_int` 对连续整数键的高 32 位高度相关，原 `home_of` 取 `hash >> 32 & mask`，导致所有 home 组集中在很小一部分 group block。实测 16384 桶时仅有 8888 个不同 home 组，溢出计数与擦除搬迁变多、插入探测变长。

**改动**（[`home_of`](../../include/emhash/hash_table9.hpp)）：
```cpp
// before
return static_cast<uint32_t>(hash >> 32) & static_cast<uint32_t>(mask);
// after
const uint32_t mixed = static_cast<uint32_t>(hash) ^ static_cast<uint32_t>(hash >> 32);
return mixed & static_cast<uint32_t>(mask);
```
指纹仍取原 hash 低字节、overflow 类别仍取低 3 bit，探测顺序和溢出跟踪不变，只改变 home 组选择。

**A/B 与正确性结果**：
- 连续整数键、n=500K、7 轮中位数：churn 约 -23%、hit 约 -44%、bump 约 -61%，g++/clang 两个编译器一致；
- 小表（n=1K/32K）连续整数键出现约 +5% ~ +18% 回退；
- UDM 风格随机键池无稳定收益（±10% 噪声）；
- 36 点 BASE/XOR checksum 全部一致；`ci_local.sh` g++-16 / clang++-20 均 24/24 构建与运行通过；
- ASan/UBSan 冒烟 23/24 通过，唯一失败来自 `tests/memory/test_sanitizer.cpp` 自身 `k*3` 的 `mt19937` 有符号溢出（与本改动无关，doctest 仍 74/74 通过）。

## 3. 已评估/否决的 emhash9 方向

- **B1 惰性 erase 坐标（自适应坐标）**：在随机写路径上维护坐标的成本和额外分支超过二次探测省下的开销；复测中 `InsertEraseContinue` 出现约 -10% 的稳定真实回归，`erase_90pct`/`reinsert` 中位数也回退，未合入。
- **结构级方向复核**：
  - 保持当前 group index + dense pairs 结构时，最大瓶颈是两级依赖访存（fingerprint+index 跨 2 缓存行 + `_pairs` 访问）与索引内存占用；
  - 扩容重建占 fresh insert 的较大比例（小表反复创建时更明显）；
  - 既有实测否定了索引压缩、改组大小、erase 坐标等"不改变存储策略"的单点突破方向；要突破需按 value 类型切换存储策略，收益/复杂度评估后本轮不做。

## 4. 配套的记录与工具

- 新增 `udm_ab`（`bench/udm_ab/`）：从 UDM `scripts/ab/` 提取的 churn/build/lookups 负载，`emhash9_bench.cpp` 支持 `--contig` 连续整数键模式，`run_emhash9_bench.sh` 做 7 轮交替 A/B；
- 新增 `udm_bench`（`bench/multi_map_bench.cpp`）：自包含多 map 对比（build/find/churn/iterate/memory），子进程隔离 + octave 几何均值 + CSV 输出；
- `scripts/ci_local.sh` 增加 `debug_all_maps` 构建/运行，避免本地门禁漏掉 CI build 任务的编译问题；
- 命名空间统一：`emihmap1.hpp` 的 `HashMap` 由 `emilib` 改为 `emilib1`，所有测试、基准、脚本与文档已同步。
