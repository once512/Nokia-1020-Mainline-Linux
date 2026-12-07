# Nokia Lumia 1020 (`RM-875` / `eos`) 主线 Linux 6.12 移植全程复盘与避坑全书

> **文档范围**：从零开始（`2026-12-02 13:50`）至当前最新节点（`2026-12-06 20:23`），完整覆盖 **Antigravity 阶段（Phase 0～2B）**、**Codex 接力阶段（Phase C-1～C-4）** 与 **Antigravity 收官突破阶段（Phase 3：41.5 MP PureView 全链路 + 系统实用化 + 原生 16 GiB XFS v5 持久化根分区）** 的所有里程碑、操作步骤、底层原理、遇到的全部 **48 个实战坑点** 及已验证解决方案。
>
> **资料溯源**：
> - **Antigravity 会话全量轨迹**：`transcript_full.jsonl`（`2026-12-02 13:50` ～ `2026-12-03 16:36` 及 `2026-12-06 18:30 ～ 19:52`）
> - **Codex 本地缓存全量日志**：`~/.codex/sessions/2026/12/03/rollout-2026-12-03T16-37-57-01a23b0d-9d91-7930-b2ad-26add810ca78.jsonl`（26.77 MB，已核验为 `Nokia_1020` 唯一有效会话，`2026-12-03 16:37:57` ～ `2026-12-06 00:06`；个人 Wi-Fi 密钥已脱敏）
> - **实机证据与源码**：主线内核基线 `Linux 6.12`（`adc218676`，当前工作区 44 个修改文件 + 4 个新增文件）、[lumia1020-linux-hardware-bible.md](./lumia1020-linux-hardware-bible.md)、`build-linux/lumia-*/` 构建与测试产物

---

## 0. 目标硬件档案与当前移植全景图

### 0.1 实机硬件指纹（经本机实测核验）

| 项目 | 实测确认值 |
| :--- | :--- |
| **设备型号 / 代号** | Nokia Lumia 1020（`RM-875` / `eos` / 黄色，Product Code `059S931`，区域 `RM-875_eu_euro1_209`） |
| **硬件版本 / 原厂固件** | `HWID 4402` / WP8.1 `3051.50009.1424.0014`（RRKH `0cbd2eed...fbc2`） |
| **SoC / PMIC** | Qualcomm **MSM8960** rev 4.1（双核 Krait ARMv7） + **PM8921** rev F4/06 |
| **内存 / 存储** | 2 GB LPDDR2 RAM / 32 GB Samsung `MBG4WA` eMMC（29 个核心 GPT 分区 + split-EFIESP） |
| **屏幕面板** | `Tanya`（ID `0x00FE00C2`）4.5" 768×1280 AMOLED（MIPI DSI 4-lane Command Mode） |
| **无线 / 音频** | Qualcomm **WCN3660** (`RIVA`) 2.4/5 GHz Wi-Fi + BT 4.0；**ADSP Q6** + **WCD9310** (`Tabla` SLIMbus) + **TFA9887** (`Maximus` CoolFlux 智能功放) |
| **相机模组** | 41MP PureView **Galileo2**（`0x21C7`, Toshiba/ST 定制大底, 7728×5368 GRBG RAW10）+ **LC898111A** 滚珠 OIS + **Mansell** 氙气闪光灯 + **SkypeHD**（`0x6A30`）前摄 |
| **传感器 / NFC** | `KXTNK1000` 加速度计、`L3GD20S` 陀螺仪、`HSCDTD008A` 磁力计、`LPS331AP` 气压计、`TMD2771` 光距、`PN544C3` NFC |

### 0.2 子系统完成度总览（截至 `2026-12-06 20:23`）

| 子系统 | 状态 | 负责阶段 | 关键实测指标 |
| :--- | :---: | :---: | :--- |
| Bootloader 解锁 & WP8.1 双系统 | ✅ 完成 | Antigravity | VolDown 进 WP8.1，默认进 Linux；30 分区 SHA-256 全量备份 |
| 自研 ARM32 UEFI 引导器 (`lumia_boot.efi`) | ✅ 完成 | Antigravity + Codex | 禁 60s WDT、直读 MDP4 stride、动态修补 DTB（低内存补丁待刷） |
| 双核 Krait SMP & 硬件重启 & 看门狗 | ✅ 完成 | Antigravity | `qcom,mppark` 0.14 ms 唤醒 CPU1；`PS_HOLD` 干净重启 |
| eMMC BAM DMA & 零接触 USB OTA | ✅ 完成 | Antigravity | 34.9 MB/s 读 / 29.5 MB/s 写；7 秒 OTA + SHA-256 回读校验 |
| USB Composite Gadget (ECM + ACM) | ✅ 完成 | Antigravity | `1d6b:0104`（`172.16.42.1` 0.19 ms RTT + `/dev/ttyACM0`） |
| 全部 5 颗传感器 + NFC + 物理侧键 | ✅ 完成 | Antigravity | 6 路 I2C 芯片 + 4 颗物理侧键（含两段式快门）均实测有值 |
| PM8921 XOADC & 主动 USB 充电 | ✅ 完成 | Antigravity | `<0.02%` 基准精度；`FAST_CHG_7` 500 mA 主动充电 + 软件 JEITA |
| 原生 DRM/KMS 显示 (MDP4 + DSI0 + AMOLED) | ✅ 完成 | Antigravity | 768×1280 @ 60 Hz、0～255 亮度调节、彻底根除 6 分钟空载死机 |
| RIVA / WCN3660 Wi-Fi & 蓝牙 4.0 | ✅ 完成 | Antigravity + Codex | 5 GHz WPA2 + 3×16 MiB SHA-256 下载；BlueZ 加密 L2CAP 双向通信 |
| 完整音频 (ADSP + SLIMbus + DMIC + TFA9887) | ✅ 完成 | Codex | 48 kHz 录音（+33～37 dB SNR）；CoolFlux 6 份原厂保护配置外放通过声学回录 |
| 拔线独立冷启动 (Alpine 3.24.3) | ✅ 完成 | Codex + Antigravity P3 | 断 USB 独立冷启直进原生 16 GiB XFS v5 持久化根分区，自动拉起音频/Wi-Fi/BT/电容键/闪光灯/OIS |
| **41.5 MP PureView 相机全栈** (`Galileo2` + `VFE33` + VCM + `LC898111A` OIS + `Mansell` 氙气/LED) | ✅ 完成 | Codex + Antigravity P3 | 10.4 MP & **完整 41.5 MP (`7728×5368`, 51.88 MB, 0 ECC/CRC)** 实景 DNG 1.4 出图；VCM 自动/手动对焦、滚珠 OIS、AF-LED 与 HV 氙气引闪全通过；一键 CLI 就绪 |
| **触摸屏 & 3 颗前置电容按键** (`Synaptics PLG0150-02` `F12` + `F1A`) | ✅ 完成 | Antigravity P2B + P3 | 10 点 Type-B 多点触控 (`event1`) + `lumia-rmi-f1a.ko` (`Back/Home/Search`, `0x07` 掩码, DT 自动绑定) |
| **SoC 芯片测温与 eFuse** (`QFPROM` + 5 路 `TSENS`) | ✅ 完成 | Antigravity P3 | 实读 `QFPROM` 5 路校准值 (`5a 6c 56 70 6b`) 与 PVS bin 3；`cpu0/cluster/cpu1/gpu/msm-core` 5 路实时测温上线 |
| **原生 16 GiB XFS v5 持久化根分区** (`mmcblk0p32 / LinuxRoot`) | ✅ 完成 | Antigravity P3 | GPT 新建 `p32`（`16 GiB` 1 MiB 对齐，UUID `c9cfda77-...`），`initramfs` 引导 `switch_root` 跨两次硬重启 4 MiB SHA-256 零错验通；`EFIESP` 释放 `12.3 MiB` |

---

## 第一部分：Antigravity 阶段全程回顾（`2026-12-02 13:50` ～ `2026-12-03 16:36`）

这一阶段从一台原装未解锁的 WP8.1 手机起步，完成了 **离线逆向 → Bootloader 解锁与全量备份 → 自研 UEFI 引导器 → 主线 Linux 6.12 首次点亮 → 全外设/显示/充电/稳态排障 → RIVA Wi-Fi/BT 首次拉起**。

---

### Phase 0：设备指纹确认、原厂固件匹配与离线逆向（`12-02 13:50 ～ 15:15`）

#### 核心步骤
1. 编写只读 USB 探测工具 [lumia_probe.py](../tools/lumia_probe.py)，在无需重启、不修改手机的前提下，通过 WP8.1 USB Interface 3（`0421:0661`）发送 Nokia Care Suite JSON-RPC 2.0 查询，准确拿到 `CTR=059S931`、`HW 4402`、电量 100%、系统固件 `3051.50009.1424.0014`。
2. 匹配下载对应的官方 FFU，编写离线解包与逆向工具链：[ffu_unpack.py](../tools/ffu_unpack.py)、[ntfs_extract.py](../tools/ntfs_extract.py)、[acpi_decode.py](../tools/acpi_decode.py)、[pe_inspect.py](../tools/pe_inspect.py)、[disasm_pe.py](../tools/disasm_pe.py)、[reg_parser.py](../tools/reg_parser.py)、[dcc_dfc_extract.py](../tools/dcc_dfc_extract.py)。
3. 完整反编译 `PLAT` 分区 ACPI DSDT/SSDT，逆向 10 个核心 WP8.1 ARMv7 `.sys` 驱动与 `0C21C708.dcc` / `.dfc` 标定包，提取出：
   - 8,192 B 的 `LC898111A` OIS DSP 固件；
   - [nokia_eos_galileo2_dcc.h](../linux-port/drivers/nokia_eos_galileo2_dcc.h)；
   - 骨架驱动：[panel-nokia-eos-tanya.c](../linux-port/drivers/panel-nokia-eos-tanya.c)、[leds-nokia-eos-mansell.c](../linux-port/drivers/leds-nokia-eos-mansell.c)、[ois-nokia-eos-lc898111a.c](../linux-port/drivers/ois-nokia-eos-lc898111a.c) 以及初版设备树 `qcom-msm8960-nokia-eos.dts`。

#### 遇到的坑与处理方案

- **坑 #1：SIM 卡托编号不是 Product Code，盲目套用易下错固件**
  - **现象**：机身卡托印有 `040-112243 / V5000BYC / 0113211A`，看似型号编码，且二手机卡托可能被维修更换过。
  - **根因**：上述字符串是诺基亚机械件料号与批次号，并非决定硬件版本与固件签名的 7 位 Product Code（`CTR`）。
  - **方案**：用 [lumia_probe.py](../tools/lumia_probe.py) 直接从手机运行态读取真实 `CTR=059S931` 和 `HWID=4402`，后续又在 Flash 模式交叉核验了硬件 `RRKH`（`0cbd2eed...fbc2`）与 FFU 完全一致，100% 避免刷砖。

- **坑 #2：Lumia 1020 多项硬件设计与 MSM8960 公版/常规手机截然不同**
  - **现象与逆向真相**：
    1. **前后摄共享 I2C 地址 `0x10`**：后置 41MP `Galileo2`（`0x21C7`）与前置 `SkypeHD`（`0x6A30`）挂在同一条 GSBI4 I2C 总线上且地址同为 `0x10`，必须通过互斥控制 `XSHUTDOWN`（`TLMM 107` vs `TLMM 76`）隔离，否则总线冲突。
    2. **`Tanya` AMOLED 亮度必须三连写**：逆向 `oempanel.sys (SUB_0x004114f4)` 发现，写 MIPI DCS `0x51`（WRDISBV）必须连续写 **3 次** 才能锁存亮度；且 rev ≤ `0x84` 面板需注入三星 Level-2/3 补丁序列。
    3. **`SisuX` 线性马达非 PM8921 DC 驱动**：它是走 WCD9310/ADSP 音频通路的 LRA 线性谐振器，外加 `PM8921 GPIO 20` 功放使能。
    4. **`Maximus` 外放是带保护 DSP 的 NXP `TFA9887`**：挂在 I2C1 `0x34` + `PRI_MI2S`，盲推 PCM 易烧毁微型喇叭，必须加载原厂 6 份 CoolFlux 补丁/扬声器模型。
    5. **`Point_C` 磁力计 (`0x0F`)**：并非 AKM 而是 ALPS `HSCDTD008A`，主线直接复用 `ak8974` 驱动即可。
  - **方案**：全部沉淀进 [lumia1020-linux-hardware-bible.md](./lumia1020-linux-hardware-bible.md)，为后续全部驱动省下海量试错成本。

