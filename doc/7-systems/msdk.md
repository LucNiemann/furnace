# MSDK file format (`.msdk`)

a song for the [MegaSampleDK](https://github.com/MegaSampleDK/MegaSampleDK) driver (Sega Mega Drive/Genesis): 5 FM channels, PSG and 8 sample/wavetable channels, kept apart. made by Registro Gamer; free to use.

the FM and PSG are chip writes per tick. each sample channel is a list of orders (which sound, at which rate and volume, when to stop). the samples are the original ones: whoever plays the file resamples (with a filter), mixes and rounds the mix to 8 bits for the DAC.

the file is gzip-compressed (the inside starts with `MSDK`). all numbers are little-endian.

```
size | description
-----|------------------------------------
  4  | "MSDK"
  2  | version (1)
  2  | flags. bit 0: loops. bit 1: each sample channel is rounded to 8 bits before mixing (like the ROM)
  4  | YM2612 clock
  4  | PSG clock (0: no PSG)
  4  | ticks per second * 65536
  4  | number of ticks
  4  | loop tick
  4  | loop position, inside the music data
  4f | sample mix level (1.0 = full)
  4f | master volume
  4f | YM2612 volume
  4f | PSG volume
  4  | position of the texts
  4  | position of the sounds
  4  | position of the music data
  4  | number of sounds
```

**texts**: title, author, album and notes. UTF-8, each one ends in a zero.

**sounds**, one after the other (each starts at a multiple of 4):

```
  1  | type. 0: signed 8-bit sample. 1: wavetable (unsigned 8-bit). 2: signed 16-bit sample
  1  | bit 0: loops
  2  | reserved
  4  | length
  4  | loop start
  4  | loop end
 ??? | data
```

**music data**. `v` is the sample channel (0 to 7), `n` is a count minus one:

```
00                          | end of tick
01 nn                       | nn+1 empty ticks
1n ...                      | n+1 PSG writes
2n rr vv ...                | n+1 YM2612 writes, first port (register, value)
3n rr vv ...                | n+1 YM2612 writes, second port
4v ss ss rr rr rr rr vv     | play sound s at rate r (Hz) and volume v (0 to 127, 0.75dB per step, 0 is silence)
5v (as 4v) pp pp pp pp dd   | same, starting at position p. d=1: backwards
6v rr rr rr rr              | change the rate
7v vv                       | change the volume
8v                          | stop
9v ss ss                    | change the wavetable, keeping the position
FF                          | end of the song (go back to the loop position, if it loops)
```

the driver plays samples at YM2612 clock / 576 (13317Hz). the DAC enable and DAC data registers are never in the FM writes.
