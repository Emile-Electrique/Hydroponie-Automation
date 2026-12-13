# Legacy validated firmware (reference material only)

| File | Content |
| --- | --- |
| `main_validated_redacted.cpp` | Source of the previously validated hydroponics firmware. Its Wi-Fi and OTA credentials were replaced by `REDACTED`, so it does not build as-is. It is the authority for wiring, output polarity and acquisition used in `docs/hardware_baseline.md`. |
| `firmware_built_2026-06-13.bin` | Application image of that firmware, built 2026-06-13. |
| `bootloader.bin`, `partitions.bin` | The matching bootloader and partition table. |

> **Warning: the `.bin` files contain credentials.** The application image
> embeds the Wi-Fi passphrase and the OTA password that were compiled into it.
> Do not share, upload, attach or commit these binaries (`.gitignore` excludes
> them). If they were ever shared, change that Wi-Fi passphrase and do not
> reuse that OTA password.

## Legacy partition table (decoded from `partitions.bin`)

| Name | Type / subtype | Offset | Size |
| --- | --- | --- | --- |
| nvs | data / nvs | 0x9000 | 0x5000 |
| otadata | data / ota | 0xE000 | 0x2000 |
| app0 | app / ota_0 | 0x10000 | 0x140000 |
| app1 | app / ota_1 | 0x150000 | 0x140000 |
| spiffs | data / spiffs | 0x290000 | 0x160000 |
| coredump | data / coredump | 0x3F0000 | 0x10000 |

The new firmware (`partitions/hydro_4mb.csv`) keeps `nvs` and `otadata` at the
same offsets. A USB installation therefore preserves the legacy `hydroConfig`
schedules (imported once, reported as a `legacy_import` event) and any Wi-Fi
credentials stored by the Wi-Fi driver. Its larger application slots and its
`cfg`, `ctrl` and `journal` partitions occupy the legacy app1, spiffs and
coredump region. The legacy firmware stored its settings with `Preferences`
(NVS) only and did not use the spiffs region.

## Returning to the legacy firmware over USB

Only if the new firmware has to be removed. This restores the legacy partition
table: the new firmware's configuration, dose ledger and telemetry journal
become unreachable, and reinstalling the new firmware later needs the full USB
installation described in the top-level `README.md`.

1. Stop dosing and disconnect pump power.
2. From this directory, with the board on `COM5` (adapt the port):

```powershell
$py = "$env:USERPROFILE\.platformio\penv\Scripts\python.exe"
$esptool = "$env:USERPROFILE\.platformio\packages\tool-esptoolpy\esptool.py"
& $py $esptool --chip esp32 --port COM5 erase_region 0xE000 0x2000
& $py $esptool --chip esp32 --port COM5 --baud 460800 write_flash 0x1000 bootloader.bin 0x8000 partitions.bin 0x10000 firmware_built_2026-06-13.bin
```

Erasing `otadata` makes the bootloader start `app0` even if the new firmware had
last booted from its second slot.
