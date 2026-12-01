#include "xls.h"

#include "formula.h"

#include <QHash>
#include <QJsonArray>

#include <cstring>

namespace {

constexpr quint32 kEndOfChain = 0xFFFFFFFE;

quint16 u16(const QByteArray &bytes, int at) {
    return quint16(quint8(bytes.at(at))) | (quint16(quint8(bytes.at(at + 1))) << 8);
}

quint32 u32(const QByteArray &bytes, int at) {
    return quint32(quint8(bytes.at(at))) | (quint32(quint8(bytes.at(at + 1))) << 8)
           | (quint32(quint8(bytes.at(at + 2))) << 16) | (quint32(quint8(bytes.at(at + 3))) << 24);
}

double f64(const QByteArray &bytes, int at) {
    const quint64 bits = quint64(u32(bytes, at)) | (quint64(u32(bytes, at + 4)) << 32);
    double value = 0;
    static_assert(sizeof(double) == 8, "IEEE double");
    memcpy(&value, &bits, sizeof(value));
    return value;
}

// An RK number is either a 30-bit integer or the high half of a double.
double rkNumber(quint32 rk) {
    double value = 0;
    if (rk & 0x2)
        value = double(qint32(rk & 0xFFFFFFFC)) / 4.0;
    else {
        const quint64 bits = quint64(rk & 0xFFFFFFFC) << 32;
        memcpy(&value, &bits, sizeof(value));
    }
    if (rk & 0x1)
        value /= 100.0;
    return value;
}

QString utf16le(const char *data, int chars) {
    QString text;
    text.resize(chars);
    for (int i = 0; i < chars; ++i) {
        const quint16 unit = quint8(data[i * 2]) | (quint16(quint8(data[i * 2 + 1])) << 8);
        text[i] = QChar(unit);
    }
    return text;
}

QString excelError(quint8 code) {
    switch (code) {
    case 0x00:
        return QStringLiteral("#NULL!");
    case 0x07:
        return QStringLiteral("#DIV/0!");
    case 0x0F:
        return QStringLiteral("#VALUE!");
    case 0x17:
        return QStringLiteral("#REF!");
    case 0x1D:
        return QStringLiteral("#NAME?");
    case 0x24:
        return QStringLiteral("#NUM!");
    case 0x2A:
        return QStringLiteral("#N/A");
    default:
        return QStringLiteral("#VALUE!");
    }
}

QString ourFormat(int id, const QHash<int, QString> &custom) {
    if (custom.contains(id)) {
        const QString code = custom.value(id).toLower();
        if (code.contains(QLatin1Char('%')))
            return QStringLiteral("percent");
        if (code.contains(QLatin1Char('$')))
            return QStringLiteral("currency");
        if (code.contains(QLatin1Char('y')) || code.contains(QLatin1Char('d')) || code.contains(QLatin1Char('h')))
            return QStringLiteral("date");
        return {};
    }
    switch (id) {
    case 5:
    case 6:
    case 7:
    case 8:
        return QStringLiteral("currency");
    case 9:
    case 10:
        return QStringLiteral("percent");
    case 14:
    case 15:
    case 16:
    case 17:
    case 22:
        return QStringLiteral("date");
    case 49:
        return QStringLiteral("text");
    default:
        return {};
    }
}

void note(Workbook *book, const QString &code) {
    QJsonArray notes = book->extra.value(QStringLiteral("_importNotes")).toArray();
    for (const QJsonValue &value : notes) {
        if (value.toString() == code)
            return;
    }
    notes.append(code);
    book->extra.insert(QStringLiteral("_importNotes"), notes);
}

class OleFile {
public:
    bool open(const QByteArray &file) {
        if (file.size() < 512 || u32(file, 0) != 0xE011CFD0 || u32(file, 4) != 0xE11AB1A1)
            return false;
        data = file;
        sectorShift = u16(file, 0x1E);
        if (sectorShift != 9 && sectorShift != 12)
            return false;
        sectorSize = 1 << sectorShift;
        miniShift = u16(file, 0x20);
        if (miniShift < 4 || miniShift > 12)
            return false;
        miniSize = 1 << miniShift;
        miniCutoff = u32(file, 0x38);
        if (!readFat(u32(file, 0x2C)))
            return false;
        directory = readChain(u32(file, 0x30), 0);
        if (directory.size() < 128)
            return false;
        const int root = findEntry(QString(), 5);
        if (root < 0)
            return false;
        const quint64 rootSize = entrySize(root);
        miniStream = readChain(u32(directory, root * 128 + 116), rootSize);
        const quint32 miniFatSector = u32(file, 0x3C);
        const quint32 miniFatCount = u32(file, 0x40);
        if (miniFatCount > 0 && miniFatSector < 0xFFFFFFF0)
            miniFat = readChain(miniFatSector, quint64(miniFatCount) * quint64(sectorSize));
        return true;
    }

