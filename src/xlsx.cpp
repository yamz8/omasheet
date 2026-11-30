#include "xlsx.h"

#include "formula.h"

#include <QBuffer>
#include <QHash>
#include <QJsonArray>
#include <QMap>
#include <QSet>
#include <QXmlStreamReader>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

namespace {

const QString notesKey() {
    return QStringLiteral("_importNotes");
}

void note(Workbook *book, const QString &code) {
    QJsonArray notes = book->extra.value(notesKey()).toArray();
    for (const QJsonValue &value : notes) {
        if (value.toString() == code)
            return;
    }
    notes.append(code);
    book->extra.insert(notesKey(), notes);
}

QString xmlText(const QString &text) {
    return text.toHtmlEscaped();
}

QString attr(const QXmlStreamReader &reader, const QString &name) {
    for (const auto &attribute : reader.attributes()) {
        if (attribute.name().compare(QStringView(name), Qt::CaseInsensitive) == 0)
            return attribute.value().toString();
    }
    return {};
}

QString localName(const QXmlStreamReader &reader) {
    return reader.name().toString();
}

QString cleanPath(QString path) {
    path.replace('\\', '/');
    while (path.startsWith('/'))
        path.remove(0, 1);
    QStringList parts;
    for (const QString &part : path.split('/')) {
        if (part.isEmpty() || part == QLatin1String("."))
            continue;
        if (part == QLatin1String("..")) {
            if (!parts.isEmpty())
                parts.removeLast();
            continue;
        }
        parts.append(part);
    }
    return parts.join('/');
}

class Zip {
public:
    explicit Zip(QIODevice *device) : reader(device) {
        for (const QZipReader::FileInfo &info : reader.fileInfoList()) {
            const QString path = cleanPath(info.filePath);
            if (!path.isEmpty())
                paths.insert(path.toLower(), info.filePath);
        }
    }

    bool ok() const { return reader.status() == QZipReader::NoError && !paths.isEmpty(); }

    bool has(const QString &path) const { return paths.contains(cleanPath(path).toLower()); }

    QByteArray file(const QString &path) const {
        const auto it = paths.constFind(cleanPath(path).toLower());
        if (it == paths.cend())
            return {};
        return reader.fileData(it.value());
    }

    bool contains(const QString &fragment) const {
        const QString needle = fragment.toLower();
        for (auto it = paths.cbegin(); it != paths.cend(); ++it) {
            if (it.key().contains(needle))
                return true;
        }
        return false;
    }

private:
    QZipReader reader;
    QHash<QString, QString> paths;
};

QString ourFormat(int numFmtId, const QHash<int, QString> &custom) {
    if (custom.contains(numFmtId)) {
        const QString code = custom.value(numFmtId).toLower();
        if (code.contains('%'))
            return QStringLiteral("percent");
        if (code.contains('$') || code.contains(QLatin1String("[$$")))
            return QStringLiteral("currency");
        if (code.contains('y') || code.contains('d') || code.contains('h'))
            return QStringLiteral("date");
        return {};
    }
    switch (numFmtId) {
    case 9:
    case 10:
        return QStringLiteral("percent");
    case 5:
    case 6:
    case 7:
    case 8:
        return QStringLiteral("currency");
    case 14:
    case 15:
    case 16:
    case 17:
    case 22:
        return QStringLiteral("date");
    case 49:
        return QStringLiteral("text");
    default:
        return {};
    }
}

QVector<QString> readStyles(const QByteArray &xml) {
    QHash<int, QString> custom;
    QVector<int> xfFormats;
    QXmlStreamReader reader(xml);
    bool inCellXfs = false;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && localName(reader) == QLatin1String("numFmt")) {
            bool ok = false;
            const int id = attr(reader, QStringLiteral("numFmtId")).toInt(&ok);
            if (ok)
                custom.insert(id, attr(reader, QStringLiteral("formatCode")));
        } else if (reader.isStartElement() && localName(reader) == QLatin1String("cellXfs")) {
            inCellXfs = true;
        } else if (reader.isEndElement() && localName(reader) == QLatin1String("cellXfs")) {
            inCellXfs = false;
        } else if (inCellXfs && reader.isStartElement() && localName(reader) == QLatin1String("xf")) {
            bool ok = false;
            const int id = attr(reader, QStringLiteral("numFmtId")).toInt(&ok);
            xfFormats.append(ok ? id : 0);
        }
    }
    QVector<QString> formats;
    for (int id : xfFormats)
        formats.append(ourFormat(id, custom));
    return formats;
}

