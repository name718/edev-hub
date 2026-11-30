# `edev-hub` 每日详细开发计划（每天 4 小时 · 实操手册版）

> **文档导航**：
>
> - 项目总方案：[edev-hub-project-plan.md](./edev-hub-project-plan.md)
> - 环境搭建手册（**Day 1 前必看**）：[edev-hub-env-setup.md](./edev-hub-env-setup.md)
> - 每日开发计划（本文件）：[edev-hub-dev-schedule.md](./edev-hub-dev-schedule.md)
>
> **总周期**：
>
> - **阶段一（Linux 应用层核心）**：16 天 × 4 小时 = 64 小时（Day 1 ~ Day 14 在公司原生 macOS 100% 完成；Day 15 ~ Day 16 在 Linux 补齐 `epoll`/`Netlink` 并压测）。
> - **阶段二（内核驱动无缝升级）**：5 天 × 4 小时 = 20 小时（学完驱动后开启，无需开发板）。
>
> **每天 4 小时推荐节拍**（适合碎片化开发，随时保存不丢上下文）：
>
> - `0.5h`：核对 `.h` 接口与结构体设计
> - `2.0h`：编写 `.c` 核心实现
> - `1.0h`：写单元测试 + 用 ASan / `leaks` / `lldb` 跑通排错
> - `0.5h`：整理笔记、`git commit`、自检当日面试追问

---

## 阶段一：应用层核心开发（Day 1 ~ Day 16）

### Week 1：工程底座、无锁并发与二进制协议（Day 1 ~ Day 5）

---

#### Day 1：环境验证、工程骨架与自动化 `Makefile`

- **运行环境**：公司原生 macOS
- **交付文件**：
  - `edev-hub/Makefile`
  - `edev-hub/.clangd`、`edev-hub/.gitignore`
  - `edev-hub/include/edev_common.h`
  - `edev-hub/tests/test_smoke.c`
- **核心设计参考**：
  1. `edev_common.h` 统一定义：
     ```c
     typedef enum {
         EDEV_OK = 0,
         EDEV_ERR_INVAL = -1,
         EDEV_ERR_NOMEM = -2,
         EDEV_ERR_FULL  = -3,
         EDEV_ERR_EMPTY = -4,
         EDEV_ERR_IO    = -5,
         EDEV_ERR_CRC   = -6,
     } edev_err_t;

     #define EDEV_IS_POW2(x)      ((x) != 0 && (((x) & ((x) - 1)) == 0))
     #define EDEV_ARRAY_SIZE(a)   (sizeof(a) / sizeof((a)[0]))
     #define EDEV_CACHELINE_SIZE  64
     #define EDEV_UNUSED(x)       ((void)(x))
     ```
  2. `Makefile` 关键能力：
     - `UNAME_S := $(shell uname -s)`：自动判断 `Darwin`（编 `pal_kqueue.c` + `pal_hotplug_stub.c`）与 `Linux`（编 `pal_epoll.c` + `pal_hotplug_linux.c`，链接 `-lrt` 如需要）。
     - 支持 `ASAN=1`（默认开启 `-fsanitize=address,undefined`）和 `ASAN=0`（供 macOS `leaks` 或 Linux `valgrind` 使用）。
     - 开启 `-MMD -MP` 自动生成 `.d` 头文件依赖，修改 `.h` 后自动重编关联 `.c`。
- **4 小时执行步骤**：
  - `0.5h`：按 [edev-hub-env-setup.md](./edev-hub-env-setup.md) 第一节跑通本机 `clang`、`make`、`lldb`、ASan 烟雾验证。
  - `2.0h`：建好全部目录，编写顶层 `Makefile`（实现 `all`、`test`、`test-leaks`、`clean` 四个目标）和 `include/edev_common.h`。
  - `1.0h`：写 `tests/test_smoke.c` 验证宏定义、`make test`、故意制造一次越界确认 ASan 拦截、再用 `make ASAN=0 test-leaks` 验证 `leaks --atExit` 正常输出 `0 leaks`。
  - `0.5h`：配置 `.clangd` 与 `.gitignore`，执行 `git init` 并提交 `init: project skeleton and Makefile`。
- **当日核心知识点**：
  1. `Makefile` 自动变量（`$@` 目标、`$<` 第一个依赖、`$^` 全部依赖）、`patsubst`、`wildcard`、`-MMD -MP` 头文件依赖自动追踪；
  2. 编译期防御：`-Wall -Wextra -Werror -Wshadow -Wconversion` 与 `_Static_assert`；
  3. macOS 下 **ASan/UBSan（查越界/UAF）** 与 **`leaks --atExit`（查内存泄漏）** 的分工配合。
- **面试高频追问**：
  - _Q：为什么开启 `-Werror`？工程里怎么保证改了 `.h` 文件 `make` 不会漏编？_
  - _A：把潜在隐患（隐式截断、未初始化、符号遮蔽）拦截在编译期；通过 `-MMD -MP` 自动生成 `.d` 规则文件并 `-include $(DEPS)` 引入。_
- **验收 Checklist**：
  - [ ] `make test` 在 macOS 一键绿灯通过
  - [ ] 修改 `edev_common.h` 后执行 `make test` 能自动触发重编译
  - [ ] `make ASAN=0 test-leaks` 明确输出 `0 leaks`

---