    bool hasStream(const QString &name) const { return findEntry(name, 2) >= 0; }

    QByteArray stream(const QString &name) const {
        const int index = findEntry(name, 2);
        if (index < 0)
            return {};
        const quint32 start = u32(directory, index * 128 + 116);
        const quint64 size = entrySize(index);
        if (size < miniCutoff && !miniStream.isEmpty())
            return readMini(start, size);
        return readChain(start, size);
    }

private:
    QByteArray data;
    QByteArray fat;
    QByteArray directory;
    QByteArray miniStream;
    QByteArray miniFat;
    int sectorShift = 9;
    int sectorSize = 512;
    int miniShift = 6;
    int miniSize = 64;
    quint32 miniCutoff = 4096;

    // Sector 0 starts after the header. A 4096-byte sector file leaves a gap
    // so that offset is (id + 1) * sectorSize, not 512 + id * sectorSize.
    QByteArray sector(quint32 id) const {
        if (id > 0xFFFFFFFA)
            return {};
        const qint64 at = qint64(id + 1) * sectorSize;
        if (at < 0 || at + sectorSize > data.size())
            return {};
        return data.mid(int(at), sectorSize);
    }

    bool readFat(quint32 fatCount) {
        if (fatCount == 0 || fatCount > 100000)
            return false;
        QVector<quint32> difat;
        for (int i = 0; i < 109; ++i)
            difat.append(u32(data, 0x4C + i * 4));
        quint32 next = u32(data, 0x44);
        const quint32 difatCount = u32(data, 0x48);
        for (quint32 n = 0; n < difatCount && next < 0xFFFFFFF0 && n < 10000; ++n) {
            const QByteArray block = sector(next);
            if (block.size() != sectorSize)
                return false;
            const int entries = sectorSize / 4 - 1;
            for (int i = 0; i < entries; ++i)
                difat.append(u32(block, i * 4));
            next = u32(block, entries * 4);
        }
        for (quint32 n = 0; n < fatCount && int(n) < difat.size(); ++n) {
            const QByteArray block = sector(difat.at(int(n)));
            if (block.size() != sectorSize)
                return false;
            fat += block;
        }
        return !fat.isEmpty();
    }

    quint32 fatAt(quint32 sectorId) const {
        const int at = int(sectorId) * 4;
        if (at < 0 || at + 4 > fat.size())
            return kEndOfChain;
        return u32(fat, at);
    }

    QByteArray readChain(quint32 start, quint64 size) const {
        if (start >= 0xFFFFFFF0)
            return {};
        QByteArray out;
        quint32 id = start;
        int guard = 0;
        while (id < 0xFFFFFFF0 && (size == 0 || quint64(out.size()) < size) && guard++ < 100000) {
            const QByteArray block = sector(id);
            if (block.isEmpty())
                break;
            out += block;
            id = fatAt(id);
        }
        if (size > 0 && quint64(out.size()) > size)
            out.truncate(int(size));
        return out;
    }

    quint64 entrySize(int index) const {
        const int at = index * 128 + 120;
        return quint64(u32(directory, at)) | (quint64(u32(directory, at + 4)) << 32);
    }

