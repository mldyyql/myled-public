# MyLED / pokeemerald-zh ESP32-S3 移植层

本仓库为 [`francisagust198/pokeemerald-zh`](https://github.com/francisagust198/pokeemerald-zh)（32 位 PC 移植版）提供 ESP32-S3 平台适配、游戏源码补丁和构建资源生成脚本。

本仓库**不是**完整游戏工程，不包含 ROM、游戏原始图形/声音、生成后的素材包、预编译固件或存档。你需要先取得完整的上游源码树，再把本仓库叠加到上面。

> **重要提示：本仓库没有硬件驱动，需要自己实现。**
> 仓库只提供平台核心和空接口桩，不包含任何具体板卡的显示、触摸、按键、音频、I2C、TF/Q25、状态 LED 或 Wi-Fi 驱动。
> 即使 `idf.py build` 可以成功，空桩固件也不会显示画面或响应按键；请先实现 `platform/esp32/port_hw.c`（以及需要的音频、存储或网络接口），并按 [硬件端口说明](docs/HARDWARE_PORTING.md) 接入自己的硬件后再使用。

## 版本与目标

必须使用下面的上游源码和提交。只下载 PC 可执行文件是不够的。

| 项目 | 值 |
|---|---|
| 上游仓库 | `https://github.com/francisagust198/pokeemerald-zh` |
| 固定提交 | `f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af` |
| 目标平台 | ESP32-S3 |
| 游戏版本 | 宝可梦绿宝石中文 PC 移植版 |

本仓库的源码补丁是针对该提交生成的；换用其它提交时需要自行解决合并冲突。

## 环境要求

- Windows 10/11（`prepare.ps1` 目前是 Windows PowerShell 脚本）；
- Git for Windows；
- MSYS2 32 位 PC 工具链：`make`、`i686-w64-mingw32-gcc`、libpng 开发包和 `pkg-config`/`pkconf`；
- Python 3.9 或更高；
- ESP-IDF 5.5.x。

首次运行 `prepare.ps1` 会编译上游的 32 位 PC 工具并转换图形/声音素材，耗时可能达到数分钟到十余分钟。具体的 MSYS2 包名、安装方法、手动生成步骤和常见报错见 [构建文档](docs/BUILD.md)。

当前参考的 ESP-IDF 版本为 5.5.3；空实现也可以先通过 `idf.py build` 验证工具链。

## 快速开始

以下命令在 Windows PowerShell 中执行，并假设你要把两个仓库放在同一级目录下：

```powershell
# 1. 取得上游完整源码并检出固定提交（必须）
git clone https://github.com/francisagust198/pokeemerald-zh.git pokeemerald-zh
git -C .\pokeemerald-zh checkout f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af

# 2. 取得本仓库
git clone https://github.com/mldyyql/myled-public.git myled-public

# 3. 应用移植层和补丁，生成固件构建所需的资源与数据对象
powershell -ExecutionPolicy Bypass -File .\myled-public\scripts\prepare.ps1 `
    -Base .\pokeemerald-zh
```

`prepare.ps1` 会完成以下工作：

1. 为 32 位 PC 工具和素材转换建立 `pc_build` 目录；
2. 把 `overlay/` 的文件复制到上游工作树，并应用 `patches/0001-upstream-source.patch`；
3. 编译上游 PC 工具、转换图形/数据对象（不链接 PC 可执行文件）；
4. 生成中文字符映射、运行时字符串、字体和资源包；
5. 生成声音包、`songs_blob.S`、Xtensa 数据对象和 ESP32 资源包。

首次准备完成后，上游工作树根目录会出现 `.esp32-port-overlay` 标记。再次运行脚本时会保留你已经修改过的 `platform/esp32/port_hw.c` 等源码，只重新生成资源。只有使用 `-ForceApply` 才会重新覆盖 overlay 文件，请先备份自己的硬件实现。

## 接入你的硬件

本仓库没有现成的硬件驱动，需要自己实现。要真正运行，至少需要处理：

- `platform/esp32/port_hw.c`：实现显示和输入/触摸接口；
- `platform/esp32/board_config.h`：设置联机 UART 的编号、TX/RX 引脚和波特率；
- `platform/esp32/port_audio.c`：可选的音频输出；
- `platform/esp32/port_resources.c`：如果资源包不在内部 `storage` FAT 分区，替换这里的存储后端；
- `esp32/sdkconfig.defaults`、`esp32/partitions.csv`：按你的 Flash/PSRAM、控制台和分区布局调整。

显示/输入的接口语义、线程上下文和新增硬件组件的方法见 [硬件端口说明](docs/HARDWARE_PORTING.md)。

如果只需要先验证编译，可以暂时不实现这些接口直接构建；空桩能通过编译，但运行时不会显示画面或响应按键。

## 硬件建议

下面是一套面向 60 Hz 输出的参考配置，具体引脚和供电请以你选用的 ESP32-S3 模组、屏幕数据手册及原理图为准。

| 部件 | 建议 | 说明 |
|---|---|---|
| 主控模组 | ESP32-S3，16 MB Flash + 8 MB Octal PSRAM | 与默认 `sdkconfig.defaults` 一致；固件 rodata 约 9.3 MB，应用分区为 12 MB |
| 显示 | 240×240 IPS/TFT，8 位 8080/I80 并口屏，RGB565（例如 ST7789V 的并口版本） | 为 60 帧留出带宽余量；没有触摸 UI 时，240×160 原生屏更简单 |
| 输入 | 实体按键；触摸可选 I2C 电容触摸 | 仓库不包含触摸驱动；触摸需要映射成 `PORT_KEY_*` |
| 音频（可选） | I2S DAC/功放（如 MAX98357A、PCM5102） | 默认静音；实现 `platform/esp32/port_audio.c` 后启用 |
| 联机 | 3.3V TTL UART，双机交叉 TX/RX 并共地 | 默认 UART1、GPIO5/6、57600 8N1，可修改 |
| 电源 | 稳定 3.3V，建议预留 1 A 以上 | 屏幕背光功耗单独估算，做好去耦和共地 |

### 参考方案：240×240 并口屏

- 游戏原生画面是 240×160 RGB555。240×240 屏可按 1:1 居中显示，上下各留 40 像素；也可以把画面放到上方，把 80 像素集中到一侧做虚拟按键或状态栏。静态黑边只初始化一次，不要每帧重发。
- 带宽：240×160×2 字节约 76.8 KB/帧，60 帧约 4.6 MB/s；240×240 全屏约 115.2 KB/帧、约 6.9 MB/s。8 位并口在 20–40 MHz 下理论带宽为 20–40 MB/s，配合 ESP32-S3 的 LCD_CAM 并口和 DMA，足以在 16.7 ms 帧周期内送完一帧。
- 推荐 8 位并口（8 根数据线 + CS/DC/WR/RST 等）；16 位更快但占用更多 GPIO。购买时确认模块真正引出 8080/I80 并口信号，而不只是 SPI 引脚。
- 在 `PortHw_DisplayPresent()` 中使用 LCD_CAM 和 DMA；必要时先把画面复制到内部 RAM 的 DMA 缓冲，不要在呈现函数中逐像素写 GPIO。显示总线只是达到 60 帧的一个环节，还要给绘制和 PSRAM 访问留时间；构建后可以在串口日志中查看 `60f:` 帧率统计。
- 并口屏占用引脚较多。选模组时避开内部 Flash/Octal PSRAM 占用的引脚，并给 UART0 控制台、USB（GPIO19/20）、启动 strapping 引脚、联机 UART 和按键留出引脚。如果需要 10 个实体键，可以用行列扫描按键矩阵或 I2C IO 扩展器节省引线。

## 构建和烧录

准备好硬件接口后，在 ESP-IDF 5.5.x 的命令行环境中执行：

```powershell
cd .\pokeemerald-zh\esp32
idf.py set-target esp32s3
idf.py build
```

构建产物为：

```text
esp32\build\pokeemerald_francis.bin
esp32\build\bootloader\bootloader.bin
esp32\build\partition_table\partition-table.bin
esp32\build\storage.bin
```

按你的烧录方式刷入即可，例如：

```powershell
idf.py -p COMx flash
```

`set-target` 只需要执行一次。如果只修改了 `platform/esp32` 下的硬件适配而没改上游游戏源码，直接重新执行 `idf.py build` 即可；如果修改了地图、数据脚本或游戏源码，需要重新运行 `prepare.ps1` 生成对应的输入文件。

## 联机说明

当前联机实现通过两块 ESP32-S3 的 3.3V UART 连接，支持 2 人 Cable Club 交易和战斗；不支持 4 人联机、Union Room/RFU 无线、ESP32 Wi-Fi/蓝牙直连或与原版 GBA 连接。默认 UART、引脚、波特率和协议说明见 [联机接口文档](docs/ESP32_LINK_INTERFACE.md)。

## 目录结构

| 路径 | 内容 |
|---|---|
| `overlay/` | 相对于上游新增的文件：ESP32 平台层、硬件接口桩、构建文件、游戏源码、工具脚本和中文字符映射 |
| `patches/0001-upstream-source.patch` | 对上游已有源码的修改 |
| `scripts/prepare.ps1` | 应用补丁、编译 PC 资源工具并生成构建输入的脚本 |
| `docs/BUILD.md` | 工具链、完整构建步骤、可选 PC 工具和常见问题 |
| `docs/HARDWARE_PORTING.md` | 显示、输入、音频、存储和 UART 的移植说明 |
| `docs/ESP32_LINK_INTERFACE.md` | 双机联机协议、控制通道和支持范围 |

### 保留内容与不包含内容

平台核心保留了 UART 联机、NVS 存档/设置、RTC 模拟、内部 FAT 资源包读取、PSRAM 内存布局和音频空后端。

仓库不包含：具体板卡的显示/触摸/I2C/TF/Q25/Wi-Fi/状态 LED 驱动；预编译固件、ROM、游戏原始图形/声音、生成后的 `.4bpp/.lz/.latfont/.pak`、声音库、Xtensa `.o`、存档、Qt 运行库以及 PC 工具的可执行文件和中间产物。

### 可选 PC 工具

`overlay/tools/` 还包含用于联机和存档调试的可选 PC 工具源码：

- `trade_bot.c`、`build_trade_bot.cmd`；
- `bot_gui/`（Qt 6 Widgets 工程，不包含 Qt 运行库）；
- `flash_save.ps1`、`upgrade_nvs_partition.ps1` 及对应的 `.cmd` 包装；
- `poke_data.h`、`poke_*.tsv` 和生成脚本。

这些工具不属于固件构建所必需的部分，`prepare.ps1` 不会自动编译它们。构建和使用方法见 [构建文档](docs/BUILD.md) 的可选 PC 工具部分。

## 上游来源与致谢

本仓库的移植层、补丁和构建流程建立在以下项目之上：

- [pret/pokeemerald](https://github.com/pret/pokeemerald)：宝可梦绿宝石反编译工程；
- [gradenGnostic/pokeemerald-multiplatform](https://github.com/gradenGnostic/pokeemerald-multiplatform)：PC/多平台移植；
- [francisagust198/pokeemerald-zh](https://github.com/francisagust198/pokeemerald-zh)：中文 PC 移植，本仓库的源码补丁基于其提交 `f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af` 生成。

感谢这些项目的作者和贡献者。上游源码及游戏原始图形、音乐、文本等内容的版权和许可仍归各自权利人所有，本仓库不重新授权这些内容。

## AI 辅助说明

本仓库的新增移植层、部分补丁、工具脚本和文档在开发过程中使用了 AI 编程助手辅助生成和整理。维护者对这些内容进行审核后纳入仓库；最终发布内容由维护者负责。

本说明不改变上游项目的版权、许可证或非商业限制，也不构成对游戏内容、ROM 或第三方素材的授权。

## 许可与免责声明

- 本仓库新增的 ESP32-S3 平台层、补丁整理、工具脚本和文档目前没有附加独立的 LICENSE 文件；上游 `pokeemerald-zh` 的移植修改部分适用其自身的许可，该许可不覆盖上游反编译代码、游戏 IP 或第三方组件。
- 本仓库不授予游戏内容、音乐、角色、地名、美术素材或 ROM 的任何权利；上游源码、PC 移植、中文层、字体、界面资源和第三方组件分别遵循各自的权利与许可。
- 本项目是个人学习、研究与技术交流性质的非官方同人项目，禁止任何形式的商业使用；与 Nintendo、Creatures、GAME FREAK、The Pokémon Company、pret 等上游项目均无隶属、合作或授权关系。
- 本仓库不包含 ROM、官方游戏本体、游戏原始素材、预编译固件或存档；使用者需要自行取得上游源码并遵守其适用许可。请不要向本仓库提交 ROM、游戏素材、生成后的资源包、固件、存档或个人数据。
- 本仓库按现状提供，不提供任何明示或暗示的担保；使用本仓库、构建固件或运行游戏所产生的风险由使用者自行承担。
- 完整来源、上游许可范围和第三方内容说明见 [NOTICE.md](NOTICE.md)。
