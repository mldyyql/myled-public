# 构建与资源生成

本文档说明如何从上游 `pokeemerald-zh` 工作树生成 ESP32-S3 固件。
显示/输入等硬件接口说明见 [HARDWARE_PORTING.md](HARDWARE_PORTING.md)。

## 参考环境

- Windows 10/11，Git for Windows；
- MSYS2 32 位 MinGW 工具链（`i686-w64-mingw32-gcc`、`make`、`libpng` 开发包、
  `pkg-config`）；
- Python 3.9 或更高；
- ESP-IDF 5.5.x（ESP32-S3 目标；本仓库使用 5.5.3 验证）。

资源准备会复用上游的 32 位 PC 构建流程，但**不会链接或运行 PC 可执行文件**。
因此不需要 SDL2 运行库或 ImageMagick；只需要能编译上游 32 位 C 代码和素材转换工具。
如果你已经能按上游文档构建 PC 版，则现有的 MSYS2 环境通常已经满足要求。

在 MSYS2 中，以下包（或上游文档对应的包）提供 32 位工具链和工具编译依赖：

```sh
pacman -S --needed make git \
    mingw-w64-i686-gcc mingw-w64-i686-binutils \
    mingw-w64-i686-libpng mingw-w64-i686-pkgconf
```

如果 `make prepare-assets` 在编译 `tools/` 时报 `png.h: No such file` 或
`pkg-config: No such file`，通常就是缺少最后两个包。请以你所用 MSYS2 仓库中的
实际包名为准。

## 1. 准备上游底座

必须使用固定提交 `f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af`：

```powershell
git clone https://github.com/francisagust198/pokeemerald-zh.git pokeemerald-zh
cd pokeemerald-zh
git checkout f1b0b1cb19d0293751a4765f6ab20f2ac7ee98af
cd ..
```

只克隆本仓库是不够的：`src/`、`include/` 的大部分源码和 `graphics/`、`sound/`、
`data/` 下的原始资产都来自上游底座。本仓库不复制它们。

## 2. 应用 overlay 并生成输入

```powershell
powershell -ExecutionPolicy Bypass -File .\myled-public\scripts\prepare.ps1 `
    -Base .\pokeemerald-zh
```

常用参数：

| 参数 | 说明 |
|---|---|
| `-Base <path>` | 必需的完整上游工作树 |
| `-Msys2Root <path>` | 默认 `C:\msys64`；用于查找 `usr\bin\make.exe` 和 `mingw32\bin` |
| `-Python <path-or-name>` | 默认 `python`；生成脚本使用同一个解释器启动子脚本 |
| `-Jobs <n>` | 并编译数，默认 8 |
| `-XtensaBin <path>` | 数据对象生成找不到 Xtensa 汇编器时指定其所在目录或 `xtensa-esp32s3-elf-as.exe` 路径 |
| `-AllowOtherBase` | 跳过固定提交检查（补丁仍可能失败） |
| `-ForceApply` | 重新复制 overlay 并应用补丁；会覆盖 `port_hw.c` 等文件 |

脚本首次运行后会写入底座根目录的 `.esp32-port-overlay`。之后再次运行不会重写
overlay 源文件（因此保留你写的 `platform/esp32/port_hw.c`），只重新生成资源。
如果要在更新公开仓库后重新叠加，请先备份你修改过的文件，再使用 `-ForceApply`。

首次准备会编译 32 位 PC 工具并转换全部原始图形/声音输入，可能耗时数分钟到十
余分钟；后续在同一工作树上运行会利用已生成文件增量跳过，但仍然会重新执行
Python 资源/数据生成步骤。构建日志会直接输出到终端。

脚本大致执行：

1. 将上游根文件与 `asm/constants/data/graphics/sound/resources/tools` 复制到
   `pc_build/`，并建立指向 `../src`、`../include` 的 junction；
2. 复制 `overlay/` 并应用 `patches/0001-upstream-source.patch`；
3. 在 `pc_build` 运行 `make prepare-assets`（工具、转换素材、PC 数据/声音对象）；
4. 运行 `tools/make_runtime_resources.py`（字符映射、运行时翻译表、字库、资源包）；
5. 运行 `tools/build_sound_pack.py`（声音包、便携版 `songs_blob.S`、C 表）；
6. 运行 `tools/gen_esp32_data.py`（Xtensa 数据对象）。

### 手动复现生成步骤（维护/排错用）

以下命令在底座根目录执行，并假设已按脚本方式把 MSYS2 的
`mingw32\bin`、`usr\bin` 加入 PATH：

```powershell
make -C pc_build -f Makefile_pc -j8 `
    TARGET_PLATFORM=PLATFORM_WIN32 LD_SCRIPT=ld_script_modern.ld `
    C_SUBDIR=../src prepare-assets

