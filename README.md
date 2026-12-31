<div align="center">

# OnePlus Pad 2 Pro / OPPO Pad 4 Pro · Windows 11 ARM64

**一加平板 2 Pro（`OPD2413`）与 OPPO Pad 4 Pro（`OPD2409`）开源 UEFI 固件与 Windows 11 ARM64 硬件驱动**

<p>
  <a href="https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest"><img src="https://img.shields.io/github/v/release/zlj857857-alt/onepluspad-2pro-woa?style=for-the-badge&color=2f81f7&label=Release" alt="Latest Release"></a>
  <img src="https://img.shields.io/badge/SoC-Snapdragon%208%20Elite%20(SM8750)-1f2328?style=for-the-badge" alt="Snapdragon 8 Elite">
  <img src="https://img.shields.io/badge/OS-Windows%2011%2026H1%20ARM64-0078d4?style=for-the-badge" alt="Windows 11 26H1 ARM64">
  <img src="https://img.shields.io/badge/TestSigning-Off-2da44e?style=for-the-badge" alt="TestSigning Off">
</p>

<p>
  <a href="https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest"><strong>下载发布包</strong></a>
  &nbsp;·&nbsp;
  <a href="#硬件支持">硬件支持</a>
  &nbsp;·&nbsp;
  <a href="#源码目录">源码目录</a>
  &nbsp;·&nbsp;
  <a href="CHANGELOG.md">更新日志</a>
  &nbsp;·&nbsp;
  <a href="https://github.com/zlj857857-alt/onepluspad-2pro-woa/issues">问题反馈</a>
  &nbsp;·&nbsp;
  <a href="CONTRIBUTING.md">参与贡献</a>
</p>

</div>

---

## 适用机型

| 机型 | 型号 / 代号 | 处理器 | 屏幕规格 | 兼容状态 |
| :--- | :--- | :--- | :--- | :---: |
| **一加平板 2 Pro** | `OPD2413` / `erhai` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 · 60–144 Hz | ✅ |
| **OPPO Pad 4 Pro** | `OPD2409` | Snapdragon 8 Elite (SM8750) | 13.2" 3392 × 2400 · 60–144 Hz | ✅ |

> [!TIP]
> 两款机型共用同一份双机通用免测试模式 UEFI 镜像与标准驱动包。全部驱动均基于 **Windows 11 26H1（ARM64）** 完成适配与实机验证，强烈建议使用该系统版本以获得最佳兼容性与稳定性。

---

## 核心特性

<table>
<tr>
<td width="50%" valign="top">

### 🖥️ 显示、高刷与 3D 图形栈
- **四档高刷热切换**：`60 / 90 / 120 / 144 Hz` 硬件 DFPS 动态切频
- **16 档分辨率缩放**：原生 `3392 × 2400` + 15 档 QSEED4 零拷贝硬件缩放
- **全栈图形加速**：WDDM 3.1 原生 D3D11 / D3D12 (SM 6.6) / Vulkan 1.4 / OpenGL 4.6
- **硬解与外接投屏**：Iris VPU35（最高 8K60 AV1）+ USB-C DP 1.4 双屏输出

</td>
<td width="50%" valign="top">

### ⚡ 固件、性能调度与温控
- **双机通用免测试 UEFI**：`testsigning=No` 无水印，开机满频内存
- **CPU / DDR 调频**：8 核 4.32 GHz + PEP 3 档深睡 + LPDDR5X 4.76 GHz 动态调频
- **6 路独立温区**：CPU / GPU / NPU / DDR / 机身 / USB 原生 ACPI 温控保护
- **端侧算力就绪**：Hexagon V79 NPU MCDM 驱动与 SM8750 SMMU 总线映射

</td>
</tr>
<tr>
<td width="50%" valign="top">

### ⌨️ 触控、磁吸键盘与手写笔
- **十指高敏触控**：NT36536 四向旋屏同步、息屏停扫与霍尔合盖防误锁
- **原装磁吸键盘**：适配 R11.8.1 键盘、PTP 精密触控板与蓝牙分离鼠标桥接
- **原装手写笔**：16384 级压感 / 倾角 / 防粘笔、CPS8601 磁吸充电与 BLE 自动激活
- **实体按键与背光**：双 KTZ8868 平滑调光、电源键息屏唤醒与音量键控制

