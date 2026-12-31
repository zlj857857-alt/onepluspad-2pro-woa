# Erhai 控制中心原生版

这是 Windows 11 ARM64 的 C++/WinRT + WinUI 3 控制中心。解压整个发布包，再运行 `ErhaiControlCenter.Native.exe`。启动后单击托盘图标打开或收起快设。右键菜单可导出 JSON 诊断、切换当前用户的开机自启或退出。开机自启默认关闭，启用后在用户登录时启动到托盘。也可传入 `--show-quick` 直接打开面板。

## 系统依赖

安装与发布包架构匹配的 [Windows App Runtime 2](https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads)，包名为 `Microsoft.WindowsAppRuntime.2`，最低版本为 `2.0.1.0`。发布包附带启动引导 DLL，WinUI 由系统安装的运行时提供。程序使用静态 C++ 运行库，无需为本程序单独安装 .NET。Windows 11 22H2（22621）及以上提供本项目使用的 Windows 界面 API。

## 使用

- 简洁模式显示 CPU、内存和实时网络速度。详细模式增加趋势图和采样详情。首个 CPU 与网速样本需要等到下一次采样。
- 顶部按钮展开电池细节。SDK 或驱动没有报告的字段显示“未知”。
- 分辨率、刷新率和 DPI 缩放仅列出当前主屏提供的选项。预览后有 15 秒确认时间，取消、收起面板、退出或超时会尝试恢复原设定。
- 手电筒使用驱动报告的电流上限，开启后保持常亮，亮度滑块在灯亮时可用。驱动重新设置亮度时灯可能短暂闪动。
- 浅色界面显示月亮，深色界面显示太阳。键盘正在建立连接时显示“正在连接”。
- 底部的「屏幕常亮」点击开启，再点击关闭。收起面板后设置继续生效，退出程序后恢复系统的空闲策略。「截图」打开 Windows 截图工具。「护眼色温」切换全屏暖色滤镜，退出程序时恢复。
- 充电时，电量旁会显示驱动确认的 SVOOC、PPS、PD 或 QC。瓦数来自电池净功率读数；不同驱动版本可提供的协议字段不同。
- 托盘图标改编自 [Font Awesome Free 的 Sliders 图标](https://fontawesome.com/icons/sliders?f=classic&s=solid)（© Fonticons, Inc.，[CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)），按浅色和深色任务栏调整颜色并转换为 ICO。

## 构建

安装 Visual Studio 2022 或 Build Tools、目标架构的 MSVC v143 C++ 工具和 Windows SDK 10.0.26100.0。在 PowerShell 中从本目录运行。

```powershell
.\Build-Native.ps1
.\Build-Native.ps1 -Platform x64
```

脚本还原固定版本的 NuGet 依赖、编译 Release，并在仓库 `out` 生成 ZIP。脚本会输出 ZIP 和解压后的字节数。底层测试命令和实机覆盖范围见 [硬件验证](Hardware/README.md)。
