#include "formula.h"

#include "functions.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace {

constexpr qint64 kMaxRangeCells = 100000;

SheetValue numberOrError(double n) {
    if (!std::isfinite(n))
        return SheetValue::error(QStringLiteral("#NUM!"));
    return SheetValue::fromNumber(n);
}

QString formatNumber(double n, const QLocale &locale) {
    if (!std::isfinite(n))
        return QStringLiteral("#NUM!");
    const double rounded = std::round(n);
    if (std::fabs(n) < 1e15 && std::fabs(n - rounded) < 1e-9)
        return locale.toString(static_cast<qlonglong>(rounded));
    // 'g' hides the binary dust on values like 1.2 * 4, then the locale's
    // decimal mark is what the reader expects.
    return locale.toString(n, 'g', 12);
}

enum class Kind { Number, Text, Boolean, Error, Ref, Range, Call, Unary, Binary, Percent };

struct Expr {
    Kind kind = Kind::Error;
    double number = 0;
    bool boolean = false;
    QString text;
    int row = -1;
    int column = -1;
    int row2 = -1;
    int column2 = -1;
    QVector<Expr> args;
};

Expr errExpr(const QString &code) {
    Expr e;
    e.kind = Kind::Error;
    e.text = code;
    return e;
}

class Parser {
public:
    explicit Parser(const QString &source) : s(source) {}

    Expr parse() {
        Expr e = expression();
        if (!fail.isEmpty())
            return errExpr(fail);
        skip();
        if (i < s.size())
            return errExpr(QStringLiteral("#VALUE!"));
        return e;
    }

private:
    QString s;
    int i = 0;
    QString fail;

    void skip() {
        while (i < s.size() && s.at(i).isSpace())
            ++i;
    }

    QChar peek() {
        skip();
        return i < s.size() ? s.at(i) : QChar();
    }

    bool eat(QChar c) {
        skip();
        if (i < s.size() && s.at(i) == c) {
            ++i;
            return true;
        }
        return false;
    }

    bool eatOp(const QString &op) {
        skip();
        if (s.mid(i, op.size()).compare(op, Qt::CaseInsensitive) != 0)
            return false;
        i += op.size();
        return true;
    }

    Expr expression() { return comparison(); }

    Expr comparison() {
        Expr left = concat();
        if (!fail.isEmpty())
            return left;
        for (;;) {
            QString op;
            if (eatOp(QStringLiteral("<>")))
                op = QStringLiteral("<>");
            else if (eatOp(QStringLiteral("<=")))
                op = QStringLiteral("<=");
            else if (eatOp(QStringLiteral(">=")))
                op = QStringLiteral(">=");
            else if (eatOp(QStringLiteral("=")))
                op = QStringLiteral("=");
            else if (eatOp(QStringLiteral("<")))
                op = QStringLiteral("<");
            else if (eatOp(QStringLiteral(">")))
                op = QStringLiteral(">");
            else
                break;
            Expr right = concat();
            left = binary(op, left, right);
            if (!fail.isEmpty())
                return left;
        }
        return left;
    }

    Expr concat() {
        Expr left = sum();
        if (!fail.isEmpty())
            return left;
        while (eat('&')) {
            left = binary(QStringLiteral("&"), left, sum());
            if (!fail.isEmpty())
                return left;
        }
        return left;
    }

    Expr sum() {
        Expr left = product();
        if (!fail.isEmpty())
            return left;
        for (;;) {
            QString op;
            if (eat('+'))
                op = QStringLiteral("+");
            else if (eat('-'))
                op = QStringLiteral("-");
            else
                break;
            left = binary(op, left, product());
            if (!fail.isEmpty())
                return left;
        }
        return left;
    }

    Expr product() {
        Expr left = power();
        if (!fail.isEmpty())
            return left;
        for (;;) {
            QString op;
            if (eat('*'))
                op = QStringLiteral("*");
            else if (eat('/'))
                op = QStringLiteral("/");
            else
                break;
            left = binary(op, left, power());
            if (!fail.isEmpty())
                return left;
        }
        return left;
    }

    // Right-associative, so 2^3^2 is 512, and 2^-3 is a power of a negative.
    Expr power() {
        Expr left = unary();
        if (!fail.isEmpty() || !eat('^'))
            return left;
        return binary(QStringLiteral("^"), left, power());
    }

    Expr unary() {
        if (eat('+'))
            return unaryExpr(QStringLiteral("+"), unary());
        if (eat('-'))
            return unaryExpr(QStringLiteral("-"), unary());
        return postfix();
    }

    Expr postfix() {
        Expr e = primary();
        if (!fail.isEmpty())
            return e;
        while (eat('%')) {
            Expr p;
            p.kind = Kind::Percent;
            p.args = {e};
            e = p;
        }
        return e;
    }

