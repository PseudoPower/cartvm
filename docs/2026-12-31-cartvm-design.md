# cartvm 设计

> 状态：V1（解释器库）已实现，第 6–8 节尚未实现。日期：2026-12-31。
>
> 本文定义 RV32 解释器 cartvm，以及 CartOS 用它运行 `.cart` 应用时的内存布局、调用接口、文件格式和工具链。CartOS 一侧的约定以其 [架构设计](https://github.com/PseudoPower/cartos/blob/main/docs/design.md) 和 [宿主接口](https://github.com/PseudoPower/cartos/blob/main/core/include/cart_host.h) 为准。

## 1. 结论

| 问题 | 决定 |
|---|---|
| 指令集 | RV32IM，加压缩指令（C 扩展）。SDK 默认编成 RV32IMC |
| 执行方式 | 解释执行。宿主每次给一个指令上限，用完即停，下次从原处继续 |
| 内存 | 只读段和可写段两块固定地址，其余地址访问即故障 |
| 调用宿主 | `ecall`。沿用 CartOS 现有的 7 个 Guest 函数，应用源码不变 |
| 堆 | VM 不提供。需要的应用在自己的状态里划分 |
| 文件 | `.cart`：文件头、段表和若干段，分两次校验 |
| 编译器 | 首选 ESP GCC，以后在 CI 中加入 Clang |

### 1.1 代码放在哪里

| 仓库 | 内容 |
|---|---|
| `cartvm` | 解释器、指令测试、模糊测试。**不包含任何 CartOS 概念** |
| `cartos` | `rv32vm_runner` 适配层、`.cart` 加载器、应用 SDK、链接脚本和打包器 |

第 2–5 节描述 cartvm 库，第 6–9 节描述 CartOS 如何使用它。

### 1.2 不做什么

- 不模拟完整芯片：没有 CSR、中断、特权级、MMU、原子指令和浮点指令。
- 不支持多线程应用，也不支持运行时生成代码。
- 首版不做 JIT、预编译、调试器和热推送。

## 2. 为什么选 RV32

按对 CartOS 的重要程度排列：

| 要求 | 原因 |
|---|---|
| 可中断、可续跑 | Core 按拍驱动应用，预算用完须停在原地，下一拍继续 |
| 内存隔离 | SD 卡上的应用不能破坏宿主 |
| 一份文件跑所有平台 | ESP32-S3 是 Xtensa，ESP32-S31 是 RISC-V，桌面是 arm64 或 x86 |
| 复用 C 源码 | 现有应用和 `libweread` 都是 C，同一份源码还要能编成原生应用 |
| 速度 | 界面逻辑很轻，压力来自 WeRead 的协议解析 |
| RAM | 有 PSRAM，但应避免垃圾回收和运行时堆带来的不确定性 |
| Flash | 重要性较低。470 的单个程序槽为 4.375 MiB |

| 方案 | 引擎代码 | 评价 |
|---|---:|---|
| **RV32 解释器** | dessen 实测 1.3 KB，含压缩指令 2.1 KB | 执行现场只有寄存器和内存，天然可续跑。C 代码直接编译。代价是自己维护 VM 和工具链 |
| WAMR（WASM） | 约 56–59 KB | 标准成熟、语言多。指令上限到达后终止执行，文档和头文件中没有找到原地续跑的接口。放进独立任务可以绕开，但要多一份任务栈，并打破应用调用都在主线程的约定 |
| wasm3（WASM） | 约 124–166 KB（本文实测） | **最接近的备选**。当前版本支持计量，预算用完后可暂停并原地恢复，暂停点在循环回边和函数入口。工具链和 C 库成熟。代价见下文 |
| Lua、Berry、MicroQuickJS | 约 70–120 KB | 改文本即可运行，适合小工具。现有 C 代码须重写，并引入垃圾回收 |

除 wasm3 外，引擎大小取自 [dessen 的对比](https://github.com/Free-Ink/dessen/blob/master/docs/alternatives.md) 和 [WAMR 文档](https://github.com/bytecodealliance/wasm-micro-runtime)。编译条件不同，只用于比较量级。wasm3 为提交 `28ecb9a`，用 ESP GCC `-Os` 编成 RV32IMC 后按目标文件相加：默认配置 166 KB，关闭栈切换和快照后 124 KB，关闭后不能暂停恢复。

**在 wasm3 与 RV32 之间选择 RV32**，理由如下：

- 代码可以在 Flash 中原地执行。wasm3 先把函数编译成内部形式存入 RAM，再执行。
- 执行现场是固定大小的结构体，预算精确到每条指令。
- 实现小，便于完整审查和测试，也不依赖外部项目的演进。

wasm3 的优势是成熟的编译器和 C 库，执行也可能更快，但两者尚未在同一负载上比较。**V3 测速时应加入 wasm3 作为对照**。若 RV32 达不到 WeRead 的要求，而第 9.3 节的优化也不够，应重新评估这一选择。

### 2.1 与 dessen 的关系

本设计受 [dessen](https://github.com/Free-Ink/dessen) 启发，借鉴了极小的 VM 接口和 `ecall` 后可续跑的做法。主要差别如下：

| | dessen | cartvm |
|---|---|---|
| 内存 | 一整块可写内存，从地址 0 开始 | 只读段与可写段分开，地址 0 不可访问 |
| 代码位置 | 复制到 RAM | 可在 Flash 中原地执行 |
| 应用形态 | `main()` 主动等待事件 | 宿主调用 `on_event` |

截至本文日期，dessen 仓库没有许可证文件，GitHub 也未识别到许可证。**cartvm 必须独立编写，不得复制其代码**，除非作者另行授权。

## 3. 内存模型

```text
0x0000_0000  不映射              空指针访问立即报故障
0x1000_0000  只读段              代码、常量
0x2000_0000  可写段              栈 | 事件副本 | .data | .bss | 应用状态
```

cartvm 只认识“一个只读段和一个可写段”，地址和大小由使用者传入。上面的地址和可写段内部划分是 CartOS 的约定。

- 取指只能来自只读段。写只读段、从可写段取指均为故障。
- 一次读写必须完整落在同一段内，跨段或越界均为故障。长度检查不得因 32 位加法回绕而失效。
- 允许未对齐的读写，结果与逐字节访问一致。指令地址必须按 2 字节对齐，未启用压缩指令时按 4 字节对齐。
- 只支持小端宿主，编译时检查。

### 3.1 可写段的划分

| 顺序 | 内容 | 大小 |
|---:|---|---|
| 1 | 栈，从高地址向下增长 | `stack_bytes`，16 的倍数，默认 8 KiB |
| 2 | 事件副本 | 96 B，存放 92 B 的 `cart_event_t` |
| 3 | `.data` | 由文件中的初值复制 |
| 4 | `.bss` | 清零 |
| 5 | 应用状态 | `state_bytes`，16 字节对齐，清零 |

**栈放在最低处**，溢出时会越过可写段下界，立即触发故障，不会改坏其他数据。

清单中的 `ram_bytes` 是整个可写段的大小。**VM 不提供系统堆**：需要动态内存的应用在状态中留出一块，由 SDK 的分配器管理。原生应用和 `.cart` 因此行为一致，用量也都计入 `ram_bytes`。

地址固定，加载时不做重定位。每次启动都重新初始化整个可写段。

## 4. 库接口

```c
typedef enum {
    CVM_BUDGET, /* 指令上限用完，再次调用即可继续 */
    CVM_ECALL,  /* 遇到 ecall，pc 已指向下一条指令 */
    CVM_FAULT   /* 不可继续，原因见 fault 和 fault_addr */
} cvm_stop_t;

typedef enum {
    CVM_FAULT_NONE,
    CVM_FAULT_FETCH,
    CVM_FAULT_LOAD,
    CVM_FAULT_STORE,
    CVM_FAULT_ILLEGAL, /* 未定义或不支持的指令 */
    CVM_FAULT_BREAK    /* ebreak，供断言和 abort 使用 */
} cvm_fault_t;

typedef struct {
    uint32_t       x[32];
    uint32_t       pc;
    const uint8_t *ro;  /* 4 字节对齐，由使用者持有 */
    uint32_t       ro_base, ro_size;
    uint8_t       *rw;  /* 4 字节对齐，由使用者持有 */
    uint32_t       rw_base, rw_size;
    cvm_fault_t    fault;
    uint32_t       fault_addr; /* 取指、读或写的目标地址，其余为 pc */
} cvm_t;

cvm_stop_t  cvm_run(cvm_t *vm, uint32_t max_insns, uint32_t *used);
const void *cvm_read_ptr(const cvm_t *vm, uint32_t addr, uint32_t len);
void       *cvm_write_ptr(const cvm_t *vm, uint32_t addr, uint32_t len);
```

- **全部状态都在 `cvm_t` 和可写段里。** 库没有全局变量，不分配内存，也不读时钟。
- `cvm_run` 不执行回调。遇到 `ecall` 时返回，使用者处理后再次调用。
- `used` 返回本次执行的指令数，`ecall` 计 1 条，触发故障的指令不计。`max_insns` 为 0 时不执行任何指令，返回 `CVM_BUDGET`。
- 故障时 `pc` 停在出错的指令，该指令不修改寄存器和内存。跳转到非法地址时，跳转本身正常完成，由目标处的取指触发故障。
- 故障后再次调用仍返回 `CVM_FAULT`，直到使用者清除 `fault`。
- 两段的宿主指针和基地址都必须是 4 的倍数，两段不得重叠或越过 `0xffff_ffff`。这是使用者的责任，库不检查。
- 两个指针函数在整段范围合法时返回宿主指针，否则返回 `NULL`。只读段不能取得可写指针。

**切片不影响结果**：同一段程序一次跑完，与任意切成多次跑完，最终寄存器、内存和指令总数必须相同。这是续跑正确的定义，也是核心测试。

## 5. 指令行为

| 指令 | 行为 |
|---|---|
| RV32I、M | 按 RISC-V 规范执行，包括除以零和溢出的规定结果 |
| C（压缩指令） | 支持 RV32IMC 用到的整数形式，浮点形式为非法指令。可在编译时关闭 |
| `fence` | 无操作 |
| `ecall` | 返回 `CVM_ECALL` |
| `ebreak` | `CVM_FAULT_BREAK` |
| CSR、`fence.i`、A、F、D | `CVM_FAULT_ILLEGAL` |

默认启用压缩指令。用现有 CartOS 测试应用试链接，代码和常量如下：

| 应用 | RV32IM | RV32IMC | 缩小 |
|---|---:|---:|---:|
| Launcher | 2,964 B | 2,136 B | 28% |
| 阅读器 | 6,632 B | 4,612 B | 30% |
| 音频 | 1,484 B | 1,048 B | 29% |

`libweread` 的大部分源文件编成 RV32IM 约 112 KB（按目标文件相加，未经链接裁剪，另有 3 个文件未编译成功）。CartOS 示例中 WeRead 的镜像为 128 KiB，体积因此值得控制。压缩指令对解释速度的影响尚未测量。

## 6. CartOS 调用接口

### 6.1 `ecall` 约定

`a7` 为调用号，`a0`–`a5` 为参数，返回值写入 `a0`。寄存器用法与 RISC-V C 调用约定一致，因此每个调用桩只需设置 `a7`、执行 `ecall` 和返回。

| 号 | 函数 | 参数个数 |
|---:|---|---:|
| 0 | `on_event` 已返回，`a0` 为 `cart_app_result_t` | 1 |
| 1 | `cart_svc_bind` | 3 |
| 2 | `cart_svc_call` | 6 |
| 3 | `cart_svc_start` | 5 |
| 4 | `cart_handle_drop` | 1 |
| 5 | `cart_blob_read` | 5 |
| 6 | `cart_launch_app` | 3 |
| 7 | `cart_log_msg` | 3 |

未知调用号视为故障。

### 6.2 进入应用

适配层把事件复制到事件副本区，将 `sp` 设为栈顶，`a0` 设为事件地址（续跑 `MORE` 时为 0），`pc` 设为文件头中的入口，其余寄存器清零。SDK 的入口代码取得应用状态地址，调用 `on_event(state, ev)`，再用 0 号调用交回结果。

应用仍只提供 `state_bytes` 和 `on_event`。现有类型 `cart_native_app_entry_t` 将由两种形态共用，建议改名为 `cart_app_entry_t`。

### 6.3 执行与续跑

适配层实现 CartOS 的 `cart_runner_t`，Core 不需要修改。它用一个“调用进行中”标记区分两种续跑：

| 上一拍的结果 | 返回给 Core | 下一拍收到 `NULL` 时 |
|---|---|---|
| 指令预算或时间用完 | `CART_STEP_BUDGET_HIT` | 从断点继续 |
| 应用返回 `MORE` | `CART_STEP_BUDGET_HIT` | 重新调用 `on_event(state, NULL)` |
| 应用返回 `WAIT` | `CART_STEP_WAITING` | 不适用 |
| 应用返回 `EXIT` | `CART_STEP_EXITED` | 不适用 |
| 应用返回 `FAIL` 或未知值，或 VM 故障 | `CART_STEP_FAULT` | 不适用 |

Core 只在上一个事件处理完之后才派发新事件或 `PAUSE`，因此一份执行现场就够。若适配层在调用进行中收到非空事件，按故障处理。

每次 `cvm_run` 最多执行 1,024 条指令，之后以及每次 `ecall` 之后检查截止时间。**宿主服务执行期间 VM 无法打断它**，耗时操作必须使用 `svc_start`。

### 6.4 指针检查

1. 每个指针都检查整段范围，输出参数必须位于可写段。
2. 越界指针是程序错误，**直接判为故障**，不返回错误码。
3. 长度为 0 的缓冲区和可选输出参数允许为空指针。
4. 字符串只在 ABI 规定的最大长度内查找结尾，找不到则返回 ABI 已有的错误。扫描越界为故障。
5. `size_t *` 先按 32 位读入宿主局部变量，调用后再写回。64 位桌面因此行为一致。写入未对齐地址时使用 `memcpy`。
6. 服务只能在本次调用期间使用应用内存。异步任务必须先复制，因为这块内存会在切换应用时重用。

## 7. `.cart` 文件格式

全部字段为小端。各段偏移按 4 字节对齐，空隙填零。

```text
文件头 64 B | 段表 | MANIFEST | RO | DATA（可选）| ICON（可选）| SIGNATURE（预留）
```

### 7.1 文件头

| 偏移 | 字段 | 类型 | 说明 |
|---:|---|---|---|
| 0 | `magic` | 4 B | `"CART"` |
| 4 | `format_ver` | u16 | 1 |
| 6 | `header_size` | u16 | 64 |
| 8 | `isa_flags` | u32 | bit 0 表示使用压缩指令，其余位必须为 0 |
| 12 | `file_size` | u32 | 整个文件的大小 |
| 16 | `entry` | u32 | 入口地址，位于只读段 |
| 20 | `ram_bytes` | u32 | 可写段大小 |
| 24 | `stack_bytes` | u32 | 栈大小 |
| 28 | `section_count` | u16 | 2–8 |
| 30 | `reserved0` | u16 | 0 |
| 32 | `build_id` | 16 B | 用于找到对应的 ELF |
| 48 | `reserved1` | 12 B | 0 |
| 60 | `header_crc` | u32 | 覆盖文件头前 60 B 和整个段表的 CRC32 |

### 7.2 段表

每项 16 B：`type:u16, flags:u16, offset:u32, length:u32, crc32:u32`。

| 类型 | 名称 | 说明 |
|---:|---|---|
| 1 | `MANIFEST` | 必需 |
| 2 | `RO` | 必需，映射到 `0x1000_0000` |
| 3 | `DATA` | `.data` 初值，复制到事件副本区之后 |
| 4 | `ICON` | 供 Launcher 使用，编码待定 |
| 5 | `SIGNATURE` | 预留，首版不定义内容 |

`flags` 的 bit 0 表示“必须理解”，其余位必须为 0。加载器遇到未知类型时，有该标志则拒绝，否则跳过。段必须按偏移递增、互不重叠、完整位于文件内，且类型不得重复。

CRC32 统一采用 IEEE 多项式（与 zlib 相同）。

### 7.3 清单

每个字段为 `tag:u16, length:u16, value`，补零到 4 字节。`tag` 的 bit 15 表示可以忽略，未知且未设该位的字段使清单无效。除依赖外不得重复。

| tag | 内容 |
|---:|---|
| 1 | 应用 ID |
| 2 | 展示名 |
| 3 | 应用版本 |
| 4 | Guest ABI 版本，u16 |
| 5 / 6 | 宿主内存最低值 / 期望值，u32，缺省为 0 |
| 7 / 8 | 必需服务 / 可选服务：`major_ver:u16` 加服务名，可重复 |

1、2、4 为必需字段。清单不含架构字段，`.cart` 一律报告为 `CART_ARCH_RV32IM`，不存在冒充原生应用的途径。`ram_bytes` 取自文件头。长度、数量和合法性沿用 CartOS 的清单规则。

### 7.4 两段式加载

| 阶段 | 读取与检查 |
|---|---|
| 预检，旧应用仍在运行 | 文件头、段表、`MANIFEST` 及其 CRC。检查格式版本、指令集、段布局和入口范围，再交给 Core 统一预检 |
| 加载，旧应用已卸载 | 从文件开头到 `DATA`（没有则到 `RO`）末尾的全部内容。确认文件头与预检时一致，再核对 `RO` 和 `DATA` 的 CRC |

加载器把这段连续内容借给执行器。复制到内存时，它的长度就是 `image_bytes`。位于可映射 Flash 中时原地使用，加载器报告 `is_xip = true` 和 `image_bytes = 0`。两种情况使用同一个文件。

### 7.5 CRC 不是签名

CRC 只能发现意外损坏。沙箱可以阻止应用破坏宿主，但任何人都能制作 ID 为 `weread` 的文件，进而访问以该 ID 保存的数据。**开放第三方应用之前，必须实现签名，或把应用数据与发布者身份绑定。** 首版只用于自有应用和开发。

## 8. 工具链

```text
C 源码 ──▶ .o ──▶ app.elf ──▶ app.cart ──▶ cartos check
              链接脚本、启动代码   ▲
                              JSON 清单
```

**编译器首选 ESP GCC**，它自带 RV32 运行库，已用于上文的试链接。LLVM 发行包不一定带 RV32 裸机运行库，以后在 CI 中加入，用来发现只适用于一种编译器的代码。编译参数以 `-march=rv32imc -mabi=ilp32 -ffreestanding` 为基础。ESP GCC 没有单独的 `rv32im` 运行库，用 `-march=rv32im` 链接时会选中含压缩指令的版本，编译不带压缩指令的应用须另行指定。

**SDK** 提供链接脚本、启动代码、7 个调用桩和内存、字符串函数。`snprintf`、`strtol` 和分配器留到移植 `libweread` 时加入，并须避免引入隐藏的全局状态。

**打包器** 使用 Python 标准库，沿用 CartOS 现有的 JSON 清单及检查规则。它须：

- 从 ELF 计算段大小，从入口描述读取 `state_bytes`，计算并写入 `ram_bytes`。若 JSON 声明的 `ram_bytes` 较大，以声明值为准；较小则报错。
- 拒绝未解析符号、浮点 ABI、不支持的指令集、同时可写可执行的段，以及全局构造函数。
- 保证相同输入得到逐字节相同的文件。`build_id` 由内容计算，不含时间和路径。

CMake 函数 `cartos_add_cart` 与现有的 `cartos_add_app` 使用同一份源码。

## 9. 性能

### 9.1 现有数据

用 ESP GCC 15.2 编译解释器，让它在 cartvm 中运行一段类似 JSON 分词的程序，再统计解释器自身执行的指令数：

| 解释器（`-O2`） | 应用 | 每条应用指令的宿主指令 |
|---|---|---:|
| cartvm，关闭压缩指令 | RV32IM | 55.5 |
| cartvm | RV32IM | 57.6 |
| cartvm | RV32IMC | 53.9 |
| dessen（`0a77ec1`），关闭压缩指令 | RV32IM | 约 48 |

- `-Os` 比 `-O2` 多约 7%–15% 的指令。
- 分词每字节约 10 条应用指令。完整解析会更多。
- 按 ESP32-S31 主频 320 MHz、每条宿主指令 1.0–1.5 个周期粗估，每秒可执行约 **400–600 万条应用指令**。

这是指令计数，不是真机测速，没有计入 PSRAM 和 Flash 的延迟。ESP32-S3 是 Xtensa，也不能直接套用。

解释器的代码大小如下，没有静态数据。ESP32-S3 上 `cvm_run` 的栈帧为 96 B。

| 目标 | `-Os` | `-O2` |
|---|---:|---:|
| ESP32-S31 | 2,418 B | 3,058 B |
| ESP32-S31，关闭压缩指令 | 1,490 B | 1,640 B |
| ESP32-S3 | 2,364 B | 2,940 B |

### 9.2 对应用的影响

CartOS 示例配置中，单个事件最多累计执行 100 ms，约合 40–60 万条应用指令。返回 `MORE` 仍算同一个事件，不会重新计时。因此**大响应必须拆成多个事件处理**，不能在一次事件中解析完。排版、解压、加解密和图片解码始终留在宿主。

### 9.3 速度不够时

按以下顺序处理，均不改变应用源码：

1. 优化解释器：按需解码立即数，优化常用读写路径，减少重复检查。
2. 让宿主代为执行 `memcpy`、`memset` 等函数，为此增加调用号。
3. 安装时把 `.cart` 翻译为本机代码，并保留相同的内存和预算检查。

## 10. 验证

| 项目 | 通过条件 |
|---|---|
| 指令正确性 | 通过官方 `riscv-tests` 的 RV32UI、UM、UC 中适用于本子集的用例。`fence_i` 修改自身代码，不适用 |
| 切片一致性 | 随机程序按 1 条、随机条数和一次跑完，寄存器、内存和指令总数完全相同 |
| 边界 | 两段的首尾、跨段、地址回绕、空指针和栈溢出均得到规定的故障 |
| 模糊测试 | 任意指令、寄存器和文件输入下，ASan 与 UBSan 无报告 |
| 两种形态一致 | 同一应用分别以原生和 VM 运行，服务调用记录相同 |
| 失控处理 | 死循环和越界写在 CartOS 的时限内被终止，并回到 Launcher |
| 可移植性 | GCC 和 Clang 下通过，覆盖 macOS、Linux、ESP32-S3 和 ESP32-S31 |
| 资源 | 记录代码大小、栈用量、每条应用指令的宿主开销，并在 CI 中跟踪 |

## 11. 实施顺序

| 步骤 | 内容 | 完成标志 |
|---|---|---|
| V1（已完成） | cartvm 库、指令测试、模糊测试 | 第 10 节前四项通过，其中 `.cart` 文件输入的模糊测试随加载器在 V2 完成 |
| V2 | 链接脚本、启动代码、打包器、加载器和适配层 | 现有无头测试应用以 `.cart` 形式通过 |
| V3 | 在 470 和 397 上测速 | 得到两种芯片、Flash 与 PSRAM、有无压缩指令的数据，并与 wasm3 对照 |
| V4 | 移植 `libweread` 的协议部分 | 在事件时限内处理真实大小的响应 |

V3 的结果决定是否需要第 9.3 节的优化，以及 V4 能否按计划进行，因此应尽早完成。

## 12. 待定问题

1. **签名与数据归属**：公钥如何分发，应用更新如何确认是同一发布者。
2. **压缩指令的速度代价**：V3 测量后确认是否保持默认。
3. **默认栈大小**：8 KiB 是初值，移植 `libweread` 后按实测调整。
4. **图标格式**：随 Launcher 的显示需求确定。
5. **许可证**：尚未确定。确定之前，他人无权使用本仓库的代码。

## 参考

- [RISC-V 指令集规范](https://github.com/riscv/riscv-isa-manual)、[riscv-tests](https://github.com/riscv-software-src/riscv-tests)
- [dessen 指令集说明](https://github.com/Free-Ink/dessen/blob/master/docs/instruction-sets.md)
- [wasm3 的暂停与快照](https://github.com/wasm3/wasm3/blob/main/docs/Snapshots.md)
- [WAMR 构建选项](https://github.com/bytecodealliance/wasm-micro-runtime/blob/main/doc/build_wamr.md)
- [ESP32-S31 数据手册](https://documentation.espressif.com/esp32-s31_datasheet_en.pdf)
