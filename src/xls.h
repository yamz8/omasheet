#pragma once

#include "workbook.h"

// Reads an Excel 97-2003 .xls file into the workbook. Charts, macros, and
// pivot tables are skipped. A formula that cannot be read is kept as its last
// calculated value.
bool readXls(const QByteArray &bytes, Workbook *book, WorkbookError *error);
void registerXlsReader();
