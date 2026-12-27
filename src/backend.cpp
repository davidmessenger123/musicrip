#include "backend.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QPair>
#include <QMap>
#include <QUrl>
#include <QRandomGenerator>
#include <algorithm>
#include <functional>
#include <memory>
#include <QTimer>

namespace {

const QStringList &audioSuffixes() {
    static const QStringList suffixes{"flac", "mp3", "wav", "ogg", "m4a", "aac"};
    return suffixes;
}

// Natural comparison: digit runs compare as numbers, everything else
// lexicographically, so track-2 sorts before track-10. A run may have
// leading zeros ("01" counts as 1), so strip them before comparing.
bool naturalLess(const QString &a, const QString &b) {
    int i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i].isDigit() && b[j].isDigit()) {
            const int ai = i, bi = j;
            while (i < a.size() && a[i].isDigit()) ++i;
            while (j < b.size() && b[j].isDigit()) ++j;
            QString sa = a.mid(ai, i - ai), sb = b.mid(bi, j - bi);
            while (sa.size() > 1 && sa.at(0) == QLatin1Char('0')) sa = sa.mid(1);
            while (sb.size() > 1 && sb.at(0) == QLatin1Char('0')) sb = sb.mid(1);
            if (sa.size() != sb.size()) return sa.size() < sb.size();
            if (sa != sb) return sa < sb;
        } else {
            if (a.at(i) != b.at(j)) return a.at(i) < b.at(j);
            ++i;
            ++j;
        }
    }
    return i < j;
}


// wodim wraps most of its own messages in "wodim: " — both real errors
// (e.g. "wodim: Input/output error. write_g1: scsi sendcmd: no error")
// and warnings (e.g. "wodim: Warning: Cannot read drive buffer.",
// "wodim: Warning: The DMA speed test has been skipped."). Both carry the
// same prefix, so a "wodim:" line only counts as a real error when it does
// not look like a warning. Header lines (scsidev:/devname:/scsibus:) and
// informational lines carry no prefix at all, so they are ignored too.
// If no real-error line is present, the function returns an empty string
// and the caller treats the write as done.
QString wodimReason(const QString &output) {
    for (const QString &line : output.trimmed().split('\n')) {
        const QString trimmed = line.trimmed();
        if (!trimmed.startsWith(QStringLiteral("wodim:")))
            continue;
        const QString reason = trimmed.mid(QStringLiteral("wodim:").length()).trimmed();
        if (reason.isEmpty())
            continue;
        if (reason.contains(QStringLiteral("warning"), Qt::CaseInsensitive)
            || reason.contains(QStringLiteral("privileges"), Qt::CaseInsensitive))
            continue;
        return reason.left(160);
    }
    return QString();
}

// The human-readable reason from yt-dlp's output: its "ERROR:" line when
// there is one (warnings and info lines come first), otherwise the first
// non-empty line.
QString youtubeReason(const QString &output) {
    for (const QString &line : output.split('\n')) {
        const QString trimmed = line.trimmed();
        if (!trimmed.startsWith(QStringLiteral("ERROR:")))
            continue;
        const QString reason = trimmed.mid(QStringLiteral("ERROR:").size()).trimmed();
        if (!reason.isEmpty())
            return reason.left(200);
    }
    return output.trimmed().split('\n').value(0).trimmed().left(200);
}

// The yt-dlp arguments for downloading one video and converting it to MP3.
QStringList ytDlpDownloadArgs(const QString &bitrate, const QString &outputTemplate, const QString &id) {
    return {
        QStringLiteral("--newline"),
        QStringLiteral("--progress-template"), QStringLiteral("download:PCT=%(progress._percent_str)s"),
        QStringLiteral("-x"),
        QStringLiteral("--audio-format"), QStringLiteral("mp3"),
        QStringLiteral("--audio-quality"), bitrate + QLatin1Char('K'),
        QStringLiteral("--embed-metadata"),
        QStringLiteral("--embed-thumbnail"),
        QStringLiteral("--no-playlist"),
        QStringLiteral("-o"), outputTemplate,
        QStringLiteral("https://www.youtube.com/watch?v=") + id,
    };
}

// A path that does not exist yet: the path itself, or "name (2).ext" etc.
QString uniqueFilePath(const QString &path) {
    if (!QFile::exists(path))
        return path;
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    const int dot = path.lastIndexOf(QLatin1Char('.'));
    const bool hasExt = dot > slash;
    const QString base = hasExt ? path.left(dot) : path;
    const QString ext = hasExt ? path.mid(dot) : QString();
    for (int n = 2; n < 1000; ++n) {
        const QString candidate = QStringLiteral("%1 (%2)%3").arg(base).arg(n).arg(ext);
        if (!QFile::exists(candidate))
            return candidate;
    }
    return path;
}

} // namespace

Backend::~Backend() {
    m_player.stop();
    m_cancel = true;
    m_onOutput = nullptr;
    // Disconnect the probe slots before killing the probe: the finished signal
    // fires inside waitForFinished and would restart the probe on a dying object.
    QObject::disconnect(m_probeReadyReadConn);
    QObject::disconnect(m_probeFinishedConn);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished(1000);
    }
    if (m_albumProbe.state() != QProcess::NotRunning) {
        m_albumProbe.kill();
        m_albumProbe.waitForFinished(4000);
    }
    if (m_updateReply) {
        m_updateReply->abort();
        m_updateReply = nullptr;
    }
}

Backend::Backend(QObject *parent, QString musicFolder, QString ripCommand, QString ffmpegCommand, QString burnCommand, QString ffprobeCommand, QString ytDlpCommand, QString currentVersion, QString updateRepo)
    : QObject(parent),
      m_musicFolder(musicFolder),
      m_outputFolder(musicFolder),
      m_ripCommand(ripCommand),
      m_ffmpegCommand(ffmpegCommand),
      m_burnCommand(burnCommand),
      m_ffprobeCommand(ffprobeCommand),
      m_ytDlpCommand(ytDlpCommand),
      m_currentVersion(currentVersion),
      m_updateRepo(updateRepo),
      m_sourceDir(QDir::homePath() + "/Work/musicrip") {
    m_tmp.setAutoRemove(true);
    m_process.setProcessChannelMode(QProcess::MergedChannels);
    connect(&m_process, &QProcess::readyRead, this, [this] {
        const QByteArray chunk = m_process.readAll();
        m_processOutput += chunk;
        if (m_onOutput)
            m_onOutput(QString::fromLocal8Bit(chunk));
    });
    connect(&m_process, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus) {
        m_cancel = false;
        m_processOutput += m_process.readAll();
        m_onOutput = nullptr;
        const auto done = m_onDone;
        m_onDone = nullptr;
        if (done)
            done(exitCode, QString::fromLocal8Bit(m_processOutput));
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_onOutput = nullptr;
        m_onDone = nullptr;
        m_cancel = false;
        fail(tr("Could not start %1").arg(m_processCommand));
    });
    refreshDevicesValue();
    if (m_device.isEmpty())
        setStatus("error", tr("No CD drive found — connect one"));
    else
        setStatus("idle", tr("Ready"));

    // Media player: wire the audio output and mirror QMediaPlayer into simple properties
    m_audioOutput.setVolume(m_playerVolume);
    m_player.setAudioOutput(&m_audioOutput);
    connect(&m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState newState) {
        if (newState == QMediaPlayer::PlayingState)
            m_playerState = QStringLiteral("playing");
        else if (newState == QMediaPlayer::PausedState)
            m_playerState = QStringLiteral("paused");
        else
            m_playerState = QStringLiteral("stopped");
        emit playerStateChanged();
    });
    connect(&m_player, &QMediaPlayer::durationChanged, this, [this](qint64 duration) {
        m_playerDuration = qreal(duration) / 1000.0;
        emit playerDurationChanged();
    });
    connect(&m_player, &QMediaPlayer::positionChanged, this, [this](qint64 position) {
        m_playerPosition = qreal(position) / 1000.0;
        emit playerPositionChanged();
    });
    connect(&m_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if (status == QMediaPlayer::EndOfMedia)
            handleTrackEnd();
    });
    connect(&m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error /*error*/, const QString &errorString) {
        m_playerError = errorString;
        emit playerErrorChanged();
    });
    connect(&m_audioOutput, &QAudioOutput::volumeChanged, this, [this](float volume) {
        m_playerVolume = volume;
        emit playerVolumeChanged();
    });
    connect(&m_audioOutput, &QAudioOutput::mutedChanged, this, [this](bool muted) {
        m_playerMuted = muted;
        emit playerMutedChanged();
    });
    rebuildPlayerTracks();
}

// --- Update check (GitHub releases) ---

void Backend::setUpdateState(const QString &state) {
    if (m_updateState == state)
        return;
    m_updateState = state;
    emit updateStateChanged();
}

static bool parseSemver(const QString &v, int components[3]) {
    QString value = v.trimmed();
    if (value.startsWith(QLatin1Char('v')) || value.startsWith(QLatin1Char('V')))
        value.remove(0, 1);
    if (value.contains(QLatin1Char('-')))                       // a prerelease tag: compare the x.y.z part
        value = value.left(value.indexOf(QLatin1Char('-')));
    const auto parts = value.split(QLatin1Char('.'));
    for (int i = 0; i < 3; ++i) {
        if (i >= parts.size()) {
            components[i] = 0;
            continue;
        }
        bool ok = false;
        components[i] = parts[i].trimmed().toInt(&ok);
        if (!ok)
            return false;
    }
    if (parts.size() == 0)
        return false;
    return true;
}

bool Backend::isNewerVersion(const QString &latest, const QString &current) {
    if (latest.trimmed().isEmpty() || current.trimmed().isEmpty())
        return false;
    int latestParts[3] = {0, 0, 0};
    int currentParts[3] = {0, 0, 0};
    if (!parseSemver(latest, latestParts) || !parseSemver(current, currentParts))
        return false;
    for (int i = 0; i < 3; ++i) {
        if (latestParts[i] > currentParts[i]) return true;
        if (latestParts[i] < currentParts[i]) return false;
    }
    return false;
}

bool Backend::latestReleaseInfo(const QString &json, QString &tag) {
    const auto doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject())
        return false;
    const QString tagName = doc.object().value("tag_name").toString().trimmed();
    if (tagName.isEmpty())
        return false;
    tag = tagName;
    return true;
}

