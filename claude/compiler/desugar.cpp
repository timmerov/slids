#include "desugar.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <memory>
#include <string>

#include "ast.h"
#include "diagnostic.h"
#include "parse.h"

namespace desugar {

namespace {

ast::Kind toAstKind(parse::Kind k) {
    switch (k) {
        case parse::Kind::kProgram:       return ast::Kind::kProgram;
        case parse::Kind::kFunctionDef:   return ast::Kind::kFunctionDef;
        case parse::Kind::kFunctionDecl:  return ast::Kind::kFunctionDecl;
        case parse::Kind::kVarDeclStmt:   return ast::Kind::kVarDeclStmt;
        case parse::Kind::kAssignStmt:    return ast::Kind::kAssignStmt;
        case parse::Kind::kAugAssignStmt: return ast::Kind::kAugAssignStmt;
        case parse::Kind::kStoreStmt:     return ast::Kind::kStoreStmt;
        case parse::Kind::kMoveStmt:      return ast::Kind::kMoveStmt;
        case parse::Kind::kSwapStmt:      return ast::Kind::kSwapStmt;
        case parse::Kind::kDestructureStmt: return ast::Kind::kDestructureStmt;
        case parse::Kind::kDeleteStmt:    return ast::Kind::kDeleteStmt;
        case parse::Kind::kDtorCallStmt:  return ast::Kind::kDtorCallStmt;
        case parse::Kind::kCallStmt:      return ast::Kind::kCallStmt;
        case parse::Kind::kCallExpr:      return ast::Kind::kCallExpr;
        case parse::Kind::kIndirectCallExpr: return ast::Kind::kCallExpr;   // `indirect`
        case parse::Kind::kExprStmt:      return ast::Kind::kExprStmt;
        case parse::Kind::kAliasDecl:
            // Consumed by resolve (types substituted); never copied to the ast.
            assert(false && "toAstKind: alias should be dropped before copy");
            __builtin_unreachable();
        case parse::Kind::kNamespaceDecl:
            // Consumed by resolve; members are hoisted, the wrapper dropped.
            assert(false && "toAstKind: namespace should be dropped before copy");
            __builtin_unreachable();
        case parse::Kind::kClassDef:
            // Consumed by resolve (ClassInfo + the kSlid type); construction
            // lowers at the use site. The node is dropped on copy.
            assert(false && "toAstKind: class should be dropped before copy");
            __builtin_unreachable();
        case parse::Kind::kFieldExpr:
            // Intercepted by copyNode and lowered to a kIndexExpr over the field's
            // slot index; never reaches toAstKind.
            assert(false && "toAstKind: kFieldExpr should be lowered by copyNode");
            __builtin_unreachable();
        case parse::Kind::kMethodCallStmt:
            // Intercepted by copyNode and lowered to a kCallStmt; never reaches here.
            assert(false && "toAstKind: method call should be lowered by copyNode");
            __builtin_unreachable();
        case parse::Kind::kEnumDecl:
            // Consumed by resolve (lowered to alias+namespace+consts / bare
            // consts); members folded by constfold. The node is dropped on copy.
            assert(false && "toAstKind: enum should be dropped before copy");
            __builtin_unreachable();
        case parse::Kind::kReturnStmt:    return ast::Kind::kReturnStmt;
        case parse::Kind::kBlockStmt:     return ast::Kind::kBlockStmt;
        case parse::Kind::kIfStmt:        return ast::Kind::kIfStmt;
        case parse::Kind::kWhileStmt:     return ast::Kind::kWhileStmt;
        case parse::Kind::kDoWhileStmt:   return ast::Kind::kDoWhileStmt;
        case parse::Kind::kForLongStmt:   return ast::Kind::kForLongStmt;
        case parse::Kind::kForRangedStmt:
            // Intercepted by copyNode and lowered to a kForLongStmt; never reaches
            // toAstKind (which has no short-for ast kind to map to).
            assert(false && "toAstKind: kForRangedStmt should be lowered by copyNode");
        case parse::Kind::kForArrayStmt:
            // Intercepted by copyNode and lowered to a kForLongStmt; never reaches
            // toAstKind.
            assert(false && "toAstKind: kForArrayStmt should be lowered by copyNode");
        case parse::Kind::kForTupleStmt:
            // Intercepted by copyNode and lowered to a kForLongStmt; never reaches
            // toAstKind.
            assert(false && "toAstKind: kForTupleStmt should be lowered by copyNode");
        case parse::Kind::kForEnumStmt:
            // Rewritten to a kForLongStmt during resolve; never copied to the ast.
            assert(false && "toAstKind: kForEnumStmt should be lowered in resolve");
            __builtin_unreachable();
        case parse::Kind::kBreakStmt:     return ast::Kind::kBreakStmt;
        case parse::Kind::kContinueStmt:  return ast::Kind::kContinueStmt;
        case parse::Kind::kVoidStmt:
            // A no-op marker; copyNode's child loop skips it, so it never
            // reaches the ast.
            assert(false && "toAstKind: kVoidStmt should be dropped on copy");
            __builtin_unreachable();
        case parse::Kind::kGlobalScopeStmt: return ast::Kind::kGlobalScopeStmt;
        case parse::Kind::kSwitchStmt:    return ast::Kind::kSwitchStmt;
        case parse::Kind::kCaseClause:    return ast::Kind::kCaseClause;
        case parse::Kind::kStringLiteral: return ast::Kind::kStringLiteral;
        case parse::Kind::kIntLiteral:    return ast::Kind::kIntLiteral;
        case parse::Kind::kUintLiteral:   return ast::Kind::kUintLiteral;
        case parse::Kind::kCharLiteral:   return ast::Kind::kCharLiteral;
        case parse::Kind::kBoolLiteral:   return ast::Kind::kBoolLiteral;
        case parse::Kind::kFloatLiteral:  return ast::Kind::kFloatLiteral;
        case parse::Kind::kNullptrLiteral:return ast::Kind::kNullptrLiteral;
        case parse::Kind::kIdentExpr:     return ast::Kind::kIdentExpr;
        case parse::Kind::kUnaryExpr:     return ast::Kind::kUnaryExpr;
        case parse::Kind::kBinaryExpr:    return ast::Kind::kBinaryExpr;
        case parse::Kind::kPreIncExpr:    return ast::Kind::kPreIncExpr;
        case parse::Kind::kPostIncExpr:   return ast::Kind::kPostIncExpr;
        case parse::Kind::kAddrOfExpr:    return ast::Kind::kAddrOfExpr;
        case parse::Kind::kDerefExpr:     return ast::Kind::kDerefExpr;
        case parse::Kind::kIndexExpr:     return ast::Kind::kIndexExpr;
        case parse::Kind::kTupleExpr:     return ast::Kind::kTupleExpr;
        case parse::Kind::kNewExpr:       return ast::Kind::kNewExpr;
        case parse::Kind::kCastExpr:      return ast::Kind::kCastExpr;
        case parse::Kind::kConvertExpr:   return ast::Kind::kConvertExpr;
        case parse::Kind::kSizeofExpr:
            // Rewritten to a kIntLiteral during classify; never copied to the ast.
            assert(false && "toAstKind: kSizeofExpr should be lowered in classify");
            __builtin_unreachable();
        case parse::Kind::kStringifyType:
            // Rewritten to a kStringLiteral during classify; never copied.
            assert(false && "toAstKind: kStringifyType should be lowered in classify");
            __builtin_unreachable();
        case parse::Kind::kParam:         return ast::Kind::kParam;
    }
    assert(false && "toAstKind: unhandled parse::Kind");
    __builtin_unreachable();
}

// Rewrite `lhs op= rhs;`. Only fires when `node` is a kAugAssignStmt.
// Classify stamped: node.return_type = lvalue type, node.inferred_type = opty,
// node.op_type = the op's compute type, node.text = the op.
//   Bare name   (children [rhs])           -> `lhs = lhs op rhs;` (kAssignStmt).
//   Complex lvalue (children [lvalue, rhs]) -> bind the leaf's ADDRESS once into a
//     hidden reference (so the lvalue's index / side effects evaluate a single
//     time), then read + store through the deref. Reuses the var-decl + deref-
//     store + binary machinery — no new codegen.
std::unique_ptr<ast::Node> tryDesugarAugAssign(ast::Node& node, int& next_id) {
    if (node.kind != ast::Kind::kAugAssignStmt) return nullptr;

    if (node.children.size() == 2) {
        widen::TypeRef leaf = node.return_type;            // the lvalue (leaf) type
        int lv_id = next_id++;
        int file = node.file_id;
        int tok = node.tok;
        // `_$lv` holds the leaf's ADDRESS, computed once. For an index/field
        // target that is `^lvalue` (a reference); for a deref target `ptr^` the
        // address IS `ptr` (don't take `^(ptr^)` — that isn't an addr-of operand).
        ast::Node& lv = *node.children[0];
        std::unique_ptr<ast::Node> addr;
        widen::TypeRef refT;
        if (lv.kind == ast::Kind::kDerefExpr) {
            refT = lv.children[0]->inferred_type;          // the pointer's type
            addr = std::move(lv.children[0]);
        } else {
            refT = widen::internPointer(leaf);             // a reference to the leaf
            addr = std::make_unique<ast::Node>();
            addr->kind = ast::Kind::kAddrOfExpr;
            addr->inferred_type = refT;
            addr->file_id = file; addr->tok = tok;
            addr->children.push_back(std::move(node.children[0]));
        }
        auto derefTmp = [&]() {
            auto id = std::make_unique<ast::Node>();
            id->kind = ast::Kind::kIdentExpr;
            id->name = "_$lv";
            id->resolved_entry_id = lv_id;
            id->inferred_type = refT;
            id->file_id = file; id->tok = tok;
            auto d = std::make_unique<ast::Node>();
            d->kind = ast::Kind::kDerefExpr;
            d->inferred_type = leaf;
            d->file_id = file; d->tok = tok;
            d->children.push_back(std::move(id));
            return d;
        };
        auto decl = std::make_unique<ast::Node>();
        decl->kind = ast::Kind::kVarDeclStmt;
        decl->name = "_$lv";
        decl->resolved_entry_id = lv_id;
        decl->return_type = refT;
        decl->file_id = file; decl->tok = tok; decl->name_tok = tok;
        decl->children.push_back(std::move(addr));
        // `_$lv^ = _$lv^ op rhs;`
        auto binop = std::make_unique<ast::Node>();
        binop->kind = ast::Kind::kBinaryExpr;
        binop->text = node.text;
        binop->inferred_type = node.inferred_type;
        binop->op_type = node.op_type;
        binop->file_id = file; binop->tok = tok;
        binop->children.push_back(derefTmp());
        binop->children.push_back(std::move(node.children[1]));
        auto store = std::make_unique<ast::Node>();
        store->kind = ast::Kind::kStoreStmt;
        store->file_id = file; store->tok = tok;
        store->children.push_back(derefTmp());
        store->children.push_back(std::move(binop));
        auto block = std::make_unique<ast::Node>();
        block->kind = ast::Kind::kBlockStmt;
        block->file_id = file; block->tok = tok;
        block->children.push_back(std::move(decl));
        block->children.push_back(std::move(store));
        return block;
    }

    assert(node.children.size() == 1
        && "tryDesugarAugAssign: AugAssignStmt needs 1 rhs child");

    auto lhs_ref = std::make_unique<ast::Node>();
    lhs_ref->kind = ast::Kind::kIdentExpr;
    lhs_ref->name = node.name;
    lhs_ref->inferred_type = node.return_type;
    lhs_ref->resolved_entry_id = node.resolved_entry_id;
    lhs_ref->file_id = node.file_id;
    lhs_ref->tok = node.tok;

    auto binop = std::make_unique<ast::Node>();
    binop->kind = ast::Kind::kBinaryExpr;
    binop->text = node.text;
    binop->inferred_type = node.inferred_type;
    binop->op_type = node.op_type;
    binop->file_id = node.file_id;
    binop->tok = node.tok;
    binop->children.push_back(std::move(lhs_ref));
    binop->children.push_back(std::move(node.children[0]));

    auto out = std::make_unique<ast::Node>();
    out->kind = ast::Kind::kAssignStmt;
    out->name = std::move(node.name);
    out->resolved_entry_id = node.resolved_entry_id;
    out->file_id = node.file_id;
    out->tok = node.tok;
    out->children.push_back(std::move(binop));
    return out;
}

// ---- Itanium-style name mangling -------------------------------------------
// Every user function and method mangles to an Itanium `_Z...` symbol: the (possibly
// scope-qualified) name followed by its parameter-type list. The symbol is a function
// of the LANGUAGE — scope path, unqualified name, parameter types — and NEVER of this
// TU, so a call site and the chosen definition mint the identical string in any two
// objects. This retired the per-TU `.entry_id` overload suffix, whose value differed
// across TUs and so never linked (was todo: CROSS-TU MANGLING FOR OVERLOADS).
// Mangling EVERYTHING, not just overloads, is deliberate: a symbol's identity no longer
// depends on whether a sibling overload exists (adding one never renames an existing
// symbol), and there is no per-TU scope scan to decide the spelling. `c++filt`
// demangles the result, so a link error reads as a signature. Exceptions keep a fixed
// name: `main` (the C entry point), a nested function (TU-local by construction), and
// the synthesized class canonicals `__$copy`/`__$move`/`__$swap` (peeled off below).
// Itanium can't spell a slids TUPLE — nor a fixed-width / no-width primitive, nor `^`
// vs `[]` — so those take a vendor-extended source-name (`u<len><spelling>`) a
// demangler prints verbatim: lossy but readable, as the user accepted for `^`/`[]`->`*`.
std::string sanitizeSymbolName(std::string const& name);   // defined below
std::string mangleType(widen::TypeRef ref);
std::string mangleTmplArg(widen::TypeRef ref);

// Make a type SPELLING legal in an unquoted LLVM identifier: alnum / `_` / `$` / `.`
// pass; anything else — a qualified alias's `:` (`Maker:Widget`), a space — becomes
// `$<byte>`. Injective, so two distinct spellings stay distinct symbols. A leaf type is
// mangled by its spelling (a user alias is a DISTINCT overload from its underlying, so it
// is NOT stripped — it must keep its own name), and a spelling can carry these chars.
std::string symbolSafe(std::string const& s) {
    std::string out;
    for (unsigned char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
               || (c >= '0' && c <= '9') || c == '_' || c == '$' || c == '.';
        if (ok) out += static_cast<char>(c);
        else { out += '$'; out += std::to_string(static_cast<int>(c)); }
    }
    return out;
}

// A tuple's readable, symbol-legal element token: a scalar spells as its name
// (`tuple3$int$int$int`), structure gets a suffix. Kept human-readable rather than
// recursively Itanium-coded — the tuple name is the best-effort escape hatch.
std::string tupleSlotToken(widen::TypeRef ref) {
    ref = widen::deepStrip(ref);
    widen::Type const& t = widen::get(ref);
    switch (t.form) {
        case widen::Type::Form::kPointer:  return tupleSlotToken(t.pointee) + "_p";
        case widen::Type::Form::kIterator: return tupleSlotToken(t.pointee) + "_i";
        case widen::Type::Form::kArray:    return tupleSlotToken(t.elem) + "_a";
        case widen::Type::Form::kSlid:     return widen::classSymbol(ref);
        case widen::Type::Form::kTuple: {
            std::string s = "tuple" + std::to_string(t.slots.size());
            for (widen::TypeRef sl : t.slots) s += "$" + tupleSlotToken(sl);
            return s;
        }
        case widen::Type::Form::kNone:
        case widen::Type::Form::kPrimitive:
        case widen::Type::Form::kVoid:
        case widen::Type::Form::kAnyptr:
        case widen::Type::Form::kAlias:
        case widen::Type::Form::kConst:
        case widen::Type::Form::kTmplUse:   // expanded at resolve; never reaches desugar
        case widen::Type::Form::kFunction:  // a signature spells injectively
            return symbolSafe(widen::spell(ref));
    }
    return symbolSafe(widen::spell(ref));   // unreachable; every Form is handled above
}

// The Itanium <type> encoding of a parameter type. Compound structure uses the
// standard productions (`P`<T> pointer, `A`<n>`_`<T> array); every LEAF — primitive,
// class, tuple — is a vendor-extended source-name `u<len><name>`, which is injective
// (the length self-delimits) and demangles to the readable slids spelling.
std::string mangleType(widen::TypeRef ref) {
    widen::Type const& t = widen::get(ref);
    switch (t.form) {
        // `const` is transparent for overloading (ranked an exact match), so it does NOT
        // distinguish a symbol — strip it. An ALIAS is the opposite: a parameter's alias
        // and its underlying are DISTINCT overloads (overload_fn.sl `aov(int32)` vs
        // `aov(Integer)`), so it must mangle distinctly — the leaf `spell()` gives the
        // alias NAME. So DON'T deepStrip (it drops both); handle each explicitly.
        case widen::Type::Form::kConst:  return mangleType(t.underlying);
        // A class-template use's LABEL is display only: mangle the flavor, so every
        // spelling of it — and every TU — mints one symbol.
        case widen::Type::Form::kAlias:
            if (t.flavor_label) return mangleType(t.underlying);
            break;
        case widen::Type::Form::kVoid:   return "v";
        case widen::Type::Form::kAnyptr: return "Pv";
        // The two slids pointer-like types take DISTINCT Itanium codes so they never
        // collide: `^` (reference) is a pointer `P` (demangles `*`), `[]` (iterator) is
        // a reference `R` (demangles `&`). Sharing `P` made `fn(int^)` and `fn(int[])`
        // mint one symbol — two legal overloads, one `define`, invalid IR.
        case widen::Type::Form::kPointer:  return "P" + mangleType(t.pointee);
        case widen::Type::Form::kIterator: return "R" + mangleType(t.pointee);
        case widen::Type::Form::kArray: {
            std::string s;
            for (int d : t.dims) s += "A" + std::to_string(d) + "_";
            return s + mangleType(t.elem);
        }
        case widen::Type::Form::kSlid: {
            std::string cs = widen::classSymbol(ref);
            return "u" + std::to_string(cs.size()) + cs;
        }
        case widen::Type::Form::kTuple: {
            std::string tn = tupleSlotToken(ref);
            return "u" + std::to_string(tn.size()) + tn;
        }
        // A function SIGNATURE (the pointee of a function pointer): Itanium
        // `F <ret> <params> E`. Its contents keep CONST (mangleTmplArg's `K`): the
        // munged param consts are the signature's contract, so two pointer types
        // differing only there are distinct overloads and must mint distinct symbols.
        case widen::Type::Form::kFunction: {
            std::string s = "F" + mangleTmplArg(t.elem);
            if (t.slots.empty()) s += "v";
            for (widen::TypeRef p : t.slots) s += mangleTmplArg(p);
            return s + "E";
        }
        // A LEAF — primitive or alias: `u<len><spelling>`, a vendor source-name that is
        // injective (int vs int32, int32 vs an Integer alias) and demangler-readable.
        // (kConst is handled above; it never reaches here. A kTmplUse is expanded at
        // resolve and never reaches desugar; the vendor spelling is its safe fallback.)
        // (A named alias reaches here from its own arm above.)
        case widen::Type::Form::kNone:
        case widen::Type::Form::kPrimitive:
        case widen::Type::Form::kTmplUse: break;
    }
    std::string s = symbolSafe(widen::spell(ref));
    return "u" + std::to_string(s.size()) + s;
}

// The Itanium operator-code for a slids operator name, or "" if not a standard one.
std::string itaniumOpCode(std::string const& name) {
    static const std::map<std::string, std::string> m = {
        {"op+", "pl"}, {"op-", "mi"}, {"op*", "ml"}, {"op/", "dv"}, {"op%", "rm"},
        {"op==", "eq"}, {"op!=", "ne"}, {"op<", "lt"}, {"op>", "gt"},
        {"op<=", "le"}, {"op>=", "ge"}, {"op&", "an"}, {"op|", "or"},
        {"op^", "eo"}, {"op~", "co"}, {"op!", "nt"}, {"op[]", "ix"}, {"op=", "aS"},
    };
    auto it = m.find(name);
    return it == m.end() ? std::string() : it->second;
}

// The <unqualified-name> production: an operator code, else a `<len><name>` source-name
// (operator chars with no standard code are $-sanitized so the identifier is legal).
std::string unqualifiedName(std::string const& name) {
    std::string op = itaniumOpCode(name);
    if (!op.empty()) return op;
    std::string s = sanitizeSymbolName(name);
    return std::to_string(s.size()) + s;
}

// Scope segments of a frame as source-name strings, outermost first; empty at file
// scope. Crosses namespaces and classes alike (Itanium's nested-name makes no
// distinction) — a CLASS segment carries its `def_id` disambiguator via classSymbol,
// so two same-named local classes don't collide.
std::vector<std::string> scopeSegments(parse::Tree const& tree, int frame) {
    std::vector<std::string> out;
    int guard = static_cast<int>(tree.entries.size()) + 2;
    while (frame >= 0 && guard-- > 0) {
        int found = -1;
        for (std::size_t i = 0; i < tree.entries.size(); i++) {
            parse::Entry const& q = tree.entries[i];
            if (q.ns_frame_id != frame) continue;
            if (q.kind != parse::EntryKind::kNamespace
                && q.kind != parse::EntryKind::kClass) continue;
            found = static_cast<int>(i);
            break;
        }
        if (found < 0) break;
        parse::Entry const& e = tree.entries[found];
        out.push_back(e.kind == parse::EntryKind::kClass
                          ? widen::classSymbol(widen::strip(e.slids_type))
                          : e.name);
        frame = e.owner_ns_frame;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

// The `I..E` TYPE-ARGUMENT encoding: mangleType, except CONST-PRESERVING
// (Itanium `K`) through pointer/iterator chains. Parameter encodings strip
// const (transparent for overloading), but two INSTANCES may differ only by
// a binding's buried const (`deref1<int^>` vs `deref1<(const int)^>`, canon
// 2026-08-18) and their symbols must stay distinct. Leaf/array/tuple forms
// defer to mangleType (a tuple leaf's vendor spelling already carries its
// slot consts).
std::string mangleTmplArg(widen::TypeRef ref) {
    widen::Type const& t = widen::get(ref);
    switch (t.form) {
        case widen::Type::Form::kConst:
            return "K" + mangleTmplArg(t.underlying);
        case widen::Type::Form::kPointer:
            return "P" + mangleTmplArg(t.pointee);
        case widen::Type::Form::kIterator:
            return "R" + mangleTmplArg(t.pointee);
        case widen::Type::Form::kAlias:
        case widen::Type::Form::kArray:
        case widen::Type::Form::kTuple:
        case widen::Type::Form::kSlid:
        case widen::Type::Form::kPrimitive:
        case widen::Type::Form::kVoid:
        case widen::Type::Form::kAnyptr:
        case widen::Type::Form::kNone:
        case widen::Type::Form::kTmplUse:
        case widen::Type::Form::kFunction:
            return mangleType(ref);
    }
    return mangleType(ref);
}

// The Itanium encoding after `_Z`: <nested-name> (or the bare <unqualified-name> at file
// scope) then the <bare-function-type>. `uq` is already encoded (unqualifiedName, plus any
// template-argument `I..E`). Shared by symbolFor and the runtime symbols below.
std::string itaniumEncoding(std::vector<std::string> const& segs, std::string const& uq,
                            std::vector<widen::TypeRef> const& params) {
    std::string out;
    if (segs.empty()) {
        out += uq;
    } else {
        out += "N";
        for (std::string const& s : segs) out += std::to_string(s.size()) + s;
        out += uq + "E";
    }
    if (params.empty()) {
        out += "v";
    } else {
        for (widen::TypeRef pt : params) out += mangleType(pt);
    }
    return out;
}

// THE ONE MANGLER — every function and method symbol is minted here, from the ENTRY
// alone (the four method call sites derived their `defCls` identically from
// classEntryForFrame(owner_ns_frame), so the entry already carries the defining class).
std::string symbolFor(parse::Entry const& e, parse::Tree const& tree, int entry_id) {
    // A FUNCTION ALIAS emits the TARGET's symbol — `alias sin = sinf` calls `@sinf`, not
    // `@sin` (which is the C double `sin`). Follow it before any name-derived spelling.
    if (e.alias_of >= 0)
        return symbolFor(tree.entries[e.alias_of], tree, e.alias_of);
    // A FOREIGN C function (`= import`) links to its BARE C name — no Itanium mangling,
    // no scope path, no entry-id suffix (even inside a namespace or a block: `math:sin`
    // is the C symbol `sin`). Must precede the nested-fn arm, which would id-suffix it.
    if (e.is_foreign) return e.name;
    // `main` — the C entry point — keeps its plain symbol (the same name-based
    // decision grammar/resolve make about the one function that opens `global;`).
    if (e.name == "main" && e.owner_ns_frame < 0 && e.parent_frame_id == 0)
        return "main";
    // A NESTED function is TU-LOCAL (lifted; nothing outside names it), so the entry id
    // both disambiguates and cannot collide with a file-scope name.
    if (e.owner_ns_frame < 0 && e.parent_frame_id != 0)
        return e.name + "." + std::to_string(entry_id);
    // A same-type transfer operator IS the class's canonical @__$copy / __$move /
    // __$swap — every whole-class transfer site calls that symbol, so it must not be
    // Itanium-mangled.
    if ((e.name == "op=" || e.name == "op<--" || e.name == "op<-->")
        && e.param_types.size() == 2) {
        int cid = parse::classEntryForFrame(tree, e.owner_ns_frame);
        if (cid >= 0) {
            widen::TypeRef defCls = widen::strip(tree.entries[cid].slids_type);
            widen::TypeRef pointee =
                widen::get(widen::strip(e.param_types[1])).pointee;
            if (pointee != widen::kNoType
                && widen::deepStrip(pointee) == widen::deepStrip(defCls))
                return widen::classSymbol(defCls)
                     + (e.name == "op=" ? "__$copy"
                        : e.name == "op<--" ? "__$move" : "__$swap");
        }
    }
    // Otherwise: Itanium `_Z` <name> <bare-function-type>. A template INSTANCE
    // appends the `I..E` type-argument encoding to the name so two instances with
    // identical parameter lists (`zero<int8>()` / `zero<int64>()`) stay distinct —
    // and so the symbol is stable for the cross-TU `--instantiate` stage later.
    std::string out = "_Z";
    std::vector<std::string> segs = scopeSegments(tree, e.owner_ns_frame);
    std::string uq = unqualifiedName(e.name);
    // A HEADER-FILTER method (a header's declaration on ANOTHER module's template
    // flavor, defined by that header's source) belongs to its DECLARING module, not to
    // the flavor's: the name carries `$in$<module>` (non-identifier characters as
    // `$<code>`, the classSymbol convention), so two modules adding the same method to
    // one flavor link side by side. The same in every TU — the module is the declaring
    // HEADER's, read for the definition too.
    if (e.header_filter && e.header_filter_file >= 0
        && e.header_filter_file < static_cast<int>(tree.file_module.size())
        && !tree.file_module[e.header_filter_file].empty()) {
        std::string mod;
        for (char c : tree.file_module[e.header_filter_file]) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') mod += c;
            else mod += "$" + std::to_string(static_cast<int>(static_cast<unsigned char>(c)));
        }
        std::string op = itaniumOpCode(e.name);
        std::string s = (op.empty() ? sanitizeSymbolName(e.name) : op) + "$in$" + mod;
        uq = std::to_string(s.size()) + s;
    }
    if (!e.tmpl_args.empty()) {
        uq += "I";
        for (widen::TypeRef t : e.tmpl_args) uq += mangleTmplArg(t);
        uq += "E";
    }
    return out + itaniumEncoding(segs, uq, e.param_types);
}

// The memory manager's symbols, minted from the same encoder as any namespace function
// — no entry needed, since most TUs never import slids.memory. Must match the
// declarations in lib/hdr/slids/memory.slh.
std::string memoryAllocSymbol() {
    return "_Z" + itaniumEncoding({"slids", "memory"}, unqualifiedName("alloc"),
                                  {widen::intern("intptr")});
}
// alloc with a SITE string: every compiler-emitted allocation passes a pointer to a
// constant naming the site ("file.sl:12 Ns:fn Type"); memory.sl keeps it per block.
std::string memoryAllocSiteSymbol() {
    return "_Z" + itaniumEncoding({"slids", "memory"}, unqualifiedName("alloc"),
                                  {widen::intern("intptr"),
                                   widen::internIterator(
                                       widen::internConst(widen::intern("char")))});
}
std::string memoryFreeSymbol() {
    return "_Z" + itaniumEncoding({"slids", "memory"}, unqualifiedName("free"),
                                  {widen::internPointer(widen::intern("void"))});
}
std::string memoryInitSymbol() {
    return "_Z" + itaniumEncoding({"slids", "memory"}, unqualifiedName("init"), {});
}
std::string memoryExitSymbol() {
    return "_Z" + itaniumEncoding({"slids", "memory"}, unqualifiedName("exit"), {});
}

std::string functionSymbol(parse::Node const& p, parse::Tree const& tree) {
    if (p.resolved_entry_id < 0) return p.name;
    parse::Entry const& e = tree.entries[p.resolved_entry_id];
    if (e.kind != parse::EntryKind::kFunction) return p.name;
    return symbolFor(e, tree, p.resolved_entry_id);
}

// An operator method name ("op+", "op<--", "op[]", …) carries characters that are
// illegal in an unquoted LLVM identifier. Encode each into a `$`-prefixed token so
// the symbol stays a valid, unquoted, injective identifier ("op=" -> "op$eq"). A
// user method name (alphanumeric + '_', never '$') passes through unchanged, so no
// encoded name can collide with an ordinary one.
std::string sanitizeSymbolName(std::string const& name) {
    auto tokenFor = [](char c) -> char const* {
        switch (c) {
            case '=': return "$eq";
            case '<': return "$lt";
            case '>': return "$gt";
            case '+': return "$pl";
            case '-': return "$mi";
            case '*': return "$mu";
            case '/': return "$dv";
            case '%': return "$rem";
            case '&': return "$and";
            case '|': return "$or";
            case '^': return "$xor";
            case '~': return "$not";
            case '!': return "$bang";
            case '[': return "$lb";
            case ']': return "$rb";
            default:  return nullptr;
        }
    };
    std::string out;
    for (char c : name) {
        char const* t = tokenFor(c);
        if (t) out += t; else out += c;
    }
    return out;
}

// The LLVM symbol for a method — a thin adapter over symbolFor, which derives the
// defining class from the entry's owner frame itself, so `defCls` (which every caller
// computed the same way) is only the fallback for the degenerate no-entry case.
std::string methodSymbol(parse::Tree const& tree, widen::TypeRef defCls,
                         std::string const& name, int entry_id) {
    if (entry_id < 0)   // no entry to mangle from — valid code never hits this
        return widen::classSymbol(defCls) + "__" + sanitizeSymbolName(name);
    return symbolFor(tree.entries[entry_id], tree, entry_id);
}

// ---- Virtual dispatch: vtable slot map ----------------------------------------
// The vtable layout for a virtual class is: the base's slots first (each still at its
// base index), then this class's NEW virtual methods appended. An override reuses the
// inherited slot (same name + same user parameters) but supplies this class's impl.
// g_entry_slot maps every virtual method ENTRY to its slot (all overrides of a slot map
// to the same index — stable across the hierarchy, so a call resolves to a slot regardless
// of the runtime type). Populated by buildVtables before the lowering pass; read by
// lowerMethodCall.
std::map<int, int> g_entry_slot;

// The frozen parse tree, for the passes that run on the ast but still need to reach the
// symbol table (an operator's entry -> its symbol / signature / owning class). Set by run()
// before any lowering. The ast-level passes are already threaded through deep recursions
// (lowerPhraseSlot, liftSretCallExprs) that no other stage parameterizes; a file-static
// avoids churning all of them for one read-only handle.
parse::Tree const* g_in = nullptr;
diagnostic::Sink* g_diag = nullptr;   // for a chain operator that turns out to be deleted

struct VSlot {
    std::string name;
    std::vector<widen::TypeRef> params;   // includes the receiver at [0]
    int impl_entry;                       // most-derived implementer for THIS class
};

std::map<widen::TypeRef, std::vector<VSlot>> g_vtable_cache;

// The ordered vtable slots for `cls` (memoized). Inherits the base's slots, then folds
// in this class's own virtual methods (overrides replace the slot's impl; new virtuals
// append). Side effect: stamps g_entry_slot for every own virtual method entry.
std::vector<VSlot> const& vtableOf(parse::Tree const& tree, widen::TypeRef cls) {
    cls = widen::strip(cls);
    auto cached = g_vtable_cache.find(cls);
    if (cached != g_vtable_cache.end()) return cached->second;
    std::vector<VSlot> slots;
    widen::TypeRef base = parse::classBaseType(tree, cls);
    if (base != widen::kNoType) slots = vtableOf(tree, base);   // inherit base slots
    int frame = parse::classNsFrame(tree, cls);
    if (frame >= 0) {
        for (int ei = 0; ei < (int)tree.entries.size(); ei++) {
            parse::Entry const& e = tree.entries[ei];
            if (e.kind != parse::EntryKind::kFunction
                || e.owner_ns_frame != frame || !e.is_virtual)
                continue;
            int found = -1;
            for (int k = 0; k < (int)slots.size(); k++)
                if (slots[k].name == e.name
                    && parse::userParamsEqual(slots[k].params, e.param_types)) {
                    found = k;
                    break;
                }
            if (found >= 0) {          // override — reuse the inherited slot
                slots[found].impl_entry = ei;
                g_entry_slot[ei] = found;
            } else {                   // a new virtual — append
                g_entry_slot[ei] = (int)slots.size();
                slots.push_back({e.name, e.param_types, ei});
            }
        }
    }
    return g_vtable_cache[cls] = std::move(slots);
}

// Build a per-virtual-class vtable global for codegen and populate g_entry_slot for
// dispatch. A class is virtual iff it carries a vptr — a `virtual ~()` alone makes it
// virtual, so an empty slot list still gets a vtable (the dtor at slot 0).
void buildVtables(parse::Tree const& tree, ast::Tree& out) {
    g_entry_slot.clear();
    g_vtable_cache.clear();
    for (auto const& kv : tree.classes) {
        std::vector<VSlot> const& slots = vtableOf(tree, kv.first);
        if (slots.empty() && !parse::classIsVirtual(tree, kv.first)) continue;
        ast::Vtable vt;
        vt.class_symbol = widen::classSymbol(widen::strip(kv.first));
        // Slot 0 is ALWAYS the destructor — the class's COMPLETE dtor (`__$dtor`, which
        // stamps the vtable, runs the dtor body, then chains through fields + the base
        // subobject). It sits at a fixed index across the whole hierarchy so `delete
        // base_ptr` dispatches to the most-derived dtor. Virtual methods follow at slots
        // 1+ (g_entry_slot is 0-based over the methods, so lowerMethodCall adds 1).
        vt.slot_symbols.push_back(vt.class_symbol + "__$dtor");
        for (VSlot const& s : slots) {
            // A PURE slot has no implementation — emit null (an "" sentinel). The class
            // is abstract (not instantiable), so its vtable is never dispatched; a derived
            // that overrides the slot fills in its own impl.
            if (tree.entries[s.impl_entry].is_pure) {
                vt.slot_symbols.push_back("");
                continue;
            }
            int ce = parse::classEntryForFrame(
                tree, tree.entries[s.impl_entry].owner_ns_frame);
            assert(ce >= 0 && "a vtable slot's implementer has no owning class");
            widen::TypeRef defCls = (ce >= 0)
                ? widen::strip(tree.entries[ce].slids_type) : widen::strip(kv.first);
            vt.slot_symbols.push_back(
                methodSymbol(tree, defCls, s.name, s.impl_entry));
        }
        out.vtables.push_back(std::move(vt));
    }
}

// Does SOME OTHER entry define this declaration's exact signature — i.e. is the
// definition in THIS TU? A free function's forward decl merges into its defining entry,
// so `Entry.defined` answers it directly; a class METHOD's does not (same-name methods
// are overloads, so registration must keep them as separate entries), leaving `defined`
// false on the decl even when the body sits right below it. Asking the entry set covers
// both, and matters for a header-declared method: the TU that defines it must emit only
// the `define`, while every other TU emits only the `declare`.
bool signatureDefinedHere(parse::Tree const& tree, int decl_entry) {
    if (decl_entry < 0) return false;
    parse::Entry const& d = tree.entries[decl_entry];
    for (parse::Entry const& e : tree.entries) {
        if (&e == &d) continue;
        if (e.kind != parse::EntryKind::kFunction || !e.defined) continue;
        if (e.owner_ns_frame != d.owner_ns_frame || e.name != d.name) continue;
        if (e.param_types == d.param_types) return true;
    }
    return false;
}

// next_id is a single program-wide counter, seeded by run() at the (frozen)
// parse::Tree::entries size, threaded through every copy so the helper locals a
// lowered short-for mints get globally-unique resolved_entry_ids that never
// collide across two loops.
std::unique_ptr<ast::Node> copyNode(parse::Node const& p, parse::Tree const& tree,
                                    int& next_id);
std::unique_ptr<ast::Node> lowerForRanged(parse::Node const& p,
                                          parse::Tree const& tree, int& next_id);
std::unique_ptr<ast::Node> lowerForArray(parse::Node const& p,
                                         parse::Tree const& tree, int& next_id);
std::unique_ptr<ast::Node> lowerForTuple(parse::Node const& p,
                                         parse::Tree const& tree, int& next_id);
std::unique_ptr<ast::Node> lowerFieldExpr(parse::Node const& p,
                                          parse::Tree const& tree, int& next_id);
std::unique_ptr<ast::Node> lowerMethodCall(parse::Node const& p,
                                           parse::Tree const& tree, int& next_id);
std::unique_ptr<ast::Node> mintIdent(std::string const& name, int id,
                                     widen::TypeRef ty, int file, int tok);
bool returnTypeHasClassValue(widen::TypeRef t);
void liftSretCallExprs(std::unique_ptr<ast::Node>& node,
                       std::vector<std::unique_ptr<ast::Node>>& pre,
                       int& next_id, bool root_intercepted);

std::unique_ptr<ast::Node> copyNode(parse::Node const& p, parse::Tree const& tree,
                                    int& next_id) {
    // A short ranged / array / tuple for is lowered to the canonical kForLongStmt
    // here (toAstKind has no short-for ast kind); its helper locals get fresh ids.
    if (p.kind == parse::Kind::kForRangedStmt) {
        return lowerForRanged(p, tree, next_id);
    }
    if (p.kind == parse::Kind::kForArrayStmt) {
        return lowerForArray(p, tree, next_id);
    }
    if (p.kind == parse::Kind::kForTupleStmt) {
        return lowerForTuple(p, tree, next_id);
    }
    // `base.field` lowers to a slot index over the class's named tuple — a class
    // is a named tuple, so field access IS tuple-slot access.
    if (p.kind == parse::Kind::kFieldExpr) {
        return lowerFieldExpr(p, tree, next_id);
    }
    // `obj.method(args)` lowers to a normal call of the lifted <Class>__method with
    // the receiver's address prepended as `self`.
    if (p.kind == parse::Kind::kMethodCallStmt) {
        return lowerMethodCall(p, tree, next_id);
    }
    // `^fn` — a FUNCTION's address: its symbol, a link-time constant. (A function
    // ALIAS and a foreign C function resolve to their target / bare C symbol.)
    if (p.kind == parse::Kind::kAddrOfExpr && !p.children.empty() && p.children[0]
        && p.children[0]->kind == parse::Kind::kIdentExpr
        && p.children[0]->resolved_entry_id >= 0
        && tree.entries[p.children[0]->resolved_entry_id].kind
               == parse::EntryKind::kFunction) {
        auto fa = std::make_unique<ast::Node>();
        fa->kind = ast::Kind::kFuncAddrExpr;
        fa->name = functionSymbol(*p.children[0], tree);
        fa->inferred_type = p.inferred_type;
        fa->file_id = p.file_id;
        fa->tok = p.tok;
        return fa;
    }
    // `fp^(args)` — a call THROUGH a function pointer: an ordinary call node whose
    // callee is a VALUE. The pointer rides params[0], so every arg-oriented pass
    // (sret lift, statement temps) sees exactly the args in children.
    if (p.kind == parse::Kind::kIndirectCallExpr) {
        auto call = std::make_unique<ast::Node>();
        call->kind = ast::Kind::kCallExpr;
        call->indirect = true;
        call->return_type = p.return_type;
        call->inferred_type = p.inferred_type;
        call->param_types = p.param_types;
        call->file_id = p.file_id;
        call->tok = p.tok;
        call->params.push_back(copyNode(*p.children[0], tree, next_id));
        for (std::size_t i = 1; i < p.children.size(); i++)
            call->children.push_back(copyNode(*p.children[i], tree, next_id));
        return call;
    }
    // Statement-form `Class(args);` (a discarded construction kCallStmt) becomes an
    // UNNAMED scope-lifetime local: a synthetic kVarDeclStmt initialized from the
    // construction tuple (classify left it as children[0], typed as the class). The
    // existing kVarDeclStmt codegen field-inits it, runs the ctor, and registers it
    // for the enclosing scope's reverse-order dtor — no new construction code.
    if (p.kind == parse::Kind::kCallStmt && p.is_construction) {
        auto decl = std::make_unique<ast::Node>();
        decl->kind = ast::Kind::kVarDeclStmt;
        decl->name = "_$nameless";
        decl->resolved_entry_id = next_id++;
        decl->return_type = p.inferred_type;   // the class type
        decl->file_id = p.file_id;
        decl->tok = p.tok;
        decl->name_tok = p.tok;
        assert(!p.children.empty() && "construction stmt lost its tuple");
        decl->children.push_back(copyNode(*p.children[0], tree, next_id));
        return decl;
    }
    auto node = std::make_unique<ast::Node>();
    node->kind = toAstKind(p.kind);
    node->name = p.name;
    node->text = p.text;
    node->return_type = p.return_type;
    node->nominal_type = p.nominal_type;
    node->inferred_type = p.inferred_type;
    node->op_type = p.op_type;
    node->file_id = p.file_id;
    node->tok = p.tok;
    node->name_tok = p.name_tok;
    node->resolved_entry_id = p.resolved_entry_id;
    node->loop_levels = p.loop_levels;
    // An external function DECLARATION (from an imported `.slh`, defined in another
    // TU) reaches codegen as a bodyless kFunctionDecl; flag it so codegen emits a
    // `declare`. (A local forward-decl merges into its defining entry, so `defined`
    // is true and this stays false — no stray declare beside the define.) A class
    // METHOD's decl and def do NOT merge — same-name methods are overloads, so
    // registration keeps them as separate entries — so `defined` is false on the decl
    // even when the definition sits in this very TU; signatureDefinedHere asks the entry
    // set instead, else the declare lands beside the define and llc rejects the pair.
    node->external_decl = p.kind == parse::Kind::kFunctionDecl
        && p.resolved_entry_id >= 0
        && (tree.entries[p.resolved_entry_id].is_external
            || tree.entries[p.resolved_entry_id].is_foreign)   // a foreign C decl also `declare`s
        && !tree.entries[p.resolved_entry_id].defined
        && !signatureDefinedHere(tree, p.resolved_entry_id);
    node->is_foreign = p.is_foreign;   // a foreign decl's `declare` is emitted once, deduped
    node->is_temp_init = p.is_temp_init;   // `Type(value)` primitive temp (decl-init, not convert)
    // LINKAGE of a DEFINITION. Everything a TU defines is PRIVATE — emitted `internal`
    // — unless it is DECLARED in a `.slh` header, the same rule a class follows (the
    // declaration site decides). A free / namespace function whose entry's declaration
    // file is an imported header is the visible cross-TU symbol; a `.sl`-only free
    // function, and a lifted nested function, stay file-local. `main` is the sole
    // exception — it is the program entry point (the one function that may open the
    // `global;` scope), so its symbol stays external for the linker; that is the same
    // name-based decision grammar/resolve already make about main. A CLASS member's
    // linkage is its OWNER's, stamped authoritatively in liftMember AFTER this copy —
    // the value set here for a member is overwritten there.
    if (p.kind == parse::Kind::kFunctionDef) {
        int fid = p.resolved_entry_id >= 0
                      ? tree.entries[p.resolved_entry_id].file_id : -1;
        // A loaded TEMPLATE SOURCE is not a header: a private helper kept from it
        // (a template body reaches it) is this TU's internal copy.
        bool decl_in_header = fid >= 0 && fid < (int)tree.file_imported.size()
                           && tree.file_imported[fid]
                           && !(fid < (int)tree.file_template_source.size()
                                && tree.file_template_source[fid]);
        node->internal_def = p.name != "main" && !decl_in_header;
    }
    // ast.is_const means a SUBSTITUTED constant — codegen emits no storage for it.
    // A const VARIABLE (a non-foldable type routed to kLocalVar in resolve) is NOT
    // substituted: it has real storage, so it lowers with is_const=false even though
    // declared `const` — its const-ness rides on its deep-const TYPE, not this flag.
    node->is_const = p.is_const && p.resolved_entry_id >= 0
        && tree.entries[p.resolved_entry_id].kind == parse::EntryKind::kConst;
    node->default_move_init = p.default_move_init;
    node->non_completing = p.non_completing;
    node->is_construction = p.is_construction;
    node->ctor_no_args = p.ctor_no_args;
    node->fill_from_slot = p.fill_from_slot;
    node->class_conversion = p.class_conversion;
    node->agg_conv_spill = p.agg_conv_spill;
    node->alias_literal = p.alias_literal;
    node->class_op_chain = p.class_op_chain;
    node->op_collapse_head = p.op_collapse_head;
    node->op_bin_eid = p.op_bin_eid;
    node->op_un_eid = p.op_un_eid;
    node->op_aug_eid = p.op_aug_eid;
    node->op_eq_lhs_eid = p.op_eq_lhs_eid;
    node->op_eq_rhs_eid = p.op_eq_rhs_eid;
    node->op_move_eid = p.op_move_eid;
    node->param_types = p.param_types;
    node->captures = p.captures;
    node->capture_types = p.capture_types;
    node->self_entry_id = p.self_entry_id;
    // Function definitions and calls (including qualified `Space:bar()`) resolve
    // to their entry-id-derived symbol; the qualifier is dropped (ast carries no
    // qualifier — a flat symbol replaces it).
    // A construction kCallExpr (resolved to a CLASS, not a function) keeps its
    // class name and is lifted to a temp decl later — never call functionSymbol
    // on it (it has no function symbol).
    if (!p.is_construction
        && (p.kind == parse::Kind::kFunctionDef
            || p.kind == parse::Kind::kFunctionDecl
            || p.kind == parse::Kind::kCallExpr
            || p.kind == parse::Kind::kCallStmt)) {
        node->name = functionSymbol(p, tree);
    }
    for (auto const& c : p.children) {
        if (!c) { node->children.push_back(nullptr); continue; }  // preserve a
                          // null slot (a switch default clause's absent label)
        if (c->kind == parse::Kind::kAliasDecl) continue;      // resolve-only
        if (c->kind == parse::Kind::kNamespaceDecl) continue;  // members hoisted
        if (c->kind == parse::Kind::kClassDef) continue;       // resolve-recorded
        if (c->kind == parse::Kind::kEnumDecl) continue;       // resolve-lowered
        if (c->kind == parse::Kind::kVoidStmt) continue;       // no-op marker
        if (c->dead_code) continue;   // `void;`-suppressed dead tail: emitting it
                          // would place instructions after the terminator (defs
                          // are never marked — they stay compiled)
        if (!c->type_params.empty()) continue;   // a TEMPLATE definition emits no
                          // code — its instances are ordinary spliced functions
        if (c->kind == parse::Kind::kVarDeclStmt && c->is_global) continue;  // a
                          // GLOBAL is static storage (out.globals), not a statement
        node->children.push_back(copyNode(*c, tree, next_id));
    }
    for (auto const& pp : p.params) {
        node->params.push_back(copyNode(*pp, tree, next_id));
    }
    if (auto rewritten = tryDesugarAugAssign(*node, next_id)) return rewritten;
    return node;
}

// Lower a kForRangedStmt to the canonical kForLongStmt. The loop-var decl, end
// and step clauses are copied (already resolved + typed by the earlier stages);
// the `_$end`/`_$step` bound and step locals are synthesized HERE with FRESH
// resolved_entry_ids drawn from next_id (past parse::Tree::entries — those ids
// have no backing entry). The cond and update are built and hand-stamped (the
// tryDesugarAugAssign discipline) because classify never sees them.
//
// INVARIANT: no stage downstream of resolve may index parse::Tree::entries by a
// LOCAL's id — these fresh ids have no entry. Sound today only because codegen
// is node-driven (its SymTab is keyed by id, reading return_type/inferred_type
// off the node) and optimize/layout are stubs. A future pass that does
// entries[node.resolved_entry_id] for a local would deref a non-existent entry.
std::unique_ptr<ast::Node> lowerForRanged(parse::Node const& p,
                                          parse::Tree const& tree, int& next_id) {
    // p.children: [0]=loop-var decl (init=start), [1]=end, [2]=step|null,
    // [3]=body. p.text = cmp, p.name = op.
    parse::Node const& lvp = *p.children[0];
    // A FIELD loop var is a kStoreStmt [self.field, start]: it has no entry of its
    // own, so the cond/update read and write a copy of the lvalue instead.
    bool is_field = lvp.kind == parse::Kind::kStoreStmt;
    int lv_id = lvp.resolved_entry_id;
    // The loop var's type drives the bound/step allocas and the cond/update ops.
    // Read it off the entry (correct for a fresh decl AND a reuse, where the decl
    // is a kAssignStmt whose return_type isn't the loop var type). resolve always
    // resolves the loop var, and desugar runs only on classify-clean trees.
    assert((is_field || lv_id >= 0) && "lowerForRanged: loop var resolved");
    widen::TypeRef T = is_field ? lvp.children[0]->inferred_type
                                : tree.entries[lv_id].slids_type;
    std::string vname = lvp.name;
    int file = p.file_id;
    int tok = (p.range_dotdot_tok >= 0) ? p.range_dotdot_tok : p.tok;

    auto ident = [&](std::string const& nm, int id) {
        auto n = std::make_unique<ast::Node>();
        n->kind = ast::Kind::kIdentExpr;
        n->name = nm; n->resolved_entry_id = id; n->inferred_type = T;
        n->file_id = file; n->tok = tok;
        return n;
    };
    // The loop var as an expression (a read, or a field store's target).
    auto loopVar = [&]() {
        return is_field ? copyNode(*lvp.children[0], tree, next_id)
                        : ident(vname, lv_id);
    };
    auto helperDecl = [&](std::string const& nm, int id,
                          std::unique_ptr<ast::Node> init) {
        auto n = std::make_unique<ast::Node>();
        n->kind = ast::Kind::kVarDeclStmt;
        n->name = nm; n->resolved_entry_id = id; n->return_type = T;
        n->file_id = file; n->tok = tok; n->name_tok = tok;
        n->children.push_back(std::move(init));
        return n;
    };

    // varlist[0]: the loop var (copied — a reuse stays a kAssignStmt / store-only,
    // a fresh decl an alloca-backed kVarDeclStmt; copyNode handles both).
    auto lv = copyNode(lvp, tree, next_id);

    // varlist[1]: `_$end = <end>` — fresh id (evaluate before threading the init).
    int end_id = next_id++;
    auto end_init = copyNode(*p.children[1], tree, next_id);
    auto end_decl = helperDecl("_$end", end_id, std::move(end_init));

    // varlist[2] (optional): `_$step = <step>` — fresh id. A null step means 1 (the op
    // carries the direction).
    int step_id = -1;
    std::unique_ptr<ast::Node> step_decl;
    if (p.children[2]) {
        step_id = next_id++;
        auto step_init = copyNode(*p.children[2], tree, next_id);
        step_decl = helperDecl("_$step", step_id, std::move(step_init));
    }

    // cond: `var cmp _$end` — a bool result computed over the operand type T.
    auto cond = std::make_unique<ast::Node>();
    cond->kind = ast::Kind::kBinaryExpr;
    cond->text = p.text;
    cond->inferred_type = widen::intern("bool");
    cond->op_type = T;
    cond->file_id = file; cond->tok = tok;
    cond->children.push_back(loopVar());
    cond->children.push_back(ident("_$end", end_id));

    // update block: `{ var = var op step }`; step = _$step ident or the literal 1.
    // A CHAR loop var (a char range / a char-underlying enum) takes a CHAR-kinded
    // step literal: the increment is char arithmetic (the fold-absorption rule),
    // and codegen's literal-fit rejects an INT literal against char storage. A
    // FLOAT loop var likewise takes a float-kinded one.
    std::unique_ptr<ast::Node> step_val;
    if (step_id >= 0) {
        step_val = ident("_$step", step_id);
    } else {
        widen::TypeKind tk;
        bool known = widen::classify(T, tk);
        bool char_var = known && tk.cat == widen::Category::kChar;
        bool float_var = known && tk.cat == widen::Category::kFloat;
        step_val = std::make_unique<ast::Node>();
        step_val->kind = char_var  ? ast::Kind::kCharLiteral
                       : float_var ? ast::Kind::kFloatLiteral
                                   : ast::Kind::kIntLiteral;
        step_val->text = float_var ? "1.0" : "1";
        step_val->inferred_type = T;
        step_val->file_id = file; step_val->tok = tok;
    }
    auto bin = std::make_unique<ast::Node>();
    bin->kind = ast::Kind::kBinaryExpr;
    bin->text = p.name;
    bin->inferred_type = T;
    bin->op_type = T;
    bin->file_id = file; bin->tok = tok;
    bin->children.push_back(loopVar());
    bin->children.push_back(std::move(step_val));
    auto assign = std::make_unique<ast::Node>();
    if (is_field) {
        assign->kind = ast::Kind::kStoreStmt;
        assign->children.push_back(loopVar());
    } else {
        assign->kind = ast::Kind::kAssignStmt;
        assign->name = vname;
        assign->resolved_entry_id = lv_id;
    }
    assign->file_id = file; assign->tok = tok;
    assign->children.push_back(std::move(bin));
    auto update = std::make_unique<ast::Node>();
    update->kind = ast::Kind::kBlockStmt;
    update->file_id = file; update->tok = tok;
    update->children.push_back(std::move(assign));

    auto body = copyNode(*p.children[3], tree, next_id);

    // Assemble: [0]=cond, [1]=update, [2]=body, [3..]=varlist.
    auto out = std::make_unique<ast::Node>();
    out->kind = ast::Kind::kForLongStmt;
    out->file_id = p.file_id; out->tok = p.tok;
    out->children.push_back(std::move(cond));
    out->children.push_back(std::move(update));
    out->children.push_back(std::move(body));
    out->children.push_back(std::move(lv));
    out->children.push_back(std::move(end_decl));
    if (step_decl) out->children.push_back(std::move(step_decl));
    return out;
}

// Lower a kForArrayStmt to the canonical kForLongStmt: a fresh `_$idx` counter
// walks 0..length-1 and the loop var is (re)bound at the TOP of the body each
// iteration — by reference (`T^ v = ^arr[i]`), by value (`T v = arr[i]`), or
// typeless reuse (`v = arr[i]`). resolve already typed the loop var + validated
// the iterable; here we build the counter / index / binding and hand-stamp the
// types classify never saw. See lowerForRanged for the fresh-id INVARIANT.
std::unique_ptr<ast::Node> lowerForArray(parse::Node const& p,
                                         parse::Tree const& tree, int& next_id) {
    // p.children: [0]=loop-var decl (typed in resolve, no init; kind==kAssignStmt
    // flags a typeless REUSE), [1]=array ident, [2]=body.
    parse::Node const& lvp = *p.children[0];
    parse::Node const& arrp = *p.children[1];
    int v_id = lvp.resolved_entry_id;
    int arr_id = arrp.resolved_entry_id;
    widen::TypeRef arr_type = arrp.inferred_type;          // classify stamped it
    widen::TypeRef arrS = widen::strip(arr_type);
    // A sized-array PARAM munges to a pointer-to-array (`int[3]` ->
    // `((const int)[3])^`) AFTER resolve understood the loop — read the shape
    // through the pointer. The emitted `arr[_$idx]` indexes through it exactly
    // as a body-written `a[i]` does (emitElementAddr's implicit-deref base).
    if (widen::form(arrS) == widen::Type::Form::kPointer) {
        arrS = widen::strip(widen::get(arrS).pointee);
    }
    std::vector<int> adims = widen::get(arrS).dims;
    // resolve validated a fixed-size array (>= 1 dim); desugar runs error-free.
    assert(!adims.empty() && "lowerForArray: array has at least one dimension");
    int size = adims.front();                              // the OUTER dim
    // Each element is the (N-1)-D sub-array — one subscript strips the first dim.
    widen::TypeRef elem = (adims.size() <= 1)
        ? widen::get(arrS).elem
        : widen::internArray(widen::get(arrS).elem,
                             std::vector<int>(adims.begin() + 1, adims.end()));
    // By reference iff the loop var is a reference WHOSE POINTEE is the element
    // (a declared `T^ v : T[]`, or the classify forced-by-ref). A typeless var, or
    // a `T^ v` over a POINTER-element array (`int^ v : int^[]`, where the pointee
    // `int` isn't the element `int^`), is by VALUE — it copies the pointer element.
    // Judged on bind_type below, so a REUSED `T^` binds by reference too.
    bool reuse = (lvp.kind == parse::Kind::kAssignStmt);
    // A FIELD loop var is a kStoreStmt holding the `self.field` target: no entry.
    bool is_field = (lvp.kind == parse::Kind::kStoreStmt);
    // The binding's declared type: as-written (typed / by-ref) or the element
    // (typeless fresh, off the entry resolve typed — always resolved). Reuse needs
    // no type.
    assert((is_field || v_id >= 0) && "lowerForArray: loop var resolved");
    widen::TypeRef bind_type = is_field ? lvp.children[0]->inferred_type
        : (lvp.return_type != widen::kNoType)
        ? lvp.return_type
        : tree.entries[v_id].slids_type;
    bool by_ref = widen::form(widen::strip(bind_type)) == widen::Type::Form::kPointer
        && widen::deepStrip(widen::get(widen::strip(bind_type)).pointee)
               == widen::deepStrip(elem);

    int afile = arrp.file_id, atok = arrp.tok;
    int vfile = lvp.file_id, vtok = lvp.name_tok;
    widen::TypeRef intptr = widen::intern("intptr");

    auto ident = [&](std::string const& nm, int id, widen::TypeRef ty,
                     int file, int tok) {
        auto n = std::make_unique<ast::Node>();
        n->kind = ast::Kind::kIdentExpr;
        n->name = nm; n->resolved_entry_id = id; n->inferred_type = ty;
        n->file_id = file; n->tok = tok;
        return n;
    };
    auto intLit = [&](std::string const& v) {
        auto n = std::make_unique<ast::Node>();
        n->kind = ast::Kind::kIntLiteral; n->text = v;
        n->inferred_type = intptr; n->file_id = afile; n->tok = atok;
        return n;
    };

    // varlist[0]: intptr _$idx = 0 (fresh id).
    int idx_id = next_id++;
    auto idx_decl = std::make_unique<ast::Node>();
    idx_decl->kind = ast::Kind::kVarDeclStmt;
    idx_decl->name = "_$idx"; idx_decl->resolved_entry_id = idx_id;
    idx_decl->return_type = intptr;
    idx_decl->file_id = afile; idx_decl->tok = atok; idx_decl->name_tok = atok;
    idx_decl->children.push_back(intLit("0"));

    // cond: _$idx < size.
    auto cond = std::make_unique<ast::Node>();
    cond->kind = ast::Kind::kBinaryExpr; cond->text = "<";
    cond->inferred_type = widen::intern("bool"); cond->op_type = intptr;
    cond->file_id = afile; cond->tok = atok;
    cond->children.push_back(ident("_$idx", idx_id, intptr, afile, atok));
    cond->children.push_back(intLit(std::to_string(size)));

    // update: { _$idx = _$idx + 1 }.
    auto inc = std::make_unique<ast::Node>();
    inc->kind = ast::Kind::kBinaryExpr; inc->text = "+";
    inc->inferred_type = intptr; inc->op_type = intptr;
    inc->file_id = afile; inc->tok = atok;
    inc->children.push_back(ident("_$idx", idx_id, intptr, afile, atok));
    inc->children.push_back(intLit("1"));
    auto upd_assign = std::make_unique<ast::Node>();
    upd_assign->kind = ast::Kind::kAssignStmt;
    upd_assign->name = "_$idx"; upd_assign->resolved_entry_id = idx_id;
    upd_assign->file_id = afile; upd_assign->tok = atok;
    upd_assign->children.push_back(std::move(inc));
    auto update = std::make_unique<ast::Node>();
    update->kind = ast::Kind::kBlockStmt;
    update->file_id = afile; update->tok = atok;
    update->children.push_back(std::move(upd_assign));

    // arr[_$idx]. The base ident keeps the array's position; the kIndexExpr takes
    // the LOOP VARIABLE's position so an element/width error carets at the loop var.
    auto index_expr = std::make_unique<ast::Node>();
    index_expr->kind = ast::Kind::kIndexExpr;
    index_expr->inferred_type = elem;
    index_expr->file_id = vfile; index_expr->tok = vtok;
    index_expr->children.push_back(ident(arrp.name, arr_id, arr_type, afile, atok));
    index_expr->children.push_back(ident("_$idx", idx_id, intptr, afile, atok));

    // binding init: by-ref takes the element address (iterator demoting to ref),
    // otherwise the element value.
    std::unique_ptr<ast::Node> init;
    if (by_ref) {
        init = std::make_unique<ast::Node>();
        init->kind = ast::Kind::kAddrOfExpr;
        init->inferred_type = bind_type;          // T^
        init->file_id = afile; init->tok = atok;
        init->children.push_back(std::move(index_expr));
    } else {
        init = std::move(index_expr);
    }
    std::unique_ptr<ast::Node> binding;
    if (is_field) {
        binding = std::make_unique<ast::Node>();
        binding->kind = ast::Kind::kStoreStmt;
        binding->file_id = vfile; binding->tok = vtok;
        binding->children.push_back(copyNode(*lvp.children[0], tree, next_id));
        binding->children.push_back(std::move(init));
    } else if (reuse) {
        binding = std::make_unique<ast::Node>();
        binding->kind = ast::Kind::kAssignStmt;
        binding->name = lvp.name; binding->resolved_entry_id = v_id;
        binding->file_id = vfile; binding->tok = vtok;
        binding->children.push_back(std::move(init));
    } else {
        binding = std::make_unique<ast::Node>();
        binding->kind = ast::Kind::kVarDeclStmt;
        binding->name = lvp.name; binding->resolved_entry_id = v_id;
        binding->return_type = bind_type;
        binding->file_id = vfile; binding->tok = vtok; binding->name_tok = vtok;
        binding->children.push_back(std::move(init));
    }

    // body: { binding; <user body statements> }.
    auto body = std::make_unique<ast::Node>();
    body->kind = ast::Kind::kBlockStmt;
    body->file_id = p.children[2]->file_id; body->tok = p.children[2]->tok;
    body->children.push_back(std::move(binding));
    auto user_body = copyNode(*p.children[2], tree, next_id);
    for (auto& st : user_body->children) body->children.push_back(std::move(st));

    // Assemble: [0]=cond, [1]=update, [2]=body, [3]=_$idx varlist.
    auto out = std::make_unique<ast::Node>();
    out->kind = ast::Kind::kForLongStmt;
    out->file_id = p.file_id; out->tok = p.tok;
    out->children.push_back(std::move(cond));
    out->children.push_back(std::move(update));
    out->children.push_back(std::move(body));
    out->children.push_back(std::move(idx_decl));
    return out;
}

// Lower a kForTupleStmt to the canonical kForLongStmt. A `_$idx` counter bounds
// the loop (< N slots) and a `_$iter` iterator WALKS the slots; the loop var is
// (re)bound from `_$iter` each iteration — by value `v = _$iter^`, by ref
// `v = _$iter` (iterator -> reference). A literal / rvalue iterable is SPILLED
// to a fresh `_$ftmp`; a var / `ref^` / index lvalue iterates in place. The
// iterator is `<T[]><void^>(storage address)`: for `ref^` the address is the
// pointer ITSELF (no addr-of-through-deref), and the void^ bridge keeps both
// casts buffer-class-legal. resolve typed the loop var + validated homogeneity;
// the synthesized nodes are hand-stamped here. See lowerForRanged for the
// fresh-id INVARIANT.
std::unique_ptr<ast::Node> lowerForTuple(parse::Node const& p,
                                         parse::Tree const& tree, int& next_id) {
    // p.children: [0]=loop-var decl (kind==kAssignStmt flags a typeless REUSE),
    // [1]=iterable expr, [2]=body.
    parse::Node const& lvp = *p.children[0];
    parse::Node const& itp = *p.children[1];
    int v_id = lvp.resolved_entry_id;
    bool reuse = (lvp.kind == parse::Kind::kAssignStmt);
    // In place iff the iterable is an lvalue (var / `ref^` / index / a field
    // chain rooted in one); everything else (a literal, a call, a computed
    // tuple) has no storage -> spill. The SAME test resolve's dispatch used
    // (parse::iterableIsLvalue), so the stages cannot disagree.
    bool spill = !parse::iterableIsLvalue(itp);

    widen::TypeRef tup_type = itp.inferred_type;
    widen::TypeRef itS = widen::strip(tup_type);
    // resolve/classify validated a (homogeneous) tuple (>= 2 slots) or an array;
    // desugar runs only on classify-clean trees. An array is N copies of the
    // (N-1)-D sub-array (or base element for 1-D).
    int N; widen::TypeRef T;
    if (widen::form(itS) == widen::Type::Form::kArray) {
        widen::Type const& at = widen::get(itS);
        N = at.dims.front();
        T = (at.dims.size() <= 1) ? at.elem
            : widen::internArray(at.elem,
                std::vector<int>(at.dims.begin() + 1, at.dims.end()));
    } else {
        std::vector<widen::TypeRef> slots = widen::get(itS).slots;
        assert(!slots.empty() && "lowerForTuple: iterable is a tuple or array");
        N = static_cast<int>(slots.size());
        T = slots[0];                                     // homogeneous element
    }
    // A STRING LITERAL loops over its characters only — the trailing nul is not part
    // of the loop (canon test/flow/forarray.sl). A variable holding one is an array.
    if (itp.kind == parse::Kind::kStringLiteral) N -= 1;
    widen::TypeRef iter_type = widen::internIterator(T);  // T[]
    // The binding's declared type: as-written (typed / by-ref) or the element
    // (typeless fresh, off the entry — classify forces a reference for a
    // non-primitive element; the loop var is always resolved). Reuse needs no type.
    // A FIELD loop var is a kStoreStmt holding the `self.field` target: no entry.
    bool is_field = (lvp.kind == parse::Kind::kStoreStmt);
    assert((is_field || v_id >= 0) && "lowerForTuple: loop var resolved");
    widen::TypeRef bind_type = is_field ? lvp.children[0]->inferred_type
        : (lvp.return_type != widen::kNoType)
        ? lvp.return_type
        : tree.entries[v_id].slids_type;
    // By reference iff the loop var's resolved type is a reference to the element T:
    // a declared `T^`, or the classify forced-by-ref over a non-primitive element. A
    // by-VALUE loop over POINTER elements keeps bind_type == T (not T^), so it stays
    // by value — distinguishing it from a `T^` reference whose pointee IS T.
    bool by_ref = widen::form(widen::strip(bind_type)) == widen::Type::Form::kPointer
        && widen::deepStrip(widen::get(widen::strip(bind_type)).pointee)
               == widen::deepStrip(T);

    int ifile = itp.file_id, itok = itp.tok;
    int vfile = lvp.file_id, vtok = lvp.name_tok;
    widen::TypeRef intptr = widen::intern("intptr");

    auto ident = [&](std::string const& nm, int id, widen::TypeRef ty,
                     int file, int tok) {
        auto n = std::make_unique<ast::Node>();
        n->kind = ast::Kind::kIdentExpr;
        n->name = nm; n->resolved_entry_id = id; n->inferred_type = ty;
        n->file_id = file; n->tok = tok;
        return n;
    };
    auto intLit = [&](std::string const& v) {
        auto n = std::make_unique<ast::Node>();
        n->kind = ast::Kind::kIntLiteral; n->text = v;
        n->inferred_type = intptr; n->file_id = ifile; n->tok = itok;
        return n;
    };

    std::vector<std::unique_ptr<ast::Node>> varlist;

    // [spill] materialize the rvalue tuple into a fresh `_$ftmp` (so it has an
    // address). Must precede the iterator (which addresses it). varlist[0].
    int ftmp_id = -1;
    if (spill) {
        ftmp_id = next_id++;
        auto ftmp = std::make_unique<ast::Node>();
        ftmp->kind = ast::Kind::kVarDeclStmt;
        ftmp->name = "_$ftmp"; ftmp->resolved_entry_id = ftmp_id;
        ftmp->return_type = tup_type;
        ftmp->file_id = ifile; ftmp->tok = itok; ftmp->name_tok = itok;
        ftmp->children.push_back(copyNode(itp, tree, next_id));
        varlist.push_back(std::move(ftmp));
    }

    // intptr _$idx = 0
    int idx_id = next_id++;
    auto idx_decl = std::make_unique<ast::Node>();
    idx_decl->kind = ast::Kind::kVarDeclStmt;
    idx_decl->name = "_$idx"; idx_decl->resolved_entry_id = idx_id;
    idx_decl->return_type = intptr;
    idx_decl->file_id = ifile; idx_decl->tok = itok; idx_decl->name_tok = itok;
    idx_decl->children.push_back(intLit("0"));

    // _$iter = <T[]> <void^> (storage address). The base address is the start of
    // the tuple (== slot 0): spill / in-place var / index -> ^storage; in-place
    // `ref^` -> the ref pointer itself (its VALUE is the address — the dodge).
    std::unique_ptr<ast::Node> base_addr;
    if (!spill && itp.kind == parse::Kind::kDerefExpr) {
        base_addr = copyNode(*itp.children[0], tree, next_id);
    } else {
        base_addr = std::make_unique<ast::Node>();
        base_addr->kind = ast::Kind::kAddrOfExpr;
        base_addr->inferred_type = widen::internPointer(tup_type);
        base_addr->file_id = ifile; base_addr->tok = itok;
        if (spill) base_addr->children.push_back(
            ident("_$ftmp", ftmp_id, tup_type, ifile, itok));
        else base_addr->children.push_back(copyNode(itp, tree, next_id));
    }
    auto to_void = std::make_unique<ast::Node>();
    to_void->kind = ast::Kind::kCastExpr;
    to_void->inferred_type = widen::intern("void^");
    to_void->file_id = ifile; to_void->tok = itok;
    to_void->children.push_back(std::move(base_addr));
    auto to_iter = std::make_unique<ast::Node>();
    to_iter->kind = ast::Kind::kCastExpr;
    to_iter->inferred_type = iter_type;
    to_iter->file_id = ifile; to_iter->tok = itok;
    to_iter->children.push_back(std::move(to_void));
    int iter_id = next_id++;
    auto iter_decl = std::make_unique<ast::Node>();
    iter_decl->kind = ast::Kind::kVarDeclStmt;
    iter_decl->name = "_$iter"; iter_decl->resolved_entry_id = iter_id;
    iter_decl->return_type = iter_type;
    iter_decl->file_id = ifile; iter_decl->tok = itok; iter_decl->name_tok = itok;
    iter_decl->children.push_back(std::move(to_iter));

    varlist.push_back(std::move(idx_decl));
    varlist.push_back(std::move(iter_decl));

    // cond: _$idx < N
    auto cond = std::make_unique<ast::Node>();
    cond->kind = ast::Kind::kBinaryExpr; cond->text = "<";
    cond->inferred_type = widen::intern("bool"); cond->op_type = intptr;
    cond->file_id = ifile; cond->tok = itok;
    cond->children.push_back(ident("_$idx", idx_id, intptr, ifile, itok));
    cond->children.push_back(intLit(std::to_string(N)));

    // update: { _$idx = _$idx + 1; _$iter = _$iter + 1 } (the iter += 1 is a GEP).
    auto mkbump = [&](std::string const& nm, int id, widen::TypeRef ty) {
        auto bin = std::make_unique<ast::Node>();
        bin->kind = ast::Kind::kBinaryExpr; bin->text = "+";
        bin->inferred_type = ty; bin->op_type = ty;
        bin->file_id = ifile; bin->tok = itok;
        bin->children.push_back(ident(nm, id, ty, ifile, itok));
        bin->children.push_back(intLit("1"));
        auto a = std::make_unique<ast::Node>();
        a->kind = ast::Kind::kAssignStmt; a->name = nm; a->resolved_entry_id = id;
        a->file_id = ifile; a->tok = itok;
        a->children.push_back(std::move(bin));
        return a;
    };
    auto update = std::make_unique<ast::Node>();
    update->kind = ast::Kind::kBlockStmt;
    update->file_id = ifile; update->tok = itok;
    update->children.push_back(mkbump("_$idx", idx_id, intptr));
    update->children.push_back(mkbump("_$iter", iter_id, iter_type));

    // binding: by value `v = _$iter^`, by ref `v = _$iter` (iterator -> reference).
    std::unique_ptr<ast::Node> init;
    if (by_ref) {
        init = ident("_$iter", iter_id, iter_type, vfile, vtok);
    } else {
        init = std::make_unique<ast::Node>();
        init->kind = ast::Kind::kDerefExpr;
        init->inferred_type = T;
        init->file_id = vfile; init->tok = vtok;
        init->children.push_back(ident("_$iter", iter_id, iter_type, vfile, vtok));
    }
    std::unique_ptr<ast::Node> binding;
    if (is_field) {
        binding = std::make_unique<ast::Node>();
        binding->kind = ast::Kind::kStoreStmt;
        binding->file_id = vfile; binding->tok = vtok;
        binding->children.push_back(copyNode(*lvp.children[0], tree, next_id));
        binding->children.push_back(std::move(init));
    } else if (reuse) {
        binding = std::make_unique<ast::Node>();
        binding->kind = ast::Kind::kAssignStmt;
        binding->name = lvp.name; binding->resolved_entry_id = v_id;
        binding->file_id = vfile; binding->tok = vtok;
        binding->children.push_back(std::move(init));
    } else {
        binding = std::make_unique<ast::Node>();
        binding->kind = ast::Kind::kVarDeclStmt;
        binding->name = lvp.name; binding->resolved_entry_id = v_id;
        binding->return_type = bind_type;
        binding->file_id = vfile; binding->tok = vtok; binding->name_tok = vtok;
        binding->children.push_back(std::move(init));
    }

    // body: { binding; <user body statements> }
    auto body = std::make_unique<ast::Node>();
    body->kind = ast::Kind::kBlockStmt;
    body->file_id = p.children[2]->file_id; body->tok = p.children[2]->tok;
    body->children.push_back(std::move(binding));
    auto user_body = copyNode(*p.children[2], tree, next_id);
    for (auto& st : user_body->children) body->children.push_back(std::move(st));

    // Assemble: [0]=cond, [1]=update, [2]=body, [3..]=varlist.
    auto out = std::make_unique<ast::Node>();
    out->kind = ast::Kind::kForLongStmt;
    out->file_id = p.file_id; out->tok = p.tok;
    out->children.push_back(std::move(cond));
    out->children.push_back(std::move(update));
    out->children.push_back(std::move(body));
    for (auto& v : varlist) out->children.push_back(std::move(v));
    return out;
}

// Flatten every scope reachable from `node` to program-scope functions, in one
// uniform recursion. A namespace contributes its DIRECT member functions as-is; a
// class contributes its member functions renamed to the lifted hook/method symbols
// (`<Class>__$ctor` / `__$dtor` / `__<method>`). Either kind recurses into itself,
// so a scope nested in a scope — class-in-namespace, namespace-in-class, a local
// class in a function body, to any depth — is flattened by the SAME walk, with no
// per-context arm. (The wrapper nodes themselves were dropped by copyNode; this
// repopulates their members at program scope where codegen emits them.)
void flattenScope(parse::Node const& node, ast::Node* prog,
                  parse::Tree const& in, int& next_id) {
    if (node.lazy_body) return;   // an unbuilt LAZY method body holds no code
    // A member this TU does not AUTHOR still has to reach codegen — as a `declare`, so a
    // call to it links against the TU that does. Two shapes: a bodyless DECLARATION
    // (kFunctionDecl — the header's `void print();`), and, for a class whose synthesized
    // symbols this TU does not own, a SYNTHESIZED member (resolve mints those with the
    // CLASS's file_id, i.e. the header's, so an imported file_id on a definition means
    // "not written here"). Dropping either — which is what filtering to kFunctionDef did —
    // leaves the call site referencing a symbol the module never declares.
    // `name` empty = keep the symbol copyNode minted (a namespace free function is
    // already mangled there by functionSymbol; only a CLASS member is renamed here).
    auto liftMember = [&](parse::Node const& f, std::string name,
                          widen::TypeRef owner) -> std::unique_ptr<ast::Node> {
        auto fn = copyNode(f, in, next_id);
        if (!name.empty()) fn->name = std::move(name);
        // copyNode already decided a DECLARATION's fate (is_external + nothing defines
        // the signature here). The case it cannot see is a SYNTHESIZED member of a class
        // whose symbols this TU does not own: resolve mints those as real definitions,
        // stamped with the CLASS's file_id, so an imported file_id on a definition means
        // "this TU did not write this" — declare it and link to the owner's.
        // THE ONE SANCTIONED EXCEPTION to the owner-linkage authority below: a
        // template instance whose type-list names a TU-LOCAL type
        // (Entry.tu_local_instance). The flavor is unspellable anywhere else —
        // no other TU can define it or collide with it — so it emits `define
        // internal` even under a declare-only owner. Keyed on the FLAG plus
        // the owner's linkage (not "a plain header class"), so a future
        // kDeclare class-template owner gets the same rule for free.
        bool tu_local = f.resolved_entry_id >= 0
            && f.resolved_entry_id < (int)in.entries.size()
            && in.entries[f.resolved_entry_id].tu_local_instance;
        if (tu_local && owner != widen::kNoType) {
            fn->internal_def = true;
            return fn;
        }
        // THE STAGE defines a member TEMPLATE's instance (`Gauge:scaled<int>`) even
        // under a declare-only owner: the owner's own members are its owning TU's,
        // but every template instance is the stage's.
        bool stage_tmpl_instance = in.inst_stage && f.resolved_entry_id >= 0
            && f.resolved_entry_id < (int)in.entries.size()
            && !in.entries[f.resolved_entry_id].tmpl_args.empty();
        if (f.kind == parse::Kind::kFunctionDef && owner != widen::kNoType
            && widen::slidLinkage(owner) == widen::Type::Linkage::kDeclare
            && f.file_id >= 0 && f.file_id < (int)in.file_imported.size()
            && in.file_imported[f.file_id] && !stage_tmpl_instance) {
            fn->external_decl = true;
        }
        // A member of a class this TU keeps PRIVATE is emitted `internal`. THIS is the
        // last place that knows a lifted member's owner — flattening drops the class node
        // and codegen sees only a mangled string — so the class's linkage has to be
        // stamped on the node here or it is unrecoverable. The class's linkage is
        // AUTHORITATIVE over copyNode's free-function default: a member is internal iff
        // its owner is, external otherwise (a header class defined here). owner==kNoType
        // is a namespace member — a free function — which keeps copyNode's decision.
        // A kPerTU class (no owner) is the split case: its SYNTHESIZED members (a
        // definition stamped with the header's file_id) are internal in every TU,
        // while a member the author wrote stays external like any header class's.
        if (owner != widen::kNoType) {
            widen::Type::Linkage lk = widen::slidLinkage(owner);
            // (A body from a loaded TEMPLATE SOURCE is authored, not synthesized.)
            bool synthesized = f.file_id >= 0 && f.file_id < (int)in.file_imported.size()
                && in.file_imported[f.file_id]
                && !(f.file_id < (int)in.file_template_source.size()
                     && in.file_template_source[f.file_id]);
            fn->on_demand = lk == widen::Type::Linkage::kPerTU && synthesized;
            fn->internal_def = lk == widen::Type::Linkage::kInternal || fn->on_demand;
        }
        return fn;
    };
    for (auto const& m : node.children) {
        if (!m) continue;
        if (!m->type_params.empty()) continue;   // a template definition (pristine
                                                 // body) — nothing to lift or enter
        if (m->kind == parse::Kind::kNamespaceDecl) {
            for (auto const& f : m->children) {
                if (!f) continue;
                if (f->kind != parse::Kind::kFunctionDef
                    && f->kind != parse::Kind::kFunctionDecl) continue;
                if (!f->type_params.empty()) continue;   // a member template
                prog->children.push_back(liftMember(*f, {}, widen::kNoType));
            }
        } else if (m->kind == parse::Kind::kClassDef) {
            widen::TypeRef owner = widen::strip(m->return_type);
            std::string sym = widen::classSymbol(owner);
            for (auto const& f : m->children) {
                if (!f) continue;
                if (f->kind != parse::Kind::kFunctionDef
                    && f->kind != parse::Kind::kFunctionDecl) continue;
                if (!f->type_params.empty()) continue;   // a TEMPLATE method emits no
                                                         // code; its instances do
                if (f->is_deleted) continue;  // a DELETED method has no symbol
                if (f->lazy_body) continue;   // a LAZY flavor method nothing used:
                                              // never built, emits nothing
                bool hook = (f->name == "_$ctor" || f->name == "_$dtor");
                // A hook DECLARATION mints no symbol here. A hook is not a frame ENTRY at
                // all (resolve's member loop skips `_$ctor`/`_$dtor`) — its presence lives
                // on the class TYPE as has_ctor/has_dtor — so it has no resolved_entry_id
                // and copyNode's external_decl machinery, which is entry-driven, cannot
                // speak about it. The `declare @C__$ctor__impl` that a body-elsewhere TU
                // needs is emitted by run()'s complete-method loop instead, off the type's
                // ctor_here/dtor_here — the same place, and the same fact, that decides
                // whether to emit the call at all.
                if (hook && f->kind != parse::Kind::kFunctionDef) continue;
                std::string name;
                if      (f->name == "_$ctor") name = sym + "__$ctor";
                else if (f->name == "_$dtor") name = sym + "__$dtor";
                else if (f->name == "_$octor") name = sym + "__$ctor";
                else name = methodSymbol(in, owner, f->name, f->resolved_entry_id);
                auto lifted = liftMember(*f, std::move(name), owner);
                // @C__$octor IS the complete ctor @C__$ctor (a synthesized placement-new
                // over an opaque class). Its name is already final, so emitSymbol must NOT
                // append `__impl` the way it does for a user `_$ctor` body.
                if (f->name == "_$octor") lifted->complete_ctor = true;
                prog->children.push_back(std::move(lifted));
            }
        }
        flattenScope(*m, prog, in, next_id);   // recurse: deeper scopes, fn bodies
    }
}

// ---- PPID lowering -------------------------------------------------------
// ++/-- are extracted from the phrase they sit in: pre-bumps fire at the
// phrase start, post-bumps at its end. Each inc/dec becomes a read of its
// operand, and the bump is emitted as a kBumpExpr. A phrase carrying bumps is
// wrapped in a kSeqExpr {pre... value post...} (value_index = #pre), so a
// conditionally-evaluated phrase (the rhs of && / ||) keeps its bumps inside
// the subtree that only runs when that side is reached.

std::unique_ptr<ast::Node> makeBump(ast::Node const& operand,
                                    std::string const& op) {
    auto b = std::make_unique<ast::Node>();
    b->kind = ast::Kind::kBumpExpr;
    b->text = op;
    b->resolved_entry_id = operand.resolved_entry_id;
    b->inferred_type = operand.inferred_type;
    b->file_id = operand.file_id;
    b->tok = operand.tok;
    return b;
}

// An inc/dec operand that is not a bare ident: an index or deref chain. (After
// copyNode a field is already a kIndexExpr — there is no ast::kFieldExpr.) A
// complex operand needs an address-once binding, unlike a bare ident whose
// alloca already gives a stable address.
bool isComplexLvalue(ast::Node const& n) {
    return n.kind == ast::Kind::kIndexExpr
        || n.kind == ast::Kind::kDerefExpr;
}

// `_$lv` reference ident — its loaded VALUE is the captured leaf address.
std::unique_ptr<ast::Node> makeLvIdent(int lv_id, widen::TypeRef refT,
                                       int file, int tok) {
    auto id = std::make_unique<ast::Node>();
    id->kind = ast::Kind::kIdentExpr;
    id->name = "_$lv";
    id->resolved_entry_id = lv_id;
    id->inferred_type = refT;
    id->file_id = file; id->tok = tok;
    return id;
}

// `_$lv^` — the leaf read/write site, a deref of the captured address.
std::unique_ptr<ast::Node> makeLvDeref(int lv_id, widen::TypeRef refT,
                                       widen::TypeRef leaf, int file, int tok) {
    auto d = std::make_unique<ast::Node>();
    d->kind = ast::Kind::kDerefExpr;
    d->inferred_type = leaf;
    d->file_id = file; d->tok = tok;
    d->children.push_back(makeLvIdent(lv_id, refT, file, tok));
    return d;
}

// A complex-lvalue bump: a kBumpExpr whose children[0] yields the leaf ADDRESS
// (the `_$lv` reference loaded). codegen loads the leaf through that address,
// ±1, stores back — reusing the scalar bump's int/float/iterator logic keyed on
// inferred_type (the leaf). resolved_entry_id stays -1 (address-, not id-based).
std::unique_ptr<ast::Node> makeComplexBump(int lv_id, widen::TypeRef refT,
                                           widen::TypeRef leaf,
                                           std::string const& op,
                                           int file, int tok) {
    auto b = std::make_unique<ast::Node>();
    b->kind = ast::Kind::kBumpExpr;
    b->text = op;
    b->resolved_entry_id = -1;
    b->inferred_type = leaf;
    b->file_id = file; b->tok = tok;
    b->children.push_back(makeLvIdent(lv_id, refT, file, tok));
    return b;
}

// The address-once binding `_$lv = ^leaf` (a reference var-decl). For a deref
// target the address IS the pointer operand (don't take `^(ptr^)`); for an
// index/field target it is `^operand` (a reference to the leaf). Mirrors
// tryDesugarAugAssign. `operand` is consumed. Out-params return refT and the
// `_$lv` entry id.
std::unique_ptr<ast::Node> makeLvDecl(std::unique_ptr<ast::Node> operand,
                                      int& next_id, widen::TypeRef& refT,
                                      int& lv_id) {
    lv_id = next_id++;
    widen::TypeRef leaf = operand->inferred_type;
    int file = operand->file_id, tok = operand->tok;
    std::unique_ptr<ast::Node> addr;
    if (operand->kind == ast::Kind::kDerefExpr) {
        refT = operand->children[0]->inferred_type;   // the pointer's type
        addr = std::move(operand->children[0]);
    } else {
        refT = widen::internPointer(leaf);            // a reference to the leaf
        addr = std::make_unique<ast::Node>();
        addr->kind = ast::Kind::kAddrOfExpr;
        addr->inferred_type = refT;
        addr->file_id = file; addr->tok = tok;
        addr->children.push_back(std::move(operand));
    }
    auto decl = std::make_unique<ast::Node>();
    decl->kind = ast::Kind::kVarDeclStmt;
    decl->name = "_$lv";
    decl->resolved_entry_id = lv_id;
    decl->return_type = refT;
    decl->file_id = file; decl->tok = tok; decl->name_tok = tok;
    decl->children.push_back(std::move(addr));
    return decl;
}

void lowerPhraseSlot(std::unique_ptr<ast::Node>& slot, int& next_id,
                     bool lift_constructions = false);

// Walk an expression that belongs to the CURRENT phrase: collect its bumps into
// pre/post, replace each inc/dec with a read of the operand. Sub-phrase
// children — call args and the rhs of && / || — recurse via lowerPhraseSlot.
void lowerInPhrase(std::unique_ptr<ast::Node>& slot,
                   std::vector<std::unique_ptr<ast::Node>>& pre,
                   std::vector<std::unique_ptr<ast::Node>>& post,
                   int& next_id) {
    if (!slot) return;
    ast::Node& n = *slot;
    if (n.kind == ast::Kind::kPreIncExpr || n.kind == ast::Kind::kPostIncExpr) {
        bool is_pre = n.kind == ast::Kind::kPreIncExpr;
        if (isComplexLvalue(*n.children[0])) {
            // Lower any nested inc/dec in the operand's index chain into THIS
            // phrase first (e.g. `arr[i++]++`), then bind the leaf address once.
            lowerInPhrase(n.children[0], pre, post, next_id);
            int file = n.file_id, tok = n.tok;
            std::string op = n.text;
            widen::TypeRef leaf = n.inferred_type;
            widen::TypeRef refT;
            int lv_id;
            auto decl = makeLvDecl(std::move(n.children[0]), next_id, refT, lv_id);
            auto bump = makeComplexBump(lv_id, refT, leaf, op, file, tok);
            if (is_pre) {
                // bump fires at phrase entry: capture then mutate, both in pre;
                // the read yields the post-increment value.
                pre.push_back(std::move(decl));
                pre.push_back(std::move(bump));
                slot = makeLvDeref(lv_id, refT, leaf, file, tok);
            } else {
                // bump fires at phrase exit: capture + read at THIS point (a seq
                // so the address is taken once, at the read), bump in post.
                auto read_seq = std::make_unique<ast::Node>();
                read_seq->kind = ast::Kind::kSeqExpr;
                read_seq->inferred_type = leaf;
                read_seq->file_id = file; read_seq->tok = tok;
                read_seq->value_index = 1;   // [decl, read] -> value is the read
                read_seq->children.push_back(std::move(decl));
                read_seq->children.push_back(
                    makeLvDeref(lv_id, refT, leaf, file, tok));
                slot = std::move(read_seq);
                post.push_back(std::move(bump));
            }
            return;
        }
        auto operand = std::move(n.children[0]);   // ident lvalue (resolve checked)
        auto bump = makeBump(*operand, n.text);
        if (is_pre) pre.push_back(std::move(bump));
        else        post.push_back(std::move(bump));
        slot = std::move(operand);                 // the read replaces the inc/dec
        return;
    }
    if (n.kind == ast::Kind::kCallExpr) {
        for (auto& arg : n.children) lowerPhraseSlot(arg, next_id);
        return;
    }
    if (n.kind == ast::Kind::kTupleExpr) {
        // Each comma slot of a tuple literal is its OWN phrase (like a call arg),
        // evaluated left to right — so its bumps stay inside that slot's seq.
        for (auto& el : n.children) lowerPhraseSlot(el, next_id);
        return;
    }
    if (n.kind == ast::Kind::kBinaryExpr && (n.text == "&&" || n.text == "||")) {
        lowerInPhrase(n.children[0], pre, post, next_id);  // lhs: same phrase
        // rhs: own conditionally-evaluated phrase — lift any construction into the
        // rhs's OWN sub-seq (constructed/destroyed only when the short-circuit
        // doesn't skip it), not into this phrase's pre.
        lowerPhraseSlot(n.children[1], next_id, /*lift_constructions=*/true);
        return;
    }
    // Every other interior node (arith/bitwise/^^/unary) is part of this
    // phrase; leaves have no children, so the loop is a no-op for them.
    // A kBumpExpr is synthesized by THIS pass — produced above and never re-walked
    // (each phrase is lowered once), so reaching one here is a bug. A kSeqExpr,
    // however, may be a liftSretCallList-produced rhs seq (statement-scoped arg
    // temps wrapping the value), created BEFORE this pass — recursing into its
    // children lowers any bumps in the temp inits (their own sub-phrases, via the
    // kTupleExpr case) and in the value child (this same phrase).
    assert(n.kind != ast::Kind::kBumpExpr
        && "lowerInPhrase: re-walked a synthesized PPID node");
    for (auto& c : n.children) lowerInPhrase(c, pre, post, next_id);
}

// Lower the phrase rooted at `slot`; wrap it in a seq iff it carried bumps.
void lowerPhraseSlot(std::unique_ptr<ast::Node>& slot, int& next_id,
                     bool lift_constructions) {
    if (!slot) return;
    std::vector<std::unique_ptr<ast::Node>> pre, post;
    // A CONSTRUCTION (or ctor-returning call) inside a CONDITION phrase is lifted to
    // a `_$cret` temp in the seq's PRE — constructed at phrase entry and destroyed
    // at phrase exit (codegen's kSeqExpr destroys a class temp after the value). The
    // temp is thus scoped to the condition's EVALUATION and rebuilt each time the
    // phrase runs (each loop iteration). The seq re-evaluates per iteration, so a
    // loop condition's receiver is fresh each pass — the same machinery PPID uses.
    // ONLY for conditions: a return value / call arg builds-in-place via its own path.
    if (lift_constructions)
        liftSretCallExprs(slot, pre, next_id, /*root_intercepted=*/false);
    lowerInPhrase(slot, pre, post, next_id);
    if (pre.empty() && post.empty()) return;
    auto seq = std::make_unique<ast::Node>();
    seq->kind = ast::Kind::kSeqExpr;
    seq->inferred_type = slot->inferred_type;
    seq->file_id = slot->file_id;
    seq->tok = slot->tok;
    seq->value_index = static_cast<int>(pre.size());
    for (auto& b : pre) seq->children.push_back(std::move(b));
    seq->children.push_back(std::move(slot));
    for (auto& b : post) seq->children.push_back(std::move(b));
    slot = std::move(seq);
}

std::unique_ptr<ast::Node> makeBumpStmt(std::unique_ptr<ast::Node> bump) {
    auto stmt = std::make_unique<ast::Node>();
    stmt->kind = ast::Kind::kExprStmt;
    stmt->file_id = bump->file_id;
    stmt->tok = bump->tok;
    stmt->children.push_back(std::move(bump));
    return stmt;
}

// Lower one statement's phrases. The statement itself is a phrase, so its
// statement-level bumps are returned in pre/post for the caller to splice as
// sibling statements around it — a post-inc of the store target must fire
// AFTER the store (`a = a++` leaves a one larger), not inside the rhs. Bumps
// inside a sub-phrase (call args, the rhs of && / ||) stay in a seq, since that
// phrase genuinely exits before the store. A return embeds its bump: there is
// no slot after a terminator, and its value is read before the bump anyway.
// Extract a top-level postfix bump from an assignment TARGET (children[0] of a store),
// keeping the residual as an LVALUE — lowerInPhrase alone would turn it into a READ, which a
// store target can't be. `arr[k++]++ = 5` binds &arr[k] once (pre), leaves `_$lv^` as the
// target, and bumps it + k at exit (the binding makes the two exit-bumps order-independent).
// `x++ = 3` leaves the bare ident, so the store becomes a name-based assign. A bump NESTED
// under a deref/index (`p++^`) needs nothing special — the surviving deref of the read
// pointer is already an lvalue — so it falls through to the generic lower below. A PRE-inc
// target was rejected at parse, so only POST reaches here.
void lowerAssignTarget(ast::Node& stmt,
                       std::vector<std::unique_ptr<ast::Node>>& pre,
                       std::vector<std::unique_ptr<ast::Node>>& post, int& next_id) {
    auto& tgt = stmt.children[0];
    if (tgt && tgt->kind == ast::Kind::kPostIncExpr) {
        if (isComplexLvalue(*tgt->children[0])) {
            lowerInPhrase(tgt->children[0], pre, post, next_id);   // nested bumps (`k++`)
            int file = tgt->file_id, tok = tgt->tok;
            std::string op = tgt->text;
            widen::TypeRef leaf = tgt->inferred_type;
            widen::TypeRef refT; int lv_id;
            auto decl = makeLvDecl(std::move(tgt->children[0]), next_id, refT, lv_id);
            pre.push_back(std::move(decl));                                    // bind &arr[k]
            post.push_back(makeComplexBump(lv_id, refT, leaf, op, file, tok)); // arr[k]++ at exit
            tgt = makeLvDeref(lv_id, refT, leaf, file, tok);                   // residual lvalue
        } else {
            // A bare-ident target — the residual is a NAME, so the store becomes a name-based
            // kAssignStmt (children[0] = rhs), with the bump lifted to phrase exit.
            auto ident = std::move(tgt->children[0]);
            post.push_back(makeBump(*ident, tgt->text));
            auto rhs = std::move(stmt.children[1]);
            stmt.kind = ast::Kind::kAssignStmt;
            stmt.name = ident->name;
            stmt.name_tok = ident->name_tok;
            stmt.resolved_entry_id = ident->resolved_entry_id;
            stmt.children.clear();
            stmt.children.push_back(std::move(rhs));
        }
    }
    for (auto& ch : stmt.children) lowerInPhrase(ch, pre, post, next_id);
}

void lowerStatementPPID(ast::Node& stmt,
                        std::vector<std::unique_ptr<ast::Node>>& pre,
                        std::vector<std::unique_ptr<ast::Node>>& post,
                        int& next_id) {
    switch (stmt.kind) {
        // The statement IS the phrase: its direct expression operands carry
        // statement-level bumps (pre before, post after the statement).
        case ast::Kind::kVarDeclStmt:
        case ast::Kind::kAssignStmt:
            // children[0] = the rhs (the lvalue is a bare name, no ppid).
            if (!stmt.children.empty() && stmt.children[0]) {
                lowerInPhrase(stmt.children[0], pre, post, next_id);
            }
            return;
        case ast::Kind::kStoreStmt:
            // store: [0]=lvalue TARGET, [1]=rhs. A bump lifts off either; a top-level bump
            // ON the target (`arr[k++]++ = v`, `x++ = v`) must keep an lvalue residual, so
            // route the target through lowerAssignTarget (which may also turn the store into
            // a name-based assign). `p++^ = v` (bump nested in a deref) falls through it.
            lowerAssignTarget(stmt, pre, post, next_id);
            return;
        case ast::Kind::kMoveStmt:
        case ast::Kind::kSwapStmt:
            // move: [0]=lhs, [1]=rhs; swap: [0],[1] both lvalues. Each is a direct operand of
            // the statement phrase, so a bump lifts off it and the post fires AFTER — e.g.
            // `x++ <--> y++` -> `x <--> y; x++; y++`.
            for (auto& ch : stmt.children) {
                if (ch) lowerInPhrase(ch, pre, post, next_id);
            }
            return;
        case ast::Kind::kDestructureStmt:
            // children[0] = the rhs tuple (its slots are sub-phrases via the
            // kTupleExpr arm); [1..] = plain target lvalues (a complex target with
            // ppid is the deferred complex-lhs case).
            if (!stmt.children.empty() && stmt.children[0]) {
                lowerInPhrase(stmt.children[0], pre, post, next_id);
            }
            return;
        case ast::Kind::kReturnStmt:
            if (!stmt.children.empty() && stmt.children[0]) {
                lowerPhraseSlot(stmt.children[0], next_id);
            }
            return;
        case ast::Kind::kCallExpr:   // a discarded method-call expression statement
        case ast::Kind::kCallStmt:
            for (auto& arg : stmt.children) lowerPhraseSlot(arg, next_id);
            return;
        case ast::Kind::kExprStmt: {
            // The value is discarded. A bare inc/dec needs only its bump — no read.
            auto& child = stmt.children[0];
            if (child->kind == ast::Kind::kPreIncExpr
                || child->kind == ast::Kind::kPostIncExpr) {
                if (isComplexLvalue(*child->children[0])) {
                    // Complex lvalue, value discarded: bind the address once (pre)
                    // then bump through it. Pre vs post is moot with no read.
                    lowerInPhrase(child->children[0], pre, post, next_id);
                    int file = child->file_id, tok = child->tok;
                    std::string op = child->text;
                    widen::TypeRef leaf = child->inferred_type;
                    widen::TypeRef refT;
                    int lv_id;
                    auto decl = makeLvDecl(std::move(child->children[0]),
                                           next_id, refT, lv_id);
                    pre.push_back(std::move(decl));
                    child = makeComplexBump(lv_id, refT, leaf, op, file, tok);
                } else {
                    child = makeBump(*child->children[0], child->text);
                }
            } else {
                lowerPhraseSlot(child, next_id);
            }
            return;
        }
        // Leaf statements with no liftable ppid operand.
        case ast::Kind::kDeleteStmt:
        case ast::Kind::kDtorCallStmt:
        case ast::Kind::kBreakStmt:
        case ast::Kind::kContinueStmt:
        case ast::Kind::kGlobalScopeStmt:
        case ast::Kind::kFunctionDef:
        case ast::Kind::kFunctionDecl:
            return;
        // Not reachable here: compound statements are dispatched by
        // lowerStatementList; kAugAssignStmt is lowered to kAssignStmt before this
        // pass; expression kinds are never a statement. Asserted for exhaustiveness
        // so a future statement kind cannot silently skip PPID lowering.
        case ast::Kind::kProgram:
        case ast::Kind::kAugAssignStmt:
        case ast::Kind::kBlockStmt:
        case ast::Kind::kIfStmt:
        case ast::Kind::kWhileStmt:
        case ast::Kind::kDoWhileStmt:
        case ast::Kind::kForLongStmt:
        case ast::Kind::kSwitchStmt:
        case ast::Kind::kCaseClause:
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
        case ast::Kind::kPreIncExpr:
        case ast::Kind::kPostIncExpr:
        case ast::Kind::kAddrOfExpr:
        case ast::Kind::kDerefExpr:
        case ast::Kind::kIndexExpr:
        case ast::Kind::kTupleExpr:
        case ast::Kind::kNewExpr:
        case ast::Kind::kCastExpr:
        case ast::Kind::kConvertExpr:
        case ast::Kind::kFuncAddrExpr:
        case ast::Kind::kSeqExpr:
        case ast::Kind::kBumpExpr:
        case ast::Kind::kParam:
            assert(false && "lowerStatementPPID: not a lowerable statement kind");
            return;
    }
}

void lowerStatementList(std::vector<std::unique_ptr<ast::Node>>& stmts,
                        int& next_id);

// ---------------------------------------------------------------------------
// Aggregate-copy lowering. An array IS a homogeneous tuple; an operation on an
// aggregate is performed BY SLOT, iteratively and recursively, down to scalar
// leaves. A copy whose source and destination differ in SHAPE (cross-form array
// <-> tuple at any level) or in LEAF TYPE (element widening) is lowered here to
// per-slot stores; a same-type aggregate copy stays a single whole-value store
// (the trivial base case). Indexing is form-agnostic (codegen's emitElementAddr
// dispatches on the current type — array dim or tuple/field slot), so the same
// `dst[i] = src[i]` shape walks arrays and tuples alike.

bool isAggForm(widen::TypeRef t) {
    widen::Type::Form f = widen::form(widen::strip(t));
    return f == widen::Type::Form::kTuple || f == widen::Type::Form::kArray;
}

// The number of top-level slots of an aggregate: a tuple's slot count, or an
// array's outermost dimension.
int aggSlotCount(widen::TypeRef t) {
    widen::TypeRef s = widen::strip(t);
    if (widen::form(s) == widen::Type::Form::kTuple) {
        return static_cast<int>(widen::get(s).slots.size());
    }
    std::vector<int> const& dims = widen::get(s).dims;
    return dims.empty() ? 0 : dims[0];
}

// The i-th sub-component type of an aggregate: a tuple's slot, or an array's
// element with the outermost dimension stripped (same for every i).
widen::TypeRef aggSlotType(widen::TypeRef t, int i) {
    widen::TypeRef s = widen::strip(t);
    if (widen::form(s) == widen::Type::Form::kTuple) {
        return widen::get(s).slots[i];
    }
    widen::Type const& a = widen::get(s);
    widen::TypeRef elem = a.elem;                       // copy before any intern
    std::vector<int> rest(a.dims.begin() + 1, a.dims.end());
    return rest.empty() ? elem : widen::internArray(elem, rest);
}

// Deep-clone an expression subtree (the lvalue base is replicated once per leaf
// store). ast::Node holds unique_ptr children, so it can't be copy-constructed.
std::unique_ptr<ast::Node> cloneAstExpr(ast::Node const& n) {
    auto c = std::make_unique<ast::Node>();
    c->kind = n.kind;
    c->name = n.name;
    c->text = n.text;
    c->return_type = n.return_type;
    c->nominal_type = n.nominal_type;
    c->inferred_type = n.inferred_type;
    c->op_type = n.op_type;
    c->file_id = n.file_id;
    c->tok = n.tok;
    c->name_tok = n.name_tok;
    c->resolved_entry_id = n.resolved_entry_id;
    c->value_index = n.value_index;
    c->loop_levels = n.loop_levels;
    c->is_const = n.is_const;
    c->default_move_init = n.default_move_init;
    c->non_completing = n.non_completing;
    c->is_construction = n.is_construction;
    c->ctor_no_args = n.ctor_no_args;
    c->fill_from_slot = n.fill_from_slot;
    c->class_conversion = n.class_conversion;
    c->agg_conv_spill = n.agg_conv_spill;
    c->alias_literal = n.alias_literal;
    c->class_op_chain = n.class_op_chain;
    c->op_collapse_head = n.op_collapse_head;
    c->op_bin_eid = n.op_bin_eid;
    c->op_un_eid = n.op_un_eid;
    c->op_aug_eid = n.op_aug_eid;
    c->op_eq_lhs_eid = n.op_eq_lhs_eid;
    c->op_eq_rhs_eid = n.op_eq_rhs_eid;
    c->op_move_eid = n.op_move_eid;
    c->vtable_slot = n.vtable_slot;
    c->param_types = n.param_types;
    c->captures = n.captures;
    c->capture_types = n.capture_types;
    c->self_entry_id = n.self_entry_id;
    for (auto const& ch : n.children) {
        c->children.push_back(ch ? cloneAstExpr(*ch) : nullptr);
    }
    for (auto const& p : n.params) {
        c->params.push_back(p ? cloneAstExpr(*p) : nullptr);
    }
    return c;
}

// `base[i]` as a kIndexExpr typed `slotT`. The index is a plain int literal —
// codegen reads its text for a tuple slot and emits it as an i64 for an array.
std::unique_ptr<ast::Node> buildSlotIndex(std::unique_ptr<ast::Node> base, int i,
                                          widen::TypeRef slotT, int file, int tok) {
    auto idx = std::make_unique<ast::Node>();
    idx->kind = ast::Kind::kIntLiteral;
    idx->text = std::to_string(i);
    idx->inferred_type = widen::intern("int");
    idx->nominal_type = idx->inferred_type;
    idx->file_id = file;
    idx->tok = tok;
    auto ix = std::make_unique<ast::Node>();
    ix->kind = ast::Kind::kIndexExpr;
    ix->inferred_type = slotT;
    ix->file_id = file;
    ix->tok = tok;
    ix->children.push_back(std::move(base));
    ix->children.push_back(std::move(idx));
    return ix;
}

// Emit per-slot leaf stores copying `src` into `dst` (both lvalue exprs over
// addressable storage). Recurse while the destination slot is itself an
// aggregate that differs from the source slot (cross-form, or a deeper leaf
// widen); otherwise emit one store of the whole slot (a scalar, with widen, or a
// same-type sub-aggregate as a whole-value copy).
void emitAggCopyLeaves(ast::Node const& dst, ast::Node const& src,
                       std::vector<std::unique_ptr<ast::Node>>& out,
                       int file, int tok) {
    widen::TypeRef dstT = dst.inferred_type;
    widen::TypeRef srcT = src.inferred_type;
    int n = aggSlotCount(dstT);
    for (int i = 0; i < n; i++) {
        widen::TypeRef dSlot = aggSlotType(dstT, i);
        widen::TypeRef sSlot = aggSlotType(srcT, i);
        auto dIx = buildSlotIndex(cloneAstExpr(dst), i, dSlot, file, tok);
        auto sIx = buildSlotIndex(cloneAstExpr(src), i, sSlot, file, tok);
        if (isAggForm(dSlot)
            && widen::deepStrip(dSlot) != widen::deepStrip(sSlot)) {
            emitAggCopyLeaves(*dIx, *sIx, out, file, tok);
        } else {
            auto store = std::make_unique<ast::Node>();
            store->kind = ast::Kind::kStoreStmt;
            store->file_id = file;
            store->tok = tok;
            store->children.push_back(std::move(dIx));
            store->children.push_back(std::move(sIx));
            out.push_back(std::move(store));
        }
    }
}

bool isSimpleLvalue(ast::Node const& n) {
    return n.kind == ast::Kind::kIdentExpr
        || n.kind == ast::Kind::kIndexExpr
        || n.kind == ast::Kind::kDerefExpr;
}

// A fresh ident referring to a desugar-minted local (the spill temp / a decl's
// var), used as the base of the per-slot index chain.
std::unique_ptr<ast::Node> mintIdent(std::string const& name, int id,
                                     widen::TypeRef ty, int file, int tok) {
    auto n = std::make_unique<ast::Node>();
    n->kind = ast::Kind::kIdentExpr;
    n->name = name;
    n->resolved_entry_id = id;
    n->inferred_type = ty;
    n->file_id = file;
    n->tok = tok;
    return n;
}

// A re-evaluable index / deref operand: a literal or a bare ident (re-reading it
// has no side effect). Anything else (a call, `++`/`--`, an arith expr) is hoisted
// before a by-slot walk re-indexes the lvalue.
bool isTrivialIndex(ast::Node const& n) {
    return n.kind == ast::Kind::kIntLiteral
        || n.kind == ast::Kind::kUintLiteral
        || n.kind == ast::Kind::kCharLiteral
        || n.kind == ast::Kind::kBoolLiteral
        || n.kind == ast::Kind::kFloatLiteral
        || n.kind == ast::Kind::kNullptrLiteral
        || n.kind == ast::Kind::kIdentExpr;
}

// Move `lv.children[ci]` into a fresh `_$ix` temp decl (pushed to `pre`) and
// replace it with an ident, so re-reading that position has no side effect.
void hoistChildToTemp(ast::Node& lv, std::size_t ci, int& next_id,
                      std::vector<std::unique_ptr<ast::Node>>& pre) {
    ast::Node& sub = *lv.children[ci];
    widen::TypeRef ty = sub.inferred_type;
    int file = sub.file_id, tok = sub.tok;
    int id = next_id++;
    auto decl = std::make_unique<ast::Node>();
    decl->kind = ast::Kind::kVarDeclStmt;
    decl->name = "_$ix";
    decl->resolved_entry_id = id;
    decl->return_type = ty;
    decl->file_id = file;
    decl->tok = tok;
    decl->name_tok = tok;
    decl->children.push_back(std::move(lv.children[ci]));
    pre.push_back(std::move(decl));
    lv.children[ci] = mintIdent("_$ix", id, ty, file, tok);
}

// Hoist any side-effecting sub-expression of an lvalue — an index, a deref operand,
// recursing the base — into a temp, so the lvalue is SIDE-EFFECT-FREE to re-index.
// A by-slot copy / move then reads `g[_$i]` ONCE, not `g[bump()]` once per slot.
void hoistLvalueSideEffects(ast::Node& lv, int& next_id,
                            std::vector<std::unique_ptr<ast::Node>>& pre) {
    if (lv.kind == ast::Kind::kIndexExpr && lv.children.size() >= 2) {
        if (lv.children[0]) hoistLvalueSideEffects(*lv.children[0], next_id, pre);
        if (lv.children[1] && !isTrivialIndex(*lv.children[1]))
            hoistChildToTemp(lv, 1, next_id, pre);
    } else if (lv.kind == ast::Kind::kDerefExpr && !lv.children.empty()
               && lv.children[0]) {
        if (!isTrivialIndex(*lv.children[0])) hoistChildToTemp(lv, 0, next_id, pre);
        else hoistLvalueSideEffects(*lv.children[0], next_id, pre);
    }
}

// If `src` is not an indexable lvalue (a literal / computed value), spill it into a
// fresh same-type `_$agg` local so each slot read is a simple index. If it IS an
// lvalue, hoist any side-effecting index / operand so re-indexing it per slot — and,
// for a move, the per-leaf null — runs the side effect ONCE. Returns the indexable
// base; pushes any spill / hoist decls into `pre`.
std::unique_ptr<ast::Node> spillSource(std::unique_ptr<ast::Node> src,
                                       widen::TypeRef srcType, int& next_id,
                                       std::vector<std::unique_ptr<ast::Node>>& pre) {
    if (isSimpleLvalue(*src)) {
        hoistLvalueSideEffects(*src, next_id, pre);
        return src;
    }
    int file = src->file_id, tok = src->tok;
    int id = next_id++;
    auto decl = std::make_unique<ast::Node>();
    decl->kind = ast::Kind::kVarDeclStmt;
    decl->name = "_$agg";
    decl->resolved_entry_id = id;
    decl->return_type = srcType;
    decl->file_id = file;
    decl->tok = tok;
    decl->name_tok = tok;
    decl->children.push_back(std::move(src));
    pre.push_back(std::move(decl));
    return mintIdent("_$agg", id, srcType, file, tok);
}

// True if `t` has any pointer / iterator leaf (recursing tuple slots + array
// elements). Mirrors codegen's typeHasPointer; used to skip the per-leaf source
// null of a pointer-free aggregate move.
bool typeHasPointerLeaf(widen::TypeRef t) {
    widen::TypeRef s = widen::strip(t);
    widen::Type::Form f = widen::form(s);
    if (f == widen::Type::Form::kPointer || f == widen::Type::Form::kIterator)
        return true;
    if (f == widen::Type::Form::kTuple) {
        std::vector<widen::TypeRef> slots = widen::get(s).slots;   // copy: no intern
        for (widen::TypeRef slot : slots)
            if (typeHasPointerLeaf(slot)) return true;
        return false;
    }
    if (f == widen::Type::Form::kArray) {
        widen::TypeRef elem = widen::get(s).elem;                  // copy: no intern
        return typeHasPointerLeaf(elem);
    }
    return false;
}

// Emit per-leaf null stores over the source lvalue `src`: for each pointer /
// iterator leaf, store nullptr; recurse into aggregate slots. The desugar analogue
// of codegen's emitNullLeaves — a moved-from source is left valid (its pointers
// nulled) by the BY-SLOT lowering rather than the codegen seam.
void emitAggNullLeaves(ast::Node const& src,
                       std::vector<std::unique_ptr<ast::Node>>& out,
                       int file, int tok) {
    widen::TypeRef t = src.inferred_type;
    widen::Type::Form f = widen::form(widen::strip(t));
    if (f == widen::Type::Form::kPointer || f == widen::Type::Form::kIterator) {
        auto nullp = std::make_unique<ast::Node>();
        nullp->kind = ast::Kind::kNullptrLiteral;
        nullp->inferred_type = t;
        nullp->file_id = file;
        nullp->tok = tok;
        auto store = std::make_unique<ast::Node>();
        store->kind = ast::Kind::kStoreStmt;
        store->file_id = file;
        store->tok = tok;
        store->children.push_back(cloneAstExpr(src));
        store->children.push_back(std::move(nullp));
        out.push_back(std::move(store));
        return;
    }
    if (!isAggForm(t) || !typeHasPointerLeaf(t)) return;   // scalar / pointer-free
    int n = aggSlotCount(t);
    for (int i = 0; i < n; i++) {
        widen::TypeRef slotT = aggSlotType(t, i);
        auto ix = buildSlotIndex(cloneAstExpr(src), i, slotT, file, tok);
        emitAggNullLeaves(*ix, out, file, tok);
    }
}

// Lower one statement's aggregate cross-form / leaf-widen copy. Returns the
// replacement statement list (empty -> not an aggregate copy, leave unchanged).
// Handles kVarDeclStmt (init), kAssignStmt (bare name), kStoreStmt (lvalue),
// kMoveStmt (lvalue, plus a per-leaf source null), and kReturnStmt (materialize a
// return temp, copy by slot). `fn_return_type` is the enclosing function's return
// type (used only by the kReturnStmt arm).
std::vector<std::unique_ptr<ast::Node>> lowerAggCopyStmt(ast::Node& s,
                                                         parse::Tree const& tree,
                                                         widen::TypeRef fn_return_type,
                                                         int& next_id) {
    std::vector<std::unique_ptr<ast::Node>> repl;
    int file = s.file_id, tok = s.tok;

    // A TUPLE LITERAL IS NEVER A CROSS-FORM COPY. Everything below spills the source to a
    // temp and copies it leaf by leaf — because a cross-form source is an OBJECT that has to
    // be read once and re-indexed per slot. A literal is not an object: it IS elements, and
    // every binding site already distributes one BY SLOT (emitInitFill's array<->tuple
    // bridge, which emits each element AT THE DESTINATION'S element type, so a leaf widen
    // falls out). Spilling it materializes the whole aggregate for nothing — and for a
    // class-bearing one, a ctor and a dtor per slot.
    ast::Node const* src0 = nullptr;
    if (s.kind == ast::Kind::kReturnStmt || s.kind == ast::Kind::kVarDeclStmt
        || s.kind == ast::Kind::kAssignStmt) {
        if (!s.children.empty()) src0 = s.children[0].get();
    } else if (s.kind == ast::Kind::kStoreStmt || s.kind == ast::Kind::kMoveStmt) {
        if (s.children.size() > 1) src0 = s.children[1].get();
    }
    if (src0 && src0->kind == ast::Kind::kTupleExpr) return repl;

    // RETURN of a cross-form / leaf-widen aggregate: materialize a `_$ret` temp of
    // the function's return type, copy the value into it BY SLOT, return the temp.
    // (The forms below copy into an already-existing destination lvalue.)
    if (s.kind == ast::Kind::kReturnStmt) {
        if (s.children.empty() || !s.children[0]) return repl;
        if (!isAggForm(fn_return_type)
            || !isAggForm(s.children[0]->inferred_type)
            || widen::deepStrip(fn_return_type)
                == widen::deepStrip(s.children[0]->inferred_type)) {
            return repl;
        }
        int id = next_id++;
        std::unique_ptr<ast::Node> srcNode = std::move(s.children[0]);
        widen::TypeRef srcType = srcNode->inferred_type;
        std::vector<std::unique_ptr<ast::Node>> body;
        auto retDecl = std::make_unique<ast::Node>();
        retDecl->kind = ast::Kind::kVarDeclStmt;
        retDecl->name = "_$ret";
        retDecl->resolved_entry_id = id;
        retDecl->return_type = fn_return_type;
        retDecl->file_id = file;
        retDecl->tok = tok;
        retDecl->name_tok = tok;
        body.push_back(std::move(retDecl));
        std::unique_ptr<ast::Node> srcBase =
            spillSource(std::move(srcNode), srcType, next_id, body);
        std::unique_ptr<ast::Node> dstBase =
            mintIdent("_$ret", id, fn_return_type, file, tok);
        emitAggCopyLeaves(*dstBase, *srcBase, body, file, tok);
        auto ret = std::make_unique<ast::Node>();
        ret->kind = ast::Kind::kReturnStmt;
        ret->file_id = file;
        ret->tok = tok;
        ret->children.push_back(mintIdent("_$ret", id, fn_return_type, file, tok));
        body.push_back(std::move(ret));
        auto block = std::make_unique<ast::Node>();
        block->kind = ast::Kind::kBlockStmt;
        block->file_id = file;
        block->tok = tok;
        for (auto& b : body) block->children.push_back(std::move(b));
        repl.push_back(std::move(block));
        return repl;
    }
    bool is_move = false;

    // Identify (dstType, dst-lvalue-builder, src-child-slot). A decl keeps its
    // (init-stripped) node as the leading statement so the var stays in the
    // enclosing scope; the spill + stores follow in a block that scopes `_$agg`.
    widen::TypeRef dstType = widen::kNoType;
    std::unique_ptr<ast::Node> dstBase;        // an lvalue over the destination
    std::unique_ptr<ast::Node> srcNode;        // moved out of s

    if (s.kind == ast::Kind::kVarDeclStmt) {
        if (s.children.empty() || s.is_const || s.default_move_init
            || s.alias_literal) return repl;   // an alias copies nothing
        // The declared type rides on the node (copyNode copies it; a desugar-minted
        // decl stamps it) — NEVER index tree.entries by a local's id (minted locals
        // have no entry; see the for-lowering INVARIANT).
        dstType = s.return_type;
        if (!isAggForm(dstType)) return repl;
        srcNode = std::move(s.children[0]);
        if (!isAggForm(srcNode->inferred_type)
            || widen::deepStrip(dstType)
                == widen::deepStrip(srcNode->inferred_type)) {
            s.children[0] = std::move(srcNode);   // restore; not our case
            return repl;
        }
        dstBase = mintIdent(s.name, s.resolved_entry_id, dstType, file, tok);
    } else if (s.kind == ast::Kind::kAssignStmt) {
        if (s.children.empty()) return repl;
        // A bare-name assign carries no lvalue type on the node; recover it from the
        // variable's entry. Only a SOURCE-level variable (a real entry) can be an
        // aggregate cross-form target — a desugar-minted local (id past the entry
        // table) is a scalar loop/temp binding, so skip it (and never over-read).
        if (s.resolved_entry_id < 0
            || s.resolved_entry_id >= static_cast<int>(tree.entries.size())) {
            return repl;
        }
        dstType = parse::entryType(tree, s.resolved_entry_id);
        if (!isAggForm(dstType)) return repl;
        srcNode = std::move(s.children[0]);
        if (!isAggForm(srcNode->inferred_type)
            || widen::deepStrip(dstType)
                == widen::deepStrip(srcNode->inferred_type)) {
            s.children[0] = std::move(srcNode);
            return repl;
        }
        dstBase = mintIdent(s.name, s.resolved_entry_id, dstType, file, tok);
    } else if (s.kind == ast::Kind::kStoreStmt) {
        if (s.children.size() != 2) return repl;
        dstType = s.children[0]->inferred_type;
        if (!isAggForm(dstType)) return repl;
        srcNode = std::move(s.children[1]);
        if (!isAggForm(srcNode->inferred_type)
            || widen::deepStrip(dstType)
                == widen::deepStrip(srcNode->inferred_type)) {
            s.children[1] = std::move(srcNode);
            return repl;
        }
        dstBase = std::move(s.children[0]);
    } else if (s.kind == ast::Kind::kMoveStmt) {
        if (s.children.size() != 2) return repl;
        dstType = s.children[0]->inferred_type;
        if (!isAggForm(dstType)) return repl;
        srcNode = std::move(s.children[1]);
        if (!isAggForm(srcNode->inferred_type)
            || widen::deepStrip(dstType)
                == widen::deepStrip(srcNode->inferred_type)) {
            s.children[1] = std::move(srcNode);
            return repl;
        }
        dstBase = std::move(s.children[0]);
        is_move = true;
    } else {
        return repl;
    }

    widen::TypeRef srcType = srcNode->inferred_type;
    std::vector<std::unique_ptr<ast::Node>> body;
    std::unique_ptr<ast::Node> srcBase =
        spillSource(std::move(srcNode), srcType, next_id, body);
    // The DEST lvalue (a store / move target like `g[bump()]`) is re-indexed per slot
    // too — hoist its side effects (a no-op for a bare-ident dest).
    hoistLvalueSideEffects(*dstBase, next_id, body);
    // A move nulls the SOURCE's pointer leaves after the copy. spillSource has made
    // the source a side-effect-free lvalue (hoisting any side-effecting index), so the
    // null reads the SAME storage the copy did — the source runs once.
    std::unique_ptr<ast::Node> moveNullSrc =
        is_move ? cloneAstExpr(*srcBase) : nullptr;
    emitAggCopyLeaves(*dstBase, *srcBase, body, file, tok);
    if (moveNullSrc) emitAggNullLeaves(*moveNullSrc, body, file, tok);

    auto block = std::make_unique<ast::Node>();
    block->kind = ast::Kind::kBlockStmt;
    block->file_id = file;
    block->tok = tok;
    for (auto& b : body) block->children.push_back(std::move(b));

    if (s.kind == ast::Kind::kVarDeclStmt) {
        // Keep the decl (its alloca + any ctor hooks), stripped of its init.
        s.children.clear();
        auto decl = std::make_unique<ast::Node>(std::move(s));
        repl.push_back(std::move(decl));
    }
    repl.push_back(std::move(block));
    return repl;
}

// Walk a statement list, lowering aggregate copies in place and recursing into
// nested compound statements (mirrors lowerStatementList's structural descent).
void lowerAggregateList(std::vector<std::unique_ptr<ast::Node>>& stmts,
                        parse::Tree const& tree, widen::TypeRef fn_return_type,
                        int& next_id) {
    std::vector<std::unique_ptr<ast::Node>> out;
    for (auto& stmt : stmts) {
        if (!stmt) { out.push_back(nullptr); continue; }
        ast::Kind k = stmt->kind;
        if (k == ast::Kind::kBlockStmt) {
            lowerAggregateList(stmt->children, tree, fn_return_type, next_id);
        } else if (k == ast::Kind::kIfStmt || k == ast::Kind::kWhileStmt
                || k == ast::Kind::kDoWhileStmt || k == ast::Kind::kForLongStmt) {
            for (std::size_t i = 1; i < stmt->children.size(); i++) {
                if (!stmt->children[i]) continue;
                if (stmt->children[i]->kind == ast::Kind::kBlockStmt) {
                    lowerAggregateList(stmt->children[i]->children, tree,
                                       fn_return_type, next_id);
                } else if (stmt->children[i]->kind == ast::Kind::kIfStmt) {
                    // else-if chain: recurse the nested if as a one-stmt list.
                    std::vector<std::unique_ptr<ast::Node>> one;
                    one.push_back(std::move(stmt->children[i]));
                    lowerAggregateList(one, tree, fn_return_type, next_id);
                    stmt->children[i] = std::move(one[0]);
                }
            }
        } else if (k == ast::Kind::kSwitchStmt) {
            for (std::size_t i = 1; i < stmt->children.size(); i++) {
                if (stmt->children[i]
                    && stmt->children[i]->children.size() > 1
                    && stmt->children[i]->children.back()) {
                    lowerAggregateList(stmt->children[i]->children.back()->children,
                                       tree, fn_return_type, next_id);
                }
            }
        }
        auto repl = lowerAggCopyStmt(*stmt, tree, fn_return_type, next_id);
        if (repl.empty()) {
            out.push_back(std::move(stmt));
        } else {
            for (auto& r : repl) out.push_back(std::move(r));
        }
    }
    stmts = std::move(out);
}

// A return type that constructs (a class with a ctor, or an aggregate with such a
// leaf). Mirrors codegen::typeNeedsHook(ctor). Used to find calls whose result an
// inline use can't destroy in place — they are lifted to a temp.
// True when `t` is, or contains, a CLASS value returned by value (sret). Such a
// call result used inline is a TEMPORARY that must be materialized into a named
// `_$cret` slot — both so it is destroyed (when the class has a dtor) AND so its
// ADDRESS can be taken (a method receiver lowers to `^_$cret`). A trivial class (no
// ctor/dtor) is still returned by sret and still needs the slot, so the gate is "is
// a class value", NOT "has a ctor" — a chained call `a().m()` on a by-value class
// return would otherwise hit `^<call>` (addr-of an rvalue) and abort in codegen.
bool returnTypeHasClassValue(widen::TypeRef t) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(t);
    F f = widen::form(s);
    if (f == F::kSlid) return true;
    if (f == F::kArray) { widen::TypeRef e = widen::get(s).elem; return returnTypeHasClassValue(e); }
    if (f == F::kTuple) {
        std::vector<widen::TypeRef> slots = widen::get(s).slots;   // copy: no intern
        for (widen::TypeRef sl : slots) if (returnTypeHasClassValue(sl)) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// CLASS-OPERATOR CHAIN LOWERING — the minimum-temporaries evaluation of `a + b + c`.
//
// classify RESOLVED each class binary and left it in place (kBinaryExpr, class_op_chain,
// four candidate entry ids, children[2] = the result class's default field-init tuple).
// Here the chain becomes an ACCUMULATOR plus a run of op calls. Two decisions live here,
// and BOTH need the chain and its destination in one piece — which is why they are in
// desugar and not in classify:
//
//  WHERE THE ACCUMULATOR LIVES — exactly the declarator funnel's existing question, "is
//  this raw storage being CONSTRUCTED, or a live object being ASSIGNED?":
//    * raw storage of the chain's exact class (a var-decl; a return, via NRVO) -> the
//      DESTINATION IS THE ACCUMULATOR. Zero temporaries.
//    * a LIVE object (an assign / a store through an lvalue) -> a statement-scoped
//      `_$optmp`, MOVED in. A live target can never be the accumulator: making it one means
//      re-running its constructor, and the op= seed would land on its OLD value.
//    * anywhere else (a call argument, a nested operand) -> a lifted `_$optmp`.
//
//  THE LADDER — which operator each operand is applied with:
//    1. a fresh `Class` / `Class()` / `Class(args)` at the head COLLAPSES INTO the
//       accumulator (it is constructed with those args, never materialized separately);
//    2. the first operand of a `+` on a DEFAULT accumulator prefers `op=` (cheaper on an
//       empty object), falling back to `op<OP>=`. any other operator takes `op<OP>=`: op=
//       would drop the operator (`Num - x` is not x). classify enforces this;
//    3. on an accumulator built WITH ARGS, `op<OP>=` ONLY — an op= would discard them;
//    4. a real operand PAIR at the head takes the 2-arg `op<OP>(x, y)` in one call, or
//       decomposes to `acc.op=(x); acc.op<OP>=(y)` when the class has no 2-arg operator;
//    5. every later operand FUSES: `acc.op<OP>=(operand)`;
//    6. a continuation with NO `op<OP>=` cannot fuse (`acc.op+(acc, c)` would read acc
//       while writing it), so it starts a FRESH buffer — today's per-node-temp shape, one
//       temp per un-fusable step. Ping-pong (reusing two buffers) is a later cut.
// ---------------------------------------------------------------------------

// The accumulator a chain builds into: a named local (a destination, or a minted temp).
struct ChainAcc {
    std::string name;
    int id = -1;
};

// `^receiver` — the operator's implicit `_$recv` argument. Mirrors lowerMethodCall: the
// address of a DEREF receiver IS the pointer it derefs (an addr-of of a deref is not a
// codegen lvalue), so pass that through; anything else takes its address.
std::unique_ptr<ast::Node> makeRecvAddr(std::unique_ptr<ast::Node> recv, widen::TypeRef C,
                                        int file, int tok) {
    if (recv->kind == ast::Kind::kDerefExpr && !recv->children.empty()
        && recv->children[0])
        return std::move(recv->children[0]);
    auto a = std::make_unique<ast::Node>();
    a->kind = ast::Kind::kAddrOfExpr;
    a->inferred_type = widen::internPointer(widen::strip(C));
    a->file_id = file;
    a->tok = tok;
    a->children.push_back(std::move(recv));
    return a;
}

// `receiver.<op>(args...)` as a LOWERED call — the same symbol / receiver-address shape
// lowerMethodCall emits, built straight from the entry id classify resolved. EVERY operator
// a chain runs (the seed, the fuse, the 2-arg head, and the MOVE into a live target) is
// emitted through this one helper, so none of them can reach codegen as a bare transfer
// node that a per-shape gate might blit instead of dispatching.
std::unique_ptr<ast::Node> makeOpCall(int eid, std::unique_ptr<ast::Node> recv,
                                      widen::TypeRef C,
                                      std::vector<std::unique_ptr<ast::Node>> args,
                                      int file, int tok) {
    parse::Tree const& tree = *g_in;
    parse::Entry const& en = tree.entries[eid];
    // classify stamps every operator a chain COULD call; which one runs is decided here,
    // so here is where running a deleted one is known.
    if (en.is_deleted) parse::reportDeletedUse(tree, eid, C, "", file, tok, *g_diag);
    // The symbol is minted from the operator's DEFINING class (an inherited operator names
    // the base's symbol), exactly as lowerMethodCall does. A same-type op= / op<-- / op<-->
    // mangles to the class's canonical @__$copy / @__$move / @__$swap — so a chain's move
    // calls precisely the function every other move site calls.
    widen::TypeRef defCls = widen::strip(C);
    int cid = parse::classEntryForFrame(tree, en.owner_ns_frame);
    if (cid >= 0) defCls = widen::strip(tree.entries[cid].slids_type);

    auto call = std::make_unique<ast::Node>();
    call->kind = ast::Kind::kCallExpr;
    call->name = methodSymbol(tree, defCls, en.name, eid);
    call->return_type = en.slids_type;
    call->inferred_type = en.slids_type;
    call->param_types = en.param_types;
    call->file_id = file;
    call->tok = tok;
    call->name_tok = tok;

    call->children.push_back(makeRecvAddr(std::move(recv), C, file, tok));
    for (auto& a : args) call->children.push_back(std::move(a));

    if (en.is_virtual) {
        auto it = g_entry_slot.find(eid);
        if (it != g_entry_slot.end()) call->vtable_slot = it->second + 1;   // dtor at 0
    }
    return call;
}

// The accumulator as a receiver.
std::unique_ptr<ast::Node> makeAccOpCall(int eid, ChainAcc const& acc, widen::TypeRef C,
                                         std::vector<std::unique_ptr<ast::Node>> args,
                                         int file, int tok) {
    return makeOpCall(eid, mintIdent(acc.name, acc.id, C, file, tok), C, std::move(args),
                      file, tok);
}

// `Class name = <init tuple>;` — the accumulator's construction. Goes through codegen's
// ordinary kVarDeclStmt field-init + ctor-hook + dtor-registration path, so an accumulator
// is born and destroyed exactly like any other class local.
std::unique_ptr<ast::Node> makeAccDecl(ChainAcc const& acc, widen::TypeRef C,
                                       std::unique_ptr<ast::Node> init, int file, int tok) {
    auto d = std::make_unique<ast::Node>();
    d->kind = ast::Kind::kVarDeclStmt;
    d->name = acc.name;
    d->resolved_entry_id = acc.id;
    d->return_type = C;
    d->file_id = file;
    d->tok = tok;
    d->name_tok = tok;
    d->children.push_back(std::move(init));
    return d;
}

// The chain's spine, innermost (the head) FIRST. A chain node's lhs is another chain node
// of the same class exactly when the source wrote `a + b + c` — left-associative, so the
// spine is the left edge. Walking it is not the deleted flattenLeftChain: nothing here
// consults a destination, and nothing re-associates. The order of application is the
// source's order, unchanged.
//
// A UNARY chain node ENDS the spine: it is a producer, so it can only ever be the HEAD
// (`-a + b` -> the unary writes the accumulator, then `+ b` fuses onto it). The walk does
// NOT continue into its operand — `-(a + b)` must not put the inner chain on this spine,
// because applying the unary to the accumulator afterwards would be `acc.op-(acc)`: reading
// the accumulator while writing it, the same self-alias the un-fusable rule 6 refuses. The
// operand is an ordinary nested rvalue, lowered into its own temp by liftSretCallExprs.
void collectChainSpine(ast::Node* n, std::vector<ast::Node*>& spine) {
    while (true) {
        spine.push_back(n);
        if (n->kind == ast::Kind::kUnaryExpr) break;
        ast::Node* l = n->children.empty() ? nullptr : n->children[0].get();
        if (l && l->class_op_chain
            && widen::deepStrip(l->inferred_type) == widen::deepStrip(n->inferred_type))
            n = l;
        else
            break;
    }
    std::reverse(spine.begin(), spine.end());
}

// Lower `chain` into an accumulator + op calls. Statements are emitted into `pre` until the
// ELIDED accumulator is created, and into `post` after — so a caller with a destination
// statement (a var-decl) can place [pre..., THE DECL, post...] and keep the decl in the
// middle where its own initializer belongs.
//
// `elide` names a destination the FINAL accumulator may occupy; pass an empty name to force
// a fresh temp (then `post` stays empty and `elide_init` is untouched). On an elide, the
// destination's construction VALUE is written to *elide_init — the caller installs it as
// the destination's initializer.
ChainAcc lowerOpChain(std::unique_ptr<ast::Node> chain, int& next_id,
                      ChainAcc const& elide, std::unique_ptr<ast::Node>* elide_init,
                      std::vector<std::unique_ptr<ast::Node>>& pre,
                      std::vector<std::unique_ptr<ast::Node>>& post) {
    std::vector<ast::Node*> spine;
    collectChainSpine(chain.get(), spine);
    widen::TypeRef C = chain->inferred_type;
    int file = chain->file_id, tok = chain->tok;

    // How many accumulators does this chain need? One to start, plus one for every
    // continuation that cannot fuse (rule 6). Only the LAST one may be the destination.
    int total = 1;
    for (std::size_t i = 1; i < spine.size(); i++)
        if (spine[i]->op_aug_eid < 0) total++;

    int made = 0;
    ChainAcc acc;
    std::vector<std::unique_ptr<ast::Node>>* cur = &pre;
    auto newAcc = [&](std::unique_ptr<ast::Node> init) {
        made++;
        if (made == total && !elide.name.empty()) {
            acc = elide;                       // the destination IS the accumulator
            *elide_init = std::move(init);     // ...and this is its initializer
            cur = &post;                       // everything after it follows the decl
        } else {
            acc.name = "_$optmp";
            acc.id = next_id++;
            cur->push_back(makeAccDecl(acc, C, std::move(init), file, tok));
        }
    };
    auto emit = [&](std::unique_ptr<ast::Node> call) { cur->push_back(std::move(call)); };
    auto args1 = [](std::unique_ptr<ast::Node> a) {
        std::vector<std::unique_ptr<ast::Node>> v;
        v.push_back(std::move(a));
        return v;
    };

    // ---- the HEAD ----
    ast::Node* n0 = spine[0];
    if (n0->kind == ast::Kind::kUnaryExpr) {
        // Rule 1', the UNARY head: an arity-1 unary WRITES THE WHOLE accumulator
        // (`acc.op-(a)`), so it collapses into it exactly as a head construction does —
        // there is no seed, and nothing to fuse it with. children are [operand, field tuple].
        std::unique_ptr<ast::Node> operand = std::move(n0->children[0]);
        newAcc(std::move(n0->children[1]));
        emit(makeAccOpCall(n0->op_un_eid, acc, C, args1(std::move(operand)), file, tok));
    } else {
        std::unique_ptr<ast::Node> head = std::move(n0->children[0]);
        std::unique_ptr<ast::Node> rhs0 = std::move(n0->children[1]);
        // The ROLE is classify's, stamped on the node — NOT re-derived from the head's shape.
        // A construction head is USUALLY the accumulator, but classify DECLINES that collapse
        // when the class has no op<OP>= to advance it with, and the construction is then an
        // ordinary rvalue operand of the 2-arg op<OP>. Re-deriving the role here would collapse
        // it anyway and reach for an op_aug_eid of -1.
        bool collapsed = n0->op_collapse_head;
        if (collapsed) {
            // Rule 1: the construction never exists as an operand — it IS the accumulator.
            // Rules 2/3: seed with op= only on a DEFAULT (empty) accumulator; a head built
            // with arguments must fuse, or op= would throw those arguments away.
            assert(!head->children.empty() && head->children[0]
                && "a construction lost its field-init tuple");
            newAcc(std::move(head->children[0]));
            int seed = (head->ctor_no_args && n0->op_eq_rhs_eid >= 0)
                           ? n0->op_eq_rhs_eid : n0->op_aug_eid;
            emit(makeAccOpCall(seed, acc, C, args1(std::move(rhs0)), file, tok));
        } else if (n0->op_bin_eid >= 0) {
            // Rule 4: the head pair in one 2-arg call.
            newAcc(std::move(n0->children[2]));
            std::vector<std::unique_ptr<ast::Node>> two;
            two.push_back(std::move(head));
            two.push_back(std::move(rhs0));
            emit(makeAccOpCall(n0->op_bin_eid, acc, C, std::move(two), file, tok));
        } else {
            // Rule 4, decomposed: no 2-arg operator, so seed then fuse.
            newAcc(std::move(n0->children[2]));
            emit(makeAccOpCall(n0->op_eq_lhs_eid, acc, C, args1(std::move(head)),
                               file, tok));
            emit(makeAccOpCall(n0->op_aug_eid, acc, C, args1(std::move(rhs0)), file, tok));
        }
    }

    // ---- every LATER operand ----
    for (std::size_t i = 1; i < spine.size(); i++) {
        ast::Node* n = spine[i];
        std::unique_ptr<ast::Node> rhs = std::move(n->children[1]);
        if (n->op_aug_eid >= 0) {
            emit(makeAccOpCall(n->op_aug_eid, acc, C, args1(std::move(rhs)), file, tok));
        } else {
            // Rule 6: no fuse available — the running value becomes an operand of a FRESH
            // buffer. `acc.op+(acc, rhs)` would read the accumulator while writing it.
            auto prev = mintIdent(acc.name, acc.id, C, file, tok);
            newAcc(std::move(n->children[2]));
            std::vector<std::unique_ptr<ast::Node>> two;
            two.push_back(std::move(prev));
            two.push_back(std::move(rhs));
            emit(makeAccOpCall(n->op_bin_eid, acc, C, std::move(two), file, tok));
        }
    }
    return acc;
}

// Lift hook-returning calls within `node` into `pre` temp decls, INSIDE-OUT (an
// inner call lifts before its enclosing call, preserving evaluation order), each
// replaced by an ident reading the temp. `root_intercepted` means `node` itself
// sits at a position codegen already handles (the rhs of a decl/assign/return,
// which constructs in place) — don't lift node itself, only its arg subtrees. The
// minted `_$cret` decl is a class/aggregate init from a call, so codegen's
// kVarDeclStmt sret intercept constructs it and registers it for destruction at the
// enclosing scope; `take(mk())` becomes `Class _$cret = mk(); take(_$cret)`.
void liftSretCallExprs(std::unique_ptr<ast::Node>& node,
                       std::vector<std::unique_ptr<ast::Node>>& pre,
                       int& next_id, bool root_intercepted) {
    if (!node) return;
    // A stamped class-operator CHAIN in an INLINE position — a call argument, a nested
    // operand, a condition — has no destination to build into, so it gets a `_$optmp`
    // accumulator hoisted into `pre` and becomes a read of it. The statement shapes that DO
    // own a destination (a decl / a return / a live assign) were already peeled off by
    // expandOpChainStmt, so a chain reaching here is genuinely an operand. `pre` is
    // statement-scoped by the caller (a seq for a scalar rhs, a block for a discarded call),
    // so the accumulator dies at the semicolon. This arm precedes the `&&` / `||` one below:
    // a CLASS `a && b` is an ordinary method call, with no short-circuit to preserve.
    if (node->class_op_chain) {
        widen::TypeRef C = node->inferred_type;
        int file = node->file_id, tok = node->tok;
        std::vector<std::unique_ptr<ast::Node>> chain_stmts, post;
        ChainAcc acc = lowerOpChain(std::move(node), next_id, ChainAcc{}, nullptr,
                                    chain_stmts, post);
        // The accumulator's decl and op calls can carry nested rvalues of their own (a
        // construction operand, a call, another chain) — lift those AHEAD of the statement
        // that consumes them, so `pre` stays in evaluation order.
        for (auto& s : chain_stmts) {
            bool decl = s->kind == ast::Kind::kVarDeclStmt;
            for (std::size_t i = decl ? 0 : 1; i < s->children.size(); i++)
                liftSretCallExprs(s->children[i], pre, next_id,
                                  /*root_intercepted=*/decl);
            pre.push_back(std::move(s));
        }
        node = mintIdent(acc.name, acc.id, C, file, tok);
        return;
    }
    // A short-circuit `&&` / `||` evaluates its RHS conditionally. A construction in
    // the RHS must be lifted into the RHS's OWN sub-seq (done by lowerInPhrase's
    // && / || arm via lowerPhraseSlot), NOT hoisted into this (unconditional) phrase's
    // pre — else its ctor/dtor would run even when the short-circuit skips it. Descend
    // only into the LHS here (it runs unconditionally); leave the RHS for that path.
    // The `&&` / `||` node itself is bool, never ctor-returning, so there is nothing
    // to lift at this node.
    if (node->kind == ast::Kind::kBinaryExpr
        && (node->text == "&&" || node->text == "||")) {
        liftSretCallExprs(node->children[0], pre, next_id, false);
        return;
    }
    // A class conversion `(Class = src)` is an rvalue built into a `_$cret` temp — the
    // class analog of a construction lift. Hoist its two children (the default-construct
    // `_$cret` decl and the FILL statement — a `_$cret.op=(src)` op= call, or a
    // `_$cret = src` whole-value copy-assign when the same-class source has no user op=)
    // into `pre`, and replace the node with a read of `_$cret`. ALWAYS lifted
    // (root_intercepted is ignored): codegen has no build-in-place path for a conversion.
    // Recurse into the fill statement first, so a nested class rvalue source lifts ahead
    // of this temp.
    if (node->kind == ast::Kind::kConvertExpr && node->class_conversion) {
        assert(node->children.size() == 2
            && "class_conversion node must carry [construct decl, fill stmt]");
        widen::TypeRef T = node->return_type;
        int cid = node->resolved_entry_id;
        int file = node->file_id, tok = node->tok;
        auto decl = std::move(node->children[0]);
        auto fill = std::move(node->children[1]);   // op= call OR copy-assign — a
        liftSretCallExprs(fill, pre, next_id, false);   // discarded statement (emitStmt
        pre.push_back(std::move(decl));                 // drops any result register)
        pre.push_back(std::move(fill));
        node = mintIdent("_$cret", cid, T, file, tok);
        return;
    }
    // An aggregate conversion whose source was side-effecting: children = [spill decl
    // `_$cinit = source`, the per-slot tuple that indexes `_$cinit`]. Hoist the spill
    // FIRST (it must run before the tuple reads it), then lift any class-conversion slots
    // out of the tuple (they reference the now-hoisted `_$cinit`), and become the tuple.
    if (node->kind == ast::Kind::kConvertExpr && node->agg_conv_spill) {
        assert(node->children.size() == 2
            && "agg_conv_spill node must carry [spill decl, per-slot tuple]");
        auto decl = std::move(node->children[0]);
        auto tuple = std::move(node->children[1]);
        // The spilled source may carry spills of its own (a decayed computed array
        // whose explode spilled an operand) — they run first.
        for (auto& ch : decl->children)
            liftSretCallExprs(ch, pre, next_id, /*root_intercepted=*/true);
        pre.push_back(std::move(decl));
        liftSretCallExprs(tuple, pre, next_id, false);
        node = std::move(tuple);
        return;
    }
    // A TUPLE LITERAL in an INTERCEPTED position is DISTRIBUTED, slot by slot, into
    // storage the statement already owns (a decl's alloca, a return's sret slot, an
    // enclosing construction's field). A CONSTRUCTION element is therefore built
    // DIRECTLY into its slot — unwrap it to its per-field tuple (the same unwrap
    // liftSretCallList does for a root construction) and keep intercepting downward, so a
    // nested tuple of constructions never mints a temp: `((C(1), C(2)), C(3))` costs THREE
    // constructions, not three temps plus three copies. Interception passes only to the
    // elements that OWN a slot this way (a nested literal, a construction); any other
    // element — a call, a chain, an operand — is an ordinary rvalue and still lifts.
    if (root_intercepted && node->kind == ast::Kind::kTupleExpr) {
        for (auto& ch : node->children) {
            if (!ch) continue;
            bool builds_in_slot = ch->kind == ast::Kind::kTupleExpr
                || ch->is_construction;
            if (ch->is_construction) {
                assert(!ch->children.empty() && "construction lost its tuple");
                ch = std::move(ch->children[0]);   // its per-field tuple
            }
            liftSretCallExprs(ch, pre, next_id, builds_in_slot);
        }
        return;
    }
    for (auto& ch : node->children)
        liftSretCallExprs(ch, pre, next_id, false);
    // A `Class(args)` construction used inline (e.g. a method receiver) is a
    // TEMPORARY — lift it into a synthetic decl exactly like a hook-returning call,
    // but seed the decl from the construction TUPLE (node->children[0], typed as the
    // class), so the kVarDeclStmt field-inits + runs the ctor. The block-wrap in
    // liftSretCallList then makes the temp's dtor fire at STATEMENT end.
    bool is_class_call = node->kind == ast::Kind::kCallExpr
        && returnTypeHasClassValue(node->return_type);
    bool is_construction = node->is_construction;
    if (!root_intercepted && (is_class_call || is_construction)) {
        int file = node->file_id, tok = node->tok;
        widen::TypeRef T = node->return_type;
        int id = next_id++;
        auto decl = std::make_unique<ast::Node>();
        decl->kind = ast::Kind::kVarDeclStmt;
        decl->name = "_$cret";
        decl->resolved_entry_id = id;
        decl->return_type = T;
        decl->file_id = file;
        decl->tok = tok;
        decl->name_tok = tok;
        if (is_construction) {
            // The construction's per-field tuple init (not the call node itself).
            assert(!node->children.empty() && "construction lost its tuple");
            decl->children.push_back(std::move(node->children[0]));
        } else {
            decl->children.push_back(std::move(node));
        }
        pre.push_back(std::move(decl));
        node = mintIdent("_$cret", id, T, file, tok);
    }
}

// Peel a class-operator chain off a statement that OWNS a destination for it, so the
// accumulator can BE that destination (or, for a live one, a statement-scoped temp moved
// in). `out` receives the resulting statement(s). A statement with no chain as its DIRECT
// source passes through untouched — a chain nested deeper inside it has no destination to
// elide into and is handled by liftSretCallExprs.
void expandOpChainStmt(std::unique_ptr<ast::Node> stmt, int& next_id,
                       widen::TypeRef fn_ret,
                       std::vector<std::unique_ptr<ast::Node>>& out) {
    ast::Kind k = stmt->kind;
    int file = stmt->file_id, tok = stmt->tok;

    // A DECLARATION of the chain's exact class: the declared local IS the accumulator, and
    // the chain's construction value becomes its initializer. ZERO temporaries. No aliasing
    // guard is needed — a variable cannot appear in its own initializer (`Acc c = c + 1;`
    // is already "Use of uninitialized variable"), so a chain can never read the storage it
    // is building into. The exact-type check is the only guard: a chain of a DIFFERENT class
    // is a conversion, and classify already routed it through the binding funnel.
    if (k == ast::Kind::kVarDeclStmt && !stmt->children.empty() && stmt->children[0]
        && stmt->children[0]->class_op_chain && stmt->resolved_entry_id >= 0
        && widen::deepStrip(stmt->children[0]->inferred_type)
               == widen::deepStrip(stmt->return_type)) {
        std::vector<std::unique_ptr<ast::Node>> pre, post;
        std::unique_ptr<ast::Node> init;
        ChainAcc dest{stmt->name, stmt->resolved_entry_id};
        lowerOpChain(std::move(stmt->children[0]), next_id, dest, &init, pre, post);
        stmt->children[0] = std::move(init);
        // The DECLARATION goes first, then everything else in a BLOCK — so the declared
        // variable outlives the block while any intermediate BUFFER inside it (a chain that
        // cannot fuse needs one per un-fusable operand) dies at the block's end, which IS
        // the semicolon. Emitting the buffers as plain siblings ahead of the decl instead
        // would give them enclosing-scope lifetime, and they cannot be wrapped WITH the decl
        // — that would scope the declared variable to the block too.
        //
        // Putting the decl first is safe precisely when there ARE buffers: the accumulator
        // the destination becomes is the LAST one, created at a continuation, so its
        // initializer is the class's default field tuple — no operands, nothing to sequence
        // after the buffers. (A head construction with side-effecting ctor args only ever
        // collapses into the FIRST accumulator, and when it does, there are no buffers.)
        out.push_back(std::move(stmt));
        if (pre.empty()) {
            for (auto& s : post) out.push_back(std::move(s));
            return;
        }
        auto block = std::make_unique<ast::Node>();
        block->kind = ast::Kind::kBlockStmt;
        block->file_id = file;
        block->tok = tok;
        for (auto& s : pre) block->children.push_back(std::move(s));
        for (auto& s : post) block->children.push_back(std::move(s));
        out.push_back(std::move(block));
        return;
    }

    // A RETURN of the chain's exact class: build into a local and return that local.
    // analyzeNrvo then aliases it to the sret slot — so the CALLER's storage is the
    // accumulator and no temporary exists at all.
    if (k == ast::Kind::kReturnStmt && !stmt->children.empty() && stmt->children[0]
        && stmt->children[0]->class_op_chain
        && widen::deepStrip(stmt->children[0]->inferred_type)
               == widen::deepStrip(fn_ret)) {
        std::vector<std::unique_ptr<ast::Node>> pre, post;
        ChainAcc acc = lowerOpChain(std::move(stmt->children[0]), next_id, ChainAcc{},
                                    nullptr, pre, post);
        for (auto& s : pre) out.push_back(std::move(s));
        stmt->children[0] = mintIdent(acc.name, acc.id, fn_ret, file, tok);
        out.push_back(std::move(stmt));
        return;
    }

    // A LIVE target — an assign to a variable, or a store through an lvalue. The target can
    // never be the accumulator: making it one means re-running its constructor, and the op=
    // seed would land on its OLD value (`s = String + a` would accumulate onto s). So build
    // into a temp and MOVE it in. The whole thing is wrapped in a block, whose scope end IS
    // the statement end — so the temp's destructor runs at the semicolon.
    //
    // The move is emitted as a CALL to the class's move operator (classify resolved it into
    // op_move_eid), NOT as a bare move node. A move node would be lowered by codegen's fill
    // funnel, and a transfer synthesized HERE never passed through classify's operator
    // dispatch — so naming the operator is the only way to guarantee it runs. A whole-class
    // transfer must ALWAYS run the class's move function.
    bool assign = k == ast::Kind::kAssignStmt;
    bool store  = k == ast::Kind::kStoreStmt;
    std::size_t ri = store ? 1 : 0;
    if ((assign || store) && g_in && ri < stmt->children.size() && stmt->children[ri]
        && stmt->children[ri]->class_op_chain) {
        // The target's type. An assign names a real symbol-table entry (a chain only ever
        // comes from classify, so the target is a source variable, never a desugar-minted
        // local whose id has no entry); a store carries its lvalue as children[0].
        widen::TypeRef T = widen::kNoType;
        if (assign && stmt->resolved_entry_id >= 0
            && stmt->resolved_entry_id < static_cast<int>(g_in->entries.size()))
            T = parse::entryType(*g_in, stmt->resolved_entry_id);
        else if (store && !stmt->children.empty() && stmt->children[0])
            T = stmt->children[0]->inferred_type;
        if (T != widen::kNoType
            && widen::deepStrip(stmt->children[ri]->inferred_type)
                   == widen::deepStrip(T)) {
            int move_eid = stmt->children[ri]->op_move_eid;
            // Every class has a move operator — the user's op<--(Self^) or resolve's
            // synthesized default — so classify always resolves one.
            assert(move_eid >= 0 && "a class chain with no move operator");
            std::vector<std::unique_ptr<ast::Node>> pre, post;
            ChainAcc acc = lowerOpChain(std::move(stmt->children[ri]), next_id,
                                        ChainAcc{}, nullptr, pre, post);
            auto block = std::make_unique<ast::Node>();
            block->kind = ast::Kind::kBlockStmt;
            block->file_id = file;
            block->tok = tok;
            for (auto& s : pre) block->children.push_back(std::move(s));
            std::vector<std::unique_ptr<ast::Node>> src;
            src.push_back(mintIdent(acc.name, acc.id, T, file, tok));
            auto dest = store
                ? std::move(stmt->children[0])
                : mintIdent(stmt->name, stmt->resolved_entry_id, T, file, tok);
            block->children.push_back(
                makeOpCall(move_eid, std::move(dest), T, std::move(src), file, tok));
            out.push_back(std::move(block));
            return;
        }
    }
    out.push_back(std::move(stmt));
}

// Walk a statement list, lifting hook-returning calls out of inline (expression)
// positions into preceding temp decls. Mirrors lowerAggregateList's structural
// descent into compound statements. A call at a codegen-handled root (decl/assign/
// return rhs, or a discarded call statement) is left in place — only NESTED calls
// (e.g. a call as another call's argument) are lifted. Loop / if conditions and
// store/move/swap operands are NOT lifted (a hook call there still errors at
// codegen, pending a later increment).
//
// Each statement is first EXPANDED (expandOpChainStmt) — a class-operator chain with a
// destination becomes an accumulator plus its op calls — and every statement that comes
// back then runs the normal lift, so the generated op calls get their own nested rvalues
// lifted exactly like hand-written ones.
void liftSretCallList(std::vector<std::unique_ptr<ast::Node>>& stmts, int& next_id,
                      widen::TypeRef fn_ret) {
    std::vector<std::unique_ptr<ast::Node>> out;
    std::vector<std::unique_ptr<ast::Node>> expanded;
    for (auto& stmt0 : stmts) {
        if (!stmt0) { out.push_back(nullptr); continue; }
        expanded.clear();
        expandOpChainStmt(std::move(stmt0), next_id, fn_ret, expanded);
        for (auto& stmt : expanded) {
        ast::Kind k = stmt->kind;
        if (k == ast::Kind::kBlockStmt) {
            liftSretCallList(stmt->children, next_id, fn_ret);
        } else if (k == ast::Kind::kIfStmt || k == ast::Kind::kWhileStmt
                || k == ast::Kind::kDoWhileStmt || k == ast::Kind::kForLongStmt) {
            for (std::size_t i = 1; i < stmt->children.size(); i++) {
                if (!stmt->children[i]) continue;
                if (stmt->children[i]->kind == ast::Kind::kBlockStmt) {
                    liftSretCallList(stmt->children[i]->children, next_id, fn_ret);
                } else if (stmt->children[i]->kind == ast::Kind::kIfStmt) {
                    std::vector<std::unique_ptr<ast::Node>> one;
                    one.push_back(std::move(stmt->children[i]));
                    liftSretCallList(one, next_id, fn_ret);
                    stmt->children[i] = std::move(one[0]);
                }
            }
        } else if (k == ast::Kind::kSwitchStmt) {
            for (std::size_t i = 1; i < stmt->children.size(); i++) {
                if (stmt->children[i]
                    && stmt->children[i]->children.size() > 1
                    && stmt->children[i]->children.back()) {
                    liftSretCallList(stmt->children[i]->children.back()->children,
                                     next_id, fn_ret);
                }
            }
        }
        std::vector<std::unique_ptr<ast::Node>> pre;
        // A lifted temp inside a kCallStmt / kExprStmt is a STATEMENT-scoped
        // temporary (a `Class(args)` construction receiver, or a hook-returning
        // method receiver) — it must be destroyed at the SEMICOLON, so its decls
        // are wrapped with the statement in a synthetic block whose scope end IS
        // the statement end. A VarDecl/Assign/Return rhs only lifts NESTED arg
        // temps; those keep their established enclosing-scope lifetime (no wrap).
        bool stmt_scoped = false;
        // A NESTED arg temp lifted from a VarDecl/Assign/Return rhs is STATEMENT-
        // scoped: its dtor must run at the end of THIS statement, not at the end of
        // the enclosing block. The rhs is wrapped in a kSeqExpr {pre... value} (see
        // below) so codegen constructs the temps, evaluates the rhs, then destroys
        // them (the seq's phrase-exit teardown), while the target — built by the
        // statement from the seq's VALUE — keeps its own enclosing lifetime.
        bool wrap_rhs_seq = false;
        if (k == ast::Kind::kVarDeclStmt || k == ast::Kind::kAssignStmt
            || k == ast::Kind::kReturnStmt) {
            // A `Class(args)` construction as the DIRECT rhs of a DECLARATION or a
            // RETURN builds in place: unwrap it to its per-field construction tuple
            // (children[0]) so the existing kVarDeclStmt field-init / return sret-
            // fallback path constructs it into the slot (store + emitConstructHooks) —
            // no temp, no extra ctor. (`Class x = Class(...)`, `return Class(x)`.)
            // A re-ASSIGNMENT (`w = Class(...)`, w already constructed) has no fresh
            // slot to build into: unwrapping would store the fields WITHOUT running
            // the ctor (silently dropping it). Leave the construction in place so it
            // reaches codegen's value-position guard and errors cleanly — class
            // re-assignment from a construction is not supported (declare a new
            // variable instead).
            if (k != ast::Kind::kAssignStmt
                && !stmt->children.empty() && stmt->children[0]
                && stmt->children[0]->is_construction) {
                assert(!stmt->children[0]->children.empty()
                    && "construction rhs lost its tuple");
                stmt->children[0] = std::move(stmt->children[0]->children[0]);
            }
            // The direct rhs call is constructed in place by codegen — leave it
            // (root_intercepted), but lift any NESTED call in its args.
            //
            // A tuple LITERAL rhs is DISTRIBUTED slot by slot into the target's storage, so
            // interception would build its constructions directly in those slots. Only a
            // DECL / RETURN owns that storage RAW. A live ASSIGN target is ALREADY an object:
            // its slots must be transferred INTO — each element through the class's op= —
            // never built over. So a live target's literal keeps lifting its constructions to
            // temps, and each temp is then copied in by the operator.
            bool owns_storage = true;
            if (k == ast::Kind::kAssignStmt && !stmt->children.empty()
                && stmt->children[0]
                && stmt->children[0]->kind == ast::Kind::kTupleExpr) {
                owns_storage = false;
            }
            if (!stmt->children.empty())
                liftSretCallExprs(stmt->children[0], pre, next_id,
                                  /*root_intercepted=*/owns_storage);
            // Wrap whenever anything was lifted — the rhs VALUE's form does not matter.
            // It used to: a CLASS-valued rhs was left UNWRAPPED because it is built IN
            // PLACE by the statement's sret fast paths, and those matched on the RAW call
            // node — a seq around it would hide the call and force an extra copy. The cost
            // was that its arg temps fell back to ENCLOSING-scope lifetime (evaluate.sl
            // case 7). Codegen now OPENS the seq at those three statements (openRhsSeq):
            // it emits the temps, hands the sret path the seq's VALUE child, and destroys
            // the temps after — so in-place construction and statement-scoped temps hold
            // at once, and this form test is gone.
            wrap_rhs_seq = !pre.empty() && !stmt->children.empty() && stmt->children[0];
        } else if (k == ast::Kind::kCallStmt || k == ast::Kind::kCallExpr) {
            // The statement IS a (discarded) call codegen handles; lift its args
            // (incl. a lowered method call's receiver = AddrOf(temp)). A discarded
            // method-call EXPRESSION statement is a kCallExpr (lowerMethodCall emits
            // a value call); its construction/rvalue receiver lifts the same way.
            for (auto& arg : stmt->children)
                liftSretCallExprs(arg, pre, next_id, false);
            stmt_scoped = true;
        } else if (k == ast::Kind::kExprStmt) {
            if (!stmt->children.empty())
                liftSretCallExprs(stmt->children[0], pre, next_id, false);
            stmt_scoped = true;
        } else if (k == ast::Kind::kStoreStmt || k == ast::Kind::kMoveStmt) {
            // A store/move SOURCE is otherwise left in place (a hook call there still errors
            // at codegen — see this function's header). The one exception is an AGGREGATE
            // CONVERSION source that had to spill: `agg_conv_spill` carries [spill decl,
            // per-slot tuple], which codegen cannot emit inline (it asserts on the 2-child
            // kConvertExpr). Hoist that spill here — exactly as the decl / assign / return rhs
            // does — so the transfer sees the ordinary tuple and the `_$cinit` temp is
            // evaluated ONCE. Only a SOURCE is ever a conversion (a target is an lvalue), so
            // scanning the children reaches it without depending on the source index.
            for (auto& ch : stmt->children) {
                if (ch && ch->kind == ast::Kind::kConvertExpr && ch->agg_conv_spill) {
                    liftSretCallExprs(ch, pre, next_id, false);
                    stmt_scoped = true;   // scope `_$cinit` to this statement
                }
            }
        }
        // A CONDITION's construction temp is NOT hoisted here — it must be scoped to
        // the condition's EVALUATION (rebuilt per loop iteration), so it is lifted
        // into the condition seq by lowerPhraseSlot (the PPID phrase path) instead.
        if (wrap_rhs_seq && !pre.empty()) {
            // Fold the lifted temps into a kSeqExpr wrapping the scalar rhs: the temps
            // (pre) construct first, then the value child, whose result the statement
            // consumes. codegen's kSeqExpr destroys the class temps after the value —
            // so they die at the phrase end, and the target outlives them.
            auto seq = std::make_unique<ast::Node>();
            seq->kind = ast::Kind::kSeqExpr;
            seq->inferred_type = stmt->children[0]->inferred_type;
            seq->file_id = stmt->children[0]->file_id;
            seq->tok = stmt->children[0]->tok;
            seq->value_index = static_cast<int>(pre.size());
            for (auto& d : pre) seq->children.push_back(std::move(d));
            seq->children.push_back(std::move(stmt->children[0]));
            stmt->children[0] = std::move(seq);
            pre.clear();
        }
        if (stmt_scoped && !pre.empty()) {
            auto block = std::make_unique<ast::Node>();
            block->kind = ast::Kind::kBlockStmt;
            block->file_id = stmt->file_id;
            block->tok = stmt->tok;
            for (auto& d : pre) block->children.push_back(std::move(d));
            block->children.push_back(std::move(stmt));
            out.push_back(std::move(block));
        } else {
            for (auto& d : pre) out.push_back(std::move(d));
            out.push_back(std::move(stmt));
        }
        }   // expanded
    }
    stmts = std::move(out);
}

// Collect kReturnStmt nodes in a body, NOT descending into nested function defs
// (they own their own sret slot / returns).
void collectReturns(ast::Node& n, std::vector<ast::Node*>& out) {
    if (n.kind == ast::Kind::kFunctionDef || n.kind == ast::Kind::kFunctionDecl) return;
    if (n.kind == ast::Kind::kReturnStmt) out.push_back(&n);
    for (auto& ch : n.children) if (ch) collectReturns(*ch, out);
}

// Find the kVarDeclStmt declaring local `id` in a body (skip nested fns).
ast::Node* findLocalDecl(ast::Node& n, int id) {
    if (n.kind == ast::Kind::kFunctionDef || n.kind == ast::Kind::kFunctionDecl)
        return nullptr;
    if (n.kind == ast::Kind::kVarDeclStmt && n.resolved_entry_id == id) return &n;
    for (auto& ch : n.children)
        if (ch) { if (ast::Node* d = findLocalDecl(*ch, id)) return d; }
    return nullptr;
}

bool nrvoContains(std::vector<int> const& v, int x) {
    for (int e : v) if (e == x) return true;
    return false;
}

// A `return X` whose X is one of the candidate returned-locals.
bool isNrvoLocalReturn(ast::Node const& r, std::vector<int> const& candidates,
                       int& out_id) {
    if (r.children.empty() || !r.children[0]) return false;
    ast::Node const& rv = *r.children[0];
    if (rv.kind != ast::Kind::kIdentExpr) return false;
    if (!nrvoContains(candidates, rv.resolved_entry_id)) return false;
    out_id = rv.resolved_entry_id;
    return true;
}

// Scope walk computing NRVO INELIGIBILITY. `live` = candidate returned-locals
// currently in scope (popped at each block's end). A candidate is ineligible if it
// can't safely share the single %sret.in slot — i.e. its lifetime overlaps another
// returned-local's (caught at a decl while the other is live), or it is live at a
// SLOT-WRITING return (an rvalue / call / param / non-exact return that writes
// %sret.in directly, which would clobber it). Checking DECL-point liveness (not just
// return points) is what makes good() eligible and both bad() shapes ineligible.
void nrvoOverlapWalk(std::vector<std::unique_ptr<ast::Node>>& stmts,
                     std::vector<int> const& candidates,
                     std::vector<int>& live, std::vector<int>& ineligible) {
    auto mark = [&](int id) {
        if (!nrvoContains(ineligible, id)) ineligible.push_back(id);
    };
    std::vector<int> declared_here;
    for (auto& s : stmts) {
        if (!s) continue;
        ast::Kind k = s->kind;
        if (k == ast::Kind::kVarDeclStmt
            && nrvoContains(candidates, s->resolved_entry_id)) {
            int L = s->resolved_entry_id;
            for (int m : live) { mark(L); mark(m); }   // L coexists with every live M
            live.push_back(L);
            declared_here.push_back(L);
        } else if (k == ast::Kind::kReturnStmt) {
            int id;
            if (!isNrvoLocalReturn(*s, candidates, id))     // slot-writing return
                for (int m : live) mark(m);
        } else if (k == ast::Kind::kBlockStmt) {
            nrvoOverlapWalk(s->children, candidates, live, ineligible);
        } else if (k == ast::Kind::kIfStmt || k == ast::Kind::kWhileStmt
                || k == ast::Kind::kDoWhileStmt || k == ast::Kind::kForLongStmt) {
            for (std::size_t i = 1; i < s->children.size(); i++) {
                if (!s->children[i]) continue;
                if (s->children[i]->kind == ast::Kind::kBlockStmt) {
                    nrvoOverlapWalk(s->children[i]->children, candidates, live,
                                    ineligible);
                } else if (s->children[i]->kind == ast::Kind::kIfStmt) {
                    std::vector<std::unique_ptr<ast::Node>> one;
                    one.push_back(std::move(s->children[i]));
                    nrvoOverlapWalk(one, candidates, live, ineligible);
                    s->children[i] = std::move(one[0]);
                }
            }
        } else if (k == ast::Kind::kSwitchStmt) {
            for (std::size_t i = 1; i < s->children.size(); i++) {
                if (s->children[i] && s->children[i]->children.size() > 1
                    && s->children[i]->children.back())
                    nrvoOverlapWalk(s->children[i]->children.back()->children,
                                    candidates, live, ineligible);
            }
        }
    }
    for (int L : declared_here)
        for (std::size_t i = 0; i < live.size(); i++)
            if (live[i] == L) { live.erase(live.begin() + i); break; }
}

// NRVO: a returned local L of the EXACT return type whose lifetime is DISJOINT from
// every other returned-local (and from any slot-writing return) IS the return value
// — alias its storage to %sret.in, build it in place, never move/dtor it here. Mark
// L's decl + each `return L` `nrvo` (codegen makes them a bare `ret void`). Multiple
// disjoint locals (good(): different local per arm) all share %sret.in safely — only
// one is live per path. Overlapping locals (bad()) fall back to the move. Applies to
// hook returns (one construct/destruct) and POD aggregates / classes (eliding the
// copy). Exactness keeps cross-form returns on the `_$ret` path.
void analyzeNrvo(ast::Node& fn) {
    using F = widen::Type::Form;
    F f = widen::form(widen::strip(fn.return_type));
    if (f != F::kArray && f != F::kTuple && f != F::kSlid) return;  // sret returns only
    std::vector<ast::Node*> returns;
    for (auto& ch : fn.children) if (ch) collectReturns(*ch, returns);
    if (returns.empty()) return;
    // Candidate returned-locals: `return L` for a bare ident of the EXACT return type
    // backed by a real local decl (a param has its own incoming storage — can't
    // alias to the slot, so a `return param` is a slot-writing return).
    std::vector<int> candidates;
    for (ast::Node* r : returns) {
        if (r->children.empty() || !r->children[0]) continue;
        ast::Node const& rv = *r->children[0];
        if (rv.kind != ast::Kind::kIdentExpr || rv.resolved_entry_id < 0) continue;
        if (widen::deepStrip(rv.inferred_type) != widen::deepStrip(fn.return_type))
            continue;
        if (nrvoContains(candidates, rv.resolved_entry_id)) continue;
        ast::Node* decl = nullptr;
        for (auto& ch : fn.children)
            if (ch) { decl = findLocalDecl(*ch, rv.resolved_entry_id); if (decl) break; }
        if (decl) candidates.push_back(rv.resolved_entry_id);
    }
    if (candidates.empty()) return;
    std::vector<int> live, ineligible;
    nrvoOverlapWalk(fn.children, candidates, live, ineligible);
    for (int L : candidates) {
        if (nrvoContains(ineligible, L)) continue;
        ast::Node* decl = nullptr;
        for (auto& ch : fn.children)
            if (ch) { decl = findLocalDecl(*ch, L); if (decl) break; }
        if (decl) decl->nrvo = true;
    }
    for (ast::Node* r : returns) {
        int id;
        if (isNrvoLocalReturn(*r, candidates, id) && !nrvoContains(ineligible, id))
            r->nrvo = true;
    }
}

// Splice a pre/post entry as a sibling statement. A scalar bump is a kBumpExpr
// (an expression) wrapped in a kExprStmt; a complex lvalue's address-once
// binding is already a kVarDeclStmt and rides through unchanged.
std::unique_ptr<ast::Node> spliceStmt(std::unique_ptr<ast::Node> b) {
    if (b->kind == ast::Kind::kVarDeclStmt) return b;
    return makeBumpStmt(std::move(b));
}

// Lower an if-statement's PPID. The condition is a self-contained phrase: its
// bumps stay inside a seq and fire as the condition is evaluated, before the
// branch (like a call argument). The then/else branches are statement lists;
// an `else if` chain is a nested kIfStmt, recursed structurally.
void lowerIfStmt(ast::Node& s, int& next_id) {
    if (!s.children.empty() && s.children[0]) lowerPhraseSlot(s.children[0], next_id, /*lift_constructions=*/true);  // if condition
    if (s.children.size() > 1 && s.children[1]) {
        lowerStatementList(s.children[1]->children, next_id);   // then-block
    }
    if (s.children.size() > 2 && s.children[2]) {
        ast::Node& else_branch = *s.children[2];
        if (else_branch.kind == ast::Kind::kIfStmt) lowerIfStmt(else_branch, next_id);
        else lowerStatementList(else_branch.children, next_id);  // else-block
    }
}

// Lower a while / do-while loop's PPID. The condition is a self-contained phrase
// whose bumps fire each time it is tested (re-evaluated per iteration); the body
// is a statement list. Both kinds share the child layout ([cond, body]), so this
// serves kWhileStmt and kDoWhileStmt alike.
void lowerWhileStmt(ast::Node& s, int& next_id) {
    if (!s.children.empty() && s.children[0]) lowerPhraseSlot(s.children[0], next_id, /*lift_constructions=*/true);  // while/do-while condition
    if (s.children.size() > 1 && s.children[1]) {
        lowerStatementList(s.children[1]->children, next_id);   // body block
    }
}

// Lower a long-for's PPID. children[0]=cond, [1]=update, [2]=body, [3..]=varlist.
// The varlist initializers run once (lower each as a self-contained phrase); the
// condition is a phrase re-tested each iteration; update + body are statement
// lists.
void lowerForLong(ast::Node& s, int& next_id) {
    for (std::size_t i = 3; i < s.children.size(); i++) {
        if (s.children[i] && !s.children[i]->children.empty()
            && s.children[i]->children[0]) {
            lowerPhraseSlot(s.children[i]->children[0], next_id);   // varlist init
        }
    }
    if (!s.children.empty() && s.children[0]) lowerPhraseSlot(s.children[0], next_id, /*lift_constructions=*/true);  // cond
    if (s.children.size() > 1 && s.children[1]) {
        lowerStatementList(s.children[1]->children, next_id);   // update block
    }
    if (s.children.size() > 2 && s.children[2]) {
        lowerStatementList(s.children[2]->children, next_id);   // body block
    }
}

// Lower a switch's PPID. children[0] = scrutinee (a self-contained phrase whose
// bumps fire once as it is evaluated); [1..] = kCaseClause, whose labels are
// folded constants (no bumps) and whose body is children.back().
void lowerSwitchStmt(ast::Node& s, int& next_id) {
    if (!s.children.empty() && s.children[0]) lowerPhraseSlot(s.children[0], next_id, /*lift_constructions=*/true);  // switch discriminant
    for (std::size_t i = 1; i < s.children.size(); i++) {
        if (!s.children[i]) continue;
        ast::Node& clause = *s.children[i];
        if (clause.children.size() > 1 && clause.children.back()) {
            lowerStatementList(clause.children.back()->children, next_id);   // body
        }
    }
}

// Run PPID statement-bump splicing over a statement list, rebuilding it with
// pre-bumps before / post-bumps after each statement. Recurses into a nested
// kBlockStmt / kIfStmt so bumps inside them splice within that scope, not at the
// enclosing one.
void lowerStatementList(std::vector<std::unique_ptr<ast::Node>>& stmts,
                        int& next_id) {
    std::vector<std::unique_ptr<ast::Node>> lowered;
    for (auto& stmt : stmts) {
        if (!stmt) continue;
        if (stmt->kind == ast::Kind::kBlockStmt) {
            lowerStatementList(stmt->children, next_id);
            lowered.push_back(std::move(stmt));
            continue;
        }
        if (stmt->kind == ast::Kind::kIfStmt) {
            lowerIfStmt(*stmt, next_id);
            lowered.push_back(std::move(stmt));
            continue;
        }
        if (stmt->kind == ast::Kind::kWhileStmt
            || stmt->kind == ast::Kind::kDoWhileStmt) {
            lowerWhileStmt(*stmt, next_id);
            lowered.push_back(std::move(stmt));
            continue;
        }
        if (stmt->kind == ast::Kind::kForLongStmt) {
            lowerForLong(*stmt, next_id);
            lowered.push_back(std::move(stmt));
            continue;
        }
        if (stmt->kind == ast::Kind::kSwitchStmt) {
            lowerSwitchStmt(*stmt, next_id);
            lowered.push_back(std::move(stmt));
            continue;
        }
        std::vector<std::unique_ptr<ast::Node>> pre, post;
        lowerStatementPPID(*stmt, pre, post, next_id);
        for (auto& b : pre) lowered.push_back(spliceStmt(std::move(b)));
        lowered.push_back(std::move(stmt));
        for (auto& b : post) lowered.push_back(spliceStmt(std::move(b)));
    }
    stmts = std::move(lowered);
}

// EVERY function definition in a program subtree — top-level AND NESTED. A nested function
// is a STATEMENT child of its host's body (possibly inside a block / if / loop), not a child
// of the program, so the per-function pass loops in run() never saw one and its body was
// never lowered: `++` / class temps / aggregate copies / operator chains all reached codegen
// raw and hit their asserts.
//
// The pass BODIES need no change — they are already written to treat a nested kFunctionDef as
// an OPAQUE statement (lowerStatementPPID returns on it; liftSretCallList / lowerAggregateList
// have no arm for it; collectReturns stops at one). That "don't descend" discipline is right:
// a nested function owns its own return type and its own sret slot. What was missing is this
// collector — the outer loop that hands each body its OWN turn, with its OWN return type.
void collectFunctionDefs(ast::Node& n, std::vector<ast::Node*>& out) {
    if (n.kind == ast::Kind::kFunctionDef) out.push_back(&n);
    for (auto& c : n.children)
        if (c) collectFunctionDefs(*c, out);
}

// Lower `base.field` to `base[slot]` — a class is a named tuple, so a field is a
// slot read by its declaration index. The base keeps its kSlid type; codegen
// handles a kSlid base in the index path exactly like a tuple slot.
std::unique_ptr<ast::Node> lowerFieldExpr(parse::Node const& p,
                                          parse::Tree const& tree, int& next_id) {
    assert(!p.children.empty() && p.children[0] && "kFieldExpr needs a base");
    parse::Node const& base = *p.children[0];
    // classify validated the base is a class and the field exists, so these hold
    // (no silent index-0 fallback for an unresolved field).
    widen::TypeRef bt = widen::strip(base.inferred_type);
    assert(widen::form(bt) == widen::Type::Form::kSlid
        && "lowerFieldExpr: base must be a class");
    auto it = tree.classes.find(bt);
    assert(it != tree.classes.end() && "lowerFieldExpr: class is registered");
    int idx = it->second.fieldIndex(p.name);
    assert(idx >= 0 && "lowerFieldExpr: field resolved by classify");
    auto node = std::make_unique<ast::Node>();
    node->kind = ast::Kind::kIndexExpr;
    node->inferred_type = p.inferred_type;   // the field type (classify stamped)
    node->file_id = p.file_id;
    node->tok = p.tok;
    node->children.push_back(copyNode(base, tree, next_id));
    auto idxn = std::make_unique<ast::Node>();
    idxn->kind = ast::Kind::kIntLiteral;
    idxn->text = std::to_string(idx);
    idxn->inferred_type = widen::intern("int");
    idxn->nominal_type = widen::intern("int");
    idxn->file_id = p.file_id;
    idxn->tok = p.tok;
    node->children.push_back(std::move(idxn));
    return node;
}

// Lower `obj.method(args)` to a normal call of the lifted <Class>__method, with the
// receiver's ADDRESS prepended as the implicit `self`. children[0] = receiver,
// children[1..] = args (classify validated the method + arity). The symbol matches
// the lift's `classSymbol(class) + "__" + method`.
std::unique_ptr<ast::Node> lowerMethodCall(parse::Node const& p,
                                           parse::Tree const& tree, int& next_id) {
    assert(!p.children.empty() && p.children[0] && "method call needs a receiver");
    parse::Node const& recv = *p.children[0];
    widen::TypeRef cls = widen::strip(recv.inferred_type);   // receiver's class (self type)
    assert(widen::form(cls) == widen::Type::Form::kSlid
        && "lowerMethodCall: receiver must be a class");

    // The symbol is minted from the method's DEFINING class (its owner frame's
    // class handle, via the threaded entry id), NOT the receiver's type — so an
    // inherited method called on a derived receiver names the base's symbol. They
    // coincide without inheritance; the fallback keeps a stray null id safe.
    widen::TypeRef defCls = cls;
    if (p.resolved_entry_id >= 0) {
        int cid = parse::classEntryForFrame(
            tree, tree.entries[p.resolved_entry_id].owner_ns_frame);
        if (cid >= 0) defCls = widen::strip(tree.entries[cid].slids_type);
    }

    auto call = std::make_unique<ast::Node>();
    // A value-producing call: usable as an expression (`x = obj.m()`) AND as a
    // discarded statement (`obj.m();`) — emitStmt emits a kCallExpr statement the
    // same way it emits a kCallStmt (value discarded, sret result destroyed).
    call->kind = ast::Kind::kCallExpr;
    call->name = methodSymbol(tree, defCls, p.name, p.resolved_entry_id);
    call->return_type = p.return_type;   // emitCall reads return_type
    call->inferred_type = p.return_type; // a value: its type IS the method's return
                                         // (a switch scrutinee reads inferred_type)
    call->param_types = p.param_types;   // [self, user...] — classify cached it
    call->file_id = p.file_id;
    call->tok = p.tok;
    call->name_tok = p.name_tok;

    // `_$recv` = the receiver's ADDRESS (param-0). For `ptr^.m()` the receiver is a
    // deref, whose object address IS the pointer operand — pass it directly (an
    // addr-of of a deref isn't a codegen lvalue). Otherwise `^receiver` (a variable's
    // alloca, or a field/element GEP — a field lowers to an index, addr-of handles).
    std::unique_ptr<ast::Node> recv_arg;
    if (recv.kind == parse::Kind::kDerefExpr && !recv.children.empty()
        && recv.children[0]) {
        recv_arg = copyNode(*recv.children[0], tree, next_id);   // the pointer itself
    } else {
        recv_arg = std::make_unique<ast::Node>();
        recv_arg->kind = ast::Kind::kAddrOfExpr;
        recv_arg->inferred_type = widen::internPointer(cls);
        recv_arg->file_id = recv.file_id;
        recv_arg->tok = recv.tok;
        recv_arg->children.push_back(copyNode(recv, tree, next_id));
    }
    call->children.push_back(std::move(recv_arg));

    for (std::size_t i = 1; i < p.children.size(); i++)
        if (p.children[i])
            call->children.push_back(copyNode(*p.children[i], tree, next_id));

    // VIRTUAL DISPATCH: a call to a virtual method — unless it is a `Base:method()`
    // bypass — loads the receiver's vtable and calls indirect through the method's slot.
    // The static symbol (call->name) is left as a harmless fallback; codegen ignores it
    // when vtable_slot >= 0. An inherited method resolves to the base's (virtual) entry,
    // whose slot is valid in every derived vtable (base slots keep their index).
    if (p.resolved_entry_id >= 0 && !p.bypass_virtual
        && tree.entries[p.resolved_entry_id].is_virtual) {
        auto it = g_entry_slot.find(p.resolved_entry_id);
        assert(it != g_entry_slot.end()
            && "a virtual method has no vtable slot (buildVtables missed it)");
        if (it != g_entry_slot.end()) call->vtable_slot = it->second + 1;  // +1: dtor at 0
    }
    return call;
}

}  // namespace

// Does this subtree contain an explicit `global;` statement (at any depth)? Used to
// suppress the auto-insert when main already opens the global scope itself.
bool astHasGlobalScope(ast::Node const& n) {
    if (n.kind == ast::Kind::kGlobalScopeStmt) return true;
    for (auto const& c : n.children)
        if (c && astHasGlobalScope(*c)) return true;
    return false;
}

// True if a global's DECLARATION file is an imported `.slh` — i.e. it is a cross-TU
// global (external), not a `.sl`-local one.
bool globalIsExternal(parse::Tree const& in, int file_id) {
    return file_id >= 0 && file_id < (int)in.file_imported.size()
        && in.file_imported[file_id];
}

// The cross-TU-STABLE symbol for a header-declared global: its scope path + name,
// `__g_`-prefixed, with NO per-TU entry id — so the defining TU and every importer mint
// the identical symbol (the same "a symbol is a function of the language" rule the
// function mangler follows; a global is never overloaded, so a plain name suffices).
std::string stableGlobalName(parse::Tree const& in, parse::Entry const& e) {
    std::string s = "__g_";
    for (std::string const& seg : scopeSegments(in, e.owner_ns_frame)) s += seg + "_";
    return s + e.name;
}

// The stable base for a header-declared GROUP's shared touch thunk (`__g_<path><Group>`).
// The group node's resolved_entry_id is its ns_frame_id (openNamespace returns the
// FRAME) — find the kNamespace ENTRY owning that frame. The old code indexed the
// ENTRY table with the frame id and minted the thunk from an ARBITRARY entry's
// name; every TU computed the same-shaped garbage so it still linked — until an
// operator entry landed at that index and put `op=` into a symbol, which llc
// rejects.
std::string stableGroupBase(parse::Tree const& in, int ns_frame_id) {
    for (parse::Entry const& e : in.entries) {
        if (e.kind == parse::EntryKind::kNamespace
            && e.ns_frame_id == ns_frame_id) {
            std::string s = "__g_";
            for (std::string const& seg : scopeSegments(in, e.owner_ns_frame))
                s += seg + "_";
            return s + e.name;
        }
    }
    assert(false && "stableGroupBase: no namespace entry for the group frame");
    return "__g_group_" + std::to_string(ns_frame_id);
}

// Structural equality of two FOLDED initializer literals (kind + value text, recursing
// aggregate slots) — constfold has run, so a scalar init is a literal with its value in
// `text` and a tuple/array init is a literal tree.
bool sameInitConst(ast::Node const& a, ast::Node const& b) {
    if (a.kind != b.kind || a.text != b.text) return false;
    if (a.kind == ast::Kind::kFuncAddrExpr && a.name != b.name) return false;
    if (a.children.size() != b.children.size()) return false;
    for (std::size_t i = 0; i < a.children.size(); i++) {
        if ((bool)a.children[i] != (bool)b.children[i]) return false;
        if (a.children[i] && !sameInitConst(*a.children[i], *b.children[i])) return false;
    }
    return true;
}

// Record a global (kGlobalVar) for codegen: mint its `@`-symbol, carry its
// declared/inferred type, and lower its folded initializer to a literal ast node
// (codegen emits it as the static LLVM constant; a null init zero-fills). A header-
// declared global gets a STABLE external symbol + linkage flags; a `.sl`-local one keeps
// its entry-id symbol and internal linkage. A header global appears in the tree twice
// (the imported decl, then this TU's definition, which follows it and wins the init) —
// and if BOTH carry an initializer they must MATCH, a cross-check the defining TU (which
// sees the header decl and its own definition) can verify.
void recordGlobal(parse::Node const& n, parse::Tree const& in, ast::Tree& out,
                  int& next_id, diagnostic::Sink& diag) {
    int id = n.resolved_entry_id;
    if (id < 0) return;
    parse::Entry const& e = in.entries[id];
    ast::GlobalVar gv;
    gv.external_link = globalIsExternal(in, e.file_id);
    gv.defined_here = e.defined;   // a merged/def global: true; an imported-only decl: false
    gv.symbol = gv.external_link ? stableGlobalName(in, e)
                                 : "__global_" + n.name + "_" + std::to_string(id);
    gv.type = e.slids_type;
    if (!n.children.empty() && n.children[0]) {
        gv.init = copyNode(*n.children[0], in, next_id);
        auto it = out.globals.find(id);
        if (it != out.globals.end() && it->second.init
            && !sameInitConst(*it->second.init, *gv.init))
            diagnostic::report(diag, {n.file_id, n.name_tok,
                "Global '" + n.name + "' is defined with an initializer that differs "
                "from its declaration.", {}});
    } else if (out.globals.count(id) && out.globals[id].init) {
        gv.init = std::move(out.globals[id].init);   // keep a def's init over a bodyless decl
    }
    out.globals[id] = std::move(gv);
}

// A group's ctor/dtor member is spelled `_$gctor`/`_$gdtor` in a NAMED group (unique
// within its namespace) and `_$glazyctor_<id>`/`_$glazydtor_<id>` in a dissolved ANON
// group (hoisted to program scope, so it needs a globally-unique name). One predicate
// per role recognizes both spellings, so the collector's ctor-vs-dtor test is uniform.
bool isGlobalCtorName(std::string const& n) {
    return n == "_$gctor" || n.rfind("_$glazyctor_", 0) == 0;
}
bool isGlobalDtorName(std::string const& n) {
    return n == "_$gdtor" || n.rfind("_$glazydtor_", 0) == 0;
}

// Fill a group's sentinel + first-touch gate symbols from a per-id prefix. The
// prefix distinguishes the three group flavors so their symbols never collide:
// `__global_` (named group), `__ganon_` (dissolved anon group), `__cg_` (compound).
void setGroupGateSymbols(ast::GlobalGroup& g, char const* prefix, int id) {
    g.sentinel_symbol = std::string(prefix) + "sentinel_" + std::to_string(id);
    g.touch_symbol = std::string(prefix) + "touch_" + std::to_string(id);
}

// Does a global need a SYNTHESIZED ctor (and maybe dtor)? A class-containing type
// always does; a scalar aggregate does only when it has an initializer to store. A
// plain foldable scalar stays a static `@`-global (initialized before main).
bool needsSynth(widen::TypeRef type, bool has_init) {
    widen::Type::Form f = widen::form(widen::strip(type));
    bool aggregate = f == widen::Type::Form::kArray
                     || f == widen::Type::Form::kTuple
                     || f == widen::Type::Form::kSlid;
    return widen::hasInPlaceClass(type) || (aggregate && has_init);
}

// Finalize a NAMED or ANON group after its members + user hooks are collected: keep
// only the members that actually need the gate (a foldable scalar in a hook-less group
// stays static; a hook forces ALL members onto the gate so any access fires the ctor),
// wire the survivors to the group touch, and name the synth ctor/dtor thunks. Returns
// false for an inert group (no gated member, no user hook) — the caller drops it.
bool finalizeGroup(ast::GlobalGroup& g, ast::Tree& out) {
    bool has_hook = g.has_hook
                 || !g.user_ctor_symbol.empty() || !g.user_dtor_symbol.empty();
    bool need_dtor = !g.user_dtor_symbol.empty();
    std::vector<int> gated;
    for (int id : g.member_ids) {
        // .at (not []) — every member_id was recordGlobal'd before being pushed, so a
        // miss is a broken invariant that should abort LOUDLY, not silently synthesize
        // an empty kNoType global that miscompiles downstream.
        ast::GlobalVar& gv = out.globals.at(id);
        if (!has_hook && !needsSynth(gv.type, (bool)gv.init)) continue;  // static scalar
        gated.push_back(id);
        gv.touch_symbol = g.touch_symbol;
        if (widen::hasInPlaceClass(gv.type)) need_dtor = true;
    }
    g.member_ids = std::move(gated);
    if (g.member_ids.empty() && !has_hook) return false;
    g.ctor_symbol = g.touch_symbol + "_ctor";
    g.dtor_symbol = need_dtor ? g.touch_symbol + "_dtor" : std::string();
    return true;
}

// Walk scope containers, recording every global declaration into out.globals.
// A global GROUP (an is_global namespace) with a `_$gctor` member is LAZY: record a
// GlobalGroup (sentinel/touch/ctor/dtor symbols) and stamp each member's
// touch_symbol so its access sites gate on first-touch construction.
void collectGlobals(std::vector<std::unique_ptr<parse::Node>> const& nodes,
                    parse::Tree const& in, ast::Tree& out, int& next_id,
                    std::map<int, ast::GlobalGroup>& lazy_anon,
                    std::map<int, ast::GlobalGroup>& named, diagnostic::Sink& diag) {
    for (auto const& n : nodes) {
        if (!n) continue;
        if (!n->type_params.empty()) continue;   // a template's pristine body never
                                                 // contributes a global
        // A dissolved LAZY anonymous group's ctor/dtor — a receiver-less free function
        // stamped with the group id. Fills the shared group's ctor/dtor symbol; the
        // sentinel/touch symbols derive from the id (distinct `__ganon_` prefix so they
        // never collide with a named group's `__global_` ones).
        if (n->kind == parse::Kind::kFunctionDef && n->global_group_id >= 0) {
            int gid = n->global_group_id;
            ast::GlobalGroup& g = lazy_anon[gid];
            setGroupGateSymbols(g, "__ganon_", gid);
            std::string sym = functionSymbol(*n, in);
            if (isGlobalCtorName(n->name)) g.user_ctor_symbol = sym;
            else g.user_dtor_symbol = sym;
            collectGlobals(n->children, in, out, next_id, lazy_anon, named, diag);
            continue;
        }
        if (n->kind == parse::Kind::kVarDeclStmt && n->is_global) {
            recordGlobal(*n, in, out, next_id, diag);
            // A dissolved anon member joins its group (in declaration order). Its
            // gating (vs static) is decided in finalizeGroup, once the group's hooks
            // are known — the ctor/dtor functions may be visited after this member.
            if (n->global_group_id >= 0 && n->resolved_entry_id >= 0) {
                int gid = n->global_group_id;
                ast::GlobalGroup& g = lazy_anon[gid];
                setGroupGateSymbols(g, "__ganon_", gid);
                g.member_ids.push_back(n->resolved_entry_id);
            }
            continue;
        }
        if (n->kind == parse::Kind::kNamespaceDecl && n->is_global) {
            // A named group is its own gate: construct every compound member on first
            // touch of any member, then run the user `_()`; tear down in reverse. Class
            // members ride the group gate whether or not the group has a user ctor/dtor.
            // A group is RE-OPENED (across openings, and across a header + its sibling) —
            // every opening merges into ONE GlobalGroup keyed by the group's entry id, or
            // two hooked openings would emit the same symbols twice.
            int gid = n->resolved_entry_id;
            ast::GlobalGroup& g = named[gid];
            setGroupGateSymbols(g, "__global_", gid);   // idempotent (same gid each opening)
            for (auto const& m : n->children) {
                if (!m) continue;
                if (m->kind != parse::Kind::kFunctionDef
                    && m->kind != parse::Kind::kFunctionDecl) continue;
                if (isGlobalCtorName(m->name) || isGlobalDtorName(m->name))
                    g.has_hook = true;   // decl OR def — gates members in every TU
                if (m->kind != parse::Kind::kFunctionDef) continue;
                if (isGlobalCtorName(m->name)) g.user_ctor_symbol = functionSymbol(*m, in);
                else if (isGlobalDtorName(m->name)) g.user_dtor_symbol = functionSymbol(*m, in);
            }
            for (auto const& m : n->children) {
                if (!(m && m->kind == parse::Kind::kVarDeclStmt && m->is_global)) continue;
                recordGlobal(*m, in, out, next_id, diag);
                int mid = m->resolved_entry_id;
                if (mid >= 0 && std::find(g.member_ids.begin(), g.member_ids.end(), mid)
                                    == g.member_ids.end())
                    g.member_ids.push_back(mid);   // dedup across openings
            }
            // Cross-TU linkage rides the MEMBERS (their decl site + defined-here state).
            // A header-declared group shares one external touch thunk (stable name); its
            // sentinel/ctor/dtor stay internal to the defining TU (nobody else names them).
            if (!g.member_ids.empty()) {
                parse::Entry const& m0 = in.entries[g.member_ids[0]];
                g.external_link = globalIsExternal(in, m0.file_id);
                g.defined_here = m0.defined;
            }
            if (g.external_link)
                g.touch_symbol = stableGroupBase(in, gid) + "_touch";
            continue;   // finalized once in run(), after every opening is merged
        }
        if (n->lazy_body) continue;   // an unbuilt LAZY method body holds no code
        if (n->kind == parse::Kind::kProgram
            || n->kind == parse::Kind::kNamespaceDecl
            || n->kind == parse::Kind::kClassDef
            || n->kind == parse::Kind::kFunctionDef
            || n->kind == parse::Kind::kBlockStmt)
            collectGlobals(n->children, in, out, next_id, lazy_anon, named, diag);
    }
}

void run(parse::Tree const& in, ast::Tree& out, diagnostic::Sink& diag) {
    // One program-wide id counter, seeded past every real entry. resolve/classify
    // are done and constfold doesn't append, so entries.size() is frozen here; the
    // counter is never restarted per loop, so two lowered short-fors can't collide.
    int next_id = static_cast<int>(in.entries.size());
    g_in = &in;   // the symbol table, for the ast passes that mint calls from entry ids
    g_diag = &diag;
    if (in.any_deleted_transfer)
        for (auto const& kv : in.classes)
            for (char const* op : {"op=", "op<--", "op<-->"})
                if (parse::deletedTransfer(in, kv.first, op) >= 0)
                    out.deleted_transfers[{widen::strip(kv.first), op}] =
                        parse::deletedTransferRecord(in, kv.first, op, -1, -1);
    out.alloc_symbol = memoryAllocSymbol();
    out.alloc_site_symbol = memoryAllocSiteSymbol();
    out.free_symbol = memoryFreeSymbol();
    out.init_symbol = memoryInitSymbol();
    out.exit_symbol = memoryExitSymbol();
    // Compute the vtable slot map + per-class vtable globals BEFORE lowering, so
    // lowerMethodCall can stamp each virtual call's slot (via g_entry_slot).
    buildVtables(in, out);
    std::map<int, ast::GlobalGroup> lazy_anon;
    std::map<int, ast::GlobalGroup> named;   // one entry per NAMED group, openings merged
    collectGlobals(in.nodes, in, out, next_id, lazy_anon, named, diag);
    for (auto& [gid, g] : lazy_anon)
        if (finalizeGroup(g, out)) out.global_groups.push_back(std::move(g));
    for (auto& [gid, g] : named)
        if (finalizeGroup(g, out)) out.global_groups.push_back(std::move(g));
    // Lone COMPOUND globals (array / tuple / class) NOT in any group are LAZY (the
    // all-compound-lazy policy): zero-init storage + a SYNTHESIZED ctor/dtor that
    // construct/destruct `@symbol` in place on first touch. A class-containing type
    // needs both hooks; a scalar aggregate needs a ctor only when it has an initializer
    // to store (a zero-init scalar array stays a static `zeroinitializer`).
    for (auto& [id, gv] : out.globals) {
        if (!gv.touch_symbol.empty()) continue;      // already in a group
        // A cross-TU AGGREGATE is ALWAYS lazy — the importer cannot see the definer's
        // init, so both TUs must agree to gate it, or the importer would call a touch
        // thunk the definer (thinking it static) never emitted. A `.sl`-local aggregate
        // keeps the init-driven decision (a zero-init scalar array stays static).
        widen::Type::Form f = widen::form(widen::strip(gv.type));
        bool aggregate = f == widen::Type::Form::kArray || f == widen::Type::Form::kTuple
                      || f == widen::Type::Form::kSlid;
        if (!needsSynth(gv.type, (bool)gv.init) && !(gv.external_link && aggregate))
            continue;   // scalars / zero-init local aggregates stay static
        ast::GlobalGroup g;
        g.synth_global_id = id;
        // A lone compound global carries the SAME cross-TU linkage as its storage: a
        // header-declared one is built + destructed by the DEFINING TU only, its touch
        // thunk shared (a stable name off the storage symbol); an importer emits just the
        // `declare`. Without this the synth ctor/dtor ran in EVERY TU — double
        // construction of the one shared object, and a dtor registered twice.
        g.external_link = gv.external_link;
        g.defined_here = gv.defined_here;
        setGroupGateSymbols(g, "__cg_", id);
        if (gv.external_link) g.touch_symbol = gv.symbol + "_touch";
        g.ctor_symbol = "__cgctor_" + std::to_string(id);
        g.dtor_symbol = widen::hasInPlaceClass(gv.type)
                            ? "__cgdtor_" + std::to_string(id) : std::string();
        gv.touch_symbol = g.touch_symbol;
        out.global_groups.push_back(std::move(g));
    }
    for (auto const& n : in.nodes) {
        out.nodes.push_back(copyNode(*n, in, next_id));
    }
    // Flatten every scope's member functions to program scope in ONE uniform
    // recursion (namespaces hoist their functions, classes lift their methods +
    // ctor/dtor hooks, both recurse), so any nesting is handled the same way. The
    // wrappers themselves were dropped by copyNode; member consts were substituted
    // away by constfold and need no runtime form.
    for (std::size_t i = 0; i < in.nodes.size(); i++) {
        if (!in.nodes[i] || in.nodes[i]->kind != parse::Kind::kProgram) continue;
        flattenScope(*in.nodes[i], out.nodes[i].get(), in, next_id);
    }
    // The four lowering passes run PER FUNCTION — and "every function" means NESTED ones too
    // (collectFunctionDefs). A nested function is a statement inside its host's body, so the
    // old `for (fn : program->children)` loops never gave it a turn and its statements reached
    // codegen unlowered. Each pass re-collects: an earlier pass restructures statement lists
    // (block-wraps, spliced decls), and while that only MOVES nodes, re-collecting keeps the
    // loop obviously correct rather than subtly so.
    auto eachFunction = [&](auto&& body) {
        for (auto& n : out.nodes) {
            if (!n || n->kind != ast::Kind::kProgram) continue;
            std::vector<ast::Node*> fns;
            for (auto& c : n->children)
                if (c) collectFunctionDefs(*c, fns);
            for (ast::Node* fn : fns) body(*fn);
        }
    };
    // sret-call lift: hoist a hook-returning call out of an inline (expression)
    // position into a preceding `_$cret` temp decl, so the call lands at a position
    // codegen can construct + own (the temp's dtor runs at scope). Runs BEFORE the
    // aggregate-copy + PPID passes so the lifted decls / reduced statements are
    // lowered like any other. Also expands class-operator chains (expandOpChainStmt).
    eachFunction([&](ast::Node& fn) {
        liftSretCallList(fn.children, next_id, fn.return_type);
    });
    // Aggregate-copy lowering: rewrite every cross-form / leaf-widen aggregate
    // copy (array <-> tuple, any nesting) into per-slot stores BEFORE PPID, so a
    // copy with a `++` index lowers its bumps with the rest. Runs after the
    // aug-assign / class-lift phases so their generated copies are lowered too.
    eachFunction([&](ast::Node& fn) {
        lowerAggregateList(fn.children, in, fn.return_type, next_id);
    });
    // PPID lowering: walk each function body's statements, extract ++/--, and
    // splice statement-level pre/post bumps as sibling statements around each
    // statement (post-bumps land after the statement's store).
    eachFunction([&](ast::Node& fn) {
        lowerStatementList(fn.children, next_id);
    });
    // NRVO analysis: after all lowering, decide which functions can build their
    // returned local directly in the sret slot (mark decl + returns `nrvo`). Per
    // function, nested included — collectReturns already stops at a nested kFunctionDef,
    // so a host never claims a nested function's returns and vice versa.
    eachFunction([&](ast::Node& fn) { analyzeNrvo(fn); });
    // Auto-insert `global;` at the TOP of `main` when it has none and lazy groups
    // exist — the global lifetime then spans all of `main` (its dtor registry runs
    // at main's exit). An EXPLICIT `global;` anywhere in main suppresses this.
    if (!out.global_groups.empty()) {
        for (auto& n : out.nodes) {
            if (!n || n->kind != ast::Kind::kProgram) continue;
            for (auto& fn : n->children) {
                if (!fn || fn->kind != ast::Kind::kFunctionDef || fn->name != "main")
                    continue;
                if (!astHasGlobalScope(*fn)) {
                    auto g = std::make_unique<ast::Node>();
                    g->kind = ast::Kind::kGlobalScopeStmt;
                    g->file_id = fn->file_id;
                    g->tok = fn->tok;
                    fn->children.insert(fn->children.begin(), std::move(g));
                }
            }
        }
    }
    // Carry the class kSlid types so codegen can emit each `<Name>__$sizeof()`
    // helper (the parse-side class graph isn't otherwise visible to codegen).
    for (auto const& [ctype, info] : in.classes) {
        (void)ctype;
        if (info.type != widen::kNoType) out.classes.push_back(info.type);
    }
}

}  // namespace desugar
