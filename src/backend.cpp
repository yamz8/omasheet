#include "backend.h"

#include "formats.h"
#include "xls.h"
#include "xlsx.h"

#include <QClipboard>
#include <QMimeData>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

namespace {

QStringList parseCsvRow(const QString &line, bool *unclosed) {
    QStringList fields;
    QString field;
    bool quoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (quoted) {
            if (c == '"') {
                if (i + 1 < line.size() && line.at(i + 1) == '"') {
                    field += '"';
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                field += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            fields << field;
            field.clear();
        } else {
            field += c;
        }
    }
    fields << field;
    *unclosed = quoted;
    return fields;
}

QList<QStringList> parseCsv(const QString &text) {
    QList<QStringList> rows;
    QString line;
    bool quoted = false;
    auto flush = [&] {
        bool unclosed = false;
        rows << parseCsvRow(line, &unclosed);
        Q_UNUSED(unclosed);
        line.clear();
    };
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (c == '"') {
            line += c;
            if (quoted && i + 1 < text.size() && text.at(i + 1) == '"') {
                line += text.at(++i);
                continue;
            }
            quoted = !quoted;
        } else if ((c == '\n' || c == '\r') && !quoted) {
            if (c == '\r' && i + 1 < text.size() && text.at(i + 1) == '\n')
                ++i;
            flush();
        } else {
            line += c;
        }
    }
    if (!line.isEmpty() || !rows.isEmpty())
        flush();
    if (!rows.isEmpty() && rows.last().size() == 1 && rows.last().first().isEmpty() && text.endsWith('\n'))
        rows.removeLast();
    return rows;
}

QString csvField(const QString &value, bool guard) {
    QString out = value;
    // A computed text value that starts with one of these is a formula when a
    // spreadsheet opens the CSV. Saved formulas are not guarded: they must
    // still be formulas when the CSV is opened again. Numbers keep their sign.
    if (guard && !out.isEmpty() && QStringLiteral("=+-@").contains(out.at(0)))
        out.prepend('\'');
    if (out.contains('"') || out.contains(',') || out.contains('\n') || out.contains('\r')) {
        out.replace('"', "\"\"");
        return '"' + out + '"';
    }
    return out;
}

} // namespace

Backend::Backend(QObject *parent) : QAbstractTableModel(parent) {
    // Keeps the Excel reader linked in. A static library would otherwise drop it.
    registerXlsxReader();
    registerXlsReader();
    resetSheet();
    m_savedBook = m_book;
}

int Backend::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_rows;
}

int Backend::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_columns;
}

QVariant Backend::data(const QModelIndex &index, int role) const {
    if (!index.isValid())
        return {};
    const SheetValue value = valueAt(index.row(), index.column());
    switch (role) {
    case Qt::DisplayRole:
        return formatCell(value, cells().value(key(index.row(), index.column())).format, QLocale());
    case RawRole:
        return rawAt(index.row(), index.column());
    case NumericRole:
        return value.type == SheetValue::Number || value.type == SheetValue::Boolean;
    case FaultRole:
        return value.isError();
    default:
        return {};
    }
}

QHash<int, QByteArray> Backend::roleNames() const {
    return {{Qt::DisplayRole, "display"}, {RawRole, "raw"}, {NumericRole, "numeric"}, {FaultRole, "fault"}};
}

QString Backend::address() const {
    return addressOf(m_currentRow, m_currentColumn);
}

QString Backend::rawText() const {
    return rawAt(m_currentRow, m_currentColumn);
}

QString Backend::displayText() const {
    return valueAt(m_currentRow, m_currentColumn).display(QLocale());
}

QString Backend::documentName() const {
    return m_path.isEmpty() ? tr("Untitled") : QFileInfo(m_path).fileName();
}

QString Backend::windowTitle() const {
    return documentName();
}

QString Backend::importNote(const QString &code) const {
    if (code == QLatin1String("charts"))
        return tr("charts");
    if (code == QLatin1String("macros"))
        return tr("macros");
    if (code == QLatin1String("pivot"))
        return tr("pivot tables");
    if (code == QLatin1String("drawings"))
        return tr("drawings");
    if (code == QLatin1String("merged"))
        return tr("merged cells");
    if (code == QLatin1String("truncated"))
        return tr("cells past the sheet limit");
    if (code == QLatin1String("date1904"))
        return tr("the 1904 date system");
    return {};
}

QString Backend::selectionStatus() const {
    const Box box = selection();
    double sum = 0;
    int numbers = 0;
    // Walk stored cells, not every coordinate. Select-all on a 10000-row sheet
    // would otherwise evaluate millions of empty cells on each status update.
    for (auto it = cells().cbegin(); it != cells().cend(); ++it) {
        const int row = rowOf(it.key());
        const int column = columnOf(it.key());
        if (row < box.top || row > box.bottom || column < box.left || column > box.right)
            continue;
        const SheetValue value = valueAt(row, column);
        if (value.type != SheetValue::Number)
            continue;
        sum += value.number;
        ++numbers;
    }
    const QString count = tr("%Ln cells", "", selectionCount());
    if (numbers == 0)
        return count;
    return tr("Sum %1 · %2").arg(SheetValue::fromNumber(sum).display(QLocale()), count);
}

QString Backend::status() const {
    if (m_editing)
        return tr("Editing %1").arg(address());
    if (m_notice == Notice::Failed)
        return m_noticeArg;
    if (m_notice == Notice::Saved)
        return tr("Saved %1").arg(m_noticeArg);
    if (m_notice == Notice::Info)
        return m_noticeArg;
    if (m_notice == Notice::Opened) {
        if (m_ownsFile)
            return tr("Opened %1").arg(m_noticeArg);
        QStringList notes;
        for (const QString &code : m_openNotes) {
            const QString text = importNote(code);
            if (!text.isEmpty())
                notes << text;
        }
        if (notes.isEmpty())
            return tr("Opened %1. The original is left unchanged.").arg(m_noticeArg);
        return tr("Opened %1. Left out: %2. The original is left unchanged.").arg(m_noticeArg, notes.join(QStringLiteral(", ")));
    }
    if (selectionCount() > 1)
        return selectionStatus();
    const SheetValue value = valueAt(m_currentRow, m_currentColumn);
    if (value.isError())
        return tr("Error in %1: %2").arg(address(), value.text);
    const QString raw = rawText();
    if (raw.startsWith('=') && !value.display(QLocale()).isEmpty())
        return tr("%1 is %2").arg(address(), value.display(QLocale()));
    return tr("Ready");
}

bool Backend::statusIsError() const {
    if (m_editing)
        return false;
    if (m_notice == Notice::Failed)
        return true;
    return valueAt(m_currentRow, m_currentColumn).isError();
}

