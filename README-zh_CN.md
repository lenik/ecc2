# ecc2

`ecc2` 是一个现代、极简、零冗余碎片、对齐物理扇区的 **BCH 前向纠错（FEC）** 命令行工具，专为 SD 卡长期冷备、嵌入式镜像（`.sqxz` / `.img`）防位翻转（Bit-rot）与局部多 bit 突发损坏恢复而设计。

## 核心特性

- **物理扇区严格对齐**：底层始终以 **4 KiB（4096 字节）** 为原子物理子块，逻辑块大小强制为 4096 字节的整数倍（默认 `64 KiB`），完美契合文件系统簇与 NAND 闪存物理页边界。
- **字节交织 BCH 架构（GF(2^16)）**：默认 64 KiB 逻辑块内部切分为 `16 × 4 KiB` 子块并进行字节交织（第 `i` 字节分配给第 `i % K` 个子编码器）。在保持 `GF(2^16)`（`m = 16`，本原多项式 `0x1100b`）高性能与 2 字节严格对齐的同时，提供极强的抗局部连续突发错误能力。
- **无文件大小上限**：流式分块独立编码架构，无论是 0 字节 / 10 KiB 小文件还是 10 TiB 大镜像，空间冗余率与内存占用均恒定。
- **单文件旁路存储**：仅生成唯一的 `<filename>.ecc2` 校验文件（包含带校验和的全局头、每块 64-bit XXH3 指纹与所有 BCH 校验码），目录整洁，无多卷碎片。
- **现代 CPU 多核并行加速**：采用 32-bit/64-bit 字并行查表法（Slicing-by-4）与多核任务窃取线程池（`-t 0` 自动使用全部 CPU 核心）；`verify` 和 `repair` 阶段先以 XXH3-64 块指纹快速过滤，完好块直接跳过耗时的 BCH 解码。

## 使用示例

```bash
# 1. 创建纠错文件（默认 64KB 逻辑块，每块纠 64 bits，仅占 ~0.2% 空间，生成 file.img.ecc2）
ecc2 create file.img
ecc2 c -s 4096 -c 16 file.img          # 简写形式：指定 4KB 块，每块纠 16 bits（0.78% 冗余）
ecc2 c -s 64k -c 128 file.img          # SD 卡高耐久冷备档：每 64KB 纠 128 bits（0.39% 冗余）

# 2. 校验文件完整性（快速扫描，不修改原文件）
ecc2 verify file.img.ecc2
ecc2 v file.img.ecc2

# 3. 修复损坏文件（默认保留受损原文件为 .bak，支持原地修复 --inplace）
ecc2 repair file.img.ecc2
ecc2 r --inplace file.img.ecc2

# 4. 查看 .ecc2 元数据信息
ecc2 info file.img.ecc2
```

### 核心参数说明

| 参数 | 默认值 | 说明 |
|------|--------|------|
| `-s, --block-size <BYTES>` | `65536` (`64k`) | 逻辑数据块大小（支持 `k`/`m` 后缀，必须为 4096 字节的整数倍） |
| `-c, --bit-count <BITS>` | `64` | 单逻辑块最大可修复 bit 数量（必须为子块数量 `block_size / 4096` 的整数倍） |
| `-t, --threads <N>` | `0`（自动） | 并行计算线程数（`0` 表示自动使用全部可用 CPU 核心） |
| `-o, --output <FILE>` | `<FILE>.ecc2` | 自定义输出 `.ecc2` 路径（仅 `create`） |
| `-i, --inplace` | 关闭 | 原地修复受损块，不生成 `.bak` 备份文件（仅 `repair`） |
| `-f, --force` | 关闭 | 允许覆盖已存在的 `.bak` 备份文件（仅 `repair`） |
| `-v, --verbose` | 关闭 | 增加日志详细程度（可重复指定） |
| `-q, --quiet` | 关闭 | 静默模式，仅输出错误信息 |

### 退出状态码

- `0` — 成功（创建完成 / 文件完好 / 修复完成）
- `1` — 错误（参数无效、I/O 错误、`.ecc2` 文件头损坏或目标文件大小不匹配）
- `2` — `verify` 发现损坏块，但全部可无损修复
- `3` — 存在超出纠错能力的不可修复损坏块

## 构建

```bash
sudo apt install meson ninja-build gcc pkgconf libbas-c-dev asciidoctor
meson setup builddir --buildtype=release
ninja -C builddir
meson test -C builddir
```

## 许可证

Copyright (C) 2026 Lenik <ecc2@bodz.net>

采用 **AGPL-3.0-or-later** 许可。完整文本与补充条款见 `LICENSE`。