    Expr primary() {
        if (!fail.isEmpty())
            return errExpr(fail);
        const QChar c = peek();
        if (c == '(') {
            eat('(');
            Expr e = expression();
            if (!eat(')'))
                return broken(QStringLiteral("#VALUE!"));
            return e;
        }
        if (c == '"')
            return parseString();
        if (c.isDigit() || c == '.') {
            double n = 0;
            if (!parseNumber(&n))
                return broken(QStringLiteral("#VALUE!"));
            Expr e;
            e.kind = Kind::Number;
            e.number = n;
            return e;
        }
        if (c == '#')
            return parseErrorToken();
        if (c == '\'' || c.isLetter() || c == '$' || c == '_') {
            const int start = i;
            QString sheet;
            if (parseSheetPrefix(&sheet)) {
                int row = 0;
                int column = 0;
                if (!parseRef(&row, &column))
                    return broken(QStringLiteral("#REF!"));
                Expr e;
                e.kind = Kind::Ref;
                e.text = sheet;
                e.row = row;
                e.column = column;
                return e;
            }
            i = start;
            if (c == '\'')
                return broken(QStringLiteral("#VALUE!"));
            if (c.isLetter() || c == '$')
                return parseName();
            return broken(QStringLiteral("#VALUE!"));
        }
        return broken(QStringLiteral("#VALUE!"));
    }

    // Sheet2! or 'My Costs'! . Leaves the parser unmoved when this is not one.
    bool parseSheetPrefix(QString *name) {
        skip();
        const int start = i;
        if (i < s.size() && s.at(i) == '\'') {
            ++i;
            QString text;
            bool closed = false;
            while (i < s.size()) {
                if (s.at(i) == '\'') {
                    if (i + 1 < s.size() && s.at(i + 1) == '\'') {
                        text += '\'';
                        i += 2;
                        continue;
                    }
                    closed = true;
                    ++i;
                    break;
                }
                text += s.at(i++);
            }
            if (!closed || !eat('!')) {
                i = start;
                return false;
            }
            *name = text;
            return true;
        }
        if (i >= s.size() || !(s.at(i).isLetter() || s.at(i) == '_'))
            return false;
        const int from = i;
        while (i < s.size() && (s.at(i).isLetterOrNumber() || s.at(i) == '_'))
            ++i;
        if (i == from || i >= s.size() || s.at(i) != '!') {
            i = start;
            return false;
        }
        *name = s.mid(from, i - from);
        ++i;
        return true;
    }

    // #REF! and the other formula tokens are values, so a deleted cell can sit
    // inside a larger formula and still evaluate.
    Expr parseErrorToken() {
        const int start = i;
        if (i < s.size() && s.at(i) == '#')
            ++i;
        while (i < s.size() && (s.at(i).isLetter() || s.at(i) == '/' || s.at(i) == '!' || s.at(i) == '?'))
            ++i;
        const QString code = s.mid(start, i - start).toUpper();
        // #N/A is the only error token that does not end in ! or ?.
        if (!code.startsWith('#')
            || !(code == QLatin1String("#N/A") || code.endsWith('!') || code.endsWith('?')))
            return broken(QStringLiteral("#VALUE!"));
        return errExpr(code);
    }

    Expr parseString() {
        eat('"');
        QString text;
        while (i < s.size()) {
            const QChar c = s.at(i++);
            if (c == '"') {
                if (i < s.size() && s.at(i) == '"') {
                    text += '"';
                    ++i;
                    continue;
                }
                Expr e;
                e.kind = Kind::Text;
                e.text = text;
                return e;
            }
            text += c;
        }
        return broken(QStringLiteral("#VALUE!"));
    }

    bool parseNumber(double *out) {
        skip();
        const int start = i;
        while (i < s.size() && s.at(i).isDigit())
            ++i;
        if (i < s.size() && s.at(i) == '.') {
            ++i;
            const int afterDot = i;
            while (i < s.size() && s.at(i).isDigit())
                ++i;
            if (i == afterDot && i - 1 == start)
                i = start;
        }
        if (i > start && i < s.size() && (s.at(i) == 'e' || s.at(i) == 'E')) {
            const int mark = i++;
            if (i < s.size() && (s.at(i) == '+' || s.at(i) == '-'))
                ++i;
            const int digits = i;
            while (i < s.size() && s.at(i).isDigit())
                ++i;
            if (i == digits)
                i = mark;
        }
        if (i == start)
            return false;
        bool ok = false;
        *out = s.mid(start, i - start).toDouble(&ok);
        if (!ok) {
            i = start;
            return false;
        }
        return true;
    }