#### Day 2：SPSC 无锁环形队列（上）—— 共享内存友好设计与实现

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_ringbuf.h`、`src/core/ringbuf.c`
- **核心接口设计**：
  ```c
  /* 支持“直接铺在一块外部内存（堆内存或 mmap 共享内存）上” */
  typedef struct {
      uint32_t magic;       /* 校验共享内存是否已初始化 */
      uint32_t cap;         /* 数据区容量，必须为 2 的幂次 */
      uint32_t mask;        /* cap - 1 */
      uint32_t _pad0;
      _Alignas(64) atomic_size_t head; /* 消费者只写、生产者只读（字节游标，单调递增） */
      _Alignas(64) atomic_size_t tail; /* 生产者只写、消费者只读（字节游标，单调递增） */
      uint8_t data[];       /* 柔性数组：紧跟在元数据后面的数据区 */
  } edev_ringbuf_t;

  size_t edev_ringbuf_mem_size(uint32_t cap);
  int    edev_ringbuf_init(edev_ringbuf_t *rb, uint32_t cap);
  int    edev_ringbuf_attach(edev_ringbuf_t *rb); /* 跨进程附着到已初始化的共享内存 */
  size_t edev_ringbuf_write(edev_ringbuf_t *rb, const void *src, size_t len);
  size_t edev_ringbuf_read(edev_ringbuf_t *rb, void *dst, size_t len);
  size_t edev_ringbuf_readable(const edev_ringbuf_t *rb);
  size_t edev_ringbuf_writable(const edev_ringbuf_t *rb);
  ```
- **4 小时执行步骤**：
  - `0.5h`：理清游标运算逻辑：用无符号 `size_t` 单调递增的 `head`/`tail` 计算已用长度 `used = tail - head`（即使无符号数回绕依然成立！），实际索引 `pos = idx & rb->mask`。
  - `2.0h`：编写 `ringbuf.c`：
    - 写路径：`load(tail, relaxed)` → `load(head, acquire)` → 算空闲空间 `free = cap - (tail - head)` → 分两段 `memcpy` 处理缓冲区尾部回绕 → `store(tail + n, release)`。
    - 读路径：`load(head, relaxed)` → `load(tail, acquire)` → 算可读字节 `avail = tail - head` → 分两段 `memcpy` → `store(head + n, release)`。
    - 额外提供定长消息原子写入接口 `edev_ringbuf_write_all`（空间不足直接返回 0，绝不写半条消息）。
  - `1.0h`：写单线程单元测试，覆盖：非 2 的幂次 `cap` 返回 `EDEV_ERR_INVAL`、空队列读返回 0、满队列写返回 0、恰好跨尾部边界读写、读写 1000 轮持续回绕。
  - `0.5h`：画图复盘 `release` 与 `acquire` 如何配对防止 CPU 乱序重排导致读到未写完的脏数据。
- **当日核心知识点**：
  1. 无符号减法 `tail - head` 在整数回绕下的数学正确性（Linux 内核 `kfifo` 同款技巧）；
  2. **C11 内存序**：为什么写完 `data` 后更新 `tail` 必须用 `memory_order_release`，读 `tail` 前必须用 `memory_order_acquire`（建立 _Happens-Before_ 关系，ARM64 弱内存序 CPU 上缺少屏障必出偶发 bug！）；
  3. C99/C11 柔性数组（Flexible Array Member `uint8_t data[]`）在零拷贝共享内存布局中的妙用。
- **驱动/面试关联**：
  - _Q：为什么单生产者单消费者（SPSC）不用锁？如果换成多生产者（MPSC）还能这样写吗？_
  - _A：SPSC 中 `tail` 只有生产者写、`head` 只有消费者写，无写-写竞争，只需内存序保证数据先于游标可见；MPSC 存在多个生产者同时竞争 `tail`，必须加锁或用 CAS 预留槽位+提交标记。_
- **验收 Checklist**：
  - [ ] 单线程全边界单测（空/满/跨尾回绕/非2幂拒绝）100% 通过
  - [ ] `edev_ringbuf_attach` 校验 `magic` 与 `cap` 合法性

---

#### Day 3：SPSC 无锁环形队列（下）—— 并发压测与伪共享优化实验

- **运行环境**：公司 macOS
- **交付文件**：`tests/test_ringbuf.c`
- **4 小时执行步骤**：
  - `0.5h`：设计并发校验数据包结构：`struct test_msg { uint64_t seq; uint32_t len; uint32_t checksum; uint8_t body[48]; }`（总长 64B）。
  - `1.5h`：在 `tests/test_ringbuf.c` 实现双线程压测：
    - 生产者线程连续写入 **500 万条** `test_msg`（队列满时 `sched_yield()` 或短暂自旋）；
    - 消费者线程并发读取，逐条核对 `seq == expected_seq++` 且 `checksum` 匹配；
    - 用 `clock_gettime(CLOCK_MONOTONIC, &ts)` 统计总耗时、吞吐（MB/s、百万条/秒）。
  - `1.5h`：做**伪共享（False Sharing）对比实验**：
    - 分别用 `make ASAN=0 CFLAGS+=-O2` 编译运行（注意压测必须关 ASan 开 `-O2` 才准确！）：
      - 实验 A：去掉 `_Alignas(64)`，让 `head` 和 `tail` 挤在同一个 64 字节缓存行；
      - 实验 B：保留 `_Alignas(64)`，把 `head` 和 `tail` 隔离在不同缓存行。
    - 对比并记录两者在 M 系列 / Intel Mac 上的吞吐差距。
  - `0.5h`：记录实验数据到 `docs/notes-day03.md`（或 README 基准表草稿），提交代码。
- **当日核心知识点**：
  1. **伪共享（False Sharing）**：MESI 缓存一致性协议以 Cache Line（64B）为单位失效，两个核心高频写相邻变量会导致缓存行来回乒乓失效；
  2. 性能基准测试基本原则：关闭 Sanitizer、开启 `-O2`、使用 `CLOCK_MONOTONIC` 而非 `CLOCK_REALTIME`（防系统校时跳变）；
  3. 线程退让 `sched_yield()` 与自旋等待的 CPU 占用权衡。
- **验收 Checklist**：
  - [ ] 500 万条跨线程消息 0 丢包、0 乱序、0 校验错误
  - [ ] 拿到“无对齐 vs 64B 缓存行对齐”的实测吞吐对比数字

---

#### Day 4：自定义二进制协议（上）—— 帧格式、显式字节序与 CRC16

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_proto.h`、`src/core/proto.c`（编解码与 CRC16 部分）
- **核心帧格式与接口**：
  ```text
  +----------+------+------+----------+----------+---------------+----------+
  | Magic 2B | Ver  | Type |  Seq 4B  |  Len 2B  |  Payload N B  | CRC16 2B |
  | 0xED01   | 0x01 | 1B   |  BE32    |  BE16    |  0..4096 B    | BE16     |
  +----------+------+------+----------+----------+---------------+----------+
  |<------------------ CRC16 计算覆盖范围 ---------------------->|
  ```
  ```c
  typedef enum {
      EDEV_MSG_HEARTBEAT = 0x01,
      EDEV_MSG_SENSOR    = 0x02,
      EDEV_MSG_CMD_REQ   = 0x03,
      EDEV_MSG_CMD_RESP  = 0x04,
      EDEV_MSG_ALERT     = 0x05,
  } edev_msg_type_t;

  typedef struct {
      uint8_t  version;
      uint8_t  type;
      uint32_t seq;
      uint16_t len;
      uint8_t  payload[EDEV_PROTO_MAX_PAYLOAD];
  } edev_frame_t;

  uint16_t edev_crc16_ccitt(const uint8_t *data, size_t len);
  ssize_t  edev_proto_encode(const edev_frame_t *frame, uint8_t *out, size_t out_cap);
  ```
