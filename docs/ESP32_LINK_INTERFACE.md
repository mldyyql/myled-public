# ESP32 双机联机接口说明

本文档描述移植层的联机传输、块协议和控制通道。实现代码主要在
`src/platform/port_link.c`、`src/link.c` 和 `src/cable_club.c`。

## 范围

- 支持两块 ESP32-S3 板通过 3.3V UART 直连，进行 Cable Club 的 2 人交易、
  2 人单打和 2 人双打；
- 不支持 4 人联机、Union Room、RFU 无线，也不支持从 ESP32 直接和
  原版 GBA 连接；
- PC 端 `trade_bot` 使用同一个传输实现，但以串口 0 表示合成伙伴；
  它用于单板交易调试，不是完整游戏客户端；
- 两端应使用同一套联机实现。没有控制帧/能力交换的旧固件不在兼容范围内。

## 物理接口

默认 UART1，引脚和波特率在 `platform/esp32/board_config.h`：

```c
#define PORT_LINK_UART_NUM 1
#define PIN_LINK_TX        5
#define PIN_LINK_RX        6
#define PORT_LINK_BAUD     57600
```

板 A TX → 板 B RX，板 A RX → 板 B TX，并连接 GND。使用 3.3V TTL。
UART0/板载 USB-UART 通常用于日志/烧录，不要把它当作联机口。
控制台日志的 tag 是 `portlink`。

## 6 字节传输帧

除 HELLO 外，普通帧固定 6 字节：

```text
Type Seq A B Aux Crc
```

- `Crc` 是前 5 字节的异或；
- `Seq` 每发送一条新帧递增；
- `A5` 链路数据帧的 `A/B` 是一个 16 位链路字（低字节在前），
  `Aux` 必须为 0，否则丢弃；
- UART 传输会对块帧按相同序号重复发送一份，接收端去重；
  PC/TCP 路径的行为不影响游戏语义。

帧类型：

| Type | 名称 | 用途 |
|---|---|---|
| `0x48` | HELLO | 建立传输连接并协商主从 |
| `0xA5` | LINK_DATA | 传递一轮 GBA 链路字 |
| `0x42` | BLOCK_START | 块开始；`A/B` 是块长度 |
| `0x44` | BLOCK_DATA | 块数据，每帧 2 字节 |
| `0x43` | BLOCK_END | 块结束 |
| `0x4C` | CTRL_START | 控制帧开始 |
| `0x4D` | CTRL_DATA | 控制数据，每帧 2 字节 |
| `0x4E` | CTRL_END | 控制帧结束；`A/B` 是 CRC16 |

### HELLO 与主从

HELLO 格式：

```text
48 serial[0] serial[1] serial[2] serial[3] crc
```

双方比较 32 位 serial：较小的一方成为主机（id 0），较大的一方成为从机
（id 1）。ESP32 侧 serial 由芯片 MAC、随机数和时间混合，并保证非 0；
serial 0 留给 PC 交易 bot 的合成伙伴。若日志出现
`LINK HELLO SAME-SERIAL`，先检查 TX/RX 是否自环、短路，或两端是否运行了
同一份旧镜像。

HELLO 只表示传输层连通，之后还要经过 GBA 链路的 `0x8FFF`（主机）/
`0xB9A0`（从机）握手。

## 链路字与块传输

`PortLink_Tick()` 每个链路周期发送一个 `0xA5` 帧并等待对端。
虚拟 4 槽总线中，本端发送字写入本端槽，收到的字写入对端槽；
2 人模式下其余槽位为 `0xFFFF`（断开/空槽）。
为兼容错过初始握手的对端，传输层会在有限时间/次数内向只收到链路字
但尚未进入块/控制模式的对端回应 A5。

块由以下帧组成：

```text
BLOCK_START  seq len_lo len_hi 00 crc
BLOCK_DATA   seq byte0  byte1  00 crc
BLOCK_END    seq 00     00     00 crc
```

- 接收缓冲最大 512 字节；超过长度的块丢弃；
- 奇数长度块会在传输中补 0 字节，接收端接受 `len` 或 `len+1`，
  只向调用者返回原始长度；
- 自己发出的块也会回环到本端接收槽，模拟 GBA 多机链路广播自己的命令；
- 调用者必须持续消费块/控制队列，否则队列阻塞后续训练家卡或战斗数据。

## 控制通道

控制通道和块数据共用同一条字节流。控制帧：

```text
CTRL_START seq len_lo len_hi cmd crc
CTRL_DATA  seq byte0 byte1 word_index crc
CTRL_END   seq crc16_lo crc16_hi 00 crc
```

- 负载长度不超过 32 字节且必须为偶数；
- `CTRL_END` 的负载校验是 CRC16-CCITT（初值 `0xFFFF`，多项式 `0x1021`）；
- 接收端在控制模式下校验负载和 CRC，再交给上层。

命令：

| 命令 | 值 | 负载 |
|---|---|---|
| `CAPS` | 0 | 能力位 + 版本（当前版本 1） |
| `PLAYER_INFO` | 1 | 当前游戏的 `struct LinkPlayer`（28 字节） |
| `LINKUP_REQ` | 2 | `nonce`（u16）+ 本端 `linkType`（u32） |
| `LINKUP_RSP` | 3 | 相同 `nonce` + 对端 `linkType` |
| `TRADE_SYNC_REQ` | 4 | `sync_id`（u16） |
| `TRADE_SYNC_ACK` | 5 | 相同 `sync_id` |

能力位：

| 位 | 名称 | 含义 |
|---|---|---|
| 0 | `PORT_LINK_CAP_LINK_PLAYER` | 对端会发送真实 LinkPlayer |
| 1 | `PORT_LINK_CAP_LINKUP_SYNC` | 支持 linkup 模式同步 |
| 2 | `PORT_LINK_CAP_TRADE_SYNC` | 支持交易菜单阶段同步 |

## 当前行为

- 真实游戏对端会等待能力交换和 linkup 就绪，不再在固定帧数后假成功；
  因此一方可以先进入 Cable Club 等待另一方入场；
- 只有 `HELLO serial == 0` 的 PC `trade_bot` 保留旧的约 180 帧合成伙伴回退；
- 在交换队伍/训练家卡数据前、以及交易菜单激活前设置同步屏障，
  避免一方提前读取另一方还没到达的队伍数据或错误推进菜单；
- 交易取消/退出使用真实的对端确认，不再靠固定超时；
- PC 构建和 ESP32 构建共用这套传输/控制代码；PC 端用 TCP 或串口调试。

## 实测/验证范围

- 双机交易（交换、取消、退出）以及一方先入场等待另一方，已在参考硬件上验证；
- 双机战斗的实机 UART 流程仍应由使用者在自己的硬件上验证；
- PC 交易 bot 支持通过串口 0 的单板测试；bot 侧和游戏侧日志可用于排查
  HELLO、握手和块重传/去重问题。

## 相关文件

- `platform/esp32/board_config.h`：UART/引脚/波特率；
- `src/platform/port_link.c`：UART/TCP 传输、HELLO、块/控制帧；
- `include/port_link.h`：能力位和协议常量；
- `src/link.c`、`src/cable_club.c`：游戏链路、训练家卡、交易和联机流程。
