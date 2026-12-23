# 硬件端口说明

本公开版只包含通用 ESP32 平台核心和**硬件接口空桩**。
原来的 ST7796 LCD、GT911 触摸、虚拟手柄、I2C/TF/Q25/Wi-Fi 等板级驱动不在仓库中。
下载者需要根据自己的 ESP32-S3 板和显示/输入硬件实现接口。

本文档中的路径都相对于应用 overlay 后的底座目录。

## 需要修改的文件

| 文件 | 用途 |
|---|---|
| `platform/esp32/port_hw.c` | 显示和按键/触摸输入的唯一必需实现文件；当前是空桩 |
| `platform/esp32/board_config.h` | 联机 UART 的 UART 编号、TX/RX 引脚、波特率 |
| `platform/esp32/port_audio.c` | 可选音频输出 |
| `platform/esp32/port_resources.c` | 可选资源存储后端；默认使用内部 `storage` FAT 分区 |
| `esp32/sdkconfig.defaults` | Flash/PSRAM、控制台、缓存和编译选项 |
| `esp32/partitions.csv` | 应用、NVS、资源包分区 |
| `esp32/main/CMakeLists.txt` | 添加自己的驱动组件依赖/源文件 |

`prepare.ps1` 将这些文件复制到工作树后，可以直接在底座中修改。再次运行
`prepare.ps1` 且未使用 `-ForceApply` 时，不会覆盖已经存在的 overlay 文件。

## 显示接口

接口在 `platform/esp32/port_hw.h` 中：

```c
esp_err_t PortHw_DisplayInit(void);
void PortHw_DisplaySetBacklight(uint8_t percent);
esp_err_t PortHw_DisplayPresent(const uint16_t *rgb555);
```

坐标和颜色固定为 GBA 原生帧：

- 尺寸：240 × 160 逻辑像素；
- 每个像素是 `uint16_t`，GBA 15 位颜色：
  - bits 0..4 = red
  - bits 5..9 = green
  - bits 10..14 = blue
  - bit 15 未使用
- `PortHw_DisplayInit()` 在启动时、游戏任务开始前调用一次；
  返回值会记录到日志，但不会阻止游戏继续启动。
- `PortHw_DisplaySetBacklight(100)` 在初始化后调用一次；可选实现。
- `PortHw_DisplayPresent()` 在每个完成帧后调用，标称 60 Hz；
  帧缓冲由平台拥有，可能在下一次呈现前被覆盖。**如果需要异步传输，
  在你的实现中先拷贝帧**，不要保存指针等稍后再读。
- 面板可能是其它分辨率/方向/颜色格式。缩放、旋转、边缘填充或
  RGB565 转换都属于你的实现。现有 MyLED 的 480×320 显示和虚拟手柄边框
  不再由平台提供。
- 返回 `ESP_OK` 或 `ESP_FAIL` 等值；失败会被平台记录，不会停止游戏。

可以保留上面的接口签名，也可以在项目内部加一个全局帧缓冲/队列，
让 `PortHw_DisplayPresent()` 尽快返回并在自己的 DMA 任务/中断中传输。

## 输入/触摸接口

```c
void PortHw_InputInit(void);
uint16_t PortHw_ReadKeys(void);
```

- `PortHw_ReadKeys()` 返回**按下为 1** 的 GBA 键位掩码：
  `PORT_KEY_A`、`PORT_KEY_B`、`SELECT`、`START`、方向键、`L`、`R`；
  无按键返回 0。
- 游戏在读取输入时轮询它；平台会把同一状态同步写入模拟的
  `REG_KEYINPUT` 寄存器。
- 实体按键可直接读取 GPIO；触摸屏应在自己的输入任务中读取触摸事件，
  经过命中测试/映射后维护一个按键位掩码，由 `PortHw_ReadKeys()` 返回。
  触摸驱动、虚拟手柄布局和去抖策略由你决定。
- 回调运行在游戏任务上下文；不要在里面阻塞很久或等待显示 DMA。
  如果硬件读取较慢，可在自己的任务中更新缓存掩码。
- 支持多键同时按下：按位 OR。

旧公开版中的“GT911 触摸 → 虚拟按键”实现未包含；触摸映射完全由你的
`PortHw_ReadKeys()` 实现决定，因此可在自己的屏幕适配层里绘制任意
屏幕虚拟按键，而不需要修改平台核心。

## 联机 UART

`platform/esp32/board_config.h`：

```c
#define PORT_LINK_UART_NUM 1
#define PIN_LINK_TX        5
#define PIN_LINK_RX        6
#define PORT_LINK_BAUD     57600
```

这些是示例值，可按硬件修改。联机传输由
`src/platform/port_link.c` 实现，使用 ESP-IDF UART 驱动，在
`UART1` 上使用 3.3V TTL、57600 8N1；两块板需要 TX/RX 交叉并共地。
控制台（通常 UART0）和联机 UART 不能共用同一个 UART/引脚。

