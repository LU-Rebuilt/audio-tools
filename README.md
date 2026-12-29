# audio-tools

LEGO Universe audio tools. Extract and convert FMOD's FEV event files and FSB sound banks, compare, play and edit them, and edit the sound sequences from before FMOD.

> **Note:** This project was developed with significant AI assistance (Claude by Anthropic). All code has been reviewed and validated by the project maintainer, but AI-generated code may contain subtle issues. Contributions and reviews are welcome.

Part of the [LU-Rebuilt](https://github.com/LU-Rebuilt) project.

## Tools

### fsb_extract

Extract audio samples from encrypted FMOD FSB4 sound banks.

```
fsb_extract <input.fsb> [output_dir]
```

Decrypts the FSB using the FMOD project password, then writes each sample exactly as the bank stores it. The extension names the codec: the game's banks hold `.mp2` and `.pcm`. Samples of the same name get their number in the bank added (`Name_17.mp2`). To get playable audio with the original file names, use `fmod_extract`.

### fev_downgrade

Convert FMOD Designer 4.36+ event files (FEV version `0x00450000`, the RIFF container used by the pre-release 1.11 assets, which were built with FMOD 4.36.04) to the version `0x00400000` FEV1 that the 1.10.64 client's FMOD Ex 4.32 loads. The FSB sound banks load unchanged.

```
fev_downgrade [--language N] [--allow-lossy] <in.fev> <out.fev>
fev_downgrade [--language N] [--allow-lossy] --dir <in_dir> <out_dir>
```

Settings version `0x00400000` cannot express (the newer Designers' play modes, also those of music segments, 3D position randomization minimums, auto distance filtering) make the conversion fail unless `--allow-lossy` is given, in which case each dropped setting is printed. `--dir` converts a whole tree and copies files that are already `0x00400000`.

### fdp_export

Turn a LEGO Universe FEV, and the FSB banks next to it, into an FMOD Designer 4.32 project that Designer can open, edit and build. Designer 4.32.09 is the Designer generation that wrote the 1.10.64 client's audio.

```
fdp_export [--fsb-dir DIR] [--language N] [--allow-lossy] [--silent-audio] <in.fev> <out_dir>
```

**Output.** It writes `<out_dir>/<project>.fdp`, and every audio file the project uses at its original path under `<out_dir>`. That covers the sound definitions' waveforms and the interactive music's segment files.

**Audio.** Each file is decoded from its FSB sample with ffmpeg, which must be on `PATH`. If ffmpeg is missing, or a sample can't be decoded, the export fails (`--allow-lossy` accepts samples that can't be decoded and leaves them silent). It is written in the format its name says (`.wav`, `.aif`, `.ogg`, `.mp3`). Each file gets its source file's length and loop region back (lu-assets `fsb_source`: from the sample's length and loop points, the FEV's length, and whether a looping sound plays it), so Designer writes the same sample headers back. A loop region is written as a WAV `smpl` loop; Designer 4.32 reads none from AIFF, and no LU AIFF sample has one.

**Wrong bank indices.** Some FEVs from 0.190.28 to 1.4.49 hold indices that point at another file's sample. When exactly one sample of the bank carries the file's own name, that one is used, and a `note:` line names the sample the game really played. No 1.10.64 or 1.11 file needs this.

**`lu_audio_sources.tsv`** lists every decoded file with its MD5 and the bank sample it came from. `fsb_splice` uses it to put the shipped audio back after a build.

**`--silent-audio`** writes placeholders instead of decoding. They are near-silent, and each one has the length the FEV needs. Use it for build round-trip tests.

**Inputs from other versions.**
- Newer RIFF files (`0x00450000`) are downgraded first. Global play modes of music segments are kept, with a `note:` line: such a project needs Designer 4.35 or newer. 1.11's `Music_Global` has two. `--language` and `--allow-lossy` work as for `fev_downgrade`.
- Older FEVs (`0x003a0000` and up) export as they are.
- Each setting Designer 4.32 cannot build as the FEV has it is changed to the nearest buildable one and printed as `CHANGED:`.

**Absolute paths.** Files with absolute (`Z:\...`) paths go under `_drives/<letter>/`. Files with UNC (`\\server\share\...`) paths go under `_unc/`. Map those folders to the drive, or to the prefix's `dosdevices/unc` under Wine, before building.

**Music lengths.** After writing the files, it checks that every music segment gets its length back, both when the project is built as it is and after someone has built and saved it in Designer, which rounds the lengths it notes. If one would not, it prints a `MUSIC LENGTH:` line and fails; `--allow-lossy` accepts it. (0.189.15's music has one such segment: the game's own file is 2 s shorter than its FEV says.)

**Round trip.** `fmod_designercl.exe -pc -b <dir> <project>.fdp` builds the project back:
- All 42 of the 1.10.64 client's FEVs come back byte-identical, music included.
- The rebuilt FSB headers match the originals.
- Only the re-encoded audio bytes differ; `fsb_splice` puts the shipped audio back.

The FEV-to-project mapping is documented in lu-assets `src/fmod/fdp/README.md`.

### fsb_splice

Put the shipped encoded audio back into the banks Designer built from an `fdp_export` project, so a rebuild re-encodes only the sounds you changed.

```
fsb_splice [--key KEY] <project_dir> <original_fsb_dir> <built_dir> <out_dir>
```

- `project_dir` is the `fdp_export` output, with its `lu_audio_sources.tsv`; `original_fsb_dir` is the game's folder it was exported from, with the banks and the `.fev`; `built_dir` is Designer's `-b` directory.
- For each built sample whose source file still has the MD5 `fdp_export` wrote, the sample gets the shipped sample's encoded data, length, loop points, mode, frequency and channel count back. Its name, position and the project's settings for it stay as Designer built them. Added and edited files, and samples whose codec, quality, sample rate or loop setting the project changed, keep Designer's encoding.
- Both header checksums are recomputed when the built bank had them. The output is encrypted with the built bank's key, or with `--key`.
- The FEV is copied to `out_dir` too. Designer keeps 6 digits of each number when it saves a project, which rounds a few effect curve points in `ui`, `Weapons` and 1.11's `Ambience_Forbidden_Valley`; `fsb_splice` gives those points their digits back from the game's `.fev`, and leaves any you moved or added. It says whether the result is identical to the game's.

**Results.** Every unchanged project rebuilds its banks byte-identical to the shipped ones: export, a full Designer build, then `fsb_splice`.

| Client | Designer | Banks | Samples |
|---|---|---|---|
| 1.10.64 | 4.32.09 | 96 | all shipped audio, none re-encoded |
| 1.11 pre-release, RIFF FEVs | 4.36.04 | 76 | all shipped audio, none re-encoded |
| 1.11 pre-release, older FEVs (VO, Music_Front_End) | 4.32.09 | 31 | all shipped audio, none re-encoded |

- The 1.10.64 count is every bank an FEV uses. Its other two `.fsb` files are used by no FEV.
- Interacts and ambience_ninjago need their `_drives/z` folder mapped to `Z:`.
- Editing one file of a 28-sample bank re-encodes only that sample.
- Banks with no `.fsb` in the game files (Build The Flag, Pirate Shooting Gallery, Forbidden Valley) have nothing to splice.

### fmod_extract

Extract every sample of a client's FSB banks into the folder tree NetDevil's sound designers built them from.

```
fmod_extract [--raw] [--verify] [--no-audio] <audio dir | .fev | .fsb>... <out_dir>
```

**Where files go.** A bank keeps only 29-character sample names; the FEVs that play its samples keep the file paths. Each sample is written at its path below `Audio/Source`, whichever of the three path forms its FEV uses, so files from all projects meet in one tree:
- `Source/<path>`: a sample a FEV names.
- `_other/<path>`: named by a FEV, but outside `Audio/Source`.
- `_unnamed/<bank>/<index>_<name>.wav`: no FEV names it (older FEVs' interactive music, sounds no sound definition plays, banks no FEV uses). When the sample name keeps its extension (older Designer builds), the file is `_unnamed/<bank>/<name>`.

A file several banks share is written once. Audio is decoded as for `fdp_export`, to the source file's length.

**`manifest.json`** lists every bank and sample: all header fields, every FEV name for the sample, the source length, and where the file went. It also records whether the bank checksum follows from the FEV file names and whether the header MD5 recomputes.

**`--raw`** also writes each sample's encoded data exactly as the bank holds it, to `Raw/<bank>/<index>.mpeg|.pcm`. **`--verify`** (with `--raw`) then rebuilds every bank from the manifest and the raw data alone, computing both header checksums, encrypts it and compares it with the original. All 98 banks of the 1.10.64 client rebuild byte-identical.

### FMOD Diff

![FMOD Diff comparing the weapon sounds of two client versions](docs/images/fmod-diff.png)

See what changed between two `.fev` files, or two FMOD Designer projects (`.fdp`).

**The app** runs on Windows, macOS and Linux, and its download needs nothing else installed:
- Windows: `fmod_diff_app.exe`
- macOS: `FMOD Diff.app`. It is not signed by a known developer, so open it the first time with a right click, then Open
- Linux: `FMOD_Diff.AppImage`

Choose the two files or drop both on the window; the one saved first becomes "before". Every setting that differs is listed under its event, sound definition, music segment and so on, and can be searched and copied. The list updates by itself when either file is built or saved again. File > Save as web page makes a page to send to someone.

**The command** does the same in a terminal, or opens the page in the browser. It exits with 0 when the files are identical, 1 when they differ and 2 on an error.

```
fmod_diff [--text | --html FILE] [--all] <before> <after>
```

**FMOD versions.** It reads both versions LU used, 4.32 (1.10.64) and 4.36 (1.11), and older `.fev` files, and can compare one version against another. What the two formats store differently is compared by meaning. Settings that only one of the files has, on most of its objects, are taken for those that only one Designer version writes. They have a closed section of their own, grouped by setting; the ones with an unusual value are listed with the real changes.

**Projects.** Changes that only matter inside Designer are in a closed section, which opens to show them all (`--all` prints them with `--text`): window positions, notes, timestamps, other platforms' settings, and the names of music segments and themes, which a `.fev` does not hold.

**Rounding.** Designer keeps 6 digits when it saves a project. A few of LU's effect curves have more, so building `ui`, `Weapons` or 1.11's `Ambience_Forbidden_Valley` after saving it in Designer moves some points by less than a millionth. That can't be heard, FMOD Diff lists it in a section of its own, and `fsb_splice` undoes it.

**Length warning.** Designer makes a music segment as long as its longest file, rounded to the nearest beat. When it saves a project it notes each file's length to 6 digits, and later builds use that note. A file whose length is right at half a beat can therefore make its segment one beat longer after the project is saved, with nothing changed by hand. FMOD Diff names any such segment.

### LU Audio Editor

![The LU Audio Editor playing a sound sequence at a distance](docs/images/audio-editor.png)

Open, play, edit and save sound sequences (`.seq`). They come from an early client, from before the game moved to FMOD: each is a small file that says which sound plays, how loud, how fast, whether it loops, and from how far it is heard. The program also plays and edits the game's FMOD projects (`.fev` with its `.fsb` banks), see [below](#fmod-projects).

| You can | How |
|---|---|
| Open one file, or a folder of them | File menu, or drop it on the window. A client's own folder works too; the program finds `res/audio/scripts` in it |
| Search a folder | By file, sound, kind, length or loop. Files whose sound is missing are marked, and can be shown alone |
| Change the sound | Type its name (the program suggests the ones there are) or choose the file. The length follows the sound |
| Change the rest | Start time, frequency and volume with their random amounts, loop with its delays, inner and outer sound cone, kind, position, length |
| Listen | Play (F5) and Stop, with frequency, volume, chance and loop as the file says, and at a distance you choose |
| Make new files | New sequence, Duplicate, Save as |
| Go back | Undo and redo for every change. The program asks before changes are lost |

**The download** needs nothing else installed. As with FMOD Diff, open the macOS app the first time with a right click, then Open:
- Windows: `audio_editor.exe`
- macOS: `LU Audio Editor.app`
- Linux: `LU_Audio_Editor.AppImage`

**Sounds.** A sequence holds only the name of its sound, without folder or extension. The program looks in every folder below the `audio` folder that the sequence is in, for `.ogg`, `.wav` and `.mp3`. If there is no such folder, it looks beside the file. Sound > Sound folder… chooses another place. When several files have the name, an `.ogg` comes first, then the one in the fewest folders; the window names the others.

**What is kept.** A file you did not edit saves byte for byte. The original editor also saved addresses and the state of the moment. The program does not show those, and keeps them as they are.

**How it plays.** The files hold numbers, not how the game used them. The shipped lengths show that the start time is a wait before the sound. The rest is this program's choice, not taken from the game:
- A random amount is up to that many percent more or less, new for every round of a loop.
- A loop waits after the end of the sound: the restart time, plus anything up to the random time.
- Between the inner and the outer cone the volume falls in a straight line.
- The volume never goes above 100 %.
- The stored length does not stop a sound. For many stereo sounds the shipped files have twice the real length.

The format is documented in lu-assets `src/netdevil/audio/seq/README.md`.

#### FMOD projects

![The LU Audio Editor playing an event of an FMOD project](docs/images/audio-editor-fmod.png)

Open a `.fev`, or a folder of them: `res/audio`, or the client's own folder. The banks have to be beside the `.fev`, as in the client. Encrypted banks open as they are.

| You can | How |
|---|---|
| Browse | Event groups and events, sound definitions, categories, banks with their samples, reverb definitions, and the cues, themes, segments and links of interactive music |
| Search | By name, over the whole project |
| Read every setting | With FMOD Designer's names and units. Numbers that Designer does not show are under "As stored in the file" |
| Play an event | Play (F5), a slider for the distance and one for each parameter. Key off lets go of a sustain point |
| Play the music | Select a cue or theme, then Begin (F5). More under "Interactive music" below |
| Play a sound | Any sample of a bank, sound definition or music segment |
| Change a setting | Double-click its value. With several events, categories or sound definitions selected (Ctrl or Shift), the change goes to all of them |
| Create, copy, rename, move, delete | Right-click an entry of the project or of its settings, or press Edit |
| Draw an effect's curve | Double-click the effect in the settings |
| Replace a sound | Select it in a bank, sound definition or music segment, then Replace sound… |
| Add a sound | Right-click a bank, then Add sound… |
| Export a sound | Export as WAV…, with the loop marked in it |
| Go back | Undo and redo for every change, also after saving |

The program decodes the banks' MPEG and PCM samples, all that LU's banks hold, by itself.

![Changing the volume of an event, with the list of changes before saving](docs/images/audio-editor-fmod-edit.png)

**Settings that can be changed:**
- Events: volume, pitch and their randomization, priorities, max playbacks and what happens beyond them, 2D or 3D with all 3D settings, sound cone, speaker levels, reverb levels, fade times, spawn intensity, oneshot.
- Parameters: range, velocity, seek speed, loop mode, key off on silence. Layers: priority. Sounds on a layer: start, length, start and loop mode, autopitch, fine tune, volume.
- Interactive music: volume and reverb; see below.
- Categories: volume, pitch, max playbacks. Sound definitions: play mode, spawn times and counts, volume, pitch and their randomization, trigger delay, position randomization, the weight of each waveform, and the shape and frequency of oscillators.
- Reverb definitions: room, decay, reflections and the rest of what Designer shows.

Values take FMOD Designer's units and ranges. What you do not touch keeps its exact stored value, also where the window shows it rounded. Sound definitions with the same settings share them in the file; one you change gets its own. Grey values cannot be changed: what a bank says about itself, and the few settings of effects besides their curves, parameter and mute. Names, categories, user properties and definitions of sounds have their own commands in the menu.

**Creating and arranging.** Each of these is one step to undo:

![A new event with an oscillator, two effects on its layer, and the editor for a curve in hertz](docs/images/audio-editor-fmod-create.png)

| Object | You can |
|---|---|
| Event groups, events | create simple and multi-track events, duplicate, rename, move to another group or up and down, delete, set the category (of several at once) and user properties |
| Layers, sounds on them, parameters | add, duplicate (not parameters), reorder, delete; choose the sound definition, the layer's parameter and the primary one; rename parameters |
| Effects | add all that FMOD Designer 4.32 has: volume, pitch, the pans, occlusion, speaker level, time offset, spawn intensity, the reverb levels, and FMOD's units such as echo, flange, chorus and the filters; mute, reorder, delete; edit their curves with the mouse or as numbers, in their own units |
| Sound definitions, their folders | create, duplicate, rename, move, delete; add sounds of the banks, silence, oscillators and programmer sounds, reorder them |
| Reverb definitions | create from one of FMOD's presets, load another preset, duplicate, rename, reorder, delete. They are only heard when the game asks FMOD for one by its name, which the 1.10.64 client never does |
| Categories | create, rename, reorder, delete. "master" and "music" have to stay |
| Banks | create with a first sound, add sounds, delete sounds that nothing uses, take an unused bank out of the project |

New objects have the settings that FMOD Designer gives them. What points to an object keeps pointing to it when it is moved or renamed. Before something in use is deleted, a list shows by what. A renamed or moved event keeps its GUID; a new one or a copy gets a new, random one.

Some effects only make sense for one kind of event: pan for 2D, and 3D pan level, speaker spread and occlusion for 3D. The program offers only those that fit, as Designer leaves the others out of the `.fev`. The client's own files use volume, pitch, pan, 3D pan level, occlusion, the simple lowpass and one highpass, and no oscillators, programmer sounds or reverb definitions.

A **programmer sound** comes from the game while it runs. The file only says that there is one, so the program cannot play it. The 1.10.64 client never supplies one: such a sound should stay silent in the game.

**Reverb in the game** comes from `NDAudioMixer.dat`: a category that has a reverb there gets it with the values of the current mixer program, and only with the high audio setting.

**How the game finds events.** The 1.10.64 client goes by an event's GUID and nothing else:
- An event that the game uses can be renamed and moved, and so can the groups around it.
- A deleted event is silent wherever the game uses its GUID.
- A new event is heard once something in the game names its GUID. Right-click the event, then Copy GUID: that gives it as the client's database has it, such as `{3b37b5fb-524e-4eef-85f8-90618b15085b}`.
- New events belong in a `.fev` that the game has. It loads a fixed list of them, so one with a new name is never loaded. If one of the list is missing or broken, there is no sound at all.
- Categories, music cues and event parameters are found by name, where upper and lower case count. Those that the game uses have to keep their names.

**Check for the game**, in the menu Sound, looks for what the game trips over. The same check runs before saving, and asks only if there is something; you can save all the same.

| Problem | What the game does |
|---|---|
| An event directly in the category "master" | No sound at all, in the whole game |
| Two events with the same GUID, in this file or in another `.fev` that the game loads with it | The same |
| A `.fev` around this one that cannot be read | The same |
| The user property NDAudioMixerProgram is not a string, or NDAudioMixerProgramAOE not a float | Probably the same |
| Two events with the same path | Risky: the game asks FMOD for each event by its path once |

The client's own files have none of these. The other `.fev` files are those in the same folder, or in all of `NDAudio` if the project is in there. The `VO.fev` files of the languages share their GUIDs; the game loads one of them.

The program does not put events into "master" itself. A new event gets the category that most events around it have. Before a category is deleted, you choose another one for its events. If there is no category below "master", the program offers to create one.

**Adding a sound** works like replacing one, below: an `.mp3` or `.mp2` with a constant bitrate goes in as it is. It gets the place in the bank that FMOD Designer would give it, and a new sound definition if you like. If another project in the folder uses the same bank, the program refuses, because the numbers of the samples would change for it.

**With ffmpeg.** If `ffmpeg` is installed and found on the PATH, the program offers to encode a `.wav` or `.ogg` as MPEG Layer II, with the bitrate, frequency and channels that most sounds of the bank have, or others you choose. The bank then stays small. Nothing else needs ffmpeg, and it does not come with the program.

**Replacing a sound.** The sample keeps its name and place, so everything that plays it plays the new sound. Before it goes in, the program lists what differs in channels, frequency, length and encoding, and which events, sound definitions and music segments use it. The lengths that the project notes follow. FMOD cannot play MPEG and PCM in one bank, and all banks of 1.10.64 are MPEG, so the kind of file matters:
- `.mp3` and `.mp2` with a constant bitrate go in as they are, without encoding them again, and the rest of the bank stays as it is. This is the best choice for nearly every bank. `ffmpeg -i sound.wav -b:a 192k sound.mp2` makes one from a `.wav`.
- `.wav`, `.ogg` and other `.mp3` files become 16-bit PCM. Without ffmpeg, or if you choose so, all other samples of an MPEG bank then have to become PCM too. They sound the same, but the bank gets about 5 to 10 times as large. The program asks first, and refuses above 1 GB.
- A loop marked in a `.wav` is used. Encoders put some silence before the sound of an `.mp3` or `.mp2`, so a loop made from one can have a gap.

**Saving.** Only files that changed are written: the `.fev`, and each bank with a new sound. A list shows them first with every change: what was created, deleted, renamed and moved, then settings and sounds. What only follows from those is in closed parts of the list. It warns when the files are in a game folder. The first time a file is overwritten, the old one stays beside it as `NAME.before-edits.fev` or `.fsb`. The program writes everything beside the old files, reads it back and compares it, and only then puts it in their place; if anything fails, the old files stay. Encrypted banks stay encrypted. A project you did not edit saves byte for byte. In another folder, Save as writes the banks that did not change only if you ask for it. A write-protected file is not overwritten: a client's files often are.

**What an event plays.** Its layers, each sound where the parameter reaches it; the play mode and weights of sound definitions, with "don't play"; volume and pitch of event, category, definition and sound, with their chance; loops, delays and spawning; fades and crossfades; all effects of the layers but one, in their order; oscillators; the speaker levels; the volume and direction of 3D events. Two sliders set where the event is.

How this was measured: test projects and a sample of LU's own events were played by the game's version of FMOD, and level, pitch and timing compared with this program. FMOD's effect units were measured one by one with impulses, tones and noise; the program makes their sound itself, nearly all of them to within 1 %. Stereo speakers are assumed.

**What it does not.** One event plays at a time, so limits on how many may play at once have no effect. Anything else that is missing or simplified is listed for each event, under "Not played", "Approximated" and "Position in the world". The main ones:
- The effect "SFX Reverb": how FMOD makes it is not known.
- Reverb Level and the wet part of Reverb Balance, and reverb definitions: FMOD has that reverb only while the game asks for one.
- Programmer sounds, which only the game has.
- Surround pan is a little off between the middle and the speakers, by up to 5 % of the full level.

**Position in the world.** What the place of a 3D event does beyond distance and direction has a list of its own, with only what the event's settings can make audible:
- The sound cone, scattered positions and the speaker spread.
- Doppler, which needs the event or the listener to move. Only the game does that.
- Occlusion. Most of LU's 3D events have a curve for it over the distance, and it makes them quieter here. FMOD can muffle them instead, if the game switches that on; a file does not say so.

Some events are silent up close, because their first sound starts further away. The window says from which distance.

#### Interactive music

![A theme of the client's music, with its segments and links, while it plays](docs/images/audio-editor-music.png)

A `.fev` can hold music that changes with the game, such as the client's `Music_Global`. The game begins and ends **cues**. A cue plays a **theme**, which is made of **segments** of sound, and **links** say which segment can follow which, and when. A **parameter** such as Intensity decides between them.

**Seeing it.** Under "Interactive music" are the cues, themes with their segments and links, parameters, timelines and scenes. For everything in a theme, the program draws the theme: a triangle marks where it can start, a dashed arrow has a condition. A click on a segment or an arrow selects it. A **scene** lists the cues and the themes they play. FMOD only looks at the scene with the number 1, and a cue that is not in it cannot begin. A `.fev` does not store the names of themes and segments, so they are called after their cue or first file, with their number.

**Playing it.** Select a cue or theme and press Begin. End, Prompt and the parameters do what the game can do, and more cues can begin while others play. The drawing shows where the music is. It keeps playing while you look at other parts of it.

**Changing it.** Double-click a setting, or right-click. Each is one step to undo:

| Object | You can |
|---|---|
| Cues | create, rename, duplicate, delete, choose the theme |
| Themes | create, duplicate with their segments, delete; set playback, default transition, timeout, crossfade and synchronization; choose start and end segments, their order and conditions |
| Segments | create, duplicate, move to another theme, delete; set tempo, time signature, beats to synchronize on, play mode and timeline; add, swap, reorder and remove files |
| Links | drag from one segment to another in the drawing to create one, or out of a segment and back for a loop; drag either end of an arrow to another segment; delete, change the condition, order, and whether they act at the segment's end, on a bar or on a beat |
| Scene | choose the theme that each cue plays, add cues to it and take them out |
| Parameters, timelines | create, delete; rename parameters |

A segment's files are sounds of a bank: add a new sound to a bank first. The length of a segment follows from its longest file, in whole beats. **The game finds cues and parameters by name or number**, so what it asks for does not play any more once it is renamed or deleted; the program warns first. It also lists what uses an object before deleting it.

How the music goes on was measured like the events: the order of segments, the times and the fades are those of the game's version of FMOD, in test projects and in LU's own music. Assumed are:
- the exact order of random playlists;
- how long a waiting transition holds in unusual cases, such as several themes that wait at once.

**What it does not:**
- give themes and segments names of their own, because the file has no place for them;
- create more scenes, because FMOD ignores all but the first;
- set the play modes that only newer versions of FMOD have.

### ndaudio_dump

Read, check and rebuild the client's NDAudio tables, `NDAudioMixer.dat` and `NDAudioMetaEvents.dat`. These hold the mixer programs (mix snapshots such as Death, Silence or Reverb_Cave), each category's volume, filter and reverb under each program, and the meta event sets that map abstract sounds (Footstep, Pet_Approval) to FMOD events.

```
ndaudio_dump [--fev <dir>] <file.dat>...       readable listing
ndaudio_dump --json [--fev <dir>] <file.dat>   the whole file as JSON
ndaudio_dump --build <in.json> <out.dat>       write a .dat from (edited) JSON
```

**`--fev <dir>`** checks the tables against every `.fev` under `<dir>`:
- each meta event GUID is looked up among the FEVs' events; the listing shows the event's path, or UNRESOLVED;
- each mixer category path is looked up among the FEVs' categories.

**Round trip.** JSON from `--json` rebuilds the identical file with `--build`.

The file layouts are documented in lu-assets `src/netdevil/audio/ndaudio/README.md`.

## Building

```bash
cmake -B build
cmake --build build -j$(nproc)
```

The programs with a window need Qt 6; without it only the command line tools are built. For local development:

```bash
cmake -B build -DFETCHCONTENT_SOURCE_DIR_LU_ASSETS=/path/to/local/lu-assets
```

## Tests

`tests/designer/resave_check.py` checks a project the way people use it: it opens, saves, builds and saves it in Designer's own window, then builds it again and compares the `.fev` with the game's. Run it after any change to `fdp_export`, at least on `Music/Music_Global`. It needs Linux, Wine and FMOD Designer, so GitHub does not run it.

`ctest --test-dir build` runs the unit tests of the shared decoding helpers and end-to-end runs of `ndaudio_dump` and `fmod_extract` on files the tests build themselves. It also tests the LU Audio Editor, without a screen or a sound device. Four environment variables add runs on real data, skipped when unset:
- `LU_CLIENT_DIR=<client root>`: every bank of `res/audio` rebuilds byte-identical with `fmod_extract --verify`, the NDAudio tables match the client's FEVs and round-trip through JSON, and `fdp_export` writes a project for `UI.fev`.
- `LU_DOWNGRADE_DIR=<folder of Designer 4.36+ FEVs>`: `fev_downgrade --dir` converts every file.
- `LU_SEQ_DIR=<a client's res/audio/scripts>`: every `.seq` saves byte for byte and plays.
- `LU_FMOD_DIR=<a client's res/audio>`: every sample of every `.fsb` decodes, every `.fev` writes back byte for byte, and every event plays, without a device. An event that stays silent must have a reason in its data. On copies, every setting of every object is changed and undone, and one sound of every bank is replaced with PCM, `.mp2` and `.mp3`, saved and read again; what was not changed must be the same. Objects of every kind are created, renamed, moved and deleted in every project, and a sound is added to every bank and taken out again. Interactive music is changed in the same way, and every cue begins once. This takes minutes: `LU_FMOD_PART=2/3` runs the second of three parts, so that they can run side by side, and `LU_FMOD_LOG=<file>` gets a line about each event.

`LU_AUDIO_OUTPUT=none` lets the LU Audio Editor run in silence, on a machine without a sound device.

## Acknowledgments

Format parsers built from:
- **[lcdr/lu_formats](https://github.com/lcdr/lu_formats)** — Kaitai Struct FEV/FSB format definitions
- **Ghidra reverse engineering** of the original LEGO Universe client binary
- **FMOD Designer 4.44.64** — FDP XML schema reference from example projects

## License and credit

Copyright (C) 2026 [the LU-Rebuilt contributors](https://github.com/LU-Rebuilt). Free software under the [GNU Affero General Public License, version 3](LICENSE): use it, change it and pass it on, but keep the copyright line and the license, say what you changed, and offer the source code, also to people who only use it over a network. What you make with it is yours; the license is about the program, not about your mods.

You do not have to name us anywhere else. If you would like to:

> Made with [LU Audio Tools](https://github.com/LU-Rebuilt/audio-tools) by the LU-Rebuilt contributors

The libraries in it have licenses of their own: [THIRD_PARTY_NOTICES](THIRD_PARTY_NOTICES).

LEGO and LEGO Universe are trademarks of the LEGO Group. This project is not affiliated with or endorsed by the LEGO Group, NetDevil or Gazillion Entertainment. The game's own files are not covered by this license.
