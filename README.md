# Cuttlefish

*Cuttlefish was called Stacks.* A host still identifies the plug-in by the same
codes, so projects made with Stacks open with Cuttlefish, and the first time a
copy runs it renames the folders Stacks kept (`~/Music/Stacks Patches`,
`~/Library/Application Support/Stacks`) to the new name with everything in them
(`Source/Product.h`; `StacksUiKit --rename-check`). The build's own names (the
CMake target, `StacksTests`, `StacksUiKit`, the `stacks` namespace) still carry
the old one.


A hybrid wavetable/FM synthesizer for Logic Pro (AU), VST3 hosts and
standalone, with an on-board AI lab: it proposes patches, you pick what you
like, and it breeds the next generation from your picks.

## Requirements (macOS, Apple silicon)

- Xcode 26 (installed; the command line tools alone also work)
- JUCE 8 at `/Applications/JUCE` (installed)
- CMake ≥ 3.22 and Ninja: `brew install cmake ninja`
- Internet on first configure: CMake fetches llama.cpp (pinned release) automatically

Windows (VST3 + Standalone, CPU-only AI) builds with Visual Studio 2022 through the same
CMake project; JUCE is fetched when `/Applications/JUCE` is absent. The GitHub Actions
workflow in `.github/workflows/build.yml` builds both platforms and runs the tests. The
Windows build is not yet tested on real hardware.

**Pro Tools (AAX).** Avid only hands the AAX SDK to registered developers
(developer.avid.com). Once you have it: configure with
`-DSTACKS_AAX_SDK_PATH=/path/to/aax-sdk` and the AAX format builds alongside the
others. Pro Tools release builds additionally need PACE/iLok signing through
Avid; unsigned AAX only loads in the Pro Tools Developer build.

## Build

```bash
cmake -S . -B build.nosync -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build.nosync
```

The build directory ends in `.nosync` so iCloud Drive leaves it alone.
Every build copies the plug-in into `~/Library/Audio/Plug-Ins/Components`
(AU) and `~/Library/Audio/Plug-Ins/VST3`.

## Trying it

- Standalone: `build.nosync/Stacks_artefacts/Release/Standalone/Cuttlefish.app`
- Logic Pro: Software Instrument track → Instrument slot → AU Instruments →
  Hoffman Audio → Cuttlefish. If it is missing, Logic Pro → Settings →
  Plug-in Manager → select Cuttlefish → *Reset & Rescan Selection*, or restart Logic.

## Two screens, one sound

The header switches between **Simple** and **Advanced**. Both edit the sound
that is playing; they differ in how much of it they show.

**Simple** is the whole instrument at the level of "what kind of sound do you
want", for someone who has never seen a synthesizer (`Source/HomeView.*`). It
took the place of the old Home screen and of the page of macro knobs:

- *Left, Your sounds:* only the sounds you kept, newest first. One click
  plays one. **Keep this sound** puts the playing sound at the top, as a file
  in the library's `My Sounds` folder; an unchanged sound is not kept twice (a
  Freeze, a drawn LFO shape, the step lane and a new sample count as changes,
  like a knob). **Browse built-in sounds** at the bottom swaps the list for the
  sounds that come with Cuttlefish, under a heading per kind, with buttons
  (All, Pad, Keys, Bass, Lead, Pluck, Bell, Texture) to show one kind; **Back
  to your sounds** returns. The two are never mixed.
- A kind tile in step 1 opens a short menu: five new sounds of that kind from
  scratch, or grow five from one of your sounds or one of the built-in ones of
  that kind.
- *Middle, how a sound is made, as three numbered steps down a line:* **1**
  pick a kind (Pad, Keys, Bass, Lead, Pluck, Bell, Texture); **2** five new
  sounds grow as the family tree, click a block to hear it; **3** **Grow five
  more like this**, as different as *A little / Some / A lot* says (the same
  button stops a batch that is growing).
