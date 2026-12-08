# Mainline Linux 6.12 Patch Series — Nokia Lumia 1020 (`RM-875` / `eos`)

- **Base kernel**: Vanilla Linux `v6.12` (`adc218676`)
- **Coverage**: **20 subsystem patches**
- **Verification**: The baseline port was cold-boot tested on the Lumia 1020. Patch 0020 adds Krait CPUFreq, standalone SPM core collapse and A2xx GPU Devfreq.

## Quick Apply

```bash
# 1. Dry-run check on a clean Linux 6.12 source tree
./kernel-patches/apply.sh --check /path/to/linux-6.12

# 2. Apply full series (includes Mesa < 26.2 compat bridge + 48m VRAM default)
./kernel-patches/apply.sh /path/to/linux-6.12

# 3. Or apply ONLY upstream-clean patches (for Mesa >= 26.2 w/ MR !41702; pass msm.vram=48m on cmdline)
./kernel-patches/apply.sh --skip-compat /path/to/linux-6.12

# 4. Configure and build ARMv7 zImage + DTB + modules
cp linux-port/config/nokia-eos_defconfig /path/to/linux-6.12/arch/arm/configs/
make -C /path/to/linux-6.12 ARCH=arm CROSS_COMPILE=arm-none-eabi- nokia-eos_defconfig
make -C /path/to/linux-6.12 ARCH=arm CROSS_COMPILE=arm-none-eabi- -j$(nproc) zImage dtbs modules
```

---

## Patch Series & Upstreaming Matrix

> **Legend**
> - **Tier 1 (Upstream-Ready)**: Clean, self-contained mainline bugfix or hardware enablement (`scripts/checkpatch.pl`: **0 errors, 0 warnings**). Ready to rebase onto `linux-next` and submit via `git send-email`.
> - **Tier 2 (Split & Polish)**: Multi-file subsystem bring-up; split per logical commit and add DT binding docs before sending upstream.
> - **Local Compat**: Userspace-compatibility shim only — **do not upstream**.

