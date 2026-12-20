# lserver 全量基准问题记录(2026-11-28)

环境:clang 20.1.2,2 核低频大缓存服务器,钉核 core 1,lf=0.875,seed=123,15 块全 pass,总 3173.7s。
数据:`~/Downloads/lserver.txt`。本地复现工具:`bench/anomaly9.cpp`(phase/map/lf 参数)。

> **⚠ 2026-11-29 总修订**:本文档中所有"lserver 现象"经同机双编译器对照(14700F:clang 22.1.4+boost 1485.8s vs gcc 16.2 1311.9s,`clang_1400F.txt`/`gcc_1400F.txt`)后大幅改判——**lserver 的多数反常(h9 三垫底档、h7 find 6×、编译器排名翻转)是"旧二进制 + DCE bug + Xeon 双核钉核环境"三者叠加的伪象,不是编译器差异**。同机双编译器总排名高度一致:h9 第一(101.7/103.9s)< martin(108.9/106.4s)< emilib2 < h7(127.4/131s)< h8 垫底(150.7/145.1s)。以下各节保留原始记录与改判注记。

## 问题 1:emhash9 更新密集路径慢(h9 固有)

**现象**:randomDistinct2 37.76s(垫底,h7 15.05s,2.5×);CreateInsert 32.77s、udb3 17.49s 同为垫底档。
**本地复现**:`anomaly9 dist`(2M 次 `++hmap[key]`,50 万键域):h7 0.64s / martin 1.53s / **h9 1.93s(3.0×)**,checksum 一致。
**已排除**:
- 分支:callgrind Bcm h9 655k vs h7 749k(相当),指令数 h9 仅 +7%/op(~76 vs ~71 Ir)
- 探针长度:lf 0.875→0.75 差距不收敛(2.1×→2.7×),"组内空位提前终止"假说被否定
**根因判定**:访存模式——每次探针摸 `_blocks`(fingerprints+index,跨 2 缓存行)+ `_pairs` + `_coords` 三个独立数组;h7 位图 word 覆盖 64 桶缓存复用率高。另插入侧 `relocate()` 占 26.7% Ir(17 次 rehash 逐 slot 搬移,单次 ~2.9M Ir)。
**布局实锤**(立项依据):`group_block` = 16B fingerprints + 8B overflows + **64B uint32 index[16]** = 88B,static_assert 锁死——**每个组必然跨 2 个缓存行**,命中路径(fingerprints 行 + index 行)+ pairs 行 = 每次探针最少 3 行。h7 每次 = 位图行 + pairs 行 = 2 行,且位图行被 64 桶共享。
**同布局横向验证**(2026-11-28 补充):vendored martin udm 5.3.3([unordered_dense.h L828-848](../../thirdparty/martin/unordered_dense.h))是**同一套布局**——basic_group 16 fingerprints + 8 overflows + 64B uint32 index[16],static_assert 88 一字不差;h9 的 group_block 即源于此设计。四项 update 密集块 h9 与 martin 几乎逐项重合(Distinct2 37.76/37.39、CreateInsert 32.77/30.16、udb3 17.49/16.51、AccQuad copy 1.46/1.37),88B 跨行布局的指纹清晰可辨。上游 martinus 在 design.md 中是明知此 tradeoff 而选(换 erase 零搬移 + 迭代局部性)——**故这是设计级代价而非实现缺陷**。修正:早期"MARTIN 为 8B bucket 线性探测"的说法是 udm 4.x 结构,5.x 已换 group 布局,作废。h7 的优势由 4 个独立实现(h7 vs h9/udm/emilib/boost)交叉验证成立。
**改造选项**:(a) index 改 uint16 分段寻址(需处理 >65535 元素,复杂,可同时惠及 h9 与 vendored udm);(b) GROUP_SIZE 降到 12 使 fingerprints+index 恰好 60B 塞进单行(牺牲组密度);(c) 接受现状,update 密集场景由 h7 承担。
**同模式佐证**:martin 对 h7 亦保持 2×+(与 lf 无关)——密集更新天然偏向位图+链式布局。
**⬇ 2026-11-29 降级**:lserver 的三个垫底档(Distinct2 37.76 / CreateInsert 32.77 / udb3 17.49)在 14700F **双编译器上全部为中游**(10.7-11.1 / 10.7-11.1 / 4.5-4.6s),确认为服务器特有伪象。孤立复现实验(anomaly9 dist)的 ~3× 差距**双编译器成立**(clang 1.93/0.64=3.0×;gcc 0.86/0.27=**3.2×**)——布局代价真实存在,但在混合 workload 中稀释为 1.3×(14700F Distinct2:h9 10.99/10.67 vs h7 7.84/8.43)。**group_block 改造立项按 1.3× 量级评估,优先级低**;选项 (c) 是当前合理选择。

