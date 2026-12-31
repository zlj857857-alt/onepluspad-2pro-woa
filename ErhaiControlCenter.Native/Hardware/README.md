# ErhaiControlCenter.Native 硬件后端

本目录是原生控制中心的硬件访问层：电池、手电筒、手写笔、POGO 磁吸键盘，以及按实例计时的 CPU / 内存 / 网速采样。它只负责读取、校验与（仅限手电筒的）受约束写入，不包含 WinUI 窗口、托盘、显示/音量/亮度控制、诊断导出或工程文件。

## 1. 文件与集成

| 文件 | 作用 |
| --- | --- |
| `ErhaiHardware.h` | **唯一公开头文件**。纯 C++20，不依赖 WinRT 头或 `windows.h`；命名空间 `Erhai::Hardware`。 |
| `ErhaiHardware.cpp` | `ErhaiHardware` 的 Pimpl 与各后端的组装。 |
| `HardwareAbi.h` | 驱动线上的 32/56/12 字节 ABI、IOCTL 常量与 `static_assert`。内部头。 |
| `HardwareErrors.*` | Win32 错误 → 稳定错误分类；诊断文本。内部头。 |
| `ErhaiControlIo.*` | `\\.\ErhaiControl` 的 `CreateFileW` / `DeviceIoControl` 传输与测试接缝。内部头。 |
| `TorchBackend.*` | 手电筒 GET/SET、预检、校验、串行化。内部头。 |
| `PenBackend.*` | 笔坞只读状态解码。内部头。 |
| `BatteryBackend.*` | `GetSystemPowerStatus` 摘要 + SetupAPI/电池类 IOCTL 遥测与详情。内部头。 |
| `KeyboardBackend.*` | `PogoSummaryV1` 读取与纯解析函数。内部头。 |
| `SystemMetrics.*` | CPU 时间差、内存、活动网卡与速率；每实例状态。内部头。 |
| `tests/HardwareTests.cpp` | 无需目标硬件的单元测试 + 只读冒烟；`SetTorch` 只用内存假传输。 |
| `tests/run-tests.ps1` | 用独立 `cl` 构建并运行 x64 测试（不进主工程）。 |
| `tests/check-arm64.ps1` | 用 MSVC 交叉工具链对全部生产 `.cpp` 做 ARM64 编译检查（不链接、不运行）。 |
| `tests/ReadOnlyProbe.cpp` | 独立 ARM64 只读探针：输出电池/手电筒/笔/键盘/监控的 ASCII JSON，不调用 `SetTorch` 或笔命令。 |
| `tests/ControlledTorchProbe.cpp` | 仅在明确授权下使用的受控写入探针：初始必须熄灭/可用/无故障，仅 20 mA + 3 s timeout，立即回读关灯并确认。 |
| `tests/build-probe-arm64.ps1` | 构建上述探针（默认只读；`-ControlledTorchWrite` 构建受控写入探针），不依赖 WinUI。 |
| `tests/evidence/oneplus-readonly-probe.md` | 已在 OnePlus 真机采集的脱敏只读快照、受控 SET 结果与边界说明。 |

项目自动纳入本目录的生产源文件。界面侧调用示例：

```cpp
#include "Hardware/ErhaiHardware.h"

using namespace Erhai::Hardware;

// 常驻一个实例；不要在每次渲染/按钮回调里重建。
auto hardware = std::make_unique<ErhaiHardware>();

// 在 UI 线程之外同步调用，再回 UI 线程更新控件：
Result<BatteryState> battery = hardware->ReadBattery(detailsOpen);
Result<TorchState>   torch   = hardware->ReadTorch();
Result<PenState>     pen     = hardware->ReadPen();
Result<KeyboardState> keyboard = hardware->ReadKeyboard();
Result<SystemMetrics> metrics = hardware->ReadSystemMetrics();  // 每实例约 1 秒一次

if (battery) {
    // battery->percent, battery->watts, battery->details ...
} else {
    // battery.error.code / battery.error.win32Error
}
```

**构建要求**：C++20、`/utf-8`、`/EHsc`、Unicode；推荐 `/W4`（本层已用 `/W4 /WX /permissive-` 验证）。无需 C++/WinRT 生成、IDL、WMI/COM 或第三方库。

