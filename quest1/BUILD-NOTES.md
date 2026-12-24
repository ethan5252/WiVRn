# Build notes: Quest 1 SteamOS FFmpeg client

Installed binary on the test headset: `/home/steamos/Downloads/wivrn-frame-client/bin/wivrn.bin`
- sha256: `2e98ab38a455739bd1071a7d25a636e2dcba266ee16383bf2952d98a0570e813`
- Source: this fork, tag `v26.11-frame1` (`46ff4a5`) plus the FFmpeg decoder
  changes in `client/decoder/ffmpeg/ffmpeg_decoder.cpp` and `.h`.
- FFmpeg software decoder build (`WIVRN_USE_V4L2=OFF`) with Quest 1 V4L2
  M2M hardware decoding through FFmpeg's `h264_v4l2m2m`/`hevc_v4l2m2m`.
- One binary string replaced: `/sys/class/drm` -> `/tmp/wivrn-drm` (same
  length; Quest 1 has no `/sys/class/drm`; the launcher creates the folder).

## Changes from the base fork

`client/decoder/ffmpeg/ffmpeg_decoder.cpp` / `.h`:
- Image format is `eA8B8G8R8UnormPack32` when
  `application::get_hmd_traits().needs_srgb_conversion` is true (Quest 1). The
  stream shader then applies the sRGB transfer function once; the old sRGB
  image format caused a second linearization (dark colours). HMDs where the
  shader does not convert (for example Lynx-R1) keep `eA8B8G8R8SrgbPack32`.
- `sws_setColorspaceDetails()` with BT.709 coefficients, source range from
  `AVFrame::color_range`, full-range RGB output.
- Open `h264_v4l2m2m` / `hevc_v4l2m2m` first when available. If opening fails,
  or send/receive fails at runtime, reopen with the software decoder and
  retry the current packet. AV1 stays software.
- A queue of `{feedback, view_info}` metadata follows each packet sent to
  FFmpeg. Each received frame gets the oldest metadata entry. This matters for
  the V4L2 decoder's one-frame delay, where a frame arrives with the next
  packet. All frames returned by `avcodec_receive_frame` are drained. If send
  returns `EAGAIN`, one frame is emitted with its metadata before send is
  retried.
- Log the decoder choice: `FFmpeg decoder: <name> (hardware|software)`.

## Verified on the headset

Standalone swscale test (`/tmp/q1_dec_test.c`, linked against the headset's
libavformat/libavcodec/libswscale/libavutil) decoded the 576x640 full-range
BT.709 VAAPI H.264 sample `/tmp/q1-test-va.h264`. This test ran before the
metadata-queue rebuild:

```
software: got first frame after 1 packets
decoder=h264 fmt=12 cs=1 range=2 576x640 sws_set=0
decoder=h264 576x640 hash=aafa1ccab4bfd86e meanRGB=122.2,130.4,124.9
hardware: h264_v4l2m2m with LD_PRELOAD=libquest1_v4l2.so
quest1_v4l2: decoder: frames: NV12 576x640 in 576x640, stride 640, 640 lines, 20 buffers of 620 kB
got first frame after 2 packets
decoder=h264_v4l2m2m fmt=23 cs=1 range=2 576x640 sws_set=0
decoder=h264_v4l2m2m 576x640 hash=aafa1ccab4bfd86e meanRGB=122.2,130.4,124.9
```

The hardware decoder needs the shim preloaded; without it FFmpeg says
`Could not find a valid device`. It has a one-frame output delay (first frame
after the second packet); the client's metadata queue pairs that frame with
its own packet data.

After this test, the client was rebuilt with the metadata queue and the
HMD-trait colour format selection. That rebuild compiled and linked, and the
new binary was installed. No live headset client session was run.

## Rebuild recipe (cross-compiled on the PC for aarch64)

Host tools: `aarch64-linux-gnu-gcc`/`g++` (GCC 16.2.0), CMake, Ninja,
`rsvg-convert`, `msgfmt`, `glslangValidator`, `glslc`, `spirv-opt`, `patchelf`.

1. Sysroot from the headset (`root@192.168.0.25`):