---

### Phase 1：Bootloader 解锁、30 分区全量备份与双系统保全（`12-02 15:51 ～ 19:15`）

#### 核心步骤
1. 安装 udev 规则 `/etc/udev/rules.d/51-lumia-1020.rules`（覆盖 `0421`、`045e`、`05c6`）。
2. 在 Linux 宿主机搭建无头 QEMU Win10 虚拟机（`vm-win/` + noVNC）运行 WPinternals 2.9.2，注入 `FAST8960_RM875.hex`、`Engineering-SBL3-Lumia-1020.bin` 及 Lumia 650 (`RM-1152`) Donor-FFU。
3. 进入 Engineering SBL3 Mass Storage Mode（`05c6:9006`）后，使用 [lumia_backup.py](../tools/lumia_backup.py) 完整备份 30 个核心分区到 `backups/RM-875_20261202_183950/`（附完整 `SHA256SUMS.txt`），并从 `DPP` 分区提取 89 份出厂校准/射频/光学文件到 `linux-port/firmware/dpp/`。
4. 放行 WPinternals 完成 `SBL1/2/3`、`UEFI`、`HACK`、`IS_UNLOCKED_SBL3` 与已解锁 `EFIESP` 写入，确认解锁成功且 WP8.1 可正常启动。

#### 遇到的坑与处理方案

- **坑 #3：Flash 模式设备节点权限拒绝 (`0421:066e`)**
  - **现象**：普通用户下 `libusb` 无法打开 `0421:066e`（属主 `root:root 0664`）。
  - **方案**：通过 `pkexec` 安装 `/etc/udev/rules.d/51-lumia-1020.rules`，开放 Nokia/Microsoft/Qualcomm 三个 VID 的访问权限。

- **坑 #4：WP8.1 解锁强制需要 W10M Donor-FFU**
  - **现象**：WPinternals 的 `SecureBootHack-V1.1-EFIESP` 仅兼容 Windows 10 Mobile 的 EFIESP（`mobilestartup.efi 10.0.10586.*`+），直接用 Lumia 1020 原厂 WP8.1 FFU 无法生成解锁镜像。
  - **方案**：下载校验版 Lumia 650（`RM-1152`）Donor-FFU（含 `mobilestartup.efi 10.0.10586.494`）专门提供签名链素材，不改变本机 WP8.1 系统。

- **坑 #5：noVNC 连接 QEMU 内置 WebSocket 报 404**
  - **现象**：浏览器打开 noVNC 无法连入 Win10 控制台。
  - **根因**：QEMU 内置 WebSocket 服务监听根路径 `/`，而 noVNC 默认连 `/websockify`。
  - **方案**：修改 `vm-win/novnc/app/ui.js` 及连接参数 `path=` 为空。

- **坑 #6：QEMU `usb-host` 默认 `guest-reset=on` 打挂 `NOKIA BOOTMGR` Bulk-OUT**
  - **现象**：WPinternals 2.9.2 在发送 `NOKV` / 切模式时 Bulk-OUT 静默挂起 10 秒直到手机超时重启，最初极易误判为 WPinternals 版本 Bug。
  - **根因**：Linux 宿主机直连实测 `NOKI`/`NOKV`/`NOKT` 均为 **0 ms 瞬回**；真正元凶是 QEMU `usb-host` 透传时默认向设备发 `USBDEVFS_RESET`，而 MSM8960 早期 UEFI 的 `NOKIA BOOTMGR` 协议栈无法承受额外 USB Reset，重置后 Bulk-OUT 端点彻底假死。
  - **方案**：在 `vmctl.py` 中为直通设备强制关闭复位与流水线：`guest-reset=off,pipeline=off`。

- **坑 #7：降级 WPinternals 2.8 撞上 135 ms 模式切换竞态**
  - **现象**：排查坑 #6 期间曾试切 WPinternals 2.8，触发 `Error using FFU`。
  - **根因**：2.8 在切 `BOOTMGR → Flash` 后提前 135 ms 发送 `NOKXFS`，手机尚未就绪。
  - **方案**：切回已修复该竞态的 WPinternals 2.9.2。

- **坑 #8：QEMU `hostport=1` 漏抓 `<1s` 同 VID:PID 重枚举**
  - **现象**：`NOKIA BOOTMGR` 与 `NOKIA FLASH` 共用同一个 VID:PID（`0421:066e`）且切换耗时 `<1s`，QEMU 仍握着旧句柄不重挂，导致 WPinternals 永远卡在 `Assembling data for unlock`。
  - **方案**：编写 50 ms 高频轮询桥接守护进程 `usb_bridge.py`，监测 `devnum` 变化并按精确 `hostbus/hostaddr` 热拔插到 QEMU QMP。

- **坑 #9：Engineering SBL3 Mass Storage (`05c6:9006`) 双重奇葩缺陷（64 KB 读超时 + 非标准接口号 20）**
  - **现象 A（Linux 宿主机）**：直接 `dd` 读备份每 30 秒报一次 SCSI 超时卡死。
    - **根因**：SBL3 大容量存储固件单次 SCSI 读取上限仅 **64 KB**，而 Linux 默认 `max_sectors_kb = 120`（120 KB）。
    - **方案**：将 `/sys/block/sdX/queue/max_sectors_kb` 限流为 **32**（并写入 udev 规则），30 分区备份全程零超时极速完成。
  - **现象 B（Win10 虚拟机）**：直通 `05c6:9006` 给 Win10 后被误装成损坏的 `Marshall London USB Composite Device 9006`，强换 `usbccgp.sys` 也亮黄色感叹号。
    - **根因**：该 SBL3 描述符违反 USB 规范——声明 2 个接口，但 Mass Storage 接口号却写成 `20`。
    - **方案**：放弃直通物理 USB，由 Linux 宿主机以 `max_sectors_kb=32` 接管原始块设备 `/dev/sdX`，再通过 QEMU `usb-bot` 模拟一块完全合规的虚拟 USB 磁盘（`QUALCOMM MMC_STORAGE`, `removable=off`）递给 Win10，WPinternals 瞬间识别并一次性完成解锁！

---

### Phase 2A：自研 ARM32 UEFI 引导器与主线 Linux 6.12 首次点亮（`12-02 19:16 ～ 20:41`）

#### 核心步骤
1. 编写纯 C + 汇编 ARM32 PE32 UEFI 引导器 [lumia_boot.c](../linux-port/bootloader/lumia_boot.c) + [arm_deinit.S](../linux-port/bootloader/arm_deinit.S) + [fdt_patch.c](../linux-port/bootloader/fdt_patch.c) + [elf2efi.py](../linux-port/bootloader/elf2efi.py)：
   - 启动即关闭 60 秒 UEFI 看门狗；
   - 按住 **音量减** 自动链式加载原厂 `bootarm_wp.efi`（完整保留 WP8.1 双系统）；
   - 将 GOP 信息与 79 条 UEFI 内存映射写入 `\linux\uefi_log.txt`，原地修补 DTB 并 `ExitBootServices` 跳转 Linux `zImage`。
2. 编写原生 Linux 切换工具 [lumia_ctl.py](../tools/lumia_ctl.py)（脱离 Windows 直接把手机切进 Mass Storage Mode）与安全刷写脚本 [deploy_linux_efiesp.sh](../tools/deploy_linux_efiesp.sh)（强制检查 split-EFIESP 的 `BPB reserved_sectors == 0xFFFF`、仅通过 `mtools` 写入并做 SHA-256 回读校验）。
3. 编译主线 `Linux 6.12` `zImage` + `qcom-msm8960-nokia-eos.dtb` + BusyBox initramfs，首次在 Lumia 1020 上亮起企鹅 Logo，并打通 **USB Composite Gadget（CDC-ECM `172.16.42.1` + CDC-ACM `/dev/ttyACM0`）**。

#### 遇到的坑与处理方案

- **坑 #10：首次启动花屏细字，随即在 `/init` 前静默死机**
  - **现象**：屏幕出现扭曲细小文字，内核在启动到一半时静默卡死。
  - **根因**：
    1. 诺基亚 GOP 汇报分辨率 `768×1280`、`PixelsPerScanLine = 800`，但把 `FrameBufferSize` 错报成 `768*1280*4 = 0x003C0000`，而真实显存占用是 `800*4*1280 = 0x003E8000`——`simplefb` `ioremap_wc` 少映射了 160 KB，刷到第 1228 行时直接越界触发内核崩溃！
    2. 同时使用 UEFI `ConOut` 和直接写 Framebuffer 造成绘制冲突。
  - **方案**：在 [lumia_boot.c](../linux-port/bootloader/lumia_boot.c) 中直接读取硬件 MDP4 `DMA_P` 寄存器（`0x05190000..0x0519000C`）获取真实 stride/bpp，将 `simple-framebuffer` 保留内存扩大至完整 4 MiB（`0x00400000`），去除 `ConOut` 重叠绘图 → 画面清晰，顺利进 bash！

- **坑 #11：`/init` 报错 `mount: not found`，且 33 秒后 USB PHY 断电**
  - **现象**：ConfigFS USB Gadget 没建起来；33 秒后核心 LDO 被内核自动关闭。
  - **根因**：[init](../linux-port/initramfs/init) 把 `/bin/busybox --install -s /bin` 写在了 `mount /proc /sys /sys/kernel/config` 之后；同时 `pm8921_l3`（USB 3.075V PHY 供电）缺少常开属性被 regulator 框架回收。
  - **方案**：把 `busybox --install` 移到 `/init` 最顶部；在 DTS 中给 `pm8921_l3` 加上 `regulator-always-on`。

- **坑 #12：`msm_hsusb 12500000.usb: probe failed with error -16 (-EBUSY)`**
  - **现象**：USB 控制器驱动加载失败，宿主机看不到任何 USB 设备。
  - **根因**：WP8.1 UEFI 的 `UsbConfigExitBootService` 把 GCC `USB_HS1_XCVR_FS_CLK` 留在了 M/N 复位态（`MNCTR_EN=0`），且主线 `gcc-msm8960.c` 给它加了 `CLK_SET_RATE_GATE`，改频直接返回 `-EBUSY (-16)`。
  - **方案**：
    1. 修改 `gcc-msm8960.c` 移除 `CLK_SET_RATE_GATE`；
    2. 修改 `ci_hdrc_msm.c` 在启用 `XCVR_CLK` 前清零 `MNCTR_RST` 并先使能 `PLL8` + `H_CLK`；
    3. 按 DSDT `PHYC` 补入原厂 ULPI PHY 序列（`0x81=0x38, 0x82=0x14`）。
    - **结果**：4.5 秒即枚举出 `1d6b:0104`（CDC-ECM ping 0.19 ms + CDC-ACM 串口）。

- **坑 #13：`setsid: can't execute 'cttyhack'`、无 `telnetd` 且 `/dev/ttyACM0` 无权限**
  - **现象**：串口与网络交互 shell 起不来。
  - **根因**：Alpine `busybox-static` 裁剪掉了 `cttyhack` 和 `telnetd`；宿主机 `/dev/ttyACM0` 未授权。
  - **方案**：在 `/etc/udev/rules.d/51-lumia-1020.rules` 追加 `1d6b:0104` tty 规则；`/init` 改为 `setsid /bin/sh -i`（ACM）和 `nc -l -p 2323 -e /bin/sh`（ECM）；编写宿主机一键交互工具 [lumia_shell.py](../tools/lumia_shell.py) 与 [lumia_acm.py](../tools/lumia_acm.py)。

---

### Phase 2B-1：双核 SMP、eMMC BAM DMA、硬件重启、7 秒 OTA、传感器与 NFC（`12-02 20:42 ～ 23:27`）

#### 核心步骤
1. 打通双核 Krait SMP（CPU0 + CPU1）、硬件重启 (`PS_HOLD`)、看门狗 (`qcom_wdt`)。
2. 启用 eMMC BAM DMA，编写零接触 USB OTA 脚本 [lumia_ota.py](../tools/lumia_ota.py)（全自动通过 USB 写入手机内 `EFIESP` 分区 + SHA-256 校验 + 自动重启，迭代周期缩至 **7 秒**，告别反复手动按组合键！）。
3. 一次性点亮并实测全部 5 颗 I2C 传感器（加速度、陀螺仪、磁力计、气压计、光距）、`PN544C3` NFC 以及 4 颗物理侧键（音量+/-、半按对焦、全按快门）。