void Backend::checkUpdate() {
    if (m_updateState == "checking")
        return;
    if (m_updateReply) {
        m_updateReply->abort();
        m_updateReply = nullptr;
    }
    setUpdateState("checking");

    QNetworkRequest request(QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(m_updateRepo)));
    request.setRawHeader("Accept", QByteArray("application/vnd.github+json"));
    request.setRawHeader("User-Agent", QByteArray("MusicRip/" + m_currentVersion.toUtf8()));
    request.setTransferTimeout(15000);

    m_updateReply = m_network.get(request);
    connect(m_updateReply, &QNetworkReply::finished, this, [this]() {
        auto *reply = m_updateReply;
        m_updateReply = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        reply->deleteLater();
        QString tag;
        const bool ok = reply->error() == QNetworkReply::NoError
            && status == 200
            && latestReleaseInfo(QString::fromUtf8(body), tag);
        m_updateVersion = tag;
        if (ok && isNewerVersion(tag, m_currentVersion))
            setUpdateState("available");
        else if (ok)
            setUpdateState("current");
        else
            // A quiet outcome: offline, unreachable, or a failure — the app
            // must never nag a user for a check that produced nothing.
            setUpdateState("failed");
    });
}

void Backend::setSourceDir(const QString &dir) {
    m_sourceDir = dir;
}

void Backend::startUpdate() {
    if (m_process.state() != QProcess::NotRunning)
        return;
    const QString script = QDir(m_sourceDir).filePath(QStringLiteral("bin/update"));
    if (!QDir(m_sourceDir).exists() || !QFileInfo(script).exists() || !QFileInfo(script).isExecutable()) {
        fail(tr("Source folder %1 not found — update manually (see README)").arg(m_sourceDir));
        emit updateFinished(false);
        return;
    }
    setStatus("updating", tr("Updating MusicRip…"));
    runProcess(script, QStringList(), [this](int exitCode, const QString &output) {
        if (exitCode == 0) {
            setStatus("done", tr("Updated"));
            emit updateFinished(true);
            return;
        }
        // The reason is the last non-empty line of the update output (the
        // failing step's error), left like the burn-failure reason.
        const QStringList lines = output.trimmed().split(QLatin1Char('\n'));
        QString reason;
        for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
            const QString line = it->trimmed();
            if (!line.isEmpty()) {
                reason = line;
                break;
            }
        }
        if (reason.isEmpty()) {
            setStatus("error", tr("Update failed"));
        } else {
            setStatus("error", tr("Update failed — %1").arg(reason.left(160)));
        }
        emit updateFinished(false);
    });
}

QStringList Backend::findDevices() const {
    QStringList found;
    for (int i = 0; i < 10; ++i) {
        const QString device = QStringLiteral("/dev/sr%1").arg(i);
        if (QFile::exists(device))
            found << device;
    }
    if (QFile::exists(QStringLiteral("/dev/cdrom")))
        found << QStringLiteral("/dev/cdrom");
    return found;
}

void Backend::refreshDevicesValue() {
    if (!m_device.isEmpty())
        return;
    const QStringList devices = findDevices();
    if (!devices.isEmpty()) {
        m_device = devices.first();
        emit deviceChanged();
    }
}

void Backend::setMode(QString mode) {
    if (jobRunning())
        return;
    if (mode != "rip" && mode != "burn" && mode != "player" && mode != "download")
        return;
    if (m_mode == mode)
        return;
    m_mode = mode;
    emit modeChanged();
}

void Backend::setMetadataState(const QString &state) {
    if (m_metadataState == state) return;
    m_metadataState = state;
    emit metadataChanged();
}

void Backend::abortMetadata() {
    if (m_metadataReply) {
        m_metadataReply->abort();
        m_metadataReply = nullptr;
    }
}

void Backend::finishMetadata(const QString &state, const QString &statusText) {
    setMetadataState(state);
    if (!statusText.isEmpty()) {
        m_statusText = statusText;
        emit statusTextChanged();
    }
}

void Backend::refreshDevices() { refreshDevicesValue(); }

void Backend::setDevice(QString device) {
    const QString value = device.trimmed();
    if (m_device == value) return;
    m_device = value;
    emit deviceChanged();
}

void Backend::setAlbumName(QString name) {
    if (m_albumName == name) return;
    m_albumName = name;
    emit albumNameChanged();
}

void Backend::setBurnSpeed(QString speed) {
    static const QStringList valid = {QStringLiteral("auto"), QStringLiteral("4x"),
                                      QStringLiteral("8x"), QStringLiteral("16x"), QStringLiteral("32x")};
    if (!valid.contains(speed)) return;
    if (m_burnSpeed == speed) return;
    m_burnSpeed = speed;
    emit burnSpeedChanged();
}

void Backend::setFormat(QString format) {
    if (format != "flac" && format != "mp3") return;
    if (m_format == format) return;
    m_format = format;
    emit formatChanged();
}

void Backend::setOutputFolder(QString path) {
    const QString cleaned = QDir::cleanPath(path.trimmed());
    if (cleaned.isEmpty()) return;
    if (m_outputFolder == cleaned) return;
    m_outputFolder = cleaned;
    emit outputFolderChanged();
}

void Backend::setMp3Quality(QString quality) {
    if (quality != "high" && quality != "standard" && quality != "low") return;
    if (m_mp3Quality == quality) return;
    m_mp3Quality = quality;
    emit mp3QualityChanged();
}

void Backend::setDownloadBitrate(QString bitrate) {
    static const QStringList valid = {QStringLiteral("128"), QStringLiteral("192"),
                                      QStringLiteral("256"), QStringLiteral("320")};
    if (!valid.contains(bitrate)) return;
    if (m_downloadBitrate == bitrate) return;
    m_downloadBitrate = bitrate;
    emit downloadBitrateChanged();
}

void Backend::setProgress(qreal value) {
    const qreal clamped = std::clamp(value, 0.0, 1.0);
    if (m_progress == clamped) return;
    m_progress = clamped;
    emit progressChanged();
}

void Backend::setStatus(QString status, QString text) {
    m_status = status;
    m_statusText = text;
    emit statusChanged();
    emit statusTextChanged();
}

void Backend::fail(QString message) {
    m_onDone = nullptr;
    m_onOutput = nullptr;
    cleanupDownloadTemp();
    resetSongBatch();
    m_downloadDest.clear();
    setProgress(0.0);
    if (m_process.state() != QProcess::NotRunning)
        m_process.kill();
    setStatus("error", message);
}

void Backend::runProcess(const QString &command, const QStringList &args,
                         const std::function<void(int, const QString &)> &done,
                         const std::function<void(const QString &)> &onOutput) {
    m_processOutput.clear();
    m_onOutput = onOutput;
    m_onDone = done;
    m_processCommand = command;
    m_process.start(command, args);
}

void Backend::scan() {
    if (jobRunning())
        return;
    if (m_device.isEmpty()) {
        setStatus("error", tr("No CD drive found — connect one"));
        return;
    }
    m_tracks.clear();
    emit tracksChanged();
    m_ripped = 0;
    emit rippedCountChanged();
    setProgress(0.0);
    abortMetadata();
    m_artistName.clear();
    m_trackTitles.clear();
    m_metadataAlbum.clear();
    m_metadataArtist.clear();
    m_metadataTracks.clear();
    m_totalSectors = 0;
    setMetadataState("idle");
    emit trackTitlesChanged();
    setStatus("scanning", tr("Scanning the CD…"));
    runProcess(m_ripCommand, {"-Q", "-d", m_device}, [this](int exitCode, const QString &output) {
        QList<QVariant> tracks;
        int totalSectors = 0;
        static const QRegularExpression line(R"(^\s*(\d+)\.\s+(\d+)\s+\[(\d{1,2}):(\d{2})(?:\.(\d{1,2}))?\]\s+(\d+))");
        static const QRegularExpression totalLine(R"(^\s*TOTAL\s+(\d+)\s+\[)");
        for (const QString &l : output.split('\n')) {
            const auto totalMatch = totalLine.match(l);
            if (totalMatch.hasMatch()) {
                totalSectors = totalMatch.captured(1).toInt();
                continue;
            }
            const auto match = line.match(l);
            if (!match.hasMatch()) continue;
            const double fraction = match.hasCaptured(5) ? match.captured(5).toDouble() / 100.0 : 0.0;
            const double seconds = match.captured(3).toInt() * 60
                                    + match.captured(4).toInt()
                                    + fraction;
            tracks << QVariantMap{{"number", match.captured(1).toInt()}, {"seconds", seconds}, {"offset", match.captured(6).toInt()}};
        }
        if (tracks.isEmpty()) {
            const QString reason = output.trimmed().split('\n').value(0).trimmed().left(160);
            fail(tr("Scan failed: %1").arg(reason.isEmpty() ? QStringLiteral("no audio tracks found") : reason));
            return;
        }
        m_tracks = tracks;
        m_totalSectors = totalSectors;
        emit tracksChanged();
        m_status = "scanned";
        m_statusText = tr("%Ln tracks on the CD", "", m_tracks.size());
        emit statusChanged();
        emit statusTextChanged();
    });
}

QString Backend::sanitizeName(const QString &name) {
    return name.trimmed().replace(QRegularExpression("[/\\:?*<>|]"), QStringLiteral("-"));
}

QString Backend::albumFolderPath(const QString &musicFolder, const QString &artist, const QString &album) {
    const QString albumSafe = sanitizeName(album);
    const QString part = artist.trimmed().isEmpty()
        ? albumSafe
        : QStringLiteral("%1/%2").arg(sanitizeName(artist), albumSafe);
    return musicFolder.isEmpty() ? QStringLiteral("%1").arg(part) : musicFolder + QLatin1Char('/') + part;
}

QString Backend::trackFileName(int trackIndex, const QString &title, const QString &format) {
    const QString trackId = QString::number(trackIndex + 1).rightJustified(2, QChar('0'));
    const QString ext = format == "mp3" ? "mp3" : "flac";
    const QString t = title.trimmed();
    if (t.isEmpty())
        return QStringLiteral("track-%1.%2").arg(trackId, ext);
    return QStringLiteral("track-%1 - %2.%3").arg(trackId, sanitizeName(t), ext);
}

QList<QVariant> Backend::parseSearchResults(const QByteArray &json) {
    QList<QVariant> results;
    // Merged output can carry a stray line before the JSON object; take the
    // outermost object.
    const int start = json.indexOf('{');
    const int end = json.lastIndexOf('}');
    if (start < 0 || end <= start)
        return results;
    const QJsonDocument doc = QJsonDocument::fromJson(json.mid(start, end - start + 1));
    if (!doc.isObject())
        return results;
    const QJsonArray entries = doc.object().value("entries").toArray();
    for (const auto &entry : entries) {
        const QJsonObject object = entry.toObject();
        const QString id = object.value("id").toString().trimmed();
        if (id.isEmpty())
            continue;
        QString channel = object.value("channel").toString().trimmed();
        if (channel.isEmpty())
            channel = object.value("uploader").toString().trimmed();
        results << QVariantMap{
            {"id", id},
            {"title", object.value("title").toString().trimmed()},
            {"channel", channel},
            {"duration", object.value("duration").toDouble(0.0)},
        };
    }
    return results;
}

