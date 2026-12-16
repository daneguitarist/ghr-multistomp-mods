# GHR on the MultiStomp

**GerbilHamsterRecords' own effects, running on a Zoom MS-50G+.**

![A very dusty MS-50G+ on the desk, about to learn some new tricks](images/dusty-pedal.jpg)

This pedal sat on a desk for years, mostly gathering dust. Now it runs seven effects we
wrote ourselves: they sit in the pedal's effect list right next to Zoom's, with their
own names, knobs and pictures, and they chain like any other effect.

None of it replaces the pedal's firmware. The MS Plus pedals load each effect as its
own file, and [Stomphacks](https://github.com/thammer/stomphacks) by Thomas Hammer
(Waveformer) worked out how to build new ones from scratch and install them safely.
This repo is the effects we made with it (source, MIT), and how we went about it.

> **Read this first.** Putting DIY effects on a pedal can brick it for good. The person
> who built the tools lost two pedals working it out. Follow the Stomphacks
> [SAFETY.md](https://github.com/thammer/stomphacks/blob/main/SAFETY.md) exactly. Any DIY
> effect, ours included, can kill a pedal if those rules are ignored.

---

## The effects

![The six effects' pictures on the pedal's screen](images/screens.png)

**PARTY LINE** - your guitar on an old shared country phone line. A narrow, honky band
and carbon-microphone grit; crackle and fizz that follow how hard you play; a line that
fades and dips now and then (it dips, it never swallows a note); and, if you want them,
the neighbors murmuring far off down the line, hushing when you play.
Knobs: LINE, FIZZ, FADE, PARTY, MIX, LEVEL.

**ROT** - every note starts fresh and goes stale the longer you hold it: a rotten copy
of the note (crushed into a few steps, at a low sample rate, dark, with mold) fades in
over the fresh one. Nothing sweeps or whooshes, it just goes bad. The crush is scaled to
the note itself, so a fading chord gets grainier but never chokes into silence. Play a
new chord and it comes back fresh; rest a moment and the shelf restocks.
Knobs: ROT, SHELF, MOLD, TONE, MIX, LEVEL.

**THE LAST HUMAN RECORDING** - the pedal version of our
[VST](https://gerbilhamsterrecords.com). Whatever you play is treated as a recording
recovered from a damaged archive, and you hear three versions at once: the ORIGINAL,
the DAMAGED copy (bands dropping out and drifting back, bit rot crinkle and smear, dull
highs, stretches gone thin), and the RECOVERED one, a restoration that patches what it
can, invents overtones that were never there, and sometimes mistakes good music for
damage. One knob crossfades between them. Now and then the archive gets STUCK on a
moment, which rings on after it lets go, or SKIPS back and replays one, and the recovery
borrows passages from earlier in the archive to fill the damage (the same note, if it
can find one). It keeps three seconds of you in the slot's delay memory for that.
Knobs: XFADE, BLEED, WEAR, TRUST, ROT, RING, TONE, LEVEL, then WIDTH (MONO, or STEREO:
what you play keeps the width of a stereo effect earlier in the chain, and RECOVERED and
DAMAGED stay in the middle).

**SKIPPING STONE** - a Kaos-pad style loop roll. Hold the footswitch: what you just hit
repeats in a really fast stutter that slows down as it goes, like a stone skipping
across water, and lets go when you do. SINK makes the repeats sag, darken and fade as
the stone runs out of steam.
Knobs: TEMPO, FAST, SLOW, DRAG, PATH, SINK, LEVEL, then ON/OFF (it starts on UNLATCH,
hold to skip; LATCH = tap on, tap off).

**BOUNCER** - the first thing in the chain, for a guitar or a synth. INPUT sets how
hard you hit it (cut a hot synth, push a quiet guitar), GRIP is a heavy, smooth, bluesy
compressor that evens everything out, SNAP lets the pick attack in first, then a little
EQ and a soft ceiling so nothing gets past. HUSH is a noise gate, because squeezing
lifts the hiss between notes; 60 sits just above a cheap keyboard's hiss. Leave it on.
Knobs: INPUT, GRIP, LEVEL, SNAP, BLEND, LOW, HIGH, HUSH.

**THE DOOR** - hearing the band from outside the club. Put it after BOUNCER and stomp
it: the door swings shut, the highs go, the bass still comes through the wall, a loose
door buzzes in its frame on the big low notes, and a thin hiss of the room gets out
through the gap underneath. Stomp it again and the door's flung open. Works after
anything: a synth, a drum machine, THE LAST HUMAN RECORDING.
Knobs: DOOR, CLOSE, THUMP, LEVEL, HINGE, LEAK, HUSH, then ON/OFF (UNLATCH = the door's
shut only while you hold the switch).

**DUSTBOWL** - a beat-up resonator guitar that's been out in the desert, played by
whatever you play. Six strings ring along with you at their own pitches (open G, open D,
D minor, standard or DADGAD); every note you hit strums them like a harp, harder the
harder you play, and the cone and the brass body ring under them. DUST makes it all hang
in the air, then sing on forever, then warble, and only at the very top a loose biscuit
and crackling sand. FRET slides the bar both ways, from an octave below the open strings
to an octave above: slide to the key you're playing in and it blooms. GORGE is the canyon
it all echoes off. Ported from our Organelle M patch; it keeps its strings and its canyon
in the slot's delay memory.
Knobs: MIX, FRET, RING, RUST, TUNE, DUST, GORGE, LEVEL, then WIDTH (MONO, or STEREO: the
low three strings lean left, the high three lean right).

All seven are click-free on bypass and knob moves. PARTY LINE, ROT, BOUNCER and THE DOOR
are mono (both outputs carry the same signal). SKIPPING STONE is stereo: a stereo effect
before it keeps its width. THE LAST HUMAN RECORDING and DUSTBOWL have a WIDTH switch at
the end, MONO by default. A guitar going straight in sounds the same either way, except
in DUSTBOWL's STEREO, which spreads its strings. They stack: SKIPPING STONE and THE LAST
HUMAN RECORDING run together in one patch with room to spare.

| Effect | File | ID | DSP load (of 270) |
|---|---|---|---|
| PARTY LINE | GHPARTY.ZD2 | 0x0700A040 | 30 |
| ROT | GHROT.ZD2 | 0x0700A041 | 20 |
| THE LAST HUMAN RECORDING | GHLHR.ZD2 | 0x0700A042 | 50 |
| SKIPPING STONE | GHSKIP.ZD2 | 0x0700A043 | 24 |
| BOUNCER | GHBOUNCE.ZD2 | 0x0700A044 | 16 |
| THE DOOR | GHDOOR.ZD2 | 0x0700A045 | 16 |
| DUSTBOWL | GHDUST.ZD2 | 0x0700A046 | 80 |

The IDs are GHR's own range from Stomphacks (low16 0xA040-0xA07F, filename prefix GH,
author `daneguitarist`), so they won't collide with anyone else's effects.

**Tested on:** one MS-50G+, firmware 1.10. Every effect, built from the source here, has
been installed, read back off the pedal and compared byte for byte, played, and
uninstalled again (December 2026). We don't own the other MS Plus pedals, so we haven't
tried them there.

---

## Get them

**Build them yourself.** Everything you need is here and in Stomphacks:

1. Set up [Stomphacks](https://github.com/thammer/stomphacks) as its README says
   (Python, TI's free C6000 code generation tools 8.5.0.LTS, and on Windows, Git for
   Windows for the build script).
2. Copy one of our folders from `effects/` into Stomphacks' `effects/` folder.
3. Build it: `python tools/zd2_make_effect.py effects/<folder>/manifest.json`. You get
   the `.ZD2` file and a `REPORT.md` that checks everything about it. (DUSTBOWL is our
   biggest: its code is about 27.7 KB, over the 24 KB big-kernel budget in
   `zd2_make_effect.py`. We build it with that budget raised to 26 KB, which still keeps
   the code below the audio function at 0x7800.)
4. Install it with `tools-pedal/pedal_diy.py`, exactly as
   [SAFETY.md](https://github.com/thammer/stomphacks/blob/main/SAFETY.md) describes: a
   dry run first, autosave off, try it in the current patch only, never save while
   you're testing.

**Install from your browser: coming.** Thomas has offered to build our effects for the
whole MS Plus family and host them on [sym.bios.is](https://sym.bios.is), so you can
install them straight from a browser. We'll link it here when it's up.

They're free. If they end up in your music and you want to say thanks:
[ko-fi.com/gerbilhamsterrecords](https://ko-fi.com/gerbilhamsterrecords). Never expected.

---

## How we did it

We went slowly, one step at a time, and never moved on until the step before was proven.
Every step that touched the pedal wrote a log, and every upload was read back off the
pedal and compared byte for byte.

0. **Tools on the PC.** Python, the Stomphacks repo, TI's free C6000 code generation
   tools 8.5.0.LTS (the standalone "C6000-CGT" installer, not the whole Code Composer
   Studio), and Git for Windows for the build script.
1. **Look only.** Find the pedal and ask it what it is (ours: MS Plus family, firmware
   1.10). Don't update the firmware while you're doing this.
2. **Autosave off**, confirmed by the pedal's own answer. With autosave off, an effect
   you're trying can never end up saved into a patch by accident.
3. **A full backup** of the pedal: every file and every patch. (Keep it to yourself: it
   contains Zoom's own effects, which are theirs, not ours to share.)
4. **Build the Stomphacks test effect** (DIY GAIN, one volume knob) and run the
   installer's self-test and a dry run, all on the PC.
5. **The first write:** upload the test effect, read it back, delete it again, without
   touching the pedal's effect list.
6. **Install DIY GAIN for real** and check the pedal's copy byte for byte. Try it in the
   current patch. Never save. Take it out with DELETE.
7. **Uninstall it** and ask the pedal for it once more to be sure it's gone.

Then the same build, install, play and uninstall loop for each of our effects. Test
effects come off the pedal at the end of every session until you trust them.

The rules that kept the pedal alive:

* Autosave off, always.
* Never save a patch that has an untrusted effect in it. If anything sounds wrong,
  turning the pedal off and on brings back the last saved patch, which never had it.
* If a transfer ever gets stuck, **do not unplug or power off the pedal.** Leave it on.
* Only one program talks to the pedal at a time (close Zoom Guitar Lab and browser tabs).
* Take your effects out of the current patch before installing or uninstalling anything.

## What we added

* **`tools/sim/`** - a simulated pedal. It runs a kernel exactly the way the firmware
  calls it (16-sample blocks, the knob table, the bypass ramp, chain-edit re-inits, and
  a slot's delay memory), and it torture-tests it before it goes near hardware: 200,000
  calls on garbage (the effect browser runs effects before they're set up), millions of
  blocks of slammed knobs and corrupted memory. Every one of our effects passed it
  before its first install. It renders audio too, so you can hear an effect before it's
  on the pedal.
* **`tools/mz_dspload.py`** - lists the processing load every effect in *your own* pedal
  backup declares, so a new effect can declare an honest number. (The pedal trusts that
  number completely and never measures.)
* A fix for building from a folder with spaces in its path (any Windows user folder
  with a space, for a start). It's part of Stomphacks itself now
  ([#9](https://github.com/thammer/stomphacks/pull/9)).

## What the pedal allows (as far as we know)

* 44.1 kHz, float32, 16 samples per call, the kernel processes the bus in place.
* 188 bytes of working memory per effect, plus the slot's delay memory (SKIPPING STONE,
  THE LAST HUMAN RECORDING and DUSTBOWL use it, following Stomphacks' rules).
* No calls, no divides, no math library: everything is multiplies, adds and small
  approximations.
* Every kernel must check that it has been set up, and write silence if not, and clamp
  its output. Both rules come from real crashed pedals.
* **What an effect leaves in the delay memory, the next one may read.** The pedal doesn't
  clear a slot's delay memory between effects, and the stock delays and reverbs read it
  as audio without checking. So every word an effect leaves there should read as an
  ordinary float: samples stored as floats (two 16-bit samples in one word can read as
  NaN), no all-ones markers, no raw random-number state, nothing huge. Thomas Hammer
  found this one ([#8](https://github.com/thammer/stomphacks/issues/8)); `tools/sim`
  checks for it with `MEMSCAN`.
* **An effect that's switched off isn't run at all** (on our MS-50G+, firmware 1.10;
  Thomas measured the opposite on an MS-70CDR+ with firmware 1.20, so it may depend on
  the pedal or the firmware). We found this out with BOUNCER's first version, which tried
  to keep squeezing while its footswitch worked a door: on our MS-50G+, off means
  skipped. So the footswitch is on/off (or hold, with UNLATCH), and the door became its
  own effect.
* The screen is a 160 x 128 black-and-white LCD with a backlight colour picked by the
  effect's category. An effect's picture is 1-bit, 102 x 128 and 72 x 97 pixels:
  enough for real pixel art.
* Knob names show 5 letters (more only when selected).

## Credits

* [Stomphacks](https://github.com/thammer/stomphacks) by Thomas Hammer (Waveformer), MIT:
  the clean-room build pipeline, the safe installer and the documentation everything
  here stands on.
* [zoom-zt2](https://github.com/mungewell/zoom-zt2) by mungewell, MIT: talking to Zoom
  pedals over USB-MIDI, and the ZD2/ZIC file handling.
* The effects, pictures and simulator here: GerbilHamsterRecords, MIT (see `LICENSE`).

No Zoom code, files or readbacks are in this repo. Zoom and MultiStomp are Zoom
Corporation's trademarks; this project has nothing to do with them.

*GerbilHamsterRecords - Manhattan, Kansas - [gerbilhamsterrecords.com](https://gerbilhamsterrecords.com)*