</td>
<td width="50%" valign="top">

### 🔋 无线、快充、影音与扩展
- **Wi-Fi 7 与蓝牙**：WCN7861 完整固件自包含，保留原机蓝牙 MAC 且休眠自愈
- **双电荷泵快充**：ADSP PMIC GLINK 精准电量 + SuperVOOC / PPS / USB PD 快充
- **USB 3.0 扩展**：扩展坞热插拔防断连自愈 + 5 V OTG 供电 + WinUSB 调试支持
- **影音与传感**：AW88261 四扬声器 / 麦克风 / 手电筒、9 路传感器自动旋屏与双摄

</td>
</tr>
</table>

---

## 硬件支持

> 图例：✅ 实机验证可用　　🟡 已完成驱动集成（待外设实物反馈 / 持续完善）

### 显示与图形

| 状态 | 模块 | 核心驱动 | 规格与能力 |
| :---: | :--- | :--- | :--- |
| ✅ | **高刷与分辨率** | `qcom_gpu` | 支持 `60 / 90 / 120 / 144 Hz` 无缝切频、MPO3 / DirectFlip / 硬件光标，以及原生 `3392 × 2400` 与 15 档扩展分辨率硬件缩放 |
| ✅ | **3D 图形加速** | `qcom_gpu` | Adreno 830 自研内核与用户态图形栈（WDDM 3.1），支持 D3D11、D3D12 (SM 6.6)、Vulkan 1.4 (Turnip)、OpenGL 4.6 (Zink) 及 ARM64EC 加速 |
| ✅ | **视频硬件解码** | Iris VPU35 | 支持 H.264 / HEVC (H.265) / VP9 / AV1 硬解，支持本地 4K 与网页端 8K 60fps AV1 播放 |
| ✅ | **屏幕背光与息屏** | `erhai_bl` | 双 KTZ8868 I2C 背光、系统原生亮度滑块、掉电自动恢复与息屏低功耗降轨 |
| 🟡 | **USB-C 外接显示** | `qcom_gpu` / `sia9177` | DisplayPort 1.4 Alt Mode（WCD9395 AUX + QMP PHY + 独立双屏管线 + 原始 EDID 透传），最高 `4K 60 Hz` / `1440p 144 Hz` |

<details>
<summary><b>展开查看全部 16 档内置分辨率清单（QSEED4 无黑边硬件缩放）</b></summary>

- **原生分辨率**：`3392 × 2400`（7:5）
- **7:5 原生等比（6 档）**：`2968 × 2100`、`2544 × 1800`、`2120 × 1500`、`1696 × 1200`（2× 整数点对点）、`1272 × 900`、`848 × 600`（4× 点对点）
- **16:10 / 16:9 / 4:3（9 档）**：`2560 × 1600`、`2560 × 1440`、`1920 × 1440`、`1920 × 1200`、`1920 × 1080`、`1440 × 900`、`1366 × 768`、`1280 × 800`、`1280 × 720`

</details>

### 交互与外设

| 状态 | 模块 | 核心驱动 | 规格与能力 |
| :---: | :--- | :--- | :--- |
| ✅ | **多点触控** | `erhai_touch` | Novatek NT36536 十指电容触控、四向旋屏坐标同步、息屏停扫、合盖防误锁 |
| ✅ | **实体按键** | `erhai_btn` / `qcom_keys` | 电源键息屏/唤醒、音量加/减键 |
| ✅ | **原装磁吸键盘** | `erhai_pogo_kb` | OPD2413 R11.8.1 触点键盘、PTP 精密触控板多指手势、霍尔合盖联动、蓝牙分离鼠标桥接 |
| 🟡 | **原装手写笔** | `erhai_touch` / `sia9177` | 16384 级压感、倾角识别、掌压防误触、100ms 防粘笔、CPS8601 磁吸无线充与 BLE 自动激活 |

### 无线、USB 与电源温控