该接口不是板级外设驱动：它是项目核心的联机传输。若你的板子无法使用
UART1/示例引脚，可以修改宏，或替换 `src/platform/port_link.c` 中的
ESP32 传输函数。协议和限制见 [ESP32_LINK_INTERFACE.md](ESP32_LINK_INTERFACE.md)。

## 可选音频

`platform/esp32/port_audio.c` 是空后端：

- `PortAudio_Init()` 初始化音频硬件（可选）；
- `Platform_QueueAudio(float *buffer, s32 bytes)` 接收游戏混音器的
  交错立体声 32 位浮点采样。第二个参数是字节数，不是采样数；
- 当前平台调用后会丢弃采样，游戏静音运行。

如果不需要声音，可以保留空实现。若实现 I2S DAC、PCM5102、PWM 等，
在 `Platform_QueueAudio()` 中按字节数转换/拷贝到你的音频队列或 DMA。
不要在音频回调里直接做长时间阻塞操作。

## 资源存储

默认 `platform/esp32/port_resources.c`：

1. 挂载内部 `storage` FAT 分区到 `/assets`；
2. 加载 `/assets/a.pak` 中的汉字字库与运行时字符串表；
3. 通过 `PortResources_Init/Get/Read` 提供给游戏。

如果资源在 TF 卡、另一颗 Flash、LittleFS 或网络缓存中，可以替换
`PortResources_*` 的实现，只要最终调用
`PortAssetPack_InitFile()`/`PortAssetPack_Init()` 并指向你的 POSIX 路径或内存包。
构建流程会生成 `esp32/assets/a.pak` 并可被 CMake 嵌入 FAT 分区；
`esp32/partitions.csv` 中的分区大小需要匹配。

TF/Q25/SD 的板级驱动没有包含在公开仓库中，需要你自行添加。

## 控制台、内存和分区

`esp32/sdkconfig.defaults` 给出了参考配置：

- ESP32-S3，16 MB Flash，8 MB 八线 PSRAM；
- 32 KB 指令缓存、64 KB 数据缓存；
- UART0 主控制台，USB Serial/JTAG 副控制台。

你的模组可能使用不同 Flash/PSRAM/控制台。请用
`idf.py menuconfig`（或修改 defaults）适配，同时保持：

- game rodata 约 9 MB，需要足够 Flash，并要保证 PSRAM 正常运行；
- `factory` 应用分区当前为 12 MB；
- NVS 分区需要容纳 128 KiB 存档的副本写入；
- `storage` FAT 分区至少能放下生成的 `a.pak`。

如果 ESP32-S3 模组的 PSRAM 模式不同（quad vs octal）、没有 PSRAM、或者
Flash 容量不同，固件内存布局会变化，需要重新评估分区和加载方式。

## 添加自己的驱动组件

公开工程没有 `esp32/components` 下的 LCD/触摸组件。有两种方式接入：

1. 直接在 `platform/esp32/port_hw.c` 中写代码并添加源文件到
   `esp32/main/CMakeLists.txt` 的 `SRCS`；
2. 在 `esp32/components/` 新建 ESP-IDF 组件，然后在
   `esp32/main/CMakeLists.txt` 的 `REQUIRES` 中加入组件名及需要的 IDF
   组件（如 `esp_lcd`、`esp_driver_spi`、`esp_driver_gpio`、`esp_driver_i2c`）。

注意不要同时保留空桩和另一份定义相同 `PortHw_*` 符号的源文件。
当前 `port_hw.c` 由 CMake 无条件加入 `SRCS`；如果换成独立文件，请同时从
`SRCS` 中移除空桩或直接编辑空桩。

`idf.py build` 前必须先成功运行 `prepare.ps1`，否则会缺少：
转换后的素材、中文 charmap、Xtensa 数据对象、声音 `songs_blob.S` 等。

## 构建验证建议

1. 先用空桩运行 `idf.py build`，确认工具链和平台层可编译；
2. 实现显示初始化后，先检查串口日志中的 `PortHw_DisplayInit`/呈现日志；
3. 检查每个 VBlank 是否调用 `PortHw_DisplayPresent()`，并确认帧缓冲在
   下一次覆盖前已被拷贝或传输；
4. 用你的显示测试确认 240×160 画面方向、颜色和缩放；
5. 用按键/触摸实现检查 A/B/方向/Start/Select 的位映射；
6. 两块板分别刷入后，交叉 TX/RX、连接 GND，再按联机文档进入 Cable Club
   测试。PC 端 `trade_bot` 可做单板测试（serial 0 合成伙伴）。

联机只支持 2 人 Cable Club；4 人、Union Room/RFU 无线未实现。
如果使用自己的硬件驱动，请在发布 fork 时保留上述接口和许可证/来源说明。
