# Multi-track audio from Premiere

Reflekt can write several audio tracks into one file, for example the full mix, voice and game sound as separate streams, as Voukoder Pro does.

## What Premiere's exporter SDK gives an exporter

- There is no call that renders one timeline track. An exporter gets only the **sequence audio master**, through the Sequence Audio Suite (`MakeAudioRenderer`, `GetAudio`).
- The master can be **Multichannel** (`kPrAudioChannelType_MaxChannel`, up to 32 channels), and the exporter can ask for every channel as a discrete channel (`kPrAudioChannelLabel_Discrete`).
- The Export Info Suite reports how many channels the source has (`kExportInfo_NumAudioChannels`) and what kind of master it is (`kExportInfo_AudioChannelsType`).

Sources: the Premiere Pro SDK guide, [Audio](https://ppro-plugins.docsforadobe.dev/universals/audio/) and [Exporter suites](https://ppro-plugins.docsforadobe.dev/exporters/suites/). Voukoder's forum thread 1283 only says that tracks map to input nodes; it gives no other mechanism.

So per-track export works the way it does in other exporters: the editor routes each track to its own channels of a Multichannel master, and Reflekt splits the master back into tracks.

## How Reflekt maps channels to tracks

| Scene input `tracks` | What it gets |
|---|---|
| `"mix"` and no track inputs in the scene | Premiere's own mix in the Channels set in the export settings (mono, stereo or 5.1), as before. From a Multichannel master with more than 2 channels and Channels set to mono or stereo, Reflekt folds every channel into the mix itself (left = odd channels, right = even channels; mono = their average), because Premiere would hand over channels 1-2 alone |
| `[n]` | master channels 2n+1 and 2n+2 as a stereo track (track 0 = channels 1-2, track 1 = channels 3-4, ...) |
| `[n]` where only channel 2n+1 exists | that channel as a mono track |
| `[n]` past the last master channel | no stream; the log names the track |
| `"mix"` next to track inputs | the channel pairs summed to stereo (left = odd channels, right = even channels) |

Track mute and solo work as they do in Premiere: the master that Premiere renders for an exporter leaves muted tracks out, and when any track is soloed it keeps only the soloed ones. The exporter SDK reports no track state, so Reflekt relies on that; a muted track's channels simply arrive silent.

When a scene has track inputs, the export settings' Channels value is not used: the track layout comes from the master. The log line starting `audio:` says how the master was split.

Exports with more than one audio track run inside Premiere, even when the out-of-process encoder is switched on, because the encoder process takes one audio track. The log says so.

## Setting it up in Premiere

1. Make a sequence with a **Multichannel** audio master: Sequence > Sequence Settings > Audio > Master: Multichannel, with enough channels (for three stereo tracks, 6).
2. Route each audio track to its pair: in the Audio Track Mixer, set each track's output channel assignment, or use the track's channel output setting, so voice goes to channels 1-2, game to 3-4, music to 5-6.
3. In Reflekt Studio, add one Audio input per track: switch off "Sequence mix" and set the track number (0 for channels 1-2, 1 for 3-4, ...). Add one more input left on "Sequence mix" if you also want the full mix.
4. Give each input its own encoder and connect them all to the muxer. Matroska and MP4 both take several audio streams.

## Check on a Windows PC with Premiere

GitHub's runners build and test the core without the Adobe SDK, so the plug-in itself is only compiled on a PC with the SDK. These steps finish the check.

1. Build as usual with `build.cmd` (the Premiere plug-in is on by default when the SDK is in `third_party`).
2. Run the mock-host harness: `tests\prm_host\run.ps1`, then `scripts\install-dev.ps1` to install the plug-in. The new "multi-track" sections export with an 8-channel master and check that there are four audio streams, that track 0 holds channels 1-2, track 1 channels 3-4 and track 3 channels 7-8, that a stereo master gives only the mix and track 0, and that the out-of-process setting falls back to encoding in the host.
3. In Premiere, set up a 6-channel Multichannel sequence as above, with a different sound on channels 1-2, 3-4 and 5-6 (for example voice, game and music).
4. Export with a scene that has the mix plus tracks 0, 1 and 2 into a Matroska file.
5. Check the result:
   - `ffprobe -v error -show_entries stream=index,codec_type,channels -of compact out.mkv` shows four audio streams of 2 channels.
   - Each track plays only its own sound in VLC or mpv (Audio > Audio Track).
   - The export log's `audio:` line reads `6-channel master split into 4 tracks: ...`.
6. Export the same sequence with a scene that uses only the mix, Channels set to Stereo. The log's `audio:` line reads `6-channel master folded into the stereo mix`, and all three sounds are in the file. Mute one track (M) and export again: that sound is gone. Solo another (S) and export again: only the soloed sound is there.

If step 5 shows silent or wrong tracks, the log's `audio:` line and the master channel count it names are the first things to look at.