QString Backend::downloadFilePath(const QString &outputFolder, const QString &channel, const QString &title) {
    QString artist = sanitizeName(channel);
    if (artist.isEmpty())
        artist = QStringLiteral("YouTube");
    QString name = sanitizeName(title);
    if (name.isEmpty())
        name = QStringLiteral("download");
    if (name.size() > 120)
        name = name.left(120).trimmed();
    const QString folder = outputFolder.isEmpty() ? artist : outputFolder + QLatin1Char('/') + artist;
    return folder + QLatin1Char('/') + name + QStringLiteral(".mp3");
}

QStringList Backend::parseSongList(const QString &contents) {
    QStringList songs;
    const QStringList lines = contents.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines.at(i);
        if (i == 0 && line.startsWith(QChar(0xFEFF)))
            line.remove(0, 1);
        line = line.trimmed();
        // Blank lines separate groups; lines starting with # are notes.
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        songs << line;
    }
    return songs;
}

QString Backend::songListFolder(const QString &musicFolder, const QString &filePath) {
    QString name = sanitizeName(QFileInfo(filePath).completeBaseName());
    if (name.isEmpty())
        name = QStringLiteral("Songs");
    return musicFolder.isEmpty() ? name : musicFolder + QLatin1Char('/') + name;
}

QString Backend::lyricSearchQuery(const QString &query) {
    const QString trimmed = query.trimmed();
    if (trimmed.contains(QStringLiteral("lyric"), Qt::CaseInsensitive))
        return trimmed;
    return trimmed + QStringLiteral(" lyric");
}

int Backend::pickLyricResult(const QList<QVariant> &results) {
    for (int i = 0; i < results.size(); ++i) {
        const QString title = results.at(i).toMap().value("title").toString();
        if (title.contains(QStringLiteral("lyric"), Qt::CaseInsensitive))
            return i;
    }
    return results.isEmpty() ? -1 : 0;
}

QString Backend::tocString() const {
    if (m_tracks.isEmpty()) return QString();
    QString toc = QStringLiteral("1+%1").arg(m_tracks.size());
    if (m_totalSectors > 0)
        toc += QLatin1Char('+') + QString::number(m_totalSectors);
    else
        toc += QLatin1Char('+') + QStringLiteral("0");
    for (const auto &map : m_tracks)
        toc += QLatin1Char('+') + QString::number(map.toMap().value("offset").toInt());
    return toc;
}

void Backend::startRip() {
    if (jobRunning())
        return;
    if (m_tracks.isEmpty()) {
        fail(tr("Scan the CD first"));
        return;
    }
    if (m_albumName.trimmed().isEmpty()) {
        fail(tr("Album name is required"));
        return;
    }
    if (m_device.isEmpty()) {
        fail(tr("No CD drive found — connect one"));
        return;
    }

    const QString safe = sanitizeName(m_albumName);
    const QString folder = albumFolderPath(m_outputFolder, m_artistName, m_albumName);
    if (QDir(folder).exists() && !QDir(folder).isEmpty()) {
        fail(tr("%1 already exists — choose another album name").arg(folder));
        return;
    }

    m_lastFolder = folder;
    emit lastFolderChanged();
    (void)QDir().mkpath(folder);

    if (!m_tmp.isValid()) {
        fail(tr("Could not create a temp folder"));
        return;
    }

    m_ripped = 0;
    emit rippedCountChanged();
    setProgress(0.0);
    startRipTrack(0);
}

void Backend::startRipTrack(int index) {
    setStatus("ripping", tr("Track %1 of %2 — Ripping…").arg(index + 1).arg(m_tracks.size()));
    setProgress(qreal(m_ripped) / qreal(m_tracks.size()));
    const QString out = m_tmp.path() + QLatin1Char('/') +
                        QStringLiteral("track-%1.wav").arg(index + 1);
    runProcess(m_ripCommand, {"-q", "-d", m_device, QString::number(index + 1), out},
               [this, index, out](int exitCode, const QString &output) {
                   if (m_cancel) return;
                   (void)output;
                   if (exitCode != 0 || !QFile::exists(out)) {
                       fail(tr("Rip failed: track %1 aborted").arg(index + 1));
                       return;
                   }
                   convertTrack(index, out);
               });
}

void Backend::convertTrack(int index, const QString &in) {
    const QString suffix = m_format == "mp3" ? "mp3" : "flac";
    const QString trackId = QString::number(index + 1).rightJustified(2, QChar('0'));
    const QString title = index < m_trackTitles.size() ? m_trackTitles.at(index) : QString();
    const QString out = m_tmp.path() + QLatin1Char('/') +
                        trackFileName(index, title, m_format);
    QStringList args{"-nostdin", "-hide_banner", "-loglevel", "error", "-i", in};
    if (m_format == "mp3") {
        // -q:a 0 is highest quality, 4 is lowest (libmp3lame VBR).
        const QString quality = m_mp3Quality == "high" ? "0"
                              : m_mp3Quality == "low" ? "4"
                              : "2";
        args << "-c:a" << "libmp3lame" << "-q:a" << quality;
    }
    else
        args << "-c:a" << "flac";
    args << out;
    runProcess(m_ffmpegCommand, args, [this, index, out, title](int exitCode, const QString &output) {
        if (m_cancel) return;
        (void)output;
        if (exitCode != 0 || !QFile::exists(out)) {
            fail(tr("Rip failed: could not encode track %1").arg(index + 1));
            return;
        }
        const QString folder = m_lastFolder + QLatin1Char('/') + trackFileName(index, title, m_format);
        if (!QFile::copy(out, folder)) {
            fail(tr("Rip failed: could not save track %1").arg(index + 1));
            return;
        }
        m_ripped++;
        emit rippedCountChanged();
        setProgress(qreal(m_ripped) / qreal(m_tracks.size()));
        if (index + 1 < m_tracks.size())
            startRipTrack(index + 1);
        else
            finishRip();
    });
}

void Backend::finishRip() {
    setProgress(1.0);
    setStatus("done", tr("Saved in %1").arg(m_lastFolder));
}

QStringList Backend::audioTracks(const QString &folder) {
    QStringList files;
    const QDir dir(folder);
    QStringList filters;
    for (const auto &suffix : audioSuffixes())
        filters << QStringLiteral("*.") + suffix;
    for (const auto &entry : dir.entryList(filters, QDir::Files | QDir::NoDotAndDotDot, QDir::Name))
        files << dir.absoluteFilePath(entry);
    std::sort(files.begin(), files.end(), naturalLess);
    return files;
}

void Backend::refreshAlbums() {
    QStringList names;
    QList<QVariant> details;
    const QDir music(m_musicFolder);
    for (const auto &entry : music.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString fullPath = music.absoluteFilePath(entry);
        const auto files = audioTracks(fullPath);
        if (files.isEmpty()) continue;
        names << QString::fromUtf8(entry.toUtf8());
        details << QVariantMap{
            {"name", QString::fromUtf8(entry.toUtf8())},
            {"path", fullPath},
            {"trackCount", files.size()},
        };
    }

    // Sort by name, keeping details aligned with names.
    QList<QPair<QString, QVariant>> entries;
    for (int i = 0; i < names.size(); ++i)
        entries << qMakePair(names[i], details[i]);
    QStringList sortedNames;
    QList<QVariant> sortedDetails;
    std::sort(entries.begin(), entries.end(), [](const QPair<QString, QVariant> &a, const QPair<QString, QVariant> &b) {
        return a.first < b.first;
    });
    for (const auto &pair : entries) {
        sortedNames << pair.first;
        sortedDetails << pair.second;
    }

    m_albums = sortedNames;
    m_albumDetails = sortedDetails;
    bool folderChanged = false;
    if (!m_albumFolder.isEmpty() && !QDir(m_albumFolder).exists()) {
        m_albumFolder.clear();
        folderChanged = true;
    }
    // Keep the dropdown consistent: when nothing is selected, pick the first album
    // so the folder, the track list and the fit label all track the same album.
    if (m_albumFolder.isEmpty() && !m_albumDetails.isEmpty()) {
        m_albumFolder = m_albumDetails.first().toMap().value("path").toString();
        folderChanged = true;
    }
    m_burnFiles = m_albumFolder.isEmpty() ? QStringList() : audioTracks(m_albumFolder);
    if (m_albumFolder.isEmpty())
        resetDuration();
    else
        probeAlbumFiles();
    if (folderChanged)
        emit albumFolderChanged();
    emit albumsChanged();
    rebuildPlayerTracks();
    emit burnOrderChanged();
}

// ---- Player cover fetch: MusicBrainz lookup + Cover Art Archive ----

QString Backend::releaseSearchUrl(const QString &album) {
    QUrl url(QStringLiteral("https://musicbrainz.org/ws/2/release"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("query"), QStringLiteral("release:\"%1\"").arg(album));
    query.addQueryItem(QStringLiteral("fmt"), QStringLiteral("json"));
    query.addQueryItem(QStringLiteral("limit"), QStringLiteral("5"));
    query.addQueryItem(QStringLiteral("inc"), QStringLiteral("media"));
    url.setQuery(query.toString());
    return url.toString();
}

QString Backend::releaseLookupUrl(const QString &mbid) {
    QUrl url(QStringLiteral("https://musicbrainz.org/ws/2/release/%1").arg(mbid));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("fmt"), QStringLiteral("json"));
    query.addQueryItem(QStringLiteral("inc"), QStringLiteral("recordings"));
    url.setQuery(query.toString());
    return url.toString();
}

QString Backend::findReleaseMbid(const QString &searchJson, int trackCount) {
    const auto doc = QJsonDocument::fromJson(searchJson.toUtf8());
    if (doc.isNull())
        return QString();
    const auto releases = doc.object().value("releases").toArray();
    if (releases.isEmpty())
        return QString();

    // Prefer the release whose CD media matches the local track count.
    QJsonObject chosen;
    for (const auto &raw : releases) {
        const auto rel = raw.toObject();
        for (const auto &medRaw : rel.value("media").toArray()) {
            const auto med = medRaw.toObject();
            if (med.value("format").toString() == QStringLiteral("CD")
                && med.value("track-count").toInt() == trackCount) {
                chosen = rel;
                break;
            }
        }
        if (!chosen.isEmpty())
            break;
    }
    if (chosen.isEmpty())
        chosen = releases.first().toObject();

    const QString mbid = chosen.value("id").toString().trimmed();
    if (mbid.isEmpty())
        return QString();

    return mbid;
}

QStringList Backend::releaseTrackTitles(const QString &lookupJson, int trackCount) {
    QStringList titles;
    titles.reserve(trackCount);
    const auto doc = QJsonDocument::fromJson(lookupJson.toUtf8());
    if (doc.isNull()) {
        for (int i = 0; i < trackCount; ++i)
            titles << QString();
        return titles;
    }
    QStringList flat;
    for (const auto &medRaw : doc.object().value("media").toArray()) {
        for (const auto &raw : medRaw.toObject().value("tracks").toArray()) {
            flat << raw.toObject().value("title").toString().trimmed();
        }
    }
    for (int i = 0; i < trackCount; ++i) {
        QString title;
        if (i < flat.size())
            title = flat.at(i);
        titles << title;
    }
    return titles;
}

