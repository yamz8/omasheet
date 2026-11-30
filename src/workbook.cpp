#include "workbook.h"

#include "formula.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {
QHash<QString, WorkbookReader> &readers() {
    static QHash<QString, WorkbookReader> table;
    return table;
}

QJsonObject cellJson(const Cell &cell) {
    QJsonObject object = cell.extra;
    object.insert(QStringLiteral("raw"), cell.raw);
    if (!cell.format.isEmpty() && cell.format.compare(QLatin1String("general"), Qt::CaseInsensitive) != 0)
        object.insert(QStringLiteral("format"), cell.format);
    else
        object.remove(QStringLiteral("format"));
    return object;
}

Cell cellFromJson(const QJsonValue &value, bool *ok) {
    Cell cell;
    *ok = true;
    if (value.isString()) {
        cell.raw = value.toString();
        return cell;
    }
    if (!value.isObject()) {
        *ok = false;
        return cell;
    }
    QJsonObject object = value.toObject();
    if (!object.value(QStringLiteral("raw")).isString() && object.contains(QStringLiteral("raw"))) {
        *ok = false;
        return cell;
    }
    cell.raw = object.value(QStringLiteral("raw")).toString();
    cell.format = object.value(QStringLiteral("format")).toString();
    object.remove(QStringLiteral("raw"));
    object.remove(QStringLiteral("format"));
    cell.extra = object;
    return cell;
}

bool readCells(const QJsonObject &cells, Sheet *sheet, WorkbookError *error) {
    for (auto it = cells.begin(); it != cells.end(); ++it) {
        int row = 0;
        int column = 0;
        bool ok = false;
        const Cell cell = cellFromJson(it.value(), &ok);
        if (!ok || !parseAddress(it.key(), &row, &column)) {
            *error = WorkbookError::BadAddress;
            return false;
        }
        if (row >= kMaxSheetRows || column >= kMaxSheetColumns) {
            *error = WorkbookError::TooBig;
            return false;
        }
        if (!cell.raw.isEmpty() || !cell.format.isEmpty() || !cell.extra.isEmpty())
            sheet->cells.insert(cellKey(row, column), cell);
    }
    return true;
}

QJsonObject widthsJson(const QHash<int, int> &widths) {
    QJsonObject object;
    for (auto it = widths.cbegin(); it != widths.cend(); ++it) {
        if (it.value() > 0 && it.value() != kDefaultColumnWidth)
            object.insert(columnName(it.key()), it.value());
    }
    return object;
}

bool readWidths(const QJsonObject &object, Sheet *sheet, WorkbookError *error) {
    for (auto it = object.begin(); it != object.end(); ++it) {
        int row = 0;
        int column = 0;
        if (!parseAddress(it.key() + QStringLiteral("1"), &row, &column) || !it.value().isDouble()) {
            *error = WorkbookError::BadAddress;
            return false;
        }
        const int width = it.value().toInt();
        if (width > 0)
            sheet->columnWidths.insert(column, width);
    }
    return true;
}

QJsonObject sheetJson(const Sheet &sheet) {
    QJsonObject object = sheet.extra;
    object.insert(QStringLiteral("name"), sheet.name);
    if (sheet.freezeRows > 0)
        object.insert(QStringLiteral("freezeRows"), sheet.freezeRows);
    else
        object.remove(QStringLiteral("freezeRows"));
    if (sheet.freezeColumns > 0)
        object.insert(QStringLiteral("freezeColumns"), sheet.freezeColumns);
    else
        object.remove(QStringLiteral("freezeColumns"));
    const QJsonObject widths = widthsJson(sheet.columnWidths);
    if (widths.isEmpty())
        object.remove(QStringLiteral("columns"));
    else
        object.insert(QStringLiteral("columns"), widths);
    QJsonObject cells;
    for (auto it = sheet.cells.cbegin(); it != sheet.cells.cend(); ++it)
        cells.insert(addressOf(rowOfKey(it.key()), columnOfKey(it.key())), cellJson(it.value()));
    object.insert(QStringLiteral("cells"), cells);
    return object;
}