- *Right, Make it yours:* six big dials that mean the same on every sound
  (**Bright**, **Movement** and **Grit** are the macros; **Reverb**, **Delay**
  and **Volume** are the real mixes and the master level), **Pluck** and
  **Pad** (one click reshapes the envelopes: a quick start and a short ring, or
  a slow start, held, with a long tail; one undo step), and **Life** with its
  level, its **Speed** and **Freeze**. *Show every knob* opens Advanced.

Nothing on it mentions models, prompts, envelopes or filters. How other
instruments do this was looked at first: Arturia's Pigments Play view and
Analog Lab (the same four macros on every preset, plus delay and reverb),
Synplant (a seed, branches, replant the one you like; the detail on another
page) and Spitfire LABS (two sliders and one knob).
`StacksUiKit --simple-check` works the screen as a player would.

**Advanced** is every knob. Controls sit in fixed rows that follow the signal
path, each row captioned and colour-coded (knob color = row). **ALL** shows
every row at once, scaled to fit, and **Sections** hides the ones not needed;
the rest grow to fill the panel. The six macros (Brightness, Movement, Grit,
Space, Width, Length, each wired per patch by the model or by sensible
defaults) are sources like any other: pick one under MORE in the modulators
and its knob sits beside what it is wired to.

1. **SOUND** — Osc A, B and C (morphing wavetables, importable "User 1-4"
   tables via each oscillator's Shape cell, and **Custom**: a table the AI or
   the random breeder designed for this patch), each with a **Warp** (Sync,
   Bend, PWM, Mirror, Fold, Quantize; the Shape cell shows the warped wave),
   Mix (sub, noise, FM B→A). Wide rows wrap onto two lines.
2. **SAMPLE** — a sample oscillator: click the display to load a file (wav,
   aiff, flac, mp3; copied into `~/Music/Cuttlefish Patches/Samples` and saved
   with the patch; a different file that has the same name as one already
   there goes in beside it as `name(2)`, so sounds saved earlier keep the audio
   they were made with; the same goes for imported wavetables). **Pitched**
   plays it at the note (root C3, loop or once,
   from **Start**); **Granular** sows short Hann-windowed grains around Start
   with Grain Size, Grain Rate, Spray, random pitch and stereo spread. Start is
   a modulation target, so an LFO scans the file. The AI never touches it.
3. **FILTER** — ladder filter (LP/HP/BP, 12 or 24 dB) plus Notch, Comb and
   Formant modes, a **second filter** with Routing (Series, Parallel, or Split:
   A, sub and noise through 1, B and C through 2), its envelope, the amp
   envelope. The response display draws the combined curve. **Character**: a
   filter Model (Clean, Warm, Diode, Smooth), analog Drift (per-voice pitch and
   filter wander), Warmth (saturation before the filter) and per-note envelope
   variation.
4. **MODULATORS** — LFO 1-4 with drawable shapes, the Mod Env, Assign, Voice
   (unison up to 16 voices with **Uni Morph** spreading the copies across the
   table, glide, Bend Range under *more*) and the **Arp** (up/down/up-down/random/as-played, synced
   rates, octaves, gate, swing). See *Modulators* below.
5. **EFFECTS** — oversampled distortion (soft, hard, tube, fold, crush), a
   three-band EQ, a compressor, chorus/ensemble/flanger/dimension, **Hyper** (a
   cloud of detuned moving copies for width), **Tape** (wow, flutter,
   saturation, hiss), delay and a reverb with Room, Plate, Hall, Shimmer and
   **Lush** types. Drag a card by its title strip to change the signal flow;
   the circle at the start of each card's title (and the switch on the link into it) takes that effect in or out of the chain. The
   order and switches are saved with the sound and with the project.
6. **SPACE** — effects. Core knobs on the panel, the rest behind each
   section's **more** button:
   - *Chorus*: Chorus / Ensemble (string machine) / Flanger / Dimension modes;
     more: voices, feedback, stereo spread, tone.
   - *Delay*: Stereo / Ping-Pong / Tape modes, tempo sync (1/16 … 1/2, dotted,
     triplet) or free time; more: tone and high-pass in the feedback path, tape
     wow, stereo width.
   - *Reverb*: Dattorro-style plate tank with Room / Plate / Hall / Shimmer
     types; more: pre-delay, low cut, high cut, tail modulation, octave-up
     shimmer amount, width.