```sh
mkdir -p /tmp/q1-sysroot
ssh root@192.168.0.25 'tar -C / --exclude="usr/lib/quest1" --exclude="usr/lib/qt6" \
  --exclude="usr/lib/gcc" --exclude="usr/lib/modules" --exclude="usr/lib/python3.13" \
  --exclude="usr/lib/perl5" --exclude="usr/lib/systemd" --exclude="usr/lib/udev" \
  --exclude="usr/lib/gstreamer-1.0" --exclude="usr/lib/samba" --exclude="usr/lib/vlc" \
  --exclude="usr/lib/guile" --exclude="usr/lib/libLLVM*" --exclude="usr/lib/libQt6*" \
  --exclude="usr/lib/libicudata*" --exclude="usr/lib/libgo*" --exclude="usr/lib/libgphobos*" \
  --exclude="usr/lib/libgallium*" --exclude="usr/lib/libKF6*" --exclude="usr/lib/libpython*" \
  --exclude="usr/lib/libicu*" -cf - usr/include usr/lib usr/share/pkgconfig' \
  | tar -C /tmp/q1-sysroot -xf -
# The libgo* exclusion also drops libgobject/libgomp/libgmodule, and ICU is
# needed by the KTX build:
ssh root@192.168.0.25 'cd / && tar -cf - usr/lib/libgobject* usr/lib/libgomp* \
  usr/lib/libgmodule* usr/lib/libgcc_s* usr/lib/libicu*' | tar -C /tmp/q1-sysroot -xf -
ln -sfn usr/lib /tmp/q1-sysroot/lib
ln -sfn usr/lib /tmp/q1-sysroot/lib64
```

2. Vulkan headers:

```sh
git clone -q --depth 1 --branch vulkan-sdk-1.4.328.1 \
  https://github.com/KhronosGroup/Vulkan-Headers.git /tmp/vulkan-headers
cp -a /tmp/vulkan-headers/include/vulkan /tmp/vulkan-headers/include/vk_video \
  /tmp/q1-sysroot/usr/include/
```

