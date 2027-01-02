> [!NOTE]  
> This is a 100% vibe-coded adhoc app. No human has written or reviewed the code.

# Abser

Small, portable media browser app for Windows. Designed as a narrow and compact sidebar beside your video editor or DAW. 
For two main purposes:
1) Convenient browsing, previewing and dragging of media.
2) Smart use of sync folders (Dropbox, Google Drive, OneDrive, etc.), to preview and sync files comfortably with limited storage space on the computer.

[![Btn Download]][Link Download] [![Btn Support]][Link Support]

<img width="1907" height="1797" alt="image" src="https://github.com/user-attachments/assets/77c05f96-87ff-4278-b4a2-2de06d1d4e09" />

### Basic features:
- Separate Audio, Video and Image browsers ("tabs")
  - You can open one folder in all, or a different folder in each.
  - Audio folder is always displayed as file list (no thumbs).
  - Video/image files are displayed as large thumbnails, or optionally as compact file list.
- Keep playing audio or video in the bottom player while switching tabs.
- Use the fourth tab as an autosaved Notepad.
- Save favourite folders.
  - 10 most recent folders are also auto-saved. 
- Auto-play media on select (click or browse up/down by arrow keys)
  - Optimized to start playback as soon as possible, do everything else later. 
- Drag any media from Abser to any other app.
- Play video in the thumbnail or make it bigger.
  - Bigger player "overflows" outside the app.
  - Resize the bigger player to your liking by dragging from side.
- Scroll the folder while video is playing: it will stick to bottom.
- Categorize media by 10 colored categories. 
  - Categories can be renamed.
  - Each folder can have different names for categories.
  - Toggle visibility in UI (hide or show categories).
