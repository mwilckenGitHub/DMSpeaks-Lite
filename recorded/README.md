# Recorded edition · game player

This directory contains the Lua player and module manifests from the recorded preview, plus the companion’s personal name template. The [desktop companion and installer source](desktop/) are available here. The generated dialogue catalog, voice recordings, game artwork and player data are separate. Copying this directory into AddOns alone will leave required files missing.

## Run the offline example

From this directory, run `lua test_playback.lua` with Lua 5.1 or newer. The example supplies an invented character, a small in-memory catalog and a simulated game timer. It checks that a personal recording belongs to the correct character and realm, that class, race and gender clips follow in order, and that stopping playback cancels the next clip. It makes no network requests.

## Follow a line through the player

- `DMSpeaksLiteQuest/Index.lua` indexes the available name positions.
- `DMSpeaksLiteQuest/Recorded.lua` matches the page, selects clips for the current character and advances the sequence.
- `companion/Personal.lua` is a template. The desktop companion uses it to apply a local character’s saved clips. The test supplies a fictional mapping.
- `Speech.lua`, `Controls.lua` and `Panel.lua` connect the player to in-game events and controls. The five smaller add-ons let you enable features individually.

The [source license](../LICENSE) applies to project code. See the [third-party notices](../THIRD_PARTY.md) for earlier work and separate assets.
