# DM Speaks Lite for World of Warcraft

**Hear a quest giver call your character by name.** In a line like “So, Adventurer, you have come,” Lite can play a recording of the name you chose. You can listen to the whole line before putting it in the game.

**Recorded edition · Beta preview for WoW Forever, English (US)**

[Game add-on and playback test](recorded/) · [Build the desktop companion](recorded/desktop/) · [Report an issue](https://github.com/mwilckenGitHub/DMSpeaks-Lite/issues)

This repository contains the player, Windows companion, speech helpers and installer source. The recorded edition’s installer and game audio are separate from the source download. The [earlier Beta 12.8 downloads](https://github.com/mwilckenGitHub/DMSpeaks-Lite/releases/tag/v0.1.0-beta.12.8) are for the Spoken-based edition.

[![Donate with PayPal](https://img.shields.io/badge/Donate_with_PayPal-003087?style=for-the-badge&logo=paypal&logoColor=white)](https://www.paypal.com/paypalme/2ManySecrets)

## What you can hear

The current preview contains 4,021 dialogue records, including three world events. Its 9,026 recordings cover quest offers, progress, turn-ins, greetings and conversations. Depending on the line, you can hear your character’s class, race, gender or saved name. The add-on plays the clips in order. All 279 class slots cover the nine classes. All 30 lines with gender choices have both readings. If your class is unknown, you’ll hear “Traveler”. If a personal name is missing, you’ll hear “Adventurer”.

The add-on plays saved recordings on its own. **The Windows companion is required to fetch, preview and apply new names.** The current catalog has 1,132 lines with 1,181 places for names. Your character and the scope you choose determine which ones Lite offers.

## Try a name in the preview

1. Choose a character in the Windows companion. Under **Recorded dialogue**, select **Name infills**, pick a line and click **Fetch Names**.
2. Check **Speech service** and **Pronunciation**. To change the default, open **Connections**, choose the service, then click **Save and use**. Start with **Selected line**. For a batch, choose **Matching lines for this speaker**, **Starting area**, **Nearby zones** or **All areas**.
3. Review the phrases and request count. Choose **Fetch** for new recordings. If the pronunciation is already saved, go straight to **Listen**. Check that the name sounds natural and the surrounding words play once.
4. With WoW closed, choose **Apply line to WoW** for the line you reviewed. Start the game, enable **Player Names** and turn on **Use my name**. To remove a personal recording, use **Restore Adventurer** in the companion.

If a line says your name twice, Lite keeps the previous pair together until both replacements are ready. Resume an interrupted fetch to finish the missing part. **Listen** remembers the pronunciation you play for the preview. **Apply line to WoW** updates the game copy.

If you switch characters and immediately press **Play** or **Skip**, Lite waits for the selected character’s saved name. **Stop** cancels playback while Lite checks. Choose **Playback → Use Adventurer** to hear the original line. Characters with the same name on different realms keep separate recordings.

### Where the speech comes from

Lite uses AI-generated speech. A compatible speech service can run on a capable PC or on a separate computer reached over SSH, such as a DGX Spark. On a configured local or SSH Drama 3 service, Lite automatically uses the surrounding dialogue to generate the replacement. Greetings without that context use the speaker’s voice reference. The speech host needs the compatible helper and matching references.

You can also select a voice installed on your computer. Lite uses that one voice for every speaker in the selection. To match each speaker’s recorded voice, use a compatible local or SSH Fish connection.

Before fetching, check where your character’s name, pronunciation, dialogue and audio will be sent. External providers may charge for requests. DM Speaks does not include a hosted name service. You can play saved recordings offline.

## In the game

Choose **Read quest** or **Read dialogue** to hear the current page. Use **Stop** to end playback. Left-click the waveform at the edge of the minimap for settings or right-click it for the player.

| Command | Action |
| --- | --- |
| `/dmlite` | Open the player |
| `/dmlite settings` | Change playback and name preferences |
| `/dmlite map` | Restore the minimap button |
| `/dmlite line 3134` | Try a line with both a name and a class |
| `/dmlite line 13353` | Hear a class and a gender choice in the same line |

## Help improve the dialogue

[Report an issue](https://github.com/mwilckenGitHub/DMSpeaks-Lite/issues) with the edition, line or quest number, speaker, and the words you heard. For example, “the first syllable of coast repeats just before the race” identifies a specific join. Please leave out character names, account details, credentials and chat logs.

## Earlier edition and credits

The earlier [build guide](BUILDING.md) and releases cover the original edition. Thanks to rustykey and the [Spoken contributors](https://github.com/rusty-key/spoken-wow) for the player and audio work that helped start this project. Codex assisted with development and testing. DM Speaks is independent of Blizzard Entertainment.

[Source license](LICENSE) · [End-user agreement](EULA.md) · [Third-party notices](THIRD_PARTY.md)
