#include "widen.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <limits>
#include <ostream>
#include <unordered_map>
#include <vector>

#include "diagnostic.h"

namespace widen {

bool classify(std::string const& t, TypeKind& out) {
    if (t == "bool")    { out = {Category::kBool, 1}; return true; }
    if (t == "char")    { out = {Category::kChar, 8}; return true; }
    if (t == "int8")    { out = {Category::kSignedInt, 8}; return true; }
    if (t == "int16")   { out = {Category::kSignedInt, 16}; return true; }
    if (t == "int" || t == "int32") { out = {Category::kSignedInt, 32}; return true; }
    if (t == "int64" || t == "intptr") { out = {Category::kSignedInt, 64}; return true; }
    if (t == "uint8")   { out = {Category::kUnsignedInt, 8}; return true; }
    if (t == "uint16")  { out = {Category::kUnsignedInt, 16}; return true; }
    if (t == "uint" || t == "uint32") { out = {Category::kUnsignedInt, 32}; return true; }
    if (t == "uint64")  { out = {Category::kUnsignedInt, 64}; return true; }
    if (t == "float" || t == "float32") { out = {Category::kFloat, 32}; return true; }
    if (t == "float64") { out = {Category::kFloat, 64}; return true; }
    return false;
}

// Structured reader: a primitive's (cat, bits) come straight off the interned
// Type — no re-lex. Non-primitive forms are not numeric.
bool classify(TypeRef ref, TypeKind& out) {
    Type const& t = get(ref);
    if (t.form == Type::Form::kAlias) return classify(t.underlying, out);  // see through
    if (t.form == Type::Form::kConst) return classify(t.underlying, out);  // see through
    if (t.form != Type::Form::kPrimitive) return false;
    out = {t.cat, t.bits};
    return true;
}

namespace {

std::string llvmIntType(int bits) {
    return std::string("i") + std::to_string(bits);
}

std::string llvmFloatType(int bits) {
    return (bits == 32) ? "float" : "double";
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

bool intFitsSigned(uint64_t mag, bool negative, int bits) {
    if (bits >= 64) {
        if (negative) return mag <= (uint64_t)9223372036854775807ULL + 1ULL;
        return mag <= (uint64_t)9223372036854775807ULL;
    }
    if (negative) {
        uint64_t max_neg = ((uint64_t)1) << (bits - 1);
        return mag <= max_neg;
    }
    uint64_t max_pos = (((uint64_t)1) << (bits - 1)) - 1ULL;
    return mag <= max_pos;
}

bool intFitsUnsigned(uint64_t mag, bool negative, int bits) {
    if (negative) return false;
    if (bits >= 64) return true;
    uint64_t max_val = (((uint64_t)1) << bits) - 1ULL;
    return mag <= max_val;
}

std::string canonicalSigned(int bits) {
    if (bits <= 8) return "int8";
    if (bits <= 16) return "int16";
    if (bits <= 32) return "int32";
    return "int64";
}

std::string canonicalUnsigned(int bits) {
    if (bits <= 8) return "uint8";
    if (bits <= 16) return "uint16";
    if (bits <= 32) return "uint32";
    return "uint64";
}

std::string canonicalFloat(int bits) {
    return (bits == 32) ? "float32" : "float64";
}

// The four width-less ("no-width") spellings the language prefers to keep:
// char (u8), int (s32), uint (u32), float (f32). bool is deliberately excluded.
bool isNoWidth(std::string const& t) {
    return t == "char" || t == "int" || t == "uint" || t == "float";
}

// The no-width spelling for a (category, bits), or "" when none exists.
// (kUnsignedInt, 8) is uint8, NOT char — char is its own category now, so an
// 8-bit-unsigned computation result never launders into char.
std::string noWidthName(Category cat, int bits) {
    if (cat == Category::kChar        && bits == 8)  return "char";
    if (cat == Category::kSignedInt   && bits == 32) return "int";
    if (cat == Category::kUnsignedInt && bits == 32) return "uint";
    if (cat == Category::kFloat       && bits == 32) return "float";
    return "";
}

// Choose the spelling for a common type of category `cat`/`bits` derived from
// operands spelled `t1`/`t2`. Precedence: (1) an operand's EXPLICIT width name
// that matches the result type wins (the author pinned that width — honor it,
// e.g. `int + int32 -> int32`, `intptr` preserved); (2) otherwise the no-width
// name, but only when a no-width operand contributed it (so two width-named
// operands never collapse to a no-width type); (3) otherwise the canonical
// width name.
std::string spellCommon(Category cat, int bits,
                        std::string const& t1, std::string const& t2) {
    std::string const* ops[2] = {&t1, &t2};
    for (std::string const* t : ops) {
        TypeKind k;
        if (!isNoWidth(*t) && classify(*t, k) && k.cat == cat && k.bits == bits) {
            return *t;
        }
    }
    std::string nw = noWidthName(cat, bits);
    if (!nw.empty() && (isNoWidth(t1) || isNoWidth(t2))) return nw;
    if (cat == Category::kFloat) return canonicalFloat(bits);
    if (cat == Category::kUnsignedInt) return canonicalUnsigned(bits);
    return canonicalSigned(bits);
}

void reportIntFit(diagnostic::Sink& diag, std::string const& literal,
                  std::string const& dest_type, int file_id, int tok) {
    (void)literal;   // n/a: caret-rendered source carries the spelling
    diagnostic::report(diag, {file_id, tok,
        "Integer literal does not fit in '" + dest_type + "'.", {}});
}

void reportFloatFit(diagnostic::Sink& diag, std::string const& literal,
                    std::string const& dest_type, int file_id, int tok) {
    (void)literal;
    diagnostic::report(diag, {file_id, tok,
        "Float literal does not fit in '" + dest_type + "'.", {}});
}

int nextTmpId() {
    static int n = 0;
    return n++;
}

std::string newWidenTmp() {
    return std::string("%wid_") + std::to_string(nextTmpId());
}

// Loud-fit cores — dest already classified to `tk`; `dest_s` is the spelling for
// messages. Shared by the std::string and TypeRef check overloads (which differ
// only in how they classify the dest — a TypeRef classify sees through kAlias).
bool checkIntFitsCore(std::string const& literal_text, TypeKind tk,
                      std::string const& dest_s, int file_id, int tok,
                      diagnostic::Sink& diag) {
    bool negative = false;
    uint64_t mag = 0;
    if (!parseSignedDigits(literal_text, negative, mag)) {
        reportIntFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    if (tk.cat == Category::kFloat) {
        diagnostic::report(diag, {file_id, tok,
            "Cannot implicitly convert 'int' to '" + dest_s
            + "'; use an explicit type conversion.", {}});
        return false;
    }
    if (tk.cat == Category::kChar) {
        if (mag == 0) return true;   // the literal 0 matches char (canon widen.sl)
        diagnostic::report(diag, {file_id, tok,
            "Cannot implicitly convert 'int' to 'char' (only char matches "
            "char); use an explicit type conversion.", {}});
        return false;
    }
    if (tk.cat == Category::kBool) {
        if (!negative && (mag == 0 || mag == 1)) return true;
        reportIntFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    if (tk.cat == Category::kSignedInt && !intFitsSigned(mag, negative, tk.bits)) {
        reportIntFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    if (tk.cat == Category::kUnsignedInt && !intFitsUnsigned(mag, negative, tk.bits)) {
        reportIntFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    return true;
}

bool checkFloatFitsCore(std::string const& literal_text, TypeKind tk,
                        std::string const& dest_s, int file_id, int tok,
                        diagnostic::Sink& diag) {
    errno = 0;
    double v = std::strtod(literal_text.c_str(), nullptr);
    if (errno == ERANGE) {
        reportFloatFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    if (tk.cat == Category::kFloat) {
        double m = (tk.bits == 32) ? (double)FLT_MAX : DBL_MAX;
        if (v > m || v < -m) {
            reportFloatFit(diag, literal_text, dest_s, file_id, tok);
            return false;
        }
        return true;
    }
    diagnostic::report(diag, {file_id, tok,
        "Cannot implicitly convert 'float' to '" + dest_s
        + "'; use an explicit type conversion.", {}});
    return false;
}

}  // namespace

bool checkIntLiteralFits(std::string const& literal_text,
                         std::string const& dest_type,
                         int file_id, int tok,
                         diagnostic::Sink& diag) {
    if (dest_type.empty()) return true;
    TypeKind tk;
    if (!classify(dest_type, tk)) {
        reportIntFit(diag, literal_text, dest_type, file_id, tok);
        return false;
    }
    return checkIntFitsCore(literal_text, tk, dest_type, file_id, tok, diag);
}

// Loud check for a CHAR literal against a destination: char matches char
// exactly; against anything else it widens as char does — an 8-bit unsigned
// source (any unsigned target, or a strictly wider signed one). The int-literal
// check must not see char literals: it rejects every char dest but the literal
// 0 (an integer never matches char, except 0).
bool checkCharLiteralFits(TypeRef dest, int file_id, int tok,
                          diagnostic::Sink& diag) {
    if (dest == kNoType) return true;
    TypeKind tk;
    if (!classify(dest, tk)) return true;   // non-numeric dest: not this check's call
    if (tk.cat == Category::kChar) return true;
    if (tk.cat == Category::kUnsignedInt && tk.bits >= 8) return true;
    if (tk.cat == Category::kSignedInt && tk.bits > 8) return true;
    diagnostic::report(diag, {file_id, tok,
        "Cannot implicitly convert 'char' to '" + spell(dest)
        + "'; use an explicit type conversion.", {}});
    return false;
}

bool checkFloatLiteralFits(std::string const& literal_text,
                           std::string const& dest_type,
                           int file_id, int tok,
                           diagnostic::Sink& diag) {
    if (dest_type.empty()) return true;
    TypeKind tk;
    if (!classify(dest_type, tk)) {
        reportFloatFit(diag, literal_text, dest_type, file_id, tok);
        return false;
    }
    return checkFloatFitsCore(literal_text, tk, dest_type, file_id, tok, diag);
}

// Silent variant — returns false on any parse failure / overflow / disallowed
// conversion without reporting. Callers decide whether to fire a diagnostic
// (typically the loud variant checkIntLiteralFits does, while literal-flex
// callers in classify/constfold treat false as "doesn't fit; fall back to
// defaultLiteralType / partner type"). user notified, accepts state.
// Kind-based cores — shared by the std::string and TypeRef overloads, which
// differ only in how they classify the destination (a TypeRef classify sees
// through a future kAlias to its underlying for free).
static bool intLiteralFitsKind(std::string const& literal_text, TypeKind tk) {
    bool negative = false;
    uint64_t mag = 0;
    if (!parseSignedDigits(literal_text, negative, mag)) return false;
    if (tk.cat == Category::kFloat) return false;  // no silent int → float
    // An integer never matches char — except the literal 0 (canon widen.sl /
    // constant.sl / overload_fn.sl: `char x = 0;`, `const char x = 0;`).
    if (tk.cat == Category::kChar) return mag == 0;
    if (tk.cat == Category::kBool) return !negative && (mag == 0 || mag == 1);
    if (tk.cat == Category::kSignedInt) return intFitsSigned(mag, negative, tk.bits);
    if (tk.cat == Category::kUnsignedInt) return intFitsUnsigned(mag, negative, tk.bits);
    return false;
}

// The RANGE half alone — does this value fit char's 8-bit code-point range?
// Used by constfold's char-arithmetic absorption (`'A' + 1` stays char while it
// fits, demotes to int when it doesn't): the fold's operand IS a char, so the
// "an integer never matches char" wall above does not apply to it.
bool charLiteralRangeOk(std::string const& literal_text) {
    bool negative = false;
    uint64_t mag = 0;
    if (!parseSignedDigits(literal_text, negative, mag)) return false;
    return intFitsUnsigned(mag, negative, 8);
}

bool parseIntLiteralText(std::string const& literal_text, bool& negative, uint64_t& mag) {
    return parseSignedDigits(literal_text, negative, mag);
}

static bool floatLiteralFitsKind(std::string const& literal_text, TypeKind tk) {
    errno = 0;
    double v = std::strtod(literal_text.c_str(), nullptr);
    if (errno == ERANGE) return false;
    if (tk.cat == Category::kFloat) {
        double m = (tk.bits == 32) ? (double)FLT_MAX : DBL_MAX;
        return v <= m && v >= -m;
    }
    return false;   // no silent float → int-class
}

bool nominalWidensTo(TypeRef nominal, TypeRef target) {
    if (nominal == kNoType || target == kNoType) return false;
    TypeKind kn, kt;
    if (!classify(nominal, kn) || !classify(target, kt)) return false;
    if (kn.cat == Category::kFloat || kt.cat == Category::kFloat) return false;
    // Nothing widens INTO char (only char matches char); a char nominal widens
    // out as an 8-bit unsigned.
    if (kt.cat == Category::kChar) return false;
    if (kn.cat == Category::kChar) kn.cat = Category::kUnsignedInt;
    // A signed nominal never silently crosses to an unsigned target (a negative
    // literal like -1 must stay signed — canon: "-27 may be int8..int64", never
    // uintN). Unsigned->signed IS allowed: that is the upper-bits case (uint8 ~0x0F
    // -> int64), and unsigned->unsigned / signed->signed widen normally.
    if (kn.cat == Category::kSignedInt && kt.cat == Category::kUnsignedInt) return false;
    return kt.bits > kn.bits;   // strictly wider integer-class target
}

bool intLiteralFits(std::string const& literal_text, std::string const& dest_type) {
    if (dest_type.empty()) return true;
    TypeKind tk;
    if (!classify(dest_type, tk)) return false;
    return intLiteralFitsKind(literal_text, tk);
}

bool floatLiteralFits(std::string const& literal_text, std::string const& dest_type) {
    if (dest_type.empty()) return true;
    TypeKind tk;
    if (!classify(dest_type, tk)) return false;
    return floatLiteralFitsKind(literal_text, tk);
}

bool intLiteralFits(std::string const& literal_text, TypeRef dest) {
    if (dest == kNoType) return true;
    TypeKind tk;
    if (!classify(dest, tk)) return false;
    return intLiteralFitsKind(literal_text, tk);
}

bool floatLiteralFits(std::string const& literal_text, TypeRef dest) {
    if (dest == kNoType) return true;
    TypeKind tk;
    if (!classify(dest, tk)) return false;
    return floatLiteralFitsKind(literal_text, tk);
}

std::string convert(std::string const& src_val,
                    std::string const& src_type,
                    std::string const& dest_type,
                    int file_id, int tok,
                    std::ostream& out,
                    diagnostic::Sink& diag) {
    if (src_type == dest_type) return src_val;

    // Pointer reinterpretation. Every pointer is LLVM `ptr` and `intptr` is
    // `i64`, so a pointer↔pointer cast is a value no-op; only the pointer↔intptr
    // boundary emits an instruction. classify (above) has already approved the
    // cast — here we just lower it. A pointer-ish spelling is `^`, `[]`, or the
    // typeless null `anyptr`.
    TypeRef src_ref = intern(src_type), dest_ref = intern(dest_type);
    auto isPtrish = [](TypeRef r) {
        Type::Form f = form(r);
        return f == Type::Form::kPointer || f == Type::Form::kIterator
            || f == Type::Form::kAnyptr;
    };
    bool src_ptr = isPtrish(src_ref), dest_ptr = isPtrish(dest_ref);
    if (src_ptr && dest_ptr) return src_val;             // ptr ↔ ptr: no-op
    if (src_ptr && deepStrip(dest_ref) == intern("intptr")) {
        std::string tmp = newWidenTmp();
        out << "  " << tmp << " = ptrtoint ptr " << src_val << " to i64\n";
        return tmp;
    }
    if (deepStrip(src_ref) == intern("intptr") && dest_ptr) {
        std::string tmp = newWidenTmp();
        out << "  " << tmp << " = inttoptr i64 " << src_val << " to ptr\n";
        return tmp;
    }

    TypeKind src_tk, dest_tk;
    // A pointer source that survives to here has a non-pointer destination. The
    // only legitimate such case is a discard (dest_type empty / non-scalar — the
    // classify() below fails and returns the value untouched). A pointer flowing
    // into a SCALAR destination would silently store a `ptr` as an integer
    // (invalid LL): classify (cast-target + implicit-assign rules, including
    // kStoreStmt) rejects every ptr->non-intptr conversion, so this is
    // unreachable — assert rather than emit bad IR if a gate is ever missed.
    {
        TypeKind probe;
        assert(!(src_ptr && classify(dest_ref, probe))
            && "convert: ungated pointer->scalar conversion reached codegen");
    }
    if (!classify(src_ref, src_tk) || !classify(dest_ref, dest_tk)) {
        return src_val;
    }

    // A char SOURCE converts out as an 8-bit unsigned (zext; char -> uint8 is
    // bit-identical). A char DEST is never an implicit target (classify's
    // checkValueWiden rejects; only char matches char), so it keeps kChar here
    // and lands in the asserts below if a gate is ever missed.
    if (src_tk.cat == Category::kChar) src_tk.cat = Category::kUnsignedInt;

    if (src_tk.cat == dest_tk.cat && src_tk.bits == dest_tk.bits) return src_val;

    auto emitSext = [&](std::string const& src_ll, std::string const& dest_ll) {
        std::string tmp = newWidenTmp();
        out << "  " << tmp << " = sext " << src_ll << " " << src_val
            << " to " << dest_ll << "\n";
        return tmp;
    };
    auto emitZext = [&](std::string const& src_ll, std::string const& dest_ll) {
        std::string tmp = newWidenTmp();
        out << "  " << tmp << " = zext " << src_ll << " " << src_val
            << " to " << dest_ll << "\n";
        return tmp;
    };
    auto emitFpext = [&](std::string const& src_ll, std::string const& dest_ll) {
        std::string tmp = newWidenTmp();
        out << "  " << tmp << " = fpext " << src_ll << " " << src_val
            << " to " << dest_ll << "\n";
        return tmp;
    };
    // Narrowing / cross-family / sign-change rejects now fire at CLASSIFY via
    // checkValueWiden (classify.cpp), so widen::convert reduces to pure
    // lowering + asserts. If one of these branches is reached at codegen, a
    // classify gate is missing — assert rather than emit bad IR.
    (void)diag; (void)file_id; (void)tok;
    auto narrow = [&]() -> std::string {
        assert(false && "widen::convert: narrowing reached codegen "
                        "(classify checkValueWiden should have rejected)");
        return src_val;
    };
    auto convertErr = [&](char const* tail) -> std::string {
        (void)tail;
        assert(false && "widen::convert: cross-family/sign-change reached codegen "
                        "(classify checkValueWiden should have rejected)");
        return src_val;
    };
    auto convertErrPlain = [&]() -> std::string {
        assert(false && "widen::convert: cross-family reached codegen "
                        "(classify checkValueWiden should have rejected)");
        return src_val;
    };

    if (src_tk.cat == Category::kBool) {
        if (dest_tk.cat == Category::kSignedInt || dest_tk.cat == Category::kUnsignedInt) {
            return emitZext("i1", llvmIntType(dest_tk.bits));
        }
        // bool → float is cross-family: no silent mix.
        return convertErrPlain();
    }

    if (src_tk.cat == Category::kSignedInt && dest_tk.cat == Category::kSignedInt) {
        if (dest_tk.bits > src_tk.bits)
            return emitSext(llvmIntType(src_tk.bits), llvmIntType(dest_tk.bits));
        return narrow();
    }

    if (src_tk.cat == Category::kUnsignedInt && dest_tk.cat == Category::kUnsignedInt) {
        if (dest_tk.bits > src_tk.bits)
            return emitZext(llvmIntType(src_tk.bits), llvmIntType(dest_tk.bits));
        return narrow();
    }

    if (src_tk.cat == Category::kUnsignedInt && dest_tk.cat == Category::kSignedInt) {
        if (dest_tk.bits > src_tk.bits)
            return emitZext(llvmIntType(src_tk.bits), llvmIntType(dest_tk.bits));
        return convertErr("unsigned to same-width signed");
    }

    if (src_tk.cat == Category::kSignedInt && dest_tk.cat == Category::kUnsignedInt) {
        return convertErr("signed \xe2\x86\x92 unsigned");
    }

    if (src_tk.cat == Category::kFloat && dest_tk.cat == Category::kFloat) {
        if (dest_tk.bits > src_tk.bits)
            return emitFpext(llvmFloatType(src_tk.bits), llvmFloatType(dest_tk.bits));
        return narrow();
    }

    // INTEGER → FLOAT: the arithmetic convenience (widen.sl rule 1a — the
    // classify binary/aug arms admit + - * / % mixes and hand the operand
    // here typed for the float side). signed -> sitofp; unsigned -> uitofp.
    if (dest_tk.cat == Category::kFloat
        && (src_tk.cat == Category::kSignedInt
            || src_tk.cat == Category::kUnsignedInt)) {
        std::string tmp = newWidenTmp();
        char const* opc =
            (src_tk.cat == Category::kSignedInt) ? "sitofp" : "uitofp";
        out << "  " << tmp << " = " << opc << " " << llvmIntType(src_tk.bits)
            << " " << src_val << " to " << llvmFloatType(dest_tk.bits) << "\n";
        return tmp;
    }

    // float → int-class stays cross-family: no silent mix.
    return convertErrPlain();
}

std::string convertExplicit(std::string const& src_val,
                            TypeRef src, TypeRef dest,
                            std::ostream& out) {
    TypeRef src_ref = deepStrip(src), dest_ref = deepStrip(dest);
    if (src_ref == dest_ref) return src_val;

    auto isPtrish = [](TypeRef r) {
        Type::Form f = form(r);
        return f == Type::Form::kPointer || f == Type::Form::kIterator
            || f == Type::Form::kAnyptr;
    };
    TypeKind src_tk, dest_tk;
    bool dest_num = classify(dest_ref, dest_tk);
    assert(dest_num && "convertExplicit: non-value destination reached codegen");

    // Pointer source — only `intptr` (ptrtoint) or `bool` (non-null test); both
    // gated by classify, so anything else is a missed gate.
    if (isPtrish(src_ref)) {
        std::string tmp = newWidenTmp();
        if (deepStrip(dest_ref) == intern("intptr")) {
            out << "  " << tmp << " = ptrtoint ptr " << src_val << " to i64\n";
        } else if (dest_tk.cat == Category::kBool) {
            out << "  " << tmp << " = icmp ne ptr " << src_val << ", null\n";
        } else {
            assert(false && "convertExplicit: pointer source to non-bool/intptr");
            return src_val;
        }
        return tmp;
    }

    bool src_num = classify(src_ref, src_tk);
    assert(src_num && "convertExplicit: non-value source reached codegen");
    if (src_tk.cat == dest_tk.cat && src_tk.bits == dest_tk.bits) return src_val;

    // Destination bool — a nonzero test (NOT a truncation).
    if (dest_tk.cat == Category::kBool) {
        std::string tmp = newWidenTmp();
        if (src_tk.cat == Category::kFloat) {
            out << "  " << tmp << " = fcmp une " << llvmFloatType(src_tk.bits)
                << " " << src_val << ", 0.0\n";
        } else {
            out << "  " << tmp << " = icmp ne " << llvmIntType(src_tk.bits)
                << " " << src_val << ", 0\n";
        }
        return tmp;
    }

    // Destination float.
    if (dest_tk.cat == Category::kFloat) {
        std::string dll = llvmFloatType(dest_tk.bits);
        std::string tmp = newWidenTmp();
        if (src_tk.cat == Category::kFloat) {
            char const* opc = (dest_tk.bits > src_tk.bits) ? "fpext" : "fptrunc";
            out << "  " << tmp << " = " << opc << " " << llvmFloatType(src_tk.bits)
                << " " << src_val << " to " << dll << "\n";
        } else {
            // bool / unsigned / char -> uitofp; signed -> sitofp.
            char const* opc = (src_tk.cat == Category::kSignedInt) ? "sitofp" : "uitofp";
            out << "  " << tmp << " = " << opc << " " << llvmIntType(src_tk.bits)
                << " " << src_val << " to " << dll << "\n";
        }
        return tmp;
    }

    // Destination integer (signed / unsigned / char).
    std::string dll = llvmIntType(dest_tk.bits);
    std::string tmp = newWidenTmp();
    if (src_tk.cat == Category::kFloat) {
        char const* opc = (dest_tk.cat == Category::kSignedInt) ? "fptosi" : "fptoui";
        out << "  " << tmp << " = " << opc << " " << llvmFloatType(src_tk.bits)
            << " " << src_val << " to " << dll << "\n";
        return tmp;
    }
    std::string sll = llvmIntType(src_tk.bits);
    if (dest_tk.bits == src_tk.bits) return src_val;   // same width: sign reinterpret is free
    if (dest_tk.bits > src_tk.bits) {
        // Extend by SOURCE signedness (sext signed; zext unsigned / char / bool).
        char const* opc = (src_tk.cat == Category::kSignedInt) ? "sext" : "zext";
        out << "  " << tmp << " = " << opc << " " << sll << " " << src_val
            << " to " << dll << "\n";
    } else {
        out << "  " << tmp << " = trunc " << sll << " " << src_val
            << " to " << dll << "\n";
    }
    return tmp;
}

bool checkIntLiteralFits(std::string const& literal_text, TypeRef dest,
                         int file_id, int tok, diagnostic::Sink& diag) {
    if (dest == kNoType) return true;
    TypeKind tk;
    std::string dest_s = spell(dest);
    if (!classify(dest, tk)) {            // classify(TypeRef) sees through kAlias
        reportIntFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    return checkIntFitsCore(literal_text, tk, dest_s, file_id, tok, diag);
}

bool checkFloatLiteralFits(std::string const& literal_text, TypeRef dest,
                           int file_id, int tok, diagnostic::Sink& diag) {
    if (dest == kNoType) return true;
    TypeKind tk;
    std::string dest_s = spell(dest);
    if (!classify(dest, tk)) {
        reportFloatFit(diag, literal_text, dest_s, file_id, tok);
        return false;
    }
    return checkFloatFitsCore(literal_text, tk, dest_s, file_id, tok, diag);
}

std::string convert(std::string const& src_val,
                    TypeRef src, TypeRef dest,
                    int file_id, int tok,
                    std::ostream& out,
                    diagnostic::Sink& diag) {
    // Strip aliases to the underlying so the string convert's classify works (an
    // alias widening must still emit its sext/zext/fpext). The string convert is
    // codegen-only — classify already validated, so message-spelling is moot here.
    std::string s = (src == kNoType) ? std::string() : spell(strip(src));
    std::string d = (dest == kNoType) ? std::string() : spell(strip(dest));
    return convert(src_val, s, d, file_id, tok, out, diag);
}

// Common type as TYPE-REFS (the primary). Operands are stripped (alias-transparent).
// The result is the preferred HANDLE for the common (cat, bits): the no-width handle
// when either operand contributed one, else the explicit-width handle — `spellCommon`
// picks the canonical name, which is then interned to a handle. No spelling crosses
// the call boundary.
bool commonType(TypeRef t1, TypeRef t2, TypeRef& out) {
    t1 = strip(t1);
    t2 = strip(t2);
    if (t1 == t2) { out = t1; return true; }
    TypeKind k1, k2;
    if (!classify(t1, k1) || !classify(t2, k2)) return false;

    Category cat;
    int bits;
    // char + char returned at the t1==t2 handle check above (char is ONE
    // primitive). A char MIXED with an integer participates as an 8-bit
    // unsigned OPERAND, and the result is the integer family type — never
    // char (canon: char widens to integer types; nothing widens to char).
    if (k1.cat == Category::kChar) k1.cat = Category::kUnsignedInt;
    if (k2.cat == Category::kChar) k2.cat = Category::kUnsignedInt;
    if (k1.cat == k2.cat && k1.bits == k2.bits) {
        cat = k1.cat;
        bits = k1.bits;
    } else {
        bool int1 = k1.cat == Category::kBool || k1.cat == Category::kSignedInt
                 || k1.cat == Category::kUnsignedInt;
        bool int2 = k2.cat == Category::kBool || k2.cat == Category::kSignedInt
                 || k2.cat == Category::kUnsignedInt;
        if (int1 && int2) {
            // bool classifies as kBool (1-bit, unsigned-like); s1/s2 false for it.
            bool s1 = (k1.cat == Category::kSignedInt);
            bool s2 = (k2.cat == Category::kSignedInt);
            if (s1 == s2) {
                cat = s1 ? Category::kSignedInt : Category::kUnsignedInt;
                bits = std::max(k1.bits, k2.bits);
            } else {
                int signed_bits   = s1 ? k1.bits : k2.bits;
                int unsigned_bits = s1 ? k2.bits : k1.bits;
                bits = std::max(signed_bits, unsigned_bits + 1);
                if (bits > 64) return false;
                cat = Category::kSignedInt;
            }
        } else if (k1.cat == Category::kFloat && k2.cat == Category::kFloat) {
            cat = Category::kFloat;
            bits = std::max(k1.bits, k2.bits);
        } else {
            return false;   // int-class and float never silently mix.
        }
    }
    out = intern(spellCommon(cat, bits, spell(t1), spell(t2)));
    return true;
}

// Structured: a type is "known" if its leaf is a built-in primitive or void.
// A reference/iterator/array is known iff its pointee/element is; a named slid
// type and the internal anyptr are not (matches the pre-migration predicate).
bool isKnownType(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kPrimitive: return true;
        case Type::Form::kVoid:      return true;
        case Type::Form::kAnyptr:    return false;
        case Type::Form::kSlid:      return false;
        case Type::Form::kPointer:   return isKnownType(t.pointee);
        case Type::Form::kIterator:  return isKnownType(t.pointee);
        case Type::Form::kArray:     return isKnownType(t.elem);
        case Type::Form::kAlias:     return isKnownType(t.underlying);  // see through
        case Type::Form::kConst:     return isKnownType(t.underlying);  // see through
        case Type::Form::kTuple: {
            for (TypeRef slot : t.slots) if (!isKnownType(slot)) return false;
            return true;
        }
        case Type::Form::kFunction: {
            if (!isKnownType(t.elem)) return false;
            for (TypeRef slot : t.slots) if (!isKnownType(slot)) return false;
            return true;
        }
        case Type::Form::kNone:      return false;   // no type
        case Type::Form::kTmplUse:   return false;   // unresolved use
    }
    return false;
}

bool hasInPlaceClass(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kSlid:      return true;
        case Type::Form::kArray:     return hasInPlaceClass(t.elem);
        case Type::Form::kAlias:     return hasInPlaceClass(t.underlying);  // see through
        case Type::Form::kConst:     return hasInPlaceClass(t.underlying);  // see through
        case Type::Form::kTuple: {
            for (TypeRef slot : t.slots) if (hasInPlaceClass(slot)) return true;
            return false;
        }
        case Type::Form::kPrimitive:               // no class to construct
        case Type::Form::kVoid:
        case Type::Form::kAnyptr:
        case Type::Form::kPointer:                 // a reference leaf may be null
        case Type::Form::kIterator:
        case Type::Form::kFunction:                // code, not storage
        case Type::Form::kNone:
        case Type::Form::kTmplUse:                 // unresolved use
            return false;
    }
    return false;
}

bool isKnownType(std::string const& t) {
    return isKnownType(intern(t));
}

// Structured: a pointer / iterator / anyptr is 8; a fixed array is the product
// of its dims times the element size (-1 if the element is unsized); a primitive
// Natural byte alignment, matching LLVM's default (non-packed) struct layout so that
// typeByteSize's tuple layout agrees with the emitted `{...}` struct. -1 = no static
// alignment (void / slid / none, or a tuple containing one).
static long long typeByteAlign(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kPointer:
        case Type::Form::kIterator:
        case Type::Form::kAnyptr:
            return 8;
        case Type::Form::kPrimitive: {
            long long b = (t.bits + 7) / 8;   // i1/i8 -> 1, i32 -> 4, i64 -> 8
            return b < 1 ? 1 : b;
        }
        case Type::Form::kArray:
            return typeByteAlign(t.elem);
        case Type::Form::kTuple: {
            long long a = 1;
            for (TypeRef f : t.slots) {
                long long fa = typeByteAlign(f);
                if (fa < 0) return -1;
                if (fa > a) a = fa;
            }
            return a;
        }
        case Type::Form::kAlias:
        case Type::Form::kConst:
            return typeByteAlign(t.underlying);   // see through
        case Type::Form::kVoid:
        case Type::Form::kSlid:
        case Type::Form::kFunction:
        case Type::Form::kNone:
        case Type::Form::kTmplUse:
            return -1;
    }
    return -1;
}

// rounds its bit width up to whole bytes (bool -> 1); void / slid are not statically
// sized (-1). A TUPLE is sized by laying its slots out with natural alignment/padding
// (LLVM default struct layout) — so it IS statically sized, unless a slot is not.
long long typeByteSize(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kPointer:
        case Type::Form::kIterator:
        case Type::Form::kAnyptr:
            return 8;
        case Type::Form::kPrimitive:
            return (t.bits + 7) / 8;
        case Type::Form::kArray: {
            long long elem = typeByteSize(t.elem);
            if (elem < 0) return -1;
            long long total = elem;
            for (int d : t.dims) total *= d;
            return total;
        }
        case Type::Form::kTuple: {
            long long off = 0, align = 1;
            for (TypeRef f : t.slots) {
                long long fs = typeByteSize(f);
                long long fa = typeByteAlign(f);
                if (fs < 0 || fa < 0) return -1;
                off = (off + fa - 1) / fa * fa;   // pad up to the field's alignment
                off += fs;
                if (fa > align) align = fa;
            }
            return (off + align - 1) / align * align;   // pad to the struct alignment
        }
        case Type::Form::kAlias:
            return typeByteSize(t.underlying);   // see through
        case Type::Form::kConst:
            return typeByteSize(t.underlying);   // see through
        case Type::Form::kVoid:
        case Type::Form::kSlid:
        case Type::Form::kFunction:
        case Type::Form::kNone:
        case Type::Form::kTmplUse:
            return -1;
    }
    return -1;
}

long long typeByteSize(std::string const& t) {
    return typeByteSize(intern(t));
}

// ---------------------------------------------------------------------------
// Structured-type arena (Stage 0). A process-lifetime interned table; matches
// the existing function-local-static pattern (nextTmpId). One TU per process,
// so type identity is process-stable.
// ---------------------------------------------------------------------------

namespace {

struct Arena {
    // deque, NOT vector: get(TypeRef) returns a Type const& into this container,
    // and interning (push_back) must not invalidate outstanding references. A
    // deque never relocates existing elements on push_back; a vector reallocs.
    // TypeRef is an integer index, so operator[] indexing is unchanged.
    std::deque<Type> types;
    std::unordered_map<std::string, TypeRef> by_struct;     // STRUCTURAL dedup (primary)
    std::unordered_map<std::string, TypeRef> by_spelling;   // intern(spelling) parse memo
};

Arena& arena() {
    static Arena a;
    return a;
}

// A type's STRUCTURAL identity — form + child handles (which are themselves
// canonical). This is the primary dedup key: it distinguishes a kAlias-leaf
// composite from a kSlid-leaf one (same spelling, different structure), which a
// spelling key cannot. Child refs are already interned, so equal structure ->
// equal key -> one handle.
std::string structKey(Type const& t) {
    using F = Type::Form;
    switch (t.form) {
        case F::kNone:      return "N";
        case F::kVoid:      return "V";
        case F::kAnyptr:    return "A";
        case F::kPrimitive: return "P" + t.name;
        // A class is identified by name AND def_id (scope disambiguator). def_id
        // < 0 (file-scope) adds nothing, so file-scope keys stay "S"+name exactly
        // as before; a LOCAL class's defining-frame id splits same-named classes.
        // The template TYPE-PARAMETER marker (kTmplParamDefId) must stay distinct
        // from a plain same-named kSlid or the marker mint would return that handle.
        case F::kSlid:      return "S" + t.name
                                + (t.def_id == kTmplParamDefId ? "#tp"
                                   : t.def_id < 0 ? ""
                                   : "#" + std::to_string(t.def_id));
        // A FLAVOR LABEL keys the flavor alone: every spelling shares one handle.
        case F::kAlias:     return t.flavor_label ? "F" + std::to_string(t.underlying)
                                 : "L" + t.name + "=" + std::to_string(t.underlying);
        case F::kTmplUse: {
            std::string k = "U" + t.name + "<";
            for (TypeRef s : t.slots) k += std::to_string(s) + ",";
            return k + ">";
        }
        case F::kConst:     return "C" + std::to_string(t.underlying);
        case F::kPointer:   return "p" + std::to_string(t.pointee);
        case F::kIterator:  return "i" + std::to_string(t.pointee);
        case F::kArray: {
            std::string k = "a" + std::to_string(t.elem);
            for (int d : t.dims) k += "," + std::to_string(d);
            return k;
        }
        case F::kTuple: {
            std::string k = "t";
            for (TypeRef s : t.slots) k += std::to_string(s) + ",";
            return k;
        }
        case F::kFunction: {
            std::string k = "f" + std::to_string(t.elem) + "(";
            for (std::size_t i = 0; i < t.slots.size(); i++) {
                k += std::to_string(t.slots[i]);
                if (i < t.dims.size() && t.dims[i]) k += "m";
                k += ",";
            }
            return k + ")";
        }
    }
    return "";
}

TypeRef internStruct(Type&& t);

// Build + intern a function signature from already-munged params (no munge here).
TypeRef internFunctionRaw(TypeRef ret, std::vector<TypeRef> const& params,
                          std::vector<int> const& flags) {
    Type t;
    t.form = Type::Form::kFunction;
    t.elem = ret;
    t.slots = params;
    t.dims = flags;
    bool any = false;
    for (int f : t.dims) any = any || f != 0;
    if (!any) t.dims.clear();   // the canonical (resolved) form carries no flags
    return internStruct(std::move(t));
}

// The index of the `(` matching a spelling's FINAL `)`, or npos. A function
// signature spelling `R(P...)` has a non-empty return prefix before it; a tuple
// spelling `(T, U)` matches at 0.
std::size_t finalParenOpen(std::string const& s) {
    if (s.empty() || s.back() != ')') return std::string::npos;
    int depth = 0;
    for (std::size_t i = s.size(); i-- > 0; ) {
        if (s[i] == ')') depth++;
        else if (s[i] == '(') {
            if (--depth == 0) return i;
        }
    }
    return std::string::npos;
}

// Split a parameter-list interior on top-level commas (parens / angles shield).
std::vector<std::string> splitTopLevel(std::string const& inner) {
    std::vector<std::string> out;
    if (inner.empty()) return out;
    int depth = 0;
    std::size_t start = 0;
    auto push = [&](std::size_t b, std::size_t e) {
        while (b < e && inner[b] == ' ') b++;
        out.push_back(inner.substr(b, e - b));
    };
    for (std::size_t i = 0; i < inner.size(); i++) {
        char c = inner[i];
        if (c == '(' || c == '<') depth++;
        else if (c == ')' || c == '>') depth--;
        else if (c == ',' && depth == 0) { push(start, i); start = i + 1; }
    }
    push(start, inner.size());
    return out;
}

// Intern a fully-built Type by its structure. The one mint point for the arena.
TypeRef internStruct(Type&& t) {
    Arena& a = arena();
    std::string key = structKey(t);
    auto it = a.by_struct.find(key);
    if (it != a.by_struct.end()) return it->second;
    TypeRef ref = static_cast<TypeRef>(a.types.size());
    a.types.push_back(std::move(t));
    a.by_struct.emplace(key, ref);
    return ref;
}

// If `s` ends with one or more contiguous `[digits]` groups, set `base` to the
// prefix before the run and `dims` to the dim values in source order; else false.
bool splitArraySuffix(std::string const& s, std::string& base, std::vector<int>& dims) {
    std::size_t end = s.size();
    std::vector<int> rev;
    while (end >= 3 && s[end - 1] == ']') {
        std::size_t lb = s.rfind('[', end - 1);
        if (lb == std::string::npos || lb + 1 >= end - 1) break;   // empty -> not `[N]`
        bool digits = true;
        for (std::size_t i = lb + 1; i < end - 1; i++) {
            if (s[i] < '0' || s[i] > '9') { digits = false; break; }
        }
        if (!digits) break;
        rev.push_back(std::atoi(s.substr(lb + 1, end - 1 - (lb + 1)).c_str()));
        end = lb;
    }
    if (rev.empty()) return false;
    base = s.substr(0, end);
    dims.assign(rev.rbegin(), rev.rend());
    return true;
}

// Split the interior of a tuple spelling on top-level (paren-depth-0) commas,
// interning each slot. spell() emits ", " between slots, so a leading space is
// trimmed. Nested tuples raise the depth so their inner commas don't split, and
// a template-alias use's angle group (`Pair2<int, float>`) likewise shields its
// commas ('<'/'>' appear in a type spelling only as that group).
std::vector<TypeRef> internTupleSlots(std::string const& inner) {
    std::vector<TypeRef> slots;
    if (inner.empty()) return slots;
    auto push = [&](std::size_t b, std::size_t e) {
        while (b < e && inner[b] == ' ') b++;
        slots.push_back(intern(inner.substr(b, e - b)));
    };
    int depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < inner.size(); i++) {
        char c = inner[i];
        if (c == '(' || c == '<') depth++;
        else if (c == ')' || c == '>') depth--;
        else if (c == ',' && depth == 0) { push(start, i); start = i + 1; }
    }
    push(start, inner.size());
    return slots;
}

// A template-alias USE spelling: `Name<args>` (possibly qualified `Ns:Name<...>`)
// with the trailing `>` closing a depth-0 `<`. Suffixed forms (`Ref<int>^`) were
// already peeled by intern's right-to-left decomposition, so a candidate ENDS
// with the closer. Sets name + the arg spellings' interior on success.
bool splitTmplUse(std::string const& s, std::string& name, std::string& inner) {
    if (s.empty() || s.back() != '>') return false;
    int depth = 0;
    for (std::size_t i = s.size(); i-- > 0; ) {
        char c = s[i];
        if (c == '>' || c == ')') depth++;
        else if (c == '(') depth--;
        else if (c == '<') {
            depth--;
            if (depth == 0) {
                if (i == 0) return false;                 // no name
                name = s.substr(0, i);
                inner = s.substr(i + 1, s.size() - i - 2);
                return true;
            }
        }
    }
    return false;
}

}  // namespace

TypeRef intern(std::string const& s) {
    Arena& a = arena();
    auto it = a.by_spelling.find(s);
    if (it != a.by_spelling.end()) return it->second;

    // A leading `const ` qualifier binds LOOSEST, so it is the OUTERMOST wrapper —
    // peel it FIRST, before any suffix stripping, so `const T^` interns to
    // const(pointer(T)) (deep), not pointer(const(T)). The shallow form `(const T)^`
    // keeps the const INSIDE the parens, so the `^` suffix below strips first and
    // intern("(const T)") collapses the 1-tuple to const(T) — giving pointer(const(T)).
    if (s.compare(0, 6, "const ") == 0) {
        TypeRef u = intern(s.substr(6));
        TypeRef ref = internConst(u);
        a.by_spelling.emplace(s, ref);
        return ref;
    }

    // Decompose from the RIGHT (the outermost / last-applied suffix), mirroring
    // isKnownType's strip order: iterator `[]`, reference `^`, array `[N]...`.
    // Children intern (and structurally dedup) recursively; the built Type is then
    // structurally interned, so intern("<x>^") and internPointer(x) share a handle.
    Type t;
    std::string array_base;
    std::vector<int> array_dims;
    std::size_t fn_open = finalParenOpen(s);
    if (fn_open != std::string::npos && fn_open > 0) {
        // A FUNCTION SIGNATURE `R(P0, P1)`: the final paren group has a return-type
        // prefix (a tuple's group starts the spelling). A param may lead with
        // `mutable` (opting out of the munge, as on a definition's param).
        TypeRef ret = intern(s.substr(0, fn_open));
        std::vector<TypeRef> params;
        std::vector<bool> mutables;
        for (std::string p : splitTopLevel(s.substr(fn_open + 1,
                                                    s.size() - fn_open - 2))) {
            bool m = p.compare(0, 8, "mutable ") == 0;
            if (m) p = p.substr(8);
            params.push_back(intern(p));
            mutables.push_back(m);
        }
        TypeRef ref = internFunction(ret, params, mutables);
        a.by_spelling.emplace(s, ref);
        return ref;
    }
    if (s.size() >= 2 && s.compare(s.size() - 2, 2, "[]") == 0) {
        t.form = Type::Form::kIterator;
        t.pointee = intern(s.substr(0, s.size() - 2));
    } else if (!s.empty() && s.back() == '^') {
        t.form = Type::Form::kPointer;
        t.pointee = intern(s.substr(0, s.size() - 1));
    } else if (splitArraySuffix(s, array_base, array_dims)) {
        t.form = Type::Form::kArray;
        t.elem = intern(array_base);
        t.dims = std::move(array_dims);
    } else if (s.size() >= 2 && s.front() == '(' && s.back() == ')') {
        std::vector<TypeRef> slots = internTupleSlots(s.substr(1, s.size() - 2));
        if (slots.size() == 1) {                   // size-1 tuple == scalar
            a.by_spelling.emplace(s, slots[0]);
            return slots[0];
        }
        t.form = Type::Form::kTuple;
        t.slots = std::move(slots);
    } else if (s == "void") {
        t.form = Type::Form::kVoid;
    } else if (s == "anyptr") {
        t.form = Type::Form::kAnyptr;
    } else {
        TypeKind k;
        std::string use_name, use_inner;
        if (classify(s, k)) {
            t.form = Type::Form::kPrimitive;
            t.cat = k.cat;
            t.bits = k.bits;
            t.name = s;
        } else if (splitTmplUse(s, use_name, use_inner)) {
            // A template-alias USE `Name<args>` — args intern like tuple slots
            // (top-level commas; parens/angles shield). resolve expands it.
            t.form = Type::Form::kTmplUse;
            t.name = use_name;
            t.slots = internTupleSlots(use_inner);
        } else {
            t.form = Type::Form::kSlid;   // a named slid/class type
            t.name = s;
        }
    }

    TypeRef ref = internStruct(std::move(t));
    a.by_spelling.emplace(s, ref);
    return ref;
}

TypeRef internPointer(TypeRef pointee) {
    Type t;
    t.form = Type::Form::kPointer;
    t.pointee = pointee;
    return internStruct(std::move(t));
}

TypeRef internIterator(TypeRef pointee) {
    Type t;
    t.form = Type::Form::kIterator;
    t.pointee = pointee;
    return internStruct(std::move(t));
}

TypeRef internArray(TypeRef elem, std::vector<int> const& dims) {
    Type t;
    t.form = Type::Form::kArray;
    t.elem = elem;
    t.dims = dims;
    return internStruct(std::move(t));
}

TypeRef internAlias(std::string const& name, TypeRef underlying) {
    Type t;
    t.form = Type::Form::kAlias;
    t.name = name;
    t.underlying = underlying;
    return internStruct(std::move(t));
}

TypeRef internFlavorLabel(std::string const& label, TypeRef flavor) {
    Type t;
    t.form = Type::Form::kAlias;
    t.name = label;
    t.underlying = flavor;
    t.flavor_label = true;
    return internStruct(std::move(t));
}

TypeRef rebuildAlias(TypeRef orig, TypeRef underlying) {
    Type const& t = get(orig);
    std::string n = t.name;
    return t.flavor_label ? internFlavorLabel(n, underlying) : internAlias(n, underlying);
}

TypeRef internConst(TypeRef underlying) {
    if (underlying == kNoType) return kNoType;
    if (get(underlying).form == Type::Form::kConst) return underlying;  // const const T == const T
    Type t;
    t.form = Type::Form::kConst;
    t.underlying = underlying;
    return internStruct(std::move(t));
}

TypeRef mungeParam(TypeRef param, bool is_mutable) {
    if (param == kNoType) return param;
    TypeRef st = strip(param);
    Type::Form f = form(st);
    bool already_const = form(param) == Type::Form::kConst;
    if (f == Type::Form::kArray) {
        TypeRef arr = param;
        if (!is_mutable && !already_const) arr = deepConst(arr);
        return internPointer(arr);
    }
    if ((f == Type::Form::kPointer || f == Type::Form::kIterator)
        && !is_mutable && !already_const) {
        TypeRef pointee = get(st).pointee;
        if (form(strip(pointee)) == Type::Form::kFunction) return param;
        TypeRef cp = internConst(deepConst(pointee));
        return f == Type::Form::kPointer ? internPointer(cp) : internIterator(cp);
    }
    return param;
}

TypeRef internFunction(TypeRef ret, std::vector<TypeRef> const& params,
                       std::vector<bool> const& mutables) {
    std::vector<TypeRef> munged;
    std::vector<int> flags;
    for (std::size_t i = 0; i < params.size(); i++) {
        bool m = i < mutables.size() && mutables[i];
        Type::Form f = form(strip(params[i]));
        // A leaf that is not resolved yet (an alias / class NAME) cannot be munged
        // now: keep the param and its `mutable` flag for resolve's re-intern.
        if (f == Type::Form::kSlid || f == Type::Form::kTmplUse) {
            munged.push_back(params[i]);
            flags.push_back(m ? 1 : 0);
            continue;
        }
        munged.push_back(mungeParam(params[i], m));
        flags.push_back(0);
    }
    return internFunctionRaw(ret, munged, flags);
}

TypeRef rebuildFunction(TypeRef fn, TypeRef ret, std::vector<TypeRef> const& params) {
    std::vector<TypeRef> old = get(fn).slots;
    std::vector<int> flags = get(fn).dims;
    std::vector<TypeRef> out;
    std::vector<int> out_flags;
    for (std::size_t i = 0; i < params.size(); i++) {
        bool was_leaf = i < old.size()
            && (form(strip(old[i])) == Type::Form::kSlid
                || form(strip(old[i])) == Type::Form::kTmplUse);
        bool m = i < flags.size() && flags[i];
        Type::Form f = form(strip(params[i]));
        if (was_leaf && f != Type::Form::kSlid && f != Type::Form::kTmplUse) {
            out.push_back(mungeParam(params[i], m));   // resolved just now
            out_flags.push_back(0);
        } else {
            out.push_back(params[i]);
            out_flags.push_back(was_leaf && m ? 1 : 0);
        }
    }
    return internFunctionRaw(ret, out, out_flags);
}

bool isFunctionPointer(TypeRef t) {
    TypeRef s = strip(t);
    if (form(s) != Type::Form::kPointer) return false;
    return form(strip(get(s).pointee)) == Type::Form::kFunction;
}

// A named class/slid type, carrying its field-slot types (the named-tuple half
// of "a class is a namespace + a named tuple"). A kSlid is interned by name
// alone (structKey == "S" + name), so there is exactly one handle per class
// name; resolve calls this once the field list is resolved to ATTACH the slot
// types to that unique handle. Every prior reference (grammar spellings, a
// `Class^` pointee) shares the handle, so they all gain the layout without a
// rewrite, and codegen (which has no symbol table) reads the layout off the
// type. Idempotent: re-attaching the same slots is a no-op.
TypeRef internSlid(std::string const& name, std::vector<TypeRef> const& slots,
                   int def_id) {
    Type t;
    t.form = Type::Form::kSlid;
    t.name = name;
    t.def_id = def_id;
    TypeRef ref = internStruct(std::move(t));
    arena().types[ref].slots = slots;
    return ref;
}

void setSlidLifecycle(TypeRef ref, bool has_ctor, bool has_dtor) {
    arena().types[ref].has_ctor = has_ctor;
    arena().types[ref].has_dtor = has_dtor;
    arena().types[ref].needs_ctor = has_ctor;   // seed; fixpoint widens
    arena().types[ref].needs_dtor = has_dtor;
}

void setSlidNeeds(TypeRef ref, bool needs_ctor, bool needs_dtor) {
    arena().types[ref].needs_ctor = needs_ctor;
    arena().types[ref].needs_dtor = needs_dtor;
}

void setSlidLinkage(TypeRef ref, Type::Linkage linkage) {
    arena().types[ref].linkage = linkage;
}

Type::Linkage slidLinkage(TypeRef ref) {
    return get(ref).linkage;
}

void setSlidOpaque(TypeRef ref, bool opaque) {
    arena().types[ref].opaque = opaque;
}

bool slidOpaque(TypeRef ref) {
    return get(ref).opaque;
}

bool sizeIsDynamic(TypeRef ref) {
    Type const& t = get(strip(ref));
    if (t.form == Type::Form::kSlid) {
        // An opaque class is the dynamic LEAF — true in every TU, never
        // recursed into (its slot list is per-TU: an importer sees only the
        // public prefix, so the walk may ride only the universal flag).
        if (t.opaque) return true;
        for (TypeRef slot : t.slots) if (sizeIsDynamic(slot)) return true;
        return false;
    }
    if (t.form == Type::Form::kArray) return sizeIsDynamic(t.elem);
    if (t.form == Type::Form::kTuple) {
        for (TypeRef slot : t.slots) if (sizeIsDynamic(slot)) return true;
        return false;
    }
    return false;   // primitives, pointers/iterators (break the walk), void…
}

bool slidComputedLayout(TypeRef ref) {
    TypeRef s = strip(ref);
    if (form(s) != Type::Form::kSlid || get(s).opaque) return false;
    return sizeIsDynamic(s);
}

// The slot-walk core shared by staticByteSize (numeric) and the convention layout
// below. A class lowers to the same literal struct as a tuple (an EMPTY class is
// the 1-byte `{ i8 }`), so one natural-alignment walk serves both forms.
long long staticByteAlign(TypeRef ref) {
    TypeRef s = strip(ref);
    Type const& t = get(s);
    if (t.form == Type::Form::kSlid || t.form == Type::Form::kTuple) {
        if (t.form == Type::Form::kSlid) {
            if (sizeIsDynamic(s)) return -1;
            if (t.slots.empty()) return 1;             // empty class = { i8 }
        }
        long long a = 1;
        for (TypeRef f : t.slots) {
            long long fa = staticByteAlign(f);
            if (fa < 0) return -1;
            if (fa > a) a = fa;
        }
        return a;
    }
    // Arrays recurse HERE (typeByteAlign's array arm bottoms out in
    // typeByteAlign for a class element, which answers -1); every other form is
    // typeByteAlign's answer.
    if (t.form == Type::Form::kArray) return staticByteAlign(t.elem);
    return typeByteAlign(s);
}

long long staticByteSize(TypeRef ref) {
    TypeRef s = strip(ref);
    Type const& t = get(s);
    if (t.form == Type::Form::kSlid || t.form == Type::Form::kTuple) {
        if (t.form == Type::Form::kSlid) {
            if (sizeIsDynamic(s)) return -1;
            if (t.slots.empty()) return 1;             // empty class = { i8 }
        }
        long long off = 0, align = 1;
        for (TypeRef f : t.slots) {
            long long fs = staticByteSize(f);
            long long fa = staticByteAlign(f);
            if (fs < 0 || fa < 0) return -1;
            off = (off + fa - 1) / fa * fa;
            off += fs;
            if (fa > align) align = fa;
        }
        return (off + align - 1) / align * align;
    }
    if (t.form == Type::Form::kArray) {
        long long elem = staticByteSize(t.elem);
        if (elem < 0) return -1;
        long long total = elem;
        for (int d : t.dims) total *= d;
        return total;
    }
    return typeByteSize(s);
}

namespace {

// Round a LayoutExpr's CONSTANT part up to `a`. Every symbolic term is a multiple
// of kOpaqueAlign, so for a ≤ kOpaqueAlign this rounds the whole value.
void roundCst(LayoutExpr& e, long long a) {
    e.cst = (e.cst + a - 1) / a * a;
}

void addTerm(LayoutExpr& e, TypeRef leaf, long long mult) {
    for (auto& t : e.terms)
        if (t.first == leaf) { t.second += mult; return; }
    e.terms.push_back({leaf, mult});
}

void addExpr(LayoutExpr& e, LayoutExpr const& o, long long mult) {
    e.cst += o.cst * mult;
    for (auto const& t : o.terms) addTerm(e, t.first, t.second * mult);
}

}  // namespace

LayoutExpr layoutSizeExpr(TypeRef ref, bool round16) {
    TypeRef s = strip(ref);
    Type const& t = get(s);
    LayoutExpr e;
    if (!sizeIsDynamic(s)) {
        e.cst = staticByteSize(s);
        assert(e.cst >= 0 && "layoutSizeExpr: static type with no size");
        if (round16) roundCst(e, kOpaqueAlign);
        return e;
    }
    if (t.form == Type::Form::kSlid && t.opaque) {
        // The dynamic LEAF: the completer's exported rounded size. The TRUE size
        // is unknowable here, so the convention only ever deals in the rounded
        // one — every position it feeds is kOpaqueAlign-aligned anyway.
        addTerm(e, s, 1);
        return e;
    }
    if (t.form == Type::Form::kSlid || t.form == Type::Form::kTuple)
        return layoutOwnSizeExpr(s);
    if (t.form == Type::Form::kArray) {
        std::vector<int> dims = t.dims;
        TypeRef elem_t = t.elem;
        LayoutExpr elem = layoutSizeExpr(elem_t, /*round16=*/true);
        long long n = 1;
        for (int d : dims) n *= d;
        addExpr(e, elem, n);
        return e;
    }
    assert(false && "layoutSizeExpr: dynamic non-aggregate");
    return e;
}

LayoutExpr layoutOwnSizeExpr(TypeRef ref) {
    TypeRef s = strip(ref);
    LayoutExpr e;
    // A computed class lays out its slots exactly like a tuple.
    std::vector<TypeRef> slots = get(s).slots;   // copy: recursion is arena-safe
    for (TypeRef f : slots) {
        LayoutExpr fe;
        if (sizeIsDynamic(f)) {
            roundCst(e, kOpaqueAlign);
            fe = layoutSizeExpr(f, /*round16=*/true);
        } else {
            roundCst(e, staticByteAlign(f));
            fe = layoutSizeExpr(f, /*round16=*/false);
        }
        addExpr(e, fe, 1);
    }
    // A dynamic aggregate is kOpaqueAlign-aligned, so its size rounds to it
    // — which also makes round16 a no-op for it.
    roundCst(e, kOpaqueAlign);
    return e;
}

bool slidSlotsDynamic(TypeRef ref) {
    Type const& t = get(strip(ref));
    if (t.form != Type::Form::kSlid) return false;
    for (TypeRef slot : t.slots) if (sizeIsDynamic(slot)) return true;
    return false;
}

bool slidOwnerComputed(TypeRef ref) {
    Type const& t = get(strip(ref));
    return t.form == Type::Form::kSlid && t.opaque
        && t.linkage != Type::Linkage::kDeclare && slidSlotsDynamic(ref);
}

LayoutExpr layoutSlotOffset(TypeRef agg, std::size_t k) {
    TypeRef s = strip(agg);
    Type const& t = get(s);
    assert((t.form == Type::Form::kSlid || t.form == Type::Form::kTuple)
           && sizeIsDynamic(s) && "layoutSlotOffset: not a computed aggregate");
    std::vector<TypeRef> slots = t.slots;   // copy: recursion is arena-safe
    assert(k < slots.size() && "layoutSlotOffset: slot out of range");
    LayoutExpr e;
    for (std::size_t i = 0; ; i++) {
        TypeRef f = slots[i];
        if (sizeIsDynamic(f)) {
            roundCst(e, kOpaqueAlign);
            if (i == k) return e;
            addExpr(e, layoutSizeExpr(f, /*round16=*/true), 1);
        } else {
            roundCst(e, staticByteAlign(f));
            if (i == k) return e;
            addExpr(e, layoutSizeExpr(f, /*round16=*/false), 1);
        }
    }
}

void setSlidHookHere(TypeRef ref, bool ctor_here, bool dtor_here) {
    arena().types[ref].ctor_here = ctor_here;
    arena().types[ref].dtor_here = dtor_here;
}

bool slidCtorHere(TypeRef ref) { return get(ref).ctor_here; }
bool slidDtorHere(TypeRef ref) { return get(ref).dtor_here; }

void setSlidSymbolPath(TypeRef ref, std::string const& path) {
    arena().types[ref].symbol_path = path;
}

// The LLVM symbol base for a class (`<Name>__$ctor` etc. append to it). Minted
// HERE — the only place a class name is disambiguated. File-scope (def_id < 0)
// stays the bare name, so its IR is unchanged. A member of a file-scope namespace /
// class chain is its SCOPE PATH (`slids.String`): every TU that sees the class
// agrees on it, so the symbol links across TUs. A local class gets a `.<frame>`
// suffix — TU-local, and it exists only in the emitted symbol, never on the type,
// a map key, or a message. (A path segment is an identifier, never digits-first,
// so `A.B` cannot meet a local `B.<frame>`.)
std::string classSymbol(TypeRef ref) {
    Type const& t = get(ref);
    assert(t.form == Type::Form::kSlid
           && "classSymbol: not a class handle (caller must strip to the kSlid)");
    std::string base = !t.symbol_path.empty() ? t.symbol_path
                     : t.def_id < 0 ? t.name
                     : t.name + "." + std::to_string(t.def_id);
    // A template INSTANCE is named by its use spelling (`Vec<int>`), whose
    // `<` `>` `,` and space are not legal in an unquoted LLVM identifier —
    // $-escape them (injective, so distinct instances stay distinct symbols).
    // An ordinary class name is an identifier and passes through unchanged.
    std::string out;
    for (unsigned char c : base) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
               || (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.';
        if (ok) out += static_cast<char>(c);
        else { out += '$'; out += std::to_string(static_cast<int>(c)); }
    }
    return out;
}

TypeRef removeConst(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kConst:    return removeConst(t.underlying);
        case Type::Form::kPointer:  { TypeRef p = t.pointee; return internPointer(removeConst(p)); }
        case Type::Form::kIterator: { TypeRef p = t.pointee; return internIterator(removeConst(p)); }
        case Type::Form::kArray: {
            TypeRef e = t.elem;
            std::vector<int> d = t.dims;
            return internArray(removeConst(e), d);
        }
        case Type::Form::kTuple: {
            std::vector<TypeRef> s = t.slots;
            for (TypeRef& x : s) x = removeConst(x);
            return internTuple(s);
        }
        case Type::Form::kAlias: {
            TypeRef u = t.underlying;
            return rebuildAlias(ref, removeConst(u));
        }
        case Type::Form::kPrimitive:
        case Type::Form::kVoid:
        case Type::Form::kAnyptr:
        case Type::Form::kSlid:
        case Type::Form::kFunction:   // a signature is not stored data — its param
                                      // consts are part of its identity
        case Type::Form::kNone:
        case Type::Form::kTmplUse:
            return ref;
    }
    return ref;
}

TypeRef deepConst(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        // An array / tuple is not-mutable when each ELEMENT / SLOT is — the
        // container is not separately assignable. No outer const.
        case Type::Form::kArray: {
            TypeRef e = t.elem;
            std::vector<int> d = t.dims;
            return internArray(deepConst(e), d);
        }
        case Type::Form::kTuple: {
            std::vector<TypeRef> s = t.slots;
            for (TypeRef& x : s) x = deepConst(x);
            return internTuple(s);
        }
        // A pointer / iterator is not-mutable when it can neither reseat (const on
        // the pointer) NOR write through (const on the pointee) — deep, both.
        case Type::Form::kPointer:  { TypeRef p = t.pointee; return internConst(internPointer(deepConst(p))); }
        case Type::Form::kIterator: { TypeRef p = t.pointee; return internConst(internIterator(deepConst(p))); }
        case Type::Form::kAlias: {
            TypeRef u = t.underlying;
            return rebuildAlias(ref, deepConst(u));
        }
        case Type::Form::kConst:    return internConst(deepConst(t.underlying));
        // A leaf (primitive / class) const-qualifies directly. void / anyptr / none
        // carry no const.
        case Type::Form::kPrimitive:
        case Type::Form::kSlid:
            return internConst(ref);
        case Type::Form::kVoid:
        case Type::Form::kAnyptr:
        case Type::Form::kFunction:   // code is never written — the promise stops here
        case Type::Form::kNone:
        case Type::Form::kTmplUse:
            return ref;
    }
    return ref;
}

TypeRef strip(TypeRef ref) {
    while (get(ref).form == Type::Form::kAlias
        || get(ref).form == Type::Form::kConst) ref = get(ref).underlying;
    return ref;
}

TypeRef deepStrip(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kAlias:    return deepStrip(t.underlying);
        case Type::Form::kConst:    return deepStrip(t.underlying);   // const erased for equality
        case Type::Form::kPointer:  { TypeRef p = t.pointee; return internPointer(deepStrip(p)); }
        case Type::Form::kIterator: { TypeRef p = t.pointee; return internIterator(deepStrip(p)); }
        case Type::Form::kArray: {
            TypeRef e = t.elem;
            std::vector<int> d = t.dims;
            return internArray(deepStrip(e), d);
        }
        case Type::Form::kTuple: {
            std::vector<TypeRef> s = t.slots;
            for (TypeRef& x : s) x = deepStrip(x);
            return internTuple(s);
        }
        // A signature compares EXACTLY, aliases aside: its munged param consts and its
        // return type's const are the contract, so they survive (deepAliasStrip).
        case Type::Form::kFunction: return deepAliasStrip(ref);
        case Type::Form::kPrimitive:
        case Type::Form::kVoid:
        case Type::Form::kAnyptr:
        case Type::Form::kSlid:
        case Type::Form::kNone:
        case Type::Form::kTmplUse:   // unresolved use — structure unknown; leave
            return ref;
    }
    return ref;
}