## 问题 2:emhash9 AccidentallyQuadratic 服务器反常(2026-12-04 结案:非 h9 特有)

**现象**:lserver h9 5.02s vs martin 2.85s;本地同 replica h9 2.38s **快于** martin 3.44s(insert 1.14 vs 1.73,copy 1.23 vs 1.70)。
**已排除**:过期二进制——lserver 块 13 h7 InsertEraseBegin=2.98s,为修复后 clang 行为(修复前 ~11.9s),证明服务器二进制含本轮 EMH_INLINE 修复。
**待查**:
1. ~~bench_AccidentallyQuadratic 加 insert/iterate/copy 分相计时~~ **已完成**(martin_bench.cpp,输出 `insert/iterate/copy/total` 四相)。本地 clang 基线:h9 insert 1.33(与 h7 持平)/ iterate 0.01 / **copy 1.46**(h7 0.74、emilib2 0.67 的 2 倍)——差距集中在 copy 相(h9 emplace→insert_value 路径)。服务器重跑块 11 后对照定位
2. 核对服务器构建的 h9 配置宏(EMH9_ERASE_COORD / EMH_PACK_TAIL)与本地是否一致
3. 服务器 -march=native 实际指令集 vs 本地(组扫描/relocate 的向量化差异)
4. **gcc 本地数据**(2026-11-28):h9 差距与 clang 一致(copy 1.22 vs h7 0.64;aquad insert 1.31),双编译器均无法本地复现服务器 h9 1.8× 落后 martin——非 codegen 问题,指向服务器构建环境或硬件交互
5. **新假说:relocate 机制服务器敏感**。martin 5.x 用 overflow 计数器实现"插入后永不移动"(unordered_dense.h L832-833);h9 独有 insert_impl_far/relocate_home/relocate 搬移(占 26.7% Ir)。10M 键扩容时对 55MB blocks + 80MB values 多轮搬移,纯内存带宽型操作——本地 DDR5 掩盖、服务器低频 CPU 放大成秒级。**验证**:服务器分相输出中 insert 相若从本地 1.33s 涨到 ~3.5s 即实锤;涨在 copy 相则指向 emplace 探测路径。服务器旧输出(`time 5.02 s`)为旧二进制,勿据此下结论。**⬇ 2026-11-30 佐证**:10900(DDR4 带宽受限)insert 100M 插入相机器比值 h9 **3.87×** vs h7 2.25×、martin 2.79×(14700F 上三者 1.07-1.5×)——h9 写路径对带宽的敏感度确证,假说 5 的方向正确;服务器复跑分相仍值得做
6. **⬇ 2026-12-04 结案**:gserver2(gcc 16.0.1 / Xeon Platinum)分相 h9 insert 1.71 / copy 1.57 / total 3.29,martin 1.53 / 1.52 / 3.05(1.08×);桌面双机器 1.04×。**h9 相对 martin 不存在 1.8× 反常**,真实差距是 h9/h7 的约 2× 布局差( copy 重建派 vs 增量派,见 10900 发现 4)。本问题关闭。

## 已确认非问题

- h7 InsertEraseBegin 3.02s vs h9 0.13s:~~结构性、不立项~~ → **2026-11-30 升级 P0**:clang 双机器复测 2.02-2.13s vs h9 0.06-0.08s = **26-34×**(此前 3.02/0.13=23× 被低估为"已知结构性"),且跨机器比值 1.05× 证明纯算法问题与带宽无关。见"10900 桌面验证"发现 1。**2026-12-04:用户已知原因并决定不改,关闭立项,仅保留记录**
- **h8 gcc insert 6.5× 退化**(gserver lf=0.60 4.69s vs clang 0.72s):14700F 上 gcc=clang=0.81s,**Xeon 特有,不立项**
- **"编译器翻转排名"**(本档早期结论):同机对照证伪——14700F 双编译器排名一致,翻转源于机器+旧二进制混合变量