- **4 小时执行步骤**：
  - `0.5h`：定义 `edev_proto.h`，明确帧头固定 10 字节、帧尾 2 字节、最大载荷 `EDEV_PROTO_MAX_PAYLOAD = 4096`。
  - `2.0h`：在 `proto.c` 实现：
    - 纯 C 平台无关大端读写内联函数（`put_be16/32`、`get_be16/32`）；
    - 查表法 **CRC16-CCITT**（多项式 `0x1021`，初值 `0xFFFF`）；
    - `edev_proto_encode()`：严格检查 `frame->len > EDEV_PROTO_MAX_PAYLOAD` 和 `out_cap < total_len`。
  - `1.0h`：编写基础测试：验证标准测试向量 `"123456789"` 的 CRC16 结果等于 `0x29B1`，验证封包后各偏移字节的十六进制值完全符合帧图。
  - `0.5h`：复盘结构体对齐（padding）与跨架构（x86_64/ARM64/大端网络设备）通信兼容性。
- **当日核心知识点**：
  1. 为什么工业协议不直接 `send(fd, &my_struct, sizeof(my_struct))`？（编译器 padding 差异 + 大小端差异 + 未对齐访问在部分 ARM 架构引发 Bus Error）；
  2. 查表法 CRC16 的时空权衡（256×2B = 512B 常量表换取 8 倍校验加速）；
  3. 长度上限校验的重要性（防止恶意/损坏帧声明 `len = 65535` 撑爆内存或死等）。
- **验收 Checklist**：
  - [ ] `"123456789"` 的 CRC16 等于 `0x29B1`
  - [ ] 空载荷、最大载荷（4096B）、输出缓冲区不足三类边界测试通过

---

#### Day 5：自定义二进制协议（下）—— 粘包/半包/错包状态机与单测

- **运行环境**：公司 macOS
- **交付文件**：完善 `src/core/proto.c`、`tests/test_proto.c`
- **核心接口设计**：
  ```c
  typedef void (*edev_frame_cb_t)(const edev_frame_t *frame, void *user_data);

  typedef struct {
      int      state;      /* WAIT_MAGIC0, WAIT_MAGIC1, READ_HDR, READ_BODY_CRC */
      uint8_t  buf[EDEV_PROTO_MAX_FRAME];
      size_t   pos;
      size_t   expected;
      uint64_t ok_frames;
      uint64_t crc_errors;
      uint64_t sync_drops;
  } edev_parser_t;

  void edev_parser_init(edev_parser_t *p);
  void edev_parser_feed(edev_parser_t *p, const uint8_t *data, size_t len,
                        edev_frame_cb_t cb, void *user_data);
  ```
- **4 小时执行步骤**：
  - `0.5h`：画出状态转移图，重点考虑一个经典边界：**如果帧头后面字节损坏但刚好紧跟着一个新的 `0xED 0x01`**，如何避免丢掉下一帧（提示：`WAIT_MAGIC1` 遇到 `0xED` 保持在 `WAIT_MAGIC1` 而不是退回 `WAIT_MAGIC0`！）。
  - `2.0h`：实现 `edev_parser_feed()`，解析完 Header 时立刻校验 `version == 0x01` 与 `len <= EDEV_PROTO_MAX_PAYLOAD`，非法则累加 `sync_drops` 并重置状态机；收满后校验 CRC，通过则回调 `cb(&frame, user_data)`。
  - `1.0h`：编写硬核 `tests/test_proto.c`，必须全部覆盖 5 种场景：
    1. **极端半包**：把 20 帧字节流按每次 **1 字节**喂给 `edev_parser_feed`；
    2. **极端粘包**：把 100 帧拼成一整块内存一次性喂入；
    3. **随机切片**：用固定随机种子按 1~37 字节随机分段喂入；
    4. **脏字节重同步**：在两帧中间插入 `0x00 0xED 0xED 0x01` 干扰字节，确认后续合法帧仍能完整解出；
    5. **CRC 篡改**：把第 3 帧 Payload 翻转 1 bit，确认 `crc_errors == 1` 且第 4 帧正常解出。
  - `0.5h`：用 ASan + `leaks` 复测 Week 1 全部测试，做一次周复盘 commit。
- **当日核心知识点**：
  1. 流式解析状态机设计（广泛用于 TCP 协议、UART 串口驱动、CAN/Modbus 协议栈）；
  2. 帧同步边界陷阱（`0xED 0xED 0x01` 连续前导字节处理）；
  3. 协议观测性指标（统计 `ok_frames / crc_errors / sync_drops`，后续可通过 `edev_ctl status` 暴露出来！）。
- **验收 Checklist**：
  - [ ] 5 类极端边界测试全部通过，`ok_frames`、`crc_errors`、`sync_drops` 计数完全精确

---

### Week 2：异步日志、PAL 事件引擎与跨进程共享内存（Day 6 ~ Day 10）

---