Knobs that a modulator drives show a ring in the modulator's color and a live
marker that follows the most recently played note, so you can see an LFO
moving a parameter while you hold a key.

The header shows the output as a waveform and a spectrum. The FILTER row draws
the filter's response curve and both envelopes, live. A help line under the
rows names the control under the mouse and says in plain words what it does;
with nothing under the mouse it describes the current screen. Every control
also has a tooltip.

Undo and redo (the arrows in the header, Cmd+Z and Shift+Cmd+Z) step through
whole sounds: every load, leaf drag and knob gesture leaves a snapshot, and so
does a stroke in an LFO display or in the step lane, a Freeze, and an imported
sample or wavetable. After an undo the block marked as playing in the tree is
the one whose sound is loaded again.

Right-click any knob for what modulates it, whether Life may move it, **Type
a value...** (in the units a person types: `1.2k`, `300ms`, `0,5`, `50%`) and
**Reset**.

Every generated patch (random or AI) passes a tuning guard: oscillator A only at
octaves, an audible oscillator B only at octaves, an audible oscillator C at
octaves or fifths, fine detune and pitch modulation capped, so nothing comes
out of key with what you play. A sound grown from another keeps its parent's
filter design, but the filter rules that every new sound gets
(`guardFilters`) are applied to it when its parent passes them: a child does
not arrive by accident at a filter that leaves nothing to hear.

## Modulators

The MODULATORS row has tabs for LFO 1-4, the Mod Env and the performance
sources (velocity, key, mod wheel, aftertouch, per-note random). Each LFO has a
display you can draw in (click adds a point, drag moves, double-click removes;
right-click resets), shape presets, rate or tempo sync, phase, and Free /
Note (retrigger) mode. To route a modulator: press **Assign >**, then click any
knob - including effect knobs. The knob shows a ring in the modulator's color;
the modulator's tab lists its targets with depth sliders and an × to remove.
"Pitch / Amp / Pan" adds the targets that aren't knobs. You can also drag a
modulator's tab straight onto a knob (the knobs inside the MODULATORS row
included: an LFO's Rate, the Mod Env's times; the MORE tab connects the source
it is showing), and drag a knob's ring up or down to change that connection's
depth. A connection to an LFO's Rate speeds it up or slows it down in Free and
in Note mode alike.

**Audition previews.** Clicking a patch anywhere (a library row, a leaf, a
card, the seed) plays a short phrase that suits it: a low note for a bass, a
chord for a pad, a triad for keys and bells. Browsing needs no keyboard. The
**Play** button in the Library header turns it off.

**Sequencer.** The SEQ tab in MODULATORS is a 16-step lane you draw, synced to
the host at a chosen rate with Steps and Slew; drag its tab onto any knob (or
use Pitch / Amp / Pan) and the sound moves in time. It travels with the patch.

**Arpeggiator.** Up, Down, Up-Down, Random or As Played at synced rates over
up to four octaves, with gate and swing. **Hold** keeps the pattern running
after you let go (a fresh chord replaces it), **Chord** turns each key into a
minor, major, 7th, sus4, power or octave chord, and **Pattern** lets the SEQ
lane shape it: step height is the accent, a step at the floor is a rest.

**MPE.** Settings (the gear) > MPE turns on per-note expression for Seaboard,
Osmose, Linnstrument and friends: channels 2-16 carry one note each with a
48-semitone bend, per-note pressure (the Aftertouch source) and slide (the
**Slide** source, CC74). Channel 1 stays the master; Bend Range (VOICE > more)
sets its wheel and ordinary MIDI. Logic: set the track's MIDI input to MPE.

**MTS-ESP.** Microtuning via the ODDSound client (`ThirdParty/MTS-ESP`): run
any MTS-ESP master (the free MTS-ESP Mini, Scala, Surge XT as master) and every
note in Cuttlefish follows its scale, keys the scale leaves out stay silent. Nothing
to set up; Settings shows the connected scale.

