#include "lex.h"

#include <cassert>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "diagnostic.h"
#include "token.h"

namespace lex {

namespace {

// ---------------- low-level scanner over a Stream ----------------

char peek(Stream const& s) {
    if (s.pos >= (int)s.source->size()) return '\0';
    return (*s.source)[s.pos];
}

char peek2(Stream const& s) {
    if (s.pos + 1 >= (int)s.source->size()) return '\0';
    return (*s.source)[s.pos + 1];
}

char advance(Stream& s) {
    char c = (*s.source)[s.pos++];
    if (c == '\n') { s.line++; s.col = 1; }
    else { s.col++; }
    return c;
}

void setFatal(Stream& s, int line, int col, int len, std::string const& msg) {
    if (s.fatal) return;   // first error wins
    s.fatal = true;
    s.fatal_line = line;
    s.fatal_col = col;
    s.fatal_length = len;
    s.fatal_msg = msg;
}

token::Token errorToken(Stream const& s) {
    return {token::Kind::kError, "", s.file_id, s.fatal_line, s.fatal_col, s.fatal_length};
}

char closeCharFor(token::Kind k) {
    if (k == token::Kind::kRParen)   return ')';
    if (k == token::Kind::kRBrace)   return '}';
    if (k == token::Kind::kRBracket) return ']';
    assert(false && "closeCharFor: not a close-bracket kind");
    __builtin_unreachable();
}

char openCharFor(char close) {
    if (close == ')') return '(';
    if (close == '}') return '{';
    if (close == ']') return '[';
    assert(false && "openCharFor: not a close-bracket char");
    __builtin_unreachable();
}

void skipWhitespaceAndComments(Stream& s) {
    int depth = 0;
    int open_line = 0, open_col = 0;   // the outermost unclosed `/*`, for the
                                       // "Unterminated block comment." caret
    bool in_line = false;
    while (s.pos < (int)s.source->size()) {
        char c = peek(s);
        char d = peek2(s);

        if (!in_line && depth == 0 && (c == '/' || c == '*')) {
            int p = s.pos + 1;
            if (p < (int)s.source->size() && (*s.source)[p] == '\\') {
                int q = p + 1;
                while (q < (int)s.source->size()
                    && ((*s.source)[q] == ' ' || (*s.source)[q] == '\t' || (*s.source)[q] == '\r')) q++;
                if (q < (int)s.source->size() && (*s.source)[q] == '\n') {
                    int r = q + 1;
                    while (r < (int)s.source->size()
                        && ((*s.source)[r] == ' ' || (*s.source)[r] == '\t' || (*s.source)[r] == '\r')) r++;
                    if (r < (int)s.source->size()) {
                        char e = (*s.source)[r];
                        bool match = (c == '/' && (e == '/' || e == '*'))
                                  || (c == '*' && e == '/');
                        if (match) {
                            std::string pair = {c, e};
                            setFatal(s, s.line, s.col + 1, 1,
                                "Escaped newline breaking comment token '" + pair + "'.");
                            return;
                        }
                    }
                }
            }
        }

        if (c == '/' && d == '/') {
            in_line = true;
            advance(s); advance(s);
            continue;
        }
        if (c == '/' && d == '*') {
            if (depth == 0) { open_line = s.line; open_col = s.col; }
            depth++;
            advance(s); advance(s);
            continue;
        }
        if (c == '*' && d == '/') {
            if (depth == 0) {
                setFatal(s, s.line, s.col, 2, "Unmatched '*/'.");
                return;
            }
            depth--;
            advance(s); advance(s);
            continue;
        }
        if (in_line) {
            if (c == '\n') { in_line = false; advance(s); continue; }
            if (c == '\\') {
                int p = s.pos + 1;
                while (p < (int)s.source->size()
                    && ((*s.source)[p] == ' ' || (*s.source)[p] == '\t'
                        || (*s.source)[p] == '\r')) p++;
                if (p < (int)s.source->size() && (*s.source)[p] == '\n') {
                    if (p != s.pos + 1) {
                        setFatal(s, s.line, s.col, 1,
                            "Whitespace between line-continuation '\\' and newline.");
                        return;
                    }
                    advance(s); advance(s);
                    continue;
                }
            }
            advance(s);
            continue;
        }
        if (depth > 0) { advance(s); continue; }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            advance(s);
            continue;
        }
        break;
    }
    // Caret the OPENING `/*` (length 2), not the useless end of file where the
    // scan finally runs out — that is where the user fixes the missing `*/`.
    if (depth > 0)
        setFatal(s, open_line, open_col, 2, "Unterminated block comment.");
}

token::Token readCharLiteral(Stream& s) {
    int open_line = s.line, open_col = s.col, open_pos = s.pos;
    advance(s); // consume opening '
    std::string content;
    while (s.pos < (int)s.source->size()
           && peek(s) != '\'' && peek(s) != '\n') {
        if (peek(s) == '\\') {
            content += advance(s);   // backslash
            if (s.pos < (int)s.source->size() && peek(s) != '\n') {
                content += advance(s);   // escaped char
            }
            continue;
        }
        content += advance(s);
    }
    if (peek(s) != '\'') {
        int line_end = open_pos;
        while (line_end < (int)s.source->size()
               && (*s.source)[line_end] != '\n') ++line_end;
        setFatal(s, open_line, open_col, line_end - open_pos,
                 "Unterminated character literal.");
        return {token::Kind::kError, "", 0, 0, 0, 0};
    }
    advance(s); // consume closing '
    return {token::Kind::kCharLiteral, content, 0, 0, 0, 0};
}

token::Token readString(Stream& s) {
    int open_line = s.line, open_col = s.col, open_pos = s.pos;
    advance(s);
    std::string value;
    while (s.pos < (int)s.source->size() && peek(s) != '"') {
        if (peek(s) == '\n') break;   // bare newline → unterminated (escaped \<newline> handled below)
        char c = advance(s);
        if (c == '\\') {
            char esc = advance(s);
            switch (esc) {
                case 'n':  value += '\n'; break;
                case 't':  value += '\t'; break;
                case '0':  value += '\0'; break;
                case '\\': value += '\\'; break;
                case '"':  value += '"';  break;
                case '\n': break;   // intentional n/a: line continuation in string literal — consume \-newline, contribute nothing
                default:
                    setFatal(s, s.line, s.col, 1,
                        std::string("Unknown escape sequence: '\\") + esc + "'.");
                    return {token::Kind::kError, "", 0, 0, 0, 0};
            }
        } else {
            value += c;
        }
    }
    if (peek(s) != '"') {
        int line_end = open_pos;
        while (line_end < (int)s.source->size()
               && (*s.source)[line_end] != '\n') ++line_end;
        setFatal(s, open_line, open_col, line_end - open_pos,
                 "Unterminated string literal.");
        return {token::Kind::kError, "", 0, 0, 0, 0};
    }
    advance(s);
    return {token::Kind::kStringLiteral, value, 0, 0, 0, 0};
}

token::Token readNumber(Stream& s) {
    std::string value;
    if (peek(s) == '0' && (peek2(s) == 'x' || peek2(s) == 'X')) {
        int prefix_line = s.line, prefix_col = s.col;
        std::string text;
        text += advance(s);   // '0'
        text += advance(s);   // 'x' or 'X'
        std::string digits;
        while (s.pos < (int)s.source->size() && (isxdigit(peek(s)) || peek(s) == '_')) {
            char ch = advance(s);
            if (ch != '_') digits += ch;
        }
        if (digits.empty()) {
            setFatal(s, prefix_line, prefix_col, 2, "Hex literal missing digits.");
            return {token::Kind::kError, "", 0, 0, 0, 0};
        }
        text += digits;
        return {token::Kind::kUintLiteral, text, 0, 0, 0, 0};
    }
    if (peek(s) == '0' && (peek2(s) == 'b' || peek2(s) == 'B')) {
        int prefix_line = s.line, prefix_col = s.col;
        std::string text;
        text += advance(s);   // '0'
        text += advance(s);   // 'b' or 'B'
        std::string digits;
        while (s.pos < (int)s.source->size() && (peek(s) == '0' || peek(s) == '1' || peek(s) == '_')) {
            char ch = advance(s);
            if (ch != '_') digits += ch;
        }
        if (digits.empty()) {
            setFatal(s, prefix_line, prefix_col, 2, "Binary literal missing digits.");
            return {token::Kind::kError, "", 0, 0, 0, 0};
        }
        text += digits;
        return {token::Kind::kUintLiteral, text, 0, 0, 0, 0};
    }
    while (s.pos < (int)s.source->size() && (isdigit(peek(s)) || peek(s) == '_'))
        value += advance(s);
    std::string clean;
    for (char c : value) if (c != '_') clean += c;
    bool is_float = false;
    if (peek(s) == '.' && peek2(s) != '.') {
        is_float = true;
        clean += advance(s);
        while (s.pos < (int)s.source->size() && (isdigit(peek(s)) || peek(s) == '_')) {
            char ch = advance(s);
            if (ch != '_') clean += ch;
        }
    }
    if (peek(s) == 'e' || peek(s) == 'E') {
        is_float = true;
        clean += advance(s);
        if (peek(s) == '+' || peek(s) == '-') clean += advance(s);
        if (!isdigit(peek(s))) {
            setFatal(s, s.line, s.col, 1, "Malformed exponent: expected a digit.");
            return {token::Kind::kError, clean, 0, 0, 0, 0};
        }
        while (s.pos < (int)s.source->size() && (isdigit(peek(s)) || peek(s) == '_')) {
            char ch = advance(s);
            if (ch != '_') clean += ch;
        }
    }
    return {is_float ? token::Kind::kFloatLiteral : token::Kind::kIntLiteral, clean, 0, 0, 0, 0};
}

token::Token readIdentifierOrKeyword(Stream& s) {
    std::string value;
    while (s.pos < (int)s.source->size() && (isalnum(peek(s)) || peek(s) == '_'))
        value += advance(s);

    struct KW { char const* name; token::Kind kind; };
    static KW const table[] = {
        {"int",      token::Kind::kInt},
        {"int8",     token::Kind::kInt8},
        {"int16",    token::Kind::kInt16},
        {"int32",    token::Kind::kInt32},
        {"int64",    token::Kind::kInt64},
        {"uint",     token::Kind::kUint},
        {"uint8",    token::Kind::kUint8},
        {"uint16",   token::Kind::kUint16},
        {"uint32",   token::Kind::kUint32},
        {"uint64",   token::Kind::kUint64},
        {"char",     token::Kind::kChar},
        {"intptr",   token::Kind::kIntptr},
        {"float32",  token::Kind::kFloat32},
        {"float",    token::Kind::kFloat},
        {"float64",  token::Kind::kFloat64},
        {"bool",     token::Kind::kBool},
        {"void",     token::Kind::kVoid},
        {"return",   token::Kind::kReturn},
        {"true",     token::Kind::kBoolLiteral},
        {"false",    token::Kind::kBoolLiteral},
        {"if",       token::Kind::kIf},
        {"else",     token::Kind::kElse},
        {"while",    token::Kind::kWhile},
        {"for",      token::Kind::kFor},
        {"break",    token::Kind::kBreak},
        {"continue", token::Kind::kContinue},
        {"enum",     token::Kind::kEnum},
        {"switch",   token::Kind::kSwitch},
        {"default",  token::Kind::kDefault},
        {"new",      token::Kind::kNew},
        {"delete",   token::Kind::kDelete},
        {"nullptr",  token::Kind::kNullptr},
        {"self",     token::Kind::kSelf},
        {"import",   token::Kind::kImport},
        {"virtual",  token::Kind::kVirtual},
        {"sizeof",   token::Kind::kSizeof},
        {"op",       token::Kind::kOp},
        {"mutable",  token::Kind::kMutable},
        {"const",    token::Kind::kConst},
        {"alias",    token::Kind::kAlias},
        {"global",   token::Kind::kGlobal},
    };
    for (auto const& kw : table) {
        if (value == kw.name) return {kw.kind, value, 0, 0, 0, 0};
    }
    return {token::Kind::kIdentifier, value, 0, 0, 0, 0};
}

}  // namespace

