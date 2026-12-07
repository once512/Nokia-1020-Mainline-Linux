#!/usr/bin/env python3
"""
Phase 2B Hardware Bring-Up Verification Suite for Nokia Lumia 1020 (RM-875).
Runs live over USB Ethernet (172.16.42.1:2323) and prints a full hardware report.
"""

import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lumia_shell import run

CMD = r'''
echo "=========================================="
echo "  NOKIA LUMIA 1020 (RM-875) HW REPORT"
echo "=========================================="
uname -a
echo ""
echo "=== 1. CPU & SMP (Dual-Core Krait) ==="
cat /sys/devices/system/cpu/online
grep -E "^(processor|BogoMIPS)" /proc/cpuinfo
dmesg | grep -iE "mppark|CPU1|SMP:" | head -n 10

echo ""
echo "=== 2. eMMC & BAM DMA (sdcc1bam) ==="
dmesg | grep -iE "mmci|mmc0|mmcblk0|bam|12402000" | head -n 15

echo ""
echo "=== 3. Watchdog & Hardware Reboot (pshold) ==="
ls -la /dev/watchdog* 2>/dev/null || echo "(no /dev/watchdog)"
dmesg | grep -iE "qcom_wdt|pshold|poweroff|800820" | head -n 10

echo ""
echo "=== 4. Input Devices (Power + 4 Side Keys + Touchscreen) ==="
for d in /sys/class/input/event*; do
  [ -e "$d" ] || continue
  printf "  %-10s : %s\n" "$(basename $d)" "$(cat $d/device/name 2>/dev/null)"
done
dmesg | grep -iE "gpio-keys|rmi4|pwrkey" | head -n 12

echo ""
echo "=== 5. All IIO Sensors & PM8921-XOADC ==="
for d in /sys/bus/iio/devices/iio:device*; do
  [ -e "$d" ] || continue
  name=$(cat "$d/name" 2>/dev/null)
  echo "  --- $(basename $d): $name ---"
  case "$name" in
    *kxtnk*|*kxcjk*)
      echo "    accel_raw = ($(cat $d/in_accel_x_raw 2>/dev/null), $(cat $d/in_accel_y_raw 2>/dev/null), $(cat $d/in_accel_z_raw 2>/dev/null)) scale=$(cat $d/in_accel_scale 2>/dev/null)"
      echo "    matrix    = $(cat $d/in_accel_mount_matrix 2>/dev/null)"
      ;;
    *l3gd*)
      echo "    gyro_raw  = ($(cat $d/in_anglvel_x_raw 2>/dev/null), $(cat $d/in_anglvel_y_raw 2>/dev/null), $(cat $d/in_anglvel_z_raw 2>/dev/null))"
      echo "    matrix    = $(cat $d/in_anglvel_mount_matrix 2>/dev/null)"
      ;;
    *hscdtd*|*ak8974*)
      echo "    magn_raw  = ($(cat $d/in_magn_x_raw 2>/dev/null), $(cat $d/in_magn_y_raw 2>/dev/null), $(cat $d/in_magn_z_raw 2>/dev/null))"
      echo "    matrix    = $(cat $d/in_magn_mount_matrix 2>/dev/null)"
      ;;
    *lps331*)
      echo "    pressure  = $(cat $d/in_pressure_raw 2>/dev/null) * $(cat $d/in_pressure_scale 2>/dev/null) kPa"
      echo "    temp      = $(cat $d/in_temp_raw 2>/dev/null) offset=$(cat $d/in_temp_offset 2>/dev/null) scale=$(cat $d/in_temp_scale 2>/dev/null)"
      ;;
    *tmd277*)
      echo "    lux       = $(cat $d/in_illuminance0_input 2>/dev/null), prox = $(cat $d/in_proximity0_raw 2>/dev/null)"
      ;;
    *XOADC*)
      for f in in_voltage0_input in_voltage1_input in_voltage2_input in_voltage3_input in_voltage6_input in_voltage7_input in_temp5_input in_temp8_input in_temp11_input; do
        [ -e "$d/$f" ] && echo "    $f = $(cat $d/$f 2>/dev/null) (raw=$(cat $d/${f%_input}_raw 2>/dev/null))"
      done
      ;;
    *)
      ls "$d" | grep "^in_" | head -n 8
      ;;
  esac
done

echo ""
echo "=== 6. NFC (PN544C3) ==="
ls -la /sys/class/nfc/ 2>/dev/null || echo "(no /sys/class/nfc)"
dmesg | grep -iE "pn544|nfc" | head -n 12

echo ""
echo "=== 7. Native DRM/KMS Display & AMOLED Backlight ==="
ls -la /dev/dri/ 2>/dev/null || echo "(no /dev/dri)"
for d in /sys/class/drm/card0-*; do
  [ -e "$d" ] || continue
  echo "  $(basename $d): status=$(cat $d/status 2>/dev/null) enabled=$(cat $d/enabled 2>/dev/null) modes=$(tr '\n' ' ' < $d/modes 2>/dev/null)"
done
for b in /sys/class/backlight/*; do
  [ -e "$b" ] || continue
  echo "  backlight $(basename $b): brightness=$(cat $b/brightness 2>/dev/null)/$(cat $b/max_brightness 2>/dev/null)"
done
dmesg | grep -iE "drm|mdp4|dsi|tanya|fb0|simple-framebuffer" | head -n 25

echo ""
echo "=== 8. Battery & USB Charger (PM8921) ==="
for p in /sys/class/power_supply/*; do
  [ -e "$p" ] || continue
  echo "  --- $(basename $p) ---"
  cat "$p/uevent" 2>/dev/null | sed 's/^/    /'
done
dmesg | grep -iE "pm8921-charger|qcom-pm8921" | head -n 12

echo ""
echo "=== 9. Errors / Warnings & Interrupts ==="
dmesg | grep -iE "WhoAmI|failed|error|mismatch|dummy regulator" | head -n 25
echo "--- /proc/interrupts (summary) ---"
cat /proc/interrupts | head -n 45
'''

print(run(CMD, timeout=20.0))
