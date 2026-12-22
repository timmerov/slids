#include "codegen.h"

#include <cassert>
#include <cxxabi.h>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <ostream>
#include <set>
#include <sstream>
#include <string>

#include "ast.h"
#include "diagnostic.h"
#include "strings.h"
#include "token.h"
#include "widen.h"

namespace codegen {

// Forward decl — defined below, outside the anonymous namespace, so print.cpp
// can call it via codegen::emitExpr; the anon-namespace helpers (emitUnary /
// emitBinary) call this same symbol unqualified.
std::string emitExpr(ast::Node const& expr, SymTab const& syms,
                     strings::Pool& pool, std::ostream& out,
                     diagnostic::Sink& diag,
                     widen::TypeRef dest_type);

namespace {

// Forward: build an `[N x T]` aggregate VALUE from a tuple literal (for an
// array-typed tuple slot). Defined below, after collectArrayElementNodesAst.
std::string emitArrayLiteralValue(widen::TypeRef arrType, ast::Node const& rhs,
                                  SymTab const& syms, strings::Pool& pool,
                                  std::ostream& out, diagnostic::Sink& diag);

// Forward: ctor/dtor hooks + the needs predicate (defined below) — new T(args)
// runs the ctor at the freshly-allocated object, delete runs the dtor before free,
// and new[]/delete[] gate the count cookie on whether the element needs a dtor.
void emitConstructHooks(std::string const& addr, widen::TypeRef type,
                        std::ostream& out, bool in_ctor_body = false);
void emitDestructHooks(std::string const& addr, widen::TypeRef type,
                       std::ostream& out);
// The BODIES of the per-class complete ctor/dtor and their slot loops. The complete
// methods are materialized once per class (in run()); the dispatch above routes a
// class object to them and inlines aggregate walks down to a class leaf.
void emitSlotCtors(std::string const& addr, widen::TypeRef cs, std::ostream& out,
                   bool in_ctor_body = false);
void emitSlotDtors(std::string const& addr, widen::TypeRef cs, std::ostream& out);
void emitClassCtorBody(std::string const& addr, widen::TypeRef cs, std::ostream& out);
void emitClassDtorBody(std::string const& addr, widen::TypeRef cs, std::ostream& out);
bool typeNeedsHook(widen::TypeRef type, bool ctor);
bool isSretReturn(widen::TypeRef t);
// A whole-value class MOVE through the class's move function @<Class>__$move — the user
// op<--(Self^) if defined, else the synthesized default (whole-value copy + source-null).
void emitMove(std::string const& dst, std::string const& src, widen::TypeRef cs,
              std::ostream& out);
// A whole-value class COPY (assignment) through @<Class>__$copy — the mirror of emitMove
// for the `=` form (user op=(Self^) if defined, else synthesized whole-value copy).
void emitCopy(std::string const& dst, std::string const& src, widen::TypeRef cs,
              std::ostream& out);
struct DtorScope;
void emitConstructAt(std::string const& addr, widen::TypeRef type,
                     std::string const& llty, ast::Node const* init, bool is_move,
                     bool sret_in_place, bool register_dtor, DtorScope* scope,
                     SymTab const& syms, strings::Pool& pool, std::ostream& out,
                     diagnostic::Sink& diag);
void emitConstructed(std::string const& addr, widen::TypeRef type,
                     bool register_dtor, DtorScope* scope, std::ostream& out);
void emitInitFill(std::string const& addr, widen::TypeRef type,
                  std::string const& llty, ast::Node const& init, bool is_move,
                  SymTab const& syms, strings::Pool& pool, std::ostream& out,
                  diagnostic::Sink& diag);
bool isAstLvalue(ast::Node const& n);
std::string emitLvalueAddr(ast::Node const& lv, SymTab const& syms,
                           strings::Pool& pool, std::ostream& out,
                           diagnostic::Sink& diag, bool allow_partial = false);
// A kSeqExpr's PHRASE-SCOPED class temps: constructed with the seq's effect children,
// destroyed after its value is consumed. The pair is {address, class type}.
using SeqTemps = std::vector<std::pair<std::string, widen::TypeRef>>;
void emitSeqEffects(ast::Node const& seq, std::size_t begin, std::size_t end,
                    SeqTemps& temps, SymTab const& syms, strings::Pool& pool,
                    std::ostream& out, diagnostic::Sink& diag);
void emitSeqTeardown(SeqTemps const& temps, std::ostream& out);
ast::Node const* openRhsSeq(ast::Node const* rhs, ast::Node const*& seq,
                            SeqTemps& temps, SymTab const& syms, strings::Pool& pool,
                            std::ostream& out, diagnostic::Sink& diag);
void closeRhsSeq(ast::Node const* seq, SeqTemps& temps, SymTab const& syms,
                 strings::Pool& pool, std::ostream& out, diagnostic::Sink& diag);
int cgAggSlotCount(widen::TypeRef t);
widen::TypeRef cgAggSlotType(widen::TypeRef t, int i);
std::string emitConvertWalk(std::string const& src_val,
                            widen::TypeRef src, widen::TypeRef dst,
                            std::ostream& out);
std::string emitImplicitAggregateConvert(std::string const& src_val,
                                          widen::TypeRef src, widen::TypeRef dst,
                                          int file_id, int tok,
                                          std::ostream& out,
                                          diagnostic::Sink& diag);

// The LLVM type for an interned slids type, read off the structured Type — no
// spelling decomposition. A primitive maps by (cat, bits): float/double for the
// float category, iN otherwise (bool -> i1). Every pointer flavor is `ptr`. A
// fixed array nests REVERSED — the rightmost declared dim is outermost
// (int[3][5] -> [5 x [3 x i32]]) — by wrapping each source-order dim outward.
std::string llvmForRef(widen::TypeRef ref) {
    widen::Type const& t = widen::get(ref);
    switch (t.form) {
        case widen::Type::Form::kPrimitive:
            if (t.cat == widen::Category::kFloat) return t.bits == 32 ? "float" : "double";
            return "i" + std::to_string(t.bits);
        case widen::Type::Form::kVoid:
            return "void";
        case widen::Type::Form::kPointer:
        case widen::Type::Form::kIterator:
        case widen::Type::Form::kAnyptr:
            return "ptr";
        case widen::Type::Form::kArray: {
            // An array whose ELEMENT size is dynamic (opaque / computed) has no
            // spellable LLVM type: it lowers to the same placeholder every
            // convention-laid-out storage gets, and every access is a byte GEP
            // at a runtime stride.
            if (widen::sizeIsDynamic(ref)) return "{ i8 }";
            // Standard row-major: the FIRST source dim is the OUTERMOST LLVM
            // array, so `int[R][C]` -> `[R x [C x i32]]`. Wrap last-dim-first.
            std::string ll = llvmForRef(t.elem);
            for (auto it = t.dims.rbegin(); it != t.dims.rend(); ++it) {
                ll = "[" + std::to_string(*it) + " x " + ll + "]";
            }
            return ll;
        }
        case widen::Type::Form::kTuple:
        case widen::Type::Form::kSlid: {
            // A tuple or a class -> an LLVM literal struct over its slot/field
            // types: { llvm(t0), llvm(t1) }. A class IS a named tuple, so it
            // lowers identically (the name is a compile-time concept, erased
            // here); every aggregate path is shared.
            // An empty class (a kSlid with no fields) carries a 1-byte padding
            // member so distinct instances occupy distinct storage — array
            // elements / tuple slots stride by 1 (not 0) and sizeof is 1 (C++'s
            // empty-class rule). A class is the only instantiable zero-field
            // aggregate; an empty tuple is not padded.
            if (t.form == widen::Type::Form::kSlid && t.slots.empty()) {
                return "{ i8 }";
            }
            // A class whose OWN slots embed a dynamic size (widen::slidSlotsDynamic) —
            // a computed-layout class, an owner-computed opaque class in its completer,
            // an importer's opaque class with a dynamic public prefix — or a dynamic
            // tuple lowers to the placeholder in EVERY TU (even one that completes the
            // embedded class): the layout is the cross-TU CONVENTION
            // (widen::layoutSlotOffset), so no TU may fold a struct view of its own.
            // An opaque class whose slots are all static stays the real struct — in its
            // completer the whole layout, in an importer the public prefix.
            if (widen::slidSlotsDynamic(ref)) {
                return "{ i8 }";
            }
            if (t.form == widen::Type::Form::kTuple && widen::sizeIsDynamic(ref)) {
                return "{ i8 }";
            }
            std::string s = "{ ";
            for (std::size_t i = 0; i < t.slots.size(); i++) {
                if (i) s += ", ";
                s += llvmForRef(t.slots[i]);
            }
            return s + " }";
        }
        case widen::Type::Form::kAlias:
            return llvmForRef(t.underlying);   // transparent — lower the underlying
        case widen::Type::Form::kConst:
            return llvmForRef(t.underlying);   // const is erased at the IR level
        case widen::Type::Form::kNone:
        case widen::Type::Form::kTmplUse:   // expanded at resolve; never lowers
        case widen::Type::Form::kFunction:  // only ever a POINTEE (the pointer is `ptr`)
            break;   // not lowerable (kNone = no type reached codegen)
    }
    assert(false && "llvmForRef: classify let through an unknown type");
    __builtin_unreachable();
}

std::string normalizeFloatLiteral(std::string const& text) {
    if (text.find('.') != std::string::npos) return text;
    auto e = text.find_first_of("eE");
    std::string out = text;
    if (e == std::string::npos) out += ".0";
    else out.insert(e, ".0");
    return out;
}

// LLVM textual float32 literals must be exact at float32 precision. Decimal
// text only works for values whose decimal form parses back to the same
// float32 bit pattern (e.g. "4.0", "0.5"). Lossy values (3.14, 0.1, etc.)
// require the hex bit-pattern form: 0x followed by 16 hex digits encoding
// the float32-rounded value padded to double precision. Computation per
// fold.sl:66-67 / todo.txt item 7:
//   source decimal -> double -> (float) cast -> re-promote to double
//   -> uint64 bit pattern -> "0x" + 16 hex digits.
std::string float32HexLiteral(std::string const& text) {
    errno = 0;
    char* end = nullptr;
    double d = std::strtod(text.c_str(), &end);
    assert(end != text.c_str() && *end == '\0' && errno != ERANGE
        && "float32HexLiteral: malformed text from numeric");
    float f = static_cast<float>(d);
    double back = static_cast<double>(f);
    static_assert(sizeof(uint64_t) == sizeof(double), "double must be 64 bits");
    uint64_t bits;
    std::memcpy(&bits, &back, sizeof(bits));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%016llX",
                  static_cast<unsigned long long>(bits));
    return buf;
}

std::string newTmp(char const* tag) {
    static int n = 0;
    return std::string("%") + tag + "_" + std::to_string(n++);
}

// Class symbols that have a vtable (virtual classes). Populated by run() from
// ast::Tree::vtables. A virtual class's ctor stamps its vtable; `delete` of a virtual
// pointer dispatches the destructor through the vtable (slot 0).
std::set<std::string> g_vtable_syms;

// ON-DEMAND definitions: the synthesized members of a kPerTU class (a complete header
// class with no owner), keyed by symbol. run() emits one only if the rest of the module
// — or another on-demand definition it pulled in — references it, the way C++ defines
// an implicit member only where it is used. llc keeps an unreferenced function, so an
// unconditional copy would make every importer depend on whatever it calls.
std::map<std::string, std::string> g_on_demand;
// ast::Tree::deleted_transfers, for rejectDeletedTransfer.
std::map<std::pair<widen::TypeRef, std::string>, diagnostic::Record> const*
    g_deleted_transfers = nullptr;

// THE MEMORY MANAGER's symbols (ast::Tree::alloc_symbol / free_symbol): every new /
// delete — and a runtime-sized global's construct / destruct — calls these, never
// malloc / free.
std::string g_alloc_sym;
std::string g_free_sym;
// alloc(intptr, (const char)[] site): every allocation the compiler emits passes a
// SITE string — "file.sl:line function type" — a constant from the string pool (one
// per distinct text), which the memory manager keeps per block for its leak report.
std::string g_alloc_site_sym;
token::List const* g_tokens = nullptr;
std::string g_site_fn;   // the readable name of the function being emitted

// The readable name of an emitted symbol: an Itanium symbol demangled, its parameter
// list dropped, `::` spelled `:` (`slids:Vector<int>:reserve`). Anything else as is.
std::string readableSymbol(std::string const& sym) {
    int status = 0;
    char* dm = abi::__cxa_demangle(sym.c_str(), nullptr, nullptr, &status);
    if (status != 0 || !dm) return sym;
    std::string s = dm;
    std::free(dm);
    if (!s.empty() && s.back() == ')') {
        int depth = 0;
        for (std::size_t i = s.size(); i-- > 0;) {
            if (s[i] == ')') depth++;
            else if (s[i] == '(' && --depth == 0) { s.erase(i); break; }
        }
    }
    // A class symbol encodes non-identifier characters as `$<code>` (`Vector$60Row$62`)
    // and may carry a `.<def_id>` suffix after a flavor's `>`: decode / drop both.
    std::string out;
    for (std::size_t i = 0; i < s.size(); i++) {
        if (s[i] == ':' && i + 1 < s.size() && s[i + 1] == ':') { out += ':'; i++; continue; }
        if (s[i] == '$' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            std::size_t j = i + 1;
            int code = 0;
            while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])) && code < 256)
                code = code * 10 + (s[j++] - '0');
            out += static_cast<char>(code);
            i = j - 1;
            continue;
        }
        if (s[i] == '.' && !out.empty() && out.back() == '>'
            && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
            while (i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1]))) i++;
            continue;
        }
        out += s[i];
    }
    return out;
}

// The SITE argument of one allocation: `ptr @.str_N` naming where (the node's file
// and line), in what (the function being emitted, or `what` when given), and the
// allocated type.
std::string allocSiteArg(int file_id, int tok, std::string const& what,
                         widen::TypeRef type, strings::Pool& pool) {
    std::string where = "?";
    if (g_tokens && tok >= 0 && tok < static_cast<int>(g_tokens->tokens.size())) {
        token::Token const& t = g_tokens->tokens[tok];
        int fid = file_id >= 0 ? file_id : t.file_id;
        std::string path = (fid >= 0 && fid < static_cast<int>(g_tokens->files.size()))
            ? g_tokens->files[fid].path : std::string("?");
        std::size_t slash = path.find_last_of('/');
        if (slash != std::string::npos) path = path.substr(slash + 1);
        where = path + ":" + std::to_string(t.line);
    }
    std::string text = where + " " + (what.empty() ? g_site_fn : what) + " "
        + widen::spell(widen::deepAliasStrip(type));   // a template's `T` as its binding
    return "ptr @.str_" + std::to_string(strings::add(pool, text));
}
// slids:memory:init() / exit(): a slids `main` calls init first and exit last.
std::string g_init_sym;
std::string g_exit_sym;

// True if `text` names `@sym` as a whole symbol (not a prefix of a longer one).
bool referencesSymbol(std::string const& text, std::string const& sym) {
    std::string needle = "@" + sym;
    for (std::size_t pos = text.find(needle); pos != std::string::npos;
         pos = text.find(needle, pos + 1)) {
        std::size_t end = pos + needle.size();
        if (end >= text.size()) return true;
        char c = text[end];
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$'
              || c == '.'))
            return true;
    }
    return false;
}

// Append to `body` every on-demand definition reachable from it: a fixpoint, since an
// included copy op may call another (a field's) on-demand member.
void emitOnDemand(std::ostringstream& body) {
    std::string text = body.str();
    std::set<std::string> done;
    bool grew = true;
    while (grew) {
        grew = false;
        for (auto const& [sym, def] : g_on_demand) {
            if (done.count(sym) || !referencesSymbol(text, sym)) continue;
            done.insert(sym);
            body << def;
            text += def;
            grew = true;
        }
    }
}

// File-local globals, keyed by resolved_entry_id. Populated in run() from
// ast::Tree::globals; a kIdentExpr / lvalue whose id is here loads/stores through
// `@<symbol>` instead of a SymTab alloca. (Global storage, not stack.)
// The global registry — every file-local global, keyed by resolved_entry_id. Used to
// SEED each function's SymTab (a global is a variable whose address is its `@`-symbol),
// after which access sites treat globals and locals uniformly. NOT consulted per-access.
std::map<int, ast::GlobalVar const*> g_globals;
// True when lazy global groups exist: `main` runs `__$global_dtor_all` at exit.
bool g_has_lazy_globals = false;

// Before ANY access (read or write) to a lazy global's member, run its group's
// once-only touch thunk (first-touch construction). `sym` is VarInfo::touch_symbol
// (empty for a local / static global → no-op).
void emitTouch(std::string const& sym, std::ostream& out) {
    if (!sym.empty()) out << "  call void @" << sym << "()\n";
}

// THE variable-address funnel for a resolved entry: fire the lazy first-touch gate,
// then hand back the storage address. A RUNTIME-SIZED global (sizeIsDynamic — an
// imported opaque class, a computed-layout class, a tuple/array embedding one) has
// no static storage LLVM could declare: its `@`-symbol is a POINTER SLOT that the
// group's ctor thunk fills with a heap object (emitGlobalConstruct: malloc the size
// value + the construction funnel — a `new`) and the dtor thunk destroys and frees
// (emitGlobalDestruct — a `delete`). So its address is a LOAD of the slot, taken
// AFTER the touch that fills it. Every access site that names a variable goes
// through here, so a site cannot touch without also deriving the right address.
// A local / static global returns its alloca / symbol unchanged.
std::string emitVarAddr(VarInfo const& v, std::ostream& out) {
    emitTouch(v.touch_symbol, out);
    if (!v.indirect) return v.alloca_name;
    std::string p = newTmp("gobj");
    out << "  " << p << " = load ptr, ptr " << v.alloca_name << "\n";
    return p;
}

// Seed a SymTab with every file-local global: a global is a variable whose address
// is its `@`-symbol (an LLVM `ptr`), so every load / store / GEP / assign path treats
// it exactly like a local — no separate global lookup. A LAZY global carries its
// touch thunk so its access sites gate on first-touch construction. Reads g_globals,
// populated by run() before any function or synthesized ctor is emitted.
void seedGlobalSyms(SymTab& syms) {
    for (auto const& [id, gv] : g_globals)
        syms[id] = {"@" + gv->symbol, llvmForRef(gv->type), gv->type, gv->touch_symbol,
                    widen::sizeIsDynamic(gv->type)};
}

bool isFloatType(widen::TypeRef t) {
    widen::TypeKind k;
    return widen::classify(t, k) && k.cat == widen::Category::kFloat;
}

bool isUnsignedType(widen::TypeRef t) {
    widen::TypeKind k;
    return widen::classify(t, k) && k.cat == widen::Category::kUnsignedInt;
}

bool isIteratorType(widen::TypeRef t) {
    return widen::form(t) == widen::Type::Form::kIterator;
}

// The element type of an iterator (`int[]` -> `int`) or reference (`int^` ->
// `int`). kNoType otherwise.
widen::TypeRef pointeeTypeC(widen::TypeRef t) {
    widen::Type const& ty = widen::get(t);
    if (ty.form == widen::Type::Form::kIterator
     || ty.form == widen::Type::Form::kPointer) {
        return ty.pointee;
    }
    return widen::kNoType;
}

std::string newLabel(char const* tag) {
    static int n = 0;
    return std::string(tag) + "_" + std::to_string(n++);
}

// Truthy coercion: 0-like values (false, 0, 0.0, null ptr) → i1 0; everything
// else → i1 1.
std::string emitToBool(std::string const& val, widen::TypeRef slids_type,
                       std::ostream& out) {
    widen::TypeKind k;
    bool numeric = widen::classify(slids_type, k);
    if (numeric && k.cat == widen::Category::kBool) return val;  // already i1
    if (numeric && k.cat == widen::Category::kFloat) {
        std::string llty = (k.bits == 64) ? "double" : "float";
        std::string tmp = newTmp("tob");
        out << "  " << tmp << " = fcmp une " << llty << " "
            << val << ", 0.0\n";
        return tmp;
    }
    widen::Type::Form bf = widen::form(widen::strip(slids_type));
    if (bf == widen::Type::Form::kPointer || bf == widen::Type::Form::kIterator
     || bf == widen::Type::Form::kAnyptr) {
        std::string tmp = newTmp("tob");
        out << "  " << tmp << " = icmp ne ptr " << val << ", null\n";
        return tmp;
    }
    if (!numeric) {
        assert(false && "emitToBool: unhandled slids type");
        __builtin_unreachable();
    }
    std::string tmp = newTmp("tob");
    out << "  " << tmp << " = icmp ne " << llvmForRef(slids_type) << " "
        << val << ", 0\n";
    return tmp;
}

// Logical && / || (short-circuit) and ^^ (full) via phi nodes — NOT alloca. An
// alloca here would land in the current block, and when the logical is a loop
// CONDITION that block is the loop header: a fresh stack slot would leak on every
// iteration (the same class as the loop-body-alloca stack-overflow bug). The phi
// keeps the value in SSA. For && / ||, the short-circuit edge and the
// rhs-completion edge are each routed through a dedicated single-predecessor
// block so the phi's predecessor labels are always known — even when rhs itself
// emits nested blocks (a nested logical), in which case right_bool is defined in
// rhs's last block, which dominates the routing block and so the merge edge.
std::string emitLogical(ast::Node const& expr, SymTab const& syms,
                        strings::Pool& pool, std::ostream& out,
                        diagnostic::Sink& diag) {
    assert(expr.children.size() == 2 && "emitLogical: BinaryExpr needs 2 children");
    std::string const& op = expr.text;
    ast::Node const& lhs = *expr.children[0];
    ast::Node const& rhs = *expr.children[1];

    widen::TypeRef lty = lhs.inferred_type;
    assert(lty != widen::kNoType && "emitLogical: lhs missing inferred_type");
    std::string lv = emitExpr(lhs, syms, pool, out, diag, lty);
    std::string left_bool = emitToBool(lv, lty, out);

    widen::TypeRef rty = rhs.inferred_type;
    assert(rty != widen::kNoType && "emitLogical: rhs missing inferred_type");

    if (op == "^^") {
        // Logical xor cannot short-circuit (it needs both operands): evaluate
        // both, xor. Straight-line — no branches, no phi.
        std::string rv = emitExpr(rhs, syms, pool, out, diag, rty);
        std::string right_bool = emitToBool(rv, rty, out);
        std::string res = newTmp("xxor");
        out << "  " << res << " = xor i1 " << left_bool << ", "
            << right_bool << "\n";
        return res;
    }

    assert((op == "&&" || op == "||") && "emitLogical: unhandled logical op");
    // && short-circuits to false when left is false; || to true when left true.
    std::string rhs_lbl   = newLabel("sc_rhs");
    std::string short_lbl = newLabel("sc_short");
    std::string rhs_end   = newLabel("sc_rhs_end");
    std::string done_lbl  = newLabel("sc_done");
    char const* short_val = (op == "&&") ? "false" : "true";

    if (op == "&&") {
        out << "  br i1 " << left_bool << ", label %" << rhs_lbl
            << ", label %" << short_lbl << "\n";
    } else {
        out << "  br i1 " << left_bool << ", label %" << short_lbl
            << ", label %" << rhs_lbl << "\n";
    }

    // Short-circuit edge: a known-label block carrying the constant result.
    out << short_lbl << ":\n";
    out << "  br label %" << done_lbl << "\n";

    // RHS edge: evaluate rhs, then route through a dedicated single-predecessor
    // block so the phi predecessor is a known label even if rhs emitted blocks.
    out << rhs_lbl << ":\n";
    std::string rv = emitExpr(rhs, syms, pool, out, diag, rty);
    std::string right_bool = emitToBool(rv, rty, out);
    out << "  br label %" << rhs_end << "\n";
    out << rhs_end << ":\n";
    out << "  br label %" << done_lbl << "\n";

    out << done_lbl << ":\n";
    std::string res = newTmp("scv");
    out << "  " << res << " = phi i1 [ " << short_val << ", %" << short_lbl
        << " ], [ " << right_bool << ", %" << rhs_end << " ]\n";
    return res;
}

std::string emitUnary(ast::Node const& expr, SymTab const& syms,
                      strings::Pool& pool, std::ostream& out,
                      diagnostic::Sink& diag,
                      widen::TypeRef dest_type) {
    assert(expr.children.size() == 1 && "emitUnary: UnaryExpr needs 1 child");
    std::string const& op = expr.text;
    ast::Node const& operand = *expr.children[0];

    // classify's walls — `+ - ~` reach here only on a numeric scalar. An AGGREGATE was
    // exploded slot-wise (see emitBinary); a CLASS dispatched its operator or was
    // rejected; a POINTER was rejected; `~` on a FLOAT was rejected. Any of them here
    // would emit invalid IR (`sub ptr 0`, `xor float`, `sub { i32 } 0`).
    if (op != "!" && operand.inferred_type != widen::kNoType) {
        widen::Type::Form of = widen::form(widen::strip(operand.inferred_type));
        assert(of != widen::Type::Form::kTuple && of != widen::Type::Form::kArray
            && "emitUnary: an aggregate operand must have been exploded in classify");
        assert(of != widen::Type::Form::kSlid
            && "emitUnary: a class operand must have been dispatched or rejected in classify");
        assert(of != widen::Type::Form::kPointer && of != widen::Type::Form::kIterator
            && of != widen::Type::Form::kAnyptr
            && "emitUnary: a pointer operand must have been rejected in classify");
        assert(!(op == "~" && isFloatType(operand.inferred_type))
            && "emitUnary: '~' on a float must have been rejected in classify");
    }

    if (op == "+") {
        return emitExpr(operand, syms, pool, out, diag, dest_type);
    }
    if (op == "-") {
        std::string v = emitExpr(operand, syms, pool, out, diag, dest_type);
        std::string llty = llvmForRef(dest_type);
        std::string tmp = newTmp("neg");
        if (isFloatType(dest_type)) {
            out << "  " << tmp << " = fneg " << llty << " " << v << "\n";
        } else {
            out << "  " << tmp << " = sub " << llty << " 0, " << v << "\n";
        }
        return tmp;
    }
    if (op == "~") {
        std::string v = emitExpr(operand, syms, pool, out, diag, dest_type);
        std::string llty = llvmForRef(dest_type);
        std::string tmp = newTmp("bnot");
        out << "  " << tmp << " = xor " << llty << " " << v << ", -1\n";
        return tmp;
    }
    if (op == "!") {
        widen::TypeRef operand_type = operand.inferred_type;
        assert(operand_type != widen::kNoType && "emitUnary '!': operand missing inferred_type");
        std::string v = emitExpr(operand, syms, pool, out, diag, operand_type);
        std::string llty = llvmForRef(operand_type);
        std::string tmp = newTmp("lnot");
        widen::Type::Form of = widen::form(widen::strip(operand_type));
        if (isFloatType(operand_type)) {
            out << "  " << tmp << " = fcmp oeq " << llty << " "
                << v << ", 0.0\n";
        } else if (of == widen::Type::Form::kPointer
                || of == widen::Type::Form::kIterator
                || of == widen::Type::Form::kAnyptr) {
            // a pointer-like is false iff null; `icmp eq ptr v, 0` is invalid LLVM.
            out << "  " << tmp << " = icmp eq ptr " << v << ", null\n";
        } else {
            out << "  " << tmp << " = icmp eq " << llty << " "
                << v << ", 0\n";
        }
        return widen::convert(tmp, widen::intern("bool"), dest_type,
                              expr.file_id, expr.tok, out, diag);
    }
    (void)diag;
    assert(false && "emitUnary: grammar produced an unknown unary op");
    __builtin_unreachable();
}

// Emit one scalar arith/bitwise instruction on two already-computed values (both
// already at `opty`), returning the result register. Shared by emitBinary's
// scalar path and the slot-wise tuple path. Not for comparisons / shifts / logical.
std::string emitArithInstr(std::string const& op, std::string const& lv,
                           std::string const& rv, widen::TypeRef opty,
                           std::ostream& out) {
    std::string llty = llvmForRef(opty);
    bool flt = isFloatType(opty);
    bool uns = isUnsignedType(opty);
    std::string instr;
    if (flt) {
        if      (op == "+") instr = "fadd";
        else if (op == "-") instr = "fsub";
        else if (op == "*") instr = "fmul";
        else if (op == "/") instr = "fdiv";
        else if (op == "%") instr = "frem";
    } else {
        if      (op == "+") instr = "add";
        else if (op == "-") instr = "sub";
        else if (op == "*") instr = "mul";
        else if (op == "/") instr = uns ? "udiv" : "sdiv";
        else if (op == "%") instr = uns ? "urem" : "srem";
        else if (op == "&") instr = "and";
        else if (op == "|") instr = "or";
        else if (op == "^") instr = "xor";
    }
    assert(!instr.empty()
        && "emitArithInstr: no instruction mapped — classify should have rejected "
           "(float bitwise) or covered (all int ops, all float arith)");
    std::string tmp = newTmp("bin");
    out << "  " << tmp << " = " << instr << " " << llty
        << " " << lv << ", " << rv << "\n";
    return tmp;
}

// Scalar shift leaf — `lv << rv` / `lv >> rv` at the lhs type `lt`. A FLOAT lhs
// shifts as `lv * (1<<rv)` / `lv / (1<<rv)` (per fold.sl); an integer lhs width-
// matches the count to `lt` then shl / lshr (unsigned) / ashr (signed). Returns
// the result at type `lt` (no dest-type convert — the caller widens if needed).
std::string emitScalarShift(std::string const& op, std::string const& lv,
                            widen::TypeRef lt, std::string const& rv,
                            widen::TypeRef rt, std::ostream& out) {
    if (isFloatType(lt)) {
        std::string rllty = llvmForRef(rt);
        std::string fllty = llvmForRef(lt);
        std::string pow2 = newTmp("pow2");
        out << "  " << pow2 << " = shl " << rllty << " 1, " << rv << "\n";
        std::string pow2f = newTmp("pow2f");
        out << "  " << pow2f << " = uitofp " << rllty << " " << pow2
            << " to " << fllty << "\n";
        std::string tmp = newTmp("bin");
        char const* instr = (op == "<<") ? "fmul" : "fdiv";
        out << "  " << tmp << " = " << instr << " " << fllty
            << " " << lv << ", " << pow2f << "\n";
        return tmp;
    }
    widen::TypeKind lk, rk;
    widen::classify(lt, lk);
    widen::classify(rt, rk);
    std::string lllty = llvmForRef(lt);
    std::string rllty = llvmForRef(rt);
    std::string cnt = rv;
    if (rk.bits != lk.bits) {
        std::string tmp = newTmp("shft");
        if (rk.bits > lk.bits) {
            out << "  " << tmp << " = trunc " << rllty << " " << cnt
                << " to " << lllty << "\n";
        } else /* rk.bits < lk.bits — zext to wider */ {
            out << "  " << tmp << " = zext " << rllty << " " << cnt
                << " to " << lllty << "\n";
        }
        cnt = tmp;
    }
    bool uns = isUnsignedType(lt);
    std::string instr = (op == "<<") ? "shl" : (uns ? "lshr" : "ashr");
    std::string tmp = newTmp("bin");
    out << "  " << tmp << " = " << instr << " " << lllty
        << " " << lv << ", " << cnt << "\n";
    return tmp;
}