QString Backend::pickFrontThumbnailUrl(const QString &caaJson) {
    const auto doc = QJsonDocument::fromJson(caaJson.toUtf8());
    if (doc.isNull())
        return QString();
    const auto images = doc.object().value("images").toArray();
    if (images.isEmpty())
        return QString();

    QJsonObject chosen;
    for (const auto &raw : images) {
        const auto img = raw.toObject();
        if (img.value("front").toBool()) {
            chosen = img;
            break;
        }
    }
    if (chosen.isEmpty())
        chosen = images.first().toObject();

    const auto thumbs = chosen.value("thumbnails").toObject();
    const QString url = thumbs.value("500").toString().trimmed();
    if (!url.isEmpty())
        return url;
    return chosen.value("image").toString().trimmed();
}

QString Backend::imageDataUrl(const QByteArray &bytes) {
    if (bytes.isEmpty())
        return QString();
    QString mime;
    if (bytes.startsWith(QByteArray::fromHex("89504E470D0A1A0A")))
        mime = QStringLiteral("image/png");
    else if (bytes.startsWith(QByteArray::fromHex("FFD8FF")))
        mime = QStringLiteral("image/jpeg");
    else if (bytes.startsWith(QByteArray("GIF87a")) || bytes.startsWith(QByteArray("GIF89a")))
        mime = QStringLiteral("image/gif");
    else if (bytes.startsWith(QByteArray("RIFF")) && bytes.mid(8, 4) == "WEBP")
        mime = QStringLiteral("image/webp");
    else
        mime = QStringLiteral("image/jpeg");
    return QStringLiteral("data:%1;base64,%2").arg(mime).arg(QString(bytes.toBase64()));
}

void Backend::setCoverState(const QString &state) {
    if (m_playerCoverState == state)
        return;
    m_playerCoverState = state;
    emit playerCoverStateChanged();
}

void Backend::resetFetchedAlbumData() {
    if (m_coverReply) {
        m_coverReply->abort();
        m_coverReply = nullptr;
    }
    if (!m_playerLookupTitles.isEmpty()) {
        m_playerLookupTitles.clear();
        emit playerLookupTitlesChanged();
    }
    if (!m_playerCoverUrl.isEmpty())
        m_playerCoverUrl.clear();
    if (m_playerCoverState != QStringLiteral("idle"))
        setCoverState(QStringLiteral("idle"));
}

void Backend::fetchPlayerCover() {
    if (m_coverReply)
        return;
    if (m_albumFolder.isEmpty() || m_playerTracks.isEmpty())
        return;

    // Fetching a fresh set of titles — drop the previous ones even though the
    // old artwork tile keeps what it showed until the fetch succeeds.
    if (!m_playerLookupTitles.isEmpty()) {
        m_playerLookupTitles.clear();
        emit playerLookupTitlesChanged();
    }

    const QString album = m_albumFolder;
    QString folderName = QDir(album).dirName();
    if (folderName.isEmpty())
        folderName = album;
    startCoverSearch(album, folderName, m_playerTracks.size(), 0);
}

QNetworkReply *Backend::networkGet(const QString &url) {
    QNetworkRequest req = QNetworkRequest(QUrl(url));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setRawHeader("User-Agent", QStringLiteral("MusicRip/%1").arg(m_currentVersion).toUtf8());
    req.setRawHeader("Accept", "application/json");
    return m_network.get(req);
}

void Backend::startCoverSearch(const QString &album, const QString &folderName, int trackCount, int attempt) {
    setCoverState(QStringLiteral("searching"));
    m_statusText = tr("Fetching cover…");
    emit statusTextChanged();

    m_coverReply = networkGet(releaseSearchUrl(folderName));
    auto *reply1 = m_coverReply;
    connect(m_coverReply, &QNetworkReply::finished, this, [this, album, folderName, trackCount, attempt, reply1]() {
        if (reply1 != m_coverReply) {
            reply1->deleteLater();
            return;
        }
        m_coverReply = nullptr;
        if (album != m_albumFolder) {
            reply1->deleteLater();
            return;
        }
        const int status = reply1->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool busy = status == 503 || status == 429;
        if (reply1->error() != QNetworkReply::NoError) {
            reply1->deleteLater();
            if (attempt == 0 && busy) {
                // One retry after a short delay — MusicBrainz is intermittently busy.
                QTimer::singleShot(3000, [this, album, folderName, trackCount]() {
                    if (album != m_albumFolder || m_coverReply)
                        return;
                    startCoverSearch(album, folderName, trackCount, 1);
                });
                return;
            }
            setCoverState(QStringLiteral("none"));
            m_statusText = busy
                ? tr("MusicBrainz is busy — try again later")
                : tr("Lookup failed — check connection");
            emit statusTextChanged();
            return;
        }
        const QString json = QString::fromUtf8(reply1->readAll());
        reply1->deleteLater();
        const QString mbid = findReleaseMbid(json, trackCount);
        if (mbid.isEmpty()) {
            setCoverState(QStringLiteral("none"));
            m_statusText = tr("No match found — check the album name");
            emit statusTextChanged();
            return;
        }
        startReleaseLookup(album, trackCount, mbid, 0);
    });
}

void Backend::startReleaseLookup(const QString &album, int trackCount, const QString &mbid, int attempt) {
    m_coverReply = networkGet(releaseLookupUrl(mbid));
    auto *replyLookup = m_coverReply;
    connect(m_coverReply, &QNetworkReply::finished, this, [this, album, trackCount, mbid, attempt, replyLookup]() {
        if (replyLookup != m_coverReply) {
            replyLookup->deleteLater();
            return;
        }
        m_coverReply = nullptr;
        if (album != m_albumFolder) {
            replyLookup->deleteLater();
            return;
        }
        const int status = replyLookup->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool busy = status == 503 || status == 429;
        if (replyLookup->error() != QNetworkReply::NoError) {
            if (attempt == 0 && busy) {
                replyLookup->deleteLater();
                QTimer::singleShot(3000, [this, album, trackCount, mbid]() {
                    if (album != m_albumFolder || m_coverReply)
                        return;
                    startReleaseLookup(album, trackCount, mbid, 1);
                });
                return;
            }
            replyLookup->deleteLater();
            // Best effort: the cover lookup proceeds even if the title lookup failed.
            startCoverIndex(album, mbid, 0);
            return;
        }
        const QString json = QString::fromUtf8(replyLookup->readAll());
        replyLookup->deleteLater();
        const QStringList titles = releaseTrackTitles(json, trackCount);
        if (m_playerLookupTitles != titles) {
            m_playerLookupTitles = titles;
            emit playerLookupTitlesChanged();
        }
        // Best effort: the cover lookup proceeds even if the title lookup failed.
        startCoverIndex(album, mbid, 0);
    });
}

void Backend::startCoverIndex(const QString &album, const QString &mbid, int attempt) {
    m_coverReply = networkGet(QStringLiteral("https://coverartarchive.org/release/%1").arg(mbid));
    auto *reply2 = m_coverReply;
    connect(m_coverReply, &QNetworkReply::finished, this, [this, album, mbid, attempt, reply2]() {
        if (reply2 != m_coverReply) {
            reply2->deleteLater();
            return;
        }
        m_coverReply = nullptr;
        if (album != m_albumFolder) {
            reply2->deleteLater();
            return;
        }
        const int status2 = reply2->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool busy = status2 == 503 || status2 == 429;
        if (reply2->error() != QNetworkReply::NoError) {
            if (attempt == 0 && busy) {
                reply2->deleteLater();
                QTimer::singleShot(3000, [this, album, mbid]() {
                    if (album != m_albumFolder || m_coverReply)
                        return;
                    startCoverIndex(album, mbid, 1);
                });
                return;
            }
            reply2->deleteLater();
            setCoverState(QStringLiteral("none"));
            if (status2 == 404) {
                m_statusText = tr("No cover art for this album");
            } else if (busy) {
                m_statusText = tr("Cover lookup failed — try again later");
            } else {
                m_statusText = tr("Lookup failed — check connection");
            }
            emit statusTextChanged();
            return;
        }
        const QString json2 = QString::fromUtf8(reply2->readAll());
        reply2->deleteLater();
        const QString imageUrl = pickFrontThumbnailUrl(json2);
        if (imageUrl.isEmpty()) {
            setCoverState(QStringLiteral("none"));
            m_statusText = tr("No cover art for this album");
            emit statusTextChanged();
            return;
        }
        startCoverDownload(album, imageUrl);
    });
}

void Backend::startCoverDownload(const QString &album, const QString &imageUrl) {
    QNetworkRequest req3 = QNetworkRequest(QUrl(imageUrl));
    req3.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req3.setRawHeader("User-Agent", QStringLiteral("MusicRip/%1").arg(m_currentVersion).toUtf8());
    m_coverReply = m_network.get(req3);
    auto *reply3 = m_coverReply;
    connect(m_coverReply, &QNetworkReply::finished, this, [this, album, reply3]() {
        if (reply3 != m_coverReply) {
            reply3->deleteLater();
            return;
        }
        m_coverReply = nullptr;
        if (album != m_albumFolder) {
            reply3->deleteLater();
            return;
        }
        if (reply3->error() != QNetworkReply::NoError) {
            setCoverState(QStringLiteral("none"));
            m_statusText = tr("Cover download failed");
            emit statusTextChanged();
            reply3->deleteLater();
            return;
        }
        const QString dataUrl = imageDataUrl(reply3->readAll());
        reply3->deleteLater();
        if (dataUrl.isEmpty()) {
            setCoverState(QStringLiteral("none"));
            m_statusText = tr("Cover download failed");
            emit statusTextChanged();
            return;
        }
        m_playerCoverUrl = dataUrl;
        m_fetchedAlbumPath = m_albumFolder;
        setCoverState(QStringLiteral("found"));
        m_statusText = tr("Cover fetched");
        emit statusTextChanged();
        const QString path = m_playerIndex >= 0 && m_playerIndex < m_playerTracks.size()
                             ? m_playerTracks.at(m_playerIndex)
                             : QString();
        loadArtwork(path);
    });
}

void Backend::loadArtwork(const QString &path) {
    QString url = embeddedArtwork(path);
    if (url.isEmpty())
        url = m_playerCoverUrl;
    if (url == m_playerArtwork)
        return;
    m_playerArtwork = url;
    emit playerArtworkChanged();
}

