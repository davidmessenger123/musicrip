#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>
#include <QSignalSpy>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

QString readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// ID3v2 sizes are synchsafe quarter-bytes (7 bits per byte).
QByteArray synchSafeSize(qint64 size) {
    QByteArray out;
    out += char((size >> 21) & 0x7F);
    out += char((size >> 14) & 0x7F);
    out += char((size >> 7) & 0x7F);
    out += char(size & 0x7F);
    return out;
}

// A small MP3-ish file with one APIC frame (front cover) carrying the picture.
QByteArray mp3WithApic(const QByteArray &picture) {
    QByteArray content = QByteArray();
    content += char(3); // encoding: UTF-8
    content += "image/png";
    content += char(0);
    content += char(3); // APIC frame type: front cover
    content += char(0); // empty description
    content += picture;
    QByteArray frame = QByteArray("APIC");
    frame += synchSafeSize(content.size());
    frame += char(0);
    frame += char(0); // flags: none
    frame += content;
    QByteArray tag = QByteArray("ID3");
    tag += char(4);
    tag += char(0);
    tag += char(0); // v2.4, no tag flags
    tag += synchSafeSize(frame.size());
    tag += frame;
    return tag;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// A shell script that does whatever its body says; used to fake cdparanoia,
// ffmpeg and wodim so tests never touch the real drive or the real tools.
QString writeFake(const QString &directory, const QString &name, const QString &body) {
    const QString command = directory + "/" + name;
    write(command, "#!/bin/bash\n" + body.toUtf8());
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class MusicRipTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend;
        backend.setDevice(QString());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // The player (Home) panel is the default page.
        QVERIFY(item(window->contentItem(), "tabRip"));
        QVERIFY(item(window->contentItem(), "tabBurn"));
        QVERIFY(item(window->contentItem(), "tabPlayer"));
        QVERIFY(backend.mode() == QStringLiteral("player"));
        auto *playerPanel = item(window->contentItem(), "playerPanel");
        QVERIFY(playerPanel);
        QVERIFY(playerPanel->property("visible").toBool());
        auto *burnPanel = item(window->contentItem(), "burnPanel");
        QVERIFY(burnPanel);
        QVERIFY(!burnPanel->property("visible").toBool());
        auto *ripPanel = item(window->contentItem(), "ripPanel");
        QVERIFY(ripPanel);
        QVERIFY(!ripPanel->property("visible").toBool());

        // Switch to the Rip screen, then Space scans with no device:
        // status goes red with the reason.
        QTest::keyClick(window, '2');
        QTRY_COMPARE(backend.mode(), QString("rip"));
        auto *status = item(window->contentItem(), "status");
        QVERIFY(status);
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(status->property("text").toString().contains(QStringLiteral("No CD drive")));

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("opened").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
    void windowRipButtonEnablesAfterScan() {
        // The Rip button must become enabled when the scan lands, driven by the
        // track list, not by the scan result alone.
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");
        const QString burn = writeFake(dir.path(), "wodim", "exit 0\n");

        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, burn);
        backend.setDevice("/dev/fake");

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *ripButton = item(window->contentItem(), "ripButton");
        QVERIFY(ripButton);
        QVERIFY(!ripButton->property("enabled").toBool());

        QTest::keyClick(window, '2');  // Rip is the mode that scans/rips
        QTRY_COMPARE(backend.mode(), QString("rip"));
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(backend.status(), QString("scanned"));
        QTRY_COMPARE(ripButton->property("enabled").toBool(), true);

        QCoreApplication::removeTranslator(&translator);
    }

    void windowShowsMp3QualityRowWhenMp3IsChosen() {
        // The quality row appears only with MP3 selected and drives the backend,
        // not on its own: the page is the source of truth.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setDevice(QString());

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        backend.setMode("rip");
        QTRY_COMPARE(backend.mode(), QString("rip"));

        auto *qualityRow = item(window->contentItem(), "mp3QualityRow");
        QVERIFY(qualityRow);
        QVERIFY(!qualityRow->property("visible").toBool());

        QVERIFY(item(window->contentItem(), "formatMp3"));
        backend.setFormat("mp3");
        QTRY_COMPARE(backend.format(), QString("mp3"));
        QTRY_VERIFY(qualityRow->property("visible").toBool());

        auto *qualityPicker = item(window->contentItem(), "mp3Quality");
        QVERIFY(qualityPicker);
        // The dropdown shows the backend's choice, and follows it back.
        QTRY_COMPARE(qualityPicker->property("currentIndex").toInt(), 1);
        backend.setMp3Quality("low");
        QTRY_COMPARE(qualityPicker->property("currentIndex").toInt(), 2);
        backend.setMp3Quality("high");
        QTRY_COMPARE(qualityPicker->property("currentIndex").toInt(), 0);

        QCoreApplication::removeTranslator(&translator);
    }

    void windowBrowseDialogFollowsTheOutputFolder() {
        // The folder dialog starts where the user is choosing, following backend.outputFolder.
        QTemporaryDir dir;
        const QString ripFolder = dir.path() + "/rips";
        QDir().mkpath(ripFolder);
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setDevice(QString());
        backend.setOutputFolder(ripFolder);

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *dialog = window->findChild<QObject *>("outputFolderDialog");
        QVERIFY(dialog);
        const QUrl current = dialog->property("currentFolder").value<QUrl>();
        QVERIFY(current.toString().contains(ripFolder));

        // Setting the folder in the field moves the dialog start with it.
        backend.setOutputFolder(dir.path() + "/elsewhere");
        QTRY_VERIFY(dialog->property("currentFolder")
                    .value<QUrl>().toString().contains(dir.path() + "/elsewhere"));

        QCoreApplication::removeTranslator(&translator);
    }

    void windowShowsMetadataPanelAfterScan() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 0 [04:19.72] OK no 1\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");
        const QString burn = writeFake(dir.path(), "wodim", "exit 0\n");

        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, burn);
        backend.setDevice("/dev/fake");

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        QTest::keyClick(window, '2');  // Rip is the mode that scans/rips
        QTRY_COMPARE(backend.mode(), QString("rip"));
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(backend.status(), QString("scanned"));

        auto *panel = item(window->contentItem(), "metadataPanel");
        QVERIFY(panel);
        QTRY_VERIFY(panel->property("height").toDouble() > 0);
        auto *findButton = item(window->contentItem(), "metadataButton");
        QVERIFY(findButton);
        QVERIFY(findButton->property("visible").toBool());

        backend.useMetadata("Bee Gees", QStringList{"Stayin' Alive", "Where Are They Now"});
        auto *info = item(window->contentItem(), "metadataInfo");
        QVERIFY(info);
        QTRY_VERIFY(info->property("text").toString().contains(QStringLiteral("Applied")));
        QCOMPARE(backend.artistName(), QStringLiteral("Bee Gees"));
        QCOMPARE(backend.trackTitles(), (QStringList{"Stayin' Alive", "Where Are They Now"}));

        QCoreApplication::removeTranslator(&translator);
    }

    void scanReportsTracksAndCountsThem() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 0 [04:19.72] OK no 1\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");
        const QString burn = writeFake(dir.path(), "wodim", "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, burn);
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        QCOMPARE(backend.tracks().size(), 2);
        QCOMPARE(backend.tracks().at(0).toMap().value("number").toInt(), 1);
        QVERIFY(qAbs(backend.tracks().at(0).toMap().value("seconds").toDouble() - 259.72) < 0.01);
        QVERIFY(backend.statusText().contains(QStringLiteral("2 tracks")));
    }

    void ripCopiesTracksIntoTheAlbumFolder() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 0 [04:19.72] OK no 1\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");
        const QString burn = writeFake(dir.path(), "wodim", "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, burn);
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));

        backend.setAlbumName("Test Album");
        backend.startRip();
        QTRY_COMPARE(backend.status(), QString("done"));
        QCOMPARE(backend.progress(), 1.0);

        const QString musicFolder = dir.path() + "/Music";
        QCOMPARE(backend.lastFolder(), musicFolder + "/Test Album");
        const QStringList files = QDir(musicFolder + "/Test Album").entryList({"track-*.flac"});
        QCOMPARE(files, (QStringList{"track-01.flac", "track-02.flac"}));
        QCOMPARE(backend.rippedCount(), 2);
        QVERIFY(backend.statusText().contains(QStringLiteral("Saved in")));
    }

    void ripShowsTrackProgressText() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 0 [04:19.72] OK no 1\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "if [ \"$4\" = \"1\" ]; then sleep 2; fi\n"
            "out=\"$5\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo encoded > \"$out\"; exit 0\n");
        const QString burn = writeFake(dir.path(), "wodim", "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, burn);
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        QCOMPARE(backend.progress(), 0.0);

        backend.setAlbumName("Test Album");
        backend.startRip();
        QTRY_COMPARE(backend.status(), QString("ripping"));
        QTRY_VERIFY(backend.statusText().contains(QStringLiteral("Track 1 of 2")));
        QCOMPARE(backend.progress(), 0.0);

        QTRY_COMPARE(backend.status(), QString("done"));
        QCOMPARE(backend.progress(), 1.0);
    }

    void ripRefusesAnExistingAlbumFolder() {
        QTemporaryDir dir;
        QDir().mkpath(dir.path() + "/existing");
        write(dir.path() + "/existing/marker", "x");
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path(), ripping, ffmpeg, "wodim");
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        backend.setAlbumName("existing");
        backend.startRip();
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("already exists")));
    }

    void outputFolderDefaultsToMusicFolder() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "mkdir -p \"$(dirname \"$out\")\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path(), ripping, ffmpeg, "wodim");
        QCOMPARE(backend.outputFolder(), dir.path());
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        backend.setAlbumName("album");
        backend.startRip();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(QFile::exists(dir.path() + "/album/track-01.flac"));
    }

    void ripUsesTheConfiguredOutputFolder() {
        QTemporaryDir dir;
        const QString ripFolder = dir.path() + "/rips";
        QDir().mkpath(ripFolder);
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "mkdir -p \"$(dirname \"$out\")\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path(), ripping, ffmpeg, "wodim");
        backend.setDevice("/dev/fake");
        backend.setOutputFolder(ripFolder);
        QCOMPARE(backend.outputFolder(), QDir::cleanPath(ripFolder));
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        backend.setAlbumName("album");
        backend.startRip();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(QFile::exists(ripFolder + "/album/track-01.flac"));
        QVERIFY(QDir(dir.path()).entryList({"album"}, QDir::Dirs).isEmpty());
    }

    void outputFolderRejectsEmptyAndUnchangedPaths() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path(), "cdparanoia", "ffmpeg", "wodim");
        backend.setOutputFolder(dir.path() + "/elsewhere");
        QCOMPARE(backend.outputFolder(), QDir::cleanPath(dir.path() + "/elsewhere"));
        backend.setOutputFolder(backend.outputFolder());
        QCOMPARE(backend.outputFolder(), QDir::cleanPath(dir.path() + "/elsewhere"));
        backend.setOutputFolder("   ");
        QCOMPARE(backend.outputFolder(), QDir::cleanPath(dir.path() + "/elsewhere"));
    }

    void mp3QualityRejectsValuesItDoesNotKnow() {
        Backend backend(nullptr, "music", "cdparanoia", "ffmpeg", "wodim");
        QVERIFY(backend.mp3Quality() == QString("standard"));
        backend.setMp3Quality("ludicrous");
        QVERIFY(backend.mp3Quality() == QString("standard"));
        backend.setMp3Quality("low");
        QCOMPARE(backend.mp3Quality(), QString("low"));
        backend.setMp3Quality("low");
        QCOMPARE(backend.mp3Quality(), QString("low"));
    }

    void mp3QualityChoosesTheLameEncodingLevel() {
        struct { const char *quality; const char *level; } cases[] = {
            {"high", "0"}, {"standard", "2"}, {"low", "4"},
        };
        for (const auto &row : cases) {
            QTemporaryDir dir;
            const QString toc = dir.path() + "/toc.txt";
            write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n");
            const QString ripping = writeFake(dir.path(), "cdparanoia",
                "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
                "out=\"$5\"\n"
                "mkdir -p \"$(dirname \"$out\")\"\n"
                "echo \"track $4\" > \"$out\"\n");
            const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
                "echo \"$*\" > \"" + dir.path() + "/args.txt\"\n"
                "out=\"${@: -1}\"\n"
                "echo \"encoded\" > \"$out\"\n"
                "exit 0\n");

            Backend backend(nullptr, dir.path(), ripping, ffmpeg, "wodim");
            backend.setDevice("/dev/fake");
            backend.setFormat("mp3");
            backend.setMp3Quality(row.quality);
            backend.scan();
            QTRY_COMPARE(backend.status(), QString("scanned"));
            backend.setAlbumName("album");
            backend.startRip();
            QTRY_COMPARE(backend.status(), QString("done"));

            QFile argsFile(dir.path() + "/args.txt");
            QVERIFY(argsFile.open(QIODevice::ReadOnly));
            const QString args = QString::fromUtf8(argsFile.readAll());
            QVERIFY2(args.contains(QStringLiteral("-q:a ") + QString(row.level)),
                     qPrintable(QStringLiteral("quality %1 should map to -q:a %2 — args were: %3")
                         .arg(QString(row.quality)).arg(QString(row.level)).arg(args)));
            QVERIFY(QFile::exists(dir.path() + "/album/track-01.mp3"));
        }
    }

    void ripReportsAMissingAlbumName() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n");

        Backend backend(nullptr, dir.path(), ripping, "ffmpeg", "wodim");
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        backend.startRip();
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Album name is required")));
    }

    void burnWritesTheAlbumAndReportsDone() {
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");

        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"$*\" > \"" + dir.path() + "/burned.txt\"; exit 0\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"converted\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.refreshAlbums();
        QCOMPARE(backend.albums(), (QStringList{"Test Album"}));
        QCOMPARE(backend.albumDetails().at(0).toMap().value("trackCount").toInt(), 2);

        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(QFile::exists(dir.path() + "/burned.txt"));
        QFile burnedFile(dir.path() + "/burned.txt");
        QVERIFY(burnedFile.open(QIODevice::ReadOnly));
        const QByteArray burned = burnedFile.readAll();
        QVERIFY(burned.contains(QByteArray("track-01")));
        QVERIFY(burned.contains(QByteArray("track-02")));
        QVERIFY(backend.statusText().contains(QStringLiteral("Album burned")));
        QCOMPARE(backend.progress(), 1.0);
    }

    void burnReportsAMissingDrive() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setDevice(dir.path() + "/missing-drive");
        backend.setAlbumFolder(album);
        backend.startBurn();
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("missing-drive")));
        QVERIFY(backend.statusText().contains(QStringLiteral("not found")));
    }

    void burnReportsAlbumDurationAndFit() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");
        const QString ffprobe = writeFake(dir.path(), "ffprobe", "printf 'duration=250.5\\n'\nexit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", ffprobe);
        backend.setAlbumFolder(album);
        QTRY_COMPARE(backend.albumDuration(), 501.0);
        QCOMPARE(backend.albumFit(), QString("fits"));
    }

    void burnReportsTooBigWhenOverCapacity() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");
        const QString ffprobe = writeFake(dir.path(), "ffprobe", "printf 'duration=3000.0\\n'\nexit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", ffprobe);
        backend.setAlbumFolder(album);
        QTRY_COMPARE(backend.albumDuration(), 6000.0);
        QCOMPARE(backend.albumFit(), QString("tooBig"));
    }

    void burnReportsUnknownWhenProbeFails() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString ffprobe = writeFake(dir.path(), "ffprobe", "exit 1\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", ffprobe);
        backend.setAlbumFolder(album);
        QTRY_COMPARE(backend.albumDuration(), -1.0);
        QCOMPARE(backend.albumFit(), QString("unknown"));
    }

    void burnSpeedPassesSpeedToTheBurnCommand() {
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"$*\" > \"" + dir.path() + "/burned.txt\"; exit 0\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"converted\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.refreshAlbums();
        backend.setBurnSpeed(QStringLiteral("8x"));
        QCOMPARE(backend.burnSpeed(), QString("8x"));

        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QFile burnedFile(dir.path() + "/burned.txt");
        QVERIFY(burnedFile.open(QIODevice::ReadOnly));
        const QByteArray burned = burnedFile.readAll();
        QVERIFY(burned.contains(QByteArray("speed=8")));
        QVERIFY(burned.contains(QByteArray("track-01")));
    }

    void burnPassesPadOptionToTheBurnCommand() {
        // wodim requires audio tracks to be a multiple of 2352 bytes, and
        // the converted WAV files are not — so the burn must pass -pad to pad
        // each track instead of failing with "Bad audio track size".
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"$*\" > \"" + dir.path() + "/burned.txt\"; exit 0\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"converted\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QFile burnedFile(dir.path() + "/burned.txt");
        QVERIFY(burnedFile.open(QIODevice::ReadOnly));
        const QByteArray burned = burnedFile.readAll();
        QVERIFY(burned.contains(QByteArray("-pad")));
    }

    void burnSpeedDefaultsToAutoAndRejectsUnknown() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.burnSpeed(), QString("auto"));
        backend.setBurnSpeed(QStringLiteral("42x"));
        QCOMPARE(backend.burnSpeed(), QString("auto"));
        backend.setBurnSpeed(QStringLiteral(""));
        QCOMPARE(backend.burnSpeed(), QString("auto"));
        backend.setBurnSpeed(QStringLiteral("16x"));
        QCOMPARE(backend.burnSpeed(), QString("16x"));
        backend.setBurnSpeed(QStringLiteral("16x"));
        QCOMPARE(backend.burnSpeed(), QString("16x"));
        backend.setBurnSpeed(QStringLiteral("auto"));
        QCOMPARE(backend.burnSpeed(), QString("auto"));
    }

    void burnFailureSurfacesTheRealReasonWhenTheFirstLineIsOnlyTheHeader() {
        // wodim prints "scsidev: '/dev/sr0'" as its first line and the actual
        // reason on a "wodim:" line. The failure message must surface the
        // real reason, not the inert header line.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"scsidev: '/dev/sr0'\"\n"
            "echo \"devname: '/dev/sr0'\"\n"
            "echo \"Warning: Open by 'devname' is unintentional and not supported.\"\n"
            "echo \"wodim: No such file or directory. Cannot open '/dev/sr0'.\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Cannot open '/dev/sr0'")));
        QVERIFY(!backend.statusText().contains(QStringLiteral("scsidev")));
    }

    void burnTreatsInertHeadersAsDone() {
        // An inert header line (scsidev:/devname:/scsibus:) carries no reason,
        // so it must not stop the burn.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"scsidev: '/dev/sr0'\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Album burned")));
    }

    void burnIgnoresWarningsThatCarryNoRealError() {
        // A "Warning:" line alone (no "wodim:" line) is ignored: the write is
        // treated as done and the burn does not stop.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"Warning: Cannot read drive buffer\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Album burned")));
    }

    void burnIgnoresWarningsBehindInertHeaders() {
        // Header lines (scsidev:/devname:) and a "Warning:" line behind them
        // carry no real error, so the write is treated as done.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"scsidev: '/dev/sr0'\"\n"
            "echo \"devname: '/dev/sr0'\"\n"
            "echo \"Warning: Cannot read drive buffer\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Album burned")));
        QVERIFY(!backend.statusText().contains(QStringLiteral("scsidev")));
    }

    void burnIgnoresWodimWrappedWarnings() {
        // The real wodim output wraps warnings in "wodim: " — e.g.
        // "wodim: Warning: Cannot read drive buffer." — and the write still
        // succeeds, so the burn is treated as done, not failed.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"scsidev: '/dev/sr0'\"\n"
            "echo \"wodim: Warning: Cannot read drive buffer.\"\n"
            "echo \"wodim: Warning: The DMA speed test has been skipped.\"\n"
            "echo \"wodim: Insufficient 'file read' privileges.\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Album burned")));
    }

    void burnWodimWrappedWarningWinsAgainstBareRealError() {
        // Privilege warnings (also wrapped in "wodim: ") are ignored; only
        // the real error line stops the burn.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"wodim: Warning: Cannot read drive buffer.\"\n"
            "echo \"wodim: Warning: The DMA speed test has been skipped.\"\n"
            "echo \"wodim: Operation not permitted. Cannot open or use SCSI driver.\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Cannot open or use SCSI driver")));
        QVERIFY(!backend.statusText().contains(QStringLiteral("Cannot read drive buffer")));
    }

    void burnWodimWrappedWarningWinsOverBareRealError() {
        // A wrapped "wodim:" warning is ignored; a wrapped real error
        // surfaces as the reason.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"wodim: Warning: Cannot read drive buffer.\"\n"
            "echo \"wodim: Input/output error. write_g1: scsi sendcmd: no error\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Input/output error")));
        QVERIFY(!backend.statusText().contains(QStringLiteral("Cannot read drive buffer")));
    }

    void burnWodimLineWinsOverWarningLine() {
        // When wodim prints both, its own line is the reason and the warning
        // line is noise around it.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"Warning: Open by 'devname' is unintentional and not supported.\"\n"
            "echo \"Warning: Cannot read drive buffer\"\n"
            "echo \"wodim: No such file or directory. Cannot open '/dev/sr0'.\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Cannot open '/dev/sr0'")));
        QVERIFY(!backend.statusText().contains(QStringLiteral("Cannot read drive buffer")));
    }

    void burnFailureSurfacesTheToolOutput() {
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"wodim: write failed: Input/output error\"\n"
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Input/output error")));
    }

    void burnFailsOnRealErrorLineEvenWhenExitCodeIsZero() {
        // A wodim: line is a real error and stops the burn even when wodim
        // exits with status 0.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "echo \"wodim: write failed: Input/output error\"\n"
            "exit 0\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Input/output error")));
    }

    void burnFailsOnEmptyOutputWithNonZeroExit() {
        // wodim exits non-zero without printing anything at all: the CD did
        // not write, so the burn fails with a generic reason.
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString burn = writeFake(dir.path(), "wodim",
            "exit 1\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"\n"
            "echo \"converted\" > \"$out\"\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("the CD did not write")));
    }

    void burnConversionFailureSurfacesTheToolOutput() {
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "echo \"ffmpeg: cannot open input file: no such file\"\n"
            "exit 1\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, "wodim");
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("could not convert track 1")));
        QVERIFY(backend.statusText().contains(QStringLiteral("cannot open input file")));
    }

    void burnOrderIsUserChosenAndChangesOnReorder() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");
        write(album + "/track-03.flac", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);
        const QStringList natural = backend.burnOrder();
        QCOMPARE(natural.size(), 3);
        QCOMPARE(natural.at(0), album + "/track-01.flac");

        QSignalSpy spy(&backend, &Backend::burnOrderChanged);
        backend.moveBurnTrack(0, 2);       // move track-01 to the end
        QCOMPARE(spy.count(), 1);
        QCOMPARE(backend.burnOrder(), (QStringList{
            album + "/track-02.mp3", album + "/track-03.flac", album + "/track-01.flac"
        }));
        backend.moveBurnTrack(0, 1);       // move track-02 between track-03 and track-01
        QCOMPARE(backend.burnOrder(), (QStringList{
            album + "/track-03.flac", album + "/track-02.mp3", album + "/track-01.flac"
        }));

        // Bounds violations are ignored: the order must stay put.
        backend.moveBurnTrack(0, 5);
        QCOMPARE(backend.burnOrder(), (QStringList{
            album + "/track-03.flac", album + "/track-02.mp3", album + "/track-01.flac"
        }));
        backend.moveBurnTrack(2, 2);
        QCOMPARE(backend.burnOrder().size(), 3);
    }

    void tracksSortNaturallyWhenUnpadded() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        for (int n = 1; n <= 16; ++n)
            write(album + "/track-" + QString::number(n) + ".flac", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);
        const QStringList order = backend.burnOrder();
        QCOMPARE(order.size(), 16);
        for (int n = 1; n <= 16; ++n)
            QCOMPARE(order.at(n - 1), album + "/track-" + QString::number(n) + ".flac");
    }

    void burnOrderIsBurnedInTheChosenOrder() {
        QTemporaryDir dir;
        const QString device = dir.path() + "/fake-device";
        write(device, "drive");
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");
        const QString log = dir.path() + "/converted.log";
        const QString burn = writeFake(dir.path(), "wodim",
            "exit 0\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "for a in \"$@\"; do\n"
            "  case \"$a\" in\n"
            "    *.flac|*.mp3) echo \"$a\" >> \""
            + log +
            "\";;\n"
            "  esac\n"
            "done\n"
            "echo \"converted\" > \"${@: -1}\"\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", ffmpeg, burn);
        backend.setDevice(device);
        backend.setAlbumFolder(album);
        backend.moveBurnTrack(0, 1);       // swap the two tracks
        backend.startBurn();
        QTRY_COMPARE(backend.status(), QString("done"));

        QFile logFile(log);
        QVERIFY(logFile.open(QIODevice::ReadOnly));
        QStringList lines;
        for (const QString &line : QString::fromUtf8(logFile.readAll()).split('\n')) {
            if (!line.trimmed().isEmpty())
                lines << line.trimmed();
        }
        QCOMPARE(lines.size(), 2);
        QCOMPARE(lines.at(0), album + "/track-02.mp3");
        QCOMPARE(lines.at(1), album + "/track-01.flac");
    }

    void durationForReportsPerTrackDurations() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");
        const QString ffprobe = writeFake(dir.path(), "ffprobe",
            "file=\"${@: -1}\"\n"
            "case \"$file\" in\n"
            "  *track-01*) printf 'duration=100.5\\n';;\n"
            "  *track-02*) printf 'duration=250.5\\n';;\n"
            "  *) printf 'duration=50.0\\n';;\n"
            "esac\n"
            "exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", ffprobe);
        backend.setAlbumFolder(album);
        QTRY_COMPARE(backend.albumDuration(), 351.0);
        QCOMPARE(backend.durationFor(album + "/track-01.flac"), 100.5);
        QCOMPARE(backend.durationFor(album + "/track-02.mp3"), 250.5);
        QCOMPARE(backend.durationFor(album + "/missing.flac"), -1.0);
    }

    void burnOrderIsNaturalEvenAfterAnAlbumChange() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        QDir().mkpath(music + "/First");
        write(music + "/First/track-01.flac", "x");
        write(music + "/First/track-02.flac", "x");
        QDir().mkpath(music + "/Second");
        write(music + "/Second/track-10.flac", "x");

        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(music + "/First");
        backend.moveBurnTrack(0, 1);
        backend.setAlbumFolder(music + "/Second");
        QCOMPARE(backend.burnOrder(), (QStringList{music + "/Second/track-10.flac"}));
    }

    void burnOrderSurvivesStartBurnFailure() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");
        write(album + "/track-02.mp3", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);
        // Probe never runs (no ffprobe); the user's order must still be what startBurn validates.
        backend.moveBurnTrack(0, 1);
        QCOMPARE(backend.burnOrder(), (QStringList{album + "/track-02.mp3", album + "/track-01.flac"}));
        backend.startBurn();
        QCOMPARE(backend.status(), QString("error"));   // no CD drive
        QCOMPARE(backend.statusText(), QString("No CD drive found — connect one"));
        QCOMPARE(backend.burnOrder(), (QStringList{album + "/track-02.mp3", album + "/track-01.flac"}));
    }

    void updateVersionComparison() {
        QVERIFY(Backend::isNewerVersion(QStringLiteral("0.2.0"), QStringLiteral("0.1.0")));
        QVERIFY(Backend::isNewerVersion(QStringLiteral("v0.2.0"), QStringLiteral("0.1.0")));
        QVERIFY(Backend::isNewerVersion(QStringLiteral("0.1.1"), QStringLiteral("0.1.0")));
        QVERIFY(Backend::isNewerVersion(QStringLiteral("0.2.0"), QStringLiteral("0.1.9")));
        QVERIFY(!Backend::isNewerVersion(QStringLiteral("0.1.0"), QStringLiteral("0.1.0")));
        QVERIFY(!Backend::isNewerVersion(QStringLiteral("v0.1.0"), QStringLiteral("0.1.0")));
        QVERIFY(!Backend::isNewerVersion(QStringLiteral("0.1.0"), QStringLiteral("0.2.0")));
        QVERIFY(!Backend::isNewerVersion(QStringLiteral("garbage"), QStringLiteral("0.1.0")));
        QVERIFY(!Backend::isNewerVersion(QStringLiteral("0.2.0"), QString()));
    }

    void parsesLatestReleaseJson() {
        QString tag;
        QVERIFY(Backend::latestReleaseInfo(
            QStringLiteral("{\"tag_name\": \"v0.2.0\", \"html_url\": \"https://example.com/rel\"}"), tag));
        QCOMPARE(tag, QString("v0.2.0"));

        QVERIFY(Backend::latestReleaseInfo(
            QStringLiteral("{\"tag_name\": \"v0.2.0\"}"), tag));
        QCOMPARE(tag, QString("v0.2.0"));

        // No tag: nothing to act on.
        QVERIFY(!Backend::latestReleaseInfo(
            QStringLiteral("{\"html_url\": \"https://example.com/rel\"}"), tag));
        QVERIFY(!Backend::latestReleaseInfo(
            QStringLiteral("not json"), tag));
    }

    void updateFailsWhenTheSourceFolderIsMissing() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setSourceDir(dir.path() + "/nonexistent");

        backend.startUpdate();
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("nonexistent")));
        QVERIFY(backend.statusText().contains(QStringLiteral("not found")));
    }

    void updateRunsTheUpdateScriptAndReportsDone() {
        QTemporaryDir dir;
        const QString source = dir.path() + "/source";
        QVERIFY(QDir().mkpath(source + "/bin"));
        const QString script = source + "/bin/update";
        QVERIFY(write(script, ("#!/bin/bash\necho 'pull ok'\ntouch '" + source + "/ran'\nexit 0\n").toUtf8()));
        QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setSourceDir(source);

        bool finished = false;
        bool succeeded = false;
        QObject::connect(&backend, &Backend::updateFinished, [&](bool success) {
            finished = true;
            succeeded = success;
        });

        backend.startUpdate();
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(finished);
        QVERIFY(succeeded);
        QVERIFY(QFile::exists(source + "/ran"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Updated")));
    }

    void updateReportsTheFailureReason() {
        QTemporaryDir dir;
        const QString source = dir.path() + "/source";
        QVERIFY(QDir().mkpath(source + "/bin"));
        const QString script = source + "/bin/update";
        QVERIFY(write(script, QByteArray("#!/bin/bash\nprintf 'merge conflict: git pull failed\n'\nexit 1\n")));
        QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setSourceDir(source);

        bool finished = false;
        bool succeeded = false;
        QObject::connect(&backend, &Backend::updateFinished, [&](bool success) {
            finished = true;
            succeeded = success;
        });

        backend.startUpdate();
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(finished);
        QVERIFY(!succeeded);
        QVERIFY(backend.statusText().contains(QStringLiteral("merge conflict")));
    }

    void ripRequiresAScan() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path(), "cdparanoia", "ffmpeg", "wodim");
        backend.setDevice("/dev/fake");
        backend.startRip();
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Scan the CD first")));
    }

    void cancelStopsRipping() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 0 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 0 [04:19.72] OK no 1\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, "wodim");
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        backend.setAlbumName("Test Album");
        backend.startRip();
        QCOMPARE(backend.status(), QString("ripping"));
        backend.cancelJob();
        QCOMPARE(backend.status(), QString("idle"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Cancelled")));
    }

    void scanCapturesSectorsOffsetsAndTotal() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 21460 [04:31.72] 32 [00:00.00] OK no 17\n 2. 39867 [08:19.02] 21492 [04:31.72] OK no 16\nTOTAL 342190 [76:02.40]\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, "ffmpeg", "wodim");
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));
        QCOMPARE(backend.tracks().size(), 2);
        QCOMPARE(backend.tracks().at(0).toMap().value("offset").toInt(), 32);
        QCOMPARE(backend.tracks().at(1).toMap().value("offset").toInt(), 21492);
        QCOMPARE(backend.tocString(), QStringLiteral("1+2+342190+32+21492"));
    }

    void albumFolderAndTrackFilenamesArePure() {
        QCOMPARE(Backend::albumFolderPath("/music", "Bee Gees", "Saturday Night Fever"),
                 QStringLiteral("/music/Bee Gees/Saturday Night Fever"));
        QCOMPARE(Backend::albumFolderPath("/music", "", "Plain Album"),
                 QStringLiteral("/music/Plain Album"));
        QCOMPARE(Backend::albumFolderPath("", "Artist", "Album"),
                 QStringLiteral("Artist/Album"));
        QCOMPARE(Backend::trackFileName(0, "Stayin' Alive", "flac"),
                 QStringLiteral("track-01 - Stayin' Alive.flac"));
        QCOMPARE(Backend::trackFileName(3, "Led Zeppelin / \"Light\"", "mp3"),
                 QStringLiteral("track-04 - Led Zeppelin - \"Light\".mp3"));
        QCOMPARE(Backend::trackFileName(0, "", "flac"),
                 QStringLiteral("track-01.flac"));
    }

    void ripSavesUnderArtistAlbumWithTrackTitleNames() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 32 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 21429 [04:19.72] OK no 1\nTOTAL 41096 [08:36.40]\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n"
            "out=\"$5\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"track $4\" > \"$out\"\n");
        const QString ffmpeg = writeFake(dir.path(), "ffmpeg",
            "out=\"${@: -1}\"; echo \"encoded\" > \"$out\"; exit 0\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, ffmpeg, "wodim");
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));

        backend.useMetadata("Bee Gees", QStringList{"Stayin' Alive", "How Deep Is Your Love"});
        backend.setAlbumName("Saturday Night Fever");
        backend.startRip();
        QTRY_COMPARE(backend.status(), QString("done"));

        const QString folder = dir.path() + "/Music/Bee Gees/Saturday Night Fever";
        QCOMPARE(backend.lastFolder(), folder);
        QCOMPARE(QDir(folder).entryList({"track-*.flac"}),
                 (QStringList{"track-01 - Stayin' Alive.flac", "track-02 - How Deep Is Your Love.flac"}));
    }

    void ripRefusesOverwriteUnderArtistAlbum() {
        QTemporaryDir dir;
        const QString toc = dir.path() + "/toc.txt";
        write(toc, " 1. 19497 [04:19.72] 32 [00:00.00] OK no 2\n 2. 20569 [05:16.42] 21429 [04:19.72] OK no 1\nTOTAL 41096 [08:36.40]\n");
        const QString ripping = writeFake(dir.path(), "cdparanoia",
            "if [ \"$1\" = \"-Q\" ]; then cat \"" + toc + "\"; exit 0; fi\n");

        Backend backend(nullptr, dir.path() + "/Music", ripping, "ffmpeg", "wodim");
        backend.setDevice("/dev/fake");
        backend.scan();
        QTRY_COMPARE(backend.status(), QString("scanned"));

        backend.useMetadata("Bee Gees", QStringList{"Stayin' Alive", "How Deep Is Your Love"});
        backend.setAlbumName("Saturday Night Fever");

        const QString existing = dir.path() + "/Music/Bee Gees/Saturday Night Fever";
        QVERIFY(QDir().mkpath(existing));
        write(existing + "/old.flac", "x");

        backend.startRip();
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("already exists")));
    }

    void playerTracksMirrorTheAlbumContents() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-02.flac", "x");
        write(album + "/track-01.flac", "x");
        write(album + "/notes.txt", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);
        QCOMPARE(backend.playerTracks().size(), 2);
        QCOMPARE(backend.playerTracks().at(0), album + "/track-01.flac");
        QCOMPARE(backend.playerTracks().at(1), album + "/track-02.flac");
    }

    void playerStartsStoppedWithFullVolumeAndNoErrors() {
        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.playerState(), QStringLiteral("stopped"));
        QCOMPARE(backend.playerIndex(), -1);
        QCOMPARE(backend.playerVolume(), 1.0);
        QCOMPARE(backend.playerDuration(), 0.0);
        QVERIFY(!backend.playerMuted());
        QVERIFY(!backend.playerShuffle());
        QCOMPARE(backend.playerRepeat(), QStringLiteral("off"));
        QVERIFY(backend.playerError().isEmpty());
        QVERIFY(backend.playerTracks().isEmpty());
    }

    void playerTrackListResetsWhenTheFolderChanges() {
        QTemporaryDir dir;
        const QString albumA = dir.path() + "/Music" + QLatin1Char('/') + "Album A";
        const QString albumB = dir.path() + "/Music" + QLatin1Char('/') + "Album B";
        QDir().mkpath(albumA);
        QDir().mkpath(albumB);
        write(albumA + "/track-01.flac", "x");
        write(albumB + "/track-01.flac", "x");
        write(albumB + "/track-02.mp3", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(albumA);
        QCOMPARE(backend.playerTracks().size(), 1);
        backend.setAlbumFolder(albumB);
        QCOMPARE(backend.playerTracks().size(), 2);
        QCOMPARE(backend.playerIndex(), -1);
        backend.setAlbumFolder(QString());
        QVERIFY(backend.playerTracks().isEmpty());
        QCOMPARE(backend.playerIndex(), -1);
    }

    void playerControlsAreToggledAndReset() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.flac", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);

        backend.setPlayerVolume(0.5);
        QCOMPARE(backend.playerVolume(), 0.5);

        backend.togglePlayerShuffle();
        QVERIFY(backend.playerShuffle());
        backend.togglePlayerShuffle();
        QVERIFY(!backend.playerShuffle());

        backend.cyclePlayerRepeat();
        QCOMPARE(backend.playerRepeat(), QStringLiteral("all"));
        backend.cyclePlayerRepeat();
        QCOMPARE(backend.playerRepeat(), QStringLiteral("one"));
        backend.cyclePlayerRepeat();
        QCOMPARE(backend.playerRepeat(), QStringLiteral("off"));

        backend.togglePlayerMute();
        QVERIFY(backend.playerMuted());
        backend.togglePlayerMute();
        QVERIFY(!backend.playerMuted());
    }

    QByteArray mp3WithTit2(const QByteArray &title) {
        QByteArray content = QByteArray("");
        content += char(2);
        content += title; // UTF-8 encoding byte + title
        QByteArray frame = QByteArray("TIT2");
        frame += synchSafeSize(content.size());
        frame += char(0);
        frame += char(0); // flags: none
        frame += content;
        QByteArray tag = QByteArray("ID3");
        tag += char(4);
        tag += char(0);
        tag += char(0);
        tag += synchSafeSize(frame.size());
        tag += frame;
        return tag;
    }

    QByteArray flacWithTitle(const QString &title) {
        QByteArray metadata = QByteArray();
        metadata += char(1);
        metadata += char(0);
        metadata += char(0);
        metadata += char(0); // one comment (LE u32)
        const QString comment = QStringLiteral("TITLE=%1").arg(title);
        const int len = comment.size();
        metadata += char(len & 0xFF);
        metadata += char((len >> 8) & 0xFF);
        metadata += char((len >> 16) & 0xFF);
        metadata += char((len >> 24) & 0xFF);
        metadata += comment.toUtf8();
        QByteArray flac = QByteArray("fLaC");
        flac += char((4 << 1) | 0x01);
        flac += char((metadata.size() >> 16) & 0xFF);
        flac += char((metadata.size() >> 8) & 0xFF);
        flac += char(metadata.size() & 0xFF);
        flac += metadata;
        return flac;
    }

    void trackArtworkReadsApicFrame() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.mp3";
        const QByteArray picture("fakepng");
        QVERIFY(write(path, mp3WithApic(picture)));

        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        const QString url = backend.embeddedArtwork(path);
        QVERIFY(url.startsWith(QStringLiteral("data:image/png;base64,")));
        QCOMPARE(QByteArray::fromBase64(url.mid(url.indexOf(',') + 1).toUtf8()), picture);
    }

    void trackArtworkReadsFlacMetadataBlockPicture() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.flac";

        // FLAC picture block: big-endian width/height/depth/colors, then
        // MIME length + MIME, then description length + description, then
        // picture data length + data.
        QByteArray block = QByteArray();
        auto be32 = [&block](quint32 v) {
            block += char((v >> 24) & 0xFF);
            block += char((v >> 16) & 0xFF);
            block += char((v >> 8) & 0xFF);
            block += char(v & 0xFF);
        };
        be32(64);
        be32(64);
        be32(24);
        be32(0);
        const QByteArray mime = QByteArray("image/png");
        be32(mime.size());
        block += mime;
        const QByteArray desc = QByteArray("Cover (front)");
        be32(desc.size());
        block += desc;
        const QByteArray picture = QByteArray("fakepng");
        be32(picture.size());
        block += picture;

        const QString comment = QStringLiteral("METADATA_BLOCK_PICTURE=%1")
                                   .arg(QString(block.toBase64()));

        QByteArray metadata = QByteArray();
        metadata += char(1);
        metadata += char(0);
        metadata += char(0);
        metadata += char(0); // one comment (LE u32)
        const int len = comment.size();
        metadata += char(len & 0xFF);
        metadata += char((len >> 8) & 0xFF);
        metadata += char((len >> 16) & 0xFF);
        metadata += char((len >> 24) & 0xFF);
        metadata += comment.toUtf8();

        QByteArray flac = QByteArray("fLaC");
        flac += char((4 << 1) | 0x01); // Vorbis comment block, last one
        flac += char((metadata.size() >> 16) & 0xFF);
        flac += char((metadata.size() >> 8) & 0xFF);
        flac += char(metadata.size() & 0xFF);
        flac += metadata;
        QVERIFY(write(path, flac));

        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        const QString url = backend.embeddedArtwork(path);
        QVERIFY(url.startsWith(QStringLiteral("data:image/png;base64,")));
        QCOMPARE(QByteArray::fromBase64(url.mid(url.indexOf(',') + 1).toUtf8()),
                 QByteArray("fakepng"));
    }

    void trackTitleReadsMp3Title() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.mp3";
        QVERIFY(write(path, mp3WithTit2(QByteArray("My Great Title"))));

        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.trackTitle(path), QStringLiteral("My Great Title"));
    }

    void trackTitleReadsFlacTitle() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.flac";
        QVERIFY(write(path, flacWithTitle(QStringLiteral("My FLAC Title"))));

        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.trackTitle(path), QStringLiteral("My FLAC Title"));
    }

    void trackTitleReadsUtf16EncodedAsciiContent() {
        // ffmpeg writes TIT2 frames with a UTF-16BE encoding byte but plain
        // ASCII content — the parser must not decode it as UTF-16.
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.mp3";
        QByteArray content = QByteArray(1, char(3));
        content += QByteArray("Great Title");
        content += char(0);
        QByteArray frame = QByteArray("TIT2");
        frame += synchSafeSize(content.size());
        frame += char(0);
        frame += char(0);
        frame += content;
        QByteArray tag = QByteArray("ID3");
        tag += char(4);
        tag += char(0);
        tag += char(0);
        tag += synchSafeSize(frame.size());
        tag += frame;
        QVERIFY(write(path, tag));

        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.trackTitle(path), QStringLiteral("Great Title"));
    }

    void playerTrackTitlesAreReportedForTheAlbum() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        write(album + "/track-01.mp3", mp3WithTit2(QByteArray("First Track")));
        write(album + "/track-02.flac", flacWithTitle(QStringLiteral("Second Track")));
        write(album + "/track-03.flac", "x");

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);
        QCOMPARE(backend.playerTrackTitles(),
                 (QStringList{QStringLiteral("First Track"), QStringLiteral("Second Track"), QString()}));
    }

    void trackTitleIsEmptyWithoutTags() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.mp3";
        QVERIFY(write(path, QByteArray("x")));

        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        QVERIFY(backend.trackTitle(path).isEmpty());
    }

    void trackArtworkIsEmptyWithoutPicture() {
        QTemporaryDir dir;
        const QString path = dir.path() + "/track.mp3";
        QVERIFY(write(path, QByteArray("no art here")));
        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        QVERIFY(backend.embeddedArtwork(path).isEmpty());
    }

    void playerLoadsArtworkWhenTheTrackIsSelected() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        const QString path = album + "/track.mp3";
        QVERIFY(write(path, mp3WithApic(QByteArray("fakepng"))));

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        backend.setAlbumFolder(album);
        QVERIFY(backend.playerArtwork().isEmpty());
        backend.goToTrack(0);
        QVERIFY(backend.playerArtwork().startsWith(QStringLiteral("data:image/png;base64,")));
        backend.setAlbumFolder(QString());
        QVERIFY(backend.playerArtwork().isEmpty());
    }

    void releaseSearchUrlBuildsTheAlbumQuery() {
        const QString url = Backend::releaseSearchUrl(QStringLiteral("Test Album"));
        QVERIFY(url.startsWith(QStringLiteral("https://musicbrainz.org/ws/2/release?")));
        QVERIFY(url.contains(QStringLiteral("fmt=json")));
        QVERIFY(url.contains(QStringLiteral("inc=media")));
        QVERIFY(url.contains(QStringLiteral("query=release:")));
        QVERIFY(url.contains(QStringLiteral("Test")));
    }

    void findReleaseMbidSelectsMediaMatchingTrackCount() {
        const QString json = QStringLiteral(
            "{\"releases\":["
            "{\"id\":\"first-mbid\",\"media\":[{\"format\":\"CD\",\"track-count\":2}]},"
            "{\"id\":\"second-mbid\",\"media\":[{\"format\":\"CD\",\"track-count\":3}]}"
            "]}");
        const QString mbid = Backend::findReleaseMbid(json, 3);
        QCOMPARE(mbid, QString("second-mbid"));
    }

    void findReleaseMbidFallsBackToTheFirstRelease() {
        const QString json = QStringLiteral(
            "{\"releases\":["
            "{\"id\":\"first-mbid\",\"media\":[{\"format\":\"CD\",\"track-count\":2}]}"
            "]}");
        const QString mbid = Backend::findReleaseMbid(json, 3);
        QCOMPARE(mbid, QString("first-mbid"));
    }

    void findReleaseMbidReturnsEmptyOnGarbageOrNoReleases() {
        QCOMPARE(Backend::findReleaseMbid(QStringLiteral("not json"), 2), QString());
        QCOMPARE(Backend::findReleaseMbid(QStringLiteral("{\"releases\":[]}"), 2), QString());
    }

    void releaseLookupUrlBuildsTheReleaseQuery() {
        const QString url = Backend::releaseLookupUrl(QStringLiteral("76df3287-6cda-33eb-8e9a-044b5e15ffdd"));
        QVERIFY(url.contains(QStringLiteral("https://musicbrainz.org/ws/2/release/76df3287-6cda-33eb-8e9a-044b5e15ffdd")));
        QVERIFY(url.contains(QStringLiteral("inc=recordings")));
        QVERIFY(url.contains(QStringLiteral("fmt=json")));
    }

    void releaseTrackTitlesFlattensMediaTracks() {
        const QString json = QStringLiteral(
            "{\"media\":["
            "{\"format\":\"CD\",\"disc-count\":1,\"track-count\":3,\"tracks\":[{\"title\":\"A\"},{\"title\":\"B\"},{\"title\":\"C\"}]},"
            "{\"format\":\"CD\",\"disc-count\":1,\"track-count\":2,\"tracks\":[{\"title\":\"D\"},{\"title\":\"E\"}]}"
            "]}");
        const QStringList titles = Backend::releaseTrackTitles(json, 4);
        QCOMPARE(titles, (QStringList{QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C"), QStringLiteral("D")}));
    }

    void releaseTrackTitlesPadsMissingTracks() {
        const QString json = QStringLiteral(
            "{\"media\":[{\"format\":\"CD\",\"track-count\":2,\"tracks\":[{\"title\":\"Only\"}]}]}");
        const QStringList titles = Backend::releaseTrackTitles(json, 3);
        QCOMPARE(titles.size(), 3);
        QCOMPARE(titles.at(0), QString("Only"));
        QCOMPARE(titles.at(1), QString());
        QCOMPARE(titles.at(2), QString());
    }

    void releaseTrackTitlesReturnsEmptyForGarbageOrEmpty() {
        const QStringList titles = Backend::releaseTrackTitles(QStringLiteral("not json"), 2);
        QCOMPARE(titles.size(), 2);
        QCOMPARE(titles.at(0), QString());
        QCOMPARE(Backend::releaseTrackTitles(QStringLiteral("{\"releases\":[]}"), 1), (QStringList{QString()}));
    }

    void pickFrontThumbnailPrefersTheFrontImageAnd500Thumb() {
        const QString json = QStringLiteral(
            "{\"images\":["
            "{\"front\":false,\"image\":\"http://example.com/back.jpg\",\"thumbnails\":{\"500\":\"http://example.com/back-500.jpg\"}},"
            "{\"front\":true,\"image\":\"http://example.com/front.jpg\",\"thumbnails\":{\"500\":\"http://example.com/front-500.jpg\"}}"
            "]}");
        QCOMPARE(Backend::pickFrontThumbnailUrl(json), QString("http://example.com/front-500.jpg"));

        // No front flag: fall back to the first image and its image URL.
        const QString json2 = QStringLiteral(
            "{\"images\":[{\"front\":false,\"image\":\"http://example.com/img.jpg\"}]}");
        QCOMPARE(Backend::pickFrontThumbnailUrl(json2), QString("http://example.com/img.jpg"));

        QCOMPARE(Backend::pickFrontThumbnailUrl(QStringLiteral("not json")), QString());
    }

    void imageDataUrlDetectsMimeFromMagicBytes() {
        QVERIFY(Backend::imageDataUrl(QByteArray::fromHex("89504E470D0A1A0A"))
                    .startsWith(QStringLiteral("data:image/png;base64,")));
        QVERIFY(Backend::imageDataUrl(QByteArray::fromHex("FFD8FF"))
                    .startsWith(QStringLiteral("data:image/jpeg;base64,")));
        QVERIFY(Backend::imageDataUrl(QByteArray("GIF87a"))
                    .startsWith(QStringLiteral("data:image/gif;base64,")));
        QVERIFY(Backend::imageDataUrl(QByteArray("RIFFxxxxWEBP"))
                    .startsWith(QStringLiteral("data:image/webp;base64,")));
        QVERIFY(Backend::imageDataUrl(QByteArray("???"))
                    .startsWith(QStringLiteral("data:image/jpeg;base64,")));
        QVERIFY(Backend::imageDataUrl(QByteArray()).isEmpty());
    }

    void playerCoverFetchStatesStartIdleAndClearOnAlbumChange() {
        QTemporaryDir dir;
        const QString album = dir.path() + "/Music" + QLatin1Char('/') + "Test Album";
        QDir().mkpath(album);
        QVERIFY(write(album + "/track-01.mp3", QByteArray("x")));

        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.playerCoverState(), QString("idle"));
        QCOMPARE(backend.playerLookupTitles(), QStringList());

        backend.setAlbumFolder(album);
        QCOMPARE(backend.playerCoverState(), QString("idle"));
        QCOMPARE(backend.playerLookupTitles(), QStringList());

        backend.setAlbumFolder(QString());
        QCOMPARE(backend.playerCoverState(), QString("idle"));
        QCOMPARE(backend.playerLookupTitles(), QStringList());
    }

    void fetchPlayerCoverIsANoOpWithoutAnAlbum() {
        Backend backend(nullptr, QString(), "cdparanoia", "ffmpeg", "wodim");
        backend.fetchPlayerCover(); // must not touch the network
        QCOMPARE(backend.playerCoverState(), QString("idle"));
    }

    void parseSearchResultsReadsYtDlpEntries() {
        const QByteArray json = R"({"entries":[
            {"id":"abc","title":"Song A","channel":"Channel A","duration":210},
            {"id":"def","title":"Song B","uploader":"Uploader B"},
            {"id":"ghi","title":"Song C","channel":"","uploader":"Fallback"},
            {"title":"No id"}
        ]})";
        const QList<QVariant> results = Backend::parseSearchResults(json);
        QCOMPARE(results.size(), 3);
        const QVariantMap first = results.at(0).toMap();
        QCOMPARE(first.value("id").toString(), QString("abc"));
        QCOMPARE(first.value("title").toString(), QString("Song A"));
        QCOMPARE(first.value("channel").toString(), QString("Channel A"));
        QCOMPARE(first.value("duration").toDouble(), 210.0);
        const QVariantMap second = results.at(1).toMap();
        QCOMPARE(second.value("channel").toString(), QString("Uploader B"));
        QCOMPARE(second.value("duration").toDouble(), 0.0);
        QCOMPARE(results.at(2).toMap().value("channel").toString(), QString("Fallback"));

        // Noise before the JSON object (e.g. a warning in the merged output) is ignored.
        QCOMPARE(Backend::parseSearchResults("WARNING: something\n" + json).size(), 3);
        QCOMPARE(Backend::parseSearchResults(QByteArray("not json")).size(), 0);
        QCOMPARE(Backend::parseSearchResults(QByteArray()).size(), 0);
    }

    void downloadFilePathSanitizesChannelAndTitle() {
        QCOMPARE(Backend::downloadFilePath("/music", "Test Channel", "Test Song"),
                 QStringLiteral("/music/Test Channel/Test Song.mp3"));
        QCOMPARE(Backend::downloadFilePath("/music", "", "Song"),
                 QStringLiteral("/music/YouTube/Song.mp3"));
        QCOMPARE(Backend::downloadFilePath("/music", "AC/DC", "Back: In/Black?"),
                 QStringLiteral("/music/AC-DC/Back- In-Black-.mp3"));
        QCOMPARE(Backend::downloadFilePath("", "Channel", "Song"),
                 QStringLiteral("Channel/Song.mp3"));
        QCOMPARE(Backend::downloadFilePath("/music", "Channel", ""),
                 QStringLiteral("/music/Channel/download.mp3"));
        // A very long title is trimmed so the file name stays usable.
        QCOMPARE(Backend::downloadFilePath("/music", "Channel", QString(200, 'x')).size(),
                 QStringLiteral("/music/Channel/").size() + 120 + 4);
    }

    void downloadBitrateDefaultsTo320AndRejectsUnknown() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path(), "cdparanoia", "ffmpeg", "wodim");
        QCOMPARE(backend.downloadBitrate(), QString("320"));
        backend.setDownloadBitrate("192");
        QCOMPARE(backend.downloadBitrate(), QString("192"));
        backend.setDownloadBitrate("256");
        QCOMPARE(backend.downloadBitrate(), QString("256"));
        backend.setDownloadBitrate("128");
        QCOMPARE(backend.downloadBitrate(), QString("128"));
        backend.setDownloadBitrate("999");
        QCOMPARE(backend.downloadBitrate(), QString("128"));
        backend.setDownloadBitrate("high");
        QCOMPARE(backend.downloadBitrate(), QString("128"));
    }

    void searchYoutubeRequiresAQuery() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path(), "cdparanoia", "ffmpeg", "wodim");
        backend.searchYoutube("   ");
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Enter a song or artist")));
    }

    void searchYoutubeReportsMissingYtDlp() {
        QTemporaryDir dir;
        Backend backend(nullptr, dir.path(), "cdparanoia", "ffmpeg", "wodim", "ffprobe",
                        dir.path() + "/no-yt-dlp");
        backend.searchYoutube("test");
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("yt-dlp is not installed")));
    }

    void searchYoutubeListsResults() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[
            {"id":"abc123","title":"Test Song","channel":"Test Channel","duration":210},
            {"id":"def456","title":"Second Song","uploader":"Other Uploader","duration":95}
        ]})");
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = writeFake(dir.path(), "yt-dlp",
            "printf '%s\\n' \"$@\" >> \"" + log + "\"\n"
            "cat \"" + json + "\"\n");
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.searchYoutube("daft punk");
        QTRY_COMPARE(backend.status(), QString("results"));
        QCOMPARE(backend.searchResults().size(), 2);
        QCOMPARE(backend.searchResults().at(0).toMap().value("title").toString(), QString("Test Song"));
        QVERIFY(backend.statusText().contains(QStringLiteral("2 results")));
        const QString args = readFile(log);
        QVERIFY(args.contains("--flat-playlist"));
        QVERIFY(args.contains("--dump-single-json"));
        QVERIFY(args.contains("ytsearch10:daft punk lyric"));
    }

    void searchYoutubeReportsNoResults() {
        QTemporaryDir dir;
        const QString ytDlp = writeFake(dir.path(), "yt-dlp", "echo '{\"entries\":[]}'\n");
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);
        backend.searchYoutube("nothing at all");
        QTRY_COMPARE(backend.status(), QString("results"));
        QVERIFY(backend.searchResults().isEmpty());
        QVERIFY(backend.statusText().contains(QStringLiteral("No results")));
    }

    void searchYoutubeReportsTheError() {
        QTemporaryDir dir;
        const QString ytDlp = writeFake(dir.path(), "yt-dlp",
            "echo 'ERROR: Unable to download webpage' >&2\nexit 1\n");
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);
        backend.searchYoutube("test");
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Search failed")));
        QVERIFY(backend.statusText().contains(QStringLiteral("Unable to download webpage")));
    }

    // A fake yt-dlp that answers a search from search.json and, for a
    // download, prints progress and writes an mp3 into the -o directory.
    static QString fakeYtDlpWithDownload(const QString &dir, const QString &searchJson, const QString &log,
                                         const QString &downloadBody) {
        return writeFake(dir, "yt-dlp",
            "printf '%s\\n' \"$@\" >> \"" + log + "\"\n"
            "case \"$*\" in\n"
            "  *ytsearch10:*) cat \"" + searchJson + "\"; exit 0 ;;\n"
            "esac\n"
            + downloadBody);
    }

    static const char *downloadOkBody() {
        return
            "out=\"\"\n"
            "prev=\"\"\n"
            "for arg in \"$@\"; do\n"
            "  if [ \"$prev\" = \"-o\" ]; then out=\"$arg\"; fi\n"
            "  prev=\"$arg\"\n"
            "done\n"
            "url=\"${@: -1}\"\n"
            "id=\"${url##*=}\"\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"PCT= 50.0%\"\n"
            "echo \"PCT=100.0%\"\n"
            "echo \"[ExtractAudio] Destination: $dir/$id.mp3\"\n"
            "echo mp3 > \"$dir/$id.mp3\"\n"
            "exit 0\n";
    }

    void downloadSavesMp3UnderChannelWithChosenBitrate() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[
            {"id":"abc123","title":"Test Song","channel":"Test Channel","duration":210},
            {"id":"def456","title":"Second Song","uploader":"Other Uploader","duration":95}
        ]})");
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpWithDownload(dir.path(), json, log, downloadOkBody());
        const QString music = dir.path() + "/Music";
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.searchYoutube("songs");
        QTRY_COMPARE(backend.status(), QString("results"));
        QCOMPARE(backend.searchResults().size(), 2);

        backend.setDownloadBitrate("192");
        backend.downloadSearchResult(0);
        QTRY_COMPARE(backend.status(), QString("done"));
        QCOMPARE(backend.progress(), 1.0);
        QVERIFY(backend.statusText().contains(QStringLiteral("Saved in")));
        QCOMPARE(backend.lastFolder(), music + "/Test Channel");
        const QString saved = music + "/Test Channel/Test Song.mp3";
        QVERIFY(QFile::exists(saved));
        QCOMPARE(readFile(saved).trimmed(), QString("mp3"));

        const QString args = readFile(log);
        QVERIFY(args.contains("--audio-format\nmp3"));
        QVERIFY(args.contains("--audio-quality\n192K"));
        QVERIFY(args.contains("--embed-metadata"));
        QVERIFY(args.contains("--embed-thumbnail"));
        QVERIFY(args.contains("--no-playlist"));
        QVERIFY(args.contains("https://www.youtube.com/watch?v=abc123"));
        // Temp files are cleaned up, and nothing from a download leaks into the library.
        QVERIFY(!QDir(music + "/Test Channel").entryList({"*.part", "*.webm", "*.webp"}, QDir::Files).size());

        // Another bitrate choice and the uploader fallback folder for the second result.
        backend.setDownloadBitrate("320");
        backend.downloadSearchResult(1);
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(QFile::exists(music + "/Other Uploader/Second Song.mp3"));
        QVERIFY(readFile(log).contains("--audio-quality\n320K"));
    }

    void downloadDoesNotOverwriteAnExistingFile() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[{"id":"abc123","title":"Test Song","channel":"Test Channel","duration":210}]})");
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpWithDownload(dir.path(), json, log, downloadOkBody());
        const QString music = dir.path() + "/Music";
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.searchYoutube("songs");
        QTRY_COMPARE(backend.status(), QString("results"));
        backend.downloadSearchResult(0);
        QTRY_COMPARE(backend.status(), QString("done"));
        backend.downloadSearchResult(0);
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(QFile::exists(music + "/Test Channel/Test Song.mp3"));
        QVERIFY(QFile::exists(music + "/Test Channel/Test Song (2).mp3"));
    }

    void downloadReportsTheYtDlpError() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[{"id":"abc123","title":"Test Song","channel":"Test Channel","duration":210}]})");
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpWithDownload(dir.path(), json, log,
            "echo 'ERROR: [youtube] abc123: Video unavailable' >&2\nexit 1\n");
        const QString music = dir.path() + "/Music";
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.searchYoutube("songs");
        QTRY_COMPARE(backend.status(), QString("results"));
        backend.downloadSearchResult(0);
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Download failed")));
        QVERIFY(backend.statusText().contains(QStringLiteral("Video unavailable")));
        QVERIFY(!QFile::exists(music + "/Test Channel/Test Song.mp3"));
    }

    void downloadFailsWithoutAnMp3() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[{"id":"abc123","title":"Test Song","channel":"Test Channel","duration":210}]})");
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpWithDownload(dir.path(), json, log, "exit 0\n");
        const QString music = dir.path() + "/Music";
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.searchYoutube("songs");
        QTRY_COMPARE(backend.status(), QString("results"));
        backend.downloadSearchResult(0);
        QTRY_COMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("no MP3")));
    }

    void cancelStopsADownload() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[{"id":"abc123","title":"Test Song","channel":"Test Channel","duration":210}]})");
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpWithDownload(dir.path(), json, log,
            "out=\"\"\n"
            "prev=\"\"\n"
            "for arg in \"$@\"; do\n"
            "  if [ \"$prev\" = \"-o\" ]; then out=\"$arg\"; fi\n"
            "  prev=\"$arg\"\n"
            "done\n"
            "dir=$(dirname \"$out\")\n"
            "mkdir -p \"$dir\"\n"
            "echo \"PCT= 50.0%\"\n"
            "sleep 5\n"
            "echo mp3 > \"$dir/abc123.mp3\"\n"
            "exit 0\n");
        const QString music = dir.path() + "/Music";
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);
        backend.searchYoutube("songs");
        QTRY_COMPARE(backend.status(), QString("results"));

        backend.downloadSearchResult(0);
        QTRY_COMPARE(backend.status(), QString("downloading"));
        QTRY_COMPARE(backend.progress(), 0.5);
        QVERIFY(backend.statusText().contains(QStringLiteral("50%")));
        backend.cancelJob();
        QCOMPARE(backend.status(), QString("idle"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Cancelled")));
        QCOMPARE(backend.progress(), 0.0);
        QVERIFY(!QFile::exists(music + "/Test Channel/Test Song.mp3"));
    }

    void parseSongListReadsOneSongPerLine() {
        const QString contents = QString(QChar(0xFEFF)) + QStringLiteral(
            "# road trip\r\n\r\n  Daft Punk - One More Time  \r\n# note\nQueen - Don't Stop Me Now\n\n");
        QCOMPARE(Backend::parseSongList(contents),
                 QStringList({"Daft Punk - One More Time", "Queen - Don't Stop Me Now"}));
        QVERIFY(Backend::parseSongList(QStringLiteral(" \n# only comments\n\n")).isEmpty());
    }

    void lyricSearchQueryAddsLyricUnlessAlreadyThere() {
        QCOMPARE(Backend::lyricSearchQuery("Daft Punk One More Time"),
                 QStringLiteral("Daft Punk One More Time lyric"));
        QCOMPARE(Backend::lyricSearchQuery("  queen lyrics  "), QStringLiteral("queen lyrics"));
        QCOMPARE(Backend::lyricSearchQuery("Song LYRIC video"), QStringLiteral("Song LYRIC video"));
        QCOMPARE(Backend::lyricSearchQuery("Song"), QStringLiteral("Song lyric"));
    }

    void pickLyricResultPrefersTitlesWithLyric() {
        const auto entry = [](const QString &title) {
            return QVariant(QVariantMap{{"id", "x"}, {"title", title}, {"channel", ""}, {"duration", 0.0}});
        };
        QCOMPARE(Backend::pickLyricResult({}), -1);
        QCOMPARE(Backend::pickLyricResult({entry("Song (Official Video)"), entry("Song (Lyrics)")}), 1);
        QCOMPARE(Backend::pickLyricResult({entry("Song (Official Video)"), entry("Song (Audio)")}), 0);
        QCOMPARE(Backend::pickLyricResult({entry("Song"), entry("Other (Lyrics)"), entry("Third (Lyrics)")}), 1);
    }

    void songListPrefersLyricResults() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        const QString listFile = dir.path() + "/Lyric Picks.txt";
        QVERIFY(write(listFile, "pick song\nplain song\n"));
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.downloadSongList(listFile);
        QTRY_COMPARE(backend.status(), QString("done"));
        const QString folder = music + "/Lyric Picks";
        QVERIFY(QFile::exists(folder + "/Pick Song (Lyrics).mp3"));
        QVERIFY(!QFile::exists(folder + "/Pick Song (Official Video).mp3"));
        // With no lyric title in the results, the top result is used.
        QVERIFY(QFile::exists(folder + "/Plain Song.mp3"));
        QVERIFY(!QFile::exists(folder + "/Other Song.mp3"));

        const QString args = readFile(log);
        QVERIFY(args.contains("ytsearch5:pick song lyric"));
        QVERIFY(args.contains("ytsearch5:plain song lyric"));
        QVERIFY(args.contains("https://www.youtube.com/watch?v=ly"));
        QVERIFY(!args.contains("https://www.youtube.com/watch?v=mv"));
        QVERIFY(args.contains("https://www.youtube.com/watch?v=plain"));
        QVERIFY(!args.contains("https://www.youtube.com/watch?v=other"));
    }

    void songListFolderIsNamedAfterTheTextFile() {
        QCOMPARE(Backend::songListFolder("/home/u/Music", "/tmp/Road Trip.txt"),
                 QStringLiteral("/home/u/Music/Road Trip"));
        QCOMPARE(Backend::songListFolder("/home/u/Music", "/tmp/a:b?.text"),
                 QStringLiteral("/home/u/Music/a-b-"));
        QCOMPARE(Backend::songListFolder("/home/u/Music", "/tmp/List"),
                 QStringLiteral("/home/u/Music/List"));
        QCOMPARE(Backend::songListFolder("/home/u/Music", ""),
                 QStringLiteral("/home/u/Music/Songs"));
        QCOMPARE(Backend::songListFolder("", "/tmp/List.txt"), QStringLiteral("List"));
    }

    // A fake yt-dlp for the text-file downloader: searches answer a few
    // known queries, downloads print progress and write an mp3 (or fail).
    static QString fakeYtDlpForSongList(const QString &dir, const QString &log) {
        const QStringList lines = {
            "printf '%s\\n' \"$@\" >> \"__LOG__\"",
            "mode=download",
            "for a in \"$@\"; do",
            "  if [ \"$a\" = \"--flat-playlist\" ]; then mode=search; fi",
            "done",
            "if [ \"$mode\" = \"search\" ]; then",
            "  query=\"\"",
            "  for a in \"$@\"; do",
            "    case \"$a\" in ytsearch*:*) query=\"${a#*:}\" ;; esac",
            "  done",
            "  case \"$query\" in",
            "    \"song one lyric\") printf '%s' '{\"entries\":[{\"id\":\"s1\",\"title\":\"Song One\",\"channel\":\"Channel One\",\"duration\":180}]}' ;;",
            "    \"song two lyric\") printf '%s' '{\"entries\":[{\"id\":\"s2\",\"title\":\"Song Two\",\"channel\":\"Channel Two\",\"duration\":200}]}' ;;",
            "    \"bad song lyric\") printf '%s' '{\"entries\":[{\"id\":\"bad\",\"title\":\"Bad Song\",\"channel\":\"C\",\"duration\":100}]}' ;;",
            "    \"slow song lyric\") printf '%s' '{\"entries\":[{\"id\":\"slow\",\"title\":\"Slow Song\",\"channel\":\"C\",\"duration\":100}]}' ;;",
            "    \"missing lyric\") printf '%s' '{\"entries\":[]}' ;;",
            "    \"broken lyric\") echo 'ERROR: broken search' >&2; exit 1 ;;",
            "    \"pick song lyric\") printf '%s' '{\"entries\":[{\"id\":\"mv\",\"title\":\"Pick Song (Official Video)\",\"channel\":\"VEVO\",\"duration\":400},{\"id\":\"ly\",\"title\":\"Pick Song (Lyrics)\",\"channel\":\"Lyrics Channel\",\"duration\":200}]}' ;;",
            "    \"plain song lyric\") printf '%s' '{\"entries\":[{\"id\":\"plain\",\"title\":\"Plain Song\",\"channel\":\"C\",\"duration\":150},{\"id\":\"other\",\"title\":\"Other Song\",\"channel\":\"C\",\"duration\":160}]}' ;;",
            "    *) printf '%s' '{\"entries\":[]}' ;;",
            "  esac",
            "  exit 0",
            "fi",
            "out=\"\"; prev=\"\"",
            "for arg in \"$@\"; do",
            "  if [ \"$prev\" = \"-o\" ]; then out=\"$arg\"; fi",
            "  prev=\"$arg\"",
            "done",
            "url=\"${@: -1}\"",
            "id=\"${url##*=}\"",
            "if [ \"$id\" = \"bad\" ]; then",
            "  echo \"ERROR: [youtube] bad: Video unavailable\" >&2",
            "  exit 1",
            "fi",
            "dir=$(dirname \"$out\")",
            "mkdir -p \"$dir\"",
            "if [ \"$id\" = \"slow\" ]; then",
            "  echo \"PCT= 50.0%\"",
            "  sleep 5",
            "  echo mp3 > \"$dir/$id.mp3\"",
            "  exit 0",
            "fi",
            "echo \"PCT= 50.0%\"",
            "echo \"PCT=100.0%\"",
            "echo \"[ExtractAudio] Destination: $dir/$id.mp3\"",
            "echo mp3 > \"$dir/$id.mp3\"",
            "exit 0",
        };
        return writeFake(dir, "yt-dlp", lines.join('\n').replace(QStringLiteral("__LOG__"), log) + "\n");
    }

    void songListDownloadsIntoAFolderNamedAfterTheFile() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        const QString listFile = dir.path() + "/Road Trip.txt";
        QVERIFY(write(listFile, "# trip\nsong one\n\nsong two\n"));
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);
        // A different rip output folder must not move the text file's folder.
        backend.setOutputFolder(dir.path() + "/Elsewhere");
        backend.setDownloadBitrate("256");

        backend.downloadSongList(listFile);
        QTRY_COMPARE(backend.status(), QString("done"));
        QCOMPARE(backend.progress(), 1.0);
        const QString folder = music + "/Road Trip";
        QCOMPARE(backend.lastFolder(), folder);
        QVERIFY(backend.statusText().contains(QStringLiteral("Saved 2 songs in")));
        QVERIFY(backend.statusText().contains(folder));
        QVERIFY(QFile::exists(folder + "/Song One.mp3"));
        QVERIFY(QFile::exists(folder + "/Song Two.mp3"));
        QCOMPARE(readFile(folder + "/Song One.mp3").trimmed(), QString("mp3"));
        QCOMPARE(readFile(folder + "/Song Two.mp3").trimmed(), QString("mp3"));
        QCOMPARE(QDir(folder).entryList(QDir::Files).size(), 2);
        QVERIFY(!QDir(dir.path() + "/Elsewhere").exists());

        const QString args = readFile(log);
        QVERIFY(args.contains("ytsearch5:song one lyric"));
        QVERIFY(args.contains("ytsearch5:song two lyric"));
        QVERIFY(args.contains("https://www.youtube.com/watch?v=s1"));
        QVERIFY(args.contains("https://www.youtube.com/watch?v=s2"));
        QVERIFY(args.contains("--audio-quality\n256K"));
    }

    void songListSkipsFailedSongsAndContinues() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        const QString listFile = dir.path() + "/Mixed.txt";
        QVERIFY(write(listFile, "song one\nmissing\nbroken\nbad song\nsong two\n"));
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.downloadSongList(listFile);
        QTRY_COMPARE(backend.status(), QString("done"));
        QCOMPARE(backend.progress(), 1.0);
        const QString folder = music + "/Mixed";
        QVERIFY(backend.statusText().contains(QStringLiteral("Saved 2 of 5 songs in")));
        QVERIFY(QFile::exists(folder + "/Song One.mp3"));
        QVERIFY(QFile::exists(folder + "/Song Two.mp3"));
        QCOMPARE(QDir(folder).entryList(QDir::Files).size(), 2);
    }

    void songListReportsWhenNoSongCouldBeSaved() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        const QString listFile = dir.path() + "/Bad.txt";
        QVERIFY(write(listFile, "bad song\nmissing\n"));
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.downloadSongList(listFile);
        QTRY_COMPARE(backend.status(), QString("error"));
        QCOMPARE(backend.progress(), 0.0);
        QVERIFY(backend.statusText().contains(QStringLiteral("Download failed")));
        QVERIFY(backend.statusText().contains(QStringLiteral("Video unavailable")));
        QVERIFY(QDir(music + "/Bad").entryList(QDir::Files).isEmpty());
    }

    void songListRejectsMissingAndEmptyFiles() {
        QTemporaryDir dir;
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.downloadSongList(dir.path() + "/nope.txt");
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Could not read nope.txt")));

        const QString empty = dir.path() + "/Empty.txt";
        QVERIFY(write(empty, "# nothing here\n\n"));
        backend.downloadSongList(empty);
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("No songs found in Empty.txt")));

        backend.downloadSongList("");
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Could not read")));
    }

    void songListRequiresYtDlp() {
        QTemporaryDir dir;
        const QString listFile = dir.path() + "/Songs.txt";
        QVERIFY(write(listFile, "song one\n"));
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe",
                        dir.path() + "/no-yt-dlp");
        backend.downloadSongList(listFile);
        QCOMPARE(backend.status(), QString("error"));
        QVERIFY(backend.statusText().contains(QStringLiteral("yt-dlp is not installed")));
    }

    void songListDoesNotOverwriteDuplicateTitles() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        const QString listFile = dir.path() + "/Repeats.txt";
        QVERIFY(write(listFile, "song one\nsong one\n"));
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.downloadSongList(listFile);
        QTRY_COMPARE(backend.status(), QString("done"));
        QVERIFY(QFile::exists(music + "/Repeats/Song One.mp3"));
        QVERIFY(QFile::exists(music + "/Repeats/Song One (2).mp3"));
    }

    void cancelStopsASongListDownload() {
        QTemporaryDir dir;
        const QString music = dir.path() + "/Music";
        const QString log = dir.path() + "/args.log";
        const QString ytDlp = fakeYtDlpForSongList(dir.path(), log);
        const QString listFile = dir.path() + "/Long.txt";
        QVERIFY(write(listFile, "slow song\nsong two\n"));
        Backend backend(nullptr, music, "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);

        backend.downloadSongList(listFile);
        QTRY_COMPARE(backend.status(), QString("downloading"));
        // Half of the first of two songs is 25% of the whole list.
        QTRY_COMPARE(backend.progress(), 0.25);
        QVERIFY(backend.statusText().contains(QStringLiteral("Downloading 1 of 2")));
        QVERIFY(backend.statusText().contains(QStringLiteral("50%")));
        backend.cancelJob();
        QCOMPARE(backend.status(), QString("idle"));
        QVERIFY(backend.statusText().contains(QStringLiteral("Cancelled")));
        QCOMPARE(backend.progress(), 0.0);
        QTest::qWait(200);
        QCOMPARE(backend.status(), QString("idle"));
        QVERIFY(!QFile::exists(music + "/Long/Slow Song.mp3"));
        QVERIFY(!readFile(log).contains("ytsearch5:song two lyric"));
    }

    void windowDownloadTabSearchesAndShowsResults() {
        QTemporaryDir dir;
        const QString json = dir.path() + "/search.json";
        write(json, R"({"entries":[{"id":"abc123","title":"A Song","channel":"A Channel","duration":125}]})");
        const QString ytDlp = writeFake(dir.path(), "yt-dlp", "cat \"" + json + "\"\n");
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(nullptr, dir.path() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe", ytDlp);
        backend.setDevice(QString());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        QVERIFY(item(window->contentItem(), "tabDownload"));
        auto *downloadPanel = item(window->contentItem(), "downloadPanel");
        QVERIFY(downloadPanel);
        QVERIFY(!downloadPanel->property("visible").toBool());

        QTest::keyClick(window, '4');
        QTRY_COMPARE(backend.mode(), QString("download"));
        QTRY_VERIFY(downloadPanel->property("visible").toBool());

        QVERIFY(item(window->contentItem(), "downloadSearch"));
        QVERIFY(item(window->contentItem(), "downloadSearchButton"));
        QVERIFY(item(window->contentItem(), "downloadOutputFolder"));
        QVERIFY(item(window->contentItem(), "downloadBrowseButton"));
        QVERIFY(item(window->contentItem(), "downloadFileRow"));
        QVERIFY(item(window->contentItem(), "downloadSongFileButton"));
        auto *bitratePicker = item(window->contentItem(), "downloadBitrate");
        QVERIFY(bitratePicker);
        // The dropdown shows the backend's choice (320 default), and follows it back.
        QTRY_COMPARE(bitratePicker->property("currentIndex").toInt(), 3);
        backend.setDownloadBitrate("192");
        QTRY_COMPARE(bitratePicker->property("currentIndex").toInt(), 1);
        backend.setDownloadBitrate("128");
        QTRY_COMPARE(bitratePicker->property("currentIndex").toInt(), 0);

        auto *list = item(window->contentItem(), "downloadResultList");
        QVERIFY(list);
        QVERIFY(!list->property("visible").toBool());
        backend.searchYoutube("test query");
        QTRY_COMPARE(backend.status(), QString("results"));
        QTRY_VERIFY(list->property("visible").toBool());
        QTRY_COMPARE(list->property("count").toInt(), 1);
        QTRY_VERIFY(item(window->contentItem(), "downloadResultButton"));

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void windowPlayerTabShowsPlayerPanel() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend;
        backend.setDevice(QString());

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *ripPanel = item(window->contentItem(), "ripPanel");
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *playerPanel = item(window->contentItem(), "playerPanel");
        QVERIFY(ripPanel);
        QVERIFY(playerPanel);
        QVERIFY(item(window->contentItem(), "playerArtworkTile"));
        QVERIFY(item(window->contentItem(), "playerRemaining"));
        // The player is the Home screen: it opens on launch.
        QVERIFY(playerPanel->property("visible").toBool());
        QVERIFY(!ripPanel->property("visible").toBool());

        QTest::keyClick(window, '2');
        QTRY_COMPARE(backend.mode(), QString("rip"));
        QTRY_VERIFY(ripPanel->property("visible").toBool());
        QTRY_VERIFY(!playerPanel->property("visible").toBool());

        QTest::keyClick(window, '1');
        QTRY_COMPARE(backend.mode(), QString("player"));
        QTRY_VERIFY(playerPanel->property("visible").toBool());
        QTRY_VERIFY(!ripPanel->property("visible").toBool());

        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(MusicRipTests)
#include "musicrip_tests.moc"
