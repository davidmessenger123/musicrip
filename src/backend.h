#pragma once

#include <QDir>
#include <QString>
#include <QVariantMap>
#include <QList>
#include <QPair>
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QMediaPlayer>
#include <QAudioOutput>

// Backend state for MusicRip: scanning an audio CD (via cdparanoia), ripping
// its tracks under ~/Music/<album>/ as FLAC or MP3, burning a folder of
// music to a blank audio CD (via ffmpeg + wodim), and searching YouTube and
// downloading a result as MP3 (via yt-dlp). It reports progress as simple
// QVariants the window can bind directly.
class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString mode READ mode NOTIFY modeChanged)                  // "rip" | "burn"
    Q_PROPERTY(QString device READ device NOTIFY deviceChanged)            // e.g. /dev/sr0
    Q_PROPERTY(QString albumName READ albumName NOTIFY albumNameChanged)
    Q_PROPERTY(QString format READ format NOTIFY formatChanged)            // "flac" | "mp3"
    Q_PROPERTY(QString outputFolder READ outputFolder NOTIFY outputFolderChanged)   // folder ripped tracks are saved under
    Q_PROPERTY(QString mp3Quality READ mp3Quality NOTIFY mp3QualityChanged)         // "high" | "standard" | "low"
    Q_PROPERTY(QString downloadBitrate READ downloadBitrate NOTIFY downloadBitrateChanged) // "128" | "192" | "256" | "320"
    Q_PROPERTY(QList<QVariant> searchResults READ searchResults NOTIFY searchResultsChanged) // {id, title, channel, duration}
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)            // idle|scanning|scanned|searching|results|downloading|ripping|done|error|burning|updating
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QList<QVariant> tracks READ tracks NOTIFY tracksChanged)      // {number: int, seconds: double}
    Q_PROPERTY(int rippedCount READ rippedCount NOTIFY rippedCountChanged)
    Q_PROPERTY(QStringList albums READ albums NOTIFY albumsChanged)
    Q_PROPERTY(QList<QVariant> albumDetails READ albumDetails NOTIFY albumsChanged) // {name, path, trackCount}
    Q_PROPERTY(QString albumFolder READ albumFolder NOTIFY albumFolderChanged)
    Q_PROPERTY(QString burnSpeed READ burnSpeed NOTIFY burnSpeedChanged)     // auto|4x|8x|16x|32x
    Q_PROPERTY(qreal albumDuration READ albumDuration NOTIFY albumDurationChanged)     // seconds in the selected album; -1 while probing/unknown
    Q_PROPERTY(QString albumFit READ albumFit NOTIFY albumDurationChanged)                // unknown|fits|tooBig
    Q_PROPERTY(QString updateState READ updateState NOTIFY updateStateChanged)  // idle|checking|available|current|failed
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateStateChanged)  // latest release tag, e.g. "v0.2.0"
    Q_PROPERTY(QString currentVersion READ currentVersion NOTIFY currentVersionChanged)  // the version this build was made with
    Q_PROPERTY(QString lastFolder READ lastFolder NOTIFY lastFolderChanged)
    Q_PROPERTY(qreal progress READ progress NOTIFY progressChanged)        // 0.0..1.0 for the current job
    Q_PROPERTY(QString artistName READ artistName NOTIFY metadataChanged)    // applied artist (metadata)
    Q_PROPERTY(QString metadataState READ metadataState NOTIFY metadataChanged) // idle|searching|found|dismissed|applied
    Q_PROPERTY(QString metadataAlbum READ metadataAlbum NOTIFY metadataChanged)
    Q_PROPERTY(QString metadataArtist READ metadataArtist NOTIFY metadataChanged)
    Q_PROPERTY(QStringList metadataTracks READ metadataTracks NOTIFY metadataChanged)
    Q_PROPERTY(QStringList burnOrder READ burnOrder NOTIFY burnOrderChanged)     // the disk album's tracks in the selected burn order
    Q_PROPERTY(QStringList trackTitles READ trackTitles NOTIFY trackTitlesChanged)
    Q_PROPERTY(QStringList playerTracks READ playerTracks NOTIFY playerTracksChanged)
    Q_PROPERTY(QStringList playerTrackTitles READ playerTrackTitles NOTIFY playerTrackTitlesChanged)
    Q_PROPERTY(int playerIndex READ playerIndex NOTIFY playerIndexChanged)
    Q_PROPERTY(QString playerState READ playerState NOTIFY playerStateChanged)
    Q_PROPERTY(qreal playerPosition READ playerPosition NOTIFY playerPositionChanged)
    Q_PROPERTY(qreal playerDuration READ playerDuration NOTIFY playerDurationChanged)
    Q_PROPERTY(qreal playerVolume READ playerVolume NOTIFY playerVolumeChanged)
    Q_PROPERTY(bool playerMuted READ playerMuted NOTIFY playerMutedChanged)
    Q_PROPERTY(QString playerArtwork READ playerArtwork NOTIFY playerArtworkChanged)
    Q_PROPERTY(bool playerShuffle READ playerShuffle NOTIFY playerShuffleChanged)
    Q_PROPERTY(QString playerRepeat READ playerRepeat NOTIFY playerRepeatChanged)
    Q_PROPERTY(QString playerError READ playerError NOTIFY playerErrorChanged)
    Q_PROPERTY(QString playerCoverState READ playerCoverState NOTIFY playerCoverStateChanged)
    Q_PROPERTY(QStringList playerLookupTitles READ playerLookupTitles NOTIFY playerLookupTitlesChanged)

