# The clip files (`.MMR`)

Little endian. A clip is one or more files, `RAWnnnA.MMR`, `B`, ... up to `E`, at most 1.9 GB each. **Read them as one stream: a frame can
begin in one file and end in the next.** The stream is a row of pieces, each with a head of 512 bytes; `total` in the second word is the
distance to the next head.

| Piece | Magic | Head | Then |
| :--- | :--- | :--- | :--- |
| Frame | `CRW1` (`0x31575243`) | `frame_head_t`, `rawlab/camera/queue.h` | four compressed planes at `at[i]` from the head, `size[i]` bytes, gaps between them |
| Sound | `SND1` (`0x31444E53`) | `sound_head_t`, `rawlab/camera/sound.h` | 48 kHz, 16 bits, stereo PCM, about half a second each |

- **Compression:** Canon's lossless one from CR3 photos. `craw_unpack()` in `rawlab/crawunpack.c` (on top of `cr3/`) gives w x h 16-bit values. It has no global state.
- **Frame rate:** `rate / per` (24000/1001, 25/1, ...).
- **Lost frames:** a gap in `frame`. Repeat the frame before, so that picture and sound stay together.
- **Sound against picture:** the sound starts earlier than the first frame, and pieces can be missing (`before` says how many bytes came earlier).
  `rawlab/craw_clip.c` has the working rule: `cut_sound()`, `first_us`.
- **Camera settings** in `state[12]`: word 7 is ISO, word 5 the shutter, the low half of word 6 the aperture. Signed 16 bits, `0x100` = 1/3 stop:
  ISO `0x0F00` = 100; shutter 0 = 1 s, higher is shorter; aperture 0 = f/1.0. Shutter and ISO agree with the camera's scale; the aperture's half is likely, not checked.
  They are the values set in the menu, so with automatic exposure perhaps not the real ones.
- **White balance isn't stored.**

## The picture values

| | 12 bits | 10 bits |
| :--- | :--- | :--- |
| Black | 512 | 128 |
| Highlights end at | 3770 | 942 |
| White level used in the MLV files | 3760 | 940 |

- **RGGB** in all clips, 4K too.
- Linear, dead pixels already filled in, no noise reduction, no black border.
- Adobe's matrix for the M50 fits as it is (XYZ to camera, D65, times 10000: `8532 -701 -1167 / -4095 11879 2508 / -797 2424 7010`). Never checked with a colour chart.
- The 3770 was measured in one clip; whether it is the same at every ISO isn't known.
- Without white balance pictures look green; that is normal.

**Sizes:** Full HD 2000 x 1120 (the whole width of the sensor, 3 x 3 pixels into one); 4K crops 3072 x 1304, 3200 x 1360, 3520 x 1496, 3840 x 1632.
Joining 3 x 3 pixels leaves gaps between the samples, so fine patterns in Full HD can give false colours that no debayer removes.