**链接库**：`setupapi.lib`（电池接口枚举）、`iphlpapi.lib`（网卡枚举/统计）、`psapi.lib`（提交内存）、`advapi32.lib`（只读注册表）。各 `.cpp` 已用 `#pragma comment(lib, ...)` 自动声明；主工程链接器也已显式包含其中多数。项目里不需要额外源文件或资源。

**线程模型**：所有公开方法同步并可能做设备/注册表/系统调用，必须从 UI 线程之外调用。同一实例的 `ReadTorch` / `SetTorch` 由互斥量串行；`ReadSystemMetrics` 有自己的互斥量和基线；其它读取无共享可变状态。不同设备之间不保证原子快照。`SetTorch` 失败/返回短数据后，必须 `ReadTorch()` 对账，不要用旧快照硬改界面。

## 2. 结果与错误分类

`Result<T>` 为成功值 + `HardwareError{ code, win32Error }`；普通设备/Windows 错误不抛异常；“读取成功但字段未知”使用 `std::optional` 空值，不伪造 0。`HardwareErrorCodeName()` 返回稳定英文名，`DescribeHardwareError()` 返回英文分类 + Win32 码 + `FormatMessageW` 文本（可能随系统语言本地化），**不要直接把系统文本当中文 UI**；请按 `code` 映射中文提示，在诊断中保留原始 `win32Error`。

| 错误码 | 含义 / 当前映射 |
| --- | --- |
| `None` | 成功。 |
| `DeviceUnavailable` | 设备/接口不存在、已移除或不可用；Win32 2/3/6/55/433/1167/4319、`ERROR_NO_MORE_ITEMS` 等。 |
| `DriverNotReady` | 接口存在但 GLINK/手电筒/笔状态线程尚未就绪（`ERROR_NOT_READY` 21），**瞬态，可稍后重试**。 |
| `AccessDenied` | 打开/读取被拒绝（5）。常见于非交互会话/服务，因为 `\\.\ErhaiControl` 只授予 SYSTEM、Administrators 和交互式用户。 |
| `NotSupported` | IOCTL/功能不支持（1/50/120），也用于 `SetTorch(on)` 时 `Available=0`（驱动对 SET 返回 50）。 |
| `DeviceFault` | 驱动/硬件故障（31/483），或后端在故障/最大电流不足时拒绝点亮。 |
| `InvalidArgument` | 调用参数或驱动输入不合法（87，或后端校验）。 |
| `InvalidData` | 返回长度/版本/类型不符合约定（122、损坏的注册表值、短 ABI 响应）。 |
| `IoFailure` | 其他 I/O/系统失败；保留 `win32Error` 供重试/诊断判断。 |

`DeviceUnavailable`、`DriverNotReady`、`AccessDenied`、`NotSupported`、`DeviceFault` 含义不同：UI 应分别显示“设备不可用”“驱动尚未就绪”“没有权限”“此设备不支持/未探测到手电筒”“硬件故障”。不要因为一次失败就永久禁用轮询：设备/通道可能在驱动初始化、恢复或重插后变为可用。

## 3. 各组件语义

### 3.1 电池 `ReadBattery(bool includeDetails = false)`

