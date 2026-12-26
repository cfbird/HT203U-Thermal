# HT203U Thermal

Native Android app for the Vevor/Hti **HT-203U** USB-C thermal camera with real, calibrated temperature readout — built by reverse-engineering the module live, since the stock apps only show colorized video. Under 1 MB, no native code, no third-party camera libraries.

## The big finding

Despite the Hti branding, the HT-203U is a rebranded **HIKMICRO Mini2Plus** core (USB `2bdf:0102`, product string "HikCamera"). It is *not* an Xtherm/InfiRay device, so none of the published HT-301/T2S+ protocols (zoom-command `0x8004`, Xtherm calibration metadata) apply. Everything below was reverse-engineered from the device itself.

### Device layout (as discovered)

USB descriptors:

- IF#0: VideoControl — input terminal (id 2), processing unit (id 5), **extension unit id 10, 15 controls, GUID `{A29E7641-DE04-47E3-8B2B-F4341AFF003B}`** (vendor controls: FFC/shutter etc. — mapping in progress), interrupt EP 0x83
- IF#1: VideoStreaming — YUY2 uncompressed (7+ frame descriptors), MJPEG, H.264; **bulk** endpoint 0x81 (maxPkt 512), alt setting 0

The interesting mode is uncompressed **256×392 @ 25 fps** (200,704 B/frame), a stacked frame:

| Rows | Content |
|---|---|
| 0–191 | **Raw thermal counts**, u16 LE (uncompensated; drifts with FPA until FFC) |
| 192–195 | Config/state block (contains sensor dims 256/192, FPA-tracking values; partially decoded) |
| 196–387 | Camera-rendered **false-color** preview, still packed as YUY2 |
| 388–391 | **Telemetry block**: magic `ffff eeee`, then device-computed max/min/avg raw values |

A live frame (bcdDevice 4.09) confirmed this stacking. Rows 0–191 were raw counts in a narrow band (about 5037–5297 for an indoor scene). Row 192 contains the sensor size as `00c0 0100` (192, 256). Row 388 starts at column 0 with `ffff eeee`. The preview is not gray: its chroma bytes take on many values (174 distinct high bytes in that frame), which is the ironbow/false-color image the camera composites.

Early firmware notes described the preview as YUY2 with every chroma byte pinned to `0x80`. That is true only for a gray preview. On this unit the color preview made that test fail, so the picture showed up as 256×392 video and the app reported that no thermal data was recognized. `HikFrame.kt` now accepts the block when any of these hold:

1. One 192-row block has its high byte pinned to `0x80` and the other does not (gray preview).
2. Row 388 starts with `ffff eeee` (raw block is rows 0–191).
3. One block's high byte takes only a few values and the other takes many (raw counts sit in a narrow band; the color preview does not).

### Temperature calibration

Two-point empirical fit (2026-07-26), references measured with a kitchen thermometer:

- Ice-water slurry, 3.9 °C → raw **4405**
- Rolling boil, ~100 °C → raw **6979**

```
T(°C) = (raw − 4405) × 0.0373349 + 3.9        (≈ 26.8 counts/°C)
```

Independent validation on anchors not used in the fit: palm skin → 32.5 °C (expected 32–34), indoor ambient → 25.2 °C (July, plausible). **Caveat:** absolute offset can drift a few °C across power cycles and during warm-up because FFC (shutter flat-field correction) can't be triggered yet — that lives in the vendor XU and is the current reverse-engineering target.

### Why the usual Android UVC libraries fail

libuvc-based libraries (saki/UVCCamera forks, UVCAndroid) fail negotiation on this device with `UVC_ERROR_INVALID_MODE (-51)` for **every** mode. This app therefore implements **UVC-over-bulk in pure Kotlin** (`BulkUvc.kt`) on the standard `UsbManager` API:

1. Claim the VS interface, PROBE/COMMIT via `controlTransfer` (probe response: `dwMaxVideoFrameSize=200704`, `dwMaxPayloadTransferSize=12288`, `bmFramingInfo=0x03`)
2. Read the bulk endpoint, reassemble payloads by header FID/EOF bits

## App features

