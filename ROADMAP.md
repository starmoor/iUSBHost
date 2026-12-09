# iUSBHost Roadmap

> 定位：`iUSBHost` 专注做好 **L1（iOS 越狱 USB Host & USB 串口底座）**，保持纯 C、零重依赖、设备无关；L2–L4（AI-Native 远程硬件网关、移动端自主硬件 Agent、硬件调试专用 Generative UI）在独立上层仓库构建并消费本仓库的 CLI / `libiuh.a`。
>
> 原则：**严格区分“真机实测通过”与“已实现但未实板验证”**，未实测项一律明确标注；吸收 Android/iOS 竞品的真实工程经验，但不重复造低价值旧轮子。

---

## 一、现状总览（截至 `v0.3.0`）

### 1. 已完成且真机实测通过

> 测试环境：iPhone 15 Pro，iOS 17.2 roothide（Dopamine），直连 USB-C 及经由 USB-C PD 扩展坞连接 U 盘 / 外接 HID 键盘 / Android 手机。

| 模块 | 能力 | 实测状态 |
|---|---|---|
| `usbrole` + `libiuh.a` | USB-C PD 角色切换（`SWDF`/`SWUF`/`SWSr`/`SWSk`，Host 与 Sink 供电独立不反充，非 `root` 可用） | 真机通过 |
| `iusb-grant` | 无损合并 entitlement + 新 inode 原子重签（绕过 iOS 17+ AMFI vnode 缓存 `SIGKILL 137`） | 真机通过 |
| `iusb-ls` | 设备枚举、`-v`/`-vv` 完整端点描述符、`-d VID:PID` 过滤、`--json` | 真机通过 |
| `iusb-xfer` | 原始 Control / Bulk / Interrupt 传输与 hex dump | 真机通过（已实测读取 U 盘 18B 设备描述符） |
| `iusb-reset` | 设备软复位（`libusb_reset_device`）与 `--port` 端口角色重枚举 | 真机通过（已实测复位 HID 键盘） |
| `iusb-watch` | 热插拔监听、PD 角色监控、`--auto-host`、`--on-attach`/`--on-detach` | 基础监控与自动切 Host 真机通过 |
| 构建与打包 | macOS Theos SDK 交叉编译（`arm64`）、rootless & roothide `.deb` 打包、宿主机算法单测（CH34x 48MHz 分频 / FTDI 高速与多口分频 / `--ctl` JSON 处理器） | 宿主机通过 |

---

### 2. 已实现但未实测（待实板 / 待真机验收）

#### A. 实体 USB-UART 硬件闭环（核心待验证项）

以下功能均已按协议规范实现并完成 iOS 交叉编译（部分已通过宿主机单测），但**尚未连接实体 USB-转串口线或开发板在 iPhone 上实测**：

- [ ] **芯片驱动实际 RX/TX 收发**
  - [ ] CDC-ACM（ESP32-S3/C3 原生 USB、RP2040、STM32、Arduino、WCH CH343/CH9102 等）
  - [ ] CH340 / CH341（含高波特率 `921600` / `1500000` / `2000000` 实际收发与 `send_break`）
  - [ ] CP210x（CP2102/CP2102N/CP2104/CP2105/CP2108 收发、`send_break`、`purge`）
  - [ ] FTDI（FT232R/FT232H/FT2232H/FT230X 收发、2ms latency timer、`send_break`、`purge`）
  - [ ] PL2303（当前仅保留基础 CDC 兼容控制逻辑；若后续实测遇到老款 HX / 新款 HXN 初始化问题再按需补齐）
- [ ] **多口芯片选口**：FT2232H / CP2105 / 双口 CDC-ACM 的 `iusb-serial list` 多口枚举与 `--iface <N>` 选口
- [ ] **板卡复位脉冲**：`--reset esp32` / `esp32-boot` / `arduino` / `dtr` / `rts` 实板触发复位与进下载模式
- [ ] **`--reconnect` 断线无感重连**：目标板重启或热拔插 USB 线后，PTY 软链 / TCP 会话 / 控制通道保持不断并自动恢复参数
- [ ] **`--pty` 虚拟串口桥 + 实时 `termios` 同步**：挂载给 `minicom` / `pyserial` 后在线切波特率与帧格式（`8N1`/`8E1`）实时下发到芯片
- [ ] **`--tcp` + `--ctl <sock>` 实时 JSON 控制通道**：不断流动态执行 `status` / `set_line` / `set_dtr_rts` / `break` / `reset` / `purge`
- [ ] **`iusb-serial probe` 自动波特率探测**：在真实串口输出（启动日志 / Shell 提示符）下验证打分准确度
- [ ] **`iusb-serial --auto-host`**：真机插入双角色设备时自动无反充切 Host 并连上串口
- [ ] **`iusb-watch --json`（v0.3.0 新增）**：真机插拔串口板验证 NDJSON 事件流与 `serial_driver` 字段