| 状态 | 模块 | 核心驱动 | 规格与能力 |
| :---: | :--- | :--- | :--- |
| ✅ | **Wi-Fi 7** | `qcom_wlan` | 高通 WCN7861（2.4 / 5 / 6 GHz，WPA2 / WPA3），完整固件自包含 |
| ✅ | **蓝牙控制器** | `qcom_bt` | 高通 WCN7861 蓝牙 UART，经典蓝牙与 BLE、原机 MAC 保留、配对持久化与唤醒自愈 |
| ✅ | **USB-C 与供电** | `sia9177` | USB 3.0 外设与扩展坞防断连自愈、5 V OTG 供电与 WinUSB 调试支持 |
| ✅ | **电池与快充** | `erhai_batt` / `sia9177` | ADSP PMIC GLINK 精准电量与功耗上报，双 SC8547A 电荷泵支持 SuperVOOC / PPS / USB PD |
| ✅ | **CPU / DDR 调频** | `qcom_cpupwr` / `qcom_ddrpwr` | 8 核最高 4.32 GHz、PEP 3 档调频与 PSCI OSI 深睡；LPDDR5X 4.76 GHz 按负载动态调频 |
| ✅ | **6 路原生温控** | `qcom_thermal` | SM8750 CPU、Adreno 830 GPU、Hexagon V79 NPU、DDR、PM8550 机身、PMIH010X USB 实时温控上报与过热保护 |

### 影音、算力与系统基础

| 状态 | 模块 | 核心驱动 | 规格与能力 |
| :---: | :--- | :--- | :--- |
| ✅ | **音频与手电筒** | `sia9177` | AW88261 四扬声器外放、内置麦克风录音、PM8550 闪光灯 / 手电筒控制 |
| ✅ | **传感器与旋屏** | `qcom_sensors` | 加速度计、陀螺仪、环境光感等 9 路传感器，支持系统四方向自动旋屏 |
| ✅ | **Hexagon NPU** | `qcom_npu_mcdm` | 高通 Hexagon V79 NPU MCDM 算力驱动就绪 |
| ✅ | **UEFI 与总线** | `UEFI` / `qcom_smmu` | 双机通用免测试模式 UEFI（`testsigning=No`）与 SM8750 SMMU 总线映射 |
| 🟡 | **前后摄像头** | `qcom_cam` | SC1300CS 后摄与 SC820CS 前摄正常成像，后置连续自动对焦（CDAF / PDAF）持续优化中 |

---

## 源码目录