QUrl Backend::suggestedSaveUrl() const {
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString folder = documents.isEmpty() ? QDir::homePath() : documents;
    if (!m_path.isEmpty() && m_ownsFile)
        return QUrl::fromLocalFile(m_path);
    if (!m_path.isEmpty()) {
        const QFileInfo info(m_path);
        return QUrl::fromLocalFile(QDir(info.absolutePath()).filePath(info.completeBaseName() + QStringLiteral(".omasheet")));
    }
    return QUrl::fromLocalFile(QDir(folder).filePath(tr("Untitled") + QStringLiteral(".omasheet")));
}

void Backend::place(int row, int column, bool keepAnchor) {
    row = qBound(0, row, kMaxRows - 1);
    column = qBound(0, column, kMaxColumns - 1);
    ensureSize(qMax(kMinRows, row + (row >= m_rows - 1 ? 8 : 1)),
               qMax(kMinColumns, column + (column >= m_columns - 1 ? 4 : 1)));
    row = qMin(row, m_rows - 1);
    column = qMin(column, m_columns - 1);
    const int anchorRow = keepAnchor ? m_anchorRow : row;
    const int anchorColumn = keepAnchor ? m_anchorColumn : column;
    if (row == m_currentRow && column == m_currentColumn && anchorRow == m_anchorRow && anchorColumn == m_anchorColumn)
        return;
    m_anchorRow = anchorRow;
    m_anchorColumn = anchorColumn;
    m_currentRow = row;
    m_currentColumn = column;
    if (m_notice != Notice::None)
        setNotice(Notice::None);
    touchCurrent();
}

void Backend::setCurrent(int row, int column) {
    place(row, column, false);
}

void Backend::move(int dRow, int dColumn) {
    setCurrent(m_currentRow + dRow, m_currentColumn + dColumn);
}

void Backend::extend(int dRow, int dColumn) {
    place(m_currentRow + dRow, m_currentColumn + dColumn, true);
}

void Backend::extendTo(int row, int column) {
    place(row, column, true);
}

void Backend::selectSpan(int anchorRow, int anchorColumn, int row, int column) {
    if (row == m_currentRow && column == m_currentColumn && anchorRow == m_anchorRow && anchorColumn == m_anchorColumn)
        return;
    m_anchorRow = anchorRow;
    m_anchorColumn = anchorColumn;
    m_currentRow = row;
    m_currentColumn = column;
    if (m_notice != Notice::None)
        setNotice(Notice::None);
    touchCurrent();
}

void Backend::selectRow(int row) {
    if (row < 0 || row >= m_rows)
        return;
    selectSpan(row, 0, row, m_columns - 1);
}

void Backend::selectColumn(int column) {
    if (column < 0 || column >= m_columns)
        return;
    selectSpan(0, column, m_rows - 1, column);
}

void Backend::selectAll() {
    selectSpan(0, 0, m_rows - 1, m_columns - 1);
}

Backend::Box Backend::selection() const {
    return {qMin(m_anchorRow, m_currentRow), qMax(m_anchorRow, m_currentRow), qMin(m_anchorColumn, m_currentColumn),
            qMax(m_anchorColumn, m_currentColumn)};
}

int Backend::selectionCount() const {
    const Box box = selection();
    return (box.bottom - box.top + 1) * (box.right - box.left + 1);
}

void Backend::setEditing(bool editing) {
    if (m_editing == editing)
        return;
    m_editing = editing;
    emit editingChanged();
    emit statusChanged();
}

void Backend::commit(const QString &text) {
    setEditing(false);
    setCell(m_currentRow, m_currentColumn, text);
}

void Backend::clearCurrent() {
    setEditing(false);
    const Box box = selection();
    QVector<Change> changes;
    for (int row = box.top; row <= box.bottom; ++row) {
        for (int column = box.left; column <= box.right; ++column) {
            const QString before = rawAt(row, column);
            if (!before.isEmpty())
                changes.append({row, column, before, {}});
        }
    }
    commitChanges(std::move(changes));
}

void Backend::setCell(int row, int column, const QString &text) {
    if (row < 0 || column < 0 || row >= kMaxRows || column >= kMaxColumns)
        return;
    ensureSize(qMax(m_rows, row + 1), qMax(m_columns, column + 1));
    const QString before = rawAt(row, column);
    if (before == text)
        return;
    push({{row, column, before, text}});
    writeCell(row, column, text);
    if (m_notice != Notice::None)
        setNotice(Notice::None);
    refreshDirty();
    emit dataChanged(index(0, 0), index(m_rows - 1, m_columns - 1));
    touchCurrent();
    emit historyChanged();
}

QString Backend::cellRaw(int row, int column) const {
    return rawAt(row, column);
}

QList<QPair<int, int>> Backend::filledCells() const {
    QList<QPair<int, int>> found;
    found.reserve(cells().size());
    for (auto it = cells().cbegin(); it != cells().cend(); ++it)
        found.append({rowOf(it.key()), columnOf(it.key())});
    std::sort(found.begin(), found.end());
    return found;
}

QString Backend::cellDisplay(int row, int column) const {
    return formatCell(valueAt(row, column), cells().value(key(row, column)).format, QLocale());
}

void Backend::undo() {
    if (m_undo.isEmpty())
        return;
    const Step step = m_undo.takeLast();
    apply(step.changes, true);
    m_redo.append(step);
    emit historyChanged();
}

void Backend::redo() {
    if (m_redo.isEmpty())
        return;
    const Step step = m_redo.takeLast();
    apply(step.changes, false);
    m_undo.append(step);
    emit historyChanged();
}

void Backend::copy() {
    if (!QGuiApplication::clipboard())
        return;
    const Box box = selection();
    QString text;
    for (int row = box.top; row <= box.bottom; ++row) {
        if (row != box.top)
            text += '\n';
        for (int column = box.left; column <= box.right; ++column) {
            if (column != box.left)
                text += '\t';
            text += rawAt(row, column);
        }
    }
    // The origin is how paste shifts relative references. Text from another app
    // has no origin, so those formulas stay as copied.
    auto *data = new QMimeData;
    data->setText(text);
    data->setData(QStringLiteral("application/x-omasheet-origin"),
                  QByteArray::number(box.top) + ',' + QByteArray::number(box.left));
    QGuiApplication::clipboard()->setMimeData(data);
}

void Backend::fillDown() {
    fill(true);
}

void Backend::fillRight() {
    fill(false);
}

void Backend::insertRows() {
    shiftGrid(true, selection().top, selection().bottom - selection().top + 1, false);
}

void Backend::deleteRows() {
    const Box box = selection();
    if (shiftGrid(true, box.top, box.bottom - box.top + 1, true))
        place(qMin(box.top, m_rows - 1), m_currentColumn, false);
}

