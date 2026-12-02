// omasheet — a keyboard-first spreadsheet.

#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "cli.h"
#include "portalfilepicker.h"
#include "theme.h"
#include "translator.h"

namespace {
bool headless(const QStringList &args) {
    const QString command = args.value(1);
    return command == QLatin1String("--help") || command == QLatin1String("-h") || command == QLatin1String("--version")
           || command == QLatin1String("-v") || isCliCommand(command);
}
}

int main(int argc, char *argv[]) {
    QStringList preview;
    for (int i = 0; i < argc; ++i)
        preview << QString::fromLocal8Bit(argv[i]);
    // QGuiApplication aborts when there is no display, before the arguments
    // are read, so a command that only prints or writes a file is offscreen.
    if (headless(preview))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QGuiApplication app(argc, argv);
    app.setOrganizationName("omasheet");
    app.setOrganizationDomain("omasheet");
    app.setApplicationName("omasheet");
    app.setApplicationVersion("0.1.0");
    app.setDesktopFileName("omasheet");
    app.setWindowIcon(QIcon::fromTheme("omasheet", QIcon(":/omasheet.svg")));

    Translator translator;
    app.installTranslator(&translator);
    if (headless(app.arguments()))
        return runCli(app.arguments());

    QQuickStyle::setStyle("Material");

    Theme theme;
    Backend backend;
    PortalFilePicker picker;
    const QStringList args = app.arguments();
    const QString start = args.value(1) == QLatin1String("open") ? args.value(2)
                          : args.size() > 1 && !args.at(1).startsWith('-') ? args.at(1)
                                                                            : QString();
    if (!start.isEmpty())
        backend.openPath(start);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("filePicker", &picker);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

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
