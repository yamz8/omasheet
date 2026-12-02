#pragma once

#include "formula.h"
#include "workbook.h"

#include <QAbstractTableModel>
#include <QHash>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVector>

// The sheet: a sparse grid of raw cell text, evaluated on demand. What QML
// shows is a property (or a model role that dataChanged invalidates), never a
// getter the view would have to poll.
class Backend : public QAbstractTableModel {
    Q_OBJECT
    Q_PROPERTY(int currentRow READ currentRow NOTIFY currentChanged)
    Q_PROPERTY(int currentColumn READ currentColumn NOTIFY currentChanged)
    Q_PROPERTY(int anchorRow READ anchorRow NOTIFY currentChanged)
    Q_PROPERTY(int anchorColumn READ anchorColumn NOTIFY currentChanged)
    Q_PROPERTY(QString address READ address NOTIFY currentChanged)
    Q_PROPERTY(QString rawText READ rawText NOTIFY rawTextChanged)
    Q_PROPERTY(QString displayText READ displayText NOTIFY displayTextChanged)
    Q_PROPERTY(bool editing READ editing NOTIFY editingChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(QString path READ path NOTIFY fileChanged)
    Q_PROPERTY(QString documentName READ documentName NOTIFY fileChanged)
    Q_PROPERTY(QString windowTitle READ windowTitle NOTIFY fileChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool statusIsError READ statusIsError NOTIFY statusChanged)
    Q_PROPERTY(int gridRows READ rowCount NOTIFY geometryChanged)
    Q_PROPERTY(int gridColumns READ columnCount NOTIFY geometryChanged)
    Q_PROPERTY(QStringList sheetNames READ sheetNames NOTIFY sheetsChanged)
    Q_PROPERTY(int activeSheet READ activeSheet NOTIFY sheetsChanged)
    Q_PROPERTY(int viewEpoch READ viewEpoch NOTIFY viewChanged)
    Q_PROPERTY(int freezeRows READ freezeRows NOTIFY viewChanged)
    Q_PROPERTY(int freezeColumns READ freezeColumns NOTIFY viewChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)
    Q_PROPERTY(QUrl suggestedSaveUrl READ suggestedSaveUrl NOTIFY fileChanged)
    Q_PROPERTY(bool ownsFile READ ownsFile NOTIFY fileChanged)

public:
    explicit Backend(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    int currentRow() const { return m_currentRow; }
    int currentColumn() const { return m_currentColumn; }
    int anchorRow() const { return m_anchorRow; }
    int anchorColumn() const { return m_anchorColumn; }
    QString address() const;
    QString rawText() const;
    QString displayText() const;
    bool editing() const { return m_editing; }
    bool dirty() const { return m_dirty; }
    QString path() const { return m_path; }
    QString documentName() const;
    QString windowTitle() const;
    QString status() const;
    bool statusIsError() const;
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QUrl suggestedSaveUrl() const;
    bool ownsFile() const { return m_ownsFile && !m_path.isEmpty(); }
    QStringList sheetNames() const;
    int activeSheet() const { return m_book.active; }
    int viewEpoch() const { return m_viewEpoch; }
    int freezeRows() const;
    int freezeColumns() const;

    Q_INVOKABLE QString columnName(int column) const { return ::columnName(column); }
    Q_INVOKABLE void setCurrent(int row, int column);
    Q_INVOKABLE void move(int dRow, int dColumn);
    Q_INVOKABLE void extend(int dRow, int dColumn);
    Q_INVOKABLE void extendTo(int row, int column);
    Q_INVOKABLE void setEditing(bool editing);
    Q_INVOKABLE void commit(const QString &text);
    Q_INVOKABLE void clearCurrent();
    Q_INVOKABLE void fillDown();
    Q_INVOKABLE void fillRight();
    Q_INVOKABLE void insertRows();
    Q_INVOKABLE void deleteRows();
    Q_INVOKABLE void insertColumns();
    Q_INVOKABLE void deleteColumns();
    Q_INVOKABLE void selectRow(int row);
    Q_INVOKABLE void selectColumn(int column);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void addSheet();
    Q_INVOKABLE void setActiveSheet(int index);
    Q_INVOKABLE int columnWidth(int column) const;
    Q_INVOKABLE int gridWidth() const;
    // Grow the grid so a wide window is not left with a cut-off last column.
    Q_INVOKABLE void ensureGrid(int rows, int columns);
    // A bar-chart description of the selection: categories, series, and axis
    // ticks. A single cell uses the number column it sits in, with names from
    // the text beside it. ok is false when there is nothing to draw.
    Q_INVOKABLE QVariantMap chart() const;
    Q_INVOKABLE void setColumnWidth(int column, int width);
    Q_INVOKABLE void setFreezeRows(int rows);
    Q_INVOKABLE void toggleFreeze();
    Q_INVOKABLE void formatSelection(const QString &format);
    Q_INVOKABLE bool renameSheet(const QString &name);
    Q_INVOKABLE bool deleteSheet();
    Q_INVOKABLE bool sheetIsEmpty() const;
    Q_INVOKABLE bool findNext(const QString &query, bool forward);
    Q_INVOKABLE void setCellFormat(int row, int column, const QString &format);
    Q_INVOKABLE QString cellFormat(int row, int column) const;
    Q_INVOKABLE void setCellExtra(int row, int column, const QString &key, const QString &value);
    Q_INVOKABLE QString cellExtra(int row, int column, const QString &key) const;
    Q_INVOKABLE void setCell(int row, int column, const QString &text);
    Q_INVOKABLE QString cellRaw(int row, int column) const;
    Q_INVOKABLE QString cellDisplay(int row, int column) const;
    // Filled cells on the active sheet, row then column. The command line uses
    // this so a cell past the old 200 by 52 corner is still printed.
    QList<QPair<int, int>> filledCells() const;
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void copy();
    Q_INVOKABLE void cut();
    Q_INVOKABLE void paste();
    Q_INVOKABLE void newSheet();
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool saveTo(const QString &path);
    Q_INVOKABLE bool openPath(const QString &path);
    Q_INVOKABLE bool openUrl(const QUrl &url);
    Q_INVOKABLE bool saveUrl(const QUrl &url);
    Q_INVOKABLE bool exportCsv(const QString &path);
    // Problems found while checking a workbook, empty when the file and every
    // formula are fine. The first entry is a file error when the sheet could
    // not be read.
    Q_INVOKABLE QStringList checkPath(const QString &path);
    Q_INVOKABLE void report(const QString &message);
    // Rebuilds translated status and reformats numbers after a language switch.
    Q_INVOKABLE void retranslate();

signals:
    void currentChanged();
    void rawTextChanged();
    void displayTextChanged();
    void editingChanged();
    void dirtyChanged();
    void fileChanged();
    void statusChanged();
    void geometryChanged();
    void historyChanged();
    void sheetsChanged();
    void viewChanged();

private:
    enum Role { RawRole = Qt::UserRole + 1, NumericRole, FaultRole };
    enum class Notice { None, Saved, Opened, Failed, Info };

    struct Change {
        int row = 0;
        int column = 0;
        QString before;
        QString after;
        QString beforeFormat;
        QString afterFormat;
        bool tracksFormat = false;

        Change() = default;
        Change(int row, int column, const QString &before, const QString &after)
            : row(row), column(column), before(before), after(after) {}
    };
    struct Step {
        QVector<Change> changes;
    };
    struct Box {
        int top = 0;
        int bottom = 0;
        int left = 0;
        int right = 0;
    };

    static quint64 key(int row, int column);
    static int rowOf(quint64 key);
    static int columnOf(quint64 key);

    QString rawAt(int row, int column) const;
    SheetValue valueAt(int row, int column) const;
    SheetValue valueOn(int sheet, int row, int column, QSet<QString> &visiting) const;
    int sheetIndex(const QString &name) const;
    void ensureSize(int rows, int columns);
    void place(int row, int column, bool keepAnchor);
    void selectSpan(int anchorRow, int anchorColumn, int row, int column);
    QString selectionStatus() const;
    QString importNote(const QString &code) const;
    Box selection() const;
    int selectionCount() const;
    void commitChanges(QVector<Change> changes);
    void replaceCells(const QHash<quint64, Cell> &next);
    Sheet &active();
    const Sheet &active() const;
    QHash<quint64, Cell> &cells();
    const QHash<quint64, Cell> &cells() const;
    void installBook(Workbook book);
    void fitToCells();
    QString workbookError(WorkbookError error) const;
    bool shiftGrid(bool rows, int at, int count, bool remove);
    void fill(bool down);
    void apply(const QVector<Change> &changes, bool reverse);
    void push(const QVector<Change> &changes);
    void writeCell(int row, int column, const QString &text);
    void refreshDirty();
    void setNotice(Notice notice, const QString &arg = {}, const QString &detail = {});
    void touchCurrent();
    bool writeBytes(const QString &path, const QByteArray &bytes, QString *error) const;
    QByteArray toJson() const;
    bool loadJson(const QByteArray &bytes, QString *error);
    bool loadCsv(const QString &text, QString *error);
    void resetSheet();
    QString csvText(bool values) const;

    int m_rows = 40;
    int m_columns = 12;
    int m_currentRow = 0;
    int m_currentColumn = 0;
    int m_anchorRow = 0;
    int m_anchorColumn = 0;
    bool m_editing = false;
    bool m_dirty = false;
    bool m_ownsFile = true;
    QStringList m_openNotes;
    QString m_path;
    Notice m_notice = Notice::None;
    QString m_noticeArg;
    QString m_noticeDetail;
    Workbook m_book;
    Workbook m_savedBook;
    int m_viewEpoch = 0;
    mutable QHash<QString, SheetValue> m_cache;
    QVector<Step> m_undo;
    QVector<Step> m_redo;

    static constexpr int kMinRows = 40;
    static constexpr int kMinColumns = 12;
    static constexpr int kMaxRows = kMaxSheetRows;
    static constexpr int kMaxColumns = kMaxSheetColumns;
};