TypeRef deepAliasStrip(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kAlias:    return deepAliasStrip(t.underlying);
        case Type::Form::kConst:    return internConst(deepAliasStrip(t.underlying));
        case Type::Form::kPointer:  { TypeRef p = t.pointee; return internPointer(deepAliasStrip(p)); }
        case Type::Form::kIterator: { TypeRef p = t.pointee; return internIterator(deepAliasStrip(p)); }
        case Type::Form::kArray: {
            TypeRef e = t.elem;
            std::vector<int> d = t.dims;
            return internArray(deepAliasStrip(e), d);
        }
        case Type::Form::kTuple: {
            std::vector<TypeRef> s = t.slots;
            for (TypeRef& x : s) x = deepAliasStrip(x);
            return internTuple(s);
        }
        case Type::Form::kFunction: {
            TypeRef r = deepAliasStrip(t.elem);
            std::vector<TypeRef> s = get(ref).slots;
            std::vector<int> fl = get(ref).dims;
            for (TypeRef& x : s) x = deepAliasStrip(x);
            return internFunctionRaw(r, s, fl);
        }
        case Type::Form::kPrimitive:
        case Type::Form::kVoid:
        case Type::Form::kAnyptr:
        case Type::Form::kSlid:
        case Type::Form::kNone:
        case Type::Form::kTmplUse:   // unresolved use — structure unknown; leave
            return ref;
    }
    return ref;
}

