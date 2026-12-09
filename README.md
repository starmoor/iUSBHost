[English](#english)

# iUSBHost

只想拿一部 iPhone 直接插 USB 线调试手头的设备——无论是工厂里的串口/PLC/CNC 控制器、嵌入式调试器（ST-Link / OpenOCD / DFU），或是另一台手机？

`iUSBHost` 为越狱后的 USB-C iPhone 提供一套完整的 USB Host 命令行工具集：补齐 iOS 上缺失的用户态串口驱动与虚拟串口桥、热插拔监听、设备复位与原始包调试、`lsusb`、Procursus `libusb` 权限解锁，以及 USB-C 主从与充电方向切换。

## 你能用它做什么

- **接串口调硬件 — `iusb-serial`**
  纯用户态驱动 CDC-ACM、FTDI、CP210x、CH340/341、PL2303 等常见 USB 转串口芯片及多口适配器，支持软件 RS-485 方向控制与自定义 VID/PID 映射。既可当终端直连，也能同时桥接到虚拟串口 PTY、TCP 和 Unix Socket 供多个客户端共享；内置自动波特率探测、板卡复位脉冲、断线无感重连和独立 JSON 控制通道，方便现场手调或接入上层远程网关。

- **控制 USB-C 主从与热插拔 — `usbrole`、`iusb-watch`**
  无需 `sudo` 手动切换 USB-C 数据主从和充电方向，支持切 Host 同时保持受电不反充。`iusb-watch` 可监听设备插拔和 PD 角色变化，自动切 Host、执行自定义脚本，或输出 NDJSON 事件流。

- **排障与原始包调试 — `iusb-ls`、`iusb-reset`、`iusb-xfer`**
  查看完整设备与端点描述符、对卡死外设做软复位或重置 USB-C 端口重新枚举，以及直接收发原始 Control / Bulk / Interrupt 传输排查未知协议。

- **解锁现有工具与二次开发 — `iusb-grant`、`libiuh.a`**
  为现有的 Procursus `libusb` 工具补齐 iOS 17+ 权限并无损重签，解决枚举返回 0 设备的问题。串口引擎与 USB-C 角色控制同时封装在纯 C 静态库 `libiuh.a` 中，供 C/C++/Rust 项目直接链接。

## 与 Procursus 原版 `libusb` 的关系

`iUSBHost` 是 Procursus 原版 `libusb-1.0-0` 的系统配套工具集（Companion Toolkit），不是 `libusb` 的替代品，通过 `Depends: libusb-1.0-0` 复用它，补齐 iOS 上缺失的串口、监控、调试、权限与端口角色能力：

| 能力 | Procursus 原版 `libusb-1.0-0` | `iUSBHost` |
|---|---|---|
| USB 数据传输（枚举 / Bulk / Control） | 原生提供 | 直接复用原版 |
| 用户态 USB 串口（终端 / PTY / TCP 桥） | 无 | `iusb-serial`（CDC/FTDI/CP210x/CH34x/PL2303） |
| 热插拔监听与自动切 Host | 无 | `iusb-watch` |
| 设备排查 / 复位 / 原始包调试 | 未提供 | `iusb-ls` / `iusb-reset` / `iusb-xfer` |
| iOS 17+ IOKit 权限解锁 | 无（缺 `AppleUSBHost*UserClient` 静默返回 0） | `iusb-grant` 无损补签 + 最小 entitlement 模板 |
| USB-C 主从与供电切换 | 无 | `usbrole`（及纯 C 库 `libiuh.a`） |

## 兼容环境

- **硬件**：USB-C 接口的 iPhone / iPad（已在 iPhone 15 Pro 直连及接 USB-C 扩展坞 + U 盘 / 外接键盘 / Android 手机实机验证）。`usbrole` 和 `iusb-reset --port` 仅限 USB-C 设备；Lightning 机型配合 Apple 相机转换器（OTG）时可尝试其余工具（未实测）
- **系统与越狱**：iOS 17.2 roothide（Dopamine）实测通过；运行时路径解析同时兼容 rootless（`/var/jb`）与 rootful（未实测）
- **运行时依赖**：Procursus `ldid`、`libusb-1.0-0`

## 快速上手

参见文末 [命令与实机输出 / Usage & Live Output](#usage--live-output) 与 [构建与打包 / Build & Packaging](#build--packaging)。

---

# English

Want to plug a USB cable straight into an iPhone to debug devices—an industrial USB-serial / PLC / CNC adapter, an embedded programmer (ST-Link / OpenOCD / DFU), or another phone?

`iUSBHost` is a USB Host CLI toolkit for jailbroken USB-C iPhones: it adds a user-space USB-to-Serial terminal and PTY/TCP bridge, hotplug monitor, device reset, raw transfer debugger, `lsusb`, `libusb` entitlement unlocking, and USB-C host/charging role control.

## What You Can Do With It

- **USB-to-Serial debugging — `iusb-serial`**
  User-space drivers for CDC-ACM, FTDI, CP210x, CH340/341, and PL2303 chips, including multi-port adapters, software RS-485 direction control, and custom VID/PID mapping. Works as an interactive terminal or bridges simultaneously to a PTY, TCP port, and Unix socket for multiple clients, with auto-baud probing, board reset pulses, seamless reconnect, and a JSON control socket for upper-layer gateways.

- **USB-C role control & hotplug automation — `usbrole`, `iusb-watch`**
  Switch USB-C data and charging roles without `sudo`, including Host mode while staying Power Sink. `iusb-watch` monitors attach/detach and PD role changes, auto-switches to Host, runs hooks, or emits NDJSON events.

- **Inspection, reset & raw transfers — `iusb-ls`, `iusb-reset`, `iusb-xfer`**
  Inspect full device and endpoint descriptors, soft-reset wedged peripherals or cycle the USB-C port to re-enumerate the bus, and send raw Control / Bulk / Interrupt transfers with hex dump output.

- **Unlock existing tools & embed in C — `iusb-grant`, `libiuh.a`**
  Add required iOS 17+ USB Host entitlements to existing Procursus `libusb` binaries without losing their original entitlements. The serial driver engine and USB-C role control are also exported as the pure-C static library `libiuh.a`.

## Relationship With Stock Procursus `libusb`

`iUSBHost` is a companion toolkit for stock Procursus `libusb-1.0-0`, not a replacement. It depends on `libusb-1.0-0` directly and provides the missing iOS serial, monitoring, debugging, entitlement, and port-role tools:

| Capability | Stock Procursus `libusb-1.0-0` | `iUSBHost` |
|---|---|---|
| USB transfers (enum / Bulk / Control) | Provided | Reused directly |
| User-space USB-Serial (TTY / PTY / TCP) | None | `iusb-serial` (CDC/FTDI/CP210x/CH34x/PL2303) |
| Hotplug monitor & auto-host | None | `iusb-watch` |
| Inspector / reset / raw transfers | Not in Procursus | `iusb-ls` / `iusb-reset` / `iusb-xfer` |
| iOS 17+ IOKit entitlement unlock | None (silently returns 0 devices) | `iusb-grant` lossless re-signer + minimal `.plist` templates |
| USB-C host & charging role | None | `usbrole` (and pure-C `libiuh.a`) |

## Compatibility

- **Hardware**: USB-C iPhone / iPad (verified live on iPhone 15 Pro, direct C-to-C and via a USB-C PD hub with flash drive, HID keyboard, and Android phone). `usbrole` and `iusb-reset --port` require USB-C; Lightning devices using an Apple Camera Adapter (OTG) may use the remaining tools (untested)
- **Jailbreak**: Verified on iOS 17.2 roothide (Dopamine); runtime path resolution also supports rootless (`/var/jb`) and rootful (untested)
- **Runtime dependencies**: Procursus `ldid`, `libusb-1.0-0`

---

## 命令与实机输出 / Usage & Live Output

```bash
# List connected USB devices & full endpoint descriptors
iusb-ls -vv
iusb-ls -d 0781:5588 --json

# User-space USB-to-Serial (list / probe / PTY / TCP / reconnect / live JSON control)
iusb-serial list --json
iusb-serial probe --auto-host
iusb-serial -b 115200 -f 8N1 --auto-host --reconnect --reset esp32
iusb-serial -b 9600 -f 8E1 --pty /tmp/ttyUSB0 --reconnect
iusb-serial -b 115200 --tcp 127.0.0.1:2000 --ctl /tmp/iusb0.ctl --reconnect

# Live control via Unix socket (no disconnect / no restart)
printf '{"cmd":"set_line","baud":921600}\n' | nc -U /tmp/iusb0.ctl
printf '{"cmd":"reset","preset":"esp32"}\n'  | nc -U /tmp/iusb0.ctl

# Monitor hotplug events & auto-switch to Host (human or NDJSON stream)
iusb-watch --auto-host
iusb-watch --auto-host --json

# Soft-reset a USB device or cycle the USB-C port
iusb-reset 0f39:0611
iusb-reset --port

# Read raw 18-byte USB Device Descriptor via Control transfer
iusb-xfer ctrl 0781:5588 0x80 0x06 0x0100 0x0000 18

# Unlock any existing Procursus libusb binary (preserves existing entitlements)
iusb-grant /path/to/your-libusb-tool

# USB-C PD host & charging role control
usbrole status
usbrole host --sink
usbrole charge in
usbrole menu
```

实机输出示例（iPhone 15 Pro 接 USB-C PD 扩展坞 + U 盘 + 外接键盘）/ Live output through a USB-C PD hub with flash drive & keyboard:

```text
$ iusb-ls -vv
Bus 000 Device 004: ID 0f39:0611 Heng Yu Technology Poker
  USB 2.00  Speed=12M (Full)  Port=3  MaxPower=500mA  Class=00/00/00  Serial=(unavailable)
  Interface 0: 03/01/01  EPs=1  HID-Keyboard
    EP 0x81  IN   Interrupt    MaxPacket=8     Interval=10
  Interface 1: 03/00/00  EPs=1  HID
    EP 0x82  IN   Interrupt    MaxPacket=8     Interval=10
Bus 000 Device 003: ID 0781:5588 SanDisk USB Extreme Pro
  USB 2.10  Speed=480M (High)  Port=2  MaxPower=0mA  Class=00/00/00  Serial=12345778E249
  Interface 0: 08/06/50  EPs=2  MassStorage
    EP 0x81  IN   Bulk         MaxPacket=512   Interval=0
    EP 0x02  OUT  Bulk         MaxPacket=512   Interval=0

$ iusb-xfer ctrl 0781:5588 0x80 0x06 0x0100 0x0000 18
Control IN: 18 byte(s)
0000  12 01 10 02 00 00 00 40  81 07 88 55 00 01 02 03  |.......@...U....|
0010  01 01                                             |..|

$ iusb-reset 0f39:0611
Reset OK: Bus 000 Device 004 (0f39:0611)
```

## 构建与打包 / Build & Packaging

```bash
# Cross-compile on macOS using Theos SDK (override SDK= if needed)
make

# Package .deb for rootless (iphoneos-arm64) and roothide (iphoneos-arm64e)
./packaging/build-deb.sh rootless
./packaging/build-deb.sh roothide
```

## 目录结构 / Repository Layout

```text
include/iuh/      Public C headers (usbrole.h, serial.h, jbpath.h, libusb_dyn.h)
src/libiuh/       Pure-C AppleHPMLib & USB-Serial driver engine (builds libiuh.a)
src/usbrole/      USB-C PD host & charging role CLI
src/iusb-grant/   Lossless entitlement merger & fresh-inode ldid re-signer
src/iusb-ls/      lsusb descriptor & endpoint inspector (--json / -vv)
src/iusb-serial/  User-space USB-to-Serial terminal & PTY/TCP bridge
src/iusb-watch/   USB hotplug & PD role monitor (--auto-host / hooks)
src/iusb-reset/   USB device soft reset & USB-C port role cycle
src/iusb-xfer/    Raw USB Control / Bulk / Interrupt transfer debugger
entitlements/     Minimal verified .plist templates
packaging/        rootless & roothide .deb build script
```

## License

MIT