## Growing sounds

The Simple screen grows five sounds from a kind (Pad, Keys...) or from the sound that is playing.
Every batch lands in the **family tree**: generations as columns, each block
joined to the sounds it grew from, the newest batch dropping in at the right.
Drag the empty space to look back, pinch or Cmd-scroll to zoom, click any
block to hear it. The **+** on a block (or a Cmd-click) adds it to the mix;
Grow then reads "Grow from these N" and every child takes something from each
parent. While a batch grows, the waiting slots fill to the engine's progress
and the settings being written stream past.

**Close, Medium and Far** are three different mechanics. Close hands the
engine the parent's values and asks for knob moves. Medium makes each child
rebuild two named areas from scratch and inherit the rest. Far never shows
the engine a number from the parent: it gets the sound's identity in words
(source, envelope class, filter, movement, space, character) and designs new
patches around it, from the defaults. A structural distance (other wavetable
family, warp, oscillator presence or interval, FM, sub, noise, unison, filter
type and routing, a cutoff an octave away, the filter envelope's direction,
the envelope class, connections, LFO shapes, effects on and their modes, the
chain order, the arpeggiator, the sampler) sets targets per mode, and a child
that lands too close is repaired with directed idea moves, not noise.

**Life** (Off, 1 to 5; on the Simple screen and in the header) is a way of finding new
sounds: while you play, the sound travels away from the preset, and **Freeze**
keeps wherever it has got to.

Most of the travelling is inside the wavetables. Each oscillator's table sets
out as its own wave and passes through one invented timbre after another, a new
one every twenty seconds of journey (twelve crossing over, each harmonic when it
likes, then eight arrived): a bright series, a soft one with two harmonics
standing out, a hollow pulse, a vowel, an organ registration, a bell, a cluster
of harmonics, a comb, each with a Morph axis of its own, never the same kind
twice running. The table's own wave is left behind as it goes: a third gone
after fifteen seconds, three quarters after forty-five, nothing left after a
minute and a half. Every journey sets out from somewhere new (Life switched on,
another sound, another wave), so no two are the same. On top of that every
harmonic still stirs a little where it is.

What keeps it playable: every wave on the way is as loud as the table over the
whole band; its three lowest harmonics keep at least half the share of the
energy the table gives them and the fundamental a quarter of its share, so the
note and its body stay; its phases spread its energy over the cycle, so it has
no tall peaks for a saturator to squash; and each note is corrected for what its
own low-pass lets through (`Tables::lifeLevel`). The knobs travel with the
tables: each destination is also a setting of the knobs Life moves (the cutoff
opened by up to an octave and a half and hardly ever closed, resonance, the
Morphs, width, a little chorus), reached while the table crosses over. The
delay and the reverb are not Life's to touch: their mixes stay where the sound
has them. (A held note is a steady tone, and a reverb adds to it differently in
each ear at each pitch, by up to 4 dB on one note of a soft pad: moving its mix
moved the sound from ear to ear.)
The speed of LFO 1 and 2 is no part of the journey: it only wobbles, by a tenth
at most at level 5 and the same wherever the Rate knob is set, so an LFO is
alive and never changes tempo.

**Life Speed** (a knob in VOICE) sets how fast the journey runs, and nothing
else does: the pace is steady, the same held or played. 1 is the usual pace (six
keyframes of a small table a second, a new destination every twenty seconds at
level 5), 0.1 a tenth of it, and the top, 80, takes a small table through a new
keyframe every two milliseconds, in real time at any buffer size from 128 to
2048 samples. For that the ring of keyframes is longer (up to 32, within sixteen
megabytes a table) and the maker runs ahead of the audio by two buffers' worth
and at least a thirtieth of a second; the voices read along the ring sample by
sample, so a buffer may go through twenty keyframes without a step. A bigger
table costs more to make and is taken through fewer (250 a second at sixteen
frames). At the top the maker's thread uses about 40% of one core for two
oscillators; at 1, under 3%. (`StacksUiKit --life-speed` measures it.)

