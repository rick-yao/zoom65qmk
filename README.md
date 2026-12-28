# Zoom65 V2 Wireless RGB — Open-Source QMK / Vial Firmware

基于静态逆向官方原厂固件（`WQ204A1UBT2`）开发的 **Meletrix Zoom65 V2 Wireless RGB**（实测主控 `AT32F415RBT7`：128 KB Flash / 1 KB 扇区 / 32 KB SRAM）全功能开源 QMK / Vial 固件：

- **有线 USB + Vial 实时改键**（6 层键位、Tap Dance、Combo、Key Override、16 宏、编码器映射；支持自动 USB/蓝牙热切换，即使在蓝牙输入模式下插线也能继续通过 USB 使用 Vial，插充电头不会误锁 USB）
- **蓝牙无线模块驱动**（`USART2` `PA2/PA3` 115200 8N1 + `PC2` 硬件复位唤醒 + 3 通道切换/长按 3 秒配对 + 原始二进制 `AT+HID=` 上报 + 电池开机自动重连）
- **3× MY9373 RGB 矩阵驱动**（`SPI1` + `TMR1_CH1` 2MHz GCLK + `TMR3` 5 行动态扫描 + 完整非对称 16 列通道映射 + 上电先清零后扫描 + 电池 1/3 限流保护 + 休眠/关灯/低电自动关断 `PB2` 电源轨）
- **电池电量监测与充电检测**（`PC3` ADC1 CH13 239.5 周期高精度采样 + 6:1 分压换算 + `PA0` 充电状态检测 + `PA9` USB VBUS 检测 + `<3.5V` 低压自动关灯保护）
- **保留原厂无损回滚安全区**：自定义链接脚本硬性限制固件体积 `≤ 108 KB`（`0x08000000..0x0801AFFF`），黑匣子落盘位于扇区 108（`0x0801B000..0x0801B3FF`），模拟 EEPROM 锁定在扇区 `110..117`（`0x0801B800..0x0801D7FF`），完全避开 `0x0801E400..0x0801FFFF` 出厂 UID 授权区与原厂配置区；内置 `Fn+R` 仅限插线 DFU 保护与按住 `Esc` 上电 Bootmagic 进入 DFU。

完整逆向文档见 [docs/HARDWARE_SPEC.md](docs/HARDWARE_SPEC.md)。

## 快速命令

```bash
# 新环境一键拉取锁定版本的 vial-qmk / 子模块与 Python 依赖（版本定义见 versions.lock）
make setup

# 查看当前上游 vial-qmk 与工具链锁定状态
make deps-status

# 一键升级至最新上游 vial-qmk、更新 versions.lock 并自动运行全套测试与二进制安全校验
make upgrade-vial

# 运行全部 8 套主机端 C 单元测试与集成测试（含 ASan + UBSan）
make test

# 编译 ARM Cortex-M4 固件（输出至 build/）
make build

# 运行编译产物 7 项静态安全审计（体积/向量表/HardFault/16MHz 时钟/栈帧<=200B/Vial JSON）
make verify

# 一键全部执行（测试 + 编译 + 验证 + macOS 工具）
make all
```

## 回家后首次刷机安全步骤（必读）

> **警告**：原厂固件启动时会校验 Flash `0x0801E400` 处的出厂 UID 数据。**首次刷机前务必先做 128 KB 全片备份，且绝不要执行整片擦除（Mass Erase）！**

1. 让键盘进入 AT32 ROM USB DFU 模式（`2E3C:DF11`）：
   - 按住 **`B`** 键插上 USB 线（或通过原厂 VIA 发送 `0x0B` 跳转命令）。
2. 检查设备并备份完整 128 KB Flash：
   ```bash
   ./tools/flash_and_backup.sh check
   ./tools/flash_and_backup.sh backup zoom65v2_factory_128k.bin
   ```
3. 安全刷入自制开源 Vial 固件（脚本会自动校验体积 `≤ 108 KB` 并仅擦写必要页）：
   ```bash
   ./tools/flash_and_backup.sh flash build/meletrix_zoom65_v2_wireless_vial.bin
   ```
4. 如需 100% 恢复原厂固件：
   ```bash
   ./tools/flash_and_backup.sh restore zoom65v2_factory_128k.bin
   ```

## 按键映射说明（默认 100% 原厂出厂键位）

- **原厂出厂默认键位（1:1 还原官方固件）**：
  - 基础层与原厂完全一致（右列 `Del / PgUp / End`，旋钮 `音量 - / + / 静音`）。
  - `Fn` 层保留全部原厂功能：`Fn+Q`（Win 模式）、`Fn+W`（Mac 模式）、`Fn+Z/X/C`（蓝牙 1/2/3，短按回连、长按 3 秒配对）、`Fn+Space`（切回有线 USB）、`Fn+Caps`（深度休眠）、`Fn+/`（全板测灯 Lamp Test）、`Fn+RShift+R`（**长按 3 秒**进 USB DFU 刷机模式，防误触，对应原厂 `0x5C00` 复位组合键），以及 Vial 中可选的 `Mission Control` / `Launch Pad` / `Task View` / `File Explorer`。
- **新增功能（仅放在原厂闲置空键位）**：
  - `Fn + B`：按住查看**电池电量 + 当前连接通道**（数字行 `1..0` 显示 10 格电量；同时 `Space` 亮白 = USB 有线，`Z/X/C` 亮绿/蓝/黄 = 蓝牙 1/2/3，未连上则闪烁；每次按 `Fn+Space` / `Fn+Z/X/C` 切换通道也会自动亮灯 1.5 秒提示）
  - `Fn + V`：断开当前蓝牙主机
- **导入个人键位**：刷机后可在 Vial 客户端点击 `File -> Load saved layout...` 导入 `.vil` 配置文件，或在 macOS 直接命令行一键无感写入并回读校验（无需打开 Vial 或解锁）：
  ```bash
  make tools
  python3 ./tools/load_vial_profile.py profiles/your_profile.vil
  ```

## 内置黑匣子日志（免实时抓包，支持死机断电保留）

- **方案 A**：1 KB `.blackbox_noinit` 环形日志（`0x20007C00..0x20007FFF`），记录最近 120 条关键状态事件，软重启不丢失、零 Flash 损耗。
- **方案 B**：独立 1 KB 崩溃落盘扇区（`0x0801B000..0x0801B3FF`，扇区 108），发生 `HardFault`/`BusFault`/`MemManage`/`UsageFault` 时自动断灯并保存完整寄存器现场 + 环形日志，断电不丢失。
- **读取日志命令**（复用 Vial Raw HID，无需额外 USB 端点）：
  ```bash
  make tools
  ./tools/zoom65_blackbox_hid info                      # 查看实时遥测与黑匣子状态
  python3 ./tools/decode_blackbox.py --live-ram         # 解码当前内存环形日志
  python3 ./tools/decode_blackbox.py --live-flash       # 解码已落盘的崩溃/快照日志（自动反查代码行号）
  ./tools/zoom65_blackbox_hid snapshot                  # 手动保存当前日志快照到 Flash
  ```
- **极端死机离线提取**（进入 DFU 后）：
  ```bash
  dfu-util -d 2e3c:df11 -a 0 -s 0x0801B000:0x400 -U crash.bin
  python3 ./tools/decode_blackbox.py crash.bin
  ```
