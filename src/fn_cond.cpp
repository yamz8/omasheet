#include "functions.h"

#include <QLocale>

#include <cmath>

namespace {

// Same visit cap as the formula engine. A longer range is #NUM! rather than a
// walk over a million empty cells.
constexpr int kMaxRangeCells = 100000;
constexpr double kNumberTolerance = 1e-9;

SheetValue valueError() {
    return SheetValue::error(QStringLiteral("#VALUE!"));
}

enum class Relation { Eq, Ne, Lt, Gt, Le, Ge };

struct Criteria {
    enum Kind { Number, Boolean, Empty, Text, NumberCompare, TextCompare };

    Kind kind = Empty;
    Relation relation = Relation::Eq;
    double number = 0;
    bool boolean = false;
    QString text;
};

bool nearlyEqual(double a, double b) {
    return std::fabs(a - b) <= kNumberTolerance;
}

// Digits, a sign, a dot, and an exponent. Grouping commas are not plain, so
// "1,000" stays text even though QLocale::c() can parse it.
bool plainNumber(const QString &text) {
    if (text.isEmpty())
        return false;
    for (const QChar ch : text) {
        if (ch.isDigit() || ch == '+' || ch == '-' || ch == '.' || ch == 'e' || ch == 'E')
            continue;
        return false;
    }
    return true;
}

// The rest of a comparison is numeric only when C locale consumes all of it.
// Formatting does not round-trip "10.0" or "1e2", so a plain number counts too.
// "inf" round-trips and is rejected: it is not a number a cell can match.
bool cNumber(const QString &text, double *out) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return false;
    bool ok = false;
    const double n = QLocale::c().toDouble(trimmed, &ok);
    if (!ok || !std::isfinite(n))
        return false;
    if (trimmed != QLocale::c().toString(n, 'g', 12) && !plainNumber(trimmed))
        return false;
    *out = n;
    return true;
}

bool leadingRelation(const QString &text, Relation *relation, QString *rest) {
    const QString head = text.left(2);
    int used = 0;
    if (head == QLatin1String(">=")) {
        *relation = Relation::Ge;
        used = 2;
    } else if (head == QLatin1String("<=")) {
        *relation = Relation::Le;
        used = 2;
    } else if (head == QLatin1String("<>")) {
        *relation = Relation::Ne;
        used = 2;
    } else if (text.startsWith(QLatin1Char('>'))) {
        *relation = Relation::Gt;
        used = 1;
    } else if (text.startsWith(QLatin1Char('<'))) {
        *relation = Relation::Lt;
        used = 1;
    } else if (text.startsWith(QLatin1Char('='))) {
        *relation = Relation::Eq;
        used = 1;
    } else {
        return false;
    }
    *rest = text.mid(used).trimmed();
    return true;
}

bool holds(int cmp, Relation relation) {
    switch (relation) {
    case Relation::Eq:
        return cmp == 0;
    case Relation::Ne:
        return cmp != 0;
    case Relation::Lt:
        return cmp < 0;
    case Relation::Gt:
        return cmp > 0;
    case Relation::Le:
        return cmp <= 0;
    case Relation::Ge:
        return cmp >= 0;
    }
    return false;
}

int numberOrder(double cell, double target) {
    if (nearlyEqual(cell, target))
        return 0;
    return cell < target ? -1 : 1;
}

// Excel wildcards: * is any run of characters, ? is one character, ~ escapes the next.
bool wildcardMatch(const QString &text, const QString &pattern, int textAt, int patternAt) {
    while (patternAt < pattern.size()) {
        const QChar mark = pattern.at(patternAt);
        if (mark == QLatin1Char('~') && patternAt + 1 < pattern.size()) {
            if (textAt >= text.size() || text.at(textAt).toLower() != pattern.at(patternAt + 1).toLower())
                return false;
            ++textAt;
            patternAt += 2;
            continue;
        }
        if (mark == QLatin1Char('*')) {
            for (int rest = text.size(); rest >= textAt; --rest) {
                if (wildcardMatch(text, pattern, rest, patternAt + 1))
                    return true;
            }
            return false;
        }
        if (mark == QLatin1Char('?')) {
            if (textAt >= text.size())
                return false;
            ++textAt;
            ++patternAt;
            continue;
        }
        if (textAt >= text.size() || text.at(textAt).toLower() != mark.toLower())
            return false;
        ++textAt;
        ++patternAt;
    }
    return textAt == text.size();
}

bool textMatches(const QString &cell, const QString &pattern) {
    // Always the wildcard reader, so "~*" is a literal star and not the two characters.
    return wildcardMatch(cell, pattern, 0, 0);
}

