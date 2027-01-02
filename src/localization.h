#pragma once
#include <atomic>
#include <string>

// This catalogue is compiled into the portable executable. Translate only
// the interface. File paths, search terms and user labels stay untouched.
namespace abser::tr {
// Diagnostics can be produced by worker threads while Settings is open.
inline std::atomic<bool> japanese{false};
inline bool isJapanese() { return japanese.load(std::memory_order_relaxed); }

struct Text {
    const wchar_t* en;
    const wchar_t* ja;
    const wchar_t* operator()() const { return isJapanese() ? ja : en; }
};

inline constexpr const wchar_t* englishName = L"English";
inline constexpr const wchar_t* japaneseName = L"日本語";

// Settings
inline constexpr Text general{L"GENERAL", L"一般"};
inline constexpr Text language{L"Language", L"言語"};
inline constexpr Text pauseOnBlur{L"Auto-pause playback when switching apps [P]", L"アプリ切り替え時に再生を一時停止 [P]"};
inline constexpr Text separatePaths{L"Separate audio/video/image paths", L"音声・動画・画像で別々のフォルダーを使う"};
inline constexpr Text subfolders{L"Show subfolders", L"サブフォルダーを表示"};
inline constexpr Text categories{L"Show categories [C]", L"カテゴリーを表示 [C]"};
inline constexpr Text browsing{L"VIDEO/IMAGE BROWSING", L"動画・画像の表示"};
inline constexpr Text details{L"Details", L"詳細"};
inline constexpr Text thumbnails{L"Thumbnails", L"サムネイル"};
inline constexpr Text automatic{L"Auto", L"自動"};
inline constexpr Text twoAcross{L"2 per row", L"2列"};
inline constexpr Text threeAcross{L"3 per row", L"3列"};
inline constexpr Text alwaysOnTop{L"Always on top", L"常に手前に表示"};
inline constexpr Text dateChip{L"DATE", L"日付"};
inline constexpr Text maxPreview{L"Large preview max", L"拡大プレビューの上限"};
inline constexpr Text longestSide{L"longest side", L"長辺"};
inline constexpr Text height{L"height", L"高さ"};
inline constexpr Text width{L"width", L"幅"};
inline constexpr Text thumbnailView{L"THUMBNAIL VIEW", L"サムネイル表示"};
inline constexpr Text truncate{L"Truncate filename", L"ファイル名を省略"};
inline constexpr Text dateModified{L"Date modified", L"更新日時"};
inline constexpr Text resolution{L"Resolution", L"解像度"};
inline constexpr Text animate{L"Animated thumbnails [A]", L"サムネイルのアニメ表示 [A]"};
inline constexpr Text pauseAfter{L"Pause animations when inactive for", L"非アクティブ時の自動停止まで"};
inline constexpr Text seconds{L"s", L"秒"};
inline constexpr Text playback{L"PLAYBACK", L"再生"};
inline constexpr Text playerLocation{L"Video player location", L"動画プレーヤーの位置"};
inline constexpr Text bottom{L"Bottom", L"下部に固定"};
inline constexpr Text videoClick{L"Click playing video", L"再生中の動画をクリックしたとき"};
inline constexpr Text togglePause{L"Toggle Pause", L"再生・一時停止"};
inline constexpr Text toggleSize{L"Toggle Size", L"拡大・縮小"};
inline constexpr Text loop{L"Loop media [L]", L"リピート再生 [L]"};
inline constexpr Text cloudFiles{L"CLOUD FILES", L"クラウド上のファイル"};
inline constexpr Text cloudHelp{
    L"These settings apply only to cloud folders such as Dropbox, Google Drive and OneDrive.",
    L"Dropbox、Google ドライブ、OneDrive など、クラウド上のフォルダーにのみ適用されます。"};
inline constexpr Text syncAll{L"Auto-sync all files when opening a folder", L"フォルダーを開くときに全ファイルを自動同期"};
inline constexpr Text retrieve{L"Auto-retrieve thumbnails and metadata", L"サムネイルとメタデータを自動取得"};
inline constexpr Text temporaryFiles{
    L"Abser downloads cloud files temporarily, then tries to make them online-only again. "
    L"Some files may stay downloaded due to restrictions set by Windows or your cloud provider.",
    L"Abser はファイルを一時的にダウンロードし、サムネイルなどの取得後は可能な限りオンラインのみに戻します。"
    L"Windows やクラウドサービスの制限により、端末にファイルが残る場合があります。"};
inline constexpr Text cacheHeading{L"CACHE", L"キャッシュ"};
inline constexpr Text cacheSize{L"Abser cache", L"Abser のキャッシュ"};
inline constexpr Text clearing{L"Clearing…", L"削除中…"};
inline constexpr Text clearRefresh{L"Clear cache & refresh", L"キャッシュを削除して更新"};
inline constexpr Text cacheError{L"Could not access some cache files.", L"一部のキャッシュファイルにアクセスできませんでした。"};
inline constexpr Text shortcuts{L"KEYBOARD SHORTCUTS", L"キーボードショートカット"};
inline constexpr Text keyGuide{
        L"1: Audio  ·  2: Video  ·  3: Image  ·  4: Notepad  ·  Ctrl+O: Open folder  ·  "
        L"Ctrl+D: Save this location  ·  Ctrl+C: Copy media  ·  Space: Play/pause  ·  M: Mute  ·  L: Loop media  ·  "
        L"Up/down: Move in file list  ·  +/-: Toggle large preview  ·  Ctrl+N: New window  ·  "
        L"Ctrl+F: Search  ·  Ctrl+L: Path  ·  P: Auto-pause  ·  C: Categories  ·  N: Sort filename  ·  "
        L"D: Sort date  ·  B: Details / Thumbnails  ·  A: Animated thumbnails  ·  "
        L"F5 / Ctrl+R: Refresh  ·  Ctrl+F5 / Shift+F5: Clear cache & refresh  ·  "
        L"Click a color to isolate it  ·  Shift+click to toggle it  ·  "
        L"Shift+drag to reorder saved folders  ·  "
        L"Drag to Explorer to copy  ·  Shift+drag to move  ·  "
        L"Enter: Expand folder / confirm  ·  Esc: Stop / close preview  ·  "
        L"Left/right, Home/End, PgUp/PgDn: Thumbnail navigation",
        L"1 音声  ·  2 動画  ·  3 画像  ·  4 メモ帳  ·  Ctrl+O フォルダーを開く  ·  Ctrl+D 場所を保存  ·  Ctrl+C メディアをコピー  ·  Space 再生・一時停止  ·  M ミュート  ·  "
        L"L リピート  ·  ↑ ↓ ファイル選択  ·  ＋/－ プレビューの拡大・縮小  ·  Ctrl+N 新規ウィンドウ  ·  Ctrl+F 検索  ·  Ctrl+L パス  ·  "
        L"P 自動一時停止  ·  C カテゴリー  ·  N ファイル名順  ·  D 更新日時順  ·  B 詳細・サムネイル  ·  A アニメーション  ·  "
        L"F5 / Ctrl+R 更新  ·  Ctrl+F5 / Shift+F5 キャッシュを削除して更新  ·  "
        L"色をクリックでその色だけ表示  ·  Shift＋クリックで個別に切り替え  ·  "
        L"Shift＋ドラッグで保存済みの場所を並べ替え  ·  "
        L"エクスプローラーにドラッグでコピー  ·  Shift＋ドラッグで移動  ·  "
        L"Enter フォルダーの展開・決定  ·  Esc 停止・プレビューを閉じる  ·  "
        L"← →、Home、End、PgUp、PgDn サムネイル間を移動"};

// Navigation, tooltips and accessibility
inline constexpr Text audio{L"Audio", L"音声"};
inline constexpr Text video{L"Video", L"動画"};
inline constexpr Text image{L"Image", L"画像"};
inline constexpr Text refreshAudio{L"Refresh audio files (F5 / Ctrl+R)", L"音声ファイルを更新 (F5 / Ctrl+R)"};
inline constexpr Text refreshVideo{L"Refresh video files (F5 / Ctrl+R)", L"動画ファイルを更新 (F5 / Ctrl+R)"};
inline constexpr Text refreshImage{L"Refresh image files (F5 / Ctrl+R)", L"画像ファイルを更新 (F5 / Ctrl+R)"};
inline constexpr Text settings{L"Settings", L"設定"};
inline constexpr Text folderPath{L"Folder path", L"フォルダーのパス"};
inline constexpr Text search{L"Search", L"検索"};
inline constexpr Text clearSearch{L"Clear search", L"検索をクリア"};
inline constexpr Text reverseSort{L"Reverse current sort", L"並び順を反転"};
inline constexpr Text filterDates{L"Filter by date and time", L"日時で絞り込み"};
inline constexpr Text sortName{L"Sort by filename", L"ファイル名で並べ替え"};
inline constexpr Text sortDate{L"Sort by date modified", L"更新日時で並べ替え"};
inline constexpr Text previewWindow{L"Abser image preview", L"Abser 画像プレビュー"};
inline constexpr Text folderHeaders{L"Folder headers", L"フォルダーの見出し"};
inline constexpr Text mediaFiles{L"Media files", L"メディアファイル"};
inline constexpr Text playPause{L"Play / pause", L"再生・一時停止"};
inline constexpr Text volume{L"Volume", L"音量"};
inline constexpr Text playTip{L"Play / pause (Space)", L"再生・一時停止 (Space)"};
inline constexpr Text notepad{L"Notepad (4)", L"メモ帳 (4)"};
inline constexpr Text wordWrap{L"Word wrap", L"右端で折り返す"};
inline constexpr Text smallerText{L"Decrease text size", L"文字を小さくする"};
inline constexpr Text largerText{L"Increase text size", L"文字を大きくする"};
inline constexpr Text undoClear{L"Undo", L"元に戻す"};
inline constexpr Text noteLimit{L"This paste would exceed the 100,000-character limit. Nothing was pasted.",
                                L"メモの上限（100,000文字）を超えるため、貼り付けませんでした。"};
inline constexpr Text muteTip{L"Mute / unmute (M)", L"ミュートの切り替え (M)"};
inline constexpr Text searchTip{L"Filter filenames (Ctrl+F)", L"ファイル名で絞り込み (Ctrl+F)"};
inline constexpr Text mute{L"Mute", L"ミュート"};
inline constexpr Text unmute{L"Unmute", L"ミュート解除"};
inline constexpr Text download{L"Download", L"ダウンロード"};
inline constexpr Text local{L"Available locally", L"端末に保存済み"};
inline constexpr Text listViewport{L"Audio files viewport", L"ファイル一覧"};
inline constexpr Text smoothScroll{L"Smooth scrolling", L"スムーズスクロール"};
inline constexpr Text verticalScroll{L"Vertical scroll", L"縦スクロール"};
inline constexpr Text horizontalScroll{L"Horizontal scroll", L"横スクロール"};

// Folders, categories and files
inline constexpr Text cat{L"Cat", L"分類"};
inline constexpr Text filename{L"Filename", L"ファイル名"};
inline constexpr Text duration{L"Duration", L"長さ"};
inline constexpr Text preview{L"Preview", L"プレビュー"};
inline constexpr Text status{L"Status", L"状態"};
inline constexpr Text openFolder{L"Open folder", L"フォルダーを開く"};
inline constexpr Text renameCategory{L"RENAME CATEGORY", L"カテゴリー名の変更"};
inline constexpr Text openDirectory{L"Open directory…", L"フォルダーを開く…"};
inline constexpr Text removeLocation{L"Remove saved location", L"保存済みの場所から削除"};
inline constexpr Text saveLocation{L"Save this location", L"この場所を保存"};
inline constexpr Text saved{L"SAVED", L"保存済み"};
inline constexpr Text noSaved{L"No saved locations", L"保存済みの場所はありません"};
inline constexpr Text recent{L"RECENT", L"最近開いた場所"};
inline constexpr Text noRecent{L"No recent locations", L"最近開いた場所はありません"};
inline constexpr Text copyFrame{L"Copy frame", L"フレームをコピー"};
inline constexpr Text saveFrame{L"Save frame as...", L"フレームに名前を付けて保存..."};
inline constexpr Text saveFrameTitle{L"Save frame as", L"フレームに名前を付けて保存"};
inline constexpr Text frameError{L"Could not capture the paused frame. Try again after seeking finishes.",
                                 L"一時停止中のフレームを取得できませんでした。シークが完了してからもう一度お試しください。"};
inline constexpr Text saveFrameError{L"Could not save the frame.", L"フレームを保存できませんでした。"};
inline constexpr Text jpgImage{L"JPEG image (*.jpg, *.jpeg)", L"JPEG 画像 (*.jpg, *.jpeg)"};
inline constexpr Text pngImage{L"PNG image (*.png)", L"PNG 画像 (*.png)"};
inline constexpr Text copyMedia{L"Copy", L"コピー"};
inline constexpr Text copyFilename{L"Copy filename", L"ファイル名をコピー"};
inline constexpr Text copyPath{L"Copy path", L"パスをコピー"};
inline constexpr Text copyError{L"Could not copy to the clipboard.", L"クリップボードにコピーできませんでした。"};
inline constexpr Text rename{L"Rename", L"名前の変更"};
inline constexpr Text openingFolder{L"Opening folder…", L"フォルダーを開いています…"};
inline constexpr Text emptyStart{
    L"Open a folder\n\nPaste a path above and press Enter,\nor use the folders menu.",
    L"フォルダーを開く\n\n上の欄にパスを貼り付けて Enter を押すか、\nフォルダーメニューから選択してください。"};
inline constexpr Text noMatches{L"No files match your filters", L"条件に一致するファイルはありません"};
inline constexpr Text loading{L"Loading…", L"読み込み中…"};
inline constexpr Text unavailable{L"Unavailable", L"利用できません"};
inline constexpr Text empty{L"Empty", L"空のフォルダー"};

// Calendar
inline constexpr Text created{L"Created", L"作成日時"};
inline constexpr Text modified{L"Modified", L"更新日時"};
inline constexpr Text from{L"FROM", L"開始"};
inline constexpr Text to{L"TO", L"終了"};
inline constexpr Text hoursHelp{L"Hours apply daily  ·  Leave any field blank", L"時間帯は毎日共通です。空欄も可。"};
inline constexpr Text clear{L"Clear", L"クリア"};
inline constexpr Text apply{L"Apply", L"適用"};
inline constexpr Text invalidDate{L"Use a valid date (YYYY-MM-DD)", L"正しい日付を入力してください (YYYY-MM-DD)"};
inline constexpr Text dateOrder{L"End date is before start date", L"終了日が開始日より前です"};
inline constexpr Text invalidTime{L"Use a valid time (00:00 – 23:59)", L"正しい時刻を入力してください (00:00～23:59)"};

// Transport
inline constexpr Text waitingStatus{L"Waiting", L"待機中"};
inline constexpr Text onlineOnly{L"Online only · Space to download and play", L"オンラインのみ・Space でダウンロードして再生"};
inline constexpr Text cannotPlay{L"Cannot play this file", L"このファイルを再生できません"};
inline constexpr Text stopped{L"Stopped", L"停止中"};
inline constexpr Text opening{L"Opening", L"読み込み中"};
inline constexpr Text playing{L"Playing", L"再生中"};
inline constexpr Text paused{L"Paused", L"一時停止中"};
inline constexpr Text finished{L"Finished", L"再生終了"};
inline constexpr Text selectVideo{L"Select a video to preview", L"動画を選択してプレビュー"};
inline constexpr Text selectAudio{L"Click a file to listen", L"ファイルをクリックして試聴"};
inline constexpr Text transportHelp{
    L"\u2191 \u2193  Browse     Space  Pause / play",
    L"↑ ↓  ファイル選択    Space  再生・一時停止"};
inline constexpr Text downloadStatus{L"Downloading", L"ダウンロード中"};
inline constexpr Text retrieveStatus{L"Retrieving thumbnail", L"サムネイルを取得中"};

// Diagnostics
inline constexpr Text newWindowError{L"Could not open a new window.", L"新しいウィンドウを開けませんでした。"};
inline constexpr Text invalidName{L"Enter a valid filename without a path.", L"パスを含まない有効なファイル名を入力してください。"};
inline constexpr Text duplicateName{L"A file with this name already exists.", L"同じ名前のファイルがすでにあります。"};
inline constexpr Text renameHelp{
    L"Check the name, folder permissions and whether the file is in use.",
    L"ファイル名、フォルダーのアクセス権、ファイルが使用中かどうかを確認してください。"};
inline constexpr Text renameError{L"Could not rename file", L"ファイル名を変更できませんでした"};
inline constexpr Text dragError{L"Could not drag this file.", L"ファイルをドラッグできませんでした。"};
inline constexpr Text retrievalOff{L"Auto-retrieve thumbnails turned off", L"サムネイルの自動取得をオフにしました"};
inline constexpr Text downloadFailed{
    L"Download failed. Check the sync app and try again.",
    L"ダウンロードに失敗しました。同期アプリを確認して再試行してください。"};
inline constexpr Text unsupportedAudio{
    L"Cannot play this file (unsupported or damaged audio).",
    L"音声ファイルが非対応の形式か、破損しているため再生できません。"};
inline constexpr Text seekError{L"Could not seek in this file.", L"再生位置を変更できませんでした。"};
inline constexpr Text decodeAudio{L"The audio file could not be decoded.", L"音声ファイルをデコードできませんでした。"};
inline constexpr Text noOutput{L"No audio output is available.", L"利用可能な音声出力がありません。"};
inline constexpr Text openOutput{L"Cannot open the default audio output.", L"既定の音声出力を開けません。"};
inline constexpr Text startAudio{L"Cannot start audio playback.", L"音声の再生を開始できません。"};
inline constexpr Text mediaSupport{L"Windows media support unavailable", L"Windows のメディア機能を利用できません"};
inline constexpr Text openVideo{L"Could not open video", L"動画を開けませんでした"};
inline constexpr Text resumeVideo{L"Cannot resume video", L"動画の再生を再開できません"};
inline constexpr Text decodeVideo{L"Windows cannot decode this video", L"Windows でこの動画をデコードできません"};
inline constexpr Text repeatVideo{L"Could not repeat this video", L"動画をリピート再生できませんでした"};
inline constexpr Text noVideo{L"No playable video track", L"再生可能な映像トラックがありません"};
inline constexpr Text readCategories{L"Could not read saved categories.", L"保存したカテゴリーを読み込めませんでした。"};
inline constexpr Text readCategoryFile{L"The saved category file could not be read.", L"カテゴリーの保存ファイルを読み込めませんでした。"};
inline constexpr Text categoryFormat{
    L"The saved category file has an unrecognized format.",
    L"カテゴリーの保存ファイルの形式を認識できません。"};
inline constexpr Text finishRead{L"Could not finish reading saved categories.", L"保存したカテゴリーの読み込みが途中で失敗しました。"};
inline constexpr Text busySettings{
    L"Could not save settings while another window was writing them.",
    L"別のウィンドウが設定を書き込み中のため、保存できませんでした。"};
inline constexpr Text saveCategories{
    L"Could not save categories in AppData. Check that it is writable.",
    L"カテゴリーを保存できませんでした。AppData の書き込み権限を確認してください。"};
inline constexpr Text enterPath{L"Enter a folder path.", L"フォルダーのパスを入力してください。"};
inline constexpr Text missingFolder{L"Folder not found or unavailable.", L"フォルダーが見つからないか、利用できません。"};
inline constexpr Text readFolder{L"Could not read this folder.", L"フォルダーを読み込めませんでした。"};
inline constexpr Text readFiles{L"Some files could not be read from this folder.", L"一部のファイルを読み込めませんでした。"};
inline constexpr Text placeholder{L"Cloud placeholder unavailable", L"クラウド情報を取得できません"};
inline constexpr Text partial{L"Partially available locally", L"一部のみダウンロード済み"};
inline constexpr Text noTemporary{L"Unavailable for temporary download", L"一時ダウンロード不可"};
inline constexpr Text noSpace{L"Insufficient free space", L"空き容量不足"};
inline constexpr Text cloudOpen{L"Could not open cloud file", L"クラウドファイルを開けませんでした"};
inline constexpr Text saveThumbnail{
    L"Could not save the thumbnail in local AppData.",
    L"サムネイルをローカルの AppData に保存できませんでした。"};
inline constexpr Text createThumbnail{L"Could not create the thumbnail.", L"サムネイルを作成できませんでした。"};
inline constexpr Text noThumbnail{L"No thumbnail available", L"サムネイルなし"};
inline constexpr Text noDownload{L"Download unavailable", L"ダウンロード不可"};

inline constexpr Text releaseWarning{
    L"Windows could not confirm this file was returned to online-only. "
    L"Check its status in Explorer before trying again.\n\n",
    L"ファイルがオンラインのみに戻ったことを Windows で確認できませんでした。"
    L"エクスプローラーで状態を確認してから再試行してください。\n\n"};
inline constexpr Text noImages{L"No image files in this folder", L"このフォルダーには画像がありません"};
inline constexpr Text noVideos{L"No video files in this folder", L"このフォルダーには動画がありません"};
inline constexpr Text noAudio{L"No audio files in this folder", L"このフォルダーには音声ファイルがありません"};
inline constexpr Text columns[] = {cat, filename, duration, dateModified, preview, status};
inline constexpr Text toggleAllCategories{L"Toggle all categories", L"すべてのカテゴリーの選択と解除"};
inline constexpr Text allCategoriesTip{
    L"Select or clear all colors. Clear all to show only uncategorized files.",
    L"すべての色を選択または解除します。すべて解除すると未分類のファイルだけが表示されます。"};
inline constexpr Text removeCategory{L"Remove category", L"カテゴリーを解除"};
inline constexpr Text colors[] = {
    {L"", L""}, {L"Red", L"赤"}, {L"Orange", L"オレンジ"}, {L"Yellow", L"黄"},
    {L"Lime", L"黄緑"}, {L"Green", L"緑"}, {L"Cyan", L"水色"}, {L"Blue", L"青"},
    {L"Violet", L"紫"}, {L"Pink", L"ピンク"}, {L"Sand", L"ベージュ"}
};
inline std::wstring showCategory(const std::wstring& name) {
    return isJapanese() ? L"「" + name + L"」を表示" : L"Show " + name + L" category";
}
inline std::wstring restoreName(const std::wstring& name) {
    return isJapanese() ? L"空欄で「" + name + L"」に戻す" : L"Clear to restore “" + name + L"”";
}
inline constexpr Text weekdays[] = {
    {L"Mo", L"月"}, {L"Tu", L"火"}, {L"We", L"水"}, {L"Th", L"木"},
    {L"Fr", L"金"}, {L"Sa", L"土"}, {L"Su", L"日"}
};
inline std::wstring monthTitle(int year, int month) {
    constexpr const wchar_t* months[] = {L"January", L"February", L"March", L"April", L"May", L"June",
        L"July", L"August", L"September", L"October", L"November", L"December"};
    if (isJapanese()) return std::to_wstring(year) + L"年" + std::to_wstring(month) + L"月";
    return months[month - 1] + std::wstring(L" ") + std::to_wstring(year);
}
} // namespace abser::tr
