# audio-tools

LEGO Universe FMOD audio tools. Extract and convert FEV event files and FSB sound banks.

> **Note:** This project was developed with significant AI assistance (Claude by Anthropic). All code has been reviewed and validated by the project maintainer, but AI-generated code may contain subtle issues. Contributions and reviews are welcome.

Part of the [LU-Rebuilt](https://github.com/LU-Rebuilt) project.

## Tools

### fsb_extract

Extract audio samples from encrypted FMOD FSB4 sound banks.

```
fsb_extract <input.fsb> [output_dir]
```

Decrypts the FSB using the FMOD project password, then extracts each audio sample with the appropriate file extension based on codec (MP3, ADPCM, XMA, GSM, PCM).

### fev_to_fdp

Convert a single FEV file to FMOD Designer project (FDP) XML format.

```
fev_to_fdp <input.fev> [input1.fsb input2.fsb ...] [output.fdp]
```

Parses the FEV for event/group/category/sounddef structure. Optionally reads FSB files for per-sample metadata (frequency, channels). Generates deterministic GUIDs from object names using FNV-1a.

### fev_project_setup

Set up FMOD Designer project structure from a directory of FEV files.

```
fev_project_setup <input_dir> <output_dir>
```

**Status:** Work in progress. Event and sound definition conversion works. Music system FDP generation is not yet fully functional.

### fev_downgrade

Convert FMOD Designer 4.44 event files (FEV version `0x00450000`, the RIFF container used by the pre-release 1.11 assets) to the version `0x00400000` FEV1 that the 1.10.64 client's FMOD Ex 4.32 loads. The FSB sound banks load unchanged.

```
fev_downgrade [--language N] [--allow-lossy] <in.fev> <out.fev>
fev_downgrade [--language N] [--allow-lossy] --dir <in_dir> <out_dir>
```

Settings version `0x00400000` cannot express (Designer 4.44's new play modes, 3D position randomization minimums, auto distance filtering) make the conversion fail unless `--allow-lossy` is given, in which case each dropped setting is printed. `--dir` converts a whole tree and copies files that are already `0x00400000`.

### fdp_export

Turn a LEGO Universe FEV, and the FSB banks next to it, into an FMOD Designer 4.32 project that Designer can open, edit and build. Designer 4.32.09 is the Designer generation that wrote the 1.10.64 client's audio.

```
fdp_export [--fsb-dir DIR] [--language N] [--allow-lossy] [--silent-audio] <in.fev> <out_dir>
```

**Output.** It writes `<out_dir>/<project>.fdp`, and every audio file the project uses at its original path under `<out_dir>`. That covers the sound definitions' waveforms and the interactive music's segment files.

**Audio.** Each file is decoded from its FSB sample with ffmpeg, which must be on `PATH`. It is written in the format its name says (`.wav`, `.aif`, `.ogg`, `.mp3`). Each file gets its source file's length and loop region back (lu-assets `fsb_source`: from the sample's length and loop points, the FEV's length, and whether a looping sound plays it), so Designer writes the same sample headers back. A loop region is written as a WAV `smpl` loop; Designer 4.32 reads none from AIFF, and no LU AIFF sample has one.

**`--silent-audio`** writes placeholders instead of decoding. They are near-silent, and each one has the length the FEV needs. Use it for build round-trip tests.

**Inputs from other versions.**
- Newer RIFF files (`0x00450000`) are downgraded first. `--language` and `--allow-lossy` work as for `fev_downgrade`.
- Older FEVs (`0x003a0000` and up) export as they are.
- Each setting Designer 4.32 cannot build as the FEV has it is changed to the nearest buildable one and printed as `CHANGED:`.

**Absolute paths.** Files with absolute (`Z:\...`) paths go under `_drives/<letter>/`. Files with UNC (`\\server\share\...`) paths go under `_unc/`. Map those folders to the drive, or to the prefix's `dosdevices/unc` under Wine, before building.

**Round trip.** `fmod_designercl.exe -pc -b <dir> <project>.fdp` builds the project back:
- All 42 of the 1.10.64 client's FEVs come back byte-identical, music included.
- The rebuilt FSB headers match the originals.
- Only the re-encoded audio bytes differ.

The FEV-to-project mapping is documented in lu-assets `src/fmod/fdp/README.md`.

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

For local development:

```bash
cmake -B build -DFETCHCONTENT_SOURCE_DIR_LU_ASSETS=/path/to/local/lu-assets
```

## Acknowledgments

Format parsers built from:
- **[lcdr/lu_formats](https://github.com/lcdr/lu_formats)** — Kaitai Struct FEV/FSB format definitions
- **Ghidra reverse engineering** of the original LEGO Universe client binary
- **FMOD Designer 4.44.64** — FDP XML schema reference from example projects

## License

[GNU Affero General Public License v3.0](https://www.gnu.org/licenses/agpl-3.0.html) (AGPLv3)