#### B. 尚未实测的系统与硬件环境

- [ ] **rootless（`/var/jb`）越狱环境**真机安装 `.deb` 与运行验证
- [ ] **rootful 越狱环境**验证
- [ ] **USB-C iPad** 真机验证
- [ ] **Lightning 机型 + Apple 相机转换器（OTG）**验证（仅除 `usbrole` / `--port` 外的工具）

---

## 二、后续演进路线

### Milestone 1：竞品避坑补强与 L1 实板闭环（`v0.3.x` — 最高优先级）

> 目标：把 Android 竞品（`usb-serial-for-android` / `Serial USB Terminal`）多年踩坑沉淀的高价值底层细节补进 `libiuh`，并消灭所有“已写未测”，让 `iUSBHost` 成为经过真机实板捶打的可靠 L1 底座。

#### 1.1 吸收竞品高价值底层细节（已实现并通过宿主机 mock 单测，待实板验收）

> 综合 `usb-serial-for-android`、`tio`、`ser2net`、`pyserial`、`picocom` 的真实踩坑经验，只取轻量高回报项：

- [x] **FTDI `read()` 空状态包超时修复**（`usb-serial-for-android`）：FTDI 每 2ms 发一次 2 字节纯状态包，剥离后负载为 0；`iuh_ser_read` 按剩余 `timeout_ms` 循环等待直到收到有效字节或真正超时，避免空闲时高频空转与 `probe` 提前返回（宿主机 mock 单测通过，未实板）
- [x] **FTDI `bcdDevice` 区分高速芯片**（`usb-serial-for-android` / Linux）：以 `bcdDevice >= 0x0700` 判断是否启用 12MHz 时钟，避免老款 `FT2232D`（同为 PID `0x6010`）被误开高速模式导致乱码（宿主机 mock 单测通过，未实板）
- [x] **FTDI 硬件链路错误统计**：解析每次 bulk IN 的 2 字节头中的 `Overrun / Parity / Framing / Break` 标志位，累计到 `iuh_serial_t.rx_err` 并经 `--ctl status` 暴露，辅助 L2/Agent 判断波特率失配或丢包（宿主机 mock 单测通过，未实板）
- [x] **CDC-ACM 单接口回退**（`usb-serial-for-android`）：兼容将控制与数据端点放在同一个 interface、无独立 `0x0a` 数据接口的定制 MCU 固件（宿主机 mock 单测通过，未实板）
- [x] **自定义 VID/PID 映射表（`ProbeTable`）**（`usb-serial-for-android`）：在 `libiuh` 提供 `iuh_ser_register_vidpid` 与 `IUH_SERIAL_VIDPIDS` 环境变量，并在 `iusb-serial` / `iusb-watch` 暴露 `--map VID:PID=driver`（宿主机单测通过，未实板）
- [x] **输入控制线读取（`CTS / DSR / DCD / RI`）**（`usb-serial-for-android`）：为 FTDI / CP210x / CH34x 实现 `iuh_ser_get_modem_status` 并经 `--ctl status` 输出 `modem` 字段（宿主机 mock 单测通过，未实板）
- [x] **无扰接入（`--dtr keep` / `--rts keep`）**（`tio` / `pyserial`）：打开运行中设备的串口时不主动拨动 DTR/RTS，避免把现场正在运行的 ESP32 / Arduino / 工业板卡意外复位（宿主机单测通过，未实板）
- [x] **稳定设备定位（`--serial <SN>` / `--port <bus-p1.p2>`）**（`tio`）：支持按序列号或物理 USB 端口拓扑选定设备，并在 `iusb-serial list` / `iusb-watch --json` / `--ctl status` 输出 `port_path`（宿主机 mock 单测通过，未实板）
- [x] **可配置复位脉宽**（`tio`）：新增 `iuh_ser_pulse_reset_ms`、`--pulse-ms <ms>` 与 `--ctl reset` 的可选 `ms` 参数（宿主机单测通过，未实板）