// ---------------- public scanner API ----------------

Stream open(int file_id, std::string const& source) {
    Stream s;
    s.file_id = file_id;
    s.source = &source;
    return s;
}

token::Token next(Stream& s) {
    if (!s.pending.empty()) {
        token::Token t = s.pending.front();
        s.pending.pop_front();
        return t;
    }
    if (s.fatal) return errorToken(s);

    skipWhitespaceAndComments(s);
    if (s.fatal) return errorToken(s);

    int sl = s.line, sc = s.col, sp = s.pos;
    if (s.pos >= (int)s.source->size()) {
        return {token::Kind::kEndOfFile, "", s.file_id, sl, sc, 0};
    }

    char c = peek(s);
    token::Token t;
    if (c == '"')                    t = readString(s);
    else if (c == '\'')              t = readCharLiteral(s);
    else if (isdigit(c))             t = readNumber(s);
    else if (isalpha(c) || c == '_') t = readIdentifierOrKeyword(s);
    else {
        advance(s);
        switch (c) {
            case '(': t = {token::Kind::kLParen,    "(", 0, 0, 0, 0}; break;
            case ')': t = {token::Kind::kRParen,    ")", 0, 0, 0, 0}; break;
            case '{': t = {token::Kind::kLBrace,    "{", 0, 0, 0, 0}; break;
            case '}': t = {token::Kind::kRBrace,    "}", 0, 0, 0, 0}; break;
            case ';': t = {token::Kind::kSemicolon, ";", 0, 0, 0, 0}; break;
            case ',': t = {token::Kind::kComma,     ",", 0, 0, 0, 0}; break;
            case '+':
                if (peek(s) == '+')      { advance(s); t = {token::Kind::kPlusPlus, "++", 0, 0, 0, 0}; }
                else if (peek(s) == '=') { advance(s); t = {token::Kind::kPlusEq,   "+=", 0, 0, 0, 0}; }
                else                     {             t = {token::Kind::kPlus,     "+",  0, 0, 0, 0}; }
                break;
            case '-':
                if (peek(s) == '-')      { advance(s); t = {token::Kind::kMinusMinus, "--", 0, 0, 0, 0}; }
                else if (peek(s) == '=') { advance(s); t = {token::Kind::kMinusEq,    "-=", 0, 0, 0, 0}; }
                else                     {             t = {token::Kind::kMinus,      "-",  0, 0, 0, 0}; }
                break;
            case '*':
                if (peek(s) == '=') { advance(s); t = {token::Kind::kStarEq, "*=", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kStar,   "*",  0, 0, 0, 0}; }
                break;
            case '/':
                if (peek(s) == '=') { advance(s); t = {token::Kind::kSlashEq, "/=", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kSlash,   "/",  0, 0, 0, 0}; }
                break;
            case '%':
                if (peek(s) == '=') { advance(s); t = {token::Kind::kPercentEq, "%=", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kPercent,   "%",  0, 0, 0, 0}; }
                break;
            case '!':
                if (peek(s) == '=') { advance(s); t = {token::Kind::kNotEq, "!=", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kNot,   "!",  0, 0, 0, 0}; }
                break;
            case '=':
                if (peek(s) == '=') { advance(s); t = {token::Kind::kEqEq,   "==", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kEquals, "=",  0, 0, 0, 0}; }
                break;
            case '<':
                if (peek(s) == '<') {
                    advance(s);
                    if (peek(s) == '=') { advance(s); t = {token::Kind::kLShiftEq, "<<=", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kLShift,   "<<",  0, 0, 0, 0}; }
                } else if (peek(s) == '=') { advance(s); t = {token::Kind::kLtEq, "<=", 0, 0, 0, 0}; }
                else if (peek(s) == '-' && peek2(s) == '-') {
                    advance(s); advance(s);
                    if (peek(s) == '>') { advance(s); t = {token::Kind::kArrowBoth, "<-->", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kArrowLeft, "<--",  0, 0, 0, 0}; }
                }
                else { t = {token::Kind::kLt, "<", 0, 0, 0, 0}; }
                break;
            case '>':
                if (peek(s) == '>') {
                    advance(s);
                    if (peek(s) == '=') { advance(s); t = {token::Kind::kRShiftEq, ">>=", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kRShift,   ">>",  0, 0, 0, 0}; }
                } else if (peek(s) == '=') { advance(s); t = {token::Kind::kGtEq, ">=", 0, 0, 0, 0}; }
                else                       {             t = {token::Kind::kGt,   ">",  0, 0, 0, 0}; }
                break;
            case '&':
                if (peek(s) == '&') {
                    advance(s);
                    if (peek(s) == '=') { advance(s); t = {token::Kind::kAndEq, "&&=", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kAnd,   "&&",  0, 0, 0, 0}; }
                } else if (peek(s) == '=') { advance(s); t = {token::Kind::kBitAndEq, "&=", 0, 0, 0, 0}; }
                else                       {             t = {token::Kind::kBitAnd,   "&",  0, 0, 0, 0}; }
                break;
            case '|':
                if (peek(s) == '|') {
                    advance(s);
                    if (peek(s) == '=') { advance(s); t = {token::Kind::kOrEq, "||=", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kOr,   "||",  0, 0, 0, 0}; }
                } else if (peek(s) == '=') { advance(s); t = {token::Kind::kBitOrEq, "|=", 0, 0, 0, 0}; }
                else                       {             t = {token::Kind::kBitOr,   "|",  0, 0, 0, 0}; }
                break;
            case '^': {
                int n = 1;
                while (peek(s) == '^') { advance(s); n++; }
                if (n >= 3) {
                    // All `^` tokens carry the same start position (matches v1 quirk).
                    int len = s.pos - sp;
                    t = {token::Kind::kBitXor, "^", s.file_id, sl, sc, len};
                    for (int k = 1; k < n; k++) {
                        s.pending.push_back({token::Kind::kBitXor, "^", s.file_id, sl, sc, len});
                    }
                } else if (n == 2) {
                    if (peek(s) == '=') { advance(s); t = {token::Kind::kXorXorEq, "^^=", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kXorXor,   "^^",  0, 0, 0, 0}; }
                } else /* n == 1 */ {
                    if (peek(s) == '=') { advance(s); t = {token::Kind::kBitXorEq, "^=", 0, 0, 0, 0}; }
                    else                {             t = {token::Kind::kBitXor,   "^",  0, 0, 0, 0}; }
                }
                break;
            }
            case '~':
                t = {token::Kind::kBitNot, "~", 0, 0, 0, 0};
                break;
            case '.':
                if (peek(s) == '.' && s.pos + 1 < (int)s.source->size() && (*s.source)[s.pos + 1] == '.') {
                    advance(s); advance(s);
                    t = {token::Kind::kEllipsis, "...", 0, 0, 0, 0};
                } else if (peek(s) == '.') {
                    advance(s);
                    t = {token::Kind::kDotDot, "..", 0, 0, 0, 0};
                } else /* single dot */ {
                    t = {token::Kind::kDot, ".", 0, 0, 0, 0};
                }
                break;
            case ':':
                if (peek(s) == ':') { advance(s); t = {token::Kind::kColonColon, "::", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kColon,      ":",  0, 0, 0, 0}; }
                break;
            case '[': t = {token::Kind::kLBracket, "[", 0, 0, 0, 0}; break;
            case ']': t = {token::Kind::kRBracket, "]", 0, 0, 0, 0}; break;
            case '#':
                if (peek(s) == '#') { advance(s); t = {token::Kind::kHashHash, "##", 0, 0, 0, 0}; }
                else                {             t = {token::Kind::kHash,     "#",  0, 0, 0, 0}; }
                break;
            default:
                setFatal(s, sl, sc, 1,
                    std::string("Unexpected character: '") + c + "'.");
                return errorToken(s);
        }
    }

    if (s.fatal) return errorToken(s);

    // Fill position fields if a case left them at 0 (the `^`-run case sets its own).
    if (t.line == 0) {
        t.file_id = s.file_id;
        t.line = sl;
        t.col = sc;
        t.length = s.pos - sp;
    }
    return t;
}

