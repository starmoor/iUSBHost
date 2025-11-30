[English](#english)

# iUSBHost

只想拿一部 iPhone 直接插 USB 线调试手头的设备——无论是工厂里的串口/PLC/CNC 控制器、嵌入式调试器（ST-Link / OpenOCD / DFU），或是另一台手机？

`iUSBHost` 为越狱后的 USB-C iPhone 提供一套完整的 USB Host 命令行工具集：补齐 iOS 上缺失的用户态串口驱动与虚拟串口桥、热插拔监听、设备复位与原始包调试、`lsusb`、Procursus `libusb` 权限解锁，以及 USB-C 主从与充电方向切换。

## 你能用它做什么

- **`iusb-serial`**（串口驱动已抽入纯 C 库 `libiuh.a`）：用户态 USB 转串口终端与桥接工具（支持 CDC-ACM / FTDI / CP210x / CH340/341 / PL2303 及多口芯片选口），支持直连、`--pty` 虚拟串口（自动同步 `termios` 波特率/帧格式）、`--tcp` 转发、`--reconnect` 断线无感重连、`--auto-host` 自动无反充切 Host、`probe` 自动波特率探测、`--reset` 板卡复位脉冲，以及 `--ctl <sock>` 实时 JSON 控制通道供上层网关动态调参。
- **`iusb-watch`**：实时监听 USB 设备插拔和 PD 角色变化，支持 `--auto-host` 插入设备时自动切 Host、`--on-attach` / `--on-detach` 触发脚本，以及 `--json`（NDJSON 事件流，附带串口驱动识别）。
- **`iusb-ls`**：iOS 版的 `lsusb`，支持 `-v` / `-vv`（查看速度、供电、接口与完整端点描述符）、`-d VID:PID` 过滤和 `--json` 输出。
- **`iusb-reset`**：对卡死的 USB 外设发起软复位（`libusb_reset_device`），或 `--port` 切换一次 USB-C 端口角色重新枚举总线。
- **`iusb-xfer`**：发送原始 USB Control / Bulk / Interrupt 传输并 hex dump，方便排查未知设备描述符或自定义协议。
- **`iusb-grant`**：给现有的 `libusb` 命令行工具补齐 iOS 17+ 所需的 USB Host 权限并重签，解决 `libusb` 枚举不到设备的问题。
- **`usbrole`**（附带 C 库 `libiuh.a`）：手动切换 USB-C 主从与供电方向（如 `usbrole host --sink` 或 `usbrole menu`），无需 `sudo`。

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

- **`iusb-serial`** (driver engine also exported in pure-C `libiuh.a`): User-space USB-to-Serial terminal and bridge (CDC-ACM, FTDI, CP210x, CH340/341, PL2303, plus multi-port interface selection); supports interactive terminal, `--pty` virtual serial with live `termios` sync, `--tcp` server, `--reconnect` across USB resets, `--auto-host` (Host + Sink), `probe` auto-baud detection, `--reset` board reset presets, and `--ctl <sock>` live JSON control channel for upper-layer gateways.
- **`iusb-watch`**: Live USB hotplug and USB-C PD role monitor with `--auto-host`, `--on-attach` / `--on-detach` hooks, and `--json` NDJSON event stream (including serial driver detection).
- **`iusb-ls`**: An `lsusb` for iOS with `-v` / `-vv` (speed, power, interfaces, full endpoint descriptors), `-d VID:PID` filtering, and `--json` output.
- **`iusb-reset`**: Soft-reset a wedged USB device (`libusb_reset_device`) or cycle the USB-C host port (`--port`) to re-enumerate the bus.
- **`iusb-xfer`**: Send raw USB Control / Bulk / Interrupt transfers with hex dump output for inspecting descriptors and custom protocols.
- **`iusb-grant`**: Adds the required iOS 17+ USB Host entitlements to existing `libusb` binaries and re-signs them, fixing the 0-device enumeration issue.
- **`usbrole`** (with C library `libiuh.a`): Manually switches USB-C host and charging roles (e.g. `usbrole host --sink` or `usbrole menu`) without `sudo`.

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