## benchmark sink bug(2026-11-29 修订,影响重大)

[randomFindInternal](../../bench/martin_bench.cpp) 原实现 `(void)num_found; return hmap.size()`——155M 次 count() 无可观察副作用,编译器可删:
- **gcc**:h7/h8/emilib4 的 count 小而可完整内联 → 整个 find 循环删除,gserver 报 0.00s
- **clang**:同理由删除循环内 count 工作、保留 rng 骨架 → lserver 报 0.58s 假快;组扫描系(h9/martin/emilib)count 无法证明为纯 → 保留真实 3.2-4.1s
- **伪象后果**:lserver"stage1 h7 0.58 vs h9 3.45 = 6×"全部作废
- **修复**:L1557-1561 改为 `return num_found ^ (uint64_t)hmap.size() << 32`
- **修复后三方实测**(stage1 194 键):h7 1.85/2.12s、h8 1.87/2.01s、h9 2.50/2.13s、martin 2.81/2.66s(clang/gcc × Ryzen)——**h7/h8 真实优势仅 1.2-1.6×**,与编译器和 CPU 无关
- **波及修订**:"低频大缓存服务器 emhash find 优势巨大"的叙事缩水为 1.2-1.6×;其余块(randomEraseString/insert/Distinct2/CreateInsert/udb3/GameOfLife)sink 完好,结论不受影响

## h7 已知结构性短板(任何机器,不受 sink bug 影响)

- IterateIntegers 1.76s(h8/9/martin 0.33s,5×):逐桶位图跳空遍历。5800H `--iter=3`:h7 3.066s vs h9 0.433s = **7.0×**(stddev<3%);三平台倍数 4.0-7.4×,方向一致、幅度随机器波动;emilib2/3/4 3.86-4.44s(8.8-10×,比 h7 更差)
- randomFindString 66.18s(其他 34-47s):无 hash 缓存,链上每探针重算字符串 wyhash;10900/14700F 双机器 h7 48.75/36.16 vs martin 25.97/18.21 = **1.9-2.0×**

## 全块总时长(⚠ 已作废为伪象数据)

lserver clang 排名(h7 205.6s < martin < h8 < h9 < emilib2)基于旧二进制 + DCE bug,**不可引用**。有效基线见下节同机对照。

## 同机双编译器对照(2026-11-29,14700F,当前代码)

数据:`clang_1400F.txt`(clang 22.1.4+boost,1485.8s)/ `gcc_1400F.txt`(gcc 16.2 MinGW,1311.9s),同钉核同 seed 同 lf。

**总排名(双端一致)**:h9 101.7/103.9s ① < martin 108.9/106.4s ②③ < emilib2 123/111.6s < h7 127.4/131s < h8 150.7/145.1s(末位)。boost(仅 clang 端,块 12/13 缺席)≈103s 与 h9 同档。

**编译器幅度差异(排序不变)**:
| 项 | clang | gcc |
|---|---|---|
| InsertEraseBegin × h7 | 2.04s | **6.37s**(gcc 恶化 3×,h7 erase-begin 新短板) |
| InsertEraseBegin × emilib1m | **20.02s**(恶化 2.3×) | 8.60s |
| IterateIntegers × h7 / emilib4 | 0.76 / 1.47 | 1.09 / 2.04 |
| copy assign × martin | 3.28s | 4.71s |
| 总时长 | 1485.8s | 1311.9s |

**boost flat 首次入榜**:全能强手——Distinct2 最佳 6.34s、大规模 find 最佳 10.49s、randomEraseString 最佳 17.90s、udb3 最佳 2.62s、insert 13.05s 第一梯队;**唯一重大缺陷**:aquad copy 相 9.20s(复制未 reserve → 逐个 rehash 的二次方行为),InsertEraseBegin/Continue 因同病被跳过。

## 10900 桌面验证(2026-11-30,clang 22.1.4 同二进制跨机器对照)

数据:`10900.txt`(clang 22.1.4 MSVC 目标二进制,即 `mbench_win64_clang.exe`,Comet Lake i9-10900,16.75MB L3,2971.8s)vs `clang_1400F.txt`(14700F,1485.8s)。同 seed 同 lf 同钉核,**同二进制**——第一次纯机器变量对照。