    // A cell reference, or letters that might be TRUE, FALSE, or a function.
    // SUM1 is a cell; SUM( is a call. The "(" is what decides.
    Expr parseName() {
        const int start = i;
        int row = 0;
        int column = 0;
        if (parseRef(&row, &column)) {
            Expr e;
            e.kind = Kind::Ref;
            e.row = row;
            e.column = column;
            return e;
        }
        i = start;
        skip();
        if (i < s.size() && s.at(i) == '$')
            return broken(QStringLiteral("#NAME?"));
        const int from = i;
        while (i < s.size() && s.at(i).isLetter())
            ++i;
        if (i == from)
            return broken(QStringLiteral("#NAME?"));
        const QString name = s.mid(from, i - from).toUpper();
        if (eat('('))
            return parseCall(name);
        if (name == QLatin1String("TRUE") || name == QLatin1String("FALSE")) {
            Expr e;
            e.kind = Kind::Boolean;
            e.boolean = name == QLatin1String("TRUE");
            return e;
        }
        return broken(QStringLiteral("#NAME?"));
    }

    bool parseRef(int *row, int *column) {
        skip();
        const int start = i;
        auto take = [&](bool letters) {
            if (i < s.size() && s.at(i) == '$')
                ++i;
            const int at = i;
            while (i < s.size() && (letters ? s.at(i).isLetter() : s.at(i).isDigit()))
                ++i;
            return s.mid(at, i - at);
        };
        const QString letters = take(true);
        const QString digits = take(false);
        if (letters.isEmpty() || digits.isEmpty()) {
            i = start;
            return false;
        }
        int c = 0;
        for (const QChar ch : letters) {
            c = c * 26 + (ch.toUpper().unicode() - u'A' + 1);
            if (c > 100000) {
                i = start;
                return false;
            }
        }
        bool ok = false;
        const int r = digits.toInt(&ok);
        if (!ok || r < 1 || c < 1) {
            i = start;
            return false;
        }
        *row = r - 1;
        *column = c - 1;
        return true;
    }

    Expr parseCall(const QString &name) {
        Expr e;
        e.kind = Kind::Call;
        e.text = name;
        if (eat(')'))
            return e;
        do {
            e.args.append(parseArg());
            if (!fail.isEmpty())
                return errExpr(fail);
        } while (eat(',') || eat(';'));
        if (!eat(')'))
            return broken(QStringLiteral("#VALUE!"));
        return e;
    }

    // A range is only an argument. Anywhere else, A1:B2 is not a value.
    Expr parseArg() {
        const int start = i;
        QString sheet;
        const bool hasSheet = parseSheetPrefix(&sheet);
        int row = 0;
        int column = 0;
        if (parseRef(&row, &column) && eat(':')) {
            QString sheet2;
            const bool hasSheet2 = parseSheetPrefix(&sheet2);
            if (hasSheet && hasSheet2 && sheet.compare(sheet2, Qt::CaseInsensitive) != 0)
                return broken(QStringLiteral("#VALUE!"));
            int row2 = 0;
            int column2 = 0;
            if (!parseRef(&row2, &column2))
                return broken(QStringLiteral("#REF!"));
            Expr e;
            e.kind = Kind::Range;
            e.text = hasSheet ? sheet : sheet2;
            e.row = row;
            e.column = column;
            e.row2 = row2;
            e.column2 = column2;
            return e;
        }
        i = start;
        return expression();
    }

    Expr binary(const QString &op, const Expr &left, const Expr &right) {
        Expr e;
        e.kind = Kind::Binary;
        e.text = op;
        e.args = {left, right};
        return e;
    }

    Expr unaryExpr(const QString &op, const Expr &inner) {
        Expr e;
        e.kind = Kind::Unary;
        e.text = op;
        e.args = {inner};
        return e;
    }

    Expr broken(const QString &code) {
        fail = code;
        return errExpr(code);
    }
};

QString asText(const SheetValue &value, const QLocale &locale) {
    if (value.type == SheetValue::Empty)
        return {};
    if (value.type == SheetValue::Text)
        return value.text;
    return value.display(locale);
}

bool asNumber(const SheetValue &value, double *out) {
    if (value.type == SheetValue::Number) {
        *out = value.number;
        return true;
    }
    if (value.type == SheetValue::Boolean) {
        *out = value.boolean ? 1 : 0;
        return true;
    }
    if (value.type == SheetValue::Empty) {
        *out = 0;
        return true;
    }
    return false;
}

bool asBool(const SheetValue &value, bool *out) {
    if (value.type == SheetValue::Boolean) {
        *out = value.boolean;
        return true;
    }
    if (value.type == SheetValue::Number) {
        *out = value.number != 0;
        return true;
    }
    if (value.type == SheetValue::Empty) {
        *out = false;
        return true;
    }
    return false;
}

class Evaluator {
public:
    Evaluator(const CellLookup &cell, const QLocale &locale, const SheetLookup &otherSheet = {})
        : cell(cell), otherSheet(otherSheet), locale(locale) {}

