#include <QBuffer>
#include <QClipboard>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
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

#include "backend.h"
#include "filepicker.h"
#include "formats.h"
#include "functions.h"
#include "theme.h"
#include "translator.h"
#include "xlsx.h"

#include <QtCore/private/qzipwriter_p.h>

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray zipOf(const QList<QPair<QString, QByteArray>> &files) {
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QZipWriter zip(&buffer);
    for (const auto &file : files)
        zip.addFile(file.first, file.second);
    zip.close();
    return buffer.data();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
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

class FakePicker : public FilePicker {
public:
    void openSheet() override { ++opens; }
    void saveSheet(const QUrl &url) override { saved = url; }
    int opens = 0;
    QUrl saved;
};

} // namespace

class OmasheetTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void formulasCalculate() {
        QLocale::setDefault(QLocale::C);
        Backend sheet;
        sheet.setCell(0, 0, "2");
        sheet.setCell(1, 0, "3");
        sheet.setCell(2, 0, "=A1+A2*4");
        QCOMPARE(sheet.cellDisplay(2, 0), "14");
        sheet.setCell(3, 0, "=SUM(A1:A2)");
        QCOMPARE(sheet.cellDisplay(3, 0), "5");
        sheet.setCell(4, 0, "=(1+2)*3");
        QCOMPARE(sheet.cellDisplay(4, 0), "9");
        sheet.setCell(5, 0, "=2^3^2");
        QCOMPARE(sheet.cellDisplay(5, 0), "512");
        sheet.setCell(0, 1, "=A1*10%");
        QCOMPARE(sheet.cellDisplay(0, 1), "0.2");
        sheet.setCell(1, 1, "=IF(A1>10, 1/0, A1)");
        QCOMPARE(sheet.cellDisplay(1, 1), "2");
        sheet.setCell(2, 1, "=1/0");
        QCOMPARE(sheet.cellDisplay(2, 1), "#DIV/0!");
        sheet.setCell(3, 1, "=NOPE()");
        QCOMPARE(sheet.cellDisplay(3, 1), "#NAME?");
        sheet.setCell(4, 1, "=\"Hi \"&A1");
        QCOMPARE(sheet.cellDisplay(4, 1), "Hi 2");
        sheet.setCell(5, 1, "=ROUND(1.26, 1)");
        QCOMPARE(sheet.cellDisplay(5, 1), "1.3");
        sheet.setCell(6, 0, "=AVERAGE(A1:A2)");
        QCOMPARE(sheet.cellDisplay(6, 0), "2.5");
        sheet.setCell(6, 1, "=MIN(A1:A2)");
        QCOMPARE(sheet.cellDisplay(6, 1), "2");
        sheet.setCell(7, 0, "=MAX(A1:A2)");
        QCOMPARE(sheet.cellDisplay(7, 0), "3");
        sheet.setCell(7, 1, "=COUNT(A1:A2, \"x\")");
        QCOMPARE(sheet.cellDisplay(7, 1), "2");
        sheet.setCell(8, 0, "'001");
        QCOMPARE(sheet.cellDisplay(8, 0), "001");
        sheet.setCell(8, 1, "TRUE");
        QCOMPARE(sheet.cellDisplay(8, 1), "TRUE");
        sheet.setCell(9, 0, "=AND(TRUE, A1>0)");
        QCOMPARE(sheet.cellDisplay(9, 0), "TRUE");
        sheet.setCell(9, 1, "=NOT(FALSE)");
        QCOMPARE(sheet.cellDisplay(9, 1), "TRUE");
    }

    void circularReferenceIsAnError() {
        Backend sheet;
        sheet.setCell(0, 0, "=B1");
        sheet.setCell(0, 1, "=A1");
        QCOMPARE(sheet.cellDisplay(0, 0), "#CYCLE!");
        QCOMPARE(sheet.cellDisplay(0, 1), "#CYCLE!");
    }

    void hugeRangeDoesNotHang() {
        Backend sheet;
        sheet.setCell(0, 0, "=SUM(A1:ZZ100000)");
        QCOMPARE(sheet.cellDisplay(0, 0), "#NUM!");
    }

    void undoRestoresTheSavedSheet() {
        QTemporaryDir dir;
        Backend sheet;
        sheet.setCell(0, 0, "1");
        QVERIFY(sheet.saveTo(dir.filePath("t.omasheet")));
        QVERIFY(!sheet.dirty());
        sheet.setCell(0, 0, "2");
        QVERIFY(sheet.dirty());
        sheet.undo();
        QCOMPARE(sheet.cellRaw(0, 0), "1");
        QVERIFY(!sheet.dirty());
        sheet.redo();
        QCOMPARE(sheet.cellRaw(0, 0), "2");
        QVERIFY(sheet.dirty());
    }

    void saveKeepsFormulasAndRefusesALockedFolder() {
        QTemporaryDir dir;
        Backend sheet;
        sheet.setCell(0, 0, "2");
        sheet.setCell(1, 0, "3");
        sheet.setCell(2, 0, "=SUM(A1:A2)");
        const QString path = dir.filePath("budget.omasheet");
        QVERIFY(sheet.saveTo(path));
        QVERIFY(!sheet.dirty());

        Backend loaded;
        QVERIFY(loaded.openPath(path));
        QCOMPARE(loaded.cellRaw(2, 0), "=SUM(A1:A2)");
        QCOMPARE(loaded.cellDisplay(2, 0), QLocale().toString(5));
        QVERIFY(!loaded.dirty());
        QCOMPARE(loaded.checkPath(path).size(), 0);

        const QString locked = dir.filePath("locked");
        QVERIFY(QDir().mkpath(locked));
        QVERIFY(QFile::setPermissions(locked, QFile::ReadOwner | QFile::ExeOwner));
        Backend fresh;
        fresh.setCell(0, 0, "9");
        QVERIFY(!fresh.saveTo(locked + "/nope.omasheet"));
        QVERIFY(!QFile::exists(locked + "/nope.omasheet"));
        QVERIFY(fresh.statusIsError());
        QVERIFY(QFile::setPermissions(locked, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }

    void csvRoundTripKeepsFormulas() {
        QTemporaryDir dir;
        Backend sheet;
        sheet.setCell(0, 0, "Hello, world");
        sheet.setCell(0, 1, "=2+2");
        const QString path = dir.filePath("sheet.csv");
        QVERIFY(sheet.saveTo(path));
        Backend loaded;
        QVERIFY(loaded.openPath(path));
        QCOMPARE(loaded.cellRaw(0, 0), "Hello, world");
        QCOMPARE(loaded.cellRaw(0, 1), "=2+2");
        QCOMPARE(loaded.cellDisplay(0, 1), QLocale().toString(4));
    }

    void selectionFillsAndClearsAsOneUndo() {
        QLocale::setDefault(QLocale::C);
        Backend sheet;
        sheet.setCell(0, 0, "=B1+1");
        sheet.setCell(0, 1, "2");
        sheet.setCurrent(0, 0);
        sheet.extend(2, 0);
        sheet.fillDown();
        QCOMPARE(sheet.cellRaw(1, 0), "=B2+1");
        QCOMPARE(sheet.cellRaw(2, 0), "=B3+1");
        QCOMPARE(sheet.cellDisplay(1, 0), "1");

        sheet.setCell(0, 0, "=$B$1");
        sheet.setCurrent(0, 0);
        sheet.extend(1, 0);
        sheet.fillDown();
        QCOMPARE(sheet.cellRaw(1, 0), "=$B$1");

        sheet.setCell(0, 0, "=\"A1\"");
        sheet.setCurrent(0, 0);
        sheet.extend(1, 0);
        sheet.fillDown();
        QCOMPARE(sheet.cellRaw(1, 0), "=\"A1\"");

        sheet.setCurrent(0, 0);
        sheet.extend(0, 1);
        sheet.clearCurrent();
        QVERIFY(sheet.cellRaw(0, 0).isEmpty());
        QVERIFY(sheet.cellRaw(0, 1).isEmpty());
        sheet.undo();
        QCOMPARE(sheet.cellRaw(0, 0), "=\"A1\"");
        QCOMPARE(sheet.cellRaw(0, 1), "2");
    }

    void insertAndDeleteRowsMoveFormulas() {
        Backend sheet;
        sheet.setCell(1, 0, "9");
        sheet.setCell(2, 0, "=$A$2");
        sheet.setCurrent(1, 0);
        sheet.insertRows();
        QCOMPARE(sheet.cellRaw(1, 0), "");
        QCOMPARE(sheet.cellRaw(2, 0), "9");
        QCOMPARE(sheet.cellRaw(3, 0), "=$A$3");
        sheet.undo();
        QCOMPARE(sheet.cellRaw(1, 0), "9");
        QCOMPARE(sheet.cellRaw(2, 0), "=$A$2");

        sheet.setCell(0, 0, "1");
        sheet.setCell(1, 0, "=A1");
        sheet.setCurrent(0, 0);
        sheet.deleteRows();
        QCOMPARE(sheet.cellRaw(0, 0), "=#REF!");
        QCOMPARE(sheet.cellDisplay(0, 0), "#REF!");
        sheet.undo();
        QCOMPARE(sheet.cellRaw(0, 0), "1");
        QCOMPARE(sheet.cellRaw(1, 0), "=A1");
    }

    void workbookKeepsSheetsFormatsAndExtensions() {
        QTemporaryDir dir;
        Backend sheet;
        sheet.setCell(0, 0, "=1+1");
        sheet.setCellFormat(0, 0, "currency");
        sheet.setCellExtra(0, 0, "comment", "note");
        sheet.setColumnWidth(0, 180);
        sheet.setFreezeRows(1);
        sheet.addSheet();
        sheet.setCell(0, 0, "Second");
        const QString path = dir.filePath("book.omasheet");
        QVERIFY(sheet.saveTo(path));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(root.value("version").toInt(), 2);
        QCOMPARE(root.value("sheets").toArray().size(), 2);

        Backend loaded;
        QVERIFY(loaded.openPath(path));
        QCOMPARE(loaded.sheetNames().size(), 2);
        QCOMPARE(loaded.cellRaw(0, 0), "Second");
        QCOMPARE(loaded.cellFormat(0, 0), "general");
        loaded.setActiveSheet(0);
        QCOMPARE(loaded.cellRaw(0, 0), "=1+1");
        QCOMPARE(loaded.cellFormat(0, 0), "currency");
        QCOMPARE(loaded.cellExtra(0, 0, "comment"), "note");
        QCOMPARE(loaded.columnWidth(0), 180);
        QCOMPARE(loaded.freezeRows(), 1);
        QCOMPARE(loaded.cellDisplay(0, 0), QLocale().toCurrencyString(2.0));

        registerSheetFunction(QStringLiteral("DOUBLE"), [](const FunctionCall &call) {
            if (call.argc != 1 || call.isRange(0))
                return SheetValue::error(QStringLiteral("#VALUE!"));
            const SheetValue value = call.valueAt(0);
            if (value.type != SheetValue::Number)
                return SheetValue::error(QStringLiteral("#VALUE!"));
            return SheetValue::fromNumber(value.number * 2);
        });
        loaded.setCell(1, 0, "=DOUBLE(3)");
        QCOMPARE(loaded.cellDisplay(1, 0), QLocale().toString(6));

        registerNumberFormat(QStringLiteral("pair"), [](const SheetValue &value, const QLocale &locale) {
            return value.display(locale) + QStringLiteral("!");
        });
        loaded.setCellFormat(1, 0, "pair");
        QCOMPARE(loaded.cellDisplay(1, 0), QLocale().toString(6) + "!");
    }

    void pasteFillsABlockAsOneUndo() {
        Backend sheet;
        QGuiApplication::clipboard()->setText("1\t2\n3\t4\n");
        sheet.paste();
        QCOMPARE(sheet.cellRaw(0, 0), "1");
        QCOMPARE(sheet.cellRaw(0, 1), "2");
        QCOMPARE(sheet.cellRaw(1, 0), "3");
        QCOMPARE(sheet.cellRaw(1, 1), "4");
        sheet.undo();
        QCOMPARE(sheet.cellRaw(0, 0), "");
        QCOMPARE(sheet.cellRaw(1, 1), "");
    }

    void pasteAdjustsFormulasCopiedHere() {
        QLocale::setDefault(QLocale::C);
        Backend sheet;
        sheet.setCell(0, 0, "=B1+1");
        sheet.setCell(0, 1, "4");
        sheet.setCurrent(0, 0);
        sheet.copy();
        sheet.setCurrent(2, 1);
        sheet.paste();
        QCOMPARE(sheet.cellRaw(2, 1), "=C3+1");
        QCOMPARE(sheet.cellDisplay(2, 1), "1");

        sheet.setCell(3, 0, "=$B$1");
        sheet.setCurrent(3, 0);
        sheet.copy();
        sheet.setCurrent(4, 0);
        sheet.paste();
        QCOMPARE(sheet.cellRaw(4, 0), "=$B$1");

        sheet.setCell(0, 2, "=\"A1\"");
        sheet.setCurrent(0, 2);
        sheet.copy();
        sheet.setCurrent(1, 2);
        sheet.paste();
        QCOMPARE(sheet.cellRaw(1, 2), "=\"A1\"");

        QGuiApplication::clipboard()->setText("=A1");
        sheet.setCurrent(5, 0);
        sheet.paste();
        QCOMPARE(sheet.cellRaw(5, 0), "=A1");
    }

    void selectionSumsAndSelects() {
        QLocale::setDefault(QLocale::C);
        Backend sheet;
        sheet.setCell(0, 0, "1");
        sheet.setCell(0, 1, "2");
        sheet.setCell(1, 0, "no");
        sheet.setCurrent(0, 0);
        sheet.extend(1, 1);
        QCOMPARE(sheet.status(), "Sum 3 · 4 cells");

        sheet.selectRow(0);
        QCOMPARE(sheet.anchorRow(), 0);
        QCOMPARE(sheet.currentRow(), 0);
        QCOMPARE(sheet.anchorColumn(), 0);
        QCOMPARE(sheet.currentColumn(), sheet.columnCount() - 1);

        sheet.selectColumn(1);
        QCOMPARE(sheet.anchorColumn(), 1);
        QCOMPARE(sheet.currentColumn(), 1);
        QCOMPARE(sheet.currentRow(), sheet.rowCount() - 1);

        sheet.selectAll();
        QCOMPARE(sheet.anchorRow(), 0);
        QCOMPARE(sheet.anchorColumn(), 0);
        QCOMPARE(sheet.currentRow(), sheet.rowCount() - 1);
        QCOMPARE(sheet.currentColumn(), sheet.columnCount() - 1);
    }

    void excelOpensAsACopyAndRoundTripsWhatWeKeep() {
        QLocale::setDefault(QLocale::C);
        QTemporaryDir dir;
        Backend sheet;
        sheet.setCell(0, 0, "Hello");
        sheet.setCell(0, 1, "=A1&\"!\"");
        sheet.setCell(1, 0, "0.5");
        sheet.setCellFormat(1, 0, "percent");
        sheet.setCell(1, 1, "10");
        sheet.setCellFormat(1, 1, "currency");
        sheet.setCell(2, 0, "1");
        sheet.setCellFormat(2, 0, "date");
        sheet.setColumnWidth(0, 180);
        sheet.addSheet();
        sheet.setCell(0, 0, "Second");
        sheet.setActiveSheet(0);
        const QString path = dir.filePath("book.xlsx");
        QVERIFY(sheet.saveTo(path));
        QFile written(path);
        QVERIFY(written.open(QIODevice::ReadOnly));
        const QByteArray original = written.readAll();
        written.close();

        Backend loaded;
        QVERIFY(loaded.openPath(path));
        QCOMPARE(loaded.path(), path);
        QVERIFY(!loaded.ownsFile());
        QVERIFY(!loaded.save());
        QVERIFY(loaded.suggestedSaveUrl().toLocalFile().endsWith("book.omasheet"));
        QVERIFY(loaded.status().contains("unchanged"));
        QCOMPARE(loaded.sheetNames().size(), 2);
        QCOMPARE(loaded.activeSheet(), 0);
        QCOMPARE(loaded.cellRaw(0, 0), "Hello");
        QCOMPARE(loaded.cellRaw(0, 1), "=A1&\"!\"");
        QCOMPARE(loaded.cellDisplay(0, 1), "Hello!");
        QCOMPARE(loaded.cellFormat(1, 0), "percent");
        QCOMPARE(loaded.cellDisplay(1, 0), "50%");
        QCOMPARE(loaded.cellFormat(1, 1), "currency");
        QCOMPARE(loaded.cellDisplay(1, 1), QLocale().toCurrencyString(10.0));
        QCOMPARE(loaded.cellFormat(2, 0), "date");
        QCOMPARE(loaded.cellDisplay(2, 0), QLocale().toString(QDate(1900, 1, 1), QLocale::ShortFormat));
        QCOMPARE(loaded.columnWidth(0), 180);
        loaded.setActiveSheet(1);
        QCOMPARE(loaded.cellRaw(0, 0), "Second");

        QFile again(path);
        QVERIFY(again.open(QIODevice::ReadOnly));
        QCOMPARE(again.readAll(), original);

        const QString copy = dir.filePath("copy.xlsx");
        QVERIFY(loaded.saveTo(copy));
        QVERIFY(loaded.ownsFile());
        Backend reread;
        QVERIFY(reread.openPath(copy));
        reread.setActiveSheet(1);
        QCOMPARE(reread.cellRaw(0, 0), "Second");

        const QString old = dir.filePath("legacy.xls");
        QVERIFY(write(old, "not a workbook"));
        Backend refused;
        QVERIFY(!refused.openPath(old));
        QVERIFY(refused.status().contains(".xls"));
    }

    void excelKeepsSharedStringsAndSaysWhatItSkipped() {
        const QByteArray bytes = zipOf({
            {QStringLiteral("xl/workbook.xml"),
             QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                               "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                               "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                               "<sheets><sheet name=\"Data\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>")},
            {QStringLiteral("xl/_rels/workbook.xml.rels"),
             QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                               "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                               "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" "
                               "Target=\"worksheets/sheet1.xml\"/></Relationships>")},
            {QStringLiteral("xl/sharedStrings.xml"),
             QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                               "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                               "<si><t>Hello</t></si></sst>")},
            {QStringLiteral("xl/worksheets/sheet1.xml"),
             QByteArrayLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                               "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                               "<sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>0</v></c><c r=\"B1\"><f>Sheet2!A1</f></c></row>"
                               "<row r=\"201\"><c r=\"A201\"><v>9</v></c></row></sheetData>"
                               "<mergeCells><mergeCell ref=\"A1:B1\"/></mergeCells></worksheet>")},
            {QStringLiteral("xl/charts/chart1.xml"), QByteArrayLiteral("<chart/>")},
            {QStringLiteral("xl/vbaProject.bin"), QByteArrayLiteral("vba")},
        });
        Workbook book;
        WorkbookError error = WorkbookError::None;
        QVERIFY(readXlsx(bytes, &book, &error));
        QCOMPARE(error, WorkbookError::None);
        QCOMPARE(book.sheets.at(0).cells.value(cellKey(0, 0)).raw, "Hello");
        QVERIFY(book.sheets.at(0).cells.value(cellKey(0, 1)).raw.contains("Sheet2!A1"));
        QVERIFY(!book.sheets.at(0).cells.contains(cellKey(200, 0)));
        const QStringList notes = takeImportNotes(&book);
        QVERIFY(notes.contains("charts"));
        QVERIFY(notes.contains("macros"));
        QVERIFY(notes.contains("merged"));
        QVERIFY(notes.contains("truncated"));
    }

    void addedFunctionsCoverTextDatesLookupAndConditions() {
        QLocale::setDefault(QLocale::C);
        Backend sheet;
        sheet.setCell(0, 0, "=LEN(\"Hi\")");
        sheet.setCell(0, 1, "=LEN(12)");
        sheet.setCell(0, 2, "=LEFT(\"Hello\", 2)");
        sheet.setCell(0, 3, "=RIGHT(\"Hello\")");
        sheet.setCell(1, 0, "=MID(\"Hello\", 2, 3)");
        sheet.setCell(1, 1, "=CONCAT(\"a\", \"b\")");
        sheet.setCell(1, 2, "x");
        sheet.setCell(1, 3, "y");
        sheet.setCell(2, 0, "=CONCAT(C2:D2)");
        QCOMPARE(sheet.cellDisplay(0, 0), "2");
        QCOMPARE(sheet.cellDisplay(0, 1), "2");
        QCOMPARE(sheet.cellDisplay(0, 2), "He");
        QCOMPARE(sheet.cellDisplay(0, 3), "o");
        QCOMPARE(sheet.cellDisplay(1, 0), "ell");
        QCOMPARE(sheet.cellDisplay(1, 1), "ab");
        QCOMPARE(sheet.cellDisplay(2, 0), "xy");

        const int today = excelSerial(QDate::currentDate());
        sheet.setCell(3, 0, "=TODAY()");
        QCOMPARE(sheet.cellDisplay(3, 0), QString::number(today));
        sheet.setCell(3, 1, "=DATE(2020, 1, 1)");
        QCOMPARE(sheet.cellDisplay(3, 1), QString::number(excelSerial(QDate(2020, 1, 1))));
        sheet.setCell(3, 2, "=DATE(2020, 13, 1)");
        QCOMPARE(sheet.cellDisplay(3, 2), QString::number(excelSerial(QDate(2021, 1, 1))));
        sheet.setCell(3, 3, "=YEAR(C4)");
        QCOMPARE(sheet.cellDisplay(3, 3), "2021");
        sheet.setCell(4, 0, "=MONTH(B4)");
        sheet.setCell(4, 1, "=DAY(B4)");
        QCOMPARE(sheet.cellDisplay(4, 0), "1");
        QCOMPARE(sheet.cellDisplay(4, 1), "1");

        sheet.setCell(5, 0, "1");
        sheet.setCell(5, 1, "10");
        sheet.setCell(6, 0, "3");
        sheet.setCell(6, 1, "30");
        sheet.setCell(7, 0, "3");
        sheet.setCell(7, 1, "no");
        sheet.setCell(8, 0, "=INDEX(A6:B8, 2, 1)");
        sheet.setCell(8, 1, "=MATCH(3, A6:A8, 0)");
        sheet.setCell(8, 2, "=XLOOKUP(3, A6:A8, B6:B8)");
        sheet.setCell(8, 3, "=XLOOKUP(\"gone\", A6:A8, B6:B8, \"missing\")");
        sheet.setCell(9, 0, "=XLOOKUP(\"gone\", A6:A8, B6:B8)");
        QCOMPARE(sheet.cellDisplay(8, 0), "3");
        QCOMPARE(sheet.cellDisplay(8, 1), "2");
        QCOMPARE(sheet.cellDisplay(8, 2), "30");
        QCOMPARE(sheet.cellDisplay(8, 3), "missing");
        QCOMPARE(sheet.cellDisplay(9, 0), "#N/A");

        sheet.setCell(10, 0, "=SUMIF(A6:A8, \">1\")");
        sheet.setCell(10, 1, "=SUMIF(A6:A8, \">1\", B6:B8)");
        sheet.setCell(10, 2, "=COUNTIF(A6:A8, 3)");
        sheet.setCell(10, 3, "=IFERROR(1/0, \"bad\")");
        sheet.setCell(11, 0, "=IFERROR(2, 1/0)");
        QCOMPARE(sheet.cellDisplay(10, 0), "6");
        QCOMPARE(sheet.cellDisplay(10, 1), "30");
        QCOMPARE(sheet.cellDisplay(10, 2), "2");
        QCOMPARE(sheet.cellDisplay(10, 3), "bad");
        QCOMPARE(sheet.cellDisplay(11, 0), "2");
        sheet.setCell(11, 1, "=#N/A");
        QCOMPARE(sheet.cellDisplay(11, 1), "#N/A");
    }

    void otherSheetsFormatsFindAndFreeze() {
        QLocale::setDefault(QLocale::C);
        Backend sheet;
        sheet.addSheet();
        QVERIFY(sheet.renameSheet("Costs"));
        sheet.setCell(0, 0, "5");
        sheet.setCell(1, 0, "7");
        sheet.setActiveSheet(0);
        sheet.setCell(0, 0, "=Costs!A1");
        QCOMPARE(sheet.cellDisplay(0, 0), "5");
        sheet.setCell(1, 0, "=SUM(Costs!A1:A2)");
        QCOMPARE(sheet.cellDisplay(1, 0), "12");
        sheet.setCell(2, 0, "='Nope'!A1");
        QCOMPARE(sheet.cellDisplay(2, 0), "#REF!");
        sheet.setCell(9, 0, "=Costs!A1");
        sheet.setActiveSheet(1);
        QVERIFY(sheet.renameSheet("Spent"));
        sheet.setActiveSheet(0);
        QCOMPARE(sheet.cellRaw(9, 0), "=Spent!A1");
        QCOMPARE(sheet.cellDisplay(9, 0), "5");
        sheet.setCell(0, 0, "=Spent!A3");
        sheet.setActiveSheet(1);
        sheet.setCell(2, 0, "=Sheet!A1");
        sheet.setActiveSheet(0);
        QVERIFY(sheet.renameSheet("Sheet"));
        sheet.setActiveSheet(1);
        QCOMPARE(sheet.cellDisplay(2, 0), "#CYCLE!");

        sheet.setActiveSheet(0);
        sheet.setCell(3, 0, "=Costs!B1");
        sheet.setCurrent(3, 0);
        sheet.extend(1, 0);
        sheet.fillDown();
        QCOMPARE(sheet.cellRaw(4, 0), "=Costs!B2");
        sheet.setCell(6, 0, "=Costs!A1");
        sheet.setCurrent(0, 0);
        sheet.insertRows();
        QCOMPARE(sheet.cellRaw(7, 0), "=Costs!A1");

        sheet.setCell(0, 1, "12");
        sheet.setCurrent(0, 1);
        sheet.formatSelection("currency");
        QCOMPARE(sheet.cellFormat(0, 1), "currency");
        QVERIFY(sheet.cellDisplay(0, 1).contains("12"));
        sheet.undo();
        QCOMPARE(sheet.cellFormat(0, 1), "general");

        sheet.setCell(8, 0, "Tea");
        sheet.setCurrent(0, 0);
        QVERIFY(sheet.findNext("tea", true));
        QCOMPARE(sheet.currentRow(), 8);
        QVERIFY(!sheet.findNext("missing", true));
        QVERIFY(sheet.statusIsError());

        sheet.addSheet();
        QVERIFY(sheet.deleteSheet());
        QCOMPARE(sheet.sheetNames().size(), 2);
        QVERIFY(!sheet.renameSheet(""));
        sheet.setCurrent(0, 0);
        sheet.toggleFreeze();
        QCOMPARE(sheet.freezeRows(), 1);
        sheet.toggleFreeze();
        QCOMPARE(sheet.freezeRows(), 0);
    }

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
        FakePicker picker;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("filePicker", &picker);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *address = item(window->contentItem(), "address");
        QVERIFY(address);
        QCOMPARE(address->property("text").toString(), "A1");
        QTest::keyClick(window, Qt::Key_Right);
        QCOMPARE(address->property("text").toString(), "B1");
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(address->property("text").toString(), "B2");
        QTest::keyClick(window, Qt::Key_Left);
        QCOMPARE(address->property("text").toString(), "A2");

        // The first character starts the edit; the rest land in the formula bar.
        QTest::keyClick(window, Qt::Key_1);
        QTest::keyClick(window, Qt::Key_0);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.cellRaw(1, 0), "10");
        QCOMPARE(address->property("text").toString(), "A3");

        QTest::keyClick(window, Qt::Key_Up);
        QTest::keyClick(window, Qt::Key_Delete);
        QCOMPARE(backend.cellRaw(1, 0), "");
        backend.setCell(0, 0, "2");
        backend.setCell(1, 0, "3");
        backend.setCurrent(2, 0);
        QTest::keyClick(window, Qt::Key_Equal);
        for (const QChar ch : QString("SUM(A1:A2)"))
            QTest::keyClick(window, ch.toLatin1());
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.cellRaw(2, 0), "=SUM(A1:A2)");
        QCOMPARE(backend.cellDisplay(2, 0), QLocale().toString(5));

        // The Save caption reads on the accent: black on the fallback yellow.
        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        auto *confirm = window->findChild<QObject *>("confirm");
        QTest::keyClick(window, Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(confirm->property("opened").toBool());
        auto *saveButton = window->findChild<QObject *>("saveButton");
        QVERIFY(saveButton);
        QCOMPARE(saveButton->property("contentItem").value<QObject *>()->property("color").value<QColor>(),
                 theme.accentForeground());
        // Escape loses nothing: the formula is still there, and the window stays.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!confirm->property("visible").toBool());
        QCOMPARE(backend.cellRaw(2, 0), "=SUM(A1:A2)");
        QVERIFY(backend.dirty());

        backend.setCurrent(0, 0);
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        auto *status = item(window->contentItem(), "status");
        QVERIFY(status);
        QCOMPARE(status->property("text").toString(), "Sum 5 · 2 cells");
        auto *columnHead = item(window->contentItem(), "colHead0");
        QVERIFY(columnHead);
        const QPoint head = columnHead->mapToScene(QPointF(8, columnHead->height() / 2)).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, head);
        QCOMPARE(backend.currentColumn(), 0);
        QCOMPARE(backend.anchorRow(), 0);
        QCOMPARE(backend.currentRow(), backend.rowCount() - 1);
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(backend.anchorRow(), 0);
        QCOMPARE(backend.currentColumn(), backend.columnCount() - 1);

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmasheetTests)
#include "omasheet_tests.moc"