#### 遇到的坑与处理方案

- **坑 #14：CPU1 永远 `offline`，主线 `qcom,kpss-acc-v2` 冷复位无效**
  - **现象**：系统始终只有单核在线。
  - **根因**：WP8.1 UEFI 的 `MpParkDxe.dll` 在启动时早已把 CPU1 上电并停驻在 **ACPI MP Parking Protocol v1** 自旋循环（物理地址 `0x80302000`）等待邮箱唤醒，不能再按冷启动路径操作 `KPSS ACC`。
  - **方案**：在 `platsmp.c` 中实现 `qcom,mppark` SMP 唤醒逻辑 → CPU1 **0.14 ms** 秒醒！

- **坑 #15：eMMC PIO 写 8.3 MB `zImage` 卡死并破坏 FAT 簇链**
  - **现象**：早期无 DMA 时往 `EFIESP` 写大文件在 `sync` 时永久挂起，中断重启后内核触发 `fat_free_clusters` 只读保护。
  - **根因**：`sdcc1` 未配置 BAM DMA，大块 PIO 传输卡死。
  - **方案**：在实机上验证硬件 `sdcc1bam` 位于 `0x12402000`，在 DTS 中新增 `sdcc1bam: dma-controller@12402000`（`qcom,bam-v1.3.0`）并将 `sdcc1` 寄存器长度收窄为 `0x2000`，并用 `fsck.vfat -a` 修复受损目录项 → eMMC 实测 **34.9 MB/s 读 / 29.5 MB/s 写**，彻底稳定！

- **坑 #16：`qcom,pshold` 驱动 probe 报 `-EBUSY`，无法软件重启**
  - **现象**：`reboot` 无反应。
  - **根因**：`PS_HOLD` 寄存器位于 `0x00800820`，恰好落在 TLMM pinctrl 占用的 `0x00800000..0x00803fff` 区间内，`devm_platform_ioremap_resource()` 做资源互斥检查直接返回 `-EBUSY`。
  - **方案**：修补 `msm-poweroff.c` 改用 `devm_ioremap()` 跳过独占申请 → 干净硬件重启生效。

- **坑 #17：PM8921 GPIO 侧键与 NFC 使能引脚全部错位**
  - **现象**：按键无事件、PN544 读不到。
  - **根因**：主线 `pinctrl-ssbi-gpio` 采用 **1-based** 编号（`1..44`），而初版 DTS 沿用了文档里的 0-based 编号（`0/1/5/7`）。
  - **方案**：全线修正为 1-based：`8` (Vol+)、`6` (Vol-)、`2` (半按对焦)、`1` (全按快门)、`7` (PN544 EN)。

- **坑 #18：两颗诺基亚定制传感器寄存器布局异于标准型号**
  - **现象**：`KXTNK1000`（`0x1E`）读数错乱；`L3GD20S`（`0x68`）被 `st_gyro` 拒认。
  - **根因**：
    - 逆向 `AccKxtnk1000.sys` 证实：`KXTNK1000` 数据起始寄存器是 **`0x10`**（非标准 `0x06`），12-bit 右对齐，量程位 `GSEL[1:0]` 在 **`CTRL1[6:5]`**（非 `[4:3]`，bit 6 并非分辨率位）。
    - `L3GD20S` 的 `WHO_AM_I` 寄存器位于 **`0x00`（值 `0xD6`）**，而非标准 `0x0F`。
  - **方案**：修补 `kxcjk-1013.c` 与 `st_gyro_core.c` / `st_gyro_i2c.c` 新增 `st,l3gd20s-gyro` → 全部 5 颗传感器与 NFC 均一次性实测准确！

---

### Phase 2B-2：PM8921 XOADC、原生 DRM/KMS 显示与主动充电 + 6 分钟死机破案（`12-02 23:35 ～ 12-03 16:16`）

#### 核心步骤
1. 修复主线 PM8921 XOADC，准确读取 `VBAT`、`VPH_PWR`、`VCOIN`、板温、电池温度与基准电压。
2. 攻克 MSM8960 MDP4 + MIPI DSI0 Command Mode + `Tanya` AMOLED 原生 60 Hz 驱动与背光亮度控制。
3. 编写并实测 PM8921 主动充电驱动 `qcom_pm8921_charger.c`（支持 `FAST_CHG_7` 500 mA 主动充电 + 软件 JEITA 温控）。
4. 攻克困扰 `#10/#11/#13` 多版的 **5～6 分钟空载死机** 顽疾。

#### 遇到的坑与处理方案

- **坑 #19：主线 `qcom-pm8xxx-xoadc.c` 存在两大上游 Bug，全通道饱和且为负值**
  - **现象**：所有 ADC 通道都读出饱和值 `~63905`，校准斜率 `dy` 为负（`-52920` / `-29022`）。
  - **根因**：
    1. `pm8xxx_xoadc_parse_channel()` 漏写 `ch->amux_ip_rsv` 初始化，保持 `0 (AMUX_RSV0)` 导致所有通道都在采 `XO_IN`；
    2. PM8921 XOADC 二级多路复用器输出 **16-bit 有符号二进制补码**，驱动却直接当无符号数算。
  - **方案**：在 `qcom-pm8xxx-xoadc.c` 补上 `ch->amux_ip_rsv = hwchan->amux_ip_rsv` 并在 `second_level_mux` 路径加 `*adc_code ^= 0x8000` → 实测 625 mV 基准读 `624.85 mV`、1250 mV 基准读 `1250.10 mV`（误差 `<0.02%`）！

- **坑 #20：`CONFIG_DRM_MSM=y` 编译进内核导致 USB 起不来死机 + 4 处上游未开时钟访问 AHB 总线硬锁**
  - **现象**：合入显示驱动后开机黑屏死机，且因为停在 `/init` 之前，USB 调试通道也起不来，被迫进 Mass Storage 救砖（救砖时还撞上桌面 `udisks2` 自动挂载与 `mcopy` 争抢分区，顺手在 [deploy_linux_efiesp.sh](../tools/deploy_linux_efiesp.sh) 中加入自动卸载逻辑）。
  - **根因**：上游 `drm/msm` 存在 **4 处 AHB 时钟未开就读 MMIO 导致总线永久挂死的 Bug**：
    1. `mdp4_hw_init()` 缺 `mdp4_enable/disable`；
    2. `mdp4_irq_postinstall()` 缺 `mdp4_enable/disable`；
    3. `dsi_host.c` 的 `reset_phy` 与 `sfpb_config` 跑在 `pm_runtime_get_sync` 之外；
    4. `dsi_phy.c` 在 28nm-8960 PHY 注册完时钟 provider 后把 `ahb_clk` 关了。
  - **方案**：将 `CONFIG_DRM_MSM=m`、`panel-nokia-eos-tanya=m` 改为可加载模块（`/init` 先起 USB 再 `modprobe`，彻底杜绝“显示挂了连不上手机”），并逐一修补上述 4 处时钟门控（`mdp4_kms.c`、`mdp4_irq.c`、`dsi_host.c`、`dsi_phy.c`）。

- **坑 #21：DSI Command Mode 点屏 6 连坑（`-EINVAL`、`-ETIMEDOUT -110`、上游时钟树双 Bug、错配 AHB 时钟、UEFI 自刷新冲突）**
  - **现象**：`msm.ko` 加载后依次出现 panel 初始化失败、DSI 命令超时 `-110`、画面无刷新、10 分钟控制台黑屏后 DPMS 挂起。
  - **根因（逐层剥出 6 个独立故障）**：
    1. **时钟树 Bug #1（`clk-rcg.c`）**：`clk_rcg_bypass2_set_rate()` 未清掉 UEFI 留下的 `/8` 预分频，导致 `dsi1_byte_clk` 慢了 8 倍（仅 5.59 MHz）；`clk_rcg_esc_determine/set_rate()` 向下截断分频，导致 `esc_clk` 超过 20 MHz LP 规范（应改为 `DIV_ROUND_UP`）。
    2. **时钟树 Bug #2（`dsi_phy_28nm_8960.c`）**：PLL 关闭时 `recalc_rate` 返回 0；写 `PLL_CTRL_2/3/9` 用 `|=` 前没清旧位；`restore_state` 错写 0；缺 `PHY_LDO_CTRL = 0x25`。
    3. **DTS 致命配错**：`dsi0_phy` 的 AHB 时钟错填成了 `DSI_M_AHB_CLK`，正确应为 **`DSI_S_AHB_CLK`**——配错时所有写 PHY 寄存器的操作都被硬件静默丢弃！
    4. **UEFI 自刷新竞态**：UEFI 开启了 DSI 自动刷新，不先停掉（写 `0x14c/0x118/0x100` 并等 `DISP_STATUS == 0` 排空）会与 Linux 抢总线。
    5. **MDP4 Command Mode 路径不完整**：缺 `INTF_DSI_CMD` + `BIT(26)`（`mdp4_dsi_encoder.c`）、`OVLP0_KICK (0x04)`（`mdp4_crtc.c`）、`needs_dirtyfb`（`mdp4_plane.c`）、`FBINFO_VIRTFB`（`msm_fbdev.c`）及 `panel.prepare_prev_first = true` + LP 模式 `RDID`（`panel-nokia-eos-tanya.c`）。
    6. **控制台自动息屏**：默认 `consoleblank=600` 触发未完备的 Command Mode DPMS 熄屏。
  - **方案**：全部逐项修复并在 cmdline 加入 `consoleblank=0` → **原生 768×1280 @ 60 Hz DRM/KMS + 0～255 AMOLED 亮度调节实机肉眼验证完美通过！**

- **坑 #22：调试期间电池掉到 `3.046V`（3%）+ `iio_read_channel_processed()` 返回值陷阱**
  - **现象**：插着 USB 线开发，电池却一路掉到 `3.046V` 险些关机；写好充电驱动后首版却读出 `vph=0mV`。
  - **根因**：
    1. WP8.1 UEFI 退出时把 PM8921 限流留在了 `IUSB_MAX = 100 mA` 且 `CHG_EN = 0`，Linux 侧原先没有充电驱动；
    2. 内核 API `iio_read_channel_processed()` 成功时返回 **`IIO_VAL_INT`（即 `1 > 0`）** 而非 `0`，写 `if (ret)` 直接当失败处理了；另外 `chg_temp (0/e)` 在上游 XOADC 中返回原始 uV 不能直接按温度用。
  - **方案**：先按 VolDown 进 WP8.1 补满电；在 `qcom_pm8921_charger.c` 中将判定改为 `ret >= 0`、排除 `chg_temp`、尊重诺基亚硬件天花板（`4340 mV / 1475 mA`）、编程 `BOOT_DONE` / `ENUM_TIMER_STOP` / `IUSB_MAX=500mA` / `CHG_VDD_MAX=4240mV` / `CHG_EN=1` + 软件 JEITA → 实测稳定快充（`VPH_PWR=4.24V`, `VBAT=4.166V` 93%）。

