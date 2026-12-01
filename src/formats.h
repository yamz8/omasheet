#pragma once

#include "formula.h"

#include <QDate>
#include <QLocale>
#include <QString>

#include <functional>

// How a value is shown. An empty code is general. Another file registers
// "currency" or "date" without editing the cell display path.
using NumberFormat = std::function<QString(const SheetValue &value, const QLocale &locale)>;

void registerNumberFormat(const QString &code, NumberFormat format);
QString formatCell(const SheetValue &value, const QString &code, const QLocale &locale);

// Excel's 1900 date system, including the fake 1900-02-29. Serial 1 is
// 1900-01-01. dateFromExcelSerial ignores the time fraction. excelSerial
// returns -1 when the date cannot be stored.
QDate dateFromExcelSerial(double serial);
int excelSerial(const QDate &date);