QStringList readSharedStrings(const QByteArray &xml) {
    QStringList strings;
    if (xml.isEmpty())
        return strings;
    QXmlStreamReader reader(xml);
    QString current;
    bool inItem = false;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement() && localName(reader) == QLatin1String("si")) {
            inItem = true;
            current.clear();
        } else if (reader.isEndElement() && localName(reader) == QLatin1String("si")) {
            strings.append(current);
            inItem = false;
        } else if (inItem && reader.isStartElement() && localName(reader) == QLatin1String("t")) {
            current += reader.readElementText();
        }
    }
    return strings;
}

QHash<QString, QString> readRelationships(const QByteArray &xml) {
    QHash<QString, QString> targets;
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement() || localName(reader) != QLatin1String("Relationship"))
            continue;
        if (attr(reader, QStringLiteral("TargetMode")).compare(QLatin1String("External"), Qt::CaseInsensitive) == 0)
            continue;
        QString target = cleanPath(attr(reader, QStringLiteral("Target")));
        if (!target.startsWith(QLatin1String("xl/"), Qt::CaseInsensitive))
            target = QStringLiteral("xl/") + target;
        targets.insert(attr(reader, QStringLiteral("Id")), target);
    }
    return targets;
}

QString keepText(const QString &text) {
    if (text.isEmpty())
        return text;
    const SheetValue literal = evaluateLiteral(text, QLocale::c());
    if (literal.type == SheetValue::Text && !text.startsWith('='))
        return text;
    return QStringLiteral("'") + text;
}

void readColumns(QXmlStreamReader &reader, Sheet *sheet) {
    const int min = attr(reader, QStringLiteral("min")).toInt();
    const int max = attr(reader, QStringLiteral("max")).toInt();
    bool widthOk = false;
    const double width = attr(reader, QStringLiteral("width")).toDouble(&widthOk);
    if (min < 1 || !widthOk || width <= 0)
        return;
    const bool custom = attr(reader, QStringLiteral("customWidth")) == QLatin1String("1");
    if (!custom && max - min > 2)
        return;
    const int pixels = qBound(32, qRound(width * 8.0 + 5.0), 480);
    const int last = qMin(max, kMaxSheetColumns);
    for (int column = min - 1; column < last; ++column)
        sheet->columnWidths.insert(column, pixels);
}

void readSheet(const QByteArray &xml, const QStringList &shared, const QVector<QString> &styles, bool date1904, Sheet *sheet,
               Workbook *book, WorkbookError *error) {
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement())
            continue;
        const QString name = localName(reader);
        if (name == QLatin1String("col")) {
            readColumns(reader, sheet);
            continue;
        }
        if (name == QLatin1String("mergeCell")) {
            note(book, QStringLiteral("merged"));
            continue;
        }
        if (name != QLatin1String("c"))
            continue;
        const QString ref = attr(reader, QStringLiteral("r"));
        const QString type = attr(reader, QStringLiteral("t"));
        bool styleOk = false;
        const int style = attr(reader, QStringLiteral("s")).toInt(&styleOk);
        QString formula;
        QString value;
        QString inlineText;
        while (!(reader.isEndElement() && localName(reader) == QLatin1String("c")) && !reader.atEnd()) {
            reader.readNext();
            if (!reader.isStartElement())
                continue;
            if (localName(reader) == QLatin1String("f"))
                formula = reader.readElementText();
            else if (localName(reader) == QLatin1String("v"))
                value = reader.readElementText();
            else if (localName(reader) == QLatin1String("t"))
                inlineText += reader.readElementText();
        }
        int row = 0;
        int column = 0;
        if (!parseAddress(ref, &row, &column))
            continue;
        if (row >= kMaxSheetRows || column >= kMaxSheetColumns) {
            note(book, QStringLiteral("truncated"));
            continue;
        }
        Cell cell;
        if (!formula.isEmpty()) {
            cell.raw = formula.startsWith('=') ? formula : QStringLiteral("=") + formula;
            if (cell.raw.contains('!'))
                note(book, QStringLiteral("crosssheet"));
        } else if (type == QLatin1String("s")) {
            bool ok = false;
            const int index = value.toInt(&ok);
            cell.raw = ok && index >= 0 && index < shared.size() ? keepText(shared.at(index)) : QString();
        } else if (type == QLatin1String("inlineStr")) {
            cell.raw = keepText(inlineText);
        } else if (type == QLatin1String("b")) {
            cell.raw = value == QLatin1String("1") ? QStringLiteral("TRUE") : QStringLiteral("FALSE");
        } else if (type == QLatin1String("e")) {
            cell.raw = value.startsWith('=') ? value : QStringLiteral("=") + value;
        } else if (type == QLatin1String("str")) {
            cell.raw = keepText(value);
        } else {
            cell.raw = value;
        }
        if (styleOk && style >= 0 && style < styles.size())
            cell.format = styles.at(style);
        if (date1904 && cell.format == QLatin1String("date") && !cell.raw.startsWith('=')) {
            bool ok = false;
            const double serial = cell.raw.toDouble(&ok);
            if (ok)
                cell.raw = QString::number(serial + 1462.0, 'g', 15);
            else
                note(book, QStringLiteral("date1904"));
        } else if (date1904 && cell.format == QLatin1String("date")) {
            note(book, QStringLiteral("date1904"));
        }
        if (!cell.raw.isEmpty() || !cell.format.isEmpty())
            sheet->cells.insert(cellKey(row, column), cell);
    }
    if (reader.hasError() && sheet->cells.isEmpty())
        *error = WorkbookError::NotAWorkbook;
}

