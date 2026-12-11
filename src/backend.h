#pragma once

#include <QDir>
#include <QString>
#include <QVariantMap>
#include <QList>
#include <QPair>
#include <functional>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QNetworkAccessManager>
#include <QNetworkReply>

// Backend state for MusicRip: scanning an audio CD (via cdparanoia), ripping
// its tracks under ~/Music/<album>/ as FLAC or MP3, and burning a folder of
// music to a blank audio CD (via ffmpeg + wodim). It reports progress as
// simple QVariants the window can bind directly.
class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString mode READ mode NOTIFY modeChanged)                  // "rip" | "burn"
    Q_PROPERTY(QString device READ device NOTIFY deviceChanged)            // e.g. /dev/sr0
    Q_PROPERTY(QString albumName READ albumName NOTIFY albumNameChanged)
    Q_PROPERTY(QString format READ format NOTIFY formatChanged)            // "flac" | "mp3"
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)            // idle|scanning|scanned|ripping|done|error|burning|burnDone
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QList<QVariant> tracks READ tracks NOTIFY tracksChanged)      // {number: int, seconds: double}
    Q_PROPERTY(int rippedCount READ rippedCount NOTIFY rippedCountChanged)
    Q_PROPERTY(QStringList albums READ albums NOTIFY albumsChanged)
    Q_PROPERTY(QList<QVariant> albumDetails READ albumDetails NOTIFY albumsChanged) // {name, path, trackCount}
    Q_PROPERTY(QString albumFolder READ albumFolder NOTIFY albumFolderChanged)
    Q_PROPERTY(QString lastFolder READ lastFolder NOTIFY lastFolderChanged)
    Q_PROPERTY(qreal progress READ progress NOTIFY progressChanged)        // 0.0..1.0 for the current job
    Q_PROPERTY(QString artistName READ artistName NOTIFY metadataChanged)    // applied artist (metadata)
    Q_PROPERTY(QString metadataState READ metadataState NOTIFY metadataChanged) // idle|searching|found|dismissed|applied
    Q_PROPERTY(QString metadataAlbum READ metadataAlbum NOTIFY metadataChanged)
    Q_PROPERTY(QString metadataArtist READ metadataArtist NOTIFY metadataChanged)
    Q_PROPERTY(QStringList metadataTracks READ metadataTracks NOTIFY metadataChanged)
    Q_PROPERTY(QStringList trackTitles READ trackTitles NOTIFY trackTitlesChanged)

public:
    explicit Backend(QObject *parent = nullptr,
                     QString musicFolder = QDir::homePath() + "/Music",
                     QString ripCommand = "cdparanoia",
                     QString ffmpegCommand = "ffmpeg",
                     QString burnCommand = "wodim");

    QString mode() const { return m_mode; }
    QString device() const { return m_device; }
    QString albumName() const { return m_albumName; }
    QString format() const { return m_format; }
    QString status() const { return m_status; }
    QString statusText() const { return m_statusText; }
    QList<QVariant> tracks() const { return m_tracks; }
    int rippedCount() const { return m_ripped; }
    QStringList albums() const { return m_albums; }
    QList<QVariant> albumDetails() const { return m_albumDetails; }
    QString albumFolder() const { return m_albumFolder; }
    QString lastFolder() const { return m_lastFolder; }
    qreal progress() const { return m_progress; }
    Q_INVOKABLE bool hasTracks() const { return !m_tracks.isEmpty(); }
    QString artistName() const { return m_artistName; }
    QString metadataState() const { return m_metadataState; }
    QString metadataAlbum() const { return m_metadataAlbum; }
    QString metadataArtist() const { return m_metadataArtist; }
    QStringList metadataTracks() const { return m_metadataTracks; }
    QStringList trackTitles() const { return m_trackTitles; }
    Q_INVOKABLE QString tocString() const;

    // Test-visible pure helpers so paths/filenames can be checked directly.
    static QString albumFolderPath(const QString &musicFolder, const QString &artist, const QString &album);
    static QString trackFileName(int trackIndex, const QString &title, const QString &format);

    ~Backend();

    Q_INVOKABLE void setMode(QString mode);
    Q_INVOKABLE void refreshDevices();
    Q_INVOKABLE void setDevice(QString device);
    Q_INVOKABLE void setAlbumName(QString name);
    Q_INVOKABLE void setFormat(QString format);
    Q_INVOKABLE void scan();
    Q_INVOKABLE void startRip();
    Q_INVOKABLE void refreshAlbums();
    Q_INVOKABLE void setAlbumFolder(QString path);
    Q_INVOKABLE void startBurn();
    Q_INVOKABLE void cancelJob();
    Q_INVOKABLE void detectMetadata();
    Q_INVOKABLE void useMetadata();
    Q_INVOKABLE void useMetadata(QString artist, QStringList titles);
    Q_INVOKABLE void skipMetadata();

signals:
    void modeChanged();
    void deviceChanged();
    void albumNameChanged();
    void formatChanged();
    void statusChanged();
    void statusTextChanged();
    void tracksChanged();
    void rippedCountChanged();
    void albumsChanged();
    void albumFolderChanged();
    void lastFolderChanged();
    void progressChanged();
    void metadataChanged();
    void trackTitlesChanged();

private:
    void refreshDevicesValue();
    QStringList findDevices() const;
    void setStatus(QString status, QString text);
    void fail(QString message);
    void runProcess(const QString &command, const QStringList &args,
                    const std::function<void(int exitCode, const QString &output)> &done);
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
    static QStringList audioTracks(const QString &folder);
    static QString sanitizeName(const QString &name);

    QString m_musicFolder;
    QString m_ripCommand;
    QString m_ffmpegCommand;
    QString m_burnCommand;

    QString m_mode = "rip";
    QString m_device;
    QString m_albumName;
    QString m_format = "flac";
    QString m_status = "idle";
    QString m_statusText;
    QList<QVariant> m_tracks;
    int m_ripped = 0;
    QStringList m_albums;
    QList<QVariant> m_albumDetails;
    QString m_albumFolder;
    QString m_lastFolder;
    qreal m_progress = 0.0;
    int m_burnTotal = 0;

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


    QTemporaryDir m_tmp;
    QList<QString> m_burnFiles;
    QList<QString> m_outputFiles;
    QProcess m_process;
    std::function<void(int exitCode, const QString &output)> m_onDone;
    bool m_cancel = false;
};