**机器标定(先于一切排名)**:
| 工作负载类型 | 10900/14700F 比值 | 证据 |
|---|---|---|
| 全缓存计算型 | **~1.4-1.5×** | find 194/1314 键:全部 map 均匀 1.38-1.57×(14700F 单核有效频率约 1.45×;10900 基频 2.8GHz 疑似 turbo 受限) |
| 出缓存带宽型 | **1.8-4.7×** | insert 100M:h7 2.25× / boost 4.48× / h9 3.87× |

绝对值不可比,只比排名与跨机器比值变化。

**发现 1 —— h7 InsertEraseBegin 升级 P0(纯算法,证据最强)**:clang 双机器 h7 2.13/2.02s vs h9 0.08/0.06s = **26-34×**;跨机器比值仅 1.05×,与带宽无关(表常驻缓存)。此前 gcc 服务器 3×(6.37s)是该问题的温和呈现。emilib 全系同病更重(9.55-20.82s)。下一步:objdump 对比 h7/h9 erase-begin 路径。

**发现 2 —— h9 88B group_block 带宽代价被带宽受限机器放大(立项证据升级)**:

| 写路径 workload | h9/h7 @14700F | h9/h7 @10900 |
|---|---|---|
| insert 100M(插入相) | 1.07× | **1.84×** |
| CreateInsert | 0.96× | **1.79×** |
| udb3 | 1.33× | **2.78×** |
| randomDistinct2(h9/emilib4) | 1.23× | 1.37× |

问题 1 的"workload 稀释 1.3×"结论**只对带宽充裕机器成立**;DDR4 常规桌面放大到 1.8-2.8×。而 find 大表(21.7M 键)h9/boost = 1.39×(@10900)与 1.47×(@14700F)稳定——find 是延迟主导,不受带宽放大。改造选项 (a)(index uint16 分段)收益按写路径 1.8× 评估,优先级从 P2 升至 **P1**。

**发现 3 —— h7 写路径统治力随带宽反转(修订旧结论 3)**:insert 100M 插入相 10900 h7 **12.00s 全场最快**(boost 18.84,1.6×;14700F 上是 boost/emilib2 4.21-4.89 赢 h7 5.34)——h7 位图+紧凑 pairs 的写放大最小,带宽受限机器反超。randomDistinct2 @10900 h7 17.61 第一(boost 29.47);但 14700F 是 boost 6.34 赢 h7 7.84——**单项单机冠军不可立项,跨机器一致才算**(单次运行噪声)。

**发现 4 —— emilib4 copy"异常"重新定性为架构属性**:copy 相两台机器聚类清晰——重建派(h9 1.60/0.47、martin 1.59/0.56、h8 1.70/0.86、emilib4 1.65/1.06、boost 12.74/9.20)vs 增量派(h7 0.39/0.30、emilib1/2/3 0.37-0.41/0.29-0.33)。双编译器双机器一致,瑞士表 copy 需重建 group 是设计代价,**从异常清单移除**(可选优化:trivially-copyable pair 的 groups+pairs 两段 memcpy)。

**发现 5 —— 稳健排名复核**:h9 churn 王者保持(GameOfLife 双机器第一 7.40/4.92,knucleotide 双机器第二);h8 全场景最弱保持(CreateInsert 23.04/40.31 双机器 2× 差距是算法性;randomInsertErase/eraseString/21M find 垫底;亮点 IterateIntegers 最快);h7 string find 垫底 1.9×(48.75/36.16 vs martin 25.97/18.21)与 IterateIntegers 慢 7× 双机器一致,维持 P2。

## 最终稳健结论(双编译器 × 四平台交叉验证)

