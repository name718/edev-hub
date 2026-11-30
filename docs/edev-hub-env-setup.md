# `edev-hub` 开发环境搭建与调试工具手册（macOS → Linux → 内核驱动）

> **目标**：解决“公司电脑为受限 macOS（不能装 Docker / OrbStack、不能连远程 Linux、无开发板）”下的全流程开发、调试与内存检测问题，并给出后期切换 Linux 环境与内核驱动环境的完整命令清单。
>
> **文档导航**：
> - 项目总方案：[edev-hub-project-plan.md](./edev-hub-project-plan.md)
> - 每日开发计划：[edev-hub-dev-schedule.md](./edev-hub-dev-schedule.md)
> - 环境搭建手册（本文件）：[edev-hub-env-setup.md](./edev-hub-env-setup.md)

---

## 一、阶段一（公司原生 macOS）零权限环境搭建

原生 macOS 开发 `edev-hub` 的前 14 天，**只需要系统自带的 Xcode Command Line Tools（含 `clang`、`make`、`lldb`、`git`）**，无需 Docker、虚拟机或管理员额外安装第三方重型软件。

### 1.1 检查本机工具链（终端复制执行）

打开终端（Terminal / iTerm2），逐条检查：

```bash
# 1. 查看系统与芯片架构（arm64 为 Apple Silicon，x86_64 为 Intel）
uname -a && uname -m

# 2. 检查编译器、构建工具、调试器、Git
clang --version
make --version
lldb --version
git --version

# 3. 检查是否已有 Homebrew（有最好，没有完全不影响前 14 天）
which brew || echo "未安装 Homebrew（无影响）"
```

**如果提示缺少 `clang` / `make`**：
```bash
xcode-select --install
```
会弹出系统官方安装框安装命令行工具（约 1~2 分钟）。如果公司限制连 Apple 服务器，可向 IT 申请安装 Xcode Command Line Tools，或检查 `/Library/Developer/CommandLineTools/usr/bin` 是否已预装。

---

### 1.2 验证 C11 + ASan + UBSan 可用性（必做！）

macOS 不能直接装 Valgrind，但苹果自带的 `clang` **原生内置 AddressSanitizer（内存越界/释放后使用检测）和 UndefinedBehaviorSanitizer（整数溢出/空指针/未对齐检测）**，速度比 Valgrind 快 10 倍。

执行下面命令做一个 10 秒烟雾测试：

```bash
mkdir -p /tmp/edev_env_check && cd /tmp/edev_env_check

cat << 'EOF' > check.c
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>

int main(void) {
    atomic_int counter = 0;
    atomic_fetch_add(&counter, 1);
    int *p = malloc(sizeof(int) * 4);
    p[0] = 42;
    printf("C11 + atomic + ASan OK! counter=%d p[0]=%d\n",
           atomic_load(&counter), p[0]);
    free(p);
    return 0;
}
EOF

clang -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -pthread check.c -o check
./check
```

预期输出：
```text
C11 + atomic + ASan OK! counter=1 p[0]=42
```

再验证一次**越界能否被精准捕获**（故意把 `p[0]` 改成 `p[4]`）：
```bash
sed -i '' 's/p\[0\] = 42/p[4] = 42/' check.c
clang -std=c11 -g -O1 -fsanitize=address check.c -o check && ./check
```
看到红色的 `ERROR: AddressSanitizer: heap-buffer-overflow` 并指出具体行号，说明你的内存体检防线已就绪！清理临时目录：`rm -rf /tmp/edev_env_check`。

---

### 1.3 macOS 内存泄漏检测（替代 Linux Valgrind）

> 注意：macOS 上的 ASan 默认关闭了 LeakSanitizer（LSan），**查内存泄漏要用 macOS 原生神器 `leaks` 命令**！

```bash
# 方式一：程序运行结束时自动扫描全部未释放内存（最常用！）
MallocStackLogging=1 leaks --atExit -- ./build/test_ringbuf

# 方式二：对正在后台运行的守护进程做在线泄漏体检
leaks <pid>
```

> **提示**：使用 `leaks` 时需要编译一个**不带 `-fsanitize=address` 的调试版本**（否则 `leaks` 会和 ASan 内存分配器冲突）。建议在 `Makefile` 里提供两个 target：
> - `make test`（带 ASan + UBSan，查越界/UAF/未定义行为）
> - `make test-leaks`（不带 ASan，配合 `leaks --atExit` 查内存泄漏）