// ---------------- ImportWrapper ----------------

namespace {

// Where `import <module>;` looks. A BARE name (`import tmpl_lib;`) tries the
// importing file's own directory, then each -I root; a DOTTED name
// (`import slids.vector;` -> slids/vector.slh) tries the -I roots only — a
// package path is spelled from a root, never from wherever the importer sits.
// Returns the found header's path, or "" (the caller reports).
std::string findHeader(std::string const& module, std::string const& source_dir,
                       std::vector<std::string> const& import_paths) {
    std::string header = token::modulePath(module) + ".slh";
    std::vector<std::string> search;
    if (module.find('.') == std::string::npos)
        search.push_back(source_dir.empty() ? std::string(".") : source_dir);
    for (auto& p : import_paths) search.push_back(p);
    for (auto& dir : search) {
        std::filesystem::path candidate = std::filesystem::path(dir) / header;
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) return candidate.string();
    }
    return "";
}

struct ImportWrapper {
    token::List& out;
    diagnostic::Sink& diag;
    std::vector<std::string> const& import_paths;
    // CANONICAL paths of every file opened (token::canonicalPath): one file
    // reached by two spellings (`./b.slh`, `../x/b.slh`) opens once.
    std::set<std::string>& imported_once;
    std::string root_path;   // the primary source's path
    bool load_all = false;   // --scan-deps: load every template source
    bool fatal = false;
    // Headers whose template source has been requested (loaded, or found absent).
    std::set<int> full_set;
    // The `import` keyword of each out.import_stmts entry, parked after kEndOfInput by
    // run() so a diagnostic can point at the statement.
    std::vector<token::Token> parked;
    // Errors about an import statement, raised once its token is parked: (stmt, msg).
    std::vector<std::pair<int, std::string>> deferred;