Criteria criteriaOf(const SheetValue &value) {
    Criteria criteria;
    if (value.type == SheetValue::Number) {
        criteria.kind = Criteria::Number;
        criteria.number = value.number;
        return criteria;
    }
    if (value.type == SheetValue::Boolean) {
        criteria.kind = Criteria::Boolean;
        criteria.boolean = value.boolean;
        return criteria;
    }
    if (value.type != SheetValue::Text)
        return criteria;

    Relation relation = Relation::Eq;
    QString rest;
    if (!leadingRelation(value.text, &relation, &rest)) {
        criteria.kind = Criteria::Text;
        criteria.text = value.text;
        return criteria;
    }
    double number = 0;
    if (cNumber(rest, &number)) {
        criteria.kind = Criteria::NumberCompare;
        criteria.relation = relation;
        criteria.number = number;
        return criteria;
    }
    criteria.kind = Criteria::TextCompare;
    criteria.relation = relation;
    criteria.text = rest;
    return criteria;
}

// An error cell is not a match. The caller keeps scanning, so this must not
// be each(): each() stops at the first error.
bool matches(const SheetValue &cell, const Criteria &criteria) {
    if (cell.isError())
        return false;
    switch (criteria.kind) {
    case Criteria::Number:
        return cell.type == SheetValue::Number && std::isfinite(cell.number)
            && nearlyEqual(cell.number, criteria.number);
    case Criteria::Boolean:
        return cell.type == SheetValue::Boolean && cell.boolean == criteria.boolean;
    case Criteria::Empty:
        return cell.type == SheetValue::Empty;
    case Criteria::Text:
        return cell.type == SheetValue::Text && textMatches(cell.text, criteria.text);
    case Criteria::NumberCompare:
        return cell.type == SheetValue::Number && std::isfinite(cell.number)
            && holds(numberOrder(cell.number, criteria.number), criteria.relation);
    case Criteria::TextCompare:
        if (cell.type != SheetValue::Text)
            return false;
        if (criteria.relation == Relation::Eq)
            return textMatches(cell.text, criteria.text);
        if (criteria.relation == Relation::Ne)
            return !textMatches(cell.text, criteria.text);
        return holds(QString::compare(cell.text, criteria.text, Qt::CaseInsensitive), criteria.relation);
    }
    return false;
}

bool tooManyCells(int rows, int columns) {
    return rows > 0 && columns > 0 && qint64(rows) * qint64(columns) > kMaxRangeCells;
}

SheetValue sumIf(const FunctionCall &call) {
    if (call.argc < 2 || call.argc > 3 || !call.isRange(0) || call.isRange(1))
        return valueError();

    const SheetValue criterion = call.valueAt(1);
    if (criterion.isError())
        return criterion;

    int rows = 0;
    int columns = 0;
    if (!call.shape(0, &rows, &columns))
        return valueError();
    if (call.argc == 3) {
        int sumRows = 0;
        int sumColumns = 0;
        if (!call.shape(2, &sumRows, &sumColumns) || sumRows != rows || sumColumns != columns)
            return valueError();
    }
    if (tooManyCells(rows, columns))
        return SheetValue::error(QStringLiteral("#NUM!"));

    const Criteria criteria = criteriaOf(criterion);
    double sum = 0;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const SheetValue cell = call.at(0, row, column);
            if (!matches(cell, criteria))
                continue;
            if (call.argc == 2) {
                if (cell.type == SheetValue::Number)
                    sum += cell.number;
                continue;
            }
            // Only a matched criteria cell reads its pair, so an error beside
            // a miss is skipped. A matched pair's error is the result.
            const SheetValue paired = call.at(2, row, column);
            if (paired.isError())
                return paired;
            if (paired.type == SheetValue::Number)
                sum += paired.number;
        }
    }
    return SheetValue::fromNumber(sum);
}

SheetValue countIf(const FunctionCall &call) {
    if (call.argc != 2 || !call.isRange(0) || call.isRange(1))
        return valueError();

    const SheetValue criterion = call.valueAt(1);
    if (criterion.isError())
        return criterion;

    int rows = 0;
    int columns = 0;
    if (!call.shape(0, &rows, &columns))
        return valueError();
    if (tooManyCells(rows, columns))
        return SheetValue::error(QStringLiteral("#NUM!"));

    const Criteria criteria = criteriaOf(criterion);
    int count = 0;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            if (matches(call.at(0, row, column), criteria))
                ++count;
        }
    }
    return SheetValue::fromNumber(count);
}

// The fallback is evaluated only when the value is an error, so IFERROR(1, 1/0) is 1.
SheetValue ifError(const FunctionCall &call) {
    if (call.argc != 2 || call.isRange(0))
        return valueError();
    const SheetValue value = call.valueAt(0);
    if (value.isError())
        return call.valueAt(1);
    return value;
}

[[maybe_unused]] const bool registered = [] {
    registerSheetFunction(QStringLiteral("SUMIF"), sumIf);
    registerSheetFunction(QStringLiteral("COUNTIF"), countIf);
    registerSheetFunction(QStringLiteral("IFERROR"), ifError);
    return true;
}();

} // namespace
