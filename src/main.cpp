// musicrip — one line on what it does.

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QProcess>
#include <QUrl>

#ifndef MUSICRIP_SOURCE_DIR
#define MUSICRIP_SOURCE_DIR ""
#endif

#include "backend.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("musicrip");
    app.setApplicationVersion("0.12.0");

    // Matches the window to musicrip.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("musicrip");
    app.setWindowIcon(QIcon::fromTheme("musicrip", QIcon(":/musicrip.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend(nullptr, QDir::homePath() + "/Music", "cdparanoia", "ffmpeg", "wodim", "ffprobe", "yt-dlp", app.applicationVersion());
    // The update button runs bin/update in the source folder the app was
    // built from — binaries built without that information fall back to the
    // documented ~/Work/musicrip default in the backend.
    const QString sourceDir = QStringLiteral(MUSICRIP_SOURCE_DIR);
    if (!sourceDir.isEmpty())
        backend.setSourceDir(sourceDir);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // The app checks once per launch for a newer release of this repo and
    // shows it in the window when there is one. Skipped for the offscreen
    // look-app harness, which must never hit the network.
    // An automatic update replaces the installed binary — quit and relaunch the
    // freshly installed app. Only on a successful update.
    QObject::connect(&backend, &Backend::updateFinished, &app, [&app](bool success) {
        if (!success)
            return;
        const QString binary = QDir::homePath() + "/.local/bin/musicrip";
        if (QProcess::startDetached(binary))
            QCoreApplication::quit();
    });

    if (qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT"))
        ;
    else
        backend.checkUpdate();

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
