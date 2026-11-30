#include "cli.h"

#include "backend.h"

#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTextStream>

namespace {

void printOut(const QString &text) {
    QTextStream out(stdout);
    out << text;
    if (!text.endsWith('\n'))
        out << '\n';
}

void printErr(const QString &text) {
    QTextStream err(stderr);
    err << text;
    if (!text.endsWith('\n'))
        err << '\n';
}

int fail(const QString &message) {
    printErr(message);
    return 1;
}

QJsonObject cellJson(Backend &sheet, int row, int column) {
    const QString raw = sheet.cellRaw(row, column);
    const QString value = sheet.cellDisplay(row, column);
    return {{QStringLiteral("raw"), raw},
            {QStringLiteral("value"), value},
            {QStringLiteral("error"), value.startsWith('#') && raw.startsWith('=')}};
}

} // namespace

QString cliSummary() {
    return QStringLiteral(
        "Usage: omasheet [file]\n"
        "       omasheet open [file]\n"
        "       omasheet new <file>\n"
        "       omasheet check <file> [--json]\n"
        "       omasheet eval <file> [--json]\n"
        "       omasheet export <file> <out.csv|out.xlsx> [--json]\n"
        "       omasheet skill [install]\n"
        "       omasheet help\n"
        "\n"
        "open edits a spreadsheet. The other commands need no display.\n"
        "Formulas start with = and can use A1, A1:B3, SUM, AVERAGE, MIN, MAX,\n"
        "COUNT, COUNTA, ROUND, ABS, INT, IF, AND, OR and NOT.");
}

bool isCliCommand(const QString &word) {
    return QStringList{QStringLiteral("new"),    QStringLiteral("check"), QStringLiteral("eval"),
                       QStringLiteral("export"), QStringLiteral("skill"), QStringLiteral("help")}
        .contains(word);
}

