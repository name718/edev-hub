# `edev-hub`：面向驱动开发路线的 Linux 应用层综合项目方案

> **适用背景**：刚学完 Linux 应用层开发，后续将转向 **Linux 内核与设备驱动开发**。  
> **开发环境**：公司电脑为 **macOS**（无开发板、不可远程连接 Linux、不可安装 Docker / OrbStack），采用 **方案 C（原生 macOS + PAL 跨平台抽象层）**，80%+ 核心模块可直接在 macOS 编译、运行和单元测试，后续在 Linux 环境补齐专属后端并无缝对接真实内核驱动。
>
> **配套详细文档导航**：
>
> - 项目总方案（本文件）：[edev-hub-project-plan.md](./edev-hub-project-plan.md)
> - 环境搭建与调试手册（**开工前必看**）：[edev-hub-env-setup.md](./edev-hub-env-setup.md)
> - 每日详细开发计划（每天 4 小时实操版）：[edev-hub-dev-schedule.md](./edev-hub-dev-schedule.md)

---

## 一、项目定位与设计目标

**项目名称**：`edev-hub`（Embedded Device Hub / 嵌入式设备管理与高速数据采集框架）

**核心目标**：

1. **应用层知识点全覆盖**：文件 I/O、`mmap` 共享内存、无锁环形队列、多进程守护（Watchdog）、信号处理、多线程与异步双缓冲日志、I/O 多路复用（Reactor）、Unix Domain Socket 控制面、TCP 二进制协议（粘包/拆包/CRC/心跳）。
2. **强绑定未来驱动开发**：纯 **C11** 实现，采用类似 Linux 内核面向对象风格（结构体 + 函数指针操作集 `struct dev_ops`），应用层核心接口与驱动 `file_operations` 一一对应。
3. **两阶段平滑演进**：
   - **阶段一（应用层）**：对接 `shm_open` + `mmap` 模拟设备后端，项目即可独立完整运行、压测并写进简历。
   - **阶段二（驱动层）**：学完内核驱动后，将模拟后端无缝替换为自定义字符设备 / Platform / I2C 驱动，升级为“内核驱动 + 中间件 + 远程监控”全栈项目。
4. **原生 macOS 友好**：通过极薄的 PAL（Platform Abstraction Layer）隔离操作系统差异，在公司 macOS 上仅靠自带 `clang` + `make` + AddressSanitizer 即可全流程开发与测试。

---

## 二、整体架构与“应用层 → 驱动层”映射

```text
                [ 远程监控端 / 压测客户端 ]   [ 本地 CLI 管理工具 (edev_ctl) ]
                           │ TCP                      │ Unix Domain Socket
                           ▼                          ▼
┌─────────────────────────────────────────────────────────────────────────┐
│                       edev-hub 守护框架 (Watchdog 拉起)                   │
│  ┌───────────────────────────────────────────────────────────────────┐  │
│  │  PAL 统一事件循环 (macOS: kqueue / Linux: epoll ET):                │  │
│  │   • 设备数据就绪事件   • 热插拔事件(Linux Netlink)   • TCP / UDS    │  │
│  │   • 定时器(心跳/采样)  • 信号事件(热重载/优雅退出)   • 跨线程唤醒   │  │
│  └──────────────┬──────────────────────────────────┬─────────────────┘  │
│                 │ mmap 共享内存 + 无锁 RingBuffer    │ 异步双缓冲日志      │
│                 ▼                                  ▼                    │
│  ┌──────────────────────────────┐      ┌─────────────────────────────┐  │
│  │    HAL 设备抽象层 (dev_ops)   │      │   本地持久化 / 断网续传缓存    │  │
│  └──────┬───────────────┬───────┘      └─────────────────────────────┘  │
└─────────┼───────────────┼───────────────────────────────────────────────┘
          │               │
    [阶段一：现在]    [阶段二：学完驱动后直接替换]
          ▼               ▼
   模拟传感器进程      自定义 Linux 字符/Platform/I2C 驱动
  (shm+mmap+通知)     (ioctl + poll + mmap + sysfs + uevent)
```

### 应用层模块与内核驱动能力对照表

| 应用层模块（阶段一）                               | 覆盖的核心知识点                                  | 阶段二驱动开发直接对应                            |
| :------------------------------------------------- | :------------------------------------------------ | :------------------------------------------------ |
| **HAL 硬件抽象层** (`struct dev_ops`)              | 函数指针多态、文件 I/O、非阻塞读写                | 驱动 `struct file_operations`                     |
| **高速零拷贝通道** (`ringbuf` + `shm_open`/`mmap`) | C11 `<stdatomic.h>` 内存序、SPSC 无锁队列、零拷贝 | 驱动 `.mmap`、DMA RingBuffer、`kfifo`、`smp_mb()` |
| **PAL 统一事件循环** (`kqueue` / `epoll`)          | 非阻塞 I/O、ET 模式、定时器、信号、事件唤醒       | 驱动 `.poll` + `wait_queue` 等待队列唤醒          |
| **热插拔监控** (`Netlink` + `/sys`)                | `NETLINK_KOBJECT_UEVENT`、解析 `sysfs` 属性       | `device_create`、`kobject_uevent`、`sysfs` 节点   |
| **控制面与数据面分离** (UDS + TCP 协议)            | 二进制序列化、大小端字节序、CRC16、状态机拆包     | 工业级驱动守护进程标配架构                        |
| **工程可靠性** (Watchdog + 异步日志)               | 守护进程、子进程拉起、双缓冲刷盘、优雅退出        | 嵌入式产品级稳定性与故障排查能力                  |