---

### 1.4 macOS 调试器 `lldb` 速查表（替代 Linux `gdb`）

macOS 上没有原生 `gdb`（签名受限），直接使用自带的 **`lldb`**，命令几乎和 `gdb` 一一对应：

| 操作 | `gdb` (Linux) | `lldb` (macOS) |
| :--- | :--- | :--- |
| 启动调试 | `gdb ./app` | `lldb ./app` |
| 带参数运行 | `run --port 9000` | `r --port 9000` |
| 按函数/行下断点 | `b ringbuf.c:45` | `b ringbuf.c:45` |
| 单步跳过 / 步入 | `n` / `s` | `n` / `s` |
| 继续运行 | `c` | `c` |
| 查看调用栈 | `bt` | `bt` |
| 查看所有线程栈 | `thread apply all bt` | `bt all` |
| 打印变量/结构体 | `p *rb` | `p *rb` 或 `frame variable` |
| 十六进制看内存 | `x/16xb buf` | `memory read -fx -s1 -c16 buf` |
| 附加到运行中进程 | `gdb -p <pid>` | `lldb -p <pid>` |

---

### 1.5 macOS 进程、FD 与网络排错命令速查

| 排错目标 | macOS 终端命令 |
| :--- | :--- |
| 查看进程当前打开的所有 FD（查 FD 泄漏） | `lsof -p <pid>` |
| 查看某个端口或 Unix Socket 被谁占用 | `lsof -i :9000` / `lsof /tmp/edev.sock` |
| 查看进程线程数、CPU、RSS 内存变化 | `top -pid <pid> -stats pid,th,cpu,mem,rsize` |
| 给进程发信号测试优雅退出/重载 | `kill -HUP <pid>` / `kill -TERM <pid>` |
| 模拟子进程崩溃测试 Watchdog 拉起 | `kill -SEGV <worker_pid>` 或 `kill -9 <worker_pid>` |

---

### 1.6 Git 与编辑器推荐配置

```bash
# 防止中文文件名在 git status 中显示为八进制转义乱码
git config --global core.quotepath false

# 建议统一使用 LF 换行符（避免跨系统污染）
git config --global core.autocrlf input
```

**VS Code 推荐插件（如果使用 VS Code）**：
- `clangd`（代码跳转、实时静态分析远优于默认 C/C++ 插件）
- `CodeLLDB`（图形化单步调试 macOS C 程序）
- 项目根目录放一个 `.clangd` 文件即可让 `clangd` 识别头文件目录：
  ```yaml
  CompileFlags:
    Add: [-std=c11, -Iinclude, -Wall, -Wextra]
  ```

---

## 二、macOS 写 Linux C 程序的 6 个经典坑（必看避雷！）

在公司 macOS 写代码时，以下差异如果不提前知道，很容易卡半天：

1. **`shm_open` 名字长度限制（最大 pitfall！）**
   - Linux 下 `/dev/shm` 名字可以很长；**macOS 严格限制 `shm_open` 名称长度 ≤ 31 字符（含开头的 `/`）**，超长会直接返回 `ENAMETOOLONG`！
   - **规范**：统一命名为短名称，如 `"/edev_shm_0"`（11 字符）。
   - 另外 macOS 下 `shm_open` 不会在 `/dev/shm` 生成可见文件，程序异常退出后如果共享内存残留，可在 `sim_sensor` 启动时先调用一次 `shm_unlink(SHM_NAME)` 清理旧对象。
2. **`sem_init()` 未实现**
   - macOS 不支持无名信号量 `sem_init()`（调用会直接返回 `-1` 且 `errno = ENOSYS`）。
   - **规避**：本项目的 SPSC 无锁队列使用 C11 `<stdatomic.h>`，异步日志使用 `pthread_mutex_t` + `pthread_cond_t`，均在 macOS / Linux 完全兼容。
3. **`MSG_NOSIGNAL` vs `SO_NOSIGPIPE`**
   - Linux 下 `send()` 可传 `MSG_NOSIGNAL` 防止对端关闭触发 `SIGPIPE`；macOS 早期版本没有该宏，但支持 `setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, ...)`。
   - **最通用解法**：在 `main()` 启动时直接调用 `signal(SIGPIPE, SIG_IGN);`，macOS 和 Linux 100% 一致生效！