bool sameReturnType(TypeRef a, TypeRef b) {
    return a == b || deepAliasStrip(a) == deepAliasStrip(b);
}

// A child type spelled UNDER a `^` / `[]` / `[N]` suffix: a kConst child is
// parenthesized so the const stays bound to the pointee/element — `(const T)^`
// (shallow), distinct from the outer-const `const T^` (deep). Any other form
// spells bare (an inner ptr/array/tuple already self-delimits its suffix).
static std::string spellSuffixChild(TypeRef child) {
    std::string s = spell(child);
    return get(child).form == Type::Form::kConst ? "(" + s + ")" : s;
}

static std::function<std::string(TypeRef)> g_slid_speller;

void setSlidSpeller(std::function<std::string(TypeRef)> speller) {
    g_slid_speller = std::move(speller);
}

std::string spell(TypeRef ref) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kNone:      return "";   // no type (kNoType) -> empty
        case Type::Form::kAlias:     return t.name;   // spells as the alias name
        case Type::Form::kConst:     return "const " + spell(t.underlying);
        case Type::Form::kPrimitive: return t.name;
        case Type::Form::kVoid:      return "void";
        case Type::Form::kAnyptr:    return "anyptr";
        case Type::Form::kSlid: {
            if (g_slid_speller) {
                std::string s = g_slid_speller(ref);
                if (!s.empty()) return s;
            }
            return t.name;
        }
        case Type::Form::kPointer:   return spellSuffixChild(t.pointee) + "^";
        case Type::Form::kIterator:  return spellSuffixChild(t.pointee) + "[]";
        case Type::Form::kArray: {
            std::string s = spellSuffixChild(t.elem);
            for (int d : t.dims) s += "[" + std::to_string(d) + "]";
            return s;
        }
        case Type::Form::kTuple: {
            std::string s = "(";
            for (std::size_t i = 0; i < t.slots.size(); i++) {
                if (i) s += ", ";
                s += spell(t.slots[i]);
            }
            return s + ")";
        }
        case Type::Form::kTmplUse: {
            std::string s = t.name + "<";
            for (std::size_t i = 0; i < t.slots.size(); i++) {
                if (i) s += ", ";
                s += spell(t.slots[i]);
            }
            return s + ">";
        }
        case Type::Form::kFunction: {
            // `R(P0, P1)`. A const return parenthesizes (a leading `const` would bind
            // the whole pointer). A param the munge would still change was spelled
            // `mutable` (or carries the not-yet-resolved flag) — say so, so the
            // spelling re-interns to the same signature.
            std::string r = spell(t.elem);
            if (form(t.elem) == Type::Form::kConst) r = "(" + r + ")";
            std::vector<TypeRef> slots = t.slots;   // copy: mungeParam may intern
            std::vector<int> flags = t.dims;
            std::string s = r + "(";
            for (std::size_t i = 0; i < slots.size(); i++) {
                if (i) s += ", ";
                bool flag = i < flags.size() && flags[i];
                if (flag || mungeParam(slots[i], false) != slots[i]) s += "mutable ";
                s += spell(slots[i]);
            }
            return s + ")";
        }
    }
    return "";
}

