# Audio

Stage 7 of the [Roadmap](roadmap.md): `quench_audio`, a headless mixer (buses, reverb buses with sends, sounds in
memory, streamed music with crossfades, sources the game computes, 3D sound with a voice limit, panned or through an
HRTF for headphones), and `quench_audio_device`, the playback device
on miniaudio with the iOS audio session, and [microphone capture](#microphone) (2026-11-13). The app shell owns one of each ([App shell](app.md)); the engine demo's
"Audio" section shows them ([Engine demo](demo.md)). What was run where is under [Platforms](#platforms); nothing in
this stage was listened to by the user yet (the weather's sounds of stage 13 were, on the Mac and the iPhone 17 on
2026-11-08: fine). All documentation: [index](README.md).

## Use

```cpp
quench::audio::AudioSystem& audio = app.audio();
auto hit = audio.load("sounds/hit.wav");                           // AssetRef<SoundAsset>, decoded on a job
audio.play(hit, {.bus = audio.bus("effects"), .volume = 0.8f});    // a one-shot; plays once the sound is loaded
quench::audio::SoundHandle engine = audio.play("sounds/engine.wav",
    {.bus = audio.bus("effects"), .loop = true, .priority = 5, .fadeIn = 0.1f, .spatial = true});
audio.setPosition(engine, carPosition, carVelocity);                // every frame
audio.setListener({.position = cameraPosition, .forward = cameraForward, .velocity = cameraVelocity});
audio.playMusic("music/level1.mp3", {.crossfade = 2.0f});           // streamed; the old track fades out
audio.setBusPaused(audio.bus("effects"), true);                     // a pause menu; "ui" keeps playing
```

The app calls `AudioSystem::update()` once per frame after `Game::update` (ended sounds, pending starts, the frame's
changes to the mixer, stream refills); a game without the app shell calls it itself and opens an `audio::Device` or
mixes offline. `AppDesc::audio` (`AudioSettings`: sample rate, voice limit, buses, budgets) and
`AppDesc::audioDevice` (`DeviceDesc`: output name, iOS session category, callback period) configure them.

## Mixer

- **Format**: 32-bit float stereo at `AudioSettings::sampleRate` (48 kHz by default), mixed in blocks of 64 frames.
  Sources keep their own rate and channel count (mono or stereo) and are resampled per voice by linear interpolation
  (a 32.32 fixed-point position, playback rate 1/16 to 16 including Doppler).
- **No clicks**: volume, pan and pitch changes are smoothed (one-pole, 10 ms) and ramped linearly inside a block;
  pausing ramps over 5 ms; stops and steals fade out over at least 3 ms (`stop(sound, fade)` for longer fades);
  fade-ins and crossfades use equal-power curves (`audio.mixer_click_free_ramps` checks the largest step between
  samples).
- **Handles**: `SoundHandle` (slot and generation; a stale handle is ignored by every call), at most
  `maxSounds` (256) alive; `play` with every handle in use returns an invalid handle and counts `refused`.
  `setEndCallback` reports every end with its reason (`Finished`, `Stopped`, `Stolen`, `Rejected`, `Dropped`,
  `Failed`).
- **Output**: the master bus is clamped to [-1, 1]; clamped samples are counted (`AudioStats::clipped`). There is no
  limiter or compressor: keep the mix below full scale.

## Buses

A tree of up to 32 buses under `master` (index 0). The default list is `music`, `effects` and `ui`; games give their
own in `AudioSettings::buses` (each names a parent declared before it). A bus has a volume (smoothed), mute and
pause (`setBusPaused` freezes every sound on the bus and its children after a 5 ms ramp, and they resume where they
stopped) and a peak meter per channel with a falling hold (0.3 s time constant; `busInfo(bus).peak`). `bus(name)`
returns the master bus and logs a warning for an unknown name; `findBus` returns nothing instead.

## Reverb

A bus with `BusDesc::reverb` set is a reverb bus: Freeverb through verblib ([Dependencies](dependencies.md), eight
combs and four allpasses per channel). Its input (what plays on it, its child buses and the sends to it) is replaced
by the reverb's wet signal, so it is an aux bus that sounds send to; its volume is the reverb's level and its parent
decides where the reverb goes (the demo puts it under `effects`, so muting or pausing the effects also silences
their reverb).

```cpp
settings.buses.push_back({.name = "reverb", .parent = "effects", .reverb = audio::ReverbDesc{.roomSize = 0.6f}});
audio.play(step, {.bus = audio.bus("effects"), .spatial = true, .sendBus = audio.bus("reverb"), .sendLevel = 0.4f});
audio.setSend(engine, audio.bus("reverb"), 0.2f);       // smoothed like the volume (10 ms)
audio.setReverb(audio.bus("reverb"), {.roomSize = 0.9f}); // a cave; damping and width as well
```

- **Sends**: `PlayParams::sendBus` and `sendLevel` (or `setSend`) add the sound to a second bus after its volume,
  pan, attenuation, fades and pause, at `sendLevel` times that (one send per sound; any bus can be sent to, a reverb
  bus is the use). A send is taken from the sound, before its own bus: the volume and mute of the sound's bus do not
  change it, those of the reverb bus and its parents do.
- **`ReverbDesc`**: `roomSize` 0..1 (verblib's feedback, 0.7 to 0.98), `damping` 0..1 (how much faster high
  frequencies decay), `width` 0..1 (the stereo width of the tail). Measured on an impulse at 48 kHz
  (`audio.reverb_decay_grows_with_room_size`, T30 of the energy decay): RT60 0.67 s at room size 0.2, 1.08 s at 0.5,
  2.43 s at 0.8 (damping 0.25). The wet level is verblib's: an impulse of 1 peaks at about 0.05; 0.7 sends of the
  test's three sounds (0.21 RMS) gave 0.084 RMS of reverb.
- **Cost**: the reverb runs on the audio thread in the mixer's blocks and allocates nothing (its delay lines, about
  400 KB per reverb bus, are allocated when the `AudioSystem` is created). It is idle while its delay lines are
  cleared and its input is under -100 dB: then it costs only a check of its input. It becomes idle once its input
  and output have stayed under -100 dB for twice its longest delay path (7173 frames, 0.15 s at 48 kHz); the delay lines are
  then cleared (verblib's tail does not decay to exact zeros by itself; the step to silence is under 1e-5, 8.8e-6 at
  most in the test). Offline on the M4 Pro (`audio.mix_cost`, opt-in with `QUENCH_TEST_AUDIO_COST=1`, three runs):
  32 looping 3D voices 2.28 µs of render time per millisecond of audio with an idle reverb bus, 3.24 µs with every
  voice sending into it, so about 1 µs per millisecond (0.1% of a core) for one reverb.
- **Rates**: verblib takes 22050 to 176400 Hz. At another `AudioSettings::sampleRate` a reverb bus is silent, with a
  warning when the `AudioSystem` is created.
- **Bit-exact when unused**: a mix with a reverb bus and no sends, or with sends into a reverb bus at volume 0, is
  bit for bit the mix without the bus (`audio.reverb_wet_zero_is_dry`).

## Sounds

Sounds in memory are an asset type of the `AssetManager` ([Jobs, assets and the cook](assets.md)):
`audio::SoundAsset`, type `"sound"`, registered by the `AudioSystem` (and unregistered by its destructor). A load
reads the file through `quench::fs` and decodes it on a job to 32-bit float PCM (WAV, FLAC, MP3 and Ogg Vorbis
through miniaudio, Vorbis through its `stb_vorbis`; more than two channels are mixed down to stereo; at most 256 MB
decoded). The memory counts as CPU memory against
`AudioSettings::soundBudget` (unreferenced sounds are evicted over it). A play of a sound that is still loading
starts when it is ready; a one-shot that would start more than `maxStartDelay` (0.25 s) late is dropped instead
(`EndReason::Dropped`), loops wait. A missing or corrupt file ends its sounds with `Failed` and the manager logs it
once. A reload replaces the data for later plays; sounds already playing keep theirs. `play(std::shared_ptr<const
SoundData>)` plays decoded data the game made itself.

## Streams and music

`playStream(path, params)` streams a WAV, FLAC, MP3 or Ogg Vorbis file: it is opened through `quench::fs::openAsset`
(a reader, not the whole file) and decoded on jobs into a ring of `streamBufferSeconds` (1 s) per stream, refilled
when half of it has played; one job at a time per stream. Loops start over without a gap where the decoder runs out
of frames, without the file's length (`audio.stream_loop_is_gapless`; for MP3 see [Limitations](#limitations)). That
matters for Vorbis: a stream reads it in miniaudio's push mode, which reports no length (a sound decoded from memory
reads it in pull mode, which does). A streamed Vorbis loop gives exactly the frames of the file decoded in memory,
every time round (`audio.stream_vorbis_loop`: 3.5 s of a 1 s loop; the largest step between neighbouring frames 0.0587
within 5 ms of the loop points against 0.0603 elsewhere, 25 ms levels 0.990 to 1.004 of the whole, where 2.5 ms of
silence at a loop point measures 0.939). Starting over reopens a Vorbis decoder (miniaudio seeks back by opening it
again), on the stream's job. When a stream ends, its file, decoder and ring go with it
(`audio.stream_ended_is_freed`; up to 0.44.0 they stayed until the program ended, 384 KB and an open file for each stereo
track). A stream that runs empty plays silence and counts an underrun. A file that cannot be opened or decoded is logged
once and ends the sound with `Failed`.