    quint32 miniAt(quint32 id) const {
        const int at = int(id) * 4;
        if (at < 0 || at + 4 > miniFat.size())
            return kEndOfChain;
        return u32(miniFat, at);
    }

    QByteArray readMini(quint32 start, quint64 size) const {
        QByteArray out;
        quint32 id = start;
        int guard = 0;
        while (id < 0xFFFFFFF0 && quint64(out.size()) < size && guard++ < 100000) {
            const int at = int(id) * miniSize;
            if (at < 0 || at + miniSize > miniStream.size())
                break;
            out += miniStream.mid(at, miniSize);
            id = miniAt(id);
        }
        if (quint64(out.size()) > size)
            out.truncate(int(size));
        return out;
    }

    int findEntry(const QString &name, int type) const {
        const int count = directory.size() / 128;
        for (int i = 0; i < count; ++i) {
            const int at = i * 128;
            const int length = u16(directory, at + 64);
            if (length < 2 || length > 64 || length % 2 != 0)
                continue;
            if (int(quint8(directory.at(at + 66))) != type)
                continue;
            const QString entry = utf16le(directory.constData() + at, length / 2 - 1);
            if (name.isEmpty() || entry.compare(name, Qt::CaseInsensitive) == 0)
                return i;
        }
        return -1;
    }
};

// Walks a BIFF record and the CONTINUE records that follow it. A string split
// across a CONTINUE starts the next piece with a compression flag. Other bytes
// do not.
class Cursor {
public:
    explicit Cursor(const QList<QByteArray> &chunks) : m_chunks(chunks) {
        if (m_chunks.isEmpty())
            m_chunks.append(QByteArray());
    }

    bool ok() const { return m_ok; }
    bool skip(int n) {
        QByteArray ignored;
        return readRaw(n, &ignored);
    }

    QString extended() {
        if (!m_ok)
            return {};
        QByteArray header;
        if (!readRaw(3, &header))
            return fail();
        const int count = u16(header, 0);
        const quint8 flags = quint8(header.at(2));
        int runs = 0;
        int phonetic = 0;
        if (flags & 0x8) {
            QByteArray extra;
            if (!readRaw(2, &extra))
                return fail();
            runs = u16(extra, 0);
        }
        if (flags & 0x4) {
            QByteArray extra;
            if (!readRaw(4, &extra))
                return fail();
            phonetic = int(u32(extra, 0));
        }
        const QString text = readChars(count, flags & 0x1);
        if (!m_ok)
            return {};
        if ((runs > 0 && !skip(runs * 4)) || (phonetic > 0 && !skip(phonetic)))
            return fail();
        return text;
    }

private:
    QList<QByteArray> m_chunks;
    int m_chunk = 0;
    int m_pos = 0;
    bool m_ok = true;

    int left() const { return m_chunks.at(m_chunk).size() - m_pos; }

    bool advance() {
        if (m_chunk + 1 >= m_chunks.size())
            return false;
        ++m_chunk;
        m_pos = 0;
        return true;
    }

    QString fail() {
        m_ok = false;
        return {};
    }

    bool readRaw(int n, QByteArray *out) {
        out->clear();
        while (n > 0) {
            if (left() == 0 && !advance())
                return false;
            const int take = qMin(n, left());
            if (take <= 0)
                return false;
            *out += m_chunks.at(m_chunk).mid(m_pos, take);
            m_pos += take;
            n -= take;
        }
        return true;
    }