- **坑 #23（经典大案）：空载静置 5～6 分钟整机必死机（同时挖出两个独立根因）**
  - **现象**：`#10/#11/#13` 只要开机放着不管 5～6 分钟，屏幕卡死、USB 网卡与串口全部失联。开启 `SOFTLOCKUP_DETECTOR` + `DEBUG_SPINLOCK` 后，用户抓拍屏幕照 `20261203_161032253.JPG` 露出决定性铁证：
    - `mdp4 vblank time out, intr=00004011/00000511`（硬件中断位已举起且未屏蔽，但 `mdp4_irq()` 从未执行）
    - `BUG: soft lockup - CPU#0 stuck for 26s! [swapper/0:0]`，PC 停在 `default_idle_call+0x1c`（`cpsie i` 刚开中断的瞬间）。
  - **真凶 #1（主因，`qcom-pm8xxx.c` 硬件中断风暴）**：
    - 诺基亚 UEFI 在 PM8921 里遗留了未屏蔽的充电器/BMS 硬件中断；
    - 充电运行约 4.5～5 分钟后该未注册硬件中断触发，把低电平触发的 `TLMM GPIO 104` 拉低（走 **`GIC_SPI 16`，中断号 48 < 75 MDP4 且 < 100 USB**）；
    - 上游 `pm8xxx_irq_block_handler()` 查不到对应 Linux IRQ，**既没清也没屏蔽它**，且 `pm8xxx_irq_handler()` 还盲目返回 `IRQ_HANDLED`！
    - 于是 `GIC_SPI 16` 在 CPU0 上以百万次/秒无限重入，把所有更大中断号的 `MDP4 (75)` 和 `USB (100)` 活活饿死！
  - **真凶 #2（顺藤摸瓜挖出的上游死锁，`mdp4_irq.c`）**：
    - `mdp4_enable_vblank()` / `mdp4_disable_vblank()` 运行在 `vbl_lock` 关中断自旋锁和软中断定时器上下文里，上游代码竟在里面调 `mdp4_enable/disable()`（内部 `clk_prepare_enable()` 抢可睡眠互斥锁 `prepare_lock`），构成经典的原子上下文睡眠 / AB-BA 死锁隐患。
  - **方案（`#14` 双重根治）**：
    1. 在 `qcom-pm8xxx.c` probe 时一次性清零并屏蔽 PM8921 全部 256 路硬件中断；运行期遇到任何未映射 hwirq 立刻自动屏蔽清除并打日志；`masters == 0` 时返回 `IRQ_NONE`；
    2. 在 `mdp4_irq.c` 中移除 vblank 回调里的睡眠时钟调用（MDP4 时钟在 KMS 生命周期内已常开）。
    - **结果**：杂散中断彻底归零（PMIC 中断次数与 XOADC 采样精确 1:1 对应），空载数小时纹丝不动！

---

### Phase 2B-3A：RIVA / WCN3660 无线核心破冰（`#12` → `#15`，`12-03 14:50 ～ 16:36`）

#### 核心步骤
1. 补齐 RIVA/Iris 供电树、TrustZone PAS 鉴权（`qcom_scm_pas_auth_and_reset(6)`）、旧版 `WLAN_CTRL` SMD 通道驱动（`wcnss_ctrl.c`）与 `rpmcc-msm8960`。
2. 逐个扫清以下三个硬核拦路虎后，在 `#15` 上首次将 RIVA 无线核心带入 `running`，全部 SMD 通道（`WLAN_CTRL`、`APPS_RIVA_BT_CMD/ACL`、`APPS_FM`、`sys_mon`）开启，**`wlan0`（`78:92:3e:xx:xx:xx`，fw `0.1.1.0`）** 与 **`hci0`（`78:92:3e:yy:yy:yy`，BT 4.0）** 双双上线！

#### 遇到的坑与处理方案

- **坑 #24：RIVA Proxy 电源撤票拉塌 SoC 电压 + 诺基亚特有供电脚**
  - **现象与根因**：`pm8921_s3`（VDDCX）和 `pm8921_l24`（VDDMX）未设 `regulator-always-on` / `regulator-boot-on`，RIVA 启动完成后撤销代理投票会把整个 SoC 电压拉掉；此外必须在 `qcom_mdt_load` 前先在 `wcnss_prepare()` 中给 RIVA/Iris 上电，并把 Iris `vdddig` 正确接到 `pm8921_lvs1`。
  - **方案**：在 DTS 中补齐 `always-on`/`boot-on` 及 `lvs1`，修补 `qcom_wcnss.c` 的上电时序与有界 IRIS 轮询。

- **坑 #25：`#12` 启用 `rpmcc` 后 USB 网卡无法枚举（`WARNING: isr_setup_status_phase`）**
  - **现象**：刷入 `#12` 后能正常亮屏进终端，但宿主机完全识别不到 USB 网卡，屏幕打印 `ci_hdrc` `isr_setup_status_phase` 警告。
  - **根因**：`#12` 只给 `qcom_scm` 绑定了 `RPM_DAYTONA_FABRIC_CLK`，`scm` 探测完把它关掉时顺手把 USB 控制器共用的 Daytona 总线时钟也停了。
  - **方案**：先用 `lumia_ctl.py mass-storage` 自动捕获救回，再给 `ci_hdrc_msm.c` 和 `&usb1` 加上独立的 `RPM_DAYTONA_FABRIC_CLK`（`"bus"`）投票 → `#13` USB 零警告秒枚举。

- **坑 #26（巅峰破案）：RIVA 鉴权成功 200 ms 后整机瞬间静默硬冻结**
  - **现象**：TrustZone 对 `qcwcnss8960.mbn` 鉴权并 SSD 解密返回 `ret=0`，但 `t ≈ 200~250 ms` 时两颗 Krait CPU 瞬间彻底硬死，连 softlockup 都打不出。
  - **定位过程**：在 `qcom_wcnss.c` 加入每 50 ms 的 PMU/XPU 遥测，照片 `20261203_162425116.JPG` 显示：
    - `xpu=1`（完全没有 XPU 权限违例！）
    - `t=50ms: pmu=00070017`（RIVA ARM9 已成功运行）
    - `t=100ms: pmu=00000000`（**RIVA 进入了电源折叠休眠！**）
    - `t=150ms: pmu=00070017` → 随后在 `150~200ms` 整机硬锁。
    - 接着用 `/tmp/devmem 0x00108600` 直读硅片里的 RPM APPS 投票表，**100% 实锤**：诺基亚 UEFI 把 APPS 对 **`CXO`、`APPS_FABRIC`、`SYS_FABRIC`、`MM_FABRIC`、`SFPB`、`CFPB`、`MMFPB`、`EBI1 (DDR)`** 的投票全留成了 **`0x00000000`**（只有 `PXO=1` 和刚投的 `DAYTONA` 非零）！平时没人找 RPM 仲裁相安无事，**RIVA 一启动并在 `t=100ms` 休眠撤票，RPM 重新汇总 `max(APPS=0, RIVA=0) = 0`，当场把 DDR (`EBI1`) 和系统总线时钟掐断**，双核 Krait 瞬间僵死！
  - **方案（`#15` 一击必杀）**：在 `clk-rpm.c` 的 `msm8960_clks[]` 中补全 `RPM_CXO_CLK`（标 `CLK_IS_CRITICAL`）及全部 Fabric/EBI1 时钟并由内核主动投票 → RIVA 彻底稳定运行，`wlan0` + `hci0` 首次点亮！

> **节点交接**：此时 Antigravity 周限额触顶暂停（`2026-12-03 16:36`），接下来由 **Codex** 从 `16:37` 无缝接棒推进！

---

## 第二部分：Codex 接力阶段全程回顾（`2026-12-03 16:37` ～ `2026-12-06 00:06`）

> 本部分全部还原自 `~/.codex/sessions/2026/12/03/rollout-2026-12-03T16-37-57-01a23b0d-9d91-7930-b2ad-26add810ca78.jsonl` 并与工作区源码、日志交叉核验。

---

### 阶段 C-1：Wi-Fi 全数据通路、蓝牙加密配对与分区/RootFS 探底（`12-03 16:37 ～ 17:17`）

#### 核心步骤
1. 先将 `#15` 干净基线备份到 `build-linux/lumia-baseline-15/`，编写一键拉起与验证工具 [lumia_riva.py](../tools/lumia_riva.py)。
2. 攻克 5 GHz WPA2 关联后，在实机上跑通 **5 GHz WPA2 入网 → DHCP → 3 × 16 MiB 随机数据下载且 SHA-256 100% 校验一致 → 断线重连**；蓝牙通过宿主机 BlueZ 完成 **配对 + 加密 L2CAP 512 B 双向回环通信**。
3. 审计 32 GB eMMC GPT 分区表与 WP8.1 `Data` 分区状态，确认可用于持久化的空闲边界；实测 Alpine ARMv7 ext4 在 RAM 及 USB SSH-反向-NFS 跨重启运行；将调试端口 `:2323` 收紧仅绑定 `172.16.42.1`；实测 `s2idle` 休眠/唤醒一次。

#### 遇到的坑与处理方案

- **坑 #27：Wi-Fi + 蓝牙首次合并探测触发单次重启；Channel 144 报 `hal_start_scan err=5`**
  - **现象**：首次将 Wi-Fi 扫描与 BT 探测合并在同一脚本执行时手机重启了一次；后续单独扫描扫出 21～23 个 AP，但内核日志出现 `hal_start_scan err=5`。
  - **根因**：拆分流程后 Wi-Fi 与蓝牙单独均稳定（蓝牙正常收 61 条 HCI 事件）；`err=5` 精准对应 WCN3660 固件 `0.1.1.0` 不支持 5 GHz 的 **Channel 144** 扫描。
  - **方案**：在 [lumia_riva.py](../tools/lumia_riva.py) 中分步初始化并显式规避非法信道干扰。

- **坑 #28：5 GHz WPA2 四次握手超时失败（WCN3660 旧版 STA/BSS 报文格式不兼容）**
  - **现象**：能扫描出所有 2.4/5 GHz AP，但连接 WPA2 网络时关联/握手阶段反复超时。
  - **根因**：上游 `wcn36xx` 仅对固件 `1.2.2.24` 走旧版 `config_sta_v0` / `config_bss_v0` 报文，其余一律发 `v1` 结构体；但 Lumia 1020 的 WCN3660 固件 `0.1.1.0` 实际上也使用 **`v0` 结构体布局**，发 `v1` 被 RIVA 固件直接拒收。
  - **方案**：修补 `smd.c` 新增 `wcn36xx_uses_v0_sta_bss()` 判断（匹配 `RF_IRIS_WCN3660` 且固件 `0.1.1.0` 时走 `v0`）→ 5 GHz WPA2 瞬间连上，48 MiB 连续下载 SHA-256 零差错！

- **坑 #29：eMMC GPT CRC 告警与 WP8.1 `Data` 分区 NTFS 休眠锁**
  - **现象**：`parted`/`fdisk` 提示主/备 GPT 不一致告警；尝试挂载 `/dev/mmcblk0p28`（`Data`）时 `ntfs-3g` 返回退出码 `14`（休眠中）。
  - **根因**：
    1. 逐字节比对 12-02 备份确认磁盘完好无损，GPT 告警源自诺基亚原厂本身在 Entry 18（`BACKUP_BS_NV` vs `UEFI_BS_NV`）和 Entry 31 上的主备差异；且全盘分区间最大缝隙仅 4 MiB；
    2. 即使正常关机退出 WP8.1，`Data` 分区仍带着 NTFS 休眠/快速启动脏标志。
  - **方案**：严禁任何写操作、严禁修复 GPT，对 `mmcblk0p28` 严守只读边界以保护双系统安全。

---

### 阶段 C-2：完整音频子系统（ADSP Q6 + SLIMbus + WCD9310 DMIC + TFA9887 智能外放， `12-03 17:18 ～ 12-04 21:53`）

#### 核心步骤
1. 新建独立 ALSA 内核构建目录 `build-linux/lumia-alsa/`（因 `#15` 未编入 ALSA 符号），编写 MSM8960 ADSP 远程处理器驱动 `qcom_msm8960_adsp.c`，成功加载 `qcadsp8960.mbn`（`0x8da00000`, 8 MiB）。
2. 逐层攻克 APR 协议、SLIMbus 总线、WCD9310 (`Tabla`) 编解码器与 QDSP6 AFE/ADM/ASM，编写 [lumia-adsp-apr-probe.c](../linux-port/drivers/lumia-adsp-apr-probe.c)、[wcd9310-slim-id.c](../linux-port/drivers/wcd9310-slim-id.c)、[lumia-eos-audio.c](../linux-port/drivers/lumia-eos-audio.c) 与测试工具 [lumia_audio.py](../tools/lumia_audio.py)，实现 **底部数字麦克风 (`WCD9310 DMIC0`) 48 kHz 25 秒实景拍手录音（+33～37 dB SNR）**。
3. 逆向与安全接管 NXP `TFA9887` (`Maximus`, I2C1 `0x34`, rev `0x0012`)，编写完整带防烧保护的 ASoC 驱动 [lumia-maximus.c](../linux-port/drivers/lumia-maximus.c) 及验证工具 [lumia_speaker_probe.c](../tools/lumia_speaker_probe.c)、[lumia_speaker_test.py](../tools/lumia_speaker_test.py)、[lumia_maximus.py](../tools/lumia_maximus.py)，加载全部 6 份原厂 CoolFlux DSP/扬声器保护文件，通过 **`aplay` 播放 997/1351/1763 Hz 纯音 → 内置麦克风声学回录（+56～63 dB 峰值信噪比）** 闭环验收！