    // `owner` is the PRIVACY OWNER in force here (token::File::private_owner):
    // the side-loaded template source this file was reached through, or -1 on a
    // header-only chain. It propagates to every file this one imports.
    void processFile(int file_id, std::string const& source_dir, int owner);
    // Import `module`.slh as if an `import module;` appeared in `from_file` —
    // the driver-injected form (unused since the stage writes its own root). Errors
    // attribute bare ({-1,-1}: no source token exists for an injected import).
    void importModule(std::string const& module, std::string const& source_dir,
                      int from_file, int owner);
    // STICKY PUBLIC: an already-open file reached again on a PUBLIC chain is
    // public from now on — and so is everything it pulled in, which is why this
    // walks the imported_by subtree rather than clearing one flag.
    void publicize(int file_id);
    // Load the TEMPLATE SOURCE `module`.sl sitting beside header `module`.slh in
    // the SAME directory (makeFull — i.e. only for `import+`, or --scan-deps) —
    // only when the header declares a template: an instance of the header's
    // templates over a locally defined private class needs bodies to clone, and
    // only that file has them. Skipped when the root IS that file
    // (compared by PATH, never by name: a consumer that merely shares the stem
    // is not the module's source). Marked template_source: resolve strips
    // everything but template content.
    void loadTemplateSource(std::string const& header_path, int header_file_id,
                            int owner);
    // THE SOURCE IS THE AUTHOR'S CALL (`import+`). Load `h`'s template source, then —
    // spec 2 — the sources of every template header that header or its source
    // imports, recursively: a private-class instance of h's template may mint one of
    // theirs inside its body. Collects every header reached into `col` (the
    // statement's full_headers). `owner` is the privacy zone in force at `h`.
    void makeFull(int h, int owner, std::vector<int>& col, std::set<int>& seen);
    // Record one consumed import statement; returns its index in out.import_stmts.
    int recordStmt(int file_id, token::Token const& kw, std::string const& module,
                   bool plus);
    // After `import[+] module` reached header `h` (new or deduped): the per-statement
    // rules, then the source load when asked for.
    void finishImport(int stmt, int h, int owner);
    int sourceOf(int h) const;
    int fileByPath(std::string const& path) const;
    // True if the header's OWN tokens declare a template: a name followed by a
    // balanced `<...>` and then `(` (class / function / method template) or `=`
    // (alias template). A use (`Vector<int> v;`, `alias V = Vector<int>;`) is
    // followed by neither. Lexical, so it errs toward loading — a spurious load
    // is harmless (resolve strips everything but template content).
    bool declaresTemplate(int header_file_id) const;
};