1. **h9/martin = churn/迭代/erase-begin 王者**(~2× 优势,全平台一致);GameOfLife h9 4.92/5.82/**7.40**(14700F gcc+clang / 10900 clang)vs h7/h8 10.6-12.2
2. **h7 find 交叉点(~2 万键)是架构属性**:全缓存 h7/h8 领先 1.2-1.5×,出缓存被组扫描/boost 反超 1.3-2×(随机查找 21.7M 键:boost 10.49 < emilib2 13.57 < h7 15.59 < h8 22.81);h9 出缓存 find 与 boost 同档(10900 39.94 vs 28.82 = 1.39×,远好于 h7/h8)
3. **h7 写路径统治力随机器带宽反转**:14700F 双编译器 emilib2/boost(4.2-4.9s)赢 h7 insert(5.3-5.8s);10900 带宽受限下 h7 12.00s 全场最快(1.6× boost)——位图+紧凑 pairs 写放大最小;带宽充裕机器无此优势
4. **h8 全场景最弱**(双编译器 × 10900 三方一致:insert 19-23s、CreateInsert 23-40s、randomInsertErase 10.3-17.6s、大规模 find 22.5-44s)
5. **字符串 find**:h7 双端最差(36.2/35.6/48.8s vs h9/martin 17.9-26.4s)——无 hash 缓存的结构性代价
6. **h9 更新路径布局代价 = 带宽函数**:孤立实验 3.0-3.2×(双编译器);混合 workload 稀释后,带宽充裕机器 1.3×,**DDR4 常规桌面 1.4-2.8×**(写路径)/ 1.4×(find,延迟主导不放大)
7. **测量方法论**:单编译器/单机器/单二进制版本的任何结论都不可立项;先双编译器同机对照,再谈优化;跨机器对照须先做计算型/带宽型比值标定
8. **立项清单(2026-12-04 修订)**:P1 = h9 knucleotide/relocate 专项、h9 copy 快路径、group_block 56B 单行化;P2 = h8 insert 路径定位、h7 string hash 缓存/迭代 word 跳空;~~h7 InsertEraseBegin P0~~ → 用户已知原因、决定不改,关闭;~~emilib4 copy 异常~~ 移除(架构属性,见发现 4)。详见下节"2026-12-04 综合复审"

## 2026-12-04 综合复审:gserver2 + 5800H 复测 + 问题分级

**新增数据**:`gserver2.txt`(gcc 16.0.1,Xeon Platinum,2 核钉核,lf=0.875,1428s,仅 case 7-15,当前代码);本机 5800H 用 clang 二进制 `--iter=3` 复测 case 1/5(case5 完整输出 `bench/repro_find_5800H.txt`)。跨机器只比同次运行内比值。

### A. 布局税的跨机器梯度(h9/h7 同次运行比值)

| workload | 14700F gcc | 14700F clang | 10900 | gserver2(Xeon gcc) |
|---|---|---|---|---|
| randomDistinct2 | 1.27× | 1.40× | 2.46× | **3.25×**(40.51/12.47) |
| udb3 | — | 1.33× | 2.78× | **3.07×**(18.52/6.03) |
| CreateInsert | — | 0.96× | 1.79× | **1.99×**(36.95/18.53) |
| insert 100M 插入相 | 1.07× | 1.07× | 1.84× | 缺数据 |

gserver2 上 h9 与 martin 逐项重合(Distinct2 40.51/39.61、udb3 18.52/17.01、CreateInsert 36.95/32.53、aquad 3.29/3.05),差距归共同的 88B group_block 布局;h7 在服务器写路径全面第一(Distinct2 12.47、udb3 6.03、CreateInsert 18.53、Continue 3.52s),位图+紧凑 pairs 的写放大最小。

### B. h9 相对 martin 的实现层差距(同布局,更值得改)

| 项 | 14700F clang | 10900 clang | gserver2 gcc |
|---|---|---|---|
| **knucleotide** | **1.14×**(2.04/1.79) | **1.19×**(3.53/2.97) | **1.28×**(6.03/4.71) |
| GameOfLife 总耗时 | 0.92×(h9 快) | 0.96×(h9 快) | **1.19×**(16.08/13.46;稳定相 11.65/9.59 = 1.21×) |
| CreateInsert | 0.85×(h9 快) | 1.06× | 1.14× |
| copy | 1.08× | 1.10× | 1.03× |

- **knucleotide 是唯一跨三平台、双编译器稳定的 h9 落后项**(14-28%),为 insert-or-update 密集 + 持续扩容,与 h9 独有 `relocate()`(insert 相 26.7% Ir)及 coords 三数组访存吻合,列为首选 profiling 项
- **"h9 churn 王者"不是跨平台属性**:桌面领先,xeon gcc 上被 martin 反超(GameOfLife 稳定相慢 21%,Continue 4.41 vs 4.10)——低频下搬移/额外数组成本抵消 erase 优势

### C. 5800H `--iter=3` 噪声控制复测

- case5 的 194/1314/23700 三档三次迭代偏差 <3%。194 键:h7 1.83-2.06、h8 2.08-2.20、h9 2.93-3.22、martin 2.84-2.97;1314 键:h7 0.77-0.83、h9 1.21-1.29、martin 1.19-1.25。**h9 ≈ martin(1.01-1.02×)**,h9 对 h7 的 1.57-1.60× 小表 find 差距是 88B 布局属性,不是 h9 实现差距
- case1:h8 0.441 / h9 0.433 / martin 0.438,h7 3.066(7.0×),emilib2 3.86 / emilib3 4.00 / emilib4 4.44(8.8-10×),stddev<3%

### D. 其余 map 与待定位项

- **h8**:gserver2 randomInsertErase 19.85s 垫底、CreateInsert 36.47s(≈h7 2×)、udb3 16.84s;桌面综合也垫底。亮点仅 IterateIntegers 最快 + 小表 find 第二。待 insert/CreateInsert callgrind 定位后决定优化还是明确定位为"迭代快、写入弱"
- **emilib 系**:erase-begin 14-18s vs h9/martin 0.14s(~100×);迭代比 h7 还差;**emilib1m knucleotide gserver2 13.48s vs emilib1 5.71s(2.36×)**,桌面仅 1.15×,疑似 Xeon+gcc codegen,先复跑不立项
- **emilib2 是被低估的均衡选手**:gserver2 Distinct2 24.73s 第二、udb3 9.42s 第二、randomInsertErase 11.54s 第一;桌面总排名也常居 h7 之前
- emilib4 remove/add 时间比 1.26-2.0×(其他 map ≈1.0)仍待定位(P3)

### E. 覆盖缺口

1. 多数数字为 best of 1,仅 case1/5 有 `--iter=3`;h9/martin 间 1.05-1.15× 的差异单次运行不足以下结论,knucleotide 因三平台一致而可信
2. 服务器缺当前二进制 case 2-6(find/string/insert/copy),建议补 `-b2 -e6`
3. h5/h6/hash_set8 不在 mbench 名单,无现行性能基线;无 MSVC/ARM 性能数据(仅正确性 CI)

### F. 行动顺序(2026-12-04)

1. **h9 knucleotide 专项**:callgrind 对比 h9/martin 逐函数 Ir,确认 relocate/insert 占比;用配置宏做"不搬移/overflow 计数"策略 A/B
2. **h9 copy 快路径**:trivially-copyable 且 allocator 可传播时 groups+pairs 两段 memcpy,确定性补 3-10%,低风险
3. **group_block 56B 单行化**(index uint16 分段寻址):收益面最大(Distinct2/udb3/CreateInsert/大小 find),复杂度与正确性风险最高,先做原型 benchmark,不直接合并
4. h8 insert/CreateInsert 路径定位
5. h7 string hash 缓存 / 迭代 word 跳空(P2);erase-begin 按用户决定不动

**选型结论**:带宽受限/大缓存服务器且 update 密集 → h7;桌面 churn/erase-begin/迭代 → h9;跨平台均衡 → martin 或 emilib2;大表 find/string find 可考虑 boost(避开其 copy 二次方)。

## 本轮新增工具(未提交)

- `bench/anomaly9.cpp`:反常项复现(aquad/dist 两相,map/lf/规模参数)
- `scripts/branch_audit.sh`:find 函数静态 jcc 清点
- `scripts/dump_block.sh`、`scripts/ab_runs.sh`、`scripts/compare_ab.py`、`scripts/compare_cmov.py`、`scripts/compare_audit*.py`:A/B 与汇编对比
- `bench/inline_audit.cpp`:新增 op/map 过滤参数(供 callgrind 分支模拟用)
- h8 `is_trivial_eq_key()` + EQHASH 按位折叠(2 处,codegen 对 gcc/clang 中性)

## 工程环境事件(2026-11-29)

- **BOM 事故**:`hash_table9.hpp` 出现**双 UTF-8 BOM**、`emihmap3.hpp` 单 BOM(IDE 保存引入)——MSVC 系 clang 容忍,WSL g++-16 直接拒绝编译("does not name a type")。已清除;**IDE 须固定 UTF-8 无 BOM 保存**,CI 建议 gcc 端做冒烟编译以防复发
- Windows 构建矩阵就绪:`mbench_win64.exe`(MinGW gcc 16.2)、`mbench_win64_clang.exe`(clang 22.1.4 MSVC 目标+boost,动态 CRT,目标机需 VC++ 2015-2022 x64 Redist)
