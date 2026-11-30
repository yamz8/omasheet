#include "formats.h"

#include <QHash>

namespace {
QHash<QString, NumberFormat> &formats() {
    static QHash<QString, NumberFormat> table;
    return table;
}
}

void registerNumberFormat(const QString &code, NumberFormat format) {
    formats().insert(code.toLower(), std::move(format));
}

QString formatCell(const SheetValue &value, const QString &code, const QLocale &locale) {
    if (code.isEmpty() || code.compare(QLatin1String("general"), Qt::CaseInsensitive) == 0)
        return value.display(locale);
    const auto it = formats().constFind(code.toLower());
    if (it == formats().cend())
        return value.display(locale);
    return it.value()(value, locale);
}