bool ImportWrapper::declaresTemplate(int header_file_id) const {
    std::vector<token::Token> const& t = out.tokens;
    for (std::size_t i = 0; i + 1 < t.size(); i++) {
        if (t[i].file_id != header_file_id || t[i].kind != token::Kind::kIdentifier
            || t[i + 1].kind != token::Kind::kLt || t[i + 1].file_id != header_file_id)
            continue;
        int depth = 0;
        std::size_t j = i + 1;
        for (; j < t.size() && t[j].file_id == header_file_id; j++) {
            token::Kind k = t[j].kind;
            if (k == token::Kind::kLt) depth++;
            else if (k == token::Kind::kGt) depth--;
            else if (k == token::Kind::kRShift) depth -= 2;
            else if (k == token::Kind::kSemicolon || k == token::Kind::kLBrace
                     || k == token::Kind::kRBrace) break;
            if (depth <= 0) break;
        }
        if (j + 1 >= t.size() || depth > 0 || t[j + 1].file_id != header_file_id)
            continue;
        token::Kind next = t[j + 1].kind;
        if (next == token::Kind::kLParen || next == token::Kind::kEquals) return true;
    }
    return false;
}

int ImportWrapper::sourceOf(int h) const {
    for (std::size_t i = 0; i < out.files.size(); i++)
        if (out.files[i].template_source && out.files[i].imported_by == h) return (int)i;
    return -1;
}

int ImportWrapper::fileByPath(std::string const& path) const {
    for (std::size_t i = 0; i < out.files.size(); i++)
        if (token::samePath(out.files[i].path, path)) return (int)i;
    return -1;
}

int ImportWrapper::recordStmt(int file_id, token::Token const& kw,
                              std::string const& module, bool plus) {
    token::ImportStmt st;
    st.file_id = file_id;
    st.module = module;
    st.plus = plus;
    out.import_stmts.push_back(st);
    parked.push_back(kw);
    int idx = (int)out.import_stmts.size() - 1;
    // A header's classes are all public, so nothing it declares can need a template's
    // source — and the load would land on every importer.
    std::string const& fp = out.files[file_id].path;
    if (plus && fp.size() >= 4 && fp.compare(fp.size() - 4, 4, ".slh") == 0)
        deferred.push_back({idx, "'import+' may not appear in a header file: nothing "
            "a header declares is a locally defined private class; write 'import "
            + module + ";'."});
    for (int i = 0; i < idx; i++) {
        token::ImportStmt const& o = out.import_stmts[i];
        if (o.file_id == file_id && o.module == module && o.plus != plus) {
            deferred.push_back({idx, "'" + module + "' is imported both with 'import' "
                "and 'import+' in this file; keep one."});
            break;
        }
    }
    return idx;
}

void ImportWrapper::makeFull(int h, int owner, std::vector<int>& col,
                             std::set<int>& seen) {
    if (fatal || !seen.insert(h).second) return;
    col.push_back(h);
    if (full_set.insert(h).second)
        loadTemplateSource(out.files[h].path, h, owner);
    if (fatal) return;
    // The header's own imports, then its source's (the source opens its own zone).
    std::vector<std::pair<int, int>> next;   // (header, owner) — copied: the vector grows
    for (auto const& st : out.import_stmts)
        if (st.file_id == h && st.header_file_id >= 0)
            next.push_back({st.header_file_id, owner});
    int src = sourceOf(h);
    if (src >= 0) {
        int sub = out.files[src].private_owner;
        for (auto const& st : out.import_stmts)
            if (st.file_id == src && st.header_file_id >= 0)
                next.push_back({st.header_file_id, sub});
    }
    for (auto const& [nh, no] : next) makeFull(nh, no, col, seen);
}