#### 1.2 真机实板过线测试与修坑

- [ ] **实体开发板过线测试**：至少覆盖 2–3 种主力芯片（优先 CDC-ACM / CH340 / CH343 / CP2102 / FTDI），逐项勾完上方“未实测”清单
- [ ] **按实测结果定点修坑**：修正真实硬件下的初始化时序（含国产 CH340 克隆宽松初始化、CP2102N 初始化）、复位脉冲脉宽、`probe` 探测窗口与打分阈值
- [ ] **补齐 rootless 越狱验证**：确认 `/var/jb` 下 `postinst` 签名、动态加载 `libusb-1.0.0.dylib` 与 `--ctl` 路径无坑

---

### Milestone 2：L1 生产级稳健性与 SDK 冻结（`v0.4.0`）

> 目标：在吞吐稳定性、多端协同与 API 稳定度上全面超越移动端现有方案，随时供上层 L2 稳定依赖。

- [ ] **高速日志压测与防丢包**：在 `921600` / `1500000` 波特率连续刷屏场景下实测是否丢字节；优先调优读缓冲与 RX 线程优先级，若实测仍存在芯片 FIFO 溢出，再引入异步多 URB 读队列（`libusb` 异步传输）
- [x] **数据面多客户端共享（`--tcp` 多连接 / `--unix` 数据 Socket）**（`ser2net` / `tio`）：独立 `hub` 分发模块支持最多 16 个并发 TCP/Unix 客户端，且可与 `--pty` 任意组合同时挂载，慢客户端非阻塞丢包不拖垮串口 RX（宿主机 socketpair 单测通过，未实板）
- [x] **软件 RS-485 半双工方向控制**（`tio` / `pyserial`）：提供 `iuh_ser_set_rs485`、`--rs485` / `--rs485-invert` / `--rs485-delay <b:a>` 与 `--ctl set_rs485`，发前/发后自动切 RTS 并按波特率估算排空延时（宿主机 mock 单测通过，未实板）
- [x] **冻结 `libiuh.a` C ABI**：明确 `include/iuh/serial.h`（`IUH_SERIAL_ABI_VERSION 1`）与 `include/iuh/usbrole.h` 错误码契约，新增 `iuh_ser_is_disconnect_err` 分类器，补充最小 C 示例（`examples/serial_echo.c`）与 Python 双通道示例（`examples/ctl_client.py`）（交叉编译与语法验证通过）
- [ ] **沉淀实测硬件兼容矩阵**：记录实际测通的板卡、转接线与工业适配器型号（ESP32 / STM32 / RP2040 / 路由器 Console / USB-RS485）及实测最高稳定波特率

---

### Milestone 3：上层生态（独立仓库，消费 `iUSBHost` L1）

> 不侵入 `iUSBHost` 仓库边界，以 `iUSBHost` 作为 iOS 端 L1 驱动层：

- **L2 — 开源 AI-Native 远程硬件网关**：跨平台（iOS 走 `iUSBHost`，Android 走 `usb-serial-for-android`），向上暴露人类远程串口会话（吸收 Get Console / ser2net 思路）+ AI-Native 原语（MCP Server、`expect` 脚本引擎、缓冲区快照、危操拦截），并结合 iOS `usbrole` 探索 USB-PD 断电硬重启能力
- **L3 — 移动端自主多步硬件调试 Agent**：基于 L2 自动完成「探波特率 → 复位抓启动日志 → 故障定位（含 `esp-idf-monitor` 风格的崩溃地址符号反解）→ 交互式排障」
- **L4 — 硬件调试专用 Generative UI**：面向现场双手接线/排障场景，以语音输入 + 动态候选项/高危操作确认卡片替代手机端手敲命令行

---

## 三、明确不进 L1 的边界

为避免仓库膨胀和重复造低价值轮子，以下能力**不纳入 `iUSBHost`**：

- 传统 RFC 2217 Telnet Com Port Control 状态机（已有更轻量的 `--ctl` Unix Socket JSON 通道）
- `minicom` / `Serial USB Terminal` 风格的花哨交互 UI（宏按钮面板、多标签、颜色/字体、自动应答脚本）
- 特定设备协议栈（`adb`、`fastboot`、Modbus、OpenOCD、X/YModem 等）
- 未经实板痛点验证的冷门旧芯片分支（如全套老款 PL2303 Type 0/1/HX 变体矩阵）