#### Day 6：双缓冲异步日志（上）—— 前端写入与缓冲切换机制

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_log.h`、`src/core/async_log.c`（前端部分）
- **核心接口设计**：
  ```c
  typedef enum {
      EDEV_LOG_DEBUG = 0,
      EDEV_LOG_INFO  = 1,
      EDEV_LOG_WARN  = 2,
      EDEV_LOG_ERROR = 3,
  } edev_log_level_t;

  int  edev_log_init(const char *file_path, edev_log_level_t level);
  void edev_log_set_level(edev_log_level_t level);
  edev_log_level_t edev_log_get_level(void);
  void edev_log_write(edev_log_level_t level, const char *file, int line,
                      const char *fmt, ...) __attribute__((format(printf, 4, 5)));
  void edev_log_shutdown(void);

  #define LOG_DEBUG(fmt, ...) edev_log_write(EDEV_LOG_DEBUG, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
  #define LOG_INFO(fmt, ...)  edev_log_write(EDEV_LOG_INFO,  __FILE__, __LINE__, fmt, ##__VA_ARGS__)
  #define LOG_WARN(fmt, ...)  edev_log_write(EDEV_LOG_WARN,  __FILE__, __LINE__, fmt, ##__VA_ARGS__)
  #define LOG_ERROR(fmt, ...) edev_log_write(EDEV_LOG_ERROR, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
  ```
- **4 小时执行步骤**：
  - `0.5h`：设计内部结构：两块 64KB 缓冲 `buf_a / buf_b`，指针 `front`（前端写）与 `back`（后端刷盘），标志 `back_ready`，统计 `dropped_lines`，互斥锁 + 条件变量。
  - `2.0h`：实现前端逻辑：
    - 入口先用 `atomic_load(&g_level)` 快速过滤低级别日志（未命中直接返回，零锁零格式化开销！）；
    - 在线程栈上格式化单条日志 `[YYYY-MM-DD HH:MM:SS.mmm] [INFO] [file:line] msg\n`（注意处理 `vsnprintf` 截断返回值！）；
    - 获取锁 → 如果 `front` 空间够直接 `memcpy`；如果不够且 `!back_ready` 则交换 `front`/`back` 并 `pthread_cond_signal` 唤醒后台线程；如果两块都满则 `dropped_lines++` 直接丢弃不阻塞业务线程。
  - `1.0h`：给 `edev_log_write` 加上 `__attribute__((format(printf, 4, 5)))`，验证传入错误占位符（如 `%d` 传字符串）编译期立刻报错；测试超长日志（>1KB）截断且仍带 `\n`。
  - `0.5h`：整理栈上格式化缓冲大小选择与防溢出要点。
- **当日核心知识点**：
  1. `__attribute__((format(printf, ...)))` 编译期格式化串静态检查；
  2. `vsnprintf` 返回值坑点：返回值是**若空间足够本应写入的字符数**，可能大于传入的 `size`，必须 `if (n >= sizeof(line)) n = sizeof(line) - 1;`；
  3. 日志降级保护：磁盘卡顿时宁可丢日志计数，也绝不能拖死实时采集线程。
- **验收 Checklist**：
  - [ ] 级别过滤、超长截断、编译期格式检查全部生效

---

#### Day 7：双缓冲异步日志（下）—— 后台刷盘线程、优雅退出与压测

- **运行环境**：公司 macOS
- **交付文件**：完善 `src/core/async_log.c`、`tests/test_async_log.c`
- **4 小时执行步骤**：
  - `0.5h`：理清后台线程刷盘循环与退出边界：即使进程调用 `edev_log_shutdown()` 时 `front` 只有 50 字节没写满，也必须全部刷到磁盘且 `fsync`。
  - `2.0h`：实现后台刷盘线程：
    - 持锁用 `while (!back_ready && !stopping && front_len == 0)` 配合 `pthread_cond_timedwait`（超时 1 秒，实现定时刷盘）；
    - 唤醒后若 `!back_ready && front_len > 0` 则主动交换 `front`/`back`；
    - **立刻释放锁**，在锁外循环调用 `write(fd, ...)`（处理部分写与 `EINTR`）把 `back` 落盘，再短加锁清空 `back_ready`；
    - 实现 `edev_log_shutdown()`：设 `stopping = true` → `pthread_cond_broadcast` → `pthread_join` → `fsync` → `close`。
  - `1.0h`：编写 `tests/test_async_log.c`：
    - 启动 4 个线程共写入 20 万条带唯一 ID 的日志，关闭日志后用程序/脚本统计文件行数是否严格等于 `200000 - dropped`、每行格式无交叉撕裂；
    - 同等数据量对比“同步 `fprintf + fflush`”耗时 vs “双缓冲异步日志”耗时，记录提升倍数！
  - `0.5h`：运行 `make ASAN=0 test-leaks` 确认后台线程退出 0 泄漏。
- **当日核心知识点**：
  1. `pthread_cond_timedwait` 需要绝对时间戳（`CLOCK_REALTIME`）与 `while` 防**虚假唤醒**；
  2. 为什么绝不能在持有 `mutex` 时执行 `write()` 磁盘 I/O（否则前端线程全部阻塞在锁上，异步退化成同步！）；
  3. `write()` 短写（Short Write）与 `EINTR` 重试循环标准写法。
- **面试高频追问**：
  - _Q：如果程序突然发生段错误（`SIGSEGV`）崩溃，双缓冲里还没刷盘的日志怎么办？_
  - _A：可通过 crash 信号处理器做异步信号安全的最小刷盘，或平时通过缩短定时 flush 周期（如 200ms~1s）+ 关键 ERROR 级日志触发立即唤醒来平衡性能与最后几毫秒日志完整性。_
- **验收 Checklist**：
  - [ ] 4 线程 20 万条并发写日志 0 撕裂、0 泄漏
  - [ ] 记录下“同步日志 vs 双缓冲异步日志”的实测性能对比数据

---

#### Day 8：PAL 平台抽象层设计 + macOS `kqueue` IO 事件循环

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_pal.h`、`src/pal/pal_kqueue.c`（IO 事件部分）
- **核心接口设计**：
  ```c
  #define EDEV_EV_READ   (1u << 0)
  #define EDEV_EV_WRITE  (1u << 1)
  #define EDEV_EV_ERROR  (1u << 2)

  typedef struct edev_loop edev_loop_t;
  typedef void (*edev_io_cb_t)(edev_loop_t *loop, int fd, uint32_t events, void *arg);
  typedef void (*edev_timer_cb_t)(edev_loop_t *loop, int timer_id, void *arg);
  typedef void (*edev_signal_cb_t)(edev_loop_t *loop, int signo, void *arg);

  int          edev_set_nonblock_cloexec(int fd);
  edev_loop_t *edev_loop_create(void);
  void         edev_loop_destroy(edev_loop_t *loop);
  int          edev_loop_add_io(edev_loop_t *loop, int fd, uint32_t events, edev_io_cb_t cb, void *arg);
  int          edev_loop_mod_io(edev_loop_t *loop, int fd, uint32_t events);
  int          edev_loop_del_io(edev_loop_t *loop, int fd);
  int          edev_loop_run(edev_loop_t *loop);
  void         edev_loop_stop(edev_loop_t *loop);
  ```
- **4 小时执行步骤**：
  - `0.5h`：设计 `pal_kqueue.c` 内部 FD 回调槽位表（按 `fd` 索引的动态数组，O(1) 查找 `cb` 与 `arg`，安全处理在回调内部 `del_io` 销毁自身时的野指针问题）。
  - `2.0h`：实现 `edev_set_nonblock_cloexec`、`edev_loop_create`（调用 `kqueue()` + 设置 `FD_CLOEXEC`）、`add/mod/del_io`（注意 `kqueue` 中 `EVFILT_READ` 和 `EVFILT_WRITE` 是两条独立 filter，修改事件时需增删对应 filter，统一加 `EV_CLEAR` 模拟 ET 行为）。
  - `1.0h`：写 `socketpair(AF_UNIX, SOCK_STREAM, 0, sv)` 测试：一端一次性写入 256KB 大数据，接收端回调里用小 buffer（如 1KB）循环 `read` 直到 `EAGAIN`，验证不丢字节且不会因为未读空导致卡死。
  - `0.5h`：对比记录 `kqueue`（单次 `kevent` 批量注册+等待）与 `epoll`（`epoll_ctl` + `epoll_wait`）的设计差异。
