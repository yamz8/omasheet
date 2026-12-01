#include "functions.h"
#include "formats.h"

#include <QDate>

#include <cmath>
#include <limits>

namespace {

SheetValue valueError() {
    return SheetValue::error(QStringLiteral("#VALUE!"));
}

SheetValue numError() {
    return SheetValue::error(QStringLiteral("#NUM!"));
}

// Truncate toward zero. A non-number is #VALUE!; an error is returned as itself.
// A finite number that does not fit in qint64 cannot be a date part: #NUM!.
bool truncatedArg(const FunctionCall &call, int index, qint64 *out, SheetValue *error) {
    if (call.isRange(index)) {
        *error = valueError();
        return false;
    }
    const SheetValue value = call.valueAt(index);
    if (value.isError()) {
        *error = value;
        return false;
    }
    if (value.type != SheetValue::Number) {
        *error = valueError();
        return false;
    }
    if (!std::isfinite(value.number)) {
        *error = numError();
        return false;
    }
    const double truncated = std::trunc(value.number);
    // 2^63 is the first integer a double can hold that does not fit in qint64.
    if (truncated < static_cast<double>(std::numeric_limits<qint64>::min()) || truncated >= 0x1p63) {
        *error = numError();
        return false;
    }
    *out = static_cast<qint64>(truncated);
    return true;
}

SheetValue today(const FunctionCall &call) {
    if (call.argc != 0)
        return valueError();
    const int serial = excelSerial(QDate::currentDate());
    if (serial < 0)
        return numError();
    return SheetValue::fromNumber(serial);
}

SheetValue date(const FunctionCall &call) {
    if (call.argc != 3)
        return valueError();
    qint64 year = 0;
    qint64 month = 0;
    qint64 day = 0;
    SheetValue error;
    if (!truncatedArg(call, 0, &year, &error))
        return error;
    if (!truncatedArg(call, 1, &month, &error))
        return error;
    if (!truncatedArg(call, 2, &day, &error))
        return error;
    // Excel stores 0..1899 as that year plus 1900. Outside 0..9999 is #NUM!.
    if (year >= 0 && year <= 1899)
        year += 1900;
    if (year < 0 || year > 9999)
        return numError();
    // addMonths takes int and adds the offset to month 1. month-1 must fit.
    if (month < static_cast<qint64>(std::numeric_limits<int>::min()) + 1
        || month > static_cast<qint64>(std::numeric_limits<int>::max()))
        return numError();
    if (day == std::numeric_limits<qint64>::min())
        return numError();
    QDate built(static_cast<int>(year), 1, 1);
    built = built.addMonths(static_cast<int>(month - 1));
    built = built.addDays(day - 1);
    const int serial = excelSerial(built);
    if (serial < 0)
        return numError();
    return SheetValue::fromNumber(serial);
}

enum class Part { Year, Month, Day };

SheetValue datePart(const FunctionCall &call, Part which) {
    if (call.argc != 1 || call.isRange(0))
        return valueError();
    const SheetValue value = call.valueAt(0);
    if (value.isError())
        return value;
    if (value.type != SheetValue::Number)
        return valueError();
    // dateFromExcelSerial casts the day count to int. A larger serial is not a date.
    if (!std::isfinite(value.number) || value.number >= 0x1p31)
        return numError();
    const QDate date = dateFromExcelSerial(value.number);
    if (!date.isValid())
        return numError();
    int n = 0;
    switch (which) {
    case Part::Year:
        n = date.year();
        break;
    case Part::Month:
        n = date.month();
        break;
    case Part::Day:
        n = date.day();
        break;
    }
    return SheetValue::fromNumber(n);
}

SheetValue year(const FunctionCall &call) {
    return datePart(call, Part::Year);
}

SheetValue month(const FunctionCall &call) {
    return datePart(call, Part::Month);
}

SheetValue day(const FunctionCall &call) {
    return datePart(call, Part::Day);
}

[[maybe_unused]] const bool registered = [] {
    registerSheetFunction(QStringLiteral("TODAY"), today);
    registerSheetFunction(QStringLiteral("DATE"), date);
    registerSheetFunction(QStringLiteral("YEAR"), year);
    registerSheetFunction(QStringLiteral("MONTH"), month);
    registerSheetFunction(QStringLiteral("DAY"), day);
    return true;
}();

} // namespace
