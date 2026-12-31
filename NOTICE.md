# 第三方组件与许可

本仓库提供一加平板 2 Pro / OPPO Pad 4 Pro 的 UEFI 引导固件与 Windows 11 ARM64 硬件驱动源码及发布套件，各部分许可与来源说明如下。

## 本项目原创部分

自研的 Adreno 830 内核驱动与 D3D11 用户态驱动、各子系统驱动适配、UEFI 平台代码与文档，版权归本项目作者所有。

## 第三方组件

| 组件 | 用途 | 许可 | 说明 |
| :--- | :--- | :--- | :--- |
| Mu / 派生 UEFI 基础 | UEFI 引导固件 | BSD-2-Clause-Patent | 许可证全文见 [Mu-UEFI-BSD-2-Clause-Patent.txt](LICENSES/Mu-UEFI-BSD-2-Clause-Patent.txt)，原始版权声明须随二进制一并保留 |
| Mesa · Turnip | Adreno 830 的 Vulkan 驱动 | MIT | 随驱动套件分发 |
| Mesa · Zink | 通过 Vulkan 提供 OpenGL | MIT | 随驱动套件分发 |
| Font Awesome Free 的 Sliders 图标 | Erhai 原生控制中心托盘图标 | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | © Fonticons, Inc. · [原图](https://fontawesome.com/icons/sliders?f=classic&s=solid)，按托盘主题调整颜色并转换为 ICO |

## 商标

OnePlus、OPPO、Qualcomm、Snapdragon、Adreno、Windows 分别为其各自权利人的商标。本项目与上述公司无隶属关系，也未获得其认可或背书。

## 免责

本项目为社区实验性移植工作，按「现状」提供，不附带任何明示或默示担保。在设备上写入分区、修改启动方式以及部署驱动均存在风险，请提前做好完整数据备份。
