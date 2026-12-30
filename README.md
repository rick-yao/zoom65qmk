# Zoom65 V2 Wireless RGB — Open-Source QMK / Vial Firmware

基于静态逆向官方原厂固件（`WQ204A1UBT2`）开发的 **Meletrix Zoom65 V2 Wireless RGB**（实测主控 `AT32F415RBT7`：128 KB Flash / 1 KB 扇区 / 32 KB SRAM / 16 MHz 外部晶振）全功能开源 QMK / Vial 固件：

- **有线 USB + Vial 实时改键**：6 层键位、Tap Dance、Combo、Key Override、16 宏、编码器映射；支持自动 USB/蓝牙热切换，即使在蓝牙输入模式下插线也能继续通过 USB 使用 Vial，插充电头不会误锁 USB。
- **蓝牙无线模块驱动**：`USART2`（`PA2/PA3` 115200 8N1）+ `PC2` 硬件复位唤醒 + 3 通道切换/长按 3 秒配对 + 原始二进制 `AT+HID=` 上报 + 电池开机自动重连 + 首次配对防丢键自愈。
- **3× MY9373 RGB 矩阵驱动**：`SPI1`（18 MHz）+ 裸机 **`AT32_TMR1` 硬件单脉冲重复计数器精确 128-GCLK 同步扫描**（`RPR=127 + OCMEN + PWM Mode 2`，零行漂移/零串行鬼影）+ 完整非对称 16 列 `R/G/B` 通道映射 + 电池 1/3 限流 + 休眠/关灯/低电自动关断 `PB2` 电源轨。
- **电池电量监测与充电检测**：`PC3` ADC1 CH13 239.5 周期高精度采样 + 6:1 分压换算 + `PA0` 充电状态检测 + `PA9` USB VBUS 检测 + `<3.5V` 低压滞回自动关灯保护。
- **保留原厂无损回滚安全区**：自定义链接脚本硬性限制固件体积 `≤ 108 KB`（`0x08000000..0x0801AFFF`），黑匣子落盘位于扇区 108（`0x0801B000..0x0801B3FF`），模拟 EEPROM 锁定在扇区 `110..117`（`0x0801B800..0x0801D7FF`），完全避开 `0x0801E400..0x0801FFFF` 出厂 UID 授权区与原厂配置区。

完整硬件与协议逆向文档见 [docs/HARDWARE_SPEC.md](docs/HARDWARE_SPEC.md)。

---

## 默认设置一览（Default Settings）

### 1. 系统、输入与连接

| 配置项 | 默认值 | 说明 |
| --- | --- | --- |
| **USB VID / PID** | `0x1EA7` / `0xCCBB` | 与原厂一致，macOS / Windows / Linux / Vial 免驱识别 |
| **默认系统布局** | **macOS 模式**（`swap_lalt_lgui=1, swap_ralt_rgui=1`） | 首次初始化空白 EEPROM 默认启用 Mac 模式；随时可按 `Fn+Q` 切 Mac、`Fn+W` 切 Win（持久化保存至 EEPROM） |
| **按键无冲（6KRO / NKRO）** | **默认标准 6KRO（NKRO OFF）** | 完美兼容 macOS 原生 Caps Lock 短按切输入法 / 长按切大写（支持 6 键普通键 + 任意数量修饰键）；固件仍内置 NKRO，可在 Vial `QMK Settings -> Magic` 中随时按需开启（蓝牙模式自动使用 6KRO） |
| **矩阵消抖** | `5 ms`（`DEBOUNCE = 5`） | `COL2ROW` 5×15 物理矩阵 |
| **旋钮解码精度** | `resolution = 2`（EC11 半步） | 每转动 1 格咔哒精确触发 1 次音量/亮度调节 |
| **默认输出优先级** | `CONNECTION_HOST_AUTO` | 插电脑自动走 USB；拔线或仅插充电头/充电宝自动走蓝牙并重连。手动按 `Fn+Z/X/C` 锁定蓝牙（插线时 Vial 与黑匣子仍可用），按 `Fn+Space` 切回 USB |
| **蓝牙广播名** | `Zoom65 V2 OpenQMK` | 开机默认通道为 **BT1**；短按切通道回连，长按 **3 秒**进入配对；初始化时发送 `AT+AUTOIDLE=DISABLE` 防止过早断开 |
| **Vial 解锁组合键** | 长按 **`Esc + Enter`** | 保护危险操作（如远程进 DFU） |
| **Bootmagic 救砖组合键** | 按住 **`Esc`** 插上 USB 线 | 直接进入芯片固化 AT32 ROM USB DFU（`0x1FFFAC00`，`2E3C:DF11`） |
| **软件按键进 DFU** | **`Fn + RShift + R` 长按 3 秒** | 仅在检测到 USB VBUS 时生效，拔线电池模式下拒绝跳转以防锁死 |