- Landscape, full-screen thermal image. Readout and controls sit in a column on the right. The 256×192 frame is shown as captured, not rotated.
- Ironbow palette on a **fixed** color scale. **−** / **+** move the minimum and maximum by one degree (remembered). **Auto** sets them from the coldest and hottest pixels across the next five frames. The scale then stays put.
- **Calibrated °C/°F** readout for min/center/max (+ raw center count in the status line). Markers still track the scene min, max, and center.
- **Photo**: 4× PNG to `Pictures/HT203U` + raw u16 frame to `Download/HT203U` (`.raw`, 256×192 LE — great for offline analysis)
- **Video**: H.264 MP4 recording of the live view to `Movies/HT203U`
- Debug tooling: **Dump meta** (bottom of the column; hex of config/telemetry rows + frame stats), **Log** (in-app trace + logcat, share/copy). The XU walk is still in the code, but the **Probe XU** button is hidden.
- Mode auto-cycling if a stream mode delivers no frames
- Runtime CAMERA permission (Android 10+ silently denies USB access to video-class devices without it) + standard USB permission dialog (GrapheneOS-friendly)

## Getting the APK

Every push to `main` builds via GitHub Actions (Temurin 17, Gradle 8.9, `gradle test`, `gradle assembleDebug`) and publishes to the rolling release of that repository:

**https://github.com/cfbird/HT203U-Thermal/releases/download/latest/app-debug.apk**

The debug APK is signed with the debug key, so it installs over an older debug build. Copy it to the phone and open it. The phone needs Android 7 or newer and USB host.

### Build on Linux

The repo has no Gradle wrapper. You need JDK 17 (a JRE is not enough), Gradle 8.9, and Android SDK platform 34 plus build-tools 34.0.0. There is no NDK and no emulator: the unit tests are plain JVM tests.

```
# local.properties is gitignored; path may be relative to the repo
echo 'sdk.dir=linux/toolchain/sdk' > local.properties

export JAVA_HOME=/path/to/jdk-17
export ANDROID_HOME=/path/to/sdk
export PATH="$JAVA_HOME/bin:/path/to/gradle-8.9/bin:$PATH"

gradle test
gradle assembleDebug
```

The APK is `app/build/outputs/apk/debug/app-debug.apk`. JDK 17 is Eclipse Temurin (or any full JDK 17). Platform 34 and build-tools 34.0.0 can be installed with `sdkmanager` from the Android command-line tools: `platforms;android-34` and `build-tools;34.0.0`. A checkout used for development on this machine keeps those downloads under `linux/toolchain/`, which is gitignored (about 1.2 GB).

`linux/tools/` is the host-side capture used to check a frame without the phone. `uvcvideo` binds the camera, but `VIDIOC_S_FMT` for YUYV 256×392 returns EIO, so the kernel driver never delivers the stacked frame. `hikusb` disconnects that driver, claims the interfaces, PROBE/COMMITs format 1 / frame 1 (interval 400000), and writes `/tmp/hikframe_200704.bin`. It reconnects `uvcvideo` on exit. Run it only while the camera is plugged into the Linux machine, not the phone:

```
gcc -O2 -o /tmp/hikusb linux/tools/hikusb.c
# bus path from lsusb, for example /dev/bus/usb/001/003
/tmp/hikusb /dev/bus/usb/001/003 1
```

The probe response on this device is 34 bytes: `dwMaxVideoFrameSize=200704`, `dwMaxPayloadTransferSize=12288`. Reassembled frames are exactly 200704 bytes.

## GrapheneOS notes

- Allow USB peripherals: Settings → USB-C port ("Allow new USB peripherals when unlocked")
- Grant Camera permission on first launch, then accept the USB dialog after plugging in

## TODO

- Map the XU controls (FFC/shutter trigger first — kills the offset drift; possibly a factory-calibrated temperature mode)
- Finish decoding config rows 192–193 and telemetry row 388 (FPA temp → automatic offset compensation)
- Tap-to-measure spot meter, palettes, emissivity setting
- In-app recalibration UI (single-point offset touch-up against a known reference)

## Linux tools

`linux/tools/hikcap.c` lists the camera's modes via V4L2; `hikusb.c` talks to the device directly over usbdevfs to grab a raw 256×392 frame (the kernel UVC driver binds the camera but returns EIO for YUYV 256×392). Both were used to confirm the frame layout on a second unit.

## Credits / license

UVC access and radiometry are original code on Android's USB host API. The Xtherm calibration math in `Xtherm.kt` (kept for genuine Xtherm-family devices) is ported from [stawel/ht301_hacklib](https://github.com/stawel/ht301_hacklib) (GPL-3.0); this project is **GPL-3.0**.

Thanks to [@fabianhu](https://github.com/fabianhu) for false-color frame detection, the landscape UI, the fixed color scale, and the Linux capture tools (PR #2).