void ImportWrapper::finishImport(int stmt, int h, int owner) {
    out.import_stmts[stmt].header_file_id = h;
    bool plus = out.import_stmts[stmt].plus;
    if (!plus && !load_all) return;
    std::vector<int> col;
    std::set<int> seen;
    makeFull(h, owner, col, seen);
    if (plus) out.import_stmts[stmt].full_headers = col;
}

void reportAt(diagnostic::Sink& diag, int file_id, int tok_index, std::string const& msg) {
    diagnostic::report(diag, {file_id, tok_index, msg, {}});
}

int addAndIndex(token::List& out, token::Token const& t) {
    token::add(out, t);
    return (int)out.tokens.size() - 1;
}

// One `{` of a file, in open order. `dedented`: its `}` is the first token on a
// line indented LESS than the line of the `{` — what a missing `}` between them
// looks like.
struct Brace {
    int open_tok;
    int open_indent;
    int parent;             // the enclosing brace, -1 at file scope
    int close_tok = -1;     // -1 while open
    bool dedented = false;
};

constexpr int kMaxBraceHints = 2;

// A `}` is missing somewhere; guess where from the indentation. A missing `}`
// shifts every closer after it, so the real place is a dedented brace whose
// closed ancestors are ALL dedented (one that lines up means mere formatting),
// and the innermost such brace (the outer ones are its knock-on effects).
void addMissingBraceNotes(std::vector<Brace> const& braces, int file_id,
                          std::vector<diagnostic::Note>& notes) {
    std::vector<bool> candidate(braces.size(), false);
    std::vector<bool> knock_on(braces.size(), false);
    for (std::size_t i = 0; i < braces.size(); i++) {
        if (!braces[i].dedented) continue;
        bool lines_up = false;
        for (int p = braces[i].parent; p >= 0 && !lines_up; p = braces[p].parent)
            lines_up = braces[p].close_tok >= 0 && !braces[p].dedented;
        if (lines_up) continue;
        candidate[i] = true;
        for (int p = braces[i].parent; p >= 0; p = braces[p].parent) knock_on[p] = true;
    }
    int shown = 0;
    int hidden = 0;
    for (std::size_t i = 0; i < braces.size(); i++) {
        if (!candidate[i] || knock_on[i]) continue;
        if (shown == kMaxBraceHints) { hidden++; continue; }
        shown++;
        notes.push_back({file_id, braces[i].open_tok, "A '}' may be missing: this '{'..."});
        notes.push_back({file_id, braces[i].close_tok,
                         "...is closed by this '}', which is indented less."});
    }
    if (hidden > 0)
        notes.back().message += " (" + std::to_string(hidden) + " more like this not shown.)";
}

void ImportWrapper::publicize(int file_id) {
    if (out.files[file_id].private_owner < 0) return;   // already public
    out.files[file_id].private_owner = -1;
    for (std::size_t i = 0; i < out.files.size(); i++) {
        if (out.files[i].imported_by == file_id) publicize((int)i);
    }
}