// Read the embedded title of a single track: an ID3v2 TIT2 frame (MP3) or
// a FLAC Vorbis TITLE comment. Returns an empty string when absent.
QString Backend::trackTitle(const QString &path) const {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QString();
    const QByteArray data = file.readAll();

    if (data.startsWith(QLatin1String("ID3")) && data.size() >= 10) {
        const int major = data.at(3);
        if (major >= 2) {
            qint64 tagSize = 0;
            for (int i = 6; i < 10; ++i)
                tagSize = (tagSize << 7) | (quint8)data.at(i) & 0x7F;
            int pos = 10;
            const int end = 10 + static_cast<int>(tagSize);
            while (pos < end && pos + 10 <= data.size()) {
                const QString frameId = QString(data.mid(pos, 4));
                qint64 frameSize = 0;
                if (major >= 4) {
                    for (int i = 0; i < 4; ++i)
                        frameSize = (frameSize << 7) | (quint8)data.at(pos + 4 + i) & 0x7F;
                } else {
                    frameSize = (qint64)(quint8)data.at(pos + 4) << 24
                              | (qint64)(quint8)data.at(pos + 5) << 16
                              | (qint64)(quint8)data.at(pos + 6) << 8
                              | (qint64)(quint8)data.at(pos + 7);
                }
                const int contentStart = pos + 10;
                const int contentEnd = contentStart + static_cast<int>(frameSize);
                if (contentStart > contentEnd || contentEnd > data.size())
                    break;
                if (frameId == QLatin1String("TIT2") && contentEnd > contentStart + 1) {
                    const QByteArray content = data.mid(contentStart, static_cast<int>(frameSize));
                    const int encoding = (quint8)content.at(0);
                    QString title;
                    if (encoding == 2 || encoding == 0) {
                        // UTF-8 or ISO-8859-1
                        title = QString::fromUtf8(content.mid(1));
                    } else {
                        // UTF-16 (LE/BE — but real writers sometimes store plain
                        // ASCII with a UTF-16 encoding byte, so sniff the content)
                        const QByteArray raw = content.mid(1);
                        int nulCount = 0;
                        for (const char c : raw)
                            if (c == 0) ++nulCount;
                        if (raw.size() >= 2 && nulCount > raw.size() / 3) {
                            QByteArray swapped = raw;
                            if (encoding == 3)
                                for (int i = 0; i + 1 < swapped.size(); i += 2) {
                                    const char tmp = swapped[i];
                                    swapped[i] = swapped[i + 1];
                                    swapped[i + 1] = tmp;
                                }
                            title = QString::fromUtf16(reinterpret_cast<const char16_t *>(swapped.constData()), swapped.size() / 2);
                        } else {
                            title = QString::fromUtf8(raw);
                        }
                    }
                    title = title.trimmed();
                    while (title.endsWith('\0')) title.chop(1);
                    title = title.trimmed();
                    if (!title.isEmpty()) return title;
                }
                pos = contentEnd;
            }
        }
    }

    if (data.startsWith(QLatin1String("fLaC"))) {
        int pos = 4;
        while (pos + 4 <= data.size()) {
            const int blockType = ((quint8)data.at(pos)) >> 1;
            const bool isLast = ((quint8)data.at(pos)) & 0x01;
            const int blockSize = ((quint8)data.at(pos + 1)) << 16
                                | ((quint8)data.at(pos + 2)) << 8
                                | ((quint8)data.at(pos + 3));
            pos += 4;
            if (pos + blockSize > data.size())
                break;
            if (blockType == 4) { // Vorbis comment
                int cpos = pos;
                if (cpos + 4 <= data.size()) {
                    const int count = data.at(cpos) | (data.at(cpos + 1) << 8)
                                     | (data.at(cpos + 2) << 16) | (data.at(cpos + 3) << 24);
                    cpos += 4;
                    for (int i = 0; i < count && cpos + 4 <= data.size(); ++i) {
                        const int len = data.at(cpos) | (data.at(cpos + 1) << 8)
                                       | (data.at(cpos + 2) << 16) | (data.at(cpos + 3) << 24);
                        cpos += 4;
                        if (len < 0 || cpos + len > pos + blockSize)
                            break;
                        const QString comment = QString::fromUtf8(data.mid(cpos, len));
                        cpos += len;
                        const int eq = comment.indexOf('=');
                        if (eq <= 0) continue;
                        const QString name = comment.left(eq);
                        if (name == QStringLiteral("TITLE")) {
                            QString title = comment.mid(eq + 1).trimmed();
                            while (title.endsWith('\0')) title.chop(1);
                            title = title.trimmed();
                            if (!title.isEmpty()) return title;
                        }
                    }
                }
            }
            pos += blockSize;
            if (isLast)
                break;
        }
    }

    return QString();
}

// Pure helper, test-visible: pull an embedded cover picture out of an MP3
// (ID3v2 APIC frame) or FLAC (Vorbis METADATA_BLOCK_PICTURE / COVERART).
// Returns an empty string when nothing is embedded.
QString Backend::embeddedArtwork(const QString &path) const {
    if (path.isEmpty())
        return QString();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray data = file.readAll();

    // ID3v2 (MP3): look for an APIC (attached picture) frame
    if (data.startsWith(QLatin1String("ID3")) && data.size() >= 10) {
        const int major = data.at(3);
        if (major >= 2) {
            qint64 tagSize = 0;
            for (int i = 6; i < 10; ++i)
                tagSize = (tagSize << 7) | (quint8)data.at(i) & 0x7F;
            int pos = 10;
            const int end = 10 + static_cast<int>(tagSize);
            while (pos < end && pos + 10 <= data.size()) {
                const QString frameId = QString(data.mid(pos, 4));
                qint64 frameSize = 0;
                if (major >= 4) {
                    for (int i = 0; i < 4; ++i)
                        frameSize = (frameSize << 7) | (quint8)data.at(pos + 4 + i) & 0x7F;
                } else {
                    frameSize = (qint64)(quint8)data.at(pos + 4) << 24
                              | (qint64)(quint8)data.at(pos + 5) << 16
                              | (qint64)(quint8)data.at(pos + 6) << 8
                              | (qint64)(quint8)data.at(pos + 7);
                }
                const int flags = ((quint8)data.at(pos + 8) << 8) | (quint8)data.at(pos + 9);
                const int contentStart = pos + 10;
                const int contentEnd = contentStart + static_cast<int>(frameSize);
                if (contentStart > contentEnd || contentEnd > data.size())
                    break;
                if (frameId == QLatin1String("APIC") && contentEnd > contentStart) {
                    const QByteArray content = data.mid(contentStart, static_cast<int>(frameSize));
                    int p = 1; // skip the encoding byte
                    const int mimeEnd = content.indexOf('\0', p);
                    if (mimeEnd > p) {
                        const QString mime = QString(content.mid(p, mimeEnd - p));
                        p = mimeEnd + 1;
                        if (p < content.size()) {
                            p += 1; // skip the picture type byte
                            const int descEnd = content.indexOf('\0', p);
                            if (descEnd >= 0) {
                                p = descEnd + 1;
                                QByteArray picture = content.mid(p);
                                if (major >= 4 && (flags & 0x01))
                                    picture = QByteArray::fromBase64(picture);
                                if (!mime.isEmpty() && !picture.isEmpty())
                                    return QStringLiteral("data:%1;base64,%2")
                                            .arg(mime)
                                            .arg(QString(picture.toBase64()));
                            }
                        }
                    }
                }
                pos = contentEnd;
            }
        }
    }

    // FLAC: scan metadata blocks for picture comments.
    // METADATA_BLOCK_PICTURE is the standard form (base64 of a big-endian
    // binary picture block); COVERART is the deprecated unofficial form
    // (base64 of the raw picture bytes).
    if (data.startsWith(QLatin1String("fLaC"))) {
        int pos = 4;
        while (pos + 4 <= data.size()) {
            const int blockType = ((quint8)data.at(pos)) >> 1;
            const bool isLast = ((quint8)data.at(pos)) & 0x01;
            const int blockSize = ((quint8)data.at(pos + 1)) << 16
                                | ((quint8)data.at(pos + 2)) << 8
                                | ((quint8)data.at(pos + 3));
            pos += 4;
            if (pos + blockSize > data.size())
                break;
            if (blockType == 4) { // Vorbis comment
                int cpos = pos;
                if (cpos + 4 <= data.size()) {
                    const int count = data.at(cpos) | (data.at(cpos + 1) << 8)
                                     | (data.at(cpos + 2) << 16) | (data.at(cpos + 3) << 24);
                    cpos += 4;
                    for (int i = 0; i < count && cpos + 4 <= data.size(); ++i) {
                        const int len = data.at(cpos) | (data.at(cpos + 1) << 8)
                                       | (data.at(cpos + 2) << 16) | (data.at(cpos + 3) << 24);
                        cpos += 4;
                        if (len < 0 || cpos + len > pos + blockSize)
                            break;
                        const QString comment = QString::fromUtf8(data.mid(cpos, len));
                        cpos += len;
                        const int eq = comment.indexOf('=');
                        if (eq <= 0)
                            continue;
                        const QString name = comment.left(eq);
                        const QString value = comment.mid(eq + 1);
                        QByteArray picture;
                        QString mime;
                        if (name == QStringLiteral("METADATA_BLOCK_PICTURE")) {
                            const QByteArray block = QByteArray::fromBase64(value.toUtf8());
                            // big-endian: width, height, depth, colors, mime len, mime, desc len, description
                            if (block.size() >= 16) {
                                const auto u32 = [&block](int o) {
                                    return (quint32)(quint8)block.at(o) << 24 | (quint32)(quint8)block.at(o + 1) << 16
                                         | (quint32)(quint8)block.at(o + 2) << 8 | (quint32)(quint8)block.at(o + 3);
                                };
                                int cursor = 16;
                                const quint32 mimeLen = cursor + 4 <= block.size() ? u32(cursor) : 0;
                                cursor += 4;
                                if (cursor + (int)mimeLen <= block.size()) {
                                    mime = QString(block.mid(cursor, (int)mimeLen));
                                    cursor += mimeLen;
                                }
                                if (cursor + 4 <= block.size()) {
                                    const quint32 descLen = u32(cursor);
                                    cursor += 4 + (int)descLen;
                                }
                                if (cursor + 4 <= block.size()) {
                                    const quint32 dataLen = u32(cursor);
                                    cursor += 4;
                                    if (cursor + (int)dataLen <= block.size())
                                        picture = block.mid(cursor, (int)dataLen);
                                }
                            }
                        } else if (name == QStringLiteral("COVERART")) {
                            picture = QByteArray::fromBase64(value.toUtf8());
                        }
                        if (picture.isEmpty())
                            continue;
                        if (mime.isEmpty()) {
                            if (picture.startsWith(QByteArray::fromHex("89504E470D0A1A0A")))
                                mime = QStringLiteral("image/png");
                            else if (picture.startsWith(QByteArray::fromHex("FFD8FF")))
                                mime = QStringLiteral("image/jpeg");
                            else if (picture.startsWith(QByteArray("GIF87a")) || picture.startsWith(QByteArray("GIF89a")))
                                mime = QStringLiteral("image/gif");
                            else if (picture.startsWith(QByteArray("RIFF")) && picture.mid(8, 4) == "WEBP")
                                mime = QStringLiteral("image/webp");
                            else
                                mime = QStringLiteral("image/jpeg");
                        }
                        return QStringLiteral("data:%1;base64,%2")
                                .arg(mime)
                                .arg(QString(picture.toBase64()));
                    }
                }
            }
            pos += blockSize;
            if (isLast)
                break;
        }
    }
    return QString();
}