#### 遇到的坑与处理方案

- **坑 #30：ADSP 双段内存加载 & WP8.1 工厂 APR 服务号/报文头偏移**
  - **现象**：`qcadsp8960.mbn` 既含 DDR 段又含内部 RAM 段；APR 发包全部超时无回包。
  - **根因**：
    1. WP8.1 ADSP 固件的 AP 侧源服务号与主线 Linux 不同：AFE=`3`、ASM=`4`、ADM=`5`（主线直接复用目标服务号 `4/7/8`），且工厂 APR 响应头比探测脚本预期多 4 字节（24 字节）。
  - **方案**：在 `qcom_msm8960_adsp.c` 实现双段映射加载；在 `apr.c` 新增 `apr_lumia_source_service()`，对 `nokia,eos` 自动双向重映射 `src_svc`/`dest_svc`。

- **坑 #31：SLIMbus 三连坑（RX 队列竞态、WCD9310 复位脚没开输出、复位后沿用旧逻辑地址）**
  - **现象**：SLIMbus 丢包、WCD9310 读不到芯片 ID、重启或二次复位后通信失联。
  - **根因**：
    1. `qcom-ctrl.c` 的 RX 环形队列先推进尾指针再写消息，引发并发竞态；
    2. `PM8921 GPIO 34`（WCD9310 低有效复位脚）在硬件上默认**关闭了输出缓冲**；
    3. 芯片复位后，`core.c` / `messaging.c` 直接复用内核里缓存的逻辑地址，没有重新向芯片下发逻辑地址分配帧！
  - **方案**：修复 RX 队列入队顺序；在 DTS 中给 `PM8921 GPIO 34` 配齐 1.8V 推挽输出 pinctrl；修改 SLIMbus 核心层强制重发地址分配 → 跨重启 100% 稳定读出 WCD9310 芯片 ID `02 00 00 01`（rev 2）。

- **坑 #32（音频最硬核一役）：旧版 MSM8960 ADSP 的 6 重协议不兼容，逐层打通才录出第一声波形**
  - **现象与 6 层连环拆解**：
    1. **AFE 端口配置被拒**：主线发 `0x100ef`，旧版 ADSP 拒收 → 在 `q6afe.c` 实现 WP8.1 旧版 `0x100d3` 与 `0x100ca`/`0x100cb`。
    2. **ADSP SLIMbus Satellite 握手缺失**：ADSP 从设备 `217:1:3:0` 等待高通旧版管理器能力握手（`slim-msm-ctrl.c` 逻辑）→ 在 `qcom-ctrl.c` 补全握手响应。
    3. **MSM8960 PGD (`217:1:5:0`) 未使能**：ADSP 查询 PGD 数据端口失败 → 在 `qcom-ctrl.c` 与 DTS 中开启 PGD 及对应 BAM 时钟。
    4. **WCD9310 TX 端口 1-based 编号**：逆向 `qctablacodec8960.sys` 发现原厂端口按 1 起算，主线发 0-based 触发 ADSP 断连并报 `err 1` → 改为 1-based 并做动态通道申请/释放。
    5. **ASM / ADM 旧版内存映射与路由命令**：ASM 拒收 `0x10d92 (err 8)`、ADM 拒收 `0x10326` → 在 `q6asm.c` 实现 `0x10c45`/`0x10d8c`/`0x10c46`，在 `q6adm.c` 实现 `0x10319`/`0x1031a`。
    6. **零数据 → 全零采样两连击**：`arecord` 能跑但收不到 PCM → 在 `stream.c` 补齐 SLIMbus 数据时隙分配（32-slot 子帧、24 ctrl slots、数据占 slot 28..31）；接着收到了数据却全是 `0x00` → 定位到 [wcd9310-slim-id.c](../linux-port/drivers/wcd9310-slim-id.c) 未置位 WCD9310 `DEC1` 数字输入选择位！开启后立刻录出清晰拍手脉冲（+33～37 dB SNR）！

- **坑 #33：`TFA9887` (`Maximus`) 智能功放若跳过 CoolFlux 会烧毁微喇叭**
  - **现象与风险**：主线通用功放模式不加载扬声器热/振幅模型，直接开满幅度极易烧毁诺基亚定制微型扬声器。
  - **方案**：在 [lumia-maximus.c](../linux-port/drivers/lumia-maximus.c) 中强制加载全部 6 份原厂 CoolFlux 配置（`dsp1.patch`、`dsp2.patch`、`Model.speaker`、`AudioDefault.config`、`AudioMax.preset`、`AudioBiquads.eq`），固件缺失则拒绝放音；校验出厂 MTP 音圈阻抗 `6.072 Ω`；配置 `PRI_MI2S_RX`（port 6，48 kHz 16-bit 立体声，3.072 / 1.536 MHz 时钟）；提供 `Speaker Playback Volume` 混音器控制，并在 `aplay` 停止或 `SIGINT` 时强制拉回关断态 `0x0245`。

---

### 阶段 C-3：脱离主机独立冷启动（Alpine 3.24.3）与 XFS v5 根卷筹备（`12-04 22:10 ～ 12-05 18:35`）

#### 核心步骤
1. 编写独立镜像构建流水线 [lumia_build_standalone.py](../tools/lumia_build_standalone.py)、引导切换脚本 [lumia-alpine-bootstrap](../linux-port/initramfs/lumia-alpine-bootstrap)、服务拉起脚本 [lumia-boot-services](../linux-port/initramfs/lumia-boot-services) 与 [asound.conf](../linux-port/initramfs/asound.conf)。
2. 成功实测 **彻底拔掉 USB 数据线独立冷启动进入 Alpine Linux 3.24.3**，开机自动拉起显示、充电、音频（DMIC + TFA9887）、Wi-Fi 与蓝牙（日志留存 `build-linux/lumia-camera/alpine-after-manual-usb-detach.log`）。
3. 响应用户选择 **XFS v5** 作为未来持久化根卷的偏好，在 `build-linux/lumia-xfs/` 编译 `xfs.ko` + `libcrc32c.ko`，实测 384 MiB XFS v5 CRC 根卷在 RAM 中运行及按 UUID 挂载启动逻辑。

#### 遇到的坑与处理方案

- **坑 #34：12.8 MB 单体 initramfs 导致内核静默死机（ARM32 HighMem 越界）**
  - **现象**：把 Alpine 根目录 + 内核模块 + 固件全打进单个 12.8 MB `initramfs-standalone.cpio.xz` 后，手机开机卡死且无 USB 响应。
  - **根因**：`lumia_boot.efi` 的 UEFI 内存分配器把 12.8 MB initramfs 放到了高物理地址 **`0xFD0E9000`**，超出了 ARM32 内核启动初期的 **lowmem 线性映射区**，内核无法解包！
  - **方案**：
    1. 先用 USB Mass Storage 救回，并将方案拆分为：**841 KB 超小 `initramfs-alpine-bootstrap.cpio.gz`**（稳稳落在低内存，且自带救援回退 `/init-recovery`）+ 放在 `EFIESP` 里的 **`alpine-root.cpio.xz`（12.8 MB）**，启动后由 `lumia-alpine-bootstrap` 做 SHA-256 校验并解压到 tmpfs `switch_root` → **拔线独立冷启动一次通过**！
    2. 同步修补了 [lumia_boot.c](../linux-port/bootloader/lumia_boot.c)，将 DTB 与 initramfs 分配严格约束在 `[RAM_BASE+48M, +128M]`（新版 `lumia_boot.efi` 已编译验证于临时目录，暂未刷入 EFIESP，现用拆分方案足够稳妥）。

- **坑 #35：XFS v5 最小卷 300 MiB vs `EFIESP` 仅剩 657 KiB**
  - **现象**：想把 XFS v5 根卷直接落盘 eMMC 时空间严重不足。
  - **根因**：`mkfs.xfs` v5 硬性要求至少 **300 MiB**，而 `EFIESP` 总空间已仅剩 657 KiB，且不触碰 WP8.1 `Data` 分区的前提下 eMMC 没有 300 MiB 连续空白区。
  - **方案**：先在 RAM 中完整跑通 384 MiB XFS v5 + UUID 引导链路，把 `xfs.ko` 与 bootstrap 支持都预备就绪；待用户决定分区策略（如腾出独立持久化空间或改方案）即可一步落盘。

---

### 阶段 C-4：41MP PureView 相机底层链路打通与实景黑电平卡点（`12-05 18:40 ～ 12-06 00:06`）

#### 核心步骤
1. 编写传感器探针 [lumia-galileo2-probe.c](../linux-port/drivers/lumia-galileo2-probe.c) 与完整 MIPI CSI/ISPIF/VFE33 DMA 驱动原型 [lumia-csi-probe.c](../linux-port/drivers/lumia-csi-probe.c)。
2. 成功唤醒 41MP **Galileo2** 传感器，读出实片身份：`ID=0x21c7`、`mfr=0x0c`、`rev=0x08`、最大分辨率 `7727×5367`、GRBG RAW8/10/12、2/4-lane D-PHY。
3. 完整打通整条相机硬件链路：
   **`Galileo2 (0x21C7)` → 4-lane `CSIPHY0` → `CSID0 (0x02000011)` → `ISPIF RDI0` → `VFE 3.3 (0x00030408)` `WM0` DMA**（0 ECC 错 / 0 CRC 错 / 0 FIFO 溢出 / 0 边界越界）。
4. 实机逐像素验证通过：
   - **320×240 MIPI RAW10**（96,000 B，纯色 GRBG `[640, 320, 960, 160]` 及 PN9 随机图案，`vfe33-raw10-verified.log`）；
   - **3864×2684（10.4 MP 2×2 合并，12,969,088 B）RAW10**（`vfe33-binned-solid.log`，`2026-12-06 00:02`）。

#### 遇到的坑与处理方案

- **坑 #36：`CAMCLK0` 缺少 9.6 MHz 频点且门控时钟不向上传递设频**
  - **现象**：原厂 PEP `CAMS` 要求提供精确 `9.6 MHz` 主时钟，但探针读出 `27 MHz` 触发安全保护中止上电。
  - **根因**：上游 `mmcc-msm8960.c` 的 `clk_tbl_cam[]` 里根本没有 `9.6 MHz`（只有 8 和 12 MHz），且 `CAMCLK0_CLK` 门控节点没有向上传递频率设置到父级 `CAMCLK0_SRC`。
  - **方案**：在 `mmcc-msm8960.c` 新增 `{ 9600000, P_PLL8, 4, 1, 10 }`，并在 DTS 中用 `assigned-clocks`/`assigned-clock-rates` 直接对 `CAMCLK0_SRC` 设频 → 传感器立刻应答！

- **坑 #37：MSM8960 旧版 `CSIPHY` 版本寄存器偏移是 `0x17c` 而非 `0x188`**
  - **现象**：初测读 `0x188` 得到 `0xff`，误以为 CSIPHY 未上电。
  - **方案**：核对 MSM8960 硬件定义改读 `0x17c`（读回 `0x00`），随即在 `CSID0` 内部 RAW10 发生器（5876～6169 包，0 错）以及 `Galileo2` 外部 4-lane RAW8/RAW10 实流（3325～3451 包，0 错）上均验证通过。

- **坑 #38（重大上游 Bug）：Linux 6.12 `mmcc-msm8960.c` 把 VFE 的 `NS` 寄存器错填成 `MD`！**
  - **现象**：尽管 VFE 电源域 footswitch（`0x04000198 = 0x031f`）已开且去钳位，`ISPIF RDI0` 既看不到复位完成也收不到 SOF，整个 VFE 如同死水一潭。
  - **根因**：检查 `mmcc-msm8960.c` 发现上游代码竟然写成：
    ```c
    static struct clk_rcg vfe_src = {
        .ns_reg = 0x0108, /* 错！0x0108 是 VFE_MD，真 VFE_NS 是 0x010c！且漏写 .md_reg！ */
    ```
    结果所有 VFE 时钟配置全写进了错误寄存器，VFE 核心与 CSI 接口时钟压根没跑起来！
  - **方案**：更正为 `.ns_reg = 0x010c, .md_reg = 0x0108` → VFE 时钟立刻稳跑 **266.67 MHz**，硬件读出真身 **`VFE 3.3 (0x00030408)`**，`ISPIF RDI0` 瞬间收到 VC0 SOF（零溢出），一举跑通 10.4 MP RAW10 DMA！