**Which knobs Life moves is the player's to say.** Right-click a knob: "Life may
move ..." takes one of its usual knobs from it, or gives it any other continuous
knob (all but the master volume and Life's own Speed), which then wanders a
twentieth of its travel and is moved an eighth either way by a destination. A
knob taken or given while it plays eases over a third of a second. The choice is
a setting of the copy, not of a sound: it holds for every sound, is kept in the
shared settings and reaches every open instance at once. The Life button's menu
has "Back to the knobs Life usually moves".

What Life is changing is always plain to see, in one colour used for nothing
else (`colours::life`, a spring green; the Life button is lit in it): each of
the knobs it moves has its name in green and a green dot on its ring
where the engine has it now, the knob itself staying where it was set; the
wave display of every table it is reshaping is marked LIFE and glows green;
and the LFO 1 and LFO 2 tabs carry a green dot, so an LFO on a tab that is not
open shows too. Off, there is no green on the screen.

The wave displays move like something growing. They follow the screen's refresh
and every point eases toward where the table is, where it used to jump there
twelve times a second; the wave at the morph position is one bright line that
glides between the frames; under Life the frames in front hide the ones behind,
so a busy table reads as one surface. A display asks to be painted only when
its wave has moved a tenth of a pixel, so the three of them take a few percent
of one core while Life plays.

Level 1 goes 15% of the way to wherever the journey is and runs it at half
speed; 5 goes all the way. It runs only while something sounds.

A background thread makes the journey's keyframes one after another (six a
second at Life Speed 1, a third of a millisecond each) and the audio thread
carries them on a ring: voices read between the two the position is between,
each new one takes the place of one the position has passed, and the position
waits rather than run into one
that has not arrived. Off is the preset exactly. Switching Life off and on
starts a new journey from the preset.

**Freeze** (beside Life) holds everything Life is doing: where each table has
got to and where every knob had travelled. Nothing moves until it is clicked
again, and every note reads the same wave. A place on a journey is a few
numbers (and where each knob was, by name), kept with the project and the patch; loaded another day, in another
copy, it is the same wave sample for sample. Let go, the journey carries on
from there.
(`Source/LifeShapes.h`, the journey in `Source/Wavetable.cpp`, the knobs in
`Source/Life.cpp`; `StacksTests` "life" and "life shapes"; `StacksUiKit
--freeze-check` runs it in the real plug-in, `--life-probe` and
`--life-harmonics` play any patch file with Life on and print how loud it stays
and where each harmonic goes, `--life-knobs` where each knob went and how fast
LFO 1 and 2 really ran, `--life-ears` how far the sound leans to one ear with
Life on and with each effect taken out, `--reverb-ears` the reverb's level in
each ear note by note; `--marker-check` checks on the pixels of the real
editor that everything Life moves is drawn in green and nothing else is, and
`--wave-motion` measures how smoothly a wave display moves and what it costs.)

**The keys** on screen are drawn from what the audio engine holds, not from what
was asked of it: every source of notes (the host, a MIDI keyboard, the mouse, the
computer keyboard) joins one stream on the audio thread, in order and never
dropped, and a key is down on screen exactly when the engine has it down. No
note goes on sounding once its key is up (a voice left without one is let go at
the end of the block), and keys that are down keep sounding when a new sound is
picked or the arpeggiator is switched on or off under them. Z and X let go of
what the computer keys hold before moving the octave. (`StacksUiKit
--keys-check`.)

## The AI Lab

The **STACKS** tab shows the loop as a plant: the sound you're playing is the
seed in the middle; AI ideas grow above it, random variations below. Click a
leaf to hear it, drag it outward for wilder children, right-click it to plant
it (it becomes the seed and a new generation grows) or to favorite it.
Right-click the seed for fresh ideas or to favorite what you're hearing.
The **LIST** tab is the same batch with full descriptions. Every finished
generation is also saved under `~/Library/Application Support/Cuttlefish/history`.

