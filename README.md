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
| **默认系统布局** | **macOS 模式**（`swap_lalt_lgui=1, swap_ralt_rgui=1`） | 首次初始化空白 EEPROM 默认启用 Mac 模式；随时可按 `Fn+Q` 切 Win、`Fn+W` 切 Mac（持久化保存至 EEPROM） |
| **按键无冲（NKRO）** | **USB 默认全键无冲（NKRO ON）** | 切到蓝牙或 BIOS Boot Protocol 时自动无缝回落为标准 6KRO（原厂蓝牙串口 `AT+HID=` 协议仅支持 6KRO） |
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
| **Caps Lock 指示灯** | `Caps Lock`（LED 31）亮**白色** | 跟随 USB / 蓝牙 `+LEDPAGE` 主机状态 |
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

## 默认键位一览（Default Keymap）

默认键位 1:1 还原 Zoom65 V2 Wireless RGB 原厂出厂布局，新增的电量/通道查询与断连功能仅放在原厂闲置空键位上（均可在 Vial 中自由修改）。

### Layer 0 — 基础层（`_BASE`）

| 行 | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 旋钮按压 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **Row 0** | `Esc/~` (`QK_GESC`) | `1` | `2` | `3` | `4` | `5` | `6` | `7` | `8` | `9` | `0` | `-` | `=` | `Bksp` | `Bksp` | **`Mute`** |
| **Row 1** | `Tab` | `Q` | `W` | `E` | `R` | `T` | `Y` | `U` | `I` | `O` | `P` | `[` | `]` | `\` | `Del` | — |
| **Row 2** | `Caps` | `A` | `S` | `D` | `F` | `G` | `H` | `J` | `K` | `L` | `;` | `'` | *(旋钮)* | `Enter` | `PgUp` | — |
| **Row 3** | `LShift` | `LShift` *(ISO)* | `Z` | `X` | `C` | `V` | `B` | `N` | `M` | `,` | `.` | `/` | `RShift` | `↑` | `End` | — |
| **Row 4** | `LCtrl` | `LWin` *(Mac: Opt)* | `LAlt` *(Mac: Cmd)* | `Space` *(左)* | — | — | `Space` *(中)* | `Space` *(右)* | — | — | `RAlt` *(Mac: RCmd)* | **`Fn` (`MO(1)`)** | `←` | `↓` | `→` | — |

- **旋钮旋转（Layer 0）**：逆时针 `KC_VOLD`（音量 -）/ 顺时针 `KC_VOLU`（音量 +）

### Layer 1 — Fn 功能层（`_FN`，按住 `Fn` 激活）

| 行 | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **Row 0** | `` ` `` | `F1` | `F2` | `F3` | `F4` | `F5` | `F6` | `F7` | `F8` | `F9` | `F10` | `F11` | `F12` | `▽` | `▽` |
| **Row 1** | `▽` | **`Win 模式`** (`USER04`) | **`Mac 模式`** (`USER05`) | `▽` | `▽` | `▽` | `▽` | `▽` | `▽` | `▽` | `RGB 色相+` (`RM_HUEU`) | `RGB 饱和+` (`RM_SATU`) | `RGB 下个灯效` (`RM_NEXT`) | `RGB 开关` (`RM_TOGG`) | `▽` |
| **Row 2** | **`蓝牙休眠`** (`USER07`) | `▽` | `▽` | `▽` | `▽` | `▽` | `▽` | `▽` | `▽` | `▽` | `RGB 色相-` (`RM_HUED`) | `RGB 饱和-` (`RM_SATD`) | *(旋钮)* | `▽` | `▽` |
| **Row 3** | `▽` | `▽` | **`BT1`** (`USER09`) | **`BT2`** (`USER10`) | **`BT3`** (`USER11`) | **`断开蓝牙`** (`USER13`) | **`电量/通道`** (`USER12`) | `▽` | `▽` | `▽` | `▽` | **`全板测灯`** (`USER06`) | **`MO(2)`** *(Fn+RShift)* | `RGB 亮度+` (`RM_VALU`) | `▽` |
| **Row 4** | `▽` | `▽` | `▽` | **`切 USB`** (`USER08`) | — | — | **`切 USB`** (`USER08`) | **`切 USB`** (`USER08`) | — | — | `▽` | `▽` | `RGB 速度-` (`RM_SPDD`) | `RGB 亮度-` (`RM_VALD`) | `RGB 速度+` (`RM_SPDU`) |

- **旋钮旋转（Layer 1）**：逆时针 `KC_BRID`（屏幕亮度 -）/ 顺时针 `KC_BRIU`（屏幕亮度 +）
- 说明：`▽` 表示 `KC_TRNS`（透传至基础层）。

### Layer 2 — 系统级组合层（`_FN2`，按住 `Fn + RShift` 激活）

- **`R` 键**（Row 1, Col 4）：**`KC_ZOOM_DFU`（`USER14`）** — **长按 3 秒**进入 AT32 ROM USB DFU 刷机模式（仅插线时允许，防误触）
- 其余所有按键与旋钮均为 `▽`（透传）

### Layer 3 / 4 / 5 — 自由扩展层（`_L3` / `_L4` / `_L5`）

- 全部按键与旋钮默认均为 `▽`（`KC_TRNS`），可在 Vial 中直接绑定自定义层与宏。

### 全部自定义键码对照表（Vial `USER00` – `USER14`）

| Vial 键码 | 固件宏名 | 功能说明 |
| --- | --- | --- |
| `USER00` | `KC_ZOOM_MCTL` | Mission Control（Mac 模式）/ `Win+Tab`（Win 模式） |
| `USER01` | `KC_ZOOM_LPAD` | Launchpad（Mac 模式）/ `Win+E`（Win 模式） |
| `USER02` | `KC_ZOOM_TASK` | `Win+Tab` 任务视图（Win 模式）/ Mission Control（Mac 模式） |
| `USER03` | `KC_ZOOM_EXPL` | `Win+E` 文件资源管理器（Win 模式）/ Launchpad（Mac 模式） |
| `USER04` | `KC_WIN_MODE` | 切换为 Windows 键位模式（取消 Alt/GUI 互换并存入 EEPROM） |
| `USER05` | `KC_MAC_MODE` | 切换为 macOS 键位模式（互换左右 Alt/GUI 并存入 EEPROM） |
| `USER06` | `KC_LAMP_TEST` | 全板 RGB 测灯循环（白 → 红 → 绿 → 蓝 → 灭） |
| `USER07` | `KC_BT_SLEEP` | 断开蓝牙并进入深度休眠、关闭 RGB（按任意键立即唤醒） |
| `USER08` | `KC_OUT_USB` | 切换输出至 USB 有线模式，并点亮空格白灯 1.5 秒提示 |
| `USER09` | `KC_BT_HOST1` | 蓝牙通道 1（`Z` 绿灯）：短按回连，长按 3 秒进入配对 |
| `USER10` | `KC_BT_HOST2` | 蓝牙通道 2（`X` 蓝灯）：短按回连，长按 3 秒进入配对 |
| `USER11` | `KC_BT_HOST3` | 蓝牙通道 3（`C` 黄灯）：短按回连，长按 3 秒进入配对 |
| `USER12` | `KC_BAT_CHECK` | 按住显示 10 格电量（`1..0`）及当前 USB/蓝牙活动通道 |
| `USER13` | `KC_BT_DISCONN` | 主动断开当前蓝牙主机连接 |
| `USER14` | `KC_ZOOM_DFU` | 长按 3 秒进入 AT32 ROM USB DFU（仅限插 USB 时生效） |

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
5. 如需 100% 恢复原厂固件：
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
