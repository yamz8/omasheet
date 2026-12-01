#include "functions.h"

#include <cmath>
#include <limits>

namespace {

// Same visit cap as the formula engine. A longer vector is #NUM! rather than a
// walk over a million empty cells.
constexpr int kMaxRangeCells = 100000;
constexpr double kNumberTolerance = 1e-9;

bool sameValue(const SheetValue &lookup, const SheetValue &cell) {
    if (lookup.type != cell.type)
        return false;
    switch (lookup.type) {
    case SheetValue::Number:
        return std::fabs(lookup.number - cell.number) <= kNumberTolerance;
    case SheetValue::Text:
        return QString::compare(lookup.text, cell.text, Qt::CaseInsensitive) == 0;
    case SheetValue::Boolean:
        return lookup.boolean == cell.boolean;
    case SheetValue::Empty:
        return true;
    case SheetValue::Error:
        return false;
    }
    return false;
}

// Returns an error, or empty when *index is a 1-based position truncated toward zero.
SheetValue oneBased(const SheetValue &value, int *index) {
    if (value.isError())
        return value;
    if (value.type != SheetValue::Number)
        return SheetValue::error(QStringLiteral("#VALUE!"));
    if (!std::isfinite(value.number))
        return SheetValue::error(QStringLiteral("#NUM!"));
    const double truncated = std::trunc(value.number);
    if (truncated < 1.0)
        return SheetValue::error(QStringLiteral("#VALUE!"));
    if (truncated > static_cast<double>(std::numeric_limits<int>::max()))
        return SheetValue::error(QStringLiteral("#REF!"));
    *index = static_cast<int>(truncated);
    return SheetValue::empty();
}

SheetValue atOffset(const FunctionCall &call, int index, bool vertical, int offset) {
    if (vertical)
        return call.at(index, offset, 0);
    return call.at(index, 0, offset);
}

// 0-based offset of the first match, or -1. An error cell is not a match.
int findMatch(const FunctionCall &call, int index, bool vertical, int length, const SheetValue &lookup) {
    for (int i = 0; i < length; ++i) {
        const SheetValue cell = atOffset(call, index, vertical, i);
        if (cell.isError())
            continue;
        if (sameValue(lookup, cell))
            return i;
    }
    return -1;
}

SheetValue indexFn(const FunctionCall &call) {
    if (call.argc < 2 || call.argc > 3 || !call.isRange(0))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    int rows = 0;
    int columns = 0;
    if (!call.shape(0, &rows, &columns))
        return SheetValue::error(QStringLiteral("#VALUE!"));

    int row = 0;
    const SheetValue rowError = oneBased(call.valueAt(1), &row);
    if (rowError.isError())
        return rowError;

    if (call.argc == 2) {
        // A missing column is a position along a vector. A 2D range would be an
        // array, which this sheet cannot return.
        if (rows != 1 && columns != 1)
            return SheetValue::error(QStringLiteral("#VALUE!"));
        return atOffset(call, 0, columns == 1, row - 1);
    }

    int column = 0;
    const SheetValue columnError = oneBased(call.valueAt(2), &column);
    if (columnError.isError())
        return columnError;
    return call.at(0, row - 1, column - 1);
}

// 0 is exact. 1 is the nearest number by distance, not Excel's sorted
// "largest that is not greater". -1 is the nearest number that is not smaller.
SheetValue matchTypeOf(const SheetValue &type, int *mode) {
    if (type.isError())
        return type;
    if (type.type != SheetValue::Number || !std::isfinite(type.number))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    const int rounded = int(std::trunc(type.number));
    if (std::fabs(type.number - rounded) > kNumberTolerance || (rounded != -1 && rounded != 0 && rounded != 1))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    *mode = rounded;
    return SheetValue::empty();
}

int closestNumber(const FunctionCall &call, int index, bool vertical, int length, double target, bool notSmaller) {
    int best = -1;
    double bestScore = 0;
    for (int i = 0; i < length; ++i) {
        const SheetValue cell = atOffset(call, index, vertical, i);
        if (cell.type != SheetValue::Number || !std::isfinite(cell.number))
            continue;
        if (notSmaller && cell.number + kNumberTolerance < target)
            continue;
        const double score = std::fabs(cell.number - target);
        if (best < 0 || score + kNumberTolerance < bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

SheetValue matchFn(const FunctionCall &call) {
    if (call.argc < 2 || call.argc > 3)
        return SheetValue::error(QStringLiteral("#VALUE!"));
    const SheetValue lookup = call.valueAt(0);
    if (lookup.isError())
        return lookup;

    int rows = 0;
    int columns = 0;
    if (!call.shape(1, &rows, &columns))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    if (rows != 1 && columns != 1)
        return SheetValue::error(QStringLiteral("#N/A"));
    int mode = 0;
    if (call.argc == 3) {
        const SheetValue typeError = matchTypeOf(call.valueAt(2), &mode);
        if (typeError.isError())
            return typeError;
    }

    const bool vertical = columns == 1;
    const int length = vertical ? rows : columns;
    if (length > kMaxRangeCells)
        return SheetValue::error(QStringLiteral("#NUM!"));
    int found = -1;
    if (mode == 0 || lookup.type != SheetValue::Number)
        found = findMatch(call, 1, vertical, length, lookup);
    else
        found = closestNumber(call, 1, vertical, length, lookup.number, mode < 0);
    if (found < 0)
        return SheetValue::error(QStringLiteral("#N/A"));
    return SheetValue::fromNumber(found + 1);
}

SheetValue xlookupFn(const FunctionCall &call) {
    if (call.argc < 3 || call.argc > 4)
        return SheetValue::error(QStringLiteral("#VALUE!"));
    const SheetValue lookup = call.valueAt(0);
    if (lookup.isError())
        return lookup;

    int lookRows = 0;
    int lookColumns = 0;
    if (!call.shape(1, &lookRows, &lookColumns))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    if (lookRows != 1 && lookColumns != 1)
        return SheetValue::error(QStringLiteral("#VALUE!"));

    int returnRows = 0;
    int returnColumns = 0;
    if (!call.shape(2, &returnRows, &returnColumns))
        return SheetValue::error(QStringLiteral("#VALUE!"));

    const bool vertical = lookColumns == 1;
    if (vertical) {
        if (returnRows != lookRows || returnColumns != 1)
            return SheetValue::error(QStringLiteral("#VALUE!"));
    } else if (returnColumns != lookColumns || returnRows != 1) {
        return SheetValue::error(QStringLiteral("#VALUE!"));
    }

    const int length = vertical ? lookRows : lookColumns;
    if (length > kMaxRangeCells)
        return SheetValue::error(QStringLiteral("#NUM!"));
    const int found = findMatch(call, 1, vertical, length, lookup);
    if (found < 0) {
        // Only the not-found path evaluates if_not_found.
        if (call.argc == 4)
            return call.valueAt(3);
        return SheetValue::error(QStringLiteral("#N/A"));
    }
    return atOffset(call, 2, vertical, found);
}

[[maybe_unused]] const bool registered = [] {
    registerSheetFunction(QStringLiteral("INDEX"), indexFn);
    registerSheetFunction(QStringLiteral("MATCH"), matchFn);
    registerSheetFunction(QStringLiteral("XLOOKUP"), xlookupFn);
    return true;
}();

} // namespace