bool readSheet(const QJsonObject &object, Sheet *sheet, WorkbookError *error) {
    *sheet = Sheet();
    sheet->name = object.value(QStringLiteral("name")).toString();
    sheet->freezeRows = object.value(QStringLiteral("freezeRows")).toInt();
    sheet->freezeColumns = object.value(QStringLiteral("freezeColumns")).toInt();
    if (object.value(QStringLiteral("columns")).isObject()
        && !readWidths(object.value(QStringLiteral("columns")).toObject(), sheet, error))
        return false;
    if (!object.value(QStringLiteral("cells")).isObject()
        || !readCells(object.value(QStringLiteral("cells")).toObject(), sheet, error)) {
        if (*error == WorkbookError::None)
            *error = WorkbookError::NotAWorkbook;
        return false;
    }
    sheet->extra = object;
    for (const QString &key : {QStringLiteral("name"), QStringLiteral("freezeRows"), QStringLiteral("freezeColumns"),
                               QStringLiteral("columns"), QStringLiteral("cells")})
        sheet->extra.remove(key);
    return true;
}
}

void registerWorkbookReader(const QString &suffix, WorkbookReader reader) {
    readers().insert(suffix.toLower(), reader);
}

bool workbookReaderRegistered(const QString &suffix) {
    return readers().contains(suffix.toLower());
}

bool readRegisteredWorkbook(const QString &suffix, const QString &path, const QByteArray &bytes, Workbook *book,
                            WorkbookError *error) {
    const auto it = readers().constFind(suffix.toLower());
    if (it == readers().cend())
        return false;
    return it.value()(path, bytes, book, error);
}

QByteArray writeWorkbook(const Workbook &book) {
    QJsonArray sheets;
    for (const Sheet &sheet : book.sheets)
        sheets.append(sheetJson(sheet));
    QJsonObject root = book.extra;
    root.insert(QStringLiteral("format"), QStringLiteral("omasheet"));
    root.insert(QStringLiteral("version"), 2);
    root.insert(QStringLiteral("active"), qBound(0, book.active, qMax(0, book.sheets.size() - 1)));
    root.insert(QStringLiteral("sheets"), sheets);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool readWorkbook(const QByteArray &bytes, Workbook *book, WorkbookError *error) {
    *error = WorkbookError::None;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    const QJsonObject root = document.object();
    const int version = root.value(QStringLiteral("version")).toInt();
    if (version != 1 && version != 2) {
        *error = WorkbookError::TooNew;
        return false;
    }
    Workbook loaded;
    loaded.versionRead = version;
    loaded.extra = root;
    loaded.extra.remove(QStringLiteral("format"));
    loaded.extra.remove(QStringLiteral("version"));
    loaded.extra.remove(QStringLiteral("active"));
    loaded.extra.remove(QStringLiteral("sheets"));
    loaded.extra.remove(QStringLiteral("cells"));
    if (version == 1) {
        Sheet sheet;
        sheet.name = QStringLiteral("Sheet 1");
        if (!root.value(QStringLiteral("cells")).isObject()
            || !readCells(root.value(QStringLiteral("cells")).toObject(), &sheet, error)) {
            if (*error == WorkbookError::None)
                *error = WorkbookError::NotAWorkbook;
            return false;
        }
        loaded.sheets.append(sheet);
        *book = loaded;
        return true;
    }
    const QJsonArray sheets = root.value(QStringLiteral("sheets")).toArray();
    if (sheets.isEmpty()) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    for (const QJsonValue &value : sheets) {
        if (!value.isObject()) {
            *error = WorkbookError::NotAWorkbook;
            return false;
        }
        Sheet sheet;
        if (!readSheet(value.toObject(), &sheet, error))
            return false;
        if (sheet.name.isEmpty())
            sheet.name = QStringLiteral("Sheet %1").arg(loaded.sheets.size() + 1);
        loaded.sheets.append(sheet);
    }
    loaded.active = qBound(0, root.value(QStringLiteral("active")).toInt(), loaded.sheets.size() - 1);
    *book = loaded;
    return true;
}
