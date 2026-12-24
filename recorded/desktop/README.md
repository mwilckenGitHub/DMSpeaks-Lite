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

The profile test runs offline. To check the recorded library as well, add `-DLITE_ZIP="/absolute/path/to/recorded-pack.zip"` when configuring, then run `ctest --test-dir build --output-on-failure`. The library test uses synthetic responses for the queue. It checks saved names after an interrupted batch, multiple name placements, restoration of the fallback and selection of a matching line.

## Files and services

- The public build draws geometric profile markers. The game artwork, recorded dialogue ZIP, voice samples, player files and service credentials are separate.
- The [companion](Windows/Lite/Development/companion/) handles characters, dialogue playback and Fetch Names. The [placement map](Windows/Lite/Development/lite-spark/infills/name-recovery/) records where a name can be substituted in the matching pack.
- The [native helpers](Studio/native/) handle speech connections. Fetching new recordings requires a configured service. For SSH, the trusted host must be able to run `dmspeaks_speech` and access the matching voice references. The public build looks for its reference library under `~/DMSpeaks/Audio/WoW Forever/Reference Library` on the speech host. No model or paid plan comes with Lite.
- The [installer](Windows/Lite/Development/installer/) packages a staged Windows application and the matching game ZIP. Building the source alone does not produce the complete installer. The packaging script checks the input digest and requires NSIS, deployment libraries and license files.

Code is covered by the [project license](../../LICENSE). Speaker metadata was adapted from [Efficient Games](https://efficient.games) under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). See [credits](Windows/Lite/Development/installer/Credits.txt) and [third-party notices](../../THIRD_PARTY.md).
