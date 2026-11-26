# HumTune

A VST3 plugin for FL Studio (and other hosts) that turns a hummed melody into
**in-tune audio** and **MIDI**.

You record a hum, HumTune analyses the whole take, pulls every note onto the key
and scale you pick, and gives you the melody as MIDI you can drag straight into
FL Studio's piano roll or playlist.

![HumTune](docs/screenshot.png)

## How to use it in FL Studio

1. Put your hum on a mixer track: either record it live through a mic on that
   track, or drop a hum audio clip in the playlist routed to it.
2. Load **HumTune** on that mixer track.
3. Pick the **Key** and **Scale** of your song.
4. Press **Capture**, then press Play in FL Studio and hum (or let your hum clip
   play). HumTune records what reaches it and passes it through unchanged.
5. Press **Capture** again to stop. HumTune analyses the take (a second or two).
6. Press Play again. HumTune now plays the **tuned take** in sync with the song,
   in place of its input.
7. Drag **Drag MIDI** into the piano roll or playlist, or **Drag tuned audio**
   into the playlist. **Save MIDI...** and **Save WAV...** save to disk instead.

You can also press **Load audio...** (or drop a WAV/AIFF/FLAC/OGG/MP3 onto the
plugin) to process an existing recording. A loaded file plays from the start of
the song.

The take is saved inside your FL Studio project, so it is still there when you
reopen it.

### Controls

| Control | What it does |
| --- | --- |
| Key, Scale | Target key and scale (Major, minors, pentatonics, Blues, modes, Chromatic). Changing them re-tunes the take and re-snaps the MIDI. |
| Retune speed | 0 ms is the hard, robotic effect. 15 ms (default) is tight but natural. 50-150 ms keeps slides and vibrato. |
| Correction | How much of the correction to apply. |
| Playback | Tuned take, Original take, or Input (bypass). |
| Quantize | Snap exported MIDI to 1/4 ... 1/32, using the tempo the take was captured at. |
| Octave | Shift exported MIDI by octaves (e.g. move a low hum up to a lead synth's range). |
| Snap MIDI to scale | On: each MIDI note is rounded to the scale. Off: to the nearest semitone. |

The MIDI file keeps the take's position within its bar, so if you drop it at
the start of the bar where you started capturing, it lines up with the song.

## How it works

* **Pitch tracking:** YIN (FFT-accelerated) every 5 ms, keeping several period
  candidates per frame. A Viterbi pass over the candidates plus an "unvoiced"
  state (the idea behind pYIN) picks a smooth path and removes octave errors.
* **Note segmentation:** a new note starts after silence, after a pitch move of
  more than 0.7 semitones lasting over 35 ms, or after a dip and rise in
  loudness on the same pitch ("hm-hm"). Notes shorter than 70 ms are dropped.
  Each note's pitch is the median of its middle part, so scoops and fall-offs
  don't pull it.
* **Tuning:** each note is pulled to its MIDI note, with the retune speed
  controlling how fast; resynthesis is time-domain PSOLA, which keeps the
  character of the voice.

Everything in `Source/dsp` is plain C++17 with no JUCE dependency.

## Building

Requires CMake 3.22+ and a C++17 compiler (Visual Studio 2022 on Windows, Xcode on
macOS). JUCE 8 is downloaded automatically, or pass `-DJUCE_DIR=/path/to/JUCE`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target HumTune_VST3
```

The plugin ends up in `build/HumTune_artefacts/Release/VST3/HumTune.vst3`.
Copy it to `C:\Program Files\Common Files\VST3` (Windows) or
`~/Library/Audio/Plug-Ins/VST3` (macOS), then in FL Studio open
*Options > Manage plugins* and click *Find plugins*.

`.github/workflows/build.yml` builds Windows and macOS VST3s and runs the tests
on every push once this is in a GitHub repository.

### Tests

* `HumTuneDspTests`: pitch tracker accuracy, scale snapping, transcription of
  synthetic hums (out-of-tune notes, vibrato, repeated notes, a low hum with a
  weak fundamental), and tuning accuracy at 44.1, 48 and 96 kHz.
* `HumTuneWorkflowTest`: runs the plugin in-process, clicks Capture, plays a hum
  through, then checks the transcription, tuned playback, MIDI export and
  re-tuning after a key change.
* `HumTuneHostTest`: loads the built `.vst3` like a DAW (scan, parameters, editor,
  pass-through, project save and reload).

The last two need a display; on Linux CI they run under `xvfb-run`.

## Limits

* One voice at a time (a hum or a single sung line), not chords.
* The take is up to 10 minutes long, and only records while the song plays
  straight through. Looping or jumping back stops it from extending the take.
* If you change the project's sample rate after capturing, capture again.

## Licence

HumTune is built on JUCE 8, which is available under AGPLv3 or a commercial
JUCE licence (free "Starter" tier for small revenue). Choose one before
distributing the plugin.