### 2. RGB 背光、指示灯与电源保护

| 配置项 | 默认值 | 说明 |
| --- | --- | --- |
| **默认灯效** | `RGB_MATRIX_CYCLE_LEFT_RIGHT`（彩虹流动） | 避免落入 VialRGB 全黑 `Direct` 模式；共内置 11 种灯效（含静态、渐变、呼吸、彩虹、按键触发等） |
| **默认 / 最大亮度** | 默认 `128` / 上限 `200` | 拔线纯电池模式下 MY9373 自动启用 **1/3 限流**降低功耗 |
| **低电关灯保护（滞回）** | `< 3500 mV` 关灯，`≥ 3600 mV` 或插 USB 恢复 | 自动切断 `PB2` RGB 电源轨防止锂电过放与 Flash 写保护掉电 |
| **USB 休眠联动** | 电脑休眠自动断灯，按任意键远程唤醒 | 仅在确实枚举过 USB 主机且当前非蓝牙模式时触发，纯充电头不会误灭灯 |
| **Caps Lock 指示灯** | `Caps Lock`（LED 31）常亮**红色** | 跟随 USB / 蓝牙 `+LEDPAGE` 主机状态，即使主背光关闭也会自动单独点亮（休眠/低电保护时仍正常关闭） |
| **通道切换指示灯** | 切换 USB/蓝牙时自动亮 **1.5 秒** | 即使主背光关闭也会临时点亮：`Space`（LED 63/64/65）**白色** = USB；`Z`（LED 47）**绿色** = BT1、`X`（LED 48）**蓝色** = BT2、`C`（LED 49）**黄色** = BT3（未连接时 250 ms 闪烁，已连接常亮） |
| **电量与状态查询（`Fn+B`）** | 按住清黑背景并同时显示电量 + 通道 | 数字行 `1..0`（LED 1..10）显示 10 格电量（充电中**浅蓝** / `≤20%` **红色** / 正常**绿色**），同时同步点亮当前通道键（`Space` 或 `Z/X/C`） |
| **全板测灯（`Fn+/`）** | 逐次切换 **白 → 红 → 绿 → 蓝 → 灭** | 即使背光关闭也可直接临时点亮全盘 71 颗 LED |

### 3. Vial 动态容量与 128 KB Flash 分区表

| 项 / 地址区间 | 大小 | 用途 |
| --- | --- | --- |
| **Vial 动态容量** | 4 KB 逻辑 EEPROM | **6 层键位**、**16 Tap Dance**、**16 Combo**、**16 Key Override**、**16 宏** |
| `0x08000000 .. 0x0801AFFF` | `108 KB`（扇区 0..107） | 开源固件代码区（实测仅 ~59 KB，余量 > 51 KB） |
| `0x0801B000 .. 0x0801B3FF` | `1 KB`（扇区 108） | 黑匣子崩溃/快照落盘区（断电保留） |
| `0x0801B800 .. 0x0801D7FF` | `8 KB`（扇区 110..117） | QMK Wear-Leveling 内部 Flash 模拟 EEPROM（4 KB 逻辑容量） |
| `0x0801E000 .. 0x0801FFFF` | `8 KB`（扇区 120..127） | **永久保护区**（含 `0x0801E400` 原厂芯片 UID 授权校验区，固件绝不触碰） |

---

## 默认组合键与快捷键一览

普通字母/数字键为标准 65% ANSI 配列（右列三键默认 `Del / PgUp / End`，Layer 3–5 默认留空给 Vial 自由扩展）。所有组合键与特殊键说明如下：