- **摘要**来自 `GetSystemPowerStatus`：`present`、`percent`、`powerLine`、`charging`。`percent` 仅在字节 `<=100` 且 `BatteryFlag` 不含 `0x80`（无电池）时有效；`AcLineStatus` 0/1/其它 → `Offline`/`Online`/`Unknown`。`charging` 紧跟 `BatteryFlag & 0x08`（与 C# 一致）；`discharging` 优先取电池状态 `PowerState` 的 `BATTERY_DISCHARGING`，没有电池状态时按“有电池、未充电、AC 离线”推断，且 `charging` 为真时恒为假。
- **遥测/详情**不使用 WMI，而走 `GUID_DEVCLASS_BATTERY` 枚举 + `IOCTL_BATTERY_QUERY_TAG` / `_INFORMATION` / `_STATUS`：优先选 `BATTERY_SYSTEM_BATTERY`，读取 `BATTERY_STATUS` 的 `Capacity`（mWh）、`Voltage`（mV）、`Rate`（带符号 mW）与 `BATTERY_INFORMATION` 的 `DesignedCapacity`、`FullChargedCapacity`、`CycleCount`，详情模式再读 `BatteryTemperature`（deci-Kelvin）。
- **字段**：`watts` 带符号（充电正、放电负、空闲 0、未知空）；`details` 仅在 `includeDetails=true` 且有可用电池设备时存在：`voltageVolts`、`temperatureCelsius`（与 C# 相同：仅 `2000..4000` deci-K 有效，`/10 - 273.15`）、`cycleCount`、`remainingWh`、`fullWh`、`designWh`。未知哨兵（`0xFFFFFFFF` 容量/电压、`0x80000000` 与 `-1` 速率）均保持 `nullopt`，不当 0。
- **`includeDetails=false`** 仍读 `BATTERY_STATUS` 以给出功率与放电状态，但 `details` 为空。展开详情时传 `true` 即可。
- **失败分级**：`GetSystemPowerStatus` 失败才是整次失败；电池接口枚举/查询失败只写入 `detailError`，摘要仍返回成功。`detailError` 非空表示电池遥测/详情不完整；若 `details` 存在，其中字段仍可展示。无电池设备时 `detailError=DeviceUnavailable`，这是正常的“无电池/无遥测”。
- **容量单位**：仅在 `BATTERY_INFORMATION.Capabilities` 未置 `BATTERY_CAPACITY_RELATIVE` 时输出 Wh；相对容量电池只保留电压/温度/循环等。目标 `erhai_batt` 报告绝对 mWh，但其设计/满充容量含驱动按电压/电流估算与 47.4 Wh 回退，属于参考值。
- **数据新鲜度**：`erhai_batt` 依赖 `sia9177` 推送快照（约 15 s 过期）。冷启动/恢复/GLINK 异常时电池 tag/查询会失败或返回未知哨兵；此时保底显示百分比/电源线，不保证详情。每次读取都会重新查询 tag，不缓存过期标签。
- **不实现**：充电阈值、直供电、`IOCTL_BATTERY_SET_INFORMATION`、WMI。多电池场景当前取首个可用的系统电池（与 C# 首个 Active 近似），不做聚合。

### 3.2 手电筒 `ReadTorch()` / `SetTorch(TorchSetRequest)` / `TorchMilliampsForPercent()`

`\\.\ErhaiControl` 的只读 GET 用 `GENERIC_READ`；SET 用 `GENERIC_READ | GENERIC_WRITE`、共享读写，`CreateFileW`/`DeviceIoControl` 每次操作独立打开关闭。IOCTL 与 ABI 固定为：

- `IOCTL_ERHAI_TORCH_GET` = `0x222440`，输出 32 字节 `ERHAI_TORCH_STATUS`。
- `IOCTL_ERHAI_TORCH_SET` = `0x222444`，输入 12 字节 `ERHAI_TORCH_SET_REQ`，**始终提供 32 字节输出缓冲**（驱动在输出不足时会写入成功但返回 0 字节）。
- `TorchState` 包含 `available`、`lit`、`milliamps`、`maxMilliamps`、`remainingSeconds`、`faults` 位掩码（`TorchFault`）、`status1..3`、`revision`、`channelEnabled`、`moduleEnabled`、`reserved`。
- `canTurnOn()` = `available && faults == 0 && maxMilliamps >= 20`；`canAdjust()` = `canTurnOn() && lit`。这与现有 C# 控件的门控一致。

**写入规则**

1. 所有 GET/SET 在实例内串行；`SetTorch` **先 GET 预检，再 SET**，不自动重试。
2. `on=true` 要求 `available` 为真、`faults` 为 0 且 `maxMilliamps >= 10`。`milliamps=0` 使用 `min(maxMilliamps, 1000)`，其他值必须在 `[10, min(maxMilliamps, 1000)]` 内。`timeoutSeconds` 接受 0（常亮）或 `1..3600`，超过 3600 直接返回 `InvalidArgument`。`on=false` 总是向可用设备发送 `mode=0, mA=0, timeout=0`，故障时也允许关灯。设备不可用时返回 `NotSupported`。
3. 失败后不会相信失败输出缓冲；不会把 `Toggle` 模式（2）暴露给调用方，避免与轮询/并发状态漂移。错误按第 2 节分类（例如 SET 返回 483 → `DeviceFault`；`MaxMilliamps` 不足或故障位非零 → `DeviceFault`；`Available=0` → `NotSupported`）。
4. 校验失败发生在任何写入之前；I/O 失败或“写入成功但返回状态不足 32 字节”返回错误——**后者可能已经写出**，请立刻 `ReadTorch()` 对账。不要乐观地把 UI 开关设为目标值，以 `lit`/回读为准。