- **坑 #39（Codex 停驻点 `2026-12-06 00:06`，✅ 已在 Phase 3 彻底攻破）：关闭测试图后实景画面全黑（仅黑电平基底）**
  - **现象**：切换 `stream_pattern=0` 抓取 320×240 实景帧，即便镜头对准光源、拉高曝光到 `scene_exposure=2200`、下发出厂初始化表（`scene_vendor_init=1`）并初始化 `0x0C` 伴随 IC（`scene_actuator_init=1`）、连抓 8 帧（`0x1 -> 0x8`），日志 `vfe33-scene320-settled.log` 显示像素均值始终锁死在黑电平基底 **`RAW10 mean ≈ 64.0～64.6, sigma ≈ 1.2`**，毫无感光响应。
  - **用户关键提示与根因定位**：用户敏锐指出 Lumia 1020 镜头前有物理**机械叶片快门（“门帘”）**；对照 `qccamsensor8960.asm` 发现此前跳过了 `0x3480..0x3487` 内部桥接、未下发完整机械快门开启指令 `0x0C` `0xb4`（且实测前需补齐模式补丁与 `vt_div` / 增益配置）。
  - **方案**：在 Phase 3 补齐 `scene_bridge_init=1`、`scene_mode_patch=1`、`scene_vt_div=1` 与 `shutter_cmd=0xb4`（拍完回写 `0xb1` 归位关门帘），物理门帘应声弹开，一举拍出主线 Linux 6.12 首张清晰实景照片并直通 **41.5 MP 原生出图**！

---

## 第三部分：Antigravity Phase 3 收官突破（`2026-12-06 18:30` ～ `19:52`）

本阶段彻底击穿机械快门与 41.5 MP 纯景摄影全链路，完成 **OIS 防抖 + 氙气/AF-LED 闪光灯 + 一键拍照 CLI**，并连下 **电容导航键 (`RMI4 F1A`) + 5 路 SoC 芯片测温 (`QFPROM`/`TSENS`) + `XFS v5` 现代文件系统实机验证** 三城。

---

### Phase 3A：机械快门、10.4 MP → 完整 41.5 MP 原生摄影与 VCM 自动对焦

#### 核心步骤
1. **打通机械叶片快门与 10.4 MP 实景摄影**：在 [lumia-galileo2-probe.c](../linux-port/drivers/lumia-galileo2-probe.c) 补全 `0x0C` 快门命令（`0xb4` 打开、`0xb1` 关闭）与完整出厂/桥接序列，配合 [lumia_raw10_convert.py](../tools/lumia_raw10_convert.py) 拍出首张锐利 10.4 MP (`3864×2684`) GRBG 实景图（`first_scene_3864x2684.png` / `first_scene_3864x2684.dng`，`0 ECC / 0 CRC`，`Gr=389.26` vs `Gb=389.24` 证实 `0x0006=0` 标准 GRBG 排列）。
2. **零低内存开销扩容 CMA 至 160 MiB**：在设备树 `bootargs` 追加 `cma=160M` 并经 USB OTA 热更新重启，DMA 连续池落入 ARM32 `HighMem`（实测 `CmaTotal: 163840 kB / CmaFree: 146092 kB`），足以容纳 41.5 MP Ping-Pong 双缓冲（`2 × 50.5 MiB`）。
3. **攻克全尺寸 41.5 MP (`7728×5368`) RAW10 DMA 与 VCM 对焦**：
   - 修复 [lumia-csi-probe.c](../linux-port/drivers/lumia-csi-probe.c) 中 `VFE33` 12-bit 高度位宽溢出（坑 #40）及 [lumia-galileo2-probe.c](../linux-port/drivers/lumia-galileo2-probe.c) 单 PLL 行周期截断（坑 #41），稳定拉回 **精确 `51,876,352 B`（stride `9664`，`0 ECC / 0 CRC / 0 overflow`，3.57 s @ 14.54 MB/s）** 全尺寸 41.5 MP 原生底片（`first_41mp_7728x5368.dng`）。
   - 逆向 `qccamsensor8960.asm` (`SUB_0x00412f80`) 解码内部 I2C 桥接 `0x3480..0x3487 → VCM 0x1c reg 0x03/0x04` (`focus_pos=0..1023`)，实测远/中/近景对焦梯度清晰单峰（`pos=200` 远景窗帘 `922.9`、`pos=400` 中景货架 `2559.4 (+43%)`、`pos=650` 近景 `885.7 (+67%)`），精准合焦输出 `focused_41mp_7728x5368.dng` 与 `focused_41mp_1to1_crop.png`。

---

### Phase 3B：`LC898111A` 滚珠 OIS + `Mansell` 氙气/AF-LED 闪光灯 + 一键拍照 CLI

#### 核心步骤
1. **ON Semi `LC898111A` 滚珠 OIS (`0x3E`) 实机跑通**：对照 `qccamsensor8960.asm` (`SUB_0x0041196c`、`0x4127c2..0x4127f8`) 修正 [ois-nokia-eos-lc898111a.c](../linux-port/drivers/ois-nokia-eos-lc898111a.c)（见坑 #42），实机将 8,192 B DSP 固件 `nokia-eos-lc898111a-ois.bin` 写入 RAM（396 ms）、滚珠归中初始化（19 ms），`STILL / VIDEO / CENTER / OFF` 全模式通过，并集成进 `lumia-galileo2-probe.ko`（`ois_mode=2` 实拍输出 `pureview_41mp_ois.dng`）。
2. **Nokia `Mansell` 氙气 + AF 辅光 LED (`0x28`) 实机跑通**：完善 [leds-nokia-eos-mansell.c](../linux-port/drivers/leds-nokia-eos-mansell.c)（兼容无 `CONFIG_LEDS_CLASS_FLASH` 内核 + `SW_FIRE` 50 ms 自动停充，见坑 #43），实机验证芯片指纹 `design=0x12 rev=0x04 info1=0x52 info2=0x11 id=74218100`、`/sys/class/leds/nokia-eos:flash/brightness` 辅光灯控制、以及高压储能电容充放电氙气引闪 (`xenon_strobe=1`)。
3. **一键 PureView 拍照 CLI 落地**：编写 [lumia_camera_capture.py](../tools/lumia_camera_capture.py)，支持 `--mode 41mp|10mp|320`、6 点对比度 `--af` 自动对焦、手动 `--focus`、`--ois still|video|center`、`--af-led`、`--xenon-test`，以及拍完自动关闭机械叶片快门（`0xb1`），同时将 `flash@28` 与 `ois@3e` 写入设备树实现开机自动绑定。

---

### Phase 3C：系统实用化（`RMI4 F1A` 电容键 + `QFPROM`/5 路 `TSENS` + `XFS v5` 实机验证）

#### 核心步骤
1. **前置 3 颗电容按键 (`Back / Home / Search`)**：确认主线 `Synaptics PLG0150-02`（`1-004b`）的 10 点多点触控 (`rmi4-00.fn12`) 已就绪于 `/dev/input/event1`，但主线 6.12 缺少 `RMI4 F1A`（0D 电容键）驱动。编写 [lumia-rmi-f1a.c](../linux-port/drivers/lumia-rmi-f1a.c) 并补齐设备树 `rmi4-f1a@1a`（`KEY_BACK / KEY_HOMEPAGE / KEY_SEARCH`），实机绑定 `rmi4-00.fn1a`（`irq 75 / rmi4 4 Edge`），暴露 `/dev/input/event3`（`Nokia Lumia 1020 Capacitive Buttons`）。
2. **`QFPROM` 熔丝读取 & `MSM8960` 5 路实时芯片测温 (`TSENS`)**：
   - 给设备树 `&gcc` 追加 `"syscon"` 兼容串、新增 `qfprom@700000` 与 `tsens` 子节点，一举消除自第一次点亮起一直存在的 `qcom-tsens: probe failed with error -22`。
   - 从实机 `/sys/bus/nvmem/devices/qfprom0/nvmem` 读出 `0x0c0 = 0x00030c00`（SoC PVS/speedbin bin 3）与 `0x404..0x408 = 5a 6c 56 70 6b`（恰好 5 个非零校准字节！），按 DSDT `TZ0..TZ4` 修正为 `#qcom,sensors = <5>` 后，5 路芯片温度全部上线：
     `cpu0=51.0°C` / `cpu-cluster=46.0°C` / `cpu1=52.0°C` / `gpu=45.0°C` / `msm-core=46.0°C`（对照电池 `pm8921-battery=31.1°C` 完全合理）。
3. **方案 B 正式落盘：原生 `16 GiB` XFS v5 持久化根分区 (`mmcblk0p32 / LinuxRoot`)**：
   - 在独立目录 `build-linux/lumia-xfs-mods/`（软链 `vmlinux.o` 过 `modpost`）编出与运行态 `vermagic` 100% 一致的精简模块 `libcrc32c.ko`（5.4 KiB）与 `xfs.ko`（1.8 MiB）。
   - 经用户确认采用方案 B 后，完整备份在线主/备 GPT（`live_gpt_primary_lba0_33.bin` / `live_gpt_backup_last33.bin`），**零改动 `LBA 0` 及 `p1..p27`、`p29 (HACK)`、`p30 (IS_UNLOCKED_SBL3)`、`p31 (UEFI_BS_NV)`**，将 `p28 (Data)` 收缩至 `LBA 4,997,120..27,514,879`（`10,995 MiB`），在 `slot[31]` 新建 1 MiB 对齐的 **`mmcblk0p32 (LinuxRoot)`**（`LBA 27,514,880..61,069,311`，精确 `16.000 GiB`），双 GPT 写入并 SHA-256 回读校验通过。
   - 对 `/dev/mmcblk0p32` 执行 `blkdiscard` + 显式清零 4 个 AG 头与完整 `64 MiB` 内部日志（见坑 #48），精确落盘 5 段 XFS v5 元数据（`UUID=c9cfda77-ef2b-4d71-b10a-6608b4c60a92`，`crc=1,finobt=1,rmapbt=1,reflink=1,bigtime=1,inobtcount=1,nrext64=1,metadir=0`），解压 Alpine 3.24.3 根文件系统并永久预装全部 Phase 3 驱动与 OIS 固件，升级 [lumia-boot-services](../linux-port/initramfs/lumia-boot-services) 与 [init](../linux-port/initramfs/init) 实现全外设开机自启。
   - 清理 `EFIESP` 上不再需要的 12.2 MiB `alpine-root.cpio.xz`（已在 XFS `/boot/` 与宿主机双备份），`EFIESP` 剩余空间瞬间从 `654 KiB` 恢复到 **`12.3 MiB`**；经 OTA 刷入 `1,416 KiB` 的 `initramfs-xfs-bootstrap.cpio.gz` 并完成**跨两次硬件重启 4 MiB 随机载荷 SHA-256 逐比特一致校验**（`Ending clean mount` 零脏日志回放），同时升级 [lumia_ota.py](../tools/lumia_ota.py) 在重启前自动 `mount -o remount,ro /` 静默冻结 XFS。

#### Phase 3 遇到的坑与处理方案（坑 #40 ～ #48）

- **坑 #40：`VFE33` 写主通道高度寄存器仅 12-bit，41.5 MP (`5368`) 溢出进 `rowIncrement`**
  - **现象**：抓取 `7728×5368` 时 `WM0_IMAGE_SIZE` 与 `WM0_BUFFER_CFG` 直接写入 `height - 1 = 0x14f7`，第 12 位溢出污染高位的 `rowIncrement`（`bits [28:16]`）。
  - **根因**：反汇编 `qccamvfe8960.asm` (`SUB_0x00411f9c`) 证实两处高度字段均仅 12-bit，且帧模式 RDI0（`VFE_WM_FRAME_BASED`）由 MIPI `FE` 界定帧尾而非依赖该 12-bit 计数。
  - **方案**：写入前统一掩码 `(height - 1) & 0xfff`，硬件正确按 8 字节对齐 stride (`9664`) 落盘完整 `51,876,352 B`。

