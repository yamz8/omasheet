#pragma once

#include "workbook.h"

#include <QByteArray>
#include <QStringList>

// Reads and writes the parts of an Excel file this app understands: sheets,
// values, formulas, simple number formats, and column widths. Charts, macros,
// pivot tables, and drawings are skipped. The notes are codes, not sentences.
QByteArray writeXlsx(const Workbook &book);
bool readXlsx(const QByteArray &bytes, Workbook *book, WorkbookError *error);
QStringList takeImportNotes(Workbook *book);
void registerXlsxReader();