// Defined below (the computed-layout section); the iterator arithmetic in
// emitBinary rides them so every element-stride site shares one funnel.
std::string emitSizeValue(widen::TypeRef ty, bool round16, std::ostream& out);
std::string emitElemAddr(std::string const& base, widen::TypeRef elem,
                         std::string const& idx, std::ostream& out);

std::string emitBinary(ast::Node const& expr, SymTab const& syms,
                       strings::Pool& pool, std::ostream& out,
                       diagnostic::Sink& diag,
                       widen::TypeRef dest_type) {
    assert(expr.children.size() == 2 && "emitBinary: BinaryExpr needs 2 children");
    std::string const& op = expr.text;
    ast::Node const& lhs = *expr.children[0];
    ast::Node const& rhs = *expr.children[1];

    if (op == "&&" || op == "||" || op == "^^") {
        std::string r = emitLogical(expr, syms, pool, out, diag);
        return widen::convert(r, widen::intern("bool"), dest_type,
                              expr.file_id, expr.tok, out, diag);
    }

    if (op == "<<" || op == ">>") {
        widen::TypeRef lt = lhs.inferred_type;
        widen::TypeRef rt = rhs.inferred_type;
        assert(lt != widen::kNoType && "emitBinary shift: lhs missing inferred_type");
        assert(rt != widen::kNoType && "emitBinary shift: rhs missing inferred_type");
        // Classify already validated the operands; nothing to recheck here.
        std::string lv = emitExpr(lhs, syms, pool, out, diag, lt);
        std::string rv = emitExpr(rhs, syms, pool, out, diag, rt);
        // An AGGREGATE operand never reaches codegen: classify TAKES IT APART, slot by
        // slot, into a tuple literal of scalar shifts (THE SLOT-WISE EXPLODE). It used to
        // be walked HERE, in the value domain, which is why a class slot could never
        // dispatch its operator — an extractvalue'd slot has no address to pass.
        assert(widen::form(widen::strip(lt)) != widen::Type::Form::kTuple
            && widen::form(widen::strip(lt)) != widen::Type::Form::kArray
            && "emitBinary shift: an aggregate operand must have been exploded in classify");
        std::string r = emitScalarShift(op, lv, lt, rv, rt, out);
        return widen::convert(r, lt, dest_type, expr.file_id, expr.tok, out, diag);
    }

    widen::TypeRef opty = expr.op_type;
    assert(opty != widen::kNoType && "emitBinary: BinaryExpr missing op_type");

    // An AGGREGATE result never reaches codegen — see the shift arm above. classify's
    // slot-wise explode turned it into a tuple literal of per-slot operations, each of
    // which is an ordinary scalar op (or a class-operator call, which is the whole point).
    assert(widen::form(widen::strip(opty)) != widen::Type::Form::kTuple
        && widen::form(widen::strip(opty)) != widen::Type::Form::kArray
        && "emitBinary: an aggregate operand must have been exploded in classify");

    // Iterator arithmetic: `iter ± int` (GEP by element) and `iter - iter`
    // (element-count difference). op_type carries the iterator type; the generic
    // operand emit below would mis-convert the integer operand, so branch first.
    // (Comparisons keep the generic path — they icmp the raw pointers.)
    if (isIteratorType(opty) && (op == "+" || op == "-")) {
        widen::TypeRef elem = pointeeTypeC(opty);
        bool lit = isIteratorType(lhs.inferred_type);
        bool rit = isIteratorType(rhs.inferred_type);
        if (op == "-" && lit && rit) {
            // (a - b) / stride(element) -> element count. The divisor is the
            // SAME stride emitElemAddr steps by: the LLVM type's size when the
            // element is static, the convention's 16-rounded size when it is
            // runtime-sized (opaque / computed layout).
            std::string a = emitExpr(lhs, syms, pool, out, diag,
                                     lhs.inferred_type);
            std::string b = emitExpr(rhs, syms, pool, out, diag,
                                     rhs.inferred_type);
            std::string stride = emitSizeValue(elem,
                widen::sizeIsDynamic(widen::strip(elem)), out);
            std::string ai = newTmp("p2i"), bi = newTmp("p2i");
            out << "  " << ai << " = ptrtoint ptr " << a << " to i64\n";
            out << "  " << bi << " = ptrtoint ptr " << b << " to i64\n";
            std::string byte = newTmp("psub");
            out << "  " << byte << " = sub i64 " << ai << ", " << bi << "\n";
            std::string d = newTmp("pdiv");
            out << "  " << d << " = sdiv i64 " << byte << ", " << stride << "\n";
            return widen::convert(d, widen::intern("intptr"), dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        // iter ± int: step by (signed) the integer count through the one
        // element-address funnel — a typed GEP for a static element, a byte
        // GEP at the convention stride for a runtime-sized one (the typed GEP
        // over an opaque placeholder `{ i8 }` stepped ONE byte).
        ast::Node const& itnode = lit ? lhs : rhs;
        ast::Node const& intnode = lit ? rhs : lhs;
        std::string ptr = emitExpr(itnode, syms, pool, out, diag,
                                   itnode.inferred_type);
        std::string idx = emitExpr(intnode, syms, pool, out, diag, widen::intern("int64"));
        if (op == "-") {
            std::string neg = newTmp("pneg");
            out << "  " << neg << " = sub i64 0, " << idx << "\n";
            idx = neg;
        }
        return emitElemAddr(ptr, elem, idx, out);
    }

    std::string lv = emitExpr(lhs, syms, pool, out, diag, opty);
    std::string rv = emitExpr(rhs, syms, pool, out, diag, opty);

    if (op == "==" || op == "!=" || op == "<" || op == "<=" || op == ">" || op == ">=") {
        std::string llty = llvmForRef(opty);
        bool flt = isFloatType(opty);
        // Pointers are SIGNED in slids, so ordering them uses the signed predicates —
        // the same ones an `intptr` gets. That matters because a mixed comparison
        // (`ptr < intptr`) settles on intptr: were pointers ordered unsigned, the same
        // two addresses would compare one way against each other and the other way
        // against an intptr holding one of them.
        bool uns = isUnsignedType(opty) || opty == widen::intern("bool");
        char const* pred;
        if      (op == "==") pred = flt ? "oeq" : "eq";
        else if (op == "!=") pred = flt ? "one" : "ne";
        else if (op == "<")  pred = flt ? "olt" : (uns ? "ult" : "slt");
        else if (op == "<=") pred = flt ? "ole" : (uns ? "ule" : "sle");
        else if (op == ">")  pred = flt ? "ogt" : (uns ? "ugt" : "sgt");
        else if (op == ">=") pred = flt ? "oge" : (uns ? "uge" : "sge");
        else {
            // Reachable only if the outer comparison-op guard grows a new op
            // without extending this chain.
            assert(false && "emitBinary cmp: unhandled comparison op");
            __builtin_unreachable();
        }
        std::string tmp = newTmp("cmp");
        out << "  " << tmp << " = " << (flt ? "fcmp " : "icmp ")
            << pred << " " << llty << " " << lv << ", " << rv << "\n";
        return widen::convert(tmp, widen::intern("bool"), dest_type,
                              expr.file_id, expr.tok, out, diag);
    }

    std::string tmp = emitArithInstr(op, lv, rv, opty, out);
    return widen::convert(tmp, opty, dest_type,
                          expr.file_id, expr.tok, out, diag);
}

// Emit a user-function call (statement or expression form). classify stamped
// return_type + param_types on the node. Returns the result register, or ""
// for a void return. The caller decides whether to use, widen, or drop it.
std::string emitCall(ast::Node const& call, SymTab const& syms,
                     strings::Pool& pool, std::ostream& out,
                     diagnostic::Sink& diag, std::string const& sret_dst = "") {
    // A `Class(args)` construction reaching emitCall is in a position desugar's
    // lift / build-in-place didn't cover — most notably a class RE-ASSIGNMENT
    // (`w = Class(...)`, which would store the fields without running the ctor) or
    // a condition / operand. It has no function param list, so reject it cleanly
    // here (the universal call choke point) rather than tripping the arity assert
    // below. Declare a new variable (`Class x = Class(...)`) instead.
    if (call.is_construction) {
        diagnostic::report(diag, {call.file_id, call.tok,
            "Constructing a class in this position is not yet supported; "
            "declare a new variable (e.g. 'Class x = Class(...)').", {}});
        return "0";
    }
    assert(call.children.size() == call.param_types.size()
        && "emitCall: arity should have been verified by classify");
    // A call THROUGH a function pointer: evaluate the pointer value first (left to
    // right), then the args; the callee is that value instead of `@<name>`.
    std::string indirect_callee;
    if (call.indirect) {
        assert(!call.params.empty() && call.params[0] && "indirect call lost its callee");
        indirect_callee = emitExpr(*call.params[0], syms, pool, out, diag,
                                   call.params[0]->inferred_type);
    }
    // Passing a non-primitive VALUE to a by-pointer param is the convenience
    // syntax (`f(s)` == `f(^s)`, spec: plan-declarator.txt PASSING). Two arms:
    //   LVALUE arg (named local / index / deref) — pass its address directly,
    //     no copy. The function mutates the caller's data.
    //   RVALUE arg (a call return, op+ result, tuple literal) — materialize the
    //     value in a temp alloca and pass that alloca's address.
    // Excludes a pointer-like arg (an iterator demoting to a reference passes
    // its own pointer, not a fresh temp).
    auto isValueByRef = [&](ast::Node const& arg, widen::TypeRef dest) {
        if (widen::form(widen::strip(dest)) != widen::Type::Form::kPointer)
            return false;
        if (arg.inferred_type == widen::kNoType) return false;
        widen::Type::Form af = widen::form(widen::strip(arg.inferred_type));
        return af != widen::Type::Form::kPointer
            && af != widen::Type::Form::kIterator
            && af != widen::Type::Form::kAnyptr;
    };
    // The LVALUE pass-direct path requires arg's type to MATCH the param's
    // pointee exactly; an aggregate widening (`int8[N]` arg into `int[N]^`
    // param) needs a materialized + converted temp. Same predicate used by the
    // arg loop below.
    auto argMaterializes = [&](ast::Node const& arg, widen::TypeRef dest) {
        if (!isValueByRef(arg, dest)) return false;
        if (!isAstLvalue(arg)) return true;
        widen::TypeRef pointee = widen::get(widen::strip(dest)).pointee;
        return widen::deepStrip(arg.inferred_type) != widen::deepStrip(pointee);
    };
    // If any arg materializes a temp alloca, bracket the call in stacksave/
    // stackrestore so the slot is freed each time — a materializing call in a
    // loop reuses the stack region instead of leaking an alloca per iteration.
    // An LVALUE arg with matching types passes its existing address with no
    // fresh alloca, so it doesn't trigger the bracket.
    // A value-position sret call allocas a result temp inside the call; bracket it
    // (like a materializing arg) so a call in a loop reuses the stack slot.
    bool materializes = isSretReturn(call.return_type) && sret_dst.empty();
    for (size_t i = 0; i < call.children.size(); i++)
        if (argMaterializes(*call.children[i], call.param_types[i])) {
            materializes = true;
            break;
        }
    std::string sp;
    if (materializes) {
        sp = newTmp("sp");
        out << "  " << sp << " = call ptr @llvm.stacksave.p0()\n";
    }
    std::vector<std::pair<std::string, std::string>> arg_vals;
    arg_vals.reserve(call.children.size());
    for (size_t i = 0; i < call.children.size(); i++) {
        ast::Node const& arg = *call.children[i];
        widen::TypeRef dest = call.param_types[i];
        if (isValueByRef(arg, dest)) {
            widen::TypeRef pointee = widen::get(widen::strip(dest)).pointee;
            bool types_match =
                widen::deepStrip(arg.inferred_type) == widen::deepStrip(pointee);
            // A CLASS lvalue always passes BY ADDRESS — exact type, or a DERIVED->BASE
            // upcast (an inherited method / operator whose param is typed as the base).
            // The base IS the derived's slot-0 sub-object, so the address is IDENTICAL:
            // no adjustment, and NO temp. Materializing one would alloca the BASE's layout
            // and store the wider DERIVED struct into it — invalid IR. classify is the
            // gatekeeper for which class pairs get here (exact, or a real base chain), so
            // this needs no base-chain walk of its own. A non-class aggregate still needs
            // the exact-type test: an array<->tuple bridge / per-leaf widen genuinely
            // materializes a converted temp.
            bool class_by_addr =
                widen::form(widen::strip(arg.inferred_type)) == widen::Type::Form::kSlid
             && widen::form(widen::strip(pointee)) == widen::Type::Form::kSlid;
            if (isAstLvalue(arg) && (types_match || class_by_addr)) {
                std::string addr = emitLvalueAddr(arg, syms, pool, out, diag);
                arg_vals.push_back({"ptr", addr});
                continue;
            }
            std::string pll = llvmForRef(pointee);
            std::string slot = newTmp("argtmp");
            out << "  " << slot << " = alloca " << pll << "\n";
            // FILL the by-pointer pass temp through the ONE funnel: emitInitFill
            // orchestrates the whole-value store (types_match) AND the per-leaf
            // aggregate widen (the array<->tuple bridge / emitImplicitAggregateConvert)
            // that this site used to hand-roll. NO dtor / registration — the temp is a
            // transient, unnamed pass slot freed by the stacksave/stackrestore bracket
            // (not a scope dtor), so emitConstructed is deliberately NOT called.
            emitInitFill(slot, pointee, pll, arg, /*is_move=*/false,
                         syms, pool, out, diag);
            arg_vals.push_back({"ptr", slot});
            continue;
        }
        std::string val = emitExpr(arg, syms, pool, out, diag, dest);
        std::string llty = llvmForRef(dest);
        arg_vals.push_back({llty, std::move(val)});
    }
    // A nested-function call passes each capture by reference: the host
    // variable's alloca address (already a ptr in the host's SymTab).
    for (int cid : call.captures) {
        auto it = syms.find(cid);
        if (it != syms.end()) {
            arg_vals.push_back({"ptr", it->second.alloca_name});
        }
    }
    // VIRTUAL DISPATCH: load the vtable pointer at offset 0 of the receiver (arg 0),
    // index the method's slot, load the function pointer, and call THROUGH it. Otherwise
    // the callee is the static symbol `@<name>`.
    std::string callee = call.indirect ? indirect_callee : "@" + call.name;
    if (call.vtable_slot >= 0 && !arg_vals.empty()) {
        std::string self = arg_vals[0].second;   // the receiver address (a ptr)
        std::string vp = newTmp("vptr");
        out << "  " << vp << " = load ptr, ptr " << self << "\n";
        std::string vs = newTmp("vslot");
        out << "  " << vs << " = getelementptr inbounds ptr, ptr " << vp
            << ", i32 " << call.vtable_slot << "\n";
        std::string fp = newTmp("vfn");
        out << "  " << fp << " = load ptr, ptr " << vs << "\n";
        callee = fp;
    }
    std::string ret_llty = llvmForRef(call.return_type);
    std::string result;
    if (isSretReturn(call.return_type)) {
        // sret: the callee CONSTRUCTS its result into a caller slot, passed as the
        // leading argument. Use the destination the caller gave (statement intercept)
        // or — in a value position — a fresh temp we load and return by value.
        // A HOOK-bearing return in a value position (an arg / operand, not the rhs of
        // a decl / assign / discarded call) would construct a temp the caller can't
        // destroy from here (no dtor scope) — it leaks / unbalances. Until the
        // desugar lift (inline use -> a temp decl) lands, reject it cleanly rather
        // than miscompile. Assign the call to a variable first.
        if (sret_dst.empty() && (typeNeedsHook(call.return_type, /*ctor=*/true)
                                 || widen::sizeIsDynamic(call.return_type))) {
            diagnostic::report(diag, {call.file_id, call.tok,
                "Returning a class by value in an expression position is not yet "
                "supported — assign the call to a variable first.", {}});
        }
        std::string slot = sret_dst;
        if (slot.empty()) {
            slot = newTmp("srettmp");
            out << "  " << slot << " = alloca " << ret_llty << "\n";
        }
        out << "  call void " << callee << "(ptr " << slot;
        for (size_t i = 0; i < arg_vals.size(); i++)
            out << ", " << arg_vals[i].first << " " << arg_vals[i].second;
        out << ")\n";
        if (sret_dst.empty()) {
            result = newTmp("call");
            out << "  " << result << " = load " << ret_llty << ", ptr " << slot << "\n";
        }
        if (materializes)
            out << "  call void @llvm.stackrestore.p0(ptr " << sp << ")\n";
        return result;
    }
    out << "  ";
    if (widen::form(call.return_type) != widen::Type::Form::kVoid) {
        result = newTmp("call");
        out << result << " = ";
    }
    out << "call " << ret_llty << " " << callee << "(";
    for (size_t i = 0; i < arg_vals.size(); i++) {
        if (i > 0) out << ", ";
        out << arg_vals[i].first << " " << arg_vals[i].second;
    }
    out << ")\n";
    if (materializes) {
        out << "  call void @llvm.stackrestore.p0(ptr " << sp << ")\n";
    }
    return result;
}

// ── Computed-layout materialization ────────────────────────────────────────
// Every layout fact under the cross-TU convention reduces to
// `constant + Σ mult·size(opaque leaf)` (widen::LayoutExpr). These helpers turn
// that into an i64 VALUE: a plain literal, or a short add/mul instruction
// sequence over the leaves' exported LAYOUT WORDS.
//
// THE LAYOUT WORDS. The COMPLETER of an opaque class exports `@C__$sizeof` (the
// size rounded up to widen::kOpaqueAlign — one word, because sizeof IS the element
// stride), an i64 GLOBAL. No offset is ever exported: an importer addresses only the
// public prefix, by the positional convention. A
// completer that can fold the layout emits the word as constant data; one that
// cannot (owner-computed: its own fields embed another module's size, so the value
// is `constant + another module's word` — no ELF symbol or relocation can hold
// that) emits it zero and fills it from the LAYOUT PREAMBLE, which runs at the top
// of `main` before any code that could read it (globals construct lazily, inside
// main). An importer cannot tell the two apart, so every read is a load.

// Inside `main` (where the preamble's stores live) and inside a layout init (which
// reads words still being computed), a word is NOT invariant; everywhere else it
// is, so LLVM may merge and hoist the loads.
bool g_layout_words_invariant = true;

// This module defines `main`, so it defines the preamble that main calls.
bool g_has_main = false;

std::string emitLayoutWord(std::string const& sym, std::ostream& out) {
    std::string v = newTmp("lw");
    out << "  " << v << " = load i64, ptr " << sym;
    if (g_layout_words_invariant) out << ", !invariant.load !{}";
    out << "\n";
    return v;
}

std::string sizeSymbolValue(widen::TypeRef cls, std::ostream& out) {
    return emitLayoutWord("@" + widen::classSymbol(cls) + "__$sizeof", out);
}

std::string emitLayoutValue(widen::LayoutExpr const& e, std::ostream& out) {
    if (e.terms.empty()) return std::to_string(e.cst);
    std::string acc;
    for (auto const& [leaf, mult] : e.terms) {
        std::string v = sizeSymbolValue(leaf, out);
        if (mult != 1) {
            std::string m = newTmp("szmul");
            out << "  " << m << " = mul i64 " << v << ", " << mult << "\n";
            v = m;
        }
        if (acc.empty()) { acc = v; continue; }
        std::string a = newTmp("szadd");
        out << "  " << a << " = add i64 " << acc << ", " << v << "\n";
        acc = a;
    }
    if (e.cst != 0) {
        std::string a = newTmp("szadd");
        out << "  " << a << " = add i64 " << acc << ", " << e.cst << "\n";
        acc = a;
    }
    return acc;
}

// The byte size of `ty` as an i64 VALUE. A static class/tuple/array keeps llc as
// the layout owner (a GEP-null/ptrtoint constant over its real LLVM type — the
// same fold the old per-class `__$sizeof()` function returned, now inline); an
// opaque class reads the completer's absolute symbol; a computed layout expands
// its convention expression. `round16` rounds up to kOpaqueAlign (the embedding
// stride).
std::string emitSizeValue(widen::TypeRef ty, bool round16, std::ostream& out) {
    widen::TypeRef st = widen::strip(ty);
    widen::Type::Form f = widen::form(st);
    if (widen::sizeIsDynamic(st)) {
        // An opaque leaf has ONE exported size and it is already kOpaqueAlign-
        // rounded, so `round16` has nothing left to ask of it.
        if (f == widen::Type::Form::kSlid && widen::slidOpaque(st))
            return sizeSymbolValue(st, out);
        return emitLayoutValue(widen::layoutSizeExpr(st, round16), out);
    }
    if (f == widen::Type::Form::kSlid || f == widen::Type::Form::kTuple
        || f == widen::Type::Form::kArray) {
        std::string llty = llvmForRef(st);
        // The zero-length <N x i8> vector makes llc do the rounding: it carries
        // kOpaqueAlign alignment and no size, so the wrapper's size IS the
        // operand's rounded up to it.
        if (round16)
            llty = "{ [0 x <" + std::to_string(widen::kOpaqueAlign)
                 + " x i8>], " + llty + " }";
        return "ptrtoint (ptr getelementptr (" + llty
            + ", ptr null, i32 1) to i64)";
    }
    long long sz = widen::typeByteSize(st);
    assert(sz >= 0 && "emitSizeValue: unsized static type");
    if (round16) sz = (sz + widen::kOpaqueAlign - 1)
                    / widen::kOpaqueAlign * widen::kOpaqueAlign;
    return std::to_string(sz);
}

// Storage this TU cannot lower to a real LLVM type — it allocas by runtime/link-
// time size and addresses by byte offsets. Mirrors llvmForRef's placeholder arms:
// an imported opaque class, a computed-layout class (every TU), or a tuple/array
// embedding either. NOT an opaque class in its completer — that one is the real
// struct.
bool dynamicStorage(widen::TypeRef ty) {
    widen::TypeRef st = widen::strip(ty);
    widen::Type::Form f = widen::form(st);
    if (f == widen::Type::Form::kSlid) {
        // Opaque (incl. runtime-layout): dynamic only where imported — the
        // completer's own storage is the real struct, unless not even the
        // completer can fold it (owner-computed).
        if (widen::slidOpaque(st))
            return widen::slidLinkage(st) == widen::Type::Linkage::kDeclare
                || widen::slidOwnerComputed(st);
        return widen::sizeIsDynamic(st);
    }
    if (f == widen::Type::Form::kTuple || f == widen::Type::Form::kArray)
        return widen::sizeIsDynamic(st);
    return false;
}

// The address of slot `k` of a class/tuple at `base` — THE slot-address funnel.
// Two regimes: storage whose own slots embed a dynamic size GEPs by its convention
// offset expression (a class: widen::slidSlotsDynamic — positional, so an
// importer's public prefix and the completer agree); everything else is the
// constant struct GEP.
std::string emitSlotAddr(std::string const& base, widen::TypeRef agg,
                         std::size_t k, std::ostream& out) {
    widen::TypeRef cs = widen::strip(agg);
    widen::Type::Form f = widen::form(cs);
    bool computed = f == widen::Type::Form::kSlid ? widen::slidSlotsDynamic(cs)
                                                  : widen::sizeIsDynamic(cs);
    if (computed) {
        std::string off = emitLayoutValue(widen::layoutSlotOffset(cs, k), out);
        if (off == "0") return base;
        std::string gep = newTmp("slot");
        out << "  " << gep << " = getelementptr i8, ptr " << base
            << ", i64 " << off << "\n";
        return gep;
    }
    std::string gep = newTmp("slot");
    out << "  " << gep << " = getelementptr inbounds " << llvmForRef(cs)
        << ", ptr " << base << ", i32 0, i32 " << k << "\n";
    return gep;
}

// The address of element `idx` (an i64 value string) of an array of `elem` at
// `base` — a typed GEP when the element is statically sized, else a byte GEP at
// the convention stride (the element's 16-rounded size).
std::string emitElemAddr(std::string const& base, widen::TypeRef elem,
                         std::string const& idx, std::ostream& out) {
    if (!widen::sizeIsDynamic(elem)) {
        std::string gep = newTmp("elt");
        out << "  " << gep << " = getelementptr " << llvmForRef(elem)
            << ", ptr " << base << ", i64 " << idx << "\n";
        return gep;
    }
    std::string stride = emitSizeValue(elem, /*round16=*/true, out);
    std::string off = newTmp("eltoff");
    out << "  " << off << " = mul i64 " << idx << ", " << stride << "\n";
    std::string gep = newTmp("elt");
    out << "  " << gep << " = getelementptr i8, ptr " << base
        << ", i64 " << off << "\n";
    return gep;
}

// Compute the address of an array element from a (possibly nested) kIndexExpr.
// Walks the subscript chain to the base array, then emits ONE getelementptr.
// The chain is collected outermost-first, which matches the LLVM nesting (outer
// dim first) — so the source's leftmost (inner) index becomes the LAST GEP
// index, exactly the reversed-dimension layout.
std::string emitElementAddr(ast::Node const& index_expr, SymTab const& syms,
                            strings::Pool& pool, std::ostream& out,
                            diagnostic::Sink& diag, bool allow_partial = false) {
    std::vector<ast::Node const*> chain;   // outermost .. innermost kIndexExpr
    ast::Node const* node = &index_expr;
    while (node->kind == ast::Kind::kIndexExpr) {
        chain.push_back(node);
        node = node->children[0].get();
    }
    // The base is an ADDRESS holding the object: a variable's alloca, or — for a
    // deref `ptr^...` — the pointer VALUE (the object lives at the pointee). The
    // index walk below dispatches on the CURRENT type each step — array dim, tuple/
    // field slot, or iterator (load the sequence pointer, GEP by element) — and
    // advances `cur`. This composes nested arrays (alias-element), arrays of
    // tuples, array-typed tuple slots, AND deref/iterator field access in ANY
    // order, and is where a class `op[]` plugs in. A genuine over-index is caught
    // in classify, so a non-indexable `cur` mid-chain is unreachable here.
    std::string addr;
    widen::TypeRef cur;
    if (node->kind == ast::Kind::kDerefExpr) {
        addr = emitExpr(*node->children[0], syms, pool, out, diag,
                        node->children[0]->inferred_type);
        cur = node->inferred_type;   // the pointee
    } else if (node->kind == ast::Kind::kStringLiteral) {
        // A string literal is storage: its pooled constant's symbol IS its address.
        addr = "@.str_" + std::to_string(strings::add(pool, node->text));
        cur = node->inferred_type;   // const char[N]
    } else {
        assert(node->kind == ast::Kind::kIdentExpr && node->resolved_entry_id >= 0
            && "emitElementAddr: subscript base must be a variable or a deref");
        auto bit = syms.find(node->resolved_entry_id);
        assert(bit != syms.end() && "emitElementAddr: base not in SymTab");
        addr = emitVarAddr(bit->second, out);   // lazy-global gate + storage address
        cur = bit->second.slids_type;
        // Implicit deref for the ARRAY-BY-POINTER param shorthand: `int a[3]`
        // as a parameter has resolved type `int[3]^` (the mungeParamType array
        // arm rewrites it), but the body indexes it WITHOUT an explicit `^`.
        // Load the pointer once at the base; the chain walks the array as usual.
        widen::TypeRef cs0 = widen::strip(cur);
        if (widen::form(cs0) == widen::Type::Form::kPointer) {
            widen::TypeRef pointee = widen::get(cs0).pointee;
            if (widen::form(widen::strip(pointee)) == widen::Type::Form::kArray) {
                std::string loaded = newTmp("aptr");
                out << "  " << loaded << " = load ptr, ptr " << addr << "\n";
                addr = loaded;
                cur = pointee;
            }
        }
    }
    // The FIRST subscript is chain.back(), the LAST is chain.front() (source order).
    for (std::size_t j = chain.size(); j-- > 0; ) {
        ast::Node const& idx_node = *chain[j]->children[1];
        widen::TypeRef cs = widen::strip(cur);
        widen::Type::Form f = widen::form(cs);
        if (f == widen::Type::Form::kIterator) {
            // `addr` holds the sequence pointer — load it, then step through
            // the element-address funnel (typed GEP for a static element, a
            // convention-stride byte GEP for a runtime-sized one).
            std::string ptr = newTmp("itp");
            out << "  " << ptr << " = load ptr, ptr " << addr << "\n";
            std::string idx = emitExpr(idx_node, syms, pool, out, diag,
                                       widen::intern("int64"));
            widen::TypeRef pe = widen::get(cs).pointee;
            addr = emitElemAddr(ptr, pe, idx, out);
            cur = pe;
        } else if (f == widen::Type::Form::kArray) {
            std::string idx = emitExpr(idx_node, syms, pool, out, diag,
                                       widen::intern("int64"));
            std::vector<int> const& dd = widen::get(cs).dims;
            widen::TypeRef sub = (dd.size() <= 1)
                ? widen::get(cs).elem
                : widen::internArray(widen::get(cs).elem,
                      std::vector<int>(dd.begin() + 1, dd.end()));
            if (widen::sizeIsDynamic(cs)) {
                // Dynamic element: byte GEP at the convention stride.
                addr = emitElemAddr(addr, sub, idx, out);
            } else {
                std::string gep = newTmp("elt");
                out << "  " << gep << " = getelementptr inbounds " << llvmForRef(cur)
                    << ", ptr " << addr << ", i64 0, i64 " << idx << "\n";
                addr = gep;
            }
            cur = sub;
        } else if (f == widen::Type::Form::kTuple
                || f == widen::Type::Form::kSlid) {
            // A tuple slot or a class field (a class is a named tuple) -> the
            // slot-address funnel (constant struct GEP / runtime-layout absolute
            // offset symbol / computed-layout convention offset).
            long k = std::strtol(idx_node.text.c_str(), nullptr, 10);
            // Capture BY VALUE: emitSlotAddr's layout walk can intern (arena
            // reallocation would dangle a slots reference).
            std::vector<widen::TypeRef> slots = widen::get(cs).slots;
            assert(k >= 0 && k < static_cast<long>(slots.size())
                && "emitElementAddr: tuple/field slot index out of range");
            addr = emitSlotAddr(addr, cs, static_cast<std::size_t>(k), out);
            cur = slots[k];
        } else {
            assert(false && "emitElementAddr: indexing a non-indexable type "
                            "(classify validates the rank)");
        }
    }
    // A PARTIAL index leaves `cur` an ARRAY (a sub-array slice) — valid only as a
    // store target / address (allow_partial); a value/read context has no scalar.
    // A tuple or scalar `cur` is a complete index (e.g. `a7[0]` -> a tuple value).
    if (widen::form(widen::strip(cur)) == widen::Type::Form::kArray && !allow_partial) {
        diagnostic::report(diag, {index_expr.file_id, index_expr.tok,
            "An array subscript must index every dimension.", {}});
        return "null";
    }
    return addr;
}

// Lockstep aggregate walk for `(Type=expr)` — convert `src_val` (typed `src`)
// into a value of type `dst`. A tuple/array target is built slot-by-slot /
// element-by-element from `undef`; each leaf bottoms out at convertExplicit
// (the scalar value grid). Mirrors classify's checkConvertCompat shape; classify
// has already validated arity/dim/leaf compatibility, so no error path here.
//
// ARENA SAFETY: widen::get returns a reference into the arena's reallocatable
// vector, so an intern* call anywhere downstream can dangle it. A recursive
// emitConvertWalk inside the loop CAN intern (the kArray multi-dim path mints
// an inner-array handle). Capture slots / dims / elem BY VALUE before the loop
// instead of holding `auto const&`.
std::string emitConvertWalk(std::string const& src_val,
                            widen::TypeRef src, widen::TypeRef dst,
                            std::ostream& out) {
    using F = widen::Type::Form;
    widen::TypeRef ds = widen::strip(dst);
    F df = widen::form(ds);
    // Aggregate: walk the destination's slots, extracting the matching source slot.
    // extractvalue's integer index is identical for an LLVM array `[N x T]` and a
    // struct, so the SAME walk converts array <-> tuple at any nesting (cross-form);
    // slot TYPES decompose form-agnostically on each side. (Mirrors
    // emitImplicitAggregateConvert; the leaf op differs — convertExplicit.)
    if (df == F::kTuple || df == F::kArray) {
        int n = cgAggSlotCount(ds);
        std::string src_ll = llvmForRef(src);
        std::string dst_ll = llvmForRef(dst);
        std::string result = "undef";
        for (int i = 0; i < n; i++) {
            widen::TypeRef dSlot = cgAggSlotType(ds, i);
            widen::TypeRef sSlot = cgAggSlotType(widen::strip(src), i);
            std::string slot_ll = llvmForRef(dSlot);
            std::string slot_src = newTmp("extt");
            out << "  " << slot_src << " = extractvalue " << src_ll
                << " " << src_val << ", " << i << "\n";
            std::string slot_conv = emitConvertWalk(slot_src, sSlot, dSlot, out);
            std::string next = newTmp("inst");
            out << "  " << next << " = insertvalue " << dst_ll
                << " " << result << ", " << slot_ll
                << " " << slot_conv << ", " << i << "\n";
            result = next;
        }
        return result;
    }
    // Leaf: scalar value grid. classify guarantees df is kPrimitive here (kVoid
    // / kPointer / kIterator / kSlid are rejected upstream); a regression hits
    // convertExplicit's "non-value destination" assert rather than emitting bad
    // IR silently.
    return widen::convertExplicit(src_val, src, dst, out);
}

// Lockstep aggregate walk for an IMPLICIT assignment with different element
// types — `int dst[N] = int8_src;`, `(int,int) tt = (int8,int8)_var`. Same
// shape as emitConvertWalk; leaves use widen::convert (the implicit widen,
// which REJECTS narrowing / cross-family / sign-change) instead of
// convertExplicit. Classify has pre-validated shape (dims/arity) at every
// composite level; leaf-level narrowing is the only error path here.
//
// ARENA SAFETY: same as emitConvertWalk — capture slots / dims / elem by value
// before the loop (the multi-dim path calls internArray; held `auto const&`
// from widen::get would dangle through the recursion).
// Form-agnostic aggregate decomposition (an array IS a homogeneous tuple): the
// number of top-level slots, and the i-th slot type. ARENA: capture elem / dims
// by value before internArray (a held widen::get ref would dangle on intern).
int cgAggSlotCount(widen::TypeRef t) {
    widen::TypeRef s = widen::strip(t);
    if (widen::form(s) == widen::Type::Form::kTuple) {
        return static_cast<int>(widen::get(s).slots.size());
    }
    std::vector<int> const& dims = widen::get(s).dims;
    return dims.empty() ? 0 : dims[0];
}
widen::TypeRef cgAggSlotType(widen::TypeRef t, int i) {
    widen::TypeRef s = widen::strip(t);
    if (widen::form(s) == widen::Type::Form::kTuple) {
        return widen::get(s).slots[i];
    }
    widen::Type const& a = widen::get(s);
    widen::TypeRef elem = a.elem;                       // copy before any intern
    std::vector<int> rest(a.dims.begin() + 1, a.dims.end());
    return rest.empty() ? elem : widen::internArray(elem, rest);
}


std::string emitImplicitAggregateConvert(std::string const& src_val,
                                          widen::TypeRef src, widen::TypeRef dst,
                                          int file_id, int tok,
                                          std::ostream& out,
                                          diagnostic::Sink& diag) {
    using F = widen::Type::Form;
    widen::TypeRef ds = widen::strip(dst);
    F df = widen::form(ds);
    // Leaf: widen::convert (implicit widen — reports narrowing / cross-family).
    if (df != F::kTuple && df != F::kArray) {
        return widen::convert(src_val, src, dst, file_id, tok, out, diag);
    }
    // Aggregate: walk the destination's slots, extracting the matching source
    // slot (extractvalue's integer index is identical for an LLVM array `[N x T]`
    // and a struct `{...}`, so the SAME walk converts array <-> tuple at any
    // nesting). Slot TYPES decompose form-agnostically on each side.
    int n = cgAggSlotCount(ds);
    std::string src_ll = llvmForRef(src);
    std::string dst_ll = llvmForRef(dst);
    std::string result = "undef";
    for (int i = 0; i < n; i++) {
        widen::TypeRef dSlot = cgAggSlotType(ds, i);
        widen::TypeRef sSlot = cgAggSlotType(widen::strip(src), i);
        std::string slot_ll = llvmForRef(dSlot);
        std::string slot_src = newTmp("iaet");
        out << "  " << slot_src << " = extractvalue " << src_ll
            << " " << src_val << ", " << i << "\n";
        std::string slot_conv = emitImplicitAggregateConvert(
            slot_src, sSlot, dSlot, file_id, tok, out, diag);
        std::string next = newTmp("iait");
        out << "  " << next << " = insertvalue " << dst_ll
            << " " << result << ", " << slot_ll
            << " " << slot_conv << ", " << i << "\n";
        result = next;
    }
    return result;
}

// True if `ty` is, or (for a tuple) transitively contains, a pointer / iterator
// leaf — i.e. a move must null something inside it.
bool typeHasPointer(widen::TypeRef ty) {
    widen::TypeRef s = widen::strip(ty);
    widen::Type::Form f = widen::form(s);
    if (f == widen::Type::Form::kPointer || f == widen::Type::Form::kIterator) {
        return true;
    }
    // A class is a named tuple — recurse its fields the same way.
    if (f == widen::Type::Form::kTuple || f == widen::Type::Form::kSlid) {
        for (widen::TypeRef slot : widen::get(s).slots) {
            if (typeHasPointer(slot)) return true;
        }
        return false;
    }
    if (f == widen::Type::Form::kArray) return typeHasPointer(widen::get(s).elem);
    return false;
}

// An lvalue expression's address: a bare variable is its alloca; an index is
// emitElementAddr; a deref's address is the pointer value it loads.
std::string emitLvalueAddr(ast::Node const& lv, SymTab const& syms,
                           strings::Pool& pool, std::ostream& out,
                           diagnostic::Sink& diag, bool allow_partial) {
    if (lv.kind == ast::Kind::kIdentExpr) {
        auto it = syms.find(lv.resolved_entry_id);
        assert(it != syms.end()
            && "emitLvalueAddr: ident not in SymTab (local nor seeded global)");
        return emitVarAddr(it->second, out);   // lazy-global gate + storage address
    }
    if (lv.kind == ast::Kind::kIndexExpr) {
        // A PARTIAL array index (a sub-array slice) is a valid swap / move operand
        // — the whole-value load/store at the operand's type handles it. The caller
        // opts in (allow_partial); a scalar-context lvalue keeps the full-index rule.
        return emitElementAddr(lv, syms, pool, out, diag, allow_partial);
    }
    assert(lv.kind == ast::Kind::kDerefExpr && "emitLvalueAddr: unsupported lvalue");
    ast::Node const& ptr_expr = *lv.children[0];
    return emitExpr(ptr_expr, syms, pool, out, diag, ptr_expr.inferred_type);
}

// True for a move/swap operand whose storage can be addressed (so a move can
// null its pointer leaves). A literal / addr-of / call / tuple-literal is an
// rvalue with no storage — a move from one is a pure copy.
bool isAstLvalue(ast::Node const& n) {
    return n.kind == ast::Kind::kIdentExpr
        || n.kind == ast::Kind::kIndexExpr
        || n.kind == ast::Kind::kDerefExpr;
}

// ELEMENT WALKS: UNROLL SMALL, LOOP LARGE. Every per-element walk over an array of
// statically-known count (hooks, transfers, swaps, nulling) emits its body through
// here: up to kUnrollLimit elements it is unrolled with constant indices (the old
// shape, and LLVM's own preference at that size); past it, ONE counted loop whose
// body is emitted once with the induction value as the index. `reverse` walks
// n-1 .. 0 (destruction order). The back edge comes from a dedicated LATCH block, so
// a body that itself emits blocks (a nested loop, a branch) keeps the phi valid.
constexpr long kUnrollLimit = 16;
void emitCountedLoop(long n, bool reverse, std::ostream& out,
                     std::function<void(std::string const&)> const& body) {
    if (n <= kUnrollLimit) {
        if (reverse) { for (long i = n; i-- > 0; ) body(std::to_string(i)); }
        else         { for (long i = 0; i < n; i++) body(std::to_string(i)); }
        return;
    }
    std::string pre = newLabel("el_pre"), cnd = newLabel("el_cond");
    std::string bdy = newLabel("el_body"), lat = newLabel("el_latch");
    std::string fin = newLabel("el_end");
    std::string i = newTmp("ei"), nx = newTmp("einext"), cmp = newTmp("ecmp");
    out << "  br label %" << pre << "\n" << pre << ":\n";
    out << "  br label %" << cnd << "\n" << cnd << ":\n";
    out << "  " << i << " = phi i64 [ " << (reverse ? std::to_string(n) : "0")
        << ", %" << pre << " ], [ " << nx << ", %" << lat << " ]\n";
    if (reverse) out << "  " << cmp << " = icmp ugt i64 " << i << ", 0\n";
    else         out << "  " << cmp << " = icmp ult i64 " << i << ", " << n << "\n";
    out << "  br i1 " << cmp << ", label %" << bdy << ", label %" << fin << "\n";
    out << bdy << ":\n";
    std::string idx = i;
    if (reverse) {
        idx = newTmp("eidx");
        out << "  " << idx << " = sub i64 " << i << ", 1\n";
    }
    body(idx);
    out << "  br label %" << lat << "\n" << lat << ":\n";
    out << "  " << nx << " = " << (reverse ? "sub" : "add") << " i64 " << i
        << ", 1\n";
    out << "  br label %" << cnd << "\n" << fin << ":\n";
}

// Is `ty` an aggregate MEMORY value — an array or a tuple (a class always transfers
// through its operator; a scalar is one load/store)?
bool isBlitAggregate(widen::TypeRef ty) {
    widen::Type::Form f = widen::form(widen::strip(ty));
    return f == widen::Type::Form::kArray || f == widen::Type::Form::kTuple;
}

// A POD aggregate transfer from storage to storage: llvm.memcpy of its size, never a
// first-class load + store (the backend splits an aggregate SSA value per element —
// an 8K array costs seconds to tens of seconds of llc). Only for a CLASS-FREE type:
// a class-bearing value transfers per leaf through its operators (the transfer
// invariant).
void emitBlit(std::string const& dst, std::string const& src, widen::TypeRef ty,
              std::ostream& out) {
    std::string sz = emitSizeValue(ty, /*round16=*/false, out);
    out << "  call void @llvm.memcpy.p0.p0.i64(ptr " << dst << ", ptr " << src
        << ", i64 " << sz << ", i1 false)\n";
}

// A POD aggregate exchange: through a stack temp bracketed by stacksave/restore (so a
// swap in a loop doesn't grow the frame).
void emitBlitSwap(std::string const& a, std::string const& b, widen::TypeRef ty,
                  std::ostream& out) {
    std::string sz = emitSizeValue(ty, /*round16=*/false, out);
    std::string sp = newTmp("swsp"), t = newTmp("swtmp");
    out << "  " << sp << " = call ptr @llvm.stacksave.p0()\n";
    out << "  " << t << " = alloca i8, i64 " << sz << ", align 16\n";
    out << "  call void @llvm.memcpy.p0.p0.i64(ptr " << t << ", ptr " << a
        << ", i64 " << sz << ", i1 false)\n";
    out << "  call void @llvm.memcpy.p0.p0.i64(ptr " << a << ", ptr " << b
        << ", i64 " << sz << ", i1 false)\n";
    out << "  call void @llvm.memcpy.p0.p0.i64(ptr " << b << ", ptr " << t
        << ", i64 " << sz << ", i1 false)\n";
    out << "  call void @llvm.stackrestore.p0(ptr " << sp << ")\n";
}

// Is an emitted value text an LLVM CONSTANT (a literal, null, a constant aggregate, a
// global's address) rather than an SSA register?
bool isConstValue(std::string const& v) { return !v.empty() && v[0] != '%'; }

// Is a constant value text all-zero bits? (`-0.0` is not.)
bool isZeroConst(std::string const& v) {
    if (v == "zeroinitializer" || v == "false" || v == "null") return true;
    std::size_t i = 0;
    if (v.size() > 2 && v[0] == '0' && (v[1] == 'x' || v[1] == 'X')) {
        for (i = 2; i < v.size(); i++) if (v[i] != '0') return false;
        return true;
    }
    bool digit = false;
    for (; i < v.size(); i++) {
        char c = v[i];
        if (c == '0') { digit = true; continue; }
        if (c == '.') continue;
        if (c == 'e' || c == 'E') {   // exponent of a zero mantissa: any sign/digits
            for (i++; i < v.size(); i++)
                if (!(std::isdigit(static_cast<unsigned char>(v[i]))
                      || v[i] == '+' || v[i] == '-')) return false;
            break;
        }
        return false;
    }
    return digit;
}

// Module-level constant aggregates a LARGE constant store copies from (`@.agg_N`),
// emitted in the module prologue (function bodies are buffered first).
std::vector<std::pair<std::string, std::string>> g_const_aggs;   // (llvm type, value)
constexpr long long kConstStoreLimit = 64;   // bytes: above it, memset / memcpy

// Store a value into storage. A LARGE constant AGGREGATE (an array, tuple or class
// default fill) is one intrinsic, never a backend-expanded aggregate store: all-zero
// is llvm.memset; otherwise llvm.memcpy from a private constant. Anything else (a
// small or non-constant value) is the plain store.
void emitStoreValue(std::string const& llty, std::string const& val,
                    std::string const& addr, widen::TypeRef ty, std::ostream& out) {
    widen::TypeRef st = widen::strip(ty);
    bool aggregate = isBlitAggregate(st)
                  || widen::form(st) == widen::Type::Form::kSlid;
    long long bytes = aggregate ? widen::staticByteSize(st) : -1;
    if (aggregate && bytes > kConstStoreLimit && isConstValue(val)
        && (val == "zeroinitializer" || val[0] == '{' || val[0] == '[')) {
        if (val == "zeroinitializer") {
            out << "  call void @llvm.memset.p0.i64(ptr " << addr << ", i8 0, i64 "
                << bytes << ", i1 false)\n";
        } else {
            std::string g = "@.agg_" + std::to_string(g_const_aggs.size());
            g_const_aggs.push_back({llty, val});
            out << "  call void @llvm.memcpy.p0.p0.i64(ptr " << addr << ", ptr " << g
                << ", i64 " << bytes << ", i1 false)\n";
        }
        return;
    }
    out << "  store " << llty << " " << val << ", ptr " << addr << "\n";
}

// Null every addressable pointer leaf reachable from `addr` (a value of type
// `ty`): a pointer / iterator leaf gets `store ptr null`; a tuple or array
// recurses into each slot / element that transitively holds a pointer; a
// primitive is left untouched. The address-level GEP recursion handles
// arbitrarily nested tuples and arrays (the move "fancy case", whole-array move).
void emitNullLeaves(std::string const& addr, widen::TypeRef ty,
                    std::ostream& out) {
    widen::TypeRef s = widen::strip(ty);
    widen::Type::Form f = widen::form(s);
    if (f == widen::Type::Form::kPointer || f == widen::Type::Form::kIterator) {
        out << "  store ptr null, ptr " << addr << "\n";
        return;
    }
    // A class is a named tuple: null its fields' pointer leaves the same way.
    if (f == widen::Type::Form::kTuple || f == widen::Type::Form::kSlid) {
        std::vector<widen::TypeRef> slots = widen::get(s).slots;   // copy: no dangle
        for (std::size_t i = 0; i < slots.size(); i++) {
            if (!typeHasPointer(slots[i])) continue;
            emitNullLeaves(emitSlotAddr(addr, s, i, out), slots[i], out);
        }
        return;
    }
    if (f == widen::Type::Form::kArray) {
        // Null each element that has pointer leaves: flat-walk the (row-major
        // contiguous) array and recurse per element. A pointer-free element array
        // (`int[3]`) has nothing to null and is skipped.
        widen::TypeRef elem = widen::get(s).elem;
        if (!typeHasPointer(elem)) return;
        long total = 1;
        for (int d : widen::get(s).dims) total *= d;
        emitCountedLoop(total, /*reverse=*/false, out, [&](std::string const& i) {
            std::string gep = emitElemAddr(addr, elem, i, out);
            emitNullLeaves(gep, elem, out);
        });
        return;
    }
    // Any other form is a leaf with nothing to null: a primitive (the common case).
}

// A whole-value class MOVE: dispatch to the class's move function @<Class>__$move
// (`cs` is stripped, a kSlid class). Every function-return / assignment move of a
// whole class object routes here so a user op<-- runs instead of a raw blit; a class
// without op<-- gets the synthesized default move under the same symbol (run()).
void emitMove(std::string const& dst, std::string const& src, widen::TypeRef cs,
              std::ostream& out) {
    out << "  call void @" << widen::classSymbol(cs) << "__$move(ptr " << dst
        << ", ptr " << src << ")\n";
}

// A whole-value class COPY (assignment): dispatch to @<Class>__$copy — the mirror of
// emitMove for the `=` form. A user op=(Self^) runs instead of a raw blit; a class
// without op= gets the synthesized default copy (whole-value, NO source-null) (run()).
void emitCopy(std::string const& dst, std::string const& src, widen::TypeRef cs,
              std::ostream& out) {
    out << "  call void @" << widen::classSymbol(cs) << "__$copy(ptr " << dst
        << ", ptr " << src << ")\n";
}

// Report (and return true) if a whole-value transfer `op` of `type` would call an
// operator some class held in it has DELETED. Asked at every site that walks a transfer
// per leaf: classify reports the transfers it dispatches, but an aggregate's leaves are
// first visited here.
bool rejectDeletedTransfer(widen::TypeRef type, char const* op, int file_id, int tok,
                           diagnostic::Sink& diag) {
    using F = widen::Type::Form;
    if (!g_deleted_transfers || g_deleted_transfers->empty()) return false;
    widen::TypeRef s = widen::strip(type);
    F f = widen::form(s);
    if (f == F::kSlid) {
        auto it = g_deleted_transfers->find({s, op});
        if (it == g_deleted_transfers->end()) return false;
        diagnostic::Record r = it->second;
        r.file_id = file_id;
        r.tok = tok;
        diagnostic::report(diag, r);
        return true;
    }
    if (f == F::kArray)
        return rejectDeletedTransfer(widen::get(s).elem, op, file_id, tok, diag);
    if (f == F::kTuple)
        for (widen::TypeRef slot : widen::get(s).slots)
            if (rejectDeletedTransfer(slot, op, file_id, tok, diag)) return true;
    return false;
}

// A whole-value COPY / MOVE of a same-typed value from `src` into `dst`, PER LEAF — the
// aggregate analog of emitCopy/emitMove. A CLASS leaf dispatches its op (@__$copy /
// @__$move), so a class element inside a tuple/array runs its operator instead of a byte
// blit (the array↔tuple bridge and POD copies keep the single load/store elsewhere; this
// path is taken only when typeNeedsHook is true — a hook-bearing class is present). A
// tuple recurses per slot, an array flat-walks its elements, and a primitive / pointer
// leaf is load+store'd (a move additionally nulls the source's pointer leaves so it is a
// valid moved-from husk). Mirrors emitNullLeaves' leaf walk.
void emitAggregateTransfer(std::string const& dst, std::string const& src,
                           widen::TypeRef ty, bool is_move, std::ostream& out) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(ty);
    F f = widen::form(s);
    if (f == F::kSlid) {
        if (is_move) emitMove(dst, src, s, out); else emitCopy(dst, src, s, out);
        return;
    }
    // A class-FREE aggregate sub-tree (a POD array / tuple slot beside a class) is one
    // memcpy (+ the move's source-pointer nulling), not a per-leaf walk.
    if ((f == F::kTuple || f == F::kArray) && !widen::hasInPlaceClass(s)
        && !widen::sizeIsDynamic(s)) {
        emitBlit(dst, src, s, out);
        if (is_move) emitNullLeaves(src, s, out);
        return;
    }
    if (f == F::kTuple) {
        std::vector<widen::TypeRef> slots = widen::get(s).slots;   // copy: no dangle
        for (std::size_t i = 0; i < slots.size(); i++) {
            std::string dg = emitSlotAddr(dst, s, i, out);
            std::string sg = emitSlotAddr(src, s, i, out);
            emitAggregateTransfer(dg, sg, slots[i], is_move, out);
        }
        return;
    }
    if (f == F::kArray) {
        widen::TypeRef elem = widen::get(s).elem;
        long total = 1;
        for (int d : widen::get(s).dims) total *= d;
        emitCountedLoop(total, /*reverse=*/false, out, [&](std::string const& i) {
            std::string dg = emitElemAddr(dst, elem, i, out);
            std::string sg = emitElemAddr(src, elem, i, out);
            emitAggregateTransfer(dg, sg, elem, is_move, out);
        });
        return;
    }
    // A primitive / pointer leaf: load + store, and (for a move) null the source leaf.
    std::string ll = llvmForRef(s);
    std::string v = newTmp("lcp");
    out << "  " << v << " = load " << ll << ", ptr " << src << "\n";
    out << "  store " << ll << " " << v << ", ptr " << dst << "\n";
    if (is_move) emitNullLeaves(src, s, out);
}

// A whole-value SWAP of two same-typed lvalues `a`/`b`, PER LEAF — the swap analog of
// emitAggregateTransfer. A CLASS leaf dispatches its op @<Class>__$swap (a user op<-->
// if defined, else the synthesized default exchange), so a class element inside a
// tuple/array runs its operator rather than a byte-blit swap. Taken only when
// typeNeedsHook is true (a hook-bearing class is present); a POD swap keeps the inline
// whole-value exchange at the site.
void emitAggregateSwap(std::string const& a, std::string const& b,
                       widen::TypeRef ty, std::ostream& out) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(ty);
    F f = widen::form(s);
    if (f == F::kSlid) {
        out << "  call void @" << widen::classSymbol(s) << "__$swap(ptr " << a
            << ", ptr " << b << ")\n";
        return;
    }
    // A class-FREE aggregate sub-tree exchanges as one block.
    if ((f == F::kTuple || f == F::kArray) && !widen::hasInPlaceClass(s)
        && !widen::sizeIsDynamic(s)) {
        emitBlitSwap(a, b, s, out);
        return;
    }
    if (f == F::kTuple) {
        std::vector<widen::TypeRef> slots = widen::get(s).slots;   // copy: no dangle
        for (std::size_t i = 0; i < slots.size(); i++) {
            std::string ag = emitSlotAddr(a, s, i, out);
            std::string bg = emitSlotAddr(b, s, i, out);
            emitAggregateSwap(ag, bg, slots[i], out);
        }
        return;
    }
    if (f == F::kArray) {
        widen::TypeRef elem = widen::get(s).elem;
        long total = 1;
        for (int d : widen::get(s).dims) total *= d;
        emitCountedLoop(total, /*reverse=*/false, out, [&](std::string const& i) {
            std::string ag = emitElemAddr(a, elem, i, out);
            std::string bg = emitElemAddr(b, elem, i, out);
            emitAggregateSwap(ag, bg, elem, out);
        });
        return;
    }
    // A primitive / pointer leaf: exchange the two values.
    std::string ll = llvmForRef(s);
    std::string va = newTmp("asw"), vb = newTmp("asw");
    out << "  " << va << " = load " << ll << ", ptr " << a << "\n";
    out << "  " << vb << " = load " << ll << ", ptr " << b << "\n";
    out << "  store " << ll << " " << vb << ", ptr " << a << "\n";
    out << "  store " << ll << " " << va << ", ptr " << b << "\n";
}