QString formatIndex(const QString &format) {
    const QString code = format.toLower();
    if (code == QLatin1String("percent"))
        return QStringLiteral("1");
    if (code == QLatin1String("currency"))
        return QStringLiteral("2");
    if (code == QLatin1String("date"))
        return QStringLiteral("3");
    if (code == QLatin1String("text"))
        return QStringLiteral("4");
    return QStringLiteral("0");
}

QString safeSheetName(QString name, int index, QSet<QString> *used) {
    for (QChar &ch : name) {
        if (ch == '[' || ch == ']' || ch == ':' || ch == '*' || ch == '?' || ch == '/' || ch == '\\')
            ch = ' ';
    }
    name = name.trimmed();
    if (name.isEmpty())
        name = QStringLiteral("Sheet %1").arg(index + 1);
    name = name.left(31);
    QString unique = name;
    int n = 2;
    while (used->contains(unique.toLower())) {
        const QString suffix = QStringLiteral(" %1").arg(n++);
        unique = name.left(31 - suffix.size()) + suffix;
    }
    used->insert(unique.toLower());
    return unique;
}

QString numberText(const QString &raw) {
    const SheetValue literal = evaluateLiteral(raw, QLocale());
    if (literal.type != SheetValue::Number)
        return raw;
    return QString::number(literal.number, 'g', 15);
}

QByteArray sheetXml(const Sheet &sheet) {
    QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
    QString cols;
    for (auto it = sheet.columnWidths.cbegin(); it != sheet.columnWidths.cend(); ++it) {
        if (it.value() <= 0)
            continue;
        const double width = qMax(1.0, (it.value() - 5) / 8.0);
        cols += QStringLiteral("<col min=\"");
        cols += QString::number(it.key() + 1);
        cols += QStringLiteral("\" max=\"");
        cols += QString::number(it.key() + 1);
        cols += QStringLiteral("\" width=\"");
        cols += QString::number(width, 'f', 4);
        cols += QStringLiteral("\" customWidth=\"1\"/>");
    }
    if (!cols.isEmpty())
        xml += QStringLiteral("<cols>") + cols + QStringLiteral("</cols>");
    xml += QStringLiteral("<sheetData>");
    QMap<int, QMap<int, Cell>> rows;
    for (auto it = sheet.cells.cbegin(); it != sheet.cells.cend(); ++it)
        rows[rowOfKey(it.key())].insert(columnOfKey(it.key()), it.value());
    for (auto row = rows.cbegin(); row != rows.cend(); ++row) {
        xml += QStringLiteral("<row r=\"");
        xml += QString::number(row.key() + 1);
        xml += QStringLiteral("\">");
        for (auto column = row.value().cbegin(); column != row.value().cend(); ++column) {
            const QString ref = addressOf(row.key(), column.key());
            const Cell &cell = column.value();
            const QString style = formatIndex(cell.format);
            xml += QStringLiteral("<c r=\"");
            xml += ref;
            xml += QStringLiteral("\" s=\"");
            xml += style;
            xml += QStringLiteral("\"");
            if (cell.raw.startsWith('=')) {
                xml += QStringLiteral("><f>");
                xml += xmlText(cell.raw.mid(1));
                xml += QStringLiteral("</f></c>");
            } else if (cell.raw.startsWith('\'')) {
                xml += QStringLiteral(" t=\"inlineStr\"><is><t>");
                xml += xmlText(cell.raw.mid(1));
                xml += QStringLiteral("</t></is></c>");
            } else {
                const bool boolean = cell.raw.compare(QLatin1String("TRUE"), Qt::CaseInsensitive) == 0
                                     || cell.raw.compare(QLatin1String("FALSE"), Qt::CaseInsensitive) == 0;
                const bool number = evaluateLiteral(cell.raw, QLocale()).type == SheetValue::Number
                                    && cell.format.compare(QLatin1String("text"), Qt::CaseInsensitive) != 0;
                if (number) {
                    xml += QStringLiteral("><v>");
                    xml += xmlText(numberText(cell.raw));
                    xml += QStringLiteral("</v></c>");
                } else if (boolean) {
                    xml += QStringLiteral(" t=\"b\"><v>");
                    xml += cell.raw.startsWith('T', Qt::CaseInsensitive) ? QStringLiteral("1") : QStringLiteral("0");
                    xml += QStringLiteral("</v></c>");
                } else {
                    xml += QStringLiteral(" t=\"inlineStr\"><is><t>");
                    xml += xmlText(cell.raw);
                    xml += QStringLiteral("</t></is></c>");
                }
            }
        }
        xml += QStringLiteral("</row>");
    }
    xml += QStringLiteral("</sheetData></worksheet>");
    return xml.toUtf8();
}