- **当日核心知识点**：
  1. Reactor 模式核心闭环与 FD 索引表 O(1) 回调分发；
  2. 边缘触发（`EV_CLEAR` / `EPOLLET`）铁律：**必须搭配非阻塞 FD，且回调内必须循环读写直到 `EAGAIN`**；
  3. 回调重入安全：如果 IO 回调中关闭并删除当前 FD，事件循环如何避免访问已释放上下文（延迟清理或代际标记）。
- **验收 Checklist**：
  - [ ] 256KB 大块数据经 `socketpair` + `kqueue` 非阻塞分片收发 100% 完整

---

#### Day 9：PAL 统一事件源 —— 定时器、信号与跨线程唤醒

- **运行环境**：公司 macOS
- **交付文件**：完善 `include/edev_pal.h`、`src/pal/pal_kqueue.c`、`tests/test_pal.c`
- **新增接口**：
  ```c
  int  edev_loop_add_timer(edev_loop_t *loop, uint32_t interval_ms, edev_timer_cb_t cb, void *arg);
  int  edev_loop_del_timer(edev_loop_t *loop, int timer_id);
  int  edev_loop_add_signal(edev_loop_t *loop, int signo, edev_signal_cb_t cb, void *arg);
  int  edev_loop_wakeup(edev_loop_t *loop); /* 线程安全，可从任意其他线程调用 */
  ```
- **4 小时执行步骤**：
  - `0.5h`：梳理三类事件在 `kqueue` 中的 `ident` 区分（`EVFILT_READ/WRITE` 用 fd，`EVFILT_TIMER` 用自定义 `timer_id`，`EVFILT_SIGNAL` 用 `signo`），绝不混用同一张回调表！
  - `2.0h`：实现：
    - `add_timer` / `del_timer`：`EV_SET(&kev, timer_id, EVFILT_TIMER, EV_ADD | EV_ENABLE, 0, interval_ms, ctx)`；
    - `add_signal`：先用 `sigprocmask(SIG_BLOCK, ...)` 阻塞目标信号，再注册 `EVFILT_SIGNAL`；
    - `wakeup`：在 `loop_create` 时建一对非阻塞 `pipe(wake_pipe)`，把 `wake_pipe[0]` 注册进 `kqueue`，`edev_loop_wakeup` 往 `wake_pipe[1]` 写 1 字节，回调里把管道读空。
  - `1.0h`：编写 `tests/test_pal.c`：
    1. 注册 50ms 定时器，统计触发 5 次的总耗时约 250ms；
    2. 另起线程休眠 100ms 后调用 `edev_loop_wakeup`，验证主循环瞬间唤醒；
    3. 注册 `SIGUSR1` 与 `SIGTERM` 回调，子线程发 `kill(getpid(), SIGUSR1)` 确认回调执行且能安全打日志，发 `SIGTERM` 后主循环干净退出。
  - `0.5h`：跑 ASan + `leaks`，确保 `edev_loop_destroy` 关闭 `kq_fd` 和 `wake_pipe[0..1]` 无 FD 泄漏。
- **当日核心知识点**：
  1. 为什么信号处理函数（signal handler）里不能调用 `printf`/`malloc`/`pthread_mutex_lock`？（不可重入导致死锁或堆损坏）；
  2. **统一事件源**：把信号变成主事件循环里的普通回调后，在信号回调里可以安心调用任意业务函数！
  3. 跨线程唤醒事件循环的标准手法（macOS: self-pipe，Linux: `eventfd`）。
- **验收 Checklist**：
  - [ ] 定时器、信号回调、跨线程唤醒三合一测试 `test_pal` 全绿，0 FD/内存泄漏

---

#### Day 10：HAL 硬件抽象层 + 跨进程共享内存模拟设备

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_hal.h`、`src/hal/dev_sim_shm.c`、`tools/sim_sensor.c`
- **核心接口设计**：
  ```c
  typedef struct {
      uint64_t timestamp_ns;
      uint16_t channel_id;
      uint16_t status;
      int32_t  value;      /* 如温度*1000 或电压 mV */
      uint32_t seq;
  } edev_sample_t;

  typedef struct edev_device edev_device_t;

  typedef struct {
      const char *name;
      int     (*open)(edev_device_t *dev, const char *uri);
      int     (*close)(edev_device_t *dev);
      ssize_t (*read_sample)(edev_device_t *dev, edev_sample_t *out, size_t max_cnt);
      int     (*ioctl)(edev_device_t *dev, unsigned long cmd, void *arg);
      int     (*get_poll_fd)(edev_device_t *dev);
  } edev_ops_t;
  ```
- **4 小时执行步骤**：
  - `0.5h`：约定共享内存名 `"/edev_shm_0"`（记住 macOS ≤ 31 字符限制！）与通知 Unix 数据报套接字 `/tmp/edev_notify.sock`（比 FIFO 更不怕对端未启动阻塞）。
  - `2.0h`：
    - 写 `tools/sim_sensor.c`：启动时 `shm_unlink` 清残余 → `shm_open(O_CREAT | O_RDWR, 0666)` → `ftruncate` → `mmap(MAP_SHARED)` → 调用 `edev_ringbuf_init` → 按指定频率（如 `--rate 200` Hz）生成递增序号的模拟正弦波/温度采样帧写入无锁队列，并向 `/tmp/edev_notify.sock` 发 1 字节通知（无接收者时忽略 `ENOENT`/`EAGAIN`）。
    - 写 `src/hal/dev_sim_shm.c`：实现 `edev_ops_t`，`open` 时 `shm_open` + `mmap` + `edev_ringbuf_attach` 并绑定非阻塞通知 socket；`get_poll_fd` 返回该 socket fd；`read_sample` 读空通知字节后从无锁队列批量零拷贝取出 `edev_sample_t`。
  - `1.0h`：开两个终端联调：终端 1 跑 `./build/sim_sensor --rate 500`，终端 2 跑测试程序监听 `get_poll_fd()` 消费 10000 帧并检查 `seq` 严格连续、0 丢帧。
  - `0.5h`：测试先启消费端再启 `sim_sensor`、以及 `sim_sensor` 退出再重启的鲁棒性。
- **当日核心知识点**：
  1. POSIX 共享内存全套 API 与 macOS 31 字节名称陷阱；
  2. **数据面（共享内存零拷贝）与通知面（FD 唤醒事件循环）分离**架构；
  3. 仿 Linux 内核 `file_operations` 的 HAL 抽象设计，做到后续替换真实字符设备驱动时业务代码 0 改动。
- **验收 Checklist**：
  - [ ] 500Hz 双进程零拷贝采集联调通过，连续 1 万帧 0 丢包、0 错序

---

### Week 3：控制面、网络面、断网续传与高可用守护（Day 11 ~ Day 14）

---

#### Day 11：Unix Domain Socket 控制面 + 本地 CLI 管理工具

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_ctl.h`、`src/core/ctl_server.c`、`tools/edev_ctl.c`
- **支持命令集**：
  - `./edev_ctl status` → 输出运行时间、已采集帧数、丢帧数、在线 TCP 客户端数、断网缓存积压字节、当前日志级别；
  - `./edev_ctl log-level <debug|info|warn|error>` → 运行时热切换日志级别；
  - `./edev_ctl set-rate <hz>` → 通过 HAL `ioctl` 下发采样频率（阶段一更新配置，阶段二直接透传到内核驱动 `.unlocked_ioctl`）；
  - `./edev_ctl reload` → 触发配置重载。