void ImportWrapper::processFile(int file_id, std::string const& source_dir,
                                int owner) {
    Stream s = lex::open(file_id, out.files[file_id].source);

    int depth = 0;
    std::vector<std::pair<char, int>> brackets;   // (expected close char, tok index of the open)

    // Brace layout, for the missing-`}` notes on a bracket error.
    std::vector<Brace> braces;
    int open_brace = -1;    // the innermost unclosed entry of `braces`
    int cur_line = 0;       // the line of the latest token...
    int cur_indent = 0;     // ...and the column of that line's first token

    // SawImportIdent: a module name so far ends on an identifier (`;` or `.`
    // may follow); SawImportDot: it ends on a `.` (an identifier must follow).
    enum class State { Normal, SawImport, SawImportPlus, SawImportIdent, SawImportDot };
    State state = State::Normal;
    token::Token saved_import{};
    token::Token saved_plus{};
    std::vector<token::Token> saved_name;   // the module name's identifiers and dots
    bool saw_plus = false;
    // Pushback: the buffered `import [+] a.b` tokens go out as ordinary tokens.
    auto flushSaved = [&]() {
        token::add(out, saved_import);
        if (saw_plus) token::add(out, saved_plus);
        for (auto const& n : saved_name) token::add(out, n);
        saved_name.clear();
    };

    // handle() returns false when this file's processing must stop.
    std::function<bool(token::Token const&)> handle = [&](token::Token const& t) -> bool {
        if (t.line != cur_line) { cur_line = t.line; cur_indent = t.col; }
        // Terminal handling: kEndOfFile flushes any buffered pushback, checks
        // depth, emits the kEndOfFile, and stops this file.
        if (t.kind == token::Kind::kEndOfFile) {
            if (state == State::SawImport) {
                token::add(out, saved_import);
            } else if (state == State::SawImportPlus) {
                token::add(out, saved_import);
                token::add(out, saved_plus);
            } else if (state == State::SawImportIdent || state == State::SawImportDot) {
                flushSaved();
            }
            state = State::Normal;
            if (depth != 0) {
                char open_char = openCharFor(brackets.back().first);
                diagnostic::Record record{file_id, brackets.back().second,
                    std::string("Unterminated '") + open_char + "'.", {}};
                if (open_char == '{') addMissingBraceNotes(braces, file_id, record.notes);
                diagnostic::report(diag, record);
                fatal = true;
                return false;
            }
            token::add(out, t);
            return false;
        }
        if (t.kind == token::Kind::kError) {
            int idx = addAndIndex(out, t);
            reportAt(diag, file_id, idx, s.fatal_msg);
            fatal = true;
            return false;
        }

        switch (state) {
            case State::Normal: {
                // Bracket-kind tracking ( ) { } [ ] only.
                if (t.kind == token::Kind::kLParen)         { brackets.push_back({')', (int)out.tokens.size()}); depth++; }
                else if (t.kind == token::Kind::kLBrace)    {
                    int tok = (int)out.tokens.size();
                    brackets.push_back({'}', tok});
                    depth++;
                    braces.push_back({tok, cur_indent, open_brace});
                    open_brace = (int)braces.size() - 1;
                }
                else if (t.kind == token::Kind::kLBracket)  { brackets.push_back({']', (int)out.tokens.size()}); depth++; }
                else if (t.kind == token::Kind::kRParen
                      || t.kind == token::Kind::kRBrace
                      || t.kind == token::Kind::kRBracket) {
                    char want = closeCharFor(t.kind);
                    if (brackets.empty()) {
                        int idx = addAndIndex(out, t);
                        reportAt(diag, file_id, idx, std::string("Unmatched '") + want + "'.");
                        fatal = true;
                        return false;
                    }
                    if (brackets.back().first != want) {
                        int idx = addAndIndex(out, t);
                        char close_char = brackets.back().first;
                        char open_char = openCharFor(close_char);
                        diagnostic::Record record{
                            file_id, idx,
                            std::string("Mismatched bracket: expected '") + close_char
                                + "', got '" + want + "'.",
                            {{file_id, brackets.back().second,
                              std::string("'") + open_char + "' opened here"}}
                        };
                        if (close_char == '}')
                            addMissingBraceNotes(braces, file_id, record.notes);
                        diagnostic::report(diag, record);
                        fatal = true;
                        return false;
                    }
                    if (want == '}') {
                        Brace& b = braces[open_brace];
                        b.close_tok = (int)out.tokens.size();
                        b.dedented = t.col == cur_indent && cur_indent < b.open_indent;
                        open_brace = b.parent;
                    }
                    brackets.pop_back();
                    depth--;
                }

                // Import detection at file scope.
                if (depth == 0 && t.kind == token::Kind::kImport) {
                    saved_import = t;
                    saw_plus = false;
                    state = State::SawImport;
                    return true;
                }
                token::add(out, t);
                return true;
            }
            case State::SawImport: {
                if (t.kind == token::Kind::kIdentifier) {
                    saved_name.assign(1, t);
                    state = State::SawImportIdent;
                    return true;
                }
                // `import+ module;` — the author asks for the template source.
                if (t.kind == token::Kind::kPlus) {
                    saved_plus = t;
                    saw_plus = true;
                    state = State::SawImportPlus;
                    return true;
                }
                // pushback
                state = State::Normal;
                token::add(out, saved_import);
                return handle(t);
            }
            case State::SawImportPlus: {
                if (t.kind == token::Kind::kIdentifier) {
                    saved_name.assign(1, t);
                    state = State::SawImportIdent;
                    return true;
                }
                // pushback
                state = State::Normal;
                token::add(out, saved_import);
                token::add(out, saved_plus);
                return handle(t);
            }
            case State::SawImportDot: {
                if (t.kind == token::Kind::kIdentifier) {
                    saved_name.push_back(t);
                    state = State::SawImportIdent;
                    return true;
                }
                state = State::Normal;
                flushSaved();
                return handle(t);
            }
            case State::SawImportIdent: {
                if (t.kind == token::Kind::kDot) {
                    saved_name.push_back(t);
                    state = State::SawImportDot;
                    return true;
                }
                if (t.kind == token::Kind::kSemicolon) {
                    state = State::Normal;
                    std::string module;
                    for (auto const& n : saved_name)
                        module += n.kind == token::Kind::kDot ? std::string(".") : n.text;
                    std::string found_path = findHeader(module, source_dir, import_paths);
                    if (found_path.empty()) {
                        int idx = addAndIndex(out, saved_name.front());
                        reportAt(diag, file_id, idx, "Cannot find '"
                            + token::modulePath(module) + ".slh' on the import path.");
                        fatal = true;
                        return false;
                    }
                    token::Token name_tok = saved_name.front();
                    saved_name.clear();
                    // The statement is consumed below — record the edge (dedup
                    // included), so --scan-deps sees the full graph. By the header's
                    // IDENTITY, not the spelling: the scan keys modules by identity.
                    out.import_edges.emplace_back(file_id,
                        token::moduleIdentity(found_path, import_paths));
                    int stmt = recordStmt(file_id, saved_import, module, saw_plus);
                    if (!imported_once.insert(token::canonicalPath(found_path)).second) {
                        // Already imported elsewhere — but THIS import may be
                        // the public one. Provenance is first-come, so without
                        // this a header a template source happened to reach
                        // first would stay private to it even though the root
                        // asked for it by name.
                        int h = fileByPath(found_path);
                        if (h >= 0) {
                            if (owner < 0) publicize(h);
                            finishImport(stmt, h, owner);
                        }
                        return !fatal;
                    }

                    std::ifstream f(found_path);
                    if (!f.is_open()) {
                        int idx = addAndIndex(out, name_tok);
                        reportAt(diag, file_id, idx,
                            "Cannot open '" + found_path + "'.");
                        fatal = true;
                        return false;
                    }
                    std::stringstream buf;
                    buf << f.rdbuf();
                    std::string imported_source = buf.str();

                    int new_file_id = token::openFile(out, found_path,
                        std::move(imported_source), file_id);
                    out.files[new_file_id].private_owner = owner;
                    std::string new_source_dir =
                        std::filesystem::path(found_path).parent_path().string();

                    processFile(new_file_id, new_source_dir, owner);
                    if (!fatal) finishImport(stmt, new_file_id, owner);
                    return !fatal;
                }
                // pushback
                state = State::Normal;
                flushSaved();
                return handle(t);
            }
        }
        return true;
    };

    while (true) {
        token::Token t = lex::next(s);
        if (!handle(t)) break;
    }
}