public:
    explicit Backend(QObject *parent = nullptr,
                     QString musicFolder = QDir::homePath() + "/Music",
                     QString ripCommand = "cdparanoia",
                     QString ffmpegCommand = "ffmpeg",
                     QString burnCommand = "wodim",
                     QString ffprobeCommand = "ffprobe",
                     QString ytDlpCommand = "yt-dlp",
                     QString currentVersion = "0.12.0",
                     QString updateRepo = QStringLiteral("davidmessenger123/musicrip"));

    QString mode() const { return m_mode; }
    QString device() const { return m_device; }
    QString albumName() const { return m_albumName; }
    QString format() const { return m_format; }
    QString outputFolder() const { return m_outputFolder; }
    QString mp3Quality() const { return m_mp3Quality; }
    QString downloadBitrate() const { return m_downloadBitrate; }
    QList<QVariant> searchResults() const { return m_searchResults; }
    QString status() const { return m_status; }
    QString statusText() const { return m_statusText; }
    QList<QVariant> tracks() const { return m_tracks; }
    int rippedCount() const { return m_ripped; }
    QStringList albums() const { return m_albums; }
    QList<QVariant> albumDetails() const { return m_albumDetails; }
    QString albumFolder() const { return m_albumFolder; }
    QString burnSpeed() const { return m_burnSpeed; }
    qreal albumDuration() const { return m_albumDuration; }
    QString updateState() const { return m_updateState; }
    QString updateVersion() const { return m_updateVersion; }
    QString currentVersion() const { return m_currentVersion; }
    QString albumFit() const;
    QString lastFolder() const { return m_lastFolder; }
    qreal progress() const { return m_progress; }
    Q_INVOKABLE bool hasTracks() const { return !m_tracks.isEmpty(); }
    QString artistName() const { return m_artistName; }
    QString metadataState() const { return m_metadataState; }
    QString metadataAlbum() const { return m_metadataAlbum; }
    QString metadataArtist() const { return m_metadataArtist; }
    QStringList metadataTracks() const { return m_metadataTracks; }
    QStringList burnOrder() const { return m_burnFiles; }
    Q_INVOKABLE double durationFor(const QString &path) const { return m_trackDurations.value(path, -1.0); }
    QStringList trackTitles() const { return m_trackTitles; }
    QStringList playerTracks() const { return m_playerTracks; }
    QStringList playerTrackTitles() const { return m_playerTrackTitles; }
    int playerIndex() const { return m_playerIndex; }
    QString playerState() const { return m_playerState; }
    qreal playerPosition() const { return m_playerPosition; }
    qreal playerDuration() const { return m_playerDuration; }
    qreal playerVolume() const { return m_playerVolume; }
    bool playerMuted() const { return m_playerMuted; }
    bool playerShuffle() const { return m_playerShuffle; }
    QString playerRepeat() const { return m_playerRepeat; }
    QString playerError() const { return m_playerError; }
    QString playerArtwork() const { return m_playerArtwork; }
    QString playerCoverState() const { return m_playerCoverState; }
    QStringList playerLookupTitles() const { return m_playerLookupTitles; }
    QString trackTitle(const QString &path) const;
    Q_INVOKABLE QString tocString() const;

    // Test-visible pure helpers so paths/filenames can be checked directly.
    static QString albumFolderPath(const QString &musicFolder, const QString &artist, const QString &album);
    static QString trackFileName(int trackIndex, const QString &title, const QString &format);

    // Pure helpers for the YouTube downloader, kept test-visible.
    static QList<QVariant> parseSearchResults(const QByteArray &json);
    static QString downloadFilePath(const QString &outputFolder, const QString &channel, const QString &title);
    static QStringList parseSongList(const QString &contents);
    static QString songListFolder(const QString &musicFolder, const QString &filePath);
    static QString lyricSearchQuery(const QString &query);
    static int pickLyricResult(const QList<QVariant> &results);

    // Pure helper, kept test-visible: embedded artwork of a single track.
    QString embeddedArtwork(const QString &path) const;

    // Pure helpers for the player cover lookup, kept test-visible.
    static QString releaseSearchUrl(const QString &album);
    static QString releaseLookupUrl(const QString &mbid);
    static QString findReleaseMbid(const QString &searchJson, int trackCount);
    static QStringList releaseTrackTitles(const QString &lookupJson, int trackCount);
    static QString pickFrontThumbnailUrl(const QString &caaJson);
    static QString imageDataUrl(const QByteArray &bytes);

    // Pure helpers for the update check, kept test-visible.
    static bool isNewerVersion(const QString &latest, const QString &current);
    static bool latestReleaseInfo(const QString &json, QString &tag);

    ~Backend();

    Q_INVOKABLE void setMode(QString mode);
    Q_INVOKABLE void refreshDevices();
    Q_INVOKABLE void setDevice(QString device);
    Q_INVOKABLE void setAlbumName(QString name);
    Q_INVOKABLE void setFormat(QString format);
    Q_INVOKABLE void setOutputFolder(QString path);
    Q_INVOKABLE void setMp3Quality(QString quality);
    Q_INVOKABLE void setDownloadBitrate(QString bitrate);
    Q_INVOKABLE void searchYoutube(QString query);
    Q_INVOKABLE void downloadSearchResult(int index);
    Q_INVOKABLE void downloadSongList(QString path);
    Q_INVOKABLE void scan();
    Q_INVOKABLE void startRip();
    Q_INVOKABLE void refreshAlbums();
    Q_INVOKABLE void setAlbumFolder(QString path);
    Q_INVOKABLE void fetchPlayerCover();
    Q_INVOKABLE void moveBurnTrack(int from, int to);
    Q_INVOKABLE void setBurnSpeed(QString speed);
    Q_INVOKABLE void startBurn();
    Q_INVOKABLE void cancelJob();
    Q_INVOKABLE void detectMetadata();
    Q_INVOKABLE void useMetadata();
    Q_INVOKABLE void useMetadata(QString artist, QStringList titles);
    Q_INVOKABLE void skipMetadata();
    Q_INVOKABLE void checkUpdate();
    Q_INVOKABLE void startUpdate();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void togglePlayPause();
    Q_INVOKABLE void nextTrack();
    Q_INVOKABLE void previousTrack();
    Q_INVOKABLE void goToTrack(int index);
    Q_INVOKABLE void setPlayerPosition(qreal seconds);
    Q_INVOKABLE void setPlayerVolume(qreal volume);
    Q_INVOKABLE void togglePlayerMute();
    Q_INVOKABLE void togglePlayerShuffle();
    Q_INVOKABLE void cyclePlayerRepeat();

    // Where the update runs. Tests point it at a fake clone; the app leaves
    // the default.
    void setSourceDir(const QString &dir);