void Backend::setAlbumFolder(QString path) {
    if (path.isEmpty()) {
        if (!m_albumFolder.isEmpty()) {
            m_albumFolder.clear();
            m_burnFiles.clear();
            resetDuration();
            emit albumFolderChanged();
            rebuildPlayerTracks();
        }
        return;
    }
    const QString folder = QDir::cleanPath(path);
    if (m_albumFolder == folder) return;
    m_albumFolder = folder;
    m_burnFiles = audioTracks(folder);
    probeAlbumFiles();
    emit albumFolderChanged();
    rebuildPlayerTracks();
    emit burnOrderChanged();
}

// --- Media player: play the selected album's tracks ---

void Backend::rebuildPlayerTracks() {
    const QStringList tracks = m_albumFolder.isEmpty() ? QStringList() : audioTracks(m_albumFolder);
    bool albumReset = false;
    if (m_albumFolder != m_fetchedAlbumPath) {
        m_fetchedAlbumPath = m_albumFolder;
        albumReset = true;
        resetFetchedAlbumData();
    }
    if (tracks == m_playerTracks) {
        if (albumReset) {
            loadArtwork(QString());
        }
        return; // Nothing changed: keep the player where it is
    }
    if (m_player.playbackState() != QMediaPlayer::StoppedState)
        m_player.stop();
    m_playerTracks = tracks;
    m_playerIndex = -1;
    m_playerState = QStringLiteral("stopped");
    m_playerPosition = 0.0;
    m_playerDuration = 0.0;
    m_playerError.clear();
    QStringList titles;
    for (const QString &track : tracks)
        titles << trackTitle(track);
    if (titles != m_playerTrackTitles) {
        m_playerTrackTitles = titles;
        emit playerTrackTitlesChanged();
    }
    loadArtwork(QString());
    emit playerTracksChanged();
    emit playerIndexChanged();
    emit playerStateChanged();
    emit playerPositionChanged();
    emit playerDurationChanged();
    emit playerErrorChanged();
}

int Backend::shuffleTracks() const {
    QRandomGenerator gen;
    int index = m_playerIndex;
    while (index == m_playerIndex)
        index = gen.bounded(m_playerTracks.size());
    return index;
}

void Backend::handleTrackEnd() {
    if (m_playerRepeat == "one" && m_playerIndex >= 0 && m_playerIndex < m_playerTracks.size()) {
        m_player.setPosition(0);
        m_player.play();
        return;
    }
    nextTrack();
}

void Backend::play() {
    if (m_playerIndex < 0 || m_playerIndex >= m_playerTracks.size())
        return;
    const qreal position = m_player.position();
    if (m_playerDuration > 0.0 && position >= m_playerDuration - 0.05)
        m_player.setPosition(0);
    m_player.play();
}

void Backend::pause() {
    if (m_player.playbackState() != QMediaPlayer::PlayingState)
        return;
    m_player.pause();
}

void Backend::stop() {
    if (m_player.playbackState() == QMediaPlayer::StoppedState)
        return;
    m_player.stop();
}

void Backend::togglePlayPause() {
    if (m_player.playbackState() == QMediaPlayer::PlayingState) {
        m_player.pause();
        return;
    }
    if (m_playerIndex >= 0 && m_playerIndex < m_playerTracks.size())
        play();
}

void Backend::nextTrack() {
    if (m_playerTracks.isEmpty())
        return;
    if (m_playerShuffle && m_playerTracks.size() > 1) {
        goToTrack(shuffleTracks());
        return;
    }
    int next = m_playerIndex + 1;
    if (next >= m_playerTracks.size()) {
        if (m_playerRepeat != "all") {
            stop();                    // end of the library: stop, keep the track selected
            return;
        }
        next = 0;                     // repeat all: wrap around
    }
    goToTrack(next);
}

void Backend::previousTrack() {
    if (m_playerTracks.isEmpty())
        return;
    if (m_playerIndex < 0) {
        goToTrack(0);
        return;
    }
    if (m_playerPosition > 3.0) {     // past the first three seconds: restart the track
        m_player.setPosition(0);
        return;
    }
    if (m_playerShuffle && m_playerTracks.size() > 1) {
        goToTrack(shuffleTracks());
        return;
    }
    int previous = m_playerIndex - 1;
    if (previous < 0)
        previous = m_playerRepeat == "all" ? m_playerTracks.size() - 1 : 0;
    goToTrack(previous);
}

void Backend::goToTrack(int index) {
    if (index < 0 || index >= m_playerTracks.size())
        return;
    m_playerIndex = index;
    m_playerError.clear();
    loadArtwork(m_playerTracks.at(index));
    m_player.stop();
    m_player.setSource(QUrl::fromLocalFile(m_playerTracks.at(index)));
    m_player.play();
    emit playerIndexChanged();
    emit playerErrorChanged();
}

void Backend::setPlayerPosition(qreal seconds) {
    if (m_playerDuration <= 0.0)
        return;
    const qreal clamped = qBound(0.0, seconds, m_playerDuration);
    m_player.setPosition(qint64(clamped * 1000.0));
}

void Backend::setPlayerVolume(qreal volume) {
    m_audioOutput.setVolume(float(qBound(0.0, volume, 1.0)));
}

void Backend::togglePlayerMute() {
    m_audioOutput.setMuted(!m_playerMuted);
}

void Backend::togglePlayerShuffle() {
    m_playerShuffle = !m_playerShuffle;
    emit playerShuffleChanged();
}

void Backend::cyclePlayerRepeat() {
    if (m_playerRepeat == QStringLiteral("off"))
        m_playerRepeat = QStringLiteral("all");
    else if (m_playerRepeat == QStringLiteral("all"))
        m_playerRepeat = QStringLiteral("one");
    else
        m_playerRepeat = QStringLiteral("off");
    emit playerRepeatChanged();
}

QString Backend::albumFit() const {
    if (m_albumDuration < 0)
        return QStringLiteral("unknown");
    // A standard 12 cm audio CD holds ~80 minutes of audio (650-703 MB).
    return m_albumDuration <= 80.0 * 60.0 ? QStringLiteral("fits") : QStringLiteral("tooBig");
}

void Backend::resetDuration() {
    ++m_probeGeneration;
    QObject::disconnect(m_probeReadyReadConn);
    QObject::disconnect(m_probeFinishedConn);
    m_probeReadyReadConn = QMetaObject::Connection();
    m_probeFinishedConn = QMetaObject::Connection();
    if (m_albumProbe.state() != QProcess::NotRunning) {
        m_albumProbe.kill();
        m_albumProbe.waitForFinished(4000);
    }
    m_probeOutput.clear();
    m_probeFiles.clear();
    m_probeIndex = 0;
    m_probeTotal = 0.0;
    m_probeFailed = false;
    m_trackDurations.clear();
    m_albumDuration = -1.0;
    emit albumDurationChanged();
    emit trackDurationsChanged();
}

void Backend::probeAlbumFiles() {
    resetDuration();
    m_probeFiles = audioTracks(m_albumFolder);
    if (m_probeFiles.isEmpty()) {
        // Nothing to check — treat the total as 0 seconds (fits trivially).
        m_albumDuration = 0.0;
        emit albumDurationChanged();
        return;
    }
    startProbe(m_probeGeneration);
}

void Backend::startProbe(int generation) {
    if (generation != m_probeGeneration)
        return;
    if (m_probeIndex >= m_probeFiles.size()) {
        m_albumDuration = m_probeFailed ? -1.0 : m_probeTotal;
        emit albumDurationChanged();
        return;
    }
    QObject::disconnect(m_probeReadyReadConn);
    QObject::disconnect(m_probeFinishedConn);
    m_probeReadyReadConn = QMetaObject::Connection();
    m_probeFinishedConn = QMetaObject::Connection();
    m_probeOutput.clear();
    m_albumProbe.setProcessChannelMode(QProcess::MergedChannels);
    m_probeReadyReadConn = connect(&m_albumProbe, &QProcess::readyRead, this, [this] {
        m_probeOutput += m_albumProbe.readAllStandardOutput();
    });
    m_probeFinishedConn = connect(&m_albumProbe, &QProcess::finished, this, [this, generation](int exitCode, QProcess::ExitStatus /*status*/) {
        if (generation != m_probeGeneration)
            return;
        m_probeOutput += m_albumProbe.readAllStandardOutput();
        if (exitCode != 0) {
            m_probeFailed = true;
        } else {
            for (const QString &line : m_probeOutput.split('\n')) {
                const QString trimmed = line.trimmed();
                if (trimmed.startsWith(QStringLiteral("duration="))) {
                    const QString value = trimmed.mid(QStringLiteral("duration=").size()).trimmed();
                    bool ok = false;
                    const qreal seconds = value.toDouble(&ok);
                    if (ok) {
                        m_probeTotal += seconds;
                        m_trackDurations.insert(m_probeFiles.at(m_probeIndex), seconds);
                        emit trackDurationsChanged();
                    } else {
                        m_probeFailed = true;
                    }
                }
            }
        }
        m_probeIndex++;
        startProbe(generation);
    });
    m_albumProbe.start(m_ffprobeCommand, {
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-show_entries"), QStringLiteral("format=duration"),
        QStringLiteral("-of"), QStringLiteral("default=noprint_wrappers=1"),
        m_probeFiles.at(m_probeIndex),
    });
}

bool Backend::burnOrderMatches(const QStringList &natural) const {
    if (m_burnFiles.size() != natural.size())
        return false;
    QStringList a = m_burnFiles;
    QStringList b = natural;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    return a == b;
}

void Backend::moveBurnTrack(int from, int to) {
    if (m_status == QLatin1String("burning"))
        return;
    if (m_albumFolder.isEmpty())
        return;
    QStringList natural = audioTracks(m_albumFolder);
    if (!burnOrderMatches(natural))
        m_burnFiles = natural;
    if (from < 0 || to < 0 || from >= m_burnFiles.size() || to >= m_burnFiles.size() || from == to)
        return;
    const QString entry = m_burnFiles.takeAt(from);
    m_burnFiles.insert(to, entry);
    emit burnOrderChanged();
}