- Filter files by category, text in filename, date and/or time.
  - Date and time search can also be applied to filenames (since cloud drives can sometimes mess up files' actual ceated/modified dates).
  - Find e.g. all footage shot in the evening, after 20:00 on any day.
- Keyboard shortcuts to toggle and do things quickly.

### When your folder is in Dropbox/Google Drive/OneDrive/etc:
- Option to download entire folder to computer upon opening it.
- Retrieve cloud thumbnails and metadata for visible files first, then for the rest of the video list. Abser asks Windows to return temporary downloads to online-only. Windows or your cloud provider may keep a local copy.
- Auto-download file on play.
- Download without playing by clicking the status icon (sync).

<details>

  <summary>View full README</summary>
  


  ---

  A small, portable Windows x64 audio, video and image browser. Open a folder and preview its files with a click or the arrow keys. Designed for a tall, narrow window beside your DAW or video editor.

  ## Run

  Extract the ZIP and launch **Abser.exe**. No installer or administrator access is required. Keep the extracted folder wherever you prefer.

  - **Audio** supports WAV/WAVE, AIFF/AIFC (PCM and floating point), MP3, FLAC and Ogg Vorbis.
  - **Video** uses Windows Media Foundation. MP4 with H.264 is the recommended format. Abser also lists MOV, M4V, MKV, AVI, WMV, WebM and other common video containers. Playback and thumbnail support depend on the codecs available in Windows. No video codecs are bundled.
  - **Image** uses the full window for browsing. Click or use the arrow keys to select a picture, tag it or drag it to another app. Video and Image share the Thumbnails and Details layout settings. Image mode hides the Duration column and keeps the controls visible while a track or video is playing. Abser lists JPEG, PNG, GIF, BMP, TIFF, WebP, HEIC, AVIF and several camera RAW formats, among others. Thumbnails depend on the handlers installed in Windows.

  ## Switching tabs and taking notes

  Audio and video keep playing as you switch tabs, including Notepad. The bottom player stays available until you choose another file. Selecting an image stops playback. A paused or finished player can reset when you switch tabs.

  - Click the **Notepad** icon beside Image or press **4** in the browser. The note is shared across folders and saved automatically on this computer. It holds up to 100,000 Unicode characters. Each line break counts once. Pasting replaces the selection, and if the result would exceed the limit, the entire paste is declined.
  - **Word wrap** starts on. A colored bar groups the rows of each wrapped line. Use the checkbox to turn wrapping on or off. The **−** and **+** buttons change the note text size by five pixels per click at 100% display scaling. Abser remembers the text size, caret and scroll position.
  - **Clear** becomes **Undo** until you restore the note, type something new or close the window. Closing the window saves the note as it stands and discards the undo history.

  ## Language and appearance

  Open **Settings → General → Language** and choose **English** (default) or **日本語**. The interface updates immediately and Abser remembers the choice. File and folder names, saved locations and custom category labels stay as you entered them. Windows supplies its own language for system dialogs.

  The interface uses charcoal backgrounds and a cyan accent. To customize the colors in the source, edit the named hex values in `src/theme.h` and rebuild. English and Japanese interface strings are paired in `src/localization.h`.

  ## Folders and search

  - Click the path field to toggle its folder menu, or press **Ctrl+L** to open the menu and select the path. Leaving the field empty restores the current folder when the field loses focus. Type or paste a path and press **Enter** to open it. Double-click the field or press **Ctrl+O** to open the Windows folder picker.
  - Press **↓** to focus **Open directory…**. Use **↑** and **↓** to move through the menu and **Enter** to choose. **Esc** dismisses the menu and returns to the field. Press it again to cancel your edit.
  - Choose **Save this location** to bookmark the current folder. Saved folders and the ten most recent folders show the folder name first, followed by its parent path. Hover an entry and click its trash icon to remove it from that list. Your folders stay on disk.
  - In **Recent**, click the star to add the folder to the end of **Saved** without opening it. A filled star means it is already saved.
  - In **Saved**, hold **Shift** and drag anywhere on a row to reorder it. The teal line marks where it will land. Release Shift or press **Esc** before dropping to cancel. Recent folders stay in chronological order.
  - **Separate audio/video/image paths** is on by default. Each mode remembers the last folder you opened in it. Turn it off in Settings to share one folder.
  - Turn on **Show subfolders** to see a full-width row for each folder. Click the row or press **Enter** on it to expand or collapse its contents in place. You can open several folders, including nested ones. A folder heading stays at the top as you scroll through its contents. Click the pinned heading to collapse that section.
  - Abser reads a folder when you expand it and keeps its contents until you change or refresh the root folder. The active Audio, Video or Image button shows a refresh arrow. Click it or press **F5** or **Ctrl+R** to refresh the folder. Abser reopens expanded sections, including nested ones, and keeps the file near the centre of your view in place when possible. Subfolders expand/collapse in place without changing the root.
  - Search filters filenames as soon as you type two characters. The **DATE** chip appears at the right of the search field while a date or time filter is active. Click it to edit or clear that filter. The **×** button moves to the left of the chip and clears only the search text. Use the calendar to add any combination of inclusive date and time limits. Choose **Created**, **Modified** (local time) or **Filename**. The latter reads names such as `2024-04-28 13.41.03.mp4` and `20260417_183312.mp4`. A filename without a readable timestamp is excluded when that information is required.
  - Click a date field and pick a day or type **YYYY-MM-DD**. Times apply every day. A start of **20:00** alone finds evening files, and **22:00** through **02:00** spans midnight. Choose **Apply** or press **Enter**. **Clear** removes the date and time filter.
  - **Ctrl+N** opens another instance in the current folder. **Ctrl+L** focuses the path, **Ctrl+O** opens the folder chooser, **Ctrl+F** focuses search and **F5** or **Ctrl+R** refreshes. You can also drop a folder or file onto the window.

  ## Preview

  - Press **1**, **2** or **3** to switch to Audio, Video or Image. Each tab remembers its scroll position, selection and expanded subfolders across restarts. Abser reopens the last active tab, including Notepad, without starting playback. When a file is added above your view, Abser keeps the same file at the top if possible. Press **Ctrl+D** to save the current folder (without removing an existing bookmark).

  - In Audio or Video, click a file or use **Up/Down** to start playback. In a grid, **Left/Right** step through individual files and **Up/Down** move by row. In Video Thumbnails, the selected clip turns a softer cyan on mouse-down and stays highlighted even when paused, stopped or online-only. The previous selection appears in gray.
  - **Space** pauses, resumes or replays a finished file. **Escape** stops while browsing, or clears the active search field.
  - Press **+** or **−** to switch between normal size and the last enlarged video size. Both keys work the same way, including on the numeric keypad. The first enlargement uses **Large preview max**. Enable **Always on top** just below it to keep the enlarged video above other apps. The main browser and normal-size player keep their usual window order. Auto-pause can still pause the video when you switch apps.
  - The waveform is generated after audio starts. Click it to seek or drag to scrub. Seeking while paused keeps the audio paused.
  - **Video player location** defaults to **Auto**. Video plays in its thumbnail until you scroll it out of view, then the same player docks above the controls. Scroll back to return it to the grid. Choose **Bottom** to keep the player below the list even when the thumbnail is visible.
  - **Click playing video** applies to the inline, docked and enlarged player. **Toggle Size** (default) enlarges or collapses the video. **Toggle Pause** pauses and resumes it in place. A click-paused player stays visible so you can click it again.
  - **L** toggles **Loop media** for audio and video. It defaults to off. Repeating the current file leaves the player and list in place.
  - To keep listening while working in another app, turn off **Auto-pause playback when switching apps** with **P**. For background videos up to 15 minutes long, Abser stops repeating at a natural end after 15 minutes away or 50 repeats, whichever comes first. The first replay always gets to finish. Returning to Abser resets the limit. Longer videos and audio files are exempt.
  - Click the filename above the volume slider to scroll to the current file without restarting it. Abser reopens collapsed parent folders and temporarily shows a filtered-out file until you change the filter.
  - Click or drag the thin bar at the bottom of the video or anywhere up to 20 pixels above it to seek. The click area scales with Windows display settings. Use the expand icon on a playing thumbnail or press **+** or **−** to change size in either click mode. The preview extends toward the side with more room. Drag its outer edge to resize it proportionally.
  - Abser remembers both your normal or enlarged view and your last enlarged height across replays, video changes and app restarts. The thumbnail and bottom player share the same preference. Each video keeps its aspect ratio. Abser fits the picture within **Large preview max**, the monitor work area and the remembered size without overwriting your preference.
  - **Details** uses the bottom player while a video is active. The bottom player matches the video's aspect ratio. In settings, select **longest side** (default), **height** or **width** under **Large preview max**, then drag the slider or type a value and press **Enter**. The default is 320 px, adjustable from 96 to 1080 px at 100% display scaling. Both video and image previews stay proportional and fit the chosen dimension.
  - Click or drag on the volume bar. Click the speaker or press **M** to mute or restore the previous level. Audio and video share the volume setting.
  - Drag a file to a folder in File Explorer to **copy** it. Hold **Shift** when you drop it to **move** it. Press or release Shift during the drag to change the action, or press **Esc** to cancel. Other apps choose how to handle the drop. Moving far enough to start a drag pauses the preview. Releasing inside the file area without ever leaving resumes playback. Once the pointer leaves the file area, playback stays paused even if the drop is cancelled. Drag the body of the docked or enlarged video player to transfer the actual playing file without locating its row. Drops back onto the same Abser window cannot change the path. Copy and cancel leave the list alone. A completed move removes just that file and preserves scroll position and expanded subfolders wherever possible. Switching apps also pauses playback by default. Toggle it with **P** or in the gear menu.

  ## Categories, columns and thumbnails

  - Press **C** to show or hide categories. Click a coloured square to clear the tag. Click an unassigned square to apply the last colour, or to open the picker if you have yet to choose a colour. Right-click to choose another colour or **Remove category**.
  - Right-click a video while it plays to open the normal file menu. Pause it and right-click the selected picture to see **Copy frame** and **Save frame as...** above the categories. The clipboard receives an image. Save As suggests the video name and timestamp in the same folder and offers JPG (default) or lossless PNG. The player's controls are excluded.
  - Right-click a file and choose **Copy**, or press **Ctrl+C** for the selected file. Paste the original file into Explorer or an app that accepts files. **Copy filename** copies the name with its extension. **Copy path** copies the full path, including the filename, as plain text.
  - Image editors can paste full-resolution pixels for locally available images supported by Windows Imaging Component (up to 64 megapixels). For an animated image, the bitmap is the first frame. Local PNG files up to 64 MiB also offer their original PNG data.
  - Audio editors that accept Windows WAVE clipboard data can paste small local clips as 16-bit PCM at their original sample rate and channel count. Both the source and decoded WAVE must fit within 32 MiB. Videos, larger clips, online-only files and unsupported formats are copied as file references. Leave the original file in place until you paste it.
  - Right-click a filename and choose **Rename** to edit it in place. The extension stays outside the initial selection. Press **Enter** to save or **Escape** to cancel. The tag follows the renamed file. Renaming a file being previewed stops its playback.
  - Click a colour in the filter bar to show just that colour. Click it again to restore your previous selection. **Shift+click** adds or removes one colour without changing the others.
  - The first checkbox controls all ten colours. Clear it to see only uncategorized files. Check it to show all files. A dash means some colours are selected. Click the dash to select all. Uncategorized files are hidden while the selection is partial.
  - Right-click a filter in the colour bar to name it for the current folder. Press **Enter** or click the tick to save, **Escape** to cancel, or clear the field and save to restore the colour name. Hover over a filter to see its name. All three modes share names within the same folder.
  - Right-click a Details heading to show or hide columns. Filename stays visible. Hiding Cat also hides the filter row and temporarily bypasses category filters. Your tags and previous filters are preserved.
  - All folders default to **Filename ↑** and remember your selected sort. Click a heading to sort and click again to reverse. If the active heading is hidden, its name and direction appear beside Search in Details or between the two headings in Thumbnails. Press **N** for Filename or **D** for Date modified in either view. Press the same key again to reverse the order. Drag a Details heading horizontally to move the column, or drag its edge to resize it. Abser remembers the column order and widths. **Alt**, **Ctrl** or **Shift** plus a click on Filename or Date modified switches which end of the text stays visible.
  - Press **B** in Video or Image mode to switch between views. In the gear menu, choose **Details** for compact video or image rows with a small Preview column, or **Thumbnails** for a responsive grid. Filenames are always shown. **Date modified** and **Resolution** are both on by default. Duration appears beside the filename, with the date and resolution below. Hide the date to put resolution just before duration on the filename line. **Truncate filename** controls whether long names are shortened in the middle or wrap. Choose **Auto**, **2** or **3** thumbnails per row. Auto starts at one column in a narrow window. Very wide windows add columns to keep thumbnails manageable.

  **Resolution** uses the original file dimensions in either orientation. For example, 1920 × 1080 is 1080p, 2048 × 1080 is 2K, 2560 × 1440 is 1440p, and 3840 × 2160 is 4K. A tilde marks an approximate match by total pixel count. Hover over the label for exact dimensions. Missing dimensions stay blank until available. Abser never downloads an online-only file solely to add resolution.

  **Animated thumbnails** is enabled by default for Video Thumbnails. When supported by your installed Windows media codecs, locally available visible videos cycle through five representative frames at 500 ms intervals (start, quarter, midpoint, three-quarters and near the end). Missing frames use the ordinary thumbnail. Abser keeps up to 64 MiB of decoded animation frames in memory (at most 128 videos per window) and stores complete five-frame previews in the bounded Abser cache. Frames in RAM remain available while scrolling. As soon as you stop, Abser loads saved frames for visible clips from disk, even while still thumbnails load or another video plays. Scrolling again cancels pending reads. New decoding runs one video at a time at low priority after scrolling and foreground work settle. The first frames can appear while later frames are still being prepared. Playback and dragging pause extraction. Animations never intentionally download online-only files. Very large, unsupported or slow-to-seek media may retain static thumbnails. Press **A** or use **Settings → Thumbnail view → Animated thumbnails** to switch animation off and on. Changed files and previews that have left both caches need to be decoded again.

  **Pause animations when inactive for** defaults to **0 seconds**. When you switch to another app, Abser freezes thumbnail animations and stops extracting new frames after that delay. Set a longer delay to keep watching previews while editing in another window, or clear the checkbox to keep visible thumbnails animating. Minimized windows and windows hidden on another virtual desktop pause immediately. Returning to Abser automatically resumes enabled animations. Pressing **A** to turn animations off keeps them off until you turn them on again.

  In Image mode, click a picture or press **+/-** to enlarge it beside its row. Click the enlarged picture or press **Escape** to close it. Online-only images can be enlarged from their cached thumbnails.

  ## Cloud folders

  In Windows sync folders, a cloud means online only and a filled green check means locally available. In Thumbnails these badges appear at the upper right of each thumbnail. Click the status icon to download a file without selecting or playing it. You can click more cloud icons while a download is in progress. In Thumbnails, each queued file shows **Waiting** with a spinner, then **Downloading** when its transfer starts. A green check appears when the file is available locally. This requests a local copy from the sync provider without permanently pinning it.

  **Auto-sync all files when opening a folder** is off by default. When enabled, opening or refreshing a cloud folder queues all online-only files directly in that folder, including those outside the current media view or filters. Expanded subfolders are scanned when opened, not recursively in advance. Downloads are kept locally, not permanently pinned, and continue if you browse to another folder. This can consume significant disk space and bandwidth. Leave it off to browse without downloading. Click a cloud icon to download a single file, or press **Space** to download and play selected audio or video.

  ### Auto-retrieve thumbnails and metadata

  By default, browsing online-only files uses cached thumbnails and leaves missing previews blank. Enable **Settings → Cloud files → Auto-retrieve thumbnails and metadata** to fill missing previews in Video and Image views, including the Preview column in Details. No cloud account connection in Abser is required.

  - Abser checks visible videos first, smallest file first, then works through the rest of the video list from smallest to largest. The display order stays the same. Search, date filters, categories and expanded subfolders determine which videos are listed. Scrolling lets the current file finish. Once scrolling has stopped for 500 ms, the new visible files take priority. Image mode checks only visible pictures.
  - Abser checks its own cache and the Windows thumbnail cache before downloading. A preview with no duration information may still require one download to check the duration. Unsupported durations are left blank. The badge and window title show **Retrieving thumbnail** or **Downloading** during a transfer. **This can download every video in the list in full.** Leave it off on a metered connection. Switching it off cancels the current temporary transfer.
  - Abser checks that the file is fully online-only, in sync and unpinned, and that downloading it would leave at least 512 MiB free. It skips partial downloads, unsupported providers and files that don't fit. Local files and explicit downloads are kept.
  - After reading a thumbnail or duration, Abser asks Windows to return the same, unchanged file to online-only, even if extraction failed. Windows or your cloud provider may delay or prevent this, so files can stay downloaded. Abser never deletes the source file. If it cannot confirm the space was released, it stops automatic retrieval and warns you. Check the file in Explorer and use the sync app’s **Make online-only** or **Free up space** command if needed. Forced shutdown can also leave a local copy.
  - This setting depends on Windows Cloud Files support in the installed sync app. A file can still lack a preview if its format or codec is unsupported.

  ### Cache

  Abser saves animation previews, static cloud thumbnails, cloud media dimensions and cloud video durations under `%LOCALAPPDATA%\Abser\Thumbnails`, including previews obtained while the files were already synced. Making a file online-only leaves this cache available across restarts, even with auto-retrieval off. The path, size and modification time must still match. Older versions may have displayed previews without saving them, so some files may need to be retrieved once. Abser periodically trims the shared disk cache to 2 GiB, removing animation previews first.

  - **Settings → Cache** shows the disk usage of saved stills, animation frames and metadata. **Clear** removes them for all folders and clears this window’s in-memory animations. Previews already on screen can remain in memory. Browsing or automatic retrieval can refill the cache.
  - Right-click the active **Refresh** button and choose **Clear cache & refresh**, or press **Ctrl+F5** or **Shift+F5**. Each clears just the current folder’s cache and reloads its list. Subfolders keep their caches.
  - Both commands leave your media files, settings, saved locations and category labels alone.

  ## Data and performance

  Preferences, locations and colour tags are saved in **%LOCALAPPDATA%\Abser**. Abser never writes metadata into media folders. Copy this settings folder separately to move preferences to another computer.

  Audio streams directly without waiting for waveform generation. The video player opens independently of thumbnail requests. Thumbnails use the Windows cache, with separate workers for the selection and visible files. Abser reads durations in the background when the Details column or sort order needs them. A dash indicates unavailable metadata, including MP3 files without seek information.

  ## Build

  Windows with Visual Studio 2022 C++ desktop tools and CMake 3.20 or newer:

  ```powershell
  cmake -S . -B build -A x64 -DBUILD_TESTING=ON
  cmake --build build --config Release --parallel
  ctest --test-dir build -C Release --output-on-failure
  cmake --install build --config Release --prefix dist/Abser
  Compress-Archive -Path dist/Abser -DestinationPath dist/Abser-Windows-x64.zip
  ```

  The Windows GitHub Actions workflow builds, tests, and packages the same portable ZIP on each push or pull request. Download it from the successful workflow run's **Artifacts** section.

  A MinGW-w64 toolchain file is also supplied at `cmake/mingw-x64.cmake`. The native C++ catalogue tests can be built on Linux.

  ## License

  MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

</details>


[Btn Download]: https://img.shields.io/badge/⤓_Download_(ZIP,_~0.9MB)-245E53?style=for-the-badge
[Link Download]: https://github.com/o-inha/abser/releases/download/v0.11.1/Abser-0.11.1-Windows-x64.zip
[Btn Support]: https://img.shields.io/badge/☕️_Insist_on_offering_me_a_coffee-323C4C?style=for-the-badge
[Link Support]: https://buymeacoffee.com/inha