- **坑 #41：`Galileo2` 单 PLL 模式 `line_length_pck=10800` 导致 41.5 MP 水平截断至 5296 px**
  - **现象**：首帧 41.5 MP 返回 `-ENODATA`，实际写入跨度为 `35,536,160 B`，自相关分析发现实际行宽精确为 `6620 B`（`5296×5368`），右侧 `2432` 像素被确定性截断；若强切双 PLL（`0x0310=1`）则因 D-PHY 速率变化触发 CSIPHY `ECC 0x3a0038`。
  - **方案**：保持已验证零错的单 PLL D-PHY 链路（`0x0310=0`），将 41.5 MP 模式的 `line_length_pck (0x0342)` 提高至 **`16384`**（`full_line_pck=16384`）→ Ping/Pong 立即双双稳定输出精确 `51,876,352 B`，0 ECC / 0 CRC。

- **坑 #42：`LC898111A` OIS 初始驱动 3 处致命差异导致 `reg 0x0524 == 0` 超时且误关快门**
  - **现象**：初版骨架驱动报 `LC898111A ready timeout (reg 0x0524 == 0)`，且内含向 `0x0C` 发 `0xb1` 的代码（会把刚打开的机械快门直接关上！）。
  - **根因**：精读 `qccamsensor8960.asm` (`0x41196c`、`0x4127c2..0x4127f8`) 发现：(1) `0x0582` bit 1 为 `1` 才是页写就绪（初版极性写反）；(2) RAM 上传发 `0x0581=0x04` 后，必须先等 `0x0524 != 0`、再写 `0x0520=0x01`、再等 `0x0524 != 0`，之后才能写 `mode_0x0018` 滚珠归中序列；(3) `0x0C 0xb1` 属于快门归位而非 OIS 初始化。
  - **方案**：逐条对照反汇编修正 5 步启动时序并移除误关快门指令 → 全部 4 种模式 100% 一次通过。

- **坑 #43：`Mansell` 氙气灯 `SW_FIRE (0x04=0x04)` 触发后自动回充，且内核未开 `LEDS_CLASS_FLASH`**
  - **现象**：运行态 `zImage` 未启用 `CONFIG_LEDS_CLASS_FLASH` / `CONFIG_VIDEO_DEV`；同时反汇编 `qccamflash8960.asm` (`0x4043ec`) 显示写 `0x04=0x04` 引闪后会保持 bit 2 置位自动回充高压电容长达 ~7 s。
  - **方案**：为 `Mansell` 与 `LC898111A` 加上 `#if IS_ENABLED(...)` 优雅降级（退回标准 `led_classdev` + sysfs 属性）；氙气引闪后延时 50 ms 立即调用 `mansell_shutdown()`（写 `0x04=0x80`）安全停充。

- **坑 #44：`RMI4 F1A` 晚加载模块漏开中断，且 4 通道中第 4 路未接物理按键**
  - **现象**：主线 `rmi_bus.c` 在 `rmi_driver_probe()` 之后动态加载的函数驱动只调 `probe()` 不调 `config()`，导致 F01 中断掩码与 `fn_irq_bits` 未置位；此外硬件 `q[0]=0x83` 报告 4 路能力，但芯片出厂 `ctrl[1]@0x0202=0x07` 仅使能前 3 路。
  - **方案**：在 [lumia-rmi-f1a.c](../linux-port/drivers/lumia-rmi-f1a.c) 的 `module_init()` 绑定完成后主动触发一次 `rmi_f1a_config()`，且仅对已映射非 `KEY_RESERVED` 的按键位（`0x07`）使能中断，避免第 4 路悬空通道误触发。

- **坑 #45：MSM8960（非 Pro）只有 5 路 TSENS，套用 APQ8064 11 路模板且 `gcc` 缺 `"syscon"`**
  - **现象**：上游 `qcom-msm8960.dtsi` 的 `gcc@900000` 缺少 `"syscon"` 兼容串与 `tsens` 子节点，导致 `qcom-tsens` 必报 `-22`；首次参考 `qcom-apq8064.dtsi` 填 `#qcom,sensors = <11>` 后，实读 `QFPROM 0x404..0x40e` 发现仅前 5 字节非零（`5a 6c 56 70 6b`），5～10 号温区全部锁死在假读数 `30.0°C`。
  - **方案**：给 `&gcc` 补 `"syscon"`、改 `#qcom,sensors = <5>` 并按 RM-875 DSDT `TZ0..TZ4` 映射 `0..4` 通道；为防校准偏移误触发热关机，首测先用 `passive/hot` 策略验真后再固化。

- **坑 #46：Linux 6.12 独立编译单模块 `xfs.ko` 报 `vmlinux.o is missing` 396 项未解析符号**
  - **现象**：在独立暂存目录 `build-linux/lumia-xfs-mods/` 只拷贝 `Module.symvers` / `vmlinux.symvers` 时，Linux 6.12 `scripts/Makefile.modpost` 检查 `vmlinux.o` 存在与否才加载内核符号表，导致 `modpost` 报 396 个核心符号未定义；同时 `mkfs.xfs` 默认拒绝 `< 300 MB` 的小卷且新版 `metadir=1` 不兼容 6.12。
  - **方案**：只读软链接 `build-linux/lumia-alsa/vmlinux.o` 进暂存目录，`modpost` 零警告通过；再 `arm-none-eabi-strip --strip-debug` 将 `xfs.ko` 从 24 MiB 瘦身至 1.8 MiB；测试卷按 `320 MiB` + `-m metadir=0` 格式化，实机一次挂载通过。

- **坑 #47：远端后台 `nc -l` 未重定向 stdout 导致 `lumia_ota.run_shell()` 死等 EOF**
  - **现象**：通过 `ota.run_shell("nc -l ... &")` 在手机端拉起 TCP 原始帧传输服务时，子进程继承了标准输出管道，使 `run_shell` 永远等不到 EOF 挂死。
  - **方案**：在 [lumia_camera_capture.py](../tools/lumia_camera_capture.py) 统一改为 `(nc -l -s 172.16.42.1 -p 2325 < ...) >/dev/null 2>&1 &`，彻底消除阻塞。

- **坑 #48：宿主机 `mkfs.xfs` 稀疏卷的 `64 MiB` 内部日志为 `FALLOC_FL_ZERO_RANGE` 未写入区，裸写元数据前必须清零日志**
  - **现象**：宿主机 `mkfs.xfs` 格式化 16 GiB 稀疏镜像时，`SEEK_DATA` 仅报告 5 段共 `352 KiB` 元数据，但 `stat.st_blocks` 实际分配了 `64.3 MiB`——因为内部日志（`logstart=2097159, logblocks=16384`）采用 `FALLOC_FL_ZERO_RANGE` 清零，对 `SEEK_HOLE` 表现为洞。若直接把 5 段元数据写入曾存有 NTFS 数据的 eMMC 分区，残余非零字节将导致 XFS 日志校验失败。
  - **方案**：先 `blkdiscard /dev/mmcblk0p32`，再显式向 4 个 AG 头及完整 `64 MiB` 日志区写零，最后落盘 5 段元数据；并在 [lumia_ota.py](../tools/lumia_ota.py) 重启前加入 `mount -o remount,ro /` 确保每次热重启零脏日志。

---

## 第四部分：全量避坑速查表 & Linux 6.12 上游内核 Bug 汇总

### 4.1 48 个实战坑点极速索引