| 分类 | 目录 | 模块标识 | 说明 |
| :--- | :--- | :--- | :--- |
| **固件与公共层** | [`00_UEFI固件源码/`](00_UEFI固件源码/) | `erhaiPkg` / `Mu_Basecore` | SM8750 / Erhai UEFI 固件源码与 EDK2 构建基础 |
| | [`shared_inc/`](shared_inc/) | `shared_inc` | 跨驱动公共头文件 |
| **图形、算力与调度** | [`01_SMMU总线驱动源码/`](01_SMMU总线驱动源码/) | `qcom_smmu` | SM8750 SMMU 总线映射驱动 |
| | [`10_显卡与外接DP投屏驱动源码/`](10_显卡与外接DP投屏驱动源码/) | `qcom_gpu` | Adreno 830 KMD / UMD 图形驱动与 DP 1.4 投屏 |
| | [`11_NPU神经网络驱动源码/`](11_NPU神经网络驱动源码/) | `qcom_npu` / `qcom_npu_mcdm` | Hexagon V79 NPU 与 MCDM 驱动 |
| | [`12_CPU调频与低功耗驱动源码/`](12_CPU调频与低功耗驱动源码/) | `qcom_cpupwr` | CPU 调频与 PEP 低功耗驱动 |
| | [`13_DDR内存调频驱动源码/`](13_DDR内存调频驱动源码/) | `qcom_ddrpwr` | LPDDR5X 内存动态调频驱动 |
| | [`14_温控与热区驱动源码/`](14_温控与热区驱动源码/) | `qcom_thermal` | 6 路 ACPI 温区与热管理驱动 |
| **交互与外设** | [`02_屏幕背光驱动源码/`](02_屏幕背光驱动源码/) | `erhai_bl` | 双 KTZ8868 屏幕背光与息屏驱动 |
| | [`03_触控与手写笔驱动源码/`](03_触控与手写笔驱动源码/) | `erhai_touch` | NT36536 触控 / 手写笔驱动与 `ErhaiPenBridge` |
| | [`04_实体按键驱动源码/`](04_实体按键驱动源码/) | `erhai_btn` / `qcom_keys` | 电源键与音量键驱动 |
| | [`15_磁吸键盘与蓝牙桥接驱动源码/`](15_磁吸键盘与蓝牙桥接驱动源码/) | `erhai_pogo_kb` | 原装磁吸键盘、PTP 触控板与蓝牙桥接驱动 |
| **无线、电源与影音** | [`05_电池电量计驱动源码/`](05_电池电量计驱动源码/) | `erhai_batt` | ADSP PMIC GLINK 电池电量计驱动 |
| | [`06_音频功放快充与笔充驱动源码/`](06_音频功放快充与笔充驱动源码/) | `sia9177` | 音频功放、双电荷泵快充、笔充与手电筒整合驱动 |
| | [`07_传感器驱动源码/`](07_传感器驱动源码/) | `qcom_sensors` | 9 路传感器与旋屏驱动 |
| | [`08_WiFi无线网卡驱动源码/`](08_WiFi无线网卡驱动源码/) | `qcom_wlan` | WCN7861 Wi-Fi 7 无线网卡驱动 |
| | [`09_蓝牙驱动源码/`](09_蓝牙驱动源码/) | `qcom_bt` | WCN7861 蓝牙 UART 驱动 |
| | [`16_前后摄像头驱动源码/`](16_前后摄像头驱动源码/) | `qcom_cam` | SC1300CS / SC820CS 前后摄像头驱动 |
| **用户态工具** | [`ErhaiControlCenter.Native/`](ErhaiControlCenter.Native/README.md) | `ErhaiControlCenter.Native` | WinUI 3 托盘控制中心，提供硬件监控、显示设置和外设控制 |

---

## 发布包

预编译产物统一发布于 [**GitHub Releases**](https://github.com/zlj857857-alt/onepluspad-2pro-woa/releases/latest)，版本变更明细见 [CHANGELOG.md](CHANGELOG.md)。

| 文件 | 说明 |
| :--- | :--- |
| `Erhai-WoA-Drivers-Standard-*.zip` | 免测试模式标准驱动包（统一签名驱动 + 内嵌固件 + 配套组件） |
| `erhai-uefi-*-rootdse-universal.zip` | 一加平板 2 Pro / OPPO Pad 4 Pro 双机通用免测试模式 UEFI 镜像 |
| `SHA256SUMS.txt` | 发布文件 SHA-256 完整性校验清单 |

> [!NOTE]
> 驱动内核、用户态组件与签名目录按版本配套构建，更新时建议整套同步替换。

---

## 致谢与说明

- **特别致谢**：
  - [**AnyLaySys**](https://github.com/AnyLaySys)（[woa_oneplus_ace5_pro](https://github.com/AnyLaySys/woa_oneplus_ace5_pro) / [uefi_oneplus_ace5_pro](https://github.com/AnyLaySys/uefi_oneplus_ace5_pro)）—— 本项目在 SM8750 平台驱动框架、多模块实现与 UEFI / ACPI 架构上大量参考并借鉴了其开源成果。
  - [**yzddmr6**](https://github.com/yzddmr6) 团队 —— 一加平板 2 Pro（`erhai`）主线 Linux 与硬件研究开源资料。
  - **Mesa 3D**（Turnip / Zink）与 **Windows on Arm** 社区开发者。
- **外设实测反馈**：欢迎持有原装手写笔或 USB-C 外接显示器的用户在 [Issues](https://github.com/zlj857857-alt/onepluspad-2pro-woa/issues) 提交实机反馈。
- **许可与声明**：第三方许可与组件声明详见 [NOTICE.md](NOTICE.md)。刷写固件与部署系统存在风险，请务必提前备份个人数据。