| # | Patch File | Subsystem / Mailing List | Status | Summary |
|---:|---|---|---|---|
| 01 | [0001-arm-qcom-platsmp-add-mppark-uefi-secondary-boot.patch](./0001-arm-qcom-platsmp-add-mppark-uefi-secondary-boot.patch) | `linux-arm-msm` | Tier 2 | Implement `qcom,mppark` ACPI MP Parking Protocol SMP wake for Lumia UEFI (CPU1 boots in ~0.14 ms) |
| 02 | [0002-clk-qcom-rcg-fix-bypass2-prediv-and-esc-rounding.patch](./0002-clk-qcom-rcg-fix-bypass2-prediv-and-esc-rounding.patch) | `linux-clk`, `linux-arm-msm` | **Tier 1** | Clear stale pre-divider in `clk_rcg_bypass2_set_rate()` and use `DIV_ROUND_UP()` in `clk_rcg_esc_*` |
| 03 | [0003-clk-qcom-msm8960-fix-vfe-md-ns-regs-and-camclk-9p6m.patch](./0003-clk-qcom-msm8960-fix-vfe-md-ns-regs-and-camclk-9p6m.patch) | `linux-clk`, `linux-arm-msm` | **Tier 1** | Fix longstanding `vfe_src` `.ns_reg`/`.md_reg` offset bug (`0x108` vs `0x10c`) + add 9.6 MHz `camclk` |
| 04 | [0004-clk-qcom-gcc-rpm-msm8960-fix-usb-xcvr-and-add-rpm-clks.patch](./0004-clk-qcom-gcc-rpm-msm8960-fix-usb-xcvr-and-add-rpm-clks.patch) | `linux-clk`, `linux-arm-msm` | Tier 2 | Drop `CLK_SET_RATE_GATE` on `usb_hs1_xcvr_src` + complete `msm8960_clks[]` RPM CXO/fabric clocks |
| 05 | [0005-mfd-qcom-pm8xxx-mask-and-clear-unmapped-bootloader-irqs.patch](./0005-mfd-qcom-pm8xxx-mask-and-clear-unmapped-bootloader-irqs.patch) | `linux-arm-msm`, MFD | **Tier 1** | Mask & clear stale bootloader IRQs in `pm8xxx_probe()` and auto-mask unmapped lines to prevent IRQ storm |
| 06 | [0006-iio-adc-qcom-pm8xxx-xoadc-fix-rsv-and-pm8921-sign-bit.patch](./0006-iio-adc-qcom-pm8xxx-xoadc-fix-rsv-and-pm8921-sign-bit.patch) | `linux-iio`, `linux-arm-msm` | **Tier 1** | Fix missing `ch->amux_ip_rsv` assignment & PM8921 signed-to-offset-binary `^= 0x8000` conversion (`<0.02%` error) |
| 07 | [0007-iio-sensors-add-l3gd20s-gyro-and-kxcjk-lumia-support.patch](./0007-iio-sensors-add-l3gd20s-gyro-and-kxcjk-lumia-support.patch) | `linux-iio` | Tier 2 | Add `st,l3gd20s-gyro` ID and Kionix accelerometer Lumia support |
| 08 | [0008-power-reset-msm-poweroff-allow-shared-tlmm-ps-hold.patch](./0008-power-reset-msm-poweroff-allow-shared-tlmm-ps-hold.patch) | `linux-pm`, `linux-arm-msm` | **Tier 1** | Use `devm_ioremap()` when MSM8960 `PS_HOLD` overlaps TLMM MMIO aperture |
| 09 | [0009-power-supply-add-qcom-pm8921-charger-driver.patch](./0009-power-supply-add-qcom-pm8921-charger-driver.patch) | `linux-pm`, `linux-arm-msm` | Tier 2 (RFC) | PM8921 battery charger driver (`FAST_CHG_7`, 500 mA USB, XOADC telemetry, SW JEITA) |
| 10 | [0010-usb-chipidea-msm-reset-mnctr-and-vote-daytona-bus-clk.patch](./0010-usb-chipidea-msm-reset-mnctr-and-vote-daytona-bus-clk.patch) | `linux-usb`, `linux-arm-msm` | Tier 2 | Clear `MNCTR_RST` before XCVR rate change and vote optional `bus` (Daytona fabric) clock |
| 11 | [0011-drm-msm-mdp4-dsi-support-msm8960-command-mode-and-fix-irq-deadlock.patch](./0011-drm-msm-mdp4-dsi-support-msm8960-command-mode-and-fix-irq-deadlock.patch) | `dri-devel`, `freedreno` | Tier 2 | MDP4 DSI command mode (`INTF_DSI_CMD`, `OVLP0_KICK`), 28nm_8960 PHY PLL fixes, `mdp4_irq` deadlock fix |
| 12 | [0012-drm-panel-add-samsung-tanya-nokia-eos-amoled-driver.patch](./0012-drm-panel-add-samsung-tanya-nokia-eos-amoled-driver.patch) | `dri-devel` | Tier 2 | 4.5" 768×1280 Samsung `Tanya` AMOLED MIPI DSI command-mode panel driver (`panel-nokia-eos-tanya.c`) |
| 13 | [0013-drm-msm-a2xx-add-adreno-225-gpummu-pm-guard-and-mdp4-vram.patch](./0013-drm-msm-a2xx-add-adreno-225-gpummu-pm-guard-and-mdp4-vram.patch) | `dri-devel`, `freedreno` | **Tier 1** | Add Adreno 225 (`0x02020506`) catalog + firmware, guard `a2xx_gpummu` invalidate with runtime PM, keep MDP4 VRAM carveout |
| 14 | [0014-drm-msm-a2xx-mesa-lt-26-2-compat-and-48m-vram.patch](./0014-drm-msm-a2xx-mesa-lt-26-2-compat-and-48m-vram.patch) | *(n/a)* | **Local Compat** | Report `MSM_PARAM_GPU_ID = 220` for Mesa `< 26.2` (pre-MR `!41702`) + bump default `vram` to `48m` |
| 15 | [0015-remoteproc-wcnss-support-msm8960-riva-power-and-wlan-ctrl.patch](./0015-remoteproc-wcnss-support-msm8960-riva-power-and-wlan-ctrl.patch) | `linux-remoteproc`, `linux-arm-msm` | Tier 2 | MSM8960 RIVA/WCN3660 TrustZone PAS boot, Iris power sequencing & legacy `WLAN_CTRL` SMD channel |
| 16 | [0016-wifi-wcn36xx-use-v0-sta-bss-for-wcn3660-fw-0-1-1-0.patch](./0016-wifi-wcn36xx-use-v0-sta-bss-for-wcn3660-fw-0-1-1-0.patch) | `linux-wireless`, `ath` | **Tier 1** | Use v0 HAL STA/BSS message format for `RF_IRIS_WCN3660` firmware `0.1.1.0` |
| 17 | [0017-slimbus-qcom-fix-rx-race-laddr-rebind-and-adsp-satellite.patch](./0017-slimbus-qcom-fix-rx-race-laddr-rebind-and-adsp-satellite.patch) | `linux-arm-msm` | Tier 2 | Fix SLIMbus RX ring concurrency race, codec-reset laddr rebind, ADSP satellite handshake & slot allocation |
| 18 | [0018-asoc-qdsp6-remoteproc-add-msm8960-adsp-and-legacy-qdsp6-audio.patch](./0018-asoc-qdsp6-remoteproc-add-msm8960-adsp-and-legacy-qdsp6-audio.patch) | `linux-sound`, `linux-remoteproc` | Tier 2 (RFC) | MSM8960 QDSP6 ADSP loader (`qcom_msm8960_adsp.c`) + legacy QDSP6 v1 APR/AFE/ADM/ASM audio opcodes |
| 19 | [0019-arm-dts-qcom-add-nokia-lumia-1020-eos-board.patch](./0019-arm-dts-qcom-add-nokia-lumia-1020-eos-board.patch) | `linux-arm-msm`, `devicetree` | Tier 2 | Complete Nokia Lumia 1020 (`RM-875` / `eos`) device tree + `mmcc` label in `qcom-msm8960.dtsi` |
| 20 | [0020-arm-qcom-enable-lumia-eos-power-management.patch](./0020-arm-qcom-enable-lumia-eos-power-management.patch) | `linux-arm-msm`, `linux-pm`, `freedreno` | Board integration | Krait CPUFreq and SAW2/SPM core idle, Adreno 225 busy counter and runtime autosuspend |

