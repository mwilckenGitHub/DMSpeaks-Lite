# Build DM Speaks Lite from source

This tree builds the C++ companion and the speech and voice helpers for the recorded edition. The installer source includes the Windows game-folder helper and NSIS setup project. The [Lua add-on](../) runs inside WoW.

## Requirements

- CMake 3.24 or newer, Ninja, a C++20 compiler and zlib.
- A desktop Qt 6.9.1 kit with Widgets, Network, Multimedia, Concurrent and the JPEG plugin. Put the matching compiler and Qt binaries on your path.
- On Linux, install OpenGL, GLib and libsecret development files. Windows uses the system speech API.
- Install FFmpeg and FFprobe for speech conversions and recording tests.

## Build and test

From this directory, substitute your own Qt prefix for the path shown.

```sh
cmake -S Windows/Lite/Development -B build -G Ninja -DCMAKE_PREFIX_PATH="/path/to/Qt/6.9.1/gcc_64" -DLITE_SETUP=ON
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure -R "^lite_profiles$"
```

On Windows the Qt path might look like `C:/Qt/6.9.1/mingw_64`. Start the program with `build/companion/dmspeaks_lite --examples` to explore the character list with fictional profiles. On Windows, the executable ends in `.exe`.

The profile test runs offline. For the recorded library test, configure with `-DLITE_ZIP="/absolute/path/to/recorded-pack.zip"`. On Windows, add `-DLITE_FFMPEG_BIN="C:/path/to/ffmpeg/bin"`. Use a trusted directory containing both `ffmpeg.exe` and `ffprobe.exe`. Building places these tools beside the companion so the name encoder can find them.

Build again after changing those settings and run `ctest --test-dir build --output-on-failure`. The library test uses synthetic responses for the queue. It checks the clip clock at 44.1, 48 and 96 kHz, interrupted batches, failed saves, duplicate replies, multiple name placements and restoration of the fallback.

## Compare the companion with the in-game queue

Use the same recording pack in Lite and the game folder when working with names. If a line differs between packs, Lite keeps the installed name safe and asks you to open the matching pack before applying or restoring the name. To test this with two packs, set `LITE_TEST_OTHER_PACK` to the path of the other ZIP before running the library test.

The library test also switches characters during playback. On a line with both a race and a class, choosing an original race clip shows that clip’s wording. **Skip** advances to the next matching infill in dialogue order. **Whole line** returns to the current character and any available personal recording.

For a more extensive offline comparison, use the matching recorded ZIP, Python 3 and the Lua 5.4 shared library on Linux. From this directory, with your Qt kit on the library path, run

```sh
python3 Windows/Lite/Development/lite-spark/test_mixed.py /path/to/recorded-pack.zip build/companion/dmspeaks_lite
```

The test verifies the Lua inputs, runs the add-on with a simulated clock and compares 8,107 individual choices and 5,986 combined cases against the companion. It checks captions, repeated names, race and class combinations, both gender readings, missing traits and realm isolation. Synthetic clip identifiers stand in for a player’s personal recordings. No speech service or game client is required. This checks selection and timing. Listen to the assembled line to judge pronunciation and pacing.

## Files and services

- The public build draws geometric profile markers. The game artwork, recorded dialogue ZIP, voice samples, player files and service credentials are separate.
- The [companion](Windows/Lite/Development/companion/) handles characters, dialogue playback and Fetch Names. The [placement map](Windows/Lite/Development/lite-spark/infills/name-recovery/) records where a name can be substituted in the matching pack.
- The [native helpers](Studio/native/) handle speech connections. Fetching new recordings requires a configured service. For SSH, the trusted host must be able to run `dmspeaks_speech` and access the matching voice references. The public build looks for its reference library under `~/DMSpeaks/Audio/WoW Forever/Reference Library` on the speech host. No model or paid plan comes with Lite.
- The [installer](Windows/Lite/Development/installer/) packages a staged Windows application and the matching game ZIP. Building the source alone does not produce the complete installer. The packaging script checks the input digest and requires NSIS, deployment libraries and license files.

Code is covered by the [project license](../../LICENSE). Speaker metadata was adapted from [Efficient Games](https://efficient.games) under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). See [credits](Windows/Lite/Development/installer/Credits.txt) and [third-party notices](../../THIRD_PARTY.md).
