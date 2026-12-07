# Nokia Lumia 1020 (`RM-875` / `eos`) — Mainline Linux 6.12 LTS

[![Kernel](https://img.shields.io/badge/Linux-6.12%20LTS-fcc624?logo=linux&logoColor=black)](./kernel-patches/README.md)
[![SoC](https://img.shields.io/badge/SoC-Qualcomm%20MSM8960-3253dc)](#hardware-support-matrix)
[![GPU](https://img.shields.io/badge/GPU-Adreno%20225%20GLES%202.0-00a86b)](#hardware-support-matrix)
[![Userspace](https://img.shields.io/badge/Rootfs-Alpine%203.24%20ARMv7%20%2B%20Sway%20%2B%20Qt6-0d597f)](#lumia-shell--daily-driver-features)

Full **Mainline Linux 6.12 LTS** bring-up, custom ARM32 UEFI loader, subsystem-split **upstream-ready kernel patches**, pure-black AMOLED **Sway Wayland + Qt6 `lumia-shell`** touch UI, hardware-accelerated **Adreno 225 OpenGL ES 2.0** graphics, **10-point multi-touch USB HID Glass Trackpad**, **Bluetooth A2DP + CoolFlux DSP audio**, and **41.5 MP PureView RAW10 + OIS + Xenon** camera stack for the **Nokia Lumia 1020 (`RM-875` / codename `eos`)**.

> [!NOTE]
> **Zero proprietary firmware blobs or per-device secrets are stored in this repository.**
> All firmware files (`qcom/a225_*.fw`, `qcadsp8960.mbn`, `wcnss.*`, TFA9887 CoolFlux DSP profiles, `nokia-eos-lc898111a-ois.bin`) must be obtained from upstream `linux-firmware` or extracted from your own device / official Nokia FFU using the scripts in [`tools/`](./tools/).

---

## Live Hardware Gallery (Captured on Real Lumia 1020 via `grim`)

| Pure-Black AMOLED Home Shell | Adreno 225 OpenGL ES 2.0 (`FD220`) | Adreno 225 `mpv --vo=gpu` (0 drops) |
| :---: | :---: | :---: |
| ![Home Shell](./docs/images/01-home-shell.png) | ![Adreno 225 GLES2](./docs/images/02-adreno225-gles2-gears.png) | ![mpv GPU Cinema](./docs/images/03-adreno225-mpv-cinema.png) |

| USB ConfigFS Rescue Hub | 10-Point Multi-Touch Glass Trackpad | Music Player + Bluetooth A2DP |
| :---: | :---: | :---: |
| ![USB Rescue Hub](./docs/images/04-usb-rescue-hub.png) | ![Multi-Touch Trackpad](./docs/images/05-multitouch-trackpad.png) | ![Music & Bluetooth A2DP](./docs/images/06-music-bluetooth-a2dp.png) |

---

## Hardware Support Matrix

All entries below have been verified directly on physical **Nokia Lumia 1020 (`RM-875`, HW 4402, Qualcomm MSM8960v3 + PM8921, 2 GB RAM, 32 GB eMMC)** hardware:

| Subsystem | Hardware | Status | Notes |
|---|---|---|---|
| **UEFI Bootloader** | ARM32 PE32 (`lumia_boot.efi`) | ✅ Working | Dual-boot (`VolDown` -> WP8.1), live MDP4 framebuffer handoff, clean `ExitBootServices` + FDT patching |
| **CPU & SMP** | Dual-core Krait 1.5 GHz (`MSM8960`) | ✅ Working | `qcom,mppark` ACPI MP Parking Protocol wake (~0.14 ms CPU1 bring-up) |
| **Display (KMS/DRM)** | 4.5" `768×1280` Samsung `Tanya` AMOLED | ✅ Working | Mainline MDP4 + MIPI DSI0 Command Mode (`panel-nokia-eos-tanya.c`), brightness control, `0` vblank timeouts |
| **3D GPU Acceleration** | **Qualcomm Adreno 225 (`0x02020506`)** | ✅ Working | Mainline `drm/msm` (`a2xx`) + Mesa `freedreno` (`FD220`, OpenGL ES 2.0) + Sway `WLR_RENDERER=gles2` + `mpv --vo=gpu` (0 dropped frames) |
| **Touchscreen & Keys** | Synaptics `S3400` (`rmi4_i2c`) + PM8921 GPIO | ✅ Working | 10-point multi-touch (`ABS_MT`), capacitive Back/Home/Search keys (`lumia-rmi-f1a.c`), Power/Vol/2-stage Shutter |
| **Storage & Rootfs** | 32 GB eMMC (`SDCC1` SPS BAM DMA) | ✅ Working | Persistent 16 GiB XFS v5 rootfs (`/dev/mmcblk0p32`), Alpine 3.24.3 `armv7`, ~126 MB idle RAM |
| **Wi-Fi** | Qualcomm `WCN3660` (`RIVA` remoteproc) | ✅ Working | Mainline `wcn36xx` (5 GHz WPA2 verified, 48 MiB continuous download 0 SHA-256 errors) |
| **Bluetooth** | Qualcomm `WCN3660` BT 4.0 (`btqcomsmd`) | ✅ Working | BlueZ 5.86 + BlueALSA 4.3.1 A2DP Source (`SBC`), scan/pair/connect directly in `lumia-shell` |
| **Speaker & Mic** | `QDSP6` ADSP + `SLIMbus` `WCD9310` + `TFA9887` | ✅ Working | NXP `TFA9887` CoolFlux DSP protection (`lumia-maximus.c`, 6.072 Ω MTP verified) + `WCD9310` DMIC0 48 kHz capture (+56–63 dB closed-loop SNR) |
| **USB Gadget (ConfigFS)** | ChipIdea `ci_hdrc_msm` USB 2.0 HS | ✅ Working | Live mode switcher: Dev (`ECM+ACM`), Mass Storage / ISO Rescue Boot (`CDROM`/`RW`), Windows `RNDIS`, Boot Keyboard + 5-btn V/H-scroll HID Mouse |
| **Power & Charging** | `PM8921` Charger + `XOADC` + `TSENS` | ✅ Working | Active `FAST_CHG_7` 500 mA USB charging (`qcom_pm8921_charger.c`), SW JEITA, `<0.02%` XOADC calibration error |
| **PureView 41MP Camera** | `Galileo2` + `LC898111A` OIS + `Mansell` Xenon | ✅ CLI Working | Full 41.5 MP (`7728×5368`) & 10.4 MP RAW10/DNG (`0 ECC/CRC`), mechanical leaf shutter, 6-pt contrast AF, ball-bearing OIS, AF-LED & Xenon strobe (`lumia_camera_capture.py`; Touch UI planned) |
| **Sensors & NFC** | `KXCJK` + `L3GD20S` + `AK8975` + `APDS9900` + `PN544` | ✅ Working | All 5 I2C sensors + NFC probed cleanly via `IIO` / `NFC` |
| **Cellular Modem** | MSM8960 Hexagon Modem | ⏳ Planned | Not yet brought up |

---

## Mainline Linux 6.12 Upstream Patch Series

During this port we uncovered and fixed **multiple longstanding upstream Linux kernel bugs** on real MSM8960 / PM8921 / Adreno 225 / SLIMbus / WCN3660 silicon. All kernel changes are cleanly split into **19 atomic subsystem patches** under [`kernel-patches/`](./kernel-patches/) (verified byte-for-byte against vanilla `v6.12` with `./kernel-patches/apply.sh`).

### Highlights — Tier 1 Upstream-Ready Bugfixes (`scripts/checkpatch.pl`: 0 errors, 0 warnings)
- **[`0002`](./kernel-patches/0002-clk-qcom-rcg-fix-bypass2-prediv-and-esc-rounding.patch) (`clk: qcom`)**: Clear stale bootloader pre-divider in `clk_rcg_bypass2_set_rate()` and switch `clk_rcg_esc_*` to `DIV_ROUND_UP()`.
- **[`0003`](./kernel-patches/0003-clk-qcom-msm8960-fix-vfe-md-ns-regs-and-camclk-9p6m.patch) (`clk: qcom`)**: Fix longstanding `vfe_src` `.ns_reg`/`.md_reg` register-offset bug (`0x0108` vs `0x010c`) in `mmcc-msm8960.c` + add 9.6 MHz camera MCLK.
- **[`0005`](./kernel-patches/0005-mfd-qcom-pm8xxx-mask-and-clear-unmapped-bootloader-irqs.patch) (`mfd: qcom-pm8xxx`)**: Mask & clear stale bootloader PM8xxx IRQs on probe and auto-mask unmapped lines to prevent infinite level-IRQ storms.
- **[`0006`](./kernel-patches/0006-iio-adc-qcom-pm8xxx-xoadc-fix-rsv-and-pm8921-sign-bit.patch) (`iio: adc: qcom-pm8xxx-xoadc`)**: Fix missing `ch->amux_ip_rsv` assignment and PM8921 signed-to-offset-binary `^= 0x8000` conversion (`<0.02%` voltage error).
- **[`0008`](./kernel-patches/0008-power-reset-msm-poweroff-allow-shared-tlmm-ps-hold.patch) (`power: reset: msm-poweroff`)**: Use `devm_ioremap()` when MSM8960 `PS_HOLD` overlaps the TLMM MMIO aperture.
- **[`0013`](./kernel-patches/0013-drm-msm-a2xx-add-adreno-225-gpummu-pm-guard-and-mdp4-vram.patch) (`drm/msm/a2xx`)**: Add **Adreno 225 (`0x02020506`)** catalog + `MODULE_FIRMWARE()`, guard `a2xx_gpummu` TLB invalidation with `pm_runtime_get_if_in_use()`, and preserve VRAM carveout when MDP4 has no IOMMU.
- **[`0016`](./kernel-patches/0016-wifi-wcn36xx-use-v0-sta-bss-for-wcn3660-fw-0-1-1-0.patch) (`wifi: wcn36xx`)**: Select v0 HAL STA/BSS structs for `RF_IRIS_WCN3660` firmware `0.1.1.0`.

See [`kernel-patches/README.md`](./kernel-patches/README.md) for the complete 19-patch catalog, `--skip-compat` usage for Mesa `>= 26.2`, and upstream LKML submission notes.

---

## `lumia-shell` & Daily-Driver Features

Built specifically for the Nokia Lumia 1020's pure-black 4.5" AMOLED panel (`Sway` + `Qt6 Widgets` + `WLR_RENDERER=gles2`):
- **Home & Hardware Dashboard**: Live battery/charging telemetry, CPU frequency/temperature, Wi-Fi manager, brightness slider, quick toggles, and slide-up OSK (`wvkbd`).
- **USB Rescue Toolbox ("万能装机盒")**: Instant ConfigFS switching between Dev (`ECM+ACM`), Bootable ISO/CD-ROM & U-Disk Mass Storage, Windows `RNDIS` network sharing, and **USB HID Keyboard + 5-Button Mouse**.
- **10-Point Multi-Touch Glass Trackpad**: Native Qt6 `QTouchEvent` MacBook-style gesture engine over a Boot-Protocol-safe 5-byte USB HID report (`L/R/M/Back/Forward` + `Rel X/Y` + `V-Wheel` + `H-Pan`):
  - 1-finger move (acceleration curve), tap=Left click, double-tap-and-hold=Drag
  - 2-finger tap=Right click, smooth V/H scroll (Natural/Classic toggle), pinch-to-zoom (`Ctrl` + wheel)
  - 3-finger tap=Middle click, swipe Up=`Win`, Down=`Win+D`, Left/Right=Back/Forward or `Alt+Tab`
  - 4-finger tap toggles Fullscreen Glass Trackpad mode
- **Pure-Black Music Player & Bluetooth A2DP**: `mpv` JSON-IPC backend with inline BlueZ 5.86 / BlueALSA 4.3.1 device scanner, pairing, and Speaker/Bluetooth routing.
- **AMOLED Video Cinema**: Hardware-accelerated `mpv --vo=gpu` landscape playback on Adreno 225 (`0` dropped frames) with touch tap-to-pause/exit and physical volume keys.

---

## Repository Layout

```text
.
├── kernel-patches/              # 19 atomic Mainline Linux 6.12 patches + series + apply.sh + upstream guide
├── linux-port/
│   ├── apps/lumia-shell/        # Qt6 pure-black AMOLED shell, 10-pt USB HID trackpad & Sway/BT/USB scripts
│   ├── bootloader/              # Custom ARM32 PE32 UEFI Linux loader (lumia_boot.c, arm_deinit.S, fdt_patch.c)
│   ├── config/                  # Canonical ARMv7 kernel defconfig (nokia-eos_defconfig)
│   ├── drivers/                 # Out-of-tree & in-tree drivers (Galileo2, VFE33 CSI, LC898111A OIS, Mansell Xenon, TFA9887, WCD9310, RMI4 F1A)
│   ├── dts/                     # Complete Nokia Lumia 1020 device tree (qcom-msm8960-nokia-eos.dts)
│   └── initramfs/               # Minimal BusyBox init, XFS rootfs bootstrap, boot services & Nokia HD boot splash
├── tools/                       # Host USB OTA flasher, FFU/NTFS/ACPI/DCC reverse-engineering & PureView RAW10/DNG CLI
└── docs/
    ├── images/                  # Curated real-hardware 768x1280 screenshots
    ├── lumia1020-linux-hardware-bible.md        # Complete ACPI/hardware register & power-rail reference
    ├── lumia1020-mainline-porting-chronicle.md  # Full engineering log of all 43+ bring-up bugs & fixes
    └── dmesg_*.txt / uefi_log_live_rm875.txt    # Early boot logs from real RM-875 hardware
```

---

## Building the Kernel

```bash
# 1. Obtain vanilla Linux 6.12 source
git clone --depth 1 --branch v6.12 https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git linux-6.12

# 2. Apply the Lumia 1020 patch series
./kernel-patches/apply.sh ./linux-6.12

# 3. Copy defconfig & build zImage + DTB + modules
cp linux-port/config/nokia-eos_defconfig linux-6.12/arch/arm/configs/
make -C linux-6.12 ARCH=arm CROSS_COMPILE=arm-none-eabi- nokia-eos_defconfig
make -C linux-6.12 ARCH=arm CROSS_COMPILE=arm-none-eabi- -j$(nproc) zImage dtbs modules
```

> [!WARNING]
> **Split-EFIESP Safety Notice (Nokia Lumia 1020 `RM-875`)**:
> Never reformat `EFIESP` (`mmcblk0p20`) or overwrite `SBL1/SBL2/SBL3/UEFI` without a verified full partition backup (`tools/lumia_backup.py`). The retail `RM-875` `EFIESP` uses a split-FAT BPB (`reserved_sectors == 0xFFFF`); always use [`tools/deploy_linux_efiesp.sh`](./tools/deploy_linux_efiesp.sh) or [`tools/lumia_ota.py`](./tools/lumia_ota.py), which enforce the `0xFFFF` BPB guard and readback SHA-256 verification.

---

## Documentation & Deep Dives

- **[Hardware Bible (`docs/lumia1020-linux-hardware-bible.md`)](./docs/lumia1020-linux-hardware-bible.md)** — Pinout, ACPI tables, PM8921 regulators, MIPI DSI/CSI timings, I2C map, and camera/OIS/Xenon protocols.
- **[Mainline Porting Chronicle (`docs/lumia1020-mainline-porting-chronicle.md`)](./docs/lumia1020-mainline-porting-chronicle.md)** — Complete post-mortem of every hardware bring-up milestone and kernel bug fixed along the way.
- **[Kernel Patch Series & Upstreaming Guide (`kernel-patches/README.md`)](./kernel-patches/README.md)** — Patch breakdown, verification steps, and LKML submission checklist.

## License

- Kernel patches and Linux drivers (`kernel-patches/`, `linux-port/drivers/`, `linux-port/dts/`): **GPL-2.0-only** (matching the Linux kernel SPDX headers).
- Bootloader, `lumia-shell`, initramfs scripts, and host tools: **GPL-2.0-or-later** unless otherwise stated in individual file headers.