当前 `erhai_torch.cpp` 使用 10–500 mA 的双路总电流档位，每档 10 mA，每路 5 mA。界面以 10 mA 步进发送请求，上限取驱动报告的 `maxMilliamps` 并受协议上限 1000 mA 限制。`TorchState::milliamps` 返回驱动档位。`TorchMilliampsForPercent` 保留按百分比换算的入口，下限为 10 mA。驱动调光时会重新配置 LED，灯光可能短暂闪动。

**故障与超时**：故障位 bit0 Short、bit1 Open、bit2 Timeout、bit3 Thermal、bit4 Current、bit5 Voltage。驱动只对 bit0/3/5 硬阻断点亮；本后端跟随 C# 采用更严格策略：**任意 fault 位都阻止 `on`**（仍允许 `off`）。`remainingSeconds=0` 在熄灭时或无 deadline 时正常，也可能是超时刚到期而 guard 尚未关灯的瞬态，不能据此认定“永久常亮”。`timeoutSeconds=0`（当前 C# 行为）时，若应用崩溃/被杀，驱动不会因进程退出自动关灯；应用应在退出时主动关灯，或选用有限 timeout 并在亮灯时续期（续期会重置 deadline；这些生命周期策略由界面/状态层决定）。

**并发边界**：驱动内所有句柄/进程共享同一把锁与全局 deadline，“最后写入者赢”；另一个客户端可改亮度或熄灭。关闭句柄不会关灯；没有所有权/引用计数。本后端只保证同一 `ErhaiHardware` 实例内的读写不交错，跨实例/跨进程的协调由应用层负责（例如单实例托盘）。

### 3.3 手写笔 `ReadPen()`

- 只读 `IOCTL_ERHAI_PENCHG_GET` = `0x222448`，输出 56 字节 `ERHAI_PENCHG_STATUS`；**不暴露** `IOCTL_ERHAI_PENCHG_CMD`（扫描/BLE 唤醒/Q-Cali/重新初始化均有副作用），也不调用任何笔命令。
- `PenState`：`ready`、`docked`（= `Present`）、`batteryPercent`（0..100；`-1`/越界为空）、`stage`、`chargeStatus`，以及只读诊断 `chipId`、`firmwareVersion`、`txVoltageMillivolts`、`txCurrentMilliamps`、`hboostCode`、`hboostReturn`、`i2cErrors`、`irqCount`。`PenAddr`（蓝牙 MAC）**不进入公共结构**、不写日志/诊断。
- **使用语义**：`ready && docked` 才是“已吸附”；`ready && !docked` 是“未吸附”；`!ready` 应显示“状态未就绪”。仅在 `ready && docked` 时展示 `batteryPercent`；`ready=false` 或刚吸附尚未收到首个 RX 帧时，`Present`/`PenSoc` 可能陈旧，`batteryPercent` 为空才是未知。`chargeStatus` 是 CPS8601 原始寄存器字节，驱动未解码；在真机确认前**不要**据此显示“充电中/未充电”。`stage` 是诊断进度（0=未开始/停止未知；100=就绪；0xE001/0xE010/0xE040/0xE050 等为初始化故障路径），不是协议版本。
- `ready=false` 但 GET 成功仍是成功读取，不是错误；`stage/chargeStatus` 原样给出。`PenSoc` 的有效范围独立于 `ready/docked`，由 UI/状态层按上述门控展示。
- 设备打开失败按第 2 节分类；`ERROR_NOT_READY` 会是 `DriverNotReady`。

### 3.4 POGO 键盘 `ReadKeyboard()`

- 只读 `HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\ERKB8750\0\Device Parameters` 的 `PogoSummaryV1`（REG_BINARY）。当前驱动写 v1、23×ULONG（92 字节），约每 2 秒刷新；本层只要求 ≥8 字节并校验前 8 字节，因此后续兼容扩展字段。
- 解析：前 4 字节为版本，必须 `==1`；后 4 字节为 stage/状态：`3 → connected=true`，`1/2/4 → false`，其它 → 空（未知）。`summaryAvailable=true` 仅表示读到了合法 v1 值；`rawState` 是原始状态字（可作诊断，`4` 可能是驱动故障而非简单“未连接”）。
- 缺失键/值 → **成功但未知**（`connected` 空、`summaryAvailable=false`），因为未装键盘/驱动未起时没有该值；类型非 REG_BINARY、长度 <8、版本 ≠1 → `InvalidData`（仍为未知）；`AccessDenied` 等权限错误单独上报。UI 对任何错误或未知都可显示“状态未知”。
- 不写注册表、不启用通知、不调用键盘命令；没有键盘电量字段。**不要用 PnP/HID 节点存在性代替本值**（驱动/虚拟 HID 在键盘未吸附时也存在）。当前路径硬编码实例 `0`，与现有 C# 和驱动部署一致；若设备实例变化需在后续版本改为枚举。该值为驱动私有诊断 ABI，没有官方稳定性承诺。

