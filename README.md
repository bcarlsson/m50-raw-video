# RAW video on the Canon EOS M50

A [Magic Lantern](https://github.com/reticulatedpines/magiclantern_simplified) module that records lossless compressed RAW video with sound on a
Canon EOS M50 (Mark I, firmware 1.1.0), and a tool that turns the clips into MLV and WAV.

> [!WARNING]
> **Experimental. Use it at your own risk.** This is a private hobby project, not a product, and it isn't supported or regularly updated.
> It comes without any warranty, and the author takes no responsibility for damage to your camera or card, lost recordings or anything
> else that comes from using it (see sections 11 and 12 of the [license](LICENSE)).
>
> The module calls functions inside Canon's firmware and changes some of its tables in memory. It can crash the camera; then take out the
> battery. It doesn't write to the camera's flash or stored settings, and it only starts if the parts of the firmware it uses are exactly the
> ones it was made for. Use a card whose contents you can lose.

## What it records

| | |
| :--- | :--- |
| Full HD, 2000 x 1120 | 23.98p and 25p, 12 or 10 bits: the best tested. 4072 frames in three clips at 25p with 12 bits, none lost |
| Full HD, 50p | 10 bits, or 12 bits with 840 lines. Less tested; a few frames can get lost |
| 4K, 1:1 pixels, about 2.35:1 | 3072, 3200, 3520 or 3840 wide, 10 bits. 3200 x 1360 at 25p ran for 60 s without a loss; detailed scenes and wider pictures can be too much for the card |
| Compression | Canon's own CR3 encoder, without loss: about half the size |
| Sound | 48 kHz, 16 bits, stereo |
| Length | Up to 2 minutes in Full HD, 1 minute in 4K |

All of it was measured on one camera. At 59.94p the camera gives only 29.97 unless the shutter is 1/60 s or faster, and no RAW clip was tried there.
White balance isn't stored in the clips.

**Focus dots:** RAW video from some older Canon cameras, the EOS M among them, has dots from the sensor's focus pixels that must be removed afterwards.
We found none in the M50's clips, in Full HD or 4K, so no focus pixel map is needed.

**Autofocus** keeps working while a clip is recorded: it is left to Canon, the module doesn't change it. Canon itself uses Dual Pixel AF in
Full HD, but only the slower contrast AF in 4K.

## Using it

**INFO** chooses the format, **M.Fn** starts and stops. The screen shows the time and how many frames were lost. While a clip is recorded, don't use
the red button or the mode dial. Clips are called `RAW001A.MMR`, `B` and so on; [docs/CLIP_FORMAT.md](docs/CLIP_FORMAT.md) describes them.

[M50 Rushes](https://github.com/bcarlsson/m50-rushes) plays and develops them. Or, on Linux with gcc and make:

```bash
make -C rawlab
rawlab/build/craw_clip RAW001?.MMR                               # check a clip
rawlab/build/craw_clip -m RAW001.MLV -w RAW001.WAV RAW001?.MMR   # make an MLV file and a WAV file
```

The MLV files were read back with ffmpeg; MLV App wasn't tried.

## Building the module

There is no ready-made build: this is for people who know their way around Magic Lantern on cameras in development.

You need Linux on x86-64 with `git`, `curl`, `gcc`, `make`, `zip`, and Python 3 with `docutils` (without it Magic Lantern's build stops half way).
From the top folder of this repo:

```bash
./scripts/fetch-magiclantern.sh      # Magic Lantern's source, a fixed commit, into upstream/
./scripts/fetch-arm-toolchain.sh     # Arm GNU Toolchain 13.3.rel1, into tools/
make -C upstream/magiclantern_simplified/platform/M50.110 ARM_BINPATH="$PWD/tools/arm-gnu-toolchain/bin"
make -C rawlab camera
```

The last one ends with `[PASS] all 37 external symbols satisfied` and makes `rawlab/build/rawlab.mo`.

**The card.** The camera must have firmware 1.1.0 and already be set up to start Magic Lantern from a card; that isn't covered here.

1. Unpack `upstream/magiclantern_simplified/platform/M50.110/build/magiclantern.zip` onto the card. The module and this `autoexec.bin` belong together.
2. Copy `rawlab.mo` to `ML/modules/`.
3. Make an empty file `ML/SETTINGS/rawlab.en`, which switches the module on. Leave other modules off.
4. In video mode, Full HD or 4K, wait a few seconds: the format shows up on the screen, for example `25 12BIT 1120 - M.FN`.

**If something is wrong**, look in `ML/RAWLAB.LOG` on the card. `ROM differs: stop` means another firmware. After a clip that didn't end properly the screen says
`LAST RUN DID NOT FINISH`, and the module does nothing until you delete `ML/RAWLAB.TRY`.

**Changing it.** Run the tests first: `make -C cr3 test && make -C rawlab test`. With a dump of your own camera's ROM as `roms/M50_110_ROM0.BIN` they also check
the addresses. The Canon code and tables it relies on are compared with checksums first (the `*_rom_ok()` functions): keep it that way. Another camera or firmware version needs all of
them found again. After a change, record a clip and let `craw_clip` check it: it should say `0 missing, 0 wrong`.

## How it works

1. In live view Canon always makes a 12-bit RAW picture, before noise reduction.
2. In Full HD the module makes Canon rotate those pictures over three buffers instead of one, so each frame stays whole long enough. In 4K each
   frame is compressed where it lies, before the next one overwrites it.
3. Each frame goes through Canon's CR3 encoder, by way of Canon's own driver.
4. The result waits in a buffer that Canon doesn't use at that time, and a second task writes it to the card.

| | |
| :--- | :--- |
| `rawlab/camera/` | The camera module |
| `rawlab/` | `craw_clip`, for the computer, and tests |
| `cr3/` | Decoder for Canon's lossless CR3 compression, in plain C99 without dependencies |

## Thanks

- The [Magic Lantern](https://www.magiclantern.fm) developers, whose M50 port this runs on.
- **Bilal Fakhouri**, who had RAW video on the M50 first ([`M50_rawvideo`](https://github.com/bilalfakhouri/magiclantern_simplified/commits/M50_rawvideo)),
  and found how to record sound through Canon's `SoundDev`, which `rawlab/camera/sound.c` builds on.
- **LibRaw** and Alexey Danilchenko, whose CRX decoder `cr3/` is translated from.

Written with an AI agent (Claude Code); every test on the camera was run by its owner.

## License

GPL-2.0 ([LICENSE](LICENSE)), as Magic Lantern. `cr3/` and `rawlab/crawunpack.*` may also be used under any later version of the GPL.

Not affiliated with or endorsed by Canon or Magic Lantern. "Canon" and "EOS" are trademarks of Canon Inc.
