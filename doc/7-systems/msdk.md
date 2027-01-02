# MSDK file format (`.msdk`)

a song for the [MegaSampleDK](https://github.com/MegaSampleDK/MegaSampleDK) driver (Sega Mega Drive/Genesis): 5 FM channels, PSG and sample/wavetable channels, kept apart: 5 on the DAC (up to 8 in old projects) and 3 on the PSG square channels.

samples on the PSG sound better than on the DAC, where all channels share 8 bits and one rate. use the PSG ones for melodies, and the DAC ones for drums and percussion. made by Registro Gamer; free to use.

the FM and PSG are chip writes per tick. each sample channel is a list of orders (which sound, at which rate and volume, when to stop). the samples are the original ones: whoever plays the file resamples (with a filter), mixes and rounds the mix to 8 bits for the DAC.

the file is gzip-compressed (the inside starts with `MSDK`). all numbers are little-endian.

```
size | description
-----|------------------------------------
  4  | "MSDK"
  2  | version. 1: 8 channels at 13317Hz, no samples on the PSG. 2: with the three things marked (v2) below
  2  | flags. bit 0: loops. bit 1: each sample channel is rounded to 8 bits before mixing (like the ROM). bit 2 (v2): the DAC runs at YM2612 clock / 432 (17756Hz). bit 3 (v2): the DAC runs at YM2612 clock / 288 (26633Hz). bits 8 to 11 (v2): number of sample channels on the DAC (0 is 8)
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

**music data**. `v` is the sample channel (0 to 7: DAC; 8 to 11 (v2): PSG channels 1 to 4), `n` is a count minus one:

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

on the PSG channels (v2), the volume is 0 to 15 (2dB per step). add 16, 32 or 48 to it when the channel plays the first, second or third part of a sample shared by the three square channels. each sample value becomes the nearest of the 16 volume levels, and the square channel stays at period 1.
samples on PSG channel 4 (noise) only sound in emulators and players: the console stays silent.

unless flag bit 2 or 3 is set, samples on the DAC are played at YM2612 clock / 576 (13317Hz). the DAC enable and DAC data registers are never in the FM writes.