// `*addr ±= 1` for ONE scalar / iterator leaf at `addr`, typed `leaf`. An iterator
// steps by one ELEMENT (load ptr, GEP ±1, store); a numeric leaf loads, add/sub 1
// (float uses fadd/fsub + 1.0), and stores. Returns the new SSA value (callers that
// discard it — every PPID bump does — ignore it). This is the per-leaf bump shared
// by the scalar and the aggregate (leaf-walk) inc/dec.
std::string emitLeafBump(std::string const& addr, widen::TypeRef leaf_in,
                         std::string const& op, std::ostream& out) {
    // Look through aliases / const: `alias S = char[]` steps like `char[]`.
    widen::TypeRef leaf = widen::strip(leaf_in);
    if (isIteratorType(leaf)) {
        std::string cur = newTmp("itld");
        out << "  " << cur << " = load ptr, ptr " << addr << "\n";
        std::string nv = emitElemAddr(cur, pointeeTypeC(leaf),
                                      op == "++" ? "1" : "-1", out);
        out << "  store ptr " << nv << ", ptr " << addr << "\n";
        return nv;
    }
    std::string llty = llvmForRef(leaf);
    bool flt = isFloatType(leaf);
    std::string cur = newTmp("ld");
    out << "  " << cur << " = load " << llty << ", ptr " << addr << "\n";
    std::string nv = newTmp("inc");
    char const* instr = flt ? (op == "++" ? "fadd" : "fsub")
                            : (op == "++" ? "add" : "sub");
    char const* one = flt ? "1.0" : "1";
    out << "  " << nv << " = " << instr << " " << llty << " " << cur << ", "
        << one << "\n";
    out << "  store " << llty << " " << nv << ", ptr " << addr << "\n";
    return nv;
}

// `*addr ±= 1` over an aggregate (tuple / array) at `addr`: step EVERY leaf. A
// tuple GEPs each slot (`i32 0, i32 i`) and recurses per slot type; an array
// flat-walks its contiguous row-major layout and recurses on the element; a
// scalar / iterator leaf bumps via emitLeafBump. Mirrors emitNullLeaves' walk.
void emitAggBump(std::string const& addr, widen::TypeRef ty,
                 std::string const& op, std::ostream& out) {
    widen::TypeRef s = widen::strip(ty);
    widen::Type::Form f = widen::form(s);
    if (f == widen::Type::Form::kTuple) {
        std::vector<widen::TypeRef> slots = widen::get(s).slots;   // copy: no intern
        for (std::size_t i = 0; i < slots.size(); i++) {
            std::string gep = emitSlotAddr(addr, s, i, out);
            if (widen::form(widen::strip(slots[i])) == widen::Type::Form::kTuple
                || widen::form(widen::strip(slots[i])) == widen::Type::Form::kArray)
                emitAggBump(gep, slots[i], op, out);
            else
                emitLeafBump(gep, slots[i], op, out);
        }
        return;
    }
    // Array: flat-walk all dims (row-major contiguous), recurse on the element.
    widen::TypeRef elem = widen::get(s).elem;            // copy: no intern
    long total = 1;
    for (int d : widen::get(s).dims) total *= d;
    bool elemAgg = widen::form(widen::strip(elem)) == widen::Type::Form::kTuple
                || widen::form(widen::strip(elem)) == widen::Type::Form::kArray;
    for (long i = 0; i < total; i++) {
        std::string gep = emitElemAddr(addr, elem, std::to_string(i), out);
        if (elemAgg) emitAggBump(gep, elem, op, out);
        else         emitLeafBump(gep, elem, op, out);
    }
}

}  // namespace