---

## 三、方案 C 开发环境策略（macOS ↔ Linux）

> **详细操作命令、ASan/`leaks`/`lldb` 速查及 macOS 6 大避坑指南见**：[edev-hub-env-setup.md](./edev-hub-env-setup.md)

### 1. 工具依赖（零额外软件安装）

- 仅需 macOS 自带命令行工具（Xcode Command Line Tools）：`clang`、`make`、`lldb`。
- 内存与未定义行为检测：直接开启编译器自带 Sanitizer：
  ```makefile
  CFLAGS += -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined
  ```
- 如果公司未禁用 `brew`（Homebrew，macOS 终端包管理器），后期可选装 `cmake`、`qemu` 等纯命令行工具；未安装完全不影响阶段一开发。

### 2. PAL 平台差异对照与抽象

| 能力                | macOS 后端 (`pal_kqueue.c`)        | Linux 后端 (`pal_epoll.c`)                        |
| :------------------ | :--------------------------------- | :------------------------------------------------ |
| **I/O 多路复用**    | `kqueue` / `kevent`                | `epoll_create1` / `epoll_wait`（ET 模式）         |
| **定时器**          | `EVFILT_TIMER`                     | `timerfd_create` 纳入 `epoll`                     |
| **跨线程/进程唤醒** | 非阻塞 `pipe`（self-pipe）         | `eventfd` 纳入 `epoll`                            |
| **异步信号处理**    | `EVFILT_SIGNAL`（或 self-pipe）    | `signalfd` 纳入 `epoll`                           |
| **设备热插拔监听**  | 本地模拟桩（`pal_hotplug_stub.c`） | `NETLINK_KOBJECT_UEVENT`（`pal_hotplug_linux.c`） |

> **面试加分点**：主动对比 `kqueue` 与 `epoll` 在事件注册、边缘触发与定时器集成上的设计差异。

---

## 四、推荐工程目录结构

```text
edev-hub/
├── Makefile                    # 自动识别 Darwin(macOS) / Linux，自动选择 PAL 后端
├── include/
│   ├── edev_common.h           # 公共错误码与工具宏
│   ├── edev_ringbuf.h          # SPSC 无锁环形队列接口
│   ├── edev_log.h              # 双缓冲异步日志接口
│   ├── edev_proto.h            # 二进制通信协议帧与解析状态机接口
│   ├── edev_pal.h              # 平台抽象层接口（事件循环/定时器/信号/唤醒）
│   └── edev_hal.h              # 硬件抽象层接口（struct edev_ops）
├── src/
│   ├── core/                   # 100% 跨 POSIX 核心代码（macOS 直接运行）
│   │   ├── ringbuf.c           # 无锁环形缓冲
│   │   ├── async_log.c         # 双缓冲异步日志（pthread + 条件变量）
│   │   ├── proto.c             # 编解码 + 粘包/半包状态机 + CRC16
│   │   ├── store.c             # 断网本地环形缓存与限速补传
│   │   ├── watchdog.c          # 守护进程 + 子进程异常崩溃重启 + 信号优雅退出
│   │   ├── ctl_server.c        # Unix Domain Socket 控制面服务端
│   │   ├── net_server.c        # TCP 非阻塞数据上报 + 心跳超时踢出
│   │   └── main.c              # 主入口与模块装配
│   ├── pal/                    # 极薄平台适配层（每个文件 ~150 行）
│   │   ├── pal_kqueue.c        # macOS 后端
│   │   ├── pal_epoll.c         # Linux 后端
│   │   ├── pal_hotplug_stub.c  # macOS 热插拔模拟桩
│   │   └── pal_hotplug_linux.c # Linux Netlink 热插拔监听
│   └── hal/                    # 硬件抽象层实现
│       ├── dev_sim_shm.c       # 阶段一：shm_open + mmap 模拟设备后端
│       └── dev_chardev.c       # 阶段二：真实 Linux 驱动对接（open/ioctl/poll/mmap）
├── tools/
│   ├── edev_ctl.c              # 本地 CLI 控制工具（通过 UDS 查询状态/修改采样率/调日志级别）
│   ├── sim_sensor.c            # 独立模拟设备进程（定时往共享内存写入模拟采样帧）
│   └── mock_cloud.c            # 远程监控与心跳/慢读压测客户端
└── tests/                      # 独立单元测试（每完成一个模块即可 `make test` 验证）
    ├── test_smoke.c            # 编译与 ASan 烟雾测试
    ├── test_ringbuf.c          # 多线程 SPSC 数据一致性与伪共享对比压测
    ├── test_proto.c            # 粘包/半包/脏数据重同步/CRC 损坏边界测试
    ├── test_async_log.c        # 高并发日志写入性能与刷盘完整性测试
    └── test_pal.c              # 事件循环 IO/定时器/信号/唤醒综合测试
```