4. **`accept4()` / `pipe2()` 不存在**
   - Linux 专属的一次性设置 `O_NONBLOCK | FD_CLOEXEC` 接口在 macOS 上没有。
   - **规避**：在 PAL 层封装统一的 `pal_set_nonblock_cloexec(int fd)`，内部用标准 `fcntl(fd, F_GETFL/F_SETFL, O_NONBLOCK)` 和 `fcntl(fd, F_SETFD, FD_CLOEXEC)` 实现。
5. **macOS 上 `kqueue` 的 `EVFILT_SIGNAL` 与 `sigprocmask`**
   - 注册 `EVFILT_SIGNAL` 前必须先用 `sigprocmask(SIG_BLOCK, ...)` 或 `signal(sig, SIG_IGN)` 屏蔽默认行为，否则进程会在 `kevent` 收到前先被默认信号杀掉。
6. **endian 头文件差异**
   - Linux 用 `<endian.h>`（`htobe32`），macOS 用 `<libkern/OSByteOrder.h>`。
   - **最优雅规避**：Day 4 协议模块直接用纯 C 位移写 `put_be16/32`、`get_be16/32`（几行代码，零平台依赖、零结构体对齐风险）。

---

## 三、阶段一收尾（Day 15 ~ Day 16）Linux 环境搭建

> 适用场景：在家里的个人电脑（Ubuntu 虚拟机 / WSL2 / OrbStack / 云服务器）补齐 `pal_epoll.c`、`pal_hotplug_linux.c` 并跑完整性能分析。

### 3.1 Ubuntu 一键安装开发与剖析工具链

```bash
sudo apt update
sudo apt install -y \
    build-essential \
    gcc clang make gdb \
    valgrind strace lsof net-tools iproute2 \
    linux-tools-common linux-tools-generic "linux-tools-$(uname -r)"
```

### 3.2 Linux 下验证与剖析常用命令模板

```bash
# 1. 编译运行全套单测（Makefile 自动识别 Linux，编入 pal_epoll.c）
make clean && make test

# 2. Valgrind 内存 + FD 零泄漏体检（编译不带 ASan 的版本）
make clean && make ASAN=0
valgrind --leak-check=full --show-leak-kinds=all --track-fds=yes ./build/test_async_log

# 3. strace 统计系统调用次数与耗时占比（对比零拷贝 vs 普通读写）
strace -c -f ./build/edev-hub --config edev.conf

# 4. perf 采样 CPU 热点（需非容器环境或放开 perf_event_paranoid）
sudo sysctl -w kernel.perf_event_paranoid=-1
perf record -F 99 -g -- ./build/edev-hub
perf report --stdio
```

---

## 四、阶段二（内核驱动开发，Day 17 ~ Day 21）环境预备

> **无需买开发板**，两种低成本纯软件方案即可完整练习字符设备 / Platform / `ioctl` / `poll` / `mmap` / `sysfs` / `hrtimer` 中断模拟：

### 方案 1：直接在本地 Ubuntu 虚拟机编译加载 `.ko` 模块（上手最快）

```bash
# 安装当前内核对应的头文件（编译外部内核模块必须）
sudo apt install -y linux-headers-$(uname -r)

# 验证内核源码树构建路径是否存在
ls -la /lib/modules/$(uname -r)/build

# 加载、查看日志、卸载驱动的标准流程
sudo insmod edev_drv.ko
dmesg | tail -n 20
ls -l /dev/edev0
sudo rmmod edev_drv
```

### 方案 2：QEMU 跑自编译 Linux 内核 + GDB 源码级单步调试（进阶推荐）

适合后期深入理解内核调度、等待队列、页表映射与驱动崩溃排查：
```bash
sudo apt install -y qemu-system-x86 qemu-system-arm \
    flex bison libssl-dev libelf-dev bc dwarves
```
配合 BusyBox 最小根文件系统启动 QEMU，加 `-s -S` 参数后直接用 `gdb vmlinux` + `target remote :1234` 单步跟进驱动的 `ioctl`/`poll`/`mmap` 源码。