`playMusic(path, {crossfade, volume, loop, bus})` keeps one streamed track: the new one fades in while the playing
one fades out over `crossfade` seconds (equal power); `stopMusic(fade)` ends the music: the newest track, a track
that still fades out under it (no slower than `fade`), and, while the newest has not started yet, the track it was to
cross in from. Music goes to the bus named `music` by default.

A track a web build leaves beside its page ([Deferred assets](assets.md#deferred-assets)) is a file like any other
once it has been fetched, and a missing one until then: a game asks for it (`fs::requestAsset`), waits until
`fs::assetState` says `Present` and only then calls `playMusic`. A sound tells no position and the mixer has no seek,
so a game that wants the next track to cross in before the playing one ends counts the playing track's seconds itself
and knows its length. The demo's "Music on demand" section does both ([Engine demo](demo.md#sections)).

Until 2026-12-03 `stopMusic` stopped the newest track only (found with that section): a track that still faded
out under it faded for the rest of its crossfade, however short the stop's fade was, and while the newest track's
stream had not opened yet (the frame `playMusic` was called in; longer with a device, where it opens on a job) the
stop ended that track before it started and left the one it was to cross in from playing, with no music handle left
to stop it by: measured in the demo, Next and Stop in one frame left one stream sounding (RMS 0.060 two seconds
later). The section still keeps the handles `playMusic` returned and stops each with `stop(handle, fade)`; a game
no longer has to.

## Generators

`Generator` is a source the game computes on the audio thread: `generate(out, frames)` writes interleaved frames at
its own `Format` and follows the audio thread's rules (no allocation, locks, logging, file access or waiting). The
demo's tone is one. `PcmStream` is a generator fed from the game thread through a single-producer single-consumer
ring (`push`, `writable`, `queued`, `finish`); when it runs empty it plays silence and counts an underrun.

### Procedural engines

For a moving boat, open [Drive the cruiser](https://m-brtn.github.io/Quench/?--helm).
Hold **W** to accelerate, release it to coast and use **B** to switch boats.
The [helm implementation](../examples/demo/sections/WaterSection.cpp) samples water at the bow
and propeller hubs. [HelmAudio](../examples/demo/sections/HelmAudio.h) holds the three
acoustic profiles and translates wave entries into impacts. The
[helm scenario](../examples/demo/scenarios/helm_audio.txt) checks the active voice count,
the signal under load, silence on pause and cleanup on exit.

Try **Audio → Listen** in the [demo](https://m-brtn.github.io/Quench/).
Select **Marine diesel** and raise **Throttle** at zero speed. Increase **Speed** while
holding throttle to hear the propeller load change. Use **Hit wave** for a short impact.
Select **Floatplane** and turn **On water** off to hear the engine without float spray.
**Back to mixer** restores the regular audio scene. The
[example script](../examples/demo/scenarios/audio_engines.txt) measures the offline mix,
including clipping, engine frequency and silence after leaving the preview.

`<quench/audio/EngineSynth.h>` provides a continuous mono generator at 48 kHz. Each instance models
a four-stroke engine and a propeller. Set up one per motor, with a different seed and emitter position
for each. Keep the generator and handle between frames to preserve phase.

```cpp
auto engine = std::make_shared<audio::EngineSynth>(audio::EngineProfile{
    .type = audio::EngineProfile::Type::Marine, .cylinders = 12,
    .blades = 5, .ratedRpm = 1950.f, .seed = 173});
auto handle = app.audio().playGenerator(engine, {.spatial = true, .emitter = emitter});
// Each game update
engine->setInput({.rpm = crankRpm, .load = throttleMagnitude, .propRpm = shaftRpm,
                  .waterSpeed = speedThroughWater});
app.audio().setEmitter(handle, emitter);
// On leaving the scene
app.audio().stop(handle, .06f);
```

The default aircraft profile has four cylinders and two blades. For aircraft send absolute air and water speeds
in m/s and normalized load and cabin mix in [0, 1]. Set water speed to zero on liftoff.
For one two-blade propeller on a four-cylinder aircraft, equal rated shaft and engine
speeds select the direct-drive sound. Send the same RPM to both inputs while coupled.
Blade passages follow the engine's small speed fluctuations. The cabin control crossfades
between the exterior mix and a separate path with engine vibration, airframe resonances
and airflow. At 2640 rpm the strongest exterior tone is near 88 Hz and the interior
tuning favours 132 Hz. These are sound design targets for a light piston aircraft.
Zero crank RPM stops ignition while wind, wash and a spinning propeller can still sound.
The game thread publishes independent targets. The mixer smooths them and renders combustion,
resonances, blade tones and noise without sample files. Use `--audio-capture` to audition the mix.

For a coaxial drive, set `secondaryBlades` to the aft rotor blade count. Both propellers
follow `propRpm` with opposing rotation. Set `ratedPropRpm` to the maximum shaft speed and
`rpmResponse` to the crank time constant in seconds, or use zero for the type defaults.
`washGain` scales wake and marine propeller spray independently of engine load and blade tones.
For an enclosed marine diesel, raise `hullResonance` from zero toward one to emphasize
the 68 Hz and 129 Hz hull modes driven by firing pulses and soften upper mechanical noise.
The optional marine `exhaustPresence` (0..1, default 0) blends in a second pulse half
a firing period later through a 265 Hz bandpass. This emphasizes even harmonics under
load without changing the unloaded sound or crank speed.
The optional `EngineProfile::lowPassHz` smooths the combined motor, propeller and wake
with a one-pole filter. Zero keeps default smoothing. Positive settings are clamped to
20–24000 Hz at the generator's 48 kHz rate.
The mode frequencies are sound design choices. Use the same input sequence for comparisons.

### Marine propeller wash and exhaust

For a marine engine set `EngineProfile::propPitch` to the propeller advance in metres
per revolution to enable slip-driven wash. Zero retains the original mix. Send signed
`propRpm` and signed `waterSpeed` projected along the shaft, positive ahead for both.
Drive `EngineInput::propImmersion` from local water height at the hub (0 dry, 1 fully wet).
The wash compares shaft advance with axial flow, surges during acceleration and trails off
while coasting. This is a sound model and does not change thrust or predict cavitation.
A separate `EngineProfile::wetExhaust` (0..1, default 0) modulates submerged exhaust pulses
and the surrounding wash, fading with load and speed. Both layers share the spatial engine
voice. Keep hull wave entries on separate spatial water voices.

### Water along a hull

`<quench/audio/WaterFlow.h>` provides a continuous mono generator at 48 kHz. Create one
`audio::WaterFlow(size, seed)` per spatial region. Use size near 0 for floats and 1 for
a heavy hull, with distinct seeds for port and starboard. The optional third constructor
argument `streamGain` (0..1, default 1) scales the steady flow and foam. A value of zero
isolates the transient splashes. Use this trim when sustained noise masks wave entries.
The fourth argument `sprayGain` (0..1, default 1) trims the noisy sheet and mist in each
splash while retaining low impacts and bubble resonance. Use `splash(strength)` for the
overall impact level. Keep the instances alive between hits.

The fifth argument defaults to `WaterFlow::Texture::Open`. Use `WaterFlow::Texture::Rolling`
for softer spray. Sparse impulses excite two short, overlapping ripple modes whose
pitches depend on hull size. The pressure and foam layers have separate filters.
Both textures use the same bubble resonators. Rolling excites them mainly after wave
entries, with sparse, quieter bubbles in steady foam. Rolling also brightens spray with
speed and excites a damped 64–116 Hz hull mode on each `splash`. Trigger it from the rate
of change of local immersion to avoid repeated impacts on a steady plane.

```cpp
auto water = std::make_shared<audio::WaterFlow>(1.f, 311u);
auto sound = app.audio().playGenerator(water, {.spatial = true, .emitter = shoulder});
// Each game update
water->setFlow(speedThroughWater * immersion, localWaveActivity);
if (enteringWave) water->splash(impact);
app.audio().setEmitter(sound, shoulder);
```

Speed is in m/s. Wave activity and impact are in [0, 1]. Sample the height of the water
relative to the moving hull. Smooth the rate of immersion for agitation and trigger a splash
on entry, with a short cooldown per side. The strongest impact between mixer calls wins.
Setting both flow parameters to zero lets foam and spray decay. Stop the handle on scene exit.
Keep propeller wash at the stern and omit `EngineInput::waterSpeed` for aircraft with separate float audio.

This is a perceptual approximation. The filtered flow and spray layers draw on
[Tez et al.](https://aes.org/publications/elibrary-page/?id=21678), with a small bank of damped
oscillators inspired by [van den Doel](https://persianney.com/kvdoelcsubc/publications/tap05.pdf).
The spatial split follows [Richard King's notes on recording boats](https://blog.prosoundeffects.com/recording-boat-sound-effects-with-richard-king).

## Streamed playback

`audio::VoiceStream` (`include/quench/audio/VoiceStream.h`, 2026-11-14, released with 0.19.0) plays a voice that arrives in
pieces over the network (a live session's audio) as a generator on a bus the game names:

```cpp
auto voice = std::make_shared<audio::VoiceStream>();   // 24 kHz mono, an 80 ms jitter buffer
app.audio().playGenerator(voice, {.bus = app.audio().bus("voice")});
voice->push(samples);                                   // game thread, as they arrive
if (playerInterrupted) voice->flush();
bool speaking = voice->audible();                       // a gate on the microphone, a UI
```

- **The jitter buffer**: it starts (and starts again after running dry) once `prebufferSeconds` (0.08) are queued,
  or once what is queued has waited that long, so the last short piece of a sentence is not held back.
- **No clicks**: running dry while playing fades the last sample to zero over `fadeSeconds` (4 ms) instead of
  stepping, a start fades in over the same time, and `flush()` fades out what plays while it drops everything queued
  before it (what is pushed after it plays normally). A constant 0.8 level through an underrun steps by at most
  0.8/96 per sample (`audio.voice_stream_underrun_without_click`).
- `queuedSeconds()`, `active()` (queued or playing), `audible()` (`level()` above about -50 dBFS), `level()` (a peak
  falling by half in 0.1 s), `playedFrames()` / `playedSeconds()` (pushed audio played, not the waiting silence),
  `underruns()`, `droppedFrames()` (pushes over `capacitySeconds`, 60 s: a server may send faster than real time),
  `flushes()`.
- The sound never ends by itself; stop it through the AudioSystem. `push()`, `flush()` and the queries are for the
  game thread, `generate()` for the audio thread (lock-free, no allocation). GPT-Live sends silence between answers
  (seen 2026-11-14), so with it `active()` stays true: use `audible()` for "the station speaks".
- Not listened to: checked offline by numbers and through the mixer (`audio.voice_stream_*`).

## 3D sound

One listener (`setListener`: position, forward, up, velocity) and an `Emitter` per spatial sound (`spatial = true`;
`setEmitter` or `setPosition`):

- **Attenuation** (`Attenuation`): `None`; `Inverse`, min / (min + rolloff · (d − min)), the physical 1/d with
  rolloff 1 (the default); `Linear`, silent at `maxDistance` with rolloff 1; `Exponential`, (d / min)^−rolloff. The
  distance is clamped to [`minDistance`, `maxDistance`].
- **Panning**: the direction's component along the listener's right axis, narrowed toward the center inside
  `minDistance`; constant power for mono sources (both channels at 0.707 in the center). Stereo sources are mixed
  down to mono when spatial; without `spatial`, `pan` is a balance for stereo and constant power for mono. Panned,
  front and back sound alike; the [HRTF](#hrtf) tells them apart in headphones.
- **Doppler**: (c + v_listener) / (c + v_emitter) with the velocities along the line between them (approaching
  raises the pitch), scaled by `AudioSettings::dopplerScale` and `Emitter::doppler`, each velocity limited to 0.9 c
  and the factor clamped to [0.25, 4]; c is `AudioSettings::speedOfSound` (343 m/s).

`spatialize`, `distanceGain` and `panGains` are public, so a game can compute the same numbers (`audio.spatial_*`
check them against the formulas).

## HRTF

Binaural 3D sound for headphones: spatial sounds filtered by measured head-related impulse responses instead of
panned, so that the two ears get the head's delay and its filtering for the sound's direction (front, back, above
and below differ). Off by default (`AudioSettings::hrtf`); `setHrtf` switches it while sounds play, with a 10 ms
crossfade between panning and the filters. It is meant for headphones: on speakers the filters colour the sound.

```cpp
desc.audio.hrtf = true;     // AppDesc; or a headphones option in the game's settings:
audio.setHrtf(true);        // crossfades; audio.hrtf() reads it back
audio.stats().hrtfVoices;   // sounds the last render() filtered
```

- **Data**: SADIE's Subject 002 (a Neumann KU100 dummy head), diffuse-field compensated, at 48 kHz
  ([Dependencies](dependencies.md#added-in-stage-7)). `tools/make_hrtf_table.py` reduces it to 386 of its 1555
  directions: an azimuth every 15 degrees on rings every 10 degrees from -70 to +80 degrees of elevation, and the
  two poles. Per direction and ear the onset (the first sample at a tenth of the ear's peak, less 3 samples) is cut
  off and kept as a delay in samples (0 to 39; the ears differ by 30 to 34 at the sides), and 128 taps (2.7 ms) are
  kept with a 16-tap half-Hann fade: 97.5% of the energy in the worst case (the far ear at -70 degrees), 99.9% at the
  median. The set is scaled so that its mean power over the sphere (both ears, the directions weighted by their
  solid angle) is 1, the power of the constant-power pan, and stored as 16-bit integers (`src/audio/HrtfTable.inc`,
  198 KB in the binary). The azimuth step was chosen by the log-spectral error (200 Hz to 16 kHz) of responses
  interpolated between grid points against the measured ones, every 5 degrees between them on six rings from -40 to
  +60 degrees: 2.69 dB on average with a 10 degree step and 2.34 dB with 15 (95th percentiles 9.1 and 7.2 dB, the
  notches), so the smaller table.
- **Filtering**, per voice and block of 64 frames: the direction in the listener's frame (right is forward x up, as
  for panning); the responses and delays of the four table directions around it interpolated (bilinear in azimuth
  and elevation; between the outer ring and a pole above +80 and below -70 degrees); a new filter only when the
  direction has turned by more than half a degree, crossfaded from the old one over the block; each ear's delay read
  between samples (linear interpolation) and ramped across the block; the filters convolved directly (128
  multiply-adds per ear and sample at 48 kHz; no FFT). At another sample rate the table is resampled linearly when
  the `AudioSystem` is created (118 taps at 44.1 kHz, the delays scaled).
- **Voices**: `AudioSettings::hrtfVoices` (8, at most `maxVoices`) filters, allocated with the `AudioSystem` (the
  table, 395 KB of floats at 48 kHz, and about 5 KB per filter; with `hrtfVoices` 0 neither exists and
  `setHrtf(true)` warns). A spatial sound takes a free filter when it starts or, later, when one is free; the others
  stay panned (first come; priorities do not decide). A sound gives its filter back when the HRTF is switched off
  (after the crossfade) and when it ends.
- **Near the head**: inside `minDistance` the HRTF's share falls with the distance while panning narrows, so at the
  listener the sound is panned to the center and a sound passing through the head does not jump from ear to ear.
- **Levels**: on average over all directions as loud as panning (the scale above); from the side louder, from the
  front about the same (the demo's 1 kHz tone 2 m to the left: 0.1146 RMS left and 0.0529 right through the HRTF,
  0.0884 and 0 panned).
- **Sends** stay panned: what a sound sends to a reverb bus is its panned sound, with or without the HRTF.
- **Measured** (`audio.hrtf_*`): white noise 2 m to the left is 15.4 dB louder on the left and reaches the right ear
  39 frames (0.81 ms) later, the lag of the largest cross-correlation, the same as for SADIE's own 256-tap responses
  (39 and -38 frames to the left and right); to the right -15.3 dB and -38 frames; in front -0.2 dB and 0 frames; at
  44.1 kHz +13.7 and -13.5 dB, 35 and -35 frames. With the HRTF off or without HRTF voices the mix is bit for bit the
  panned one, and with it on sounds that are not spatial are not filtered. A 1 kHz tone circling the head once a
  second while the HRTF is switched on and off every 0.5 s: the largest step between frames is 1.004 times that of a
  sine of the same peak (no click). At most `hrtfVoices` sounds are filtered; 0 after switching off.
- **Cost**, offline on the M4 Pro (`audio.mix_cost`, five runs, 512-frame renders): 32 looping 3D voices take 12.6
  to 13.0 µs per millisecond of audio with 8 of them through the HRTF and 41.3 to 43.7 µs with all 32 (4.2% of a
  core at the median), so 1.2 to 1.3 µs per HRTF voice. Panned voices got about 8% slower for the per-block HRTF checks: 2.50 to
  2.66 µs per millisecond for 32 voices against 2.21 to 2.63 before (an A/B of both builds in one session).

## Voice limit and priorities

At most `maxVoices` (32) sounds are mixed at once; sounds fading out after a stop or a steal do not count. A play
beyond the limit steals the voice with the lowest priority among those of at most its own priority, then the
quietest of those (its gain after volume, distance, pan and fades in the last block; not the loudness of its
samples), then the oldest; the stolen sound fades out over 3 ms and ends with
`Stolen`. When every voice has a higher priority the new sound ends with `Rejected`. There are no virtual voices: a
stolen or rejected sound does not come back (a looping sound of a high priority keeps its voice). The demo's
"40 pings" button and `audio.mixer_voice_stealing` show it.

## Threads

The device's callback thread belongs to the operating system's audio API (Core Audio through miniaudio). It is the
one thread that is not a job ([Architecture](architecture.md#threads-and-jobs)): it runs every few milliseconds with
a real-time deadline. On it only `AudioSystem::render` runs: no allocation, freeing, locks, logging, file access or
waits. Every other function is for the game thread. The game thread sends plain commands (play, stop, parameters,
buses, listener) through a lock-free single-producer single-consumer queue in `update()` and receives end events
the same way; statistics are atomics. Data a playing sound uses (decoded sounds, stream rings, generators) stays
alive on the game side until the audio thread reports its end. Decoding (sound loads, stream refills) runs on the
job system, which also works without worker threads (the single-threaded web build: the jobs run in `update()`).
`audio.mixer_thread_stress` plays, changes and stops sounds from the game thread while another thread renders (with
sends, reverb changes and the HRTF switched on and off), also under ThreadSanitizer.
`audio.mixer_render_allocates_nothing` counts the calls of the test program's replaced global `operator new` and
`operator delete` on the rendering thread during 600 renders with sounds, a Vorbis stream, generators, 3D sound
(panned and through the HRTF, switched on and off), sends, reverb changes and bus pauses in flight: 0 (a direct
`malloc` would not be counted; the mixer and verblib have none).

## Output

`audio::Device::open(audio, desc)` (`quench_audio_device`) opens a miniaudio playback device whose thread calls
`render`. `DeviceDesc::name` is `""` or `"default"` (the system's default output, followed when it changes),
`"null"` (miniaudio's null backend: a device thread without sound, for tests and benchmarks) or a part of an output's
name (else the default, with a warning listing the outputs, `Device::outputNames()`). The requested period is 10 ms;
the system may choose another (`info()` reports the device, backend, rates and period). miniaudio converts to the
device's sample rate. `suspend()` and `resume()` stop and start the device; the app calls them on
`WILL_ENTER_BACKGROUND` and `DID_ENTER_FOREGROUND`, and stops the device before `Game::shutdown`.

**iOS audio session**: before the device opens, the engine sets the `AVAudioSession` category from
`DeviceDesc::session` and activates the session: `Ambient` (the default: mixes with other apps' audio, silenced by
the Ring/Silent switch and the screen lock), `SoloAmbient` (silences other apps, silenced by the switch) or
`Playback` (silences other apps, plays with the switch on silent). An interruption (a call, Siri, an alarm) stops the
device; `Device::update()` starts it again when the interruption ends. Route changes (headphones, Bluetooth) are
followed by the system and logged; `interruptions()` and `routeChanges()` count them. On other platforms the session
settings are ignored.

## Microphone

Short recordings from the default input (2026-11-13, released with 0.18.0; the recording side of the in-game
voice assistant the user asked for: a player holds a key, speaks a few seconds, the game uploads a 16 kHz mono WAV
to a speech-to-text service). `quench/audio/Microphone.h` (headless, `quench_audio`) records; its input is a backend
of `quench_audio_device` (`audio::makeMicrophone` in `Device.h`), or the fake source.

```cpp
quench::audio::Microphone& mic = app.microphone();   // needs quench_add_game(... MICROPHONE "reason")
if (talkPressed) {
    if (mic.permission() == MicPermission::NotAsked) mic.requestPermission();   // the system's prompt
    else if (Result<void> r = mic.start({.sampleRate = 16000, .maxSeconds = 15.0}); !r) showError(r.error());
}
meter.set(mic.level());                                // every frame while recording, 0 .. 1
if (talkReleased) mic.stop();
if (std::optional<MicRecording> r = mic.takeRecording()) upload(r->wav());   // 16-bit mono WAV in memory
```

- **States** (`MicState`): `Idle`, `Opening` (after `start()`), `Recording` (frames arrive), `Finished` (`stop()`,
  the limit, or a lost input: `takeRecording()` has it, once), `Failed` (the input did not open: `error()`). `stop()`
  keeps what arrived and returns at once; `cancel()` drops it. One recording at a time.
- **The recording** (`MicRecording`): mono float samples at `MicDesc::sampleRate` (8000 to 48000 Hz, 16000 by
  default), `pcm16()`, `wav()` (`encodeWav`, 16-bit; `encodeWavPcm16` takes 16-bit samples; `decodeSound` reads a
  WAV back from memory), `limitReached`, `error` (why it ended early), `droppedFrames`. A full-scale input can
  overshoot 1 slightly after the resampler's filter; `pcm16()` and `wav()` clamp.
- **The limit** (`MicDesc::maxSeconds`, 30 s by default, at most 600): a recording that reaches it ends with exactly
  that many samples, `limitReached()` true. Memory: 4 bytes a sample, 1.9 MB for 30 s at 16 kHz while it records.
- **The level** (`level()`): a peak meter of the input before resampling, rising at once and falling by half in
  0.1 s; linear (a meter reads better in dB, `20 log10`, or as its square root); 0 when not recording.
- **Resampling**: miniaudio's linear resampler with its low-pass filter at its highest order (8) on the main thread.
  A 14 kHz tone at 48 kHz (which would fold to 2 kHz) comes out below 0.01 RMS from 0.354 (`audio.mic_resample_*`).
- **Threads**: the device's callback thread (Core Audio's, through miniaudio) only copies its frames into a
  lock-free ring (`SampleRing`, 4 s of input); `update()`, which the app calls every frame before `Game::update`,
  drains it, measures the level, resamples and applies the limit. Frames that do not fit (a main thread stalled for
  over 4 s) are counted in `droppedFrames`. Opening and closing the device are jobs on `App::jobs()`, one after the
  other (`ma_device_init` and `ma_device_start`; on iOS the session category first), so `start()` and `stop()` never
  wait for the device. How long the opening takes on a real device was not measured (on miniaudio's null backend it
  is within a frame); expect tens of milliseconds with Core Audio, more when a Bluetooth headset changes profile.
- **The input**: the system's default input as mono float at its own rate (miniaudio averages its channels). No
  device selection, no echo cancellation, noise suppression, gain control or voice activity detection, no stereo:
  none of them is there. In a browser the engine asks the browser's own echo cancellation, noise suppression and
  gain control off (the same raw input as elsewhere).

### Permission

`permission()` (`MicPermission`): `Unknown` (no query on this platform, or no answer yet: `start()` tries the
device), `NotAsked`, `Asking`, `Granted`, `Denied`, `Unavailable` (no input device, no capture API, or the game was
built without `MICROPHONE`). `requestPermission()` shows the system's prompt; the answer arrives in a later frame.
`start()` needs `Granted` or `Unknown`. A refusal or a missing device is a state, not a failure of the program.

- **macOS**: AVFoundation's `AVCaptureDevice` authorization for audio (`authorizationStatusForMediaType:` read once,
  then `requestAccessForMediaType:`; `src/audio/MicPermissionApple.m`). The system's TCC asks for the *responsible*
  process. Engine games on macOS are bare executables (no bundle, no Info.plist): started from a terminal, the
  prompt is the terminal's ("Terminal" would like to access the microphone) with the terminal's own usage text, and
  the answer, kept in System Settings, Privacy & Security, Microphone under the terminal's name, applies to everything
  started from it (no prompt at all if it already has access); started from another app (an editor's terminal), that
  app's. The `MICROPHONE` reason is not shown on macOS. In an app bundle without `NSMicrophoneUsageDescription` the
  engine reports `Unavailable` and asks nothing (the system would refuse the access); `quench_add_game()` makes no
  macOS bundles, and `tools/package_demo.sh`'s demo bundle does not record. Restricted (a policy) counts as denied. A
  change in System Settings while the game runs is not followed (the status is read once). Not hardened-runtime
  signed: a notarized build would also need the `com.apple.security.device.audio-input` entitlement (not there).
- **iOS** (written from Apple's documentation; **not run**: not in the Simulator, not on an iPhone): AVAudioApplication's
  `recordPermission` and `requestRecordPermissionWithCompletionHandler:`; the prompt shows the app's name and the
  `MICROPHONE` reason (Info.plist's `NSMicrophoneUsageDescription`). The session: while a recording is wanted
  (from the open job to the close job) the category is `PlayAndRecord` with `DefaultToSpeaker` (the game's sound
  stays on the speaker, not the earpiece; headphones and AirPods still take it), `AllowBluetoothA2DP` (Bluetooth
  output keeps its high-quality profile; the input is then the phone's microphone, not the headset's) and, when the
  game's category is `Ambient`, `MixWithOthers` (other apps' audio keeps playing as before; `SoloAmbient` and
  `Playback` silence them as before). Mode `Default` (no voice processing). Afterwards the game's category is set
  again (`DeviceDesc::session`). While recording, an `Ambient` game is not silenced by the Ring/Silent switch
  (`PlayAndRecord` ignores it). An interruption ends the recording (`error`). Only compiled: the two Objective-C
  files and the capture code were compiled against the iOS 26 SDK with `-Werror`.
- **Web**: `getUserMedia` directly (`src/audio/MicrophoneWeb.cpp`), not miniaudio's Web Audio capture, which reports
  a denial, a missing device and an insecure page as one generic error. The permission comes from the Permissions
  API (`microphone`: granted, denied, prompt as not asked) where the browser has it; a page that is not https or on
  localhost has no `getUserMedia` (`Unavailable`). The browser's prompt appears at `requestPermission()` (and at the
  opening, which calls `getUserMedia` again; a browser that remembers the answer does not ask twice; Safari's
  behaviour there was not tried). `NotAllowedError` is `Denied`; `NotFoundError` and `OverconstrainedError` are
  `Unavailable` (no device); another error (a busy device) fails the opening. The input feeds its own
  `AudioContext` through a `ScriptProcessorNode` on the page's main thread, which starts only after a user gesture
  (a key, a click, a touch: call `start()` in the frame of the key press); until then the state stays `Opening`
  (one log line).
- **Windows, Linux**: miniaudio's capture device, permission `Unknown` (built where the engine builds; not run).

**`quench_add_game(... MICROPHONE "reason")`**: only a game that asks gets `NSMicrophoneUsageDescription` (the
reason) in its iOS Info.plist; a game without it has no microphone entry at all (stores reject usage strings an
app does not use), and `requestPermission()` and `start()` there fail with an error that names the option. The
option also generates a source that declares the reason before main (`audio::declareMicrophoneUsage`); tests and
tools without `quench_add_game()` declare it themselves.

### The fake source and scripted runs

`audio::Microphone()` without a backend, and `App::microphone()` in runs with `--script`, `--capture` or
`--quit-after` (`--microphone fake|device` chooses; `device` is refused offscreen on desktops): no device opens and
no prompt appears. It plays what is fed to it (`feed(samples, channels, rate)`, `feed(SoundData)`: averaged to mono,
resampled to its 48 kHz input) at the pace of `update(dt)`'s time while a recording runs, then silence;
`setFakePermission()` sets its permission (a request turns `NotAsked` into `Granted` in the next update). Scenario
commands ([App shell](app.md#scenarios)): `mic_permission STATE`, `mic_request`, `mic_start [MAX_SECONDS [RATE]]`,
`mic_stop`, `mic_cancel`, `mic_feed PATH` (a sound asset), `mic_tone HZ SECONDS [AMPLITUDE]`, `mic_clear`,
`mic_take [FILE.wav]`; values `mic_state`, `mic_permission`, `mic_level`, `mic_level_max`, `mic_seconds`,
`mic_limit`, `mic_fake` and, after `mic_take`, `mic_recorded`, `mic_rms`, `mic_peak`, `mic_freq`.
`examples/hello/scenarios/mic.txt` (a part of hello's batches, `hello_mic_<backend>`, and of its check in headless
Chrome) "speaks" a 660 Hz tone file and checks the recording's length, rate, frequency and peak, the limit, the
meter in silence and a refusal.

### Streaming

For a live conversation ([Live session](live.md)) the microphone also hands its samples over while it records
(2026-11-14, released with 0.19.0): `MicDesc::stream`.

```cpp
mic.start({.sampleRate = 24000, .stream = true});   // no length limit; maxSeconds is not used
// every frame, after the app's mic.update():
std::vector<float> piece;
mic.takeStream(piece);                                // what this frame's update() made: about 400 samples at 60 Hz
live.sendAudio(piece);
mic.setStreamMuted(true);                             // silence goes on, the input stays open, level() still moves
```

- The same input, resampler, meter, permission and fake source as a recording; the samples go into a stream buffer
  instead (`takeStream(out)` appends and returns how many). Up to `MicDesc::streamBufferSeconds` (5 s, at most 60)
  are kept when nothing takes them, the oldest dropped beyond (`streamDropped()`).
- `setStreamMuted()`: silence in place of the input, so the timeline stays continuous, without closing the device
  (closing and opening take a job each and, on iOS, a session change). Kept across starts.
- `streaming()`, `streamedSeconds()` (also `seconds()` in this mode). `stop()` ends it: what the resampler held goes
  into the stream, the state is `Finished`, and `takeRecording()` gives a recording without samples (its `error` and
  `droppedFrames`).
- The fake source feeds a stream at the pace of `update(dt)`: a scripted run with long frames streams faster than
  real time, in bigger pieces (`audio.mic_stream_fast_pace`).

### The manual check

Not run by the automated checks or by agents: it opens the real input and, the first time, shows the system's
prompt. In a terminal on the Mac, after a release build:

```sh
build/release/examples/hello/hello --mic-check 5
```

A window with the sample opens (its panel shows the state, a level bar and the seconds). The terminal prints:

```
mic-check: permission not asked          (or granted, when the terminal already has access)
mic-check: permission asking             (the prompt: "Terminal" would like to access the microphone)
mic-check: permission granted
mic-check: recording 5.0 s, speak now
mic-check:  0.00 s  level 0.000  |                                        |
mic-check:  0.25 s  level 0.004  |                                        |   (a quiet room: about 0.001 to 0.02)
mic-check:  1.50 s  level 0.310  |############                            |   (speech: about 0.1 to 0.8)
...
mic-check: recorded 5.00 s at 16000 Hz from '<the input's name>' (Core Audio, 48000 Hz): rms ..., peak ..., 0 input frames lost
mic-check: wrote mic_check.wav (160044 bytes) in the user directory (~/Library/Application Support/Quench/Quench Hello/ unless --user-dir)
```

and quits with exit code 0. `mic_check.wav` plays back what was said (16-bit mono 16 kHz, 5 s, 160044 bytes). A
refusal prints `mic-check: no recording (denied)` with where to change it and exits with 1. Check: the level moves
with the voice, the length is the one asked for, nothing is lost, and the WAV sounds right.

## Weather sounds

`audio::WeatherAudio` (`quench/audio/WeatherAudio.h`, in `quench_audio`, headless) plays the weather's sounds from
numbers a game gives it once per frame (`WeatherSoundState`: the precipitation at the listener, the distance to the
nearest rain, the cover over the listener, the snow's share of the precipitation, the wind's speed;
[Weather](weather.md#the-rains-sound)), and thunder for the flashes a game passes on. Stage 13 part 2 has the rain,
part 3 the snow's quiet, part 4 the wind and the thunder ([Weather](weather.md#wind)):

| Layer | Default sound | Gain |
|---|---|---|
| `RainLight` | `quench/weather/rain_light.wav`: fine drops, most energy above 2 kHz | the loudness times the light share, times 1 - 0.65 x cover |
| `RainHeavy` | `rain_heavy.wav`: dense, broad, the loudest | the loudness times the heavy share, times 1 - 0.65 x cover |
| `RainFar` | `rain_far.wav`: a low rumble, most energy below 700 Hz | rises to 1 as the nearest rain comes from `farDistance` (4 km) to 0 m (squared), fades out as rain starts at the listener (gone at precipitation 0.1), halved under cover |
| `RainCover` | `rain_cover.wav`: drops drumming on a roof, close dull thuds | the loudness times the cover |
| `WindLight` | `wind_light.wav`: a soft rush with a leafy rustle, swelling slowly | the wind's loudness times the light share, halved under cover |
| `WindStrong` | `wind_strong.wav`: a roar with a howl that rises and falls | the wind's loudness times the strong share, halved under cover |

The rain `p` is the precipitation times 1 - the snow's share: snow falls without a sound (sleet at share 0.5 and
precipitation 0.6 plays as rain at 0.3), and falling snow at the listener muffles the distant layer (times
1 - 0.6 x the snowfall). The loudness is `sqrt((p - 0.02) / 0.98)` above a trace of 0.02; light and heavy crossfade
at equal power (their squares sum to the loudness's) between rain 0.25 and 0.75. Under a roof the rain around is
still heard, at 0.35 of its gain (`kOpenUnderCover`), with the roof's drumming over it (until 2026-11-10 the roof's
layer alone played there). `WeatherAudio::targetGains` gives these rules
for a game that plays its own sounds. The wind's loudness is `sqrt((v - 1) / 19)` for a speed `v` from 1 to 20 m/s
(`WeatherSoundState::wind`: `|Weather::windAt|` at the listener, so its gusts swell it), light and strong
crossfading at equal power between 6 and 16 m/s. Each layer follows its target over `smoothing` (0.5 s), starts (fading in)
when it becomes audible and stops after two seconds of silence; the layers play on a bus (`effects` by default) at a
volume of their own.

**Thunder:** `WeatherAudio::strike(distance, brightness)` for each flash of `Weather::strikes` a game passes on once
plays its thunder `distance / kSpeedOfSound` (343 m/s) later by `update()`'s clock, as one-shots on the same bus: the
near clap (`thunder_near.wav`, with its crack) and the far rumble (`thunder_far.wav`) at equal power from 1 to 5 km,
the gain `1 / (1 + distance / 1.5 km)` times the brightness and `1 - 0.3 x cover`, nothing beyond
`WeatherSoundDesc::thunderReach` (25 km); `thunderGains` gives the rule. At most `kMaxThunder` (16) wait, the
farthest dropped; `thunderWaiting()` and `thunderPlayed()` count them, `setThunderSound` replaces one.

A game **replaces** a layer with `setSound(layer, path)` or `WeatherSoundDesc::sounds` (a playing layer crossfades
into the new sound), silences it with an empty path, or turns the object off (`setEnabled(false)`: its sounds fade
out) and plays its own sounds from the same numbers. The sounds are assets: a hot-reloaded file crossfades into its
new data. It runs on the game thread only and plays, fades and restarts sounds through the `AudioSystem`; the audio
thread's rules hold (nothing of it runs there).

**The default sounds** are procedural loops (`tools/assets/make_weather_sounds.py`, Python's standard library,
CC0): the rain's 8 s and the wind's 4 s at 32 kHz, stereo, filtered as periodic signals and with drops placed around
the loop, so they have no seam. The CMake function `quench_weather_sounds(<name>)` (`cmake/QuenchCook.cmake`) writes
them at build time (about 10 s) and cooks them like any sound; a game lists `<name>` in
`quench_add_game(... COOKED_ASSETS ...)` to ship them.

The rain is made of noise only (since 2026-11-10; the user's report of the first version: "very strange,
synthetic", and under a roof "melodic"). Its drops were decaying sines, each at a pitch of its own, 500 a second
between 250 and 1500 Hz under the roof: a tune. Now a drop is a burst of noise a few milliseconds long through a
filter of its own (a click, a splat or a dull thud), somewhere between the two channels; under it lie a bed of
noise through second-order filters and a crackle of sparse impulses of very uneven size; the loudest drops are held
back (a soft limit at 5 to 7 times the loop's RMS) so that none is known again when the loop comes round, and the
loop's level drifts by 12 to 30 % along sines of whole cycles. The roof is 1400 small and 110 larger thuds a second
(low-passed between 400 and 2400 Hz, 1 to 5 ms) and the roof's body, the same two wide bands (190 and 410 Hz, Q 2.5
and 3) for every drop. Nobody has listened to the new loops yet: they were measured only.

`audio.weather_default_sounds` measures them (rms, peak, the energy below 700 Hz and above 2 kHz through one-pole
filters, the seam; 2026-11-10, this case alone, not the audio label):
light 0.060 rms, peak 0.413, 0.04 below 700 Hz, 0.54 above 2 kHz; heavy 0.130 rms, peak 0.621, 0.23 and 0.34; far
0.100, 0.80 and 0.02; roof 0.120, peak 0.691, 0.59 and 0.09; the light wind 0.050, 0.72 and 0.05; the strong wind
0.110, peak 0.682, 0.58 and 0.09; each seam smaller than the loop's own largest change over two frames. In the
averaged spectrum the roof's strongest bin stands 1.3 times over its third-octave neighbourhood (3.7 times in the
first version). The thunder is two one-shots (6 and 8 s) that end in silence: near 0.100 rms, peak 0.710, 0.94
below 700 Hz and 0.01 above 2 kHz; far 0.080, 0.98 and 0.00. The heavy rain's loop was 0.178 rms with a peak of
0.980 until 2026-11-08: heavy rain, a gale and near thunder together clipped once in the demo's windy storm. The
test runs in the Mac's builds (the host writes the sounds) and is skipped under Node.js and in the iOS Simulator.

## Offline mixing and captures

Without a device the app mixes on the main thread, on the frame clock: `--no-audio` (the mix is discarded),
`--audio-capture FILE.wav` (the whole mix is kept and written at exit as 16-bit stereo WAV) or a device that failed
to open (a warning, then as `--no-audio`). `AudioSystem::mixOffline(seconds, out)` mixes the frame's time step
(whole frames, the remainder carried to the next call). In offline mode streams are opened and refilled on the main
thread as the mix needs them, so once the sounds are loaded the result does not depend on thread timing: in a
deterministic run (`--script`, `--capture`) the same script writes the same WAV file on every run (the demo's audio
WAV was byte-identical between Metal and Vulkan and between Debug and Release). Sound loads still finish in real
time, so a script waits for its sounds (the demo's `sounds_ready`) and starts its measurements from a fixed time.
An offscreen run that names a device (`--audio-device null`) is not such a run: the device plays in real time while
the scenario's clock advances a fixed step per frame, however fast the frames render, so a fade timed by the
scenario seems longer by the run's speed (a 0.5 s stop of the demo's music took 1.4 to 1.75 s of scenario time on
the M4 Pro, and 0.5 to 0.625 s with the mix on the frame clock; 2026-12-03). Time fades in a run without a device.

Scenarios with an `audio_measure` command keep the last 4 s of the mix (`setMonitor`; the copy cost hello's frame
thread about 6 µs at the median, so other scripts, the benchmarks among them, do not);
`audio_measure S [MIN_HZ MAX_HZ]` measures the newest S seconds: RMS per channel and of both, peak, and the strongest frequency (a Hann-windowed FFT
of up to 65536 frames with the peak interpolated between bins, `audio::dominantFrequency`), and sets the
`audio_rms`, `audio_rms_l`, `audio_rms_r`, `audio_peak`, `audio_freq`, `audio_freq_level` and `audio_measured`
values; the `audio_*` counters (voices, sounds, pending, streams, played, stolen, rejected, failed, underruns,
clipped, device) are always readable ([App shell](app.md#scenarios)). `encodeWav` writes 16-bit PCM or 32-bit float
WAV files.

## Statistics

`AudioSystem::stats()`: voices mixed in the last render and the limit, those through the HRTF, handles alive,
pending sounds, open streams,
counters (played, stolen, rejected, dropped, failed, refused, underruns, clipped samples, frames mixed), and the
average time of one `render` call with its share of real time (`mixMs`, `load`, over the last half second of
audio). The demo's panel shows them (the mix time is hidden in deterministic runs, which compare captures).

## Demo and tests

The demo's "Audio" section ([Engine demo](demo.md#sections)): a head with ears at the listener (it faces the way the
camera looks), an emitter circling it at ear height (a motor loop), a fly-by at 30 m/s (a siren, with Doppler), a
tone the demo computes (a `Generator`), music A and B with a 2 s crossfade, bus sliders with mute and meters, pause
of the effects bus, a ping on the ground where it is clicked, a burst of 40 pings for the voice limit, and a reverb
(off by default; a `reverb` bus under `effects` that the 3D sounds send to at 0.4, and a room size slider), and an
HRTF switch under "Headphones" (off by default; the panel then shows the HRTF voices). Its sounds
are procedural: `tools/assets/make_demo_sounds.py` (Python standard library, CC0) writes `motor`, `siren`, `ping`,
`music_a` and `music_b` as WAV files into the build tree at build time, and `quench_cook_assets(... SOUNDS ...)`
checks and copies them. Its mix checks (`examples/demo/scenarios/audio_tone.txt`, `audio_flyby.txt`,
`audio_music.txt`, `audio_reverb.txt` and `audio_hrtf.txt`, parts of the batches) measure levels and
frequencies of the mix: the tone at 2 m (RMS 0.0625 and 1000 Hz), panned to the right, the three attenuation models
at 8 m, a pitch glide, the fly-by approaching (481 Hz from a 440 Hz siren fundamental) and receding (405 Hz), both
music tracks and the crossfade, a muted bus, no underruns or clipping, stealing, and the reverb (silence 0.1 to
0.2 s after the tone's fade without it; with it at room size 0.8 the tone at 0.0733 RMS, its tail 0.0111 RMS after
the fade and 0.0006 a second later, -25 dB; at room size 0.2 under 0.0001 a second after the fade), and the HRTF (a
1 kHz tone 2 m to the left: panned 0.0884 RMS left and silence right; through the HRTF 0.1146 and 0.0529; to the right
0.0549 and 0.1095; one HRTF voice, none after switching off). The section's capture check
(`audio.txt`) runs in the batch of every backend (Metal, the native Metal backend, Vulkan through MoltenVK); the
batches write no WAV file, so the backends' mixes are no longer compared byte for byte (`demo_audio_wav_match` is
gone).

Tests (`tests/audio/`): `audio.*` (38 cases, headless, also under Node.js: spatial formulas, bus gains, click-free
ramps, resampling and pitch, Doppler, panning and attenuation in the mix, voice stealing, one-shots and loops,
pause, handles, offline carry and the monitor, `PcmStream`, the thread stress case, no allocation in render, the
reverb (bit-exact when unused, decay by room size), the HRTF (left and right at two rates, bit-exact when off, the
voice cap, a moving source switched on and off), the opt-in mix cost, streams across chunk
boundaries, on jobs, gapless loops, crossfades, Vorbis streams, loops and music, missing files, decoders and their
errors, the sound asset type, the analysis functions; the weather's sounds: their gains, a mix of sine layers by its
strongest frequency with a game's sound, a hot reload, a bus and off, and the default loops measured, a case that
skips where the build has no Python; the microphone's recording side with the fake source: `mic_ring_buffer`,
`mic_ring_buffer_threads` (2 million frames through the ring from another thread, in order; skipped without
threads), `mic_resample_to_16k` (1 kHz at 48 and 44.1 kHz in, 1000 Hz within 1 Hz out at 16 kHz, the length and the
RMS kept), `mic_resample_filters_aliases`, `mic_level_meter`, `mic_length_limit`, `mic_wav_round_trip` (decoded back
within 1/16384), `mic_fake_source_from_sound` (the FLAC tone in, 440 Hz out), `mic_permission_states`) and
`audio_device.*` (`mic_null_device`: the microphone's open and close jobs, the capture callback and the limit on
miniaudio's null backend, which needs no permission; `null_device`: the null backend renders and suspends;
`default_output`: plays 0.5 s of a quiet 440 Hz tone through the default output, only with
`QUENCH_TEST_AUDIO_DEVICE=1` in the environment; `audio_session_category`: iOS only). No automated test plays
through the speakers and none opens a real input: the app tests and capture checks run offscreen, where the mix is offline
([App shell](app.md#offscreen-runs)), or with `--audio-device null` or `--audio-capture`. The test
decoder files (`tests/audio/data/`, a FLAC and an MP3 tone and an Ogg Vorbis loop) are CC0, made with sox (with
libvorbis) and lame (`CREDITS.md` there). `audio.decode_vorbis` decodes the loop (1 s, 440 Hz left and 880 Hz right
at quality 3, 8.6 KB) to exactly its 48000 frames, 38.97 dB (left) and 37.99 dB (right) of signal to error against
the sines it was encoded from.

## Platforms

- **macOS**: Core Audio through miniaudio; the tests and the demo's checks run on the null backend or offline. No
  run in this stage opened the default output (`audio_device.default_output` is opt-in and was not run). The user
  listened to the demo's weather sounds (rain, wind, thunder) on 2026-11-08 ("yes, everything is fine"), to nothing
  else yet.
- **iOS Simulator**: built and tested (`ios-sim-tests`: the audio and audio device cases, the session category
  case included). No test opened a real output there, so session activation, interruptions and route changes have
  not run; not listened to.
- **iPhone**: built (`ios-device-release`); not run in this stage. On the iPhone 17 the user listened to the demo's
  weather sounds (2026-11-08: fine). The silent switch, interruptions and route changes need the device and the
  user.
- **Web**: the mixer, decoders and analysis run under Node.js (`wasm-node`, single-threaded, without device I/O).
  In a browser build (the `web` preset, 2026-11-10, experimental) the device is miniaudio's Web Audio backend: a
  `ScriptProcessorNode`, so the mix runs on the page's main thread (not an `AudioWorklet`, which needs threads), and
  the browser starts it only after a user gesture. It opens in Chrome on the Mac (headless: 48000 Hz, periods of
  512 frames); nobody has listened to it, and underruns under load were not measured. No null device there:
  `--no-audio`, or an offscreen run, mixes offline.
- **Microphone** (2026-11-13): run on the Mac with the fake source (the unit tests, hello's `mic` part on the three
  backends) and on miniaudio's null backend (`audio_device.mic_null_device`); its headless tests under Node.js; the
  `getUserMedia` path in headless Chrome on the Mac with Chrome's fake media device and fake prompt
  (`examples/hello/scenarios/mic_web.txt` in `tools/check.sh step web`: granted, about a second of Chrome's test
  tone recorded, 1.024 s at 16 kHz from its 48 kHz, level up to 1, RMS 0.139, and 0.5 s exactly at the limit). No
  real input has been opened by anyone yet: Core Audio's capture, the macOS prompt and the manual check
  (`hello --mic-check`) are the user's to run. iOS is only compiled (not built into an app, not run).

## Limitations

- **Not listened to**: every check is numeric (levels, frequencies, counters, click steps); how it sounds on the
  Mac's speakers, headphones and the iPhone is for the user to judge. Only the weather's sounds have been listened
  to (the user, on the Mac and the iPhone 17, 2026-11-08: fine).
- **3D**: panning or the HRTF; no occlusion, obstruction or distance filters; one listener; no virtual voices (a
  stolen or rejected sound is gone).
- **Weather sounds**: rain, wind and thunder, snow silent, one set of layers for the
  listener, not per surface (leaves, puddles, metal), not placed in 3D; the cover is the camera's
  (`RenderStats::rainCover`) unless the game gives its own. The default loops are procedural noise, measured, and
  listened to by the user in the demo on the Mac and the iPhone 17 (2026-11-08: fine).
- **HRTF**: one generic head (the KU100 dummy head), not chosen per listener; no near-field responses (the same
  filters at any distance); its voices go to the first sounds that need one, not by priority or loudness. The
  table's onsets at -70 degrees are uneven (the far ear under the torso), so directions interpolated near that ring
  are less exact than elsewhere. Other sample rates use the table resampled linearly. Checked by numbers only (level
  and time differences, bit-exactness, steps, cost); nobody has listened to it, so whether front and back, above and
  below are told apart, and how it sounds, is not known.
- **Reverb**: one algorithm (Freeverb), set by hand per bus: no early reflections from geometry, no zones or
  automatic blending between rooms, no pre-delay, one send per sound. A reverb bus at a rate outside 22050 to
  176400 Hz is silent. Checked by numbers only (decay times, levels, bit-exactness); nobody has listened to it.
- **Formats**: WAV, FLAC, MP3 and Ogg Vorbis; no Opus. The MP3 decoder keeps the encoder's delay and padding (the
  test file decodes to 12672 frames for 11025 encoded), so gapless MP3 loops are not gapless: loop WAV, FLAC or
  Vorbis files. Vorbis: one logical stream per file (stb_vorbis does not decode chained streams), and the
  start-of-stream sample truncation of a file whose first granule position is not 0 is ignored (stb_vorbis' limits).
  Only a file from libvorbis (through sox) was tried. A streamed Vorbis loop opens its decoder again at every loop
  point, on the stream's job (miniaudio's push mode seeks back that way); the cost of that was not timed.
- **Resampling** is linear interpolation (some aliasing at high pitch; cheap). The cook does not resample.
- **Microphone**: the default input only (no device selection), mono only, no echo cancellation, noise suppression,
  gain control or voice activity detection; one recording at a time; the opening's latency on real devices is not
  measured; the macOS permission is read once per run; iOS not run. The recording is kept whole in memory.
- **Offline mode** decodes streams on the main thread (meant for tests, captures and `--no-audio`, not for play).
- **Mix time** is measured per `render` call on the audio thread; there is no per-bus or per-voice profile.