QByteArray workbookXml(const Workbook &book, const QStringList &names) {
    QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
        "<bookViews><workbookView activeTab=\"");
    xml += QString::number(qBound(0, book.active, qMax(0, names.size() - 1)));
    xml += QStringLiteral("\"/></bookViews><sheets>");
    for (int i = 0; i < names.size(); ++i) {
        xml += QStringLiteral("<sheet name=\"");
        xml += xmlText(names.at(i));
        xml += QStringLiteral("\" sheetId=\"");
        xml += QString::number(i + 1);
        xml += QStringLiteral("\" r:id=\"rId");
        xml += QString::number(i + 1);
        xml += QStringLiteral("\"/>");
    }
    xml += QStringLiteral("</sheets></workbook>");
    return xml.toUtf8();
}

QByteArray workbookRels(int sheets) {
    QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
    for (int i = 0; i < sheets; ++i) {
        xml += QStringLiteral("<Relationship Id=\"rId");
        xml += QString::number(i + 1);
        xml += QStringLiteral("\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet");
        xml += QString::number(i + 1);
        xml += QStringLiteral(".xml\"/>");
    }
    xml += QStringLiteral("<Relationship Id=\"rId");
    xml += QString::number(sheets + 1);
    xml += QStringLiteral("\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>");
    xml += QStringLiteral("</Relationships>");
    return xml.toUtf8();
}

QByteArray stylesXml() {
    return QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
        "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill>"
        "<fill><patternFill patternType=\"gray125\"/></fill></fills>"
        "<borders count=\"1\"><border/></borders>"
        "<cellXfs count=\"5\">"
        "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/>"
        "<xf numFmtId=\"9\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"7\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"14\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
        "<xf numFmtId=\"49\" fontId=\"0\" fillId=\"0\" borderId=\"0\" applyNumberFormat=\"1\"/>"
        "</cellXfs></styleSheet>");
}

QByteArray contentTypes(int sheets) {
    QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>");
    for (int i = 0; i < sheets; ++i) {
        xml += QStringLiteral("<Override PartName=\"/xl/worksheets/sheet");
        xml += QString::number(i + 1);
        xml += QStringLiteral(".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>");
    }
    xml += QStringLiteral("</Types>");
    return xml.toUtf8();
}

} // namespace

QStringList takeImportNotes(Workbook *book) {
    const QJsonArray notes = book->extra.value(notesKey()).toArray();
    book->extra.remove(notesKey());
    QStringList found;
    for (const QJsonValue &value : notes)
        found << value.toString();
    QStringList ordered;
    for (const char *code : {"charts", "macros", "pivot", "drawings", "merged", "crosssheet", "truncated", "date1904"}) {
        if (found.contains(QLatin1String(code)))
            ordered << QLatin1String(code);
    }
    return ordered;
}

void registerXlsxReader() {
    const auto read = [](const QString &, const QByteArray &bytes, Workbook *book, WorkbookError *error) {
        return readXlsx(bytes, book, error);
    };
    registerWorkbookReader(QStringLiteral("xlsx"), read);
    registerWorkbookReader(QStringLiteral("xlsm"), read);
}

