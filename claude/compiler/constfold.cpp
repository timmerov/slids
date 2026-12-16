#include "constfold.h"

#include <cassert>
#include <cerrno>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>

#include "diagnostic.h"
#include "parse.h"
#include "widen.h"

namespace constfold {

namespace {

bool isLiteral(parse::Node const& n) {
    return n.kind == parse::Kind::kIntLiteral
        || n.kind == parse::Kind::kUintLiteral
        || n.kind == parse::Kind::kCharLiteral
        || n.kind == parse::Kind::kBoolLiteral
        || n.kind == parse::Kind::kFloatLiteral;
}

bool isIntClassLiteral(parse::Node const& n) {
    return n.kind == parse::Kind::kIntLiteral
        || n.kind == parse::Kind::kUintLiteral
        || n.kind == parse::Kind::kCharLiteral
        || n.kind == parse::Kind::kBoolLiteral;
}

bool parseSignedDigits(std::string const& text, bool& negative, uint64_t& mag) {
    if (text.empty()) return false;
    char const* s = text.c_str();
    negative = (*s == '-');
    if (negative) s++;
    if (*s == '\0') return false;
    char* end = nullptr;
    errno = 0;
    mag = std::strtoull(s, &end, 10);
    if (end == s || *end != '\0') return false;
    if (errno == ERANGE) return false;
    return true;
}

// fold.sl:16-23 nominal type by value.
// integer kind: smallest bit-width tier that fits, signed-first within tier.
std::string nominalForInt(uint64_t mag, bool negative) {
    if (negative) {
        if (mag <= 128ULL) return "int8";
        if (mag <= 32768ULL) return "int16";
        if (mag <= (uint64_t)INT32_MAX + 1ULL) return "int32";
        if (mag <= (uint64_t)INT64_MAX + 1ULL) return "int64";
        return "";  // overflow — widen::checkIntLiteralFits reports at codegen.
    }
    if (mag <= (uint64_t)INT8_MAX) return "int8";
    if (mag <= 255ULL) return "uint8";
    if (mag <= (uint64_t)INT16_MAX) return "int16";
    if (mag <= 65535ULL) return "uint16";
    if (mag <= (uint64_t)INT32_MAX) return "int32";
    if (mag <= (uint64_t)UINT32_MAX) return "uint32";
    if (mag <= (uint64_t)INT64_MAX) return "int64";
    return "uint64";
}

std::string nominalForUint(uint64_t mag) {
    // Upper-bits rule: the nominal width is the smallest where the bits above it
    // are all uniform (all 0 or all 1). That collapses to the magnitude ladder
    // below once we take the "absolute value" — flip all bits when the top bit is
    // set (mirrors nominalForInt's negate-if-negative). So `~0x0F` (0xFF..F0)
    // flips to 0x0F -> uint8, and `~0` (0xFF..FF) flips to 0 -> uint1, while the
    // real 64-bit value is carried unchanged for downstream widening.
    if (mag >> 63) mag = ~mag;
    if (mag <= 1ULL) return "uint1";
    if (mag <= 255ULL) return "uint8";
    if (mag <= 65535ULL) return "uint16";
    if (mag <= (uint64_t)UINT32_MAX) return "uint32";
    return "uint64";
}

std::string nominalForFloat(std::string const& text) {
    errno = 0;
    double v = std::strtod(text.c_str(), nullptr);
    if (errno == ERANGE || !std::isfinite(v)) return "float64";
    if (v > (double)FLT_MAX || v < -(double)FLT_MAX) return "float64";
    float f = (float)v;
    double back = (double)f;
    return (back == v) ? "float32" : "float64";
}

// Assign nominal_type to a literal node (no-op for non-literals).
// Negative-int overflow (magnitude > INT64_MAX+1) leaves nominal_type empty
// and is reported downstream by widen::checkIntLiteralFits at the literal-
// emit site as "Integer literal does not fit in 'int64'." — uniform with how
// other overflowing literal/dest pairs are reported. user notified, accepts
// state.
void assignNominal(parse::Node& n) {
    if (n.nominal_type != widen::kNoType) return;  // already assigned (e.g. by a prior fold)
    switch (n.kind) {
        case parse::Kind::kIntLiteral: {
            bool neg = false;
            uint64_t mag = 0;
            if (parseSignedDigits(n.text, neg, mag)) {
                n.nominal_type = widen::internOrNone(nominalForInt(mag, neg));
            }
            return;
        }
        case parse::Kind::kUintLiteral: {
            bool neg = false;
            uint64_t mag = 0;
            if (parseSignedDigits(n.text, neg, mag) && !neg) {
                n.nominal_type = widen::internOrNone(nominalForUint(mag));
            }
            return;
        }
        case parse::Kind::kCharLiteral:
            n.nominal_type = widen::intern("uint8");
            return;
        case parse::Kind::kBoolLiteral:
            n.nominal_type = widen::intern("uint1");
            return;
        case parse::Kind::kFloatLiteral:
            n.nominal_type = widen::internOrNone(nominalForFloat(n.text));
            return;
        case parse::Kind::kProgram:
        case parse::Kind::kFunctionDef:
        case parse::Kind::kFunctionDecl:
        case parse::Kind::kVarDeclStmt:
        case parse::Kind::kAssignStmt:
        case parse::Kind::kAugAssignStmt:
        case parse::Kind::kStoreStmt:
        case parse::Kind::kMoveStmt:
        case parse::Kind::kSwapStmt:
        case parse::Kind::kDestructureStmt:
        case parse::Kind::kCallStmt:
        case parse::Kind::kMethodCallStmt:
        case parse::Kind::kCallExpr:
        case parse::Kind::kIndirectCallExpr:
        case parse::Kind::kExprStmt:
        case parse::Kind::kAliasDecl:
        case parse::Kind::kNamespaceDecl:
        case parse::Kind::kEnumDecl:
        case parse::Kind::kReturnStmt:
        case parse::Kind::kBlockStmt:
        case parse::Kind::kIfStmt:
        case parse::Kind::kWhileStmt:
        case parse::Kind::kDoWhileStmt:
        case parse::Kind::kForLongStmt:
        case parse::Kind::kForEnumStmt:
        case parse::Kind::kForArrayStmt:
        case parse::Kind::kForTupleStmt:
        case parse::Kind::kForRangedStmt:
        case parse::Kind::kBreakStmt:
        case parse::Kind::kContinueStmt:
        case parse::Kind::kVoidStmt:
        case parse::Kind::kGlobalScopeStmt:
        case parse::Kind::kSwitchStmt:
        case parse::Kind::kCaseClause:
        case parse::Kind::kStringLiteral:
        case parse::Kind::kNullptrLiteral:
        case parse::Kind::kIdentExpr:
        case parse::Kind::kUnaryExpr:
        case parse::Kind::kBinaryExpr:
        case parse::Kind::kPreIncExpr:
        case parse::Kind::kPostIncExpr:
        case parse::Kind::kAddrOfExpr:
        case parse::Kind::kDerefExpr:
        case parse::Kind::kIndexExpr:
        case parse::Kind::kTupleExpr:
        case parse::Kind::kCastExpr:
        case parse::Kind::kConvertExpr:
        case parse::Kind::kNewExpr:
        case parse::Kind::kDeleteStmt:
        case parse::Kind::kDtorCallStmt:
        case parse::Kind::kSizeofExpr:
        case parse::Kind::kStringifyType:
        case parse::Kind::kParam:
        case parse::Kind::kClassDef:
        case parse::Kind::kFieldExpr:
            return;  // non-literal: no nominal type
    }
}

void stripLeadingPlus(std::string& text) {
    if (!text.empty() && text[0] == '+') text.erase(0, 1);
}

void toggleSign(std::string& text) {
    if (text.empty()) return;
    if (text[0] == '+') text.erase(0, 1);
    if (!text.empty() && text[0] == '-') text.erase(0, 1);
    else text.insert(0, "-");
    if (text == "-0") text = "0";
}

bool isZeroIntText(std::string const& s) {
    bool any = false;
    for (char c : s) {
        if (c == '_' || c == '+' || c == '-') continue;
        if (c != '0') return false;
        any = true;
    }
    return any;
}

bool isZeroFloatText(std::string const& s) {
    errno = 0;
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || errno == ERANGE) return false;
    return v == 0.0;
}

// The logical operators (`!`, `&&`, `||`, `^^`) test an operand for truthiness:
// zero-like is false, anything else true. They accept ANY literal kind plus
// nullptr — wider than arithmetic, which is why this is NOT folded into isLiteral
// (nullptr is truthy-testable but not a number; `nullptr + 1` must stay rejected).
bool isLogicalOperand(parse::Node const& n) {
    return isLiteral(n) || n.kind == parse::Kind::kNullptrLiteral;
}

// Truthiness of a logical operand (a recognized isLogicalOperand node): nullptr is
// the null pointer, always zero-like; a float tests against 0.0; every integer-
// class kind (int/uint/char/bool) tests its decimal text against zero.
bool isLogicalTrue(parse::Node const& n) {
    if (n.kind == parse::Kind::kNullptrLiteral) return false;
    if (n.kind == parse::Kind::kFloatLiteral)   return !isZeroFloatText(n.text);
    return !isZeroIntText(n.text);
}

// Unary fold per fold.sl rules 1a-1f.
std::unique_ptr<parse::Node> tryFoldUnary(parse::Node& node, diagnostic::Sink& diag) {
    if (node.kind != parse::Kind::kUnaryExpr) return nullptr;
    assert(node.children.size() == 1
        && "tryFoldUnary: UnaryExpr needs 1 child");
    parse::Node& operand = *node.children[0];
    std::string const& op = node.text;

    if (op == "+") {
        // 1a: nop, kind preserved.
        if (!isLiteral(operand)) return nullptr;
        auto child = std::move(node.children[0]);
        stripLeadingPlus(child->text);
        child->nominal_type = widen::kNoType;  // recompute by value
        return child;
    }
    if (op == "-") {
        // 1c (float): widen to float64, kind float.
        // 1d (bool, char, integer, unsigned): widen to int64, kind integer.
        if (!isLiteral(operand)) return nullptr;
        auto child = std::move(node.children[0]);
        toggleSign(child->text);
        if (child->kind != parse::Kind::kFloatLiteral) {
            // Per rule 1d the result is kind=integer regardless of operand kind.
            child->kind = parse::Kind::kIntLiteral;
        }
        child->nominal_type = widen::kNoType;
        return child;
    }
    if (op == "~") {
        // 1e: `~` complements within the operand's KIND, keeping the kind (bool
        // stays bool). A STRONG fixed-width operand (char=8, bool=1, or a typed
        // intN/uintN const) complements at that width; a WEAK no-width int/unsigned
        // literal complements at the 64-bit computation width (so `~0xFF` is the
        // full uint64 complement, not a byte). 1f (float): compile error.
        if (operand.kind == parse::Kind::kFloatLiteral) {
            diagnostic::report(diag, {node.file_id, node.tok,
                "Bitwise '~' not defined on floating-point literal.", {}});
            return nullptr;
        }
        if (!isIntClassLiteral(operand)) return nullptr;
        int bits;
        bool is_signed;
        uint64_t uv;                                            // two's-complement bits
        if (operand.kind == parse::Kind::kBoolLiteral) {
            bits = 1; is_signed = false;
            uv = (operand.text == "0" || operand.text == "false") ? 0ULL : 1ULL;
        } else {
            if (operand.kind == parse::Kind::kCharLiteral) {
                bits = 8; is_signed = false;                    // char: strong uint8
            } else if (operand.strong_type != widen::kNoType) {
                widen::TypeKind tk;                             // strong intN / uintN
                if (!widen::classify(operand.strong_type, tk)) return nullptr;
                bits = tk.bits;
                is_signed = (tk.cat == widen::Category::kSignedInt);
            } else {
                bits = 64;                                      // weak no-width -> computation type
                is_signed = (operand.kind == parse::Kind::kIntLiteral);
            }
            bool neg = false; uint64_t mag = 0;
            if (!parseSignedDigits(operand.text, neg, mag)) return nullptr;
            uv = neg ? (0ULL - mag) : mag;
        }
        uint64_t mask = (bits >= 64) ? ~0ULL : ((1ULL << bits) - 1ULL);
        uint64_t masked = (~uv) & mask;
        auto child = std::move(node.children[0]);            // kind preserved (bool stays bool)
        if (operand.kind == parse::Kind::kBoolLiteral) {
            child->text = masked ? "1" : "0";
        } else if (is_signed) {                                // sign-extend from `bits`
            uint64_t signbit = (bits >= 64) ? (1ULL << 63) : (1ULL << (bits - 1));
            child->text = std::to_string(static_cast<int64_t>((masked ^ signbit) - signbit));
        } else {
            child->text = std::to_string(masked);
        }
        return child;
    }
    if (op == "!") {
        // 1b: any literal kind plus nullptr; result bool. `!x` is true iff x is
        // zero-like.
        if (!isLogicalOperand(operand)) return nullptr;
        auto out = std::make_unique<parse::Node>();
        out->kind = parse::Kind::kBoolLiteral;
        out->text = isLogicalTrue(operand) ? "0" : "1";
        out->nominal_type = widen::intern("uint1");
        out->file_id = node.file_id;
        out->tok = node.tok;
        return out;
    }
    return nullptr;
}

bool parseI64(std::string const& t, int64_t& v) {
    if (t.empty()) return false;
    errno = 0;
    char* end = nullptr;
    v = static_cast<int64_t>(std::strtoll(t.c_str(), &end, 10));
    if (end == t.c_str() || *end != '\0' || errno == ERANGE) return false;
    return true;
}

bool parseU64(std::string const& t, uint64_t& v) {
    if (t.empty()) return false;
    if (t[0] == '-') return false;
    errno = 0;
    char* end = nullptr;
    v = std::strtoull(t.c_str(), &end, 10);
    if (end == t.c_str() || *end != '\0' || errno == ERANGE) return false;
    return true;
}

bool parseDouble(std::string const& t, double& v) {
    if (t.empty()) return false;
    errno = 0;
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    if (end == t.c_str() || *end != '\0' || errno == ERANGE) return false;
    return std::isfinite(v);
}

// Strength of a binary result: strong if either operand was strong (a typed
// const), taking the strong operand's type — or, when both are strong, their
// common type (widen-within-family). Empty = weak.
widen::TypeRef combineStrong(parse::Node const& a, parse::Node const& b) {
    if (a.strong_type == widen::kNoType) return b.strong_type;
    if (b.strong_type == widen::kNoType) return a.strong_type;
    widen::TypeRef out;
    if (widen::commonType(a.strong_type, b.strong_type, out)) return out;
    // No common type — commonType only fails cross-family (int vs float). For
    // arith/compare that's pre-empted by tryFoldBinary's no-mix guard, so the
    // sole path here is the shift carve-out (e.g. float lhs, int rhs), where the
    // result type is the lhs by definition — taking a.strong_type is correct,
    // not a silent pick.
    assert(a.strong_type != widen::kNoType && b.strong_type != widen::kNoType
        && "combineStrong: fallback expects two strong operands");
    return a.strong_type;
}

// The preferred user-facing default type for a WEAK const (a named literal):
// int/uint/float for the 32-bit defaults, widening only when the magnitude
// requires it. The narrowest nominal is kept separately (assignNominal).
std::string weakDefaultType(parse::Node const& lit) {
    if (lit.kind == parse::Kind::kBoolLiteral)  return "bool";
    if (lit.kind == parse::Kind::kCharLiteral)  return "char";
    if (lit.kind == parse::Kind::kFloatLiteral) return "float";
    bool neg = false;
    uint64_t mag = 0;
    if (lit.kind == parse::Kind::kUintLiteral) {
        if (parseSignedDigits(lit.text, neg, mag) && mag > (uint64_t)UINT32_MAX)
            return "uint64";
        return "uint";
    }
    if (!parseSignedDigits(lit.text, neg, mag)) return "int";
    if (neg) return (mag <= (uint64_t)INT32_MAX + 1) ? "int" : "int64";
    if (mag <= (uint64_t)INT32_MAX) return "int";
    if (mag <= (uint64_t)INT64_MAX) return "int64";
    return "uint64";
}

std::unique_ptr<parse::Node> makeLitAt(parse::Node const& src, parse::Kind kind,
                                        std::string text) {
    auto out = std::make_unique<parse::Node>();
    out->kind = kind;
    out->text = std::move(text);
    out->file_id = src.file_id;
    out->tok = src.tok;
    // Strength rides through arith/bitwise folds (a strong/typed const operand
    // makes the result strong). A bool result (comparison) is always weak.
    if (kind != parse::Kind::kBoolLiteral && src.children.size() == 2) {
        out->strong_type = combineStrong(*src.children[0], *src.children[1]);
    }
    return out;
}

std::string floatToText(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    return buf;
}

// ---- const + const result kind + strength (spec: test_v2/constfold/constant.sl)
// The folded operands' literal KIND maps to a constant kind: kBoolLiteral=bool,
// kCharLiteral=char, kIntLiteral=integer (signed), kUintLiteral=unsigned,
// kFloatLiteral=float. The result of a binary op gets a KIND (matrix below, then
// promoted to hold the value) and a TYPE (strong or flex/weak).

// Matrix base kind for an integer-class binary op (before value-fit promotion),
// symmetric: char preferred; bool yields to its partner; a signed/unsigned mix
// is signed; otherwise the shared kind.
parse::Kind baseConstKind(parse::Kind lk, parse::Kind rk) {
    using K = parse::Kind;
    if (lk == K::kCharLiteral || rk == K::kCharLiteral) return K::kCharLiteral;
    if (lk == K::kBoolLiteral && rk == K::kBoolLiteral)  return K::kBoolLiteral;
    if (lk == K::kBoolLiteral) return rk;
    if (rk == K::kBoolLiteral) return lk;
    if (lk == K::kUintLiteral && rk == K::kUintLiteral)  return K::kUintLiteral;
    return K::kIntLiteral;
}

// Promote the base kind so it stays consistent with the value `val` (decimal
// text): bool not 0/1 -> integer; char not 0..255 -> integer; unsigned negative
// -> integer; integer past int64 -> unsigned (uint64).
parse::Kind promoteConstKind(parse::Kind base, std::string const& val) {
    using K = parse::Kind;
    bool neg = !val.empty() && val[0] == '-';
    if (base == K::kBoolLiteral && val != "0" && val != "1") base = K::kIntLiteral;
    if (base == K::kCharLiteral && !widen::charLiteralRangeOk(val)) base = K::kIntLiteral;
    if (base == K::kUintLiteral && neg) base = K::kIntLiteral;
    if (base == K::kIntLiteral && !widen::intLiteralFits(val, "int64")) base = K::kUintLiteral;
    return base;
}

// An operand's strong type for the purpose of an INTEGER/UNSIGNED result's
// strength: bool/char strong types don't propagate into an integer result (they
// only make a bool/char result strong), so treat them as flex here.
widen::TypeRef famStrong(parse::Node const& n) {
    if (n.strong_type == widen::kNoType
        || n.strong_type == widen::intern("bool")
        || n.strong_type == widen::intern("char"))
        return widen::kNoType;
    return n.strong_type;
}

// Strength (strong type, or "" for flex) of an integer-class binary result.
// bool/char result -> always strong. A kind PROMOTED to fit the value -> flex.
// Otherwise: flex+flex -> flex; strong+flex -> the strong type if the value fits
// it, else flex; both strong same-sign -> their common type (widen-within-family,
// honoring an explicit width) if the value fits, else flex; mixed sign -> flex.
std::string constResultStrong(parse::Node const& lhs, parse::Node const& rhs,
                              parse::Kind base, parse::Kind result,
                              std::string const& val) {
    using K = parse::Kind;
    if (result == K::kBoolLiteral) return "bool";
    if (result == K::kCharLiteral) return "char";
    if (result != base) return "";                 // promoted to fit -> flex
    widen::TypeRef aRef = famStrong(lhs), bRef = famStrong(rhs);
    std::string a = widen::spellOrEmpty(aRef), b = widen::spellOrEmpty(bRef);
    if (a.empty() && b.empty()) return "";          // flex + flex
    if (a.empty() || b.empty()) {                   // strong + flex
        std::string s = a.empty() ? b : a;
        return widen::intLiteralFits(val, s) ? s : "";
    }
    widen::TypeKind ka, kb;                          // both strong
    if (!widen::classify(aRef, ka) || !widen::classify(bRef, kb)) return "";
    if ((ka.cat == widen::Category::kSignedInt)
        != (kb.cat == widen::Category::kSignedInt)) return "";   // mixed sign -> flex
    widen::TypeRef outRef;
    if (!widen::commonType(aRef, bRef, outRef)) return "";
    std::string out = widen::spellOrEmpty(outRef);
    return widen::intLiteralFits(val, out) ? out : "";
}

// Strength of a FLOAT binary result (no kind promotion, no sign): flex+flex ->
// flex; strong+flex -> the strong float type if the value fits, else flex; both
// strong -> the wider float type if it fits, else flex.
std::string floatResultStrong(parse::Node const& lhs, parse::Node const& rhs,
                              std::string const& val) {
    widen::TypeRef aRef = famStrong(lhs), bRef = famStrong(rhs);
    std::string a = widen::spellOrEmpty(aRef), b = widen::spellOrEmpty(bRef);
    if (a.empty() && b.empty()) return "";
    if (a.empty() || b.empty()) {
        std::string s = a.empty() ? b : a;
        return widen::floatLiteralFits(val, s) ? s : "";
    }
    widen::TypeRef outRef;
    if (!widen::commonType(aRef, bRef, outRef)) return "";
    std::string out = widen::spellOrEmpty(outRef);
    return widen::floatLiteralFits(val, out) ? out : "";
}

// Forward decls — the strong-result helpers are defined just before emitIntResult.
bool isStrongConstOperand(parse::Node const& n);
widen::TypeRef operandTypeRef(parse::Node const& n);
parse::Kind literalKindForType(widen::TypeRef t);
std::string truncateConstValue(std::string const& val, int bits, bool is_signed);

// Emit a folded SHIFT result of value `val`: kind and type follow the LEFT operand.
// A STRONG (fixed-width) lhs truncates the value to its width (`'A'<<8` -> char 0);
// a weak no-width lhs keeps the value-widening path.
std::unique_ptr<parse::Node> emitShiftResult(parse::Node& node, parse::Node& lhs,
                                             std::string val) {
    if (isStrongConstOperand(lhs)) {
        widen::TypeRef lt = operandTypeRef(lhs);
        widen::TypeKind tk;
        if (lt != widen::kNoType && widen::classify(lt, tk)) {
            bool is_signed = (tk.cat == widen::Category::kSignedInt);
            std::string tv = truncateConstValue(val, tk.bits, is_signed);
            auto out = makeLitAt(node, literalKindForType(lt), std::move(tv));
            out->strong_type = lt;
            return out;
        }
    }
    parse::Kind base = lhs.kind;
    parse::Kind kind = promoteConstKind(base, val);
    auto out = makeLitAt(node, kind, std::move(val));
    std::string st;
    if (kind != base) st = "";                              // promoted -> flex
    else {
        std::string a = widen::spellOrEmpty(famStrong(lhs));
        st = (!a.empty() && widen::intLiteralFits(out->text, a)) ? a : "";
    }
    out->strong_type = widen::internOrNone(st);
    return out;
}

// D1 + D3 float arm. Returns kFloatLiteral for arith, kBoolLiteral for cmp.
std::unique_ptr<parse::Node> tryFoldFloatBinary(parse::Node& node,
                                                 parse::Node& lhs, parse::Node& rhs,
                                                 std::string const& op, bool is_cmp,
                                                 diagnostic::Sink& diag) {
    double a, b;
    if (!parseDouble(lhs.text, a) || !parseDouble(rhs.text, b)) return nullptr;

    if (is_cmp) {
        bool r;
        if      (op == "==") r = (a == b);
        else if (op == "!=") r = (a != b);
        else if (op == "<")  r = (a <  b);
        else if (op == "<=") r = (a <= b);
        else if (op == ">")  r = (a >  b);
        else /*  >= */       r = (a >= b);
        return makeLitAt(node, parse::Kind::kBoolLiteral, r ? "1" : "0");
    }

    if (op == "&" || op == "|" || op == "^") {
        diagnostic::report(diag, {node.file_id, node.tok,
            "Bitwise '" + op + "' not defined on floating-point literal.", {}});
        return nullptr;
    }

    double r;
    if      (op == "+") r = a + b;
    else if (op == "-") r = a - b;
    else if (op == "*") r = a * b;
    else if (op == "/") {
        if (b == 0.0) {
            diagnostic::report(diag, {node.file_id, node.tok,
                "Division by zero.", {}});
            return nullptr;
        }
        r = a / b;
    }
    else if (op == "%") {
        if (b == 0.0) {
            diagnostic::report(diag, {node.file_id, node.tok,
                "Modulo by zero.", {}});
            return nullptr;
        }
        r = std::fmod(a, b);
    }
    else return nullptr;

    if (!std::isfinite(r)) {
        diagnostic::report(diag, {node.file_id, node.tok,
            "Floating-point overflow in folded expression.", {}});
        return nullptr;
    }
    auto out = makeLitAt(node, parse::Kind::kFloatLiteral, floatToText(r));
    out->strong_type = widen::internOrNone(floatResultStrong(lhs, rhs, out->text));
    return out;
}

// D2 shift fold. Dispatches on lhs kind: float lhs lowers to pow2 mul/div;
// int lhs shifts at int64 width. Caller has already verified both operands
// are literals.
std::unique_ptr<parse::Node> tryFoldShift(parse::Node& node,
                                          parse::Node& lhs, parse::Node& rhs,
                                          std::string const& op,
                                          diagnostic::Sink& diag) {
    if (rhs.kind == parse::Kind::kFloatLiteral) {
        diagnostic::report(diag, {node.file_id, node.tok,
            "Shift count must be integer-class.", {}});
        return nullptr;
    }
    bool count_neg = false;
    uint64_t count_mag = 0;
    if (!parseSignedDigits(rhs.text, count_neg, count_mag)) return nullptr;
    if (count_neg) {
        diagnostic::report(diag, {node.file_id, node.tok,
            "Shift count is negative.", {}});
        return nullptr;
    }

    if (lhs.kind == parse::Kind::kFloatLiteral) {
        double v;
        if (!parseDouble(lhs.text, v)) return nullptr;
        // Pow2 must fit uint64 to scale precisely.
        if (count_mag >= 64) return nullptr;
        double pow2 = static_cast<double>(1ULL << count_mag);
        double r = (op == "<<") ? v * pow2 : v / pow2;
        if (!std::isfinite(r)) {
            diagnostic::report(diag, {node.file_id, node.tok,
                "Floating-point overflow in folded shift.", {}});
            return nullptr;
        }
        return makeLitAt(node, parse::Kind::kFloatLiteral, floatToText(r));
    }

    // Int lhs: count >= 64 folds to 0 per spec.
    if (count_mag >= 64) {
        return emitShiftResult(node, lhs, "0");
    }
    int count = static_cast<int>(count_mag);
    bool lhs_neg = false;
    uint64_t lhs_mag = 0;
    if (!parseSignedDigits(lhs.text, lhs_neg, lhs_mag)) return nullptr;
    bool lhs_signed = (lhs.kind == parse::Kind::kIntLiteral);

    if (op == "<<") {
        // Compute in uint64 to avoid signed-overflow UB; a signed lhs reinterprets
        // the bits as int64. emitShiftResult settles kind + strength off the lhs.
        uint64_t v = lhs_neg ? (0ULL - lhs_mag) : lhs_mag;
        uint64_t r = v << count;
        std::string val = lhs_signed ? std::to_string(static_cast<int64_t>(r))
                                      : std::to_string(r);
        return emitShiftResult(node, lhs, std::move(val));
    }
    // >>
    std::string val;
    if (lhs_signed) {
        int64_t sv = lhs_neg ? -static_cast<int64_t>(lhs_mag)
                             :  static_cast<int64_t>(lhs_mag);
        val = std::to_string(sv >> count);   // arithmetic right shift
    } else {
        val = std::to_string(lhs_mag >> count);
    }
    return emitShiftResult(node, lhs, std::move(val));
}

// D3 int-class comparison fold.
std::unique_ptr<parse::Node> foldIntCompare(parse::Node& node,
                                            parse::Node& lhs, parse::Node& rhs,
                                            std::string const& op) {
    int64_t a, b;
    bool r;
    if (parseI64(lhs.text, a) && parseI64(rhs.text, b)) {
        if      (op == "==") r = (a == b);
        else if (op == "!=") r = (a != b);
        else if (op == "<")  r = (a <  b);
        else if (op == "<=") r = (a <= b);
        else if (op == ">")  r = (a >  b);
        else /*  >= */       r = (a >= b);
        return makeLitAt(node, parse::Kind::kBoolLiteral, r ? "1" : "0");
    }
    // One side overflows int64. Per fold.sl widening: only foldable if both
    // are non-negative (then compare in uint64); cross-sign skips.
    uint64_t ua, ub;
    if (!parseU64(lhs.text, ua) || !parseU64(rhs.text, ub)) return nullptr;
    if      (op == "==") r = (ua == ub);
    else if (op == "!=") r = (ua != ub);
    else if (op == "<")  r = (ua <  ub);
    else if (op == "<=") r = (ua <= ub);
    else if (op == ">")  r = (ua >  ub);
    else /*  >= */       r = (ua >= ub);
    return makeLitAt(node, parse::Kind::kBoolLiteral, r ? "1" : "0");
}

// A STRONG operand is fixed-width: a char / bool literal, or any operand carrying a
// strong_type (a typed const). A bare int / uint literal is WEAK (it flexes / widens).
bool isStrongConstOperand(parse::Node const& n) {
    return n.kind == parse::Kind::kCharLiteral
        || n.kind == parse::Kind::kBoolLiteral
        || n.strong_type != widen::kNoType;
}

// The preferred no-width default type of a WEAK int / uint literal (mirrors classify's
// defaultLiteralType): its kind at the minimal width that holds the value.
widen::TypeRef weakPreferredType(parse::Node const& n) {
    bool neg = !n.text.empty() && n.text[0] == '-';
    std::string mag_str = neg ? n.text.substr(1) : n.text;
    errno = 0;
    char* end = nullptr;
    uint64_t mag = std::strtoull(mag_str.c_str(), &end, 10);
    if (end == mag_str.c_str() || *end != '\0' || errno == ERANGE) return widen::kNoType;
    if (n.kind == parse::Kind::kUintLiteral)
        return widen::intern(mag <= UINT32_MAX ? "uint" : "uint64");
    if (neg) return widen::intern(mag <= (uint64_t)INT32_MAX + 1 ? "int" : "int64");
    if (mag <= (uint64_t)INT32_MAX) return widen::intern("int");
    if (mag <= (uint64_t)INT64_MAX) return widen::intern("int64");
    return widen::intern("uint64");
}

// The type an operand contributes to combining: char / bool a fixed width, a strong
// const its declared type, a weak literal its preferred default.
widen::TypeRef operandTypeRef(parse::Node const& n) {
    if (n.kind == parse::Kind::kCharLiteral) return widen::intern("char");
    if (n.kind == parse::Kind::kBoolLiteral) return widen::intern("bool");
    if (n.strong_type != widen::kNoType) return n.strong_type;
    return weakPreferredType(n);
}

// The literal KIND that carries a result type (char/bool keep their own kind; an
// unsigned type is a uint literal; everything else a signed int literal).
parse::Kind literalKindForType(widen::TypeRef t) {
    if (t == widen::intern("char")) return parse::Kind::kCharLiteral;
    if (t == widen::intern("bool")) return parse::Kind::kBoolLiteral;
    widen::TypeKind tk;
    if (widen::classify(t, tk)) {
        if (tk.cat == widen::Category::kBool) return parse::Kind::kBoolLiteral;
        if (tk.cat == widen::Category::kFloat) return parse::Kind::kFloatLiteral;
        if (tk.cat == widen::Category::kUnsignedInt) return parse::Kind::kUintLiteral;
    }
    return parse::Kind::kIntLiteral;
}

// Truncate a folded value (decimal text) to `bits`, reinterpreting per signedness —
// the register semantics a fixed-width (strong) result obeys (`'A'-'B'` -> char 255).
std::string truncateConstValue(std::string const& val, int bits, bool is_signed) {
    bool neg = !val.empty() && val[0] == '-';
    std::string mag_str = neg ? val.substr(1) : val;
    errno = 0;
    char* end = nullptr;
    uint64_t mag = std::strtoull(mag_str.c_str(), &end, 10);
    if (end == mag_str.c_str() || *end != '\0') return val;       // unparseable -> leave
    uint64_t uv = neg ? (0ULL - mag) : mag;
    uint64_t mask = (bits >= 64) ? ~0ULL : ((1ULL << bits) - 1ULL);
    uint64_t m = uv & mask;
    if (is_signed) {
        uint64_t signbit = (bits >= 64) ? (1ULL << 63) : (1ULL << (bits - 1));
        return std::to_string(static_cast<int64_t>((m ^ signbit) - signbit));
    }
    return std::to_string(m);
}

// Emit a folded integer-class result of value `val` (decimal text). With any STRONG
// (fixed-width) operand the result mirrors the VARIABLE path — flex a weak literal
// into the strong partner if it fits, take the common type, and TRUNCATE the value
// to that width (register semantics, no demotion-to-flex). Two WEAK operands keep
// the no-width matrix + value-widening (they have no fixed width to truncate to).
std::unique_ptr<parse::Node> emitIntResult(parse::Node& node, parse::Node& lhs,
                                           parse::Node& rhs, std::string val,
                                           diagnostic::Sink& diag) {
    if (isStrongConstOperand(lhs) || isStrongConstOperand(rhs)) {
        widen::TypeRef lt = operandTypeRef(lhs), rt = operandTypeRef(rhs);
        if (lt == widen::kNoType || rt == widen::kNoType) return nullptr;   // unparseable
        // A weak operand flexes into the strong partner's type when its value fits.
        // A CHAR partner uses the range check alone — the fold ABSORPTION is canon
        // (`'A' + 1` stays char while the value fits; constfold/constant.sl), and
        // intLiteralFits deliberately rejects char dests but 0 (an integer literal never
        // MATCHES char, except 0 — a directional rule for declarations and calls, not for
        // absorbing a fitting literal into char arithmetic).
        auto flexesInto = [](std::string const& text, widen::TypeRef partner) {
            widen::TypeKind pk;
            if (widen::classify(partner, pk)
                && pk.cat == widen::Category::kChar)
                return widen::charLiteralRangeOk(text);
            return widen::intLiteralFits(text, widen::spell(partner));
        };
        if (!isStrongConstOperand(lhs) && flexesInto(lhs.text, rt))
            lt = rt;
        else if (!isStrongConstOperand(rhs) && flexesInto(rhs.text, lt))
            rt = lt;
        // A strong BOOL beside a strong CHAR absorbs like a fitting literal —
        // `true + 'A'` folds to char 'B' (canon constfold/constant.sl kBoolChar);
        // commonType would otherwise yield uint8 (bool never matches char at
        // RUNTIME — this absorption is fold-only, like the weak-literal one).
        {
            widen::TypeKind kl, kr;
            if (widen::classify(lt, kl) && widen::classify(rt, kr)) {
                if (kl.cat == widen::Category::kChar
                    && kr.cat == widen::Category::kBool) rt = lt;
                else if (kr.cat == widen::Category::kChar
                         && kl.cat == widen::Category::kBool) lt = rt;
            }
        }
        // A strong operand is committed to the strong path — it does NOT fall back to
        // the weak no-width matrix. When the operands have no common type (a >64-bit
        // sign mix, e.g. int64 + uint64), REPORT it here (the strong types are in hand)
        // rather than silently folding — matching what the variable path emits.
        widen::TypeRef rType;
        widen::TypeKind tk;
        if (!widen::commonType(lt, rt, rType)) {
            diagnostic::report(diag, {node.file_id, node.tok,
                "No common type for '" + widen::spell(lt) + "' and '" + widen::spell(rt)
                + "'; use an explicit type conversion.", {}});
            return nullptr;
        }
        if (!widen::classify(rType, tk)) return nullptr;
        bool is_signed = (tk.cat == widen::Category::kSignedInt);
        std::string tv = truncateConstValue(val, tk.bits, is_signed);
        auto out = makeLitAt(node, literalKindForType(rType), std::move(tv));
        out->strong_type = rType;
        return out;
    }
    parse::Kind base = baseConstKind(lhs.kind, rhs.kind);
    parse::Kind kind = promoteConstKind(base, val);
    auto out = makeLitAt(node, kind, std::move(val));
    out->strong_type = widen::internOrNone(constResultStrong(lhs, rhs, base, kind, out->text));
    return out;
}

// A folded integer result that overflows uint64 fits no integer type — a hard
// error, distinct from the int64 -> uint64 promotion (a normal widening that
// stays within uint64).
void reportConstOverflow(parse::Node& node, diagnostic::Sink& diag) {
    diagnostic::report(diag, {node.file_id, node.tok,
        "Integer overflow in a folded constant expression; the value exceeds "
        "uint64.", {}});
}

// D4 fallback when an operand exceeds int64 (a large unsigned literal, which is
// always non-negative). Folds in uint64; a result that overflows uint64 is
// reported. A negative operand alongside an unrepresentable-as-signed one is a
// sign mix with no common value — left unfolded.
std::unique_ptr<parse::Node> foldUnsignedArith(parse::Node& node,
                                               parse::Node& lhs, parse::Node& rhs,
                                               std::string const& op,
                                               diagnostic::Sink& diag) {
    uint64_t a, b;
    if (!parseU64(lhs.text, a) || !parseU64(rhs.text, b)) return nullptr;
    if (op == "/" || op == "%") {
        if (b == 0) {
            diagnostic::report(diag, {node.file_id, node.tok,
                (op == "/" ? "Division by zero." : "Modulo by zero."), {}});
            return nullptr;
        }
        return emitIntResult(node, lhs, rhs,
                             std::to_string((op == "/") ? (a / b) : (a % b)), diag);
    }
    if (op == "&" || op == "|" || op == "^") {
        uint64_t r = (op == "&") ? (a & b) : (op == "|") ? (a | b) : (a ^ b);
        return emitIntResult(node, lhs, rhs, std::to_string(r), diag);
    }
    uint64_t r;
    bool ovf;
    if      (op == "+") ovf = __builtin_add_overflow(a, b, &r);
    else if (op == "-") ovf = __builtin_sub_overflow(a, b, &r);
    else if (op == "*") ovf = __builtin_mul_overflow(a, b, &r);
    else return nullptr;
    if (ovf) { reportConstOverflow(node, diag); return nullptr; }
    return emitIntResult(node, lhs, rhs, std::to_string(r), diag);
}

// D4 — int-class arith/bitwise. Computes the value, then settles kind + strength
// per the const+const rules (rule-6 overflow-to-unsigned falls out of the
// integer->unsigned value-fit promotion).
std::unique_ptr<parse::Node> foldIntArithBitwise(parse::Node& node,
                                                  parse::Node& lhs, parse::Node& rhs,
                                                  std::string const& op,
                                                  diagnostic::Sink& diag) {
    int64_t a, b;
    if (!parseI64(lhs.text, a) || !parseI64(rhs.text, b))
        return foldUnsignedArith(node, lhs, rhs, op, diag);

    if (op == "/" || op == "%") {
        if (b == 0) {
            diagnostic::report(diag, {node.file_id, node.tok,
                (op == "/" ? "Division by zero." : "Modulo by zero."), {}});
            return nullptr;
        }
        // INT64_MIN / -1 overflows int64 → uint64 holds the magnitude.
        if (a == INT64_MIN && b == -1) {
            std::string val = (op == "/")
                ? std::to_string(static_cast<uint64_t>(INT64_MAX) + 1ULL) : "0";
            return emitIntResult(node, lhs, rhs, std::move(val), diag);
        }
        return emitIntResult(node, lhs, rhs,
                             std::to_string((op == "/") ? (a / b) : (a % b)), diag);
    }

    if (op == "&" || op == "|" || op == "^") {
        int64_t r;
        if      (op == "&") r = a & b;
        else if (op == "|") r = a | b;
        else /*    ^   */   r = a ^ b;
        return emitIntResult(node, lhs, rhs, std::to_string(r), diag);
    }

    // + - * with rule-6 overflow detection.
    int64_t r;
    bool overflow;
    if      (op == "+") overflow = __builtin_add_overflow(a, b, &r);
    else if (op == "-") overflow = __builtin_sub_overflow(a, b, &r);
    else if (op == "*") overflow = __builtin_mul_overflow(a, b, &r);
    else return nullptr;

    if (!overflow) {
        return emitIntResult(node, lhs, rhs, std::to_string(r), diag);
    }
    // Retry in uint64; a result that also overflows uint64 fits no integer type.
    uint64_t ua = static_cast<uint64_t>(a);
    uint64_t ub = static_cast<uint64_t>(b);
    uint64_t ur;
    bool u_overflow;
    if      (op == "+") u_overflow = __builtin_add_overflow(ua, ub, &ur);
    else if (op == "-") u_overflow = __builtin_sub_overflow(ua, ub, &ur);
    else /*    *   */   u_overflow = __builtin_mul_overflow(ua, ub, &ur);
    if (u_overflow) { reportConstOverflow(node, diag); return nullptr; }
    return emitIntResult(node, lhs, rhs, std::to_string(ur), diag);
}

// Binary fold dispatcher. Both operands must be literals; per-shape arms
// handle int-class vs float separately, plus the shift carve-out where
// the lhs/rhs kinds don't have to match.
std::unique_ptr<parse::Node> tryFoldBinary(parse::Node& node, diagnostic::Sink& diag) {
    if (node.kind != parse::Kind::kBinaryExpr) return nullptr;
    assert(node.children.size() == 2
        && "tryFoldBinary: BinaryExpr needs 2 children");
    parse::Node& lhs = *node.children[0];
    parse::Node& rhs = *node.children[1];
    std::string const& op = node.text;

    // Logical ops (&& || ^^) test each operand for truthiness and yield a bool.
    // They accept ANY literal kind plus nullptr — wider than the isLiteral gate
    // below — and both operands are constant here, so there is no side effect to
    // short-circuit past. A non-logical operand is left unfolded for classify.
    if (op == "&&" || op == "||" || op == "^^") {
        if (!isLogicalOperand(lhs) || !isLogicalOperand(rhs)) return nullptr;
        bool la = isLogicalTrue(lhs);
        bool lb = isLogicalTrue(rhs);
        bool r = (op == "&&") ? (la && lb)
               : (op == "||") ? (la || lb)
               : (la != lb);                          // ^^
        return makeLitAt(node, parse::Kind::kBoolLiteral, r ? "1" : "0");
    }

    if (!isLiteral(lhs) || !isLiteral(rhs)) return nullptr;

    // Shifts pre-empt the same-family check: float-lhs / int-rhs is the
    // normal shape per spec rule 4.
    if (op == "<<" || op == ">>") {
        return tryFoldShift(node, lhs, rhs, op, diag);
    }

    bool lhs_float = lhs.kind == parse::Kind::kFloatLiteral;
    bool rhs_float = rhs.kind == parse::Kind::kFloatLiteral;

    bool is_cmp = (op == "==" || op == "!=" || op == "<"
                || op == "<=" || op == ">"  || op == ">=");

    // THE ARITHMETIC CONVENIENCE (fold.sl 43-46): for + - * / % an INTEGER
    // literal mixed with a float literal silently converts to float and the
    // pair folds on the float path (computation type float64). bool / char
    // literals and every OTHER operator (comparisons included) keep the
    // no-mix compile error.
    if (lhs_float != rhs_float) {
        bool arith = (op == "+" || op == "-" || op == "*" || op == "/"
                   || op == "%");
        parse::Node const& iop = lhs_float ? rhs : lhs;
        bool int_class = iop.kind == parse::Kind::kIntLiteral
                      || iop.kind == parse::Kind::kUintLiteral;
        if (arith && int_class) {
            // An integer's decimal text IS a valid float spelling — re-kind a
            // COPY as a weak float literal (the float partner's strong type,
            // if any, governs the fold's flexing as usual).
            parse::Node conv;
            conv.kind = parse::Kind::kFloatLiteral;
            conv.text = iop.text;
            conv.file_id = iop.file_id;
            conv.tok = iop.tok;
            return lhs_float
                ? tryFoldFloatBinary(node, lhs, conv, op, is_cmp, diag)
                : tryFoldFloatBinary(node, conv, rhs, op, is_cmp, diag);
        }
        diagnostic::report(diag, {node.file_id, node.tok,
            "No common type for floating-point and integer-class literals; "
            "use an explicit type conversion.", {}});
        return nullptr;
    }

    if (lhs_float) {
        return tryFoldFloatBinary(node, lhs, rhs, op, is_cmp, diag);
    }
    if (is_cmp) {
        return foldIntCompare(node, lhs, rhs, op);
    }
    return foldIntArithBitwise(node, lhs, rhs, op, diag);
}

// Substitute a kIdentExpr that resolves to a kConst with a captured value.
// Returns true when the slot was rewritten.
bool trySubstituteConst(std::unique_ptr<parse::Node>& slot, parse::Tree& tree) {
    if (slot->kind != parse::Kind::kIdentExpr) return false;
    if (slot->resolved_entry_id < 0) return false;
    parse::Entry const& entry = tree.entries[slot->resolved_entry_id];
    if (entry.kind != parse::EntryKind::kConst) return false;
    if (entry.literal_text.empty()) return false;
    int file_id = slot->file_id;
    int tok = slot->tok;
    auto lit = std::make_unique<parse::Node>();
    lit->kind = entry.literal_kind;
    lit->text = entry.literal_text;
    lit->file_id = file_id;
    lit->tok = tok;
    lit->strong_type = entry.const_strong_type;   // strong const -> strong literal
    lit->alias_label = entry.alias_label;         // carry the const's type label
    slot = std::move(lit);
    return true;
}

// When a const decl's rhs has folded to a single literal, capture the value
// on the entry. Floats round-trip through the declared type for precision
// capture (3.14 -> float32 stored value ~ 3.1400001049). Ints/bools/chars
// store the literal text verbatim; range validation against the declared
// type runs here so out-of-range constants reject sharply rather than
// silently narrowing.
// The literal-node kind that represents a value of the given (resolved) type.
// A const's stored value takes its DECLARED type's kind, not the initializer's:
// `const char x = 65` prints as a char, `const bool b = 1` as `true`, and an
// `enum char` member keeps char through its auto-incremented (int-folded) value.

bool tryCaptureConst(parse::Node& decl, parse::Tree& tree, diagnostic::Sink& diag) {
    // Also captures a GLOBAL's static initializer + infers its type from the init
    // (a typeless `global x = 7;`). A kGlobalVar is never SUBSTITUTED at use sites
    // (trySubstituteConst gates on kConst), so it keeps its storage — only its
    // literal_text / slids_type are captured here for codegen's static init.
    if (!decl.is_const && !decl.is_global) return false;
    if (decl.resolved_entry_id < 0) return false;
    parse::Entry& entry = tree.entries[decl.resolved_entry_id];
    if (entry.kind != parse::EntryKind::kConst
        && entry.kind != parse::EntryKind::kGlobalVar) return false;
    if (!entry.literal_text.empty()) return false;  // already captured
    if (decl.children.empty()) return false;        // grammar should have rejected
    parse::Node const& rhs = *decl.children[0];

    // A COMPOUND global (array / tuple / class) is LAZY — built by a synthesized ctor
    // (desugar::needsSynth), never static-initialized — so it has no literal to capture,
    // and RANGE-CHECKING its initializer against its declared type asks a nonsense
    // question: `global Add a = 5;` reported "Constant 'a' value '5' does not fit
    // declared type 'Add'." 5 is not meant to fit Add; it is Add's FIRST FIELD, which is
    // what the identical LOCAL declaration does with it. The routing must key on the
    // declared TYPE (what desugar asks), not on whether the initializer happened to fold
    // to a literal (what this function used to ask, because it is the CONST capture,
    // reused). A scalar or pointer global stays static and still captures here.
    if (entry.kind == parse::EntryKind::kGlobalVar
        && entry.slids_type != widen::kNoType) {
        widen::Type::Form f = widen::form(widen::strip(entry.slids_type));
        if (f == widen::Type::Form::kArray || f == widen::Type::Form::kTuple
            || f == widen::Type::Form::kSlid) {
            return false;
        }
    }

    // Typeless const: infer slids_type from the folded rhs before the capture
    // below range-checks against it. A strong rhs (carried a typed const) takes
    // that type; a bare literal is WEAK — present the preferred default spelling,
    // keep the narrowest nominal under the hood.
    if (entry.slids_type == widen::kNoType && isLiteral(rhs)) {
        entry.slids_type = (rhs.strong_type == widen::kNoType)
            ? widen::internOrNone(weakDefaultType(rhs)) : rhs.strong_type;
        entry.const_strong_type = rhs.strong_type;   // kNoType = weak
    } else if (decl.return_type != widen::kNoType) {
        // An explicitly-typed const is strong: it carries its declared type when
        // substituted into another const's rhs.
        entry.const_strong_type = entry.slids_type;
    }

    std::string declared = widen::spellOrEmpty(entry.slids_type);
    // A typeless const's type was inferred from the rhs, not declared — word the
    // range-check diagnostics accordingly.
    char const* type_word =
        decl.return_type == widen::kNoType ? "inferred type" : "declared type";

    // A string literal is a constant, but isLiteral (used below to mean "folded
    // to a numeric literal") excludes it — so without this branch a string init
    // would fall through to the fixpoint sweep's blunt "not a constant
    // expression", mis-attributing a type mismatch as non-constness. Report
    // precisely instead. (char[] string constants are a real value but their
    // capture / codegen isn't built yet — an honest "not yet supported", not a
    // type error.)
    if (rhs.kind == parse::Kind::kStringLiteral) {
        // A TYPELESS LOCAL const (`const sign = "+";`) is not a folded scalar: it is
        // a not-mutable `const char[]` variable. Leave slids_type unset so classify's
        // typeless-const arm infers and routes it. Globals stay here (open in todo).
        if (decl.return_type == widen::kNoType && !decl.is_global
            && entry.kind == parse::EntryKind::kConst)
            return false;
        if (declared == "char[]") {
            diagnostic::report(diag, {decl.file_id, decl.tok,
                "String constants are not yet supported.", {}});
        } else {
            diagnostic::report(diag, {decl.file_id, decl.tok,
                "Constant '" + entry.name + "' has a string initializer, which "
                "does not match declared type '" + declared + "'.", {}});
        }
        return false;
    }

    if (!isLiteral(rhs)) return false;              // not yet folded

    if (rhs.kind == parse::Kind::kFloatLiteral) {
        if (!widen::floatLiteralFits(rhs.text, entry.slids_type)) {   // sees through alias
            diagnostic::report(diag, {decl.file_id, decl.tok,
                "Constant '" + entry.name + "' value '" + rhs.text
                + "' does not fit " + type_word + " '" + declared + "'.", {}});
            return false;
        }
        double d;
        if (!parseDouble(rhs.text, d)) return false;
        double captured;
        widen::TypeKind fk;
        bool is_f32 = widen::classify(entry.slids_type, fk)
                   && fk.cat == widen::Category::kFloat && fk.bits == 32;
        if (is_f32) {
            // Round through float32 to capture the actual storage value.
            float f = static_cast<float>(d);
            captured = static_cast<double>(f);
        } else {
            // float64 — no rounding.
            captured = d;
        }
        entry.literal_text = floatToText(captured);
        entry.literal_kind = parse::Kind::kFloatLiteral;
        return true;
    }

    // Integer-class literal. Range check against the declared type, then
    // store verbatim with the literal's own kind. Bool's text was already
    // canonicalized by numeric to "1"/"0". A CHAR-kinded rhs (a char literal,
    // or char arithmetic the fold absorbed — incl. an enum char member's
    // auto-increment) range-checks as the 8-bit code point it is; the
    // int-literal check must not see it (it rejects every char dest but 0, since
    // an integer never matches char except the literal 0 — which is exactly what
    // makes a nonzero INTEGER rhs against a `const char` decl fail here, per canon).
    std::string text_for_fit = rhs.text;
    if (rhs.kind == parse::Kind::kBoolLiteral) {
        // numeric canonicalizes bool to "1"/"0" already; pass through.
    }
    bool fits = (rhs.kind == parse::Kind::kCharLiteral)
        ? widen::charLiteralRangeOk(text_for_fit)
        : widen::intLiteralFits(text_for_fit, entry.slids_type);
    if (!fits) {   // intLiteralFits sees through alias
        diagnostic::report(diag, {decl.file_id, decl.tok,
            "Constant '" + entry.name + "' value '" + rhs.text
            + "' does not fit " + type_word + " '" + declared + "'.", {}});
        return false;
    }
    entry.literal_text = rhs.text;
    // The stored value takes the const's DECLARED type's kind, not the folded
    // initializer's — so a char const stays char (incl. an enum char member
    // whose auto-increment folded to an int literal), a bool prints true/false.
    entry.literal_kind = literalKindForType(widen::strip(entry.slids_type));
    return true;
}

// sizeof(...) folds to a strong `intptr` constant whenever its size is known
// without type inference — a type operand (return_type), a string literal,
// nullptr, an address-of (always a pointer), or a plain ident (its declared
// type). Folding HERE (before const capture) lets sizeof initialize a const or
// size an array dimension. Operands that need inference — a deref, an index,
// arithmetic — and a slid type are left as kSizeofExpr for classify. Like
// ##type, sizeof never evaluates its operand, so the operand is not substituted.
// `"ab"[1]` -> 'b': a string literal read at a constant in-range index (the nul at
// index N-1 included) folds to the char. An out-of-range index stays for classify's
// array bounds error.
std::unique_ptr<parse::Node> tryFoldLiteralIndex(parse::Node& n) {
    if (n.children.size() != 2 || !n.children[0] || !n.children[1]) return nullptr;
    parse::Node const& lit = *n.children[0];
    parse::Node const& idx = *n.children[1];
    if (lit.kind != parse::Kind::kStringLiteral
        || (idx.kind != parse::Kind::kIntLiteral && idx.kind != parse::Kind::kUintLiteral))
        return nullptr;
    long long i = std::strtoll(idx.text.c_str(), nullptr, 10);
    if (i < 0 || i > static_cast<long long>(lit.text.size())) return nullptr;
    unsigned char c = i < static_cast<long long>(lit.text.size())
        ? static_cast<unsigned char>(lit.text[i]) : 0;
    auto ch = std::make_unique<parse::Node>();
    ch->kind = parse::Kind::kCharLiteral;
    ch->text = std::to_string(c);
    ch->file_id = n.file_id;
    ch->tok = n.tok;
    assignNominal(*ch);
    return ch;
}

std::unique_ptr<parse::Node> tryFoldSizeof(parse::Node& n, parse::Tree& tree) {
    long long size = -1;
    if (!n.children.empty()
        && n.children[0]->kind == parse::Kind::kStringLiteral) {
        size = static_cast<long long>(n.children[0]->text.size()) + 1;  // + null
    } else if (n.return_type != widen::kNoType) {
        size = widen::typeByteSize(n.return_type);
    } else if (!n.children.empty()) {
        parse::Node const& op = *n.children[0];
        if (op.kind == parse::Kind::kNullptrLiteral
            || op.kind == parse::Kind::kAddrOfExpr) {
            size = 8;   // any pointer / iterator
        } else if (op.kind == parse::Kind::kIdentExpr
                   && op.resolved_entry_id >= 0) {
            widen::TypeRef ty = tree.entries[op.resolved_entry_id].slids_type;
            // ARRAY-BY-POINTER param: the binding has type `T[N]^` (rewritten
            // by mungeParamType), but the body sees it AS the array — so
            // sizeof reads the POINTEE size, not the pointer size (8). The
            // body's subscript chain does the matching implicit deref.
            if (ty != widen::kNoType
                && widen::form(widen::strip(ty)) == widen::Type::Form::kPointer) {
                widen::TypeRef pe = widen::get(widen::strip(ty)).pointee;
                if (widen::form(widen::strip(pe)) == widen::Type::Form::kArray)
                    ty = pe;
            }
            if (ty != widen::kNoType) size = widen::typeByteSize(ty);
        }
    }
    if (size < 0) return nullptr;   // needs inference / a slid type -> classify
    auto lit = std::make_unique<parse::Node>();
    lit->kind = parse::Kind::kIntLiteral;
    lit->text = std::to_string(size);
    lit->file_id = n.file_id;
    lit->tok = n.tok;
    lit->strong_type = widen::intern("intptr");   // sizeof is a strong intptr constant
    return lit;
}

// `(Type=literal)` value conversion folds to a STRONG target-typed literal with
// C semantics: anything->bool is a nonzero test; ->float converts the value
// (rounded to the float's precision); ->intN takes the low N bits and interprets
// them per the target signedness (float source truncates toward zero first). A
// pointer operand (nullptr / an address / a non-constant) never folds — those
// are lowered at runtime by codegen. Folding lets a conversion initialize a
// const or size an array dimension.
std::unique_ptr<parse::Node> tryFoldConvert(parse::Node& n, diagnostic::Sink& diag) {
    assert(n.children.size() == 1 && "kConvertExpr needs 1 operand");
    // A `Type(value)` primitive TEMPORARY is a strict decl-init, NOT a truncating
    // conversion — leave it for classify/codegen (which apply the fit-check), so
    // `int32(0x8000_0000)` errors rather than folding to a truncated literal.
    if (n.is_temp_init) return nullptr;
    parse::Node const& op = *n.children[0];
    widen::TypeKind tk;
    if (!widen::classify(n.return_type, tk)) return nullptr;  // non-value target -> classify errors

    using K = parse::Kind;
    bool int_src = (op.kind == K::kIntLiteral || op.kind == K::kUintLiteral
                 || op.kind == K::kCharLiteral || op.kind == K::kBoolLiteral);
    bool float_src = (op.kind == K::kFloatLiteral);
    if (!int_src && !float_src) return nullptr;  // ident / pointer / non-constant -> runtime

    bool neg = false;
    uint64_t mag = 0;
    double fv = 0.0;
    if (int_src) {
        // A numeric-stage-canonicalized int/uint/char/bool literal always parses
        // (bool is "1"/"0", char is its numeric code); the bail is defensive —
        // not folding is always safe (codegen lowers it). user notified, accepts state.
        if (!parseSignedDigits(op.text, neg, mag)) return nullptr;
    } else {
        errno = 0;
        fv = std::strtod(op.text.c_str(), nullptr);
        if (errno == ERANGE || !std::isfinite(fv)) return nullptr;
    }

    auto lit = std::make_unique<parse::Node>();
    lit->file_id = n.file_id;
    lit->tok = n.tok;
    lit->strong_type = n.return_type;   // a conversion yields a STRONG typed value

    if (tk.cat == widen::Category::kBool) {
        bool nz = int_src ? (mag != 0) : (fv != 0.0);
        lit->kind = K::kBoolLiteral;
        lit->text = nz ? "1" : "0";
        return lit;
    }
    if (tk.cat == widen::Category::kFloat) {
        double v = int_src ? (neg ? -static_cast<double>(mag) : static_cast<double>(mag)) : fv;
        if (tk.bits == 32) v = static_cast<double>(static_cast<float>(v));   // round to float precision
        lit->kind = K::kFloatLiteral;
        lit->text = floatToText(v);
        return lit;
    }
    // Integer target. Build the source's 64-bit two's-complement pattern, then
    // mask to the target width and sign-extend if the target is signed.
    uint64_t bits;
    if (int_src) {
        bits = neg ? (0ULL - mag) : mag;
    } else {
        double t = std::trunc(fv);
        if (t >= 9223372036854775808.0 || t < -9223372036854775808.0) {
            // The float value is statically out of the integer's range; a runtime
            // fptosi of it would be poison (C UB). Report it here, caret on the
            // operand, instead of leaving an unfoldable convert that the const-decl
            // sweep mis-blames as "not a constant expression".
            diagnostic::report(diag, {op.file_id, op.tok,
                "Conversion of '" + op.text + "' to '" + widen::spell(n.return_type)
                + "' is out of range.", {}});
            return nullptr;
        }
        bits = static_cast<uint64_t>(static_cast<int64_t>(t));
    }
    if (tk.bits < 64) {
        uint64_t mask = (1ULL << tk.bits) - 1ULL;
        bits &= mask;
        if (tk.cat == widen::Category::kSignedInt && (bits & (1ULL << (tk.bits - 1)))) {
            bits |= ~mask;   // sign-extend the in-range pattern
        }
    }
    if (tk.cat == widen::Category::kSignedInt) {
        lit->kind = K::kIntLiteral;
        lit->text = std::to_string(static_cast<int64_t>(bits));
    } else {
        // char is an unsigned-8 too — keep it a char literal so it types/prints
        // as char; its text is the numeric code (the lexer's canonical form).
        lit->kind = (widen::deepStrip(n.return_type) == widen::intern("char"))
                  ? K::kCharLiteral : K::kUintLiteral;
        lit->text = std::to_string(bits);
    }
    return lit;
}

// An alias whose TARGET carried a const-expr dim: resolve expanded every use
// eagerly into a kAlias(name, old_u) handle capturing the PROVISIONAL underlying;
// once the dim bakes we map old_u -> new_u and refresh every use (node types +
// entries). Keyed on (name, old_u) since char/uint8-style same-structure aliases
// must not cross-match. (Defined below; forward-declared for walk + bakeNodeDims.)
struct AliasRefresh { std::string name; widen::TypeRef old_u; widen::TypeRef new_u; };
widen::TypeRef refreshAliasType(widen::TypeRef t, std::vector<AliasRefresh> const& rs);
void refreshEntries(parse::Tree& tree, std::vector<AliasRefresh> const& rs);
void bakeNodeDims(parse::Node& n, parse::Tree& tree, bool final,
                  bool& changed, diagnostic::Sink& diag,
                  std::vector<AliasRefresh>& refreshes);

// `no_substitute` (set inside a ##type operand): fold pure-literal subtrees but
// do NOT substitute a kConst ident to its value. ##type reports the type of its
// operand as written, so substituting a const would erase its const-qualified
// type; but a literal-only subtree (`'A' + 1`) SHOULD fold so ##type reports the
// folded result's type (e.g. char), matching a const/inferred initializer. A
// const left unsubstituted stays a kIdentExpr, so any binary containing it isn't
// all-literal and won't fold.
void walk(std::unique_ptr<parse::Node>& slot, parse::Tree& tree,
          bool& changed, diagnostic::Sink& diag,
          std::vector<AliasRefresh>& refreshes, bool no_substitute = false) {
    if (!slot) return;
    // A function TEMPLATE's subtree stays in pristine parse state until classify
    // instantiates it — its body is unresolved (never fold or bake inside it).
    // Instances get their own fold via runOn.
    if (!slot->type_params.empty()) return;
    // Re-point this node's type at any baked alias underlying BEFORE folding it —
    // so a sizeof of an alias-use (type operand in return_type) measures the real
    // size. The alias decl is always walked before its uses, so a refresh recorded
    // when it baked is in hand by the time the use is reached. No-op when empty.
    if (!refreshes.empty())
        slot->return_type = refreshAliasType(slot->return_type, refreshes);
    if (slot->kind == parse::Kind::kStringifyType) {
        for (auto& c : slot->children) {
            walk(c, tree, changed, diag, refreshes, /*no_substitute=*/true);
        }
        return;
    }
    // sizeof likewise never evaluates its operand — fold it in place to an intptr
    // constant where statically known, without substituting inside the operand.
    if (slot->kind == parse::Kind::kSizeofExpr) {
        if (auto folded = tryFoldSizeof(*slot, tree)) {
            slot = std::move(folded);
            changed = true;
            assignNominal(*slot);
        }
        return;
    }
    // `^"lit"[i]` is an ADDRESS into the literal, not a read: fold its index, never
    // the subscript itself (the read below would leave `^` a char to point at).
    if (slot->kind == parse::Kind::kAddrOfExpr && !slot->children.empty()
        && slot->children[0] && slot->children[0]->kind == parse::Kind::kIndexExpr
        && slot->children[0]->children.size() == 2
        && slot->children[0]->children[0]
        && slot->children[0]->children[0]->kind == parse::Kind::kStringLiteral) {
        walk(slot->children[0]->children[1], tree, changed, diag, refreshes,
             no_substitute);
        assignNominal(*slot);
        return;
    }
    // A LAZY template method's body is unresolved until its first use builds it
    // (runOn folds it then) — fold only its signature (params, dims) now.
    if (!slot->lazy_body) {
        for (auto& c : slot->children) {
            walk(c, tree, changed, diag, refreshes, no_substitute);
        }
    }
    // Fold inside parameter defaults too (params live in a separate vector, not
    // children) so a constant-expression default reaches a literal.
    for (auto& p : slot->params) {
        walk(p, tree, changed, diag, refreshes, no_substitute);
    }
    // Fold const-expression array dims (a separate vector) so they reach a
    // literal; bakeArrayDims (after the fixpoint) splices the size into the type.
    for (auto& d : slot->dim_exprs) {
        walk(d, tree, changed, diag, refreshes, no_substitute);
    }
    // A class's FIELD ALIAS paths (a separate vector): their constant indices fold.
    for (auto& a : slot->field_aliases) {
        walk(a, tree, changed, diag, refreshes, no_substitute);
    }
    if (slot->kind == parse::Kind::kUnaryExpr) {
        if (auto folded = tryFoldUnary(*slot, diag)) {
            slot = std::move(folded);
            changed = true;
        }
    } else if (slot->kind == parse::Kind::kBinaryExpr) {
        if (auto folded = tryFoldBinary(*slot, diag)) {
            slot = std::move(folded);
            changed = true;
        }
    } else if (slot->kind == parse::Kind::kConvertExpr) {
        if (auto folded = tryFoldConvert(*slot, diag)) {
            slot = std::move(folded);
            changed = true;
        }
    } else if (slot->kind == parse::Kind::kIdentExpr) {
        if (!no_substitute && trySubstituteConst(slot, tree)) {
            changed = true;
        }
    } else if (slot->kind == parse::Kind::kIndexExpr) {
        if (auto folded = tryFoldLiteralIndex(*slot)) {
            slot = std::move(folded);
            changed = true;
        }
    }
    if (slot->kind == parse::Kind::kVarDeclStmt) {
        if (tryCaptureConst(*slot, tree, diag)) {
            changed = true;
        }
    }
    // Bake a node's const-expression array dims as soon as they've folded (so the
    // array type is correct before a later sizeof of it folds). final=false: a dim
    // not yet folded is left for a later round. Any owner kind carries dims —
    // var-decl / param / function-return / alias-target / sizeof-cast-convert operand.
    if (!slot->dim_exprs.empty()) {
        bakeNodeDims(*slot, tree, /*final=*/false, changed, diag, refreshes);
    }
    // After a function's params are walked (post-order), re-sync the signature's
    // param_types from the params' (now-baked) return types — resolve built
    // param_types from the provisional `[1]` before a const-expr param dim folded.
    if ((slot->kind == parse::Kind::kFunctionDef
         || slot->kind == parse::Kind::kFunctionDecl)
        && slot->resolved_entry_id >= 0) {
        auto& fe = tree.entries[slot->resolved_entry_id];
        for (std::size_t i = 0;
             i < slot->params.size() && i < fe.param_types.size(); i++) {
            if (slot->params[i]->return_type != fe.param_types[i]) {
                fe.param_types[i] = slot->params[i]->return_type;
                changed = true;
            }
        }
    }
    assignNominal(*slot);
}

// Re-mint a type tree, swapping any kAlias(name, old_u) recorded in `rs` for
// kAlias(name, new_u). Recurses composites so a nested / chained alias use is
// caught; rebuilds from child handles (never a spelling, preserving aliases).
widen::TypeRef refreshAliasType(widen::TypeRef t, std::vector<AliasRefresh> const& rs) {
    using F = widen::Type::Form;
    switch (widen::form(t)) {
        case F::kAlias: {
            std::string name = widen::get(t).name;
            widen::TypeRef orig_u = widen::get(t).underlying;
            widen::TypeRef u = refreshAliasType(orig_u, rs);
            for (auto const& r : rs)
                if (r.name == name && r.old_u == orig_u) u = r.new_u;
            return widen::rebuildAlias(t, u);
        }
        case F::kPointer:
            return widen::internPointer(refreshAliasType(widen::get(t).pointee, rs));
        case F::kIterator:
            return widen::internIterator(refreshAliasType(widen::get(t).pointee, rs));
        case F::kArray: {
            std::vector<int> dims = widen::get(t).dims;
            return widen::internArray(refreshAliasType(widen::get(t).elem, rs), dims);
        }
        case F::kTuple: {
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            for (auto& s : slots) s = refreshAliasType(s, rs);
            return widen::internTuple(slots);
        }
        case F::kConst:
            return widen::internConst(refreshAliasType(widen::get(t).underlying, rs));
        case F::kFunction: {
            widen::TypeRef r = refreshAliasType(widen::get(t).elem, rs);
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            for (auto& s : slots) s = refreshAliasType(s, rs);
            return widen::rebuildFunction(t, r, slots);
        }
        case F::kPrimitive: case F::kVoid: case F::kAnyptr:
        case F::kSlid: case F::kNone:
        case F::kTmplUse:   // an unresolved use lives only in a pristine template body
            return t;
    }
    return t;
}

// Apply the accumulated alias refreshes to every symbol-table entry's type(s) —
// so a sizeof(var) / classify / codegen reading entry.slids_type sees the baked
// underlying. (Node return_types are refreshed at each node's walk entry.)
void refreshEntries(parse::Tree& tree, std::vector<AliasRefresh> const& rs) {
    if (rs.empty()) return;
    for (auto& e : tree.entries) {
        e.slids_type = refreshAliasType(e.slids_type, rs);
        for (auto& pt : e.param_types) pt = refreshAliasType(pt, rs);
    }
}

// Bake a type tree's const-expr array dims in PRE-ORDER, consuming one dim_exprs
// entry per array dim (a null entry keeps the literal dim; a node overrides with
// its folded value). Descends tuple slots + array elements + sees through
// ptr/iter/alias by handle-rebuild — so a dim in ANY type position (a tuple slot,
// a nested array element) bakes, not just a single linear array spine. `idx`
// advances through `des`. `zero_tail`: a class FIELD — the OUTERMOST dim (des[0])
// may fold to 0 (the zero-length tail); any other zero is an error.
widen::TypeRef bakeDimsWalk(widen::TypeRef t,
                            std::vector<std::unique_ptr<parse::Node>> const& des,
                            std::size_t& idx, bool& failed, diagnostic::Sink& diag,
                            bool zero_tail = false) {
    using F = widen::Type::Form;
    switch (widen::form(t)) {
        case F::kArray: {
            std::vector<int> dims = widen::get(t).dims;
            for (std::size_t k = 0; k < dims.size(); k++, idx++) {
                if (idx >= des.size() || !des[idx]) continue;   // literal — keep
                parse::Node const& d = *des[idx];
                bool int_lit = d.kind == parse::Kind::kIntLiteral
                            || d.kind == parse::Kind::kUintLiteral
                            || d.kind == parse::Kind::kCharLiteral;
                int64_t v = 0;
                if (!int_lit || !parseI64(d.text, v)) {
                    diagnostic::report(diag, {d.file_id, d.tok,
                        "Array size must be an integer constant.", {}});
                    failed = true;
                } else if (v == 0 && !(zero_tail && idx == 0)) {
                    diagnostic::report(diag, {d.file_id, d.tok, zero_tail
                        ? "Only the outermost dimension of a zero-length array may be 0."
                        : "A zero-length array is allowed only as the last field of a "
                          "class.", {}});
                    failed = true;
                } else if (v < 0) {
                    diagnostic::report(diag, {d.file_id, d.tok,
                        "Array size must be a positive integer constant.", {}});
                    failed = true;
                } else {
                    dims[k] = static_cast<int>(v);
                }
            }
            widen::TypeRef e = bakeDimsWalk(widen::get(t).elem, des, idx, failed, diag);
            return widen::internArray(e, dims);
        }
        case F::kPointer:
            return widen::internPointer(
                bakeDimsWalk(widen::get(t).pointee, des, idx, failed, diag));
        case F::kIterator:
            return widen::internIterator(
                bakeDimsWalk(widen::get(t).pointee, des, idx, failed, diag));
        case F::kAlias: {
            return widen::rebuildAlias(t,
                bakeDimsWalk(widen::get(t).underlying, des, idx, failed, diag));
        }
        case F::kTuple: {
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            for (auto& s : slots) s = bakeDimsWalk(s, des, idx, failed, diag);
            return widen::internTuple(slots);
        }
        case F::kConst:
            return widen::internConst(
                bakeDimsWalk(widen::get(t).underlying, des, idx, failed, diag));
        case F::kPrimitive: case F::kVoid: case F::kAnyptr:
        case F::kSlid: case F::kNone:
        case F::kTmplUse:
        case F::kFunction:   // a signature's param dims are literal-only (no sink)
            return t;   // no dims here
    }
    return t;
}

// Every node whose type bakeNodeDims rebuilt this run — refreshClassLayouts copies a
// baked FIELD's type into its class's layout slot (and only a baked one: a field node's
// type may legitimately differ from its slot otherwise, e.g. a usurper's base).
std::set<parse::Node const*> g_baked_nodes;

// Splice a node's folded const-expression dims into its type (and entry). dim_exprs
// is the type tree's array dims in PRE-ORDER (name dims outer, type-position dims
// inner); each non-null must have folded to a POSITIVE INTEGER literal. `final`
// (the post-fixpoint pass): a dim that STILL isn't a literal is a non-constant array
// size -> error. During the fold fixpoint (final=false) an unfolded dim is just left
// for a later round — important so a dim like `sizeof(int)` bakes the array BEFORE a
// `sizeof(thatArray)` elsewhere folds. A baked kAliasDecl records an AliasRefresh so
// its eager uses can be re-pointed at the baked underlying.
void bakeNodeDims(parse::Node& n, parse::Tree& tree, bool final,
                  bool& changed, diagnostic::Sink& diag,
                  std::vector<AliasRefresh>& refreshes) {
    if (n.dim_exprs.empty()) return;
    for (auto& d : n.dim_exprs) {
        if (d && !isLiteral(*d)) {
            if (!final) return;             // not folded yet — wait for a later round
            diagnostic::report(diag, {d->file_id, d->tok,
                "Array size must be an integer constant.", {}});
            n.dim_exprs.clear();
            return;
        }
    }
    std::size_t idx = 0;
    bool failed = false;
    widen::TypeRef old_type = n.return_type;
    widen::TypeRef rebuilt = bakeDimsWalk(n.return_type, n.dim_exprs, idx, failed, diag,
                                          n.zero_tail_ok);
    if (!failed && rebuilt != old_type) {
        // A function's entry slids_type IS its return type, an alias's IS its target,
        // a var/param's IS its declared type — so the same entry update is correct
        // for all; expression operands (sizeof/cast/convert) have no entry.
        if (n.resolved_entry_id >= 0)
            tree.entries[n.resolved_entry_id].slids_type = rebuilt;
        n.return_type = rebuilt;
        g_baked_nodes.insert(&n);
        if (n.kind == parse::Kind::kAliasDecl) {
            refreshes.push_back({n.name, old_type, rebuilt});
            refreshEntries(tree, refreshes);   // re-point eager uses' entry types now
        }
        changed = true;
    }
    n.dim_exprs.clear();
}

// Post-fixpoint sweep: bake any remaining dims (final — an unfolded dim errors).
void finalizeArrayDims(parse::Node& n, parse::Tree& tree, diagnostic::Sink& diag,
                       std::vector<AliasRefresh>& refreshes) {
    if (!n.type_params.empty()) return;   // a template subtree stays pristine
    if (!n.lazy_body)                       // a LAZY method body: unresolved yet
        for (auto& c : n.children) if (c) finalizeArrayDims(*c, tree, diag, refreshes);
    for (auto& p : n.params)   if (p) finalizeArrayDims(*p, tree, diag, refreshes);
    bool dummy = false;
    bakeNodeDims(n, tree, /*final=*/true, dummy, diag, refreshes);
}

// THE CLASS LAYOUT FOLLOWS ITS FIELDS' BAKED TYPES. resolve registered each field slot
// from its PROVISIONAL type: a const-expression dim reads `[1]` until it folds, and a field
// typed through an alias whose target bakes late holds the alias's provisional underlying.
// Once dims are final, a class with such a field re-interns its kSlid — same name + def_id
// key, so every reference (an embedding class included) sees the real layout. Classify's
// inferred-field patch (classifyClassSignature) uses the same mechanism. A deferred
// (kNoType) field is classify's to infer; skipped.
void refreshClassLayouts(parse::Tree& tree, std::vector<AliasRefresh> const& rs) {
    for (auto& [cls, info] : tree.classes) {
        bool changed = false;
        for (std::size_t i = 0; i < info.field_types.size(); i++) {
            widen::TypeRef t = info.field_types[i];
            if (t == widen::kNoType) continue;
            parse::Node const* p = i < info.field_params.size() ? info.field_params[i]
                                                                 : nullptr;
            widen::TypeRef nt = (p && g_baked_nodes.count(p)) ? p->return_type
                                                              : refreshAliasType(t, rs);
            if (nt != t) {
                info.field_types[i] = nt;
                changed = true;
            }
        }
        if (changed) {
            std::string name = widen::get(cls).name;   // capture BEFORE internSlid (arena)
            int def_id = widen::get(cls).def_id;
            widen::internSlid(name, info.field_types, def_id);
        }
    }
}

// Refresh every node's return_type from the accumulated alias refreshes (the
// post-fixpoint companion to refreshEntries — catches type-operand nodes the
// walk-entry refresh already handles, plus any not on the fold path).
void refreshNodeTypes(parse::Node& n, std::vector<AliasRefresh> const& rs) {
    n.return_type = refreshAliasType(n.return_type, rs);
    for (auto& c : n.children) if (c) refreshNodeTypes(*c, rs);
    for (auto& p : n.params)   if (p) refreshNodeTypes(*p, rs);
}

}  // namespace