TypeRef substituteTypeParams(TypeRef ref, std::vector<std::string> const& names,
                             std::vector<TypeRef> const& args) {
    Type const& t = get(ref);
    switch (t.form) {
        case Type::Form::kSlid: {
            if (t.def_id != kTmplParamDefId) return ref;
            for (std::size_t i = 0; i < names.size() && i < args.size(); i++) {
                if (names[i] == t.name) return args[i];
            }
            return ref;
        }
        case Type::Form::kPointer: {
            TypeRef p = t.pointee;
            return internPointer(substituteTypeParams(p, names, args));
        }
        case Type::Form::kIterator: {
            TypeRef p = t.pointee;
            return internIterator(substituteTypeParams(p, names, args));
        }
        case Type::Form::kArray: {
            TypeRef e = t.elem;
            std::vector<int> d = t.dims;
            return internArray(substituteTypeParams(e, names, args), d);
        }
        case Type::Form::kTuple: {
            std::vector<TypeRef> s = t.slots;
            for (TypeRef& x : s) x = substituteTypeParams(x, names, args);
            return internTuple(s);
        }
        case Type::Form::kConst: {
            TypeRef u = t.underlying;
            return internConst(substituteTypeParams(u, names, args));
        }
        case Type::Form::kAlias: {
            // An alias whose underlying changes would carry a lying label — drop it.
            std::string nm = t.name;
            TypeRef u = t.underlying;
            TypeRef su = substituteTypeParams(u, names, args);
            return su == u ? ref : su;
            (void)nm;
        }
        case Type::Form::kTmplUse: {
            std::vector<TypeRef> s = t.slots;
            std::string nm = t.name;
            for (TypeRef& x : s) x = substituteTypeParams(x, names, args);
            Type n;
            n.form = Type::Form::kTmplUse;
            n.name = nm;
            n.slots = std::move(s);
            return internStruct(std::move(n));
        }
        case Type::Form::kFunction: {
            TypeRef r = substituteTypeParams(t.elem, names, args);
            std::vector<TypeRef> s = get(ref).slots;
            for (TypeRef& x : s) x = substituteTypeParams(x, names, args);
            return rebuildFunction(ref, r, s);
        }
        case Type::Form::kNone:
        case Type::Form::kPrimitive:
        case Type::Form::kVoid:
        case Type::Form::kAnyptr:
            return ref;
    }
    return ref;
}

