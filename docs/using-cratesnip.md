# Editing and exporting samples

[CrateSnip](../README.md) / User guide · [Controls](#waveform-controls) · [Names](#name-your-files) · [Export](#choose-a-folder-and-export) · [Retry](#recover-from-a-partial-export) · [Troubleshooting](#troubleshooting)

A **region** is the part of the source track between two markers. Select a region to hear it or change its name. **Export All** saves every region in the current window, including overlapping ones, as a separate WAV.

## Open the right part of the track

Right-click one local track in foobar2000 and choose **Cut samples…**. Streams and individual subsongs within a multi-track file are outside the supported workflow. Each launch opens a separate window.

- If foobar2000 supplies a position for the selected track, CrateSnip shows up to 16 seconds around it. The **orange line** stays at that position even as foobar2000 plays on. Click **Playhead** to return to it.
- If you choose a different track or the player has stopped, the editor shows the whole file. **Playhead** is disabled without a valid position.
- During preview, a **white line** follows playback. The brighter blue region is the selection. The [editor screenshot](images/editor.png) shows two regions with `sustain.wav` selected.

## Waveform controls

| To… | Do this |
| --- | --- |
| Create a region | Drag left or right across the waveform. Move at least four pixels so the editor treats the gesture as a drag. |
| Change a boundary | Point at an edge until the resize cursor appears, then drag. The other edge stays put. |
| Start a new region on an existing edge | Hold **Shift** as you start the drag. |
| Select a region | Click inside it or choose its row in **Regions**. Use the list when cuts overlap. Selecting an offscreen cut pans to it at the current zoom. |
| Zoom | Roll the wheel over the point you want to inspect. **Zoom in** and **Zoom out** use the center of the view. |
| Pan | Drag the scrollbar, use **Shift + wheel**, or scroll horizontally. |
| See the whole file | Click **Fit track**. |
| Remove a cut | Click **Remove region**, or press **Delete** with the region list focused. Previously exported WAVs stay on disk. |

The line below the waveform shows the start and end times, duration and frame count. A frame contains one sample per channel. At 44,100 Hz, 441 frames last 10 ms, whether the track is mono or stereo. The time display rounds to milliseconds. The frame count gives the exact length.

## Audition a loop

1. Select a region. If music is still playing in foobar2000, click **Pause foobar2000**.
2. Enable **Loop preview**, then click **Preview**. Drag an edge while listening. The loop follows the edited boundaries.
3. Click **Stop preview** when done. **Space** toggles preview when the waveform has focus. Selecting another region stops preview. Resizing a cut during a one-shot preview also stops it.
4. **Resume foobar2000** stops the preview and sends Play to the foobar2000 instance that opened the window. If you changed tracks there, it controls the player’s current track.

Preview uses the default stereo output. A surround preview folds the other speakers into stereo and leaves out the low-frequency effects channel. [WAV exports keep every channel](audio-formats.md#preview-and-export).

## Name your files

CrateSnip suggests a name from the artist, title and creation order. For example, “The Beatles” and “Tomorrow Never Knows” become `beatles-tomorrowNeverKnows-chunk1.wav`. Removing a cut leaves the other numbers unchanged.

- A leading “The” is dropped from multiword artist names. `A$AP Rocky` becomes `aapRocky` and `AC/DC` becomes `acDc`.
- If either tag is missing, the suggestion uses the source filename without its extension. If that yields no usable text, the base name is `sample`.
- Edit **WAV filename** to override the suggestion. The `.wav` suffix is fixed. A pasted trailing `.wav` is stripped. Clear the field to use the suggestion again.
- The saved name keeps legal characters such as `#` in `F#m`. CrateSnip removes control characters and `< > : " / \ | ? *`, trims trailing spaces and periods, and limits the custom stem to 128 characters. It prefixes reserved device names with an underscore, so `CON` becomes `_CON.wav`.

## Choose a folder and export

Check the destination below the buttons before exporting. **Export folder…** changes this window and saves the choice as the default for future windows. Other open windows keep their own destinations.

| Folder display | What it means |
| --- | --- |
| **No export folder selected** | Choose a folder now, or click **Export All** and choose one when prompted. |
| **(unavailable)** | The last check failed. Reconnect the drive or choose another folder. If the check fails during export, the editor asks for a destination. |
| **(this window)** | The folder works for this window, but the editor could not save it as the default. Check the destination next time. |

If the folder is slow to respond, **Checking the export folder...** appears in the status line at the bottom of the window. Folder and export actions are disabled until the check finishes.

**Export All** captures the region boundaries and names at the moment you click. Edits made while the folder is being checked or files are being written apply to a later export. A successful export leaves the regions in place.

CrateSnip writes each cut to a temporary file in the destination and gives it the final name only after writing succeeds. Existing files are preserved. If `kick.wav` already exists, a second copy can be named `kick(2).wav`.

## Recover from a partial export

Read the **Exported X of Y WAV files** message and the list of failed cuts. Leave the window open while you decide what to do.

| What changed? | Next step |
| --- | --- |
| The same drive is back online, or a file lock was released | Click **Retry failed cuts**. Only the failed cuts run again, with their original boundaries, names and destination. Hover over the button to check that destination. |
| You changed a name, an edge or the export folder | Click **Export All** to use the edits. It processes the whole list again, so successful cuts may get numbered copies. |
| You need to stop an export | Close the window and choose **Cancel export and close**. Finished WAVs remain. Unfinished work and the region list are discarded. |

In the close prompt, **Keep editing**, **Enter** or **Esc** returns to the window. Once you close it, you cannot restore the markers or retry list from a saved session.

## Troubleshooting

CrateSnip keeps recent open, preview and export errors in `%APPDATA%\CrateSnip\CrateSnip.log`. The log stays on your computer and includes file paths, so remove private ones before sharing it.

| Symptom | What to try |
| --- | --- |
| **Cut samples…** is missing or the editor fails to launch | Check for **CrateSnip launcher** under **Preferences → Components** in 64-bit foobar2000 v2. [Install the package](../README.md#install-in-foobar2000) and restart. The launcher looks for `CrateSnip.exe` beside `foo_cratesnip.dll`. |
| Pause and Resume are disabled or the player no longer responds | Open the track again using the native **Cut samples…** command in the intended player. Standalone launches and old **Run service** shortcuts lack the playback connection. If you updated only the EXE, [check the launcher package](building.md#choose-what-to-update). |
| Preview cannot open an output device | Stop playback in foobar2000 if it uses exclusive WASAPI output. Check the Windows default output and try **Preview** again. |
| A file plays in foobar2000 but will not open here | Check the [codec and extension](audio-formats.md#tested-inputs). CrateSnip has its own readers. Try a PCM WAV or FLAC copy if needed. |
| Another program is using the source file | Finish the tag edit or close the program holding the file. Retry if the file itself has not changed. |
| The source changed or is unavailable | Restore access to the file. If it changed, note your names and times before reopening the track. Check the boundaries against the new audio. |
| There isn’t enough free space for temporary audio, or it can’t be written | Free space on the drive in the message, or restore access to that folder. This is the Windows temporary folder, so choosing another export folder doesn’t help. [Check how much space decoding needs](audio-formats.md#temporary-files-and-space). |
| The export path is too long or writing fails | Shorten the filename or folder path. Check write permissions and free space. A short local destination can help isolate a network problem. |
| The editor still looks old after a build | [Compare the installed app, Release build and component package](building.md#check-which-copy-you-have). Reinstalling an older package can put back its older EXE. |