While a batch is being written, a progress bar above the tabs shows which patch
the model is on, its name as soon as it is known, and how many settings it has
written so far; the Garden draws the same progress as a ring around the seed.

1. Type what you want ("mgmt style synth patch", "dark evolving pad") and press
   Return, or **Generate**: new patches from your description alone, no preset
   needed. **Evolve** — ten descendants of the sound you're playing, each
   given its own direction of change (the Variation knob decides how far they
   may stray, up to changing the category), and pushed apart if the model hands
   back near-copies. The sound you're playing is
   never replaced; it stays pinned at the top of the LIST as *Now Playing*,
   and the Garden's seed is whatever this generation grew from, so loading
   other sounds (from the library, say) leaves the Garden alone. Click the
   seed to hear the parent again.
2. Click a leaf or card to load it and play. **Save** (the button, or a
   right-click on a leaf, the seed or a card) stores what you're hearing into a
   library folder of your choice. Hearts live in the library: the ♥ on a saved
   preset marks it a favorite, and the library's ♥ filter shows only those.
3. The direction text also steers Evolve. With an AI engine, the model first
   writes itself a short *sound brief* about what the direction should sound
   like, then designs from it.
4. **Design wavetables** (on by default) lets both the AI and the random
   breeder invent a new wavetable for oscillator A in most patches - written
   as a spectrum (harmonic levels for 2-4 morph frames) and rendered into a
   band-limited table on the spot. When you Evolve, the model sees the
   parent's spectrum (even for a built-in wave) and designs a relative of it.
   The Shape cell shows the table and its name. Turn it off for faster
   batches that only pick built-in waves.

**Engine** picks who designs the patches:

- *Random (no AI)* — archetype-based random patches, crossover and mutation.
  Instant, always available.
- *Built-in AI* — a Qwen3 language model running **inside the plug-in**
  (llama.cpp on Metal, nothing else to install). Pick a model from the menu;
  if it isn't on the Mac yet it downloads from Hugging Face into
  `~/Library/Application Support/Cuttlefish/models/` (1.7B ≈ 1.8 GB, 4B ≈ 2.5 GB,
  8B ≈ 5 GB). If the Ollama app has already pulled a Qwen3 model, Cuttlefish lists
  it as "(Ollama's copy)" and uses that file directly, no second download.
  Output is grammar-constrained, so the model can only produce valid patches.
  The grammar also makes every patch state a core set of 20 settings and at
  least one modulation connection, and connections are written as units whose
  target list fits the source (an LFO can land on Morph, Cutoff, Pan, Amp,
  effect mixes or a gentle Pitch vibrato, never on a fine-tune; velocity on
  Cutoff, Amp, Decay...), with the LFO's shape, rate and sync alongside.
  A tuning guard then reroutes any stepped or random LFO off pitch and caps
  vibrato, so nothing comes out of key.
  On an M4 with 16 GB the 4B model runs at ~23-30 tokens/s: a batch of five
  patches takes about a minute. The model is unloaded after 10 idle minutes.
- *Ollama app* — the same models served by a running [Ollama](https://ollama.com).
  Handy for experiments; friends don't need it.

Per batch the AI designs 5 patches that stream into the **✦ AI IDEAS** section
as they arrive, while the random breeder's 5 land in a folded **RANDOM
VARIATIONS** section underneath.

**From audio.** The Lab's **From audio** button (or dropping an audio file on
the Lab) works two ways. A short recording (a one-shot, a note from another
synth, a voice) is *recreated*: Cuttlefish measures its pitch, envelope, spectrum
over time, noise, width and vibrato, loads an imitation patch at once (the
measured spectrum becomes the Custom table) and evolves it with the model. A
whole track (over 20 seconds) is analyzed for tempo, key, where the mix has
room, brightness, density and dynamics; the resulting brief goes into the
prompt box and a fresh batch is designed to fit the song, with auditions in
its key. The model never hears audio; the analysis is the ears, the model the
designer. `StacksTests --recreate file` and `--song file` print both paths.

