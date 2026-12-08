/* Simplified Chinese for the project site.
   English is the HTML. Keys match data-i18n, data-i18n-aria, and data-i18n-content.
   reactor, segment, tombstone, and SPDK stay in English; code samples stay in English. */
(function () {
  "use strict";

  var STORAGE = "deepkv.lang";

  var ZH = {
    "meta.title": "deepkv — 面向裸 NVMe 的用户态键值存储",
    "meta.desc": "deepkv 是一个 C++20 键值存储：Bitcask 风格的追加日志和内存哈希索引，后端是文件，或经 SPDK 访问的裸 NVMe。",
    "meta.og": "用户态 C++20 键值存储。追加日志，哈希索引，文件或裸 NVMe。",

    "skip": "跳到正文",
    "nav.aria": "页面",
    "nav.premise": "前提",
    "nav.path": "路径",
    "nav.image": "映像",
    "nav.build": "构建",
    "nav.status": "状态",
    "nav.source": "源码",
    "lang.group": "语言",

    "hero.kicker": "用户态 C++20 · 版本 0.1.0",
    "hero.h1": "日志在设备上。<br>索引在内存中。",
    "hero.lede": "deepkv 通过追加记录来存放键，并记住最新一条所在的位置。设备可以是<em>一个文件</em>，也可以是用 SPDK 打开的裸 NVMe 命名空间。",
    "hero.manual": "阅读手册",
    "hero.fact1": "Bitcask 风格的追加日志",
    "hero.fact2": "哈希索引，每个键一条",
    "hero.fact3": "文件，或裸 NVMe",
    "hero.scroll": "内存索引指向最新记录的示意图",
    "hero.title": "索引指向最新记录",
    "hero.desc": "哈希表为每个存活键保存一个偏移。更旧的副本留在追加日志中，直到被丢弃。魔数为 0 标出尚未写入的尾部。",

    "svg.hero.mem": "内存中",
    "svg.hero.memSub": "每个存活键一条",
    "svg.hero.older": "较旧偏移 · 24 位长度",
    "svg.hero.live": "存活",
    "svg.hero.latest": "最新记录的 40 位偏移",
    "svg.hero.erased": "已删除 · 不在索引中",
    "svg.hero.uint64": "该条目是一个 uint64：",
    "svg.hero.high": "高 24 位是长度，",
    "svg.hero.low": "低 40 位是字节偏移。",
    "svg.hero.put": "之后的 put 会替换该条目。",
    "svg.hero.old": "旧记录仍留在盘上。",
    "svg.hero.dev": "设备上",
    "svg.hero.segHead": "segment 头",
    "svg.hero.dkvg": "DKVG · 64 字节 · CRC",
    "svg.hero.super": "已被取代 · 仍在日志中",
    "svg.hero.getReads": "get 读到的记录",
    "svg.hero.magic0": "魔数 0",
    "svg.hero.unwritten": "未写入的尾部",
    "fig.01.n": "图 01",
    "fig.01": "Put 负责追加。索引随之移动。Get 读取索引指名的记录。这不是运行中引擎的跟踪记录。",

    "toc.kicker": "目录",
    "toc.premise": "前提",
    "toc.premise.n": "为什么是日志",
    "toc.path": "路径",
    "toc.path.n": "reactor 与队列",
    "toc.image": "映像",
    "toc.image.n": "槽、segment、记录",
    "toc.iface": "接口",
    "toc.iface.n": "put、get、erase、scan",
    "toc.build": "构建",
    "toc.build.n": "先文件，后 SPDK",
    "toc.status": "状态",
    "toc.status.n": "0.1.0 有什么",

    "premise.h": "内核是可选的。",
    "premise.1": "deepkv 是面向裸设备的用户态键值存储。<code>Engine</code> 把每个键哈希到一个 reactor 线程。该线程拥有索引的一个分片和一条 <code>IoQueue</code>，并且只有它会向自己的日志追加。默认是一个 reactor，也就是整台设备上的一条日志。",
    "premise.2": "默认构建面向文件，因此持续集成不需要 NVMe、大页或 root。配置 <code>-DDEEPKV_WITH_SPDK=ON</code> 会增加第二个后端：每个 reactor 一个队列对，字节偏移换算成逻辑块。记录布局不变。",
    "premise.3": "put 不会原地改写一页。它追加一条带 CRC 的记录，并更新内存中从键到偏移和长度的映射。get 把那条记录读回来。erase 追加一条值为空的 tombstone，并丢掉该键。<code>flush</code> 让日志在崩溃之后仍然持久。它并不负责让一次 put 对之后的 get 可见：<code>put</code> 一返回，写入就已经完成。",
    "premise.4": "值最大 1 MiB。键为 1 到 65536 字节。除非设置 <code>gc_live_percent</code>，否则 segment 垃圾回收保持关闭。除非设置 <code>value_cache_entries</code>，否则每个 reactor 的 get 值缓存保持关闭。",

    "path.h": "一个键，一个 reactor。",
    "path.1": "调用方使用 <code>put</code>、<code>get</code>、<code>erase</code>、<code>scan</code> 和 <code>flush</code>。调用方不选择 reactor。键用 FNV-1a 做哈希，摘要对 reactor 数量取模。同一个键的工作留在那个线程上。落在不同 reactor 上的不同键并发执行。调用方等待 reactor 把这次操作做完。",
    "path.2": "每个 reactor 是共享设备上的一段字节窗口。窗口长度是设备大小除以 reactor 数量，再向下取整到 <code>io_alignment</code>。文件按字节寻址，所以对齐单位是 1。NVMe 命名空间会报告自己的扇区大小，因此两个分片不会共用一个逻辑块。最后一个窗口一直延伸到设备末尾。再次打开同一台设备时，reactor 数量必须相同。",
    "path.3": "引擎不拥有设备。设备的寿命必须长于引擎。",
    "path.4": "日志之下，I/O 是一条 <code>IoQueue</code>：提交一次读或写，轮询完成，并用 <code>sync</code> 保证持久。文件队列在 submit 内部做完 I/O，再留一个成功结果给 poll。错误从 submit 抛出，不会入队一条完成。SPDK 队列在自己的 qpair 上使用同样的形态。两者都在 submit 返回之前完成传输。这个接口仍然允许以后出现在后台完成的队列，而不必改动 put 和 get。",
    "path.5": "<code>LogEngine</code> 看到的是同步的 <code>BlockDevice</code>。这个阻塞约定是有意的。<code>write</code> 返回之后，随后对这些字节的 <code>read</code> 必须能看到它们。<code>sync</code> 只为掉电而存在。在文件上，它是 <code>fsync</code>。在 NVMe 上，它是该 reactor 的 qpair 上的一次 flush。",
    "path.scroll": "引擎、reactor 与两种设备后端的示意图",
    "path.title": "从引擎 API 到文件或 NVMe qpair",
    "path.desc": "Engine 把键哈希到一个 reactor。每个 reactor 有一个线程、一份日志和一条 I/O 队列。文件队列写向 FileBlockDevice。SPDK 队列写向一个 qpair。",

    "svg.path.engine": "引擎",
    "svg.path.caller": "调用方不选择 reactor",
    "svg.path.thread": "一个线程",
    "svg.path.index": "索引 + 追加日志",
    "svg.path.window": "自己的窗口",
    "svg.path.queue": "自己的 IoQueue",
    "svg.path.conc": "与 0 并发",
    "svg.path.tail": "延伸到末尾",
    "svg.path.sector": "按扇区对齐",
    "svg.path.all": "N = 1 使用全部字节",
    "svg.path.offsets": "偏移是字节，相对于窗口",
    "svg.path.file": "文件 · 默认",
    "svg.path.io": "I/O 在 submit 内完成",
    "svg.path.fsync": "sync 即 fsync",
    "svg.path.spdk": "SPDK · 可选",
    "svg.path.qpair": "SpdkQueue，一个 qpair",
    "svg.path.lba": "字节切成 LBA",
    "svg.path.dma": "DMA 中转缓冲",
    "svg.path.flush": "sync 即 NVMe flush",
    "fig.02.n": "图 02",
    "fig.02": "两套后端，一个引擎。只有带上 <code>-DDEEPKV_WITH_SPDK=ON</code>，SPDK 才会被编译进来。",

    "image.h": "两个槽，然后是由 segment 组成的日志。",
    "image.1": "每个 reactor 窗口都是自己的一份映像。开头是两个 4 KiB 的超级块槽。一次写入更新其中的一个。打开时，有效且世代最高的槽胜出，因此较新槽的撕裂写会回退到前一个槽。如果两个槽都无效，并且至少一个已经损坏，打开会抛出异常。",
    "image.2": "逻辑头部是 64 字节，小端序。它的 CRC32 是 ISO-HDLC，计算时把 CRC 字段强制为零。魔数是 <code>DKVS</code>，版本为 1。数据区从第 8192 字节开始。槽的第 64 到第 4095 字节可以存放一份检查点。",
    "disk.scroll": "超级块槽与 segment 的示意图",
    "disk.title": "设备上的一个 reactor 窗口",
    "disk.desc": "两个 4 KiB 的超级块槽，随后是定长 segment。此图不按比例：segment 默认是 2 MiB。",

    "svg.disk.window": "一个 REACTOR 窗口",
    "svg.disk.scale": "不按比例",
    "svg.disk.byte0": "字节 0",
    "svg.disk.slot0": "槽 0",
    "svg.disk.ckpt": "+ 检查点",
    "svg.disk.slot1": "槽 1",
    "svg.disk.prev": "上一",
    "svg.disk.gen": "世代",
    "svg.disk.hdr": "64 字节 DKVG 头",
    "svg.disk.packed": "随后是紧凑记录",
    "svg.disk.size": "默认大小 2 MiB",
    "svg.disk.sealed": "已封口、空白，",
    "svg.disk.tail": "或开放的尾部",
    "svg.disk.zoom": "槽放大",
    "svg.disk.hdr64": "64 字节头",
    "svg.disk.crc": "CRC 覆盖这 64 字节",
    "svg.disk.bytes": "字节 64…4095",
    "svg.disk.dkvc": "检查点 DKVC",
    "svg.disk.zeros": "放不下则为零",
    "svg.disk.replay": "重放",
    "svg.disk.sealedSeg": "已封口的 segment",
    "svg.disk.skip": "已覆盖则跳过",
    "fig.03.n": "图 03",
    "fig.03": "一次写入翻转其中一个超级块槽。重放保留最高的有效世代。开放的尾部一定会被读取。",

    "h.super": "超级块头部",
    "th.offset": "偏移",
    "th.type": "类型",
    "th.field": "字段",
    "th.meaning": "含义",
    "cell.headerCrc": "64 字节头部的 CRC32，计算时该字段为零",
    "cell.segSize": "固定的 segment 长度；默认 2 MiB",
    "cell.genWins": "最高者胜出",
    "cell.opened": "这份映像打开过的 segment 个数",
    "cell.written0": "写为零",
    "cell.zero": "零",
    "cell.noCkpt": "0 表示没有检查点",
    "note.endian": "所有多字节整数都是小端序。64 字节头部全为零的槽是空白的。",

    "image.3": "头部之后，segment 是定长的。<code>segment_size</code> 只在分片为空白时使用。已有的超级块保持它格式化时的大小。每个 segment 以 64 字节头部开始，魔数为 <code>DKVG</code>，然后是紧凑存放的记录。序号为 0 表示这是按槽下标排序的旧式 segment。头部的第 32 到第 63 字节为零。写入方把序号放在第 24 字节，并把第 16 字节的标志字留为零。",
    "h.segment": "segment 头部",
    "cell.magicG": "魔数 <code>DKVG</code>（<code>0x47564B44</code>）",
    "cell.segId": "segment 编号",
    "cell.flags0": "标志，写为零",
    "cell.reserved0": "保留，为零",
    "cell.seq": "单调序号",

    "image.4": "记录紧跟在 segment 头部之后，彼此之间没有填充。魔数为零的头部是日志的干净结尾。尾部一条不完整的记录，如果它后面只有零，会被丢弃，这段尾部视为撕裂。一条记录若魔数、长度或 CRC 校验失败，并且它后面还有非零字节，就是损坏，打开时会抛出异常。如果索引指名的记录 CRC 校验失败，<code>get</code> 会抛出异常。",
    "rec.scroll": "记录与紧凑索引项的示意图",
    "rec.title": "记录字节与紧凑的索引项",
    "rec.desc": "20 字节的头部，随后是键和值。索引保存 40 位偏移和 24 位长度。tombstone 的值为空，并移除该键。",

    "svg.rec.endian": "记录 · 小端序",
    "svg.rec.magic": "魔数 DKV1",
    "svg.rec.keyBytes": "20 · key_len 字节",
    "svg.rec.key": "键",
    "svg.rec.valBytes": "随后 value_len 字节",
    "svg.rec.value": "值 · tombstone 时为空",
    "svg.rec.index": "索引项 · 一个 UINT64",
    "svg.rec.bitsHi": "位 63…40",
    "svg.rec.len": "记录长度",
    "svg.rec.bitsLo": "位 39…0",
    "svg.rec.off": "这条记录的字节偏移",
    "svg.rec.flag": "标志位 0 置位 · tombstone",
    "svg.rec.drop": "追加空值，再从索引中去掉该键",
    "fig.04.n": "图 04",
    "fig.04": "CRC 覆盖从偏移 8 直到记录末尾的字节。魔数为零表示日志已经结束，而不是记录损坏。",

    "h.record": "记录",
    "cell.magic1": "魔数 <code>DKV1</code>（<code>0x31564B44</code>）。零表示日志结束。",
    "cell.crcRange": "字节 <code>[8, end)</code> 的 CRC32",
    "cell.keyLen": "键长度，1…65536",
    "cell.valLen": "值长度，最大 1 MiB",
    "cell.flagsBit": "标志。第 0 位是 tombstone。",
    "cell.keyThenVal": "先是键的字节，然后是值的字节",

    "image.5": "检查点的魔数是 <code>DKVC</code>，放在同一个超级块槽里、64 字节头部之后。它列出记录位于已封口 segment 中的那些键，连同每条记录的偏移和长度，以及它覆盖的最高序号。打开时，这些已封口的 segment 会被跳过。开放的尾部仍然会重放，所以撕裂的尾部仍然会被丢弃。如果这份数据放不进剩下的 4032 字节，就不写检查点，下次打开会重放这些 segment。<code>flush</code> 会试着写一份检查点，然后 sync 设备。新打开一个 segment 会清掉检查点序号，这样新的尾部就不会被跳过。",
    "image.6": "<code>gc_live_percent</code> 为 0 时，segment 垃圾回收关闭。否则，当存活字节 × 100 小于已用字节 × 该百分比时，重写已封口的 segment。取值 100 会回收任何一个含有失效字节的 segment。垃圾回收在 reactor 线程上运行：读出每个存活键，再次追加，然后把被回收的那个 segment 清零。值缓存是分开的。它是每个 reactor 一份 LRU，缓存 get 返回的值，并且只有 <code>value_cache_entries</code> 不为 0 时才启用。",
    "h.ckpt": "检查点数据",
    "cell.magicC": "魔数 <code>DKVC</code>（<code>0x43564B44</code>）",
    "cell.nEntries": "条目个数",
    "cell.covered": "所覆盖的序号",
    "cell.repeated": "重复：<code>u32</code> 键长度、<code>u32</code> 记录长度、<code>u64</code> 偏移、键字节",

    "iface.h": "五个调用，设备要比它们活得更久。",
    "iface.1": "不存在的文件会被创建并设定大小。已有的文件按其当前长度打开，绝不会被截断，这样重启后的引擎才能重放它。<code>segment_size</code> 只对空白分片有意义。<code>delete</code> 是 C++ 关键字，所以这个操作叫 <code>erase</code>。<code>del</code> 是同一个调用。",
    "cm.file": "// 文件后端 — 不需要 NVMe、大页或 root",
    "cm.format": "// 必须与格式化时使用的数量一致",
    "cm.blank": "// 仅对空白设备有效",
    "cm.gc": "// options.gc_live_percent = 50;   // 0 表示关闭 segment 垃圾回收",
    "cm.outlive": "// 设备的寿命必须长于引擎",
    "cm.visible": "// 不调用 flush() 也可见",
    "cm.prefix": "// 带此前缀的存活键，已排序",
    "cm.del": "// Engine::del 是同一个调用",
    "cm.durability": "// 崩溃后的持久性，不是可见性",
    "iface.2": "<code>scan</code> 遍历每个 reactor 的内存索引，并把键合并起来。空前缀会访问每一个存活键。它不是按磁盘顺序的范围扫描。完整的有序范围扫描不是 v1 的目标。空键、超过 64 KiB 的键，或超过 1 MiB 的值，会抛出 <code>std::invalid_argument</code>。设备写满会抛出 <code>std::runtime_error</code>。reactor 数量为 0，或者设备比 reactor 数量还小，会在一开始就被拒绝。",
    "cm.spdk": "// SPDK 后端 — 构建时加上 -DDEEPKV_WITH_SPDK=ON",
    "cm.nsid": "// nsid 0: 第一个活动命名空间",
    "cm.qpair": "// 每个 reactor 一个 qpair",

    "lim.key": "键",
    "lim.key.v": "1 到 65536 字节。空键会抛出异常。",
    "lim.val": "值",
    "lim.val.v": "最大 1 MiB。允许空值。tombstone 的值为空。",
    "lim.vis": "可见性",
    "lim.vis.v": "<code>put</code> 返回时，<code>get</code> 就能看到它。<code>flush</code> 是为崩溃准备的。",
    "lim.scan": "扫描",
    "lim.scan.v": "来自内存索引、带前缀的有序存活键。",
    "lim.own": "所有权",
    "lim.own.v": "引擎不拥有 <code>BlockDevice</code>。",
    "lim.re": "重新打开",
    "lim.re.v": "使用这份映像格式化时的 reactor 数量。",

    "build.h": "先用文件。需要 SPDK 时再启用。",
    "build.1": "构建需要 CMake 3.20 或更高版本、Ninja，以及 C++20 编译器。GoogleTest 在配置时获取。<code>deepkv</code> 是静态库，<code>deepkv_shared</code> 是共享库。两者的名字都是 <code>libdeepkv</code>。项目版本是 0.1.0。",
    "build.2": "<code>cmake -B build</code> 不会去查找 SPDK。文件后端的测试不需要大页、VFIO 或 root。<code>-DDEEPKV_ENABLE_SANITIZERS=ON</code> 和 <code>-DDEEPKV_ENABLE_CLANG_TIDY=ON</code> 预留给 CI，默认关闭。",
    "build.3": "<code>deepkv_bench</code> 是文件后端上一个小型的 YCSB 风格子集：载入 N 个键，然后跑一轮读和更新各占一半。<code>ctest</code> 用同一个二进制做 100 条记录的冒烟测试。本仓库不公布吞吐数字。README 里可选的 fio 调用测量的是文件系统，不是这个引擎。",
    "cm.fio": "# 文件系统基线，不是 KV 引擎",
    "build.4": "SPDK 23.01 或更高版本必须提供 <code>pkg-config spdk_nvme</code>。<code>open_spdk_namespace</code> 返回一个 <code>BlockDevice</code>。把它传给 <code>Engine</code> 的方式与 <code>FileBlockDevice</code> 相同。每个 reactor 在该命名空间上打开自己的 qpair。按字节的读和写通过 DMA 中转缓冲切成逻辑块。没有填满一个扇区的边缘会做读-改-写，从而保留该扇区中、落在这个窗口里的其余部分。",
    "spdk.scroll": "字节偏移换算为 NVMe 逻辑块的示意图",
    "spdk.title": "在一个 qpair 上把字节偏移换成 LBA",
    "spdk.desc": "先把 reactor 窗口的基址加到字节偏移上，再除以扇区大小。未对齐的边缘使用中转缓冲，并做读-改-写。sync 会 flush 这个 qpair。",

    "svg.spdk.qpair": "该 REACTOR 的 QPAIR",
    "svg.spdk.byte": "窗口内的字节偏移",
    "svg.spdk.abs": "绝对 = base + offset",
    "svg.spdk.lba": "LBA = 绝对 / 扇区",
    "svg.spdk.skipEq": "跳过 = 绝对 mod 扇区",
    "svg.spdk.skip": "跳过",
    "svg.spdk.user": "用户字节",
    "svg.spdk.tail": "尾部",
    "svg.spdk.edge": "未对齐的边缘：读出 LBA，拷贝，再写回。",
    "svg.spdk.sync": "sync() → 在该 qpair 上 flush 命名空间。",
    "svg.spdk.ns": "命名空间",
    "svg.spdk.shards": "LBA。分片在扇区边界相接。",
    "svg.spdk.claim": "用户态占用",
    "svg.spdk.vfio": "经 SPDK 使用 VFIO 或 UIO",
    "svg.spdk.setup": "setup.sh。内核 nvme",
    "svg.spdk.hold": "不得占用该盘。",
    "svg.spdk.huge": "2 MiB 大页。",
    "fig.05.n": "图 05",
    "fig.05": "日志仍以字节为单位。只有 SPDK 队列知道扇区大小。",

    "build.5": "没有 <code>DEEPKV_SPDK_PCI</code> 时，SPDK 测试会跳过。当这个变量是 PCI 地址，例如 <code>0000:01:00.0</code>，测试会读取开头的 4 KiB，再把同样的字节写回去。不要把它指向一块你不能覆盖的磁盘。",
    "build.6": "SPDK 必须占用这块盘。内核 <code>nvme</code> 驱动不能绑定在上面，进程还需要 2 MiB 大页。SPDK 检出目录里的 <code>scripts/setup.sh</code> 是受支持的绑定路径。用 <code>scripts/setup.sh reset</code> 复位。",
    "cm.bind": "# 在 SPDK 检出目录中执行；除非加以限制，否则会绑定它找到的每一块 NVMe 设备",

    "status.h": "版本 0.1.0 包含的内容。",
    "status.1": "内容依次是文件引擎，然后是分片、恢复，以及可选的 NVMe 后端。下面没有任何一项是性能声明。",
    "st.0": "阶段 0",
    "st.0.v": "文件后端的块设备，以及追加日志上的 put 和 get 路径。",
    "st.1": "阶段 1",
    "st.1.v": "双槽超级块、定长 segment，以及会丢弃撕裂尾部的重放。",
    "st.2": "阶段 2",
    "st.2.v": "<code>erase</code> 和 <code>del</code>，以及 YCSB 风格的 <code>deepkv_bench</code>。",
    "st.3": "阶段 3",
    "st.3.v": "reactor 分片和 <code>IoQueue</code>。文件队列在调用内完成。",
    "st.4": "阶段 4",
    "st.4.v": "segment 垃圾回收（默认关闭），以及超级块旁的检查点。",
    "st.5": "阶段 5",
    "st.5.v": "紧凑的索引项、可选的值缓存，以及前缀 <code>scan</code>。",
    "st.spdk.v": "可选的 NVMe <code>BlockDevice</code>。每个 reactor 一个 qpair。字节偏移变成 LBA。",
    "status.2": "有几条界限属于这个版本，并不是以后要做的工作清单。块 API 是同步的。在对应选项设上之前，垃圾回收和值缓存什么都不做。放不进超级块槽的检查点会被跳过。<code>scan</code> 对内存中的键排序；它不按顺序遍历日志。打开设备的那个进程，就是使用设备的进程。",
    "status.3": "源码、头文件和测试：<a href=\"https://github.com/rock-git/deepkv\">github.com/rock-git/deepkv</a>。",

    "foot.layout": "盘上布局来自 <code>include/deepkv</code>"
  };

  var textOriginal = new WeakMap();
  var htmlOriginal = new WeakMap();
  var attrOriginal = new WeakMap();

  function zh(key) {
    return Object.prototype.hasOwnProperty.call(ZH, key) ? ZH[key] : null;
  }

  function apply(lang) {
    var root = document.documentElement;
    root.lang = lang === "zh" ? "zh-CN" : "en";
    root.dataset.lang = lang;

    document.querySelectorAll("[data-i18n]").forEach(function (el) {
      var key = el.getAttribute("data-i18n");
      var asHtml = el.hasAttribute("data-i18n-html");
      var store = asHtml ? htmlOriginal : textOriginal;
      if (!store.has(el)) store.set(el, asHtml ? el.innerHTML : el.textContent);
      var value = lang === "zh" ? zh(key) : null;
      if (value == null) value = store.get(el);
      if (asHtml) el.innerHTML = value;
      else el.textContent = value;
    });

    [
      ["data-i18n-aria", "aria-label"],
      ["data-i18n-content", "content"]
    ].forEach(function (pair) {
      var keyAttr = pair[0];
      var attr = pair[1];
      document.querySelectorAll("[" + keyAttr + "]").forEach(function (el) {
        var key = el.getAttribute(keyAttr);
        var saved = attrOriginal.get(el);
        if (!saved) {
          saved = {};
          attrOriginal.set(el, saved);
        }
        if (!Object.prototype.hasOwnProperty.call(saved, attr)) saved[attr] = el.getAttribute(attr);
        var value = lang === "zh" ? zh(key) : null;
        el.setAttribute(attr, value == null ? saved[attr] : value);
      });
    });

    document.querySelectorAll("[data-set-lang]").forEach(function (btn) {
      var on = btn.getAttribute("data-set-lang") === lang;
      btn.setAttribute("aria-pressed", on ? "true" : "false");
    });
  }

  function persist(lang) {
    try {
      localStorage.setItem(STORAGE, lang);
    } catch (e) {}
  }

  function setUrl(lang) {
    try {
      var url = new URL(window.location.href);
      url.searchParams.set("lang", lang);
      history.replaceState(null, "", url);
    } catch (e) {}
  }

  document.addEventListener("click", function (event) {
    var btn = event.target.closest("[data-set-lang]");
    if (!btn) return;
    var lang = btn.getAttribute("data-set-lang");
    if (lang !== "en" && lang !== "zh") return;
    persist(lang);
    setUrl(lang);
    apply(lang);
  });

  var initial = document.documentElement.dataset.lang === "zh" ? "zh" : "en";
  if (document.documentElement.dataset.langSource === "query") persist(initial);
  try {
    apply(initial);
  } finally {
    document.documentElement.classList.remove("i18n-pending");
  }
})();