3. Patch the sysroot SPA header (GCC 16 does not expose C math names in that
header's namespace):

```sh
sed -i -e 's/!isnormal(val)/!__builtin_isnormal(val)/' \
       -e 's/isinf(val)/__builtin_isinf(val)/' \
       -e 's/signbit(val)/__builtin_signbit(val)/' \
  /tmp/q1-sysroot/usr/include/spa-0.2/spa/utils/json-core.h
```

4. Host asset tool and GCC 16 `std::format` object:

```sh
curl -fL -o /tmp/ktx-prebuilt.tar.bz2 \
  https://github.com/KhronosGroup/KTX-Software/releases/download/v4.4.2/KTX-Software-4.4.2-Linux-x86_64.tar.bz2
mkdir -p /tmp/ktx-prebuilt && tar -C /tmp/ktx-prebuilt -xjf /tmp/ktx-prebuilt.tar.bz2
mkdir -p /tmp/stdpp && cd /tmp/stdpp
aarch64-linux-gnu-ar x /usr/aarch64-linux-gnu/lib/libstdc++.a format-inst.o
```

5. Toolchain file `/tmp/wivrn-cross-toolchain.cmake`:

```cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER /usr/bin/aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER /usr/bin/aarch64-linux-gnu-g++)
set(CMAKE_SYSROOT /tmp/q1-sysroot)
set(CMAKE_FIND_ROOT_PATH /tmp/q1-sysroot)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-L/tmp/q1-sysroot/usr/lib -static-libstdc++ -static-libgcc")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-L/tmp/q1-sysroot/usr/lib")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-L/tmp/q1-sysroot/usr/lib")
```

6. Configure and build (from the fork checkout):

```sh
export PATH=/tmp/ktx-prebuilt/KTX-Software-4.4.2-Linux-x86_64/bin:$PATH
export PKG_CONFIG_SYSROOT_DIR=/tmp/q1-sysroot
export PKG_CONFIG_LIBDIR=/tmp/q1-sysroot/usr/lib/pkgconfig:/tmp/q1-sysroot/usr/share/pkgconfig

# First configure WITHOUT format-inst.o: try_compile links with the C compiler.
cmake -S . -B /tmp/wivrn-build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=/tmp/wivrn-cross-toolchain.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DWIVRN_BUILD_CLIENT=ON -DWIVRN_BUILD_SERVER=OFF \
  -DWIVRN_BUILD_SERVER_LIBRARY=OFF -DWIVRN_BUILD_DASHBOARD=OFF \
  -DWIVRN_BUILD_WIVRNCTL=OFF -DWIVRN_BUILD_TEST=OFF \
  -DWIVRN_USE_V4L2=OFF -DWIVRN_USE_SYSTEM_BOOST=OFF \
  -DWIVRN_USE_SYSTEM_OPENXR=OFF -DWIVRN_USE_SYSTEM_LIBKTX=OFF \
  -DWIVRN_USE_PIPEWIRE=ON -DWIVRN_WERROR=OFF -DWIVRN_OPTIMIZE_SHADERS=ON

# Reconfigure to add the std::format object to the executable link.
cmake -S . -B /tmp/wivrn-build \
  -DCMAKE_EXE_LINKER_FLAGS="-L/tmp/q1-sysroot/usr/lib -static-libstdc++ -static-libgcc /tmp/stdpp/format-inst.o"
ninja -C /tmp/wivrn-build -j$(nproc)
```

7. Patch and install:

```sh
b=/tmp/wivrn-build/bin/wivrn
python3 - "$b" <<'PY'
import sys
p=sys.argv[1]; b=open(p,'rb').read()
old=b'/sys/class/drm\x00'; new=b'/tmp/wivrn-drm\x00'
assert len(old)==len(new) and b.count(old)==1
open('/tmp/wivrn-patched','wb').write(b.replace(old,new))
PY
patchelf --remove-rpath /tmp/wivrn-patched
scp /tmp/wivrn-patched root@192.168.0.25:/home/steamos/Downloads/wivrn-frame-client/bin/wivrn.bin.new
ssh root@192.168.0.25 'D=/home/steamos/Downloads/wivrn-frame-client/bin; chown steamos:steamos $D/wivrn.bin.new; chmod 755 $D/wivrn.bin.new; mv -f $D/wivrn.bin.new $D/wivrn.bin'
```

The build prints a harmless linker warning about `.sframe` version 2 in
`libc_nonshared.a(atexit.oS)`. The executable is produced.

## Headset configuration

- `/home/steamos/.config/wivrn/client.json`: `resolution_scale: 0.7`,
  `bitrate_bps: 25000000`, `stream_scale: 0.875`, `fps_divider: 1`,
  `preferred_refresh_rate: 72`, `bit_depth: 10`, `hand_tracking: false`.
  Backups: `client.json.bak-20261223`, `client.json.bak-20261224-colour-hw`.
- Launcher `/home/steamos/Downloads/wivrn-frame-client/bin/wivrn`:
  - comma-separated `WIVRN_BLACKLISTED_EXTENSIONS` (WiVRn parses the
    `blacklisted_extensions` field with `utils::split(..., ",")`);
  - preloads `libquest1_v4l2.so` for FFmpeg hardware decode;
  - `WIVRN_CONTROLLER_PROFILE=oculus-touch-v2`, `WIVRN_AUTOCONNECT=1`;
  - preloads `libwivrn_posfix.so` for SteamVR controller position flags.
  Backups: `wivrn.bak-20261224-colour-hw` (before comma fix / shim),
  `wivrn.bak-20261224-comma-shim` (before portable path change).
- Wi-Fi power save: `/usr/local/sbin/q1-wifipower` changed to start with
  `want=off`, keep power save off above 128 KiB/s, and turn it on only after
  60 s below 128 KiB/s. Backups: `q1-wifipower.bak-20261224` (original),
  `q1-wifipower.bak-20261224-startoff` (earlier fix). Service active; `iw dev
  wlan0 get power_save` shows `off`.
- Wi-Fi country code: `/usr/local/sbin/q1-regdom` (Python 3, raw generic
  netlink), `/etc/systemd/system/q1-regdom.service` (enabled, active) and
  `/etc/NetworkManager/dispatcher.d/90-q1-regdom` (reapplies on `wlan0` up or
  `dhcp4-change`). The qcacld `phy#0` is self-managed, so `iw reg set GB`
  changes only the global domain and leaves `phy#0` at `US`. `q1-regdom` sends
  `NL80211_CMD_REQ_SET_REG` with `NL80211_ATTR_REG_ALPHA2=GB` and
  `NL80211_ATTR_USER_REG_HINT_TYPE=NL80211_USER_REG_HINT_CELL_BASE` (1); the
  driver then sets `phy#0` to `GB`. The service starts after
  `android-modem-wifi.service` and `NetworkManager.service`. Verified:
  `iw reg get` shows `country GB: DFS-ETSI` for global and `phy#0`;
  `/usr/local/sbin/q1-regdom US` switched `phy#0` to `US`, then
  `systemctl restart q1-regdom` and `90-q1-regdom wlan0 up` each restored
  `GB`; the link stayed on 5200 MHz (rx rate unchanged at 58.6 Mbit/s VHT-MCS
  0). A cold reboot was not run. New files only; no backups needed.
- Server `/home/ethan52/.config/wivrn/config.json`: VAAPI H.264, wayvr,
  `openvr-compat-path: /opt/xrizer` (backup `config.json.bak-raw-20261224`).

## Rollback

On the headset, in `/home/steamos/Downloads/wivrn-frame-client/bin`:
- previous hardware build (before metadata queue):
  `cp -a wivrn.bin.bak-20261224-hw-v1 wivrn.bin`;
- software FFmpeg client before colour/hardware changes:
  `cp -a wivrn.bin.bak-sw-20261224 wivrn.bin` (sha `a264225f...`);
- V4L2 fork build: `cp -a wivrn.bin.bak-frame-v4l2-20261224 wivrn.bin`;
- older client: `cp -a wivrn.bin.bak-20261224 wivrn.bin`.

Server config backup: `/home/ethan52/.config/wivrn/config.json.bak-raw-20261224`.