Type const& get(TypeRef ref) {
    // kNoType ("no type yet" / an already-reported error) reads as the kNone
    // sentinel: every structural predicate (isPtrLikeType / isArrayType / classify
    // ...) returns false/none on it, matching the pre-TypeRef behavior where an
    // empty spelling fell through every check. Its form is kNone, NOT kVoid — so a
    // `form(x) == kVoid` test never mistakes a no-type for void (it would instead
    // surface loudly, e.g. an llvmForRef assert). Callers needing the spelling use
    // spellOrEmpty(), which maps kNoType -> "".
    static const Type sentinel{};   // form defaults to kNone
    if (ref == kNoType) return sentinel;
    return arena().types[ref];
}

TypeRef internOrNone(std::string const& s) {
    return s.empty() ? kNoType : intern(s);
}

// Construct (and intern) a tuple type from its slot handles. Builds the
// canonical spelling and routes through intern() so it dedups with a parsed
// `(...)`; a 1-slot tuple collapses to that slot (size-1 tuple == scalar).
TypeRef internTuple(std::vector<TypeRef> const& slots) {
    if (slots.size() == 1) return slots[0];   // size-1 tuple == scalar
    Type t;
    t.form = Type::Form::kTuple;
    t.slots = slots;
    return internStruct(std::move(t));
}