    QString readChars(int count, bool wide) {
        QString text;
        int leftChars = count;
        while (leftChars > 0) {
            if (left() == 0) {
                if (!advance() || left() < 1)
                    return fail();
                wide = quint8(m_chunks.at(m_chunk).at(m_pos)) & 0x1;
                ++m_pos;
            }
            const int width = wide ? 2 : 1;
            if (left() < width)
                return fail();
            const int can = qMin(leftChars, left() / width);
            const char *data = m_chunks.at(m_chunk).constData() + m_pos;
            text += wide ? utf16le(data, can) : QString::fromLatin1(data, can);
            m_pos += can * width;
            leftChars -= can;
        }
        return text;
    }
};

QString quoted(QString text) {
    text.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + text + QLatin1Char('"');
}

QString refText(int row, quint16 columnWord) {
    const int column = columnWord & 0xFF;
    const bool rowRelative = columnWord & 0x8000;
    const bool columnRelative = columnWord & 0x4000;
    QString text;
    if (!columnRelative)
        text += QLatin1Char('$');
    text += columnName(column);
    if (!rowRelative)
        text += QLatin1Char('$');
    text += QString::number(row + 1);
    return text;
}

QString functionName(int index) {
    switch (index) {
    case 0:
        return QStringLiteral("COUNT");
    case 4:
        return QStringLiteral("SUM");
    case 5:
        return QStringLiteral("AVERAGE");
    case 6:
        return QStringLiteral("MIN");
    case 7:
        return QStringLiteral("MAX");
    case 24:
        return QStringLiteral("ABS");
    case 25:
        return QStringLiteral("INT");
    case 27:
        return QStringLiteral("ROUND");
    case 29:
        return QStringLiteral("INDEX");
    case 31:
        return QStringLiteral("MID");
    case 32:
        return QStringLiteral("LEN");
    case 36:
        return QStringLiteral("AND");
    case 37:
        return QStringLiteral("OR");
    case 38:
        return QStringLiteral("NOT");
    default:
        return {};
    }
}

int fixedArgCount(int index) {
    switch (index) {
    case 24:
    case 25:
    case 32:
    case 38:
        return 1;
    case 27:
        return 2;
    case 31:
        return 3;
    default:
        return -1;
    }
}

QString binaryOp(quint8 ptg) {
    switch (ptg) {
    case 0x03:
        return QStringLiteral("+");
    case 0x04:
        return QStringLiteral("-");
    case 0x05:
        return QStringLiteral("*");
    case 0x06:
        return QStringLiteral("/");
    case 0x07:
        return QStringLiteral("^");
    case 0x08:
        return QStringLiteral("&");
    case 0x09:
        return QStringLiteral("<");
    case 0x0A:
        return QStringLiteral("<=");
    case 0x0B:
        return QStringLiteral("=");
    case 0x0C:
        return QStringLiteral(">=");
    case 0x0D:
        return QStringLiteral(">");
    case 0x0E:
        return QStringLiteral("<>");
    default:
        return {};
    }
}

// Rebuilds a formula when every token is one this sheet can write back.
// Anything else returns empty, and the caller keeps the cached value.
QString formulaText(const QByteArray &tokens) {
    QStringList stack;
    auto pop = [&]() {
        return stack.isEmpty() ? QStringLiteral("#REF!") : stack.takeLast();
    };
    auto call = [&](const QString &name, int argc) {
        if (name.isEmpty() || argc < 0 || stack.size() < argc)
            return false;
        QStringList args;
        for (int n = 0; n < argc; ++n)
            args.prepend(pop());
        stack.append(name + QLatin1Char('(') + args.join(QLatin1Char(',')) + QLatin1Char(')'));
        return true;
    };
    for (int i = 0; i < tokens.size();) {
        const quint8 ptg = quint8(tokens.at(i++));
        auto need = [&](int n) { return i + n <= tokens.size(); };
        const QString op = binaryOp(ptg);
        if (!op.isEmpty()) {
            const QString right = pop();
            const QString left = pop();
            stack.append(QLatin1Char('(') + left + op + right + QLatin1Char(')'));
        } else if (ptg == 0x12) {
            if (stack.isEmpty())
                return {};
        } else if (ptg == 0x13) {
            stack.append(QStringLiteral("(-") + pop() + QLatin1Char(')'));
        } else if (ptg == 0x14) {
            stack.append(QLatin1Char('(') + pop() + QStringLiteral("%)"));
        } else if (ptg == 0x15) {
            stack.append(QLatin1Char('(') + pop() + QLatin1Char(')'));
        } else if (ptg == 0x17 && need(2)) {
            const int count = quint8(tokens.at(i++));
            const bool wide = quint8(tokens.at(i++)) & 0x1;
            const int bytes = count * (wide ? 2 : 1);
            if (!need(bytes))
                return {};
            const QString text = wide ? utf16le(tokens.constData() + i, count)
                                      : QString::fromLatin1(tokens.constData() + i, count);
            i += bytes;
            stack.append(quoted(text));
        } else if (ptg == 0x19 && need(3)) {
            const quint8 flags = quint8(tokens.at(i++));
            const int extra = u16(tokens, i);
            i += 2;
            // IF and CHOOSE hide control flow in these flags. The cached value
            // is safer than a formula that would calculate something else.
            if (flags & 0x02 || flags & 0x04 || flags & 0x08)
                return {};
            if (flags & 0x10)
                stack.append(QStringLiteral("SUM(") + pop() + QLatin1Char(')'));
            Q_UNUSED(extra);
        } else if (ptg == 0x1C && need(1)) {
            stack.append(excelError(quint8(tokens.at(i++))));
        } else if (ptg == 0x1D && need(1)) {
            stack.append(tokens.at(i++) ? QStringLiteral("TRUE") : QStringLiteral("FALSE"));
        } else if (ptg == 0x1E && need(2)) {
            stack.append(QString::number(u16(tokens, i)));
            i += 2;
        } else if (ptg == 0x1F && need(8)) {
            stack.append(QString::number(f64(tokens, i), 'g', 15));
            i += 8;
        } else if ((ptg == 0x21 || ptg == 0x41 || ptg == 0x61) && need(2)) {
            const int index = u16(tokens, i);
            i += 2;
            if (!call(functionName(index), fixedArgCount(index)))
                return {};
        } else if ((ptg == 0x22 || ptg == 0x42 || ptg == 0x62) && need(3)) {
            const int argc = quint8(tokens.at(i++)) & 0x7F;
            const int index = u16(tokens, i);
            i += 2;
            if (!call(functionName(index), argc))
                return {};
        } else if ((ptg == 0x24 || ptg == 0x44 || ptg == 0x64) && need(4)) {
            const int row = u16(tokens, i);
            stack.append(refText(row, u16(tokens, i + 2)));
            i += 4;
        } else if ((ptg == 0x25 || ptg == 0x45 || ptg == 0x65) && need(8)) {
            const int row1 = u16(tokens, i);
            const int row2 = u16(tokens, i + 2);
            const QString start = refText(row1, u16(tokens, i + 4));
            const QString end = refText(row2, u16(tokens, i + 6));
            stack.append(start + QLatin1Char(':') + end);
            i += 8;
        } else {
            return {};
        }
    }
    if (stack.size() != 1 || stack.at(0).contains(QLatin1String("#REF!")))
        return {};
    return QStringLiteral("=") + stack.at(0);
}

void addCell(Sheet *sheet, int row, int column, const QString &raw, const QString &format) {
    if (row < 0 || column < 0 || row >= kMaxSheetRows || column >= kMaxSheetColumns || raw.isEmpty())
        return;
    Cell cell;
    cell.raw = raw;
    cell.format = format;
    sheet->cells.insert(cellKey(row, column), cell);
}

QString formatAt(int xf, const QVector<int> &xfFormats, const QHash<int, QString> &custom) {
    if (xf < 0 || xf >= xfFormats.size())
        return {};
    return ourFormat(xfFormats.at(xf), custom);
}

QString cachedFormula(const QByteArray &record) {
    if (record.size() < 14)
        return {};
    if (u16(record, 6) == 0xFFFF) {
        const quint8 kind = quint8(record.at(8));
        const quint8 value = quint8(record.at(9));
        if (kind == 1)
            return value ? QStringLiteral("TRUE") : QStringLiteral("FALSE");
        if (kind == 2)
            return excelError(value);
        return {};
    }
    return QString::number(f64(record, 6), 'g', 15);
}

struct BoundSheet {
    QString name;
    int position = 0;
    bool used = false;
};

QString nameFor(QVector<BoundSheet> *bounds, int position, int fallbackIndex) {
    for (BoundSheet &bound : *bounds) {
        if (!bound.used && bound.position == position) {
            bound.used = true;
            return bound.name;
        }
    }
    for (BoundSheet &bound : *bounds) {
        if (!bound.used) {
            bound.used = true;
            return bound.name;
        }
    }
    return QStringLiteral("Sheet %1").arg(fallbackIndex);
}

bool parseWorkbook(const QByteArray &stream, Workbook *book, WorkbookError *error) {
    if (stream.size() < 8 || u16(stream, 0) != 0x0809 || u16(stream, 4) != 0x0600) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    QStringList shared;
    QHash<int, QString> customFormats;
    QVector<int> xfFormats;
    QVector<BoundSheet> bounds;
    bool inSheet = false;
    int pendingRow = -1;
    int pendingColumn = -1;
    QString pendingFormat;
    for (int at = 0; at + 4 <= stream.size();) {
        const quint16 kind = u16(stream, at);
        const int length = u16(stream, at + 2);
        if (at + 4 + length > stream.size())
            break;
        QList<QByteArray> chunks;
        chunks.append(stream.mid(at + 4, length));
        int next = at + 4 + length;
        while (next + 4 <= stream.size() && u16(stream, next) == 0x003C) {
            const int continued = u16(stream, next + 2);
            if (next + 4 + continued > stream.size())
                break;
            chunks.append(stream.mid(next + 4, continued));
            next += 4 + continued;
        }
        const QByteArray &record = chunks.first();
        const int here = at;
        at = next;
        if (kind != 0x0207)
            pendingRow = -1;

        if (kind == 0x0085 && record.size() >= 8) {
            BoundSheet bound;
            bound.position = int(u32(record, 0));
            const int count = quint8(record.at(6));
            const bool wide = quint8(record.at(7)) & 0x1;
            const int nameBytes = count * (wide ? 2 : 1);
            if (count > 0 && 8 + nameBytes <= record.size()) {
                bound.name = wide ? utf16le(record.constData() + 8, count)
                                  : QString::fromLatin1(record.constData() + 8, count);
            }
            if (bound.name.isEmpty())
                bound.name = QStringLiteral("Sheet %1").arg(bounds.size() + 1);
            bounds.append(bound);
        } else if (kind == 0x00FC) {
            Cursor cursor(chunks);
            if (record.size() < 8 || !cursor.skip(8))
                continue;
            const int unique = qMin(int(u32(record, 4)), 200000);
            for (int i = 0; i < unique && cursor.ok(); ++i)
                shared.append(cursor.extended());
        } else if (kind == 0x041E && record.size() >= 5) {
            const int id = u16(record, 0);
            Cursor cursor(chunks);
            if (!cursor.skip(2))
                continue;
            customFormats.insert(id, cursor.extended());
        } else if (kind == 0x00E0 && record.size() >= 4) {
            xfFormats.append(u16(record, 2));
        } else if (kind == 0x0809 && record.size() >= 4) {
            const int type = u16(record, 2);
            inSheet = type == 0x0010;
            if (type == 0x0020)
                note(book, QStringLiteral("charts"));
            if (!inSheet)
                continue;
            book->sheets.append(Sheet());
            book->sheets.last().name = nameFor(&bounds, here, book->sheets.size());
        } else if (inSheet && !book->sheets.isEmpty()) {
            Sheet *sheet = &book->sheets.last();
            const QString format = record.size() >= 6 ? formatAt(u16(record, 4), xfFormats, customFormats) : QString();
            auto tooFar = [&](int row, int column) {
                if (row >= kMaxSheetRows || column >= kMaxSheetColumns) {
                    note(book, QStringLiteral("truncated"));
                    return true;
                }
                return false;
            };
            if (kind == 0x00FD && record.size() >= 10) {
                const int row = u16(record, 0);
                const int column = u16(record, 2);
                const int index = int(u32(record, 6));
                if (!tooFar(row, column) && index >= 0 && index < shared.size())
                    addCell(sheet, row, column, shared.at(index), format);
            } else if (kind == 0x0203 && record.size() >= 14) {
                const int row = u16(record, 0);
                const int column = u16(record, 2);
                if (!tooFar(row, column))
                    addCell(sheet, row, column, QString::number(f64(record, 6), 'g', 15), format);
            } else if (kind == 0x027E && record.size() >= 10) {
                const int row = u16(record, 0);
                const int column = u16(record, 2);
                if (!tooFar(row, column))
                    addCell(sheet, row, column, QString::number(rkNumber(u32(record, 6)), 'g', 15), format);
            } else if (kind == 0x00BD && record.size() >= 6) {
                const int row = u16(record, 0);
                const int first = u16(record, 2);
                const int last = u16(record, record.size() - 2);
                int pos = 4;
                for (int column = first; column <= last && pos + 6 <= record.size() - 2; ++column, pos += 6) {
                    if (tooFar(row, column))
                        continue;
                    const QString cellFormat = formatAt(u16(record, pos), xfFormats, customFormats);
                    addCell(sheet, row, column, QString::number(rkNumber(u32(record, pos + 2)), 'g', 15), cellFormat);
                }
            } else if (kind == 0x0204 && record.size() >= 8) {
                const int row = u16(record, 0);
                const int column = u16(record, 2);
                Cursor cursor(chunks);
                if (!tooFar(row, column) && cursor.skip(6))
                    addCell(sheet, row, column, cursor.extended(), format);
            } else if (kind == 0x0205 && record.size() >= 8) {
                const int row = u16(record, 0);
                const int column = u16(record, 2);
                if (tooFar(row, column))
                    continue;
                const QString raw = record.at(7) ? excelError(quint8(record.at(6)))
                                                 : (record.at(6) ? QStringLiteral("TRUE") : QStringLiteral("FALSE"));
                addCell(sheet, row, column, raw, format);
            } else if (kind == 0x0006 && record.size() >= 20) {
                const int row = u16(record, 0);
                const int column = u16(record, 2);
                if (tooFar(row, column))
                    continue;
                QByteArray tokens;
                const int formulaLength = u16(record, 20);
                QByteArray joined;
                for (const QByteArray &chunk : chunks)
                    joined += chunk;
                if (22 + formulaLength <= joined.size())
                    tokens = joined.mid(22, formulaLength);
                QString raw = formulaText(tokens);
                if (raw.isEmpty())
                    raw = cachedFormula(record);
                if (raw.isEmpty() && u16(record, 6) == 0xFFFF && quint8(record.at(8)) == 0) {
                    pendingRow = row;
                    pendingColumn = column;
                    pendingFormat = format;
                } else {
                    addCell(sheet, row, column, raw, format);
                }
            } else if (kind == 0x0207 && pendingRow >= 0) {
                Cursor cursor(chunks);
                addCell(sheet, pendingRow, pendingColumn, cursor.extended(), pendingFormat);
                pendingRow = -1;
            }
        }
    }
    if (book->sheets.isEmpty()) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    return true;
}

} // namespace

bool readXls(const QByteArray &bytes, Workbook *book, WorkbookError *error) {
    *error = WorkbookError::None;
    OleFile ole;
    if (!ole.open(bytes)) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    QByteArray stream = ole.stream(QStringLiteral("Workbook"));
    if (stream.isEmpty())
        stream = ole.stream(QStringLiteral("Book"));
    if (stream.isEmpty()) {
        *error = WorkbookError::NotAWorkbook;
        return false;
    }
    Workbook loaded;
    loaded.versionRead = 2;
    if (!parseWorkbook(stream, &loaded, error))
        return false;
    if (ole.hasStream(QStringLiteral("_VBA_PROJECT_CUR")))
        note(&loaded, QStringLiteral("macros"));
    *book = loaded;
    return true;
}

void registerXlsReader() {
    registerWorkbookReader(QStringLiteral("xls"), [](const QString &, const QByteArray &bytes, Workbook *book, WorkbookError *error) {
        return readXls(bytes, book, error);
    });
}