void run(parse::Tree& tree, diagnostic::Sink& diag) {
    // Iterate to a fixpoint: each round may substitute kConst idents
    // (exposing new literal-only sub-trees that the binary/unary folders
    // can then collapse) and capture const-decl values from now-folded
    // rhs expressions. Convergence is guaranteed because each round only
    // adds substitutions / captures; never removes them.
    // Alias-target const-dim refreshes accumulate across the run (resolve expanded
    // every alias use eagerly, so a baked alias target must be re-pointed at its
    // uses). bakeNodeDims records them + refreshes entries; walk refreshes each
    // node's type at entry.
    std::vector<AliasRefresh> refreshes;
    g_baked_nodes.clear();
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& n : tree.nodes) {
            walk(n, tree, changed, diag, refreshes);
        }
        // Stop at the first reported error. A capture that failed its range
        // check (tryCaptureConst) leaves literal_text empty, so a later round —
        // triggered by some other node folding — would re-enter and re-report
        // the same const. One round, one diagnostic.
        if (diagnostic::hasErrors(diag)) break;
    }
    // Bake const-expression array dims now the fold has reached its fixpoint (the
    // dim exprs have folded as far as they will). Skip if folding already errored.
    if (!diagnostic::hasErrors(diag)) {
        for (auto& n : tree.nodes) finalizeArrayDims(*n, tree, diag, refreshes);
        // Final alias-refresh sweep: re-point every node type + entry at the baked
        // alias underlyings (covers anything not already refreshed in the fixpoint).
        if (!refreshes.empty()) {
            for (auto& n : tree.nodes) refreshNodeTypes(*n, refreshes);
            refreshEntries(tree, refreshes);
        }
        refreshClassLayouts(tree, refreshes);
    }
    // Fixpoint check: any kConst whose rhs never folded is unresolvable
    // (cyclic or refers to a non-constant). Emit ONE diagnostic at the
    // first unfolded entry — a cycle of N consts becomes one error block
    // rather than N. Caret lands at the ident via entry.tok (grammar
    // captured the ident's tok in name_tok; resolve stamped it on the
    // entry at creation time).
    //
    // Skip the sweep entirely if folding already reported an error: a capture
    // that failed its range check (tryCaptureConst) leaves literal_text empty,
    // and the primary "does not fit declared type" diagnostic already named it
    // — the cascade "not a constant expression" would be a spurious second
    // report on the same const.
    if (diagnostic::hasErrors(diag)) return;
    for (parse::Entry const& entry : tree.entries) {
        if (entry.kind != parse::EntryKind::kConst) continue;
        if (!entry.literal_text.empty()) continue;
        // A TYPELESS const that didn't fold (slids_type still unset) is DEFERRED to
        // classify: its rhs may be an AGGREGATE / pointer, which is a not-mutable
        // VARIABLE (inferred + routed there), not a foldable scalar. classify
        // reports the genuine "not a constant expression" for a leftover typeless
        // SCALAR. A TYPED scalar const that didn't fold is a real error here.
        if (entry.slids_type == widen::kNoType) continue;
        diagnostic::report(diag, {entry.file_id, entry.tok,
            "Initializer for '" + entry.name + "' is not a constant expression.",
            {}});
        return;
    }
}

// Fold ONE function subtree — a template INSTANCE, resolved after the program-wide
// run (classify instantiates on demand). The same fixpoint + dim bake as run(),
// scoped to the one function; alias dims were already baked program-wide, so the
// refresh list starts (and usually stays) empty.
void runOn(parse::Tree& tree, parse::Node& fn, diagnostic::Sink& diag) {
    std::vector<AliasRefresh> refreshes;
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& c : fn.children) walk(c, tree, changed, diag, refreshes);
        for (auto& p : fn.params)   walk(p, tree, changed, diag, refreshes);
        for (auto& d : fn.dim_exprs) walk(d, tree, changed, diag, refreshes);
        for (auto& a : fn.field_aliases) walk(a, tree, changed, diag, refreshes);
        if (diagnostic::hasErrors(diag)) return;
    }
    finalizeArrayDims(fn, tree, diag, refreshes);
    if (!refreshes.empty()) refreshNodeTypes(fn, refreshes);
}

}  // namespace constfold