std::string spellOrEmpty(TypeRef ref) {
    return ref == kNoType ? std::string() : spell(ref);
}

bool typeSelfTest(std::ostream& out) {
    char const* const cases[] = {
        "bool", "char",
        "int8", "int16", "int32", "int64", "int",
        "uint8", "uint16", "uint32", "uint64", "uint", "intptr",
        "float", "float32", "float64",
        "void", "anyptr",
        "int^", "int[]", "int[3]", "int[3][5]", "int^[3]", "int[3]^",
        "float64[]^", "char[]", "char[]^",
        "Point", "Point^", "Point[4]", "Point[2][3]^",
        "(int, bool)", "((int, int), bool)", "(int, bool)^", "(int, bool)[3]",
        "(char[], float64, Dir)",
        // const qualifier: leaf, deep (outer) vs shallow (parenthesized pointee),
        // const array, const tuple, const element.
        "const int", "const char[]", "const int^", "(const int)^",
        "(const char)[]", "const int[3]", "const (int, bool)", "(const int)[3]",
        // template-alias uses (single level): bare, suffixed, qualified, as a
        // tuple slot, multi-arg (the angle group shields its comma).
        "Ref<int>", "Ref<int>^", "Deep:RT<int>", "Pair2<int, float>",
        "(Pair2<int, float>, int)", "Ref<int[3]>",
        // function pointers: the munged spelling, a mutable param, no params, a
        // const return, a deep-const pointer, a pointer-returning signature.
        "bool(int, int)^", "int((const int)^)^", "void(mutable int^)^", "void()^",
        "(const char)[](int)^", "(const int)(int)^", "const bool(int, int)^", "bool(int)^(char)^",
        "bool(int, int)^[2]",
    };
    bool ok = true;
    int n = 0;
    // kOpaqueAlign IS the language's maximum alignment — a TIGHT bound, not slack
    // (see widen.h). The convention places a dynamically-sized field at it without
    // being able to ask the completer, so a type that aligns PAST it would land
    // under-aligned in every computed layout, silently. Check it here against every
    // spelling the round-trip cases already name, so adding a wider primitive fails
    // loudly in the self-test instead of mis-laying out classes years later.
    for (char const* c : cases) {
        TypeRef r = intern(std::string(c));
        long long a = staticByteAlign(r);
        if (a > kOpaqueAlign) {
            ok = false;
            out << "kOpaqueAlign (" << kOpaqueAlign << ") is below the alignment of '"
                << c << "' (" << a << ") — the computed-layout convention would "
                   "under-align every dynamic field; raise kOpaqueAlign\n";
        }
    }
    for (char const* c : cases) {
        std::string s = c;
        TypeRef r = intern(s);
        std::string back = spell(r);
        if (back != s) {
            ok = false;
            out << "round-trip FAIL: '" << s << "' -> '" << back << "'\n";
        }
        if (intern(s) != r) {
            ok = false;
            out << "intern not stable: '" << s << "'\n";
        }
        n++;
    }
    if (ok) out << "type self-test: " << n << " cases OK\n";
    return ok;
}

}  // namespace widen