    SheetValue eval(const Expr &e) {
        switch (e.kind) {
        case Kind::Number:
            return SheetValue::fromNumber(e.number);
        case Kind::Text:
            return SheetValue::fromText(e.text);
        case Kind::Boolean:
            return SheetValue::booleanValue(e.boolean);
        case Kind::Error:
            return SheetValue::error(e.text);
        case Kind::Ref:
            return atRef(e, e.row, e.column);
        case Kind::Range:
            return SheetValue::error(QStringLiteral("#VALUE!"));
        case Kind::Percent: {
            const SheetValue inner = eval(e.args.at(0));
            if (inner.isError())
                return inner;
            double n = 0;
            if (!asNumber(inner, &n))
                return SheetValue::error(QStringLiteral("#VALUE!"));
            return numberOrError(n / 100.0);
        }
        case Kind::Unary:
            return evalUnary(e);
        case Kind::Binary:
            return evalBinary(e);
        case Kind::Call:
            return evalCall(e);
        }
        return SheetValue::error(QStringLiteral("#VALUE!"));
    }

    // Visits every cell of a range, or the one value of an expression.
    // Returns the first error, or empty when every cell was visited.
    SheetValue each(const Expr &e, const std::function<void(const SheetValue &)> &fn) {
        if (e.kind != Kind::Range) {
            const SheetValue v = eval(e);
            if (!v.isError())
                fn(v);
            return v.isError() ? v : SheetValue::empty();
        }
        const int r1 = std::min(e.row, e.row2);
        const int r2 = std::max(e.row, e.row2);
        const int c1 = std::min(e.column, e.column2);
        const int c2 = std::max(e.column, e.column2);
        const qint64 count = qint64(r2 - r1 + 1) * qint64(c2 - c1 + 1);
        if (count > kMaxRangeCells)
            return SheetValue::error(QStringLiteral("#NUM!"));
        for (int r = r1; r <= r2; ++r) {
            for (int c = c1; c <= c2; ++c) {
                const SheetValue v = atRef(e, r, c);
                if (v.isError())
                    return v;
                fn(v);
            }
        }
        return SheetValue::empty();
    }

    SheetValue atRef(const Expr &origin, int row, int column) {
        if (origin.text.isEmpty())
            return cell(row, column);
        if (!otherSheet)
            return SheetValue::error(QStringLiteral("#REF!"));
        return otherSheet(origin.text, row, column);
    }

private:
    CellLookup cell;
    SheetLookup otherSheet;
    QLocale locale;

    SheetValue evalUnary(const Expr &e) {
        const SheetValue inner = eval(e.args.at(0));
        if (inner.isError())
            return inner;
        double n = 0;
        if (!asNumber(inner, &n))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        return numberOrError(e.text == QLatin1String("-") ? -n : n);
    }

    SheetValue evalBinary(const Expr &e) {
        const SheetValue left = eval(e.args.at(0));
        if (left.isError())
            return left;
        const SheetValue right = eval(e.args.at(1));
        if (right.isError())
            return right;
        const QString op = e.text;
        if (op == QLatin1String("&"))
            return SheetValue::fromText(asText(left, locale) + asText(right, locale));
        if (op == QLatin1String("=") || op == QLatin1String("<>") || op == QLatin1String("<")
            || op == QLatin1String(">") || op == QLatin1String("<=") || op == QLatin1String(">="))
            return compare(left, right, op);

        double a = 0;
        double b = 0;
        if (!asNumber(left, &a) || !asNumber(right, &b))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        if (op == QLatin1String("+"))
            return numberOrError(a + b);
        if (op == QLatin1String("-"))
            return numberOrError(a - b);
        if (op == QLatin1String("*"))
            return numberOrError(a * b);
        if (op == QLatin1String("/")) {
            if (b == 0)
                return SheetValue::error(QStringLiteral("#DIV/0!"));
            return numberOrError(a / b);
        }
        if (op == QLatin1String("^"))
            return numberOrError(std::pow(a, b));
        return SheetValue::error(QStringLiteral("#VALUE!"));
    }

    SheetValue compare(const SheetValue &left, const SheetValue &right, const QString &op) const {
        double a = 0;
        double b = 0;
        const bool numbers = asNumber(left, &a) && asNumber(right, &b);
        if (!numbers && (op == QLatin1String("<") || op == QLatin1String(">") || op == QLatin1String("<=")
                         || op == QLatin1String(">=")))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        int cmp = 0;
        if (numbers) {
            cmp = a < b ? -1 : a > b ? 1 : 0;
        } else if ((left.type == SheetValue::Text || left.type == SheetValue::Empty)
                   && (right.type == SheetValue::Text || right.type == SheetValue::Empty)) {
            cmp = QString::compare(asText(left, locale), asText(right, locale), Qt::CaseInsensitive);
        } else if (op == QLatin1String("=")) {
            return SheetValue::booleanValue(false);
        } else if (op == QLatin1String("<>")) {
            return SheetValue::booleanValue(true);
        } else {
            return SheetValue::error(QStringLiteral("#VALUE!"));
        }
        const bool yes = op == QLatin1String("=")    ? cmp == 0
                         : op == QLatin1String("<>") ? cmp != 0
                         : op == QLatin1String("<")  ? cmp < 0
                         : op == QLatin1String(">")  ? cmp > 0
                         : op == QLatin1String("<=") ? cmp <= 0
                                                     : cmp >= 0;
        return SheetValue::booleanValue(yes);
    }