- **4 小时执行步骤**：
  - `0.5h`：定义极简文本行协议（每条请求/响应以 `\n` 结尾，方便调试也可用 `nc -U /tmp/edev_ctl.sock` 直接手工测！）。
  - `2.0h`：实现 `ctl_server.c`：启动前 `unlink("/tmp/edev_ctl.sock")` → `socket(AF_UNIX, SOCK_STREAM, 0)` → `bind` → `listen` → 接入 PAL 事件循环；客户端连接后读满一行分发命令、回写响应后关闭连接。
  - `1.0h`：实现 `tools/edev_ctl.c`（把 `argv[1..]` 拼成命令行发送并打印回包）；主程序里务必加 `signal(SIGPIPE, SIG_IGN)`，测试客户端发完立刻强退不导致服务端崩溃。
  - `0.5h`：测试 `nc -U` 与 `./edev_ctl` 连续并发调用 100 次，用 `lsof` 核对无 FD 泄漏。
- **当日核心知识点**：
  1. `AF_UNIX` 套接字不走 TCP/IP 协议栈，本地通信延迟低且可用文件权限（`chmod 0600`）控制访问安全；
  2. `SIGPIPE` 默认杀死进程的坑与 `signal(SIGPIPE, SIG_IGN)` 必备防护；
  3. 本地运维诊断通道（类似 `docker` / `systemd` / `ovs-vsctl` 的守护进程+CLI 架构）。
- **验收 Checklist**：
  - [ ] 运行中执行 `./edev_ctl status` 和 `./edev_ctl log-level debug` 即时生效

---

