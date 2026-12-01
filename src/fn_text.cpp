#include "functions.h"

#include <QLocale>

#include <cmath>

namespace {

// Errors stay errors. Everything else is the text these functions measure,
// in the C locale so a number has the same length on every desktop.
QString textOf(const SheetValue &value) {
    if (value.type == SheetValue::Text)
        return value.text;
    if (value.type == SheetValue::Empty)
        return {};
    return value.display(QLocale::c());
}

bool finiteNumber(const SheetValue &value, double *out) {
    if (value.type != SheetValue::Number || !std::isfinite(value.number))
        return false;
    *out = value.number;
    return true;
}

// count is finite and not negative. Truncate toward zero, and stop at the end.
qsizetype clipped(double count, qsizetype available) {
    if (available <= 0)
        return 0;
    const double cut = std::trunc(count);
    if (cut >= static_cast<double>(available))
        return available;
    return static_cast<qsizetype>(cut);
}

SheetValue len(const FunctionCall &call) {
    if (call.argc != 1 || call.isRange(0))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    const SheetValue value = call.valueAt(0);
    if (value.isError())
        return value;
    return SheetValue::fromNumber(textOf(value).size());
}

enum class Side { Left, Right };

SheetValue leftOrRight(const FunctionCall &call, Side side) {
    if (call.argc < 1 || call.argc > 2 || call.isRange(0))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    if (call.argc == 2 && call.isRange(1))
        return SheetValue::error(QStringLiteral("#VALUE!"));

    const SheetValue value = call.valueAt(0);
    if (value.isError())
        return value;

    double number = 1;
    if (call.argc == 2) {
        const SheetValue countValue = call.valueAt(1);
        if (countValue.isError())
            return countValue;
        if (!finiteNumber(countValue, &number) || number < 0)
            return SheetValue::error(QStringLiteral("#VALUE!"));
    }

    const QString text = textOf(value);
    const qsizetype count = clipped(number, text.size());
    if (side == Side::Right)
        return SheetValue::fromText(text.right(count));
    return SheetValue::fromText(text.left(count));
}

SheetValue left(const FunctionCall &call) {
    return leftOrRight(call, Side::Left);
}

SheetValue right(const FunctionCall &call) {
    return leftOrRight(call, Side::Right);
}

SheetValue mid(const FunctionCall &call) {
    if (call.argc != 3 || call.isRange(0) || call.isRange(1) || call.isRange(2))
        return SheetValue::error(QStringLiteral("#VALUE!"));

    const SheetValue textValue = call.valueAt(0);
    if (textValue.isError())
        return textValue;
    const SheetValue startValue = call.valueAt(1);
    if (startValue.isError())
        return startValue;
    const SheetValue countValue = call.valueAt(2);
    if (countValue.isError())
        return countValue;

    double start = 0;
    double count = 0;
    if (!finiteNumber(startValue, &start) || !finiteNumber(countValue, &count))
        return SheetValue::error(QStringLiteral("#VALUE!"));
    if (start < 1 || count < 0)
        return SheetValue::error(QStringLiteral("#VALUE!"));

    const QString text = textOf(textValue);
    const double startCut = std::trunc(start);
    if (startCut > static_cast<double>(text.size()))
        return SheetValue::fromText(QString());

    const qsizetype index = static_cast<qsizetype>(startCut) - 1;
    const qsizetype n = clipped(count, text.size() - index);
    return SheetValue::fromText(text.mid(index, n));
}

SheetValue concat(const FunctionCall &call) {
    if (call.argc < 1)
        return SheetValue::error(QStringLiteral("#VALUE!"));

    QString joined;
    for (int i = 0; i < call.argc; ++i) {
        const SheetValue problem = call.each(i, [&](const SheetValue &value) {
            if (value.isError() || value.type == SheetValue::Empty)
                return;
            joined += textOf(value);
        });
        if (problem.isError())
            return problem;
    }
    return SheetValue::fromText(joined);
}

[[maybe_unused]] const bool registered = [] {
    registerSheetFunction(QStringLiteral("LEN"), len);
    registerSheetFunction(QStringLiteral("LEFT"), left);
    registerSheetFunction(QStringLiteral("RIGHT"), right);
    registerSheetFunction(QStringLiteral("MID"), mid);
    registerSheetFunction(QStringLiteral("CONCAT"), concat);
    registerSheetFunction(QStringLiteral("CONCATENATE"), concat);
    return true;
}();

} // namespace
