# LeakCheck

`LeakCheck` 是一个 Linux 上面向 C/C++ 程序的内存泄漏检测组件。当前核心实现基于 C++17，并保留 C 兼容 API。它通过拦截常见内存分配函数，在进程退出时输出结构化泄漏报告，帮助你快速定位“谁申请了内存、哪块内存没有被释放、泄漏大概来自哪条调用链”。

这个仓库包含两部分：

- 一个可复用的共享库 `libleakcheck.so`
- 一个演示程序 `main.cpp`

## 特性

- 拦截 `malloc`、`calloc`、`realloc`、`reallocarray`、`free`
- 额外跟踪 `posix_memalign`、`aligned_alloc`、`memalign`、`valloc`、`pvalloc`
- 跟踪 `strdup`、`strndup`
- 支持 C++ 的 `operator new`、`operator new[]`、`operator delete`、`operator delete[]`
- 使用线程局部递归保护，避免在 hook 内部再次陷入自身
- 使用 `mmap` 管理内部元数据，尽量减少对被测进程分配路径的干扰
- 退出时自动打印泄漏摘要和调用栈
- 支持导出独立 HTML 可视化报告，包含生命周期时间线、模块归因和泄漏关系图
- 可视化报告默认保留全部 live allocation，并有界保留最近释放的一批生命周期，避免检测器自身无限增内存
- 提供 `leakcheck_reset()`，允许你在应用初始化完成后建立“新基线”

## 项目结构

```text
.
├── include/leakcheck.h
├── src/leakcheck.cpp
├── src/leakcheck_state.cpp
├── src/leakcheck_state_init.cpp
├── src/leakcheck_state_tracking.cpp
├── src/leakcheck_report_text.cpp
├── src/leakcheck_report_visual.cpp
├── src/leakcheck_hooks.cpp
├── src/leakcheck_internal.h
├── main.cpp
├── tests/smoke.sh
├── Makefile
└── LICENSE
```

## 快速开始

### 1. 编译

```bash
make
```

会生成：

- `libleakcheck.so`
- `demo`

### 2. 运行演示

```bash
make run
```

`main.cpp` 会故意泄漏一块内存，所以退出时你会看到类似下面的输出，并且会在项目根目录生成 `leakcheck-demo.html`：

```text
========== LeakCheck Report ==========
Active allocations: 1
Active bytes      : 53
Total allocations : 3
Total frees       : 2
Requested bytes   : 133
Freed bytes       : 80
Leak summary      : 1 leaked allocation(s)

[#3] ptr=0x... size=53 api=malloc tid=...
      0x...  ./demo (main+0x..., module+0x...)
      ...
======================================
```

打开 `leakcheck-demo.html` 后，可以直接看到：

- Allocation timeline：按生命周期持续时间展示每次分配
- Module attribution：把仍然存活的泄漏按模块聚合
- Leak ownership graph：把“大块泄漏”连接到对应模块，便于做归因

## 如何接入你的程序

### 方式一：直接链接

```bash
g++ -std=c++17 -Wall -Wextra -O2 -g -Iinclude your_app.cpp -L. -Wl,-rpath,'$ORIGIN' -lleakcheck -ldl -pthread -o your_app
```

### 方式二：使用 `LD_PRELOAD`

如果你不想改动业务程序，也可以先编译出 `libleakcheck.so`，再在运行时注入：

```bash
LD_PRELOAD=./libleakcheck.so ./your_app
```

## 公开 API

头文件见 `include/leakcheck.h`。

- `leakcheck_report()`
  立即输出当前泄漏报告
- `leakcheck_reset()`
  清空当前跟踪状态，把当前时刻作为新的统计起点
- `leakcheck_active_allocations()`
  返回当前活动分配数量
- `leakcheck_active_bytes()`
  返回当前活动字节数
- `leakcheck_write_visual_report(const char *path)`
  立即写出一份独立 HTML 报告

## 环境变量

- `LEAKCHECK_AUTO_REPORT=0`
  关闭进程退出时的自动报告
- `LEAKCHECK_ABORT_ON_LEAK=1`
  发现泄漏时在报告后调用 `abort()`
- `LEAKCHECK_REPORT_PATH=/tmp/leaks.txt`
  把报告写到指定文件
- `LEAKCHECK_VISUAL_REPORT_PATH=/tmp/leaks.html`
  在进程退出时额外写出一份 HTML 可视化报告
- `LEAKCHECK_MAX_COMPLETED_HISTORY=256`
  可视化报告最多保留多少条“已释放”的历史生命周期；live allocation 始终保留
- `LEAKCHECK_MAX_FRAMES=12`
  每个泄漏条目最多输出多少层栈帧，最大 16

## 设计说明

和“按地址创建临时文件”的教学实现相比，这个版本更适合作为真正的开源组件：

- 不依赖 `./mem` 目录
- 不会因为 `fprintf`、`printf` 等路径中的隐式分配而轻易递归崩溃
- 不是只记录一条返回地址，而是保存一小段调用栈
- 不需要手工检查目录残留文件，退出时会自动汇总
- 提供了基线重置 API，更适合实际项目接入

## 局限性

- 目前面向 Linux/glibc，其他 libc 或非 ELF 平台未做适配
- 报告默认显示符号名和模块偏移；若想映射到精确源码行号，建议结合 `addr2line` 或调试符号一起使用
- 极早期的动态加载器分配不会被完整跟踪，这也是为什么项目提供了 `leakcheck_reset()` 作为实战入口

## 测试

```bash
make test
```

## License

This project is licensed under the MIT License. See [LICENSE](LICENSE) for details.