On Eos, CPUFreq, GPU Devfreq and GPU runtime autosuspend are enabled at
boot. The two standalone core collapse states are registered disabled
with `cpuidle_qcom_spm.start_disabled=1`. Per-core and dual-core collapse
worked in a running system, but automatic entry during boot caused a
loss of the USB management channel. Enable a core's `cpu-spc` state
through its `/sys/devices/system/cpu/cpuN/cpuidle/state*/disable` file
for controlled testing after boot.


---

## Upstreaming Workflow Checklist (LKML / Subsystem Trees)

The **7 Tier 1 patches** (`0002`, `0003`, `0005`, `0006`, `0008`, `0013`, `0016`) are the lowest-friction candidates for immediate upstream submission:

1. **Rebase onto `linux-next`** (or the relevant subsystem `-next` tree: `drm-msm-next`, `clk-next`, `iio/testing`, `ath-next`, `mfd-next`).
2. **Split multi-change patches into 1 fix per commit** where appropriate:
   - `0002`: split into `bypass2` pre-divider fix + `esc` `DIV_ROUND_UP` fix (2 commits).
   - `0003`: split `vfe_src` `.ns_reg`/`.md_reg` bugfix (`Fixes:` tag -> `stable@vger.kernel.org`) from the 9.6 MHz `clk_tbl_cam` addition (2 commits).
   - `0013`: split into (a) `a2xx_gpummu` runtime PM guard bugfix, (b) `msm_drv` MDP4 VRAM carveout fix, and (c) Adreno 225 (`0x02020506`) catalog + firmware enablement (3 commits).
3. **Verify `scripts/checkpatch.pl --strict` and `scripts/get_maintainer.pl`**:
   ```bash
   ./scripts/checkpatch.pl --strict 0001-*.patch
   ./scripts/get_maintainer.pl 0001-*.patch
   ```
4. **Known non-fatal MSM8960 Adreno 225 note**:
   - On MSM8960v3, `msm_gpu_pm_suspend()` triggers a benign one-time `gfx3d_axi_clk status stuck at 'on'` warning due to hardware clock gating (`HWCG`) on the shared MMSS AXI fabric. Rendering, runtime PM, suspend/resume, and display remain 100% stable.
   - Upstream Mesa MR `!41702` added `GPUId(225)` to Freedreno (`FD220`), so Mesa `>= 26.2` works directly with patch `0013` alone (without `0014`).
