# HAM6 optimiser: an experiment

Branch `experiment/ham6-optimizer` (on top of `feature/hires-multicolor`). Not meant to be merged as it is: it
answers the question *can the hires method "Optimised" be used for HAM6 too, and does it make sense?* The code
is a prototype; HAM6 output is unchanged unless `--ham6-optimize N` is given.

## What it does

`aic/ham6_optimizer.hpp` runs the direct binary search of the hires optimiser (`hires_optimizer.hpp`) on a HAM6
frame after the encoder has made it. It minimises the same J = blurred error + detail x plain error, with the
same kernel, the same scaling by importance and the same `blur`/`detail` meaning (the blur is given in hires
pixels, a HAM6 pixel is twice as wide, see `ConversionOptions::ham6_blur_sigma`).

What differs from hires: a HAM6 pixel has no colour of its own. A Modify code keeps two channels of the pixel to
its left, so changing one code changes every pixel to its right until the chain meets the old one. A step is
therefore "one code changes, the pixels after it are decoded again" (the change ends where the decoded colour
is the old one; J is worked out exactly over the whole run). Two kinds of step:

* **plain**: one pixel takes another of its 64 codes (16 at the start of a line);
* **repair**: as plain, and the code of the next pixel is chosen anew as well, for the best few plain candidates.

The palette is the encoder's. An optional step (`--ham6-palette 1`) moves palette entries by one step per
channel while J goes down: it found nothing (0 changes on two pictures; a deliberately shifted entry was put
right, so the step works, but the encoder's palette is already a local optimum of J).

Options (experimental, CLI): `--ham6-optimize N` (sweeps, 0 = off), `--ham6-blur B`, `--ham6-detail D`,
`--ham6-repair K` (repair candidates, 0 = plain only), `--ham6-palette 0|1`. `RENDERHAM_DEBUG_OPT=1` prints J
before and after. `tests/test_ham6_optimizer.cpp` checks that the incremental books equal J worked out anew
(and fails if the chain pixels are not booked), the format (6-bit codes, a Select at the start of a line),
determinism, and that the pipeline option is off by default.

## Measurements

`bergsee`, `coupe`, `kugeln` of Amiga_OCS_tests (`vorlagen/`), 320x256, mean of the three pictures. Errors as in
the status line (mean OKLab error; "blurred" = error after a fixed blur of sigma 1.5 pixels; SSIM). Floyd-Steinberg
is the HAM6 default (strength 100 %, no lookahead). Optimiser: 2 sweeps, 2 repair candidates.

| setting | mean error | blurred | SSIM | time (s) |
|---|---|---|---|---|
| FS 100 % (default) | 0.02121 | 0.00155 | 0.8923 | 0.2 |
| FS 100 % + lookahead 3 | 0.02027 | 0.00143 | 0.8974 | 0.8 |
| FS 50 % + lookahead 3 | 0.01749 | 0.00426 | 0.9368 | 0.8 |
| FS 0 % (no dither) | 0.01673 | 0.00881 | 0.9679 | 0.2 |
| FS 0 % + lookahead 3 | 0.01623 | 0.00821 | 0.9702 | 0.8 |
| optimiser, blur 0.5, detail 2 (sharp) | 0.01637 | 0.00802 | 0.9683 | 1.0 |
| optimiser, blur 1.0, detail 2 | 0.01732 | 0.00466 | 0.9407 | 1.0 |
| optimiser, blur 1.0, detail 0.2 | 0.01928 | 0.00260 | 0.9112 | 1.0 |
| optimiser, blur 1.5, detail 0.6 | 0.02015 | 0.00160 | 0.9003 | 1.0 |
| optimiser, blur 2.0, detail 0.6 | 0.02068 | 0.00119 | 0.8952 | 1.0 |
| optimiser, blur 3.0, detail 0.2 | 0.02185 | 0.00103 | 0.8868 | 1.0 |

(All 25 settings per picture were measured; the rest lie between these rows. Time: one picture on one core.)

What the numbers say:

* Against the HAM6 default (FS, no lookahead), two of the 15 optimiser settings (blur 2.0 and 3.0 with detail 0.6)
  are better on all three figures on all three pictures; the others trade one figure against another, like the
  strength slider does (blur 1.5, detail 0.6: mean error 0.02015, blurred 0.00160; FS 100 %: 0.02121 and 0.00155;
  lookahead 3 improves on the default as well: 0.02027 and 0.00143).
* Against **FS with lookahead 3** it is on the same curve: none of the 15 optimiser settings beats any of the five
  FS + lookahead 3 settings on all three figures (on all three pictures), and one (blur 1.0, detail 0.2) is beaten
  by FS 75 % + lookahead 3 on all three. At the sharp end its mean error is within 1 % of "no dither + lookahead 3"
  (0.01637 against 0.01623).
* It does not take less time than lookahead 3 (about 1 s against 0.8 s at 320x256). The repair step is what costs
  time: plain steps alone take 0.4 s and give 87 % of the mean-error reduction the repair gives over the encoder's
  frame (bergsee 0.02260, plain 0.01862, with repair 0.01805; SSIM 0.957 against 0.962, after 3 sweeps). More than
  2 sweeps or more than 2 repair candidates change the mean error by less than 0.5 % (16 instead of 6 candidates: by 0.02 %).
* Where it starts (no dither or FS) hardly matters (mean error within 0.4 % on the three pictures).
* Interlaced 320x512 (bergsee): FS 0.01130 / 0.00088 / 0.9678, lookahead 3 0.01053 / 0.00080 / 0.9709, optimiser
  (blur 1.0, detail 0.6) 0.01068 / 0.00086 / 0.9705: the same picture.
* On the screen the sharp setting removes the dither noise and shows banding in smooth gradients (the bonnet of
  `coupe`); blur 1.0 / detail 0.3 keeps a fine grain and no bands. FS at 100 % is the grainiest. That is a
  matter of taste and was looked at on 4x crops of two pictures only.

## Compared with hires (partly a guess)

In hires the optimiser took the mean error of `bergsee` from 0.0291 (FS, no optimiser) to 0.0224, but 0.0228 was
already reached with no dithering at all: its sharp look is close to "no dither" there too, as here (HAM6: 0.01673
without dither, 0.01637 optimised). The whole fronts of the classic hires ditherers against the optimiser were not
measured. What HAM6 has that hires has not is the lookahead: the encoder already looks at the 64 reachable colours
of each pixel and, with a lookahead, at the Modify chain behind it, and together with the strength slider it
reaches about the points of the optimiser's front. Whether the lookahead is the reason was not tested.

## Not tried

* Steps that re-encode a longer stretch (more than the next pixel) to meet the old chain; the repair step
  converges at 2 candidates, which suggests little is left in that direction.
* Vertical structure: a HAM6 code only sees its left neighbour; the optimiser's J couples the rows, the moves do not.
* Other pictures, other resolutions than the two above, a viewer other than the status-line metrics.

## Verdict

As a method next to the ditherers it would be a second way to reach the same results as Floyd-Steinberg with
lookahead, with more code (about 350 lines) and no gain in quality or time. The look slider would give the same
choice as the strength slider. HAM6 is better left as it is; "Optimised" stays a hires method.