    SheetValue evalCall(const Expr &e) {
        const QString name = e.text;
        if (name == QLatin1String("IF"))
            return evalIf(e);
        if (name == QLatin1String("AND") || name == QLatin1String("OR"))
            return evalAndOr(e, name == QLatin1String("AND"));
        if (name == QLatin1String("NOT"))
            return evalNot(e);
        if (name == QLatin1String("SUM") || name == QLatin1String("AVERAGE") || name == QLatin1String("AVG")
            || name == QLatin1String("MIN") || name == QLatin1String("MAX") || name == QLatin1String("COUNT")
            || name == QLatin1String("COUNTA"))
            return evalAggregate(e, name);
        if (name == QLatin1String("ROUND") || name == QLatin1String("ABS") || name == QLatin1String("INT"))
            return evalNumeric(e, name);
        FunctionCall call;
        call.argc = e.args.size();
        call.valueAt = [&](int index) { return eval(e.args.at(index)); };
        call.isRange = [&](int index) { return e.args.at(index).kind == Kind::Range; };
        call.each = [&](int index, const std::function<void(const SheetValue &)> &visit) {
            return each(e.args.at(index), visit);
        };
        call.shape = [&](int index, int *rows, int *columns) {
            if (!rows || !columns || index < 0 || index >= e.args.size())
                return false;
            const Expr &arg = e.args.at(index);
            if (arg.kind != Kind::Range) {
                *rows = 1;
                *columns = 1;
                return true;
            }
            *rows = std::abs(arg.row2 - arg.row) + 1;
            *columns = std::abs(arg.column2 - arg.column) + 1;
            return true;
        };
        call.at = [&](int index, int row, int column) {
            if (index < 0 || index >= e.args.size())
                return SheetValue::error(QStringLiteral("#VALUE!"));
            const Expr &arg = e.args.at(index);
            if (arg.kind != Kind::Range) {
                if (row != 0 || column != 0)
                    return SheetValue::error(QStringLiteral("#REF!"));
                return eval(arg);
            }
            const int height = std::abs(arg.row2 - arg.row) + 1;
            const int width = std::abs(arg.column2 - arg.column) + 1;
            if (row < 0 || column < 0 || row >= height || column >= width)
                return SheetValue::error(QStringLiteral("#REF!"));
            return atRef(arg, std::min(arg.row, arg.row2) + row, std::min(arg.column, arg.column2) + column);
        };
        SheetValue registered;
        if (callSheetFunction(name, call, &registered))
            return registered;
        return SheetValue::error(QStringLiteral("#NAME?"));
    }

    // Only the taken branch is evaluated, so IF(TRUE, 1, 1/0) is 1.
    SheetValue evalIf(const Expr &e) {
        if (e.args.size() < 2 || e.args.size() > 3 || e.args.at(0).kind == Kind::Range)
            return SheetValue::error(QStringLiteral("#VALUE!"));
        const SheetValue cond = eval(e.args.at(0));
        if (cond.isError())
            return cond;
        bool yes = false;
        if (!asBool(cond, &yes))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        if (yes)
            return e.args.at(1).kind == Kind::Range ? SheetValue::error(QStringLiteral("#VALUE!"))
                                                    : eval(e.args.at(1));
        if (e.args.size() == 2)
            return SheetValue::booleanValue(false);
        return e.args.at(2).kind == Kind::Range ? SheetValue::error(QStringLiteral("#VALUE!")) : eval(e.args.at(2));
    }

    SheetValue evalNot(const Expr &e) {
        if (e.args.size() != 1 || e.args.at(0).kind == Kind::Range)
            return SheetValue::error(QStringLiteral("#VALUE!"));
        const SheetValue v = eval(e.args.at(0));
        if (v.isError())
            return v;
        bool yes = false;
        if (!asBool(v, &yes))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        return SheetValue::booleanValue(!yes);
    }

    SheetValue evalAndOr(const Expr &e, bool andAll) {
        if (e.args.isEmpty())
            return SheetValue::error(QStringLiteral("#VALUE!"));
        bool any = false;
        bool all = true;
        for (const Expr &arg : e.args) {
            const SheetValue problem = each(arg, [&](const SheetValue &v) {
                if (v.type == SheetValue::Empty)
                    return;
                bool yes = false;
                if (!asBool(v, &yes) && v.type != SheetValue::Text)
                    return;
                if (v.type == SheetValue::Text)
                    return;
                any = any || yes;
                all = all && yes;
            });
            if (problem.isError())
                return problem;
            // Text in a direct argument is an error; text in a range is skipped
            // above by treating it as neither true nor false. A direct text
            // argument still has to fail.
            if (arg.kind != Kind::Range) {
                const SheetValue v = eval(arg);
                if (v.type == SheetValue::Text)
                    return SheetValue::error(QStringLiteral("#VALUE!"));
            }
        }
        return SheetValue::booleanValue(andAll ? all : any);
    }

