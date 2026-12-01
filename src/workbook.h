#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

// The on-disk workbook. Version 1 is one grid of strings. Version 2 is several
// sheets, and a cell can carry a display format plus any keys this build does
// not know, which are kept and written back. See docs/workbook.md.
struct Cell {
    QString raw;
    QString format;
    QJsonObject extra;

    bool operator==(const Cell &other) const {
        return raw == other.raw && format == other.format && extra == other.extra;
    }
    bool operator!=(const Cell &other) const { return !(*this == other); }
};

struct Sheet {
    QString name;
    int freezeRows = 0;
    int freezeColumns = 0;
    QHash<int, int> columnWidths;
    QHash<quint64, Cell> cells;
    QJsonObject extra;

    bool operator==(const Sheet &other) const {
        return name == other.name && freezeRows == other.freezeRows && freezeColumns == other.freezeColumns
               && columnWidths == other.columnWidths && cells == other.cells && extra == other.extra;
    }
    bool operator!=(const Sheet &other) const { return !(*this == other); }
};

struct Workbook {
    QVector<Sheet> sheets;
    int active = 0;
    int versionRead = 2;
    QJsonObject extra;

    bool operator==(const Workbook &other) const {
        return active == other.active && sheets == other.sheets && extra == other.extra;
    }
    bool operator!=(const Workbook &other) const { return !(*this == other); }
};

enum class WorkbookError { None, NotAWorkbook, TooNew, BadAddress, TooBig };

inline quint64 cellKey(int row, int column) {
    return (quint64(column) << 32) | quint64(static_cast<unsigned>(row));
}
inline int rowOfKey(quint64 id) { return int(id & 0xffffffffu); }
inline int columnOfKey(quint64 id) { return int(id >> 32); }

// suffix is without the dot, lower case. A reader for "xlsx" is how an Excel
// importer joins without editing open(). Built-in "omasheet" and "csv" win.
using WorkbookReader = bool (*)(const QString &path, const QByteArray &bytes, Workbook *book, WorkbookError *error);

void registerWorkbookReader(const QString &suffix, WorkbookReader reader);
bool workbookReaderRegistered(const QString &suffix);
bool readRegisteredWorkbook(const QString &suffix, const QString &path, const QByteArray &bytes, Workbook *book,
                            WorkbookError *error);

QByteArray writeWorkbook(const Workbook &book);
bool readWorkbook(const QByteArray &bytes, Workbook *book, WorkbookError *error);

constexpr int kDefaultColumnWidth = 112;
constexpr int kMaxSheetRows = 10000;
constexpr int kMaxSheetColumns = 256;
