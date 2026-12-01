#include "formats.h"

#include <QDate>
#include <QHash>
#include <QTime>

#include <cmath>

namespace {
QHash<QString, NumberFormat> &formats() {
    static QHash<QString, NumberFormat> table;
    return table;
}

} // namespace

QDate dateFromExcelSerial(double serial) {
    if (!(serial >= 1))
        return {};
    int days = static_cast<int>(std::floor(serial));
    // Day 60 is the fake 1900-02-29, so later serials are one ahead.
    if (days >= 60)
        --days;
    return QDate(1899, 12, 31).addDays(days);
}

int excelSerial(const QDate &date) {
    if (!date.isValid() || date < QDate(1900, 1, 1) || date.year() > 9999)
        return -1;
    const int days = QDate(1899, 12, 31).daysTo(date);
    return days >= 60 ? days + 1 : days;
}

namespace {

void ensureBuiltinFormats() {
    auto put = [](const char *code, NumberFormat format) {
        const QString key = QString::fromLatin1(code);
        if (!formats().contains(key))
            formats().insert(key, std::move(format));
    };
    put("percent", [](const SheetValue &value, const QLocale &locale) {
        if (value.type != SheetValue::Number)
            return value.display(locale);
        return locale.toString(value.number * 100.0, 'g', 12) + QStringLiteral("%");
    });
    put("currency", [](const SheetValue &value, const QLocale &locale) {
        if (value.type != SheetValue::Number)
            return value.display(locale);
        return locale.toCurrencyString(value.number);
    });
    put("date", [](const SheetValue &value, const QLocale &locale) {
        if (value.type != SheetValue::Number)
            return value.display(locale);
        const QDate date = dateFromExcelSerial(value.number);
        if (!date.isValid())
            return value.display(locale);
        QString text = locale.toString(date, QLocale::ShortFormat);
        const double fraction = value.number - std::floor(value.number);
        if (fraction > 1e-8) {
            const int seconds = static_cast<int>(std::lround(fraction * 86400.0)) % 86400;
            const QTime time = QTime(0, 0).addSecs(qMax(0, seconds));
            if (time.isValid() && seconds != 0)
                text += QLatin1Char(' ') + locale.toString(time, QLocale::ShortFormat);
        }
        return text;
    });
    put("text", [](const SheetValue &value, const QLocale &locale) { return value.display(locale); });
}
}

void registerNumberFormat(const QString &code, NumberFormat format) {
    formats().insert(code.toLower(), std::move(format));
}

QString formatCell(const SheetValue &value, const QString &code, const QLocale &locale) {
    ensureBuiltinFormats();
    if (code.isEmpty() || code.compare(QLatin1String("general"), Qt::CaseInsensitive) == 0)
        return value.display(locale);
    const auto it = formats().constFind(code.toLower());
    if (it == formats().cend())
        return value.display(locale);
    return it.value()(value, locale);
}