    SheetValue evalAggregate(const Expr &e, const QString &name) {
        if (e.args.isEmpty())
            return SheetValue::error(QStringLiteral("#VALUE!"));
        double sum = 0;
        double extreme = 0;
        int numbers = 0;
        int nonEmpty = 0;
        bool extremeSet = false;
        for (const Expr &arg : e.args) {
            const bool range = arg.kind == Kind::Range;
            const SheetValue problem = each(arg, [&](const SheetValue &v) {
                if (v.type != SheetValue::Empty)
                    ++nonEmpty;
                if (v.type == SheetValue::Number) {
                    sum += v.number;
                    ++numbers;
                    if (!extremeSet || (name == QLatin1String("MIN") ? v.number < extreme : v.number > extreme))
                        extreme = v.number;
                    extremeSet = true;
                } else if (!range && v.type == SheetValue::Boolean && name != QLatin1String("COUNT")
                           && name != QLatin1String("COUNTA")) {
                    const double n = v.boolean ? 1 : 0;
                    sum += n;
                    ++numbers;
                    if (!extremeSet || (name == QLatin1String("MIN") ? n < extreme : n > extreme))
                        extreme = n;
                    extremeSet = true;
                } else if (!range && v.type == SheetValue::Text && name != QLatin1String("COUNT")
                           && name != QLatin1String("COUNTA")) {
                    numbers = -1;
                }
            });
            if (problem.isError())
                return problem;
            if (numbers < 0)
                return SheetValue::error(QStringLiteral("#VALUE!"));
        }
        if (name == QLatin1String("COUNT"))
            return SheetValue::fromNumber(numbers);
        if (name == QLatin1String("COUNTA"))
            return SheetValue::fromNumber(nonEmpty);
        if (name == QLatin1String("MIN") || name == QLatin1String("MAX"))
            return SheetValue::fromNumber(extremeSet ? extreme : 0);
        if (numbers == 0)
            return SheetValue::error(QStringLiteral("#DIV/0!"));
        if (name == QLatin1String("AVERAGE") || name == QLatin1String("AVG"))
            return numberOrError(sum / numbers);
        return numberOrError(sum);
    }

    SheetValue evalNumeric(const Expr &e, const QString &name) {
        const int want = name == QLatin1String("ROUND") ? 1 : 1;
        if (e.args.size() < want || e.args.size() > (name == QLatin1String("ROUND") ? 2 : 1))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        if (e.args.at(0).kind == Kind::Range)
            return SheetValue::error(QStringLiteral("#VALUE!"));
        const SheetValue v = eval(e.args.at(0));
        if (v.isError())
            return v;
        double n = 0;
        if (!asNumber(v, &n))
            return SheetValue::error(QStringLiteral("#VALUE!"));
        if (name == QLatin1String("ABS"))
            return numberOrError(std::fabs(n));
        if (name == QLatin1String("INT"))
            return numberOrError(std::floor(n));
        int digits = 0;
        if (e.args.size() == 2) {
            if (e.args.at(1).kind == Kind::Range)
                return SheetValue::error(QStringLiteral("#VALUE!"));
            const SheetValue d = eval(e.args.at(1));
            if (d.isError())
                return d;
            double dv = 0;
            if (!asNumber(d, &dv))
                return SheetValue::error(QStringLiteral("#VALUE!"));
            digits = static_cast<int>(std::trunc(dv));
        }
        digits = std::clamp(digits, -12, 12);
        const double factor = std::pow(10.0, digits);
        return numberOrError(std::round(n * factor) / factor);
    }
};

bool wholeNumber(const QString &text, const QLocale &locale, double *out) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return false;
    bool ok = false;
    const double n = locale.toDouble(trimmed, &ok);
    if (!ok)
        return false;
    // toDouble stops at the first bad character on some inputs; require the
    // locale to format it back to the same digits, or accept a plain C number.
    const QString c = QLocale::c().toString(n, 'g', 12);
    if (QLocale::c().toDouble(trimmed, &ok) && ok && trimmed == QLocale::c().toString(QLocale::c().toDouble(trimmed), 'g', 12)) {
        *out = QLocale::c().toDouble(trimmed);
        return true;
    }
    Q_UNUSED(c);
    // Grouping separators make a round trip noisy. Accept the parse when every
    // character is a digit, a sign, or the locale's decimal and group marks.
    const QString decimal = locale.decimalPoint();
    const QString group = locale.groupSeparator();
    for (const QChar ch : trimmed) {
        if (ch.isDigit() || ch == '+' || ch == '-' || ch == 'e' || ch == 'E')
            continue;
        if (!decimal.isEmpty() && decimal.contains(ch))
            continue;
        if (!group.isEmpty() && group.contains(ch))
            continue;
        if (ch == '.' || ch == ',')
            continue;
        return false;
    }
    *out = n;
    return true;
}

} // namespace