**Prompt cues.** When a prompt names an effect or a voice setting ("lush chorus", "with
delay", "tape", "shimmer", "distorted", "wide", "sub bass", "portamento",
"punchy", "riser", "arp"), the generator raises that setting after the model
has written the patch, so the words are honoured even when the model forgets
them; it never lowers what the model chose.

**Library**: the LIBRARY tab browses `~/Music/Cuttlefish Patches`: your saved
presets and folders, plus a **Factory** folder: 85 presets in eight
categories (Bass, Bell, Drone, Keys, Lead, Pad, Pluck, Texture), each with its
own AI-designed wavetable and tags, generated by the on-board model from 48
briefs and curated for sanity, unique names and audible difference. It is
installed from the bundle on first run and merged on later builds (only
missing files are added, so edits and deletions stick); `StacksTests
--factory` rebuilds it and `--retouch` re-applies the prompt cues. **Save** asks for a folder and a name
and stores the sound exactly as it is; if you edited a preset you loaded, it
offers *Save as new* or *Overwrite*. The ♥ on a library row is the only
favorite: a flag on that saved preset, which the ♥ filter shows. To grow from
a favorite, load it and press Evolve. A patch's "..." moves it to another
folder, edits its tags or trashes it.

The engine choice is stored in `~/Library/Application Support/Cuttlefish/`, next to
`llama.log` (runtime + speed stats), `last-ai-prompt.txt`, `last-ai-reply.txt`
and `grammar.gbnf` for prompt tuning. Patches are plain JSON (`Save…` / `Load…`,
default folder `~/Music/Cuttlefish Patches`).

## Benchmarks

`StacksTests --bench "<label>"` runs a fixed prompt set (no prompt, a style
reference, a pad, a pluck, a bass, plus two Evolve rounds) through the
installed built-in model and scores delivery, movement, designed tables, hint
adherence, in-key output before the tuning guard, Evolve diversity and speed
into a 0–100 figure. Each run lands in `Benchmarks/` as JSON plus a table row,
so a prompt, grammar or guard change is judged against the previous runs
rather than by ear alone. `Docs/` holds the competitive research that shaped
the roadmap.

## Tests

`StacksTests` is a console app over the engine-side code (no plug-in wrapper):
spectral table rendering and analysis, the patch JSON format, the tuning
guard, the AI grammar (every referenced rule defined, no underscores) and
prompt, the random breeder, and the AI generator fed by a fake model that
streams canned JSON in awkward chunks.

```bash
cmake --build build.nosync --target StacksTests && ./build.nosync/StacksTests_artefacts/Release/StacksTests
```

`StacksTests --retouch taste <ratings folder> [--dry-run]` applies a player's
ratings to the factory the way every new sound gets them (`Source/Taste.h`):
traits the trash shares are nudged away, one sound in three of a kind is
given a trait the whoa ones share, and a factory sound rated 4 or 5 is left as
it is. A velocity connection it removes leaves what it gave a typical note in
the knob, so the sound does not get darker or quieter. Run `--level` on what
it changed afterwards.