void Backend::startBurn() {
    if (jobRunning())
        return;
    if (m_albumFolder.isEmpty()) {
        fail(tr("No album selected"));
        return;
    }
    const QStringList natural = audioTracks(m_albumFolder);
    if (natural.isEmpty()) {
        fail(tr("No audio tracks found in the album"));
        return;
    }
    // Keep the user's chosen order if it still covers the same tracks; otherwise reset to natural.
    if (!burnOrderMatches(natural)) {
        m_burnFiles = natural;
        emit burnOrderChanged();
    }
    if (m_device.isEmpty()) {
        fail(tr("No CD drive found — connect one"));
        return;
    }
    if (!QFile::exists(m_device)) {
        fail(tr("CD drive %1 not found — connect one or choose another device").arg(m_device));
        return;
    }

    if (!m_tmp.isValid()) {
        fail(tr("Could not create a temp folder"));
        return;
    }

    m_outputFiles.clear();
    m_burnTotal = m_burnFiles.size() + 1;   // N conversions + the write step
    setProgress(0.0);
    startBurnStep(0);
}

void Backend::startBurnStep(int index) {
    setStatus("burning", tr("Converting track %1 of %2…").arg(index + 1).arg(m_burnFiles.size()));
    setProgress(qreal(m_outputFiles.size()) / qreal(m_burnTotal));
    const QString file = m_burnFiles.at(index);
    const QString trackId = QString::number(index + 1).rightJustified(2, QChar('0'));
    const QString out = m_tmp.path() + QLatin1Char('/') +
                        QStringLiteral("track-%1.wav").arg(trackId);
    runProcess(m_ffmpegCommand,
               {"-nostdin", "-hide_banner", "-loglevel", "error", "-i", file,
                "-c:a", "pcm_s16le", "-ac", "2", "-ar", "44100", "-f", "wav", out},
               [this, index, out](int exitCode, const QString &output) {
                   if (m_cancel) return;
                   if (exitCode != 0 || !QFile::exists(out)) {
                       const QString reason = output.trimmed().split('\n').value(0).trimmed().left(160);
                       fail(reason.isEmpty()
                            ? tr("Burn failed: could not convert track %1").arg(index + 1)
                            : tr("Burn failed: could not convert track %1 — %2").arg(index + 1).arg(reason));
                       return;
                   }
                   m_outputFiles << out;
                   if (index + 1 < m_burnFiles.size())
                       startBurnStep(index + 1);
                   else
                       burnMusic();
               });
}

void Backend::burnMusic() {
    setStatus("burning", tr("Writing the CD…"));
    setProgress(qreal(m_burnFiles.size()) / qreal(m_burnTotal));
    // -pad pads each audio track to a multiple of 2352 bytes, which wodim
    // requires — the ffmpeg-converted WAV files are not on a sector boundary.
    QStringList args{"-dao", "-audio", "-pad", "-eject", QStringLiteral("dev=") + m_device};
    if (m_burnSpeed != QLatin1String("auto"))
        args << QStringLiteral("speed=") + m_burnSpeed.left(m_burnSpeed.length() - 1);  // strip the trailing "x"
    args << m_outputFiles;
    runProcess(m_burnCommand, args, [this](int exitCode, const QString &output) {
        if (m_cancel) return;
        // Warnings are ignored: only a line wodim itself reports as a real
        // error (a "wodim:" line that is neither a warning nor a privilege
        // warning) stops the burn, regardless of exit code.
        const QString reason = wodimReason(output);
        if (!reason.isEmpty()) {
            fail(tr("Burn failed: %1").arg(reason));
            return;
        }
        // wodim exited without a real-error line but also printed nothing at
        // all — the write did not happen, so fail with a generic reason.
        if (output.trimmed().isEmpty() && exitCode != 0) {
            fail(tr("Burn failed — the CD did not write"));
            return;
        }
        finishBurn();
    });
}

void Backend::finishBurn() {
    setProgress(1.0);
    setStatus("done", tr("Album burned"));
}

void Backend::cancelJob() {
    if (!jobRunning())
        return;
    m_cancel = true;
    m_onDone = nullptr;
    m_onOutput = nullptr;
    if (m_process.state() != QProcess::NotRunning)
        m_process.kill();
    cleanupDownloadTemp();
    resetSongBatch();
    m_downloadDest.clear();
    setProgress(0.0);
    setStatus("idle", tr("Cancelled"));
}

// --- YouTube downloader (yt-dlp) ---

bool Backend::jobRunning() const {
    return m_status == QLatin1String("scanning") || m_status == QLatin1String("ripping")
        || m_status == QLatin1String("burning") || m_status == QLatin1String("searching")
        || m_status == QLatin1String("downloading") || m_status == QLatin1String("updating");
}

void Backend::cleanupDownloadTemp() {
    if (!m_downloadTmp.isEmpty())
        QDir(m_downloadTmp).removeRecursively();
    m_downloadTmp.clear();
}

void Backend::handleYtDlpOutput(const QString &chunk) {
    m_downloadOutput += chunk;
    static const QRegularExpression progressLine(QStringLiteral(R"(PCT=\s*([0-9]+(?:\.[0-9]+)?)%)"));
    for (;;) {
        const int newline = m_downloadOutput.indexOf(QLatin1Char('\n'));
        if (newline < 0)
            break;
        const QString line = m_downloadOutput.left(newline).trimmed();
        m_downloadOutput.remove(0, newline + 1);
        const auto match = progressLine.match(line);
        if (match.hasMatch()) {
            const double percent = match.captured(1).toDouble();
            QString text;
            if (m_batchTotal > 0) {
                // Spread each song's progress over its share of the list.
                setProgress((m_batchIndex + percent / 100.0) / m_batchTotal);
                text = tr("Downloading %1 of %2 — %3%")
                    .arg(m_batchIndex + 1).arg(m_batchTotal).arg(qRound(percent));
            } else {
                setProgress(percent / 100.0);
                text = tr("Downloading %1… %2%")
                    .arg(m_downloadTitle, QString::number(qRound(percent)));
            }
            if (m_statusText != text) {
                m_statusText = text;
                emit statusTextChanged();
            }
        } else if (line.contains(QStringLiteral("[ExtractAudio]"))) {
            const QString text = m_batchTotal > 0
                ? tr("Converting %1 of %2 to MP3…").arg(m_batchIndex + 1).arg(m_batchTotal)
                : tr("Converting to MP3…");
            if (m_statusText != text) {
                m_statusText = text;
                emit statusTextChanged();
            }
        }
    }
}

void Backend::searchYoutube(QString query) {
    if (jobRunning())
        return;
    resetSongBatch();
    const QString q = query.trimmed();
    if (q.isEmpty()) {
        fail(tr("Enter a song or artist to search"));
        return;
    }
    if (QStandardPaths::findExecutable(m_ytDlpCommand).isEmpty()) {
        fail(tr("yt-dlp is not installed — install the yt-dlp package"));
        return;
    }
    m_searchResults.clear();
    emit searchResultsChanged();
    setProgress(0.0);
    setStatus("searching", tr("Searching YouTube…"));
    runProcess(m_ytDlpCommand,
               {"--flat-playlist", "--dump-single-json", "--no-warnings",
                QStringLiteral("ytsearch10:") + lyricSearchQuery(q)},
               [this](int exitCode, const QString &output) {
                   if (exitCode != 0) {
                       const QString reason = youtubeReason(output);
                       fail(reason.isEmpty() ? tr("Search failed")
                                             : tr("Search failed: %1").arg(reason));
                       return;
                   }
                   m_searchResults = parseSearchResults(output.toUtf8());
                   emit searchResultsChanged();
                   if (m_searchResults.isEmpty()) {
                       setStatus("results", tr("No results found — try another search"));
                   } else {
                       setStatus("results", tr("%Ln results — pick one to download", "", m_searchResults.size()));
                   }
               });
}

void Backend::downloadSearchResult(int index) {
    if (jobRunning())
        return;
    resetSongBatch();
    if (index < 0 || index >= m_searchResults.size())
        return;
    const QVariantMap result = m_searchResults.at(index).toMap();
    const QString id = result.value("id").toString();
    const QString title = result.value("title").toString();
    if (id.isEmpty()) {
        fail(tr("Download failed"));
        return;
    }
    if (QStandardPaths::findExecutable(m_ytDlpCommand).isEmpty()) {
        fail(tr("yt-dlp is not installed — install the yt-dlp package"));
        return;
    }
    const QString dest = uniqueFilePath(downloadFilePath(m_outputFolder,
                                                         result.value("channel").toString(),
                                                         title));
    const QString folder = QFileInfo(dest).absolutePath();
    if (!QDir().mkpath(folder)) {
        fail(tr("Download failed: could not create %1").arg(folder));
        return;
    }
    if (!m_tmp.isValid()) {
        fail(tr("Could not create a temp folder"));
        return;
    }
    cleanupDownloadTemp();
    m_downloadTmp = m_tmp.path() + QStringLiteral("/download-") + QString::number(++m_downloadRun);
    if (!QDir().mkpath(m_downloadTmp)) {
        cleanupDownloadTemp();
        fail(tr("Could not create a temp folder"));
        return;
    }
    m_downloadDest = dest;
    m_downloadTitle = title.isEmpty() ? id : title;
    m_downloadOutput.clear();
    setProgress(0.0);
    setStatus("downloading", tr("Downloading %1…").arg(m_downloadTitle));
    const QString tmpTemplate = m_downloadTmp + QStringLiteral("/%(id)s.%(ext)s");
    runProcess(m_ytDlpCommand, ytDlpDownloadArgs(m_downloadBitrate, tmpTemplate, id), [this](int exitCode, const QString &output) {
        if (exitCode != 0) {
            const QString reason = youtubeReason(output);
            fail(reason.isEmpty() ? tr("Download failed")
                                  : tr("Download failed: %1").arg(reason));
            return;
        }
        const QString tmpDir = m_downloadTmp;
        const QStringList files = QDir(tmpDir).entryList({"*.mp3"}, QDir::Files, QDir::Name);
        if (files.isEmpty()) {
            fail(tr("Download failed — no MP3 was produced"));
            return;
        }
        const QString produced = QDir(tmpDir).absoluteFilePath(files.first());
        const QString dest = m_downloadDest;
        if (!QFile::copy(produced, dest)) {
            fail(tr("Download failed: could not save %1").arg(dest));
            return;
        }
        cleanupDownloadTemp();
        m_downloadDest.clear();
        m_lastFolder = QFileInfo(dest).absolutePath();
        emit lastFolderChanged();
        setProgress(1.0);
        setStatus("done", tr("Saved in %1").arg(m_lastFolder));
    }, [this](const QString &chunk) {
        handleYtDlpOutput(chunk);
    });
}

void Backend::resetSongBatch() {
    m_batchQueries.clear();
    m_batchFolder.clear();
    m_batchLastError.clear();
    m_batchIndex = 0;
    m_batchTotal = 0;
    m_batchSaved = 0;
    m_batchFailed = 0;
    ++m_batchRun;
}