| # | 阶段 | 领域 | 一句话坑点 | 一句话解法 |
| :-: | :--- | :--- | :--- | :--- |
| 1 | P0 | 识别 | SIM 卡托号不是 Product Code | 用 `lumia_probe.py` 经 JSON-RPC 读实机 `CTR=059S931` + `RRKH` |
| 2 | P0 | 逆向 | 共享 `0x10`、Tanya 三连写、LRA/TFA9887 非公版 | 全量逆向 ACPI + 10 份 `.sys` 沉淀进硬件圣经 |
| 3 | P1 | 权限 | `0421:066e` 权限不足 | 安装 `51-lumia-1020.rules` |
| 4 | P1 | 解锁 | WP8.1 需 W10M Donor-FFU | 引入校验版 Lumia 650 (`RM-1152`) FFU |
| 5 | P1 | VM | noVNC 连 QEMU WebSocket 404 | 去掉默认 `/websockify` 路径 |
| 6 | P1 | VM | QEMU `guest-reset=on` 打挂 `BOOTMGR` | `vmctl.py` 强制 `guest-reset=off,pipeline=off` |
| 7 | P1 | 解锁 | WPinternals 2.8 切模式 135 ms 竞态 | 切回 WPinternals 2.9.2 |
| 8 | P1 | VM | QEMU 漏抓 `<1s` 同 VID:PID 重枚举 | 写 50 ms 轮询热挂脚本 `usb_bridge.py` |
| 9 | P1 | 存储 | SBL3 `05c6:9006` 64 KB 超时 + 接口号 20 | 宿主机 `max_sectors_kb=32` + QEMU `usb-bot` 虚拟盘 |
| 10 | P2A | 引导 | GOP 少报 160 KB 显存致 `simplefb` 越界崩 | `lumia_boot.c` 直读 MDP4 `DMA_P` + 保留 4 MiB |
| 11 | P2A | 启动 | `/init` `busybox` 顺序错 + `l3` 33s 断电 | `busybox --install` 置顶 + `l3` `always-on` |
| 12 | P2A | USB | `msm_hsusb` `-16 (-EBUSY)` UEFI 留 M/N 复位 | 去 `CLK_SET_RATE_GATE` + 清 `MNCTR_RST` + ULPI 序列 |
| 13 | P2A | 调试 | 缺 `cttyhack`/`telnetd` 与 ACM 权限 | `setsid /bin/sh -i` + `nc -l -e` + tty udev 规则 |
| 14 | P2B | SMP | CPU1 被 `MpParkDxe` 停驻无法冷启 | `platsmp.c` 实现 `qcom,mppark` 0.14 ms 唤醒 |
| 15 | P2B | eMMC | PIO 写大文件卡死破坏 FAT | 启用 `sdcc1bam` DMA（34.9/29.5 MB/s）+ `fsck.vfat` |
| 16 | P2B | 重启 | `PS_HOLD` 落入 TLMM 区间 `-EBUSY` | `msm-poweroff.c` 改 `devm_ioremap()` |
| 17 | P2B | GPIO | PM8921 编号是 1-based 非 0-based | 全部 +1 改为 `8/6/2/1/7` |
| 18 | P2B | 传感 | `KXTNK1000` (`0x10`, `[6:5]`) & `L3GD20S` (`0x00`) | 分别补丁 `kxcjk-1013.c` 和 `st_gyro*` |
| 19 | P2B | ADC | 上游 XOADC 漏 `amux_ip_rsv` + 未翻转补码 | 补初始化 + `^= 0x8000`（`<0.02%` 精度） |
| 20 | P2B | 显示 | `DRM_MSM=y` 阻塞 `/init` + 4 处 AHB 未开时钟死锁 | 改 `=m` 延迟加载 + 修 4 处 `mdp4`/`dsi` 时钟门控 |
| 21 | P2B | 显示 | DSI CMD 6 连坑（`clk-rcg`、PHY PLL、`DSI_S_AHB_CLK` 等） | 逐项修时钟树/PHY/MDP4/UEFI 自刷新 + `consoleblank=0` |
| 22 | P2B | 充电 | 电池跌至 3.046V + `iio` 返回 `1` 判错 | 写 `qcom_pm8921_charger.c`，判断改 `ret >= 0` |
| 23 | P2B | 稳态 | **5～6 分钟空载死机**：PM8921 未映射 IRQ 风暴 + `mdp4` 原子睡眠 | `qcom-pm8xxx.c` 全屏蔽+自动清未映射 IRQ；`mdp4_irq.c` 去睡眠 |
| 24 | P2B | 无线 | RIVA 撤票拉塌 VDDCX/VDDMX + `vdddig=lvs1` | `s3/l24` `always-on` + `wcnss_prepare()` |
| 25 | P2B | USB | `#12` `scm` 关 `RPM_DAYTONA` 导致 USB 枚举失败 | `ci_hdrc_msm.c` 与 `&usb1` 加独立 Daytona 投票 |
| 26 | P2B | 无线 | **RIVA 200ms 整机硬锁**：UEFI 留 APPS RPM 投票为 0 | `clk-rpm.c` 补全 CXO/Fabric/EBI1(DDR) 投票 |
| 27 | C-1 | 无线 | 首测合并重启 & Channel 144 `err=5` | `lumia_riva.py` 分步拉起，规避 CH144 |
| 28 | C-1 | Wi-Fi | 5 GHz WPA2 握手超时（fw `0.1.1.0` 要旧格式） | `wcn36xx/smd.c` 新增 `wcn36xx_uses_v0_sta_bss()` |
| 29 | C-1 | 存储 | GPT 原厂差异告警 & WP8.1 `Data` NTFS 休眠锁 | 不改 GPT、对 `mmcblk0p28` 严守只读 |
| 30 | C-2 | ADSP | 双段加载 & WP8.1 APR `src_svc` 3/4/5 映射偏移 | `qcom_msm8960_adsp.c` + `apr.c` 双向服务号映射 |
| 31 | C-2 | SLIM | RX 队列竞态 + GPIO34 未开输出 + 复用旧逻辑地址 | 修入队顺序 + GPIO34 推挽 pinctrl + 复位重发逻辑地址 |
| 32 | C-2 | 音频 | **旧版 ADSP 6 重不兼容** + 32-slot 时隙 + `DEC1` 使能 | 补齐旧版 AFE/ASM/ADM/PGD/1-based 端口与时隙/DEC1 |
| 33 | C-2 | 功放 | `TFA9887` 跳过 CoolFlux 会烧微喇叭 | `lumia-maximus.c` 强制 6 份保护固件 + `0x0245` 关断 |
| 34 | C-3 | 独立 | 12.8 MB initramfs 放 `0xFD0E9000` 超 ARM32 lowmem | 拆 841 KB bootstrap + 12.8 MB xz；同步修 `lumia_boot.c` |
| 35 | C-3 | XFS | XFS v5 最小 300 MiB vs EFIESP 仅余 657 KiB | 独立编译精简模块 + 320 MiB 环回卷实机验通，待建持久卷 |
| 36 | C-4 | 相机 | `CAMCLK0` 缺 9.6 MHz 且门控不传频 | `mmcc-msm8960.c` 加 9.6 MHz + DTS 设 `CAMCLK0_SRC` |
| 37 | C-4 | 相机 | 旧版 CSIPHY 版本寄存器偏移为 `0x17c` 非 `0x188` | 改读 `0x17c` 并验证 4-lane D-PHY 零错流 |
| 38 | C-4 | 相机 | **上游 `mmcc-msm8960.c` `vfe_src` 错写 `ns_reg=0x108`** | 修正 `ns_reg=0x010c, md_reg=0x0108`，VFE33 秒跑 266 MHz |
| 39 | C-4/P3 | 相机 | 实景全黑 (`mean≈64.5`)：机械快门未开 & 缺桥接 | 补 `0x0C 0xb4` 开快门 + `0x3480` 桥接，10.4 MP 首图秒出 |
| 40 | P3 | 相机 | `VFE33` 12-bit 高度位宽 `5368-1` 溢出进 `rowIncrement` | 按 `qccamvfe8960.asm` 掩码 `& 0xfff`，完美落盘 51.88 MB |
| 41 | P3 | 相机 | 41.5 MP 单 PLL `line_length_pck=10800` 截断至 5296 px | 提至 `full_line_pck=16384`，完整 `7728×5368` 零 ECC/CRC |
| 42 | P3 | OIS | `LC898111A` `0x0582` 极性反、缺 `0x0520=1` 步且误关快门 | 对照 `qccamsensor8960.asm` 修正 5 步初始化，全模式 100% 通过 |
| 43 | P3 | 闪光 | `Mansell` `SW_FIRE` 自动回充 + 内核未开 `LEDS_CLASS_FLASH` | 加 `#if IS_ENABLED` 降级，引闪 50 ms 后 `mansell_shutdown()` |
| 44 | P3 | 触控 | `RMI4 F1A` 晚加载不调 `config()` + 第 4 通道空置 | `module_init` 主动调 `config()` 并保持出厂 3 键掩码 `0x07` |
| 45 | P3 | 温控 | `gcc` 缺 `"syscon"` 报 `-22`；MSM8960 仅 5 路 TSENS 非 11 路 | `&gcc` 加 `"syscon"` + 读 `QFPROM` 改 `#qcom,sensors=<5>` |
| 46 | P3 | 存储 | 单编 `xfs.ko` 缺 `vmlinux.o` 396 符号错 & `metadir=1` | 软链 `vmlinux.o` 过 `modpost` + strip 至 1.8 MB + `metadir=0` |
| 47 | P3 | 工具 | 远端后台 `nc -l` 继承 stdout 致 `run_shell` 死等 EOF | 重定向 `(nc -l ...) >/dev/null 2>&1 &` 彻底防挂起 |
| 48 | P3 | 存储 | `mkfs.xfs` 稀疏卷 64 MiB 日志对 `SEEK_DATA` 不可见 | `blkdiscard` + 显式清零 64 MiB 日志再写 5 段元数据 + `remount,ro` |

---

### 4.2 本项目顺带揪出的 Linux 6.12 上游主线内核 Bug / 缺口清单

以下并非板级适配，而是 **Linux 6.12 上游驱动代码/SoC 设备树本身的真实缺陷**（值得后续整理向上游社区提交 Patch）：

1. **`qcom-pm8xxx-xoadc.c`**：`amux_ip_rsv` 未初始化 + 二级多路复用 16-bit 二进制补码未翻转。
2. **`qcom-pm8xxx.c`**：未屏蔽的硬件遗留中断触发后既不屏蔽清除还返回 `IRQ_HANDLED`，引发 GIC 级联中断风暴。
3. **`mdp4_irq.c`**：在 `vbl_lock` 关中断自旋锁 / 软中断回调中调用可睡眠的 `mdp4_enable/disable()`；且 `mdp4_irq_postinstall()` 访问未开时钟的 MMIO。
4. **`mdp4_kms.c`**、**`dsi_host.c`**、**`dsi_phy.c`**：多处无 AHB 时钟保护直接访问硬件寄存器导致总线硬锁。
5. **`clk-rcg.c`**：`clk_rcg_bypass2_set_rate` 未清预分频；`clk_rcg_esc_*` 截断分频致 DSI LP 时钟超标。
6. **`dsi_phy_28nm_8960.c`**：PLL 关闭时 `recalc_rate` 归零、写 `PLL_CTRL_2/3/9` 未掩码清旧位、`restore_state` 写零。
7. **`mmcc-msm8960.c`**：`vfe_src` 将 `ns_reg` 错填为 `0x0108`（实际是 `VFE_MD`）且漏掉 `md_reg`，导致 MSM8960 VFE 时钟完全不可用；`clk_tbl_cam[]` 缺 `9.6 MHz`。
8. **`slimbus/qcom-ctrl.c`**、**`core.c`**、**`messaging.c`**：RX 队列尾指针更新竞态；复位后复用缓存逻辑地址未重新下发。
9. **`wcn36xx/smd.c`**：WCN3660 固件 `0.1.1.0` 未被识别为旧版 `v0` STA/BSS 报文布局。
10. **`msm-poweroff.c`**：`devm_platform_ioremap_resource()` 与 TLMM 寄存器区间冲突返回 `-EBUSY`。
11. **`qcom-msm8960.dtsi`**：`gcc@900000` 漏掉 `"syscon"` 兼容串且缺失 `qfprom`/`tsens` 节点，导致启用 `CONFIG_QCOM_TSENS` 的 MSM8960 机器开机必报 `-22 (-EINVAL)`。
12. **`rmi_bus.c` / `rmi_driver.c`**：主线缺少 `RMI4 F1A` 0D 电容键驱动；动态晚加载的 RMI 函数驱动不会触发 `->config()`，且 `bitmap_copy(current_irq_mask, new_irq_mask, num_of_irq_regs)` 传入字节数而非比特数。

---

### 4.3 核心代码与工具资产地图

- **内核新增 4 个文件**：
  - `qcom-msm8960-nokia-eos.dts`（与 [linux-port/dts/qcom-msm8960-nokia-eos.dts](../linux-port/dts/qcom-msm8960-nokia-eos.dts) 保持 100% 同步）
  - `panel-nokia-eos-tanya.c`
  - `qcom_pm8921_charger.c`
  - `qcom_msm8960_adsp.c`
- **Out-of-tree / 阶段验证驱动**（[linux-port/drivers/](../linux-port/drivers)）：
  - 音频：`lumia-adsp-apr-probe.c`、`wcd9310-slim-id.c`、`lumia-eos-audio.c`、`lumia-maximus.c`
  - 相机与光学：`lumia-galileo2-probe.c`、`lumia-csi-probe.c`、`nokia_eos_galileo2_dcc.h`、`ois-nokia-eos-lc898111a.c`、`leds-nokia-eos-mansell.c`
  - 交互输入：[lumia-rmi-f1a.c](../linux-port/drivers/lumia-rmi-f1a.c)
  - XFS v5 模块产物：`libcrc32c.ko`（5.4 KiB）、`xfs.ko`（1.8 MiB）
- **日常运维与自动化工具链**（`tools/`）：
  - 刷机与救砖：`lumia_ctl.py`、`deploy_linux_efiesp.sh`、`lumia_ota.py`、`lumia_build_standalone.py`、`lumia_backup.py`
  - 相机拍摄与 RAW 管线：[lumia_camera_capture.py](../tools/lumia_camera_capture.py)、[lumia_raw10_convert.py](../tools/lumia_raw10_convert.py)
  - 经典诺基亚高清开机动画与音频：[lumia_nokia_splash.c](../linux-port/initramfs/src/lumia_nokia_splash.c)（7.4 KiB 零依赖静态 ARMv7 DRM 帧缓冲播放器）、[build_real_nokia_splash.py](../tools/build_real_nokia_splash.py)（基于 Nokia N900/Symbian 800×480 原版高清母带 + 原声 5 音符开机旋律）
  - 调试与验收：`lumia_shell.py`、`lumia_acm.py`、`lumia_hw_check.py`、`lumia_riva.py`、`lumia_audio.py`、`lumia_maximus.py`、`lumia_speaker_test.py`

---

## 第五部分：当前交接状态、安全红线与下一步路线图

### 5.1 不可逾越的安全红线
1. **绝对禁止**修改 `backups/RM-875_20261202_183950/` 内的 30 分区原始备份与 `SHA256SUMS.txt`。
2. **绝对禁止**触碰 `SBL1` / `SBL2` / `SBL3` / `UEFI` 引导链分区，防止变砖。
3. **绝对禁止**重新格式化 `EFIESP`（必须严格保留诺基亚 split-EFIESP 的 `BPB reserved_sectors == 0xFFFF`），且在 `alpine-root.cpio.xz` 迁出前严禁把 `zImage` 膨胀超剩余 654 KiB。
4. **绝对禁止**未经用户明确授权向 WP8.1 `MainOS` / `Data` 分区（`/dev/mmcblk0p27`、`/dev/mmcblk0p28`）写入数据、缩容或改动 GPT 表。
5. 每次相机实拍测试结束后，务必确认 `Galileo2` 机械叶片快门归位关闭（`0xb1`）。

### 5.2 下一步可选深化方向
1. **P0：在 16 GiB XFS 持久根上安装日常工具栈与联网配置**
   - 直接通过 Alpine `apk` 安装 `openssh`、`python3`、`xfsprogs`、`evtest`、`bluez`、桌面/终端环境，或挂载切换至 Fedora/PostmarketOS 根文件系统（`15.6 GiB` 充裕空间随时可用）。
2. **P1：电源管理与高频性能调优**
   - 结合已读出的 QFPROM PVS bin 3 熔丝，核验 PM8921 `S5/S6` Krait 供电轨后启用 `Krait CPUFreq` + `SAW2` 调频调压与深度休眠功耗优化；收尾 `lumia_boot.c` 低内存分配补丁刷写（现 `EFIESP` 已有 `12.3 MiB` 充裕空间）。
3. **P2：相机标准 V4L2 / 图形桌面栈封装**
   - 将 `Galileo2 + VFE33 + VCM + LC898111A + Mansell` 封装为标准 V4L2/Media Controller 驱动，接入 `libcamera` / 极简触控拍照 UI（如 Wayland/Phosh/Sxmo）。
