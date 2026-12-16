> [!NOTE]  
> This is a 100% vibe-coded adhoc app. No human has written or reviewed the code.

# Abser

Small, portable media browser app for Windows. Designed as a narrow and compact sidebar beside your video editor or DAW. 
For two main purposes:
1) Convenient browsing, previewing and dragging of media.
2) Smart use of sync folders (Dropbox, Google Drive, OneDrive, etc.), to preview and sync files comfortably with limited storage space on the computer.

[![Btn Download]][Link Download] [![Btn Support]][Link Support]

<img width="660" alt="image" src="https://github.com/user-attachments/assets/4ca78d22-caf2-4424-8ff4-830ea413167e" />

### Basic features:
- Separate Audio, Video and Image browsers ("tabs")
  - You can open one folder in all, or a different folder in each.
  - Audio folder is always displayed as file list (no thumbs).
  - Video/image files are displayed as large thumbnails, or optionally as compact file list.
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
- Option to retrieve only thumbnails and metadata of entire folder upon opening it. App should "unsync" files after retrieving the data, but does not always do that.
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
  - **Image** uses the full window for browsing. Click or use the arrow keys to select a picture, tag it or drag it to another app. Video and Image share the Thumbnails and Details layout settings. Image mode hides playback controls and the Duration column. Abser lists JPEG, PNG, GIF, BMP, TIFF, WebP, HEIC, AVIF and several camera RAW formats, among others. Thumbnails depend on the handlers installed in Windows.
  
  ## Folders and search
  
  - Paste a path and press **Enter**, or use the stacked folders menu for **Open directory…**, **Save this location**, saved folders and the last ten distinct locations. Hover an entry and click its trash icon to remove it from that list. Your folders stay on disk.
  - **Separate audio/video/image paths** is on by default. Each mode remembers the last folder you opened in it. Turn it off in Settings to share one folder.
  - Turn on **Show subfolders** to see a full-width row for each folder. Click the row or press **Enter** on it to expand or collapse its contents in place. You can open several folders, including nested ones. A folder heading stays at the top as you scroll through its contents. Click the pinned heading to collapse that section.
  - Abser reads a folder when you expand it and keeps its contents until you change or refresh the root folder. The active Audio, Video or Image button shows a refresh arrow. Click it or press **F5** to refresh the folder. Abser reopens expanded sections, including nested ones, and keeps the file near the centre of your view in place when possible. **Backspace** goes to the parent of the path in the address field.
  - Search filters filenames as soon as you type two characters. Use the calendar to add any combination of inclusive date and time limits. Choose **Created**, **Modified** (local time) or **Filename**. The latter reads names such as `2024-04-28 13.41.03.mp4` and `20260417_183312.mp4`. A filename without a readable timestamp is excluded when that information is required.
  - Click a date field and pick a day or type **YYYY-MM-DD**. Times apply every day. A start of **20:00** alone finds evening files, and **22:00** through **02:00** spans midnight. Choose **Apply** or press **Enter**. **Clear** removes the date and time filter.
  - **Ctrl+N** opens another instance in the current folder. **Ctrl+L** focuses the path, **Ctrl+O** opens the folder chooser, **Ctrl+F** focuses search and **F5** refreshes. You can also drop a folder or file onto the window.
  
  ## Preview
  
  - In Audio or Video, click a file or use **Up/Down** to start playback. In a grid, **Left/Right** step through individual files and **Up/Down** move by row. The previous selection stays faintly highlighted.
  - **Space** pauses, resumes or replays a finished file. **Escape** stops while browsing, or clears the active search field.
  - Press **+** or **−** to switch between normal size and the last enlarged video size. Both keys work the same way, including on the numeric keypad. The first enlargement uses **Video player max height**.
  - The waveform is generated after audio starts. Click it to seek or drag to scrub. Seeking while paused keeps the audio paused.
  - In **Thumbnails**, video plays in place. Scroll the picture out of view and the same player moves above the controls. Scroll back to return it to the grid. Pausing hides the bottom player and keeps your position. An inline preview keeps its paused frame. Stopping or finishing a video releases the space.
  - Click the filename above the volume slider to scroll to the current file without restarting it. Abser reopens collapsed parent folders and temporarily shows a filtered-out file until you change the filter.
  - Click or drag the thin bar along the bottom edge of the video to seek. Click the bottom player or use the expand icon on a playing thumbnail to enlarge it. The preview extends toward the side with more room. Drag its outer edge to resize it proportionally. Click the enlarged picture to return to normal size.
  - Abser remembers both your normal or enlarged view and your last enlarged height across replays, video changes and app restarts. The thumbnail and bottom player share the same preference. Each video keeps its aspect ratio. Abser fits the height between the original picture size and **Video player max height**, within the monitor work area, without overwriting your preference.
  - **Details** uses the bottom player while a video is active. The bottom player uses a 16∶9 area by default. Enable **Taller player for portrait videos** to match the video's aspect ratio. In settings, drag **Video player max height** or type a value and press **Enter**. The default is 320 px, adjustable from 96 to 1080 px at 100% display scaling. The picture stays proportional and leaves room for browsing.
  - Click or drag on the volume bar. Click the speaker to mute or restore the previous level. Audio and video share the volume setting.
  - Drag a file to Explorer or another app. Windows negotiates copy, move or link with the destination. Moving far enough to start a drag pauses the preview, even if the drop is cancelled. Switching apps also pauses playback by default. Turn that off in the gear menu.
  
  ## Categories, columns and thumbnails
  
  - Press **C** to show or hide categories. Click a coloured square to clear the tag. Click an unassigned square to apply the last colour, or to open the picker if you have yet to choose a colour. Right-click to choose another colour.
  - Right-click a filename and choose **Rename** to edit it in place. The extension stays outside the initial selection. Press **Enter** to save or **Escape** to cancel. The tag follows the renamed file. Renaming a file being previewed stops its playback.
  - Click the colour filters to toggle them. Hold **Alt**, **Ctrl** or **Shift** and click a colour to isolate it. Repeat to restore the previous combination.
  - Right-click a filter in the colour bar to name it for the current folder. Press **Enter** or click the tick to save, **Escape** to cancel, or clear the field and save to restore the colour name. Hover over a filter to see its name. All three modes share names within the same folder.
  - Right-click a Details heading to show or hide columns. Filename stays visible. Hiding Cat also hides the filter row and temporarily bypasses category filters. Your tags and previous filters are preserved.
  - Click a heading to sort and click again to reverse. Press **N** for Filename or **D** for Date modified in either view. Press the same key again to reverse the order. Drag a Details heading horizontally to move the column, or drag its edge to resize it. Abser remembers the column order and widths. **Alt**, **Ctrl** or **Shift** plus a click on Filename or Date modified switches which end of the text stays visible.
  - In the gear menu, choose **Details** for compact video or image rows with a small Preview column, or **Thumbnails** for a responsive grid. Toggle filenames, dates and middle truncation independently. Choose **Auto**, **2** or **3** thumbnails per row. Auto starts at one column in a narrow window. Very wide windows add columns to keep thumbnails manageable.
  
  ## Cloud folders
  
  In Windows sync folders, a cloud means online only and a filled green check means locally available. In Thumbnails these badges appear at the upper right of each thumbnail. Click the status icon to download a file without selecting or playing it. This requests a local copy from the sync provider without permanently pinning it.
  
  **Auto-sync on select** is off by default. With it off, click the cloud icon to download a picture. For audio and video, select an online-only item and press **Space** or Play to download and preview it. With it on, selection starts the download and selected audio or video plays when available. Moving to another selection cancels an outstanding preview request. Downloads you started with the cloud icon continue independently. Abser checks visible files for status changes using their Windows attributes.
  
  ### Auto-retrieve thumbnails
  
  By default, browsing online-only files uses cached thumbnails and leaves missing previews blank. Enable **Settings → Online-only files → Auto-retrieve thumbnails** to fill missing previews in Video and Image views, including the Preview column in Details. No cloud account connection in Abser is required.
  
  - After scrolling settles, Abser asks the installed Windows sync app to temporarily download one visible file at a time. **This can transfer the entire file**, even for a tiny thumbnail. Leave this off on a metered connection. Turn it off to cancel the current temporary transfer.
  - Abser checks that the file is fully online-only, in sync and unpinned, and that downloading it would leave at least 512 MiB free. It skips partial downloads, unsupported providers and files that don't fit. Local files and explicit downloads are kept.
  - After requesting a thumbnail, Abser asks Windows to return the same, unchanged file to online-only, even if thumbnail creation failed. It never deletes the source file. If it cannot confirm the space was released, it stops automatic retrieval and warns you. Check the file in Explorer and use the sync app’s **Make online-only** or **Free up space** command if needed. Forced shutdown can also leave a local copy.
  - Abser stores the retrieved previews as JPEGs under `%LOCALAPPDATA%\Abser\Thumbnails`. They remain available with retrieval switched off. The cache is periodically trimmed to 256 MiB. Close Abser and remove that cache folder to clear it.
  - This setting depends on Windows Cloud Files support in the installed sync app. A file can still lack a preview if its format or codec is unsupported.
  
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
