# WiVRn on Quest 1 with SteamOS

This folder adds Quest 1 fixes to the Steam Frame fork
[`mcnealmatt85-boop/WiVRn`](https://github.com/mcnealmatt85-boop/WiVRn)
tag `v26.11-frame1` (`46ff4a5`). The base WiVRn code is GPL-3.0.

Tested on one setup: a Quest 1 running SteamOS (Android 10/Quest 1 SteamVR
stack), a Linux PC with the WiVRn server using VAAPI H.264, and xrizer v0.6 as
the OpenVR runtime for Steam games.

## Changes

### 1. Correct colours (fixes dark colours)

The FFmpeg client previously created its decoded image with
`VK_FORMAT_A8B8G8R8_SRGB_PACK32`. Texture sampling converted sRGB to linear,
then the stream shader did the sRGB conversion again. The image was dark.

The FFmpeg decoder now:

- uses `VK_FORMAT_A8B8G8R8_UNORM_PACK32` when the stream shader converts sRGB
  (`needs_srgb_conversion`, true on Quest 1), so the shader converts once. HMDs
  where the shader does not convert (for example Lynx-R1) keep the sRGB format;
- calls `sws_setColorspaceDetails()` with BT.709 coefficients, the source range
  from the decoded frame (`AVCOL_RANGE_JPEG` = full range), and full-range RGB
  output. The PC VAAPI H.264 stream is tagged full-range BT.709.

Source: `client/decoder/ffmpeg/ffmpeg_decoder.cpp`.

### 2. Hardware H.264/H.265 decode with software fallback

The FFmpeg client now tries `h264_v4l2m2m` (H.264) or `hevc_v4l2m2m` (H.265)
first. If the hardware decoder cannot open, or fails during decode, the client
reopens the stream with the normal software decoder and retries the packet.

On the Quest 1 the V4L2 decoder is `/dev/video32` (driver `msm_vidc_driver`).
It needs the Quest 1 V4L2 shim, `libquest1_v4l2.so`. The launcher preloads it:

```sh
export LD_PRELOAD="/usr/local/lib/libquest1_v4l2.so${LD_PRELOAD:+:$LD_PRELOAD}"
```

Without the shim, FFmpeg reports `Could not find a valid device`.

FFmpeg's `h264_v4l2m2m` returns the first frame after the second packet. That is
a one-frame delay (about 14 ms at 72 fps). It does not enable the shim's
low-latency display delay control. The decoder keeps a queue of feedback and
view metadata, so each delayed frame gets its own pose, FOV and timing data
from its own packet. It also drains every frame that FFmpeg returns.

If the hardware decoder fails while running, the client opens the software
decoder and retries the current packet. A new decoder may need the next
keyframe before it outputs clean frames.

### 3. Lower latency and higher resolution

`quest1/client.json` sets:

| Key | Old | New | Why |
|---|---:|---:|---|
| `bitrate_bps` | 50000000 | 25000000 | The Quest 1 Wi-Fi link reported 58.6 Mbit/s receive rate at VHT-MCS0; a 50 Mbit/s stream saturated it and caused 100-220 ms ping spikes. |
| `fps_divider` | 2 | 1 | Streams at the 72 Hz display rate instead of 36 fps. |
| `stream_scale` | default 0.5 | 0.875 | At `resolution_scale` 0.7, raises each streamed eye from 512x576 to 896x1024 (the server aligns sizes to 64). |
| `hand_tracking` | true | false | See the hands section below. |

The PC server must use a hardware encoder. On the test PC:

```json
{
  "encoder": {
    "encoder": "vaapi",
    "codec": "h264"
  },
  "application": ["wayvr"],
  "openvr-compat-path": "/opt/xrizer"
}
```

File: `~/.config/wivrn/config.json` on the PC.

### 4. The Lab "backwards hands" fix

The Quest 1 launcher tried to disable hand tracking with:

```sh
export WIVRN_BLACKLISTED_EXTENSIONS="XR_EXT_hand_tracking
XR_EXT_hand_tracking_data_source"
```

WiVRn reads this variable as a comma-separated list, not a newline-separated
list (`utils/env.h`). With newlines the two names did not match any extension,
so hand tracking stayed enabled. SteamVR on the Quest 1 reports the Touch
controller skeleton as active OpenXR hand joints, even with hand tracking off.
Those controller-skeleton joints are backwards. The client sent them to the
PC, xrizer received them as OpenXR hand joints, and The Lab drew them as
backwards hands.

The launcher now uses commas:

```sh
export WIVRN_BLACKLISTED_EXTENSIONS="XR_EXT_hand_tracking,XR_EXT_hand_tracking_data_source"
```

`client.json` also has `"hand_tracking": false`. xrizer then gets no OpenXR
hand-joint data and uses its built-in estimated Quest controller hand
skeleton, which is the normal xrizer path.

### 5. Wi-Fi power save

`q1-wifipower` is enabled on the Quest 1. Its old startup state requested
`power_save on` until it saw more than 1 MiB/s of traffic. The fixed script
starts with `want=off`. It keeps power save off when traffic is above
128 KiB/s. It turns power save on only after 60 s below 128 KiB/s.

Install: copy `q1-wifipower` to `/usr/local/sbin/q1-wifipower` and run
`systemctl restart q1-wifipower`. Manual check:

```sh
iw dev wlan0 set power_save off
iw dev wlan0 get power_save
```

### 6. Wi-Fi country code (United Kingdom / GB)

The Quest 1 WLAN driver uses a self-managed regulatory domain. At first the
global domain was `00` (world) and `phy#0` was `US`. `iw reg set GB` changes
only the global domain. The driver ignores that hint.

The driver accepts a cell-base nl80211 regulatory hint. `q1-regdom` sends one
for `GB` and then checks that `phy#0` reports `country GB: DFS-ETSI`. A systemd
unit runs it after NetworkManager at boot, and a NetworkManager dispatcher
hook runs it again when `wlan0` comes up (for example after a reconnect or
driver reset).

Install:

1. Copy `q1-regdom` to `/usr/local/sbin/q1-regdom`, `q1-regdom.service` to
   `/etc/systemd/system/q1-regdom.service`, and `90-q1-regdom` to
   `/etc/NetworkManager/dispatcher.d/90-q1-regdom`.
2. Run `systemctl daemon-reload && systemctl enable --now q1-regdom.service`.
   Make both new files executable (`chmod 755` for `q1-regdom` and
   `90-q1-regdom`).
3. Check: `iw reg get` must show `country GB: DFS-ETSI` for both the global
   domain and `phy#0 (self-managed)`.

`q1-regdom` takes an optional two-letter country code (default `GB`). To apply
it again without a reboot, run `/usr/local/sbin/q1-regdom GB`.

## Install on the Quest 1

1. Extract the release zip to `/home/steamos/Downloads/wivrn-frame-client`.
   The zip has no top-level folder, so `bin/`, `lib/` and `client.json` land
   directly in that folder. The launcher finds its own folder, so another
   install path also works.
   Required system pieces on the Quest 1:
   - `/usr/local/lib/libquest1_v4l2.so` (Quest 1 V4L2 shim)
   - `/opt/hybris/lib/libbionictls.so`
   - `/opt/steamvr/steamxr_linuxarm64.json`
   - `/usr/local/lib/libVkLayer_quest1_steamvr_compat.so`
   - `/usr/lib/quest1` setup from Quest1-SteamOS
2. Install `client.json` to `/home/steamos/.config/wivrn/client.json`.
3. Add `bin/wivrn` to Steam as a non-Steam game, or start it from the Steam
   library entry that already exists.
4. Optional Wi-Fi fixes on the headset:
   - copy `q1-wifipower` to `/usr/local/sbin/q1-wifipower` and run
     `systemctl restart q1-wifipower`;
   - copy `q1-regdom` to `/usr/local/sbin/q1-regdom`, `q1-regdom.service`
     to `/etc/systemd/system/q1-regdom.service`, and `90-q1-regdom` to
     `/etc/NetworkManager/dispatcher.d/90-q1-regdom`; then run
     `chmod 755 /usr/local/sbin/q1-regdom /etc/NetworkManager/dispatcher.d/90-q1-regdom`
     and `systemctl daemon-reload && systemctl enable --now q1-regdom.service`.
5. Start the WiVRn server on the PC, then start the client.

The launcher exports:

- `WIVRN_CONTROLLER_PROFILE=oculus-touch-v2` for the Quest 1 Touch model and
  offsets;
- `WIVRN_AUTOCONNECT=1`;
- `XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json` and the Quest 1
  SteamVR compat Vulkan layer when `vrserver` runs;
- the position-flag fix library `lib/libwivrn_posfix.so`;
- the V4L2 shim `libquest1_v4l2.so`.

## What was verified

On the Quest 1, a standalone FFmpeg test decoded `/tmp/q1-test-va.h264`
(576x640 full-range BT.709 VAAPI H.264) with software `h264` and hardware
`h264_v4l2m2m`, using the same swscale settings as the client:

- `sws_setColorspaceDetails` returned 0 (`cs=1` BT.709, `range=2` full range);
- both decoders gave the same RGB0 FNV hash `aafa1ccab4bfd86e` and mean RGB
  `122.2, 130.4, 124.9`;
- hardware decode returned the first frame after 2 packets, software after 1;
- the hardware path only works with `libquest1_v4l2.so` preloaded.

The client binary was cross-compiled, rebuilt after the metadata-queue fix,
and installed:
sha256 `2e98ab38a455739bd1071a7d25a636e2dcba266ee16383bf2952d98a0570e813`.
The standalone decode test above ran on the headset before this rebuild. It
uses the same swscale colour settings that the client uses. The rebuilt client
has not had a live headset session yet.

Wi-Fi regulatory domain: `q1-regdom.service` set the global domain and
`phy#0` to `country GB: DFS-ETSI`. A test hint for `US` changed `phy#0` to
`US`, then `systemctl restart q1-regdom` restored `GB`. The same test with
`90-q1-regdom wlan0 up` also restored `GB`. The link stayed connected at
5200 MHz. Its reported receive rate stayed at 58.6 Mbit/s (VHT-MCS 0). A cold
reboot was not run; boot start is set by the enabled systemd unit.

Not verified live by the author: headset visuals, real latency in games, and
The Lab hand orientation after the blacklist fix. Please report results on the
fork page.

## Known limits

- The client binary is built for this Quest 1 SteamOS image (aarch64, FFmpeg
  8.0 / `libavcodec.so.62`, `libswscale.so.9`). It statically links libstdc++
  and libgcc. Other images need a rebuild.
- Hand tracking is off on this setup. SteamVR's controller skeleton is not real
  hand tracking and gives backwards hands.
- The V4L2 hardware decoder uses one frame of delay from FFmpeg. The decoder pairs each delayed frame with matching metadata.
- Wi-Fi still limits quality. If 25 Mbit/s is unstable, lower `bitrate_bps` or
  move closer to the router. If the link is clean, raise `bitrate_bps`.
- xrizer v0.6 has known unmerged fixes for games that use controller poses
  other than raw (`/pose/tip`, `/base`, ...). The Lab on this setup uses raw
  pose plus skeleton.

## Build and rollback

See [`BUILD-NOTES.md`](BUILD-NOTES.md). Rollback copies are kept next to the
binary on the headset (`wivrn.bin.bak-20261224-hw-v1`,
`wivrn.bin.bak-sw-20261224`, launcher backups).

## Credits

Base fork: [mcnealmatt85-boop/WiVRn](https://github.com/mcnealmatt85-boop/WiVRn).
Quest 1 SteamOS layer, V4L2 shim and compat layer: Quest1-SteamOS.
OpenVR runtime for Steam games: [xrizer](https://github.com/Supreeeme/xrizer).
