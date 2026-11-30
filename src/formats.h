#pragma once

#include "formula.h"

#include <QLocale>
#include <QString>

#include <functional>

// How a value is shown. An empty code is general. Another file registers
// "currency" or "date" without editing the cell display path.
using NumberFormat = std::function<QString(const SheetValue &value, const QLocale &locale)>;

void registerNumberFormat(const QString &code, NumberFormat format);
QString formatCell(const SheetValue &value, const QString &code, const QLocale &locale);