std::string emitExpr(ast::Node const& expr, SymTab const& syms,
                     strings::Pool& pool, std::ostream& out,
                     diagnostic::Sink& diag,
                     widen::TypeRef dest_type) {
    switch (expr.kind) {
        case ast::Kind::kIntLiteral:
        case ast::Kind::kUintLiteral:
        case ast::Kind::kCharLiteral:
        case ast::Kind::kBoolLiteral: {
            // A literal whose nominal type widens to dest is materialized by direct
            // bit-truncation (the upper-bits case, e.g. ~0x0F nominal uint8 -> int64
            // as -16); the magnitude fit-check would wrongly reject its 0xFF..F0
            // value. A genuine overflow (nominal uint64 -> int64) does NOT widen, so
            // it still reports here. A CHAR literal takes the char-aware check —
            // char matches char, and widens out unsigned; the int-literal check
            // rejects every char dest but 0 (an integer never matches char, except 0).
            if (!widen::nominalWidensTo(expr.nominal_type, dest_type)) {
                if (expr.kind == ast::Kind::kCharLiteral) {
                    widen::checkCharLiteralFits(dest_type, expr.file_id, expr.tok,
                                                diag);
                } else {
                    widen::checkIntLiteralFits(expr.text, dest_type,
                                               expr.file_id, expr.tok, diag);
                }
            }
            return expr.text;
        }
        case ast::Kind::kFloatLiteral: {
            widen::checkFloatLiteralFits(expr.text, dest_type,
                                         expr.file_id, expr.tok, diag);
            // A 32-bit float dest emits the hex bit-pattern (classify sees through
            // a float alias); float64 / no context keeps the decimal form.
            widen::TypeKind fk;
            if (widen::classify(dest_type, fk) && fk.cat == widen::Category::kFloat
                && fk.bits == 32) {
                return float32HexLiteral(expr.text);
            }
            return normalizeFloatLiteral(expr.text);
        }
        case ast::Kind::kStringLiteral: {
            int id = strings::add(pool, expr.text);
            std::string sym = std::string("@.str_") + std::to_string(id);
            // The pooled constant is a GLOBAL, so the symbol is its ADDRESS — which is
            // exactly the value wanted wherever the literal decayed to a `char[]`.
            // But a string literal is typed `const char[N]`, so it can also land in an
            // ARRAY-VALUE position (`char a[6] = "hello"`), and there the caller wants
            // the N bytes, not the address. Load them. Storing the symbol itself was
            // invalid IR ("global variable reference must have pointer type") — the one
            // thing codegen must never emit.
            // Keyed on what the DESTINATION wants, not on what the literal is: the
            // literal is `const char[N]` at every site, but most sites want the pointer
            // it decays to (a `char[]` param, a tuple slot), and classify does not
            // re-infer the node at each of them. dest_type is what emitExpr takes this
            // parameter FOR; falling back to inferred_type covers a context-free position.
            widen::TypeRef want = dest_type != widen::kNoType ? dest_type
                                                              : expr.inferred_type;
            if (widen::form(widen::strip(want)) == widen::Type::Form::kArray) {
                std::string llty = llvmForRef(want);
                std::string tmp = newTmp("strv");
                out << "  " << tmp << " = load " << llty << ", ptr " << sym << "\n";
                return tmp;
            }
            return sym;
        }
        case ast::Kind::kIdentExpr: {
            assert(expr.resolved_entry_id >= 0
                && "emitExpr kIdentExpr: classify did not stamp resolved_entry_id");
            auto it = syms.find(expr.resolved_entry_id);
            assert(it != syms.end()
                && "emitExpr kIdentExpr: entry not in SymTab (local nor seeded global)");
            std::string vaddr = emitVarAddr(it->second, out);   // gate + address
            std::string tmp = newTmp("ld");
            out << "  " << tmp << " = load " << it->second.llvm_type
                << ", ptr " << vaddr << "\n";
            return widen::convert(tmp, it->second.slids_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kNullptrLiteral:
            // The typeless null; every pointer type is LLVM `ptr`.
            return "null";
        case ast::Kind::kAddrOfExpr: {
            // `^lvalue` — its address (a ptr). For a bare variable that is its
            // alloca register; for `^arr[i]` it is the element GEP (an iterator).
            assert(expr.children.size() == 1 && "kAddrOfExpr needs 1 operand");
            ast::Node const& operand = *expr.children[0];
            std::string addr;
            if (operand.kind == ast::Kind::kIndexExpr) {
                // `^arr[i]` — the element GEP. A PARTIAL index yields a reference to
                // a SUB-ARRAY slice (`^a3[i]` -> int[2]^), used by a multi-dim
                // for-loop's by-ref binding; allow it.
                addr = emitElementAddr(operand, syms, pool, out, diag,
                                       /*allow_partial=*/true);
            } else {
                // An unlifted CONSTRUCTION operand (`^Class(a)`, e.g. a method receiver
                // in a CONDITION, which the statement-level lift doesn't reach) has no
                // address. Reject it cleanly like every other unlifted construction
                // value position, instead of asserting. (Decl-init / arg / return /
                // statement receivers ARE lifted to a `_$cret` temp and never reach here.)
                if (operand.is_construction) {
                    diagnostic::report(diag, {operand.file_id, operand.tok,
                        "Constructing a class in this position is not yet supported; "
                        "declare a new variable (e.g. 'Class x = Class(...)').", {}});
                    return "null";
                }
                if (operand.kind == ast::Kind::kStringLiteral)   // `^"lit"`: the pool constant
                    return "@.str_" + std::to_string(strings::add(pool, operand.text));
                assert(operand.kind == ast::Kind::kIdentExpr
                    && operand.resolved_entry_id >= 0
                    && "kAddrOfExpr: operand must be a resolved variable");
                auto it = syms.find(operand.resolved_entry_id);
                assert(it != syms.end() && "kAddrOfExpr: operand not in SymTab");
                addr = emitVarAddr(it->second, out);   // gate + storage address
            }
            // `^lvalue` is a `ptr`; honor the destination type so an address taken
            // into an `intptr` lvalue lowers through ptrtoint (ptr->ptr is a no-op,
            // kNoType is "no conversion"). classify rejects ptr->non-intptr scalars.
            return widen::convert(addr, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kIndexExpr: {
            // A tuple / class-field slot read `tup[k]` (a class is a named tuple,
            // so `base.field` lowers here): emit the aggregate value, extract slot
            // k (classify guaranteed k is a constant in range).
            ast::Node const& ibase = *expr.children[0];
            widen::TypeRef ibs = widen::strip(ibase.inferred_type);
            widen::Type::Form ibf = widen::form(ibs);
            // A field of an object whose layout is a LINK-TIME / convention fact here
            // (a runtime-layout import, a computed-layout class, a dynamic tuple)
            // cannot be reached by loading the whole object and extracting slot k —
            // there is no whole object to load, only a runtime-sized blob. Fall
            // through to the address path, which shares the slot-address funnel with
            // the WRITE side, so a read and a write of one field cannot land on
            // different bytes.
            bool ib_runtime = dynamicStorage(ibs);
            // An ADDRESSABLE base (a variable, element, deref — `b.t_`, `p^.f`) also
            // takes the address path: load the ONE slot, not the whole object (an 8K
            // array field beside it would otherwise be loaded and split by llc).
            if (!ib_runtime && !isAstLvalue(ibase)
                && (ibf == widen::Type::Form::kTuple || ibf == widen::Type::Form::kSlid)) {
                std::string agg = emitExpr(ibase, syms, pool, out, diag,
                                           ibase.inferred_type);
                long idx = std::strtol(expr.children[1]->text.c_str(), nullptr, 10);
                std::string llbase = llvmForRef(ibase.inferred_type);
                std::string tmp = newTmp("slot");
                out << "  " << tmp << " = extractvalue " << llbase << " " << agg
                    << ", " << idx << "\n";
                return widen::convert(tmp, expr.inferred_type, dest_type,
                                      expr.file_id, expr.tok, out, diag);
            }
            // `arr[i]` rvalue: address the element, load it. A PARTIAL index yields
            // a SUB-ARRAY value (allow_partial) — the load reads the whole `[N x T]`
            // slice; classify rejects assigning it to a non-matching type.
            std::string addr = emitElementAddr(expr, syms, pool, out, diag,
                                               /*allow_partial=*/true);
            std::string llty = llvmForRef(expr.inferred_type);
            std::string tmp = newTmp("idx");
            out << "  " << tmp << " = load " << llty << ", ptr " << addr << "\n";
            return widen::convert(tmp, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kTupleExpr: {
            // A tuple LITERAL whose TYPE is an array (array-from-tuple, e.g.
            // `return (1,2,3)` for an int[3]) builds an `[N x T]` value, not a tuple
            // struct. The statement arms intercept this via emitArrayFromTuple, but
            // an rvalue position (a return / operand) reaches emitExpr directly — an
            // array has no `.slots`, so falling through would index an empty vector.
            if (widen::form(widen::strip(expr.inferred_type))
                    == widen::Type::Form::kArray) {
                return emitArrayLiteralValue(expr.inferred_type, expr,
                                             syms, pool, out, diag);
            }
            // Build the literal struct `{ t0, t1, ... }` by inserting each slot
            // value into an undef aggregate (value semantics).
            std::string llty = llvmForRef(expr.inferred_type);
            std::vector<widen::TypeRef> slots =
                widen::get(widen::strip(expr.inferred_type)).slots;
            // Every slot's value first (in order), then: all constant -> ONE
            // constant struct (zeroinitializer when all zero); else insertvalue.
            std::vector<std::string> vals;
            bool all_const = true, all_zero = true;
            for (std::size_t i = 0; i < expr.children.size(); i++) {
                // An ARRAY-typed slot built from a tuple literal is an array value
                // (`[N x T]`), not a nested tuple — build it element-wise.
                std::string v;
                if (widen::form(widen::strip(slots[i])) == widen::Type::Form::kArray
                    && expr.children[i]->kind == ast::Kind::kTupleExpr) {
                    v = emitArrayLiteralValue(slots[i], *expr.children[i],
                                              syms, pool, out, diag);
                } else {
                    v = emitExpr(*expr.children[i], syms, pool, out, diag, slots[i]);
                }
                if (!isConstValue(v)) all_const = false;
                else if (!isZeroConst(v)) all_zero = false;
                vals.push_back(v);
            }
            if (all_const && vals.size() == slots.size()) {
                if (all_zero) return "zeroinitializer";
                std::string txt = "{ ";
                for (std::size_t i = 0; i < vals.size(); i++) {
                    if (i) txt += ", ";
                    txt += llvmForRef(slots[i]) + " " + vals[i];
                }
                return txt + " }";
            }
            std::string acc = "undef";
            for (std::size_t i = 0; i < expr.children.size(); i++) {
                std::string const& v = vals[i];
                std::string tmp = newTmp("tup");
                out << "  " << tmp << " = insertvalue " << llty << " " << acc
                    << ", " << llvmForRef(slots[i]) << " " << v << ", " << i << "\n";
                acc = tmp;
            }
            return acc;
        }
        case ast::Kind::kDerefExpr: {
            // `ptr^` rvalue: the operand yields the pointer value (the address);
            // load the pointee from it.
            assert(expr.children.size() == 1 && "kDerefExpr needs 1 operand");
            ast::Node const& operand = *expr.children[0];
            std::string addr = emitExpr(operand, syms, pool, out, diag,
                                        operand.inferred_type);
            std::string llty = llvmForRef(expr.inferred_type);
            std::string tmp = newTmp("deref");
            out << "  " << tmp << " = load " << llty << ", ptr " << addr << "\n";
            return widen::convert(tmp, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kNewExpr: {
            // new T -> malloc(sizeof(T)); new T[n] -> malloc(n * sizeof(T));
            // new(addr) T[n] -> the address itself (no allocation). All yield a
            // `ptr` (the result is T^ / T[]). A single CLASS object is constructed
            // in place (field-init + ctor hook); its size is the runtime __$sizeof().
            widen::TypeRef es = widen::strip(expr.return_type);
            bool is_class = widen::form(es) == widen::Type::Form::kSlid;
            // The SITE string's type: `T` for new T, `T[]` for new T[n].
            widen::TypeRef site_ty = expr.children[0]
                ? widen::internIterator(expr.return_type) : expr.return_type;
            std::string p;
            if (expr.children[1]) {            // placement: result is the address
                ast::Node const& addr = *expr.children[1];
                p = emitExpr(addr, syms, pool, out, diag, addr.inferred_type);
            } else {
                // Element byte size: a class's size is a VALUE — an llc-folded
                // constant for a local layout, the completer's absolute symbol
                // for an imported opaque one, the convention expression for a
                // computed one. Everything else has a compile-time size.
                std::string elem_size;
                if (is_class) {
                    elem_size = emitSizeValue(es, /*round16=*/false, out);
                } else {
                    long long elem = widen::typeByteSize(expr.return_type);
                    // classify rejected an unsized element ("Cannot allocate") and
                    // main short-circuits, so a -1 here means a missed gate.
                    assert(elem >= 0 && "kNewExpr: unsized element reached codegen");
                    elem_size = std::to_string(elem);
                }
                if (expr.children[0]) {        // array: n * elem-size
                    std::string n = emitExpr(*expr.children[0], syms, pool, out,
                                             diag, widen::intern("int64"));
                    // A SIZE-MATCHED initializer (classify typed children[2] as the
                    // `T[k]` array) constructs the WHOLE array through the funnel — the
                    // array<->tuple bridge distributes it element-by-element and runs
                    // each element's ctor. Without one, every element is uniformly
                    // default-constructed.
                    bool whole_init =
                        expr.children.size() > 2 && expr.children[2]
                        && widen::form(widen::strip(expr.children[2]->inferred_type))
                             == widen::Type::Form::kArray;
                    if (is_class) {
                        // A HOOK class prepends an 8-byte count COOKIE so delete can
                        // loop the dtor — and so does any OPAQUE-BEARING element (the
                        // routed obligation: its @C__$dtor must run per element, hooks
                        // or not). This gate and kDeleteStmt's MUST agree, or delete
                        // reads a cookie new[] never wrote. Construction (default-
                        // broadcast or whole-array init) routes through the funnel;
                        // `new` owns no SCOPE dtor (delete frees it), so
                        // register_dtor=false / scope=nullptr.
                        bool dyn = widen::sizeIsDynamic(es);
                        bool needs = typeNeedsHook(es, /*ctor=*/false) || dyn;
                        // The element STRIDE: a static class packs at its LLVM size;
                        // a runtime-sized one at the convention's kOpaqueAlign-
                        // rounded size — the same value emitElemAddr steps by and
                        // the same value sizeof reports, so the allocation covers
                        // every element the index path can reach.
                        std::string stride = dyn
                            ? emitSizeValue(es, /*round16=*/true, out) : elem_size;
                        std::string db = newTmp("nbytes");
                        out << "  " << db << " = mul i64 " << n << ", "
                            << stride << "\n";
                        if (needs) {
                            std::string tot = newTmp("ntot");
                            out << "  " << tot << " = add i64 8, " << db << "\n";
                            std::string mptr = newTmp("newarr");
                            out << "  " << mptr << " = call ptr @" << g_alloc_site_sym << "(i64 " << tot
                                << ", " << allocSiteArg(expr.file_id, expr.tok, "", site_ty, pool)
                                << ")\n";
                            out << "  store i64 " << n << ", ptr " << mptr << "\n";
                            p = newTmp("newdata");
                            out << "  " << p << " = getelementptr i8, ptr " << mptr
                                << ", i64 8\n";
                        } else {
                            p = newTmp("new");
                            out << "  " << p << " = call ptr @" << g_alloc_site_sym << "(i64 " << db
                                << ", " << allocSiteArg(expr.file_id, expr.tok, "", site_ty, pool)
                                << ")\n";
                        }
                        if (whole_init) {
                            widen::TypeRef arrTy = expr.children[2]->inferred_type;
                            emitConstructAt(p, arrTy, llvmForRef(arrTy),
                                            expr.children[2].get(), /*is_move=*/false,
                                            /*sret_in_place=*/false,
                                            /*register_dtor=*/false, /*scope=*/nullptr,
                                            syms, pool, out, diag);
                        } else {
                            // Uniform default: broadcast the one default value into
                            // every slot (evaluate-once), then FINALIZE each element
                            // through emitConstructed (register_dtor=false). A
                            // RUNTIME-SIZED element has no whole value to broadcast
                            // (its LLVM type is the placeholder): each slot is built
                            // through emitConstructAt like the stack local — the
                            // visible-field fill, then the routed @C__$ctor.
                            std::string defv;
                            if (!dyn)
                                defv = emitExpr(*expr.children[2], syms, pool,
                                                out, diag, expr.return_type);
                            std::string ll = llvmForRef(expr.return_type);
                            std::string pre = newLabel("newc_pre");
                            std::string cnd = newLabel("newc_cond");
                            std::string bdy = newLabel("newc_body");
                            std::string fin = newLabel("newc_end");
                            std::string lat = newLabel("newc_latch");
                            out << "  br label %" << pre << "\n";
                            out << pre << ":\n";
                            out << "  br label %" << cnd << "\n";
                            out << cnd << ":\n";
                            std::string i = newTmp("ci");
                            std::string inx = newTmp("cinext");
                            out << "  " << i << " = phi i64 [ 0, %" << pre << " ], [ "
                                << inx << ", %" << lat << " ]\n";
                            std::string cmp = newTmp("ccmp");
                            out << "  " << cmp << " = icmp ult i64 " << i << ", " << n
                                << "\n";
                            out << "  br i1 " << cmp << ", label %" << bdy
                                << ", label %" << fin << "\n";
                            out << bdy << ":\n";
                            std::string elem = emitElemAddr(p, es, i, out);
                            if (dyn) {
                                emitConstructAt(elem, expr.return_type, ll,
                                                expr.children[2].get(),
                                                /*is_move=*/false,
                                                /*sret_in_place=*/false,
                                                /*register_dtor=*/false,
                                                /*scope=*/nullptr, syms, pool, out,
                                                diag);
                            } else {
                                out << "  store " << ll << " " << defv << ", ptr "
                                    << elem << "\n";
                                emitConstructed(elem, expr.return_type,
                                                /*register_dtor=*/false,
                                                /*scope=*/nullptr, out);
                            }
                            // the back edge leaves a LATCH: the body may emit blocks
                            // (an element's hook walk can loop).
                            out << "  br label %" << lat << "\n" << lat << ":\n";
                            out << "  " << inx << " = add i64 " << i << ", 1\n";
                            out << "  br label %" << cnd << "\n";
                            out << fin << ":\n";
                        }
                    } else {
                        std::string mul = newTmp("nbytes");
                        out << "  " << mul << " = mul i64 " << n << ", "
                            << elem_size << "\n";
                        p = newTmp("new");
                        out << "  " << p << " = call ptr @" << g_alloc_site_sym << "(i64 " << mul
                            << ", " << allocSiteArg(expr.file_id, expr.tok, "", site_ty, pool)
                            << ")\n";
                        if (whole_init) {
                            // A POD array with a size-matched initializer: the bridge
                            // fills the slots (no hooks, no dtor).
                            widen::TypeRef arrTy = expr.children[2]->inferred_type;
                            emitConstructAt(p, arrTy, llvmForRef(arrTy),
                                            expr.children[2].get(), /*is_move=*/false,
                                            /*sret_in_place=*/false,
                                            /*register_dtor=*/false, /*scope=*/nullptr,
                                            syms, pool, out, diag);
                        }
                    }
                } else {
                    p = newTmp("new");
                    out << "  " << p << " = call ptr @" << g_alloc_site_sym << "(i64 " << elem_size
                        << ", " << allocSiteArg(expr.file_id, expr.tok, "", site_ty, pool)
                        << ")\n";
                }
            }
            // A single class object is constructed in place THROUGH THE FUNNEL:
            // emitConstructAt fills from the construction tuple (children[2]) and runs
            // the ctor hooks — the SAME construct path as a var-decl / sret / global,
            // so no site-specific fill/hooks duplication. `new` owns no SCOPE dtor
            // (delete frees it), so register_dtor=false / scope=nullptr. An ABSENT init
            // default-constructs (ctor still runs) rather than leaving raw memory.
            // (The array forms above route through the funnel too: a whole-array
            // emitConstructAt for a size-matched initializer, emitConstructed per
            // element for the uniform-default broadcast.)
            if (is_class && !expr.children[0]) {
                ast::Node const* init = (expr.children.size() > 2 && expr.children[2])
                    ? expr.children[2].get() : nullptr;
                emitConstructAt(p, expr.return_type, llvmForRef(expr.return_type),
                                init, /*is_move=*/false, /*sret_in_place=*/false,
                                /*register_dtor=*/false, /*scope=*/nullptr,
                                syms, pool, out, diag);
            }
            return widen::convert(p, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kCastExpr: {
            // `<Type^> operand` — reinterpret. Emit the operand at its own type,
            // convert it to the cast target (a ptrtoint/inttoptr only at the
            // intptr boundary; ptr↔ptr is a no-op under opaque `ptr`), then flex
            // into the surrounding dest_type (target → dest is itself a no-op for
            // a pointer lvalue, or a ptr/intptr bridge).
            assert(expr.children.size() == 1 && "kCastExpr needs 1 operand");
            ast::Node const& operand = *expr.children[0];
            std::string v = emitExpr(operand, syms, pool, out, diag,
                                     operand.inferred_type);
            v = widen::convert(v, operand.inferred_type, expr.inferred_type,
                               expr.file_id, expr.tok, out, diag);
            return widen::convert(v, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kConvertExpr: {
            // `(Type=operand)` value conversion. Scalar target: emit the operand
            // and apply the explicit grid (trunc/ext/fp<->int/sign reinterpret
            // /nonzero test). Tuple/array target: walk the aggregate in lockstep
            // — at each slot/element pair, extractvalue from the source, recurse
            // (so a tuple slot may itself be a tuple/array), insertvalue into
            // the result. Leaves bottom out at convertExplicit.
            assert(expr.children.size() == 1 && "kConvertExpr needs 1 operand");
            ast::Node const& operand = *expr.children[0];
            // A `Type(value)` primitive TEMPORARY: emit the operand against the TARGET so
            // a literal is fit-checked against it (`int32(0x8000_0000)` rejects), and WIDEN
            // a narrower source up — never the truncating conversion grid.
            if (expr.is_temp_init) {
                // emitExpr against the target both fit-checks a literal AND widens a
                // narrower source up to the target, returning a value OF the target.
                std::string tv = emitExpr(operand, syms, pool, out, diag,
                                          expr.inferred_type);
                return widen::convert(tv, expr.inferred_type, dest_type,
                                      expr.file_id, expr.tok, out, diag);
            }
            std::string v = emitExpr(operand, syms, pool, out, diag,
                                     operand.inferred_type);
            v = emitConvertWalk(v, operand.inferred_type, expr.inferred_type, out);
            return widen::convert(v, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kUnaryExpr:
            return emitUnary(expr, syms, pool, out, diag, dest_type);
        case ast::Kind::kBinaryExpr:
            return emitBinary(expr, syms, pool, out, diag, dest_type);
        case ast::Kind::kCallExpr: {
            // A `Class(args)` construction reaching here as a VALUE was not lifted to
            // a temp by desugar — it sits in a position the lift doesn't cover (an
            // if/while condition, a store/move/swap operand). Reject it cleanly with
            // an attributed message rather than falling into emitCall's arity assert
            // (a construction has no function param list). Statement / decl-init /
            // arg / method-receiver positions ARE lifted and never reach here.
            if (expr.is_construction) {
                diagnostic::report(diag, {expr.file_id, expr.tok,
                    "Constructing a class in this position is not yet supported; "
                    "declare a new variable (e.g. 'Class x = Class(...)').", {}});
                return "0";
            }
            // `sizeof(Class)` — classify rewrote it to this call shape with the
            // class handle in param_types[0]. The size is a VALUE now (an llc
            // constant / absolute-symbol relocation / convention expression),
            // not a per-class function call.
            if (expr.children.empty() && expr.param_types.size() == 1
                && expr.name.size() > 9
                && expr.name.compare(expr.name.size() - 9, 9, "__$sizeof") == 0) {
                // SIZEOF IS THE ELEMENT STRIDE. The two must be the same number or
                // every hand-rolled container is wrong: vector.sl allocates
                // `sizeof(T) * n` bytes and then indexes through `T[]`, which steps
                // by the stride. They agree for a statically-sized type; for a
                // dynamically-sized one the stride is the kOpaqueAlign-rounded size,
                // so sizeof must round too. Same expression the iterator-difference
                // divisor uses, for the same reason.
                widen::TypeRef sz_ty = widen::strip(expr.param_types[0]);
                std::string v = emitSizeValue(sz_ty,
                                              widen::sizeIsDynamic(sz_ty), out);
                return widen::convert(v, expr.return_type, dest_type,
                                      expr.file_id, expr.tok, out, diag);
            }
            assert(widen::form(expr.return_type) != widen::Type::Form::kVoid
                && "emitExpr kCallExpr: classify should have rejected void call-as-value");
            std::string r = emitCall(expr, syms, pool, out, diag);
            return widen::convert(r, expr.return_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        }
        case ast::Kind::kFuncAddrExpr:
            // A function's address is its symbol — a `ptr` constant.
            return widen::convert("@" + expr.name, expr.inferred_type, dest_type,
                                  expr.file_id, expr.tok, out, diag);
        case ast::Kind::kSeqExpr: {
            // Children emit in order. The value_index child is the result
            // (widened into dest_type); the rest run for effect — bumps, or a
            // PPID address-once binding (`_$lv = ^leaf`) carried as a
            // kVarDeclStmt so a complex post-inc captures its leaf address at the
            // read point, inside this (possibly short-circuited) subtree.
            assert(expr.value_index >= 0
                && expr.value_index < static_cast<int>(expr.children.size())
                && "kSeqExpr: value_index out of range");
            std::size_t vi = static_cast<std::size_t>(expr.value_index);
            SeqTemps temps;
            emitSeqEffects(expr, 0, vi, temps, syms, pool, out, diag);
            std::string result =
                emitExpr(*expr.children[vi], syms, pool, out, diag, dest_type);
            emitSeqEffects(expr, vi + 1, expr.children.size(), temps,
                           syms, pool, out, diag);
            emitSeqTeardown(temps, out);
            return result;
        }
        case ast::Kind::kBumpExpr: {
            // `lvalue = lvalue ± 1`; the returned register (the new value) is
            // discarded by the enclosing seq. Two forms share the int/float/
            // iterator logic below, differing only in the leaf's ADDRESS and TYPE:
            //   scalar  — resolved_entry_id names a variable; addr = its alloca.
            //   complex — children[0] (the `_$lv` reference) loads to the leaf
            //             address; the leaf type rides on inferred_type.
            std::string addr;
            widen::TypeRef leaf;
            if (!expr.children.empty()) {
                addr = emitExpr(*expr.children[0], syms, pool, out, diag,
                                widen::kNoType);
                leaf = expr.inferred_type;
            } else {
                assert(expr.resolved_entry_id >= 0 && "kBumpExpr: missing entry");
                auto it = syms.find(expr.resolved_entry_id);
                assert(it != syms.end() && "kBumpExpr: entry not in SymTab");
                addr = it->second.alloca_name;
                leaf = it->second.slids_type;
            }
            // A tuple / array steps EVERY leaf (numeric ±1, iterator one element),
            // recursively — the per-leaf bump is the same as a scalar's. Its value
            // is discarded (the read node carries the phrase's value), so return "".
            widen::Type::Form lf = widen::form(widen::strip(leaf));
            if (lf == widen::Type::Form::kTuple || lf == widen::Type::Form::kArray) {
                emitAggBump(addr, leaf, expr.text, out);
                return "";
            }
            return emitLeafBump(addr, leaf, expr.text, out);
        }
        case ast::Kind::kPreIncExpr:
        case ast::Kind::kPostIncExpr:
            assert(false && "emitExpr: inc/dec survived desugar's PPID pass");
            __builtin_unreachable();
        case ast::Kind::kProgram:
        case ast::Kind::kFunctionDef:
        case ast::Kind::kFunctionDecl:
        case ast::Kind::kVarDeclStmt:
        case ast::Kind::kAssignStmt:
        case ast::Kind::kAugAssignStmt:
        case ast::Kind::kStoreStmt:
        case ast::Kind::kMoveStmt:
        case ast::Kind::kSwapStmt:
        case ast::Kind::kDestructureStmt:
        case ast::Kind::kDeleteStmt:
        case ast::Kind::kDtorCallStmt:
        case ast::Kind::kCallStmt:
        case ast::Kind::kExprStmt:
        case ast::Kind::kReturnStmt:
        case ast::Kind::kBlockStmt:
        case ast::Kind::kIfStmt:
        case ast::Kind::kWhileStmt:
        case ast::Kind::kDoWhileStmt:
        case ast::Kind::kForLongStmt:
        case ast::Kind::kBreakStmt:
        case ast::Kind::kContinueStmt:
        case ast::Kind::kGlobalScopeStmt:
        case ast::Kind::kSwitchStmt:
        case ast::Kind::kCaseClause:
        case ast::Kind::kParam:
            assert(false && "emitExpr: reached statement-kind node");
            __builtin_unreachable();
    }
    assert(false && "emitExpr: unhandled ast::Kind");
    __builtin_unreachable();
}

namespace {

bool endsInReturn(std::vector<std::unique_ptr<ast::Node>> const& stmts);
bool endsInReturnNode(ast::Node const& s);
bool endsTerminated(std::vector<std::unique_ptr<ast::Node>> const& stmts);
bool endsTerminatedNode(ast::Node const& s);
bool containsBreak(ast::Node const& s);

// The nearest enclosing loop's branch targets, threaded through emitStmt so a
// break/continue (possibly nested inside if-arms/blocks) reaches the right
// blocks. nullptr outside any loop (resolve already rejected break/continue
// there). continue -> header (re-test), break -> exit (after the loop).
struct DtorScope;   // fwd

struct LoopCtx {
    std::string header_label;
    std::string exit_label;
    LoopCtx const* outer = nullptr;   // enclosing loop/switch — a labeled/numbered
                                      // break/continue walks `loop_levels` hops out
    DtorScope const* scope = nullptr; // the scope active OUTSIDE this loop — a
                                      // break/continue destroys every scope it
                                      // unwinds down to (but not including) this one
};

// A live destructible: the address of a class instance + the class name (its
// dtor symbol is `<class>__$dtor`). Tracked per lexical scope, destroyed in
// REVERSE declaration order on every exit (the destructor-balance invariant).
// A scope-exit destruction. Normally a class instance at `addr` of `type`; but a
// non-empty `call_symbol` instead emits `call void @<call_symbol>()` — used to run
// the global dtor registry (`__$global_dtor_all`) when the `global;` scope exits.
struct DtorObj { std::string addr; widen::TypeRef type; std::string call_symbol; };
struct DtorScope {
    std::vector<DtorObj> objs;
    DtorScope const* outer = nullptr;
};

// Does this type run ctor (or dtor) hooks — a hook-bearing class, or an array /
// tuple CONTAINING one (recursive)?
bool typeNeedsHook(widen::TypeRef t, bool ctor) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(t);
    F f = widen::form(s);
    if (f == F::kSlid)  return ctor ? widen::get(s).needs_ctor : widen::get(s).needs_dtor;
    if (f == F::kArray) return typeNeedsHook(widen::get(s).elem, ctor);
    if (f == F::kTuple) {
        for (widen::TypeRef slot : widen::get(s).slots)
            if (typeNeedsHook(slot, ctor)) return true;
    }
    return false;
}

// A non-primitive return value is passed via a caller-provided slot (sret): the
// function returns void and CONSTRUCTS the result into `%sret.in`. This is ALWAYS
// used for an array / tuple / class return. A HOOK-bearing return additionally
// needs the caller-side temp + default-move + dtor dance (typeNeedsHook gates that
// at the statement intercepts); a POD aggregate just flows through the value path
// (alloca a temp, call into it, load) — behavior-neutral vs the old by-value ABI.
bool isSretReturn(widen::TypeRef t) {
    using F = widen::Type::Form;
    F f = widen::form(widen::strip(t));
    return f == F::kArray || f == F::kTuple || f == F::kSlid;
}

// The element type of an array with the OUTERMOST dim stripped (the per-element
// type the hook walk recurses on).
widen::TypeRef arrayElemOf(widen::TypeRef arr) {
    widen::Type const& a = widen::get(widen::strip(arr));
    if (a.dims.size() <= 1) return a.elem;
    return widen::internArray(a.elem,
                              std::vector<int>(a.dims.begin() + 1, a.dims.end()));
}

// Itanium recursive descent. Construct: DISPATCH. A class object routes to its
// COMPLETE constructor @<Name>__$ctor (field/base ctors + vtable stamp + user body,
// materialized once per class — emitClassCtorBody). An array / tuple has no method,
// so its hook-carrying elements / slots are built in place, recursing until a class
// leaf reaches its complete ctor. Memory is already laid down (field-init); this
// runs the HOOKS.
// `in_ctor_body` marks the walk INSIDE a class's complete ctor body (@C__$ctor):
// that symbol is ONE definition shared by every TU, and no site fill precedes it —
// so an opaque slot there must be COMPLETELY constructed (@Op__$ctor: default-fill
// + hooks) in every TU, never the role-split $pctor a site walk uses.
void emitConstructHooks(std::string const& addr, widen::TypeRef type,
                        std::ostream& out, bool in_ctor_body) {
    widen::TypeRef cs = widen::strip(type);
    widen::Type const& ct = widen::get(cs);
    if (ct.form == widen::Type::Form::kArray) {
        int n = ct.dims[0];   // capture before arrayElemOf interns (dangles ct)
        widen::TypeRef et = arrayElemOf(cs);
        // A dynamic (opaque-bearing) element is ALWAYS routed — its construction
        // obligation exists even hook-less (the POD-opaque rule: an importer
        // cannot fill fields it can't see).
        if (typeNeedsHook(et, true) || widen::sizeIsDynamic(et)) {
            emitCountedLoop(n, /*reverse=*/false, out, [&](std::string const& i) {
                std::string gep = emitElemAddr(addr, et, i, out);
                emitConstructHooks(gep, et, out, in_ctor_body);
            });
        }
        return;
    }
    if (ct.form == widen::Type::Form::kSlid) {
        // An OPAQUE class at a SITE dispatches by TU ROLE. The importer's storage is
        // runtime-sized and its fields are invisible, so it calls @C__$ctor (which
        // default-fills them). The completer filled the fields at the site (known
        // layout), so it calls @C__$pctor — the hook body only. INSIDE a complete
        // ctor body there is no site: always the complete @C__$ctor.
        if (widen::slidOpaque(cs)) {
            char const* suffix =
                (in_ctor_body
                 || widen::slidLinkage(cs) == widen::Type::Linkage::kDeclare)
                    ? "__$ctor" : "__$pctor";
            out << "  call void @" << widen::classSymbol(cs) << suffix << "(ptr "
                << addr << ")\n";
            return;
        }
        // Only a NON-TRIVIAL class has a complete ctor (the synthesis in run() gates
        // on the same predicate); a trivial class constructs nothing.
        if (typeNeedsHook(cs, /*ctor=*/true))
            out << "  call void @" << widen::classSymbol(cs) << "__$ctor(ptr "
                << addr << ")\n";
        return;
    }
    // a tuple: construct each hook-carrying slot
    emitSlotCtors(addr, cs, out, in_ctor_body);
}

// Construct each hook-carrying slot of a class / tuple in place (declaration order —
// the base subobject is field 0, so it constructs first).
void emitSlotCtors(std::string const& addr, widen::TypeRef cs, std::ostream& out,
                   bool in_ctor_body) {
    std::vector<widen::TypeRef> slots = widen::get(cs).slots;  // copy: recursion may intern
    for (std::size_t i = 0; i < slots.size(); i++) {
        // A dynamic (opaque-bearing) slot is ALWAYS routed, hooks or not — the
        // POD-opaque rule extended to fields.
        if (typeNeedsHook(slots[i], true) || widen::sizeIsDynamic(slots[i])) {
            std::string gep = emitSlotAddr(addr, cs, i, out);
            emitConstructHooks(gep, slots[i], out, in_ctor_body);
        }
    }
}

// The BODY of @<Name>__$ctor: construct each hook-carrying field (base at slot 0
// first), stamp this class's vtable — before the user body runs, so a virtual call
// inside the ctor already dispatches here, and independent of whether a user ctor
// exists — then run the user ctor body @<Name>__$ctor__impl (present only when the
// author defined `_()`).
void emitClassCtorBody(std::string const& addr, widen::TypeRef cs,
                       std::ostream& out) {
    bool has_ctor = widen::get(cs).has_ctor;   // capture before emitSlotCtors interns
    // in_ctor_body: this IS the shared complete ctor — an opaque slot gets its
    // COMPLETE @Op__$ctor here (no site fill precedes this symbol in any TU).
    emitSlotCtors(addr, cs, out, /*in_ctor_body=*/true);
    if (g_vtable_syms.count(widen::classSymbol(cs)))
        out << "  store ptr @" << widen::classSymbol(cs) << "__$vtable, ptr "
            << addr << "\n";
    if (has_ctor)
        out << "  call void @" << widen::classSymbol(cs)
            << "__$ctor__impl(ptr " << addr << ")\n";
}

// Destruct: DISPATCH — the mirror of construction. A class object routes to its
// COMPLETE destructor @<Name>__$dtor (vtable stamp + user body + reverse field/base
// teardown — emitClassDtorBody), which sits at vtable slot 0 so `delete base_ptr`
// runs the most-derived chain. An array / tuple tears its elements / slots down in
// REVERSE in place, recursing until a class leaf reaches its complete dtor.
void emitDestructHooks(std::string const& addr, widen::TypeRef type,
                       std::ostream& out) {
    widen::TypeRef cs = widen::strip(type);
    widen::Type const& ct = widen::get(cs);
    if (ct.form == widen::Type::Form::kArray) {
        int n = ct.dims[0];   // capture before arrayElemOf interns (dangles ct)
        widen::TypeRef et = arrayElemOf(cs);
        // Dynamic element: always routed (mirrors emitConstructHooks).
        if (typeNeedsHook(et, false) || widen::sizeIsDynamic(et)) {
            emitCountedLoop(n, /*reverse=*/true, out, [&](std::string const& i) {
                std::string gep = emitElemAddr(addr, et, i, out);
                emitDestructHooks(gep, et, out);
            });
        }
        return;
    }
    if (ct.form == widen::Type::Form::kSlid) {
        // Only a NON-TRIVIAL class has a complete dtor (the synthesis in run() gates
        // on the same predicate); a trivial class destructs nothing. An OPAQUE class
        // ALWAYS routes through @C__$dtor — the importer can't see whether it has hidden
        // fields to tear down, so destruction is uniform across both TUs (unlike
        // construction, which splits $ctor vs $pctor).
        if (typeNeedsHook(cs, /*ctor=*/false) || widen::slidOpaque(cs))
            out << "  call void @" << widen::classSymbol(cs) << "__$dtor(ptr "
                << addr << ")\n";
        return;
    }
    emitSlotDtors(addr, cs, out);   // a tuple: tear down each hook-carrying slot
}

// Tear down each hook-carrying slot of a class / tuple in REVERSE declaration order
// (the base subobject, field 0, is torn down last — the vptr "downgrades" toward the
// root, the C++ rule).
void emitSlotDtors(std::string const& addr, widen::TypeRef cs, std::ostream& out) {
    std::vector<widen::TypeRef> slots = widen::get(cs).slots;  // copy: recursion may intern
    for (std::size_t i = slots.size(); i-- > 0; ) {
        // Dynamic slot: always routed (mirrors emitSlotCtors).
        if (typeNeedsHook(slots[i], false) || widen::sizeIsDynamic(slots[i])) {
            std::string gep = emitSlotAddr(addr, cs, i, out);
            emitDestructHooks(gep, slots[i], out);
        }
    }
}

// The BODY of @<Name>__$dtor: re-stamp this class's vtable BEFORE the dtor body runs
// (so a virtual call from the destructor dispatches to THIS class, never a
// more-derived override whose part is already gone), run the user dtor body
// @<Name>__$dtor__impl (present only when the author defined `~()`), then tear down
// fields in reverse.
void emitClassDtorBody(std::string const& addr, widen::TypeRef cs,
                       std::ostream& out) {
    bool has_dtor = widen::get(cs).has_dtor;   // capture before emitSlotDtors interns
    if (g_vtable_syms.count(widen::classSymbol(cs)))
        out << "  store ptr @" << widen::classSymbol(cs) << "__$vtable, ptr "
            << addr << "\n";
    if (has_dtor)
        out << "  call void @" << widen::classSymbol(cs)
            << "__$dtor__impl(ptr " << addr << ")\n";
    emitSlotDtors(addr, cs, out);
}

// Emit the destructors for ONE scope, in reverse declaration order.
void emitScopeDtors(DtorScope const& s, std::ostream& out) {
    for (auto it = s.objs.rbegin(); it != s.objs.rend(); ++it) {
        if (!it->call_symbol.empty())
            out << "  call void @" << it->call_symbol << "()\n";
        else
            emitDestructHooks(it->addr, it->type, out);
    }
}

// Emit dtors for every scope from `from` up to but NOT including `stop`
// (innermost first). `stop == nullptr` unwinds the whole chain (a return).
void emitUnwindDtors(DtorScope const* from, DtorScope const* stop,
                     std::ostream& out) {
    for (DtorScope const* s = from; s && s != stop; s = s->outer) {
        emitScopeDtors(*s, out);
    }
}

// Collect an array's ELEMENT value-nodes from a tuple literal, descending exactly
// dims.size() levels (the ARRAY dims). At that depth each node is one element,
// taken WHOLE — a scalar, or a tuple for a tuple element (NOT flattened). Mirrors
// classify's collectArrayElementNodes (classify validated the shape).
void collectArrayElementNodesAst(ast::Node const& n, std::vector<int> const& dims,
                                 std::size_t i, std::vector<ast::Node const*>& out) {
    if (i == dims.size()) { out.push_back(&n); return; }
    for (auto const& c : n.children) if (c)
        collectArrayElementNodesAst(*c, dims, i + 1, out);
}

// Build an `[N x T]` aggregate VALUE from a tuple literal — for an array-typed
// TUPLE SLOT, which needs the array as an SSA value (not stored into an alloca).
// Element-aware like emitArrayFromTuple; the flat index decomposes into the dim
// indices so a multi-dim slot inserts at the right nested position.
std::string emitArrayLiteralValue(widen::TypeRef arrType, ast::Node const& rhs,
                                  SymTab const& syms, strings::Pool& pool,
                                  std::ostream& out, diagnostic::Sink& diag) {
    widen::Type const& at = widen::get(widen::strip(arrType));
    widen::TypeRef elem = at.elem;
    std::vector<int> dims = at.dims;
    std::string arr_ll = llvmForRef(arrType);
    std::string elem_ll = llvmForRef(elem);
    std::vector<ast::Node const*> elems;
    collectArrayElementNodesAst(rhs, dims, 0, elems);
    long total = 1;
    for (int d : dims) total *= d;
    assert(static_cast<long>(elems.size()) == total
        && "emitArrayLiteralValue: element count != array size (classify validated)");
    bool elem_array = widen::form(widen::strip(elem)) == widen::Type::Form::kArray;
    // Every element's value first (in order — the evaluation order is unchanged).
    std::vector<std::string> vals;
    vals.reserve(elems.size());
    bool all_const = true, all_zero = true;
    for (std::size_t i = 0; i < elems.size(); i++) {
        // An ARRAY-typed element (a nested array) is built as an array value, not a
        // tuple — recurse; otherwise the leaf scalar / tuple value.
        std::string v = (elem_array && elems[i]->kind == ast::Kind::kTupleExpr)
            ? emitArrayLiteralValue(elem, *elems[i], syms, pool, out, diag)
            : emitExpr(*elems[i], syms, pool, out, diag, elem);
        if (!isConstValue(v)) all_const = false;
        else if (!isZeroConst(v)) all_zero = false;
        vals.push_back(v);
    }
    // ALL CONSTANT (a default fill, a literal table): ONE constant aggregate — never an
    // insertvalue per element. All-zero is `zeroinitializer` (a store site memsets it).
    if (all_const) {
        if (all_zero || vals.empty()) return "zeroinitializer";
        // Nest by dims (outer first): the flat run of `inner` elements per row.
        std::function<std::string(std::size_t, std::size_t&)> build =
            [&](std::size_t d, std::size_t& at) -> std::string {
                std::string txt = "[";
                for (int k = 0; k < dims[d]; k++) {
                    if (k) txt += ", ";
                    if (d + 1 == dims.size()) {
                        txt += elem_ll + " " + vals[at++];
                    } else {
                        std::vector<int> rest(dims.begin() + d + 1, dims.end());
                        txt += llvmForRef(widen::internArray(elem, rest)) + " "
                             + build(d + 1, at);
                    }
                }
                return txt + "]";
            };
        std::size_t at = 0;
        return build(0, at);
    }
    std::string acc = "undef";
    for (std::size_t i = 0; i < elems.size(); i++) {
        std::string const& v = vals[i];
        std::vector<long> ix(dims.size());        // flat index -> dim indices
        long rem = static_cast<long>(i);
        for (int k = static_cast<int>(dims.size()) - 1; k >= 0; k--) {
            ix[k] = rem % dims[k];
            rem /= dims[k];
        }
        std::string tmp = newTmp("arr");
        out << "  " << tmp << " = insertvalue " << arr_ll << " " << acc
            << ", " << elem_ll << " " << v;
        for (long x : ix) out << ", " << x;
        out << "\n";
        acc = tmp;
    }
    return acc;
}

// Initialize / assign an array from a tuple LITERAL, element-wise. Each dims-deep
// node is emitted in the ELEMENT type's context (a scalar flexes/widens; a tuple
// element builds its aggregate) and stored at flat offset i — the array's element
// type drives the GEP stride, so a tuple element stays a `{...}` aggregate.
// An element that physically HOLDS A CLASS recurses through emitInitFill instead —
// see emitTupleFromTuple for why (the transfer invariant).
void emitArrayFromTuple(std::string const& alloca_name, widen::TypeRef arrType,
                        ast::Node const& rhs, bool is_move, SymTab const& syms,
                        strings::Pool& pool, std::ostream& out,
                        diagnostic::Sink& diag) {
    widen::Type const& at = widen::get(widen::strip(arrType));
    widen::TypeRef elem = at.elem;
    std::string elem_ll = llvmForRef(elem);
    bool elem_array = widen::form(widen::strip(elem)) == widen::Type::Form::kArray;
    bool elem_class = widen::hasInPlaceClass(widen::strip(elem));
    std::vector<ast::Node const*> elems;
    collectArrayElementNodesAst(rhs, at.dims, 0, elems);
    for (std::size_t i = 0; i < elems.size(); i++) {
        std::string v;
        if (!elem_class) {
            // A nested ARRAY element is built as an array value (not a tuple).
            v = (elem_array && elems[i]->kind == ast::Kind::kTupleExpr)
                ? emitArrayLiteralValue(elem, *elems[i], syms, pool, out, diag)
                : emitExpr(*elems[i], syms, pool, out, diag, elem);
        }
        std::string gep = emitElemAddr(alloca_name, elem, std::to_string(i), out);
        if (elem_class) {
            emitInitFill(gep, elem, elem_ll, *elems[i], is_move, syms, pool, out, diag);
            continue;
        }
        out << "  store " << elem_ll << " " << v << ", ptr " << gep << "\n";
    }
}

// Is a slot's content constructed ENTIRELY by opaque complete ctors — a direct
// opaque class, or an array (of arrays) of one? Such a slot of a computed-layout
// class is CTOR-OWNED: the shared complete ctor default-fills it in every TU, so
// no site fill may touch it (see emitTupleFromTuple).
bool slotCtorOwned(widen::TypeRef t) {
    widen::TypeRef s = widen::strip(t);
    // An opaque slot with an ANCHORED PREFIX is only PARTLY ctor-owned: the prefix is the
    // site's to fill (here, by recursing through emitInitFill, which stops at the prefix),
    // and @Op__$ctor fills the rest. Asked only of a class an importer DECLARES, whose
    // visible slots ARE that prefix; in the completer every field is visible and the slot
    // stays wholly ctor-owned, as it has always been.
    if (widen::form(s) == widen::Type::Form::kSlid)
        return widen::slidOpaque(s)
            && !(widen::slidLinkage(s) == widen::Type::Linkage::kDeclare
                 && !widen::get(s).slots.empty());
    if (widen::form(s) == widen::Type::Form::kArray)
        return slotCtorOwned(widen::get(s).elem);
    return false;
}

// Initialize a TUPLE from a tuple LITERAL, slot by slot — the tuple twin of
// emitArrayFromTuple, used when the destination physically HOLDS A CLASS.
// A whole-value build (insertvalue each element, one store) would LOAD every class
// element and BLIT it into the slot, right past that class's op= / op<-- — the
// transfer invariant, which says a class copy/move has exactly ONE implementation.
// Recursing through emitInitFill per slot puts each element back on the funnel: an
// LVALUE element dispatches its copy/move operator, a CONSTRUCTION element fills its
// fields directly in the slot (its ctor runs later, with the whole object's, in
// emitConstructed — no temp, no copy), and a nested aggregate re-enters the matching
// bridge. A POD tuple keeps the cheaper whole-value path (emitInitFill's gate).
void emitTupleFromTuple(std::string const& addr, widen::TypeRef tupType,
                        ast::Node const& rhs, bool is_move, SymTab const& syms,
                        strings::Pool& pool, std::ostream& out,
                        diagnostic::Sink& diag) {
    widen::TypeRef ts = widen::strip(tupType);
    bool computed_class = widen::form(ts) == widen::Type::Form::kSlid
        && widen::slidComputedLayout(ts);
    std::vector<widen::TypeRef> slots = widen::get(ts).slots;   // copy: no dangle
    assert(rhs.children.size() == slots.size()
        && "emitTupleFromTuple: slot count != literal element count (classify validated)");
    // THE ANCHORED PREFIX belongs to the SITE, so the one fill that runs INSIDE an opaque
    // class's @C__$ctor starts past it (resolve stamps the bound on that placement-new's
    // construction). Everywhere else the bound is 0 and every slot is filled.
    std::size_t first = static_cast<std::size_t>(rhs.fill_from_slot);
    for (std::size_t i = first; i < slots.size(); i++) {
        widen::TypeRef sty = slots[i];
        // An OPAQUE slot of a COMPUTED-layout class is CTOR-OWNED in every TU:
        // its default-fill happens inside the shared complete ctor (@C__$ctor →
        // the slot's @Op__$ctor), never at a site — the completer's site filling
        // it would be clobbered by that very refill, and an importer's can't
        // fill it at all. Skip it here so both TUs construct identically. (Same
        // for an array-of-opaque slot: its elements are refilled per element.)
        if (computed_class && slotCtorOwned(sty)) continue;
        std::string gep = emitSlotAddr(addr, ts, i, out);
        emitInitFill(gep, sty, llvmForRef(sty), *rhs.children[i], is_move,
                     syms, pool, out, diag);
    }
}

// CROSS-FORM aggregate VALUE copies (array <-> tuple, any nesting) are lowered by
// slot in desugar (lowerAggregateList) into per-leaf stores, so no flatten helper
// is needed here. A copy whose source/dest differ only at the LEAVES (same shape,
// element widening) — and the seams desugar does not visit (return, call-arg,
// const decl) — go through emitImplicitAggregateConvert, which is itself
// form-agnostic (array == homogeneous tuple).

// ── The declarator codegen funnel ──────────────────────────────────────────
// A binding site initializes storage from an optional initializer and, for a
// class (or an aggregate containing one), pairs a constructor with a registered
// destructor. These helpers are that funnel: every CONSTRUCTION site (local
// var-decl, sret return slot, global) routes through emitConstructAt, so ctor and
// dtor registration can never diverge into a leak or an orphan dtor — the
// destructor-balance invariant, enforced structurally.

// FILL storage at `addr` (llvm type `llty`, structured `type`) from the
// initializer `init`. Emits only the value stores — NOT ctor hooks, NOT dtor
// registration. `is_move` from an lvalue nulls the source's pointer leaves after
// the copy (leaving it a valid moved-from husk); a move from an rvalue, or a
// plain copy, just stores the value. This is the field-init shape shared by every
// binding site: array<->tuple bridge, per-leaf aggregate widen, or whole-value copy.
void emitInitFill(std::string const& addr, widen::TypeRef type,
                  std::string const& llty, ast::Node const& init, bool is_move,
                  SymTab const& syms, strings::Pool& pool, std::ostream& out,
                  diagnostic::Sink& diag) {
    widen::Type::Form dform = widen::form(widen::strip(type));
    // An OPAQUE class an importer only DECLARES is filled HERE up to its ANCHORED PREFIX
    // and no further: the site owns the fields it can see, @C__$ctor owns the rest, and the
    // hooks then see every field initialized (readme-classes.txt THE ANCHORED PREFIX). The
    // importer's own field list IS the prefix — its completion was stripped — so "every
    // slot of the tuple classify built" is exactly [0, k), and slot-wise is the only way to
    // place it: the class's LLVM type here is the `{ i8 }` placeholder, so a whole-struct
    // value would be built against the wrong shape (which is what the old whole-fill did
    // before this returned early). k == 0 — an all-private class — has no slot to fill, and
    // classify refuses a list for it besides. A whole-VALUE init (a copy from another
    // instance) is not this case: it is not a tuple literal, and it dispatches through
    // @C__$copy below.
    if (dform == widen::Type::Form::kSlid && init.kind == ast::Kind::kTupleExpr
        && widen::slidOpaque(widen::strip(type))
        && widen::slidLinkage(widen::strip(type)) == widen::Type::Linkage::kDeclare) {
        if (!widen::get(widen::strip(type)).slots.empty())
            emitTupleFromTuple(addr, type, init, is_move, syms, pool, out, diag);
        return;
    }
    // A PARTIAL fill — the construction inside an opaque class's @C__$ctor, which owns
    // only the slots past the ANCHORED PREFIX — cannot be a whole-value store by
    // definition: the prefix already holds what the SITE placed, and one `store` of the
    // built struct would overwrite it (measured: @Hybrid__$ctor stored `{ 0, 37 }` over
    // the site's `a = 1`). The completer sees a STATIC layout, so it would otherwise take
    // the whole-value path at the bottom of this function. Distribute slot-wise instead;
    // emitTupleFromTuple starts at the bound.
    if (dform == widen::Type::Form::kSlid && init.kind == ast::Kind::kTupleExpr
        && init.fill_from_slot > 0) {
        emitTupleFromTuple(addr, type, init, is_move, syms, pool, out, diag);
        return;
    }
    // A COMPUTED-layout class filled from its construction tuple: its fields are
    // visible here, but the class has no whole-struct LLVM value to build (the
    // placeholder type) — distribute the literal SLOT BY SLOT through the funnel,
    // exactly the class-bearing-tuple rule below (a class is a named tuple).
    if (dform == widen::Type::Form::kSlid && init.kind == ast::Kind::kTupleExpr
        && widen::slidSlotsDynamic(widen::strip(type))) {
        emitTupleFromTuple(addr, type, init, is_move, syms, pool, out, diag);
        return;
    }
    // An array filled from a tuple LITERAL flows through the array<->tuple bridge.
    if (dform == widen::Type::Form::kArray
        && init.kind == ast::Kind::kTupleExpr) {
        emitArrayFromTuple(addr, type, init, is_move, syms, pool, out, diag);
        return;
    }
    // A TUPLE filled from a tuple LITERAL, when the tuple physically HOLDS A CLASS:
    // distribute the literal SLOT BY SLOT so every class element goes back through the
    // funnel (its op= / op<--, or an in-place construction) instead of being loaded and
    // blitted in as part of one whole-value store. The gate is the STRUCTURAL "is a class
    // in this storage?" — a POD tuple has nothing to dispatch and keeps the whole-value
    // path below.
    if (dform == widen::Type::Form::kTuple
        && init.kind == ast::Kind::kTupleExpr
        && widen::hasInPlaceClass(widen::strip(type))) {
        emitTupleFromTuple(addr, type, init, is_move, syms, pool, out, diag);
        return;
    }
    // Both sides aggregate but the leaf types differ: a per-leaf widening copy
    // (classify validated the shape via checkAggregateShapeMatch). Otherwise a
    // whole-value copy / scalar widen through emitExpr's implicit convert.
    widen::Type::Form sform = widen::form(widen::strip(init.inferred_type));
    bool agg_widen =
        (dform == widen::Type::Form::kArray || dform == widen::Type::Form::kTuple)
        && (sform == widen::Type::Form::kArray || sform == widen::Type::Form::kTuple)
        && widen::deepStrip(type) != widen::deepStrip(init.inferred_type);
    if (is_move && isAstLvalue(init)) {
        // MOVE from an lvalue: compute the source address ONCE (a side-effecting
        // index runs once), load at the SOURCE type, (widen?), store, then null
        // the source's pointer leaves so it is left a valid moved-from husk.
        std::string src = emitLvalueAddr(init, syms, pool, out, diag,
                                         /*allow_partial=*/true);
        // A whole-value move of ANY class-bearing value dispatches PER LEAF through each
        // class's move function @<Class>__$move (the user op<-- if defined, else the
        // synthesized default) — a class, OR a tuple/array with a class element, runs its
        // op<--. NEVER a blit: a class transfer has exactly ONE implementation, the
        // operator body, so there is no twin to drift out of sync with it. The gate is
        // "contains a class", NOT "has hooks" — a class with no ctor/dtor still has a move
        // function, and gating on hooks silently blitted right past a user's op<--. Only a
        // pure-POD value takes the inline move below.
        widen::TypeRef sty = widen::strip(type);
        if (widen::hasInPlaceClass(sty)
            && widen::deepStrip(init.inferred_type) == widen::deepStrip(type)) {
            if (rejectDeletedTransfer(sty, "op<--", init.file_id, init.tok, diag)) return;
            emitAggregateTransfer(addr, src, sty, /*is_move=*/true, out);
            return;
        }
        // A same-typed POD aggregate moves storage to storage: memcpy, then the husk.
        if (isBlitAggregate(sty) && !agg_widen && !widen::sizeIsDynamic(sty)
            && widen::deepStrip(init.inferred_type) == widen::deepStrip(type)) {
            emitBlit(addr, src, sty, out);
            emitNullLeaves(src, init.inferred_type, out);
            return;
        }
        std::string raw = newTmp("mv");
        out << "  " << raw << " = load " << llvmForRef(init.inferred_type)
            << ", ptr " << src << "\n";
        std::string val;
        if (agg_widen) {
            val = emitImplicitAggregateConvert(raw, init.inferred_type, type,
                                               init.file_id, init.tok, out, diag);
        } else if (widen::deepStrip(init.inferred_type)
                   != widen::deepStrip(type)) {
            val = widen::convert(raw, init.inferred_type, type,
                                 init.file_id, init.tok, out, diag);
        } else {
            val = raw;
        }
        out << "  store " << llty << " " << val << ", ptr " << addr << "\n";
        emitNullLeaves(src, init.inferred_type, out);
        return;
    }
    // A whole-value copy from an LVALUE of ANY class-bearing value dispatches PER LEAF
    // through each class's copy function @<Class>__$copy (the user op= if defined, else
    // the synthesized default) — a class, OR a tuple/array with a class element, runs its
    // op=. NEVER a blit; mirrors the move branch, including the "contains a class" gate (a
    // hook-less class still has a copy function). An rvalue source has no object to
    // op=-assign from (it IS the value), so it falls through to materialize + store.
    {
        widen::TypeRef sty = widen::strip(type);
        if (!is_move && isAstLvalue(init)
            && widen::hasInPlaceClass(sty)
            && widen::deepStrip(init.inferred_type) == widen::deepStrip(type)) {
            std::string src = emitLvalueAddr(init, syms, pool, out, diag,
                                             /*allow_partial=*/true);
            if (rejectDeletedTransfer(sty, "op=", init.file_id, init.tok, diag)) return;
            emitAggregateTransfer(addr, src, sty, /*is_move=*/false, out);
            return;
        }
        // A same-typed POD aggregate copies storage to storage: memcpy. (The value path
        // would load the whole aggregate — and a field operand, its whole OBJECT.)
        if (!is_move && isAstLvalue(init) && isBlitAggregate(sty) && !agg_widen
            && !widen::sizeIsDynamic(sty)
            && widen::deepStrip(init.inferred_type) == widen::deepStrip(type)) {
            std::string src = emitLvalueAddr(init, syms, pool, out, diag,
                                             /*allow_partial=*/true);
            emitBlit(addr, src, sty, out);
            return;
        }
    }
    // A copy (or a move from an RVALUE — no source storage to null).
    std::string val;
    if (agg_widen) {
        val = emitExpr(init, syms, pool, out, diag, widen::kNoType);
        val = emitImplicitAggregateConvert(val, init.inferred_type, type,
                                           init.file_id, init.tok, out, diag);
    } else {
        val = emitExpr(init, syms, pool, out, diag, type);
    }
    emitStoreValue(llty, val, addr, type, out);
}

// FINALIZE storage at `addr` as a constructed object of `type`: run the ctor
// hooks (recursively — contained classes, then this class's own ctor, then the
// vtable stamp) and register the destructor in `scope`, unless the caller owns
// destruction (`register_dtor`=false: an sret return slot / NRVO local). This is
// the SINGLE place construction hooks and dtor registration are paired — a class
// defines both or neither, so one `typeNeedsHook` flag governs BOTH and they can
// never diverge.
void emitConstructed(std::string const& addr, widen::TypeRef type,
                     bool register_dtor, DtorScope* scope, std::ostream& out) {
    widen::TypeRef st = widen::strip(type);
    // An OPAQUE class is construct/destruct-paired through its @C__$ctor / @C__$dtor even
    // when it needs no hooks (typeNeedsHook sees no hidden fields HERE): an importer cannot
    // fill or tear down fields it can't see, so it must always route through those two.
    // The same obligation extends to ANY opaque-bearing storage (a computed-layout class,
    // a tuple/array with an opaque element): its opaque leaves must be routed.
    bool routed = widen::slidOpaque(st) || widen::sizeIsDynamic(st);
    if (!typeNeedsHook(st, /*ctor=*/true) && !routed) return;
    assert((routed || typeNeedsHook(st, /*ctor=*/false))
           && "ctor/dtor hook need diverged — must be language-paired");
    emitConstructHooks(addr, st, out);
    if (register_dtor) {
        assert(scope && "class instance constructed without a dtor scope — it "
                        "would never be destroyed");
        scope->objs.push_back({addr, st, ""});
    }
}

// Emit a kSeqExpr's EFFECT children in [begin, end) — every child but the value.
// A class temp decl (`_$cret` / a lifted construction) is CONSTRUCTED into its hoisted
// alloca and recorded in `temps`, so its teardown is PHRASE-scoped (emitSeqTeardown),
// not block-scoped — hence register_dtor=false, scope=nullptr through the funnel. The
// other shapes: a `_$lv` address binding (a complex post-inc's address-once leaf), a
// discarded VOID effect call (a class conversion's `_$cret.op=(src)` dispatch), a PPID
// bump. Shared by the expression seq (emitExpr) and the statement-rhs seq (openRhsSeq),
// so a temp gets the same lifetime whichever position its seq sits in.
void emitSeqEffects(ast::Node const& seq, std::size_t begin, std::size_t end,
                    SeqTemps& temps, SymTab const& syms, strings::Pool& pool,
                    std::ostream& out, diagnostic::Sink& diag) {
    for (std::size_t i = begin; i < end && i < seq.children.size(); i++) {
        ast::Node const& ch = *seq.children[i];
        if (ch.kind == ast::Kind::kVarDeclStmt) {
            auto it = syms.find(ch.resolved_entry_id);
            assert(it != syms.end() && "kSeqExpr: temp alloca not hoisted");
            // The gate is STRUCTURAL — "is a class physically in this storage?" — not "IS
            // this a class". A spilled TUPLE OF CLASSES is a class temp too: it has to be
            // CONSTRUCTED in place (so an sret call builds straight into it, and its leaves
            // run their ctors) and destroyed at the phrase exit. Asking `form == kSlid`
            // dropped it into the scalar path below, where a class-bearing sret call has no
            // destination to build into — the same wrong question the transfer gates used to
            // ask (readme-classes.txt, THE TRANSFER INVARIANT).
            if (widen::hasInPlaceClass(widen::strip(ch.return_type))) {
                widen::TypeRef T = ch.return_type;
                std::string addr = it->second.alloca_name;
                if (!ch.children.empty()) {
                    emitConstructAt(addr, T, it->second.llvm_type,
                                    ch.children[0].get(), /*is_move=*/false,
                                    /*sret_in_place=*/true,
                                    /*register_dtor=*/false, /*scope=*/nullptr,
                                    syms, pool, out, diag);
                }
                temps.push_back({addr, widen::strip(T)});
            } else {
                std::string a = emitExpr(*ch.children[0], syms, pool, out, diag,
                                         it->second.slids_type);
                out << "  store " << it->second.llvm_type << " " << a
                    << ", ptr " << it->second.alloca_name << "\n";
            }
        } else if ((ch.kind == ast::Kind::kCallExpr
                    || ch.kind == ast::Kind::kCallStmt)
                   && widen::form(ch.return_type) == widen::Type::Form::kVoid) {
            emitCall(ch, syms, pool, out, diag);
        } else {
            emitExpr(ch, syms, pool, out, diag, widen::kNoType);
        }
    }
}

// The phrase-exit teardown: destroy the seq's class temps in REVERSE construction order.
void emitSeqTeardown(SeqTemps const& temps, std::ostream& out) {
    for (auto rit = temps.rbegin(); rit != temps.rend(); ++rit)
        emitDestructHooks(rit->first, rit->second, out);
}

// OPEN a statement rhs that desugar wrapped in a temp seq (a var-decl / assign / return
// whose rhs carried nested class temps): emit the temps, and hand back the seq's VALUE
// child as the real rhs. THAT is what keeps the two halves compatible — the in-place sret
// paths below see the RAW call node and build straight into the destination, while the arg
// temps still die at the SEMICOLON (closeRhsSeq, after the value is consumed). Before this,
// the seq wrap was scalar-rhs-only: a CLASS-valued rhs took the in-place path and its arg
// temps fell back to ENCLOSING-scope lifetime. Returns `rhs` unchanged when it is no seq.
ast::Node const* openRhsSeq(ast::Node const* rhs, ast::Node const*& seq,
                            SeqTemps& temps, SymTab const& syms, strings::Pool& pool,
                            std::ostream& out, diagnostic::Sink& diag) {
    seq = nullptr;
    if (!rhs || rhs->kind != ast::Kind::kSeqExpr) return rhs;
    assert(rhs->value_index >= 0
        && rhs->value_index < static_cast<int>(rhs->children.size())
        && "openRhsSeq: value_index out of range");
    seq = rhs;
    emitSeqEffects(*seq, 0, static_cast<std::size_t>(seq->value_index), temps,
                   syms, pool, out, diag);
    return seq->children[seq->value_index].get();
}

// CLOSE it: run the trailing effects (a post-inc's bump) and destroy the temps. Call this
// AFTER the value has been consumed — and, in a return, BEFORE the scope unwind, so a
// statement temp dies ahead of the function's named locals.
void closeRhsSeq(ast::Node const* seq, SeqTemps& temps, SymTab const& syms,
                 strings::Pool& pool, std::ostream& out, diagnostic::Sink& diag) {
    if (seq)
        emitSeqEffects(*seq, static_cast<std::size_t>(seq->value_index) + 1,
                       seq->children.size(), temps, syms, pool, out, diag);
    emitSeqTeardown(temps, out);
}

// CONSTRUCT a value into raw storage at `addr`: fill from `init` (nullptr =
// default-construct — no field-init, ctor still runs), then finalize (hooks +
// dtor registration). `sret_in_place` lets an exact-typed sret CALL initializer
// construct its result DIRECTLY into `addr` (no temp, no move) — the callee's
// ctor runs there, so only the dtor is registered. `register_dtor` is false when
// the caller owns destruction (sret return slot / NRVO local, or a global whose
// dtor runs through the global registry).
void emitConstructAt(std::string const& addr, widen::TypeRef type,
                     std::string const& llty, ast::Node const* init, bool is_move,
                     bool sret_in_place, bool register_dtor, DtorScope* scope,
                     SymTab const& syms, strings::Pool& pool, std::ostream& out,
                     diagnostic::Sink& diag) {
    if (sret_in_place && init && init->kind == ast::Kind::kCallExpr
        && isSretReturn(type)
        && widen::deepStrip(type) == widen::deepStrip(init->return_type)) {
        // The callee constructs its result directly into `addr` — no temp, no
        // extra ctor. Its dtor is registered here (unless the caller owns it).
        emitCall(*init, syms, pool, out, diag, addr);
        if (register_dtor && typeNeedsHook(widen::strip(type), /*ctor=*/true)) {
            assert(scope && "sret call init without a dtor scope");
            scope->objs.push_back({addr, widen::strip(type), ""});
        }
        return;
    }
    if (init)
        emitInitFill(addr, type, llty, *init, is_move, syms, pool, out, diag);
    emitConstructed(addr, type, register_dtor, scope, out);
}

void emitStmt(ast::Node const& stmt, SymTab& syms,
              strings::Pool& pool,
              widen::TypeRef fn_return_type,
              LoopCtx const* loop,
              DtorScope* scope,
              std::ostream& out, diagnostic::Sink& diag) {
    // Stop at the first error: once any error is recorded, emit no further
    // statements. Codegen must not keep producing IR past a semantic failure —
    // and reporting one clear error beats a cascade of follow-ons.
    if (diagnostic::hasErrors(diag)) return;
    switch (stmt.kind) {
        case ast::Kind::kVarDeclStmt: {
            // Consts are substituted away by constfold and have no runtime form.
            if (stmt.is_const) return;
            // An alias of a string literal has nothing to construct (hoist pre-pass).
            if (stmt.alias_literal) return;
            assert(stmt.resolved_entry_id >= 0
                && "kVarDeclStmt: classify did not stamp resolved_entry_id");
            // The alloca + SymTab registration were HOISTED to the function entry
            // block by emitFunction (an alloca emitted here would re-allocate
            // stack on every pass through an enclosing loop — the v1 stack-
            // overflow bug). Here we only construct into that storage.
            auto it = syms.find(stmt.resolved_entry_id);
            assert(it != syms.end()
                && "kVarDeclStmt: alloca not hoisted to entry block");
            // Construct into the hoisted storage through the shared funnel: an sret
            // CALL init builds in place; an array<->tuple / leaf-widen / whole-value
            // init fills; then the ctor hooks run and the dtor is registered. NRVO:
            // the returned local IS the caller's slot, so it is constructed but the
            // CALLER owns its destruction (register_dtor=false).
            ast::Node const* init =
                stmt.children.empty() ? nullptr : stmt.children[0].get();
            // The rhs may be a statement-temp SEQ (nested class temps + the value).
            // Open it: the temps are constructed now, and `init` becomes the seq's VALUE
            // child — so the sret in-place path below still sees the raw call and builds
            // straight into this variable's storage. The temps die at closeRhsSeq, i.e.
            // at the SEMICOLON, while the declared variable keeps its scope lifetime.
            SeqTemps temps;
            ast::Node const* seq = nullptr;
            init = openRhsSeq(init, seq, temps, syms, pool, out, diag);
            emitConstructAt(it->second.alloca_name, it->second.slids_type,
                            it->second.llvm_type, init, stmt.default_move_init,
                            /*sret_in_place=*/true, /*register_dtor=*/!stmt.nrvo,
                            scope, syms, pool, out, diag);
            closeRhsSeq(seq, temps, syms, pool, out, diag);
            return;
        }
        case ast::Kind::kAssignStmt: {
            assert(stmt.resolved_entry_id >= 0
                && "kAssignStmt: classify did not stamp resolved_entry_id");
            auto it = syms.find(stmt.resolved_entry_id);
            assert(it != syms.end()
                && "kAssignStmt: entry not in SymTab (alloca never emitted?)");
            // The target's address ONCE, up front: the gate + (for a runtime-sized
            // global) the slot load, shared by every assign arm below.
            std::string tgt = emitVarAddr(it->second, out);
            // Open a statement-temp seq around the rhs (see openRhsSeq): its temps are
            // constructed now and destroyed at closeRhsSeq — the SEMICOLON — while `rhs`
            // below is the seq's VALUE, so the in-place sret paths still see a raw call.
            SeqTemps atemps;
            ast::Node const* aseq = nullptr;
            ast::Node const* rhs = stmt.children.empty() ? nullptr
                                                         : stmt.children[0].get();
            rhs = openRhsSeq(rhs, aseq, atemps, syms, pool, out, diag);
            // sret CALL into an existing var (`obj = fn()`). Phase B case 2 — an
            // existing POD target (no leaf ctor) of the exact type is OVERWRITTEN in
            // place: the callee builds straight into it, no temp.
            if (rhs && rhs->kind == ast::Kind::kCallExpr
                && isSretReturn(it->second.slids_type)
                && !typeNeedsHook(it->second.slids_type, /*ctor=*/true)
                && widen::deepStrip(it->second.slids_type)
                       == widen::deepStrip(rhs->return_type)) {
                emitCall(*rhs, syms, pool, out, diag, tgt);
                closeRhsSeq(aseq, atemps, syms, pool, out, diag);
                return;
            }
            // case 3 FALLBACK — a hook target is already constructed, so it can't be
            // rebuilt in place: temp + default-move-ASSIGN (whole-value overwrite +
            // null source), then destroy the temp husk.
            if (rhs && rhs->kind == ast::Kind::kCallExpr
                && (typeNeedsHook(it->second.slids_type, /*ctor=*/true)
                    || widen::sizeIsDynamic(it->second.slids_type))) {
                widen::TypeRef T = it->second.slids_type;
                // The callee writes its return type into `slot` (sized as T); a class
                // never converts, so the two must be identical. A non-exact hook
                // assign would silently store the wrong layout — assert, don't.
                assert(widen::deepStrip(T) == widen::deepStrip(rhs->return_type)
                    && "hook sret assign must be exact-typed (no class conversion)");
                std::string Tll = it->second.llvm_type;
                // The result temp is reclaimed each time (stacksave/restore) so this
                // assign in a loop doesn't grow the stack per iteration.
                std::string sp = newTmp("sp");
                out << "  " << sp << " = call ptr @llvm.stacksave.p0()\n";
                std::string slot = newTmp("rettmp");
                if (dynamicStorage(widen::strip(T))) {
                    std::string sz = emitSizeValue(widen::strip(T),
                                                   /*round16=*/false, out);
                    out << "  " << slot << " = alloca i8, i64 " << sz
                        << ", align " << widen::kOpaqueAlign << "\n";
                } else {
                    out << "  " << slot << " = alloca " << Tll << "\n";
                }
                emitCall(*rhs, syms, pool, out, diag, slot);
                // Assign the temp into the target: this is the `=` form, so a whole CLASS
                // goes through its COPY function @<Class>__$copy (runs op= if defined);
                // a class-BEARING aggregate dispatches per leaf (never a blit past an
                // op= — the transfer invariant, and a dynamic layout has no whole value
                // to load anyway); a POD aggregate does a whole-value blit. Then
                // destroy the temp.
                widen::TypeRef sT = widen::strip(T);
                if (rejectDeletedTransfer(sT, "op=", rhs->file_id, rhs->tok, diag)) return;
                if (widen::form(sT) == widen::Type::Form::kSlid) {
                    emitCopy(tgt, slot, sT, out);
                } else if (widen::hasInPlaceClass(sT)) {
                    emitAggregateTransfer(tgt, slot, sT, /*is_move=*/false, out);
                } else if (isBlitAggregate(sT) && !widen::sizeIsDynamic(sT)) {
                    emitBlit(tgt, slot, sT, out);
                } else {
                    std::string raw = newTmp("mv");
                    out << "  " << raw << " = load " << Tll << ", ptr " << slot
                        << "\n";
                    out << "  store " << Tll << " " << raw << ", ptr " << tgt << "\n";
                }
                emitDestructHooks(slot, sT, out);
                out << "  call void @llvm.stackrestore.p0(ptr " << sp << ")\n";
                closeRhsSeq(aseq, atemps, syms, pool, out, diag);
                return;
            }
            // Fill the existing variable's storage through the shared funnel: an
            // array<->tuple bridge, a per-leaf aggregate widen, or a whole-value copy
            // (a cross-form aggregate assign is lowered by slot in desugar). The
            // target is live storage, so no ctor hooks / dtor registration.
            assert(rhs && "kAssignStmt: no rhs");
            emitInitFill(tgt, it->second.slids_type,
                         it->second.llvm_type, *rhs, /*is_move=*/false,
                         syms, pool, out, diag);
            closeRhsSeq(aseq, atemps, syms, pool, out, diag);
            return;
        }
        case ast::Kind::kStoreStmt: {
            // Store through an lvalue expression: `arr[i] = rhs` (index) or
            // `ref^ = rhs` (deref). Compute the destination address, then store
            // the rhs flexed to the element/pointee type.
            assert(stmt.children.size() == 2 && "kStoreStmt needs lvalue + rhs");
            ast::Node const& lvalue = *stmt.children[0];
            widen::TypeRef elem = lvalue.inferred_type;
            // A sub-array store target (`grid[1] = ...`) is a PARTIAL index — allow
            // it to address the slice (a full/scalar index is the common case).
            bool sub_array = widen::form(widen::strip(elem))
                                 == widen::Type::Form::kArray;
            std::string addr;
            if (lvalue.kind == ast::Kind::kIndexExpr) {
                addr = emitElementAddr(lvalue, syms, pool, out, diag,
                                       /*allow_partial=*/sub_array);
            } else {
                assert(lvalue.kind == ast::Kind::kDerefExpr
                    && "kStoreStmt: lvalue must be a deref or index");
                ast::Node const& ptr_expr = *lvalue.children[0];
                addr = emitExpr(ptr_expr, syms, pool, out, diag,
                                ptr_expr.inferred_type);
            }
            ast::Node const& rhs = *stmt.children[1];
            // Fill the computed destination through the shared funnel: a tuple LITERAL
            // into an array slice bridges via array<->tuple; an aggregate leaf-widen
            // walks per-leaf; anything else stores whole. The target is live storage
            // (an existing element / pointee), so no ctor hooks / dtor registration.
            emitInitFill(addr, elem, llvmForRef(elem), rhs, /*is_move=*/false,
                         syms, pool, out, diag);
            return;
        }
        case ast::Kind::kMoveStmt: {
            // `a <-- b;` — move b into the lvalue a: copy the value in, then null b's
            // pointer leaves so the source is left a valid moved-from husk (an rvalue
            // source has none). This is the SAME fill as a declarator move-init; the
            // live target's storage already exists, so no ctor hooks / dtor
            // registration. (A cross-form / leaf-widen aggregate move is lowered by
            // slot in desugar, so what reaches emitInitFill is a same-type / scalar
            // move.)
            assert(stmt.children.size() == 2 && "kMoveStmt needs lhs + rhs");
            ast::Node const& lhs = *stmt.children[0];
            ast::Node const& rhs = *stmt.children[1];
            std::string dst = emitLvalueAddr(lhs, syms, pool, out, diag,
                                             /*allow_partial=*/true);
            emitInitFill(dst, lhs.inferred_type, llvmForRef(lhs.inferred_type),
                         rhs, /*is_move=*/true, syms, pool, out, diag);
            return;
        }
        case ast::Kind::kSwapStmt: {
            // `a <--> b;` — exchange two same-type lvalues via SSA temporaries
            // (no stack temp). A whole-value load/store handles tuples and arrays
            // too. Both addresses and loads precede either store, so an aliased
            // swap is safe.
            assert(stmt.children.size() == 2 && "kSwapStmt needs two operands");
            ast::Node const& a = *stmt.children[0];
            ast::Node const& b = *stmt.children[1];
            std::string ll = llvmForRef(a.inferred_type);
            std::string addr_a = emitLvalueAddr(a, syms, pool, out, diag,
                                                /*allow_partial=*/true);
            std::string addr_b = emitLvalueAddr(b, syms, pool, out, diag,
                                                /*allow_partial=*/true);
            // ANY class-bearing value swaps PER LEAF through each class's swap op
            // @<Class>__$swap (a user op<--> if defined, else the synthesized default) —
            // a class, OR a tuple/array with a class element, runs its op<-->. NEVER a
            // blit; the gate is "contains a class", not "has hooks" (the third of the
            // three transfer gates that used to fall through to a blit twin for a
            // hook-less class). Only a pure-POD value keeps the inline exchange below.
            widen::TypeRef sty = widen::strip(a.inferred_type);
            if (widen::hasInPlaceClass(sty)) {
                if (rejectDeletedTransfer(sty, "op<-->", stmt.file_id, stmt.tok, diag))
                    return;
                emitAggregateSwap(addr_a, addr_b, sty, out);
                return;
            }
            if (isBlitAggregate(sty) && !widen::sizeIsDynamic(sty)) {
                emitBlitSwap(addr_a, addr_b, sty, out);
                return;
            }
            std::string va = newTmp("swap");
            std::string vb = newTmp("swap");
            out << "  " << va << " = load " << ll << ", ptr " << addr_a << "\n";
            out << "  " << vb << " = load " << ll << ", ptr " << addr_b << "\n";
            out << "  store " << ll << " " << vb << ", ptr " << addr_a << "\n";
            out << "  store " << ll << " " << va << ", ptr " << addr_b << "\n";
            return;
        }
        case ast::Kind::kDestructureStmt:
            // classify desugars every destructure — copy / move / swap — to per-slot
            // declarator statements (kVarDeclStmt + kAssignStmt / kMoveStmt / kSwapStmt)
            // via desugarDestructure, so each slot binds through the SAME construct /
            // assign path as any other declarator. A kDestructureStmt therefore never
            // reaches codegen.
            assert(false && "kDestructureStmt desugared away in classify");
            __builtin_unreachable();
        case ast::Kind::kDeleteStmt: {
            // delete <ptr>; — free the pointer (running the dtor / per-element dtors
            // for a hook pointee), then null the operand back IFF it is an lvalue.
            // The operand is any pointer EXPRESSION (classify checked the type): a
            // variable / field / array element / tuple slot / deref is an LVALUE
            // (nulled back); a call return / op result is an RVALUE (freed only).
            ast::Node const& operand = *stmt.children[0];
            widen::TypeRef pts = widen::strip(operand.inferred_type);
            widen::Type::Form pf = widen::form(pts);
            widen::TypeRef pointee = (pf == widen::Type::Form::kPointer
                                   || pf == widen::Type::Form::kIterator)
                ? widen::get(pts).pointee : widen::kNoType;
            // Opaque-bearing pointees are ALWAYS routed through destruction —
            // hooks or not (the POD-opaque rule: hidden fields may need teardown
            // this TU can't see; emitDestructHooks dispatches @C__$dtor).
            bool needs = pointee != widen::kNoType
                && (typeNeedsHook(pointee, /*ctor=*/false)
                    || widen::sizeIsDynamic(pointee));
            // A VIRTUAL pointee always dispatches its destructor through the vtable — the
            // runtime (most-derived) type may need destruction even when the static base
            // type does not, so force the dtor path on.
            bool virtual_pointee = pointee != widen::kNoType
                && widen::form(widen::strip(pointee)) == widen::Type::Form::kSlid
                && g_vtable_syms.count(widen::classSymbol(widen::strip(pointee))) > 0;
            if (virtual_pointee) needs = true;
            // The pointer value to free: from the lvalue's address (computed ONCE so
            // a side-effecting operand like `arr[bump()]` runs once), or evaluated
            // directly for an rvalue.
            bool del_lvalue = isAstLvalue(operand);
            std::string del_addr;
            std::string p;
            if (del_lvalue) {
                del_addr = emitLvalueAddr(operand, syms, pool, out, diag);
                p = newTmp("del");
                out << "  " << p << " = load ptr, ptr " << del_addr << "\n";
            } else {
                p = emitExpr(operand, syms, pool, out, diag, operand.inferred_type);
            }
            if (needs) {
                // THE POINTER SAYS WHICH IT IS, NOT ITS TYPE. alloc returns 16-aligned
                // blocks, and new[] of a destructor-bearing element prepends an 8-byte
                // COUNT, so its result sits 8 off a 16-byte boundary (plan-memory.txt,
                // the count rule). Bit 3 of the pointer therefore selects: set -> an
                // array (count at ptr-8: destroy `count` elements in REVERSE, free
                // ptr-8); clear -> one object (its dtor — through the vtable for a
                // virtual class — then free ptr). Either spelling (`T^` or `T[]`) takes
                // either branch, so `new T[n]` deleted through a `T^`, and `new T`
                // through a `T[]`, both destroy and free correctly. Any other low bits
                // mean the pointer was never new's: slids:memory:free rejects it.
                // Null-guarded — deleting null is legal and does nothing.
                std::string nn = newTmp("dnn");
                std::string dchk = newLabel("del_chk");
                std::string darr = newLabel("del_arr");
                std::string done = newLabel("del_one");
                std::string dend = newLabel("del_end");
                out << "  " << nn << " = icmp ne ptr " << p << ", null\n";
                out << "  br i1 " << nn << ", label %" << dchk << ", label %"
                    << dend << "\n";
                out << dchk << ":\n";
                std::string pi = newTmp("dpi"), pb = newTmp("dbit"), isarr = newTmp("disarr");
                out << "  " << pi << " = ptrtoint ptr " << p << " to i64\n";
                out << "  " << pb << " = and i64 " << pi << ", 8\n";
                out << "  " << isarr << " = icmp ne i64 " << pb << ", 0\n";
                out << "  br i1 " << isarr << ", label %" << darr << ", label %"
                    << done << "\n";

                // -- the array: count at ptr-8.
                out << darr << ":\n";
                std::string hdr = newTmp("dhdr");
                out << "  " << hdr << " = getelementptr i8, ptr " << p
                    << ", i64 -8\n";
                std::string cnt = newTmp("dcnt");
                out << "  " << cnt << " = load i64, ptr " << hdr << "\n";
                std::string cnd = newLabel("deld_cond");
                std::string lb = newLabel("deld_body");
                std::string le = newLabel("deld_end");
                std::string lt = newLabel("deld_latch");
                out << "  br label %" << cnd << "\n";
                out << cnd << ":\n";
                std::string i = newTmp("di");
                std::string iprev = newTmp("diprev");
                out << "  " << i << " = phi i64 [ " << cnt << ", %" << darr
                    << " ], [ " << iprev << ", %" << lt << " ]\n";
                std::string cmp = newTmp("dcmp");
                out << "  " << cmp << " = icmp ugt i64 " << i << ", 0\n";
                out << "  br i1 " << cmp << ", label %" << lb << ", label %"
                    << le << "\n";
                out << lb << ":\n";
                out << "  " << iprev << " = sub i64 " << i << ", 1\n";
                // The element funnel: a static element GEPs by its LLVM type, a
                // runtime-sized one byte-steps at the convention stride — the SAME
                // stride new[] allocated and `p[i]` indexes by.
                std::string elem = emitElemAddr(p, pointee, iprev, out);
                emitDestructHooks(elem, pointee, out);
                // back edge from a LATCH: the element's dtor walk may emit blocks.
                out << "  br label %" << lt << "\n" << lt << ":\n";
                out << "  br label %" << cnd << "\n";
                out << le << ":\n";
                out << "  call void @" << g_free_sym << "(ptr " << hdr << ")\n";
                out << "  br label %" << dend << "\n";

                // -- one object.
                out << done << ":\n";
                if (virtual_pointee) {
                    // Dispatch the destructor through vtable slot 0 (the complete
                    // dtor of the runtime type), so deleting a base pointer runs the
                    // most-derived destruction + chain.
                    std::string vp = newTmp("dvptr");
                    out << "  " << vp << " = load ptr, ptr " << p << "\n";
                    std::string fp = newTmp("dvfn");
                    out << "  " << fp << " = load ptr, ptr " << vp << "\n";
                    out << "  call void " << fp << "(ptr " << p << ")\n";
                } else {
                    emitDestructHooks(p, pointee, out);
                }
                out << "  call void @" << g_free_sym << "(ptr " << p << ")\n";
                out << "  br label %" << dend << "\n";
                out << dend << ":\n";
            } else {
                // Nothing to destroy (and so no count was ever written): free it.
                out << "  call void @" << g_free_sym << "(ptr " << p << ")\n";
            }
            // Null the operand back — only an lvalue has storage to null (an rvalue
            // pointer was a temporary).
            if (del_lvalue)
                out << "  store ptr null, ptr " << del_addr << "\n";
            return;
        }
        case ast::Kind::kDtorCallStmt: {
            // lvalue.~(); — run the receiver's destructor in place, NO free
            // (placement cleanup; the buffer is reclaimed separately). The receiver
            // is a class lvalue; its address is what the dtor runs on.
            ast::Node const& recv = *stmt.children[0];
            std::string addr = emitLvalueAddr(recv, syms, pool, out, diag);
            emitDestructHooks(addr, recv.inferred_type, out);
            return;
        }
        case ast::Kind::kCallExpr:   // a discarded method-call expression statement
        case ast::Kind::kCallStmt: {
            // A DISCARDED sret call still constructs its result into a slot — the
            // caller owns it, so destroy it here (otherwise the slot leaks and its
            // ctor goes unbalanced). Materialize the slot, call into it, dtor it.
            if (typeNeedsHook(stmt.return_type, /*ctor=*/true)
                || widen::sizeIsDynamic(stmt.return_type)) {
                widen::TypeRef T = stmt.return_type;
                // Reclaim the temp each time so a discarded call in a loop doesn't
                // grow the stack per iteration.
                std::string sp = newTmp("sp");
                out << "  " << sp << " = call ptr @llvm.stacksave.p0()\n";
                std::string slot = newTmp("rettmp");
                if (dynamicStorage(widen::strip(T))) {
                    std::string sz = emitSizeValue(widen::strip(T),
                                                   /*round16=*/false, out);
                    out << "  " << slot << " = alloca i8, i64 " << sz
                        << ", align " << widen::kOpaqueAlign << "\n";
                } else {
                    out << "  " << slot << " = alloca " << llvmForRef(T) << "\n";
                }
                emitCall(stmt, syms, pool, out, diag, slot);
                emitDestructHooks(slot, widen::strip(T), out);
                out << "  call void @llvm.stackrestore.p0(ptr " << sp << ")\n";
                return;
            }
            // Statement form discards the result register.
            emitCall(stmt, syms, pool, out, diag);
            return;
        }
        case ast::Kind::kExprStmt: {
            // Evaluate the expression for its side effects; discard the value. A CALL
            // (a `fp^(args);` statement) emits as a call statement — it may be void.
            if (stmt.children[0]->kind == ast::Kind::kCallExpr) {
                emitCall(*stmt.children[0], syms, pool, out, diag);
                return;
            }
            emitExpr(*stmt.children[0], syms, pool, out, diag, widen::kNoType);
            return;
        }
        case ast::Kind::kReturnStmt: {
            // Materialize the return value FIRST, then destroy every in-scope
            // class instance (innermost-out — the whole chain), then return.
            if (stmt.children.empty()) {
                emitUnwindDtors(scope, nullptr, out);
                out << "  ret void\n";
                return;
            }
            // Open a statement-temp seq around the returned value (see openRhsSeq): the
            // temps are constructed now, `rv` becomes the seq's VALUE (so a returned CALL
            // still forwards %sret.in and builds in place), and closeRhsSeq destroys them
            // BEFORE the scope unwind — a statement temp dies ahead of the function's
            // named locals, which is exactly what case 2 pins.
            SeqTemps rtemps;
            ast::Node const* rseq = nullptr;
            ast::Node const& rv = *openRhsSeq(stmt.children[0].get(), rseq, rtemps,
                                              syms, pool, out, diag);
            std::string llty = llvmForRef(fn_return_type);
            if (isSretReturn(fn_return_type)) {
                // NRVO: the returned local WAS built directly in %sret.in (its
                // storage is the slot) and is not in our dtor scope — nothing to
                // move or construct; just unwind the OTHER locals and return. (An
                // NRVO'd return is a bare local read, so it carries no seq — close
                // anyway rather than depend on that.)
                if (stmt.nrvo) {
                    closeRhsSeq(rseq, rtemps, syms, pool, out, diag);
                    emitUnwindDtors(scope, nullptr, out);
                    out << "  ret void\n";
                    return;
                }
                // Both paths below build `rv` into %sret.in at the return type with
                // NO conversion. Desugar lowers a non-exact (cross-form / leaf-widen)
                // aggregate return to an exact `_$ret` temp, and a class never
                // converts — so what reaches here is exact-typed. Assert it: a
                // regression would silently load/store at the wrong type.
                {
                    widen::TypeRef rvt = (rv.kind == ast::Kind::kCallExpr)
                        ? rv.return_type : rv.inferred_type;
                    assert((rvt == widen::kNoType
                            || widen::deepStrip(rvt)
                                   == widen::deepStrip(fn_return_type))
                        && "sret return not exact-typed — desugar lowers non-exact");
                    (void)rvt;
                }
                // THE SLOT IS STORAGE, AND A CLASS CAN ONLY BE COPIED INTO (return_fn.sl
                // case 3: `initialize ret^; ret^.ctor(); ret^ <-- a;`). A TRANSFER source —
                // an LVALUE of the return type — must find the slot already CONSTRUCTED:
                // FILL the defaults classify parked on the return (children[1]), run the
                // ctor, and only THEN transfer (emitInitFill dispatches each class leaf's
                // @__$move). Filling first and constructing after — what the single
                // emitConstructAt below does — ran the ctor ON TOP of the moved-in value and
                // threw it away. NRVO (above) is the elide of exactly this pair, so it never
                // gets here; an RVALUE (a call / construction / chain) has no object to
                // transfer FROM — it BUILDS the slot — and keeps the funnel below.
                if (stmt.children.size() > 1 && stmt.children[1] && isAstLvalue(rv)) {
                    emitConstructAt("%sret.in", fn_return_type, llty,
                                    stmt.children[1].get(), /*is_move=*/false,
                                    /*sret_in_place=*/false, /*register_dtor=*/false,
                                    scope, syms, pool, out, diag);
                    emitInitFill("%sret.in", fn_return_type, llty, rv, /*is_move=*/true,
                                 syms, pool, out, diag);
                    closeRhsSeq(rseq, rtemps, syms, pool, out, diag);
                    emitUnwindDtors(scope, nullptr, out);
                    out << "  ret void\n";
                    return;
                }
                // Construct the result into the caller's slot %sret.in through the
                // shared funnel: a RETURN-OF-CALL forwards the slot so the callee
                // builds its result DIRECTLY into it (no temp, no extra ctor);
                // otherwise the value is default-move-init'd in and the ctor runs, so
                // the slot is constructed exactly once. The slot is NOT dtor-registered
                // — the caller owns it. A NAMED-local move source is left a moved-from
                // husk, destroyed by the unwind below (Phase C NRVO will elide it).
                emitConstructAt("%sret.in", fn_return_type, llty, &rv,
                                /*is_move=*/true, /*sret_in_place=*/true,
                                /*register_dtor=*/false, scope, syms, pool, out, diag);
                closeRhsSeq(rseq, rtemps, syms, pool, out, diag);
                emitUnwindDtors(scope, nullptr, out);
                out << "  ret void\n";
                return;
            }
            // A cross-form / leaf-widen aggregate return is lowered BY SLOT in
            // desugar (lowerAggCopyStmt materializes a `_$ret` temp of the return
            // type), so what reaches here matches the return type — emit it directly.
            std::string val = emitExpr(rv, syms, pool, out, diag, fn_return_type);
            closeRhsSeq(rseq, rtemps, syms, pool, out, diag);
            emitUnwindDtors(scope, nullptr, out);
            out << "  ret " << llty << " " << val << "\n";
            return;
        }
        case ast::Kind::kBlockStmt: {
            // A nested lexical scope. Push a dtor scope so class instances declared
            // here are destroyed (reverse declaration order) when control leaves
            // the block. Allocas are still hoisted to the entry block; the SymTab
            // is entry-id-keyed, so this only adds destruction bookkeeping. Thread
            // the loop context so a break/continue reaches the enclosing loop.
            DtorScope block_scope{{}, scope};
            for (auto const& ch : stmt.children) {
                if (ch) emitStmt(*ch, syms, pool, fn_return_type, loop,
                                 &block_scope, out, diag);
            }
            // Normal fall-through exit destroys this scope. If the block ended
            // abruptly (return/break/continue), that statement already unwound
            // this scope and emitting after a terminator is invalid IR — skip.
            if (!endsTerminated(stmt.children)) emitScopeDtors(block_scope, out);
            return;
        }
        case ast::Kind::kIfStmt: {
            // children[0] = condition, [1] = then-branch, [2] = optional else.
            // Evaluate the condition, truthy-coerce it, conditional-br to the
            // then/else (or merge) blocks, emit each arm, br to the merge. No phi:
            // definite-assignment is tracked via allocas upstream. An arm that
            // ends in a control transfer (return / break / continue) is already
            // terminated, so it must NOT emit the br-to-merge (two terminators is
            // invalid IR). If every arm transfers, the merge is unreachable AND
            // unterminated, so it is not emitted at all — resolve's 2A guarantees
            // no live statement follows such an if.
            assert(stmt.children.size() >= 2 && "kIfStmt needs condition + then");
            ast::Node const& cond = *stmt.children[0];
            std::string cv = emitExpr(cond, syms, pool, out, diag,
                                      cond.inferred_type);
            std::string cbool = emitToBool(cv, cond.inferred_type, out);

            bool has_else = stmt.children.size() > 2 && stmt.children[2];
            bool then_falls = !endsTerminated(stmt.children[1]->children);
            // A missing else is an implicit fall-through path to the merge.
            bool else_falls = !has_else || !endsTerminatedNode(*stmt.children[2]);
            bool merge_used = then_falls || else_falls;

            std::string then_lbl = newLabel("if_then");
            std::string else_lbl = has_else ? newLabel("if_else") : std::string();
            std::string merge_lbl = newLabel("if_end");

            out << "  br i1 " << cbool << ", label %" << then_lbl
                << ", label %" << (has_else ? else_lbl : merge_lbl) << "\n";

            out << then_lbl << ":\n";
            emitStmt(*stmt.children[1], syms, pool, fn_return_type, loop, scope, out, diag);
            if (then_falls) out << "  br label %" << merge_lbl << "\n";

            if (has_else) {
                out << else_lbl << ":\n";
                emitStmt(*stmt.children[2], syms, pool, fn_return_type, loop, scope, out, diag);
                if (else_falls) out << "  br label %" << merge_lbl << "\n";
            }

            if (merge_used) out << merge_lbl << ":\n";
            return;
        }
        case ast::Kind::kWhileStmt: {
            // children[0] = condition, [1] = body block. header tests the
            // condition and branches to body or exit; the body branches back to
            // header (continue target), break branches to exit. The back-edge is
            // emitted only if the body can fall through (doesn't end in a control
            // transfer), else it would double-terminate the body's last block.
            assert(stmt.children.size() == 2 && "kWhileStmt needs condition + body");
            std::string head_lbl = newLabel("while_head");
            std::string body_lbl = newLabel("while_body");
            std::string exit_lbl = newLabel("while_exit");

            out << "  br label %" << head_lbl << "\n";
            out << head_lbl << ":\n";
            ast::Node const& cond = *stmt.children[0];
            std::string cv = emitExpr(cond, syms, pool, out, diag,
                                      cond.inferred_type);
            std::string cbool = emitToBool(cv, cond.inferred_type, out);
            out << "  br i1 " << cbool << ", label %" << body_lbl
                << ", label %" << exit_lbl << "\n";

            out << body_lbl << ":\n";
            LoopCtx ctx{head_lbl, exit_lbl, loop, scope};
            emitStmt(*stmt.children[1], syms, pool, fn_return_type, &ctx, scope, out, diag);
            if (!endsTerminated(stmt.children[1]->children)) {
                out << "  br label %" << head_lbl << "\n";   // back-edge
            }

            out << exit_lbl << ":\n";
            // A non-completing loop (constant-true, no break) never reaches exit.
            if (stmt.non_completing) out << "  unreachable\n";
            return;
        }
        case ast::Kind::kDoWhileStmt: {
            // children[0] = condition, [1] = body. Body-first: enter the body
            // unconditionally, then test the condition. continue jumps to the
            // test (cond block), break to exit. The body's back-edge (to cond) is
            // emitted only if the body can fall through.
            assert(stmt.children.size() == 2 && "kDoWhileStmt needs condition + body");
            std::string body_lbl = newLabel("do_body");
            std::string cond_lbl = newLabel("do_cond");
            std::string exit_lbl = newLabel("do_exit");

            out << "  br label %" << body_lbl << "\n";
            out << body_lbl << ":\n";
            LoopCtx ctx{cond_lbl, exit_lbl, loop, scope};   // continue -> cond, break -> exit
            emitStmt(*stmt.children[1], syms, pool, fn_return_type, &ctx, scope, out, diag);
            if (!endsTerminated(stmt.children[1]->children)) {
                out << "  br label %" << cond_lbl << "\n";
            }

            out << cond_lbl << ":\n";
            ast::Node const& cond = *stmt.children[0];
            std::string cv = emitExpr(cond, syms, pool, out, diag,
                                      cond.inferred_type);
            std::string cbool = emitToBool(cv, cond.inferred_type, out);
            out << "  br i1 " << cbool << ", label %" << body_lbl
                << ", label %" << exit_lbl << "\n";

            out << exit_lbl << ":\n";
            // A non-completing loop (constant-true, no break) never reaches exit.
            if (stmt.non_completing) out << "  unreachable\n";
            return;
        }
        case ast::Kind::kForLongStmt: {
            // children[0]=cond, [1]=update, [2]=body, [3..]=varlist decls.
            // Run the varlist init stores once (allocas hoisted), then:
            // head: test cond -> body or exit; body -> update; update -> head.
            // continue -> update (then re-test), break -> exit.
            assert(stmt.children.size() >= 3 && "kForLongStmt needs cond+update+body");
            for (std::size_t i = 3; i < stmt.children.size(); i++) {
                if (stmt.children[i]) {
                    emitStmt(*stmt.children[i], syms, pool, fn_return_type, loop,
                             scope, out, diag);
                }
            }
            std::string head_lbl = newLabel("for_head");
            std::string body_lbl = newLabel("for_body");
            std::string upd_lbl  = newLabel("for_update");
            std::string exit_lbl = newLabel("for_exit");

            out << "  br label %" << head_lbl << "\n";
            out << head_lbl << ":\n";
            ast::Node const& cond = *stmt.children[0];
            std::string cv = emitExpr(cond, syms, pool, out, diag,
                                      cond.inferred_type);
            std::string cbool = emitToBool(cv, cond.inferred_type, out);
            out << "  br i1 " << cbool << ", label %" << body_lbl
                << ", label %" << exit_lbl << "\n";

            out << body_lbl << ":\n";
            LoopCtx ctx{upd_lbl, exit_lbl, loop, scope};   // continue -> update, break -> exit
            emitStmt(*stmt.children[2], syms, pool, fn_return_type, &ctx, scope, out, diag);
            if (!endsTerminated(stmt.children[2]->children)) {
                out << "  br label %" << upd_lbl << "\n";
            }

            out << upd_lbl << ":\n";
            // The update can't break/continue/return (resolve-enforced), so it
            // always falls through back to the head. Pass the enclosing loop ctx
            // (a nested loop inside the update carries its own).
            emitStmt(*stmt.children[1], syms, pool, fn_return_type, loop, scope, out, diag);
            out << "  br label %" << head_lbl << "\n";

            out << exit_lbl << ":\n";
            // A non-completing loop (constant-true, no break) never reaches exit.
            if (stmt.non_completing) out << "  unreachable\n";
            return;
        }
        case ast::Kind::kBreakStmt: {
            assert(loop && "kBreakStmt: break outside a loop survived resolve");
            // resolve stamped loop_levels = hops outward to the target frame.
            LoopCtx const* t = loop;
            for (int i = 0; i < stmt.loop_levels; i++) {
                assert(t->outer && "loop_levels exceeds the loop/switch context depth");
                t = t->outer;
            }
            // Destroy every class instance in the scopes this jump unwinds — down
            // to (but not including) the scope outside the target loop.
            emitUnwindDtors(scope, t->scope, out);
            out << "  br label %" << t->exit_label << "\n";
            return;
        }
        case ast::Kind::kContinueStmt: {
            assert(loop && "kContinueStmt: continue outside a loop survived resolve");
            LoopCtx const* t = loop;
            for (int i = 0; i < stmt.loop_levels; i++) {
                assert(t->outer && "loop_levels exceeds the loop/switch context depth");
                t = t->outer;
            }
            emitUnwindDtors(scope, t->scope, out);
            out << "  br label %" << t->header_label << "\n";
            return;
        }
        case ast::Kind::kGlobalScopeStmt:
            // `global;` opens the global lifetime for THIS scope: register the lazy-
            // global dtor registry so `__$global_dtor_all` runs at the scope's exit
            // (and on any `return` unwinding through it). No-op without lazy groups.
            if (g_has_lazy_globals && scope)
                scope->objs.push_back({"", widen::kNoType, "__$global_dtor_all"});
            return;
        case ast::Kind::kSwitchStmt: {
            // children[0]=scrutinee, [1..]=kCaseClause (a label-list +
            // children.back()=body block; text=="continue" => trailing
            // fall-through). Lower to an `llvm switch` dispatching to one block per
            // clause + an exit. There is NO implicit fall-through: a clause brs to
            // the exit at its body's end unless it has a trailing continue, which
            // brs to the next clause (a continue on the last clause falls off the
            // bottom -> exit). break/continue inside a body bind to the enclosing
            // loop (switch is transparent), so the enclosing `loop` ctx is passed
            // straight through. default's block is the switch instr's default label
            // (exit when there is no default).
            assert(!stmt.children.empty() && "kSwitchStmt needs a scrutinee");
            ast::Node const& scrut = *stmt.children[0];
            std::string sv = emitExpr(scrut, syms, pool, out, diag,
                                      scrut.inferred_type);
            std::string llty = llvmForRef(scrut.inferred_type);
            std::size_t n = stmt.children.size() - 1;   // clause count
            std::string exit_lbl = newLabel("switch_exit");
            if (n == 0) {                                // empty body: no clauses
                out << "  br label %" << exit_lbl << "\n";
                out << exit_lbl << ":\n";
                return;
            }
            std::vector<std::string> blk(n);
            for (std::size_t k = 0; k < n; k++) blk[k] = newLabel("case");
            std::string default_lbl = exit_lbl;
            for (std::size_t k = 0; k < n; k++) {
                ast::Node const& clause = *stmt.children[k + 1];
                std::size_t nlabel = clause.children.size() - 1;   // body = back()
                bool is_default = false;
                for (std::size_t j = 0; j < nlabel; j++)
                    if (!clause.children[j]) { is_default = true; break; }
                if (is_default) { default_lbl = blk[k]; break; }
            }
            out << "  switch " << llty << " " << sv << ", label %" << default_lbl
                << " [\n";
            for (std::size_t k = 0; k < n; k++) {
                ast::Node const& clause = *stmt.children[k + 1];
                std::size_t nlabel = clause.children.size() - 1;
                for (std::size_t j = 0; j < nlabel; j++) {
                    if (clause.children[j]) {
                        out << "    " << llty << " " << clause.children[j]->text
                            << ", label %" << blk[k] << "\n";
                    }
                }
            }
            out << "  ]\n";
            bool exit_reachable = (default_lbl == exit_lbl);   // no default clause
            for (std::size_t k = 0; k < n; k++) {
                ast::Node const& clause = *stmt.children[k + 1];
                ast::Node const& body = *clause.children.back();
                out << blk[k] << ":\n";
                emitStmt(body, syms, pool, fn_return_type, loop, scope, out, diag);
                if (!endsTerminated(body.children)) {
                    bool has_cont = (clause.text == "continue");
                    if (has_cont && k + 1 < n) {
                        out << "  br label %" << blk[k + 1] << "\n";   // fall through
                    } else {
                        out << "  br label %" << exit_lbl << "\n";     // exit switch
                        exit_reachable = true;
                    }
                }
            }
            out << exit_lbl << ":\n";
            if (!exit_reachable) out << "  unreachable\n";
            return;
        }
        case ast::Kind::kCaseClause:
            assert(false && "emitStmt: kCaseClause outside a switch");
            return;
        case ast::Kind::kAugAssignStmt:
            assert(false && "emitStmt: AugAssign survived desugar");
            return;
        case ast::Kind::kFunctionDef:
            // A nested function is lifted to a top-level function (emitted
            // separately by run); it produces no inline code in its host.
            return;
        case ast::Kind::kFunctionDecl:
            // A nested forward declaration produces no code.
            return;
        case ast::Kind::kProgram:
        case ast::Kind::kStringLiteral:
        case ast::Kind::kIntLiteral:
        case ast::Kind::kUintLiteral:
        case ast::Kind::kCharLiteral:
        case ast::Kind::kBoolLiteral:
        case ast::Kind::kFloatLiteral:
        case ast::Kind::kNullptrLiteral:
        case ast::Kind::kIdentExpr:
        case ast::Kind::kUnaryExpr:
        case ast::Kind::kBinaryExpr:
        case ast::Kind::kAddrOfExpr:
        case ast::Kind::kDerefExpr:
        case ast::Kind::kIndexExpr:
        case ast::Kind::kTupleExpr:
        case ast::Kind::kCastExpr:
        case ast::Kind::kConvertExpr:
        case ast::Kind::kNewExpr:
        case ast::Kind::kFuncAddrExpr:
        case ast::Kind::kSeqExpr:
        case ast::Kind::kBumpExpr:
        case ast::Kind::kPreIncExpr:
        case ast::Kind::kPostIncExpr:
        case ast::Kind::kParam:
            assert(false && "emitStmt: reached non-statement node kind");
            return;
    }
    assert(false && "emitStmt: unhandled ast::Kind");
    __builtin_unreachable();
}

// "Last statement completes by returning" — a trailing kReturnStmt, or a
// trailing kBlockStmt whose last statement does (recurse). Mirrors classify's
// endsInReturn so the codegen terminator decision matches the upstream check.
bool endsInReturn(std::vector<std::unique_ptr<ast::Node>> const& stmts) {
    // The last EXECUTABLE statement decides — a trailing nested definition is
    // not executable code (a `void;`-suppressed dead tail may leave one last;
    // mirrors classify's endsInReturn).
    for (auto it = stmts.rbegin(); it != stmts.rend(); ++it) {
        if (!*it) continue;
        if ((*it)->kind == ast::Kind::kFunctionDef
            || (*it)->kind == ast::Kind::kFunctionDecl) continue;
        return endsInReturnNode(**it);
    }
    return false;
}

// A single statement guarantees a return: a return, a block whose tail does, or
// an if/else with an else where both arms do. Mirrors classify's endsInReturn so
// the codegen terminator decision matches the upstream return-correctness check.
// Whether a `break` targeting THIS switch/loop appears in `s` — i.e. a break not
// captured by a nested loop/switch. Used to tell whether a switch clause can
// escape to after the switch (so it is not a return-terminator, and its exit
// block is reachable). Does NOT descend into nested capturing constructs.
bool containsBreak(ast::Node const& s) {
    if (s.kind == ast::Kind::kBreakStmt) return true;
    if (s.kind == ast::Kind::kWhileStmt || s.kind == ast::Kind::kDoWhileStmt
        || s.kind == ast::Kind::kForLongStmt || s.kind == ast::Kind::kSwitchStmt) {
        return false;   // a nested loop/switch captures its own breaks
    }
    for (auto const& ch : s.children) if (ch && containsBreak(*ch)) return true;
    return false;
}

// A switch is a return-terminator iff it has a default AND every clause body
// ends in a return AND no clause has a break that escapes to after the switch.
bool switchEndsInReturn(ast::Node const& s);

bool endsInReturnNode(ast::Node const& s) {
    if (s.kind == ast::Kind::kReturnStmt) return true;
    if (s.kind == ast::Kind::kBlockStmt) return endsInReturn(s.children);
    if (s.kind == ast::Kind::kIfStmt && s.children.size() > 2
        && s.children[2]) {
        return endsInReturnNode(*s.children[1])
            && endsInReturnNode(*s.children[2]);
    }
    if (s.kind == ast::Kind::kSwitchStmt) return switchEndsInReturn(s);
    // A non-completing loop (resolve-flagged constant-true, no break) never falls
    // through — like a return, it terminates control. Its exit block already gets
    // an `unreachable`, so the function epilogue must not append a `ret`.
    if (s.kind == ast::Kind::kWhileStmt || s.kind == ast::Kind::kDoWhileStmt
        || s.kind == ast::Kind::kForLongStmt) {
        return s.non_completing;
    }
    return false;
}

bool switchEndsInReturn(ast::Node const& s) {
    // Mirrors classify: a switch terminates iff it has a default, no clause has an
    // escaping break, and every clause's exit reaches a return. With no implicit
    // fall-through a non-returning clause is acceptable only if it has a trailing
    // continue into a LATER clause (the chain must end in a return).
    bool has_default = false;
    for (std::size_t i = 1; i < s.children.size(); i++) {
        ast::Node const& clause = *s.children[i];
        std::size_t nlabel = clause.children.size() - 1;
        for (std::size_t j = 0; j < nlabel; j++)
            if (!clause.children[j]) has_default = true;
        if (containsBreak(*clause.children.back())) return false;
    }
    if (!has_default) return false;
    for (std::size_t i = 1; i < s.children.size(); i++) {
        ast::Node const& clause = *s.children[i];
        if (endsInReturnNode(*clause.children.back())) continue;
        bool has_cont = (clause.text == "continue");
        bool is_last = (i + 1 == s.children.size());
        if (!has_cont || is_last) return false;
    }
    return true;
}

// "This statement always transfers control away" — return / break / continue,
// or a block / both-armed-if whose paths all do. Broader than endsInReturn
// (which return-correctness needs); this drives the br-emit decisions where a
// block must NOT emit a fall-through branch after an already-terminated tail (an
// if-arm's br-to-merge, a while body's back-edge). A COMPLETING loop is NOT
// terminating: it reaches its own exit, so control falls through to what follows
// it. A NON-completing loop (constant-true, no break) IS terminating — its exit
// block is `unreachable`, so no fall-through branch may follow it.
bool endsTerminated(std::vector<std::unique_ptr<ast::Node>> const& stmts) {
    if (stmts.empty() || !stmts.back()) return false;
    return endsTerminatedNode(*stmts.back());
}

bool endsTerminatedNode(ast::Node const& s) {
    if (s.kind == ast::Kind::kReturnStmt
        || s.kind == ast::Kind::kBreakStmt
        || s.kind == ast::Kind::kContinueStmt) return true;
    if (s.kind == ast::Kind::kBlockStmt) return endsTerminated(s.children);
    if (s.kind == ast::Kind::kIfStmt && s.children.size() > 2
        && s.children[2]) {
        return endsTerminatedNode(*s.children[1])
            && endsTerminatedNode(*s.children[2]);
    }
    // A switch transfers control away iff no path reaches after it: every clause
    // is a return-terminator (the switchEndsInReturn condition already excludes
    // escaping breaks and requires a default).
    if (s.kind == ast::Kind::kSwitchStmt) return switchEndsInReturn(s);
    // A non-completing loop's exit is `unreachable` — control never falls past it.
    if (s.kind == ast::Kind::kWhileStmt || s.kind == ast::Kind::kDoWhileStmt
        || s.kind == ast::Kind::kForLongStmt) {
        return s.non_completing;
    }
    return false;
}

// Collect every (non-const) local declaration reachable in this function so its
// alloca can be hoisted to the entry block (see emitFunction). Walks the whole
// subtree — statement bodies AND expression operands — because a PPID-lowered
// complex inc/dec hides a `_$lv` reference decl inside a kSeqExpr that sits in an
// expression position (a call arg, an rhs, a condition). A nested function owns
// its own locals, so its body is NOT descended.
void collectVarDecls(ast::Node const& s, std::vector<ast::Node const*>& out) {
    if (s.kind == ast::Kind::kFunctionDef || s.kind == ast::Kind::kFunctionDecl)
        return;
    if (s.kind == ast::Kind::kVarDeclStmt && !s.is_const) out.push_back(&s);
    for (auto const& ch : s.children) if (ch) collectVarDecls(*ch, out);
}

// An EXTERNAL function (declared in an imported `.slh`, defined in another TU):
// emit an LLVM `declare` so a call site in this module is a valid reference that
// the linker binds to the other object's `define`. Mirrors emitFunction's
// signature (same sret lowering, same symbol via fn.name = functionSymbol) but has
// no body and names no parameters — a prototype is types-only.
// The EMITTED symbol of a function node. A ctor/dtor node carries the COMPLETE
// method's name (`C__$ctor`), but what its body IS is the user's `_(){}` — emitted as
// `C__$ctor__impl` and called by the complete method, which run() materializes
// separately. Every other function emits its own name.
//
// THE DEFINE AND THE DECLARE MUST AGREE, so both go through here. They did not: this
// suffix lived inline in emitFunction only, so a hook DECLARATION emitted a `declare`
// naming the COMPLETE method — a symbol that TU also defines — instead of the impl.
std::string emitSymbol(ast::Node const& fn) {
    // The synthesized complete ctor of an opaque class already carries the final
    // `<C>__$ctor` symbol — it IS the complete method, not a user body — so emit it verbatim.
    if (fn.complete_ctor) return fn.name;
    auto endsWith = [](std::string const& s, std::string const& suf) {
        return s.size() >= suf.size()
            && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
    };
    if (endsWith(fn.name, "__$ctor") || endsWith(fn.name, "__$dtor"))
        return fn.name + "__impl";
    return fn.name;
}

void emitDeclare(ast::Node const& fn, std::ostream& out) {
    bool sret = isSretReturn(fn.return_type);
    std::string ret_llty = sret ? "void" : llvmForRef(fn.return_type);
    out << "declare " << ret_llty << " @" << emitSymbol(fn) << "(";
    bool need_comma = false;
    if (sret) { out << "ptr"; need_comma = true; }
    for (size_t i = 0; i < fn.params.size(); i++) {
        if (need_comma) out << ", ";
        out << llvmForRef(fn.params[i]->return_type);
        need_comma = true;
    }
    out << ")\n";
}

void emitFunction(ast::Node const& fn, strings::Pool& pool,
                  std::ostream& out, diagnostic::Sink& diag) {
    // A non-primitive (hook-bearing) return is lowered to sret: the function
    // returns void and takes a leading caller-provided slot `%sret.in` it
    // CONSTRUCTS the result into (see kReturnStmt). POD / primitive returns are
    // unchanged (returned by value).
    bool sret = isSretReturn(fn.return_type);
    std::string ret_llty = sret ? "void" : llvmForRef(fn.return_type);
    bool internal = fn.internal_def;
    bool is_main = emitSymbol(fn) == "main";
    g_site_fn = readableSymbol(emitSymbol(fn));
    out << "define " << (internal ? "internal " : "")
        << ret_llty << " @" << emitSymbol(fn) << "(";
    bool need_comma = false;
    if (sret) {
        out << "ptr %sret.in";
        need_comma = true;
    }
    for (size_t i = 0; i < fn.params.size(); i++) {
        ast::Node const& p = *fn.params[i];
        if (need_comma) out << ", ";
        std::string p_llty = llvmForRef(p.return_type);
        out << p_llty << " %arg." << i;
        need_comma = true;
    }
    // A lifted nested function takes one extra `ptr` arg per capture (the host
    // variable's address — by reference).
    for (size_t i = 0; i < fn.captures.size(); i++) {
        if (need_comma) out << ", ";
        out << "ptr %cap." << i;
        need_comma = true;
    }
    out << ") {\n";
    // THE LAYOUT PREAMBLE runs first: every owner-computed layout word is filled
    // before any code in the program reads one. main's own reads follow the
    // preamble's stores in this very function, so they are not invariant here.
    struct InvariantScope {
        bool saved = g_layout_words_invariant;
        ~InvariantScope() { g_layout_words_invariant = saved; }
    } invariant_scope;
    if (is_main) {
        g_layout_words_invariant = false;
        g_has_main = true;
        out << "  call void @__$layout_run()\n";
        // THE MEMORY MANAGER starts before any statement of main can allocate.
        out << "  call void @" << g_init_sym << "()\n";
    }

    SymTab syms;
    // A capture's SymTab "alloca" IS the incoming ptr arg — reads/writes load /
    // store through the host variable's address (no fresh alloca / store).
    for (size_t i = 0; i < fn.captures.size(); i++) {
        std::string cap_llty = llvmForRef(fn.capture_types[i]);
        syms[fn.captures[i]] =
            {std::string("%cap.") + std::to_string(i), cap_llty,
             fn.capture_types[i]};
    }
    // Alloca + store-in each param so the body can read/write it like a local.
    // Register under the param's resolved_entry_id (stamped by classify's
    // body-frame seeding).
    std::string recv_reg;
    widen::TypeRef recv_ptr_ty = widen::kNoType;
    for (size_t i = 0; i < fn.params.size(); i++) {
        ast::Node const& p = *fn.params[i];
        std::string p_llty = llvmForRef(p.return_type);
        std::string regname = std::string("%") + p.name;
        out << "  " << regname << " = alloca " << p_llty << "\n";
        out << "  store " << p_llty << " %arg." << i
            << ", ptr " << regname << "\n";
        syms[p.resolved_entry_id] = {regname, p_llty, p.return_type};
        if (p.name == "_$recv") { recv_reg = regname; recv_ptr_ty = p.return_type; }
    }
    // `self` — the receiver OBJECT, an address-aliased local. Its storage IS the
    // target of `_$recv`, so its address is that pointer's VALUE (load it once). The
    // SymTab entry holds that address: reads/writes/field-GEPs go through it, and
    // `^self` returns it (= `_$recv`). No fresh alloca — like a capture.
    if (fn.self_entry_id >= 0 && !recv_reg.empty()) {
        widen::TypeRef self_ty = widen::get(widen::strip(recv_ptr_ty)).pointee;
        std::string obj = newTmp("self");
        out << "  " << obj << " = load ptr, ptr " << recv_reg << "\n";
        syms[fn.self_entry_id] = {obj, llvmForRef(self_ty), self_ty};
    }
    // (The vtable pointer is stamped at CONSTRUCTION — emitConstructHooks — before the
    // ctor body runs, so a virtual call inside a ctor already dispatches correctly and a
    // virtual class with no user ctor is still stamped.)
    // Hoist every local's alloca into the entry block. An alloca emitted at its
    // declaration site would re-allocate stack on every pass through an
    // enclosing loop — unbounded growth → stack overflow (the v1 bug). The entry
    // block runs exactly once, so each local is allocated exactly once. Every
    // decl carries a distinct entry id, so the id-suffixed register names never
    // collide across shadowing/scopes; reads resolve by id via the SymTab, and
    // the kVarDeclStmt arm emits only the initializer store.
    std::vector<ast::Node const*> decls;
    for (auto const& s : fn.children) {
        if (s) collectVarDecls(*s, decls);
    }
    for (ast::Node const* d : decls) {
        std::string llty = llvmForRef(d->return_type);
        // NRVO: the returned local's storage IS the caller's slot — no alloca; its
        // construction (and reads/writes) go straight through %sret.in.
        if (d->nrvo) {
            syms[d->resolved_entry_id] = {"%sret.in", llty, d->return_type};
            continue;
        }
        // A const char array bound to a string literal ALIASES it: its storage is the
        // pooled constant (read-only, static), so no alloca and no copy.
        if (d->alias_literal) {
            assert(!d->children.empty() && d->children[0]
                && d->children[0]->kind == ast::Kind::kStringLiteral
                && "alias_literal decl must keep its string literal init");
            syms[d->resolved_entry_id] = {
                "@.str_" + std::to_string(strings::add(pool, d->children[0]->text)),
                llty, d->return_type};
            continue;
        }
        std::string regname = std::string("%") + d->name + "."
            + std::to_string(d->resolved_entry_id);
        // DYNAMIC storage — an imported opaque class, a computed-layout class, or
        // a tuple/array embedding one — has only the `{ i8 }` placeholder LLVM
        // type, so size the alloca by the size VALUE (an absolute-symbol constant
        // or the convention expression). Over-align to kOpaqueAlign — this TU
        // can't know the real alignment, and 16 satisfies any scalar field. (An
        // opaque class's completer knows the layout, so its own instances still
        // alloca the real struct.)
        widen::TypeRef ds = widen::strip(d->return_type);
        if (dynamicStorage(ds)) {
            std::string sz = emitSizeValue(ds, /*round16=*/false, out);
            out << "  " << regname << " = alloca i8, i64 " << sz
                << ", align " << widen::kOpaqueAlign << "\n";
        } else {
            out << "  " << regname << " = alloca " << llty << "\n";
        }
        syms[d->resolved_entry_id] = {regname, llty, d->return_type};
    }
    // The function body is the outermost dtor scope: a class instance declared
    // at top level is destroyed at the function's exit. An explicit `return`
    // unwinds this scope itself; the implicit fall-through below does it here.
    // Seed the SymTab with every file-local global (see seedGlobalSyms).
    seedGlobalSyms(syms);
    DtorScope root_scope;
    // main's FIRST exit entry, so it unwinds LAST on every exit (fall-through and each
    // return): after every local and after the global dtor registry (`global;`), whose
    // destructors may still free.
    if (is_main) root_scope.objs.push_back({"", widen::kNoType, g_exit_sym});
    // The global lifetime is opened by a `global;` statement (auto-inserted at the
    // top of `main` by desugar, or placed explicitly) — its emitStmt registers the
    // dtor registry in the scope where it appears. No `main`-name special-case here.
    for (auto const& s : fn.children) {
        emitStmt(*s, syms, pool, fn.return_type, /*loop=*/nullptr, &root_scope,
                 out, diag);
    }
    // A void function that falls through its body needs an implicit `ret void`
    // terminator — without it the block is unterminated and llc rejects the IR.
    // A non-void function without a trailing return is rejected by classify, so
    // reaching here non-void means that check regressed; assert rather than
    // emit an unterminated block. The guard also means an explicit trailing
    // return won't double-terminate once bare `return;` is supported. A trailing
    // block counts if ITS last statement returns (mirrors classify's recursion).
    if (!endsInReturn(fn.children)) {
        assert(widen::form(fn.return_type) == widen::Type::Form::kVoid
            && "emitFunction: non-void function reached codegen without a trailing return");
        emitScopeDtors(root_scope, out);   // destroy function-scope instances
        out << "  ret void\n";
    }
    out << "}\n";
}

// Collect nested function definitions reachable in a statement subtree (a host
// body), so they can be lifted to top-level functions.
void collectNestedFunctions(ast::Node const& s,
                            std::vector<ast::Node const*>& out) {
    for (auto const& ch : s.children) {
        if (!ch) continue;
        if (ch->kind == ast::Kind::kFunctionDef) out.push_back(ch.get());
        collectNestedFunctions(*ch, out);
    }
}

// Every FOREIGN C declaration anywhere in the tree (file / namespace / block / class).
// A foreign fn's `declare` must appear once at module scope no matter where it was
// declared, so codegen collects them all (then dedups by symbol) rather than relying on
// the top-level walk, which never descends into function bodies.
void collectForeignDecls(ast::Node const& s,
                         std::vector<ast::Node const*>& out) {
    if (s.kind == ast::Kind::kFunctionDecl && s.is_foreign) out.push_back(&s);
    for (auto const& ch : s.children)
        if (ch) collectForeignDecls(*ch, out);
}

// Construct one global in place: store its initializer (an array filled from a tuple
// literal needs the element walk; any other value stores whole) THEN run the lifecycle
// ctor hooks. Mirrors the local class/aggregate decl path; shared by the lone-compound
// global thunk and the group ctor thunk so every global constructs identically.
void emitGlobalConstruct(ast::GlobalVar const& gv, strings::Pool& pool,
                         std::ostream& out, diagnostic::Sink& diag) {
    std::string addr = "@" + gv.symbol;
    // A RUNTIME-SIZED global lives on the heap (see emitVarAddr): allocate at the
    // size VALUE (the completer's absolute symbol / the convention expression —
    // exactly what a single `new` mallocs), park the pointer in the slot, and
    // construct THERE. The touch thunk set its sentinel before calling this, so an
    // access inside the construction (or the user ctor) does not re-enter.
    if (widen::sizeIsDynamic(gv.type)) {
        std::string sz = emitSizeValue(gv.type, /*round16=*/false, out);
        std::string p = newTmp("gnew");
        int site_file = gv.init ? gv.init->file_id : -1;
        int site_tok = gv.init ? gv.init->tok : -1;
        out << "  " << p << " = call ptr @" << g_alloc_site_sym << "(i64 " << sz << ", "
            << allocSiteArg(site_file, site_tok, "global " + readableSymbol(gv.symbol),
                            gv.type, pool)
            << ")\n";
        out << "  store ptr " << p << ", ptr " << addr << "\n";
        addr = p;
    }
    SymTab gsyms;
    seedGlobalSyms(gsyms);
    // A global constructs through the shared funnel: fill from its init (null →
    // default-construct) then run ctor hooks. Its dtor runs through the global
    // registry (emitGlobalDestruct), not a DtorScope, so register_dtor is false;
    // and a global's init is always stored/filled, never sret-built-in-place.
    emitConstructAt(addr, gv.type, llvmForRef(gv.type),
                    gv.init ? gv.init.get() : nullptr, /*is_move=*/false,
                    /*sret_in_place=*/false, /*register_dtor=*/false,
                    /*scope=*/nullptr, gsyms, pool, out, diag);
}

// Destruct one global in place (reverse-order field/base dtor chain). A RUNTIME-SIZED
// global is destroyed through its slot's pointer, then freed and the slot nulled —
// a `delete`. The thunk runs once per touched group, so the balance holds.
void emitGlobalDestruct(ast::GlobalVar const& gv, std::ostream& out) {
    if (widen::sizeIsDynamic(gv.type)) {
        std::string p = newTmp("gobj");
        out << "  " << p << " = load ptr, ptr @" << gv.symbol << "\n";
        emitDestructHooks(p, gv.type, out);
        out << "  call void @" << g_free_sym << "(ptr " << p << ")\n";
        out << "  store ptr null, ptr @" << gv.symbol << "\n";
        return;
    }
    emitDestructHooks("@" + gv.symbol, gv.type, out);
}

}  // namespace

void run(ast::Tree const& tree, token::List const& tokens, std::ostream& out,
         diagnostic::Sink& diag) {
    g_tokens = &tokens;
    strings::Pool pool;
    g_const_aggs.clear();

    std::ostringstream body;
    std::vector<ast::Node const*> nested;
    // A vtable global per virtual class: `[N x ptr]` of the class's slot implementations.
    // Collect their class symbols too, so each class's ctor stamps its own vtable. (A
    // global may reference a function symbol defined later in the module — LLVM resolves
    // the forward reference.)
    g_vtable_syms.clear();
    g_on_demand.clear();
    g_deleted_transfers = &tree.deleted_transfers;
    g_alloc_sym = tree.alloc_symbol;
    g_alloc_site_sym = tree.alloc_site_symbol;
    g_free_sym = tree.free_symbol;
    g_init_sym = tree.init_symbol;
    g_exit_sym = tree.exit_symbol;
    // Every function symbol the top-level loop declares or defines: the prologue
    // declares the memory manager's symbols only when this TU does neither (memory.sl
    // DEFINES them; an importer of slids.memory that calls them DECLARES them).
    std::set<std::string> module_fns;
    for (ast::Vtable const& vt : tree.vtables) {
        g_vtable_syms.insert(vt.class_symbol);
        body << "@" << vt.class_symbol
             << "__$vtable = private unnamed_addr constant ["
             << vt.slot_symbols.size() << " x ptr] [";
        for (std::size_t i = 0; i < vt.slot_symbols.size(); i++) {
            if (i) body << ", ";
            if (vt.slot_symbols[i].empty()) body << "ptr null";   // a pure slot
            else body << "ptr @" << vt.slot_symbols[i];
        }
        body << "]\n\n";
    }
    // File-local globals: emit one `internal @`-global per declaration, initialized
    // to its folded static constant (a literal init emits no instructions). Register
    // them in g_globals so use sites load/store through the symbol.
    g_globals.clear();
    // A gated global (touch_symbol set — a lone compound global or any group member)
    // has zero-init storage; its synthesized ctor thunk (emitted below) constructs it in
    // place on first touch. Only a STATIC global (no gate) emits a folded constant init.
    for (auto const& [id, gv] : tree.globals) {
        g_globals[id] = &gv;
        // A RUNTIME-SIZED global's symbol is a POINTER SLOT (null until its touch
        // thunk heap-allocates the object — emitVarAddr). The shape rides the
        // UNIVERSAL size predicate, never this TU's view of the layout: a header
        // global is one symbol shared by every object file, so the completer's own
        // global takes the slot too, or the TUs would disagree on what `@sym` holds.
        bool indirect = widen::sizeIsDynamic(gv.type);
        assert((!indirect || !gv.touch_symbol.empty())
               && "runtime-sized global must be gated (class-bearing => lazy)");
        std::string llty = indirect ? "ptr" : llvmForRef(gv.type);
        // A header-declared global NOT defined in this TU is a `declare` — an `external
        // global`, no storage, no init; every access links to the defining object's.
        if (gv.external_link && !gv.defined_here) {
            body << "@" << gv.symbol << " = external global " << llty << "\n";
            continue;
        }
        std::string init = indirect ? "null" : "zeroinitializer";
        if (gv.init && gv.touch_symbol.empty()) {
            SymTab no_syms;
            std::ostringstream scratch;
            init = emitExpr(*gv.init, no_syms, pool, scratch, diag, gv.type);
            // BACKSTOP assert, not a user diagnostic: a non-constant static-global init is
            // already rejected upstream with a caret ("Initializer ... is not a constant
            // expression" — pinned by the global.sl negative). A non-empty scratch here
            // means only a compiler bug let a runtime expr reach a static global, so an
            // unattributed abort is correct. (A GATED global's init is constructed in its
            // thunk, so it never takes this branch.)
            assert(scratch.str().empty()
                && "static global initializer must fold to a pure constant");
        }
        // A header-declared global DEFINED here is the external symbol importers link to;
        // a `.sl`-local global stays `internal`.
        char const* link = gv.external_link ? "" : "internal ";
        body << "@" << gv.symbol << " = " << link << "global " << llty << " "
             << init << "\n";
    }
    if (!tree.globals.empty()) body << "\n";
    // Lazy global groups: the runtime LIFO dtor registry + a per-group sentinel and
    // touch thunk. touch = check sentinel; on first call set it, REGISTER the dtor
    // (before running the ctor, so registration order == ctor-invocation order and
    // the reverse-order teardown is correct), then run the ctor.
    g_has_lazy_globals = !tree.global_groups.empty();
    if (g_has_lazy_globals) {
        // The global dtor registry is a program-wide singly-linked list: one
        // `linkonce_odr` head pointer + walker (every TU emits an identical copy and the
        // linker keeps ONE), plus a statically-allocated node per lazy group PREPENDED at
        // first touch. Size-independent, so it composes across TUs — a global defined in
        // one object and torn down by `main` in another share the one list. (Replaced a
        // per-TU fixed `[K x ptr]` array + count, which neither composed nor sized across
        // TUs — main would have run only its own object's array.) A node is `{ next, fn }`;
        // touch sets next = old head then head = node, so the newest is at the front and
        // the walker (head-first) tears down in reverse construction order. The walker
        // CLEARS the head, so a second `global;` sees an empty list.
        body << "@__$global_dtor_head = linkonce_odr global ptr null\n\n";
        body << "define linkonce_odr void @__$global_dtor_all() {\n"
             << "entry:\n"
             << "  %head = load ptr, ptr @__$global_dtor_head\n"
             << "  store ptr null, ptr @__$global_dtor_head\n"
             << "  br label %loop\n"
             << "loop:\n"
             << "  %n = phi ptr [ %head, %entry ], [ %next, %bodyb ]\n"
             << "  %z = icmp eq ptr %n, null\n"
             << "  br i1 %z, label %exitb, label %bodyb\n"
             << "bodyb:\n"
             << "  %fslot = getelementptr { ptr, ptr }, ptr %n, i32 0, i32 1\n"
             << "  %fn = load ptr, ptr %fslot\n"
             << "  call void %fn()\n"
             << "  %nslot = getelementptr { ptr, ptr }, ptr %n, i32 0, i32 0\n"
             << "  %next = load ptr, ptr %nslot\n"
             << "  br label %loop\n"
             << "exitb:\n"
             << "  ret void\n}\n\n";
        for (ast::GlobalGroup const& g : tree.global_groups) {
            // A header-declared group NOT defined here: the machinery (sentinel, node,
            // touch, ctor/dtor) is the DEFINING TU's. This TU only `declare`s the shared
            // touch thunk so its access sites can call it.
            if (g.external_link && !g.defined_here) {
                body << "declare void @" << g.touch_symbol << "()\n\n";
                continue;
            }
            body << "@" << g.sentinel_symbol << " = internal global i1 false\n";
            // A group with a dtor gets a static list node { next, fn }, fn baked to its
            // dtor thunk; touch fills next and prepends it onto the shared head.
            if (!g.dtor_symbol.empty())
                body << "@" << g.dtor_symbol << ".node = internal global { ptr, ptr } "
                     << "{ ptr null, ptr @" << g.dtor_symbol << " }\n";
            // The touch thunk is the ONE symbol an importer may call (the shared
            // stable name of a header-declared global); a private group's touch
            // and every ctor/dtor thunk are per-TU NUMBERED names — internal, or
            // two TUs whose numbering happens to overlap collide at link.
            body << "define " << (g.external_link ? "" : "internal ")
                 << "void @" << g.touch_symbol << "() {\n"
                 << "entry:\n"
                 << "  %s = load i1, ptr @" << g.sentinel_symbol << "\n"
                 << "  br i1 %s, label %done, label %init\n"
                 << "init:\n"
                 << "  store i1 true, ptr @" << g.sentinel_symbol << "\n";
            if (!g.dtor_symbol.empty())
                body << "  %old = load ptr, ptr @__$global_dtor_head\n"
                     << "  %nx = getelementptr { ptr, ptr }, ptr @" << g.dtor_symbol
                     << ".node, i32 0, i32 0\n"
                     << "  store ptr %old, ptr %nx\n"
                     << "  store ptr @" << g.dtor_symbol
                     << ".node, ptr @__$global_dtor_head\n";
            body << "  call void @" << g.ctor_symbol << "()\n"
                 << "  br label %done\n"
                 << "done:\n"
                 << "  ret void\n}\n\n";
        }
        // Synthesized ctor/dtor thunk BODIES. The generic touch thunk above already
        // gates each group and registers its dtor. A group constructs its members in
        // declaration order THEN runs the user `_()`; on teardown it runs the user `~()`
        // THEN destructs its members in REVERSE. A lone compound global is the
        // degenerate one-member group (synth_global_id), constructed identically.
        for (ast::GlobalGroup const& g : tree.global_groups) {
            if (g.external_link && !g.defined_here) continue;   // definer's, declared above
            std::vector<int> members = g.member_ids;
            if (g.synth_global_id >= 0) members = { g.synth_global_id };
            body << "define internal void @" << g.ctor_symbol << "() {\nentry:\n";
            for (int id : members)
                emitGlobalConstruct(tree.globals.at(id), pool, body, diag);
            if (!g.user_ctor_symbol.empty())
                body << "  call void @" << g.user_ctor_symbol << "()\n";
            body << "  ret void\n}\n\n";
            if (!g.dtor_symbol.empty()) {
                body << "define internal void @" << g.dtor_symbol << "() {\nentry:\n";
                if (!g.user_dtor_symbol.empty())
                    body << "  call void @" << g.user_dtor_symbol << "()\n";
                for (auto it = members.rbegin(); it != members.rend(); ++it)
                    emitGlobalDestruct(tree.globals.at(*it), body);
                body << "  ret void\n}\n\n";
            }
        }
    }
    for (auto const& n : tree.nodes) {
        if (n->kind != ast::Kind::kProgram) continue;
        for (auto const& fn : n->children) {
            if (diagnostic::hasErrors(diag)) break;   // stop at the first error
            if (fn->kind == ast::Kind::kFunctionDef
                || (fn->external_decl && !fn->is_foreign))
                module_fns.insert(emitSymbol(*fn));
            if (fn->external_decl && !fn->is_foreign) {
                // NOT written in this TU — either a header's DECLARATION (defined in
                // another TU), or a SYNTHESIZED member of a class whose symbols another
                // TU owns (desugar flags those; they arrive as real kFunctionDefs with a
                // body resolve minted, and emitting it would collide with the owner's).
                // Either way it is a `declare`, never a body. Checked before the kind
                // dispatch precisely because the second case is a kFunctionDef. A FOREIGN
                // decl is skipped here — collected + deduped below (it may appear nested).
                emitDeclare(*fn, body);
            } else if (fn->kind == ast::Kind::kFunctionDef && fn->on_demand) {
                std::ostringstream def;
                emitFunction(*fn, pool, def, diag);
                g_on_demand[emitSymbol(*fn)] = def.str();
            } else if (fn->kind == ast::Kind::kFunctionDef) {
                emitFunction(*fn, pool, body, diag);
                collectNestedFunctions(*fn, nested);
            } else if (fn->kind == ast::Kind::kFunctionDecl) {
                // A local forward declaration carries no body to emit — its definition
                // emits the define.
            } else if (fn->kind == ast::Kind::kVarDeclStmt && fn->is_const) {
                // intentional n/a: file-scope const has no runtime form;
                // constfold substituted every use to a literal.
            } else {
                assert(false
                    && "codegen run: unexpected node kind at program scope "
                       "(resolve should have rejected)");
            }
        }
    }
    // Lift each nested function to a top-level function.
    for (ast::Node const* fn : nested) {
        if (diagnostic::hasErrors(diag)) break;   // stop at the first error
        emitFunction(*fn, pool, body, diag);
    }
    // Foreign C `declare`s — collected from the whole tree (any scope) and deduped by
    // symbol, so a fn imported in more than one place declares once.
    {
        std::vector<ast::Node const*> foreign;
        for (auto const& n : tree.nodes)
            if (n->kind == ast::Kind::kProgram) collectForeignDecls(*n, foreign);
        std::set<std::string> seen;
        for (ast::Node const* fn : foreign)
            if (seen.insert(emitSymbol(*fn)).second) emitDeclare(*fn, body);
    }
    // Per-class COMPLETE constructor / destructor. `@<Name>__$ctor(obj)` builds each
    // hook-carrying field (base at slot 0 first), stamps the vtable, then runs the user
    // ctor body `@<Name>__$ctor__impl`; `@<Name>__$dtor(obj)` mirrors it — stamp, user
    // dtor body, then the reverse-order field + base-subobject teardown. The dtor sits
    // at vtable slot 0, so `delete base_ptr` dispatches the most-derived one and the
    // whole chain runs. Every construction / destruction site calls these (the dispatch
    // in emitConstructHooks / emitDestructHooks). Only a NON-TRIVIAL class (a hook at
    // some leaf) gets a method; a trivial class emits none and its sites do value-init
    // only. Emitted for virtual AND non-virtual classes (the vtable stamp is gated).
    // WHERE they are emitted follows the class's LINKAGE. A `.sl` class is private to this
    // TU, so its complete methods stay `internal`. An OWNED header class's are emitted
    // ONCE, by its owning `.sl` (the one defining its `_`/`~`), with external linkage;
    // every other importer only DECLARES them — it cannot see the user hook bodies the
    // complete method calls, and it would collide with the owner's definition. An
    // unowned (kPerTU) header class has no user hooks: each TU defines them `internal`,
    // on demand (g_on_demand).
    for (widen::TypeRef ct : tree.classes) {
        if (diagnostic::hasErrors(diag)) break;
        widen::TypeRef cs = widen::strip(ct);
        std::string sym = widen::classSymbol(cs);
        bool declare_only = widen::slidLinkage(cs) == widen::Type::Linkage::kDeclare;
        bool per_tu = widen::slidLinkage(cs) == widen::Type::Linkage::kPerTU;
        bool def_internal = widen::slidLinkage(cs) == widen::Type::Linkage::kInternal
            || per_tu;
        char const* def = def_internal ? "define internal void @" : "define void @";
        // When we emit the complete method we emit a CALL to the user's hook body, so we
        // must also name that body. If it is not ours — a header's `_();` defined in some
        // other `.sl`, which the model allows for any declared member — the call needs a
        // `declare`. Without it this module referenced a value it never defined: IR that
        // slidsc emitted happily and only llc rejected.
        // An OPAQUE class ALWAYS needs a complete ctor even with no hooks: an importer
        // can't fill its hidden fields, so it must call @C__$ctor to default-construct them.
        bool opaque = widen::slidOpaque(cs);
        if (typeNeedsHook(cs, /*ctor=*/true) || opaque) {
            if (declare_only) {
                // Importer: it calls @C__$ctor (full default construction). $pctor is the
                // completer's private business — never referenced here.
                body << "declare void @" << sym << "__$ctor(ptr)\n\n";
            } else if (opaque) {
                // Completer of an incomplete class. The complete ctor @C__$ctor is a
                // SYNTHESIZED placement-new method (resolve → the ordinary function path),
                // so it is NOT emitted here. What IS emitted is @C__$pctor (internal): the
                // hook body a same-TU (known-layout) construction calls directly after
                // filling fields at the site, and the target @C__$ctor's placement-new
                // dispatches to for the hooks.
                if (widen::get(cs).has_ctor && !widen::slidCtorHere(cs))
                    body << "declare void @" << sym << "__$ctor__impl(ptr)\n\n";
                body << "define internal void @" << sym << "__$pctor(ptr %o) {\n";
                emitClassCtorBody("%o", cs, body);
                body << "  ret void\n}\n\n";
            } else {
                // A kPerTU class has no user hooks (its header declares none), so its
                // complete ctor is self-contained — emitted on demand.
                std::ostringstream od;
                std::ostream& to = per_tu ? od : static_cast<std::ostream&>(body);
                if (widen::get(cs).has_ctor && !widen::slidCtorHere(cs))
                    to << "declare void @" << sym << "__$ctor__impl(ptr)\n\n";
                to << def << sym << "__$ctor(ptr %o) {\n";
                emitClassCtorBody("%o", cs, to);
                to << "  ret void\n}\n\n";
                if (per_tu) g_on_demand[sym + "__$ctor"] = od.str();
            }
        }
        // An OPAQUE class ALWAYS needs a complete dtor too — the importer routes every
        // destruction through @C__$dtor (it can't see whether there are hidden fields to
        // tear down), so the completer must emit it and every importer must declare it,
        // even when the class is a POD with no hooks.
        if (typeNeedsHook(cs, /*ctor=*/false) || opaque) {
            if (declare_only) {
                body << "declare void @" << sym << "__$dtor(ptr)\n\n";
            } else {
                std::ostringstream od;
                std::ostream& to = per_tu ? od : static_cast<std::ostream&>(body);
                if (widen::get(cs).has_dtor && !widen::slidDtorHere(cs))
                    to << "declare void @" << sym << "__$dtor__impl(ptr)\n\n";
                to << def << sym << "__$dtor(ptr %o) {\n";
                emitClassDtorBody("%o", cs, to);
                to << "  ret void\n}\n\n";
                if (per_tu) g_on_demand[sym + "__$dtor"] = od.str();
            }
        }
    }
    // (No whole-value blit synthesis for @<Name>__$move / __$copy / __$swap: EVERY class —
    // file-scope, hoisted, reopened, derived, virtual, nested, and LOCAL — now owns a real
    // MEMBERWISE operator method synthesized in resolve (synthesizeClassTransferOps, run at
    // the resolveScopeBodies choke point), so those symbols are always defined and there is
    // nothing left to fall back to.)
    // THE LAYOUT WORDS (see emitLayoutWord) — for OPAQUE classes only. A local
    // (non-opaque) class's size is an inline llc constant everywhere it is asked
    // (emitSizeValue), so it needs no word at all. An opaque class's layout is known
    // only to the TU that COMPLETES it, which exports:
    //   @C__$sizeof — the size ROUNDED UP to widen::kOpaqueAlign (the zero-length
    //                 kOpaqueAlign-wide vector wrapper makes llc do the rounding).
    // There is exactly one size per class because SIZEOF IS THE ELEMENT STRIDE: a
    // container that allocates `sizeof(T) * n` and indexes through `T[]` would write
    // past its buffer the moment the two differed. (This used to be two symbols — a
    // true `__$sizeof` and a rounded `__$size16` — and `sizeof` read the true one
    // while every index path strode the rounded one. That is the bug.) Rounding to
    // the language's maximum alignment costs nothing: kOpaqueAlign is 8 and every
    // class carrying a pointer or an i64 is already a multiple of it.
    // A completer that folds the layout emits each word as constant data. An
    // OWNER-COMPUTED one (widen::slidOwnerComputed) emits it zero and computes it in
    // this module's LAYOUT INIT, registered in the `slids_layout` section for main's
    // preamble. An importer declares every word alike and loads it.
    std::vector<std::pair<std::string, widen::LayoutExpr>> computed_words;
    for (widen::TypeRef ct : tree.classes) {
        if (diagnostic::hasErrors(diag)) break;
        widen::TypeRef cs = widen::strip(ct);
        if (!widen::slidOpaque(cs)) continue;
        std::string name = widen::classSymbol(ct);
        if (widen::slidLinkage(cs) == widen::Type::Linkage::kDeclare) {
            body << "@" << name << "__$sizeof = external global i64\n\n";
            continue;
        }
        if (widen::slidOwnerComputed(cs)) {
            body << "@" << name << "__$sizeof = global i64 0\n\n";
            computed_words.push_back({"@" + name + "__$sizeof",
                                      widen::layoutOwnSizeExpr(cs)});
            continue;
        }
        std::string llty = llvmForRef(ct);
        body << "@" << name << "__$sizeof = constant i64 ptrtoint (ptr "
             << "getelementptr ({ [0 x <" << widen::kOpaqueAlign
             << " x i8>], " << llty << " }, ptr null, i32 1) to i64)\n\n";
    }
    // THE LAYOUT INIT: recompute every owner-computed word from the words it is built
    // from and report whether any changed. A word may be built from ANOTHER module's
    // computed word, and the section's order is the linker's, so main's preamble
    // re-runs every init until a whole pass changes nothing (bounded by the depth of
    // the opaque-in-opaque chain).
    if (!computed_words.empty() && !diagnostic::hasErrors(diag)) {
        bool saved = g_layout_words_invariant;
        g_layout_words_invariant = false;
        body << "define internal i1 @__$layout_init() {\nentry:\n";
        std::string acc = "false";
        for (auto const& [word, expr] : computed_words) {
            std::string v = emitLayoutValue(expr, body);
            std::string old = newTmp("lold");
            std::string ne = newTmp("lne");
            std::string nacc = newTmp("lacc");
            body << "  " << old << " = load i64, ptr " << word << "\n"
                 << "  store i64 " << v << ", ptr " << word << "\n"
                 << "  " << ne << " = icmp ne i64 " << old << ", " << v << "\n"
                 << "  " << nacc << " = or i1 " << acc << ", " << ne << "\n";
            acc = nacc;
        }
        body << "  ret i1 " << acc << "\n}\n\n";
        body << "@__$layout_reg = internal constant ptr @__$layout_init, "
             << "section \"slids_layout\", align 8\n"
             << "@llvm.used = appending global [1 x ptr] [ptr @__$layout_reg], "
             << "section \"llvm.metadata\"\n\n";
        g_layout_words_invariant = saved;
    }
    // THE LAYOUT PREAMBLE main calls first: run every registered init (the linker
    // gathers them between __start_/__stop_slids_layout; weak, so a program with
    // none links) until a pass changes nothing.
    if (g_has_main) {
        body << "@__start_slids_layout = extern_weak global ptr\n"
             << "@__stop_slids_layout = extern_weak global ptr\n\n"
             << "define internal void @__$layout_run() {\n"
             << "entry:\n"
             << "  br label %pass\n"
             << "pass:\n"
             << "  br label %loop\n"
             << "loop:\n"
             << "  %p = phi ptr [ @__start_slids_layout, %pass ], [ %next, %step ]\n"
             << "  %ch = phi i1 [ false, %pass ], [ %ch2, %step ]\n"
             << "  %done = icmp eq ptr %p, @__stop_slids_layout\n"
             << "  br i1 %done, label %end, label %step\n"
             << "step:\n"
             << "  %fn = load ptr, ptr %p\n"
             << "  %c = call i1 %fn()\n"
             << "  %ch2 = or i1 %ch, %c\n"
             << "  %next = getelementptr ptr, ptr %p, i64 1\n"
             << "  br label %loop\n"
             << "end:\n"
             << "  br i1 %ch, label %pass, label %exit\n"
             << "exit:\n"
             << "  ret void\n"
             << "}\n\n";
    }

    out << "target triple = \"x86_64-pc-linux-gnu\"\n\n";
    strings::emit(pool, out);
    if (!pool.texts.empty()) out << "\n";
    for (std::size_t i = 0; i < g_const_aggs.size(); i++)
        out << "@.agg_" << i << " = private unnamed_addr constant "
            << g_const_aggs[i].first << " " << g_const_aggs[i].second << "\n";
    if (!g_const_aggs.empty()) out << "\n";
    if (!module_fns.count(g_alloc_site_sym))
        out << "declare ptr @" << g_alloc_site_sym << "(i64, ptr)\n";
    if (!module_fns.count(g_free_sym)) out << "declare void @" << g_free_sym << "(ptr)\n";
    if (g_has_main) {
        if (!module_fns.count(g_init_sym)) out << "declare void @" << g_init_sym << "()\n";
        if (!module_fns.count(g_exit_sym)) out << "declare void @" << g_exit_sym << "()\n";
    }
    // Save/restore the stack pointer around a call that materializes an rvalue
    // arg in a temp alloca, so a such a call in a loop reuses the slot instead of
    // leaking a fresh alloca each iteration.
    out << "declare ptr @llvm.stacksave.p0()\n";
    out << "declare void @llvm.stackrestore.p0(ptr)\n";
    out << "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)\n";
    out << "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)\n\n";
    emitOnDemand(body);
    out << body.str();
}

}  // namespace codegen