signals:
    void modeChanged();
    void deviceChanged();
    void albumNameChanged();
    void formatChanged();
    void outputFolderChanged();
    void mp3QualityChanged();
    void downloadBitrateChanged();
    void searchResultsChanged();
    void statusChanged();
    void statusTextChanged();
    void tracksChanged();
    void rippedCountChanged();
    void albumsChanged();
    void albumFolderChanged();
    void burnSpeedChanged();
    void albumDurationChanged();
    void lastFolderChanged();
    void progressChanged();
    void metadataChanged();
    void trackTitlesChanged();
    void burnOrderChanged();
    void trackDurationsChanged();
    void updateStateChanged();
    void updateFinished(bool success);
    void currentVersionChanged();
    void playerTracksChanged();
    void playerIndexChanged();
    void playerStateChanged();
    void playerPositionChanged();
    void playerDurationChanged();
    void playerVolumeChanged();
    void playerMutedChanged();
    void playerShuffleChanged();
    void playerRepeatChanged();
    void playerErrorChanged();
    void playerArtworkChanged();
    void playerTrackTitlesChanged();
    void playerCoverStateChanged();
    void playerLookupTitlesChanged();

private:
    void refreshDevicesValue();
    void loadArtwork(const QString &path);
    QStringList findDevices() const;
    bool jobRunning() const;
    void setStatus(QString status, QString text);
    void fail(QString message);
    void runProcess(const QString &command, const QStringList &args,
                    const std::function<void(int exitCode, const QString &output)> &done,
                    const std::function<void(const QString &output)> &onOutput = nullptr);
    void handleYtDlpOutput(const QString &chunk);
    void cleanupDownloadTemp();
    void resetSongBatch();
    void startNextBatchSong();
    void startBatchDownload(const QVariantMap &result);
    void batchItemFailed(const QString &reason);
    void finishSongBatch();
    void startRipTrack(int index);
    void convertTrack(int index, const QString &in);
    void finishRip();
    void startBurnStep(int index);
    void burnMusic();
    void finishBurn();
    void setProgress(qreal value);
    void setMetadataState(const QString &state);
    void finishMetadata(const QString &state, const QString &statusText = QString());
    void abortMetadata();
    void setUpdateState(const QString &state);
    static QStringList audioTracks(const QString &folder);
    static QString sanitizeName(const QString &name);
    void resetDuration();
    void probeAlbumFiles();
    void startProbe(int generation);
    bool burnOrderMatches(const QStringList &natural) const;
    void rebuildPlayerTracks();
    void handleTrackEnd();
    int shuffleTracks() const;
    void setCoverState(const QString &state);
    void resetFetchedAlbumData();
    QNetworkReply *networkGet(const QString &url);
    void startCoverSearch(const QString &album, const QString &folderName, int trackCount, int attempt);
    void startReleaseLookup(const QString &album, int trackCount, const QString &mbid, int attempt);
    void startCoverIndex(const QString &album, const QString &mbid, int attempt);
    void startCoverDownload(const QString &album, const QString &imageUrl);

    QString m_musicFolder;
    QString m_ripCommand;
    QString m_ffmpegCommand;
    QString m_burnCommand;
    QString m_burnSpeed = "auto";
    QString m_ffprobeCommand;
    QString m_ytDlpCommand;
    QString m_currentVersion;
    QString m_updateRepo;
    QString m_updateState = "idle";
    QString m_updateVersion;
    QNetworkReply *m_updateReply = nullptr;
    QString m_sourceDir;

    QString m_mode = "player";
    QString m_device;
    QString m_albumName;
    QString m_format = "flac";
    QString m_outputFolder;
    QString m_mp3Quality = "standard";
    QString m_downloadBitrate = "320";
    QList<QVariant> m_searchResults;
    QString m_downloadTitle;
    QString m_downloadDest;
    QString m_downloadTmp;
    QString m_downloadOutput;
    int m_downloadRun = 0;
    QStringList m_batchQueries;
    QString m_batchFolder;
    QString m_batchLastError;
    int m_batchIndex = 0;
    int m_batchTotal = 0;
    int m_batchSaved = 0;
    int m_batchFailed = 0;
    int m_batchRun = 0;
    QString m_status = "idle";
    QString m_statusText;
    QList<QVariant> m_tracks;
    int m_ripped = 0;
    QStringList m_albums;
    QList<QVariant> m_albumDetails;
    QString m_albumFolder;
    QString m_lastFolder;
    qreal m_progress = 0.0;
    qreal m_albumDuration = -1.0;
    QProcess m_albumProbe;
    QMetaObject::Connection m_probeReadyReadConn;
    QMetaObject::Connection m_probeFinishedConn;
    QString m_probeOutput;
    QStringList m_probeFiles;
    int m_probeIndex = 0;
    qreal m_probeTotal = 0.0;
    bool m_probeFailed = false;
    int m_probeGeneration = 0;
    int m_burnTotal = 0;
    QMap<QString, double> m_trackDurations;   // per-track durations by path, from the disk-fit probe

    // Metadata (MusicBrainz) state
    QString m_artistName;          // applied artist for the current track set
    QStringList m_trackTitles;     // applied titles, 1-based index aligned with m_tracks
    QString m_metadataState = "idle";
    QString m_metadataAlbum;
    QString m_metadataArtist;
    QStringList m_metadataTracks;
    QNetworkAccessManager m_network;
    QNetworkReply *m_metadataReply = nullptr;
    int m_totalSectors = 0;        // lead-out sectors from the scan

    // Media player: plays the selected album's tracks from the library
    QMediaPlayer m_player;
    QAudioOutput m_audioOutput;
    QStringList m_playerTracks;
    QStringList m_playerTrackTitles;
    int m_playerIndex = -1;
    QString m_playerState = "stopped"; // stopped | playing | paused
    qreal m_playerPosition = 0.0;
    qreal m_playerDuration = 0.0;
    qreal m_playerVolume = 1.0;
    bool m_playerMuted = false;
    bool m_playerShuffle = false;
    QString m_playerRepeat = "off";    // off | all | one
    QString m_playerError;
    QString m_playerArtwork;
    QString m_playerCoverState = "idle";     // idle | searching | found | none
    QStringList m_playerLookupTitles;         // album-scoped titles from the MusicBrainz lookup
    QString m_playerCoverUrl;                 // album-scoped fetched artwork (data URL)
    QString m_fetchedAlbumPath;                // the album the fetched data belongs to
    QNetworkReply *m_coverReply = nullptr;


    QTemporaryDir m_tmp;
    QStringList m_burnFiles;
    QList<QString> m_outputFiles;
    QProcess m_process;
    QString m_processCommand;
    QByteArray m_processOutput;
    std::function<void(int exitCode, const QString &output)> m_onDone;
    std::function<void(const QString &output)> m_onOutput;
    bool m_cancel = false;
};
