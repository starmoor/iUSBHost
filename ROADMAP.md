# iUSBHost Roadmap

> 定位：`iUSBHost` 专注做好 **L1（iOS 越狱 USB Host & USB 串口底座）**，保持纯 C、零重依赖、设备无关；L2–L4（AI-Native 远程硬件网关、移动端自主硬件 Agent、硬件调试专用 Generative UI）在独立上层仓库构建并消费本仓库的 CLI / `libiuh.a`。
>
> 原则：**严格区分“真机实测通过”与“已实现但未实板验证”**，未实测项一律明确标注。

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
  - [ ] CDC-ACM（ESP32-S3/C3 原生 USB、RP2040、STM32、Arduino 等）
  - [ ] CH340 / CH341（含高波特率 `921600` / `1500000` / `2000000` 实际收发与 `send_break`）
  - [ ] CP210x（CP2102/CP2104/CP2105/CP2108 收发、`send_break`、`purge`）
  - [ ] FTDI（FT232R/FT232H/FT2232H 收发、2ms latency timer、`send_break`、`purge`）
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

### Milestone 1：L1 实板闭环（`v0.3.x` — 最高优先级）

> 目标：消灭所有“已写未测”，让 `iUSBHost` 成为经过真机实板捶打的可靠 L1 底座。

1. **实体开发板过线测试**：至少用手头 2–3 种主力芯片（优先 CDC-ACM / CH340 / CP2102 / FTDI）逐项勾完上方“未实测”清单。
2. **按实测结果定点修坑**：修正真实硬件下的初始化时序、复位脉冲脉宽、`probe` 探测窗口与打分阈值等问题（不靠猜测提前堆补丁）。
3. **补齐 rootless 越狱验证**：确认 `/var/jb` 下 `postinst` 签名、动态加载 `libusb-1.0.0.dylib` 与 `--ctl` 路径无坑。

### Milestone 2：L1 生产级稳健性与 SDK 冻结（`v0.4.0`）

> 目标：在吞吐稳定性与 API 稳定度上全面超越移动端现有方案，随时供上层 L2 稳定依赖。

1. **高速日志压测**：在 `921600` / `1500000` 波特率连续刷屏场景下实测是否丢字节；若实测出现瓶颈，再引入环形缓冲或异步 `libusb` 传输。
2. **冻结 `libiuh.a` C ABI**：整理 `include/iuh/usbrole.h` 与 `include/iuh/serial.h` 的错误码与生命周期约定，补充最小 C/Python 调用示例，方便上层 L2 直接 FFI 或进程托管。
3. **沉淀实测硬件兼容表**：记录实际测通的板卡/转接线/工业适配器型号（如 ESP32、STM32、RP2040、路由器 Console、USB-RS485）。

### Milestone 3：上层生态（独立仓库，消费 `iUSBHost` L1）

> 不侵入 `iUSBHost` 仓库边界，以 `iUSBHost` 作为 iOS 端 L1 驱动层：

- **L2 — 开源 AI-Native 远程硬件网关**：跨平台（iOS 走 `iUSBHost`，Android 走 `usb-serial-for-android`），向上暴露人类远程串口会话 + AI-Native 原语（MCP Server、`expect`、缓冲区快照、危操拦截）。
- **L3 — 移动端自主多步硬件调试 Agent**：基于 L2 自动完成「探波特率 → 复位抓启动日志 → 故障定位 → 交互式排障」。
- **L4 — 硬件调试专用 Generative UI**：面向现场双手接线/排障场景，以语音输入 + 动态候选项/高危操作确认卡片替代手机端手敲命令行。
