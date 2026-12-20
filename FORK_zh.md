# 本 fork 的改动

[English](FORK.md) | [日本語](FORK_ja.md) | 简体中文

本仓库是 [b00t0x/WhateverXe](https://github.com/b00t0x/WhateverXe) 的 fork，跟随上游发布，并包含上游没有的修复。除此之外，包括安装配置和兼容性在内的内容都以上游的 [README](README.md) 和 [CHANGELOG](CHANGELOG.md) 为准。

本 fork 不发布 release。如需使用这些修复，请按 [Build and test](README.md#build-and-test) 的步骤从本仓库构建 `WhateverXe.kext`，替换上游 release 中的同名文件。WhateverXe Graphics 请使用上游 CHANGELOG 中为同一版本指定的 release。

当前基线：上游 WhateverXe 0.9.0。

## 修复

### 显示

适用于 Alder Lake-N / Twin Lake、Alder Lake-H/P/U 和 Raptor Lake-H/P/U。

- 修复内建屏幕使用缩放（HiDPI）分辨率时启动卡住的问题。显示带宽设置现在会考虑缩放前的源尺寸，以及每个显示时钟处理两个像素的规则。
- 内建面板的亮度现在分布在整个可用范围内。固件表中记录的面板最低亮度会被遵守，低亮度的几个档位不再挤在同一亮度上。

已在 Raptor Lake-P 的 HiDPI 内建屏幕上验证。

### 图形加速

适用于使用必需启动参数 `-disablegfxfirmware` 的所有受支持 GPU。此时由 WhateverXe 自行调度 GPU 工作。

- 修复 GPU 在同一个应用 context 的两项工作之间切换时发生的内核崩溃（kernel panic）。已在 Raptor Lake-P 上验证。
- 修复两个应用的 GPU context 恰好使用了相同的内部编号时，GPU 工作可能永远无法完成的问题。受影响的应用会在等待 GPU 时卡住，最终 WindowServer 失去响应，系统重启。已在 Raptor Lake-P 上验证。

## 已知问题

除了上游的[已知问题与限制](README.md#known-issues-and-limits)之外，还有以下问题：

- 使用 `-disablegfxfirmware` 时，如果 GPU 本身仍在运行、但某项工作不再完成，macOS 不会执行通常的 GPU 重置。等待这项工作的应用会卡住，最终 WindowServer 可能失去响应，系统重启。GPU 本身停止时仍会照常重置。