bool readXlsx(const QByteArray &bytes, Workbook *book, WorkbookError *error) {
    *error = WorkbookError::None;
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    Zip zip(&buffer);
    if (!zip.ok() || !zip.has(QStringLiteral("xl/workbook.xml"))) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    Workbook loaded;
    loaded.versionRead = 2;
    if (zip.contains(QStringLiteral("vbaproject")))
        note(&loaded, QStringLiteral("macros"));
    if (zip.contains(QStringLiteral("pivottable")) || zip.contains(QStringLiteral("pivotcache")))
        note(&loaded, QStringLiteral("pivot"));
    if (zip.contains(QStringLiteral("/charts/")) || zip.contains(QStringLiteral("chartsheet")))
        note(&loaded, QStringLiteral("charts"));
    if (zip.contains(QStringLiteral("/drawings/")) || zip.contains(QStringLiteral("/media/")))
        note(&loaded, QStringLiteral("drawings"));

    const QHash<QString, QString> rels = readRelationships(zip.file(QStringLiteral("xl/_rels/workbook.xml.rels")));
    const QVector<QString> styles = readStyles(zip.file(QStringLiteral("xl/styles.xml")));
    const QStringList shared = readSharedStrings(zip.file(QStringLiteral("xl/sharedStrings.xml")));
    bool date1904 = false;
    int active = 0;
    QStringList sheetNames;
    QStringList sheetIds;
    QXmlStreamReader workbook(zip.file(QStringLiteral("xl/workbook.xml")));
    while (!workbook.atEnd()) {
        workbook.readNext();
        if (!workbook.isStartElement())
            continue;
        if (localName(workbook) == QLatin1String("workbookPr"))
            date1904 = attr(workbook, QStringLiteral("date1904")) == QLatin1String("1");
        else if (localName(workbook) == QLatin1String("workbookView"))
            active = attr(workbook, QStringLiteral("activeTab")).toInt();
        else if (localName(workbook) == QLatin1String("sheet")) {
            sheetNames.append(attr(workbook, QStringLiteral("name")));
            sheetIds.append(attr(workbook, QStringLiteral("id")));
        }
    }
    if (sheetNames.isEmpty()) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    for (int i = 0; i < sheetNames.size(); ++i) {
        const QString target = rels.value(sheetIds.value(i));
        if (target.isEmpty() || !zip.has(target)) {
            *error = WorkbookError::NotAWorkbook;
            return false;
        }
        Sheet sheet;
        sheet.name = sheetNames.at(i);
        if (sheet.name.isEmpty())
            sheet.name = QStringLiteral("Sheet %1").arg(i + 1);
        readSheet(zip.file(target), shared, styles, date1904, &sheet, &loaded, error);
        if (*error != WorkbookError::None)
            return false;
        loaded.sheets.append(sheet);
    }
    loaded.active = qBound(0, active, loaded.sheets.size() - 1);
    *book = loaded;
    return true;
}

QByteArray writeXlsx(const Workbook &book) {
    Workbook writing = book;
    if (writing.sheets.isEmpty()) {
        Sheet sheet;
        sheet.name = QStringLiteral("Sheet 1");
        writing.sheets.append(sheet);
    }
    QStringList names;
    QSet<QString> used;
    for (int i = 0; i < writing.sheets.size(); ++i)
        names << safeSheetName(writing.sheets.at(i).name, i, &used);

    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    QZipWriter zip(&buffer);
    zip.setCompressionPolicy(QZipWriter::AutoCompress);
    zip.addFile(QStringLiteral("[Content_Types].xml"), contentTypes(writing.sheets.size()));
    zip.addFile(QStringLiteral("_rels/.rels"),
                QByteArrayLiteral(
                    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                    "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
                    "</Relationships>"));
    zip.addFile(QStringLiteral("xl/workbook.xml"), workbookXml(writing, names));
    zip.addFile(QStringLiteral("xl/_rels/workbook.xml.rels"), workbookRels(writing.sheets.size()));
    zip.addFile(QStringLiteral("xl/styles.xml"), stylesXml());
    for (int i = 0; i < writing.sheets.size(); ++i)
        zip.addFile(QStringLiteral("xl/worksheets/sheet%1.xml").arg(i + 1), sheetXml(writing.sheets.at(i)));
    zip.close();
    return buffer.data();
}