What needs a whole processor or the real window is checked by `StacksUiKit`
(`--simple-check`, `--marker-check`, `--keys-check`, `--freeze-check`,
`--taste-check`, `--rename-check`, and `--audit-check`: saved states from
every numbering of the modulation targets, undo steps, the library's guard
against files that are not sounds, imports that share a name, the lab's
bookkeeping). Each of them makes a library of its own, so run it with
`CFFIXED_USER_HOME` set to a fresh empty folder, never against your own.
The order of the modulation targets is a file format (a host's saved state
stores each connection's target by number): `StacksTests` pins it, and a new
parameter must not be given a place in the middle of that list.

## Theme file

Drop a `theme.json` into `~/Music/Cuttlefish Patches` and restart to recolour the
UI. (The library's lists show sounds only: the theme, a skin's manifest and any
other JSON that is not a sound are neither listed nor rewritten.) Any subset of
these keys, hex `rrggbb` or `aarrggbb`:

```json
{ "background": "15161a", "panel": "1f2128", "card": "272a33", "accent": "ffb24a",
  "text": "ececec", "muted": "8a8f99",
  "rowSound": "f2a541", "rowFilter": "e8775a", "rowMovement": "5ec8c0",
  "rowSpace": "7fa7d8", "rowShape": "d08ab8", "rowMacro": "e0c070" }
```

## Giving it to friends

The step-by-step release checklist is in `Packaging/RELEASING.md`.

The window is one scaled picture of the 1500 x 860 design: drag a corner or
pick Small, Medium, Large or Fit screen in the gear menu; the size is
remembered. On the Synth page the section names are switches: the sections on
show share the space.

`Packaging/build-installer.sh` builds `dist/Cuttlefish-<version>.pkg`, one
installer with the Audio Unit, the VST3, the standalone app and the sound
engine data, plus `dist/Cuttlefish-<version>-update.pkg`, a few MB without the
engine data for Macs that already have it (the 2.5 GB GGUF, installed to
`/Library/Application Support/Cuttlefish/models`, where the plug-in looks after the
user's own folder). The bundles are signed with the Developer ID Application
certificate under the hardened runtime and the package with the Developer ID
Installer certificate, both from the login keychain. The installer text never
mentions what runs underneath.

```bash
Packaging/build-installer.sh --model ~/path/to/Qwen3-4B-Q4_K_M.gguf
```

Without notarization a downloaded package opens only through System Settings >
Privacy & Security > Open Anyway. To notarize, store an app-specific password
once (`xcrun notarytool store-credentials stacks --apple-id ... --team-id
P6PE9BPQ2R`) and pass `--notary-profile stacks`; the script submits, waits and
staples, after which the package opens with a double click on any Mac.
Receivers rescan in Logic (Plug-in Manager > Reset & Rescan) or restart the DAW.

## Layout

```
Source/
  Parameters.*     the parameter table: ids, ranges, defaults, groups, AI hints
  Wavetable.*      10 band-limited morphing wavetables plus 4 user slots (WAV import), built at startup
  LfoTable.h       drawable LFO shapes (points -> 512-sample tables)
  SynthVoice.*     one voice: 3 wavetable oscs (B can FM A, 6 warps), sample osc, sub, noise, 2 filters, 3 env, 4 LFO, 20 connections, 16-voice unison
  Sampler.*        the sample oscillator: file bank (lock-free handoff) and the pitched / granular player
  ai/SampleAnalyser.* a recording in numbers (pitch, envelope, spectrum, noise, width, vibrato) and the imitation patch
  ai/SongAnalyser.*   a track in numbers (tempo, key, spectral room, density, dynamics) and the brief for the model
  Effects.*        chorus/ensemble/flanger/dimension, stereo/ping-pong/tape delay, Dattorro reverb with shimmer
  Patch.*          a named set of parameter values; JSON in/out; apply/capture
  PatchGenerator.* generators: Random (archetypes + crossover/mutation)
  ai/LlmBackend.h  interface for "a model that streams a chat reply"; OllamaBackend.cpp speaks HTTP to Ollama
  ai/LlamaBackend.* the same interface on top of llama.cpp (Metal), loads a GGUF inside the plug-in
  ai/ModelManager.* model catalog, Ollama-copy detection, background downloads
  ai/LlmPatchGenerator.* prompt + GBNF grammar built from the parameter table, streaming JSON parser, fallback to Random
  PluginProcessor.* audio engine, master FX, lab state, engine selection, background generation
  PluginEditor.*   window: header, knob panel, AI lab, keyboard
  Controls.*       ParamKnob (rings, live marker, assign/drag target), ParamChoice
  SynthPanel.*     the fixed rows, ALL/row view tabs, advanced callouts, wave display
  ModulatorsPanel.* LFO editor tabs, Assign, connection list
  LabPanel.*       Fresh ideas / Evolve, progress strip, Now Playing, cards
  GardenView.*     seed-and-leaves view of a generation
  LibraryPanel.*   folder browser for saved presets
```
