# CEF Renderer Stress Harness

这是一个面向 Win32 x86 CEF 的 renderer 压力测试程序。它直接加载目标 CEF 运行时，在受控窗口中持续制造 JavaScript 堆、NativeContext、DOM、Blink 对象、渲染任务、worker、ArrayBuffer 和内存页生命周期压力，用于观察 renderer 在长时间运行、重载和资源切换下的稳定性。

项目不是功能示例，也不是性能基准。默认场景偏向高负载、频繁分配释放和进程生命周期变化，适合做回归压测、Crashpad 样本采集和稳定性验证。

## 设计思路

程序把浏览器宿主、页面负载和运行控制集中在一个小型 C 程序中：

- 通过 `libcef.dll` 的 C API 创建普通 CEF 子进程和浏览器窗口。
- 从 `dist/web/index.html` 加载压力页面。
- C 宿主负责窗口、计时、renderer 恢复、可选重导航和退出控制。
- JavaScript 负责创建对象图、iframe realm、DOM 节点、worker、Canvas/WebGL 和 ArrayBuffer。
- `per-context-loop` 在同一个 renderer 内重复创建和释放上下文，避免每次压力循环都依赖进程重启。
- `process-fanout` 启动多个隔离上下文，并在固定生命周期后由父页面销毁、重建它们；子页面同时执行对象分配、GC、网络请求和存储操作。
- 可选的原生 code-page churn 线程会持续执行小型代码页，并在相邻页之间切换内存保护，用于覆盖可执行内存执行与保护属性频繁变化的场景。

## 压力模型

页面支持多种模式：

| 模式 | 主要压力 |
| --- | --- |
| `basic` | 基础窗口和页面加载 |
| `dom` | DOM 节点创建、更新和销毁 |
| `compositor` | 样式变化、布局和合成帧 |
| `canvas` | Canvas 2D 绘制 |
| `webgl` | WebGL 上下文和绘制 |
| `workers` | Web Worker、消息和 Wasm 编译 |
| `rss` | 页面对象与保留内存 |
| `rss-reload` | 保留内存下的页面重载 |
| `rss-reload-renderer` | renderer 重载与持续资源占用 |
| `heap-reload` | 大规模 JS 对象图与重载 |
| `per-context-reload` | 多 iframe NativeContext、GC 和整页重载 |
| `per-context-loop` | 同一 renderer 内多轮 context 创建、碎片化和释放 |
| `process-fanout` | 多 renderer 并行启动、网络/存储活动、GC 和上下文重建 |
| `reload` | 高频页面重载 |
| `restart` | 浏览器窗口重建和 renderer 恢复 |
| `all` | 组合运行多种页面压力 |

`per-context-loop` 是主要的长跑模式。每轮会建立多个 iframe realm，填充对象图，创建 Blink-backed 字符串，触发 minor/full GC，随后销毁上下文和缓冲区并继续下一轮。这样可以覆盖 allocator 页复用、renderer 长期存活和后台 GC 任务重叠。

`process-fanout` 面向启动阶段和多进程并发场景。父页面创建多个沙箱 iframe，每个 iframe 独立分配对象和 ArrayBuffer、触发 GC、访问 localStorage，并持续发起快速失败的网络请求。达到生命周期后会创建全新的 iframe，而不是在沙箱内调用 `location.reload()`，从而让 CEF 实际经历 renderer 启停和资源重建。

## 构建

依赖：

- 32 位 MinGW GCC，例如 `i686-w64-mingw32-gcc`
- 一套可用的 Win32 x86 CEF 运行时

默认从下面的目录读取 CEF：

```text
/home/zqz/opt/cef/dingding/DingDing/main/current/plugins/dtwebview
```

也可以显式指定：

```bash
CEF_RUNTIME=/path/to/cef ./scripts/build.sh
```

构建结果位于 `dist/`：

```text
dist/cef-renderer-stress.exe
dist/libcef.dll
dist/web/index.html
dist/locales/
```

`build.sh` 会把 CEF DLL、资源包、ICU 数据、snapshot、locale 和页面文件复制到同一个运行目录。

## 运行

本地运行需要一个能够加载 Win32 x86 CEF 的 Wine 环境：

```bash
WINE=/path/to/wine ./scripts/run-stress.sh
```

`scripts/run-wine.sh` 是同一入口的别名。

默认参数：

```text
MODE=per-context-loop
RSS_MB=640
OBJECTS=1000
CONTEXTS=3
DURATION=75
```

可直接覆盖环境变量：

```bash
MODE=per-context-loop \
RSS_MB=768 \
OBJECTS=5000 \
CONTEXTS=8 \
DURATION=300 \
WINE=/path/to/wine \
./scripts/run-stress.sh
```

### 主要环境变量

| 变量 | 说明 |
| --- | --- |
| `WINE` | Wine 可执行文件 |
| `DEMO_EXE` | 被测 exe 路径 |
| `MODE` | 页面压力模式 |
| `RSS_MB` | 页面保留的 ArrayBuffer 高水位 |
| `OBJECTS` | 每个 realm 的对象数量 |
| `CONTEXTS` | iframe/realm 数量 |
| `PAD` | 建图前保留的 padding 对象数 |
| `DURATION` | 自动退出前的秒数，`0` 表示不限时 |
| `NAVIGATION_MS` | 重载类模式的原生导航间隔 |
| `JS_FLAGS` | 传给 renderer 的 V8 flags |
| `CEF_CODE_PAGE_CHURN` | 是否启用原生代码页保护压力，默认 `1` |
| `CEF_CODE_PAGE_CHURN_DELAY_MS` | renderer 启动后延迟多久开始页压力，默认 `15000` |
| `CEF_CODE_PAGE_CHURN_INTERVAL_MS` | 每次保护切换之间的间隔，默认 `1` |

其余 Chromium 参数可以通过脚本追加，例如：

```bash
./scripts/run-stress.sh --disable-gpu --no-sandbox
```

需要覆盖多个完整启动周期时，可以重复启动应用进程：

```bash
CYCLES=6 \
CYCLE_DURATION=20 \
MODE=process-fanout \
CONTEXTS=6 \
NAVIGATION_MS=12000 \
./scripts/run-cycles.sh --site-per-process --disable-gpu --no-sandbox
```

`STOP_ON_FAILURE=1` 可在某个周期返回非零状态后立即停止；默认会继续执行剩余周期并保留最终失败状态。

## 命令行参数

exe 自身还支持：

```text
--mode=NAME
--rss-mb=N
--objects=N
--contexts=N
--pad=N
--duration=N
--navigation-ms=N
--restart-ms=N
--iterations=N
--js-flags=FLAGS
--remote-debugging-port=N
--url=URL
--single-process
--disable-gpu
--help
```

## Crashpad 输出

应用启用了 CEF Crashpad。dump 通常位于应用 profile 的：

```text
CEFRendererStress/User Data/Crashpad/reports/
```

查找指定的 Wine prefix：

```bash
WINEPREFIX=/path/to/prefix ./scripts/find-dumps.sh
```

崩溃样本可能包含进程内存、页面内容和本地路径。分享或归档前应按实际安全要求处理。

## 适用范围

这个项目用于施加可控的 CEF renderer 压力，不试图模拟某个具体业务页面。实际测试时可以根据目标场景调整对象规模、context 数量、保留内存、运行时间、重载间隔和 JS flags，以获得可重复的测试配置。