### 3.5 CPU / 内存 / 网速 `ReadSystemMetrics()`

- 每个 `ErhaiHardware` 实例独立保存上一次 CPU 与网卡基线；不同实例互不影响。**约每 1 秒调用一次**（与 C# 的 2 s 轮询不同时，本层按 1 s 设计，间隔在 `(0, 8000] ms` 内有效）。
- `memory`：每次立即返回 `totalBytes`、`availableBytes`、`usedBytes`、`usagePercent`，以及可用时的 `committedBytes` / `commitLimitBytes`（`GetPerformanceInfo`）。只有内存查询失败才让整次结果失败；CPU/网络可独立为空。
- `cpu`：基于 `GetSystemTimes` 的 delta（kernel 含 idle；busy kernel = kernel − idle），`usagePercent=user+kernel`，各 0..100；还提供 `userPercent`、`kernelPercent`、`logicalProcessors`。**首次调用为空**；若间隔 >8 s、时间倒退或计数器异常，该次为空并重置基线，下一拍恢复。启动/退出/睡眠后的第一拍没有 CPU 用量是正常的。
- `network`：选择“up、非 loopback、非 tunnel、有非未指定网关”的适配器（按 IPv4 接口索引排序）。返回 `name`、`interfaceId`（LUID 字符串，用于识别网卡切换）、`ipv4Address`（可选）、累计 `receivedBytes`/`sentBytes`、速率 `downloadBytesPerSecond`/`uploadBytesPerSecond`。**首次调用**可以让 `network` 存在但速率为空；第二次（同网卡、有效间隔）才有速率。网卡切换、计数回退、>8 s 间隔都会使速率该次为空；无合适网卡时 `network` 为空。速率按字节/秒（UI 自行格式化 KB/s、MB/s）；不抓包、不读 SSID/MAC。
- **不包含**：CPU 温度（C# 走 WMI 热区，未纳入本层）、GPU/磁盘/系统/进程信息、Wi-Fi 信号、IPv6 地址。需要时由诊断/系统设置模块另外实现。

## 4. 构建与测试

安装 Visual Studio 2022 或 Build Tools、Windows SDK 以及所需的 x64 或 ARM64 C++ 工具。从本目录运行：

```powershell
# x64 单元测试
.\tests\run-tests.ps1 -SkipLive

# ARM64 硬件层交叉编译
.\tests\check-arm64.ps1

# ARM64 只读设备探针
.\tests\build-probe-arm64.ps1
```

脚本通过 Visual Studio Installer 的 `vswhere` 定位工具链，输出写入 `tests/build/`。省略 `-SkipLive` 时，x64 测试会追加一次本机只读检查。受控手电筒探针通过 `-ControlledTorchWrite` 单独构建和手动运行，初始必须熄灯，点亮请求限定为 20 mA、3 秒，随后立即关灯并回读。

## 5. 接口边界

- 电池摘要由 `GetSystemPowerStatus` 提供，功率和详情来自电池类 IOCTL。缺失字段保留为未知。
- 手电筒和笔坞由 `sia9177` 的 `\\.\ErhaiControl` 提供。当前接口的电流范围为 10–500 mA，每档 10 mA。换档会重配 LED。常亮模式的关闭由用户控制，关闭设备句柄不会熄灯。
- 键盘读取 `erhai_pogo_kb` 的 `PogoSummaryV1`。界面区分未连接、正在连接、已连接和驱动未就绪。
- 在交互式用户会话中运行。缺少对应驱动或接口访问失败时，应用保留可用功能，并禁用不可用的硬件控件。

实机覆盖范围见 [OnePlus 硬件验收记录](tests/evidence/oneplus-readonly-probe.md)。
