
# 高性能 C++ 哈希表的索引结构

> 或者说：我如何阅读九个哈希映射库的源码，弄清楚自己的映射该"偷"哪些东西

作者：Martin Leitner-Ankerl　·　原文发表于 2026 年 9 月 9 日　·　[原文链接](https://martin.ankerl.com/2026/09/09/hash-map-index-structures/)

**说明：本文为 2026 年 10 月 2 日重写版。** 初版发表于 9 月 9 日，在 5.0 发布之前（当前版本为 5.2.0）。此后发现有关我自己映射的若干数字有误，主要原因是我的两个测试框架用连续键而非随机键搅动表格。[勘误](#第-24-章勘误)列出了所有改动。工作负载表测量的是后来成为 5.0.0 的那个头文件；在我的基准上，5.2.0 与 5.0.0 的差异在 1.4% 以内，唯一的例外是整数构建快了 2%。

为 `ankerl::unordered_dense` 的 5.0 版本，我用一套新设计替换了它原来的 robin hood 索引。在动手写它之前，我读了我能找到的每一个快速 C++ 哈希映射的源码。让我意外的是，这些映射真正的差异出现在哪里。它们大多使用开放寻址、2 的幂次方的表，以及同样的 16 字节 SIMD 比较。但用同样的哈希和同样的键，`absl::flat_hash_map` 查找一个**不在表中**的键，仍需要 `boost::unordered_flat_map` **1.7 倍的时间**。差异在于每组槽位那几个字节的元数据，以及这几个字节能为一次"键不存在"的查找提供多少信息。

本文逐一剖析来自九个库的十二种索引设计。对每一种都回答：元数据如何排布、一次查找如何遍历它、一次删除会留下什么。然后把它们全部放在同一台机器上的同样七种工作负载下比较，并用硬件计数器解释数字为何如此。最后一部分讲我自己的映射：它从别人那里拿了哪些想法，以及哪些是我构建、测量后放弃的。

显然我在这里有立场，因为其中两个映射是我写的。`ankerl::unordered_dense` 4.11.0 是旧的 robin hood 设计，5.0 是新设计，本文中我称之为**组索引（group index）**。其余都是别人的工作，引自[附录](#第-23-章附录来源与版本)所列版本的源码。除两行对照外，所有映射都使用相同的哈希；那两行中 boost 和 abseil 使用它们自己的哈希。所有数字都来自一颗 Ryzen 9 7950X。[数字是如何产生的](#第-22-章数字是如何产生的)有细节。

有三种阅读方式：

- **简短版：**[汇总表](#第-14-章汇总表)用两张表列出每种设计，[逐问对照](#第-17-章逐问对照)说明哪一类映射适合哪种用途。
- **单一设计：**每个设计章节都可独立阅读，结构统一为四部分：布局、一次查找、一次删除留下什么、该设计擅长什么、代价是什么。
- **全部：**从头读到尾。第 1、2 章定义了后面所有内容使用的术语和数字。

---

# 目录

**索引要做的事**

1. [每个哈希映射索引都要回答的五个问题](#第-1-章每个哈希映射索引都要回答的五个问题)
2. [一次查找的开销，以及如何读懂这些数字](#第-2-章一次查找的开销以及如何读懂这些数字)
3. [三大家族：扁平、密集、节点](#第-3-章三大家族扁平密集节点)
4. [每槽位元数据还是每组元数据](#第-4-章每槽位元数据还是每组元数据)

**各种设计**，从 SwissTable 基线到只改动其中一项的设计

5. [SwissTable：abseil 的 flat_hash_map](#第-5-章swisstableabseil-的-flat_hash_map)
6. [两种朴素的 SwissTable：emilib 与 ihtab](#第-6-章两种朴素的-swisstableemilib-与-ihtab)
7. [Boost 的 unordered_flat_map：用一个溢出字节代替第十六个槽位](#第-7-章boost-的-unordered_flat_map用一个溢出字节代替第十六个槽位)
8. [Folly F14：每个 chunk 一个溢出计数器](#第-8-章folly-f14每个-chunk-一个溢出计数器)
9. [indivi flat_umap：每个哈希类一个溢出计数器](#第-9-章indivi-flat_umap每个哈希类一个溢出计数器)
10. [indivi flat_wmap：abseil 的窗口，加每槽位一个字节](#第-10-章indivi-flat_wmapabseil-的窗口加每槽位一个字节)
11. [用链代替探测：emhash8 与 Verstable](#第-11-章用链代替探测emhash8-与-verstable)
12. [Robin hood：unordered_dense 4.11.0](#第-12-章robin-hoodunordered_dense-4110)
13. [组索引：unordered_dense 5.0](#第-13-章组索引unordered_dense-50)

**横向对比**

14. [汇总表](#第-14-章汇总表)
15. [所有映射上的相同工作负载](#第-15-章所有映射上的相同工作负载)
16. [时间花在哪里：计数器与汇编](#第-16-章时间花在哪里计数器与汇编)
17. [逐问对照](#第-17-章逐问对照)

**我自己的映射**

18. [unordered_dense 5.0 从别人那里拿了什么，又放弃了什么](#第-18-章unordered_dense-50-从别人那里拿了什么又放弃了什么)
19. [构建组索引：增长、编译器、哈希](#第-19-章构建组索引增长编译器哈希)
20. [仍然开放的问题](#第-20-章仍然开放的问题)

**结语**

21. [读了十二种索引设计后改变了我看法的四件事](#第-21-章读了十二种索引设计后改变了我看法的四件事)
22. [数字是如何产生的](#第-22-章数字是如何产生的)
23. [附录：来源与版本](#第-23-章附录来源与版本)
24. [勘误](#第-24-章勘误)

---

<a id="第-1-章每个哈希映射索引都要回答的五个问题"></a>
# 第 1 章　每个哈希映射索引都要回答的五个问题

本文中除 `std::unordered_map` 之外的每个映射都是[开放寻址](https://en.wikipedia.org/wiki/Open_addressing)哈希表。所有条目都存放在一个槽位数组里。键所在的槽位若已被占用，它就在附近另找空槽，而不是挂到链表上。

![一次开放寻址查找：对键做哈希，从哈希的若干位取出归属槽位，比较元数据，然后继续探测](img/hashmap-basics.svg)


每一次查找、插入和删除都必须回答同样的五个问题。本文中的每一种设计就是这五个问题的一组不同答案。

1. **Home（归属）：这个键属于哪里？** [哈希](https://en.wikipedia.org/wiki/Hash_function)的某些位选出一个槽位或一组槽位。取哪些位很关键。指纹（问题 2）同样来自哈希。如果两者取自相同的位，它们就相关了：归属于同一位置的所有键会共享同一个指纹。因此大多数设计从哈希的两端分别取值。Verstable 的头文件直截了当地写道：*"我们取最高的四位，这样通过（模运算）映射到同一个 bucket 的键会拥有不同的哈希片段。"*
2. **Here（在此）：键在这个槽位或这一组里吗？** 这正是元数据的用途。**指纹（fingerprint）**是哈希的几个位，存放在槽位旁边。各个库把它叫作 tag、hash fragment、H2 或 reduced hash value，本质都是同一件事。如果指纹不匹配，键就不可能在这个槽位里，映射于是省下了加载和比较键的开销。如果匹配，键很可能就在这里，映射便去比较键。
3. **Absent（不存在）：对一个不存在的键的查找何时可以停止？** 这是让各种设计分道扬镳最明显的问题。经典答案是遇到**空槽位**。插入会把键放进其探测序列上第一个空槽。所以如果查找遇到空槽，这个键本应在此处或更早的位置，即它不在表中。其它答案包括 robin hood 的有序性、boost 的溢出位、F14 / indivi / unordered_dense 5.0 的溢出计数器，以及 Verstable 的 in-home-bucket 位。它们的代价各不相同，而且并非全都精确。
4. **Next（下一步）：归属位置满了之后探测往哪里走？** [线性探测](https://en.wikipedia.org/wiki/Linear_probing)、[二次探测](https://en.wikipedia.org/wiki/Quadratic_probing)、按组三角探测（步长 1、2、3……组）、[双重哈希](https://en.wikipedia.org/wiki/Double_hashing)，或者存放在元数据中的链式链接。
5. **Gone（已删除）：一次删除会留下什么？** 如果查找在第一个空槽处停止，那么删除就不能简单地把槽位置空。否则，沿同一探测序列放到更远位置的所有键都会变得不可达。

对最后一个问题有四种答案，一个映射选择哪种，基本决定了它的大部分行为：

- 留下**墓碑（tombstone）**：一个表示"已删除，但请继续查找"的标记。查找会越过它，插入可以复用它，当墓碑太多时重哈希会一次清除所有墓碑。abseil、emilib、ihtab 和 `indivi::flat_wmap` 这样做。当 abseil 和 `flat_wmap` 能证明没有任何查找曾越过某个槽位时，它们会改为写入一个普通的空槽。
- **置位溢出位（overflow bit）**，表示"某个该哈希类的键探测经过了这里"。删除永远不会清除它，因为单独一位无法知道是否还有别的键需要它。只有重哈希才会清除它。这是 `boost::unordered_flat_map` 的做法。
- **计数（count）**探测经过的键，删除时递减计数，使计数重新精确。这是 folly 的 F14、`indivi::flat_umap` 和 unordered_dense 5.0 的做法。不过被放到远离归属位置的键仍留在那里，[第 13 章](#drift)测量了这样做的代价。
- **把后面的键搬回来**，让探测序列不留空隙：robin hood 的 *backward shift deletion（后移删除）*，unordered_dense 4.11.0 采用。

还有一种办法可以绕开这个问题：**在元数据里存一条链（chain）**。这样查找只访问与它同归属位置的键，并在链尾停止。emhash8 和 Verstable 这样做。

以下是后文到处使用的术语：

- **组（Group）：**映射用一条 SIMD 指令比较的一段连续槽位：8 到 16 个，多数设计为 16 个。
- **Home（归属位置）：**键哈希到的槽位或组。**位移（displacement）**指它最终离归属位置有多远。
- **负载因子（load factor）：**存活条目数除以槽位数。这里每个映射都有上限，到达上限时表大小翻倍。
- **溢出（Overflow）：**一个没能放进其归属组、被放到更远处的键。
- **哈希类（Hash class）：**有些映射按哈希的三位把键分成八类，这样溢出位或计数器只需代表八分之一的键。
- **Churn（搅动 / 持续增删）：**删除一个键再插入一个新键，使表大小保持不变。一次**更替（turnover）**指增删对的数量等于表的条目数。
- **命中（Hit）与未命中（Miss）：**键在表中的查找，与键不在表中的查找。

---

<a id="第-2-章一次查找的开销以及如何读懂这些数字"></a>
# 第 2 章　一次查找的开销，以及如何读懂这些数字

哈希映射的一次查找有三样东西花时间，知道某个设计把时间花在哪一样上很有帮助。

1. **依赖加载（Dependent loads）。** 哈希给出元数据的地址，元数据再给出键的地址。密集映射（第 3 章）还多一步：元数据给出一个索引，索引再给出键和值的地址。这些加载没有一个能在前一个完成之前开始。所以一旦表放不进缓存，每一次都会付出一次完整的[缓存未命中](https://en.wikipedia.org/wiki/CPU_cache)代价。对大表来说这是主要开销，这意味着一次查找触及的**独立内存区域数量**和字节数量同样重要。
2. **分支预测失败（Branch mispredictions）。** 一个依赖不可预测数据的[分支](https://en.wikipedia.org/wiki/Branch_predictor)，每次猜错大约损失 16 个周期。"这个槽位被占用了吗？"对每个槽问一次，结果如同抛硬币。"这 16 个指纹里有任何一个匹配吗？"对每组问一次，未命中时答案几乎总是"没有"，CPU 预测得很好。逐槽检查的设计与 [SIMD](https://en.wikipedia.org/wiki/Single_instruction,_multiple_data) 设计之间的大部分差距就来自这里。
3. **指令数（Instructions）。** 三者中最便宜的。这里测量的查找每周期执行 0.8 到 3.3 条指令，低于 CPU 的能力，因为它们大部分周期都在等待。在一条本就在等待的路径上省指令毫无收益，本文中有几个想法正因为这个原因败下阵来。

<a id="sawtooth"></a>
## 数字取决于你在增长周期的哪个位置测量

每当达到最大负载因子，映射就把槽位数组翻倍。两次翻倍之间，负载因子从上限的一半（例如上限 0.8 时从 0.4）爬升到上限，然后回落。随着表被填满，查找变慢，因此把映射的开销对表大小作图得到的是一条**锯齿（sawtooth）**：

![一次命中的开销随表大小在一次翻倍周期内的变化：每个映射都随填充而上升，翻倍时回落](img/sawtooth.svg)


这张图是一次命中（`uint64_t` 键）的时间，表大小从 1,673 到 3,636 条目共 57 个取值。这个尺寸足够小，能留在 L2 缓存中，所以形状来自负载因子而不是缓存未命中。每条线都随表被填满而上升，在翻倍时下降。爬升幅度取决于设计。在最便宜和最昂贵的表大小之间，unordered_dense 4.11.0 变化 1.84 倍，boost 1.57 倍，abseil 1.41 倍，unordered_dense 5.0 1.25 倍。这四者中 robin hood 摆幅最大，[它的章节](#第-12-章robin-hoodunordered_dense-4110)解释了原因。这些摆幅之所以能相互比较，是因为它们来自相同工作负载、相同表大小。

由此有两点推论。第一，在单一表大小上测得的数字只是该映射自身锯齿上的一个随机点；在同样两次翻倍之间的另一个表大小上，差异最大可达 1.84 倍。第二，两个映射并非在同一大小翻倍：在每个大小上，boost 比 unordered_dense 晚 2.5% 翻倍，abseil 晚约 9%。所以在单一大小上的比较，可能正好一个映射处在峰值、另一个处在谷值。

因此本文中任意两个映射之间的比率，都是**跨越一次翻倍的五种表大小的几何平均**：大小为 *n*、*n* × 2^(1/5)，直到 *n* × 2^(4/5)。我把这个范围称为一个**倍程（octave）**，以其最小大小命名。例如"32,000 倍程"指从 32,000 到约 55,700 条目这五个大小。这会改变结果，而不只是改变精度。在 churn 工作负载上，boost 在某一大小需要 unordered_dense 5.0 的 1.19 倍时间，而在一个倍程上平均是 0.78 倍。比较的符号翻转了。

不幸的是，五个大小有时也不够。后来我对每个倍程扫了 50 个大小。对 churn 与 boost 的比较，那次扫描的十个不同的五大小子集给出的比率在 0.74 到 1.02 之间，仅取决于从哪个大小开始。全部 50 个一起给出 0.81。对命中，十个子集都在 0.75 到 0.78 之间。对于同一映射的两个版本，锯齿是同相的，五个大小可以精确到约 1%。所以：**本文中不同映射之间的比率，在 churn 上可能有高达四分之一的误差，在查找上有几个百分点的误差。** 在要紧的地方我会注明。

## 七种工作负载

以下名称后文通用：

- **build（构建）：**插入一个空映射，不使用 `reserve`，因此映射在过程中不断成长。
- **hit（命中）：**随机选取表中存在的键进行查找。
- **miss（未命中）：**查找不在表中的键。
- **50% hits（50% 命中）：**各占一半。
- **iterate（遍历）：**走遍每个元素并对映射值求和。
- **churn（搅动）：**删除一个随机键并插入另一个键，保持大小不变。插入的键来自一个与表等大的独立池，所以被删除的键最快要一次更替之后才会回来。
- **insert/erase（插入/删除）：**在一个会增长和缩小的表上混合 `operator[]` 和 `erase`。

查找在一个刚构建好的表上进行，随机键不会重复某个序列（重复的序列会被分支预测器学会）。每次查找独立挑选自己的键，因此 CPU 会同时处理多个查找。这意味着查找数字是**吞吐量（throughput），不是延迟（latency）**。它说明一个循环每秒能完成多少次查找，而不是当后一次查找必须等待前一次时，单次查找要多久。[勘误](#第-24-章勘误)表明在百万条目处差异最大可达 3 倍，而且它对映射的排名不同。

每种工作负载都用三种键和值类型运行：`map<uint64_t, size_t>`（整数键）、键长 8 到 135 字节且多为短键的 `map<std::string, size_t>`（字符串键），以及 `uint64_t` 键配 64 字节映射值（大值）。

## 如何读懂本文中的数字

- **相对于 unordered_dense 5.0 的比率。** 工作负载表给出每个映射的时间除以同一工作负载上 unordered_dense 5.0 的时间，取一个倍程内的几何平均。1.00 表示速度相同。0.80 表示该映射只需 80% 的时间，即更快。1.50 表示多花 50% 的时间。越低总是越快。
- **一个东西相对另一个的"1.46 倍"**同样是时间的比率：前者耗时是后者的 1.46 倍，或者某个改动让它慢了 1.46 倍。我每次都会说明方向。
- **每次查找访问的组数。** 对组式设计，我统计一次查找读取了多少组。1.00 表示每次查找都在其归属组中得出结论。1.10 表示平均每十次查找有一次读了第二组。
- **每次查找的计数器**（指令、周期、分支未命中、缓存未命中）来自只含一个映射的二进制上的 `perf stat`，再除以查找次数。[每个二进制一个映射](#how-measured)一节说明了原因。
- **"测试套件（the suite）"**是 unordered_dense 自身的基准：15 种工作负载，用几何平均合并。它只在第 18 章使用，用于把我映射的改动版本与已发布版本比较。

---

<a id="第-3-章三大家族扁平密集节点"></a>
# 第 3 章　三大家族：扁平、密集、节点

在讨论元数据之前，有一个决定先把这个领域分开：键和值放在哪里。

![扁平、密集与节点映射，以及每种映射一次查找要触及什么](img/families.svg)


- **扁平（Flat）**映射把每个键和值都存放在槽位数组里。查找的依赖加载链最短，但一切都随 `sizeof(value_type)` 放大，因为空槽也有完整大小。
- **密集（Dense）**映射把键和值存放在一个独立的向量中，按插入顺序紧密排列，槽位里只保存一个 4 字节索引。遍历就是对一个恰好只包含存活条目的数组做线性扫描，一个大值每个条目只花一次内存。代价是每次命中多一次依赖加载。
- **节点（Node）**映射为每个条目单独分配，表中保存指针。只要条目存在，指向它的指针和引用就保持有效。代价是每次插入一次分配，每次查找多一次指针解引用。

## 键在槽位里：扁平

`absl::flat_hash_map`、`boost::unordered_flat_map`、`folly::F14ValueMap`、`indivi::flat_umap` 和 `flat_wmap`、emilib 以及 Verstable 把 `value_type` 存放在哈希选中的槽位里。当指纹匹配时，映射从哈希和匹配位置就知道槽位地址。所以一次命中只需要一次元数据加载，然后一次槽位加载，中间没有别的。

代价是一切都随 `sizeof(value_type)` 放大。表增长时要把每个值搬到新的、哈希打散后的槽位。空槽占用的内存和满槽一样多。遍历要走遍整个槽位数组，包括空槽，而空槽占 1/8 到一半以上，所以在负载 0.5 时，扁平映射读取的内存是实际所需的两倍。而且增长会让所有引用和迭代器失效，因为值被搬走了。

## 键在向量里：密集

`ankerl::unordered_dense`、`emhash8::HashMap`、`folly::F14VectorMap` 和 ihtab 把值存放在一个连续的数组中，在第一次删除之前按插入顺序排列。哈希表保存指向该数组的索引。遍历就是对恰好存活的条目做普通数组扫描。64 字节的值只会让向量变大，不会让表变大。表增长时只需重哈希 4 字节的索引，值不会移动。

**索引通常是 4 字节，但这是一种选择。** `folly::F14VectorMap` 和 ihtab 总是使用 `uint32_t`。unordered_dense 使用 `uint32_t`，并有第二种 bucket 类型 `group_big`，对超过 2^32 个条目使用 `size_t` 索引。`emhash8::HashMap` 默认使用 `uint32_t`，可以编译为 16 位或 64 位版本，并且每个 bucket 存两个，因为其中一个是链链接。[CPython 的紧凑 dict](https://mail.python.org/pipermail/python-dev/2012-December/123028.html) 是 C++ 之外的同一思路，它根据表大小选择 1、2、4 或 8 字节。这听起来像是明显的胜利，但在 [unordered_dense 中实现后](https://martin.ankerl.com/2026/09/09/hash-map-index-structures/#from-cpython)，16 位索引慢了 1.4%。一个足够小、能用 16 位索引的表，其索引最多约 450 KB，这已经能放进 1 MB 的 L2 缓存了。

密集布局的代价是每次命中多一次依赖加载：先元数据，再索引，再到值。当表能放进缓存时，这只花几个周期；放不进时，就多一次缓存未命中和一个 TLB 条目。这是这一家族结构性的代价。它也是 boost 在一个新表上的查找领先 unordered_dense 5.0 的两个原因之一。另一个原因是大小：组索引每槽位有 5.5 字节元数据，而 boost 只有 1.07 字节。因此它离开每一级缓存时表大小大约只有 boost 的五分之一，这在未命中时也会付出代价。

还有第二个代价。从向量中间删除会留下空洞，通常的修复办法是把最后一个元素移进来。然后必须找到指向被搬动元素的槽位并更新它，这意味着要再次对它的键做哈希。对整数键，在百万条目处这大约花 7 ns；对字符串键约 50 ns（[在 unordered_dense 中测得](https://martin.ankerl.com/2026/09/09/hash-map-index-structures/#group-erase)）。

## 键在指针后面：节点

[`std::unordered_map`](https://en.cppreference.com/w/cpp/container/unordered_map)、`boost::unordered_node_map`、`absl::node_hash_map` 和 `folly::F14NodeMap` 为每个元素单独分配并存放指针。你需要永不过期的引用吗？那就选这一族：指向某个元素的指针和引用在该元素的整个生命周期内保持有效，无论映射发生什么。不过迭代器活不过一次重哈希。代价是每次插入一次分配，每次查找多一次指针解引用，进入一块内存布局不受映射控制的空间。

`std::unordered_map` 与其它三个不同，因为标准强制了它的形态。它必须提供 bucket 接口（`bucket(key)`、`bucket_size(n)`、局部迭代器），并且只被允许在超过负载因子时重哈希。合起来意味着一个链表数组，每个符合标准的实现都是如此。现代节点映射则保留一个快速索引（abseil 中是 SwissTable，boost 中是 `group15`，folly 中是 F14 chunk），并把节点指针放进其槽位。所以下面关于索引的一切同样适用于它们，只是再多一次指针解引用和一次分配。在[测量](#第-15-章所有映射上的相同工作负载)中，节点映射在构建上代价最高（是其扁平兄弟的 1.2 到 3.5 倍时间），在遍历上也是（1.1 到 5 倍）。在整数命中上它们最多需要扁平兄弟 1.5 倍的时间，字符串命中的话大致相同。

---

<a id="第-4-章每槽位元数据还是每组元数据"></a>
# 第 4 章　每槽位元数据还是每组元数据

在开放寻址内部，第二个决定是每槽位存多少元数据，以及一次查找是逐槽读取还是整组读取。

- **每槽位一个字节，一次读 16 个。** SwissTable 及所有基于它的设计。这个字节保存哈希的 7 或 8 位，加上表示空和删除的编码，16 个字节正好塞进一个 SSE2 寄存器。一次比较加一次 `movemask` 就得到 16 个答案和一个分支，而不是 16 个分支。代价是一个字节空间不大，所以设计想存的其它东西，比如溢出信息或距离，需要另找地方。选取这 16 个字节有两种方式。abseil 和 `indivi::flat_wmap` 读取从键的归属槽位开始的 16 个字节，无论它在哪里。boost、emilib、F14、`indivi::flat_umap` 和 unordered_dense 5.0 把表切分成固定、对齐的组，归属位置就是一个组。
- **每槽位超过一个指纹。** robin hood 的 8 字节 bucket 还保存离归属位置的距离，所以一次比较就能终止查找。Verstable 的 16 位保存链链接。emhash8 的两个字保存链链接和值索引。这些设计能回答一个字节回答不了的问题，代价是分支和内存。
- **一个组，加上旁边的东西。** boost 的第 16 个字节、F14 的两个计数字节，以及 indivi 和 unordered_dense 5.0 中每组八个计数器。这是近几年"一次未命中何时可以停止？"这个问题的答案迁移到的地方。[boost](#第-7-章boost-的-unordered_flat_map用一个溢出字节代替第十六个槽位)、[F14](#第-8-章folly-f14每个-chunk-一个溢出计数器)、[indivi](#第-9-章indivi-flat_umap每个哈希类一个溢出计数器)和[组索引](#第-13-章组索引unordered_dense-50)的章节讲的就是这个。

阅读设计章节时，请留意两件事：**一次未命中如何停止**，以及**一次删除留下什么**。这是同一个问题从两端看，而这些映射中没有两个用相同方式回答。当某个设计有一个我也在自己映射里尝试过的想法时，其章节点明这一点，[第 18 章](#第-18-章unordered_dense-50-从别人那里拿了什么又放弃了什么)给出各自的测量结果。


---

<a id="第-5-章swisstableabseil-的-flat_hash_map"></a>
# 第 5 章　SwissTable：abseil 的 flat_hash_map

本文中其它每一种设计，无论是否明说，都是拿它作参照。这个形态来自 [abseil](https://abseil.io/about/design/swisstables) 的 `raw_hash_set`：每槽位一字节哈希，其中 16 个字节用一条 SIMD 指令比较。boost、folly、indivi、emilib、ihtab 和 unordered_dense 5.0 都是它的变体。本章之后的大多数章节，讲的都是各自改动的那一点。

## 布局：每槽位一个控制字节，一次比较 16 个

![哈希分成 H1 与 H2、十六个控制字节，以及槽位数组](img/swiss-group.svg)


每个槽位有一个**控制字节（control byte）**。槽位空闲时为 `kEmpty`，存放墓碑时为 `kDeleted`，被占用时为 **H2**，即键的哈希的高 7 位。数组末尾写入一次 `kSentinel`，让遍历知道在哪里停下。所有标记的最高位为 1，H2 的最高位为 0，所以一次符号测试就能把"这里有键"和"这里没键"分开。

```cpp
enum class ctrl_t : int8_t {
  kEmpty = -128,   // 0b10000000
  kDeleted = -2,   // 0b11111110
  kSentinel = -1,  // 0b11111111
};
```

abseil 在紧随其后的 `static_assert` 列表中解释了每个标记为何取这个值：

```cpp
static_assert(
    ctrl_t::kSentinel == static_cast<ctrl_t>(-1),
    "ctrl_t::kSentinel must be -1 to elide loading it from memory into SIMD "
    "registers (pcmpeqd xmm, xmm)");
static_assert(ctrl_t::kEmpty == static_cast<ctrl_t>(-128),
              "ctrl_t::kEmpty must be -128 to make the SIMD check for its "
              "existence efficient (psignb xmm, xmm)");
```

归属位置来自 **H1**，在当前版本中就是整个哈希值对表大小取掩码。这给出的是一个归属*槽位*，而不是组。查找比较的 16 个控制字节，是从归属槽位开始的 16 个，无论它在哪里。它们用非对齐的 `_mm_loadu_si128` 加载。为了让这在数组末尾也能工作，开头 15 个控制字节会在最后一个之后再复制一遍。归属来自低位，H2 来自高 7 位，因此两者独立。abseil 还把一个 16 位的每表种子混进哈希。注释说这是为了让每个表的遍历顺序随机化，使任何程序都无法依赖它。

## 一次查找：匹配 H2，然后找一个空槽

```cpp
auto seq = probe(common(), hash);
const h2_t h2 = H2(hash);
const ctrl_t* ctrl = control();
while (true) {
#ifndef ABSL_HAVE_MEMORY_SANITIZER
  absl::PrefetchToLocalCache(slot_array() + seq.offset());
#endif
  Group g{ctrl + seq.offset()};
  for (uint32_t i : g.Match(h2)) {
    if (ABSL_PREDICT_TRUE(equal_to(key, slot_array() + seq.offset(i))))
      return iterator_at(seq.offset(i));
  }
  if (ABSL_PREDICT_TRUE(g.MaskEmpty())) return end();
  seq.next();
  // an assertion left out here
}
```

这是标准的 SwissTable 探测，本文另有六张映射是这几行的变体。顶部的预取在控制字节还没比较之前就请求窗口的首批槽位，让槽位加载尽早开始。`Match(h2)` 把 H2 广播到一个寄存器，与全部 16 个控制字节比较（`_mm_cmpeq_epi8`，然后 `_mm_movemask_epi8`）。得到一个 16 位掩码，每个可能存放该键的槽位对应一位。只检查这些槽位。`MaskEmpty()` 回答"是否不存在？"：如果这一组里有任何槽位是空的，该键本应被放在这里或更早，所以它不在表中。

探测序列是三角式的：`index_ += Width; offset_ += index_`，即窗口按 16、32、48……个槽位移动。在 2 的幂次数组中，这会在重复之前访问每个 16 槽窗口位置一次。

## 墓碑，以及原地重哈希

一次删除写入 `kDeleted`。只有在能证明没有任何包含被删槽位的 16 槽窗口曾经满过时，才改为写入 `kEmpty`。那样就不可能有键探测越过该槽位。因此一个以固定大小 churn 的表会慢慢填满墓碑，`MaskEmpty()` 找到的空槽越来越少，未命中走得越来越远。abseil 在插入发现没有空间时处理这件事。如果表的占用最多为 25/32，就原地重哈希。表不会变大，但所有墓碑都被清除，每个键被重新放置。否则就翻倍。

最大负载因子是 7/8。

## 小表：一个元素，完全不分配

近期的 abseil 有一个本文其它映射都没有的东西，它针对的是一个基准几乎从不测量的情形：一个空表或只有一个元素的表。

容量为 1 的 `flat_hash_map` 不做分配。它唯一的元素**存放在映射对象自身内部**，就在本来保存堆指针的那几个字节里：

```cpp
constexpr size_t SooCapacity() { return 1; }
constexpr bool IsSmallCapacity(size_t capacity) { return capacity <= 1; }

constexpr static bool SooEnabled() {
  return PolicyTraits::soo_enabled() &&
         sizeof(slot_type) <= sizeof(HeapOrSoo) &&
         alignof(slot_type) <= alignof(HeapOrSoo);
}
```

`HeapOrSoo` 是堆指针与一个槽位的联合体，所以只有当 `value_type` 不大于那些指针时才生效。`map<int, int>` 有这个优化，`map<std::string, std::string>` 没有。这样一张表中的查找完全不探测：

```cpp
iterator find_small(const key_arg<K>& key) {
  return empty() || !equal_to(key, single_slot()) ? end() : single_iterator();
}
```

没有控制字节、没有组比较、没有探测，只有一次键比较。只支持一个元素而不是两个是刻意的，头文件说明了原因：

```cpp
// We only allow a maximum of 1 SOO element, which makes the implementation
// much simpler. Complications with multiple SOO elements include:
// - Satisfying the guarantee that erasing one element doesn't invalidate
//   iterators to other elements ...
// - In order to prevent user code from depending on iteration order for small
//   tables, we would need to randomize the iteration order somehow.
```

它省下的是一次分配，这比一次探测值钱得多。一个 `map<int, int>` 作为局部临时变量，或者树的每个节点一个，在本文其它每个映射里都要付出一次 `malloc` 和一次 `free`。在 abseil 里它分文不花。在此之上还有第二级：容量最多 7 的表使用比通用路径更简单的算法。

**这些在我的测量中完全没有体现。** [测量](#第-15-章所有映射上的相同工作负载)中最小的表有 1,000 个条目，所以本文中每个 abseil 数字都来自通用路径。一个由许多小表组成的工作负载会给这个领域不同的排名，而 abseil 将是那个要打败的映射。

## 擅长什么，代价是什么

擅长：本文所有设计中依赖加载链最短的一个：先元数据，再带键的槽位，而且那个槽位已经被预取。多年的调优，以及该领域唯一一个避免分配的小表优化。

代价：墓碑。取一张通过删一个插一个保持在固定大小的表，在那样的负载上，SwissTable 对"已删除？"的回答是整个领域最弱的。

我在 unordered_dense 5.0 中尝试过每表种子，没有保留。[第 18 章](#from-abseil-seed)有数字。

---

<a id="第-6-章两种朴素的-swisstableemilib-与-ihtab"></a>
# 第 6 章　两种朴素的 SwissTable：emilib 与 ihtab

标准设计的两种实现，活动部件比这里任何其它东西都少。它们是后续每一章中每种技巧都必须超越的基线。其中之一还是密集映射，展示了"密集"能买到什么、买不到什么。

## emilib：每槽位一个状态字节

![emilib 的状态字节数组与它的槽位](img/emilib-state.svg)


`emilib::HashMap` 来自与 emhash 同一个仓库，是一个招数更少的 SwissTable。

```cpp
enum State : int8_t {
    EEMPTY = -128,
    EDELETE = EEMPTY + 1,
    EFILLED = EDELETE + 1,
    ESENTINEL = 127,
};
```

每槽位一个状态字节：空、已删除，以及其上 253 个指纹值，位于一个扁平槽位数组之前。与 abseil 有两点不同。第一，归属槽位**向下取整为组大小的整数倍**：

```cpp
main_bucket -= main_bucket % simd_bytes;
```

所以每次比较读取的都是对齐的组，而 abseil 的 16 字节可以从任意槽位开始，需要在数组末尾放复制的字节。第二，指纹是 `key_hash % 253 + EFILLED`，是真正的取模而不是取几位。这让每次查找付出一次乘法，但用尽了标记之间的每个值。

它有墓碑，所以像 abseil 一样在 churn 下变慢。在[测量](#第-15-章所有映射上的相同工作负载)中它落在领域中游，这正是标准设计的一个干净、小巧的实现应得的位置。

## ihtab：半负载下的八槽组

Vladimir Makarov 的 [ihtab](https://github.com/vnmakarov/ihtab) 是一个小库，有 C 和 C++ 两个头文件，我没在任何基准对比中见过它。我用的是 C++ 那个。它使用八个槽位一组的组。不同寻常的是，它像 unordered_dense 一样是**密集**映射：元素按插入顺序追加到 `els` 数组，组里保存指向它的索引。

![ihtab 的组：8 个 tag、8 个索引，以及一个从不整理的元素数组](img/ihtab-group.svg)


```cpp
static constexpr unsigned int GROUP_SIZE = 8;
static constexpr size_t GROUP_BYTES = GROUP_SIZE * (1 + sizeof(ind_t));
static constexpr unsigned char EMPTY_H7 = 0xc0;
static constexpr unsigned char DELETED_H7 = 0x80;
static constexpr unsigned int LF_FACTOR = 1;
static constexpr unsigned int LF_DIVISOR = 2;
```

每八槽 40 字节：八个 tag，接着八个 `uint32_t` 索引，放在一个块里。这正是[组索引](#第-13-章组索引unordered_dense-50)最终采用的布局，只是宽度减半。存活 tag 是 7 位，最高位清零。`DELETED_H7`（`0x80`）只有最高位置位，`EMPTY_H7`（`0xc0`）最高两位。于是 `g & (g << 1)` 的最高位恰好在空槽位置为 1，`match_empty` 就是对它做一次 `movemask`。探测是按组线性进行。

它很快，原因在常量里：`LF_FACTOR / LF_DIVISOR` 是**最大负载因子二分之一**。查找几乎总是在其归属组内结束，所以 tag 比较就是整个探测。用内存换更短的探测对每个设计都开放，所以它不算索引上的想法。但它确实有效。在 32,000 倍程中，ihtab 的构建比这里除 unordered_dense 5.0 之外的每个映射都快。它还在[计数器表](#counters)中拥有三种最快的整数未命中之一。

元素数组从不压缩。一次删除在 `deleted` 位图中置位，`els_bound` 只增不减，所以一个 churn 中的表会不时重建自身，而不是填补空洞。这有两个后果，都体现在[测量](#第-15-章所有映射上的相同工作负载)里。第一，一次更替的 churn 之后，每条目内存翻倍，从 35.3 到 **70.6** 字节，并停在那里。表在重建之前，每个存活元素背着一个死亡元素。第二，ihtab 是这里唯一一个**不**像密集映射那样遍历的密集映射。迭代器必须检查每个元素的删除位，那个分支阻止编译器向量化循环。它的遍历耗时是 unordered_dense 5.0 的 7.95 倍，而其它密集映射在 1.00 到 1.48 之间。密集只有在数组里全是存活条目时才带来快速遍历。

## ixhtab，以及一个只有恒定大小 churn 才能发现的 bug

`ixht::ixhtab` 在 ihtab 之上加了可扩展哈希：一个 bin 目录，每个 bin 是一个用 16 位索引的 `ihtab`，bin 满时一分为二。在 churn 工作负载上它的表现与其它一切不同，原因是一个 bug：

```cpp
if (2 * els_num >= indexes_size)  // ixhtab.hpp:290
```

`els_num` 是**整张表**的存活计数，而 `indexes_size` 是**一个 bin** 的索引大小。对任何大于一个 bin 的表，这个比较恒为真，于是代码选择分裂 bin 而不是压缩它。被删除的槽位永不复用，所以一个 bin 的元素数组即便存活条目很少，也会被死亡条目填满。然后每个 bin 每次更替大约分裂一次，每次分裂让两半的存活占用率减半，而且永不合并回去。在恒定 50,000 存活元素上经历 40 次更替，堆从 **1.4 MB 增长到 44.8 MB**（每元素从 29.5 到 938.9 字节，而且还在翻倍）。一次命中从 8.2 ns 升到 17 到 30 ns 之间。`ihtab::rebuild()` 有一个同样形态的测试且是正确的，因为那里两个数描述的是同一张表。

我以 [vnmakarov/ihtab#2](https://github.com/vnmakarov/ihtab/issues/2) 报告了它并附上复现代码。值得带走的教训是这个测试：**只有一个在搅动时把元素数量保持得完全恒定的工作负载，才能发现这类 bug。** 大多数哈希映射基准没有这样的负载。

---

<a id="第-7-章boost-的-unordered_flat_map用一个溢出字节代替第十六个槽位"></a>
# 第 7 章　Boost 的 unordered_flat_map：用一个溢出字节代替第十六个槽位

[boost::unordered_flat_map](https://www.boost.org/doc/libs/latest/libs/unordered/doc/html/unordered/structures.html#structures_open_addressing_containers) 是一个 SwissTable，改动很小但意义重大：它把每组第 16 个元数据字节用于回答"是否不存在？"，而不是用作第 16 个槽位。

## 布局：15 个槽位，末尾一个字节

![十五个缩减哈希值与一个溢出字节，以及它置的那一位](img/boost-group15.svg)


16 个字节中有 15 个各保存一个每槽位的缩减哈希值。[Boost 的头文件](https://github.com/boostorg/unordered/blob/develop/include/boost/unordered/detail/foa/core.hpp)这样描述它们：

> `hi` 在第 i 个元素槽位可用时为 0，为 1 表示哨兵；当槽位被占用时，是一个取自元素原始哈希值的 [2,255] 范围内的值。

**哨兵不是墓碑。** 墓碑标记一个键被删除的槽位，boost 没有墓碑。哨兵是整张表唯一的一个字节，写在元数据数组的最后一组里。有了它，遍历无需单独的结束指针就知道在哪里停下。

每组第 16 个字节才是有意思的那个：

> `ofw` 即所谓的溢出字节。如果把一个哈希值为 `h` 的元素插入一个满组，就把溢出字节的第 `(h%8)` 位置 1，并探测下一组。

这有两个后果，头文件都点明了。第一，**没有为墓碑保留任何值**，所以缩减哈希有 254 个可能值，即 7.99 位。节省比听起来的小：再多保留一个值给墓碑也还剩 253 个值，7.98 位。墓碑真正的代价是它周围的编码。abseil 用控制字节的整个最高位放标记，使得"空或已删除"在插入时是一条 SIMD 测试。这才让它只剩 7 位哈希而不是 8 位。第二点更重要：

> 做一次不成功的查找（即元素不在表中）时，探测在第一个未溢出的组处停止。有 8 位用于表示溢出，使得我们极有可能在当前组就停止（当该组里没有任何元素以相同的 `(h%8)` 值溢出时就会如此），即使在高负载／高删除条件下也省下一次额外的组检查。关键在于哈希缩减对模 8 是不变的。

最后一句藏着一个巧妙的细节。缩减哈希是哈希的低字节，但 0 和 1 被保留，所以这两个值被映射为 8 和 9。这个映射不改变 `h % 8`，因此查找检查的溢出位与插入置位的那一位相同。映射是一张 256 项的表，每一项已经广播进一个 32 位字，可直接用于 SIMD 比较。indivi 用同款表但只重映射 0，unordered_dense 5.0 用的是 indivi 的版本。**这个想法属于 boost。**

## 一次查找：匹配，然后检查溢出位

```cpp
prober pb(pos0);
do{
  auto pos=pb.get();
  auto pg=arrays.groups()+pos;
  auto mask=pg->match(hash);
  if(mask){
    auto p=elements+pos*N;
    BOOST_UNORDERED_PREFETCH_ELEMENTS(p,N);
    do{
      auto n=unchecked_countr_zero(mask);
      if(BOOST_LIKELY(bool(pred()(x,key_from(p[n]))))){ return {pg,n,p+n}; }
      mask&=mask-1;
    }while(mask);
  }
  if(BOOST_LIKELY(pg->is_not_overflowed(hash))){ return {}; }
}
while(BOOST_LIKELY(pb.next(arrays.groups_size_mask)));
```

这是 SwissTable 的形态，只是 abseil 的 `MaskEmpty` 换成了 `is_not_overflowed`（上面省略了统计宏）。当指纹匹配时，boost 在比较第一个键之前先预取该组的槽位。boost 的组固定且对齐，所以元数据加载是**对齐的**（`_mm_load_si128`），而 abseil 的 16 字节从任意槽位开始，需要 `loadu`。匹配结果用 `& 0x7FFF` 掩码，让溢出字节永不被当作槽位。

`pow2_quadratic_prober` 按 `pos += ++step` 步进，与 abseil 相同的三角序列，且 `next()` 在 `step > mask` 时返回 false。所以即便一个查找始终找不到停止的理由，也会在访问完所有组后结束。最大负载因子 0.875。

## 一次删除无法清除一个位

溢出字节有代价，而代价正是它优点的镜像。一次插入置位，表示"某个类 *h* % 8 的键经过这里"。一次删除无法清除它。这一位由该类的所有键共享，也没有计数，所以映射不知道是否还有别的键需要它。在固定大小 churn 的表上，boost 的溢出位不断累积，未命中越走越远，只有重哈希能清除它们。

Boost 知道这一点并加以限制。当一次删除从某个组中移走一个键，而该键类的溢出位在该组中置位时，它就把表的最大负载减 1。那个键可能正是造成溢出的那个。在 churn 下最大负载逐步下降，直到某次插入触及它并触发重哈希，清除所有位。Boost 的源码称之为 anti-drift（抗漂移）机制。用 boost 自己的统计功能，在一个 200,000 条目、负载 0.81 的表上用增删对搅动测得：

*一次未命中平均读取的组数。1.00 表示每次未命中都在归属组停止，1.50 表示一半的未命中读了第二组。一次更替为 200,000 个增删对。采样点不是等距的，而是放在两次原地重哈希的前后，那是数字变动之处。着色单元格（这里以及其它每张表）按它与该列最优值的距离着色；在与 unordered_dense 5.0 相比的比率表中，则按与 1.00 的距离着色。*

| 增删对（以更替计） | 每次未命中读取的组数 |
| --- | --- |
| 0.00，刚构建 | 1.104 |
| 0.25 | 1.206 |
| 0.50 | 1.269 |
| 0.62 | 1.104 |
| 1.12 | 1.214 |
| 1.25 | 1.058 |

**数字先升后降。** 溢出位累积时它上升，从新表上每次未命中 1.104 组到半次更替后的 1.269。然后抗漂移机制触发重哈希，数字回落（第一次重哈希后 1.104，第二次后 1.058），再重新爬升。这一次运行中发生了两次，大约每 120,000 到 150,000 个增删对一次。bucket 数前后都是 245,759，所以表没有变大：boost 以同样大小重建到新数组中，只为清除那些位。

这些探测长度来自定义了 `BOOST_UNORDERED_ENABLE_STATS` 的构建，它给每次查找加上记账开销，使一次未命中从 3.9 ns 变慢到 10.4 ns。计数在两种构建下都精确。下面的时间来自普通构建。

## 为什么溢出位比墓碑退化得更温和

boost 和 abseil 都会在删除时留下某种只有重哈希才能清除的东西。那为什么其中一个糟糕得多？相同工作负载、相同哈希、相同机器，对 200,000 条目的表做一次未命中，取一次 churn 中最差的点。两张表占用率不同，因为容量不同：boost 负载 0.81，abseil 0.76。

*200,000 个整数键的表上每次未命中的时间。括号里是最差点除以新表的值。*

| 映射 | 未命中，刚构建 | 一次更替中最差 | bucket 数 |
| --- | --- | --- | --- |
| `boost::unordered_flat_map` | 3.91 ns | 5.71 ns（1.46x） | 245,759，不变 |
| `absl::flat_hash_map` | 6.26 ns | 14.62 ns（2.34x） | 262,143，不变 |

差别在于删除**留下的是什么**，可以归结为两点。

**两者都牺牲容量，但速率不同。** 后来的插入可以复用墓碑，因为 abseil 把键放进第一个空*或已删除*的槽位。但删除本身并不归还容量。`OverwriteFullAsDeleted()` 不改动剩余空间计数器，所以每个墓碑在重哈希前都计入负载因子。Boost 只有在被删键的类位在其组中置位时才降低最大负载，boost 自己的注释估计这约占 16% 的键。所以在 churn 下 abseil 表现得好像表比实际满得多，并付出更高负载因子的代价。

**未命中在空槽处停止，而删除不会制造空槽。** abseil 的未命中在第一个控制字节为空的窗口结束。删除写入 `kDeleted`，它不是空。所以 churn 不断通过插入消耗空槽，却几乎不产生新的空槽，随着供应耗尽，未命中越走越远。Boost 则靠溢出位停止未命中，而该位是八个中由 `h % 8` 选出的一个。一个对某个类已经溢出的组，仍能阻止其它七个八分之七的未命中。这就是为什么溢出字节是一个字节而不是单个标志。

作为交换，boost 的位在反方向上是*近似*的。它可能由一个后来被删除的键置位，所以 boost 的未命中有时会白白往前走。这只代价探测长度，而删除时递减的溢出计数器消除了它，见接下来几章。

## 擅长什么，代价是什么

擅长：每槽位 1.07 字节元数据（16 字节对应 15 槽），一次未命中测试只需一条 `and` 和一条 `test`，也没有需要花一位去表示的墓碑值。在每种整数查找工作负载上，它都是这里最快的两三个映射之一。

代价：恒定 churn 下更长的探测（未命中最多花重哈希修复之前的 1.46 倍时间），以及周期性的同尺寸重哈希。但它并没有因此输掉 churn 工作负载：在我测量的每个大小上，boost 的 churn 都比 unordered_dense 5.0 快，因为它起点领先太多。

unordered_dense 5.0 有三样东西是 boost 先有的：预广播指纹字的表（经 indivi 的版本）、访问完所有组后结束的探测（我在一次评审中才发现自己漏了它），以及 MSVC 上的预取。[第 18 章](#from-boost)有它们各值多少。

---

<a id="第-8-章folly-f14每个-chunk-一个溢出计数器"></a>
# 第 8 章　Folly F14：每个 chunk 一个溢出计数器

[folly](https://github.com/facebook/folly) 的 F14 是我所知的第一个用计数器而非位做成无墓碑 SwissTable 的设计。

## 布局：14 个 tag、一个 hosted 计数、一个 outbound 计数

![一个 F14 chunk：14 个 tag、control_ 与 outboundOverflowCount_](img/f14-chunk.svg)


```cpp
// Zero means an empty tag. tags_ array might be bigger
// than kCapacity to keep alignment of first item.
std::array<uint8_t, 14> tags_;

// Bits 0..3 of chunk 0 record the scaling factor between the number of
// chunks and the max size without rehash.  Bits 4-7 in any chunk are a
// 4-bit counter of the number of values in this chunk that were placed
// because they overflowed their desired chunk (hostedOverflowCount).
uint8_t control_;

// The number of values that would have been placed into this chunk if
// there had been space, including values that also overflowed previous
// full chunks.  This value saturates; once it becomes 254 it no longer
// increases nor decreases.
uint8_t outboundOverflowCount_;
```

F14 把组称为 **chunk**。它有 14 个 tag 而不是 15 或 16，因为在 16 字节对齐且条目至少 4 字节的前提下，这是空间效率最高的尺寸。对 4 字节条目是 12，这样 chunk 恰好占一条缓存线。tag 是哈希的最高字节，强制至少为 1，这样 0 就能表示空。

**chunk 0 中 `control_` 的低四位属于整张表。** 这里大多数映射把"重哈希前我能装多少元素"保存在容器对象里，abseil 保存在其堆块中控制字节之前的位置。F14 把它保存在 **chunk 0** 的元数据里，别无副本。对 14 槽 chunk，这是一个每 chunk 容量，所以表的上限是 `chunkCount * scale`。对多于一个 chunk 的表，scale 是 14 槽中的 12；对单 chunk 表，则是那一个 chunk 被设定的大小（2、6 或 14）：

```cpp
static std::size_t computeCapacity(std::size_t chunkCount, std::size_t scale) {
  return (((chunkCount - 1) >> Chunk::kCapacityScaleShift) + 1) * scale;
}
```

它在 chunk 数组分配时写入一次，插入时读取以决定这次插入是否必须重哈希。放在这里有两个原因。第一，它**不占内存**。hosted 溢出计数只用到 `control_` 的高四位，所以每个 chunk 的低四位都是空闲的。`sizeof(F14ValueMap)` 对 folly 很重要，那里这些映射以百万计。第二，非零的 scale 同时标记 chunk 0 为遍历终点，而遍历是按 chunk 向下走的。

## 一次查找：双重哈希代替三角探测

```cpp
std::size_t index = hp.first;
std::size_t step = probeDelta(hp);
auto needleV = loadNeedleV(hp.second);
for (std::size_t tries = chunkCount(); tries > 0;) {
  ChunkPtr chunk = chunkAt(moduloByChunkCount(index));
  ItemIter found{};
  if (chunk->forEachTagMatch(needleV, [&](unsigned i) { ... })) { return found; }
  if (FOLLY_LIKELY(chunk->outboundOverflowCount() == 0)) { break; }
  --tries;
  index += step;
}
```

`probeDelta` 是 `2 * tag + 1`。它总是奇数，因此会访问 2 的幂次数组的每个 chunk 一次。这就是双重哈希：两个归属 chunk 相同但 tag 不同的键会走*不同*的路径，而线性或三角探测会把它们送同一条路。Folly 在注释中解释，读起来像是对 abseil 和 boost 的直接回应：

```cpp
// We could also implement probing strategies that resulted in the same
// tour for every key initially assigned to a chunk (linear probing or
// quadratic), but that results in longer probe lengths.  In particular,
// the cache locality wins of linear probing are not worth the increase
// in probe lengths (extra work and less branch predictability) in
// our experiments.
```

## 一个删除可以递减的计数器

`outboundOverflowCount_` 统计归属本 chunk 或经过本 chunk、但没能放下的键。插入经过一个满 chunk 时递增它，**删除这样的键时再递减它**。与 boost 的位不同，它会回落，所以固定大小 churn 的表不会退化。unordered_dense 5.0 的索引就建立在这个想法上，而 F14 更早。

注释还点出两个限制。计数器**停在 254**，之后永不变化，所以病态的表可以永久堵住一个 chunk。而且**每个 chunk 只有一个计数器**，对哈希类一无所知。所以一旦有任何键溢出经过某个 chunk，之后在该 chunk 中的每次未命中都必须走到下一个。

## Value、Node、Vector

F14 在一张表之上提供三种映射。`F14ValueMap` 是扁平的，`F14NodeMap` 是节点式的，`F14VectorMap` 把值保存在由 4 字节索引指向的连续向量里。据我所知，它与 `ankerl::unordered_dense` 和 emhash8 一起，是少数被广泛使用的密集映射之一。这使它成为 unordered_dense 最近的亲戚。它的条目是 4 字节，因此获得 12 槽 chunk，tag、计数器和索引恰好塞进一条缓存线。

## 擅长什么，代价是什么

擅长：无墓碑的删除，这在 2019 年是任何其它 SwissTable 风格映射都没有的。还有双重哈希，它在负载下缩短探测，以及一张表之上三种容器形态。

代价：每个 chunk 一个计数器，不识别哈希类，以及一个无法回退的饱和点。这张表也比其他设计复杂，因为 chunk 携带容量记账，且 chunk 0 是特殊的。

我在 unordered_dense 5.0 中试过单一计数器和双重哈希，两者都没保留。[第 18 章](#counter-width)有数字。


---

<a id="第-9-章indivi-flat_umap每个哈希类一个溢出计数器"></a>
# 第 9 章　indivi flat_umap：每个哈希类一个溢出计数器

Guillaume Aujay 的 [indivi_collection](https://github.com/gaujay/indivi_collection) 是本文中最不出名的库，而 unordered_dense 5.0 的溢出计数器正来自它。它的 `flat_umap` 把 [F14](#第-8-章folly-f14每个-chunk-一个溢出计数器) 的溢出计数器推进了一步：每个哈希类一个计数器，而不是每组一个。

## 布局：16 个片段、8 个计数器、16 个距离半字节

![indivi 的 32 字节元数据组：片段、溢出计数器与距离半字节](img/indivi-metagroup.svg)


```cpp
struct alignas(32) MetaGroup
{
  alignas(16) unsigned char hfrags[16] = {}; // 1-Byte hash fragments (0 means empty)
  unsigned char oflws[8] = {}; // 1-Byte dual overflow counters (modulo 8, i.e. n and n+8 entries)
  unsigned char dists[8] = {}; // 4-bits distance counters from original bucket (low/high, modulo 8)
};
```

每槽位两字节元数据，放在一个 32 字节的结构里。16 个片段像 SwissTable 的一个组那样工作。8 个 `oflws` 是**每个哈希类一个计数器**。插入经过一个满组时递增自己类（`hash & 7`）的计数器，删除该键时递减它。16 个四位 `dists` 保存每个槽位的键离归属组有多少探测步。

## 一次查找，以及停在计数器上的未命中

探测是 SwissTable 的形态，其中 `get_overflow(hash) == 0` 相当于 abseil 的 `MaskEmpty()`：

```cpp
unsigned char get_overflow(std::size_t hash) const noexcept
{
  std::size_t pos = hash & 0x07;
  return oflws[pos];
}

void dec_overflow(std::size_t hash) noexcept
{
  std::size_t pos = hash & 0x07;
  if (oflws[pos] != 255) // not saturated
  {
    INDIVI_UTABLE_ASSERT(oflws[pos]);
    --oflws[pos];
  }
}
```

在 churn 的表上这比 boost 的溢出字节好，因为计数能降回去而位不能。在新表上它比 F14 的单一计数器好，因为它识别类。与 F14 一样它会饱和，在 255 处，indivi 自己的断言消息直白地说明了这意味着什么：*"溢出计数器饱和：墓碑将持续到重哈希。"*

最大负载因子 0.875。探测与 boost、abseil 和 unordered_dense 5.0 相同的按组三角走法：`gIndex = (gIndex + (++delta)) & mGMask` 与 boost 的 `pos=(pos+step)&mask` 逐行对应。

## 用迭代器删除而无需哈希：半字节

距离半字节为一个操作服务。要删除一个元素，带溢出计数的映射必须递减从键的归属到它所在槽位之间每一组的计数器。所以它必须知道归属。只有一个迭代器时，得到归属的办法是再对键做一次哈希。有了存下来的距离，归属就是当前组减去相应步数的探测序列。于是 `erase(iterator)` 不需要哈希，甚至不触碰键，对 `std::string` 键这省下一次完整的哈希和一次依赖加载。

## 擅长什么，代价是什么

擅长：本文扁平映射中每槽位信息量最大的（一个片段、一份类计数器、一个距离），无墓碑且识别类的删除，以及无需哈希的 `erase(iterator)`。

代价：每槽位两字节而不是一字节，加上记账工作：插入更新计数器和距离，删除把两者都撤销。

unordered_dense 5.0 的计数器来自 indivi。我也试过距离半字节，然后放弃了。两者都在[第 18 章](#from-indivi)。同一作者还提供另一张把这些全抛掉的映射：计数器、距离、对齐组都不要。它在我测量的每一列查找上都更快。那就是下一章。

---

<a id="第-10-章indivi-flat_wmapabseil-的窗口加每槽位一个字节"></a>
# 第 10 章　indivi flat_wmap：abseil 的窗口，加每槽位一个字节

本文中整数命中最快的映射来自上一章的同一位作者。`indivi::flat_wmap` 是 `flat_umap` 的兄弟：同一个仓库、同样的文件结构、同样的 SSE2 代码。但它的索引像 abseil 那样工作：每槽位一字节，一个从归属槽位开始的 16 字节窗口而不是固定组，用墓碑而不是计数器。在[工作负载表](#第-15-章所有映射上的相同工作负载)中，它在每一个查找列上都比 `flat_umap` 快 1.07 到 1.38 倍。这是我在别人的代码里发现的两个索引设计之间最大的差异。那个看似显然的原因——窗口——结果只是个小因素。

## 布局：每槽位一字节，用窗口代替组

![每槽位一个元数据字节、在归属槽位处非对齐读取的 16 字节窗口，以及让它可行的复制尾部](img/wmap-window.svg)


每槽位一字节，这就是全部元数据：没有计数器、没有距离、没有第二个数组。这个字节要么保存哈希片段，要么是两个标记之一，标记值的选择让*有符号*比较能把它们分开：

```cpp
static constexpr uint8_t EMPTY_FRAG{ 0x7F };     // 127
static constexpr uint8_t TOMBSTONE_FRAG{ 0x7E }; // 126
static constexpr uint8_t SETMAX_FRAG{ 0x7D };    // 125
```

每个被占用的槽位保存一个作为有符号字节小于 126 的片段，每个空闲槽位保存 126 或 127。所以"哪些槽位空闲"是对 125 做一次 `_mm_cmpgt_epi8`，"哪些被占用"是对 126 做一次 `_mm_cmplt_epi8`。片段是哈希的*低*字节。它在一张 256 项的预广播字表中查找，像 boost 那样，该表也把两个标记值映射到别的值。这留下 254 个可能的片段，接近 8 位。

归属位置是一个**槽位**。它来自哈希的高位。比较的 16 个字节是*从该槽位开始*的 16 个字节，用非对齐的 `_mm_loadu_si128` 读取。元数据末尾有 16 个额外字节重复开头 16 个，所以从最后一个槽位开始的窗口仍是一次加载。这与 abseil 用的是同一种窗口，出于同样的原因。与 abseil 的差异很小：8 位片段取自低字节而非高 7 位，归属来自高位而非低位，最大负载 0.8 而非 0.875。

## 一次查找

```cpp
do {
  const uint8_t* group = &mGroups.data[index];   // index is the home *slot*
  auto hfrags = MetaWGroup::load_hfrags(group);  // _mm_loadu_si128
  int matchs = MetaWGroup::match_hfrag(hfrags, hash);
  if (matchs) {
    item_type* pValue = &mValues.data[index];
    INDIVI_PREFETCH(pValue);
    do {
      int idx = first_bit_index(matchs);
      size_type valIdx = (index + idx) & mGMask;
      if (equal()(key, get_key(mValues.data[valIdx]))) { return { mValues.data + valIdx, valIdx }; }
      matchs &= matchs - 1;
    } while (matchs);
  }
  if (MetaWGroup::match_empty(hfrags)) { return { nullptr, 0 }; }
  index = (index + (++delta) * 16) & mGMask;
} while (index <= mGMask);
```

lane 编号加到归属*槽位*上，所以 lane 0 的匹配就是归属槽位本身。未命中停在**空**片段上，所以这是墓碑设计，并付出墓碑设计在 churn 下的一切代价。探测按 `(++delta) * 16` 步进：以 16 槽为单位的三角式，和 abseil 一样。

插入同理。键被放进**归属槽位 16 槽之内第一个空闲槽**，而 `flat_umap` 放进它归属所在那一个对齐组的第一个空闲槽。

## 速度来自指令，而非窗口

这两兄弟是我在别人的代码里能找到的最干净的比较：一位作者、一个仓库、一套 intrinsics。`flat_umap` 有对齐组、每槽位两字节元数据和溢出计数器。`flat_wmap` 有窗口、每槽位一字节和墓碑。取自 32,000 倍程的整数表：

*相对于 unordered_dense 5.0 的时间，越低越快。加粗为两者中较快者。*

| 设计 | 命中 | 未命中 | 构建 | churn |
| --- | --- | --- | --- | --- |
| `flat_umap`，对齐组 | 0.82 | 0.92 | **1.62** | **0.70** |
| `flat_wmap`，窗口 | **0.72** | **0.83** | 1.88 | 0.94 |

两种查找都更快，两种写工作负载都更慢。

**看似显然的解释是窗口，而它几乎解释不了什么。** 说法是这样的：有窗口时，一个键占据其归属 16 槽内第一个空位。分组映射则需要某一个特定组里有空位。整组全满比窗口完全没空位更可能发生，所以键最终离归属更近。这是真的，但几乎不值一提。我用相同的键、相同的负载模拟了两种放置方式：

*每次放置访问的 16 槽窗口或组数，越低越好。加粗为较优者。这只是放置的模拟，不涉及任何映射。*

| 负载 | 对齐组 | 从归属槽位起的窗口 |
| --- | --- | --- |
| 0.760 | 1.0318 | **1.0238** |
| 0.790 | 1.0436 | **1.0352** |
| 0.799 | 1.0481 | **1.0396** |

窗口消除的是一个本身已经低于 5% 的超出量中大约五分之一。

**真正解释它的是指令数和元数据的宽度。** 每个二进制一个映射，全部为命中：

*每次命中，越低越好。加粗为每对中较优者。"L1 misses"统计 L1 数据缓存未命中。*

| 条目 | `flat_umap` 指令 | `flat_wmap` 指令 | `flat_umap` L1 未命中 | `flat_wmap` L1 未命中 |
| --- | --- | --- | --- | --- |
| 1,000 | 53.3 | **47.3** | 0.876 | **0.378** |
| 50,000 | 54.6 | **48.3** | 3.744 | **3.297** |
| 1,000,000 | 72.6 | **64.4** | 4.733 | **3.856** |

每个大小每次命中少六到八条指令，而且缓存未命中更少**甚至在 1,000 条目、整张表都能装进 L1 时**。所以这不是大元数据数组的影响。它来自每槽位一字节而不是两字节，以及路径上没有溢出计数器要读。窗口是两者最显眼的区别，也是最不重要的。

## 擅长什么，代价是什么

擅长：在两种表大小下都是这里测得的整数命中最快者，在 500,000 倍程上整数未命中也最快（在 32,000 处与 boost 并列）。每槽位一字节元数据，与 abseil 并列为本文最精简的索引。被移位的键落得离归属尽可能近。

代价：墓碑以及随之而来的一切：未命中停在空片段上，在 churn 下变慢，只有重哈希能修复。构建在每个大小上都比它那分组的兄弟慢。而且它有我测得最宽的锯齿：在 32,000 倍程的 57 个大小上，一次命中最便宜与最昂贵的大小之间变化 **2.91 倍**。所以单一大小上的数字对它的说明力，比对其任何其它映射都低。

我把窗口做进了 unordered_dense 5.0 的一个副本，看它在那里值多少。[第 18 章](#wmap-steal)有结果，还有一个我没预料到的效应。

---

<a id="第-11-章用链代替探测emhash8-与-verstable"></a>
# 第 11 章　用链代替探测：emhash8 与 Verstable

两种设计不用探测序列就能回答"是否不存在？"。它们在元数据里存一条**链（chain）**，所以查找只访问归属相同的键，未命中在链尾结束。一个是 C++ 且密集，另一个是 C 且扁平。两者最终在同一处付出代价。

## emhash8：穿过索引的一条链，以及一个免费指纹

[emhash](https://github.com/ktprime/emhash) 是 ktprime 的一组映射，`emhash8::HashMap` 是其中密集的那个。它使用合并链接（coalesced chaining），而且很快。

### 布局：每 bucket 一个 {next, slot}，值放在向量里

![emhash8 的索引：一个 next 指针与一个 slot 字，以及它们串起的链](img/emhash8-index.svg)


```cpp
struct Index {
    size_type next;
    size_type slot;
};
```

每 bucket 8 字节，没有键也没有指纹字节，另有一个密集的 `_pairs` 数组存放值，类似 unordered_dense 的向量。`next` 是本 bucket 的链继续下去的那个 bucket，`slot` 是值在向量中的位置。

所有归属为 bucket *b* 的键都在一条从 *b* 开始的链表上。如果一个新键发现自己的归属被一个"自己归属在别处"的键占着，它就把那个键挪到另一个 bucket，自己占据归属。所以一条链总是从它的归属开始。这是[合并哈希（coalesced hashing）](https://en.wikipedia.org/wiki/Coalesced_hashing)，查找只会走到与自己同归属的键。

### 技巧：掩码之上的哈希位

```cpp
#define EMH_EQHASH(n, key_hash) ((static_cast<size_type>(key_hash) & ~_mask) == (_index[n].slot & ~_mask))
#define EMH_NEW(key, val, bucket, key_hash) \
    new (_pairs + _num_filled) value_type(key, val); \
    _etail = bucket; \
    _index[bucket] = {bucket, _num_filled++ | (static_cast<size_type>(key_hash) & ~_mask)}
```

`slot` 这个字必须足够大以便索引所有值，而表的槽位比这个字能计数的少。所以**高于 `log2(bucket count)` 的所有位都没用上，emhash8 用哈希位填满它们**。这个指纹不占内存，也不需要额外加载，因为那个字本来就要读。而且表越小它越*宽*：2^24 个 bucket 时 32 位字里剩 8 位，2^16 个 bucket 时剩 16 位。

### 一次查找

```cpp
const auto bucket = size_type(key_hash & _mask);
const auto& idx = _index[bucket];
auto next_bucket = idx.next;
if (static_cast<int>(next_bucket) < 0) return _num_filled;   // empty bucket: absent

const auto slot = idx.slot & _mask;
prefetch_read(reinterpret_cast<char*>(&_pairs[slot]));
if (EMH_EQHASH(bucket, key_hash)) {
    if (EMH_LIKELY(_eq(key, _pairs[slot].first))) return slot;
}
if (next_bucket == bucket) return _num_filled;               // chain of one: absent

while (true) {
    if (EMH_EQHASH(next_bucket, key_hash)) { ... }
    const auto nbucket = _index[next_bucket].next;
    // a prefetch of the next value left out here
    if (nbucket == next_bucket) return _num_filled;          // end of chain: absent
    next_bucket = nbucket;
}
```

对"是否不存在？"的答案是**链尾**。链只包含同归属的键，所以很短，而且大多数 bucket 根本没有链。任何地方都没有组比较。

### 擅长什么，代价是什么

擅长：密集的值向量，所以遍历是数组扫描，大值只让向量变大。免费的指纹。短的链，因为一条链只包含共享归属的键。

代价：**分支**。链的每一步都是一个依赖数据的分支，"到底有没有链"这个问题也是。这样的分支只有在答案几乎总相同时才便宜。这也是为什么未命中是 emhash8 在[测量](#第-15-章所有映射上的相同工作负载)中最弱的查找列（2.12，即超过 unordered_dense 5.0 两倍的时间）。[计数器](#counters)说明了原因：未命中必须走到链尾，而"到底有没有链"正是 CPU 无法预测的问题。驱逐还意味着插入一个新键可能重定位另一个键的索引条目。

我在 unordered_dense 5.0 中试过免费指纹，它输了。[第 18 章](#from-emhash8)说了为什么。

## Verstable：一个 16 位字里装着一条链

Jackson Allan 的 [Verstable](https://github.com/JacksonAllan/Verstable) 是一个 C 库，我没在任何基准对比里见过它，这很遗憾。它不作修改就能作为 C++ 编译，所以和其它一切进了同一个二进制。它把全部元数据打包进每 bucket 两个字节：

```cpp
#define VT_EMPTY               0x0000
#define VT_HASH_FRAG_MASK      0xF000 // 0b1111000000000000.
#define VT_IN_HOME_BUCKET_MASK 0x0800 // 0b0000100000000000.
#define VT_DISPLACEMENT_MASK   0x07FF // 0b0000011111111111, also denotes the displacement limit.
                                      // (rest of the comment left out)
```

![Verstable 的两个元数据字节（按位展开）：4 位片段、1 位 in-home、11 位位移，以及那条链](img/verstable-word.svg)


四位指纹，取自哈希的*高*位，因为 bucket 来自低位。一位表示"这个 bucket 里的键属于这里"。还有 11 位保存到*本 bucket 的*链中下一个键的二次位移。

于是所有归属 bucket 相同的键都在一条链表上，存放在本来闲置的 bucket 里。查找*只*访问存放着同归属键的 bucket。键和值存放在扁平的 bucket 数组中，两个数组来自一次 `malloc`，最大负载因子 0.9，没有墓碑。插入最多移动一个其它键，以维持"链从归属开始"的规则。

in-home 位是我在这篇文章中最喜欢的想法。它对"是否不存在？"给出**精确**的答案：要么属于这里的键就在这里，要么根本不存在属于这里的键。相比之下每个计数器设计都只是提示。[第 18 章](#counter-width)估算了一个精确测试在 unordered_dense 中值多少。

**它付出的是分支。** 每个二进制一个映射，在 50,000 条目的表上做 3,000 万次查找，取自[计数器表](#counters)：

*每次未命中，50,000 条目。越低越好。加粗为每列最优。*

| 映射 | 指令 | 周期 | 分支未命中 | L1 未命中 |
| --- | --- | --- | --- | --- |
| unordered_dense 5.0 | 57.2 | 21.0 | **0.108** | 3.27 |
| boost | 54.3 | **20.8** | 0.164 | **1.89** |
| Verstable | **46.5** | 42.1 | 0.808 | 1.96 |

一次 Verstable 未命中比 unordered_dense 5.0 **少 19% 的指令，却花两倍的周期**。这个设计兑现了它的承诺——指令少、缓存线少——然后在分支预测器上输掉。"我的归属 bucket 是不是一条链的起点，它有多长？"在每次查找上都是一个依赖数据的决定，而组比较不是。每次查找多出的 0.7 次分支未命中花掉约 11 个周期，是差额的一半。在最大负载 0.9 时，约 59% 的未命中从一条必须走下去的链开始。

构建是它最弱的列，原因相近。一次重哈希对每个键重跑整个插入。被占用的归属 bucket 会调用 `evict`，它再次对那里的键做哈希并走*它的*链。重哈希让 Verstable 每元素花 143 条指令和 79 个周期，而 unordered_dense 5.0 是 44 和 12。整个 200,000 条目的构建每元素有 2.398 次分支未命中，而后者是 0.132。

它在内存上表现不错。按分配的字节数计，8 字节值下它需要每条目 27.9 字节。仅次于 abseil（26.4），与 `flat_umap` 并列，略优于 boost（28.5），见[内存表](#memory)。

---

<a id="第-12-章robin-hoodunordered_dense-4110"></a>
# 第 12 章　Robin hood：unordered_dense 4.11.0

这是我自己直到 4.11.0 的映射。这个设计我写过[两次](https://martin.ankerl.com/2016/09/15/very-fast-hashmap-in-c-part-1/)[了](https://martin.ankerl.com/2026/09/04/unordered-dense-four-buckets-at-a-time/)。它是组索引取代的旧设计，而它的核心技巧据我所知是我原创的。

## 布局：距离在指纹之上，一次比较同时决定两者

![一个 bucket（按字节展开）：3 字节距离、1 字节指纹、4 字节值索引，以及前后连续的 bucket](img/rh-bucket.svg)


```cpp
struct standard {
    static constexpr std::uint32_t dist_inc = 1U << 8U;             // skip 1 byte fingerprint
    static constexpr std::uint32_t fingerprint_mask = dist_inc - 1; // mask for 1 byte of fingerprint

    std::uint32_t m_dist_and_fingerprint; // upper 3 byte: distance to original bucket. lower byte: fingerprint from hash
    std::uint32_t m_value_idx;            // index into the m_values vector.
};
```

每槽位 8 字节，其中没有键。`m_value_idx` 的四个字节是指向值向量的索引。另外四个是 `m_dist_and_fingerprint`，这一节讲的就是它们。低字节是指纹。高三个字节是离归属的距离，以 `dist_inc`（即 `1 << 8`）为单位计数。零表示 bucket 为空，距离 1 表示键就在它的归属 bucket。

[Robin hood 哈希](https://en.wikipedia.org/wiki/Hash_table#Robin_Hood_hashing)让一段连续 bucket 上的键按离归属的距离排序。一次插入如果离归属比它遇到的键更远，就占据那个 bucket，而另一个键继续往前。于是查找需要问"我离归属是不是比这个 bucket 里的键更远？"，而指纹检查需要问"这是不是同样的八个哈希位？"。因为距离在同一个 `uint32_t` 中位于指纹之上，**一次整数比较免费地以正确的优先级同时回答两者**。这个想法来自我的[2016 年文章](https://martin.ankerl.com/2016/09/21/very-fast-hashmap-in-c-part-2/)，那里距离和几个哈希位共享一个字节，`robin_hood` 也这样做。4.x 把它扩展到一个 32 位的字，含 24 位距离和完整一字节指纹。

## 一次查找：相等、小于，或继续

```cpp
while (true) {
    auto const* bucket = &at(m_buckets, bucket_idx);
    if (dist_and_fingerprint == bucket->m_dist_and_fingerprint) {
        if (m_equal(key, get_key(m_values[bucket->m_value_idx]))) {
            return {dist_and_fingerprint, bucket_idx, bucket->m_value_idx, true};
        }
    } else if (dist_and_fingerprint > bucket->m_dist_and_fingerprint) {
        return {dist_and_fingerprint, bucket_idx, 0, false};
    }
    dist_and_fingerprint = dist_inc(dist_and_fingerprint);
    bucket_idx = next(bucket_idx);
}
```

每个 bucket 三种结果。**相等**意味着指纹匹配，这个键值得比较。**大于是不存在的证明**：沿一段连续区域，键按它们的归属 bucket 排序。如果这个 bucket 里的键离它的归属比我们的键在这里应有的距离更近，那么从这里往后的每个键的归属都比我们的更靠后。我们的键不可能在它们之中。**小于**意味着继续走。空 bucket 的距离为 0，小于任何存活的 `dist_and_fingerprint`，所以它通过同一比较结束查找，没有特殊情况。

4.11.0 还有一条 SSE2 路径，一次对四个 bucket 做同样的事，那是[上一篇文章](https://martin.ankerl.com/2026/09/04/unordered-dense-four-buckets-at-a-time/)的主题。本文中 4.11.0 的测量使用那条路径。上面的标量循环在没有 SSE2 时运行，用于 `bucket_type::big` 和分段映射，以及指纹冲突之后的回退。

## 后移删除：永远没有墓碑

一次删除不只是释放槽位。它把后续 bucket 逐个前移一位，每次距离减一，直到遇到距离为 1 的 bucket 或空 bucket。这精确恢复了有序性。所以**在数小时的 churn 之后，每个距离和指纹都与用同样内容全新构建时会产生的一样**（只有值在向量中的顺序不同）。没有墓碑，没有用于清理的重哈希，探测长度不会漂移。这里所有设计中，只有 robin hood 在任何情况下都能做到这一点。

## 擅长什么，代价是什么

擅长：对"已删除？"最强可能的回答、紧凑的每槽位 8 字节，以及靠一次比较而非占用测试就停止的探测。

代价：**每个 bucket 一次抛硬币**。标量探测和插入的搬移循环都问一个答案不可预测的问题，每个 bucket 一次。标量探测每次命中 1.14 次分支预测失败，四 bucket SSE2 探测是 0.19。插入的搬移同样从每次插入 0.61 次预测失败降到 0.24 次。另外，robin hood 的探测长度在空表和满表之间大致翻倍，所以查找比任何其它设计都更紧跟负载因子。在一次跨多个倍程的命中扫描中，4.8.1 的标量探测在一个倍程最便宜与最昂贵的大小之间变化 2.05 到 2.35 倍。组索引是 1.07 到 1.28 倍。4.11.0 的 SSE2 探测收回了其中一部分：它是[锯齿图](#sawtooth)中的 1.84 倍，仍是那四张映射中最大的。

有三样东西延续到了[组索引](#第-13-章组索引unordered_dense-50)：取自哈希低字节的指纹和取自高位的归属、8 位指纹，以及密集值向量。有序性、搬移，以及 bucket 数组末尾的填充则没有。

---

<a id="第-13-章组索引unordered_dense-50"></a>
# 第 13 章　组索引：unordered_dense 5.0

这是我在 5.0 中替换掉 [robin hood](#第-12-章robin-hoodunordered_dense-4110) 的索引。我最了解这个设计，因为它是我把能想到的每个替代方案都做出来测量、留下胜者而建成的。我从其它映射拿的想法，以及试过又放弃的，在[第 18 章](#第-18-章unordered_dense-50-从别人那里拿了什么又放弃了什么)。它如何增长、编译器对它做了什么、用哪个哈希，在[第 19 章](#第-19-章构建组索引增长编译器哈希)。

## 布局：每 16 槽一个 88 字节块

![88 字节块（按字节展开）：16 个指纹、8 个计数器、16 个值索引，以及值向量](img/group-block.svg)


简化自 5.0.0 头文件中的 `basic_group` 和 `group_storage::block`：

```cpp
template <typename ValueIdx>
struct basic_group {
    using value_idx_type = ValueIdx;
    std::array<std::uint8_t, 16> m_fingerprints; // one per slot; 0 is an empty slot
    std::array<std::uint8_t, 8> m_overflows;     // how many entries with (fingerprint & 7) == i probed past this group
};

// what the index array is made of
struct block : basic_group<std::uint32_t> {
    std::array<std::uint32_t, 16> m_index;       // where in the value vector each slot's element is
};

std::vector<block> m_blocks;                     // 24 + 64 = 88 bytes per group, one array, no padding
```

16 个指纹、8 个溢出计数器、16 个值索引：每 16 槽 88 字节，即**每槽位 5.5 字节**，在单次分配中。值索引紧挨着它所属的指纹，位于固定偏移处。设计一开始并非如此，[把它们合并值多少](#one-array-or-two)在下面测量。超过 2^32 条目时有 `group_big`，其索引为 `size_t`，使一个块为 152 字节。

组来自哈希的高位，指纹来自低字节，所以两者独立。指纹 0 表示空，所以低字节为 0 的哈希改用指纹 8。这保持低三位不变，而那三位选择溢出计数器（哈希类）。这个映射属于 boost，做法也属于 boost：

```cpp
[[nodiscard]] constexpr auto make_fingerprint_words() -> std::array<std::uint32_t, 256> {
    auto t = std::array<std::uint32_t, 256>{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        t[i] = (i == 0 ? 8U : i) * 0x01010101U;
    }
    return t;
}
```

每一项保存已经复制到 `uint32_t` 四个字节中的指纹。于是 SSE2 比较只需一条 `movd` 和一条 `pshufd`，而不必真正按字节广播。构造这个字是一次 L1 加载，而不是五条指令。它处在每次查找、插入和删除的关键路径上。

## 一次查找

来自 `probe_from` 的循环，略作精简：

```cpp
auto const* groups = m_buckets.data();
while (true) {
    prefetch_index(groups, group_idx);
    auto const& group = groups[group_idx];
    auto lanes = match_fingerprint(group, word);
    while (lanes != 0) {
        auto const lane = first_lane(lanes);
        auto const value_idx = group.m_index[lane];
        if (m_equal(key, get_key(m_values[value_idx]))) {
            return {group_idx, value_idx, static_cast<std::uint8_t>(lane), true};
        }
        lanes &= lanes - 1;
    }
    // Not here if nothing of this class ever overflowed past this group, and not anywhere
    // once every group has been looked at.
    if (group.m_overflows[counter] == 0 || delta == m_group_mask) {
        return {0, 0, 0, false};
    }
    group_idx = next_group(group_idx, delta);
}
```

又是 SwissTable 的形态，有三点不同。槽位保存值索引而不是键，所以命中多一次依赖加载。未命中在其类的计数器为 0 时停止。以及走完所有组后停止，像 boost 那样。

**第四点区别是循环从哪里开始。** 当比较两个键是一次函数调用时，例如 `std::string` 的 `memcmp`，循环保存在寄存器里的一切都必须活过那次调用。于是编译器建立栈帧，在比较第一组之前保存计数器、掩码、delta、哈希和指纹字。在新表上只有约 3% 的查找会离开归属组。所以每次查找都为那个帧付账，只为一条几乎没人走的路径。

因此归属组被内联比较，之后的一切放进一个通过尾调用到达的独立函数（`probe_past_home`）。这只在键的比较真的是一次调用时做，由 `detail::key_compare_is_call<Key>` 判定。比较是寄存器比较时没有东西要保存，拆分只会多一次调用。这在 clang 下让 `std::string` 未命中的指令数省下 8 到 9%，时间也大致如此。字符串命中收益不到 2%，整数代码有无此优化完全相同。

`match_fingerprint` 有三个版本。有 [SSE2](https://en.wikipedia.org/wiki/SSE2) 时是 `_mm_cmpeq_epi8` 和 `_mm_movemask_epi8`：16 次比较成一个 16 位掩码。ARM 上的 NEON 没有 movemask，通常的替代（比较，然后窄化移位）把 16 个答案在 64 位字中隔开 4 位放置。所以掩码类型和两条 lane 之间的距离按版本各定义一次，`first_lane()` 除以那个距离。测试掩码、找到最低 lane、用 `m & (m - 1)` 清除它，则三个版本写一次即可。没有 SIMD 的回退是 [SWAR](https://en.wikipedia.org/wiki/SWAR)，在普通寄存器中一次处理八字节：

```cpp
[[nodiscard]] static auto match_zero_bytes(std::uint64_t x) -> unsigned {
    static constexpr auto lows = UINT64_C(0x7F7F7F7F7F7F7F7F);
    static constexpr auto highs = UINT64_C(0x8080808080808080);
    auto const zeros = ~(((x & lows) + lows) | x) & highs;
    return static_cast<unsigned>(((zeros >> 7U) * UINT64_C(0x0102040810204080)) >> 56U);
}
```

更常见的 `(x - ones) & ~x & highs` 少两条操作，但在这里是错的。一个零字节会向它上面的字节借位，所以紧挨 `0x00` 之上的 `0x01` 也会被报告为零。对查找这无害，因为每个候选反正都要与键比较。对寻找空槽的插入来说这是个 bug。末尾的乘法把八个高位收集成八个相邻的位。

NEON 在 ARM 上价值很大。在一颗 Neoverse N2 上，SWAR 版本在四个查找工作负载上落后于 4.11.0 的*标量* robin hood 探测，其余打平。用 `vceqq_u8`，同机器上测得 4.11.0 的整数命中耗时是 5.0 的 1.48 倍，整数未命中是 1.62 倍。所以向量比较正是组设计速度之源，它不是叠加的额外优化。

## 八个计数器，每个哈希类一个

插入发现自己归属组满时，在它经过的每个满组中递增自己类的计数器，删除则递减同样的计数器。未命中在自己类的计数器为 0 的第一组停止。每类计数器及删除时递减都来自 indivi，更早的"每组一个计数器"版本来自 F14。

接下来的问题是计数器该多宽：每组一个共享计数器、八字节、十六个 4 位计数器、三十二个 2 位计数器，或者一个精确的。[第 18 章](#counter-width)有测量。简而言之，每类一字节是计数器仍是一次对齐加载、同时又已经识别类的那个点。另外，计数器没能拦住的未命中中约 80% 由**兄弟（siblings）**造成。这些键的归属*就是*这一组，只是没放下。所以它们正沿着后来未命中要走的那条探测序列停在更远处。一个精确计数器对它们也得让未命中继续走。

## 一个永不结束的探测，以及阻止它的边界

停在计数器上的未命中有一种停在空槽上的未命中不会有的失败方式。如果它探测序列上的每个计数器都非零，就没有东西告诉它停下。构造这种状态每组只需一个键：填满一个组，让一个类 1 的键越过它，然后删除那些填满组的键。越过的键还在，它递增的计数器也还在。对每组都这么做，那么 `contains()` 一个不存在的类 1 键就会永远循环。在一个八组的表中只需八个选定的键。调用者控制的任何哈希都能做到，默认哈希配上专门挑选的键也能。

所以探测需要第二个不依赖计数器的出口：`|| delta == m_group_mask`。一个存在的键是在对其探测序列的一趟之内放置的，所以走遍所有组的走法可以停下。[Boost](#第-7-章boost-的-unordered_flat_map用一个溢出字节代替第十六个槽位)的 prober 一直有这个（`return step<=mask`），而 5.0 的开发分支直到发布前的评审才有。省略它的理由是：计数器会在每个类最远的条目之后放一个 0。这个理由是错的：计数器统计的是在*它们自己*的探测序列上经过本组的条目，而不是正在走的这一条。`indivi::flat_umap`，也就是计数器的来源，有同样的漏洞。我[报告了](https://github.com/gaujay/indivi_collection/issues/2)，当天就修好了。

这个边界是免费的：在 200,000 条目的表上，它把每次命中的指令从 83.6 降到 82.7，每次未命中从 69.5 降到 67.6，周期和分支未命中不变。它有一个副作用。此前删除计数器递减的 bug 会挂起测试套件，那很响亮；现在只会让查找变慢，那很安静。面对敌意哈希，这是正确的方向；对测试套件，则不是。所以 unordered_dense 现在有一个测试，测量未命中*多探测了多久*，而不只检查答案。

## 删除：递减，不设墓碑

一次删除清除指纹，并从归属走到条目所在组，沿途递减每个计数器。什么都不留下。然后，因为值是密集的，它把 `m_values.back()` 搬到空洞里。指向被搬动元素的槽位必须更新，而找到它意味着对被搬动元素的键再做一次哈希和第二次探测。

这听起来昂贵。我在百万条目处测过：一次删除加一次插入，对比一个有着同样两次未缓存探测、但不做搬动的序列：

*百万条目处每次删除加插入的时间。"without"列做一次查找、一次插入和一次对最后元素的删除，所以比"with the move"多做一个操作。因此两列之间的差小于搬动本身的代价。*

| 操作 | 带搬动 | 不带 |
| --- | --- | --- |
| `uint64_t` 键 | 57.0 ns | 56.2 ns |
| `std::string` 键 | 410.4 ns | 377.7 ns |

算上多出的那个操作，第二次哈希和探测对整数键约花 7 ns，对字符串键约 50 ns。整数情形便宜有三个原因。被搬动的元素总是向量中的最后一个，在 churn 循环中它留在缓存里。`do_erase` 先预取它，让那次加载与递减计数器同时发生。而整数哈希只是一次乘法，所以它的组访问启动得足够早，能重叠起来。对字符串，对堆指针后面 8 到 135 字节做的哈希是一次依赖加载，接着是一长串工作，其中没有任何部分能重叠。

字符串情形的修复办法是在每个值旁边存一个指向它的槽位。[第 18 章](#from-indivi)测过：恰在哈希昂贵处快约 10%，在向量增长的所有地方更慢。

<a id="drift"></a>
## 漂移，以及把键搬回归属

键放好之后不再移动。所以一个因为归属组满而落在别处的条目，**在归属组重新有空位后仍留在那里**。长时间 churn 的表比同等条目数的新表探测得更远。我在一个 churn 了 200 次更替的表上，在探测内部统计每次查找读取的组数。每次删除移除一个随机键，每次插入加入一个新的随机键，所以大小恒定：

*每次查找读取的组数，4,096 组。"写入命中"指通过 `operator[]` 找到键的查找；每轮 churn 是一次删除、一次插入和那么多次写入命中。*

| 负载因子 | 新表 | churn 后 | churn + 每轮 1 次写入命中 | churn + 每轮 4 次写入命中 |
| --- | --- | --- | --- | --- |
| **每次命中** |  |  |  |  |
| 0.76 | 1.031 | 1.136 | 1.094 | 1.056 |
| 0.80 | 1.039 | 1.204 | – | – |
| **每次未命中** |  |  |  |  |
| 0.76 | 1.052 | 1.265 | 1.163 | 1.099 |
| 0.80 | 1.086 | 1.432 | 1.279 | – |

**漂移是真实的，而且不小。** 在负载 0.76，churn 过的表每次命中比新表多读 10% 的组，每次未命中多 20%。接近最大负载 0.8 时是 16% 和 32%。本文初版说漂移是 1 到 3% 且停止增长。那来自一个用连续数字替换被删键的测试框架，哈希把它们如此均匀地散布到各组中，表几乎不漂移。用随机键得到的是上表。

**在删除时修复它代价太高。** 每次删除时，映射可以往后再看一组，找一个归属正是刚刚空出那一组的条目，把它搬回来。每次删除花 20 ns，只为每次查找省 0.4 到 0.6 ns。原因是在这个负载下*某个*计数器在 46% 的删除中，在空出的组里非零。每一次都要对两三个键做哈希来寻找候选。

**惰性修复很便宜，5.0 正是这么做的。** 当一次查找找到它的键时，探测已经知道键的归属组，无需第二次哈希。那个归属有没有空位，是对一个探测已经读过的组做一次 `match_empty`。于是 `move_home` 在命中时把找到的条目搬回归属，只要那里有空位，并且在任何本来就要写入的操作里这么做：`try_emplace`、`operator[]`、`insert`、`emplace`、`insert_or_assign` 和 `merge`。它故意不在 `find()` 中做，无论 const 与否：调用者把共享映射上的非 const `find` 视为只读，在那里写入会构成数据竞争。

表中右边两列就是 `move_home` 的效果。每轮一次写入命中时，它收回命中漂移的约 40% 和未命中漂移的一半。每轮四次写入命中时，两者都收回约 80%。它没能让表回到全新状态。

这在时间上值多少必须测量，因为百分之几的组看起来不多。我把同一个头文件编译两次，一次把 `move_home` 变成空操作，每个二进制一个映射。一张负载 0.80 的表 churn 40 次更替，然后单独计时：

*带 `move_home` 的时间除以不带的时间，越低越快。对照列没有写入命中，所以 `move_home` 从不运行，两个二进制应测得相同。*

| 条目 | 对照，无写入命中 | 未命中，每轮 1 次写入命中 | 命中 | churn 轮本身 |
| --- | --- | --- | --- | --- |
| 52,363（L2 内） | 1.000 | **0.771** | 0.912 | 0.927 |
| 838,860（L3 内） | 0.998 | **0.782** | 0.986 | – |
| 3,355,443（大于 L3） | 0.994 | **0.792** | 0.983 | – |

所以 `move_home` 让 churn 过的表上的未命中**在每种大小下都快 1.26 到 1.30 倍**。churn 轮本身快了 8%，因为它自己的插入和删除也在探测漂移过的表。我本以为表装不进缓存后收益会消失。一步位移落在下一个块里，而预取器已经加载了那里。它并没有消失。

CPU 计数器说明了原因。在 52,363 条目、每轮一次写入命中时，`move_home` 消除了整次运行 35% 的分支未命中（1,260 万对 1,930 万）、18% 的周期，以及仅 5.5% 的指令。**漂移的主要代价是"在这里停还是继续？"这个分支变得不可预测**，而表离开缓存并不会让分支变便宜。

不幸的是它并非对所有程序都有帮助。`move_home` 只在写入操作内的命中上运行，所以只读程序一无所获，对照列就是那样的程序。收益也主要在未命中上。它适合这样一类程序：以固定大小 churn 一个映射、按键写入，并且也会查询不存在的键。去重集合、带负向查询的缓存，或滑动窗口上的 `++m[key]` 计数器都是这种形态。我的基准套件里没有任何工作负载是这样的，所以套件对这个改动测得完全打平。

<a id="one-array-or-two"></a>
## 索引存放在哪里：一个数组还是两个

值索引过去是组旁边第二个数组。头文件里有一条注释说，多年前曾把拆分与合并的块作过比较，拆分在构建上快 10%。那是在另一个设计下测的，所以我重新测了一遍：一个 88 字节块、无填充、同样字节放在一次分配而非两次中。

内存按字节完全相同。在套件上，合并整体快 1.5 到 2.2%，在查找工作负载上快 4.4 到 5.3%。计数器说明得更多：每个二进制一个映射，全部为命中，在 200,000、800,000 和 400 万条目处。合并执行**少 7% 的指令**（每次查找 62.0 对 66.9 条），因为索引位于相对组的固定偏移处，而不是要计算第二个地址。它还有**少 12 到 14% 的 L1 未命中**，在 400 万条目处**少 28% 的 dTLB 未命中**（每次查找 3.79 对 5.30），因为一次查找触及两个内存区域而不是三个。

一个相关问题的结果反而打平。把指纹和计数器放进两个独立数组，能让四个组的指纹恰好塞进一条缓存线。一个 24 字节组有四分之一的概率跨越行边界。它在缓存中和在 2,000 万条目的表上测得相同（每次命中 57.1 对 57.0 ns）。跨行是免费的，因为第二行就是下一行，CPU 本来就会取它。独立的计数器数组也是免费的，因为它的地址只依赖组。所以它的加载与指纹加载同时启动，而不是在其之后。

## 擅长什么，代价是什么

擅长：没有墓碑，且计数器能降回去，所以恒定 churn 从不需要重哈希来修复表。churn 确实让探测变长，在负载 0.76 时每次命中约多 10%、每次未命中约多 20%，而 `move_home` 对被写入的键收回了其中大部分。密集值向量，所以遍历是数组扫描，64 字节的值只让向量变大而不让表变大。每槽位 5.5 字节元数据。以及一个把敌意哈希变成慢表而非死循环的边界。

代价：每次命中比扁平映射多一次依赖加载。这是这一家族的代价，不会消失。值向量按自己的节奏翻倍，而那份额外容量是 unordered_dense 相对 8 字节值的扁平映射在内存上差距的主要来源。以及一次删除要对被搬动元素的键再做一次哈希，整数约 7 ns，字符串约 50 ns。


---

<a id="第-14-章汇总表"></a>
# 第 14 章　汇总表

所有设计章节浓缩成两张表。第一张讲索引*是什么*，第二张讲它*如何表现*。每行加粗的单元格是让该设计成其为自身的选择。

## 元数据是什么

| 映射 | 键存放位置 | 每槽位元数据 | 一次比较多少 | 指纹 | 空／已删除标记 |
| --- | --- | --- | --- | --- | --- |
| abseil `flat_hash_map` | 扁平 | **1 字节** | **16，从归属槽位起** | 7 位，高位 | −128 / −2 |
| emilib | 扁平 | 1 字节 | 16，对齐 | 哈希 mod 253 | −128 / −127 |
| ihtab | 密集 | 5 字节 | 8，对齐 | 7 位，高位 | 0xc0 / 0x80 |
| boost `unordered_flat_map` | 扁平 | 1.07 字节 | 15，对齐 | 8 位（2..255），低字节 | 0 / **无** |
| folly F14 | 扁平、密集或节点 | 1.14 字节 | 14，对齐 | 8 位，高位 | 0 / **无** |
| indivi `flat_umap` | 扁平 | **2 字节** | 16，对齐 | 8 位 | 0 / 无 |
| indivi `flat_wmap` | 扁平 | 1 字节 | 16，从归属槽位起 | 8 位（254 个值），低字节 | 0x7F / 0x7E |
| emhash8 | 密集 | 8 字节 | 1 | **索引字中未用的高位** | `next < 0` / 无 |
| Verstable | 扁平 | 2 字节 | 1 | **4 位，高位** | 0 / 无 |
| unordered_dense 4.11.0 | 密集 | 8 字节 | 1，或 SSE2 时 4 | 8 位，低字节 | **距离 0** / 无 |
| unordered_dense 5.0 | 密集 | 5.5 字节 | 16，对齐 | 8 位，低字节 | 0 / **无** |
| `std::unordered_map` | 节点 | 8 字节（一个指针） | 1 | **无** | null / 无 |
| boost / abseil / F14 节点映射 | 节点 | 与扁平兄弟相同 | 与扁平兄弟相同 | 与扁平兄弟相同 | 与扁平兄弟相同 |

## 它如何表现

| 映射 | 探测方式 | 未命中停在 | 墓碑 | 放置后是否移动 | 最大负载 | 敌意哈希下是否终止 |
| --- | --- | --- | --- | --- | --- | --- |
| abseil `flat_hash_map` | 三角式，按 16 槽步进 | 窗口中的一个空字节 | 有 | 否 | 0.875 | 是 |
| emilib | 在对齐组上线性 | 组中的一个空字节 | 有 | 否 | 0.833 | 是 |
| ihtab | 在组上线性 | 组中的一个空 tag | 有 | 否 | 0.50 | 是 |
| boost `unordered_flat_map` | 按组三角式 | 其哈希类的一个溢出位 | 无 | 否 | 0.875 | 是 |
| folly F14 | 双重哈希 | 一个为 0 的溢出计数器 | 无 | 否 | 0.857 | 是 |
| indivi `flat_umap` | 按组三角式 | 其哈希类的一个溢出计数器 | 无 | 否 | 0.875 | 2026 年 9 月起 |
| indivi `flat_wmap` | 三角式，按 16 槽步进 | 窗口中的一个空字节 | 有 | 否 | 0.80 | 未检查 |
| emhash8 | 合并链 | 链尾 | 无 | 把一个键移出新键的归属 | 0.80 | 是 |
| Verstable | 二次链 | 精确的 in-home-bucket 位 | 无 | 最多移动一个键 | 0.90 | 是 |
| unordered_dense 4.11.0 | 线性 | 距离序 | 无 | 插入和删除时搬移 | 0.80 | 是 |
| unordered_dense 5.0 | 按组三角式 | 其哈希类的一个溢出计数器 | 无 | 仅在写入中的命中，移回自己的归属 | 0.80 | 是 |
| `std::unordered_map` | 每 bucket 一条链表 | 链表尾 | 不适用 | 否 | 1.0 | 是 |

boost 的"每槽位元数据"是 16 字节对应 15 槽，F14 是 16 字节对应 14 槽，unordered_dense 5.0 是 88 字节对应 16 槽。F14 的最大负载是 14 槽中的 12。"敌意哈希下是否终止"指当键被专门挑选，使探测序列上每个计数器或位都说"继续"时，查找仍会终止。

有三种方式读这两张表。

沿着"未命中停在"这一列往下看，就是哈希映射工作的最近十年。空槽是经典答案，也正是它强制产生墓碑。该列中其它一切都是不用空槽回答这个问题的方式：一个序（robin hood）、一个删除时可递减的计数器（2019 年 F14，2024 年 indivi 的按哈希类）、一个溢出位（2022 年 boost）、一个精确的位（2023 年 Verstable）。墓碑列中写着"无"的设计，恰好就是未命中列中写着"空"以外答案的设计。这并非巧合，它是同一个选择写了两遍。

沿着"每槽位元数据"往下看，是索引在存入任何键之前的内存成本。一字节是 SwissTable 的下限，boost 从 16 字节里挤出 15 槽，indivi 花两字节装三样东西。密集映射在这里看起来昂贵，5.5 或 8 字节，但这正是它们为知道值在哪里而付的钱。扁平映射通过让每个空槽都保留一个完整 `sizeof(value_type)` 来为同一件事付钱。[内存一节](#memory)测量每个存活条目的成本。值为 8 字节时这一列大致就是答案；值为 64 字节时顺序会颠倒。

沿着"一次比较多少"往下看，是分支预测器所见的东西，它比两张表中任何其它内容都更能解释测量结果。对 16 槽问一个问题的设计，每组有一次不可预测的分支。对每个槽问一个问题、或走一条链的设计，每访问一个元素就有一次。一次 Verstable 未命中比 unordered_dense 5.0 少 19% 的指令，却花两倍的周期，其中约一半差额是分支未命中。

## 一次查找触及什么

上面的表是静态的。下面的图把同样信息画成一次命中必须等待的加载链。哈希是算术运算，其后每个方框都是一次加载，其地址来自前一个方框，所以没有一个能提前启动。其中一次加载比其它便宜，标为琥珀色。在组索引和 ihtab 中，值索引与指纹在同一个块里，所以到需要它时通常已在缓存中。图中其它每次加载都去往不同的内存区域。

![每种设计在一次命中中等待的加载链，按家族分组](img/lookup-touches.svg)

扁平映射等待两次加载，密集映射等待三次。第三个方框是[家族代价](#第-3-章三大家族扁平密集节点)，没有哪种索引设计能移除它，因为它就是密集布局本身。变化的是它有多贵。在组索引和 ihtab 中琥珀色方框通常已在缓存里。F14Vector 的索引是独立数组，要花一次完整加载。

两种密集设计通过没有独立索引来避开它。unordered_dense 4.11.0 的 bucket 字把距离、指纹和值索引放在一起，emhash8 的索引字把链链接和值索引放在一起。所以两者都是密集的，却仍只等两次加载。它们在别处付账：一个每槽位 8 字节，另一个要走过一条链。

另外，同一深度的方框代价并不相同。组比较是一条 `movdqu`、一条 `pcmpeqb` 和一条 `pmovmskb`：16 个答案和一个分支。链的一步是一次加载加一次 CPU 必须猜测的分支。这就是为什么标着"+1 per chain step"的设计即使链很短也会输。

---

<a id="第-15-章所有映射上的相同工作负载"></a>
# 第 15 章　所有映射上的相同工作负载

整数键有十六种映射，字符串键有十四种，各加两行对照，boost 和 abseil 在其中用各自的哈希。七种工作负载，三种键值类型，所有映射在同一进程中，测量交错进行。字符串表中没有 Verstable 和 ihtab：两者都分配原始内存而从不构造键，所以键必须是 trivially copyable 的。

以下全部是相对于 `ankerl::unordered_dense 5.0` 的时间，所以 1.00 是速度相同，低于 1.00 是更快。每个数字是一个倍程内五个大小的几何平均。[第 2 章](#第-2-章一次查找的开销以及如何读懂这些数字)解释倍程、工作负载，以及五个大小给 churn 留下的误差，[第 22 章](#第-22-章数字是如何产生的)解释如何重跑这一切。

## 整数键

![每种映射在 build、hit、churn、iterate 上相对组索引的表现](img/bench-u64.svg)

`map<uint64_t, size_t>`，32,000 倍程。unordered_dense 的索引在 L2 中，值在 L3 中：

*相对于 unordered_dense 5.0 的时间：0.80 是少 20% 时间，1.50 是多 50%。越低越快。加粗为每列最快的映射。蓝色单元格比 unordered_dense 5.0 快，琥珀色更慢。*

| 映射 | build | hit | miss | 50% hits | iterate | churn | insert/erase |
| --- | --- | --- | --- | --- | --- | --- | --- |
| unordered_dense 4.11 | 2.33 | 1.52 | 1.55 | 1.42 | 0.98 | 1.47 | 1.43 |
| unordered_dense 5.0 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 |
| boost flat | 1.69 | 0.80 | 0.83 | 0.87 | 10.19 | 0.77 | 0.92 |
| boost flat，自有哈希 | 1.68 | 0.80 | 0.83 | 0.87 | 10.45 | 0.77 | 0.91 |
| absl flat | 1.62 | 0.75 | 1.42 | 0.93 | 14.36 | 1.19 | 1.28 |
| absl flat，自有哈希 | 1.12 | 0.77 | 1.43 | 0.94 | 13.04 | 1.19 | 1.28 |
| F14Value | 1.71 | 0.93 | 1.47 | 1.07 | 8.43 | 1.24 | 1.32 |
| F14Vector | 1.77 | 1.07 | 1.10 | 1.08 | 1.48 | 1.35 | 1.38 |
| emhash8 | 2.88 | 1.20 | 2.12 | 1.51 | 1.00 | 1.23 | 1.27 |
| emilib | 1.91 | 1.10 | 1.12 | 1.10 | 5.07 | 0.93 | 1.10 |
| indivi flat_umap | 1.62 | 0.82 | 0.92 | 0.88 | 6.11 | 0.70 | 0.89 |
| indivi flat_wmap | 1.88 | 0.72 | 0.83 | 0.82 | 9.15 | 0.94 | 0.97 |
| Verstable | 3.14 | 1.08 | 2.05 | 1.38 | 11.03 | 1.09 | 1.16 |
| ihtab | 1.10 | 1.00 | 1.10 | 1.02 | 7.95 | 1.13 | 1.13 |
| std::unordered_map | 5.55 | 1.88 | 4.04 | 2.23 | 32.53 | 2.13 | 2.14 |
| boost node | 4.53 | 1.15 | 0.87 | 1.12 | 13.82 | 1.38 | 1.46 |
| absl node | 3.94 | 1.06 | 1.39 | 1.11 | 16.37 | 1.88 | 1.75 |
| F14Node | 4.15 | 1.15 | 1.34 | 1.22 | 11.96 | 2.06 | 1.90 |

逐列读，各设计章节就在其中显现。

未命中列就是"是否不存在？"这个问题。abseil 在命中上比 boost 和 flat_umap 快（0.75），在未命中上比两者都慢（1.42）。它的未命中必须找到一个空控制字节，而在负载 7/8 时那常常不在第一个窗口里。boost（0.83）、flat_umap（0.92）和 unordered_dense 5.0 几乎总在归属处停止。它们有一个显式的测试"是否有一个我这个类的键溢出经过了这里"，不需要空槽。在其它方面相似的 SwissTable 之间，这在未命中上值 1.4 到 1.7 倍。

churn 列并不像设计章节可能让你期待的那样。boost 这里是 0.77，在 500,000 倍程是 0.52，尽管[它自己的章节](#第-7-章boost-的-unordered_flat_map用一个溢出字节代替第十六个槽位)显示其未命中恰在这个工作负载下最多慢 1.46 倍。两者都成立。Boost 起点领先如此之多，即使在最差点它仍是更快的映射。unordered_dense 5.0 的计数器也没能让探测长度保持平坦。长时间 churn 后，它的未命中在负载 0.76 处读 1.27 组（[第 13 章](#drift)）。这与 boost 最差的 1.27 大致相当，只是 boost 随后会在下次重哈希时回落。若要看这个工作负载的吞吐量，读这一列，选 boost。记住每个倍程五个大小在不同映射之间的 churn 上可能有高达四分之一的误差。

链式设计输在未命中上。emhash8 的 2.12 和 Verstable 的 2.05 是这里任何现代设计中最慢的未命中，下面的[计数器](#counters)表明原因不是指令。一条链必须走到尾，而到底有没有链是不可预测的。

遍历列几乎就是家族划分。密集映射 0.98 到 1.48，每个扁平映射 5 到 14 倍，节点映射 12 到 33 倍。这是本文中最大的比率，完全来自扁平映射必须走过它的空槽。例外是 ihtab 的 7.95，它虽是密集的却仍像扁平映射那样遍历，因为它的迭代器必须[对每个元素检查一个删除位](#第-6-章两种朴素的-swisstableemilib-与-ihtab)。

构建列有一个意外，而与索引无关。absl flat 用自有构建是 1.12，用 unordered_dense 的哈希构建是 1.62。对整数键，`absl::Hash<uint64_t>` 比 unordered_dense 基于乘法的哈希便宜得多，而构建比任何其它工作负载都更多地做哈希。同一映射、同一索引，仅哈希就差 1.45 倍。这就是设置各映射自有哈希对照行的原因。

在 500,000 倍程，图景变了。这些表在最小大小是 13.1 MB，最大是 24.3 MB（unordered_dense 的索引加值），而基准运行的核心有 32 MB 的 L3。所以索引不再装进 L2，索引和值争夺 L3：

*相对于 unordered_dense 5.0 的时间，越低越快，加粗为每列最快。*

| 映射 | build | hit | miss | 50% hits | iterate | churn | insert/erase |
| --- | --- | --- | --- | --- | --- | --- | --- |
| unordered_dense 4.11 | 2.05 | 1.47 | 1.50 | 1.49 | 1.00 | 1.26 | 1.26 |
| unordered_dense 5.0 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 |
| boost flat | 1.38 | 0.78 | 0.69 | 0.76 | 6.16 | 0.52 | 0.70 |
| boost flat，自有哈希 | 1.37 | 0.78 | 0.70 | 0.76 | 6.22 | 0.52 | 0.69 |
| absl flat | 1.42 | 0.73 | 0.77 | 0.74 | 8.83 | 0.64 | 0.81 |
| absl flat，自有哈希 | 1.07 | 0.72 | 0.78 | 0.72 | 8.72 | 0.64 | 0.81 |
| F14Value | 1.95 | 0.88 | 1.17 | 0.95 | 4.56 | 1.02 | 1.06 |
| F14Vector | 1.92 | 1.16 | 1.09 | 1.12 | 1.02 | 1.02 | 1.15 |
| emhash8 | 2.57 | 1.04 | 1.13 | 1.06 | 1.00 | 0.91 | 0.96 |
| emilib | 1.62 | 1.04 | 0.80 | 0.98 | 3.69 | 0.70 | 0.81 |
| indivi flat_umap | 1.38 | 0.82 | 0.88 | 0.82 | 3.89 | 0.55 | 0.73 |
| indivi flat_wmap | 1.75 | 0.63 | 0.64 | 0.64 | 4.95 | 0.62 | 0.61 |
| Verstable | 2.58 | 0.75 | 0.94 | 0.80 | 5.63 | 0.66 | 0.73 |
| ihtab | 1.28 | 1.01 | 1.09 | 1.04 | 3.54 | 0.68 | 0.81 |
| std::unordered_map | 6.04 | 1.73 | 3.46 | 2.10 | 64.43 | 1.89 | 1.94 |
| boost node | 4.86 | 1.16 | 0.84 | 1.11 | 31.14 | 0.95 | 1.17 |
| absl node | 4.54 | 1.07 | 0.96 | 1.04 | 16.99 | 1.10 | 1.27 |
| F14Node | 5.09 | 1.08 | 1.20 | 1.14 | 23.76 | 1.47 | 1.50 |

密集布局的代价随表增长。boost 命中从 0.80 到 0.78，未命中从 0.83 到 0.69；abseil 从 0.75 到 0.73，从 1.42 到 0.77。[密集家族](#第-3-章三大家族扁平密集节点)多出的那次依赖加载从几个周期变成一次缓存未命中，组索引较大的元数据更早离开 L2。当每次查找都在等内存时，它触及的区域数量比探测停在哪里更重要。这也是 abseil 的未命中有如此大改善的原因。

`indivi::flat_wmap` 在两个倍程中都有最快的整数命中，这里是 0.63。它也有我测过的映射中[最宽的锯齿](#第-10-章indivi-flat_wmapabseil-的窗口加每槽位一个字节)，所以单一大小上的单个数字对它的说明力很小。

## 字符串键

![每种映射在字符串工作负载上相对组索引的表现](img/bench-str.svg)

`map<std::string, size_t>`，键长 8 到 135 字节，多为短键，32,000 倍程：

*相对于 unordered_dense 5.0 的时间，越低越快，加粗为每列最快。*

| 映射 | build | hit | miss | 50% hits | iterate | churn | insert/erase |
| --- | --- | --- | --- | --- | --- | --- | --- |
| unordered_dense 4.11 | 1.23 | 1.12 | 1.04 | 1.09 | 1.00 | 1.04 | 1.06 |
| unordered_dense 5.0 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 |
| boost flat | 1.43 | 0.87 | 0.90 | 0.89 | 4.17 | 0.88 | 0.89 |
| boost flat，自有哈希 | 1.65 | 1.15 | 1.34 | 1.12 | 3.99 | 0.93 | 1.02 |
| absl flat | 1.26 | 0.93 | 1.06 | 0.90 | 5.35 | 0.94 | 0.97 |
| absl flat，自有哈希 | 1.25 | 0.96 | 1.05 | 0.92 | 5.23 | 0.93 | 0.97 |
| F14Value | 1.40 | 0.99 | 1.06 | 0.97 | 3.44 | 0.94 | 1.01 |
| F14Vector | 1.26 | 0.98 | 0.94 | 0.97 | 1.00 | 1.02 | 1.03 |
| emhash8 | 1.75 | 0.97 | 1.21 | 1.00 | 0.98 | 1.10 | 1.12 |
| emilib | 1.59 | 0.95 | 0.98 | 0.97 | 3.48 | 0.92 | 0.99 |
| indivi flat_umap | 1.44 | 0.96 | 1.08 | 0.95 | 2.83 | 0.80 | 0.99 |
| indivi flat_wmap | 1.41 | 0.90 | 0.97 | 0.91 | 3.64 | 0.93 | 0.96 |
| std::unordered_map | 2.64 | 1.15 | 2.52 | 1.41 | 45.97 | 1.64 | 1.56 |
| boost node | 1.93 | 0.83 | 0.92 | 0.86 | 10.27 | 1.10 | 1.03 |
| absl node | 1.94 | 0.88 | 1.08 | 0.86 | 8.20 | 1.13 | 1.09 |
| F14Node | 1.72 | 0.87 | 1.04 | 0.87 | 8.28 | 1.09 | 1.10 |

在命中、未命中和 churn 上，几乎所有现代映射彼此相差在 15% 以内。哈希和键比较占了大部分工作，而每个映射拿到的都是同一个哈希。`std::unordered_map` 的 2.52 未命中是例外，boost 用自有哈希的 1.34 是下表要说的对照。所以对字符串键，你选哪种索引关系不大，选哪个哈希关系很大。

F14Vector 拥有密集映射中最快的字符串未命中，0.94，这在测试框架能分辨的范围内。在 32,000 条目处每个二进制一个映射测得，unordered_dense 每次字符串未命中需 129.7 条指令，F14Vector 是 132.7，时间 18.01 ns 对 17.61：指令更少，时间多 2.3%。在探测拆分之前，它在两项上都落后 8 到 9%。剩下的是每次查找多 1.2 次 L1 未命中。它们来自 unordered_dense 在任何指纹比较之前发出的两次索引预取。在一次什么都没匹配上的未命中中，它们取了一条永不会被读的缓存线。它们保留着，因为去掉其中任何一个在两种编译器上、从 50,000 到 1,600 万条目都测不出变化。

对照行显示哈希有多重要。下面是同一工作负载，用只写出类型名就会得到的哈希：

*相对于 unordered_dense 5.0 的时间，越低越快，加粗为每行最快。*

| 工作负载 | boost，用 unordered_dense 的哈希 | boost，自有哈希 | abseil，用 unordered_dense 的哈希 | abseil，自有哈希 |
| --- | --- | --- | --- | --- |
| hit | 0.87 | 1.15 | 0.93 | 0.96 |
| miss | 0.90 | 1.34 | 1.06 | 1.05 |
| build | 1.43 | 1.65 | 1.26 | 1.25 |
| churn | 0.88 | 0.93 | 0.94 | 0.93 |

`boost::hash<std::string>` 让 boost 命中慢 32%，未命中慢 49%。这把一张领先 unordered_dense 5.0 的映射变成落后于它的映射。`absl::Hash<std::string>` 让 abseil 命中慢 3%，未命中、构建和 churn 快约 1%。所以"boost 在字符串查找上更快"对使用 unordered_dense 哈希的 boost 成立。开箱即用则不成立，而 abseil 的默认哈希是站得住的。对整数键，两者的情形相反：整数表中 `absl::Hash<uint64_t>` 构建快 1.45 倍，而 `boost::hash<uint64_t>` 与 unordered_dense 的哈希相差在 1% 以内。

## 64 字节映射值

![每种映射在 64 字节映射值下相对组索引的表现](img/bench-big.svg)

`map<uint64_t, some_64_byte_struct>`，32,000 倍程。只改变了值的大小，而那正是分隔扁平与密集的轴：

*相对于 unordered_dense 5.0 的时间，越低越快，加粗为每列最快。*

| 映射 | build | hit | miss | 50% hits | iterate | churn | insert/erase |
| --- | --- | --- | --- | --- | --- | --- | --- |
| unordered_dense 4.11 | 1.98 | 1.38 | 1.54 | 1.36 | 0.99 | 1.39 | 1.27 |
| unordered_dense 5.0 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 | 1.00 |
| boost flat | 1.72 | 0.90 | 0.83 | 0.94 | 3.89 | 0.76 | 0.84 |
| boost flat，自有哈希 | 1.71 | 0.90 | 0.83 | 0.95 | 3.90 | 0.76 | 0.84 |
| absl flat | 1.23 | 0.80 | 1.40 | 0.83 | 3.10 | 0.89 | 0.95 |
| absl flat，自有哈希 | 0.93 | 0.83 | 1.38 | 0.82 | 3.12 | 0.89 | 0.95 |
| F14Value | 1.74 | 1.06 | 1.53 | 1.07 | 3.36 | 1.14 | 1.17 |
| F14Vector | 1.77 | 1.07 | 1.09 | 1.07 | 1.02 | 1.18 | 1.18 |
| emhash8 | 2.58 | 1.04 | 2.09 | 1.12 | 1.05 | 1.10 | 1.03 |
| emilib | 1.75 | 1.10 | 1.11 | 1.14 | 2.79 | 0.90 | 1.01 |
| indivi flat_umap | 1.62 | 0.89 | 0.94 | 0.94 | 2.78 | 0.73 | 0.87 |
| indivi flat_wmap | 1.79 | 0.76 | 0.83 | 0.85 | 3.20 | 0.89 | 0.81 |
| std::unordered_map | 5.34 | 1.44 | 4.27 | 1.56 | 25.07 | 1.83 | 1.76 |
| boost node | 3.95 | 1.08 | 0.87 | 1.08 | 5.87 | 1.12 | 1.18 |
| absl node | 3.47 | 1.00 | 1.36 | 1.02 | 4.74 | 1.40 | 1.24 |
| F14Node | 3.63 | 1.05 | 1.34 | 1.10 | 4.72 | 1.65 | 1.43 |

用相同哈希时，密集映射的构建比 boost、F14Value、emilib 和 indivi 快 1.6 到 1.8 倍。表增长时，密集映射随向量增长把值按顺序搬一次，并重建每槽位 5.5 字节的索引。扁平映射把每个 72 字节槽位搬到一个新的哈希地址。密集映射的遍历也快 2.8 到 3.9 倍，因为没有空的 72 字节槽位要走。abseil 是构建列的例外，用 unordered_dense 的哈希是 1.23，用自己的哈希是 0.93。这与整数表中的哈希效应相同，这里约 1.3 倍。

boost、abseil 和 indivi 在查找和 churn 上保持优势，boost 的 churn 是 0.76。F14Value 和 emilib 则没有。所以这个权衡正是三大家族所描述的，只是在最容易看清的值大小上呈现出来。

<a id="memory"></a>
## 内存

![64 字节值下每条目字节数：各映射申请了什么，对照内核实际提供了什么](img/memory-big.svg)

内存有两个合理答案，而它们在谁赢上意见不一，所以两者都在这里。申请字节数是映射分配而未释放的量，通过拦截 `malloc`、`mmap` 和 `aligned_alloc` 统计。峰值常驻字节数是内核在最高点实际必须提供的量，从 `VmHWM` 读出。第一个是用来争论设计的数字，第二个是机器会耗尽的数字。两者都是 32,000 倍程、`uint64_t` 键的几何平均。"churn 后"列在一整轮 churn 之后测量，所以显示的是删除留下的东西的内存代价。

*每存活条目分配的字节数，越低越好，加粗为每列最精简者。行按家族分组（先扁平，再密集，再节点），组内排序。*

| 映射 | 8 字节值 | churn 后 | 64 字节值 | churn 后 |
| --- | --- | --- | --- | --- |
| absl flat | 26.4 | 30.3 | 113.3 | 130.2 |
| Verstable | 27.9 | 27.9 | – | – |
| indivi flat_umap | 27.9 | 27.9 | 114.9 | 114.9 |
| boost flat | 28.5 | 28.5 | 122.1 | 122.1 |
| F14Value | 28.5 | 28.5 | 114.1 | 114.1 |
| indivi flat_wmap | 30.3 | 34.8 | 130.2 | 149.5 |
| emilib | 30.3 | 30.3 | 130.2 | 130.2 |
| unordered_dense 5.0 | 31.8 | 31.8 | 107.6 | 107.6 |
| F14Vector | 32.9 | 32.9 | 115.3 | 115.3 |
| ihtab | 35.3 | 70.6 | – | – |
| unordered_dense 4.11 | 36.4 | 36.4 | 112.3 | 112.3 |
| emhash8 | 37.1 | 37.1 | 117.0 | 117.0 |
| std::unordered_map | 44.4 | 44.4 | 108.4 | 108.4 |
| absl node | 46.2 | 48.3 | 94.2 | 96.3 |
| F14Node | 46.5 | 46.5 | 94.5 | 94.5 |
| boost node | 47.4 | 47.4 | 95.4 | 95.4 |

*每存活条目峰值常驻字节数，同样的映射，同样的顺序。*

| 映射 | 8 字节值 | churn 后 | 64 字节值 | churn 后 |
| --- | --- | --- | --- | --- |
| Verstable | 42.6 | 62.1 | – | – |
| emilib | 45.5 | 63.5 | 242.1 | 261.5 |
| F14Value | 48.7 | 68.2 | 218.3 | 237.8 |
| abseil flat | 48.8 | 75.0 | 218.1 | 271.5 |
| boost flat | 52.7 | 75.5 | 236.8 | 275.4 |
| indivi flat_umap | 54.9 | 72.9 | 225.8 | 243.6 |
| indivi flat_wmap | 58.6 | 85.8 | 256.8 | 315.3 |
| emhash8 | 39.1 | 57.0 | 166.0 | 185.2 |
| unordered_dense 5.0 | 42.0 | 54.0 | 166.5 | 178.2 |
| unordered_dense 4.11 | 42.0 | 61.3 | 158.9 | 178.2 |
| ihtab | 49.4 | 126.5 | – | – |
| F14Vector | 50.6 | 70.0 | 188.0 | 207.3 |
| F14Node | 39.6 | 57.2 | 84.9 | 104.1 |
| absl node | 45.3 | 65.7 | 89.4 | 111.2 |
| boost node | 45.4 | 65.5 | 91.2 | 112.7 |
| std::unordered_map | 46.1 | 63.7 | 108.1 | 127.3 |

扁平映射每槽位存放一个 16 或 72 字节的 `value_type`，密集映射把同样的东西放进向量再加索引。Verstable 和 ihtab 没有 64 字节的数字。测量内存的适配器直接存放映射值，而这两个库的 C 接口不做我没做的修改就接受不了那么大的值。

按分配字节数、8 字节值计，扁平映射胜出，而且很接近：每条目 26 到 30 字节，对 unordered_dense 5.0 的 31.8。那是负载 0.875 下每槽位一字节元数据，对负载 0.8 下 5.5 字节。在此之上是翻倍的 `std::vector` 的额外容量，大部分差异来自那里。那份额外容量是一个设置，不是设计的属性。值容器是模板参数。一个按 1.5 倍而非 2 倍增长的容器测得每条目内存少 10%，构建慢 14%（64 字节值时内存少 13%、慢 19%）。那两个数字来自有自身基线的独立实验，所以只有百分比能搬到上表。它把内存带到接近 boost 的水平，代价是构建，那是 unordered_dense 领先的列，所以 2 倍仍是默认。顺便说，这里每个映射都是翻倍：folly 常被引用的 1.406 增长因子只适用于显式 `reserve`，绝不适用于插入。

按常驻页计，顺序变了。abseil 申请 26.4 字节却占用 48.8，unordered_dense 申请 31.8 占用 42.0。一个翻倍的映射会释放旧数组，而 glibc 不把那内存归还内核，所以它保持常驻并计入峰值。扁平映射释放的是完整槽位数组，每槽位 `sizeof(value_type)`。密集映射释放的是每槽位 5.5 字节的索引和一个值向量。两张表之间的比率比任何其它数字都更干净地按家族给映射排序：

*每家族，峰值常驻字节数除以分配字节数。*

| 家族 | 8 字节值 | 64 字节值 |
| --- | --- | --- |
| 节点 | 0.85 到 1.04 倍 | 0.90 到 1.00 倍 |
| 密集 | 1.05 到 1.55 倍 | 1.41 到 1.63 倍 |
| 扁平 | 1.50 到 1.97 倍 | 1.86 到 1.97 倍 |

低于 1.00 不是错误。分配计数对每次分配收取 `malloc_usable_size` 加 glibc 的八字节头，对许多小分配，这比页取整多算了一点点。

64 字节值时，节点映射在两张表中都胜出。扁平映射为每个空槽按值的完整宽度付账。负载 0.875 时那是 82 字节的槽位装 72 字节的数据，还没算元数据。密集映射付 72 字节，加约 7 字节索引，再加向量的额外容量。节点映射付 72 字节加一个指针再加分配器头。节点映射每条目申请 94.2 到 108.4 字节，占用 84.9 到 108.1。unordered_dense 申请 107.6 占用 166.5，扁平映射申请 113 到 130 占用 218 到 315。这是唯一一列 `std::unordered_map` 能跟上别人的。

churn 列是墓碑以字节形式显现的地方，而且只有分配表能干净地显示它。汇总表墓碑列写着"无"的每个映射，在一轮更替中逐字节保持不变。abseil 从 26.4 到 30.3，从 113.3 到 130.2。它的墓碑计入负载因子。当表满到无法原地重哈希时它就翻倍，所以倍程上的平均值上升。`indivi::flat_wmap` 同样，30.3 到 34.8。emilib 有墓碑却不增长，因为它只把存活元素计入上限。它以探测长度付账。按常驻页，每个映射在一轮更替中都上升，8 字节值时 29% 到 54%，64 字节值时 7% 到 25%。原因是 churn 本身就是一串分配和释放，让堆变大。所以那张表显示不出这个效应。

而 ihtab 翻倍了，分配从 35.3 到 70.6 字节，常驻从 49.4 到 126.5（2.6 倍），然后停在那里。那是只增不减的元素数组，在重建之前每个存活元素背着一个死亡元素。这是一个设计选择，不是 bug。在它的兄弟 ixhtab 中，同样的属性遇上了一个比较整表计数与单个 bin 大小的测试。那里的内存永不停止增长。

---

<a id="第-16-章时间花在哪里计数器与汇编"></a>
# 第 16 章　时间花在哪里：计数器与汇编

上面的表是比率，而比率只说明哪个映射更快。这一章给出背后的 CPU 计数器：指令、周期、分支未命中和缓存未命中。它们来自每个二进制一个映射，这样没有任何东西会取决于同一个程序里还编译了什么。之后是从二进制中直接读出的、实现"是否不存在？"三种答案的指令。

<a id="counters"></a>
## 计数器

这些运行与工作负载表分开，所以它们的纳秒与其它表不可比。`perf stat`，在 50,000 个 `uint64_t` 键的表上做 3,000 万次查找。在那个大小上索引在 L1 和 L2 中，被计数的是查找的工作多于内存系统：

*每次查找，除 IPC（每周期指令数）外越低越好。加粗为每半部分每列最优。*

| 映射 | ns | 指令 | 周期 | 分支未命中 | L1 未命中 | IPC |
| --- | --- | --- | --- | --- | --- | --- |
| **全部命中** |  |  |  |  |  |  |
| indivi flat_wmap | 3.70 | 50.1 | 19.5 | 0.035 | 3.29 | 2.56 |
| absl flat | 4.01 | 56.2 | 21.1 | 0.044 | 3.51 | 2.66 |
| boost flat | 4.76 | 57.0 | 25.1 | 0.096 | 3.84 | 2.27 |
| indivi flat_umap | 4.75 | 55.4 | 25.3 | 0.066 | 3.74 | 2.19 |
| F14Value | 4.95 | 64.0 | 26.4 | 0.022 | 3.80 | 2.43 |
| ihtab | 5.42 | 53.8 | 29.0 | 0.022 | 3.23 | 1.86 |
| unordered_dense 5.0 | 5.61 | 60.5 | 29.8 | 0.065 | 4.22 | 2.03 |
| emilib | 6.05 | 73.1 | 32.2 | 0.099 | 2.86 | 2.27 |
| F14Vector | 6.05 | 68.1 | 32.3 | 0.024 | 3.95 | 2.11 |
| Verstable | 6.59 | 57.4 | 34.7 | 0.434 | 3.26 | 1.66 |
| emhash8 | 6.97 | 48.4 | 36.9 | 0.419 | 3.20 | 1.31 |
| unordered_dense 4.11 | 9.07 | 93.3 | 48.3 | 0.161 | 3.49 | 1.93 |
| std::unordered_map | 9.81 | 45.1 | 52.5 | 0.324 | 4.22 | 0.86 |
| **全部未命中** |  |  |  |  |  |  |
| indivi flat_umap | 3.43 | 54.0 | 18.0 | 0.109 | 1.98 | 3.00 |
| F14Vector | 3.49 | 60.5 | 18.3 | 0.043 | 2.01 | 3.31 |
| boost flat | 3.98 | 54.3 | 20.8 | 0.164 | 1.89 | 2.61 |
| ihtab | 3.94 | 56.2 | 20.8 | 0.044 | 1.98 | 2.70 |
| unordered_dense 5.0 | 4.01 | 57.2 | 21.0 | 0.108 | 3.27 | 2.72 |
| indivi flat_wmap | 4.96 | 51.3 | 26.1 | 0.301 | 2.11 | 1.96 |
| absl flat | 6.01 | 61.1 | 31.7 | 0.360 | 3.44 | 1.93 |
| emilib | 6.12 | 75.6 | 32.2 | 0.419 | 1.92 | 2.35 |
| unordered_dense 4.11 | 6.62 | 90.3 | 34.8 | 0.162 | 2.48 | 2.59 |
| emhash8 | 7.22 | 46.4 | 38.1 | 0.592 | 2.08 | 1.22 |
| Verstable | 7.96 | 46.5 | 42.1 | 0.808 | 1.96 | 1.10 |
| std::unordered_map | 12.83 | 52.8 | 68.3 | 0.647 | 3.43 | 0.77 |

未命中表的底部用四行给出了本文的主要论点。Verstable 需要 46.5 条指令和 42.1 个周期，unordered_dense 5.0 需要 57.2 条指令和 21.0 个周期：多 23% 的工作，却只用一半时间。0.108 对 0.808 的分支未命中解释了其中约一半，按每次未命中约 16 个周期计。emhash8 形态相同，`std::unordered_map` 再一次如此，还多一条要解引用的指针：52.8 条指令，每周期 0.77 条。

两种停在空字节上的扁平 SwissTable 是慢的那批。abseil 需 31.7 个周期、0.360 次分支未命中，emilib 32.2 和 0.419，而 boost 是 20.8 和 0.164。下面的汇编显示这来自哪里。

这里没有哪种设计受限于指令。它们的运行都在每周期 0.8 到 3.3 条指令之间。接近顶端的那些在等分支预测器，而在更大的表上它们都改为等内存。下面是百万条目处同样的全命中查找。那仍不大于本机的末级缓存：32 MB 的 L3 服务于基准运行的核心，百万条目对 unordered_dense 是 26 MB，对 boost 是 32 MB。

*每查找，百万条目，越低越好，加粗为每列最优。这些是吞吐量数字，表基本能装进 L3。*

| 映射 | ns | 周期 | dTLB 未命中 | L1 未命中 |
| --- | --- | --- | --- | --- |
| boost flat | 15.26 | 82.8 | 1.366 | 4.226 |
| indivi flat_wmap | 15.66 | 85.2 | 1.348 | 3.681 |
| absl flat | 16.37 | 88.9 | 1.339 | 4.069 |
| Verstable | 18.32 | 99.4 | 1.600 | 3.619 |
| indivi flat_umap | 19.84 | 107.9 | 1.596 | 4.550 |
| ihtab | 19.86 | 108.0 | 1.860 | 3.590 |
| F14Vector | 20.10 | 109.3 | 1.776 | 4.371 |
| F14Value | 21.47 | 116.7 | 1.150 | 4.127 |
| unordered_dense 5.0 | 21.94 | 119.4 | 1.907 | 4.664 |
| emhash8 | 23.88 | 129.8 | 2.189 | 3.492 |
| boost node | 31.70 | 172.7 | 2.510 | 5.176 |

dTLB 列划分了家族，它是密集布局代价最清晰的单一数字。触及一个区域的扁平映射每次查找需 1.15 到 1.60 次 TLB 未命中，触及两个的密集映射需 1.78 到 2.19，而解引用指针到堆分配的节点映射需 2.51。用 4 KB 页时，预取无法隐藏一次页表遍历。

<a id="huge-pages"></a>
### 大页

密集映射每次查找触及两个区域，扁平映射触及一个，这体现在 TLB 上。在 800,000 条目且全命中时，unordered_dense 每次查找有 1.48 次 dTLB 未命中，boost 是 0.89。取一个用 `mmap` 分配 2 MB 对齐块并用 `madvise(MADV_HUGEPAGE)` 请求大页的分配器。有了它，unordered_dense 从每次命中 17.10 降到 13.32 ns，boost 从 9.75 降到 7.58，两者都快约 22%。那个分配器现在是 unordered_dense 的一个可选头文件。它对构建的帮助甚至大于查找：整数构建在 200,000 条目快 1.53 倍，800,000 条目 1.73 倍，四百万条目 1.56 倍。原因是一个增长中的向量会触及每个新页，而 2 MB 页意味着页错误少 512 倍。对约 200,000 条目以下的整数键它什么也不做，因为没有分配达到 2 MB。字符串构建在 50,000 条目就已有 1.17 倍收益，因为它的值向量会。它不是默认，也不应该是：这是整个进程的决定，它改变分配器类型，收益多少取决于机器。

## 探测循环，用汇编看

"是否不存在？"的三种答案最终变成几条指令，你可以直接从二进制里读出来。三者都是同一个循环的结尾：广播指纹、比较 16 字节、`pmovmskb`、遍历匹配位。区别只在掩码为空时发生什么。用 clang 22 在 `-O3`、默认 `-march` 下编译，每个二进制一个映射，取自全命中查找循环。`...` 表示省略的指令。

**abseil**：对广播的 `kEmpty` 做第二次向量比较。

```cpp
  pcmpeqb xmm3,xmm2              ; the sixteen control bytes against H2
  pmovmskb ebx,xmm3
  test   ebx,ebx
  je     .no_match
  ...                            ; walk the matching lanes
.no_match:
  pcmpeqb xmm2,xmm0              ; the same sixteen bytes against kEmpty
  pmovmskb r9d,xmm2
  test   r9d,r9d
  jne    .absent                 ; an empty slot: the key is not in the table
  add    rdx,rdi                 ; else the next window
```

**boost**：对一次算出的位做一次内存测试。

```cpp
  pcmpeqb xmm1,xmm0
  pmovmskb ecx,xmm1
  movzx  r15d,BYTE PTR [rsp-0x9] ; 1 << (hash % 8), computed once outside the loop
  and    ecx,0x7fff              ; mask off the overflow byte
  je     .no_match
  ...
.no_match:
  test   BYTE PTR [rdx+0x4248a0],r15b   ; the group's overflow byte, this key's bit
  je     .absent
```

**unordered_dense 5.0**：对零做一次字节比较。

```cpp
  prefetcht0 BYTE PTR [r13+r10*1+0x40]  ; the block's second and last cache lines,
  prefetcht0 BYTE PTR [r13+r10*1+0x57]  ; issued before the fingerprints are even loaded
  movdqu xmm1,XMMWORD PTR [r13+r10*1+0x0]
  pcmpeqb xmm1,xmm0
  pmovmskb r10d,xmm1
  test   r10d,r10d
  je     .no_match
  ...
.match:
  tzcnt  r10d,ebp
  mov    r10d,DWORD PTR [r9+r10*4+0x18] ; the value index, from the same block
  shl    r10,0x4
  cmp    r11,QWORD PTR [r12+r10*1]      ; the key, from the values vector
  je     .found
  lea    r10d,[rbp-0x1]                 ; clear the lowest match and try the next lane
  and    r10d,ebp
  mov    ebp,r10d
  jne    .match
.no_match:
  cmp    BYTE PTR [r9+rax*1+0x10],0x0   ; this key's overflow counter
  je     .absent
  cmp    edi,r14d                       ; ... or every group has been seen
  je     .absent
```

有三件事在汇编里显现，而任何表都看不到。

未命中测试在 abseil 中是两条向量指令加一条分支，boost 中是一条内存测试，unordered_dense 中是一条对零的 `cmp`。abseil 的看全部 16 字节，另两个只看一个。这就是未命中列中的 1.42。

unordered_dense 在元数据加载*之前*就发出两次预取，所以它多出的那次依赖加载，代价小于"一次查找触及什么"的图所暗示的。装着值索引的缓存线已经在路上。clang 把两次预取都放在 `movdqu` 之前，gcc 放在之后。去掉其中任何一个，在我测过的每个大小的两种编译器上都在 3% 以内，所以 x86 上这里没有可调的东西。

而遍历匹配位的三步在所有地方都一样：`tzcnt`、使用 lane、然后 `lea`/`and` 清除它。所有设计差异都在它之前和之后的指令里。

## 三种变快的方式

把这些计数器与第 15 章的时间并列，这个领域分成三种策略。没有一种处处获胜。

**指令最少。** 在未命中上，emhash8 和 Verstable（46.4 和 46.5）。一条链只访问归属相同的键，所以原则上什么都不浪费。它们仍然输，因为链的每一步都是一个分支。

**触及区域最少。** 扁平 SwissTable：一次分配，元数据之后一次加载，键就在那里。在整数键上，这赢得两个倍程中新表的命中，表越大赢得越多。这对吞吐量成立。当每次查找必须等待前一次时，密集映射在百万条目处领先（[勘误](#第-24-章勘误)）。

**不可预测分支最少。** 组式设计。每 16 槽问一个问题，无论组里装了什么，而且"是否不存在？"的答案被安排得让未命中通常在归属处停止。这在缓存中以及任何会删除的东西上获胜，也是近几年哈希映射工作的主要方向。

没有一种处处获胜，因为各自针对一种开销，而哪种开销要紧取决于表大小。表能装进 L1 和 L2 时，分支预测器是瓶颈，所以组式设计胜。索引一旦离开 L2，内存是瓶颈，所以触及一个区域的映射胜。密集映射天生处在这件事的错误一侧，但在每一列遍历、增长、或存储大于指针的值上处于正确一侧。

---

<a id="第-17-章逐问对照"></a>
# 第 17 章　逐问对照

测量结果按情形逐一陈述。第二、三项是问题 3 和 5：一次未命中何时可以停止，以及一次删除留下什么。那两项正是设计真正不同的地方。其它多数根本不是关于索引的问题，但它们照样决定你想要哪张映射。

**新表上的命中。** 整数键方面，扁平 SwissTable 大幅领先。字符串键方面则毫无差距：最快的字符串命中是节点映射，boost 的，而现代映射彼此相差在 15% 以内。扁平映射有一个区域、元数据后一次加载。abseil 和 boost 随哈希与大小交换位置，indivi 就在它们旁边。密集映射多付一次加载。最快的扁平映射在 32,000 倍程比 unordered_dense 5.0 快 1.39 倍，在 500,000 倍程快 1.59 倍。F14Vector 需要其扁平兄弟 F14Value 的 1.15 倍时间。那是家族的代价，任何索引技巧都消除不了。

**新表上的未命中。** 更接近，缓存中计数器设计表现好。在归属组停止的未命中从不触碰键，所以元数据比较就是整个查找。boost 的溢出位、indivi 的计数器和 unordered_dense 的计数器几乎总在那里停止。链式设计最慢，因为未命中必须走到链尾，而是否有链是不可预测的问题。索引一旦离开 L2，顺序改变，停止测试不再决定胜负。在 500,000 倍程，flat_wmap 是 0.64，boost 0.69，abseil 0.77，有墓碑的 emilib 0.80。在那里每种设计都在等内存，重要的是触及多少区域。

**只做 churn 的表。** 这是"已删除？"的答案分道扬镳之处。abseil、emilib 和 ihtab 留下墓碑，boost 留下溢出位，它们全都变慢直到重哈希，然后为重哈希付账。计数器设计让计数器保持精确。但被移离归属的键留在那里，所以它们的探测也变长。unordered_dense 5.0 在负载 0.76 时每次未命中从 1.05 组升到 1.27 组，`move_home` 对被写入的键收回一部分。我没有测 F14 和 indivi 的漂移。一个基准是否显示这些，取决于它是否保持大小恒定，而大多数不保持。而且这些都不决定赢家：boost 未命中慢 1.46 倍，在每个大小的 churn 上仍领先 unordered_dense。

**遍历。** 密集映射，快一个数量级，这是本文任何地方最大的比率。密集映射在一个数组中恰好走存活条目。扁平映射走完整个槽位数组，负载 0.5 时为同样的元素读两倍内存。F14Vector 和 emhash8 与 unordered_dense 一样快。ihtab 不然，因为它的数组保留已删除元素，迭代器必须对每个元素检查一位。

**大值。** 同样是密集映射，只是从另一侧出于同样的原因。扁平映射每次增长把每个 `value_type` 搬到一个新的哈希地址，密集映射按顺序把值搬一次，并重建一个小索引。

**内存。** 大映射值时，大致与汇总表的"每槽位元数据"列相反；8 字节值时大致相同。扁平映射每存活条目花 `sizeof(value_type) / 负载因子` 加一两字节元数据，所以它全部开销都是完整值宽度的空槽。密集映射花 `sizeof(value_type)` 乘向量额外容量（1 到 2 倍），加它的索引。两者随值增长而交叉，[内存一节](#memory)显示交叉点。

**指针稳定性。** 只有节点映射。如果一个引用必须活过插入，扁平或密集家族都不能胜任，无论测量结果如何。`unordered_dense::segmented_map` 是部分答案：它把值存放在永不移动的段中，从而让引用在插入时保持有效。它的索引仍会翻倍，迭代器也不稳定。

**敌意哈希。** 这里每种设计都退化为长探测，这没关系。问题是它会不会结束。`indivi::flat_umap` 直到 2026 年 9 月都不会，unordered_dense 5.0 直到发布前的一次评审也不会。八个选定的键足以挂死其中任一个。abseil 还把一个每表种子混进每个哈希。它声明的目的是随机遍历顺序，但这也意味着针对已知哈希挑选的键，不会在每个表中以相同方式对齐。这里没有其它映射有种子，包括 unordered_dense。内置到 unordered_dense 中，它在查找上不花成本，在构建上花 3.5%。所以反对它的理由是构建成本和失去可复现的遍历顺序，而每个用户都要为此付账。

**用迭代器删除。** 不需要被删键归属位置的映射可以无哈希删除：墓碑映射、boost，以及靠距离半字节的 `indivi::flat_umap`。unordered_dense、F14 和链式设计会从键重新计算归属。

**小的、短命的映射。** 那些在第一次插入前不分配的映射，加上 abseil 的单元素模式，当元素能塞进 16 字节时，让空表或单元素表完全不分配。如果你的工作负载是这种，就测它，因为那里的排名与其它任何地方都不同。

## 那么选哪个

值小且表以读为主？选扁平 SwissTable：在我的测量中 `boost::unordered_flat_map` 在每种整数查找和 churn 上都快，`absl::flat_hash_map` 开箱即用有最好的哈希。你遍历很多，或者值很大？选密集映射，而 `ankerl::unordered_dense` 是我的，所以请带着这个偏见看待这条建议。你需要引用保持有效？选节点映射，并优先 `boost::unordered_node_map` 或 `absl::node_hash_map` 而非 `std::unordered_map`，后者因标准所要求的原因而慢。

我还就此写了一个小测验。它提问的顺序能比一张表更快地得到答案。


---

<a id="第-18-章unordered_dense-50-从别人那里拿了什么又放弃了什么"></a>
# 第 18 章　unordered_dense 5.0 从别人那里拿了什么，又放弃了什么

我带着一个问题读完了上面每一个设计：里面有没有什么东西属于组索引？这产生了十三个想法。我把其中十二个做进 unordered_dense 5.0，并把十一个与没有该改动的同一头文件对比测量。第十二个只在 MSVC 上要紧，而我无法为它跑基准。第十三个我按探测长度估算。四个进入了发布的索引，九个没有。那九个是更有意思的部分，因为一个带有机制解释的负面结果，比一个正面结果更能说明一个设计。

把一个"否"读作"unordered_dense 已经有了做这件事的办法"，而不是"这是个坏主意"。一个在这里慢 4% 的想法，往往正是让它来源的那张映射快的原因。

反过来也成立。组索引中每一个值得拥有的部分，都来自这些映射之一。计数器及删除时递减来自 indivi。预广播指纹字的表是 boost 的想法。用一条指令比较的 16 个指纹组来自 abseil，这里其它一切都建立在它之上。属于我的是这个组合，以及测量。

| 想法 | 来自 | 测量结果 | 是否保留 |
| --- | --- | --- | --- |
| 每个哈希类一个溢出计数器，删除时递减 | indivi（F14 是每个 chunk 一个） | 它就是这套设计本身 | 是 |
| 预广播指纹字的表 | boost，经 indivi 的版本 | 整数未命中快 5 到 6% | 是 |
| 访问完所有组后结束的探测 | boost 有；我在一次评审中发现自己漏了 | 按指令数计免费 | 是 |
| MSVC 上真正的预取 | boost | 这里无法测量，没有 MSVC 基准 | 是 |
| 每表种子 | abseil | 查找无成本，构建慢 3.5% | 否 |
| 每组一个计数器而非八个 | folly F14 | 套件上慢 4% | 否 |
| 双重哈希代替三角探测 | folly F14 | churn 未命中快 1.07 到 1.18 倍，clang 下新整数命中最多慢 5% | 否 |
| 在索引未用位中放第二个指纹 | emhash8 | 套件上慢 2.5% | 否 |
| 距离半字节，加从值到槽位的反向指针 | indivi | 套件上慢 4% | 否 |
| 缓存线对齐的值索引 | boost 的对齐组 | 套件上慢 0.7% | 否 |
| 16 位值索引 | CPython 的紧凑 dict | 套件上慢 1.4% | 否 |
| 从归属槽位起的 16 槽窗口 | abseil、flat_wmap | 命中快 1 到 5%，百万条目处 churn 慢 24% | 否 |
| 精确的 in-home 测试 | Verstable | 估算占 churn 未命中的 6 到 7%，未构建 | 否，开放 |

"在套件上"指 unordered_dense 自身基准的 15 种工作负载的几何平均，每一种都与没有该改动的同一头文件配对测量。"慢 x%"意味着比率 0.96。数字需要不止一行说明的，放在下面。

这些行中大多数不只依赖配对测量：指令数、每个二进制一个映射，或探测长度为它们提供支撑。只有三个仅依赖配对测量：第二个指纹、对齐的值索引和 16 位索引。把它们读作"测过了，没有回本，没有用更好的方法再测一次"。这很重要，因为配对框架的两个结果没有在更好的测量下存活。每表种子在配对下测得查找慢 4%，但每个二进制一个映射测量时不花成本。双重哈希在配对下测得整数未命中慢 9%，但每个二进制一个头文件测量时打平。

<a id="from-boost"></a>
## 来自 boost：指纹表、探测边界、MSVC 预取

boost 有一张 256 项预广播指纹字的表。有段时间 unordered_dense 5.0 改用算术计算那个字：一次 and、一次比较、一次移位、一次 or 和一次乘法。所有这些都在每次查找、插入和删除的关键路径上。一次 L1 加载更便宜。配对测量下，这张表让两种编译器上的随机整数未命中快 5 到 6%，让 gcc 下 64 字节值的查找快 14%。unordered_dense 用的是 indivi 版本的表，它只重映射 0，因为 unordered_dense 不需要哨兵值。

探测边界是一个正确性修复，不是优化：[未命中边界](#第-13-章组索引unordered_dense-50)，以及暴露它缺失的键。Boost 一直有它。

第三个很小：unordered_dense 在 MSVC 上根本没有预取，因为它的预取宏只为 gcc 和 clang 定义。Boost 为 x86-64 和 ARM64 上的 MSVC 明确写出了它，unordered_dense 现在也这样做。我没有 MSVC 基准，所以这个没有测量。

<a id="counter-width"></a>
## 来自 folly F14 与 Verstable：计数器该多宽

组索引每组保留八个一字节计数器，每个哈希类一个。Folly 的设计引出一个显然的问题：一个计数器够吗？这是可测的，其它方向也一样。我把划分一组八个计数器字节的每种方式都做出来测了，在一个负载 0.76 的表上，分新表和用随机键 churn 200 次更替之后：

*每次未命中读取的组数、churn 后未命中越过归属组继续走的比例，以及套件上相对发布设计的时间。全部越低越好。加粗为每列最优。*

| 每组计数器 | 新表未命中 | churn 未命中 | churn 后继续走的未命中 | 套件时间 |
| --- | --- | --- | --- | --- |
| 1，如 F14 | 1.21 | 2.79 | 60% | 1.043 |
| 8 个一字节，如发布版 | 1.06 | 1.26 | 17.5% | 1.000 |
| 16 个 4 位 | 1.03 | 1.13 | 9.7% | 1.014 |
| 32 个 2 位 | 1.02 | 1.15 且上升 | 上升 | 1.012 |

共享计数器不识别哈希类，所以任何越过一个组的溢出都会让该组中之后每次未命中继续走。在 churn 过的表中大多数组都经历过溢出，所以 60% 的未命中继续走。这在套件上慢 4%，在 churn 上慢 20%。

更细的计数器，十六个 4 位的，过滤得更好却不花内存：9.7% 的 churn 未命中继续走，而发布版是 17.5%。它们仍然输，输了 1.4%。一个小于一字节的计数器的读取需要一次加载、一次掩码和一次比较，递增需要一次读-改-写。这是在每次查找上付账，只为省下一次本已罕见的组访问。2 位计数器在新表上过滤得最好（只有 1.3% 继续走），但在 churn 下最糟。它们的最大值 3 会不断达到，而饱和的计数器永不回落。每类一字节正是计数器仍是一次对齐加载、同时仍识别类的那个点。

同一轴上还有两种变体。在探测的每一步读取*另一个*类的计数器，`(fingerprint + step) & 7`，结果什么也没改变。算术上必然如此：被移位的兄弟键与未命中增加相同的步长，所以如果它们在第 0 步一致，就处处一致。每步三个新的哈希位确实打破这一点，把 churn 未命中从 1.262 组降到 1.238 组。那仍测得像噪声，因为只有 17.5% 的 churn 未命中走到那条路径，而那只占其中 2% 的探测工作。

这个轴上第五个点来自 Verstable：一个精确测试。那将是每组第二套八个计数器，统计"类 *c* 中归属本组且没能放下的键"。这是 Verstable 的 in-home 位的推广。我没有构建它，而是在一张插桩的表中对每个键做哈希，离线算出精确答案。在负载 0.763、200 次更替后，它把一次 churn 未命中从 1.159 组降到 1.134 组；负载 0.793 时从 1.242 降到 1.201。近似计数器没能拦住的未命中中约 80% 由**兄弟键**造成：它们的归属确实就是这一组，也确实没放下。两种测试对它们都说"继续"，而且都对。精确只是去掉其余部分。

按 `move_home` 每省一组所值的比例推算，精确计数器会让 churn 未命中快 6 到 7%，对新表则毫无作用。代价是每组再多八字节（88 到 96）、许多插入和删除时要写归属组，以及第二个必须与第一个保持一致的计数器。我没有采用它，但差距比我起初以为的大，所以它留在[开放问题](#第-20-章仍然开放的问题)清单里。

## 来自 folly F14：双重哈希代替三角探测

可以从 F14 拿的另一个想法是它的探测序列，它针对组索引一个真实的弱点。用三角序列时，每个归属组为 *g* 的键都走同一批组，所以一个兄弟键恰好坐在后来对 *g* 的未命中会去看的位置。双重哈希打破这一点，因为同组的两个键得到不同的步长。

它兑现了承诺。我先试了取哈希第 8 到 15 位作步长，后来又试了 folly 自己的 `2 * fingerprint + 1`。奇数步长保持了"每个组恰好访问一次"的性质，而未命中边界需要这一点：

*每次查找读取的组数，4,096 个组，三角探测到双重哈希，churn 过的表在随机键 200 次更替之后。*

| 负载 | 新表未命中 | churn 命中 | churn 未命中 |
| --- | --- | --- | --- |
| 0.76 | 1.052 → 1.036 | 1.136 → 1.113 | 1.265 → 1.174 |
| 0.799 | 1.086 → 1.054 | 1.204 → 1.162 | 1.432 → 1.268 |

时间上，每个二进制一个头文件：churn 表上的未命中快 1.07 到 1.18 倍，取决于大小和编译器，套件则在 0.1% 以内。代价是新表上的整数命中，clang 下最多慢 5%，套件整数 find 的指令多 3.6%（clang）到 7%（gcc）。

那些指令来自哪里才是要点。三角走法只需要组和步长计数器。一个由键算出的步长是第三个值，必须在整段走法中留在寄存器里。对整数键，编译器在归属组还没比较之前就算好了它，所以命中路径要为它付账。我试了七种探测序列和五种计算步长的方法。每一个要么让那第三个值一直活着，要么让编译器生成更糟的东西。所有收益都在归属之后的第一步：一个满组把它全部溢出送到唯一相邻的下一组，正是它让 churn 走法变长。

所以三角序列保留下来，是一个被拒绝的权衡，而不是一个死掉的想法。它让每个整数命中付一点代价，换来 churn 未命中更快。一个步长不需要额外值的探测序列会改变这一点。

本文初版说双重哈希在整数未命中上慢 9%，还说探测"已经没什么可赢的了"。两者都来自配对框架和一个使用连续键的 churn 框架，都没有在上面的测量中存活。

<a id="from-emhash8"></a>
## 来自 emhash8：索引未用位中的第二个指纹

emhash8 的免费指纹是本文最诱人的想法，因为 unordered_dense 的值索引同样是一个高位未用的 `uint32_t`，而且它在每次命中时也被加载。在那里放 8 位，直到表超过 2^24 个槽位之前都不花成本。

结果它在套件上慢 2.5%，损失恰好在查找上：find 慢 9%，64 字节值的 find 慢 8%，随机命中慢 7%，churn 慢 8.5%。一个过滤器只有在没有更便宜的东西先过滤过的地方才有回报。对 emhash8，指纹是免费的，因为它没有组级指纹，而且那个字本来就要读。在组索引中，16 路指纹比较已经拒绝了它能拒绝的一切。第二次检查只是在每次查找的依赖链上加一次 xor、一次移位和一次比较。它省下的，只是少数指纹冲突查找上的一次值访问。

<a id="from-indivi"></a>
## 来自 indivi：计数器，以及没能跟上的半字节

计数器来自 indivi，在拷贝中几乎没变：同样是那个把 0 重映射到 8 的指纹字表，同样是每类计数器及删除时递减。有两点不同。unordered_dense 把计数器和值索引保存在同一个块里。而且它有探测边界，indivi 直到我[报告](#第-13-章组索引unordered_dense-50)之前都没有：`find_impl` 在 `gIndex <= mGMask` 上循环，而掩码使这个条件恒真。indivi 从 2026 年 9 月起有了边界。

距离半字节没有跟过来，我在放弃之前测过它们。在 unordered_dense 中它们需要一个每值的反向指针，即指向它的那个槽位（每条目再多 4 字节），再加上 indivi 的距离半字节。两者齐备时 `erase(iterator)` 完全不需要哈希。在它们所服务的那个工作负载上——在一个已 reserve 的表上，find，然后 `erase(it)`，然后 insert：

- 用 `std::string` 键时快 1.10 倍：每轮从 1,006 降到 888 条指令，少一次哈希和两次探测。
- 用 `uint64_t` 键时慢 1.10 倍：每轮从 352 升到 363 条指令。省下的哈希只有八条指令，而每次插入维护反向指针的代价超过它。
- 在套件上，那里每次删除都按键进行，反向指针只会带来成本：整体慢 4%，整数构建慢 1.20 倍，64 字节值构建慢 1.12 倍，整数 churn 慢 1.11 倍。
- 内存：8 字节值时每百万条目 38 MB 而非 31 MB。

所以对一个真实的模式它是一个真实的胜利。但那个模式需要昂贵的键和按迭代器删除，而同时具备两者的程序可以调用 `erase(key)`，只付一次哈希。

我在本该最有帮助的地方又单独测了反向指针，它仍不值。一次删除要对被搬动元素的键做哈希，对字符串约 50 ns，这是我知道的库中最大的可避免成本。上面的套件只含有能装进缓存的字符串表，那里第二次哈希最便宜。于是我在更大尺寸上测。有反向指针时删除字符串键在每个大小上都快 9 到 11%，省下的时间随表增长：50,000 条目时 5.4 ns，四百万时 40.8 ns。不幸的是每个被删除的元素都必须先被插入。反向指针让每次插入多一次存储，并让值向量多一个要增长的数组。整数构建慢 6.9 到 23.3%。churn 则打平：它删一个插一个，这正是真实缓存所做的。删除的收益和插入的代价一样大。

<a id="from-abseil-seed"></a>
## 来自 abseil：每表种子

abseil 把自有种子混进每个哈希。它声明的目的是每张表的随机遍历顺序。一个副作用是针对已知哈希挑选的键，不会在每张表里以相同方式对齐。unordered_dense 5.0 没有这个。我做了一个原型，这一节是测量所说的。

在原型中 `mixed_hash` 返回 `hash ^ m_seed`，种子由表自身的地址打乱，所以两张表不同，ASLR 让两个进程不同。在 50,000 条目、每个二进制一个映射时，这每次查找花一条指令、零周期：未命中 21.4 对 21.4 周期，命中 29.6 对 29.6。构建上它花 3.5%，每元素从 7.13 到 7.38 ns，因为流水线式重哈希在等延迟，而 xor 正好夹在哈希和组地址之间。

要让它成为一个特性而不是一块补丁，种子必须和它构建的索引一起走遍：两个 allocator-aware 构造函数、移动赋值的两个分支、拷贝赋值和 `swap`。那是六处，在六处都正确之前测试套件有 85 处失败，这对测试套件是个好评。之后仍有 11 个测试失败。十个检查 `mixed_hash` 原样返回已经充分混合的哈希，而种子恰恰故意与之矛盾；还有一个把键引向特定组。而且遍历顺序不再能跨运行复现。

所以它不在 unordered_dense 5.0 中。每个人都要为它付账，而并非每个人都有对手。abseil 作出了相反的决定，对一个被使用到"总有人在喂它坏键"规模的库来说这说得通。如果你需要它，可以自己传一个带种子的哈希。这张映射把哈希作为模板参数。如果哈希声明了 `is_avalanching`，它按原样使用结果，否则会做自己的混合。

## 来自 boost：缓存线对齐的值索引

boost 的组是 16 字节且对齐的，所以它们从不跨越缓存线。在值索引还是独立数组时，我对它做了同样的测量。一组的 16 个索引恰好 64 字节。glibc 在大于 64 的倍数 16 字节处的地址返回大分配，所以每组的索引都跨两条缓存线。对索引数组使用一个 64 字节对齐的类型，让查找快 2%，构建和 churn 慢 4 到 5%，套件净亏 0.7%。可能的原因是缓存冲突：当两个数组都位于 2 的幂次偏移时，一组的元数据和它的索引更常落在相同的缓存组里。此后索引住进了 88 字节块中，所以这个问题不再以这种形式存在。

## 来自 CPython：窄于 32 位的值索引

CPython 的紧凑 dict 根据表大小选择索引宽度：一、二、四或八字节。这里的对应物是一个用 `uint16_t` 索引的组类型，这使块从每槽位 5.5 字节降到 3.5 字节，并把两组的索引放进一条缓存线。在套件中低于 2^16 条目的 13 个工作负载上，它慢 1.4%。只有随机整数命中（快 3%）和字符串 find（快 2%）有收益，而 churn 和 64 字节值的 find 慢 3 到 4%。这个原因也排除了自适应版本。一个足够小、能用 16 位索引的表，其索引最多约 450 KB，这已经在 L2 里。让它更小买不到什么。每次窄加载还要付出一次零扩展，而索引大小真正要命的表，恰恰是那些需要超过 16 位的表。

<a id="wmap-steal"></a>
## 来自 abseil 和 flat_wmap：用窗口代替组

比较两个人的映射无法把窗口与它们之间的其它差异分开。所以我在同一个实现之上构建了两种布局：相同的值向量、哈希、指纹编码、负载因子、墓碑、增长、删除和 SSE2 代码。只有归属位置（一个组或一个槽位）和探测步长不同。每个变体一个二进制，两者在计时前都对照 `std::unordered_map` 校验过。

窗口在分支预测器上赢一次查找，而不是在缓存里。在 200,000 条目时，它每次查找少一到三条指令、少三到四个周期，命中和未命中的分支未命中都少 16%。但它有更多 L1 未命中，因为非对齐的 16 字节加载可能跨两条缓存线，对齐的则不会。在时间上，命中快 1 到 5%。未命中看起来也更好，但只是相对于这个基线：两个变体都没有溢出计数器（窗口没有组可放计数器），所以都在空槽处停止未命中，而发布的索引在归属处靠计数器停止。与它相比，未命中上几乎什么都不剩。

而它输在 churn 上，原因我没想到。在百万条目时，窗口在一次 churn 结束时表多翻倍一次，churn 慢 24%。原因是它的插入只有 15.8% 复用了墓碑，而分组变体是 33.8%。为了验证这就是原因，我给分组变体一个依赖键的起始 lane，而不总是用最低的空 lane，其它什么都不改。它的复用率降到 16.3%，最终表大小和窗口一样。

这与我的预期相反。分散首选 lane 破坏的是墓碑的复用，而不是减少争用，所以争用同一个 lane 反而是特性。墓碑出现在键原来所在的地方。如果一个组里的每个键都偏好 lane 0，lane 0 就是墓碑所在之处，下一次插入会落在其中一个上面，而不是用一个新槽。窗口做不到这一点，因为它的第一个 lane 就是归属槽位，而每个键的归属槽位不同。组索引两种都不在乎：它没有墓碑，而且一次比较全部 16 个 lane，所以一个键落在哪个 lane 从不改变查找。

所以：不保留。没有组就没有地方放每组的计数器。没有计数器，未命中就必须在空槽处停止，那意味着墓碑，而那正是 churn 惩罚的东西。窗口还会拆散 88 字节块，因为从任意槽位开始的 16 个指纹不再与它们的索引存一起。那个块在四百万条目处值一次查找 7% 的指令和 28% 的 dTLB 未命中。命中上那百分之几不足以支付这一切。

---

<a id="第-19-章构建组索引增长编译器哈希"></a>
# 第 19 章　构建组索引：增长、编译器、哈希

这一章讲 unordered_dense 5.0 多于讲它的索引：它如何增长、两个编译器对它做了什么、它用哪个哈希。你不需要它来理解组索引，但它解释了第 15 章的构建和查找时间来自哪里。

## 增长：流水线式重哈希

只有增长会重建索引，因为没有任何退化到需要修复性重哈希的东西。达到最大负载时，块数组翻倍，每个条目被重新放置。这是映射中便宜的那一半，因为值不移动。`m_values` 不被触碰，循环每个条目只写一个指纹字节和一个 4 字节索引。扁平映射把每个 `value_type` 搬到一个新的哈希槽位。在百万 `uint64_t` 条目上用 `perf stat` 测每个重哈希元素的开销：boost 需 97.5 条指令和 110.9 个周期，unordered_dense 是 51.9 和 46.7，两者的 L1 未命中同为 3.7 到 3.8。那差异大部分来自密集布局，而不是一个聪明的循环。

循环本身很轻松，原因有两个，都来自组索引而非密集向量。放置一个条目从不移动另一个，所以条目可以按任意顺序放置。而且每个键已知是唯一的，所以从不比较键，值向量只被读取以对键做哈希。每个元素剩下的就是一次哈希和走到第一个空 lane：

```cpp
auto const word = fingerprint_word(mh);
auto const counter = word & 7U;
auto group_idx = static_cast<value_idx_type>(mh >> shifts);
value_idx_type delta = 0;
while (true) {
    auto& group = groups[group_idx];
    auto const empties = match_empty(group);
    if (empties != 0) {
        auto const lane = first_lane(empties);
        group.m_fingerprints[lane] = static_cast<std::uint8_t>(word);
        group.m_index[lane] = static_cast<value_idx_type>(value_idx);
        break;
    }
    if (group.m_overflows[counter] != 255) {
        ++group.m_overflows[counter];
    }
    group_idx = static_cast<value_idx_type>((group_idx + (++delta)) & mask);    
}
```

计数器来自同一次走法。一个经过满组的条目，像插入一样递增该组对应它那个类的计数器。所以计数器由放置条目的那一遍重建，没有第二遍。

每个元素的两半想要相反的东西。哈希是一串依赖指令的链，希望跑得很靠前。放置是一次对数组的随机写，而数组可能不在缓存里。一次处理一个元素时，两者互相等待。所以循环保留一个 16 个哈希的环，让自己领先这么多。在放置元素 *i* 之前，它对元素 *i + 16* 做哈希，并预取该元素将要落入的块的前两条缓存线。

```cpp
auto const fetch = [&](std::size_t i) -> void {
    auto const mh = mixed_hash(get_key(*it));
    ++it;
    ring[i] = mh;
    prefetch_block(groups, static_cast<std::size_t>(mh >> shifts));
};
```

在缓存中，把两半解耦本身值 1.26 倍（200,000 条目时从每元素 2.05 降到 1.63 ns）。在缓存外，有价值的是预取，而且只在哈希耗时足以把缓存未命中藏在后面时。四百万条目处的字符串重哈希从每元素 30.6 降到 12.4 ns。176 MB 的整数重哈希从 12.6 到 12.5，即没有收益。那个循环等的不是内存延迟而是 TLB，在 4 KB 页上每次放置 1.15 次 dTLB 未命中。没有任何预取能隐藏一次页表遍历。低于 200,000 条目时，环在某个大小区间略有代价：索引在约 40 到 500 KB 之间时，gcc 的整数构建最多慢 4.2%。它还是保留了。

TLB 是这个循环里剩下唯一的东西，而在循环内部无法修复。先按目标组的高位给元素排序，像数据库那样，能把 dTLB 未命中降到每次放置 0.24。四百万条目处循环几乎减半（每元素 10.29 到 5.34 ns）。不幸的是，在一次构建内部，32 MB 以上只值 0 到 7%，以下则毫无价值。原因是重哈希只是大型构建的一小部分。而且它需要的临时内存是全新的内存，必须在每次表翻倍时缺页调入，每页约一微秒。我没有保留它。这个循环想要的是 2 MB 页，那是[可选分配器](#huge-pages)，而库不能替调用者去要。

循环写法的两个细节来自同一个别名事实。它用迭代器而非索引遍历 `m_values`，并把组指针、掩码和位移保存在局部变量里，而不是调用 `place_group`。放置一个条目会存一个 `std::uint8_t` 指纹。一次字节写可能与任何对象别名，包括值向量自己的数据指针以及通过 `this` 到达的一切。所以每次放置之后，一次索引读必须重新加载那个指针，才能算出下一个键的地址。这让整个重哈希每个元素多等一次内存延迟，因为随机的组访问在那次加载之前无法启动。用迭代器后，clang 下增长阶段从每次插入 10.43 降到 2.74 ns，20 万元素的构建从 16.72 ms 降到 8.96 ms。gcc 完全没动，因为它早就自己算出了指针不别名。

这样的前瞻听起来像是每张映射都该有，但据我所见其它都没有。Folly 预取它将要哈希的 chunk 的源值，然后逐个放置。abseil 的增长把留在翻倍后数组归属窗口中的元素直接搬过去。它把其余的收集到一个缓冲区做第二遍，所以没有任何键被哈希两次。Boost、indivi、emhash8、emilib、Verstable 和 ihtab 都是逐个哈希并放置，完全没有预取。我把那个环移植到 boost 的重哈希副本里。在那里它速度相同甚至更慢，除了 gcc 在 20 万整数键时有 1.5 倍收益，那来自不同的代码生成而非环本身。上面的指令数说明了原因：boost 的循环没有在等一次加载，它只是做两倍工作。所以这里大部分收益来自映射是密集的，其余来自一个无事可等的循环。

## 编译器决定的事

unordered_dense 5.0 中两个最大的单笔数字根本不是设计改动。

`probe` 被标记为 force-inline，因为 gcc 在一个大的翻译单元里不内联它。gcc 在一个单元里的代码增长预算会耗尽，而 probe 正是它停止内联的那个。整个设计假定 probe 是内联的：预取和提前退出只有在调用者内部才有回报。加上这个属性后，gcc 相对 4.11.0 在套件上的领先从有 SSE2 时的 1.15 倍升到 1.24 倍，无 SSE2 时从 1.10 升到 1.17。clang 两种测法一样，因为它本来就内联了。

clang 还会把插入路径留在函数外，而 gcc 内联它。在 50,000 条目、已 reserve 的表上每次插入，每个二进制一个映射，unordered_dense 5.0：

| 编译器 | unordered_dense 插入 | boost 插入 | unordered_dense 对已存在键的 operator[] |
| --- | --- | --- | --- |
| clang 22 | 96.4 条指令，33.8 周期 | 82.9 条指令，21.3 周期 | 84.7 条指令 |
| gcc 16 | 67.5 条指令，25.0 周期 | 57.0 条指令，16.9 周期 | 90.9 条指令 |

显然的解释是 clang 在函数入口保存 probe 的寄存器，而 gcc 只在罕见路径上保存。那是错的，数指令显示了这一点。`valgrind --tool=callgrind --dump-instr=yes` 统计每条指令，而那份统计的第一行就是答案。clang 每次插入为函数序言和尾声付 15 条指令（六个 push、六个 pop、两侧各一次栈调整和一个 `ret`，再加那次 call），而 gcc 付 1 条。clang 在 boost 上也付同样的 15 条。所以这不是这张映射的 probe 的问题，而是函数调用本身的代价。

一份 profile 能全部消除它。用 profile-guided optimization 构建后，clang 从每次插入 96.4 降到 69.3 条指令（那次运行中周期从 34.0 降到 17.5），boost 从 82.9 降到 57.8。已经内联的 gcc 毫无收益。PGO 之后，clang 和 gcc 在这张映射上执行相同的工作。所以 clang 与 gcc 的指令差距只是一份缺失的 profile，别无其它，这就是为什么我为它试的六处源码改动都没有移动它。头文件库无法发布一个 PGO 构建，但至少这说明下一步别往哪里找。

剩下的是约 11 条指令，unordered_dense 对 boost：clang 加 PGO 下 69.3 对 57.8，gcc 下 67.5 对 57.0。那是第二次走法。unordered_dense 先探测以发现键不在那里，然后再走一遍找空槽。Boost 的探测则直接返回要插入的位置。

而这只是缓存内的结果。四百万条目时两者在两种编译器上相差 3% 以内，unordered_dense 每次插入 0.80 次 dTLB 未命中，boost 是 1.37。字符串插入则反过来：clang 下 491 条指令对 boost 的 454，27.3 ns 对 34.9，快 21% 而指令多 8%。

我曾经根据一次测量去掉了放置函数的 always_inline，又在同日根据一次更好的测量把它放回去。套件把约 90 个测试文件编译成一个基准二进制，这是任何人把这个头文件编译进去的最大翻译单元，它的内联预算已经用尽。所以在那里加 always_inline 会把别的东西挤出去：套件测得没有该属性时快 1.7%（clang）和 3.9%（gcc）。而真实程序的翻译单元只有一张映射。那样测，从空表构建，clang：

*每个二进制一个映射，从空表构建，unordered_dense 5.0，clang 22。越低越好。*

| 条目 | 带属性 | 不带 | 带属性时的指令 | 不带时的指令 |
| --- | --- | --- | --- | --- |
| 32,000 | 251,633 ns | 287,833 ns | 5.08M | 5.98M |
| 200,000 | 1,749,840 ns | 2,087,600 ns | 28.09M | 33.71M |
| 1,000,000 | 13,064,800 ns | 15,670,600 ns | 162.3M | 190.4M |

每个大小下没有它都慢 14 到 20%，指令多 17 到 20%。指令数一锤定音，因为代码布局和噪声都无法移动它。

把属性往外挪一个函数到 `do_try_emplace` 没有任何变化：二进制不同，测量相同。最外层没有属性的那个函数付那次调用，而总会有一个。你无法从头文件内部把自己内联进调用者的循环。5.1 和 5.2 改变了插入路径的形状：命中和常见放置现在内联到调用者，只有越过归属组的走法是一次调用。在那个形状上重测，该属性让 clang 的整数构建快 1.19 到 1.22 倍，gcc 则毫无变化。

所以留下的规则比"每个二进制一个映射"更窄：翻译单元的大小决定 always_inline 值多少。基准二进制往往是任何人把头文件编译进去的最大单元。而指令数是这场争论中唯一一个什么都无法移动的数字。

## 它被给的哈希

映射的哈希应该按**延迟**而非吞吐量来选。它的结果是待探测组的地址，在它出现之前后面什么都无法开始。这听起来显而易见，但它让哈希的排名变化超过 2 倍。一个基于 AES-NI 的哈希在哈希循环中快四分之一，但在 unordered_dense 内部每种工作负载上都需要 1.10 到 1.59 倍的时间。最糟的情况是随机命中，它无法与任何东西重叠。最温和的是构建，其重哈希提前哈希 16 个元素。每个二进制一个哈希、3,000 万次全命中查找时，AES 执行的指令更少（5.15G 对 5.35G），却多花 59% 的周期。那是一条依赖链，不是额外的工作。

所以 unordered_dense 用它自己的哈希，从 wyhash 派生并为延迟重写。它不再产生 wyhash 的值，5.0 据此重命名了它（`detail::hash_bytes`）。与上游 wyhash 相比有四处改动，全部是缩短依赖链而非减少工作：

- **8 到 16 字节：**两次重叠的 8 字节读取，而不是由四次 4 字节读取和移位拼出两个字。这一条来自 rapidhash。
- **17 到 144 字节：**每个 16 字节块各自混合，各有自己的一对秘密值，全部用 xor 合并后再做一次最终混合。wyhash 用 `seed` 把各块串起来，所以一个 48 字节的键过去要在最终混合之前连续做三次乘法。现在在该范围内任何长度都只是一次乘法加最终混合。
- **192 字节以上：**六条独立的通道而不是三条，所以长键上的乘法链长度减半。
- **48 字节以上的独立尾部：**最后 16 字节只由秘密值混合，让那部分工作与通道并行而非在其之后。

其中三条已在 4.x 中。5.0 新增的是 17 到 144 字节的独立块。这些都没有去掉乘法。块区间是两次依赖乘法，第二次的存在只是为了修复单次乘积留下薄弱的位。去掉它会在每种长度上通不过雪崩测试，所以它保留着，尽管它在关键路径上。

下面是它与其它每个库自带哈希相比的价值。相同的键、相同的进程，每个哈希逐轮交错。延迟的测量方式是把每个结果的一个字节写进下一个待哈希的键，这样没有任何两个哈希能重叠，每一个都在等上一个。

*每哈希的延迟（ns），越低越好，加粗为每个长度最快者。`mix` 使用字符串工作负载的键，8 到 135 字节且多为短键，所以长度分派和真实表中一样不可预测。每个数字都包含链本身的成本，一个不做工作的哈希（`size ^ first byte`）测得 1.51 到 1.55 ns。三个新进程中各跑一次取中位数，每个单元格的差值都在 0.9% 以内。*

| 哈希 | 8 B | 16 B | 32 B | 64 B | 128 B | 256 B | mix |
| --- | --- | --- | --- | --- | --- | --- | --- |
| unordered_dense 5.0 | 5.60 | 5.59 | 5.99 | 6.41 | 7.33 | 9.50 | 6.29 |
| unordered_dense 4.11.0 | 5.58 | 5.59 | 6.74 | 6.29 | 8.68 | 9.50 | 6.94 |
| absl::Hash | 5.23 | 4.84 | 5.03 | 6.98 | 8.66 | 11.14 | 6.35 |
| boost::hash | 6.16 | 9.55 | 10.02 | 10.68 | 12.27 | 18.91 | 9.48 |
| folly::hasher | 8.02 | 13.06 | 13.08 | 17.83 | 27.51 | 32.52 | 15.51 |

![五种字符串哈希的延迟随键长（4 到 1024 字节）的变化](img/hash-latency.svg)

形状是阶梯状，因为这些哈希中每一个都按长度选择不同代码路径。台阶就是它们切换之处：boost 和 folly 在 16 字节，unordered_dense 在 16 字节然后每 16 字节直到 144，abseil 在 32。标记的区域是字符串工作负载的键所在之处，也是大多数真实键所在之处。它右边的一切对哈希基准比对照更重要。两条慢线在图表末尾才离开顶端：在 1 KB 处 boost 是 66.9 ns，folly 是 59.7。

减去链的成本，在 `mix` 上：unordered_dense 的哈希和 abseil 的都是 4.8 ns，4.11.0 的是 5.4，boost 的 8.0，folly 的 14.0。以下每个百分比都已扣除那份链成本。

`absl::Hash` 是要打败的那个，在 32 字节以内它赢。在 8、16、32 字节处它的延迟比 unordered_dense 低 9 到 22%，在 64、128、256 字节处高 12 到 23%。在多为短键的 `mix` 上，两者在噪声范围内相同。这就是为什么工作负载表中 abseil 自有哈希的对照行几乎不动。

`boost::hash<std::string>` 耗时是它的 1.7 倍，这就是 boost 自有哈希列的全部内容。它把一张在字符串命中上比 unordered_dense 快 13% 的映射变成慢 15% 的映射。Boost 的索引很出色，而调用者真正得到的是它默认的字符串哈希。

`folly::hasher<std::string>` 耗时 2.9 倍，这让我意外。它是 SpookyHashV2，一个 2012 年为长输入的吞吐量设计的东西，F14 对所有字符串键都用它，除非你传一个不同的哈希。这五个中它在我测的每个长度上延迟都最高，128 字节时是 boost 的两倍。

5.0 的延迟重写在 `mix` 上值 12%，全部来自 17 到 144 字节之间。4.11.0 在 17 字节以下相同，那里短路径没变；在 256 字节也相同，那里通道循环没变。32 字节的 17% 和 128 字节的 23% 完全来自独立块。它在 64 字节还输了 3%，那是混合一个链式版本会免费折进 seed 的块的代价。

在吞吐量上顺序相同，只是差距更大：在 `mix` 上，unordered_dense 的哈希 2.22 ns，abseil 2.25，4.11.0 2.37，boost 4.48，folly 8.80。那是大多数哈希基准报告的东西，而不是一张映射付出的东西。

关于测量这个有一个警告，因为我一开始搞错了。另外四种延迟调优（更少的长度分支、把长度移出最终混合、以及两者一起）在一个独立基准中看起来是明显的胜利：1.40 倍，clang 和 gcc 相差 0.02 ns。在映射内部，它们分文不值。那个基准通过按键选择串链来让长度不可预测，`x = hash(keys[x & mask])`，这把键的长度和地址放到了依赖链上。真实查找没有这样的依赖，因为调用者已经持有键：它的长度在哈希开始之前已知，只需加载字节。上表之所以按键的*内容*串链，正是这个原因。

---

<a id="第-20-章仍然开放的问题"></a>
# 第 20 章　仍然开放的问题

我知道有价值但还没做的事，全部关于我自己的映射。

**每次命中十条指令，我不知道它们去哪了。** 在 50,000 条目、全命中、每个二进制一个映射时，`indivi::flat_wmap` 每次命中执行 50.1 条指令，unordered_dense 5.0 是 60.5。差距在 1,000 条目和百万条目处依旧。一部分是结构性的、回不来，因为值索引是扁平映射不做的一次加载。其余是每槽位一字节元数据对 5.5 字节、路径上没有计数器，以及按槽位而非按组和 lane 寻址。在每周期 2.03 条指令下，十条指令约占缓存命中 29.8 个周期中的 5 个，即大约 17%。我看了探测序列和窗口的对齐，两条都是死路。如果有答案，就在指令流里。

**不是内联**，这是第一个猜测，我测了两次：强制内联查找会移动周期，却让指令数停在原处。也不是寄存器分配器。插入路径上的 clang/gcc 差距看起来像寄存器分配问题，结果是函数调用，而一份 profile 完全消除了它。剩下的便宜实验是在 gcc 下构建两张映射，每个二进制一个，我还没跑。

**churn 后的未命中。** 组索引在负载 0.76 长时间 churn 后每次未命中探测 1.27 组，新表是 1.05。已知有两样东西有帮助：双重哈希让这样的未命中快 1.07 到 1.18 倍，精确的 in-home 计数器估算能省下 6 到 7%。两者在别处都有代价，我因此拒绝了双重哈希。精确计数器从未被构建和计时，在我宣布计数器设计完成之前应该先做。

**ARM 上的预取。** Boost 按架构调整它的预取，并在注释里直说：*"ARM 架构在预取一个组中约前半部分的元素槽位时获得更高加速，而对 Intel 只预取第一条缓存线最好。"* unordered_dense 在所有地方发出同样的两次预取。在 x86 上我没找到可调之处：从 50,000 到 1,600 万条目，去掉其中任何一个在两种编译器上都在 3% 以内。ARM 没有测量。

---

<a id="第-21-章读了十二种索引设计后改变了我看法的四件事"></a>
# 第 21 章　读了十二种索引设计后改变了我看法的四件事

四件事，没有一件是我预期的那一件。

**一次新表未命中基本已完成。churn 后的未命中和命中则没有。** 让未命中尽早停止，是本文每个设计围绕的问题。有 16 槽比较和一个显式的"是否有一个我这个类的键溢出经过了这里"测试，新表上的探测读 1.03 到 1.09 组。那部分做完了。长时间 churn 后是负载 0.76 时每次未命中 1.27 组、0.8 时 1.43 组，所以那部分没有。`move_home` 收回其中大部分，双重哈希更多，但两者在别处都有代价。本文初版说未命中已经完成，那用的是以连续键 churn 的框架的数据。而在**命中**上，本文最简单的索引执行 50 条指令，而我的是 60 条，我无法解释这个差异。

**如果你要写一个，十二种设计一致同意的东西。** 四件事在本文每张拥有它们的映射中都有回报。一次比较 16 槽而不是一槽。这把探测从一串抛硬币变成一个问题。它比本文任何探测序列、任何指纹宽度或任何其它调优都值钱。显式地回答"是否不存在？"，用溢出位或计数器，而不是去找空槽。在其它方面相似的 SwissTable 之间，那值是未命中的 1.4 到 1.7 倍。如果表会以固定大小 churn，不要留下墓碑或溢出位。Boost 是留下东西的设计中最好的，而它仍每 120,000 到 150,000 个增删对重建一次。这一家族的失败模式是：表的内存在增长，而存活计数原地不动。以及给探测加边界，因为一个只有在自己的元数据说停时才停的设计，在专门挑选来打败它的键上根本不会停。本文两张映射，包括我的，直到最近都缺那个边界。

**经得起第二次测量的，不是我会猜的那个。** 结构性差异从未移动。遍历差一个数量级。64 字节值时，内存按分配字节计差 1.4 倍、按常驻计差 3 倍，介于最精简的节点映射和最肥胖的扁平映射之间。留下墓碑的设计在固定大小 churn 下是不同的曲线，而不是不同的常数。同一家族两张映射之间的差异是 3 到 15%，而那些确实会移动。本文中配对框架把两处改动的符号弄错了：每表种子和双重哈希。一个用连续键的 churn 框架只显示真实漂移的四分之一。所有这一切都恰好在那个范围内。这是发表这些让人不舒服的部分，也是有用的部分：家族是你能从上面那种表做出的决定。家族内选哪张映射，是要在你自己的工作负载上测量的事，或者干脆不必费心。

**哪种索引最快，已不是我会问的问题。** 我会问的是：当它 churn、当哈希有敌意、当值很大、当表装不进缓存时，我是否仍能推理它。那是排名改变的四个地方，每一个改变方式都不同。[逐问对照](#第-17-章逐问对照)是我能给出的最接近答案的东西。

这篇比我开始读头文件时计划的长得多，重写也没让它短多少。这里一切都来自一台机器和两个编译器，所以小数字是我的，未必是你的。尽管如此，也许你学到了一两个技巧，或者想出了一个比这十二种都好的主意。

---

<a id="how-measured"></a>
<a id="第-22-章数字是如何产生的"></a>
# 第 22 章　数字是如何产生的

一切都在一台机器上测量：Ryzen 9 7950X、Fedora、clang 22.1.8，`-O3 -DNDEBUG -std=c++20`，默认 `-march`，即纯 x86-64 带 SSE2，没有更新的东西。C++20 是基准的选择，不是任何库的选择：F14 需要它，所以每张映射都得到它。`-march` 很要紧。在这台机器上 `-march=native` 会悄悄把这些 SSE2 intrinsic 变成 AVX-512（`vpcmpeqb` 进入 mask 寄存器，完全没有 `pmovmskb`）。那样得到的 profile 不是大多数程序跑的代码。

**每张映射得到相同的哈希**，unordered_dense 自己的，因为被比较的是索引。每个库都有自己的方式来被告知一个哈希已经充分混合，我不得不逐一把它们用上。Boost 和 unordered_dense 读成员 typedef `is_avalanching`，folly 读 `folly_is_avalanching`。没有 folly 的那个，F14 会在每次查找前加上自己的混合步骤（默认 `-march` 下是一次乘法，SSE4.2 下是 CRC32）。那它就不再和其它所有东西跑同一个哈希。abseil 把每表种子混进每个哈希，调用者无法关闭，除此之外不做别的混合。

Boost 和 abseil 还以**自有哈希**出现，作为对照。"所有东西用同一个哈希"是比较索引的正确方式，而不是写一个类型名时调用者会得到的东西。对整数键，`absl::Hash<uint64_t>` 比 unordered_dense 的哈希便宜得多，`boost::hash<uint64_t>` 大致相同。对字符串则相反。

每个比率都是**跨越一次翻倍的五种大小的几何平均**，原因在第 2 章。两个最大负载不同的映射在不同大小翻倍，所以单一大小上的比较，比较的是两个周期的随机点。五种大小对同一映射的两个版本足够，因为周期同相。在不同映射之间，后来一次 50 个大小的扫描表明，五种大小在 churn 上可能差高达四分之一，在查找上差几个百分点。如果你比较不同设计的映射，用更多大小。

映射是**交错运行的**。nanobench 的 `compare()` 在一个进程中轮流运行每张映射的一轮。这样，变化的时钟频率或嘈杂的邻居会同时击中它们，在比率中抵消。把映射 A 测到底再测映射 B，曾让我自己工具的一个早期版本中，两次完全相同的代码运行结果相差 140%。

**每样东西独立运行五次，取中位数。** 不是平均数：一次糟糕的运行会拉动平均数，而找出糟糕的运行正是多跑几次的目的。确实出现了一次。32,000 条目的整数 insert/erase 在映射本身上读出 29.44、24.52、26.82、26.64 和 26.73 ns。那是 20% 的离散度，而其二十个邻居只有 2%，前两次运行正是两个极端。为了说明中位数有多可信，我用五次中每次留掉一次重算了每个比率。留掉任何一次运行，都不让任何整数比率变动超过 4.3%，任何大值比率超过 3.0%，任何字符串比率超过 6.8%。字符串变化更大，因为字符串工作负载大部分时间花在哈希和分配器里。本文中任何单一数字我都不愿为其辩护到优于 5%。

**任何低于 10% 的东西都用每个二进制一个映射和硬件计数器决定。** 一个含多张映射的二进制，其代码布局会在其中任何一个改变时变化，变化幅度超过被测效应。我见过一个完全不碰任何映射的对照，一次运行慢 8%，下一次快 13%。`scripts/ab/maps_one.cpp` 因此为每个映射和工作负载构建一个二进制，本文中每个"每次查找的指令数"数字都来自它。

**翻译单元的大小也是一个变量**，我吃过苦头才知道。工作负载表把 16 张映射和 2 行对照放进一个单元，unordered_dense 的基准套件把约 90 个文件编译成一个，而一个程序通常有一张映射加它自己的代码。那是三种不同的内联预算，一个接近编译器极限的函数在每种预算下编译结果不同。以 unordered_dense 中一个 always_inline 为例：去掉它让套件快 1.7 到 3.9%，却让只有一个映射的单元中的构建慢 14 到 20%。所以工作负载表的构建列，并不完全等于一个程序从这些映射中任何一张得到的，包括我的。当本文某个数字要决定什么时，我用指令数而非时间，因为翻译单元无法移动前者。

最清楚的例子是 abseil 的每表种子。配对测量，两个头文件在一个二进制里，读出构建慢 6%、随机未命中慢 6%、随机命中慢 3%。三个工作负载指向同一方向，这正是一次真实回归的样子。每个二进制一个映射则说，两次查找都花零周期。同一次配对运行中的对照——一个从不碰映射的哈希基准——读出 2.7%。如果我停在配对数字上，我会报告一个不存在的 4% 查找回归。它在构建上的 3.5% 是真实的，也是我没采用种子的部分原因。

**查找工作负载测的是吞吐量，不是延迟。** 每次查找从一个随机数发生器取它的键，所以多个查找同时进行。一个在循环中查找的程序得到同样的重叠，这就是我这样测的原因。一条依赖的查找链是不同的数字，在百万条目的扁平映射上最多慢 3 倍，勘误中两者都有。映射之间的比率仍然公平，因为每张映射以相同方式测量，但两种度量对映射的排名不同。

**没有任何工作负载重复某个序列。** 每次查找的随机数发生器状态在各轮之间延续。如果一个基准每轮的键批次小到能被记住，分支预测器就学会了它的命中或未命中模式。这让分支最多的设计受益。我在一个标量 robin hood 探测上测出 2.7 倍，足以颠倒排名。我在两个不同的工具里犯过两次这个错误。

**churn 使用随机键。** 一个在删除后很快回收其键的 churn 循环，会把漂移低估一半，因为很快回来的键倾向于落在它刚离开的归属。一个插入连续键的 churn 循环低估得更多，因为哈希把连续数字几乎完全均匀地散布到各组中。我的两个探测长度框架这样做过，本文初版因此只引用了真实漂移的四分之一。

**内存测两次，因为有两个合理答案。** `count_alloc.h` 拦截 `malloc`、`calloc`、`realloc`、`aligned_alloc`、`posix_memalign` 和 `mmap`，统计映射分配而未释放的量。它收取 `malloc_usable_size` 加 glibc 的八字节头，而不是请求的大小，因为只数请求会让每张节点映射看起来比密集映射便宜。六个函数都重要。emilib 直接调用 `malloc`，所以只统计 `operator new` 会把它报成零。漏掉 `aligned_alloc` 会把 ihtab 报成每条目 8.3 字节而非 35.3。`max_rss.h` 改为在一个 fork 出的子进程中读 `VmHWM`，那是内核实际提供的。fork 是必要的：glibc 不归还增长过的堆，所以在同一进程中第二次填充会复用常驻页，读出远低于映射分配的值。工具自身的开销也被减去。fork 和对 `/proc` 的读取会缺页调入约 128 KB。那是一个 50 万条目表的 0.5%，却是一个千条目表每条目 128 字节。这就是没有千条目内存列的原因。

**分配器被驯服了。** `mallopt(M_MMAP_THRESHOLD, 64 MB)`：一次从空表构建会申请兆字节然后归还它们。glibc 把超过其阈值的任何东西归还操作系统，所以一个重复构建的基准每次都在同样的页上缺页。那曾占花在内核中周期的 38%。这比噪声更糟，因为是否付出取决于同一进程中之前运行过什么。

要复现其中任何一个，从 unordered_dense 仓库：

```cpp
# every map, every workload, three octaves, interleaved in one process
scripts/ab/maps.sh speed u64        # or str, or big for a 64 byte mapped value 
scripts/ab/maps.sh memory u64
# every adapter checked against unordered_dense, operation for operation        
scripts/ab/maps.sh check u64
scripts/ab/maps.sh -s check u64     # ... and again under ASan and UBSan        
# one map per binary, under perf stat
scripts/ab/maps_one.sh hit 50000 30000000
# groups read per lookup: load, turnovers, writing hits per round
scripts/ab/probe_length.sh 0.76 200 0
# grouped against window placement, simulated, no map involved
clang++ -O2 -std=c++17 scripts/ab/placement.cpp -o placement && ./placement 0.799
# move_home on and off, one map per binary: workload, entries, turnovers, writing hits per round, lookups
scripts/ab/move_home.sh miss 838860 40 1 4000000
scripts/ab/move_home.sh miss 838860 40 0 4000000   # the control: no writing hits
```

`maps.sh` 会编译它找到的任何库，其位置的环境变量记录在文件顶部。在相信任何计时之前，每个适配器都与 `ankerl::unordered_dense` 做过 40 万次混合操作的操作级校验。正是这发现了 Verstable 的 `vt_insert` 行为像 `insert_or_assign` 而非 `try_emplace`，以及 `vt_get_or_insert` 才是正确的对应物。

---

<a id="第-23-章附录来源与版本"></a>
# 第 23 章　附录：来源与版本

上面每段代码都引自以下之一，版本如所列，省略部分有标注。行号会变，文件和符号不会。

| 映射 | 版本 | 引自 | 上游 |
| --- | --- | --- | --- |
| ankerl::unordered_dense 5.0 | tag v5.0.0；在 db03cc4 上测量，与它只在哈希名称上不同 | include/ankerl/unordered_dense.h: basic_group, make_fingerprint_words, group_storage::block, probe_from, place_group, uncount, move_home, fill_buckets_from_values | martinus/unordered_dense |
| ankerl::unordered_dense 4.11.0 | tag v4.11.0 | 同一文件: bucket_type::standard, probe_scalar, probe_simd | martinus/unordered_dense |
| abseil flat_hash_map | 20250814.1 | absl/container/internal/hashtable_control_bytes.h: ctrl_t 及其 static_asserts, GroupSse2Impl。absl/container/internal/raw_hash_set.h: H1, H2, probe_seq, find_large, CapacityToGrowth | abseil/abseil-cpp |
| boost unordered_flat_map | 1.90 | boost/unordered/detail/foa/core.hpp: group15 设计注释, match, is_not_overflowed, mark_overflow, maybe_caused_overflow, recover_slot, pow2_quadratic_prober, table_core::find | boostorg/unordered |
| folly F14 | 65749da，2026-09-04 | folly/container/detail/F14Table.h: F14Chunk, splitHashImpl, probeDelta, findImpl | facebook/folly |
| emhash8, emilib | 20a28e8，2026-09-05 | include/emhash/hash_table8.hpp: Index, EMH_EQHASH, EMH_NEW, find_filled_slot。include/emilib/emihmap1.hpp: State, hash_key2 | ktprime/emhash |
| indivi flat_umap, flat_wmap | 27ff2ce，2025-08-12；#2 的探测边界随后在 9ff9dc6 落地 | src/indivi/detail/flat_utable.h: MetaGroup, match_word, get_overflow, dec_overflow, get_distance, find_impl。src/indivi/detail/flat_wtable.h: MetaWGroup | gaujay/indivi_collection |
| Verstable | dd83033，2025-05-06 | verstable.h: 元数据掩码, vt_hashfrag, MAX_LOAD | JacksonAllan/Verstable |
| ihtab, ixhtab | 1405f8e，2026-06-26 | ihtab.hpp: 组常量, do_1, rebuild。ixhtab.hpp:290 那个 bug | vnmakarov/ihtab |
| std::unordered_map | libstdc++，gcc 16 | – | – |

基准是 unordered_dense 仓库中的 `scripts/ab/maps.h`、`maps.cpp`、`maps_one.cpp`、`maps.sh` 和 `maps_one.sh`，内存表背后是 `max_rss.h` 和 `count_alloc.h`。图由同处的 `scripts/ab/diagrams.py` 和 `scripts/ab/mapsplot.py` 生成，所以本文中每张图都能从它的 CSV 重画。我自己映射的每次测量也记在 `notes/index-design.md` 里，包括负面结果。

感谢所有这些库的作者写出能自我解释的头文件。Boost 的 group15 注释、abseil 的 `static_assert`、folly 关于为何不用线性探测的说明，以及 indivi 的饱和断言，都比大多数论文更是好的文档。本文约一半是我在读它们。

---

<a id="第-24-章勘误"></a>
# 第 24 章　勘误

## 2026 年 10 月 2 日：重写，这些数字变了

我为可读性重写了整篇，并对照源码和笔记重新检查了每一个论断。以下是改变结论的勘误：

- churn 表的漂移被低估了约 4 倍。我的两个框架用连续数字替换被删键，哈希把它们几乎完美地散布到各组。用随机键时，负载 0.76 的 churn 表每次命中读 1.136 组、每次未命中 1.265 组，而不是 1.036 和 1.061。初版说漂移是 1 到 3% 且停止增长、说 `move_home` 让 churn 表比新表更好、还说"未命中已经完成"。这些全都不成立。
- `move_home` 在 churn 未命中上值 1.26 到 1.30 倍，不是 1.10 倍，而且让 churn 轮本身快 8%。
- 双重哈希不是慢 9%。那是配对测量。每个二进制一个头文件时，它在套件上相差 0.1% 以内，让 churn 未命中快 1.07 到 1.18 倍，clang 下新整数命中最多慢 5%。它仍不在映射中，现在是我明确拒绝的一个权衡。
- 精确的 in-home 计数器估算为占 churn 未命中的 6 到 7%，不是 2 到 3%，而且从未被构建。初版说它被测量过。
- 去掉两次索引预取中的任何一个，在两种编译器上都在 3% 以内。初版说那是 clang 快 5 到 11%、gcc 慢 12%。那个 12% 是去掉两者。
- abseil 不使用对齐组。它的 16 个控制字节从归属槽位开始，像 flat_wmap 的窗口一样。flat_wmap 那一章建立在相反的论断上，我重写了它。
- Boost 不会靠一个定时器的原地重哈希自我修复。从一个溢出的组删除会降低它的最大负载，这才在同尺寸触发重哈希。Boost 的删除也不会像初版说的那样直接释放容量。
- 致谢：每类计数器及其删除时递减都属于 indivi。预广播指纹字的表是 boost 的想法，unordered_dense 用的是它的 indivi 版本。探测边界是在一次评审中发现缺失、之后才在 boost 中找到的。unordered_dense 直接从 boost 拿的是 MSVC 预取。
- unordered_dense 5.0 已发布（5.0.0 于 2026 年 9 月 14 日，现在是 5.2.0），它的哈希不再叫 wyhash，因为它不产生 wyhash 的值。
- 锯齿图在 L2 中，不在 L1 中。
- 每个倍程五个大小在不同映射之间不够。churn 比率可能差高达四分之一。初版推荐五个大小作为方法。

除这些之外，全篇还有更小的修正：与自身表格不符的数字、省略了部分却未标注的引文、几处机制细节错误（ihtab 的空和已删除标记、abseil 的删除和重哈希条件、F14 的容量 scale），以及措辞。

## 2026 年 9 月 14 日：读者发现的两件事

一位读者提出两件事。一件是错的，另一件从未说过。

**错的：缓存的那些句子。** 三处把一个表放到它其实能装下的缓存级别之外。这台机器有 64 MB L3，作为两个 32 MB 半区，被测进程固定在一个核心上，所以它得到的是 32 MB。`map<uint64_t, size_t>`，索引加值：

| 条目 | 索引 | 值 | 合计 |
| --- | --- | --- | --- |
| 500,000 | 5.50 MB | 7.63 MB | 13.1 MB |
| 870,550 | 11.00 MB | 13.28 MB | 24.3 MB |
| 1,000,000 | 11.00 MB | 15.26 MB | 26.3 MB |

所以 500,000 倍程并没有把值放到 L3 之外。第 16 章的百万条目表也不是每种设计都在等主存的情形。两百万条目是明确超过 L3 的第一个大小，而本文几处测量所用的四百万条目远超它。

**从未说过的：这些是吞吐量数字。** 每个查找工作负载从一个随机数发生器取它的键，所以多个查找同时进行，得到的是吞吐量。那是在循环中查找的程序得到的，测量它是公平的事。它不是单次查找的延迟，而本文从未说过是哪一种。

两种方式都测，同一映射、相同的键，依赖版本把每个键取自上一次查找返回的值，其它什么都不变：

*每次命中的纳秒数，`map<uint64_t, uint64_t>`，单核，所有键都存在。*

| 映射 | 1M 依赖 | 1M 独立 | 4M 依赖 | 4M 独立 | 16M 依赖 | 16M 独立 |
| --- | --- | --- | --- | --- | --- | --- |
| unordered_dense 5.0 | 16.63 | 12.24 | 56.62 | 38.73 | 93.33 | 45.25 |
| boost::unordered_flat_map | 22.02 | 7.26 | 81.27 | 20.45 | 101.21 | 27.79 |

对 boost，依赖查找在百万条目时慢 3.0 倍，四百万时 4.0 倍。对 unordered_dense，是 1.4 和 1.5 倍。

两种度量对映射的排名不同，而发表的那一种对我的映射更不利。吞吐量上 boost 在百万条目的整数命中快 1.69 倍。用依赖查找则 unordered_dense 领先，16.63 ns 对 22.02。扁平映射有一个区域和一次依赖加载，所以 CPU 有更多东西可重叠。密集映射的第二次加载已在线上，收益更少。这不是没标清楚的借口。

同时跑两者的基准是 unordered_dense 仓库中的 `scripts/ab/latency.cpp`。感谢提出问题的读者。投诉的另一半——这篇文章比需要的长——也是公平的。