void ImportWrapper::importModule(std::string const& module,
                                 std::string const& source_dir, int from_file,
                                 int owner) {
    std::string found_path = findHeader(module, source_dir, import_paths);
    if (found_path.empty()) {
        diagnostic::report(diag, {-1, -1, "Cannot find '" + token::modulePath(module)
            + ".slh' on the import path.", {}});
        fatal = true;
        return;
    }
    if (!imported_once.insert(token::canonicalPath(found_path)).second) {   // already imported
        int h = fileByPath(found_path);
        if (h >= 0 && owner < 0) publicize(h);
        if (h >= 0 && load_all) {
            std::vector<int> col;
            std::set<int> seen;
            makeFull(h, owner, col, seen);
        }
        return;
    }
    std::ifstream f(found_path);
    if (!f.is_open()) {
        diagnostic::report(diag, {-1, -1, "Cannot open '" + found_path + "'.", {}});
        fatal = true;
        return;
    }
    std::stringstream buf;
    buf << f.rdbuf();
    int new_file_id = token::openFile(out, found_path, buf.str(), from_file);
    out.files[new_file_id].private_owner = owner;
    std::string new_source_dir =
        std::filesystem::path(found_path).parent_path().string();
    processFile(new_file_id, new_source_dir, owner);
    // An injected import is a plain one (no driver injects any today: the
    // instantiation stage writes its imports into a generated root).
    if (!fatal && load_all) {
        std::vector<int> col;
        std::set<int> seen;
        makeFull(new_file_id, owner, col, seen);
    }
}

void ImportWrapper::loadTemplateSource(std::string const& header_path,
                                       int header_file_id, int owner) {
    if (!declaresTemplate(header_file_id)) return;   // nothing to clone
    std::filesystem::path sp(token::templateSourcePath(header_path));
    std::error_code ec;
    if (!std::filesystem::exists(sp, ec)) return;   // aggregation-only module
    std::string spath = sp.string();
    if (token::samePath(spath, root_path)) return;   // the root IS this source
    if (!imported_once.insert(token::canonicalPath(spath)).second) return;
    std::ifstream f(spath);
    if (!f.is_open()) return;
    std::stringstream buf;
    buf << f.rdbuf();
    int fid = token::openFile(out, spath, buf.str(), header_file_id);
    out.files[fid].template_source = true;
    // THE PRIVACY ZONE OPENS HERE. This source is what makes its own imports
    // private, so it owns itself — unless it is already inside someone else's
    // zone (a template source that is itself a consumer), in which case the
    // outer owner rules and the two share one zone: an inner source's bodies
    // and an outer source's bodies are both library-side of the same seam.
    int sub = owner >= 0 ? owner : fid;
    out.files[fid].private_owner = sub;
    processFile(fid, sp.parent_path().string(), sub);
}

}  // namespace

// ---------------- top-level entry ----------------

void run(std::string const& root_path,
         std::vector<std::string> const& import_paths,
         token::List& out, diagnostic::Sink& diag,
         std::vector<std::string> const& extra_imports, bool load_all_sources) {
    std::ifstream f(root_path);
    if (!f.is_open()) {
        // {-1, -1} attribution: fires before any source is read, so no token
        // exists. Renderer falls back to bare "slidsc: error: <msg>".
        // user notified, accepts state.
        diagnostic::report(diag, {-1, -1, "Cannot open '" + root_path + "'.", {}});
        return;
    }
    std::stringstream buf;
    buf << f.rdbuf();
    std::string root_source = buf.str();

    int root_file_id = token::openFile(out, root_path, std::move(root_source), -1);
    std::string source_dir =
        std::filesystem::path(root_path).parent_path().string();

    std::set<std::string> imported_once;
    ImportWrapper wrap{out, diag, import_paths, imported_once, root_path,
                       load_all_sources, false, {}, {}, {}};
    wrap.processFile(root_file_id, source_dir, /*owner=*/-1);

    // Driver-injected imports (none today; the instantiation stage writes a
    // generated root instead), appended after the root's tokens — file-scope declaration
    // order is free, and imported_once dedups any the root already pulled.
    for (auto const& m : extra_imports) {
        if (wrap.fatal) break;
        wrap.importModule(m, source_dir, root_file_id, /*owner=*/-1);
    }

    // Every file's MODULE IDENTITY, derived from its path and the -I roots.
    for (auto& file : out.files) file.module = token::moduleIdentity(file.path, import_paths);

    if (!wrap.fatal) {
        token::Token eoi{token::Kind::kEndOfInput, "", -1, 0, 0, 0};
        token::add(out, eoi);
        // PARK each import statement's keyword past the end of input: the parser
        // never reaches it, and a diagnostic can still point at the statement.
        for (std::size_t i = 0; i < wrap.parked.size(); i++) {
            out.import_stmts[i].tok = (int)out.tokens.size();
            out.tokens.push_back(wrap.parked[i]);
        }
        for (auto const& [stmt, msg] : wrap.deferred) {
            token::ImportStmt const& st = out.import_stmts[stmt];
            diagnostic::report(diag, {st.file_id, st.tok, msg, {}});
        }
    }
}

}  // namespace lex
