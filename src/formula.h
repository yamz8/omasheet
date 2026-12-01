#pragma once

#include <QLocale>
#include <QString>

#include <functional>

// A cell's evaluated value. Error text is a formula token (#DIV/0!, #CYCLE!),
// not a translated sentence, so a workbook means the same thing in every language.
struct SheetValue {
    enum Type { Empty, Number, Text, Boolean, Error };

    Type type = Empty;
    double number = 0;
    bool boolean = false;
    QString text;

    static SheetValue empty();
    static SheetValue fromNumber(double n);
    static SheetValue fromText(const QString &s);
    static SheetValue booleanValue(bool v);
    static SheetValue error(const QString &code);

    bool isError() const { return type == Error; }
    QString display(const QLocale &locale) const;
};

// Looks up an already-evaluated cell. The sheet returns #CYCLE! when a formula
// refers back to a cell already on the stack, so evaluation itself stays free
// of the grid.
using CellLookup = std::function<SheetValue(int row, int column)>;
// A reference such as Sheet2!A1 or 'My Costs'!A1. The sheet name is as written,
// without quotes. An unknown sheet is the caller's #REF!.
using SheetLookup = std::function<SheetValue(const QString &sheet, int row, int column)>;

// A leading "=" is a formula. Anything else is text, or a number in the locale
// (and in the C locale, so a file written with "." still opens). A leading
// apostrophe forces text, as it does in a spreadsheet.
SheetValue evaluateLiteral(const QString &raw, const QLocale &locale = QLocale());

// Evaluates the formula, including the leading "=". A range bigger than the
// cap is #NUM! rather than a loop over a million empty cells.
SheetValue evaluateFormula(const QString &formula, const CellLookup &cell, const QLocale &locale = QLocale(),
                           const SheetLookup &otherSheet = {});

// 0 is A, 26 is AA. parseAddress accepts "A1" and "$A$1".
QString columnName(int column);
QString addressOf(int row, int column);
bool parseAddress(const QString &text, int *row, int *column);

// Rewrites relative references by a row and column delta. $ locks that axis.
// A reference that would leave the sheet becomes #REF!. Strings are copied as typed.
QString shiftReferences(const QString &raw, int dRow, int dColumn);

// Inserting or deleting rows (rows = false means columns) moves every reference
// at or past the edit, absolute ones included. A reference to a deleted cell
// becomes #REF!.
QString shiftReferencesForInsert(const QString &raw, bool rows, int at, int count);
QString shiftReferencesForDelete(const QString &raw, bool rows, int at, int count);

// Rewrites Sheet!A1 and 'Old name'!A1 after a sheet is renamed. Other text stays.
QString renameSheetReferences(const QString &raw, const QString &from, const QString &to);