void Backend::insertColumns() {
    shiftGrid(false, selection().left, selection().right - selection().left + 1, false);
}

void Backend::deleteColumns() {
    const Box box = selection();
    if (shiftGrid(false, box.left, box.right - box.left + 1, true))
        place(m_currentRow, qMin(box.left, m_columns - 1), false);
}

void Backend::cut() {
    copy();
    clearCurrent();
}

void Backend::paste() {
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (!clipboard)
        return;
    const QString text = clipboard->text();
    if (text.isEmpty())
        return;
    int originRow = -1;
    int originColumn = -1;
    if (const QMimeData *mime = clipboard->mimeData()) {
        const QByteArray origin = mime->data(QStringLiteral("application/x-omasheet-origin"));
        const int comma = origin.indexOf(',');
        if (comma > 0 && mime->text() == text) {
            bool rowOk = false;
            bool columnOk = false;
            const int row = origin.left(comma).toInt(&rowOk);
            const int column = origin.mid(comma + 1).toInt(&columnOk);
            if (rowOk && columnOk) {
                originRow = row;
                originColumn = column;
            }
        }
    }
    const int dRow = originRow < 0 ? 0 : m_currentRow - originRow;
    const int dColumn = originColumn < 0 ? 0 : m_currentColumn - originColumn;
    QVector<Change> changes;
    const QStringList lines = text.split('\n');
    for (int r = 0; r < lines.size(); ++r) {
        QString line = lines.at(r);
        if (r == lines.size() - 1 && line.isEmpty())
            break;
        if (line.endsWith('\r'))
            line.chop(1);
        const QStringList fields = line.split('\t');
        for (int c = 0; c < fields.size(); ++c) {
            const int row = m_currentRow + r;
            const int column = m_currentColumn + c;
            if (row >= kMaxRows || column >= kMaxColumns)
                continue;
            const QString adjusted = originRow < 0 ? fields.at(c) : shiftReferences(fields.at(c), dRow, dColumn);
            const QString before = rawAt(row, column);
            if (before == adjusted)
                continue;
            changes.append({row, column, before, adjusted});
        }
    }
    if (changes.isEmpty())
        return;
    int maxRow = m_rows;
    int maxColumn = m_columns;
    for (const Change &change : changes) {
        maxRow = qMax(maxRow, change.row + 1);
        maxColumn = qMax(maxColumn, change.column + 1);
    }
    ensureSize(maxRow, maxColumn);
    push(changes);
    for (const Change &change : changes)
        writeCell(change.row, change.column, change.after);
    if (m_notice != Notice::None)
        setNotice(Notice::None);
    refreshDirty();
    emit dataChanged(index(0, 0), index(m_rows - 1, m_columns - 1));
    touchCurrent();
    emit historyChanged();
}

void Backend::newSheet() {
    beginResetModel();
    resetSheet();
    m_savedBook = m_book;
    m_path.clear();
    endResetModel();
    refreshDirty();
    setNotice(Notice::None);
    emit fileChanged();
    emit geometryChanged();
    emit historyChanged();
    emit sheetsChanged();
    emit viewChanged();
    touchCurrent();
}

bool Backend::save() {
    if (!ownsFile())
        return false;
    return saveTo(m_path);
}

