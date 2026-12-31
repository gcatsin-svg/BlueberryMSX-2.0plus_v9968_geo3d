BlueberryMSX 2.0 Plus
============
![blueberryMSX](http://i.imgur.com/Tnq9vSY.png "blueberry")

## Additional Features / 追加機能

This fork adds the following features to the original BlueberryMSX 2.0 Plus.

このForkでは、オリジナルに以下の機能を追加しています。

- **V9968 VDP support / V9968対応** - Experimental V9968 emulation with up to 4 MB VRAM support.
- **Sprite Mode 3 / スプライトモード3** - Extended sprite rendering support.
- **Geo3D support / Geo3D対応** - Experimental Geo3D graphics support.
- **ASCII16-X mapper / ASCII16-X対応** - Up to 8 MB ROMs, AMD flash programming support, and address mirroring.

- **R800 timing improvements / R800タイミング精度向上** - Slot-dependent memory timing, external bus synchronization, memory refresh, block transfer and I/O timing corrections.
- **MSX bus profiling / MSXバス性能測定** - Optional access counters, read latency profiling and GPIO delay benchmarks.
- **V9968 save-state support / V9968セーブステート対応** - Full 4 MB VRAM preservation and command bank restoration.

追加機能は開発中です。基本的な使い方は従来と同じです。

## R800 Timing / R800タイミング

Improved R800 timing is enabled by default on MSXturboR machines.

The timing model includes:

- External slot wait cycles and synchronization with the 3.58 MHz MSX bus.
- Slot-dependent memory access timing and 256-byte page acceleration.
- Internal ROM, RAM and DRAM mode timing.
- R800 memory refresh timing.
- LDIR/LDDR repeat timing.
- I/O timing and the 62-cycle VDP access interval.

The improvements also reduce excessive physical cartridge bus access
on Raspberry Pi systems using the RPMC slot board.

MSXturboRのR800タイミング補正は標準で有効です。
外部スロットのWAIT、バス同期、内蔵ROM・RAM・DRAMモード、
メモリリフレッシュ、ブロック転送、I/OおよびVDPアクセスの
タイミングを補正しています。

RPMCを使用した物理カートリッジ動作時の過剰なGPIOアクセスも
軽減されます。

The timing model was checked against the openMSX R800 timing test ROMs
and their published hardware measurements. Complete cycle accuracy,
including interrupt response timing, is not guaranteed.

openMSXのR800タイミングテストROMおよび公開実測値を用いて
検証しています。ただし、割り込み応答などを含めた完全な
サイクル精度を保証するものではありません。

To restore the legacy timing / 従来のタイミングに戻す場合:

    R800_SLOT_WAIT=0 ./bluemsx-pi

## MSX Bus Diagnostics / MSXバス性能測定

Optional environment variables / 性能測定用環境変数:

| Variable | Description / 説明 |
| --- | --- |
| `MSXBUS_PROFILE=1` | Bus access rate counters / バスアクセス回数の測定 |
| `MSXBUS_TIMING=1` | Sampled memory read latency / メモリ読み出し時間の測定 |
| `MSXBUS_BENCH=1` | GPIO fixed-delay benchmark at initialization / 初期化時のGPIO待ち時間測定 |

Example / 使用例:

    MSXBUS_PROFILE=1 MSXBUS_TIMING=1 ./bluemsx.sh

These diagnostic options are disabled by default.

性能測定機能は標準では無効です。
測定処理自体のオーバーヘッドがあるため、通常使用時は無効を推奨します。

## V9968 Save States / V9968セーブステート

Save states now preserve all 4 MB of V9968 VRAM and restore the
command engine source and destination banks from register R#30.

Older V9968 save states containing only 256 KB of VRAM can still
be loaded, but previously unsaved VRAM data cannot be recovered.
The missing VRAM area is initialized to zero.

V9968のセーブステートは4MBのVRAM全領域を保存・復元し、
R#30からVDPコマンドの転送元・転送先バンクを再構築します。

旧形式のセーブステートも読み込み可能ですが、保存されて
いなかった拡張VRAMのデータは復元できません。
不足領域はゼロクリアされます。

## SimpleMega Flash / Simple Mega Flash書き込みツール

A standalone Flash programming utility for the MSX Simple Mega Flash
cartridge using the Raspberry Pi and RPMC slot board.

Supports ASCII8, ASCII16 and KONAMI8, automatic mapper/capacity
detection, sector-based Flash programming, full ROM verification,
and verified SRAM backup.

Raspberry PiとRPMCスロット基板を使用して、Simple Mega Flash
カートリッジを直接読み出し・書き込みする独立ツールです。

ASCII8、ASCII16、KONAMI8に対応し、マッパー・容量の自動判定、
セクタ単位の差分書き込み、ROM全領域照合、SRAMバックアップ
および読み出し異常検出機能を備えています。

- [SimpleMega Flash v1.00 documentation / 使用説明書](Doc/SimpleMegaFlash.md)
- [Original Simple Mega Flash project](https://github.com/v9938/MSX_SimpleMegaFlash)

## Acknowledgements / 謝辞

The V9968 and Geo3D implementations in this fork are based on
[blueMSX-plus](https://github.com/Hesoten/blueMSX-plus/releases)
by [@Hesoten](https://github.com/Hesoten).

本ForkのV9968およびGeo3Dの実装は、@Hesotenさんが公開されている
[blueMSX-plusの実験版](https://github.com/Hesoten/blueMSX-plus/releases)
をベースにしています。

Special thanks to @Hesoten and the original V9968 and Geo3D developers.

Thanks to the [openMSX](https://github.com/openMSX/openMSX)
developers for their R800 timing research, hardware measurements
and test ROMs.

- [R800 timing documentation](https://github.com/openMSX/openMSX/tree/master/doc/internal/r800-timing)

R800タイミングの調査・実測資料・テストROMを公開されている
openMSX開発者の皆様にも感謝します。

---


**BlueberryMSX-2.0Plus** is an update from a port of [blueMSX](http://bluemsx.com/) to Raspberry Pi, originally distributed by [Meeso Kim](https://github.com/meesokim).

I took the task to upgrade the whole project to run on the newest Raspberry Pi 4/400, removing all dependencies from the DispmanX library and upgrading the [SDL library from 1.2 to 2.0](https://wiki.libsdl.org/MigrationGuide). The emulator now builds and runs on both 32-bit (armhf) and 64-bit (aarch64) Raspberry Pi OS. You can find the newest GPIO Slot board at [Retro Game Restore](https://retrogamerestore.com/store/rpi400msx/) store, which is the same I used to test this version.

Notice that I have zero experience programming in C/C++, so this process took almost 6 months to result in a running program. Right now I think that I'm starting to grasp the concept of the whole thing :-)

As the previous version, the emulator runs from the command line with the [same arguments as the Windows/SDL versions](http://www.msxblue.com/manual/commandlineargs_c.htm0) and supports joysticks/joypads. Because it draws directly to framebuffer using the [Direct Render Management](https://www.kernel.org/doc/html/v4.15/gpu/introduction.html)/[Kernel Mode Settings](https://www.kernel.org/doc/html/v4.15/gpu/drm-kms.html) it does not need a windowing environment and can be run without X.

Shortcuts:

* Press **F12** to quit
* Press **F11** to disable frame skipping
* Press **F10**, **F9**, **F8** to set frame skipping to 1, 2, 3, respectively
* Press **ALT+F10** to toggle scanline
* Press **CTRL+F10** to toggle 4:3 forced for 16:9 or more resolution.
* Press **F6** to soft reset
* Press **F7** to take a screen shot.

Hardware reference:

The RPMC slot board (cartridge slots, front-panel LEDs, pin-out, bus protocol,
clock, build and test procedure) is documented in **[Doc/RPMC.md](Doc/RPMC.md)**.

Current Status:
--------------

Everything that depended on the [DispmanX](https://raspberry-projects.com/pi/programming-in-c/display/dispmanx-api/dispmanx-api-general) API and SDL version 1.2 was replaced, and there are still a few things that need to be fixed (see "Known issues"), but the emulator runs pretty well — including on 64-bit (aarch64) Raspberry Pi OS, with the RPMC slot board (cartridges and front-panel LEDs) working on both 32-bit and 64-bit.

How to install on a new SD card image:
--------

 - Download and write the latest [RaspiOS image](https://www.raspberrypi.org/software/operating-systems/) in a 2GB+ SD Card. Use the **64-bit (aarch64)** image: the committed `bluemsx-pi` binary is 64-bit and has the bcm2835 GPIO driver statically linked, so no extra GPIO library is needed. (For a 32-bit (armhf) image, build from source or cross-compile — see below.)

 - Boot the RPI4/400 with the SD card then configure the internet connection (wireless or wired, your choice)

 - Update apt packages:

 `$ sudo apt update && sudo apt upgrade -y`

 - Install the libraries needed to run the committed binary: SDL2, GLES, EGL, KMS/DRM, GBM and the audio backends:

  `$ sudo apt install -y libsdl2-2.0-0 libdrm2 libgbm1 libgles2 libegl1 libgl1-mesa-dri libasound2 libpulse0 libsamplerate0`

 - Make sure you have the parameters below configured at the [all] section of the /boot/config.txt file:
 ```
  [all]
  dtparam=audio=on
  dtoverlay=vc4-fkms-v3d
  max_framebuffers=2
 ```
 - Reboot the RaspberryPi if you made any changes in the config.txt file

 - Clone the BlueberryMSX-2.0plus repo

 `$ git clone https://github.com/matheusjgsantos/BlueberryMSX-2.0plus.git`

 - Finally run the BlueberryMSX with GPIO slot support (the slot bus and the
   front-panel LEDs read `/dev/mem` directly, so run as root or add your user
   to the `gpio` group):
 ```
  $ cd ~/BlueberryMSX-2.0plus
  $ sudo ./bluemsx.sh
 ```

How to build from source:
-----------

- Install the following development libs:
`sudo apt install -y libsdl2-dev libdrm-dev libgbm-dev autoconf`
- Configure and build the BCM2835 GPIO lib (a copy is included in this repo):
   `cd bcm2835-1.68`
   `./configure`
   `make && sudo make install`
   
   This installs the **static** `libbcm2835.a` into `/usr/local/lib`, so the
   emulator links the GPIO driver statically — the resulting binary has no
   runtime GPIO dependency.
- Running `make` from `~/BlueberryMSX-2.0plus` should do the trick.
- All source files are available at the `~/BlueberryMSX-2.0plus/Src`, but documentation is still incomplete (see `Doc/RPMC.md` for the board)

Cross-compiling for Raspberry Pi (32-bit/armhf) from x86_64 using Docker
--------------------------------------------------------

Build ARMv7 binaries on an x86_64 host with Docker Buildx and an arm32v7 Debian base. (For 64-bit, build natively on the Pi — the committed binary is aarch64.)

Prerequisites
- Docker with buildx enabled
- `docker buildx build --platform linux/arm/v7`

Base build image
```
docker buildx build --platform linux/arm/v7 -f Dockerfile.arm -t bluemsx-arm-build .
```
`Dockerfile.arm` uses `arm32v7/debian:bookworm` and installs:
`build-essential libsdl2-dev libdrm-dev libgbm-dev autoconf git pkg-config`

The bcm2835 GPIO lib is required for the Pi slot board. It is not in Debian, so the build image compiles the copy that ships in this repo (`bcm2835-1.68`).

Full source build image
```
docker buildx build --platform linux/arm/v7 -f Dockerfile.build.arm -t bluemsx-arm-built .
```
`Dockerfile.build.arm`:
- FROM arm32v7/debian:bookworm
- Install build deps
- WORKDIR /work, `COPY . .`
- `cd bcm2835-1.68 && ./configure && make && sudo make install`
- `RUN make clean && make`

Extract the binary
```
docker create --name bluemsx_tmp bluemsx-arm-built
docker cp bluemsx_tmp:/work/bluemsx-pi ./bluemsx-pi-arm
docker rm bluemsx_tmp
```

The resulting `bluemsx-pi-arm` is an ARMv7 binary ready for Raspberry Pi 3/4 with a 32-bit OS.

Known issues:
-------
 - Emulator only works on HDMI0, I need to add logic to make DRM "discover" which HDMI port is in use and enable it. Zero idea how to do this
 - Sometimes the emulator gets upset and decides to disable sound. Check bluemsx.ini for `sound.masterEnable=yes` entry and fix it if changed to `no`
 - Moonsound / MSX-Music / YM2413 sound is silent: those C++ emulators don't compile on the aarch64 toolchain and are stubbed out for now — the cartridges load, but without sound
 - Improvements, improvements and more improvements

Resolved issues:
-------
 - Screen resolution code is odd, opens a 800x600 screen even when the desired configuration is 640x480. Need to figure out what is happening - **FIXED**
 - RPMC power led
 - Slot 2 is now working, tested with 2 cartridges inserted
 - Black screen on 64-bit (aarch64) Raspberry Pi OS: the Moonsound/MSX-Music ROM mapper stubs were declared `void`, but board init does `success &= romMapper...Create(...)`. On ARM64 the empty stubs never write the return register (X0), so the caller ANDed the *first argument* (a string pointer, always even-aligned) into the success flag and got 0 — the machine was never created. Fixed by giving the stubs the proper `int` return, with correct buffer ownership (see `Src/Pi/stubs.c`) - **FIXED**
 - 64-bit build: WiringPi is not available on aarch64, so all GPIO access (cartridge slot bus and the 74HC595 front-panel LEDs) moved to the **bcm2835** lib. The board's 6 front-panel LEDs (PWR, SLT1, SLT2, I/O, HAN, CAPS) now light on both 32-bit and 64-bit — see `Doc/RPMC.md` - **FIXED**
 - 64-bit build errors: `byte` typedef clash in the OpenMSX sound headers (renamed `byte_t`), missing includes and a wrong `pthread_create` callback signature in `PiUdev.c`, unguarded MIDI file I/O in `MidiIO.c` - **FIXED**
 - Keyboard mapping was broken under SDL2: the event handlers were called with the whole `SDL_Event*` instead of the specific union member, so they read unrelated fields. `PiMain.c` now passes `&event->key` / `&event->jbutton` / `&event->jaxis` - **FIXED**
 - Display: `SDL_Init(SDL_INIT_EVERYTHING)` was fighting the raw DRM/GBM/EGL path for the display — now only the needed subsystems are initialized; EGL binds `EGL_OPENGL_ES_API` instead of `EGL_OPENGL_API`; framebuffer creation uses `drmModeAddFB2` with `DRM_FORMAT_XRGB8888` and reports `drmModeSetCrtc` failures instead of ignoring them - **FIXED**