#### Day 12：非阻塞 TCP 远程上报服务与心跳超时管理

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_net.h`、`src/core/net_server.c`、`tools/mock_cloud.c`
- **核心设计要点**：
  - 每个连接维护独立 `edev_parser_t`（收心跳/远程指令）+ 独立发送环形缓冲区 `tx_buf`（如 64KB，防慢客户端拖死主循环）。
  - **按需注册 `EV_WRITE`**：平时只监听 `EV_READ`；只有当 `write()` 返回 `EAGAIN` 且 `tx_buf` 还有待发数据时，才调用 `edev_loop_mod_io(loop, fd, EV_READ | EV_WRITE)`；等可写回调把 `tx_buf` 发空后立刻撤回 `EV_WRITE`！
- **4 小时执行步骤**：
  - `0.5h`：设计连接池（如最大 64 路并发连接）与心跳超时阈值（如 15 秒无任何数据包即判定死连接并主动清理）。
  - `2.0h`：实现 `net_server.c`：`SO_REUSEADDR` → `bind` → `listen` → `accept` 循环接新连接 → 收到传感器采样帧时调用 `edev_proto_encode` 广播给所有已连接客户端；接心跳定时检查器（每 3 秒扫一次超时连接）。
  - `1.0h`：编写 `tools/mock_cloud.c`：
    - 正常模式：连接服务端、每 5 秒发 `EDEV_MSG_HEARTBEAT`、解析并统计每秒收到的 `EDEV_MSG_SENSOR` 帧数；
    - 僵尸模式（`--no-heartbeat`）：验证 15 秒后被服务端准确踢出；
    - 慢读模式（`--slow`）：验证发送队列满时主动断开恶意慢连接，绝不拖慢其他正常客户端。
  - `0.5h`：用 `lsof -p <pid>` 验证客户端反复连接/断开 500 次后服务端 FD 数量回归基线。
- **当日核心知识点**：
  1. 非阻塞 TCP 服务端 **LT/ET 下为何不能常驻监听 `EV_WRITE`**（否则发送缓冲区几乎永远可写，导致 CPU 100% 空转）；
  2. 慢消费者保护（背压触发写队列溢出时果断断链，保护系统整体可用性）；
  3. 应用层心跳与连接资源回收闭环。
- **验收 Checklist**：
  - [ ] 多路 `mock_cloud` 同时连接稳定接收数据帧，僵尸连接与慢连接均按预期清理

---

#### Day 13：断网本地环形缓存落盘与恢复自动补传

- **运行环境**：公司 macOS
- **交付文件**：`include/edev_store.h`、`src/core/store.c`
- **核心设计要点**：
  - 磁盘文件采用**定长环形存储文件**（例如上限 16MB，文件头 64B 保存 `magic / cap / read_off / write_off / count`），避免嵌入式设备在断网几天后把 Flash 撑爆。
  - 断网时（在线 TCP 客户端数 == 0）：采集到的帧先编码写入 `store` 文件；
  - 联网恢复时：在 PAL 定时器回调里每次限速补传（如每 50ms 补传 20 帧），既不阻塞实时采集也不打爆重连瞬间带宽。
- **4 小时执行步骤**：
  - `0.5h`：设计文件头结构体及定长记录布局（每条记录固定存 `uint16_t len + encoded_frame`，或定长 `edev_sample_t` 简化回绕计算）。
  - `2.0h`：实现 `store_open`（支持重启后加载上次残留未传数据）、`store_push`（满时推进 `read_off` 覆盖最旧帧并累加 `overwrite_cnt`）、`store_pop`、`store_sync`（定时把头元数据刷盘）。
  - `1.0h`：端到端模拟弱网场景：
    1. 启动全系统正常上报 5 秒；
    2. 停掉 `mock_cloud` 15 秒，确认 `edev_ctl status` 显示缓存积压持续增长；
    3. 重新启动 `mock_cloud`，观察积压条数归零，核对 `mock_cloud` 收到的离线补传帧无丢失。
  - `0.5h`：测试把存储上限临时改成 4KB，验证写满后覆盖最旧记录程序依然稳定无越界。
- **当日核心知识点**：
  1. `pread` / `pwrite` 无偏移副作用的随机文件 I/O；
  2. 嵌入式边缘节点经典模式：**有界存储（Bounded Storage）+ 限速补传（Paced Replay）**；
  3. 程序重启后的离线数据断点续传。
- **验收 Checklist**：
  - [ ] 断网 15 秒再重连，离线数据自动补传完毕且缓存积压归零
  - [ ] 写满上限时平滑覆盖旧数据，ASan 0 报错

---

#### Day 14：Watchdog 守护进程、优雅关闭与 macOS 全链路收官

- **运行环境**：公司 macOS
- **交付文件**：`src/core/watchdog.c`、`src/core/main.c`
- **4 小时执行步骤**：
  - `0.5h`：设计启动参数：`./build/edev-hub [--daemon] [--port 9000] [--log /tmp/edev.log]`；设计 Watchdog 监管状态机（崩溃后 1s → 2s → 4s → 最大 16s 指数退避重启；正常运行满 30 秒则重置退避计数）。
  - `2.0h`：实现 `watchdog.c` 与完整 `main.c`：
    - `--daemon` 模式：标准守护进程化（`fork` → `setsid` → 忽略 `SIGHUP` → 二次 `fork` → `umask(0)` → 重定向 `0/1/2` 到 `/dev/null`）；
    - PID 文件锁：`open("/tmp/edev-hub.pid", O_CREAT | O_RDWR, 0644)` + `flock(fd, LOCK_EX | LOCK_NB)` 防重复启动；
    - 监管循环：`fork()` worker → 父进程 `waitpid()` 监听退出原因（记录 `WEXITSTATUS` 或 `WTERMSIG`）→ 非预期退出则退避拉起；
    - 收到 `SIGTERM`/`SIGINT` 时转发给 worker，等待 worker 完成日志刷盘、存储落盘、关闭 socket 后退出。
  - `1.0h`：全链路故障演练：
    1. 尝试重复启动第二个 `edev-hub`，确认 PID 锁拦截报错；
    2. `kill -9 <worker_pid>`，观察日志记录 `worker killed by signal 9`，1 秒后新 worker 自动拉起、`edev_ctl status` 恢复正常；
    3. `kill -TERM <watchdog_pid>`，确认双进程干净退出、日志尾部完整。
  - `0.5h`：对全工程执行 `make test` 与 `make ASAN=0 test-leaks`，打上 `v0.9-macos-complete` Git 标签！
- **当日核心知识点**：
  1. Daemon 守护进程标准创建流程及“为什么需要二次 `fork`”（确保进程不再是会话首进程，彻底杜绝重新打开控制终端）；
  2. `flock` 进程单实例互斥锁；
  3. 崩溃退避算法（Exponential Backoff）防止故障风暴。
- **验收 Checklist**：
  - [ ] macOS 上全模块串联成功，故障自愈 + 优雅退出 + 单实例锁全部验证通过

---

### Week 4：Linux 专属后端补齐、性能剖析与面试收官（Day 15 ~ Day 16）

> 说明：以下两天在 Linux 环境完成（家里 Ubuntu VM / WSL2 / 云服务器），前置工具安装见 [edev-hub-env-setup.md](./edev-hub-env-setup.md) 第三节。

---

#### Day 15：Linux PAL 后端（`epoll` + `timerfd` + `signalfd` + `eventfd` + `Netlink`）

- **运行环境**：Linux（Ubuntu）
- **交付文件**：`src/pal/pal_epoll.c`、`src/pal/pal_hotplug_linux.c`
- **4 小时执行步骤**：
  - `0.5h`：核对 `Makefile` 在 Linux 下的编译选项，拉取代码跑一次 `make` 确认 `core/` 和 `hal/` 零警告通过。
  - `2.0h`：实现 `src/pal/pal_epoll.c`：
    - `epoll_create1(EPOLL_CLOEXEC)`，IO 事件统一使用 `EPOLLET` 边缘触发；
    - 定时器：`timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)` + `timerfd_settime`，回调中务必 `read(tfd, &exp, sizeof(exp))` 消耗计数；
    - 信号：`sigprocmask(SIG_BLOCK, ...)` + `signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC)`，回调中读取 `struct signalfd_siginfo`；
    - 跨线程唤醒：`eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)`，`wakeup` 写 `uint64_t val = 1`，回调读空。
  - `1.0h`：实现 `src/pal/pal_hotplug_linux.c`：
    - 创建 `socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT)`，绑定 `nl_groups = 1`；
    - 接入 `epoll`，解析以 `\0` 分隔的 `KEY=VALUE` 报文（提取 `ACTION`、`SUBSYSTEM`、`DEVPATH`），并读取 `/sys/<DEVPATH>` 下属性写入日志，上报一条 `EDEV_MSG_ALERT` 帧。
  - `0.5h`：Linux 下跑通 `make test` 和全链路联调，验证触发热插拔事件（如虚拟机挂载/卸载虚拟盘或 `udevadm trigger`）能被捕获。
- **当日核心知识点**：
  1. `epoll` 内核数据结构（红黑树 + 就绪双链表）及为何 `epoll` O(1) 优于 `select/poll` O(N)；
  2. `timerfd`、`signalfd`、`eventfd` 回调里**必须 `read` 清空内核计数**（否则水平触发会死循环，边缘触发会漏下次事件）；
  3. **Netlink `NETLINK_KOBJECT_UEVENT`** 是 `udevd` 的底层原理，直接衔接 Linux 设备模型（kobject/sysfs）。
- **验收 Checklist**：
  - [ ] 上层 `core/` 零改动，切换 `pal_epoll.c` 后所有测试与端到端联调 100% 通过
  - [ ] 成功捕获至少一次内核 uevent 热插拔广播并打印 `ACTION/DEVPATH`

---

#### Day 16：性能剖析、量化压测与面试材料沉淀

- **运行环境**：Linux（Ubuntu）
- **交付文件**：`deploy/edev-hub.service`、`docs/benchmark-report.md`、`README.md`
- **4 小时执行步骤**：
  - `1.0h`：**零泄漏终检**——编译 `make clean && make ASAN=0`，对核心测试和短跑主程序执行 `valgrind --leak-check=full --show-leak-kinds=all --track-fds=yes`，确保 0 字节泄漏、0 异常 FD；编写 `systemd` 服务配置 `deploy/edev-hub.service`。
  - `1.0h`：**系统调用量化对比（`strace -c`）**——写一个小对照脚本或开关，对比同样 10 万帧传输下“普通 `read/write` 管道” vs “`mmap` 共享内存 + 无锁环形队列”的 `syscall` 总次数与内核态耗时占比，保存数据表格。
  - `1.0h`：**CPU 热点剖析（`perf`）**——开启高频率压测（如 5000Hz 采集 + 10 路 TCP 客户端），运行 `perf record -F 99 -g` 和 `perf report`，找出排名 Top 3 的热点函数并做一次可量化的优化（如减少一次拷贝/批量读取/缓存时间字符串），记录优化前后 CPU% 与吞吐变化。
  - `1.0h`：**简历与面试打包**——整理 `README.md`（ASCII 架构图、编译步骤、压测表格、排错记录），提炼 3 条可直接写进简历的“动作 + 技术 + 量化结果”描述，打上 `v1.0-app-release` 标签。
- **当日核心知识点**：
  1. Linux 性能排障标准工作流：`top/htop` 看全局 → `lsof/ss` 查句柄连接 → `strace -c` 查系统调用瓶颈 → `perf` 定位热点函数 → `valgrind/ASan` 查内存问题；
  2. `systemd` 服务托管（`Restart=on-failure`、`RestartSec=2`、`WantedBy=multi-user.target`）。
- **验收 Checklist**：
  - [ ] Valgrind 确认 0 泄漏；`benchmark-report.md` 包含至少 3 组实测对比数据（缓存行对齐、异步日志、`mmap` 系统调用对比 / `perf` 优化）

---

## 阶段二：学完内核驱动后的无缝升级（Day 17 ~ Day 21，预留）

> 等你学完 Linux 驱动基础后开启。在本地 Ubuntu 虚拟机或 QEMU 中完成，**无需实体开发板**，每步 4 小时。

### Day 17：内核模块骨架与字符设备 (`edev_drv.c`)

- **任务**：写外部模块 Kbuild `Makefile`；注册 `miscdevice`（自动创建 `/dev/edev0`）；实现 `.open` / `.release` / `.read`，用 `copy_to_user` 返回模拟静态数据，`insmod` / `dmesg` / `cat /dev/edev0` 验证通过。
- **知识点**：`module_init/exit`、`misc_register`、`struct file_operations`、用户空间与内核空间内存隔离（`copy_to_user` / `copy_from_user`）。

### Day 18：`ioctl` 控制 + `hrtimer` 模拟硬件中断 + 内核 `kfifo`

- **任务**：定义 `_IOW` / `_IOR` 命令（设置采样率、启停采样）；用高精度内核定时器 `hrtimer` 模拟硬件周期中断，在中断回调中向内核 `kfifo` 写入 `edev_sample_t`，用 `spin_lock_irqsave` 保护临界区。
- **知识点**：`unlocked_ioctl`、中断上下文不可睡眠原则、自旋锁关中断版本 `spin_lock_irqsave`、内核 `kfifo` 与 Day 2 应用层无锁队列的异同。

### Day 19：等待队列 + `.poll` 打通应用层 `epoll`

- **任务**：在驱动中维护 `wait_queue_head_t`；实现 `.poll`（调用 `poll_wait`，队列非空返回 `EPOLLIN | EPOLLRDNORM`）；在 `hrtimer` 写入数据后调用 `wake_up_interruptible` 唤醒阻塞在 `epoll_wait` 的应用层进程。
- **知识点**：Linux 等待队列源码级唤醒路径（彻底搞懂应用层 `epoll` 是怎么和底层驱动联动的！）。

### Day 20：`.mmap` 零拷贝 + `sysfs` 属性 + `uevent` 上报

- **任务**：驱动中用 `alloc_pages` / `dma_alloc_coherent` 分配环形页缓冲，实现 `.mmap`（`remap_pfn_range`）映射给用户态零拷贝读取；用 `DEVICE_ATTR_RO` 在 `/sys/class/misc/edev0/` 下导出中断计数、丢包计数；触发 `kobject_uevent` 联动应用层 `Netlink`。
- **知识点**：页表映射 `remap_pfn_range`、`vm_area_struct`、`sysfs` 设备属性模型、`kobject_uevent`。

### Day 21：编写 `src/hal/dev_chardev.c` 替换模拟后端，全栈闭环！

- **任务**：在 `edev-hub` 中新增 `src/hal/dev_chardev.c` 实现 `edev_ops_t`（封装 `open("/dev/edev0")`、`ioctl`、`mmap`、`get_poll_fd`），**上层 `core/` 一行代码不改**，直接跑通“内核 `hrtimer` 模拟硬件中断 → 字符设备驱动 → `edev-hub` → `mock_cloud` + `edev_ctl`”全链路演示，并结合 `dmesg` + `strace` 记录全栈文档！

---

## 每日进度打卡总表

| 天数      | 模块与核心目标                               | 环境       | 状态 | 实测数据 / 踩坑笔记 |
| :-------- | :------------------------------------------- | :--------- | :--: | :------------------ |
| Day 1     | 环境体检 + 工程骨架 + `Makefile` + ASan      | macOS      | [ ]  |                     |
| Day 2     | SPSC 无锁环形队列（实现）                    | macOS      | [ ]  |                     |
| Day 3     | SPSC 无锁队列并发压测 + 缓存行对齐对比       | macOS      | [ ]  |                     |
| Day 4     | 二进制协议（显式大端字节序 + CRC16）         | macOS      | [ ]  |                     |
| Day 5     | 二进制协议（粘包/半包/脏字节状态机）         | macOS      | [ ]  |                     |
| Day 6     | 双缓冲异步日志（前端缓冲 + 分级过滤）        | macOS      | [ ]  |                     |
| Day 7     | 双缓冲异步日志（后台刷盘 + 性能对比）        | macOS      | [ ]  |                     |
| Day 8     | PAL 抽象层 + macOS `kqueue` IO 循环          | macOS      | [ ]  |                     |
| Day 9     | PAL 统一事件源（定时 + 信号 + 唤醒）         | macOS      | [ ]  |                     |
| Day 10    | HAL `edev_ops` + 共享内存模拟设备联调        | macOS      | [ ]  |                     |
| Day 11    | UDS 控制面 `ctl_server` + `edev_ctl` 工具    | macOS      | [ ]  |                     |
| Day 12    | 非阻塞 TCP 上报 + 按需 `EV_WRITE` + 心跳     | macOS      | [ ]  |                     |
| Day 13    | 断网本地环形落盘 + 联网限速补传              | macOS      | [ ]  |                     |
| Day 14    | Watchdog 退避拉起 + 优雅关闭全链路收官       | macOS      | [ ]  |                     |
| Day 15    | Linux `epoll`/`timerfd`/`signalfd`/`Netlink` | Linux      | [ ]  |                     |
| Day 16    | Valgrind/`strace`/`perf` 剖析与简历包装      | Linux      | [ ]  |                     |
| Day 17~21 | 阶段二：真实内核驱动替换与全栈打通           | Linux/QEMU | [ ]  | 学完驱动后开启      |