bool Backend::saveTo(const QString &path) {
    if (path.isEmpty())
        return false;
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool csv = suffix == QLatin1String("csv");
    const bool xlsx = suffix == QLatin1String("xlsx") || suffix == QLatin1String("xlsm");
    QString error;
    const QByteArray bytes = csv ? csvText(false).toUtf8() : xlsx ? writeXlsx(m_book) : toJson();
    if (!writeBytes(path, bytes, &error)) {
        setNotice(Notice::Failed, tr("Could not save %1: %2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    m_path = path;
    m_ownsFile = true;
    m_savedBook = m_book;
    refreshDirty();
    setNotice(Notice::Saved, QFileInfo(path).fileName());
    emit fileChanged();
    return true;
}

bool Backend::openPath(const QString &path) {
    QFile file(path);
    if (!file.exists()) {
        setNotice(Notice::Failed, tr("Could not open %1: file not found").arg(QFileInfo(path).fileName()));
        return false;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        setNotice(Notice::Failed, tr("Could not open %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
        return false;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFile::NoError) {
        setNotice(Notice::Failed, tr("Could not open %1: %2").arg(QFileInfo(path).fileName(), file.errorString()));
        return false;
    }
    QString error;
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("xlsb")) {
        setNotice(Notice::Failed, tr("Omasheet opens .xlsx, not %1").arg(QStringLiteral(".") + suffix));
        return false;
    }
    const bool hasReader = suffix != QLatin1String("omasheet") && suffix != QLatin1String("csv")
                           && workbookReaderRegistered(suffix);
    Workbook imported;
    WorkbookError importedError = WorkbookError::None;
    const bool registered = hasReader && readRegisteredWorkbook(suffix, path, bytes, &imported, &importedError);
    const bool csv = !hasReader && (suffix == QLatin1String("csv")
                                    || (!bytes.trimmed().startsWith('{') && suffix != QLatin1String("omasheet")));
    beginResetModel();
    resetSheet();
    bool ok = false;
    if (hasReader) {
        if (registered && importedError == WorkbookError::None && !imported.sheets.isEmpty()) {
            m_book = imported;
            ok = true;
        } else {
            error = workbookError(importedError == WorkbookError::None ? WorkbookError::NotAWorkbook : importedError);
        }
    } else {
        ok = csv ? loadCsv(QString::fromUtf8(bytes), &error) : loadJson(bytes, &error);
    }
    if (!ok) {
        resetSheet();
        endResetModel();
        setNotice(Notice::Failed, tr("Could not open %1: %2").arg(QFileInfo(path).fileName(), error));
        emit fileChanged();
        return false;
    }
    m_path = path;
    // Excel is an import. Saving in place would drop charts and macros, so the
    // next save asks for an Omasheet file and leaves the original alone.
    m_ownsFile = suffix != QLatin1String("xlsx") && suffix != QLatin1String("xlsm") && suffix != QLatin1String("xls");
    m_openNotes = m_ownsFile ? QStringList() : takeImportNotes(&m_book);
    if (m_book.versionRead == 1 && !m_book.sheets.isEmpty())
        m_book.sheets[0].name = QFileInfo(path).completeBaseName();
    m_savedBook = m_book;
    fitToCells();
    m_currentRow = 0;
    m_currentColumn = 0;
    m_anchorRow = 0;
    m_anchorColumn = 0;
    endResetModel();
    refreshDirty();
    setNotice(Notice::Opened, QFileInfo(path).fileName());
    emit fileChanged();
    emit geometryChanged();
    emit historyChanged();
    emit sheetsChanged();
    emit viewChanged();
    touchCurrent();
    return true;
}

bool Backend::openUrl(const QUrl &url) {
    if (!url.isLocalFile()) {
        report(tr("Could not open %1: file not found").arg(url.toString()));
        return false;
    }
    return openPath(url.toLocalFile());
}

bool Backend::saveUrl(const QUrl &url) {
    if (!url.isLocalFile()) {
        report(tr("Could not save %1: file not found").arg(url.toString()));
        return false;
    }
    QString path = url.toLocalFile();
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".omasheet");
    return saveTo(path);
}

bool Backend::exportCsv(const QString &path) {
    QString error;
    if (!writeBytes(path, csvText(true).toUtf8(), &error)) {
        setNotice(Notice::Failed, tr("Could not export %1: %2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    setNotice(Notice::Saved, QFileInfo(path).fileName());
    return true;
}

QStringList Backend::checkPath(const QString &path) {
    Backend sheet;
    if (!sheet.openPath(path))
        return {sheet.status()};
    QStringList problems;
    for (int i = 0; i < sheet.m_book.sheets.size(); ++i) {
        sheet.m_book.active = i;
        sheet.m_cache.clear();
        for (auto it = sheet.cells().cbegin(); it != sheet.cells().cend(); ++it) {
            if (!it.value().raw.startsWith('='))
                continue;
            const SheetValue value = sheet.valueAt(rowOf(it.key()), columnOf(it.key()));
            if (value.isError())
                problems << sheet.m_book.sheets.at(i).name + "!" + addressOf(rowOf(it.key()), columnOf(it.key())) + ": "
                         + value.text;
        }
    }
    return problems;
}

void Backend::report(const QString &message) {
    setNotice(Notice::Failed, message);
}

void Backend::retranslate() {
    m_cache.clear();
    if (m_rows > 0 && m_columns > 0)
        emit dataChanged(index(0, 0), index(m_rows - 1, m_columns - 1));
    emit fileChanged();
    emit statusChanged();
    touchCurrent();
}

Sheet &Backend::active() {
    return m_book.sheets[m_book.active];
}

const Sheet &Backend::active() const {
    return m_book.sheets[m_book.active];
}

QHash<quint64, Cell> &Backend::cells() {
    return active().cells;
}

const QHash<quint64, Cell> &Backend::cells() const {
    return active().cells;
}

quint64 Backend::key(int row, int column) {
    return cellKey(row, column);
}

int Backend::rowOf(quint64 id) {
    return int(id & 0xffffffffu);
}

int Backend::columnOf(quint64 id) {
    return int(id >> 32);
}

QString Backend::rawAt(int row, int column) const {
    return cells().value(key(row, column)).raw;
}

SheetValue Backend::valueAt(int row, int column) const {
    QSet<QString> visiting;
    return valueOn(m_book.active, row, column, visiting);
}

int Backend::sheetIndex(const QString &name) const {
    for (int i = 0; i < m_book.sheets.size(); ++i) {
        if (m_book.sheets.at(i).name.compare(name, Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

SheetValue Backend::valueOn(int sheet, int row, int column, QSet<QString> &visiting) const {
    if (sheet < 0 || sheet >= m_book.sheets.size() || row < 0 || column < 0)
        return SheetValue::error(QStringLiteral("#REF!"));
    const QString id = QString::number(sheet) + QLatin1Char(':') + QString::number(row) + QLatin1Char(':')
                       + QString::number(column);
    if (visiting.contains(id))
        return SheetValue::error(QStringLiteral("#CYCLE!"));
    const auto cached = m_cache.constFind(id);
    if (cached != m_cache.cend())
        return cached.value();
    visiting.insert(id);
    const QString raw = m_book.sheets.at(sheet).cells.value(cellKey(row, column)).raw;
    SheetValue value;
    if (raw.isEmpty())
        value = SheetValue::empty();
    else if (raw.startsWith('=')) {
        value = evaluateFormula(
            raw, [&](int r, int c) { return valueOn(sheet, r, c, visiting); }, QLocale(),
            [&](const QString &name, int r, int c) { return valueOn(sheetIndex(name), r, c, visiting); });
    } else {
        value = evaluateLiteral(raw, QLocale());
    }
    visiting.remove(id);
    m_cache.insert(id, value);
    return value;
}

void Backend::commitChanges(QVector<Change> changes) {
    QVector<Change> kept;
    kept.reserve(changes.size());
    for (const Change &change : changes) {
        if (change.row < 0 || change.column < 0 || change.row >= kMaxRows || change.column >= kMaxColumns)
            continue;
        const bool formatChanged = change.tracksFormat && change.beforeFormat != change.afterFormat;
        if (change.before != change.after || formatChanged)
            kept.append(change);
    }
    if (kept.isEmpty())
        return;
    int maxRow = m_rows;
    int maxColumn = m_columns;
    for (const Change &change : kept) {
        maxRow = qMax(maxRow, change.row + 1);
        maxColumn = qMax(maxColumn, change.column + 1);
    }
    ensureSize(maxRow, maxColumn);
    push(kept);
    for (const Change &change : kept) {
        if (!change.tracksFormat) {
            writeCell(change.row, change.column, change.after);
            continue;
        }
        const quint64 id = key(change.row, change.column);
        Cell cell = cells().value(id);
        cell.raw = change.after;
        cell.format = change.afterFormat;
        if (cell.raw.isEmpty() && cell.format.isEmpty() && cell.extra.isEmpty())
            cells().remove(id);
        else
            cells().insert(id, cell);
        m_cache.clear();
    }
    if (m_notice != Notice::None)
        setNotice(Notice::None);
    refreshDirty();
    emit dataChanged(index(0, 0), index(m_rows - 1, m_columns - 1));
    touchCurrent();
    emit historyChanged();
}

void Backend::replaceCells(const QHash<quint64, Cell> &next) {
    QSet<quint64> ids;
    for (auto it = cells().cbegin(); it != cells().cend(); ++it)
        ids.insert(it.key());
    for (auto it = next.cbegin(); it != next.cend(); ++it)
        ids.insert(it.key());
    QVector<Change> changes;
    for (quint64 id : ids) {
        const Cell before = cells().value(id);
        const Cell after = next.value(id);
        if (before == after)
            continue;
        Change change;
        change.row = rowOf(id);
        change.column = columnOf(id);
        change.before = before.raw;
        change.after = after.raw;
        change.beforeFormat = before.format;
        change.afterFormat = after.format;
        change.tracksFormat = true;
        changes.append(change);
    }
    commitChanges(std::move(changes));
}

bool Backend::shiftGrid(bool rows, int at, int count, bool remove) {
    if (count < 1 || at < 0)
        return false;
    QHash<quint64, Cell> next;
    for (auto it = cells().cbegin(); it != cells().cend(); ++it) {
        int row = rowOf(it.key());
        int column = columnOf(it.key());
        const int index = rows ? row : column;
        if (remove && index >= at && index < at + count)
            continue;
        Cell cell = it.value();
        cell.raw = remove ? shiftReferencesForDelete(cell.raw, rows, at, count)
                          : shiftReferencesForInsert(cell.raw, rows, at, count);
        if (!remove && index >= at) {
            if (rows)
                row += count;
            else
                column += count;
        } else if (remove && index >= at + count) {
            if (rows)
                row -= count;
            else
                column -= count;
        }
        if (row >= kMaxRows || column >= kMaxColumns) {
            report(tr("That would push cells off the sheet"));
            return false;
        }
        if (!cell.raw.isEmpty() || !cell.format.isEmpty() || !cell.extra.isEmpty())
            next.insert(key(row, column), cell);
    }
    replaceCells(next);
    return true;
}

void Backend::fill(bool down) {
    const Box box = selection();
    int sourceRow = box.top;
    int sourceColumn = box.left;
    int destTop = box.top;
    int destBottom = box.bottom;
    int destLeft = box.left;
    int destRight = box.right;
    if (down) {
        if (box.top == box.bottom) {
            if (box.top == 0)
                return;
            sourceRow = box.top - 1;
            destTop = box.top;
        } else {
            destTop = box.top + 1;
        }
    } else if (box.left == box.right) {
        if (box.left == 0)
            return;
        sourceColumn = box.left - 1;
        destLeft = box.left;
    } else {
        destLeft = box.left + 1;
    }
    QVector<Change> changes;
    for (int row = destTop; row <= destBottom; ++row) {
        for (int column = destLeft; column <= destRight; ++column) {
            const int fromRow = down ? sourceRow : row;
            const int fromColumn = down ? column : sourceColumn;
            const QString adjusted = shiftReferences(rawAt(fromRow, fromColumn), row - fromRow, column - fromColumn);
            const QString before = rawAt(row, column);
            if (before != adjusted)
                changes.append({row, column, before, adjusted});
        }
    }
    commitChanges(std::move(changes));
}

namespace {

constexpr int kChartCategories = 24;
constexpr int kChartSeries = 4;

QVariantMap chartNone(const QString &message) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), message}};
}

double niceCeil(double value) {
    if (!(value > 0) || !std::isfinite(value))
        return 1;
    const double exp = std::floor(std::log10(value));
    const double mag = std::pow(10.0, exp);
    const double n = value / mag;
    const double step = n <= 1 ? 1 : n <= 2 ? 2 : n <= 2.5 ? 2.5 : n <= 5 ? 5 : 10;
    return step * mag;
}

} // namespace

QVariantMap Backend::chart() const {
    if (m_book.sheets.isEmpty())
        return chartNone(tr("Nothing to chart"));

    const auto plotNumber = [this](int row, int column, double *number) {
        if (row < 0 || column < 0 || row >= m_rows || column >= m_columns)
            return false;
        const Cell cell = cells().value(key(row, column));
        if (cell.raw.isEmpty() || cell.format.compare(QLatin1String("date"), Qt::CaseInsensitive) == 0)
            return false;
        const SheetValue value = valueAt(row, column);
        if (value.type != SheetValue::Number || !std::isfinite(value.number))
            return false;
        *number = value.number;
        return true;
    };
    const auto labelAt = [this](int row, int column, QString *text) {
        if (row < 0 || column < 0)
            return false;
        const SheetValue value = valueAt(row, column);
        if (value.type != SheetValue::Text || value.text.isEmpty())
            return false;
        *text = value.text;
        return true;
    };

    // The number column the chart is about, and the rows of that run.
    auto runOf = [&](int row, int column, int *top, int *bottom) {
        double ignored = 0;
        if (!plotNumber(row, column, &ignored))
            return false;
        *top = row;
        *bottom = row;
        while (*top > 0 && plotNumber(*top - 1, column, &ignored))
            --*top;
        while (*bottom + 1 < m_rows && *bottom - *top + 1 < kChartCategories && plotNumber(*bottom + 1, column, &ignored))
            ++*bottom;
        return true;
    };

    const Box selected = selection();
    const bool single = selectionCount() == 1;
    const bool huge = !single && (selected.bottom - selected.top > 40 || selected.right - selected.left > 8);

    int focusRow = m_currentRow;
    int focusColumn = m_currentColumn;
    if (huge) {
        focusRow = -1;
        for (auto it = cells().cbegin(); it != cells().cend(); ++it) {
            const int row = rowOf(it.key());
            const int column = columnOf(it.key());
            if (row < selected.top || row > selected.bottom || column < selected.left || column > selected.right)
                continue;
            double ignored = 0;
            if (!plotNumber(row, column, &ignored))
                continue;
            if (focusRow < 0 || row < focusRow || (row == focusRow && column < focusColumn)) {
                focusRow = row;
                focusColumn = column;
            }
        }
        if (focusRow < 0)
            return chartNone(tr("Nothing to chart"));
    }

    int top = focusRow;
    int bottom = focusRow;
    int valueColumn = focusColumn;
    double ignored = 0;
    if (!plotNumber(focusRow, focusColumn, &ignored)) {
        // A heading or a name: chart the numbers under it, or the first number column beside it.
        if (focusRow + 1 < m_rows && plotNumber(focusRow + 1, focusColumn, &ignored)) {
            focusRow += 1;
        } else {
            bool found = false;
            const int last = qMin(m_columns - 1, focusColumn + 6);
            for (int column = focusColumn + 1; column <= last && !found; ++column) {
                if (plotNumber(focusRow, column, &ignored)) {
                    focusColumn = column;
                    found = true;
                } else if (focusRow + 1 < m_rows && plotNumber(focusRow + 1, column, &ignored)) {
                    focusRow += 1;
                    focusColumn = column;
                    found = true;
                }
            }
            if (!found)
                return chartNone(tr("Nothing to chart"));
        }
        valueColumn = focusColumn;
    }
    if (!runOf(focusRow, focusColumn, &top, &bottom))
        return chartNone(tr("Nothing to chart"));

    // An explicit small selection of several columns charts each of those columns.
    // A single cell, or a whole column, stays with the run found above.
    QVector<int> valueColumns;
    QVector<int> rows;
    int labelColumn = -1;
    if (!single && !huge && selected.right > selected.left) {
        const int dataTop = [&] {
            bool header = true;
            for (int column = selected.left; column <= selected.right; ++column) {
                double number = 0;
                if (plotNumber(selected.top, column, &number))
                    header = false;
            }
            QString text;
            return header && labelAt(selected.top, selected.left, &text) ? selected.top + 1 : selected.top;
        }();
        for (int row = dataTop; row <= selected.bottom && rows.size() < kChartCategories; ++row) {
            bool any = false;
            for (int column = selected.left; column <= selected.right; ++column) {
                double number = 0;
                if (plotNumber(row, column, &number))
                    any = true;
            }
            if (any)
                rows.append(row);
        }
        if (rows.isEmpty())
            return chartNone(tr("Nothing to chart"));
        int texts = 0;
        int numbers = 0;
        for (int row : rows) {
            QString text;
            double number = 0;
            if (labelAt(row, selected.left, &text))
                ++texts;
            if (plotNumber(row, selected.left, &number))
                ++numbers;
        }
        const int firstValue = texts > numbers ? selected.left + 1 : selected.left;
        if (texts > numbers)
            labelColumn = selected.left;
        for (int column = firstValue; column <= selected.right && valueColumns.size() < kChartSeries; ++column) {
            for (int row : rows) {
                double number = 0;
                if (plotNumber(row, column, &number)) {
                    valueColumns.append(column);
                    break;
                }
            }
        }
    } else {
        for (int row = top; row <= bottom; ++row)
            rows.append(row);
        valueColumns.append(valueColumn);
        for (int column = valueColumn - 1; column >= qMax(0, valueColumn - 3); --column) {
            int texts = 0;
            for (int row : rows) {
                QString text;
                if (labelAt(row, column, &text))
                    ++texts;
            }
            if (texts * 2 >= rows.size()) {
                labelColumn = column;
                break;
            }
        }
    }
    if (valueColumns.isEmpty() || rows.isEmpty())
        return chartNone(tr("Nothing to chart"));

    QStringList categories;
    categories.reserve(rows.size());
    for (int row : rows) {
        QString text;
        if (labelColumn >= 0 && labelAt(row, labelColumn, &text))
            categories << text;
        else
            categories << QString::number(row + 1);
    }

    QVariantList series;
    double low = 0;
    double high = 0;
    bool any = false;
    QString sharedFormat;
    bool sameFormat = true;
    for (int column : valueColumns) {
        QVariantList values;
        QStringList displays;
        QString format;
        bool formatSet = false;
        for (int row : rows) {
            double number = 0;
            if (!plotNumber(row, column, &number)) {
                values << QVariant();
                displays << QString();
                continue;
            }
            values << number;
            const QString cellFormat = cells().value(key(row, column)).format;
            displays << formatCell(SheetValue::fromNumber(number), cellFormat, QLocale());
            if (!formatSet) {
                format = cellFormat;
                formatSet = true;
            } else if (format.compare(cellFormat, Qt::CaseInsensitive) != 0) {
                format.clear();
            }
            low = any ? qMin(low, number) : number;
            high = any ? qMax(high, number) : number;
            any = true;
        }
        if (!formatSet)
            continue;
        QString name;
        const int nameRow = rows.first() - 1;
        if (!labelAt(nameRow, column, &name))
            name = columnName(column);
        if (sameFormat && series.isEmpty())
            sharedFormat = format;
        else if (sharedFormat.compare(format, Qt::CaseInsensitive) != 0)
            sameFormat = false;
        series << QVariantMap{{QStringLiteral("name"), name},
                              {QStringLiteral("values"), values},
                              {QStringLiteral("displays"), displays}};
    }
    if (!any || series.isEmpty())
        return chartNone(tr("Nothing to chart"));

    double axisMin = low < 0 ? -niceCeil(-low) : 0;
    double axisMax = high > 0 ? niceCeil(high) : 0;
    if (axisMax <= axisMin)
        axisMax = axisMin + 1;
    const QString tickFormat = sameFormat ? sharedFormat : QString();
    QVariantList ticks;
    const auto addTick = [&](double value) {
        ticks << QVariantMap{{QStringLiteral("value"), value},
                             {QStringLiteral("label"), formatCell(SheetValue::fromNumber(value), tickFormat, QLocale())}};
    };
    addTick(axisMax);
    if (axisMin < 0 && axisMax > 0)
        addTick(0);
    else
        addTick((axisMin + axisMax) / 2.0);
    addTick(axisMin);

    const QString from = addressOf(rows.first(), valueColumns.first());
    const QString to = addressOf(rows.last(), valueColumns.last());
    QString title = series.size() == 1 ? series.first().toMap().value(QStringLiteral("name")).toString() : tr("Chart");
    if (title.isEmpty())
        title = tr("Chart");
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("title"), title},
            {QStringLiteral("range"), from == to ? from : from + QLatin1Char(':') + to},
            {QStringLiteral("categories"), categories},
            {QStringLiteral("series"), series},
            {QStringLiteral("min"), axisMin},
            {QStringLiteral("max"), axisMax},
            {QStringLiteral("ticks"), ticks}};
}

void Backend::ensureGrid(int rows, int columns) {
    ensureSize(rows, columns);
}

void Backend::ensureSize(int rows, int columns) {
    rows = qBound(kMinRows, rows, kMaxRows);
    columns = qBound(kMinColumns, columns, kMaxColumns);
    if (rows > m_rows) {
        beginInsertRows({}, m_rows, rows - 1);
        m_rows = rows;
        endInsertRows();
        emit geometryChanged();
    }
    if (columns > m_columns) {
        beginInsertColumns({}, m_columns, columns - 1);
        m_columns = columns;
        endInsertColumns();
        emit geometryChanged();
    }
}

void Backend::apply(const QVector<Change> &changes, bool reverse) {
    int maxRow = m_rows;
    int maxColumn = m_columns;
    for (const Change &change : changes) {
        maxRow = qMax(maxRow, change.row + 1);
        maxColumn = qMax(maxColumn, change.column + 1);
    }
    ensureSize(maxRow, maxColumn);
    for (const Change &change : changes) {
        if (change.tracksFormat) {
            const quint64 id = key(change.row, change.column);
            Cell cell = cells().value(id);
            cell.raw = reverse ? change.before : change.after;
            cell.format = reverse ? change.beforeFormat : change.afterFormat;
            if (cell.raw.isEmpty() && cell.format.isEmpty() && cell.extra.isEmpty())
                cells().remove(id);
            else
                cells().insert(id, cell);
            m_cache.clear();
        } else {
            writeCell(change.row, change.column, reverse ? change.before : change.after);
        }
    }
    refreshDirty();
    emit dataChanged(index(0, 0), index(m_rows - 1, m_columns - 1));
    touchCurrent();
}

void Backend::push(const QVector<Change> &changes) {
    m_undo.append({changes});
    if (m_undo.size() > 200)
        m_undo.removeFirst();
    m_redo.clear();
}

void Backend::writeCell(int row, int column, const QString &text) {
    const quint64 id = key(row, column);
    Cell cell = cells().value(id);
    cell.raw = text;
    if (cell.raw.isEmpty() && cell.format.isEmpty() && cell.extra.isEmpty())
        cells().remove(id);
    else
        cells().insert(id, cell);
    m_cache.clear();
}

void Backend::refreshDirty() {
    const bool now = m_book != m_savedBook;
    if (now == m_dirty)
        return;
    m_dirty = now;
    emit dirtyChanged();
    emit fileChanged();
}

void Backend::setNotice(Notice notice, const QString &arg, const QString &detail) {
    m_notice = notice;
    m_noticeArg = arg;
    m_noticeDetail = detail;
    if (notice != Notice::Opened)
        m_openNotes.clear();
    emit statusChanged();
}

void Backend::touchCurrent() {
    emit currentChanged();
    emit rawTextChanged();
    emit displayTextChanged();
    emit statusChanged();
}

bool Backend::writeBytes(const QString &path, const QByteArray &bytes, QString *error) const {
    QSaveFile file(path);
    // A folder that can't hold a temporary file fails the save, rather than
    // truncating the workbook and rewriting it in place.
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

QString Backend::workbookError(WorkbookError error) const {
    switch (error) {
    case WorkbookError::TooNew:
        return tr("This sheet needs a newer Omasheet");
    case WorkbookError::BadAddress:
        return tr("A cell address is not valid");
    case WorkbookError::TooBig:
        return tr("The sheet is larger than Omasheet can open");
    case WorkbookError::None:
    case WorkbookError::NotAWorkbook:
        return tr("Not an Omasheet file");
    }
    return tr("Not an Omasheet file");
}

QByteArray Backend::toJson() const {
    return writeWorkbook(m_book);
}

bool Backend::loadJson(const QByteArray &bytes, QString *error) {
    Workbook book;
    WorkbookError failed = WorkbookError::None;
    if (!readWorkbook(bytes, &book, &failed)) {
        *error = workbookError(failed);
        return false;
    }
    m_book = book;
    if (m_book.sheets.isEmpty())
        resetSheet();
    m_book.active = qBound(0, m_book.active, m_book.sheets.size() - 1);
    return true;
}

bool Backend::loadCsv(const QString &text, QString *error) {
    const QList<QStringList> rows = parseCsv(text);
    for (int r = 0; r < rows.size(); ++r) {
        if (r >= kMaxRows) {
            *error = tr("The sheet is larger than Omasheet can open");
            return false;
        }
        const QStringList fields = rows.at(r);
        for (int c = 0; c < fields.size(); ++c) {
            if (c >= kMaxColumns) {
                *error = tr("The sheet is larger than Omasheet can open");
                return false;
            }
            if (!fields.at(c).isEmpty()) {
                Cell cell;
                cell.raw = fields.at(c);
                cells().insert(key(r, c), cell);
            }
        }
    }
    return true;
}

void Backend::resetSheet() {
    m_book = Workbook();
    Sheet sheet;
    sheet.name = tr("Sheet %1").arg(1);
    m_book.sheets.append(sheet);
    m_book.active = 0;
    m_ownsFile = true;
    m_openNotes.clear();
    m_cache.clear();
    m_undo.clear();
    m_redo.clear();
    m_rows = kMinRows;
    m_columns = kMinColumns;
    m_currentRow = 0;
    m_currentColumn = 0;
    m_anchorRow = 0;
    m_anchorColumn = 0;
    m_editing = false;
    m_notice = Notice::None;
    m_noticeArg.clear();
    m_noticeDetail.clear();
}

void Backend::fitToCells() {
    int rows = kMinRows;
    int columns = kMinColumns;
    for (auto it = cells().cbegin(); it != cells().cend(); ++it) {
        rows = qMax(rows, rowOf(it.key()) + 8);
        columns = qMax(columns, columnOf(it.key()) + 4);
    }
    m_rows = qMin(kMaxRows, rows);
    m_columns = qMin(kMaxColumns, columns);
}

void Backend::installBook(Workbook book) {
    m_book = std::move(book);
    if (m_book.sheets.isEmpty())
        resetSheet();
    m_book.active = qBound(0, m_book.active, m_book.sheets.size() - 1);
}

QString Backend::csvText(bool values) const {
    int rows = 0;
    int columns = 0;
    for (auto it = cells().cbegin(); it != cells().cend(); ++it) {
        rows = qMax(rows, rowOf(it.key()) + 1);
        columns = qMax(columns, columnOf(it.key()) + 1);
    }
    QString out;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < columns; ++c) {
            if (c)
                out += ',';
            if (values) {
                const SheetValue value = valueAt(r, c);
                const bool guard = value.type != SheetValue::Number && value.type != SheetValue::Empty;
                out += csvField(value.display(QLocale()), guard);
            } else {
                out += csvField(rawAt(r, c), false);
            }
        }
        out += '\n';
    }
    return out;
}

QStringList Backend::sheetNames() const {
    QStringList names;
    for (const Sheet &sheet : m_book.sheets)
        names << sheet.name;
    return names;
}

int Backend::freezeRows() const {
    return m_book.sheets.isEmpty() ? 0 : active().freezeRows;
}

int Backend::freezeColumns() const {
    return m_book.sheets.isEmpty() ? 0 : active().freezeColumns;
}

int Backend::columnWidth(int column) const {
    if (m_book.sheets.isEmpty())
        return kDefaultColumnWidth;
    return active().columnWidths.value(column, kDefaultColumnWidth);
}

int Backend::gridWidth() const {
    int width = 0;
    for (int column = 0; column < m_columns; ++column)
        width += columnWidth(column);
    return width;
}

void Backend::setColumnWidth(int column, int width) {
    if (column < 0 || column >= kMaxColumns || width < 32)
        return;
    active().columnWidths.insert(column, width);
    ++m_viewEpoch;
    refreshDirty();
    emit viewChanged();
    emit geometryChanged();
}

void Backend::setFreezeRows(int rows) {
    active().freezeRows = qBound(0, rows, kMaxRows);
    ++m_viewEpoch;
    refreshDirty();
    emit viewChanged();
}

void Backend::toggleFreeze() {
    int rows = m_currentRow;
    int columns = m_currentColumn;
    if (rows == 0 && columns == 0)
        rows = 1;
    if (active().freezeRows == rows && active().freezeColumns == columns) {
        rows = 0;
        columns = 0;
    }
    active().freezeRows = qBound(0, rows, m_rows);
    active().freezeColumns = qBound(0, columns, m_columns);
    ++m_viewEpoch;
    refreshDirty();
    emit viewChanged();
    setNotice(Notice::Info, rows == 0 && columns == 0 ? tr("Unpinned") : tr("Pinned"));
}

void Backend::formatSelection(const QString &format) {
    const QString stored = format.compare(QLatin1String("general"), Qt::CaseInsensitive) == 0 ? QString() : format;
    const Box box = selection();
    QVector<Change> changes;
    for (int row = box.top; row <= box.bottom; ++row) {
        for (int column = box.left; column <= box.right; ++column) {
            const Cell cell = cells().value(key(row, column));
            if (cell.format == stored)
                continue;
            Change change;
            change.row = row;
            change.column = column;
            change.before = cell.raw;
            change.after = cell.raw;
            change.beforeFormat = cell.format;
            change.afterFormat = stored;
            change.tracksFormat = true;
            changes.append(change);
        }
    }
    commitChanges(std::move(changes));
}

bool Backend::renameSheet(const QString &name) {
    QString cleaned = name.trimmed();
    if (cleaned.isEmpty()) {
        report(tr("A sheet needs a name"));
        return false;
    }
    if (cleaned.size() > 31)
        cleaned = cleaned.left(31);
    const QString banned = QStringLiteral("[]:*?/\\");
    for (const QChar ch : cleaned) {
        if (banned.contains(ch)) {
            report(tr("That name cannot be used"));
            return false;
        }
    }
    for (int i = 0; i < m_book.sheets.size(); ++i) {
        if (i != m_book.active && m_book.sheets.at(i).name.compare(cleaned, Qt::CaseInsensitive) == 0) {
            report(tr("That name is already used"));
            return false;
        }
    }
    const QString previous = active().name;
    if (previous == cleaned)
        return true;
    for (Sheet &sheet : m_book.sheets) {
        for (auto it = sheet.cells.begin(); it != sheet.cells.end(); ++it)
            it.value().raw = renameSheetReferences(it.value().raw, previous, cleaned);
    }
    active().name = cleaned;
    m_cache.clear();
    refreshDirty();
    emit sheetsChanged();
    emit dataChanged(index(0, 0), index(m_rows - 1, m_columns - 1));
    return true;
}

bool Backend::sheetIsEmpty() const {
    return cells().isEmpty();
}

bool Backend::deleteSheet() {
    if (m_book.sheets.size() < 2) {
        report(tr("The last sheet stays"));
        return false;
    }
    const int index = m_book.active;
    beginResetModel();
    m_book.sheets.removeAt(index);
    m_book.active = qMin(index, m_book.sheets.size() - 1);
    m_cache.clear();
    m_undo.clear();
    m_redo.clear();
    fitToCells();
    m_currentRow = 0;
    m_currentColumn = 0;
    m_anchorRow = 0;
    m_anchorColumn = 0;
    m_editing = false;
    endResetModel();
    ++m_viewEpoch;
    refreshDirty();
    emit sheetsChanged();
    emit viewChanged();
    emit geometryChanged();
    emit historyChanged();
    touchCurrent();
    return true;
}

bool Backend::findNext(const QString &query, bool forward) {
    const QString needle = query.trimmed().toLower();
    if (needle.isEmpty() || m_rows < 1 || m_columns < 1)
        return false;
    // Empty cells cannot match, and a full scan of a 10000 by 256 grid is a
    // freeze. Filled cells are already in row then column order.
    const QList<QPair<int, int>> filled = filledCells();
    if (filled.isEmpty()) {
        report(tr("Not found"));
        return false;
    }
    const QPair<int, int> here(m_currentRow, m_currentColumn);
    int begin = 0;
    if (forward) {
        begin = std::upper_bound(filled.cbegin(), filled.cend(), here) - filled.cbegin();
        if (begin == filled.size())
            begin = 0;
    } else {
        begin = std::lower_bound(filled.cbegin(), filled.cend(), here) - filled.cbegin() - 1;
        if (begin < 0)
            begin = filled.size() - 1;
    }
    for (int n = 0; n < filled.size(); ++n) {
        const int i = forward ? (begin + n) % filled.size() : (begin - n + filled.size()) % filled.size();
        const int row = filled.at(i).first;
        const int column = filled.at(i).second;
        const QString raw = rawAt(row, column);
        const QString shown = cellDisplay(row, column);
        if (!raw.toLower().contains(needle) && !shown.toLower().contains(needle))
            continue;
        setCurrent(row, column);
        setNotice(Notice::Info, tr("Found %1").arg(address()));
        return true;
    }
    report(tr("Not found"));
    return false;
}

void Backend::setCellFormat(int row, int column, const QString &format) {
    if (row < 0 || column < 0)
        return;
    const quint64 id = key(row, column);
    Cell cell = cells().value(id);
    if (cell.format == format)
        return;
    cell.format = format.compare(QLatin1String("general"), Qt::CaseInsensitive) == 0 ? QString() : format;
    if (cell.raw.isEmpty() && cell.format.isEmpty() && cell.extra.isEmpty())
        cells().remove(id);
    else
        cells().insert(id, cell);
    m_cache.clear();
    refreshDirty();
    if (row < m_rows && column < m_columns)
        emit dataChanged(index(row, column), index(row, column));
}

QString Backend::cellFormat(int row, int column) const {
    const QString format = cells().value(key(row, column)).format;
    return format.isEmpty() ? QStringLiteral("general") : format;
}

void Backend::setCellExtra(int row, int column, const QString &keyName, const QString &value) {
    if (row < 0 || column < 0 || keyName.isEmpty())
        return;
    const quint64 id = key(row, column);
    Cell cell = cells().value(id);
    if (value.isEmpty())
        cell.extra.remove(keyName);
    else
        cell.extra.insert(keyName, value);
    if (cell.raw.isEmpty() && cell.format.isEmpty() && cell.extra.isEmpty())
        cells().remove(id);
    else
        cells().insert(id, cell);
    refreshDirty();
}

QString Backend::cellExtra(int row, int column, const QString &keyName) const {
    return cells().value(key(row, column)).extra.value(keyName).toString();
}

void Backend::addSheet() {
    Sheet sheet;
    sheet.name = tr("Sheet %1").arg(m_book.sheets.size() + 1);
    m_book.sheets.append(sheet);
    refreshDirty();
    setActiveSheet(m_book.sheets.size() - 1);
}

void Backend::setActiveSheet(int index) {
    if (m_book.sheets.isEmpty() || index < 0 || index >= m_book.sheets.size() || index == m_book.active)
        return;
    beginResetModel();
    m_book.active = index;
    m_cache.clear();
    m_undo.clear();
    m_redo.clear();
    fitToCells();
    m_currentRow = 0;
    m_currentColumn = 0;
    m_anchorRow = 0;
    m_anchorColumn = 0;
    m_editing = false;
    endResetModel();
    ++m_viewEpoch;
    emit sheetsChanged();
    emit viewChanged();
    emit geometryChanged();
    emit historyChanged();
    touchCurrent();
}