int runCli(const QStringList &arguments) {
    const QString command = arguments.value(1);
    if (command == QLatin1String("--version") || command == QLatin1String("-v")) {
        printOut(QStringLiteral("omasheet 0.1.0"));
        return 0;
    }
    if (command == QLatin1String("help") || command == QLatin1String("--help") || command == QLatin1String("-h")
        || command.isEmpty()) {
        printOut(cliSummary());
        return 0;
    }

    QCommandLineParser parser;
    parser.addOption({QStringLiteral("json"), QStringLiteral("Print the result as JSON")});
    parser.addPositionalArgument(QStringLiteral("command"), QStringLiteral("Command"));

    if (command == QLatin1String("new")) {
        parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Workbook to create"));
        parser.process(arguments);
        const QString path = parser.positionalArguments().value(1);
        if (path.isEmpty())
            return fail(QStringLiteral("Name the sheet to create."));
        if (QFileInfo::exists(path))
            return fail(path + QStringLiteral(" already exists."));
        Backend sheet;
        if (!sheet.saveTo(path))
            return fail(sheet.status());
        if (parser.isSet(QStringLiteral("json")))
            printOut(QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), QFileInfo(path).absoluteFilePath()}})
                                           .toJson(QJsonDocument::Compact)));
        else
            printOut(QStringLiteral("Created ") + path);
        return 0;
    }

    if (command == QLatin1String("check") || command == QLatin1String("eval")) {
        parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Workbook"));
        parser.process(arguments);
        const QString path = parser.positionalArguments().value(1);
        if (path.isEmpty())
            return fail(QStringLiteral("Name a sheet."));
        Backend sheet;
        const QStringList problems = sheet.checkPath(path);
        if (command == QLatin1String("check")) {
            if (parser.isSet(QStringLiteral("json"))) {
                QJsonArray list;
                for (const QString &problem : problems)
                    list << QJsonObject{{QStringLiteral("message"), problem}};
                printOut(QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("ok"), problems.isEmpty()},
                                                                     {QStringLiteral("problems"), list}})
                                               .toJson(QJsonDocument::Compact)));
            } else if (problems.isEmpty()) {
                printOut(QStringLiteral("OK"));
            } else {
                for (const QString &problem : problems)
                    printErr(path + QStringLiteral(": ") + problem);
            }
            return problems.isEmpty() ? 0 : 1;
        }
        if (!problems.isEmpty() && problems.first().startsWith(QStringLiteral("Could not open")))
            return fail(problems.first());
        if (!sheet.openPath(path))
            return fail(sheet.status());
        QJsonObject cells;
        QString text;
        int rows = 0;
        int columns = 0;
        for (int row = 0; row < 200; ++row) {
            for (int column = 0; column < 52; ++column) {
                const QString raw = sheet.cellRaw(row, column);
                if (raw.isEmpty())
                    continue;
                rows = qMax(rows, row + 1);
                columns = qMax(columns, column + 1);
                cells.insert(addressOf(row, column), cellJson(sheet, row, column));
                text += addressOf(row, column) + '\t' + sheet.cellDisplay(row, column) + '\n';
            }
        }
        if (parser.isSet(QStringLiteral("json"))) {
            printOut(QString::fromUtf8(
                QJsonDocument(QJsonObject{{QStringLiteral("ok"), problems.isEmpty()},
                                          {QStringLiteral("problems"), QJsonArray::fromStringList(problems)},
                                          {QStringLiteral("cells"), cells}})
                    .toJson(QJsonDocument::Compact)));
        } else {
            printOut(text);
        }
        return problems.isEmpty() ? 0 : 1;
    }

    if (command == QLatin1String("export")) {
        parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Workbook"));
        parser.addPositionalArgument(QStringLiteral("output"), QStringLiteral("CSV file"));
        parser.process(arguments);
        const QString path = parser.positionalArguments().value(1);
        const QString output = parser.positionalArguments().value(2);
        if (path.isEmpty())
            return fail(QStringLiteral("Name a sheet."));
        if (output.isEmpty())
            return fail(QStringLiteral("Name an output file."));
        Backend sheet;
        if (!sheet.openPath(path))
            return fail(sheet.status());
        const bool xlsx = output.endsWith(QLatin1String(".xlsx"), Qt::CaseInsensitive);
        if (!(xlsx ? sheet.saveTo(output) : sheet.exportCsv(output)))
            return fail(sheet.status());
        if (parser.isSet(QStringLiteral("json")))
            printOut(QString::fromUtf8(
                QJsonDocument(QJsonObject{{QStringLiteral("output"), QFileInfo(output).absoluteFilePath()}})
                    .toJson(QJsonDocument::Compact)));
        else
            printOut(QStringLiteral("Exported ") + output);
        return sheet.checkPath(path).isEmpty() ? 0 : 1;
    }

    if (command == QLatin1String("skill")) {
        parser.addPositionalArgument(QStringLiteral("install"), QStringLiteral("install"));
        parser.process(arguments);
        QFile bundled(QStringLiteral(":/skill.md"));
        if (!bundled.open(QIODevice::ReadOnly))
            return fail(QStringLiteral("The skill is not bundled."));
        const QByteArray text = bundled.readAll();
        if (parser.positionalArguments().value(1).isEmpty()) {
            QTextStream out(stdout);
            out << text;
            return 0;
        }
        if (parser.positionalArguments().value(1) != QLatin1String("install"))
            return fail(QStringLiteral("Use omasheet skill to print the skill, or omasheet skill install."));
        const QString directory = QDir::homePath() + QStringLiteral("/.agents/skills/omasheet");
        QSaveFile file(directory + QStringLiteral("/SKILL.md"));
        file.setDirectWriteFallback(false);
        if (!QDir().mkpath(directory) || !file.open(QIODevice::WriteOnly) || file.write(text) != text.size()
            || !file.commit())
            return fail(QStringLiteral("Could not write ") + file.fileName());
        printOut(QStringLiteral("Installed ") + file.fileName());
        const QString claude = QDir::homePath() + QStringLiteral("/.claude");
        if (!QDir(claude).exists())
            return 0;
        const QString link = claude + QStringLiteral("/skills/omasheet");
        const QFileInfo existing(link);
        if (existing.isSymLink())
            QFile::remove(link);
        else if (existing.exists())
            return fail(link + QStringLiteral(" exists and is not a link; leaving it alone."));
        if (!QDir().mkpath(claude + QStringLiteral("/skills"))
            || !QFile::link(QStringLiteral("../../.agents/skills/omasheet"), link))
            return fail(QStringLiteral("Could not link ") + link);
        printOut(QStringLiteral("Linked ") + link);
        return 0;
    }

    printErr(cliSummary());
    return 1;
}
