# 免改实体 GPT 的 WoA 启动实验

**实验记录，尚不能用于装机。** 一加平板 2 Pro（OPD2413）已能从分段内存盘运行 EFI 程序。完整 Windows 进入首次设置界面的结果来自 ARM64 虚拟机。两项实验之间还缺少能在平板上跨越固件与 Windows 启动阶段的存储实现。

## 哪一层需要分区表？

目标是保留 Android 的实体分区表和数据加密，让 Windows 只管理虚拟盘内的分区。下图中从虚拟盘开始的布局已在 QEMU 验证。最上层如何在平板上实现仍待解决。

~~~text
平板候选后端                   实验后端
Android 文件（尚缺早期访问）    QEMU 按描述文件拼接 39 个普通文件
             ↓                            ↓
          同一块逻辑盘须从 UEFI 到 Windows 持续可见
             ├─ 虚拟 GPT、ESP、MSR
             └─ NTFS 宿主卷
                 └─ 动态 VHDX
                     └─ 内层 GPT 与 Windows 系统卷
~~~

这里有两个独立问题。底层分段决定逻辑扇区存在哪里，VHDX 决定 Windows 系统卷如何存放。即使 Windows 能原生启动 VHDX，它仍须先找到承载 VHDX 的卷。

## 真机验证

环境为 OPD2413、ColorOS 17.0.1.200。未在 OPD2409 上重复，也未在平板上启动此布局的 Windows。

1. **文件位置与内容。** 在 F2FS 上创建专用的 8 MiB 样本，固定文件并设置不可变属性。样本分成 3 段，起点和长度均按 2 MiB 对齐。中间正常启动 Android 一次，复查映射与底层内容摘要均稳定。文件与 Android 映射层内容一致，底层读数却与文件不同，符合加密存储的表现。样本已清理。仅凭 FIEMAP 返回的位置不能让 EFI 读到文件明文，一次重启也不能证明位置永久有效。
2. **跨段 EFI 读取。** 以 v21 派生的临时 EFI 环境只读核对实体 GPT，在 64 MiB 内存区域用 3 段构造虚拟盘，跳过一次 4 KiB 头，使用 512 字节逻辑扇区和 48 MiB FAT32 ESP。将 EFI 子程序放在跨段位置，屏幕显示 `PASS 707` 后自动回到 ColorOS。该测试没有从 userdata 加载系统。

## 为什么只在 UEFI 提供 Block I/O 还不够？

在 QEMU ARM64 + EDK2 中，以 800 MiB、4 KiB 逻辑扇区的模拟盘承载三段数据。EFI 能从虚拟盘读取完整的 boot.wim（700,187,372 字节）。进入 WinPE 26100.9457 后，只能看到无可识别分区的底层盘。改用相同内容的连续 NVMe 对照盘，WinPE 能看到 764 MiB ESP。

因此需要验证 `ExitBootServices` 前后盘的身份、容量、扇区大小和内容是否一致。PE 启动后在用户态拼接读取成功，仍无法解决内核首次访问启动卷的时序问题。

## 让虚拟机持续提供同一块盘

1. 用 QEMU ARM64 NVMe 提供 45 GiB 连续盘，划分 256 MiB ESP、16 MiB MSR 和 NTFS。在 NTFS 上建立容量为 32 GiB 的动态 VHDX，安装 Windows 11 Pro ARM64 26H2（26300.9457）。移除 ISO 和 PE 后独立启动，安装日志记录首次启动完成，返回码为 0。
2. 停机后将同一载体拆为 39 个文件，每段前后留保护区，文件名顺序与逻辑顺序不同。将五个边界放在 winload.efi、ntoskrnl.exe、stornvme.sys、vhdmp.sys 和 SYSTEM 内部。用 VMDK 描述文件按逻辑顺序组合有效区，逐字节比较及摘要核对通过，再以相同 NVMe 接口启动。
3. 分段后首次遇到 OOBE 103 超时。重启进入中文“你好”页，宿主中断后再次启动仍能到达该页。未验证账户设置、桌面和正常关机。78 个保护区均未改变。

四轮启动中，额外的 384 MiB 只读模拟盘收到 939 次 NVMe 读取、零次写请求，前后摘要相同。系统载体的 ESP 区域共收到 619 次写请求。保留实体 GPT 仍需隔离写入，模拟盘的观测不能证明真实 UFS 已受保护。

## 最小复现：检查分段换算

以下 Python 3 示例复用上述 39 段模拟盘的长度和前缀规则。单位为 4 KiB 页，区间左闭右开。用普通 `python3` 运行（保留断言），无需镜像或设备。它只检查 38 个接缝、整盘覆盖及越界拒绝，不重放 Windows 启动。

~~~python
from itertools import accumulate

sizes = [
    1536, 64000, 4608, 249856, 73216, 393216, 393216, 393216,
    126984, 246416, 19816, 128796, 11507, 252913, 393216, 393216,
    393216, 393216, 246877, 146339,
] + [393216] * 19
ends = list(accumulate(sizes))
total = ends[-1]
assert total * 4096 == 45 * 1024**3


def prefix(i):
    return 1 + (13 * i) % 96


def spans(start, count):
    if start < 0 or count <= 0 or start + count > total:
        raise ValueError("out of range")
    result = []
    left = 0
    for i, right in enumerate(ends):
        lo, hi = max(start, left), min(start + count, right)
        if lo < hi:
            result.append((i, prefix(i) + lo - left, hi - lo))
        left = right
    return result


assert spans(0, total) == [(i, prefix(i), n) for i, n in enumerate(sizes)]
for i, edge in enumerate(ends[:-1]):
    assert spans(edge - 1, 2) == [
        (i, prefix(i) + sizes[i] - 1, 1), (i + 1, prefix(i + 1), 1)
    ]
for request in [(-1, 1), (0, 0), (total - 1, 2), (total, 1)]:
    try:
        spans(*request)
    except ValueError:
        continue
    raise AssertionError(request)
print(len(sizes), "segments OK")
~~~

预期输出为 `39 segments OK`。

## 接入本项目之前

按 `df4d7bd` 的 [WindowsBootEntry](../00_UEFI固件源码/Platforms/OnePlus/erhaiPkg/Applications/WindowsBoot/WindowsBoot.c) 检查，虚拟盘需要赶在文件系统枚举前就绪。还要单独验证 [Adsp.c](../00_UEFI固件源码/Platforms/OnePlus/erhaiPkg/Applications/WindowsBoot/Adsp.c) 和 [Registry.c](../00_UEFI固件源码/Platforms/OnePlus/erhaiPkg/Applications/WindowsBoot/Registry.c) 能否定位 VHDX 内的 SYSTEM、事务日志和所需固件。只看到 ESP 不能证明板级初始化能完成。

建议先用合成盘验证以下条件，再讨论真机部署。

- 固件和 Windows 早期存储驱动能接管同一盘，移除宿主拼接后仍能冷启动。
- 在保留 Android 加密的前提下有可靠的文件访问路径。映射过期、文件缺失或 OTA 后版本不匹配时停止启动 Windows，保留 Android 回程。
- 从第一笔写入起隔离实体存储，验证越界、断电恢复和独立救援。当前未验证官方 OTA 兼容性或免电脑切换。