---

## 五、核心模块设计要点

### 1. SPSC 无锁环形队列 (`edev_ringbuf`)

- 容量强制为 **2 的幂次**，使用位运算 `idx & (cap - 1)` 代替取模。
- 读写指针采用 `atomic_size_t` 并做 64 字节缓存行对齐（`_Alignas(64)`），利用 `memory_order_acquire` / `memory_order_release` 保证跨线程可见性与防止指令重排（直接对标 Linux 内核 `kfifo` 与内存屏障原理）。
- 支持定长帧或字节流读写，支持直接放置在 `mmap` 共享内存中供跨进程零拷贝通信。

### 2. 自定义二进制协议 (`edev_proto`)

- 帧格式建议：
  `[Magic: 2B (0xED01)] [Version: 1B] [Type: 1B] [Seq: 4B] [Length: 2B] [Payload: N B] [CRC16: 2B]`
- 所有多字节整数字段统一转**网络字节序（大端）**，避免结构体对齐和大小端兼容性问题。
- 解析器实现为**显式状态机**，能正确处理单字节到达（极端半包）、多帧合并（粘包）、中间掺杂噪声字节（丢弃并重新对齐 Magic）以及 CRC 校验失败。

### 3. 双缓冲异步日志 (`edev_log`)

- 前端业务线程仅向当前活跃缓冲区 `memcpy` 格式化后的日志，不直接触发磁盘 `write` 系统调用。
- 后端独立落盘线程通过条件变量唤醒（缓冲区满或定时触发，如 1s），交换前后台缓冲区后批量写入文件。
- 支持运行时通过 `edev_ctl` 动态调整日志级别（`DEBUG / INFO / WARN / ERROR`），进程优雅退出时确保残留日志全部刷盘。

### 4. 硬件抽象层 (`edev_hal`)

仿照内核 `file_operations` 抽象设备操作集：

```c
typedef struct {
    const char *name;
    int     (*open)(edev_device_t *dev, const char *uri);
    int     (*close)(edev_device_t *dev);
    ssize_t (*read_sample)(edev_device_t *dev, edev_sample_t *out, size_t max_cnt);
    int     (*ioctl)(edev_device_t *dev, unsigned long cmd, void *arg);
    int     (*get_poll_fd)(edev_device_t *dev);
} edev_ops_t;
```

- **阶段一**：`dev_sim_shm.c` 实现该接口，通过 `shm_open` + `mmap` 读取 `sim_sensor` 写入的无锁环形队列。
- **阶段二**：新增 `dev_chardev.c` 对接真实 `/dev/edev0` 字符设备，核心业务代码零改动。

---

## 六、分阶段开发路线总览

> **按天拆分的 4 小时详细实操步骤、接口原型、测试用例与知识点见**：[edev-hub-dev-schedule.md](./edev-hub-dev-schedule.md)

- **Week 1（Day 1 ~ 5，macOS）**：环境校验 + `Makefile` + SPSC 无锁环形队列（含伪共享压测）+ 二进制协议与粘包/半包状态机
- **Week 2（Day 6 ~ 10，macOS）**：双缓冲异步日志 + PAL `kqueue` 统一事件源 + HAL 抽象层与共享内存模拟传感器联调
- **Week 3（Day 11 ~ 14，macOS）**：UDS 本地控制面 `edev_ctl` + 非阻塞 TCP 上报与心跳 + 断网环形落盘补传 + Watchdog 全链路收官
- **Week 4（Day 15 ~ 16，Linux）**：补齐 `epoll`/`timerfd`/`signalfd`/`eventfd`/`Netlink` + `Valgrind`/`strace`/`perf` 压测与简历量化报告
- **阶段二（Day 17 ~ 21，Linux / QEMU）**：学完内核驱动后编写字符设备驱动（`ioctl`/`hrtimer`/`poll`/`mmap`/`sysfs`/`uevent`），零改动替换 HAL 后端

---

## 七、面试亮点与量化验证清单

简历与面试不要只罗列“用了 epoll、多线程”，重点准备以下 **4 项硬核实证**：

1. **零拷贝与系统调用对比**：使用 `strace -c` 对比“传统 `read/write`”与“`mmap` 共享内存 + 无锁队列”在同等吞吐下的系统调用次数与耗时差异。
2. **内存与资源零泄漏证明**：macOS 阶段通过 **ASan + `leaks`**、Linux 阶段通过 **Valgrind** 扫描，长稳运行期间通过 `lsof -p <pid>` 验证无 FD 泄漏、RSS 内存曲线平稳。
3. **性能优化闭环（`perf` + 微基准）**：记录“缓存行对齐消除伪共享”“同步日志改双缓冲异步日志”以及 `perf` 热点分析优化前后的实测对比数据。
4. **故障自愈演练**：演示手动 `kill -9` 或触发段错误后，Watchdog 退避自动拉起子进程、断网本地环形缓存并在恢复后自动限速补传。