SheetValue SheetValue::empty() { return {}; }

SheetValue SheetValue::fromNumber(double n) {
    SheetValue v;
    v.type = Number;
    v.number = n;
    return v;
}

SheetValue SheetValue::fromText(const QString &s) {
    SheetValue v;
    v.type = Text;
    v.text = s;
    return v;
}

SheetValue SheetValue::booleanValue(bool b) {
    SheetValue v;
    v.type = Boolean;
    v.boolean = b;
    return v;
}

SheetValue SheetValue::error(const QString &code) {
    SheetValue v;
    v.type = Error;
    v.text = code;
    return v;
}

QString SheetValue::display(const QLocale &locale) const {
    switch (type) {
    case Empty:
        return {};
    case Number:
        return formatNumber(number, locale);
    case Text:
        return text;
    case Boolean:
        return boolean ? QStringLiteral("TRUE") : QStringLiteral("FALSE");
    case Error:
        return text;
    }
    return {};
}

QString columnName(int column) {
    QString name;
    int n = column + 1;
    while (n > 0) {
        --n;
        name.prepend(QChar('A' + n % 26));
        n /= 26;
    }
    return name;
}

QString addressOf(int row, int column) {
    return columnName(column) + QString::number(row + 1);
}

bool parseAddress(const QString &text, int *row, int *column) {
    static const QRegularExpression address(QStringLiteral("^\\$?([A-Za-z]{1,3})\\$?([1-9][0-9]*)$"));
    const auto match = address.match(text.trimmed());
    if (!match.hasMatch())
        return false;
    int c = 0;
    for (const QChar ch : match.captured(1))
        c = c * 26 + (ch.toUpper().unicode() - u'A' + 1);
    bool ok = false;
    const int r = match.captured(2).toInt(&ok);
    if (!ok || r < 1 || c < 1)
        return false;
    *row = r - 1;
    *column = c - 1;
    return true;
}

SheetValue evaluateLiteral(const QString &raw, const QLocale &locale) {
    if (raw.isEmpty())
        return SheetValue::empty();
    if (raw.startsWith('\''))
        return SheetValue::fromText(raw.mid(1));
    const QString trimmed = raw.trimmed();
    if (trimmed.compare(QLatin1String("TRUE"), Qt::CaseInsensitive) == 0)
        return SheetValue::booleanValue(true);
    if (trimmed.compare(QLatin1String("FALSE"), Qt::CaseInsensitive) == 0)
        return SheetValue::booleanValue(false);
    double n = 0;
    if (wholeNumber(trimmed, locale, &n) || wholeNumber(trimmed, QLocale::c(), &n))
        return SheetValue::fromNumber(n);
    return SheetValue::fromText(raw);
}