| 分类 | 按键 / 组合键 | 实际功能说明 |
| --- | --- | --- |
| **系统切换** | `Fn + Q` | 切换为 **macOS 模式**（互换左右 Alt/GUI，持久保存） |
| **系统切换** | `Fn + W` | 切换为 **Windows 模式**（恢复标准 Alt/Win，持久保存） |
| **蓝牙 / USB** | `Fn + Z` | **蓝牙通道 1**（`Z` 绿灯）：短按回连，长按 **3 秒**进入配对 |
| **蓝牙 / USB** | `Fn + X` | **蓝牙通道 2**（`X` 蓝灯）：短按回连，长按 **3 秒**进入配对 |
| **蓝牙 / USB** | `Fn + C` | **蓝牙通道 3**（`C` 黄灯）：短按回连，长按 **3 秒**进入配对 |
| **蓝牙 / USB** | `Fn + Space` | 切回 **USB 有线模式**（空格亮白灯 1.5 秒提示） |
| **蓝牙 / USB** | `Fn + V` | 主动断开当前蓝牙连接 |
| **蓝牙 / USB** | `Fn + Caps` | 蓝牙深度休眠并关闭背光（按任意键立即唤醒） |
| **电量 / 状态** | `Fn + B`（按住） | **查看电量与当前通道**：数字行 `1..0` 显示 10 格电量（充电浅蓝 / 低电红 / 正常绿），同时亮起当前连接键（USB=空格白灯，蓝牙=`Z/X/C`） |
| **旋钮控制** | 旋转旋钮 | 调节系统**音量 - / +**（每格精确调节 1 级） |
| **旋钮控制** | 按下旋钮 | 系统**静音**（Mute） |
| **旋钮控制** | `Fn + 旋转旋钮` | 调节**屏幕亮度 - / +** |
| **常用功能键** | `Fn + Esc` | 输入反引号 `` ` ``（基础层 `Esc` 配合 `Shift` 可直接输 `~`） |
| **常用功能键** | `Fn + 1..0 / - / =` | `F1` – `F12` |
| **背光控制** | `Fn + \` | 开关 RGB 背光 |
| **背光控制** | `Fn + ]` | 切换下一个 RGB 灯效 |
| **背光控制** | `Fn + ↑ / ↓` | RGB 亮度增 / 减 |
| **背光控制** | `Fn + → / ←` | RGB 动画速度加 / 减 |
| **背光控制** | `Fn + P / ;` | RGB 色相（Hue）增 / 减 |
| **背光控制** | `Fn + [ / '` | RGB 饱和度（Saturation）增 / 减 |
| **背光控制** | `Fn + /` | **全板测灯**（逐次切换：白 → 红 → 绿 → 蓝 → 灭） |
| **刷机与解锁** | `Fn + 右Shift + R`（长按 3 秒） | 进入 AT32 ROM USB DFU 刷机模式（防误触，仅插 USB 时有效） |
| **刷机与解锁** | `Esc + Enter`（长按） | 解锁 Vial 安全保护（用于允许远程进 DFU 等敏感操作） |
| **刷机与解锁** | 按住 `Esc` 插 USB 线 | Bootmagic 硬件救砖，开机直接进入 USB DFU |

> **Vial 自定义键码（`USER00` – `USER14`）**：除上述默认绑定的功能外，还内置了 4 个可在 Vial 里按需绑定的快捷系统键——`USER00`（Mission Control）、`USER01`（Launchpad）、`USER02`（Win 任务视图）、`USER03`（Win 文件资源管理器）；其余 `USER04`–`USER14` 依次对应 Win 模式、Mac 模式、全板测灯、蓝牙休眠、切 USB、BT1、BT2、BT3、电量/通道查询、断开蓝牙、长按 3 秒进 DFU。

---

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

## 首次刷机安全步骤（必读）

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
4. 导入个人 `.vil` 配置（可选：在 Vial 客户端 `File -> Load saved layout...` 导入，或在 macOS 直接命令行一键无感写入并回读校验）：
   ```bash
   make tools
   python3 ./tools/load_vial_profile.py profiles/your_profile.vil
   ```
5. **日常升级一键刷机 + 自动恢复个人配置**（键盘已在 Vial 中长按 `Esc + Enter` 解锁，或已处于 DFU 模式时）：
   ```bash
   # 直接刷入 build/ 最新固件并自动恢复 profiles/ 里的个人 .vil 配置
   ./tools/update_keyboard.sh

   # 如需先重新编译校验最新代码再刷入并恢复配置：
   ./tools/update_keyboard.sh --build
   ```
6. 如需 100% 恢复原厂固件：
   ```bash
   ./tools/flash_and_backup.sh restore zoom65v2_factory_128k.bin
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