python tools\make_runtime_resources.py --upstream . --project .
python tools\build_sound_pack.py --project-root .

python tools\gen_esp32_data.py `
    --root pc_build --out-dir esp32\data `
    --cpp C:\msys64\mingw32\bin\i686-w64-mingw32-cpp.exe `
    --msys-prefix C:\msys64 `
    --rodata-objects battle_ai_scripts,battle_anim_scripts,battle_scripts_1,battle_scripts_2,contest_ai_scripts,field_effect_scripts,mystery_event_script_cmd_table `
    --include-berry-fix-data `
    --aif2pcm pc_build\tools\aif2pcm\aif2pcm.exe --jobs 8
```

`prepare-assets` 是 overlay 的 `pc_build/Makefile_pc` 新增的目标；它编译 PC 数据/声音
对象和转换后的图形，但不执行最终链接，因此不依赖 PC 窗口/音频运行库。

生成的以下内容**不提交到本仓库**，由上述步骤在工作树中产生：

- `assets/strings.bin`、`assets/a.pak`；
- `pc_build/assets/`、`pc_build/build/`；
- `native/sound/`、`src/port_sound_pack.c`；
- `esp32/data/*.o`、`esp32/assets/a.pak`；
- `tools/charmap_runtime.txt`。

`overlay/pc_build/charmap.txt` 是公开仓库中保留的冻结编译输入。资源生成步骤会用
上游 charmap 重新生成一份并覆盖当前工作树中的副本；结果应与仓库中保留的文本一致
（`tools/gen_charmap_gb2312.py` 也保留在 overlay 中用于维护）。

## 3. 实现硬件接口

在构建前按 [HARDWARE_PORTING.md](HARDWARE_PORTING.md) 修改：

- `platform/esp32/port_hw.c`（显示/输入，当前为空桩）；
- `platform/esp32/board_config.h`（联机 UART）；
- 可选的 `platform/esp32/port_audio.c`、`platform/esp32/port_resources.c`；
- 必要时 `esp32/sdkconfig.defaults` 和 `esp32/partitions.csv`。

空桩也能通过编译，但不会显示画面或读取按键。

## 4. 用 ESP-IDF 构建

先打开 ESP-IDF 5.5.x 的命令行环境（使 `idf.py` 和 Xtensa 工具链在 PATH 中），然后：

```powershell
cd .\pokeemerald-zh\esp32
idf.py set-target esp32s3
idf.py build
```

`set-target` 只需执行一次。`sdkconfig.defaults` 中的参考配置为 16 MB Flash、8 MB
八线 PSRAM；如果你的模组不同，请先修改它或运行 `idf.py menuconfig`。

构建产物：

```text
esp32\build\pokeemerald_francis.bin
esp32\build\bootloader\bootloader.bin
esp32\build\partition_table\partition-table.bin
esp32\build\storage.bin
```

烧录由你的工具链/串口完成，例如在 ESP-IDF 环境中使用：

```powershell
idf.py -p COMx flash
```

不要把这套公开仓库里的硬件接口空桩当作可直接运行的固件；请先实现显示和按键/触摸
适配，或仅在串口日志上验证启动。

`prepare.ps1` 会把 `-Msys2Root` 写入 `pc_build\.msys2_root`，ESP-IDF 的 preproc
launcher 会读取它来设置 `preproc.exe` 的运行时 DLL 搜索路径；也可以设置环境变量
`POKE_MINGW_BIN` 覆盖。

## 常见问题

### `git apply` 失败

确认底座是固定提交且没有手工改动需要打补丁的 `src/`、`include/` 文件：

```powershell
git -C pokeemerald-zh rev-parse HEAD
git -C pokeemerald-zh status --short
```

不要在同一棵树上叠加到 GPE `pokeemerald-esp32-standalone` 底座；本仓库的 overlay
只针对上游 `francisagust198/pokeemerald-zh`。

### 编译 `tools/` 时缺少 `png.h` / `pkg-config`

安装 MSYS2 32 位 libpng 开发包和 pkg-config/pkconf（见本文开头），然后重新运行
`prepare.ps1`。如果使用其它安装路径，尝试重新打开 MSYS2 MINGW32 环境或确认
`C:\msys64\mingw32\bin` 是否在 PATH 中。

### 数据对象生成找不到 Xtensa 汇编器

打开过 ESP-IDF 环境通常能自动找到。否则设置 `IDF_TOOLS_PATH`，或传入例如：

```powershell
-XtensaBin "C:\Espressif\tools\xtensa-esp-elf\esp-14.2.0_20251107\xtensa-esp-elf\bin"
```

目录或 `xtensa-esp32s3-elf-as.exe` 均可。

### 路径中包含空格

上游 32 位 makefile 对空格兼容性不佳，建议把底座和本仓库放在不含空格的路径下。

### 为什么 `idf.py build` 之前必须有 `prepare.ps1` 的结果

ESP-IDF 端需要上游转换后的图形/数据文件、扩展 charmap，以及由上游数据生成的
Xtensa 数据对象和 `songs_blob.S`。这些文件不在公开仓库里，否则会等同于分发游戏
素材或预编译数据；`prepare.ps1` 会在你的上游工作树中生成它们。

## 可选 PC 工具

以下工具保留在 `overlay/tools/`，与固件构建相互独立：

- `trade_bot.c` / `build_trade_bot.cmd`：需要 Windows C 工具链（脚本使用 VS C）；
- `bot_gui/`：Qt 6 Widgets 工程，使用 CMake 构建；不包含 Qt 运行库；
- `flash_save.ps1` / `upgrade_nvs_partition.ps1` 及 `.cmd`：需要 Python 的 `esptool`
  和 `esp_idf_nvs_partition_gen`，并假设参考分区布局（`esp32/partitions.csv`）；
  在新版脚本中串口必须通过 `-Port COMx` 显式传入；
- `poke_data.h`、`poke_*.tsv`：上述工具的 Gen 3 数据表，`gen_poke_data.py` 可重新生成。

这些工具默认不会由 `prepare.ps1` 构建，也不是烧录/运行固件的前置条件。

## 已知实现事项

- 本公开流程按 Windows + MSYS2 + ESP-IDF 编写。Linux/macOS 用户需要自行调整
  路径、工具链和脚本；当前没有另附一份 POSIX 版本。
- 为保持与当前工程构建结果一致，公开版保留了原工程的 GB2312 扩展 charmap
  （`overlay/pc_build/charmap.txt`）。上游自带的 `charmap.txt` 是另一套
  2 字节方案；两套映射不能混用。如果以后要统一到上游的文本编码，需要单独
  迁移代码中的中文常量和改字库流程，而不是只替换 charmap。
- 数据对象生成采用当前工程的内存布局（7 个对象保留 `.rodata` 段），并按
  当前固件兼容性补入 Berry Fix 数据；生成物会带较少的局部宏符号，但不影响链接。
- 可选 PC 工具源码是旧版仓库内容的保留项；它们假定参考硬件/分区布局，并且
  未由 `prepare.ps1` 自动验证或构建。