namespace {

QString formatRef(int row, int column, bool absRow, bool absColumn) {
    QString text;
    if (absColumn)
        text += '$';
    text += columnName(column);
    if (absRow)
        text += '$';
    text += QString::number(row + 1);
    return text;
}

// A sheet prefix is copied as typed. The callback sees the sheet name, empty
// when the reference is on the current sheet, and returns the cell part.
QString rewriteReferences(
    const QString &raw, const std::function<QString(const QString &, const QString &, int, int, bool, bool)> &rewrite,
    const std::function<QString(const QString &)> &renamePrefix = {}) {
    if (!raw.startsWith('='))
        return raw;
    QString out;
    for (int i = 0; i < raw.size();) {
        if (raw.at(i) == '"') {
            const int start = i++;
            while (i < raw.size()) {
                if (raw.at(i) == '"') {
                    ++i;
                    if (i < raw.size() && raw.at(i) == '"') {
                        ++i;
                        continue;
                    }
                    break;
                }
                ++i;
            }
            out += raw.mid(start, i - start);
            continue;
        }
        QString sheet;
        QString prefix;
        if (raw.at(i) == '\'') {
            int j = i + 1;
            QString name;
            bool closed = false;
            while (j < raw.size()) {
                if (raw.at(j) == '\'') {
                    if (j + 1 < raw.size() && raw.at(j + 1) == '\'') {
                        name += '\'';
                        j += 2;
                        continue;
                    }
                    closed = true;
                    ++j;
                    break;
                }
                name += raw.at(j++);
            }
            if (closed && j < raw.size() && raw.at(j) == '!') {
                prefix = raw.mid(i, j + 1 - i);
                sheet = name;
                i = j + 1;
            }
        } else if (raw.at(i).isLetter() || raw.at(i) == '_') {
            int j = i;
            while (j < raw.size() && (raw.at(j).isLetterOrNumber() || raw.at(j) == '_'))
                ++j;
            if (j > i && j < raw.size() && raw.at(j) == '!') {
                sheet = raw.mid(i, j - i);
                prefix = sheet + QLatin1Char('!');
                i = j + 1;
            }
        }
        const QString mapped = renamePrefix && !sheet.isEmpty() ? renamePrefix(sheet) : QString();
        const QString head = mapped.isEmpty() ? prefix : mapped;
        if (i >= raw.size()) {
            out += head;
            break;
        }
        if (raw.at(i) == '$' || raw.at(i).isLetter()) {
            const int start = i;
            bool absColumn = false;
            if (raw.at(i) == '$') {
                absColumn = true;
                ++i;
            }
            const int letters = i;
            while (i < raw.size() && raw.at(i).isLetter())
                ++i;
            if (i == letters) {
                out += head + raw.mid(start, i - start);
                continue;
            }
            bool absRow = false;
            if (i < raw.size() && raw.at(i) == '$') {
                absRow = true;
                ++i;
            }
            const int digits = i;
            while (i < raw.size() && raw.at(i).isDigit())
                ++i;
            if (i == digits) {
                out += head + raw.mid(start, i - start);
                continue;
            }
            int row = 0;
            int column = 0;
            if (!parseAddress(raw.mid(start, i - start), &row, &column)) {
                out += head + raw.mid(start, i - start);
                continue;
            }
            const QString cell = rewrite(sheet, raw.mid(start, i - start), row, column, absRow, absColumn);
            out += cell == QLatin1String("#REF!") ? cell : head + cell;
            continue;
        }
        out += head;
        if (prefix.isEmpty())
            out += raw.at(i++);
    }
    return out;
}

QString sheetPrefix(const QString &name) {
    bool plain = !name.isEmpty() && (name.at(0).isLetter() || name.at(0) == '_');
    for (const QChar ch : name) {
        if (!ch.isLetterOrNumber() && ch != '_')
            plain = false;
    }
    if (plain)
        return name + QLatin1Char('!');
    QString quoted = name;
    quoted.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + quoted + QStringLiteral("\'!");
}

QString moved(int row, int column, bool absRow, bool absColumn, int dRow, int dColumn, const QString &original) {
    const int nextRow = absRow ? row : row + dRow;
    const int nextColumn = absColumn ? column : column + dColumn;
    if (nextRow < 0 || nextColumn < 0)
        return QStringLiteral("#REF!");
    if (nextRow == row && nextColumn == column)
        return original;
    return formatRef(nextRow, nextColumn, absRow, absColumn);
}

} // namespace

QString shiftReferences(const QString &raw, int dRow, int dColumn) {
    if (dRow == 0 && dColumn == 0)
        return raw;
    return rewriteReferences(raw, [&](const QString &, const QString &text, int row, int column, bool absRow, bool absColumn) {
        return moved(row, column, absRow, absColumn, dRow, dColumn, text);
    });
}

QString shiftReferencesForInsert(const QString &raw, bool rows, int at, int count) {
    return rewriteReferences(raw, [&](const QString &sheet, const QString &text, int row, int column, bool absRow, bool absColumn) {
        if (!sheet.isEmpty())
            return text;
        const int index = rows ? row : column;
        if (index < at)
            return text;
        const int nextRow = row + (rows ? count : 0);
        const int nextColumn = column + (rows ? 0 : count);
        return formatRef(nextRow, nextColumn, absRow, absColumn);
    });
}

QString shiftReferencesForDelete(const QString &raw, bool rows, int at, int count) {
    return rewriteReferences(raw, [&](const QString &sheet, const QString &text, int row, int column, bool absRow, bool absColumn) {
        if (!sheet.isEmpty())
            return text;
        const int index = rows ? row : column;
        if (index >= at && index < at + count)
            return QStringLiteral("#REF!");
        if (index < at)
            return text;
        // Drop the absolute lock for the delta math, then put the original lock back.
        const int nextRow = row - (rows ? count : 0);
        const int nextColumn = column - (rows ? 0 : count);
        if (nextRow < 0 || nextColumn < 0)
            return QStringLiteral("#REF!");
        return formatRef(nextRow, nextColumn, absRow, absColumn);
    });
}

QString renameSheetReferences(const QString &raw, const QString &from, const QString &to) {
    if (from.compare(to, Qt::CaseInsensitive) == 0 || !raw.startsWith('='))
        return raw;
    const QString next = sheetPrefix(to);
    return rewriteReferences(
        raw,
        [](const QString &, const QString &text, int, int, bool, bool) { return text; },
        [&](const QString &sheet) {
            return sheet.compare(from, Qt::CaseInsensitive) == 0 ? next : QString();
        });
}

SheetValue evaluateFormula(const QString &formula, const CellLookup &cell, const QLocale &locale,
                           const SheetLookup &otherSheet) {
    const QString body = formula.startsWith('=') ? formula.mid(1) : formula;
    if (body.trimmed().isEmpty())
        return SheetValue::error(QStringLiteral("#VALUE!"));
    Parser parser(body);
    const Expr expr = parser.parse();
    Evaluator evaluator(cell, locale, otherSheet);
    return evaluator.eval(expr);
}