void Backend::downloadSongList(QString path) {
    if (jobRunning())
        return;
    resetSongBatch();
    const QString filePath = path.trimmed();
    QFile file(filePath);
    if (filePath.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        const QString name = QFileInfo(filePath).fileName();
        fail(tr("Could not read %1").arg(name.isEmpty() ? filePath : name));
        return;
    }
    const QStringList songs = parseSongList(QString::fromUtf8(file.readAll()));
    file.close();
    if (songs.isEmpty()) {
        fail(tr("No songs found in %1").arg(QFileInfo(filePath).fileName()));
        return;
    }
    if (QStandardPaths::findExecutable(m_ytDlpCommand).isEmpty()) {
        fail(tr("yt-dlp is not installed — install the yt-dlp package"));
        return;
    }
    const QString folder = songListFolder(m_musicFolder, filePath);
    if (!QDir().mkpath(folder)) {
        fail(tr("Download failed: could not create %1").arg(folder));
        return;
    }
    m_batchQueries = songs;
    m_batchFolder = folder;
    m_batchIndex = 0;
    m_batchTotal = songs.size();
    m_batchSaved = 0;
    m_batchFailed = 0;
    m_batchLastError.clear();
    m_downloadDest.clear();
    setProgress(0.0);
    startNextBatchSong();
}

void Backend::startNextBatchSong() {
    if (m_batchTotal <= 0)
        return;
    if (m_batchIndex >= m_batchTotal) {
        finishSongBatch();
        return;
    }
    const QString query = m_batchQueries.at(m_batchIndex);
    const int number = m_batchIndex + 1;
    setProgress(double(m_batchIndex) / double(m_batchTotal));
    setStatus("downloading", tr("Searching %1 of %2 — %3…").arg(number).arg(m_batchTotal).arg(query));
    runProcess(m_ytDlpCommand,
               {"--flat-playlist", "--dump-single-json", "--no-warnings",
                QStringLiteral("ytsearch5:") + lyricSearchQuery(query)},
               [this](int exitCode, const QString &output) {
                   if (exitCode != 0) {
                       const QString reason = youtubeReason(output);
                       batchItemFailed(reason.isEmpty() ? tr("Search failed") : reason);
                       return;
                   }
                   const QList<QVariant> results = parseSearchResults(output.toUtf8());
                   const int pick = pickLyricResult(results);
                   if (pick < 0) {
                       batchItemFailed(tr("No results found"));
                       return;
                   }
                   startBatchDownload(results.at(pick).toMap());
               });
}

void Backend::startBatchDownload(const QVariantMap &result) {
    const QString id = result.value("id").toString();
    const QString title = result.value("title").toString();
    if (id.isEmpty()) {
        batchItemFailed(tr("Download failed"));
        return;
    }
    if (!m_tmp.isValid()) {
        batchItemFailed(tr("Could not create a temp folder"));
        return;
    }
    cleanupDownloadTemp();
    m_downloadTmp = m_tmp.path() + QStringLiteral("/download-") + QString::number(++m_downloadRun);
    if (!QDir().mkpath(m_downloadTmp)) {
        cleanupDownloadTemp();
        batchItemFailed(tr("Could not create a temp folder"));
        return;
    }
    QString name = sanitizeName(title);
    if (name.isEmpty())
        name = id;
    if (name.size() > 120)
        name = name.left(120).trimmed();
    m_downloadDest = uniqueFilePath(m_batchFolder + QLatin1Char('/') + name + QStringLiteral(".mp3"));
    const QString displayTitle = title.isEmpty() ? id : title;
    m_downloadTitle = displayTitle;
    m_downloadOutput.clear();
    const int number = m_batchIndex + 1;
    setStatus("downloading", tr("Downloading %1 of %2 — %3").arg(number).arg(m_batchTotal).arg(displayTitle));
    const QString tmpTemplate = m_downloadTmp + QStringLiteral("/%(id)s.%(ext)s");
    runProcess(m_ytDlpCommand, ytDlpDownloadArgs(m_downloadBitrate, tmpTemplate, id),
               [this](int exitCode, const QString &output) {
                   if (exitCode != 0) {
                       const QString reason = youtubeReason(output);
                       batchItemFailed(reason.isEmpty() ? tr("Download failed") : reason);
                       return;
                   }
                   const QString tmpDir = m_downloadTmp;
                   const QStringList files = QDir(tmpDir).entryList({"*.mp3"}, QDir::Files, QDir::Name);
                   if (files.isEmpty()) {
                       batchItemFailed(tr("No MP3 was produced"));
                       return;
                   }
                   const QString produced = QDir(tmpDir).absoluteFilePath(files.first());
                   const QString dest = m_downloadDest;
                   if (!QFile::copy(produced, dest)) {
                       batchItemFailed(tr("Could not save %1").arg(dest));
                       return;
                   }
                   cleanupDownloadTemp();
                   m_downloadDest.clear();
                   ++m_batchSaved;
                   ++m_batchIndex;
                   startNextBatchSong();
               },
               [this](const QString &chunk) {
                   handleYtDlpOutput(chunk);
               });
}

void Backend::batchItemFailed(const QString &reason) {
    cleanupDownloadTemp();
    m_downloadDest.clear();
    if (m_batchLastError.isEmpty())
        m_batchLastError = reason;
    ++m_batchFailed;
    ++m_batchIndex;
    // Hop through the event loop so a run of failures cannot nest calls, and
    // skip the step if the batch was cancelled or replaced meanwhile.
    const int run = m_batchRun;
    QTimer::singleShot(0, this, [this, run] {
        if (run == m_batchRun)
            startNextBatchSong();
    });
}

void Backend::finishSongBatch() {
    const int saved = m_batchSaved;
    const int total = m_batchTotal;
    const int failed = m_batchFailed;
    const QString folder = m_batchFolder;
    const QString lastError = m_batchLastError;
    resetSongBatch();
    if (saved == 0) {
        setProgress(0.0);
        if (lastError.isEmpty())
            setStatus("error", tr("Download failed — no songs were saved"));
        else
            setStatus("error", tr("Download failed: %1").arg(lastError));
        return;
    }
    m_lastFolder = folder;
    emit lastFolderChanged();
    setProgress(1.0);
    if (failed > 0)
        setStatus("done", tr("Saved %1 of %2 songs in %3").arg(saved).arg(total).arg(folder));
    else
        setStatus("done", tr("Saved %Ln songs in %1", nullptr, saved).arg(folder));
}

// --- Metadata lookup (MusicBrainz discid) ---

void Backend::detectMetadata() {
    if (m_tracks.isEmpty()) return;
    if (m_metadataState == "searching") return;
    const QString toc = tocString();
    if (toc.isEmpty()) return;

    setMetadataState("searching");
    m_statusText = tr("Looking up MusicBrainz…");
    emit statusTextChanged();

    const QUrl url(QStringLiteral("https://musicbrainz.org/ws/2/discid/-?toc=%1&inc=artist-credits+recordings&fmt=json").arg(toc));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("User-Agent", QByteArray("MusicRip/1.0"));
    request.setTransferTimeout(20000);

    m_metadataReply = m_network.get(request);
    connect(m_metadataReply, &QNetworkReply::finished, this, [this]() {
        auto *reply = m_metadataReply;
        m_metadataReply = nullptr;
        if (reply->error() != QNetworkReply::NoError) {
            finishMetadata("none", tr("Lookup failed — check connection"));
            reply->deleteLater();
            return;
        }
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        reply->deleteLater();
        const auto releases = doc.object().value("releases").toArray();
        if (releases.isEmpty()) {
            finishMetadata("none", tr("No match found — enter the album name manually"));
            return;
        }
        const auto release = releases.first().toObject();
        QString artist;
        const auto credits = release.value("artist-credit").toArray();
        if (!credits.isEmpty()) artist = credits.first().toObject().value("name").toString().trimmed();
        const QString album = release.value("title").toString().trimmed();

        // A compilations' own artist is a catch-all ("Various Artists"); the
        // track artists carry the natural folder name, so fall back to the
        // artist of the most tracks when the release itself is anonymous.
        QMap<QString, int> trackArtists;
        const auto trackArray0 = release.value("media").toArray();
        for (const auto &medRaw : trackArray0) {
            const auto med = medRaw.toObject();
            if (med.value("format").toString() != QStringLiteral("CD")) continue;
            if (med.value("track-count").toInt() != m_tracks.size()) continue;
            for (const auto &trkRaw : med.value("tracks").toArray()) {
                const auto trk = trkRaw.toObject();
                const auto trCredits = trk.value("artist-credit").toArray();
                if (!trCredits.isEmpty()) {
                    const auto name = trCredits.first().toObject().value("name").toString().trimmed();
                    if (!name.isEmpty()) trackArtists[name] += 1;
                }
            }
            break;
        }
        if (artist.isEmpty() || artist == QStringLiteral("Various Artists") || artist.compare(QStringLiteral("various artists"), Qt::CaseInsensitive) == 0) {
            QString best;
            int bestCount = -1;
            for (auto it = trackArtists.constBegin(); it != trackArtists.constEnd(); ++it) {
                if (it.value() > bestCount) { best = it.key(); bestCount = it.value(); }
            }
            if (bestCount > 0) artist = best;
        }

        QStringList titles;
        const auto media = release.value("media").toArray();
        QJsonObject cdMedia;
        for (const auto &m : media) {
            const auto med = m.toObject();
            if (med.value("format").toString() == QStringLiteral("CD")
                && med.value("track-count").toInt() == m_tracks.size()) {
                cdMedia = med;
                break;
            }
        }
        if (cdMedia.isEmpty() && !media.isEmpty()) cdMedia = media.first().toObject();
        const auto trackArray = cdMedia.value("tracks").toArray();
        for (int i = 0; i < m_tracks.size(); ++i) {
            QString title;
            if (i < trackArray.size())
                title = trackArray.at(i).toObject().value("title").toString().trimmed();
            titles << title;
        }

        m_metadataArtist = artist;
        m_metadataAlbum = album;
        m_metadataTracks = titles;
        setMetadataState("found");
        m_statusText = tr("Metadata found — confirm below");
        emit statusTextChanged();
    });
}

void Backend::useMetadata() {
    if (m_metadataState != "found") return;
    useMetadata(m_metadataArtist, m_metadataTracks);
}

void Backend::useMetadata(QString artist, QStringList titles) {
    const QString safeArtist = sanitizeName(artist);
    m_artistName = safeArtist;
    m_trackTitles = titles;
    emit trackTitlesChanged();
    m_statusText = tr("Metadata applied — review and press Rip");
    emit statusTextChanged();
    if (!m_metadataAlbum.isEmpty() && m_metadataState == "found")
        setAlbumName(m_metadataAlbum);
    setMetadataState("applied");
}

void Backend::skipMetadata() {
    if (m_metadataState != "found") return;
    abortMetadata();
    setMetadataState("dismissed");
    m_statusText = tr("Metadata skipped");
    emit statusTextChanged();
}
