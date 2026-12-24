# KV260 Buildroot Bluetooth & CIFS Enablement

Inspection of `/proc/config.gz` on the current KV260 SD image (`6.18.0-z86`) confirmed:
- `CONFIG_BT` / `CONFIG_BT_HCIBTUSB` are not enabled in the kernel, and `bluez5_utils` (`bluetoothctl`) is not installed.
- `CONFIG_CIFS` and `cifs-utils` (`mount.cifs`) are not enabled.

All platform scripts (`bt_pair.sh` and `network_smb.sh`) detect this cleanly at runtime without failing.

To enable full USB Bluetooth controller pairing and SMB/CIFS ROM mounting on the next Buildroot image refresh:
1. Append the `BR2_PACKAGE_*` lines from `kv260_mister_bt_cifs.fragment` to your Buildroot `defconfig`.
2. Pass the commented `CONFIG_*` kernel lines via `BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES`.
3. Rebuild `Image` and `rootfs.ext4` and flash to the KV260 SD card.
