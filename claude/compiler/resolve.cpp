#include "resolve.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "diagnostic.h"
#include "parse.h"
#include "widen.h"

namespace resolve {

// Relocate the external qualified defs (`int C:m(){}`, `C:Ns{}`, `C:R(){}`) among a
// scope's `children` into their target class/namespace, BEFORE that scope registers
// its members. Runs per-scope (file / namespace / class / function body) so the
// external re-open form works in any scope the class is declared in. Defined at
// resolve:: scope (with collectScopeOpenings) but forward-declared here so the
// anon-namespace scope resolvers can call it.
void relocateOutOfLineMembers(parse::Tree& tree,
                              std::vector<std::unique_ptr<parse::Node>>& children,
                              diagnostic::Sink& diag, bool runtime_scope = false);

// REFINEMENTS. Re-opening a class from a RUN-TIME scope that isn't its own is an
// illusion: it desugars to an anonymous zero-field DERIVED class ($Class : Class)
// minted in that scope and registered under the refined class's OWN name, so the
// name is usurped for the whole scope. Sound because a refinement adds no fields —
// the usurper is layout-identical, so viewing a Class instance as a $Class is a
// free offset-0 no-op. Defined at resolve:: scope with relocation; forward-declared
// here for the two run-time-scope resolvers. `mintUsurpers` is the ONE find-or-create
// funnel — both trigger forms (the block `Class(){ }` and the external
// `void Class:m(){ }`) go through it, so every opening in a scope merges into one
// usurper.
void mintUsurpers(parse::Tree& tree,
                  std::vector<std::unique_ptr<parse::Node>>& children);
void checkUsurpers(parse::Tree& tree,
                   std::vector<std::unique_ptr<parse::Node>>& children,
                   diagnostic::Sink& diag);
void pushUsurpScope(parse::Tree& tree,
                    std::vector<std::unique_ptr<parse::Node>>& children);

// The POSITIONAL BINDER RENAME (out-of-line template members + re-opens
// spelling the list under their own names). Defined with relocation at
// resolve:: scope; forward-declared here for registerClassTemplate's
// re-open arm.
std::string renameIdentsInSpelling(std::string const& s,
                                   std::map<std::string, std::string> const& m);
void renameTypeParams(parse::Node& n,
                      std::map<std::string, std::string> const& m0);

// Synthesize a class's default copy/move/swap operators (op=/op<--/op<-->(Self^)) as real
// methods. Defined at resolve:: scope, forward-declared here so the anon-namespace
// resolveScopeBodies — the single per-class body choke point — can call it.
void synthesizeClassTransferOps(parse::Tree& tree, parse::Node& cnode,
                                diagnostic::Sink& diag);
void synthesizeOpaqueCtor(parse::Tree& tree, parse::Node& cnode,
                          diagnostic::Sink& diag);

// The ARM FAMILY a class-template entry belongs to: the head's entry id (see
// TemplateInfo::family) — the entry itself for a lone template. A bare template
// name resolves to the head, while an arm's own instantiation pushes the ARM on
// tmpl_self_stack, so the "bare name means THE INSTANCE" redirects compare families.
int templateFamily(parse::Tree const& tree, int tid) {
    auto it = tree.templates.find(tid);
    return (it != tree.templates.end() && it->second.family >= 0) ? it->second.family
                                                                  : tid;
}

// The arities a class-template family takes, spelled for the count diagnostic
// (defined with the arm selection, beside instantiateClassTemplate).
std::string classFamilyArities(parse::Tree const& tree, int tid, std::size_t n,
                               bool& takes);

// Instantiate the CLASS template `tmpl_entry_id` with the canonicalized `args`.
// Defined at resolve:: scope (with the template machinery, bottom of this file),
// forward-declared here so resolveTypeRef's kTmplUse arm and the construction
// arm can call it. Returns the instance's kClass entry id, or -1 (reported).
int instantiateClassTemplate(parse::Tree& tree, int tmpl_entry_id,
                             std::vector<widen::TypeRef> const& args,
                             int file_id, int tok, diagnostic::Sink& diag);

// ARITY-ONLY TEMPLATE OVERLOADING helpers — defined with the template
// machinery (bottom of the file), declared in resolve.h for classify's
// method funnel, forward-declared here for the call-target retarget and
// the registration overlap check.
void templateArityRange(parse::Tree const& tree, int tid, int& lo, int& hi);
int retargetTemplateByArity(parse::Tree const& tree, int tid,
                            std::size_t nargs);

namespace {

// A fixed-size array type spelling (`int[5]`, `int[3][5]`), distinct from
// `int[]` (iterator) and `int^` (reference).
bool isArrayType(widen::TypeRef t) {
    return widen::form(t) == widen::Type::Form::kArray;
}

// An in-place indexable aggregate: a fixed-size array or a tuple. Both store
// their slots directly in the local (a subscript GEPs into them), so a slot
// write ASSIGNS the aggregate (monotonic may-set) rather than reading through a
// pointer — the same definite-assignment treatment for either. (A class is an
// in-place aggregate too, but it is default-constructed at its decl, so it is
// already initialized and never needs the may-set carve-out.)
bool isInPlaceAggregate(widen::TypeRef t) {
    widen::Type::Form f = widen::form(widen::strip(t));
    return f == widen::Type::Form::kArray || f == widen::Type::Form::kTuple;
}

bool isReferenceType(widen::TypeRef t) {
    return widen::form(t) == widen::Type::Form::kPointer;
}

// A `const`-marked decl whose declared type is a FOLDABLE SCALAR (a primitive —
// numeric / bool / char, or an enum facet, which strip peels to its underlying
// primitive) is a SUBSTITUTED named constant. Any other KNOWN type (pointer /
// iterator / array / tuple / class) is a not-mutable VARIABLE: allocated +
// initialized, its type deep-const-qualified. A typeless const (kNoType — type
// inferred later) stays on the substitution path. True iff the const is a variable
// (needs real storage) rather than a substituted scalar.
bool constNeedsStorage(widen::TypeRef t) {
    return t != widen::kNoType
        && widen::form(widen::strip(t)) != widen::Type::Form::kPrimitive;
}

int resolveName(parse::Tree const& tree, std::string const& name);

// THE VISIBILITY RULE at a name lookup: may code in the file resolve is
// currently walking (tree.access_file) name this entry? Everything a header
// declares is public; everything a template source supplies — its own imports
// included — is private to that source's zone. One predicate (parse) over one
// piece of lex-computed provenance (file_private_owner), consulted by every
// lookup that answers a NAME rather than registers one. Registration is NOT
// gated: a private declaration still exists, is still checked, and still
// collides — it is only unnameable from outside.
bool entryVisible(parse::Tree const& tree, int id) {
    if (id < 0) return true;
    return parse::entryVisibleAt(tree, tree.entries[id], tree.access_file);
}

// THE ACCESS FILE, scoped. Every resolve entry point that takes a node (or a
// file_id) opens one of these, so the use site tracks whatever is being walked
// and restores on the way out — a re-opened class's members in another file, a
// nested function, and above all a CLONED template body, which keeps its
// source's file_id and so stays library-side inside a consumer's TU. A node with
// no file (-1, compiler-synthesized) inherits the enclosing scope's answer
// rather than resetting to "sees nothing".
struct AccessFileScope {
    parse::Tree& tree;
    int saved;
    AccessFileScope(parse::Tree& t, int file_id)
        : tree(t), saved(t.access_file) {
        if (file_id >= 0) tree.access_file = file_id;
    }
    ~AccessFileScope() { tree.access_file = saved; }
    AccessFileScope(AccessFileScope const&) = delete;
    AccessFileScope& operator=(AccessFileScope const&) = delete;
};

// THE VISIBILITY RULE, reported. A name that EXISTS but is private — its
// declaring file was reached only through a template source, so everything it
// declares is that source's own business — gets said so, instead of letting the
// generic unknown-name error claim the name does not exist at all. The note
// carets the declaration, which renders the file the use site should import.
// Bails when ANY declaration of the name is visible here: then the failure is
// an ordinary scope/signature miss and the caller's own message is the right
// one. True = handled; the caller emits nothing.
bool reportPrivateImport(parse::Tree const& tree, std::string const& name,
                         int use_file, int use_tok, diagnostic::Sink& diag) {
    if (name.empty()) return false;
    for (parse::Entry const& e : tree.entries) {
        if (e.name != name) continue;
        if (parse::entryVisibleAt(tree, e, tree.access_file)) return false;
    }
    for (parse::Entry const& e : tree.entries) {
        if (e.name != name || e.file_id < 0) continue;
        diagnostic::report(diag, {use_file, use_tok,
            "'" + name + "' is private to the template source that imported it: "
            "this file reached the declaration only through another module's "
            "'.sl', which makes it that module's own.",
            {{e.file_id, e.tok, "'" + name + "' is declared here; import this "
                                "module directly to make it public"}}});
        return true;
    }
    return false;
}

// Is `name` a namespace/class member that is a TYPE (a hoisted class, a member
// alias, or an enum facet) — so qualifying it would actually yield a type? Used to
// hint "needs a qualifier" ONLY when the qualifier helps (not for a member const /
// function, where the qualified form still isn't a type).
bool namespaceMemberTypeExists(parse::Tree const& tree, std::string const& name) {
    using K = parse::EntryKind;
    for (parse::Entry const& e : tree.entries) {
        if (e.owner_ns_frame < 0 || e.name != name) continue;
        if (e.kind == K::kClass || e.kind == K::kAlias) return true;
        if (e.kind == K::kNamespace && e.slids_type != widen::kNoType) return true;
    }
    return false;
}

// Report a name collision, careting the source-LATER declaration as the duplicate
// and the earlier as "first declared here". Registration order need not match
// source order (e.g. classes register before file-scope consts/functions), so
// compare positions. `(ef,et)` = the existing entry, `(nf,nt)` = the new one.
void reportNameCollision(diagnostic::Sink& diag, std::string const& msg,
                         int ef, int et, int nf, int nt) {
    if (ef != nf || et <= nt)
        diagnostic::report(diag, {nf, nt, msg, {{ef, et, "first declared here"}}});
    else
        diagnostic::report(diag, {ef, et, msg, {{nf, nt, "first declared here"}}});
}

// A type whose leaf (through alias / pointer / iterator / array wrappers) is a
// kSlid naming a registered class — a known type even though widen::isKnownType
// (which knows only built-ins) says otherwise.
bool leafIsKnownClass(parse::Tree const& tree, widen::TypeRef t) {
    using F = widen::Type::Form;
    for (;;) {
        widen::Type const& ty = widen::get(t);
        if (ty.form == F::kAlias || ty.form == F::kConst) { t = ty.underlying; continue; }
        if (ty.form == F::kPointer || ty.form == F::kIterator) { t = ty.pointee; continue; }
        if (ty.form == F::kArray) { t = ty.elem; continue; }
        if (ty.form == F::kTuple) {
            // A tuple is a known type iff every slot is — a built-in (isKnownType)
            // or itself a class-leaf. Recurse per slot (slots are heterogeneous, so
            // there is no single leaf to walk to). Copy the slots first: the
            // recursive call reads the arena, but keep the loop independent of the
            // `ty` reference for safety.
            std::vector<widen::TypeRef> slots = ty.slots;
            for (widen::TypeRef s : slots)
                if (!widen::isKnownType(s) && !leafIsKnownClass(tree, s)) return false;
            return true;
        }
        if (ty.form == F::kFunction) {
            // A signature is known iff its return and every param are.
            std::vector<widen::TypeRef> parts = ty.slots;
            parts.push_back(ty.elem);
            for (widen::TypeRef s : parts)
                if (!widen::isKnownType(s) && !leafIsKnownClass(tree, s)) return false;
            return true;
        }
        if (ty.form == F::kSlid) {
            // A template TYPE-PARAMETER marker is "known" in a template's pattern
            // signature — the instance resolves the real type.
            if (ty.def_id == widen::kTmplParamDefId) return true;
            return tree.classes.count(t) > 0;
        }
        return false;
    }
}

// Reject the declared / return / parameter type if it's not a known spelling.
// Caret points at the construct's own tok (the type-name token's position),
// which together with surrounding source context tells the user where the
// unknown name appears.
void requireKnownType(parse::Tree const& tree, widen::TypeRef t,
                      int file_id, int tok, diagnostic::Sink& diag) {
    // `void` has no stride: it may only be a reference (`void^`), never an
    // iterator (`void[]`) or array (`void[N]`) — i.e. an iterator/array wrapping
    // a void element directly. strip() sees through an alias to the same end.
    {
        widen::Type const& ty = widen::get(widen::strip(t));
        bool void_iter = ty.form == widen::Type::Form::kIterator
                      && widen::form(ty.pointee) == widen::Type::Form::kVoid;
        bool void_arr  = ty.form == widen::Type::Form::kArray
                      && widen::form(ty.elem) == widen::Type::Form::kVoid;
        if (void_iter || void_arr) {
            diagnostic::report(diag, {file_id, tok,
                "A void pointer must be a reference 'void^'; void has no stride and "
                "cannot be an iterator or array.", {}});
            return;
        }
    }
    // THE VISIBILITY RULE for a TYPE name. A class reached only through a
    // template source is a perfectly KNOWN type — tree.classes has its layout —
    // so neither isKnownType below nor resolveName above can reject the
    // spelling. Ask the rule directly, before the type is admitted.
    {
        using F = widen::Type::Form;
        widen::TypeRef leaf = t;
        for (;;) {
            widen::Type const& ty = widen::get(leaf);
            if (ty.form == F::kAlias || ty.form == F::kConst) { leaf = ty.underlying; continue; }
            if (ty.form == F::kPointer || ty.form == F::kIterator) { leaf = ty.pointee; continue; }
            if (ty.form == F::kArray) { leaf = ty.elem; continue; }
            break;
        }
        widen::Type const& lt = widen::get(leaf);
        if (lt.form == F::kSlid && lt.def_id != widen::kTmplParamDefId
            && reportPrivateImport(tree, lt.name, file_id, tok, diag))
            return;
    }
    if (widen::isKnownType(t) || leafIsKnownClass(tree, t)) return;
    // If the leaf name resolves to a non-type entry (a namespace, function,
    // constant, variable), name that precisely instead of "Unknown type".
    {
        using F = widen::Type::Form;
        widen::TypeRef leaf = t;
        for (;;) {
            widen::Type const& ty = widen::get(leaf);
            if (ty.form == F::kAlias || ty.form == F::kConst) { leaf = ty.underlying; continue; }
            if (ty.form == F::kPointer || ty.form == F::kIterator) { leaf = ty.pointee; continue; }
            if (ty.form == F::kArray) { leaf = ty.elem; continue; }
            break;
        }
        widen::Type const& lt = widen::get(leaf);
        if (lt.form == F::kSlid) {
            int id = resolveName(tree, lt.name);
            char const* what = id < 0 ? nullptr
                : tree.entries[id].kind == parse::EntryKind::kNamespace ? "namespace"
                : tree.entries[id].kind == parse::EntryKind::kFunction  ? "function"
                : tree.entries[id].kind == parse::EntryKind::kConst     ? "constant"
                : tree.entries[id].kind == parse::EntryKind::kLocalVar  ? "variable"
                : tree.entries[id].kind == parse::EntryKind::kTypeSet   ? "type set"
                : nullptr;
            if (what) {
                diagnostic::report(diag, {file_id, tok,
                    "'" + lt.name + "' is a " + what + ", not a type.", {}});
                return;
            }
            // Out of scope here, but it IS a member TYPE somewhere (a hoisted
            // class, a member alias/enum) — it just needs its `Host:` qualifier.
            // (A member const/function of that name wouldn't be a type even
            // qualified, so it doesn't earn the hint.)
            if (id < 0 && namespaceMemberTypeExists(tree, lt.name)) {
                diagnostic::report(diag, {file_id, tok,
                    "'" + lt.name + "' needs a namespace qualifier.", {}});
                return;
            }
        }
    }
    diagnostic::report(diag, {file_id, tok,
        "Unknown type '" + widen::spell(t) + "'.", {}});
}

// Resolve a namespace-qualified type spelling (`Space:Dir`) to its underlying.
std::string resolveQualifiedType(parse::Tree& tree, std::string const& base,
                                 int file_id, int tok, bool& reported,
                                 diagnostic::Sink& diag,
                                 std::vector<int> const* seg_toks = nullptr,
                                 widen::TypeRef* out_handle = nullptr);

// Display name for a class/namespace member: "Owner:member", walking owner
// frames outward (a member alias `Float` of class `Space` -> "Space:Float"). A
// non-member entry (owner_ns_frame < 0) keeps its bare name. Used so a member
// type names itself qualified wherever it surfaces (e.g. ##type).
std::string memberQualifiedName(parse::Tree const& tree, int entry_id) {
    std::string name = tree.entries[entry_id].name;
    int owner = tree.entries[entry_id].owner_ns_frame;
    while (owner >= 0) {
        int oid = -1;
        for (std::size_t i = 0; i < tree.entries.size(); ++i) {
            if (tree.entries[i].ns_frame_id == owner) { oid = (int)i; break; }
        }
        // Every owner frame is owned by a kClass/kNamespace entry; a member with
        // an owner_ns_frame that names no entry is a builder invariant violation,
        // not a quietly-shortened name.
        assert(oid >= 0 && "memberQualifiedName: owner frame has no entry");
        name = tree.entries[oid].name + ":" + name;
        owner = tree.entries[oid].owner_ns_frame;
    }
    return name;
}

// Structurally resolve a DECLARED type: walk the handle, and for each named leaf
// (kSlid) that is an alias / enum-facet / qualified type, replace it with a
// transparent kAlias(name, resolved-underlying) — preserving the as-written name
// for ##type while seeing through to the underlying everywhere else. Wrappers
// (pointer/iterator/array/tuple) are rebuilt around resolved children via the
// structural constructors, so an alias leaf survives inside a composite (the
// spelling path can't do this). Child handles are copied BEFORE recursing (a
// recursive intern may realloc the arena).
// Resolve an alias template's TARGET into its PATTERN (marker leaves for the type
// parameters) once, writing it to the entry. Defined below resolveTypeRef (mutual
// recursion: an expansion may need a pattern not yet built).
widen::TypeRef ensureAliasTemplatePattern(parse::Tree& tree, int entry_id,
                                          std::set<std::string>& visiting,
                                          bool& reported, diagnostic::Sink& diag);
// The entry a template-alias use (or a type-set name) names — bare (scope-aware)
// or qualified (`Deep:RT<int>`, `Space:Whole`). -1 when absent (the caller reports).
int lookupAliasTemplateEntry(parse::Tree& tree, std::string const& name,
                             int file_id, int tok, diagnostic::Sink& diag,
                             bool& reported);
void registerAliasTemplate(parse::Tree& tree, parse::Node& node);
void validateAliasTemplate(parse::Tree& tree, parse::Node& node,
                           diagnostic::Sink& diag);

bool fileIsImported(parse::Tree const& tree, int file_id);

// Does `t` reach a LISTLESS flavor (`TClass<>`) anywhere — as the leaf, behind
// pointers/arrays, inside a tuple slot? A listless flavor is a qualifier, not
// a type: it never declares storage and never binds a template argument.
bool reachesListlessFlavor(parse::Tree const& tree, widen::TypeRef t) {
    using F = widen::Type::Form;
    widen::Type const& ty = widen::get(t);
    switch (ty.form) {
        case F::kPointer:
        case F::kIterator: return reachesListlessFlavor(tree, ty.pointee);
        case F::kArray:    return reachesListlessFlavor(tree, ty.elem);
        case F::kAlias:
        case F::kConst:    return reachesListlessFlavor(tree, ty.underlying);
        case F::kTuple:
        case F::kTmplUse:
            for (auto s : ty.slots)
                if (reachesListlessFlavor(tree, s)) return true;
            return false;
        case F::kFunction:
            if (reachesListlessFlavor(tree, ty.elem)) return true;
            for (auto s : ty.slots)
                if (reachesListlessFlavor(tree, s)) return true;
            return false;
        case F::kSlid: {
            int cid = parse::classEntryForType(tree, t);
            return cid >= 0 && tree.entries[cid].listless;
        }
        case F::kNone:
        case F::kPrimitive:
        case F::kVoid:
        case F::kAnyptr:
            return false;
    }
    return false;
}

widen::TypeRef resolveTypeRef(parse::Tree& tree, widen::TypeRef t,
                              std::set<std::string>& visiting, bool& reported,
                              int file_id, int tok, diagnostic::Sink& diag,
                              std::vector<int> const* seg_toks = nullptr) {
    using F = widen::Type::Form;
    switch (widen::get(t).form) {
        case F::kPointer: {
            widen::TypeRef p = widen::get(t).pointee;
            return widen::internPointer(
                resolveTypeRef(tree, p, visiting, reported, file_id, tok, diag));
        }
        case F::kIterator: {
            widen::TypeRef p = widen::get(t).pointee;
            return widen::internIterator(
                resolveTypeRef(tree, p, visiting, reported, file_id, tok, diag));
        }
        case F::kArray: {
            widen::TypeRef e = widen::get(t).elem;
            std::vector<int> dims = widen::get(t).dims;
            return widen::internArray(
                resolveTypeRef(tree, e, visiting, reported, file_id, tok, diag), dims);
        }
        case F::kTuple: {
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            for (auto& s : slots)
                s = resolveTypeRef(tree, s, visiting, reported, file_id, tok, diag);
            return widen::internTuple(slots);
        }
        case F::kFunction: {
            // A function-pointer SIGNATURE: resolve the return and each param, then
            // re-intern — which munges a param whose leaf only now resolved (an alias
            // naming a pointer), honoring the `mutable` flag the spelling carried.
            widen::TypeRef r = widen::get(t).elem;
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            r = resolveTypeRef(tree, r, visiting, reported, file_id, tok, diag);
            for (auto& s : slots)
                s = resolveTypeRef(tree, s, visiting, reported, file_id, tok, diag);
            return widen::rebuildFunction(t, r, slots);
        }
        case F::kConst: {
            widen::TypeRef u = widen::get(t).underlying;
            return widen::internConst(
                resolveTypeRef(tree, u, visiting, reported, file_id, tok, diag));
        }
        case F::kTmplUse: {
            // A TEMPLATE-ALIAS USE `Name<args>`: resolve the arguments in THIS
            // (the use's) scope — which is where an enclosing function template's
            // T resolves — then substitute them into the alias's pattern. The
            // expansion wraps in a transparent kAlias labeled with the use AS
            // WRITTEN, so ##type reports `Ref<int>`.
            std::string name = widen::get(t).name;
            std::string label = widen::spell(t);
            int id = lookupAliasTemplateEntry(tree, name, file_id, tok, diag,
                                              reported);
            if (id < 0) {
                if (!reported) {
                    reported = true;
                    // THE VISIBILITY RULE: a template reached only through
                    // someone else's template source is private, not missing.
                    if (reportPrivateImport(tree, name, file_id, tok, diag))
                        return t;
                    diagnostic::report(diag, {file_id, tok,
                        "Unknown type '" + name + "'.", {}});
                }
                return t;
            }
            // A CLASS-template use: resolve the args in THIS scope, canonicalize
            // (alias/const layers dropped, so `Vec<Integer>` and `Vec<int>` share
            // one instance), instantiate (memoized), and label the result with the
            // use AS WRITTEN so ##type reports `Vec<Integer>`.
            if (tree.entries[id].kind == parse::EntryKind::kClass
                && tree.entries[id].is_template) {
                auto cti = tree.templates.find(id);
                if (cti == tree.templates.end()) return t;   // registration errored
                std::size_t nparams = cti->second.def->type_params.size();
                std::vector<widen::TypeRef> args = widen::get(t).slots;
                // The EMPTY list `<>` names the LISTLESS flavor — the qualifier
                // reaching the members with no dependency on the list. Owned
                // templates only: a header template's flavors are cross-TU
                // spellings, and `<>` is excluded from the bundle.
                if (args.empty() && fileIsImported(tree, tree.entries[id].file_id)) {
                    reported = true;
                    diagnostic::report(diag, {file_id, tok,
                        "'" + name + "<>' is not available for a template "
                        "declared in a header (not supported yet).", {}});
                    return t;
                }
                bool takes = args.size() == nparams;
                std::string arities = classFamilyArities(tree, id, args.size(), takes);
                if (!args.empty() && !takes) {
                    reported = true;
                    diagnostic::report(diag, {file_id, tok,
                        "Wrong number of template arguments for '" + name + "': "
                        + arities + " expected, got "
                        + std::to_string(args.size()) + ".", {}});
                    return t;
                }
                for (auto& a : args) {
                    a = resolveTypeRef(tree, a, visiting, reported, file_id, tok,
                                       diag);
                    if (reported) return t;
                    if (!widen::isKnownType(a) && !leafIsKnownClass(tree, a)) {
                        reported = true;
                        requireKnownType(tree, a, file_id, tok, diag);
                        return t;
                    }
                    a = widen::removeConst(widen::deepStrip(a));
                    // A LISTLESS flavor never binds an argument slot.
                    if (reachesListlessFlavor(tree, a)) {
                        reported = true;
                        diagnostic::report(diag, {file_id, tok,
                            "'" + widen::spell(a) + "' cannot be a template "
                            "argument: an empty type-argument list only "
                            "qualifies members ('" + widen::spell(a)
                            + ":member').", {}});
                        return t;
                    }
                }
                int iid = instantiateClassTemplate(tree, id, args, file_id, tok,
                                                   diag);
                if (iid < 0) { reported = true; return t; }
                // A LABEL, not an alias: every spelling of this flavor is one type
                // (one parameter type, one symbol); the label is display only.
                return widen::internFlavorLabel(label, tree.entries[iid].slids_type);
            }
            if (tree.entries[id].kind == parse::EntryKind::kClass) {
                reported = true;
                diagnostic::report(diag, {file_id, tok,
                    "'" + name + "' is not a template class.", {}});
                return t;
            }
            parse::Entry const& e = tree.entries[id];
            if (e.kind != parse::EntryKind::kAlias || !e.is_template) {
                reported = true;
                diagnostic::report(diag, {file_id, tok,
                    "'" + name + "' is not a template alias.", {}});
                return t;
            }
            auto ti = tree.templates.find(id);
            if (ti == tree.templates.end()) return t;   // registration errored
            std::vector<std::string> const& params = ti->second.def->type_params;
            std::vector<widen::TypeRef> args = widen::get(t).slots;
            if (args.size() != params.size()) {
                reported = true;
                diagnostic::report(diag, {file_id, tok,
                    "Wrong number of template arguments for '" + name + "': "
                    + std::to_string(params.size()) + " expected, got "
                    + std::to_string(args.size()) + ".", {}});
                return t;
            }
            if (visiting.count(name)) {
                reported = true;
                diagnostic::report(diag, {file_id, tok,
                    "Type alias '" + name + "' is part of a cycle.", {}});
                return t;
            }
            // Resolve the ARGUMENTS before joining the cycle set: an argument
            // is the use's business, not the alias's own expansion, so a
            // self-NESTED use (`Ref<Ref<T>>`) is composition, not a cycle.
            // (A true cycle — the alias's TARGET reaching its own name — is
            // still caught inside ensureAliasTemplatePattern below.)
            for (auto& a : args)
                a = resolveTypeRef(tree, a, visiting, reported, file_id, tok, diag);
            visiting.insert(name);
            widen::TypeRef pat =
                ensureAliasTemplatePattern(tree, id, visiting, reported, diag);
            visiting.erase(name);
            if (pat == widen::kNoType) return t;
            return widen::internAlias(label,
                widen::substituteTypeParams(pat, params, args));
        }
        case F::kSlid: {
            // A template TYPE-PARAMETER marker is terminal — it is not a scope name
            // (the alias registered for `T` targets it; resolving it by name again
            // would read as an alias cycle).
            if (widen::get(t).def_id == widen::kTmplParamDefId) return t;
            std::string name = widen::get(t).name;
            if (name.find(':') != std::string::npos) {   // qualified (Space:Dir)
                widen::TypeRef handle = widen::kNoType;
                resolveQualifiedType(tree, name, file_id, tok, reported, diag,
                                     seg_toks, &handle);
                if (handle == widen::kNoType) return t;   // error already reported
                // Use the HANDLE directly — never re-intern the spelling (a class's
                // def_id can't survive a spelling round-trip). A CLASS is the handle
                // itself, exactly as its bare name resolves below: `ns:C` and `C`
                // through `alias ns;` are one type, not an alias and its underlying
                // (those are distinct overloads).
                if (widen::get(handle).form == widen::Type::Form::kSlid) return handle;
                return widen::internAlias(name, handle);
            }
            // SCOPE-AWARE: resolveName (open-ns chain + lexical-with-owner<0), not a
            // frame-blind any-live-entry lookup. A namespaced member type (a host
            // class's alias/enum, a hoisted class) resolves bare ONLY where its
            // frame is open — inside the host (member types + bodies open it), so
            // `Inner`/`Innerger` at file scope are out of scope and fail.
            int id = resolveName(tree, name);
            // A class name resolves to its registered kSlid handle. The handle
            // carries the def_id (scope distinction) and the layout; the bare
            // written-name kSlid `t` is just a placeholder. Always redirect so
            // every reference — file-scope or local — shares the one real handle.
            if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kClass) {
                // A class TEMPLATE used BARE. Inside its own instantiation the
                // bare name means THE INSTANCE (the receiver `Vec^`, a
                // self-typed member); anywhere else the type-list is required.
                if (tree.entries[id].is_template) {
                    for (auto it = tree.tmpl_self_stack.rbegin();
                         it != tree.tmpl_self_stack.rend(); ++it) {
                        if (templateFamily(tree, it->tmpl_entry)
                            == templateFamily(tree, id))
                            return tree.entries[it->instance_entry].slids_type;
                    }
                    reported = true;
                    diagnostic::report(diag, {file_id, tok,
                        "Class template '" + name
                        + "' requires a type-argument list.", {}});
                    return t;
                }
                return tree.entries[id].slids_type;
            }
            // A SUB-PATTERN's own bare name inside its instantiation (the
            // receiver `Inner^`, a self-typed member): its entry is registered
            // under the QUALIFIED spelling, so resolveName misses it — match
            // the redirect by the pattern's spelled name instead.
            if (id < 0) {
                for (auto it = tree.tmpl_self_stack.rbegin();
                     it != tree.tmpl_self_stack.rend(); ++it) {
                    auto sti = tree.templates.find(it->tmpl_entry);
                    if (sti != tree.templates.end() && sti->second.def
                        && sti->second.def->name == name)
                        return tree.entries[it->instance_entry].slids_type;
                }
            }
            bool is_alias = id >= 0 && tree.entries[id].kind == parse::EntryKind::kAlias;
            bool is_enum  = id >= 0
                && tree.entries[id].kind == parse::EntryKind::kNamespace
                && tree.entries[id].slids_type != widen::kNoType;
            if (!is_alias && !is_enum) return t;   // unknown name / real slid — leave
            // A TEMPLATE alias used BARE — its entry would expand to the raw
            // pattern (marker leaves). The use must supply arguments.
            if (is_alias && tree.entries[id].is_template) {
                reported = true;
                diagnostic::report(diag, {file_id, tok,
                    "Template alias '" + name + "' needs a type-argument list.", {}});
                return t;
            }
            if (visiting.count(name)) {
                reported = true;
                diagnostic::report(diag, {file_id, tok,
                    "Type alias '" + name + "' is part of a cycle.", {}});
                return t;
            }
            visiting.insert(name);
            widen::TypeRef target = tree.entries[id].slids_type;
            widen::TypeRef u =
                resolveTypeRef(tree, target, visiting, reported, file_id, tok, diag);
            visiting.erase(name);
            // A class/namespace member alias names itself qualified ("Space:Float")
            // wherever it surfaces, even when written bare inside its own scope.
            std::string disp = tree.entries[id].owner_ns_frame >= 0
                ? memberQualifiedName(tree, id) : name;
            return widen::internAlias(disp, u);
        }
        case F::kPrimitive:
        case F::kVoid:
        case F::kAnyptr:
        case F::kAlias:
        case F::kNone:
            return t;   // already resolved / nothing to resolve
    }
    return t;
}

// True if `file_id` names an imported `.slh` header (grammar filled file_imported
// from the token list). A function DECLARED in such a file is external: its
// definition lives in another translation unit, so it is not an orphan here.
bool fileIsImported(parse::Tree const& tree, int file_id) {
    return file_id >= 0 && file_id < (int)tree.file_imported.size()
        && tree.file_imported[file_id];
}

// True if `file_id` is a TEMPLATE SOURCE loaded beside its imported header —
// only its template content participates in this TU (run() strips the rest);
// the template decl/def merge accepts a definition from it.
bool fileIsTemplateSource(parse::Tree const& tree, int file_id) {
    return file_id >= 0 && file_id < (int)tree.file_template_source.size()
        && tree.file_template_source[file_id];
}

// True if `file_id` names a header whose TEMPLATE SOURCE this TU's root IS — the
// header's `<stem>.sl` in its own directory, compared by path (grammar filled
// file_sibling). TEMPLATE machinery only: this TU is the one that supplies the header's
// template definitions and instances. A plain header class's owner is decided by
// content instead (registerClassBody, THE OWNING FILE).
bool fileIsSibling(parse::Tree const& tree, int file_id) {
    return file_id >= 0 && file_id < (int)tree.file_sibling.size()
        && tree.file_sibling[file_id];
}

// The recursive const materializer: walk a declared type and, at every kConst
// node — outermost OR buried in a pointee / element / slot — replace it with
// the DEEP form of its underlying (internConst ∘ deepConst). Idempotent, and
// a const on a depthless leaf is unchanged. See the canon note at the call.
widen::TypeRef materializeDeepConst(widen::TypeRef t) {
    using F = widen::Type::Form;
    if (t == widen::kNoType) return t;
    switch (widen::form(t)) {
        case F::kConst:
            return widen::internConst(widen::deepConst(widen::get(t).underlying));
        case F::kAlias:
            return widen::rebuildAlias(t, materializeDeepConst(widen::get(t).underlying));
        case F::kPointer:
            return widen::internPointer(
                materializeDeepConst(widen::get(t).pointee));
        case F::kIterator:
            return widen::internIterator(
                materializeDeepConst(widen::get(t).pointee));
        case F::kArray: {
            std::vector<int> dims = widen::get(t).dims;
            return widen::internArray(
                materializeDeepConst(widen::get(t).elem), dims);
        }
        case F::kTuple: {
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            for (auto& s : slots) s = materializeDeepConst(s);
            return widen::internTuple(slots);
        }
        case F::kFunction: {
            // A signature's return and params materialize like any declared type,
            // so a pointer's spelled signature and a definition's agree exactly.
            widen::TypeRef r = materializeDeepConst(widen::get(t).elem);
            std::vector<widen::TypeRef> slots = widen::get(t).slots;
            for (auto& s : slots) s = materializeDeepConst(s);
            return widen::rebuildFunction(t, r, slots);
        }
        case F::kSlid:
        case F::kPrimitive:
        case F::kVoid:
        case F::kAnyptr:
        case F::kNone:
        case F::kTmplUse:
            return t;
    }
    return t;
}

// Resolve a declared type IN PLACE to its structured form (alias leaves become
// transparent kAlias), then require the result to be a known type. A cycle was
// already reported, so skip the redundant "Unknown type" the broken chain emits.
// A FUNCTION-POINTER signature obeys a definition's parameter rules: a parameter is a
// primitive (by value), a pointer, or an array (by pointer) — never a class / tuple
// VALUE, never `void`. Walks every signature the type reaches (a pointer to one, an
// array of them, a signature returning another). Reports once.
bool checkSignatureParams(widen::TypeRef t, int file_id, int tok,
                          diagnostic::Sink& diag) {
    using F = widen::Type::Form;
    if (t == widen::kNoType) return true;
    widen::Type const& ty = widen::get(t);
    switch (ty.form) {
        case F::kAlias:
        case F::kConst:    return checkSignatureParams(ty.underlying, file_id, tok, diag);
        case F::kPointer:
        case F::kIterator: return checkSignatureParams(ty.pointee, file_id, tok, diag);
        case F::kArray:    return checkSignatureParams(ty.elem, file_id, tok, diag);
        case F::kTuple: {
            std::vector<widen::TypeRef> slots = ty.slots;
            for (widen::TypeRef s : slots)
                if (!checkSignatureParams(s, file_id, tok, diag)) return false;
            return true;
        }
        case F::kFunction: {
            std::vector<widen::TypeRef> params = ty.slots;
            widen::TypeRef ret = ty.elem;
            for (widen::TypeRef p : params) {
                widen::TypeRef sp = widen::strip(p);
                F pf = widen::form(sp);
                // A template TYPE-PARAMETER marker passes in the pattern
                // signature — the instance checks the bound type.
                if (pf == F::kSlid && widen::get(sp).def_id == widen::kTmplParamDefId)
                    continue;
                if (pf == F::kVoid) {
                    diagnostic::report(diag, {file_id, tok,
                        "A parameter cannot be 'void'; an empty list is '()'.", {}});
                    return false;
                }
                if (pf == F::kSlid || pf == F::kTuple) {
                    diagnostic::report(diag, {file_id, tok,
                        "A non-primitive parameter must be a pointer (reference / "
                        "iterator) or an array; got '" + widen::spell(p) + "'.", {}});
                    return false;
                }
                if (!checkSignatureParams(p, file_id, tok, diag)) return false;
            }
            return checkSignatureParams(ret, file_id, tok, diag);
        }
        case F::kSlid:
        case F::kPrimitive:
        case F::kVoid:
        case F::kAnyptr:
        case F::kNone:
        case F::kTmplUse:
            return true;
    }
    return true;
}

void resolveDeclType(parse::Tree& tree, widen::TypeRef& type_ref,
                     int file_id, int tok, diagnostic::Sink& diag,
                     std::vector<int> const* seg_toks = nullptr) {
    AccessFileScope afs(tree, file_id);   // the visibility rule's use site
    std::set<std::string> visiting;
    bool reported = false;
    type_ref = resolveTypeRef(tree, type_ref, visiting, reported,
                              file_id, tok, diag, seg_toks);
    if (!reported) requireKnownType(tree, type_ref, file_id, tok, diag);
    // CONST IS A RECURSIVE PROMISE (canon, mutable.sl top comment): `const X`
    // — WHEREVER it appears in a spelling, not only outermost — means you
    // will not modify the value or anything it reaches, iteratively and
    // recursively. intern() records only the facet; materialize the depth
    // at EVERY buried const HERE, the one declared-type funnel, so
    // `(const int^^^)^ b` and `const int^^^^ a` agree that `a^` and `b^`
    // are the same type. The shallow `(const T)^` is a const LEAF —
    // deepConst adds no depth to it — so that idiom is untouched.
    type_ref = materializeDeepConst(type_ref);
    if (!reported) checkSignatureParams(type_ref, file_id, tok, diag);
    // A LISTLESS flavor (`TClass<>`) is a qualifier, not a type — it never
    // declares storage (no field, no local, no parameter, no pointee).
    if (!reported && reachesListlessFlavor(tree, type_ref)) {
        int cid = parse::classEntryForType(
            tree, widen::deepStrip(type_ref));
        std::string spelled = widen::spellOrEmpty(type_ref);
        diagnostic::report(diag, {file_id, tok,
            "'" + spelled + "' does not name a usable type: the empty "
            "type-argument list only qualifies members ('"
            + (cid >= 0 ? tree.entries[cid].name : spelled)
            + ":member'); supply a real type-argument list to declare "
            "storage.", {}});
    }
}

// Resolve a call node's explicit template type-list in the current scope. Shared
// by the free-function call path and both method-call arms (a method's callee —
// and its arity — bind later, at classify, off the receiver's class).
void resolveTmplArgs(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    for (std::size_t i = 0; i < s.tmpl_args.size(); i++) {
        int t_tok = i < s.tmpl_arg_toks.size() ? s.tmpl_arg_toks[i] : s.tok;
        resolveDeclType(tree, s.tmpl_args[i], s.file_id, t_tok, diag);
    }
}

// The ONE place an entry's KIND is named for a diagnostic ("Cannot assign to <noun>
// 'x'"). A named enum is a kNamespace whose slids_type carries the underlying type; a
// plain namespace's is kNoType — so an enum reads "enum", not "namespace". Shared by
// registerDeclarator (reuse-reject), resolveAssignTarget, and resolveCallTarget.
void resolveTemplatePatterns(parse::Tree& tree, parse::Node& node, int entry_id,
                             diagnostic::Sink& diag);
void snapshotTemplate(parse::Tree& tree, parse::Node& node,
                      diagnostic::Sink& diag);

char const* entryKindNoun(parse::Entry const& e) {
    switch (e.kind) {
        case parse::EntryKind::kAlias:     return "type";
        case parse::EntryKind::kTypeSet:   return "type set";
        case parse::EntryKind::kConst:     return "constant";
        case parse::EntryKind::kFunction:  return "function";
        case parse::EntryKind::kClass:     return "class";
        case parse::EntryKind::kNamespace:
            return e.slids_type != widen::kNoType ? "enum" : "namespace";
        case parse::EntryKind::kLocalVar:
        case parse::EntryKind::kGlobalVar: return "variable";
        case parse::EntryKind::kField:     return "field";
    }
    return "variable";
}

// The entry a declarator registers: name + resolved type + kind + flags.
struct DeclInfo {
    std::string name;
    int file_id = 0;
    int name_tok = 0;
    widen::TypeRef type = widen::kNoType;   // kNoType -> classify/constfold infers later
    parse::EntryKind kind = parse::EntryKind::kLocalVar;
    std::string alias_label;                // ##type label when a named type erased
    bool track_body_local = true;           // add to the unused-local sweep list
};
enum class BindMode { Declare, DeclareOrReuse };

// THE funnel every in-body declarator routes through — one place owns the declare-vs-reuse
// decision, the dup-check + diagnostic, the addEntry, and the body-local tracking, so the
// logic cannot drift between sites.
//   mode DeclareOrReuse : a TYPELESS binding. If the name already resolves in scope it is a
//        REUSE (assignment semantics): an assignable variable is reused (sets *reused); a
//        non-assignable target (const / fn / class / enum / namespace / type) is REJECTED
//        exactly as an assignment to it would be — one rule for `x = e`, `for (x ...)`, and
//        destructure slots. Unresolved -> a fresh declaration.
//        Declare : always a fresh declaration (typed slots, plain / typed decls).
// Conflict is by NORMAL lexical scoping: only a SAME-FRAME entry collides ("Duplicate
// declaration"); an enclosing entry is a legal shadow. A TYPED decl may shadow an enclosing
// const / fn / class; a TYPELESS binding reuses/rejects it per the mode above.
// Returns the entry id (reused or fresh) or -1 on a reuse-reject / conflict error.
int registerDeclarator(parse::Tree& tree, DeclInfo const& d, BindMode mode,
                       bool& reused, diagnostic::Sink& diag) {
    reused = false;
    if (mode == BindMode::DeclareOrReuse) {
        int existing = resolveName(tree, d.name);
        if (existing >= 0) {
            parse::Entry const& prev = tree.entries[existing];
            if (prev.kind == parse::EntryKind::kLocalVar
                || prev.kind == parse::EntryKind::kGlobalVar) {
                reused = true;   // reuse an assignable variable (a store)
                return existing;
            }
            // A typeless binding to a non-assignable name is the same error an
            // assignment to it would raise (uses the shared entryKindNoun wording).
            std::string what = entryKindNoun(prev);
            diagnostic::report(diag, {d.file_id, d.name_tok,
                "Cannot assign to " + what + " '" + d.name + "'.",
                {{prev.file_id, prev.tok, what + " declared here"}}});
            return -1;
        }
    }
    int conflict = parse::findInFrame(tree, parse::currentFrameId(tree), d.name);
    if (conflict >= 0) {
        parse::Entry const& prev = tree.entries[conflict];
        diagnostic::report(diag, {d.file_id, d.name_tok,
            "Duplicate declaration of '" + d.name + "'.",
            {{prev.file_id, prev.tok, "first declared here"}}});
        return -1;
    }
    parse::Entry e;
    e.kind = d.kind;
    e.name = d.name;
    e.slids_type = d.type;
    if (!d.alias_label.empty()) e.alias_label = d.alias_label;
    e.file_id = d.file_id;
    e.tok = d.name_tok;
    int id = parse::addEntry(tree, std::move(e));
    if (d.track_body_local) tree.body_locals.push_back(id);
    return id;
}

// The canonical form a TYPE SET stores and tests against: aliases shed (buried
// const KEPT — the binding canon), the OUTER const peeled (a value binding is a
// mutable copy). Registration canonicalizes each concrete term; membership
// canonicalizes the probe — both sides meet on interned handles.
widen::TypeRef canonSetType(widen::TypeRef t) {
    t = widen::deepAliasStrip(t);
    while (widen::form(t) == widen::Type::Form::kConst)
        t = widen::get(t).underlying;
    return t;
}

bool typeInSetImpl(parse::Tree const& tree, widen::TypeRef t, int set_id);
bool typeInSetValueImpl(parse::Tree const& tree, widen::TypeRef t,
                        parse::TypeSet const& ts);

bool typeMatchesSetTerm(parse::Tree const& tree, widen::TypeRef t,
                        parse::TypeSet::Term const& r) {
    using F = widen::Type::Form;
    switch (r.kind) {
        case parse::TypeSet::Term::K::kConcrete:
            return t == r.type;
        case parse::TypeSet::Term::K::kSetRef:
            return typeInSetImpl(tree, t, r.set_id);
        case parse::TypeSet::Term::K::kAnyRef:
            return widen::form(t) == F::kPointer;
        case parse::TypeSet::Term::K::kAnyIter:
            return widen::form(t) == F::kIterator;
        case parse::TypeSet::Term::K::kArray:
            // DEPTH-EXACT (canon tmpl_special.sl): `[N]` matches 1-D arrays
            // only — a 2-D array reaches `[N][M]`, never `[N]`.
            return widen::form(t) == F::kArray
                && (int)widen::get(t).dims.size() == r.depth;
        case parse::TypeSet::Term::K::kAnyTuple:
            return widen::form(t) == F::kTuple;
    }
    return false;
}

bool typeInSetValueImpl(parse::Tree const& tree, widen::TypeRef t,
                        parse::TypeSet const& ts) {
    t = canonSetType(t);
    bool in = false;
    for (auto const& r : ts.terms)
        if (typeMatchesSetTerm(tree, t, r)) in = !r.remove;
    return ts.complement ? !in : in;
}

bool typeInSetImpl(parse::Tree const& tree, widen::TypeRef t, int set_id) {
    auto it = tree.typesets.find(set_id);
    if (it == tree.typesets.end()) return false;
    return typeInSetValueImpl(tree, t, it->second);
}

// Resolve a set declaration's TERMS into a TypeSet. Shared by the named form
// (resolveTypeSetTerms -> Tree::typesets; split from entry registration
// because at FILE scope the entries register in the alias pre-pass but a term
// may name a class, which registers later — terms resolve in the
// alias-validate pass) and the INLINE `T=<...>` constraint (resolved at the
// snapshot point into TemplateInfo.spec_inline). Membership is evaluated by
// entry id at query time, so term-resolution order across sets does not
// matter. A bare-identifier term resolves to a SET (kSetRef) or falls through
// to an ordinary type lookup (kConcrete).
void resolveSetTermsInto(parse::Tree& tree, parse::TypeSetDecl const& decl,
                         parse::TypeSet& ts, int file_id, int fallback_tok,
                         diagnostic::Sink& diag) {
    ts.complement = decl.complement;
    ts.terms.clear();
    for (parse::SetTerm const& t : decl.terms) {
        parse::TypeSet::Term r;
        r.remove = t.remove;
        int term_tok = t.tok >= 0 ? t.tok : fallback_tok;
        switch (t.kind) {
            case parse::SetTerm::K::kAnyRef:
                r.kind = parse::TypeSet::Term::K::kAnyRef;
                break;
            case parse::SetTerm::K::kAnyIter:
                r.kind = parse::TypeSet::Term::K::kAnyIter;
                break;
            case parse::SetTerm::K::kArray:
                r.kind = parse::TypeSet::Term::K::kArray;
                r.depth = t.array_depth;
                break;
            case parse::SetTerm::K::kAnyTuple:
                r.kind = parse::TypeSet::Term::K::kAnyTuple;
                break;
            case parse::SetTerm::K::kType: {
                if (!t.ident.empty()) {
                    // Bare or QUALIFIED (`Space:Whole`) — a set may be a member.
                    bool reported = false;
                    int rid = lookupAliasTemplateEntry(tree, t.ident, file_id,
                                                       term_tok, diag, reported);
                    if (reported) break;
                    if (rid >= 0
                        && tree.entries[rid].kind == parse::EntryKind::kTypeSet) {
                        r.kind = parse::TypeSet::Term::K::kSetRef;
                        r.set_id = rid;
                        break;
                    }
                }
                r.kind = parse::TypeSet::Term::K::kConcrete;
                widen::TypeRef ty = !t.ident.empty()
                    ? widen::internOrNone(t.ident) : t.spelling;
                resolveDeclType(tree, ty, file_id, term_tok, diag);
                r.type = canonSetType(ty);
                break;
            }
        }
        ts.terms.push_back(r);
    }
}

void resolveTypeSetTerms(parse::Tree& tree, parse::Node& s,
                         diagnostic::Sink& diag) {
    AccessFileScope afs(tree, s.file_id);
    int id = s.resolved_entry_id;
    if (id < 0 || !s.type_set) return;
    if (tree.typesets.count(id)) return;   // resolved on demand already (a class arm)
    parse::TypeSet ts;
    resolveSetTermsInto(tree, *s.type_set, ts, s.file_id, s.tok, diag);
    tree.typesets[id] = std::move(ts);
}

// Register `alias Name = <type-list>;` as a kTypeSet ENTRY. `resolve_terms`
// resolves the term list immediately (a body-scope set, where every name is
// already live); the file-scope pre-pass passes false and resolves terms in
// the alias-validate pass, after classes register.
void registerTypeSet(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag,
                     bool resolve_terms) {
    bool reused;
    DeclInfo d;
    d.name = s.name;
    d.file_id = s.file_id;
    d.name_tok = s.name_tok;
    d.kind = parse::EntryKind::kTypeSet;
    d.track_body_local = false;
    s.resolved_entry_id = registerDeclarator(tree, d, BindMode::Declare, reused,
                                             diag);
    if (s.resolved_entry_id >= 0) tree.typeset_decls[s.resolved_entry_id] = &s;
    if (resolve_terms) resolveTypeSetTerms(tree, s, diag);
}

// Register `alias Name = Type;` as a kAlias entry in the current frame. An alias
// TEMPLATE (`alias Ref<T> = T^;`) additionally records its def in tree.templates;
// its target stays raw until the pattern builds. A TYPE-SET target (`= <...>`)
// registers a kTypeSet instead (terms resolved immediately — this path is the
// body-scope one; the file-scope pre-pass calls registerTypeSet directly).
void registerAlias(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    if (s.type_set) {
        registerTypeSet(tree, s, diag, /*resolve_terms=*/true);
        return;
    }
    bool reused;
    DeclInfo d;
    d.name = s.name;
    d.file_id = s.file_id;
    d.name_tok = s.name_tok;
    d.type = s.return_type;              // target spelling; resolved at use
    d.kind = parse::EntryKind::kAlias;
    d.track_body_local = false;
    s.resolved_entry_id = registerDeclarator(tree, d, BindMode::Declare, reused, diag);
    if (!s.type_params.empty()) registerAliasTemplate(tree, s);
}

// Collect every name declared as a function anywhere in the tree (scope-blind).
void collectFunctionNames(parse::Node const& n, std::set<std::string>& out) {
    if (n.kind == parse::Kind::kFunctionDef || n.kind == parse::Kind::kFunctionDecl)
        out.insert(n.name);
    for (auto const& ch : n.children)
        if (ch) collectFunctionNames(*ch, out);
}

// A kAliasDecl whose target names a FUNCTION is a FUNCTION alias (`alias sin = sinf`),
// not a type alias — it never mints a (colliding) kAlias entry; instead the target's
// overloads are duplicated under the alias name after types resolve (processFuncAliases).
bool isFuncAlias(parse::Tree const& tree, parse::Node const& s) {
    return s.kind == parse::Kind::kAliasDecl
        && s.return_type != widen::kNoType
        && tree.all_function_names.count(widen::spellOrEmpty(s.return_type)) > 0;
}

void recordFuncAlias(parse::Tree& tree, parse::Node const& s, int frame) {
    tree.func_alias_reqs.push_back(
        {s.name, widen::spellOrEmpty(s.return_type), frame, s.file_id, s.name_tok});
}

// LATE (post-type-resolution) — duplicate each function alias's target overloads under
// the alias name as kFunction entries carrying alias_of (so they emit the TARGET's
// symbol) with the target's now-resolved signature. Additive; deduped by signature.
void processFuncAliases(parse::Tree& tree, diagnostic::Sink& diag) {
    for (auto const& req : tree.func_alias_reqs) {
        // A namespace/class member is owned by its frame; a FILE-scope function is
        // owner_ns_frame < 0 with parent_frame_id == the global frame.
        auto inScope = [&](parse::Entry const& e) {
            if (req.frame == parse::kGlobalFrame)
                return e.owner_ns_frame < 0 && e.parent_frame_id == parse::kGlobalFrame;
            return e.owner_ns_frame == req.frame;
        };
        std::vector<int> targets;
        for (std::size_t id = 0; id < tree.entries.size(); id++) {
            parse::Entry const& e = tree.entries[id];
            if (e.kind == parse::EntryKind::kFunction && inScope(e)
                && e.name == req.target && e.alias_of < 0
                && !e.is_template && e.tmpl_args.empty())
                targets.push_back((int)id);
        }
        if (targets.empty()) {
            diagnostic::report(diag, {req.file_id, req.tok,
                "Alias target '" + req.target + "' is not a function in this scope.", {}});
            continue;
        }
        for (int tid : targets) {
            bool dup = false;
            for (std::size_t id = 0; id < tree.entries.size(); id++) {
                parse::Entry const& q = tree.entries[id];
                if (q.kind == parse::EntryKind::kFunction && inScope(q)
                    && q.name == req.name
                    && q.param_types == tree.entries[tid].param_types) { dup = true; break; }
            }
            if (dup) {
                diagnostic::report(diag, {req.file_id, req.tok,
                    "Alias '" + req.name + "' has the same signature as an existing "
                    "overload of '" + req.name + "'.", {}});
                continue;
            }
            parse::Entry e = tree.entries[tid];   // copy the target's resolved signature
            e.name = req.name;
            e.alias_of = tid;
            e.file_id = req.file_id;
            e.tok = req.tok;
            e.def_file_id = -1;
            e.def_tok = -1;
            parse::addEntry(tree, std::move(e));
        }
    }
}

void resolveExpr(parse::Tree& tree, parse::Node& e, diagnostic::Sink& diag,
                 bool unevaluated = false);
void resolveUserCall(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag);
void resolveCallArgs(parse::Tree& tree, parse::Node& s, std::size_t first,
                     std::vector<int> const& cands, std::size_t offset,
                     diagnostic::Sink& diag, bool unevaluated = false);
std::vector<int> methodCandidates(parse::Tree& tree, widen::TypeRef cls,
                                  std::string const& name);
void resolveMethodCallArgs(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag,
                           bool unevaluated = false);

// A function node's per-param `mutable` flags, parallel to the param_types its
// entry records (null params skipped the same way).
std::vector<bool> paramMutables(parse::Node const& fn) {
    std::vector<bool> out;
    for (auto const& p : fn.params)
        if (p) out.push_back(p->is_mutable);
    return out;
}
void resolveStoreTarget(parse::Tree& tree, parse::Node& lv,
                        diagnostic::Sink& diag);
void markLvalueBaseRead(parse::Tree& tree, parse::Node& lv);

// ---- Namespace lookup --------------------------------------------------------
// The global root is namespace frame 0 (the program frame). Its members are the
// file-scope entries (parent_frame_id == 0, not themselves namespace members).
using parse::kGlobalFrame;
// Member-by-frame lookup lives in parse (shared with classify); use it unqualified.
using parse::findMemberDeclared;

int findMemberLive(parse::Tree const& tree, int ns_frame,
                   std::string const& name);

// Bare-name resolution. Qualifiers are always optional, so a bare name resolves
// against (1) the open-namespace chain, innermost first — this is the current
// member's siblings and its enclosing namespaces, plus any `alias Ns;` imports;
// then (2) the ordinary lexical scope (locals, params, file-scope entries),
// innermost first. (1) before (2) means a sibling member shadows an outer name;
// reaching the shadowed outer needs `::`. Returns entry id or -1.
// Like resolveName, but reports an open-namespace-import collision: if the name
// matches distinct members in two different open namespaces (e.g. `alias Bonk1;
// alias Bonk2;` where both define `kOops`), `other` is set to the second match
// so the caller can emit an ambiguity diagnostic. Returns the first match (or
// the lexical match if no namespace match). `other` is -1 when unambiguous.
int resolveNameDetail(parse::Tree const& tree, std::string const& name,
                      int& other) {
    other = -1;
    // A BODY LOCAL — a local, param, field, or nested function of the enclosing
    // function bodies (lexical, not file scope) — is the innermost name: it shadows
    // every class or namespace member, aliased or not, before the member scan can
    // see (or call ambiguous) two members of the same name.
    for (auto it = tree.live_entry_ids.rbegin();
         it != tree.live_entry_ids.rend(); ++it) {
        parse::Entry const& e = tree.entries[*it];
        if (e.name != name || e.owner_ns_frame >= 0) continue;
        if (e.parent_frame_id == kGlobalFrame) continue;
        if (!entryVisible(tree, *it)) continue;   // the visibility rule
        return *it;
    }
    int first = -1;
    for (auto it = tree.open_ns_frames.rbegin();
         it != tree.open_ns_frames.rend(); ++it) {
        int id = findMemberLive(tree, *it, name);
        if (id < 0) continue;
        if (first < 0) {
            first = id;
        } else if (id != first) {
            other = id;
            return first;
        }
    }
    // A class MEMBER (method / member const) is shadowed by a body LOCAL of the
    // same name: a method body is lexically inside the class, so its params,
    // locals, and nested functions take precedence (standard scoping). A bare
    // NAMESPACE member still beats file scope, and only a true body-local (not a
    // file-scope function) shadows a class member.
    bool member_is_class = first >= 0
        && tree.entries[first].owner_ns_frame >= 0
        && parse::classEntryForFrame(tree, tree.entries[first].owner_ns_frame) >= 0;
    if (first >= 0 && !member_is_class) return first;
    for (auto it = tree.live_entry_ids.rbegin();
         it != tree.live_entry_ids.rend(); ++it) {
        parse::Entry const& e = tree.entries[*it];
        if (e.name != name || e.owner_ns_frame >= 0) continue;
        if (!entryVisible(tree, *it)) continue;   // the visibility rule
        if (member_is_class && e.parent_frame_id == kGlobalFrame) continue;
        return *it;
    }
    return first;
}

int resolveName(parse::Tree const& tree, std::string const& name) {
    int other;
    return resolveNameDetail(tree, name, other);
}

// An unknown name hit while resolving an INLINE-LOCAL template instance's
// body, where the name is a TEMPLATE SOURCE's private (stripped at load):
// upgrade the generic unknown-name error to the full cross-TU chain — the
// use site, the local class, the template, the reference, the private
// definition, and the remedy. True = handled; the caller emits nothing.
// `verb` reads as "its body <verb> 'name' here" — "calls" / "references".
bool reportPrivateNameInInline(parse::Tree& tree, std::string const& name,
                               int ref_file, int ref_tok, char const* verb,
                               diagnostic::Sink& diag) {
    if (tree.inline_inst_ctx.empty()) return false;
    auto sp = tree.stripped_privates.find(name);
    if (sp == tree.stripped_privates.end()) return false;
    parse::Tree::InlineInstCtx const& ctx = tree.inline_inst_ctx.back();
    if (ctx.tmpl_entry < 0) return false;
    std::string tname = parse::templateName(tree, ctx.tmpl_entry);
    std::string lname = "?";
    int lfile = -1, ltok = -1;
    auto ci = tree.classes.find(ctx.local_arg);
    if (ci != tree.classes.end()) {
        lname = ci->second.name;
        lfile = ci->second.def_file_id;
        ltok = ci->second.def_tok;
    }
    diagnostic::report(diag, {ctx.use_file, ctx.use_tok,
        "Cannot instantiate '" + tname + "' with the local type '" + lname
        + "': the template uses a name private to its source; "
        "this would fail at link.",
        {{lfile, ltok, "local class '" + lname + "' declared here"},
         {tree.entries[ctx.tmpl_entry].file_id, tree.entries[ctx.tmpl_entry].tok,
          "'" + tname + "' declared here"},
         {ref_file, ref_tok,
          "its body " + std::string(verb) + " '" + name + "' here"},
         {sp->second.file_id, sp->second.name_tok,
          "'" + name + "' is defined here, private to the template's source. "
          "note: declare '" + name + "' or class '" + lname
          + "' in a header file to make them public."}}});
    return true;
}

// Does any entry exist as a namespace member of the given name? Used to choose
// "needs a qualifier" over "unresolved" when a bare lookup fails.
bool namespaceMemberExists(parse::Tree const& tree, std::string const& name) {
    for (parse::Entry const& e : tree.entries) {
        if (e.owner_ns_frame >= 0 && e.name == name) return true;
    }
    return false;
}

// Is `ns_frame` the member frame of an ENUM? (An enum's namespace facet carries the
// enum's type; a plain namespace carries none.)
bool isEnumFrame(parse::Tree const& tree, int ns_frame) {
    if (ns_frame < 0) return false;
    for (parse::Entry const& ns : tree.entries) {
        if (ns.kind == parse::EntryKind::kNamespace && ns.ns_frame_id == ns_frame
            && ns.slids_type != widen::kNoType)
            return true;
    }
    return false;
}

// Does any enum have a member of the given name? Such a name may be spelled bare in
// ENUM CONTEXT, so its "needs a qualifier" says so.
bool enumMemberExists(parse::Tree const& tree, std::string const& name) {
    for (parse::Entry const& e : tree.entries) {
        if (e.kind == parse::EntryKind::kConst && e.name == name
            && isEnumFrame(tree, e.owner_ns_frame))
            return true;
    }
    return false;
}

// Find a member `name` in namespace frame `ns_frame` among LIVE entries (so a
// member that has dropped out of scope is not found). Returns entry id or -1.
int findMemberLive(parse::Tree const& tree, int ns_frame,
                   std::string const& name) {
    for (int id : tree.live_entry_ids) {
        parse::Entry const& e = tree.entries[id];
        if (e.name != name) continue;
        if (!entryVisible(tree, id)) continue;   // the visibility rule
        if (ns_frame == kGlobalFrame) {
            if (e.parent_frame_id == kGlobalFrame && e.owner_ns_frame < 0) return id;
        } else if (e.owner_ns_frame == ns_frame) {
            return id;
        }
    }
    return -1;
}

// Is `ns_frame` the member frame of a template INSTANCE, or nested anywhere
// inside one — an enum facet of an instance's enum, or a plain NESTED class
// of a flavor (`A<int>:N:kN` — N's own name is bare; its OWNER is the
// flavor)? Walks owner frames upward, asking each class on the way.
bool frameInsideInstance(parse::Tree const& tree, int ns_frame) {
    int guard = 32;
    while (ns_frame >= 0 && ns_frame != kGlobalFrame && guard-- > 0) {
        int cid = parse::classEntryForFrame(tree, ns_frame);
        if (cid >= 0) {
            if (tree.entries[cid].name.find('<') != std::string::npos)
                return true;
            ns_frame = tree.entries[cid].owner_ns_frame;   // nested: ask the owner
            continue;
        }
        int owner = -1;   // the entry owning this frame; hop to ITS owner frame
        for (parse::Entry const& e : tree.entries) {
            if (e.ns_frame_id == ns_frame) { owner = e.owner_ns_frame; break; }
        }
        ns_frame = owner;
    }
    return false;
}

// Member lookup for the qualified-name walkers: live first, and for a frame
// inside a template INSTANCE, fall back to the DECLARED member set. The
// instance memo is TU-wide (any spelling anywhere reaches the same flavor),
// but its members' liveness was published in the scope that first minted it
// and dies with that scope's frame — a flavor minted inside one function must
// still answer `Kit<int>:Sub` (and `Kit<int>:E:eTwo`, one frame deeper) from
// another. Namespaces and plain classes keep pure liveness (their scope rules
// are the point).
int findMemberLiveOrInstance(parse::Tree const& tree, int ns_frame,
                             std::string const& name) {
    int id = findMemberLive(tree, ns_frame, name);
    if (id >= 0) return id;
    if (frameInsideInstance(tree, ns_frame))
        return findMemberDeclared(tree, ns_frame, name);
    return -1;
}


// Human-readable form of a qualifier chain (e.g. "Space:Nested", or "::" for a
// bare global qualifier) for the leaf "has no member" diagnostic.
std::string qualPrefixText(std::vector<std::string> const& segments, bool global,
                           std::size_t count) {
    std::string s;
    for (std::size_t i = 0; i < count; ++i) {
        if (!s.empty()) s += ":";
        s += segments[i];
    }
    if (s.empty()) return global ? "::" : "";
    return s;
}

// The RESOLVED spelling of a namespace/class/enum frame ("slids:stdc"), walking each
// owner's owner_ns_frame outward; a frame declared in a function body stops there.
// A diagnostic names what the qualifier reached, not what was written (an `alias Ns;`
// import can make `stdc` mean `slids:stdc`). Empty if no entry owns the frame.
std::string frameQualText(parse::Tree const& tree, int frame) {
    std::string s;
    for (std::size_t depth = 0; frame >= 0 && depth < tree.entries.size(); ++depth) {
        int owner = -1;
        for (std::size_t id = 0; id < tree.entries.size(); ++id) {
            parse::Entry const& e = tree.entries[id];
            if ((e.kind == parse::EntryKind::kNamespace
                 || e.kind == parse::EntryKind::kClass)
                && e.ns_frame_id == frame) {
                owner = static_cast<int>(id);
                break;
            }
        }
        if (owner < 0) break;
        parse::Entry const& e = tree.entries[owner];
        s = s.empty() ? e.name : e.name + ":" + s;
        frame = e.owner_ns_frame;
    }
    return s;
}

// The qualifier's text for a diagnostic: the resolved frame's spelling, else the
// written segments (e.g. "::" for a bare global qualifier).
std::string resolvedQualText(parse::Tree const& tree, int frame,
                             std::vector<std::string> const& segments, bool global,
                             std::size_t count) {
    std::string s = frameQualText(tree, frame);
    return s.empty() ? qualPrefixText(segments, global, count) : s;
}

// The namespace/class frame a segment entry names, or -1 if the entry is not a
// frame root. A namespace and a class both expose their member set via
// ns_frame_id; a type-alias to a class (or namespace/enum) sees through to that
// frame (so `alias Time = Space; Time:Count` resolves).
int entryNamespaceFrame(parse::Tree const& tree, int id) {
    if (id < 0) return -1;
    parse::Entry const& e = tree.entries[id];
    if (e.kind == parse::EntryKind::kNamespace
        || e.kind == parse::EntryKind::kClass) {
        return e.ns_frame_id;
    }
    if (e.kind == parse::EntryKind::kAlias) {
        widen::TypeRef leaf = widen::deepStrip(e.slids_type);
        if (widen::form(leaf) == widen::Type::Form::kSlid) {
            return entryNamespaceFrame(tree, resolveName(tree, widen::get(leaf).name));
        }
    }
    return -1;
}

// A failed member lookup in a LISTLESS flavor's frame: when the name was
// STRIPPED from the clone (a field, a method, or a member depending on the
// unbound list), the failure gets the RULE and the remedy, not the generic
// "no member". Returns true when it reported. The one message for every
// qualified-lookup site, so all spellings word identically.
bool reportListlessStripped(parse::Tree& tree, int frame,
                            std::string const& name, int file_id, int tok,
                            diagnostic::Sink& diag) {
    auto it = tree.listless_stripped.find(frame);
    if (it == tree.listless_stripped.end()) return false;
    if (!it->second.second.count(name)) return false;
    diagnostic::report(diag, {file_id, tok,
        "'" + name + "' depends on '" + it->second.first
        + "'s template parameters, which the empty list '<>' does not bind; "
        "qualify with a real type-argument list ('" + it->second.first
        + "<...>:" + name + "').", {}});
    return true;
}

// Walk a chain of namespace segments to the frame it names. `segments`/`toks`
// are parallel; each segment must resolve to a namespace or class. The caret
// lands on the offending segment's token, and the message names the chain
// resolved so far — the SOLE chain walker, shared by qualified refs, inline
// member decls, and bare aliases, so all three word identically. Returns -1 on a
// diagnosed error. A segment carrying a type-arg list (`Kit<int>:...`) names a
// class-template INSTANCE: the qualified prefix resolves as a type use — the
// same kTmplUse arm every use site rides, memoized, so a qualifier MINTS the
// flavor exactly like any other use — and the walk continues in the instance's
// member frame.
int resolveNamespaceSegments(parse::Tree& tree,
                             std::vector<std::string> const& segments,
                             std::vector<int> const& toks, bool global,
                             int file_id, diagnostic::Sink& diag) {
    // The qualified-prefix spelling through segment `upto`, resolved as a type
    // (`Spc:Kit<int>` -> the flavor's kSlid), then bridged to its frame.
    // The one type -> frame bridge: resolve `t` as a type use (a template
    // instance MINTS its flavor here) and return the class frame it names, or
    // -1. `reported` is set when the resolve itself diagnosed.
    auto typeFrame = [&](widen::TypeRef t, std::size_t at, bool& reported) -> int {
        std::set<std::string> visiting;
        widen::TypeRef r = resolveTypeRef(tree, t, visiting, reported,
                                          file_id, toks[at], diag);
        if (reported) return -1;
        int cid = parse::classEntryForType(tree, widen::deepStrip(r));
        return cid < 0 ? -1 : tree.entries[cid].ns_frame_id;
    };
    auto instanceFrame = [&](std::size_t upto) -> int {
        std::string spelling;
        if (global) spelling = "::";
        for (std::size_t k = 0; k <= upto; ++k) {
            if (k) spelling += ":";
            spelling += segments[k];
        }
        bool reported = false;
        int frame = typeFrame(widen::intern(spelling), upto, reported);
        if (reported) return -1;
        if (frame < 0) {
            diagnostic::report(diag, {file_id, toks[upto],
                "'" + spelling + "' is not a class-template instance.", {}});
            return -1;
        }
        return frame;
    };
    // A segment naming an ALIAS whose target is not a plain class/namespace
    // name — `alias BlocMap = Map<K, V>; BlocMap:MapIter` — resolves the alias's
    // type through the same bridge, so an aliased instance qualifies exactly
    // like its spelled-out list. -2 = diagnosed; -1 = not a frame (caller
    // reports).
    auto aliasFrame = [&](int entry_id, std::size_t i) -> int {
        if (entry_id < 0
            || tree.entries[entry_id].kind != parse::EntryKind::kAlias) {
            return -1;
        }
        bool reported = false;
        int frame = typeFrame(tree.entries[entry_id].slids_type, i, reported);
        return reported ? -2 : frame;
    };
    // A segment naming a class-template PATTERN owns no frame: only a FLAVOR
    // has members to look inside, so a pattern qualifier must carry a list —
    // a real one, or the empty `<>` (the listless flavor) for the members
    // with no dependency on the list. The bare-pattern spelling is an error.
    auto patternRejects = [&](int entry_id, std::size_t i) -> bool {
        if (entry_id < 0
            || tree.entries[entry_id].kind != parse::EntryKind::kClass
            || !tree.entries[entry_id].is_template) {
            return false;
        }
        diagnostic::report(diag, {file_id, toks[i],
            "Class template '" + segments[i]
            + "' requires a type-argument list to reach its members ('"
            + segments[i] + "<...>:member'; '" + segments[i]
            + "<>:member' reaches the members that do not depend on the "
            "list).", {}});
        return true;
    };
    int cur;
    std::size_t i;
    if (global) {
        cur = kGlobalFrame;
        i = 0;
    } else if (segments[0].find('<') != std::string::npos) {
        cur = instanceFrame(0);
        if (cur < 0) return -1;
        i = 1;
    } else {
        int id = resolveName(tree, segments[0]);
        int frame = entryNamespaceFrame(tree, id);
        if (frame < 0) frame = aliasFrame(id, 0);
        if (frame == -2) return -1;
        if (frame < 0) {
            if (!patternRejects(id, 0) && !diagnostic::hasErrors(diag)) {
                diagnostic::report(diag, {file_id, toks[0],
                    "'" + segments[0] + "' is not a namespace.", {}});
            }
            return -1;
        }
        cur = frame;
        i = 1;
    }
    for (; i < segments.size(); ++i) {
        if (segments[i].find('<') != std::string::npos) {
            cur = instanceFrame(i);   // the full prefix re-resolves (memoized)
            if (cur < 0) return -1;
            continue;
        }
        int id = findMemberLiveOrInstance(tree, cur, segments[i]);
        int frame = entryNamespaceFrame(tree, id);
        if (frame < 0) frame = aliasFrame(id, i);
        if (frame == -2) return -1;
        if (frame < 0) {
            if (!patternRejects(id, i) && !diagnostic::hasErrors(diag)) {
                if (!reportListlessStripped(tree, cur, segments[i],
                                            file_id, toks[i], diag)) {
                    diagnostic::report(diag, {file_id, toks[i],
                        "'" + segments[i] + "' is not a namespace member of '"
                        + resolvedQualText(tree, cur, segments, global, i) + "'.", {}});
                }
            }
            return -1;
        }
        cur = frame;
    }
    return cur;
}

// Resolve a qualified reference (ident or call) to its target entry id, or -1
// on a diagnosed error. The qualifier names the namespace; node.name is the
// member looked up within it.
int resolveQualifiedRef(parse::Tree& tree, parse::Node& node,
                        diagnostic::Sink& diag) {
    int frame = resolveNamespaceSegments(tree, node.qualifier, node.qualifier_toks,
                                         node.global_qualified, node.file_id, diag);
    if (frame < 0) return -1;
    int id = findMemberLiveOrInstance(tree, frame, node.name);
    if (id >= 0) return id;
    if (findMemberDeclared(tree, frame, node.name) >= 0) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "'" + node.name + "' is not visible from this scope.", {}});
        return -1;
    }
    if (reportListlessStripped(tree, frame, node.name, node.file_id,
                               node.name_tok, diag)) {
        return -1;
    }
    std::string prefix = resolvedQualText(tree, frame, node.qualifier,
                                        node.global_qualified, node.qualifier.size());
    diagnostic::report(diag, {node.file_id, node.name_tok,
        "'" + prefix + "' has no member '" + node.name + "'.", {}});
    return -1;
}

bool isQualified(parse::Node const& n) {
    return n.global_qualified || !n.qualifier.empty();
}

// Split a qualified spelling into its `:` segments, ANGLE-AWARE: a `:` inside
// a type-arg group or tuple parens (`Kit<Spc:T>:Sub`) belongs to the segment,
// not the chain — an instance-qualifier segment keeps its whole `Name<args>`
// spelling. A leading `::` sets `global`. The one splitter for every spelling-
// level qualified-name consumer (resolveQualifiedType, lookupAliasTemplateEntry).
void splitQualifiedSpelling(std::string const& base,
                            std::vector<std::string>& segs, bool& global) {
    global = false;
    std::size_t i = 0;
    if (base.size() >= 2 && base[0] == ':' && base[1] == ':') {
        global = true;
        i = 2;
    }
    std::string cur;
    int depth = 0;
    for (; i < base.size(); ++i) {
        char c = base[i];
        if (c == '<' || c == '(') depth++;
        else if (c == '>' || c == ')') depth--;
        if (c == ':' && depth == 0) { segs.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    segs.push_back(cur);
}

// Resolve a namespace-qualified type spelling (`Space:Dir`, `::A:B:Type`) to its
// underlying type. The leading segments name a namespace path; the final segment
// must be a type living there — today an enum (a kNamespace carrying a non-empty
// slids_type underlying). Returns the underlying, or "" with `reported` set after
// a diagnostic. When `seg_toks` is supplied (parse captured per-segment tokens)
// each segment's caret lands on its own token; otherwise every segment falls back
// to `tok` (the decl's type position), since a type spelling carries no tokens.
std::string resolveQualifiedType(parse::Tree& tree, std::string const& base,
                                 int file_id, int tok, bool& reported,
                                 diagnostic::Sink& diag,
                                 std::vector<int> const* seg_toks,
                                 widen::TypeRef* out_handle) {
    std::vector<std::string> segs;
    bool global = false;
    splitQualifiedSpelling(base, segs, global);
    // Use the real per-segment tokens when parse captured them (and they align
    // with the segments); otherwise point every segment at the flat decl token.
    std::vector<int> toks =
        (seg_toks && seg_toks->size() == segs.size())
            ? *seg_toks
            : std::vector<int>(segs.size(), tok);
    // Walk all but the last segment as a namespace path; look the last up there.
    std::vector<std::string> path(segs.begin(), segs.end() - 1);
    std::vector<int> ptoks(toks.begin(), toks.end() - 1);
    int frame = resolveNamespaceSegments(tree, path, ptoks, global, file_id, diag);
    if (frame < 0) { reported = true; return ""; }
    int id = findMemberLiveOrInstance(tree, frame, segs.back());
    // A member type is an enum facet (a kNamespace carrying a non-empty underlying),
    // a member type-alias (`Space:Float`), or a hoisted CLASS (`Outer:Inner`). The
    // caller re-wraps with the written qualified name as label. CRITICAL: a class's
    // identity rides its def_id, which a spelling cannot carry — so out_handle
    // returns the real underlying HANDLE; the caller MUST use it (never re-intern
    // the returned spelling, which would lose the def_id).
    bool is_enum_facet = id >= 0
        && tree.entries[id].kind == parse::EntryKind::kNamespace
        && tree.entries[id].slids_type != widen::kNoType;
    bool is_member_alias = id >= 0
        && tree.entries[id].kind == parse::EntryKind::kAlias;
    // A member TEMPLATE alias used BARE — its slids_type is the marker PATTERN,
    // which must never leak through the plain-alias path. The use needs arguments
    // (the argumented form routes through resolveTypeRef's kTmplUse arm instead).
    if (is_member_alias && tree.entries[id].is_template) {
        diagnostic::report(diag, {file_id, toks.back(),
            "Template alias '" + base + "' needs a type-argument list.", {}});
        reported = true;
        return "";
    }
    bool is_member_class = id >= 0
        && tree.entries[id].kind == parse::EntryKind::kClass;
    if (!is_enum_facet && !is_member_alias && !is_member_class) {
        if (!reportListlessStripped(tree, frame, segs.back(), file_id,
                                    toks.back(), diag)) {
            diagnostic::report(diag, {file_id, toks.back(),
                "'" + segs.back() + "' is not a type in '"
                + resolvedQualText(tree, frame, segs, global, segs.size() - 1) + "'.", {}});
        }
        reported = true;
        return "";
    }
    widen::TypeRef under = widen::deepStrip(tree.entries[id].slids_type);
    if (out_handle) *out_handle = under;
    return widen::spell(under);
}

int lookupAliasTemplateEntry(parse::Tree& tree, std::string const& name,
                             int file_id, int tok, diagnostic::Sink& diag,
                             bool& reported) {
    if (name.find(':') == std::string::npos) return resolveName(tree, name);
    std::vector<std::string> segs;
    bool global = false;
    splitQualifiedSpelling(name, segs, global);
    std::vector<std::string> path(segs.begin(), segs.end() - 1);
    std::vector<int> ptoks(path.size(), tok);
    int frame = resolveNamespaceSegments(tree, path, ptoks, global, file_id, diag);
    if (frame < 0) { reported = true; return -1; }
    return findMemberLiveOrInstance(tree, frame, segs.back());
}

// Bind each template type parameter as an alias to its kTmplParamDefId marker
// leaf in the CURRENT (caller-pushed) frame. Shared by function-template and
// alias-template pattern building.
void bindTypeParamMarkers(parse::Tree& tree, parse::Node const& node) {
    for (std::size_t i = 0; i < node.type_params.size(); i++) {
        parse::Entry a;
        a.kind = parse::EntryKind::kAlias;
        a.name = node.type_params[i];
        a.slids_type = widen::internSlid(node.type_params[i], {},
                                         widen::kTmplParamDefId);
        a.file_id = node.file_id;
        a.tok = i < node.type_param_toks.size() ? node.type_param_toks[i]
                                                : node.name_tok;
        parse::addEntry(tree, std::move(a));
    }
}

// Does `t` carry one of `names` as a leaf name anywhere — an unknown kSlid
// leaf, or a kTmplUse head/argument? Returns the first one found, or "".
// (The walk only reads — nothing interns.) Serves the listless flavor's
// dependency scan: a member whose spelling reaches an unbound list parameter.
std::string findUnknownLeafNamed(widen::TypeRef t,
                                 std::vector<std::string> const& names) {
    using F = widen::Type::Form;
    widen::Type const& ty = widen::get(t);
    switch (ty.form) {
        case F::kPointer:
        case F::kIterator: return findUnknownLeafNamed(ty.pointee, names);
        case F::kArray:    return findUnknownLeafNamed(ty.elem, names);
        case F::kAlias:
        case F::kConst:    return findUnknownLeafNamed(ty.underlying, names);
        case F::kFunction: {
            std::string r = findUnknownLeafNamed(ty.elem, names);
            if (!r.empty()) return r;
        }
            [[fallthrough]];
        case F::kTuple:
        case F::kTmplUse:
            for (auto s : ty.slots) {
                std::string f = findUnknownLeafNamed(s, names);
                if (!f.empty()) return f;
            }
            return "";
        case F::kSlid:
            for (auto const& n : names) if (ty.name == n) return n;
            return "";
        case F::kNone:
        case F::kPrimitive:
        case F::kVoid:
        case F::kAnyptr:
            return "";
    }
    return "";
}

widen::TypeRef ensureAliasTemplatePattern(parse::Tree& tree, int entry_id,
                                          std::set<std::string>& visiting,
                                          bool& reported, diagnostic::Sink& diag) {
    auto it = tree.templates.find(entry_id);
    if (it == tree.templates.end()) return widen::kNoType;
    parse::TemplateInfo& ti = it->second;
    if (ti.pattern_built) return tree.entries[entry_id].slids_type;
    ti.pattern_built = true;   // set BEFORE resolving: a self-reference re-enters
                               // and must not rebuild (the cycle check reports it)
    parse::Node& node = *ti.def;
    // NEVER hold an Entry& across this build — bindTypeParamMarkers and the
    // recursive resolution addEntry, and tree.entries may REALLOCATE (the entry
    // is re-indexed at each touch instead; this was a dangling-write bug).
    std::string alias_name = tree.entries[entry_id].name;
    // The alias's own name joins the cycle set for the build, so a self-
    // referential target (`alias Cyc<T> = Cyc<T>^;`) reports the CYCLE, not an
    // unknown-type fallout. (Erased only if inserted here — a use-site arm may
    // already hold it.)
    bool inserted = visiting.insert(alias_name).second;
    parse::pushFrame(tree);
    bindTypeParamMarkers(tree, node);
    widen::TypeRef pat = resolveTypeRef(tree, node.return_type, visiting, reported,
                                        node.file_id, node.name_tok, diag);
    parse::popFrame(tree);
    if (inserted) visiting.erase(alias_name);
    if (!reported) requireKnownType(tree, pat, node.file_id, node.name_tok, diag);
    tree.entries[entry_id].slids_type = pat;
    return pat;
}

// Mark an alias decl carrying a template-list as an ALIAS TEMPLATE: flag its
// entry, record the def node in tree.templates. The target stays raw on the
// entry until ensureAliasTemplatePattern builds the pattern (lazily at the first
// use, or at the scope's validate point — whichever comes first).
void registerAliasTemplate(parse::Tree& tree, parse::Node& node) {
    if (node.resolved_entry_id < 0) return;
    tree.entries[node.resolved_entry_id].is_template = true;
    parse::TemplateInfo ti;
    ti.def = &node;
    tree.templates[node.resolved_entry_id] = std::move(ti);
}

// The validate-point wrapper: build (and thereby check) the pattern now.
void validateAliasTemplate(parse::Tree& tree, parse::Node& node,
                           diagnostic::Sink& diag) {
    if (node.resolved_entry_id < 0) return;
    std::set<std::string> visiting;
    bool reported = false;
    ensureAliasTemplatePattern(tree, node.resolved_entry_id, visiting, reported,
                               diag);
}

// ---- Namespace registration -------------------------------------------------
void resolveFunctionBody(parse::Tree& tree, parse::Node& fn,
                         diagnostic::Sink& diag, bool nested = false,
                         bool signature_resolved = false);
void resyncMungedParams(parse::Tree& tree, parse::Node& node);
void registerLocalClasses(parse::Tree& tree,
                          std::vector<std::unique_ptr<parse::Node>>& stmts,
                          diagnostic::Sink& diag);
void registerScopeNames(parse::Tree& tree, parse::Node& node, int frame,
                        std::vector<parse::Node*>& classes, diagnostic::Sink& diag);
void registerClassBody(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag);
void registerClassTemplate(parse::Tree& tree, parse::Node& node,
                           std::vector<std::unique_ptr<parse::Node>>* host_list,
                           int owner, diagnostic::Sink& diag);
void snapshotTemplate(parse::Tree& tree, parse::Node& node,
                      diagnostic::Sink& diag);
void checkClassCyclesAndNeeds(parse::Tree& tree, std::vector<parse::Node*> const& classes,
                              diagnostic::Sink& diag);
void resolveScopeBodies(parse::Tree& tree, parse::Node& node, bool isClass,
                        diagnostic::Sink& diag);
void resolveScopeTypes(parse::Tree& tree, parse::Node& node, bool isClass,
                       diagnostic::Sink& diag);
void registerEnum(parse::Tree& tree, parse::Node& node, int parent_ns,
                  diagnostic::Sink& diag);
void resolveEnumMemberInits(parse::Tree& tree, parse::Node& node,
                            diagnostic::Sink& diag);

// Report any local in `body_locals` never read: "Unused local variable 'x'." if
// it was never written (a1 — declared and ignored), else "Local variable 'x'
// set but never used." (a2 — a value was computed and discarded). Caret at the
// decl. Gated by the caller on hasErrors so a value-before-init / dup diagnostic
// isn't trailed by spurious unused reports. Shared by the per-function and
// per-block scope exits.
// A type whose ctor/dtor hooks run on construction/destruction — a hook-bearing
// class, OR an array / tuple that CONTAINS one (the elements' hooks fire). Such a
// value is USED by its mere existence, so the unused-local sweep must skip it.
bool typeHasHooks(widen::TypeRef t) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(t);
    F f = widen::form(s);
    if (f == F::kSlid)  return widen::get(s).needs_ctor || widen::get(s).needs_dtor;
    if (f == F::kArray) return typeHasHooks(widen::get(s).elem);
    if (f == F::kTuple) {
        for (widen::TypeRef slot : widen::get(s).slots)
            if (typeHasHooks(slot)) return true;
    }
    return false;
}

void sweepUnusedLocals(parse::Tree& tree, diagnostic::Sink& diag) {
    if (diagnostic::hasErrors(diag)) return;
    for (int id : tree.body_locals) {
        if (tree.read_locals.count(id) > 0) continue;
        parse::Entry const& e = tree.entries[id];
        // A class instance with a constructor / destructor is USED by its mere
        // existence — the hooks run at construction / scope exit (the demo
        // `{ CtorDtor cd1(1); ... }` is exactly this); likewise an array / tuple
        // of such a class. Don't flag it as unused.
        if (typeHasHooks(e.slids_type)) continue;
        bool was_set = tree.initialized_locals.count(id) > 0
                    || tree.assigned_arrays.count(id) > 0;
        diagnostic::report(diag, {e.file_id, e.tok,
            was_set ? "Local variable '" + e.name + "' set but never used."
                    : "Unused local variable '" + e.name + "'.", {}});
    }
}

// Find an existing namespace named `name` to reopen. For a top-level namespace
// (parent_ns == global) this is a lexical lookup so a locally-opened namespace
// reopens correctly; for a nested namespace it is a member lookup in the parent.
// Returns its ns_frame_id, or -1 if none exists (caller creates one). Sets
// `collision` if a non-namespace of that name blocks the open.
int findExistingNamespace(parse::Tree const& tree, std::string const& name,
                          int parent_ns, bool& collision) {
    collision = false;
    int id;
    if (parent_ns == kGlobalFrame) {
        id = -1;
        for (auto it = tree.live_entry_ids.rbegin();
             it != tree.live_entry_ids.rend(); ++it) {
            parse::Entry const& e = tree.entries[*it];
            if (e.name == name && e.owner_ns_frame < 0) { id = *it; break; }
        }
    } else {
        id = findMemberDeclared(tree, parent_ns, name);
    }
    if (id < 0) return -1;
    if (tree.entries[id].kind != parse::EntryKind::kNamespace) {
        collision = true;
        return -1;
    }
    return tree.entries[id].ns_frame_id;
}

// Open (or reopen) the namespace `name` whose parent namespace is `parent_ns`.
// Returns its ns_frame_id. A fresh open allocates an id and adds a kNamespace
// name entry at the current lexical frame (so a locally-opened namespace pops
// with its scope). Members added under the returned frame inherit the current
// lexical lifetime.
int openNamespace(parse::Tree& tree, std::string const& name, int name_tok,
                  int file_id, int parent_ns, diagnostic::Sink& diag,
                  std::string const& enum_underlying = "") {
    bool collision = false;
    int existing = findExistingNamespace(tree, name, parent_ns, collision);
    if (existing >= 0) {
        // A re-opening: record its file, so the namespace is visible wherever ANY
        // opening is (parse::entryVisibleAt) — not only where the first opener is.
        if (file_id >= 0)
            for (auto& e : tree.entries)
                if (e.kind == parse::EntryKind::kNamespace && e.ns_frame_id == existing) {
                    if (e.file_id != file_id
                        && std::find(e.opening_files.begin(), e.opening_files.end(),
                                     file_id) == e.opening_files.end())
                        e.opening_files.push_back(file_id);
                    break;
                }
        return existing;
    }
    if (collision) {
        diagnostic::report(diag, {file_id, name_tok,
            "'" + name + "' is already declared and is not a namespace.", {}});
        return -1;
    }
    int fid = parse::allocFrameId(tree);
    parse::Entry e;
    e.kind = parse::EntryKind::kNamespace;
    e.name = name;
    e.ns_frame_id = fid;
    e.owner_ns_frame = (parent_ns == kGlobalFrame) ? -1 : parent_ns;
    e.slids_type = widen::internOrNone(enum_underlying);   // set → enum (doubles as a type)
    e.file_id = file_id;
    e.tok = name_tok;
    parse::addEntry(tree, std::move(e));
    return fid;
}

// Every member kind a namespace/class body may hold (parse emits only these). The
// scope phases assert this at each member (NO silent defaults — an unhandled kind is
// a parse/compiler bug, not a quiet skip), then handle the kinds relevant to that
// phase and legitimately no-op the rest (e.g. an alias has no BODY). A non-const
// var-decl member would be a GLOBAL — parse rejects it today; when globals land
// (Phase 8) they get explicit handling, so the assert flags the gap loudly.
bool isScopeMember(parse::Node const& m) {
    return m.kind == parse::Kind::kClassDef
        || m.kind == parse::Kind::kNamespaceDecl
        || m.kind == parse::Kind::kEnumDecl
        || m.kind == parse::Kind::kAliasDecl
        || m.kind == parse::Kind::kFunctionDef
        || m.kind == parse::Kind::kFunctionDecl
        || (m.kind == parse::Kind::kVarDeclStmt && (m.is_const || m.is_global));
}

// The BODY phase for ONE scope (a namespace, a class, or — recursing — either
// nested in the other to any depth), with its frame OPEN. Resolves, in member
// order: a class's field-default exprs and its const/enum-member inits; every
// member FUNCTION body (method/ctor/dtor for a class, or a free function for a
// namespace — signature types already resolved in resolveScopeTypes); recurses into
// nested namespace AND class through THIS routine. Names/types/cycle already ran
// in the registration phases, so a member body forward-references freely. One
// routine for all three contexts replaces resolveNamespaceBodies +
// resolveClassMemberBodies + the bundled resolveClassMemberInits/FieldDefaults +
// the kClassDef/kNamespaceDecl cross-arms.
// A DERIVED class (node.text = base name) opens its base's member frame so base
// members (alias/const/enum/method) resolve BARE in the derived — the base is the
// unnamed first field. Returns the base's ns_frame, or -1. Opened BELOW the derived's
// own frame so derived members shadow base members; the WHOLE base chain (immediate
// base, its base, ...) is opened, deepest-ancestor-first so a nearer base shadows a
// farther one. Returns the number of frames pushed (to pop).
// A RE-OPEN's class (it spells no base of its own), else null.
parse::ClassInfo const* reopenedClass(parse::Tree const& tree, parse::Node const& node) {
    if (node.kind != parse::Kind::kClassDef || !node.is_reopen || !node.text.empty())
        return nullptr;
    auto it = tree.classes.find(widen::strip(node.return_type));
    return it == tree.classes.end() ? nullptr : &it->second;
}

// The base spelling an opening's bodies resolve under: its own head's, or — for a
// re-open, which states none — the class's PRIMARY head's. Every opening of a derived
// class sees the same base chain (bare inherited statics, the `Base:` reframe).
std::string openingBaseSpelling(parse::Tree const& tree, parse::Node const& node) {
    if (parse::ClassInfo const* ci = reopenedClass(tree, node)) return ci->base_spelling;
    return node.text;
}

int pushBaseChain(parse::Tree& tree, parse::Node const& node) {
    if (node.kind != parse::Kind::kClassDef) return 0;
    parse::ClassInfo const* reopened = reopenedClass(tree, node);
    std::string const spelling = openingBaseSpelling(tree, node);
    if (spelling.empty()) return 0;
    widen::TypeRef base_type = widen::kNoType;
    // A USURPER is registered under the very name it derives from, so resolving the
    // base SPELLING here would find the usurper itself — read the pre-resolved
    // `_$base` handle instead (the else arm below).
    int id = node.is_usurper ? -1 : resolveName(tree, spelling);
    if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kClass
        && !tree.entries[id].is_template) {
        base_type = tree.entries[id].slids_type;
    } else if (reopened) {
        // A re-open has no `_$base` param: read the class's own (resolved) base.
        base_type = widen::strip(parse::baseTypeOf(*reopened));
        if (widen::form(base_type) != widen::Type::Form::kSlid) return 0;
    } else {
        // A template-INSTANCE base (`Vec<int> : Der`): the spelling is no entry
        // name — read the `_$base` field's RESOLVED type instead (kNoType until
        // the TYPES phase resolves it; the BODY phase, which needs the chain
        // open, runs after).
        for (auto const& p : node.params) {
            if (p && p->name == "_$base") {
                base_type = widen::strip(p->return_type);
                break;
            }
        }
        if (widen::form(base_type) != widen::Type::Form::kSlid) return 0;
    }
    // derived frame first, then each base frame (most-derived first)
    std::vector<int> frames = parse::classAndBaseFrames(tree, base_type);
    for (auto it = frames.rbegin(); it != frames.rend(); ++it)  // deepest pushed first
        tree.open_ns_frames.push_back(*it);
    return (int)frames.size();
}

// ---- ENUM CONTEXT ------------------------------------------------------------
// "Simplified enums in context" (canon enum.sl): a bare member name reads against
// the enum its TARGET is typed with — `Lang l = kC;`, `l = kSlids;`, a param /
// field default, `return kC;`, a switch's labels, a comparison's other operand.
// FALLBACK ONLY: the context is consulted where ordinary lookup found NOTHING and
// would report "needs a namespace qualifier" — so nothing that resolves today
// changes meaning, and `int x = kMix;` still needs its qualifier (or an
// `alias Enum;`). Resolve is the stage because members are consts that constfold
// substitutes right after (switch labels and folded inits depend on that).

// The class-template FLAVOR a segment spells (`Box<int>`): the live entry by
// that name (its own body sees it), else any flavor entry carrying it — a use
// site may sit outside the scope that minted it. Quiet, and never mints.
int flavorEntryForSegment(parse::Tree& tree, std::string const& seg) {
    int id = resolveName(tree, seg);
    if (id >= 0) return id;
    for (std::size_t i = 0; i < tree.entries.size(); i++) {
        parse::Entry const& e = tree.entries[i];
        if (e.kind == parse::EntryKind::kClass && !e.tmpl_args.empty() && e.name == seg)
            return static_cast<int>(i);
    }
    return -1;
}

// The enum namespace frame a declared spelling names (`Lang`, `Geo:Dir`,
// `Box<int>:Color`), or -1 for anything else. Quiet: a label that doesn't
// resolve here is no context.
int enumFrameForLabel(parse::Tree& tree, std::string const& label) {
    if (label.empty() || label.compare(0, 2, "::") == 0) return -1;
    // Split on the colons OUTSIDE a type-argument list (`Kit<Geo:Dir>:Color`).
    std::vector<std::string> segs;
    std::size_t start = 0;
    int depth = 0;
    for (std::size_t i = 0; i < label.size(); i++) {
        char c = label[i];
        if (c == '<') depth++;
        else if (c == '>') depth--;
        else if (c == ':' && depth == 0) {
            segs.push_back(label.substr(start, i - start));
            start = i + 1;
        }
    }
    segs.push_back(label.substr(start));
    int id = -1;
    int cur = -1;
    for (std::size_t i = 0; i < segs.size(); i++) {
        if (segs[i].empty()) return -1;
        bool inst = segs[i].find('<') != std::string::npos;
        if (inst && cur >= 0) return -1;   // a nested flavor qualifier: no context
        id = inst ? flavorEntryForSegment(tree, segs[i])
           : (cur < 0) ? resolveName(tree, segs[i])
           : findMemberLiveOrInstance(tree, cur, segs[i]);
        if (id < 0) return -1;
        if (i + 1 < segs.size()) {
            cur = entryNamespaceFrame(tree, id);
            if (cur < 0) return -1;
        }
    }
    parse::Entry const& e = tree.entries[id];
    if (e.kind != parse::EntryKind::kNamespace || e.slids_type == widen::kNoType)
        return -1;   // a namespace, class, alias — not an enum facet
    return e.ns_frame_id;
}

// The enum frame a resolved TYPE names. An enum-typed declaration keeps its type
// as a transparent alias node carrying the enum's spelling over the underlying
// (that is what ##type(var) reports), so peel the alias layers and try each
// name; a plain / erased type names nothing.
int enumFrameForType(parse::Tree& tree, widen::TypeRef t) {
    int guard = 8;
    while (t != widen::kNoType && guard-- > 0) {
        widen::Type const& ty = widen::get(t);
        if (ty.form == widen::Type::Form::kConst) { t = ty.underlying; continue; }
        if (ty.form != widen::Type::Form::kAlias) return -1;
        int f = enumFrameForLabel(tree, ty.name);
        if (f >= 0) return f;
        t = ty.underlying;
    }
    return -1;
}

// The enum frame an ENTRY is typed with: the frame resolve stamped (an inferred
// var initialized from a member), else its declared type / label resolved here.
int entryEnumFrame(parse::Tree& tree, int id) {
    if (id < 0) return -1;
    parse::Entry const& e = tree.entries[id];
    if (e.enum_frame >= 0) return e.enum_frame;
    int f = enumFrameForType(tree, e.slids_type);
    if (f >= 0) return f;
    f = enumFrameForType(tree, e.peek_type);   // inferred: `l2 = lang;`
    if (f >= 0) return f;
    return enumFrameForLabel(tree, e.alias_label);
}

// Scoped context: the frame holds for the guard's lifetime. A frame < 0 leaves
// the enclosing context in place (a comparison inside a decl init, say).
struct EnumContext {
    parse::Tree& tree;
    int saved;
    EnumContext(parse::Tree& t, int frame) : tree(t), saved(t.ctx_enum_frame) {
        if (frame >= 0) tree.ctx_enum_frame = frame;
    }
    ~EnumContext() { tree.ctx_enum_frame = saved; }
};

widen::TypeRef peekIterableType(parse::Tree& tree, parse::Node& e,
                                diagnostic::Sink& diag, bool peek_calls = false);

// The PEEKED type of member `name` of class `cls`: a field's declared type, or a FIELD
// ALIAS's path walked over the layout from the class that declares it — searching the
// base chain. kNoType when unknown (an inferred field type, no such member, an alias
// cycle). resolve's lookahead only; classify expands and types an alias for real.
widen::TypeRef peekMemberType(parse::Tree& tree, widen::TypeRef cls,
                              std::string const& name, int depth = 0);

widen::TypeRef peekAliasPath(parse::Tree& tree, widen::TypeRef cls,
                             parse::Node const& path, int depth) {
    if (path.kind == parse::Kind::kIdentExpr)
        return peekMemberType(tree, cls, path.name, depth);
    if (path.children.empty() || !path.children[0]) return widen::kNoType;
    widen::TypeRef b = widen::strip(widen::removeConst(
        peekAliasPath(tree, cls, *path.children[0], depth)));
    if (path.kind == parse::Kind::kFieldExpr)
        return widen::form(b) == widen::Type::Form::kSlid
            ? peekMemberType(tree, b, path.name, depth) : widen::kNoType;
    if (path.kind == parse::Kind::kIndexExpr
        && widen::form(b) == widen::Type::Form::kArray) {
        std::vector<int> dims = widen::get(b).dims;
        if (dims.size() <= 1) return widen::get(b).elem;
        return widen::internArray(widen::get(b).elem,
            std::vector<int>(dims.begin() + 1, dims.end()));
    }
    return widen::kNoType;
}

widen::TypeRef peekMemberType(parse::Tree& tree, widen::TypeRef cls,
                              std::string const& name, int depth) {
    if (depth > 64) return widen::kNoType;   // an alias cycle (classify reports it)
    int guard = static_cast<int>(tree.classes.size()) + 2;
    for (widen::TypeRef c = widen::strip(cls);
         widen::form(c) == widen::Type::Form::kSlid && guard-- > 0; ) {
        auto it = tree.classes.find(c);
        if (it == tree.classes.end()) break;
        parse::ClassInfo const& info = it->second;
        int fi = info.fieldIndex(name);
        if (fi >= 0)
            return fi < static_cast<int>(info.field_types.size())
                ? info.field_types[fi] : widen::kNoType;
        int ai = info.aliasIndex(name);
        if (ai >= 0) {
            parse::Node const* a = info.alias_params[ai];
            if (a->children.empty() || !a->children[0]) return widen::kNoType;
            return peekAliasPath(tree, c, *a->children[0], depth + 1);
        }
        c = widen::strip(parse::baseTypeOf(info));
    }
    return widen::kNoType;
}

// The enum frame a comparison operand would lend the OTHER side — peeked WITHOUT
// resolving the node: a bare ident naming an enum-typed variable / const / class
// FIELD (a method body's kField entry carries the declared type), or a field /
// deref / index lvalue, a call, or a cast / conversion whose type peeks
// structurally (`obj.f`, `p^.f`, `ref^`, `arr[i]`, `f()`, `p^.m()`, `<T^> p`,
// `(T = x)` — the same peek a store target reads).
int peekEnumFrame(parse::Tree& tree, parse::Node& n, diagnostic::Sink& diag) {
    if (n.kind == parse::Kind::kFieldExpr || n.kind == parse::Kind::kDerefExpr
        || n.kind == parse::Kind::kIndexExpr || n.kind == parse::Kind::kCallExpr
        || n.kind == parse::Kind::kMethodCallStmt || n.kind == parse::Kind::kCastExpr
        || n.kind == parse::Kind::kConvertExpr)
        return enumFrameForType(tree, peekIterableType(tree, n, diag, /*peek_calls=*/true));
    if (n.kind != parse::Kind::kIdentExpr || isQualified(n)) return -1;
    int id = resolveName(tree, n.name);
    if (id < 0) return -1;
    parse::EntryKind k = tree.entries[id].kind;
    if (k != parse::EntryKind::kLocalVar && k != parse::EntryKind::kGlobalVar
        && k != parse::EntryKind::kConst && k != parse::EntryKind::kField)
        return -1;
    return entryEnumFrame(tree, id);
}

// A BARE name nothing in scope answers to but some enum has as a member — it reads
// only in ENUM CONTEXT.
bool isBareEnumMember(parse::Tree const& tree, parse::Node const& n) {
    return n.kind == parse::Kind::kIdentExpr && !isQualified(n)
        && resolveName(tree, n.name) < 0 && enumMemberExists(tree, n.name);
}

// A call to a method its class does not have lends no ENUM CONTEXT, so a bare member
// that wanted it — a comparison's other operand (`lp.get_status() == kSolved`), a
// switch label, an argument of the call itself — would take the blame in resolve and
// hide classify's report. A site holding such a member (isBareEnumMember) reports the
// METHOD instead. True when it reported.
bool reportMissingMethod(parse::Tree& tree, parse::Node& call, diagnostic::Sink& diag) {
    if (call.kind != parse::Kind::kMethodCallStmt || call.children.empty()
        || !call.children[0])
        return false;
    widen::TypeRef cls = widen::strip(widen::removeConst(widen::strip(
        peekIterableType(tree, *call.children[0], diag, /*peek_calls=*/true))));
    if (widen::form(cls) != widen::Type::Form::kSlid || tree.classes.count(cls) == 0)
        return false;
    for (int fr : parse::classAndBaseFrames(tree, cls)) {
        if (fr < 0) continue;
        for (parse::Entry const& e : tree.entries)
            if (e.owner_ns_frame == fr && e.name == call.name) return false;
    }
    diagnostic::report(diag, {call.file_id, call.name_tok,
        "Class '" + widen::spell(cls) + "' has no method '" + call.name + "'.", {}});
    return true;
}

// An INFERRED variable initialized from an enum member (`l = Lang:kC;`) is typed
// by that enum: stamp the frame so a later `l = kSlids;` reads in context. Any
// other init shape (a call, arithmetic) leaves it unstamped — its enum is known
// only in classify, so the qualifier stays required there (negative in enum.sl).
void stampInferredEnum(parse::Tree& tree, int var_id, parse::Node const* rhs) {
    if (var_id < 0 || !rhs || rhs->kind != parse::Kind::kIdentExpr
        || rhs->resolved_entry_id < 0)
        return;
    parse::Entry const& ce = tree.entries[rhs->resolved_entry_id];
    if (ce.kind != parse::EntryKind::kConst) return;
    if (isEnumFrame(tree, ce.owner_ns_frame))
        tree.entries[var_id].enum_frame = ce.owner_ns_frame;
}

// An INFERRED variable whose init's type reads off its STRUCTURE gets that type
// as its resolve-time peek type, so a store / comparison through it
// (`p^.field = kC;`) finds the field's enum: a single-object `new T` (heap or
// placement) is a `T^`; an unqualified name / field / deref / index / address-of / call /
// cast / conversion peeks (peekIterableType — a call only when every overload
// agrees on its return type). Any other init shape leaves it unstamped.
void stampInferredPeekType(parse::Tree& tree, int var_id, parse::Node* rhs,
                           diagnostic::Sink& diag) {
    if (var_id < 0 || !rhs) return;
    if (rhs->kind == parse::Kind::kNewExpr) {
        if (rhs->children.empty() || rhs->children[0]
            || rhs->return_type == widen::kNoType)
            return;
        tree.entries[var_id].peek_type = widen::internPointer(rhs->return_type);
        return;
    }
    if ((rhs->kind == parse::Kind::kIdentExpr && !isQualified(*rhs))
        || rhs->kind == parse::Kind::kFieldExpr || rhs->kind == parse::Kind::kDerefExpr
        || rhs->kind == parse::Kind::kIndexExpr || rhs->kind == parse::Kind::kAddrOfExpr
        || rhs->kind == parse::Kind::kCallExpr
        || rhs->kind == parse::Kind::kMethodCallStmt
        || rhs->kind == parse::Kind::kCastExpr || rhs->kind == parse::Kind::kConvertExpr)
        tree.entries[var_id].peek_type =
            peekIterableType(tree, *rhs, diag, /*peek_calls=*/true);
}

bool isComparisonOp(std::string const& op) {
    return op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=";
}

// A signature's CONST-EXPRESSIONS — parameter defaults and array dims (param and
// return) — resolve in the ENCLOSING scope, never a body frame, so a default cannot
// reference a parameter or a body local. One funnel for both node kinds: a
// DEFINITION resolves them at the head of resolveFunctionBody; a bodyless
// DECLARATION (a class-member decl, a header / file-scope forward decl) has no body
// pass, yet classify's signature pass still infers these exprs — unresolved, a
// default naming an entity (`= kQuiet`) asserts there.
void resolveSignatureConstExprs(parse::Tree& tree, parse::Node& fn,
                                diagnostic::Sink& diag) {
    AccessFileScope afs(tree, fn.file_id);
    for (auto& p : fn.params) {
        if (p && !p->children.empty() && p->children[0]) {
            EnumContext ectx(tree, enumFrameForType(tree, p->return_type));   // `= kC`
            resolveExpr(tree, *p->children[0], diag);
        }
        // A const-expression array dim on a param (`int a[N]`) is likewise a
        // constant expression in the enclosing scope — resolve so constfold can
        // fold + bake it (it re-syncs param_types after).
        if (p) {
            for (auto& d : p->dim_exprs) {
                if (d) resolveExpr(tree, *d, diag);
            }
        }
    }
    // A const-expression array dim in the RETURN type (`int[N] f()` / a tuple-slot
    // return) lives on the function node — a constant expression in the enclosing
    // scope, like a param dim. constfold bakes it into the return type (== entry
    // slids_type for a function).
    for (auto& d : fn.dim_exprs) {
        if (d) resolveExpr(tree, *d, diag);
    }
}

// May this flavor method's body wait for its first use? Not a hook (the declarator
// funnel calls it), not a transfer operator (the transfer invariant calls it), not
// a virtual (the vtable names it), not a synthesized default — those are always
// built. Everything else is reached only through a call classify can see.
bool lazyEligible(parse::Tree const& tree, parse::Node const& m) {
    if (m.kind != parse::Kind::kFunctionDef || !m.type_params.empty()) return false;
    if (m.name == "_$ctor" || m.name == "_$dtor" || m.name == "_$octor") return false;
    if (m.name == "op=" || m.name == "op<--" || m.name == "op<-->") return false;
    if (m.resolved_entry_id < 0
        || m.resolved_entry_id >= static_cast<int>(tree.entries.size())) return false;
    parse::Entry const& e = tree.entries[m.resolved_entry_id];
    // A HEADER-FILTER method's definition is built eagerly: importers call the symbol
    // this TU exports, whether or not this TU uses it.
    return e.kind == parse::EntryKind::kFunction && !e.is_virtual && !e.synthesized
        && !e.header_filter;
}

void resolveScopeBodies(parse::Tree& tree, parse::Node& node, bool isClass,
                        diagnostic::Sink& diag) {
    int frame = isClass
        ? (node.resolved_entry_id >= 0
               ? tree.entries[node.resolved_entry_id].ns_frame_id : -1)
        : node.resolved_entry_id;
    if (frame < 0) return;   // a duplicate / unregistered scope — no members to resolve
    AccessFileScope afs(tree, node.file_id);
    int base_pushed = pushBaseChain(tree, node);
    tree.open_ns_frames.push_back(frame);
    std::string saved_base = tree.current_base_name;
    std::string saved_class = tree.current_class_name;
    if (isClass) {
        auto it = tree.classes.find(widen::strip(node.return_type));
        // Bare field names in a method/ctor/dtor body resolve via a kField frame pushed in
        // resolveFunctionBody (see collectMethodFields); current_base_name/class_name below
        // still drive the `Base:` reframe and base-class depth.
        // base name for the `Base:` reframe (or "") — a re-open's is the primary's
        tree.current_base_name = openingBaseSpelling(tree, node);
        tree.current_class_name = (it != tree.classes.end()) ? it->second.name : "";
        // Synthesize the default copy/move/swap ops NOW — the SINGLE choke point every
        // class-body pass funnels through (file-scope via run(), local via
        // registerLocalClasses, namespace-local + class-nested by recursion). Fields are
        // final (the TYPES phase ran) and user ops are registered, so the appended methods
        // resolve in place in the member loop below. Covers EVERY class kind uniformly.
        // A LISTLESS flavor is the one exception: no object of it can exist, so
        // nothing can ever transfer one — no ops, no symbols.
        if (node.resolved_entry_id < 0
            || !tree.entries[node.resolved_entry_id].listless)
            synthesizeClassTransferOps(tree, node, diag);
        // And, for a completed-incomplete header class, the complete ctor (@C__$ctor) an
        // opaque importer cannot construct itself. Same choke point, same reason.
        synthesizeOpaqueCtor(tree, node, diag);
        // Field-default exprs, with the class frame open (a default may name a
        // sibling member bare). A field's const-expression array DIMS too (`b_[kN]`):
        // constfold folds + bakes them, then re-interns the class layout.
        for (auto& p : node.params) {
            if (p && !p->children.empty() && p->children[0]) {
                EnumContext ectx(tree, enumFrameForType(tree, p->return_type));   // `= kC`
                resolveExpr(tree, *p->children[0], diag);
            }
            if (p)
                for (auto& d : p->dim_exprs)
                    if (d) resolveExpr(tree, *d, diag);
        }
        // A FIELD ALIAS path's INDEX exprs resolve here, like a default (a named
        // const, `kGreen`); constfold folds them. The field NAMES in the path are
        // members of the class layout — classify binds them at each use.
        for (auto& a : node.field_aliases) {
            if (!a || a->children.empty()) continue;
            for (parse::Node* h = a->children[0].get(); h; ) {
                if (h->kind == parse::Kind::kIndexExpr && h->children.size() > 1
                    && h->children[1])
                    resolveExpr(tree, *h->children[1], diag);
                h = (h->kind == parse::Kind::kIdentExpr || h->children.empty())
                    ? nullptr : h->children[0].get();
            }
        }
    } else {
        tree.current_base_name.clear();
        tree.current_class_name.clear();
    }
    for (auto& m : node.children) {
        if (!m) continue;
        assert(isScopeMember(*m) && "unexpected scope-member kind in BODY phase");
        if (m->kind == parse::Kind::kFunctionDef) {
            // Signature types (incl. the `_$recv` receiver) were resolved in the
            // TYPES phase (resolveScopeTypes); the body is resolved here. A
            // kFunctionDecl (forward decl) has no body — legitimately no-op'd below.
            // A member TEMPLATE's body stays pristine — snapshot the scope instead.
            if (!m->type_params.empty()) { snapshotTemplate(tree, *m, diag); continue; }
            // LAZY TEMPLATE METHODS: a direct method of the flavor being drained is
            // DEFERRED — its signature const-exprs resolve now (classify's signature
            // pass reads them), its body on first use (buildLazyMethod).
            if (isClass && tree.lazy_flavor && tree.lazy_flavor->cls == &node
                && lazyEligible(tree, *m)) {
                resolveSignatureConstExprs(tree, *m, diag);
                m->lazy_body = true;
                parse::Tree::LazyMethod lm = *tree.lazy_flavor;
                lm.fn = m.get();
                tree.lazy_methods[m->resolved_entry_id] = lm;
                continue;
            }
            resolveFunctionBody(tree, *m, diag, /*nested=*/false);
        } else if (m->kind == parse::Kind::kFunctionDecl
                   && !m->type_params.empty()) {
            // A header class's bodyless member-template DECLARATION: snapshot,
            // so a consumer can mint declaration-only instances from it.
            snapshotTemplate(tree, *m, diag);
        } else if (m->kind == parse::Kind::kFunctionDecl) {
            // A plain member DECLARATION has no body, but its signature
            // const-exprs (defaults, dims) still resolve — same funnel and same
            // enclosing scope as a definition's.
            resolveSignatureConstExprs(tree, *m, diag);
        } else if (m->kind == parse::Kind::kVarDeclStmt && m->is_const) {
            if (isQualified(*m)) continue;   // remote-namespace member, done by relocation
            for (auto& init : m->children) {
                if (init) resolveExpr(tree, *init, diag);
            }
        } else if (m->kind == parse::Kind::kVarDeclStmt && m->is_global) {
            // A member GLOBAL's const-expression array dims (`g_a[kN]`), with this
            // scope open so the size may name a sibling const; constfold bakes them.
            if (isQualified(*m)) continue;   // remote-namespace member, done by relocation
            for (auto& d : m->dim_exprs)
                if (d) resolveExpr(tree, *d, diag);
        } else if (m->kind == parse::Kind::kEnumDecl) {
            if (isQualified(*m)) continue;   // remote-namespace member, done by relocation
            resolveEnumMemberInits(tree, *m, diag);
        } else if (m->kind == parse::Kind::kNamespaceDecl) {
            resolveScopeBodies(tree, *m, /*isClass=*/false, diag);
        } else if (m->kind == parse::Kind::kClassDef) {
            // A member CLASS TEMPLATE's body stays pristine; its file-level scope
            // snapshot (taken with this scope's frames open) serves instantiation.
            if (!m->type_params.empty()) { snapshotTemplate(tree, *m, diag); continue; }
            resolveScopeBodies(tree, *m, /*isClass=*/true, diag);
        }
    }
    tree.current_base_name = saved_base;
    tree.current_class_name = saved_class;
    tree.open_ns_frames.pop_back();
    for (int i = 0; i < base_pushed; i++) tree.open_ns_frames.pop_back();
}

// THE REDECLARATION RULE of a function, one decode for file scope and namespaces:
// `existing` is an earlier same-name function entry with the IDENTICAL resolved
// parameter list as `node` (a redeclaration, or the definition of a forward decl).
// A different return type and a second definition are errors (false); otherwise a
// definition marks the entry defined HERE and the node takes the entry (true). The
// caller owns what differs by scope (num_required, is_external).
bool mergeFunctionRedecl(parse::Tree& tree, int existing, parse::Node& node,
                         diagnostic::Sink& diag) {
    parse::Entry& prev = tree.entries[existing];
    if (!widen::sameReturnType(prev.slids_type, node.return_type)) {
        diagnostic::report(diag, {node.file_id, node.tok,
            "Return type '" + widen::spellOrEmpty(node.return_type)
            + "' does not match earlier declaration's '"
            + widen::spellOrEmpty(prev.slids_type) + "'.",
            {{prev.file_id, prev.tok, "first declared here"}}});
        return false;
    }
    bool is_def = (node.kind == parse::Kind::kFunctionDef);
    if (is_def && prev.defined) {
        diagnostic::report(diag, {node.file_id, node.tok,
            "Duplicate definition of '" + node.name + "'.",
            {{prev.def_file_id, prev.def_tok, "first defined here"}}});
        return false;
    }
    if (is_def) {
        prev.defined = true;
        prev.def_file_id = node.file_id;
        prev.def_tok = node.name_tok;
    }
    node.resolved_entry_id = existing;
    return true;
}

// A NAMESPACE function, its signature just resolved (TYPES phase): every same-name
// function registered at NAMES as its own entry (an overload set, like file scope);
// a later entry whose parameter list matches an EARLIER one in the frame is that
// function's redeclaration or definition — it merges into the earlier entry
// (mergeFunctionRedecl) and its own entry is RETIRED: name cleared and moved to a
// frame of its own, so no lookup and no same-frame overload check reaches it. On an
// error the node keeps no entry, like a NAME-phase duplicate.
// Earlier entries are resolved already: TYPES walks scopes in NAMES order.
void mergeNamespaceFunction(parse::Tree& tree, parse::Node& node, int frame,
                            diagnostic::Sink& diag) {
    int self = node.resolved_entry_id;
    int existing = -1;
    for (int idx = 0; idx < self; idx++) {
        parse::Entry const& pe = tree.entries[idx];
        if (pe.kind == parse::EntryKind::kFunction && pe.owner_ns_frame == frame
            && !pe.is_template && pe.tmpl_args.empty()
            && pe.name == tree.entries[self].name
            && pe.param_types == tree.entries[self].param_types) {
            existing = idx;
            break;
        }
    }
    if (existing < 0) return;
    parse::Entry& retired = tree.entries[self];   // the pair is ONE function
    retired.name.clear();
    retired.owner_ns_frame = -1;
    retired.parent_frame_id = -2 - self;
    if (!mergeFunctionRedecl(tree, existing, node, diag)) {
        node.resolved_entry_id = -1;
        return;
    }
    parse::Entry& kept = tree.entries[existing];
    if (node.kind == parse::Kind::kFunctionDef)
        kept.is_external = false;   // header-declared, defined HERE
    // THE DECLARATION SITE DECIDES LINKAGE (desugar copyNode reads the entry's
    // file_id). A relocated external def (`int Space:f() {}`) may register BEFORE
    // the header opening that declares it; the header decl then merges into the
    // def's entry, and the entry takes the header's position.
    else if (fileIsImported(tree, node.file_id)) {
        kept.file_id = node.file_id;
        kept.tok = node.name_tok;
    }
}

// The TYPES phase for ONE scope: now that EVERY name across every scope exists (the
// NAME phase ran), resolve EVERY declared type with the scope frame OPEN — member
// alias targets, then a class's FIELD types (via registerClassBody, attaching slots),
// then const types and function/method param + return types — writing the resolved
// types BACK to the member entries. Recurses into nested namespaces AND classes, so
// the enclosing frame chain is naturally on the stack (a field / signature may name a
// hoisted member or an enclosing-scope sibling bare — NO frame-chain reopening). This
// is what lets a member type name ANY class regardless of order (the forward-ref
// bugs): types resolve AFTER all names, not during registration. (Enums are
// self-contained, resolved at NAME.)
void resolveScopeTypes(parse::Tree& tree, parse::Node& node, bool isClass,
                       diagnostic::Sink& diag) {
    AccessFileScope afs(tree, node.file_id);
    int frame = isClass
        ? (node.resolved_entry_id >= 0
               ? tree.entries[node.resolved_entry_id].ns_frame_id : -1)
        : node.resolved_entry_id;
    if (frame < 0) return;
    int base_pushed = pushBaseChain(tree, node);
    tree.open_ns_frames.push_back(frame);
    // Member alias TARGETS first, so a later const / field / signature type in this
    // scope may name a member alias.
    for (auto& m : node.children) {
        if (!m || m->kind != parse::Kind::kAliasDecl) continue;
        if (isQualified(*m) && m->return_type != widen::kNoType) continue;  // remote member
        if (m->resolved_entry_id < 0) continue;   // a duplicate — skipped at NAMES
        // A member TYPE SET's terms resolve here — classes exist now.
        if (m->type_set) {
            resolveTypeSetTerms(tree, *m, diag);
            continue;
        }
        // A member alias TEMPLATE builds its PATTERN (node target stays pristine).
        if (!m->type_params.empty()) {
            validateAliasTemplate(tree, *m, diag);
            continue;
        }
        resolveDeclType(tree, m->return_type, m->file_id, m->tok, diag);
        tree.entries[m->resolved_entry_id].slids_type = m->return_type;
    }
    // A class's FIELD types (resolve + attach slots). The frame is open, so a field
    // may name a hoisted member / enclosing sibling bare with no chain reopening.
    if (isClass) registerClassBody(tree, node, diag);
    for (auto& m : node.children) {
        if (!m) continue;
        assert(isScopeMember(*m) && "unexpected scope-member kind in TYPES phase");
        if (m->kind == parse::Kind::kVarDeclStmt && m->is_const) {
            if (isQualified(*m)) continue;   // remote-namespace member, done by relocation
            if (m->resolved_entry_id < 0) continue;   // a duplicate — skipped at NAMES
            resolveDeclType(tree, m->return_type, m->file_id, m->tok, diag);
            if (constNeedsStorage(m->return_type)) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "A const variable of a non-scalar type (array, tuple, class, or "
                    "pointer) requires global storage, which is not yet supported.", {}});
            }
            tree.entries[m->resolved_entry_id].slids_type = m->return_type;
        } else if (m->kind == parse::Kind::kVarDeclStmt && m->is_global) {
            // A namespace GLOBAL's declared type resolves HERE, in the namespace's
            // scope, so it may name a sibling member class bare (the file-scope rule:
            // run's Pass 1a resolves a file-scope global's type). Typeless stays
            // kNoType — classify infers it.
            if (isQualified(*m)) continue;   // remote-namespace member, done by relocation
            if (m->resolved_entry_id < 0) continue;   // a duplicate — skipped at NAMES
            if (m->return_type == widen::kNoType) continue;
            resolveDeclType(tree, m->return_type, m->file_id, m->tok, diag);
            tree.entries[m->resolved_entry_id].slids_type = m->return_type;
        } else if (m->kind == parse::Kind::kFunctionDef
                || m->kind == parse::Kind::kFunctionDecl) {
            // ctor/dtor hooks have no entry but still need their `_$recv` param typed
            // for the body; a DUPLICATE member (entry skipped at NAME) is done — skip
            // it so a bad type doesn't pile a second diagnostic on the dup error.
            bool isHook = m->name == "_$ctor" || m->name == "_$dtor";
            if (m->resolved_entry_id < 0 && !isHook) continue;
            // A member TEMPLATE resolves its PATTERN signature onto the entry; the
            // node's own types stay pristine for the instance clone.
            if (!m->type_params.empty()) {
                if (m->resolved_entry_id >= 0)
                    resolveTemplatePatterns(tree, *m, m->resolved_entry_id, diag);
                continue;
            }
            // Resolve param + return types on the NODE (incl. a method's `_$recv` —
            // the class kSlid is a known type by now); write the signature back to a
            // non-hook member's ENTRY, index-aligned with the node's params.
            resolveDeclType(tree, m->return_type, m->file_id, m->tok, diag);
            std::vector<widen::TypeRef> ptypes;
            for (auto& p : m->params) {
                if (!p) continue;
                if (p->return_type != widen::kNoType)
                    resolveDeclType(tree, p->return_type, p->file_id, p->tok, diag);
                ptypes.push_back(p->return_type);
            }
            if (m->resolved_entry_id >= 0) {   // ctor/dtor hooks have no entry
                parse::Entry& e = tree.entries[m->resolved_entry_id];
                e.slids_type = m->return_type;
                e.param_types = std::move(ptypes);
                e.param_mutables = paramMutables(*m);
                if (!isClass) mergeNamespaceFunction(tree, *m, frame, diag);
            }
        } else if (m->kind == parse::Kind::kNamespaceDecl) {
            resolveScopeTypes(tree, *m, /*isClass=*/false, diag);
        } else if (m->kind == parse::Kind::kClassDef) {
            // A member CLASS TEMPLATE is a pattern — nothing here resolves.
            if (!m->type_params.empty()) continue;
            resolveScopeTypes(tree, *m, /*isClass=*/true, diag);
        }
    }
    tree.open_ns_frames.pop_back();
    for (int i = 0; i < base_pushed; i++) tree.open_ns_frames.pop_back();
}


// `alias Ns;` / `alias A:B;` — import a namespace's members into the current
// scope (push its frame onto the open chain for the rest of this lexical scope).
void resolveBareAlias(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    AccessFileScope afs(tree, s.file_id);
    // The whole path (qualifier + name) names a namespace here.
    std::vector<std::string> segs = s.qualifier;
    segs.push_back(s.name);
    std::vector<int> toks = s.qualifier_toks;
    toks.push_back(s.name_tok);
    int frame = resolveNamespaceSegments(tree, segs, toks, s.global_qualified,
                                         s.file_id, diag);
    if (frame < 0) return;
    // A class is a type, not an importable namespace: `alias Space;` is rejected
    // even though the class exposes a member set (the path resolved to a class).
    for (parse::Entry const& e : tree.entries) {
        if (e.ns_frame_id == frame && e.kind == parse::EntryKind::kClass) {
            diagnostic::report(diag, {s.file_id, s.name_tok,
                "A class is a type, not an importable namespace.", {}});
            return;
        }
    }
    tree.open_ns_frames.push_back(frame);
}

// ---- Enums ------------------------------------------------------------------
// An enum lowers (at resolve, not desugar — members must be kConst by constfold
// so `Enum:member` folds) to: a namespace of the members (named enum), which
// doubles as a transparent type alias to the underlying; or bare consts in the
// enclosing scope (anonymous enum). Member values auto-increment by 1 (int) or
// 1.0 (float) from 0, with an explicit literal resetting the running counter
// (C rules).

// Structural — sees through an alias underlying (`alias F = float; enum F ...`).
bool isFloatUnderlying(widen::TypeRef t) {
    widen::TypeKind k;
    return widen::classify(widen::deepStrip(t), k) && k.cat == widen::Category::kFloat;
}

std::string enumFloatText(double d) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", d);
    return buf;
}

// Deep-copy an expression subtree (member init exprs: literals + unary/binary).
// Needed because an implicit enum member's value is synthesized as
// `clone(last-explicit-init) + offset`, and the explicit init may be an
// arbitrary constant expression not yet folded at resolve time.
std::unique_ptr<parse::Node> cloneExpr(parse::Node const& src) {
    auto n = std::make_unique<parse::Node>();
    n->kind = src.kind;
    n->name = src.name;
    n->text = src.text;
    n->return_type = src.return_type;
    n->return_type_seg_toks = src.return_type_seg_toks;
    n->file_id = src.file_id;
    n->tok = src.tok;
    n->name_tok = src.name_tok;
    // A qualified reference (`Other:kX`, `::g`) carries its qualifier on these
    // fields, not in children — drop them and the clone re-resolves as a bare
    // name. (See feedback_cloner_pos_propagation: cloners must copy every field
    // resolution depends on.)
    n->qualifier = src.qualifier;
    n->qualifier_toks = src.qualifier_toks;
    n->global_qualified = src.global_qualified;
    for (auto const& c : src.children) {
        if (c) n->children.push_back(cloneExpr(*c));
    }
    return n;
}

// Synthesize auto-increment literal inits for members lacking one, then create a
// kConst entry per member. ns_frame >= 0: named enum (members owned by that
// namespace). ns_frame < 0: anonymous (members land in the current lexical
// frame, bare-visible).
void registerEnumMembers(parse::Tree& tree, parse::Node& node, int ns_frame,
                         diagnostic::Sink& diag) {
    bool is_float = isFloatUnderlying(node.return_type);
    // Auto-increment, C rules. A member with no init takes the previous value
    // plus one; an explicit init resets the run. Because an explicit init may
    // be a not-yet-folded expression (`kB = 1 + 2`), we synthesize an implicit
    // member's value as `clone(anchor) + steps` where `anchor` is the last
    // explicit init and `steps` counts members since it (constfold then folds
    // the whole thing). Before any explicit init, the value is just the member
    // ordinal. The offset literal matches the underlying family so constfold's
    // no-int/float-mix rule is satisfied.
    auto makeOffsetLiteral = [&](long long v, int file_id, int tok) {
        auto lit = std::make_unique<parse::Node>();
        if (is_float) {
            lit->kind = parse::Kind::kFloatLiteral;
            lit->text = enumFloatText(static_cast<double>(v));
        } else {
            lit->kind = parse::Kind::kIntLiteral;
            lit->text = std::to_string(v);
        }
        lit->file_id = file_id;
        lit->tok = tok;
        return lit;
    };
    parse::Node const* anchor = nullptr;  // last explicit init expr
    int steps = 0;                        // members since the anchor
    long long ordinal = 0;                // member index (used before any anchor)
    for (auto& m : node.children) {
        if (!m) continue;
        if (!m->children.empty()) {
            anchor = m->children[0].get();
            steps = 0;
        } else if (is_float) {
            // A float enum cannot auto-increment — every member needs an explicit
            // value (+1.0 per step is meaningless for floats).
            diagnostic::report(diag, {m->file_id, m->name_tok,
                "Enum member '" + m->name + "' of a float type requires an explicit "
                "value.", {}});
            steps++;
            ordinal++;
            continue;
        } else if (anchor == nullptr) {
            m->children.push_back(makeOffsetLiteral(ordinal, m->file_id, m->tok));
        } else {
            auto plus = std::make_unique<parse::Node>();
            plus->kind = parse::Kind::kBinaryExpr;
            plus->text = "+";
            plus->file_id = m->file_id;
            plus->tok = m->tok;
            plus->children.push_back(cloneExpr(*anchor));
            plus->children.push_back(makeOffsetLiteral(steps, m->file_id, m->tok));
            m->children.push_back(std::move(plus));
        }
        steps++;
        ordinal++;

        int prev = (ns_frame >= 0)
            ? findMemberDeclared(tree, ns_frame, m->name)
            : parse::findInFrame(tree, parse::currentFrameId(tree), m->name);
        if (prev >= 0) {
            parse::Entry const& pe = tree.entries[prev];
            diagnostic::report(diag, {m->file_id, m->name_tok,
                "Duplicate declaration of '" + m->name + "'.",
                {{pe.file_id, pe.tok, "first declared here"}}});
            continue;
        }
        parse::Entry e;
        e.kind = parse::EntryKind::kConst;
        e.name = m->name;
        e.slids_type = node.return_type;
        // A named enum's members carry the enum name as their type label (the
        // member's type is `Enum`, not the bare underlying) so ##type reports
        // `const Enum`. Anonymous enum -> no name -> no label (bare `const int`).
        e.alias_label = node.name;
        e.file_id = m->file_id;
        e.tok = m->name_tok;
        e.owner_ns_frame = (ns_frame >= 0) ? ns_frame : -1;
        m->resolved_entry_id = parse::addEntry(tree, std::move(e));
    }
}

// Resolve enum member init expressions. Split from registerEnumMembers so a
// file-scope enum's inits resolve in a later pass — after every file-scope
// entry is collected — letting a member init reference a file-scope const
// (`const int kG = 6; enum E ( e = kG );`). At block scope all enclosing-scope
// entries already exist, so the body pass resolves inits right after register.
// For a named enum, open its own frame first so a member init can reference a
// sibling member bare (`enum E ( a, b = a )`); members already exist (registered
// above). The frame chain still falls back to the enclosing scope, so file-scope
// refs keep resolving. Anonymous enums need no push — their members are already
// bare in the enclosing frame.
void resolveEnumMemberInits(parse::Tree& tree, parse::Node& node,
                            diagnostic::Sink& diag) {
    AccessFileScope afs(tree, node.file_id);
    bool named = !node.name.empty() && node.resolved_entry_id >= 0;
    if (named) tree.open_ns_frames.push_back(node.resolved_entry_id);
    for (auto& m : node.children) {
        if (!m) continue;
        for (auto& init : m->children) {
            if (init) resolveExpr(tree, *init, diag);
        }
    }
    if (named) tree.open_ns_frames.pop_back();
}

// `parent_ns` is the enclosing namespace frame, or kGlobalFrame for an enum at
// file or function (lexical) scope. A named enum becomes a namespace member of
// parent_ns (or a lexical namespace entry at global scope); an anonymous enum's
// members land as namespace members of parent_ns, or — at lexical scope — as
// bare consts in the current frame.
void registerEnum(parse::Tree& tree, parse::Node& node, int parent_ns,
                  diagnostic::Sink& diag) {
    // Validate the underlying type spelling once (members inherit it).
    resolveDeclType(tree, node.return_type, node.file_id, node.tok, diag);
    if (node.name.empty()) {
        int owner = (parent_ns == kGlobalFrame) ? -1 : parent_ns;
        registerEnumMembers(tree, node, owner, diag);
        return;
    }
    int ns = openNamespace(tree, node.name, node.name_tok, node.file_id,
                           parent_ns, diag, widen::spellOrEmpty(node.return_type));
    if (ns < 0) return;
    node.resolved_entry_id = ns;
    registerEnumMembers(tree, node, ns, diag);
}

// While resolving a nested function body, a kLocalVar resolved in an enclosing
// (host) frame is a capture — record it on the nested function node.
bool isCaptureLocal(parse::Tree const& tree, int id) {
    if (tree.capture_floor < 0 || id < 0) return false;
    parse::Entry const& e = tree.entries[id];
    return e.kind == parse::EntryKind::kLocalVar
        && e.parent_frame_id > kGlobalFrame
        && e.parent_frame_id < tree.capture_floor;
}

void noteCapture(parse::Tree& tree, int id) {
    if (!tree.capture_node || !isCaptureLocal(tree, id)) return;
    for (int c : tree.capture_node->captures) if (c == id) return;
    tree.capture_node->captures.push_back(id);
}

// Build `_$recv^` — the deref of the implicit receiver param `_$recv` (a
// `Class^` holding the object's address). This IS the object the author calls
// `self` (transmogrification: author `self` = compiler `_$recv^`; see the
// `self`-keyword registration in resolveFunctionBody). The one place this shape
// is minted, shared by every bare-member rewrite: a bare field READ/WRITE
// (author `self.field` -> `_$recv^.field`) and a bare sibling-method call
// (author `self.m()` -> `_$recv^.m()`). Routing all of them through `_$recv`
// gives a bare method call the SAME reach as a bare field access.
std::unique_ptr<parse::Node> buildRecvDeref(int file_id, int tok) {
    auto recv_id = std::make_unique<parse::Node>();
    recv_id->kind = parse::Kind::kIdentExpr;
    recv_id->name = "_$recv";
    recv_id->file_id = file_id;
    recv_id->tok = tok;
    auto deref = std::make_unique<parse::Node>();
    deref->kind = parse::Kind::kDerefExpr;
    deref->file_id = file_id;
    deref->tok = tok;
    deref->children.push_back(std::move(recv_id));
    return deref;
}

// `Base:member` inside a DERIVED class member (Base = the immediate base) reframes
// `self` to the base sub-object (slot 0): `Base:self` -> `self._$base`, `Base:field`
// -> `self._$base.field`, `Base:method(args)` -> a method call on `self._$base`. The
// base is at offset 0, so the receiver is `self` reinterpreted as Base^. Returns true
// (and resolves the rewritten node) when it applied. Single base segment for now.
// If `name` is a FIELD of the current class's BASE chain, the number of `_$base`
// hops to reach the ancestor that declares it (1 = immediate base), else 0. A bare
// `self._$base...(_$base)` — the ancestor sub-object `depth` levels up (depth>=1).
std::unique_ptr<parse::Node> buildBaseReceiver(int depth, int file_id, int tok) {
    std::unique_ptr<parse::Node> recv = buildRecvDeref(file_id, tok);   // self
    for (int h = 0; h < depth; h++) {
        auto hop = std::make_unique<parse::Node>();
        hop->kind = parse::Kind::kFieldExpr;
        hop->name = "_$base";
        hop->file_id = file_id;
        hop->tok = tok;
        hop->children.push_back(std::move(recv));
        recv = std::move(hop);
    }
    return recv;
}

// Lower a bare reference that resolved to a class FIELD (a kField entry) to the receiver
// access `_$recv^.field` (own field, depth 0) or `_$recv^._$base…field` (a base field).
// Mutates `node` IN PLACE from a kIdentExpr to a kFieldExpr and resolves the synthesized
// receiver. Returns true when it fired. THE single field-access lowering — every
// bare-name resolution site calls it right after resolveName, so no context can "forget"
// to reach `self` the way the old per-site method_fields rewrites could.
bool lowerFieldRef(parse::Tree& tree, parse::Node& node, int id,
                   diagnostic::Sink& diag) {
    if (id < 0 || tree.entries[id].kind != parse::EntryKind::kField) return false;
    int depth = tree.entries[id].field_depth;
    std::unique_ptr<parse::Node> recv = (depth == 0)
        ? buildRecvDeref(node.file_id, node.tok)
        : buildBaseReceiver(depth, node.file_id, node.tok);
    node.kind = parse::Kind::kFieldExpr;   // node.name stays the field name
    node.resolved_entry_id = -1;           // no longer an entry ref; classify types the field
    node.children.clear();
    node.children.push_back(std::move(recv));
    resolveExpr(tree, *node.children[0], diag);   // resolve the receiver `_$recv^`
    return true;
}

// A resolved `_$recv^.field` lvalue node for a bare field NAME (id = its kField entry).
// The whole-name store / aug-assign rewrites start from the STATEMENT name (not an ident
// node), so they mint the ident here and lower it — the same field access lowerFieldRef
// produces for an in-place node.
std::unique_ptr<parse::Node> buildFieldLvalue(parse::Tree& tree, std::string const& name,
                                              int id, int file, int tok,
                                              diagnostic::Sink& diag) {
    auto n = std::make_unique<parse::Node>();
    n->kind = parse::Kind::kIdentExpr;
    n->name = name;
    n->file_id = file;
    n->tok = tok;
    lowerFieldRef(tree, *n, id, diag);
    return n;
}

// The `_$base` hop count to reach a transitive BASE CLASS whose BARE name is `className`
// from the current class (1 = immediate base; the NEAREST match wins), else 0. `out` is
// that ancestor's type. Used by the `Base:` qualifier — an ancestor is named by its bare
// name, never its namespace qualifier or template type list (inheritance.sl canon).
// The class type a qualifier SPELLING names, through a throwaway sink — for an instance
// spelling (`VB<int>`) that doesn't name-resolve. kNoType when it doesn't resolve.
widen::TypeRef probeClassSpelling(parse::Tree& tree, std::string const& spelling) {
    diagnostic::Sink probe;
    bool reported = false;
    std::set<std::string> visiting;
    widen::TypeRef t = widen::deepStrip(resolveTypeRef(tree, widen::intern(spelling),
        visiting, reported, /*file_id=*/-1, /*tok=*/-1, probe));
    return reported ? widen::kNoType : t;
}

// Does the class `cls` (named `name`) match the qualifier `className`? By BARE name — the
// template type list and namespace qualifier are not needed — EXCEPT that a qualifier
// which does SPELL a type list names that one flavor: `QVB<int8>` is not `QVB<int>`.
bool classMatchesQualifier(parse::Tree& tree, widen::TypeRef cls, std::string const& name,
                           std::string const& className) {
    if (parse::bareClassName(name) != parse::bareClassName(className)) return false;
    if (className.find('<') == std::string::npos) return true;
    widen::TypeRef spelled = probeClassSpelling(tree, className);
    return spelled != widen::kNoType && spelled == widen::deepStrip(cls);
}

int baseClassDepth(parse::Tree& tree, std::string const& className,
                   widen::TypeRef* out = nullptr) {
    if (out) *out = widen::kNoType;
    if (tree.current_base_name.empty()) return 0;
    widen::TypeRef cls = widen::kNoType;
    int id = resolveName(tree, tree.current_base_name);
    if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kClass) {
        cls = widen::strip(tree.entries[id].slids_type);
    } else if (tree.current_base_name.find('<') != std::string::npos
               || (id >= 0 && tree.entries[id].kind == parse::EntryKind::kAlias)) {
        // An INSTANCE base (`VB<int> : VK`), or a base spelled through an ALIAS
        // (`alias SB = Ns:Tpl<int>; SB : D(...)`): the spelling doesn't name-resolve
        // to a class, but the type was resolved when this class registered, so the
        // type use is a memo hit. Failures stay in the throwaway sink — a 0 depth just
        // defers to the normal lookup's own diagnosis.
        cls = probeClassSpelling(tree, tree.current_base_name);
    }
    if (cls == widen::kNoType) return 0;
    // Backstop only: a cyclic base chain is diagnosed by checkClassByValueAcyclic
    // (a base is a by-value `_$base` field); this guard just bounds the walk.
    int guard = (int)tree.classes.size() + 2;
    for (int depth = 1; cls != widen::kNoType && guard-- > 0; depth++) {
        auto it = tree.classes.find(cls);
        if (it == tree.classes.end()) return 0;
        if (classMatchesQualifier(tree, cls, it->second.name, className)) {
            if (out) *out = cls;
            return depth;
        }
        cls = parse::baseTypeOf(it->second);
    }
    return 0;
}

bool frameHasFunction(parse::Tree& tree, int frame, std::string const& name) {
    if (frame < 0) return false;
    // The first member by name in the frame; same-name members are a redeclaration
    // error, so a function's presence is exactly "first match is a function".
    int id = findMemberDeclared(tree, frame, name);
    return id >= 0 && tree.entries[id].kind == parse::EntryKind::kFunction;
}

// Base hops from `self` to the subobject named by `className`: 0 = the CURRENT class
// itself (`Self:` — no reframe, `self` as-is), d>=1 = a transitive base at depth d
// (`Base:` — self._$base...(d)), -1 = neither (not in the self chain). Unifies the
// own-class and ancestor qualifier spellings behind one hop count for buildBaseReceiver.
int selfOrBaseDepth(parse::Tree& tree, std::string const& className,
                    widen::TypeRef* out = nullptr) {
    if (out) *out = widen::kNoType;
    if (!tree.current_class_name.empty()
        && parse::bareClassName(className) == parse::bareClassName(tree.current_class_name)) {
        widen::TypeRef self_t = widen::kNoType;
        int id = resolveName(tree, tree.current_class_name);
        if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kClass)
            self_t = widen::strip(tree.entries[id].slids_type);
        else
            self_t = probeClassSpelling(tree, tree.current_class_name);
        // A spelled type list must name THIS flavor (else fall to the ancestors).
        if (className.find('<') == std::string::npos || self_t == widen::kNoType
            || classMatchesQualifier(tree, self_t, tree.current_class_name, className)) {
            if (out) *out = self_t;
            return 0;
        }
    }
    int d = baseClassDepth(tree, className, out);
    return d > 0 ? d : -1;
}

// THE RETARGET. Map a type through the enclosing refine scopes' usurpers, RECURSIVELY
// through the type constructors — an instance declared outside the scope is reached as
// `Data`, `Data^`, `Data[]` or `Data[5]`, and all four must read as the usurper's, or a
// container declared outside never carries the refinement into a template. The map is
// chain-closed, so the innermost scope's usurper wins in one lookup.
widen::TypeRef usurpType(parse::Tree& tree, widen::TypeRef t) {
    using F = widen::Type::Form;
    if (t == widen::kNoType || tree.usurp_stack.empty()) return t;
    for (auto it = tree.usurp_stack.rbegin(); it != tree.usurp_stack.rend(); ++it) {
        if (it->empty()) continue;
        auto hit = it->find(widen::strip(t));
        if (hit != it->end()) return hit->second;
        break;
    }
    F f = widen::form(t);
    if (f == F::kPointer)
        return widen::internPointer(usurpType(tree, widen::get(t).pointee));
    if (f == F::kIterator)
        return widen::internIterator(usurpType(tree, widen::get(t).pointee));
    if (f == F::kArray)
        return widen::internArray(usurpType(tree, widen::get(t).elem),
                                  widen::get(t).dims);
    if (f == F::kConst)
        return widen::internConst(usurpType(tree, widen::get(t).underlying));
    if (f == F::kTuple) {
        std::vector<widen::TypeRef> slots = widen::get(t).slots;
        for (auto& s : slots) s = usurpType(tree, s);
        return widen::internTuple(slots);
    }
    return t;
}

// Stamp a variable reference with its retargeted type, if this scope refines its
// class. The ONE place a use is re-typed — the read arm and the assign-target arm
// both funnel here, so a refined `op=` sees the same type a refined method does.
void stampUsurp(parse::Tree& tree, parse::Node& e, int id) {
    if (tree.usurp_stack.empty() || id < 0) return;
    widen::TypeRef declared = parse::entryType(tree, id);
    widen::TypeRef mapped = usurpType(tree, declared);
    if (mapped != declared) e.usurped_type = mapped;
}

// THE ANCESTOR-QUALIFIED CALL. A bare `X:m(args)` / `A:B:X:m(args)` inside a class member
// whose LAST qualifier segment names the class itself or an ancestor (by BARE name, the
// nearest match winning) is a method call on `self` that BYPASSES virtual dispatch. It
// becomes the kMethodCallStmt `self.A:B:X:m(args)` — the same node `self.X:m()` /
// `obj.X:m()` parse to — and classify (qualifiedMethodReceiver) walks the receiver's
// ancestry ONCE for every spelling: validates the chain (root first), hops the receiver
// to X's subobject, and marks the bypass. A static member (`X:kConst`, a nested class
// `X:Inner(...)`) is not a method, and defers to the normal qualified-name lookup, as does
// a qualifier naming no class on the chain. (A base FIELD is `self.Base.f` — the old
// `Base:f` / `Base:self` reframes are gone: `:` is a change of context, not an object.)
bool tryResolveBaseQualifier(parse::Tree& tree, parse::Node& e,
                             diagnostic::Sink& diag, bool unevaluated) {
    if (e.qualifier.empty() || e.global_qualified) return false;
    if (e.kind != parse::Kind::kCallExpr && e.kind != parse::Kind::kCallStmt) return false;
    widen::TypeRef anc = widen::kNoType;
    if (selfOrBaseDepth(tree, e.qualifier.back(), &anc) < 0) return false;
    // A METHOD reached via the qualifier — the named class's own frame OR one it INHERITS.
    if (anc != widen::kNoType) {
        bool is_method = false;
        for (int fr : parse::classAndBaseFrames(tree, anc))
            if (frameHasFunction(tree, fr, e.name)) { is_method = true; break; }
        if (!is_method) return false;   // a static -> the normal lookup
    }
    std::vector<std::unique_ptr<parse::Node>> args = std::move(e.children);
    e.kind = parse::Kind::kMethodCallStmt;   // e.name = the method; the qualifier stays
    e.children.clear();
    e.children.push_back(buildRecvDeref(e.file_id, e.tok));   // [0] = self
    for (auto& a : args) e.children.push_back(std::move(a));
    resolveTmplArgs(tree, e, diag);
    for (auto& ch : e.children)
        if (ch) resolveExpr(tree, *ch, diag, unevaluated);
    return true;
}

void resolveExpr(parse::Tree& tree, parse::Node& e, diagnostic::Sink& diag,
                 bool unevaluated) {
    AccessFileScope afs(tree, e.file_id);   // the visibility rule's use site
    // Const-expression array dims in a TYPE operand (`sizeof(int[N])`, `<int[N]^>`,
    // `(int[N]=e)`): resolve each so its const refs / sizeof resolve; constfold
    // folds + bakes the size (provisional `[1]` until then).
    for (auto& d : e.dim_exprs)
        if (d) resolveExpr(tree, *d, diag, /*unevaluated=*/false);
    if (tryResolveBaseQualifier(tree, e, diag, unevaluated)) return;
    switch (e.kind) {
        case parse::Kind::kIdentExpr: {
            int id;
            if (isQualified(e)) {
                id = resolveQualifiedRef(tree, e, diag);
                if (id < 0) return;
            } else {
                int other = -1;
                id = resolveNameDetail(tree, e.name, other);
                if (other >= 0) {
                    parse::Entry const& a = tree.entries[id];
                    parse::Entry const& b = tree.entries[other];
                    diagnostic::report(diag, {e.file_id, e.tok,
                        "Reference to '" + e.name + "' is ambiguous.",
                        {{a.file_id, a.tok, "could be this one"},
                         {b.file_id, b.tok, "or this one"}}});
                    return;
                }
                // A bare name resolving to a class FIELD (own or base) lowers to
                // `_$recv^.field` — the single field-access rewrite, so a body local of
                // the same name (which resolveNameDetail found first) shadows the field.
                if (lowerFieldRef(tree, e, id, diag)) return;
                // ENUM CONTEXT fallback: nothing else has this name and the
                // target is enum-typed — read the bare member against that enum.
                if (id < 0 && tree.ctx_enum_frame >= 0)
                    id = findMemberLive(tree, tree.ctx_enum_frame, e.name);
                if (id < 0) {
                    if (reportPrivateNameInInline(tree, e.name, e.file_id,
                                                  e.tok, "references", diag)) {
                        return;
                    }
                    if (reportPrivateImport(tree, e.name, e.file_id, e.tok, diag))
                        return;
                    if (enumMemberExists(tree, e.name)) {
                        diagnostic::report(diag, {e.file_id, e.tok,
                            "Enum member '" + e.name + "' needs a namespace "
                            "qualifier when used out of context.", {}});
                    } else if (namespaceMemberExists(tree, e.name)) {
                        diagnostic::report(diag, {e.file_id, e.tok,
                            "'" + e.name + "' needs a namespace qualifier.", {}});
                    } else {
                        diagnostic::report(diag, {e.file_id, e.tok,
                            "Unresolved identifier '" + e.name + "'.", {}});
                    }
                    return;
                }
            }
            if (tree.entries[id].kind == parse::EntryKind::kAlias) {
                parse::Entry const& a = tree.entries[id];
                diagnostic::report(diag, {e.file_id, e.tok,
                    "'" + e.name + "' is a type, not a value.",
                    {{a.file_id, a.tok, "alias declared here"}}});
                return;
            }
            if (tree.entries[id].kind == parse::EntryKind::kNamespace) {
                parse::Entry const& ns = tree.entries[id];
                diagnostic::report(diag, {e.file_id, e.tok,
                    "'" + e.name + "' is a namespace, not a value.",
                    {{ns.file_id, ns.tok, "namespace declared here"}}});
                return;
            }
            if (tree.entries[id].kind == parse::EntryKind::kClass) {
                // A class TEMPLATE's bare name is no type and no value — every
                // use requires the type-argument list. Inside its own
                // instantiation, though, the bare name means THE INSTANCE.
                if (tree.entries[id].is_template) {
                    int self = -1;
                    for (auto it = tree.tmpl_self_stack.rbegin();
                         it != tree.tmpl_self_stack.rend(); ++it) {
                        if (templateFamily(tree, it->tmpl_entry)
                            == templateFamily(tree, id)) {
                            self = it->instance_entry;
                            break;
                        }
                    }
                    if (self < 0) {
                        diagnostic::report(diag, {e.file_id, e.tok,
                            "Class template '" + e.name
                            + "' requires a type-argument list.", {}});
                        return;
                    }
                    id = self;
                }
                // A bare class name in an EVALUATED value position is a default
                // construction (`Class` == `Class()`): rewrite the ident into a
                // zero-arg construction kCallExpr that flows through the normal
                // class-construction machinery. In an UNEVALUATED context
                // (sizeof / ##type) the name is the TYPE, not a value — keep the
                // error so a type isn't silently constructed there.
                if (!unevaluated) {
                    e.kind = parse::Kind::kCallExpr;
                    e.resolved_entry_id = id;
                    e.is_construction = true;
                    return;
                }
                parse::Entry const& c = tree.entries[id];
                diagnostic::report(diag, {e.file_id, e.tok,
                    "'" + e.name + "' is a type, not a value.",
                    {{c.file_id, c.tok, "class declared here"}}});
                return;
            }
            // Definite-assignment: reading a local before it is written is a
            // compile error (a value-before-init footgun). Only kLocalVar is
            // tracked — consts are substituted away, params are pre-seeded.
            if (tree.entries[id].kind == parse::EntryKind::kLocalVar
                && !isCaptureLocal(tree, id)) {
                // In-place aggregates (arrays, tuples) read under the monotonic
                // may-set: a slot write marks assigned_arrays, while a whole-value
                // init marks initialized_locals (arrays route their init to the
                // former, tuples to the latter) — either counts as set. Scalars
                // use the strict must-set.
                bool aggregate = isInPlaceAggregate(tree.entries[id].slids_type);
                bool ok = aggregate
                    ? (tree.assigned_arrays.count(id) > 0
                       || tree.initialized_locals.count(id) > 0)
                    : tree.initialized_locals.count(id) > 0;
                // In an unevaluated context (sizeof / ##type operand) only the
                // TYPE is read, never the value — so definite assignment is not
                // required. The read-mark below still fires (the var counts as
                // used), and the var is NOT marked initialized (a later real read
                // still errors).
                if (!ok && !unevaluated) {
                    diagnostic::report(diag, {e.file_id, e.tok,
                        "Use of uninitialized variable '" + e.name + "'.", {}});
                    return;
                }
                // This is a value-position read; record it for the unused sweep.
                tree.read_locals.insert(id);
            }
            noteCapture(tree, id);
            e.resolved_entry_id = id;
            stampUsurp(tree, e, id);
            return;
        }
        case parse::Kind::kCallExpr: {
            resolveUserCall(tree, e, diag);
            return;
        }
        case parse::Kind::kIndirectCallExpr:
            // `fp^(args)` — the pointer value and each argument are ordinary reads;
            // classify checks the callee is a function pointer and types the call.
            for (auto& ch : e.children)
                if (ch) resolveExpr(tree, *ch, diag, unevaluated);
            return;
        case parse::Kind::kPreIncExpr:
        case parse::Kind::kPostIncExpr: {
            // Operand must be an assignable lvalue. A complex lvalue (field /
            // index / deref) is a read-modify-write: resolve it as a store target
            // (the same DA an aug-assign does) and mark its base read.
            parse::Node& operand = *e.children[0];
            if (operand.kind == parse::Kind::kIndexExpr
                || operand.kind == parse::Kind::kFieldExpr
                || operand.kind == parse::Kind::kDerefExpr) {
                resolveStoreTarget(tree, operand, diag);
                markLvalueBaseRead(tree, operand);   // RMW reads the target
                return;
            }
            if (operand.kind != parse::Kind::kIdentExpr) {
                // Caret the offending operand (consistent with the function / const
                // cases below), not the '++' operator.
                diagnostic::report(diag, {operand.file_id, operand.tok,
                    "The operand of '" + e.text + "' must be a variable.", {}});
                return;
            }
            resolveExpr(tree, operand, diag, unevaluated);
            if (operand.resolved_entry_id >= 0) {
                parse::Entry const& entry = tree.entries[operand.resolved_entry_id];
                if (entry.kind == parse::EntryKind::kFunction) {
                    diagnostic::report(diag, {operand.file_id, operand.tok,
                        "'" + operand.name + "' is a function, not a variable.",
                        {{entry.file_id, entry.tok, "function declared here"}}});
                } else if (entry.kind == parse::EntryKind::kConst) {
                    diagnostic::report(diag, {operand.file_id, operand.tok,
                        "Constant '" + operand.name + "' cannot be incremented.",
                        {{entry.file_id, entry.tok, "constant declared here"}}});
                }
            }
            return;
        }
        case parse::Kind::kUnaryExpr:
        case parse::Kind::kBinaryExpr:
            // ENUM CONTEXT across a comparison — `lang == kC` / `kC != lang`: peek
            // each side's enum (an enum-typed variable / field / lvalue) WITHOUT
            // resolving, then resolve each side under the OTHER's context.
            if (isComparisonOp(e.text) && e.children.size() == 2
                && e.children[0] && e.children[1]) {
                if ((isBareEnumMember(tree, *e.children[1])
                     && reportMissingMethod(tree, *e.children[0], diag))
                    || (isBareEnumMember(tree, *e.children[0])
                        && reportMissingMethod(tree, *e.children[1], diag)))
                    return;
                int lf = peekEnumFrame(tree, *e.children[0], diag);
                int rf = peekEnumFrame(tree, *e.children[1], diag);
                { EnumContext c(tree, rf); resolveExpr(tree, *e.children[0], diag, unevaluated); }
                { EnumContext c(tree, lf); resolveExpr(tree, *e.children[1], diag, unevaluated); }
                return;
            }
            [[fallthrough]];
        case parse::Kind::kTupleExpr:   // resolve each slot expr
            for (auto& ch : e.children) {
                if (ch) resolveExpr(tree, *ch, diag, unevaluated);
            }
            return;
        case parse::Kind::kAddrOfExpr: {
            // `^lvalue` — address-of. A bare variable yields a reference (`T^`);
            // an indexed element yields an iterator (`T[]`); a class field yields
            // a reference. Walk any subscript / field chain (resolving each index
            // as a read) down to the base variable.
            // `^field` / `^field[i]` / `^field.sub` (a bare field, OR a subscripted /
            // sub-field of a field, in a method body) -> rewrite the BASE ident of the
            // chain to `self.<field>`: a self.field access (the `self` keyword, an
            // address-aliased local) so the walk below descends to a resolvable ident —
            // like the explicit `^self.field[i]` form. Peek down the subscript/field
            // chain to its base ident first (a bare `^field` has no chain). A local
            // shadowing the field resolves normally, so this fires only when the base
            // name did NOT resolve AND it is a method field. (Without descending to the
            // base, `^field[i]` missed the rewrite and failed "Unresolved identifier".)
            if (e.children[0]) {
                parse::Node* peek = e.children[0].get();
                while (peek->kind == parse::Kind::kIndexExpr
                    || peek->kind == parse::Kind::kFieldExpr) {
                    peek = peek->children[0].get();
                }
                if (int pid = (peek->kind == parse::Kind::kIdentExpr
                               && !isQualified(*peek))
                                  ? resolveName(tree, peek->name) : -1;
                    pid >= 0 && tree.entries[pid].kind == parse::EntryKind::kField) {
                    // Rewrite the base field to `self._$base…(depth).field` over the `self`
                    // LOCAL — the address-of walk below descends to the base IDENT, so the
                    // receiver must bottom out at `self` (an ident), not `_$recv^` (a deref
                    // — what lowerFieldRef uses for a value read).
                    int depth = tree.entries[pid].field_depth;
                    auto recv = std::make_unique<parse::Node>();
                    recv->kind = parse::Kind::kIdentExpr;
                    recv->name = "self";
                    recv->file_id = peek->file_id;
                    recv->tok = peek->tok;
                    for (int h = 0; h < depth; h++) {
                        auto hop = std::make_unique<parse::Node>();
                        hop->kind = parse::Kind::kFieldExpr;
                        hop->name = "_$base";
                        hop->file_id = peek->file_id;
                        hop->tok = peek->tok;
                        hop->children.push_back(std::move(recv));
                        recv = std::move(hop);
                    }
                    peek->kind = parse::Kind::kFieldExpr;   // peek->name stays the field
                    peek->children.clear();
                    peek->children.push_back(std::move(recv));
                }
            }
            parse::Node* base = e.children[0].get();
            while (base->kind == parse::Kind::kIndexExpr
                || base->kind == parse::Kind::kFieldExpr) {
                if (base->kind == parse::Kind::kIndexExpr && base->children[1])
                    resolveExpr(tree, *base->children[1], diag, unevaluated);
                base = base->children[0].get();
            }
            // A chain rooted at a DEREF — `^p^`, `^p^.f`, `^p^[i]`, `^p^.f[i]` — IS
            // addressable: the storage is the POINTEE, which the pointer already
            // reaches, so there is an address to hand back. Resolve the deref as an
            // ordinary READ (that recurses into the pointer operand, read-marking it
            // and checking definite assignment) and stop here: none of the ident
            // bookkeeping below applies, because no NAMED variable is being aliased.
            // The pointee is reached through a pointer either way, so taking its
            // address aliases nothing new; the pointer itself is only read.
            // Everything downstream was already built for this — classify's
            // kAddrOfExpr is operand-driven (it wraps whatever the operand inferred,
            // and its `^X^` CANCEL rule collapses the bare `^p^` to `p`), and
            // codegen's emitLvalueAddr / emitElementAddr both accept a deref base.
            // Resolve was the only stage refusing.
            if (base->kind == parse::Kind::kDerefExpr) {
                resolveExpr(tree, *base, diag, unevaluated);
                return;
            }
            // A STRING LITERAL is storage too — N bytes in the constant pool — so
            // `^"lit"[i]` / `^"lit"` have an address (canon constfold/string_literal.sl).
            if (base->kind == parse::Kind::kStringLiteral) return;
            if (base->kind != parse::Kind::kIdentExpr) {
                diagnostic::report(diag, {e.file_id, e.tok,
                    "The operand of '^' must be a variable or array element.",
                    {}});
                return;
            }
            int id = isQualified(*base)
                ? resolveQualifiedRef(tree, *base, diag)
                : resolveName(tree, base->name);
            if (id < 0) {
                if (!isQualified(*base)
                    && !reportPrivateImport(tree, base->name, base->file_id,
                                            base->tok, diag)) {
                    diagnostic::report(diag, {base->file_id, base->tok,
                        "Unresolved identifier '" + base->name + "'.", {}});
                }
                return;
            }
            parse::Entry const& entry = tree.entries[id];
            // `^fn` — a FUNCTION POINTER. Only the bare (possibly qualified) name: a
            // subscript / field chain never reaches a function. Which overload is
            // meant is classify's call (the target type picks it); here the name only
            // has to be a pointable function — not a template, not a method.
            if (entry.kind == parse::EntryKind::kFunction && base == e.children[0].get()) {
                if (entry.is_template) {
                    diagnostic::report(diag, {base->file_id, base->tok,
                        "Pointers to template functions are not supported.",
                        {{entry.file_id, entry.tok, "template declared here"}}});
                    return;
                }
                if (entry.is_deleted) {
                    diagnostic::report(diag, {base->file_id, base->tok,
                        "'" + base->name + "' is deleted and cannot be the target of a "
                        "function pointer.",
                        {{entry.file_id, entry.tok, "deleted here"}}});
                    return;
                }
                // owner_ns_frame -1 = a non-member; a frameless class entry
                // also carries -1, so never look it up.
                if (!entry.is_foreign && entry.owner_ns_frame >= 0
                    && parse::classEntryForFrame(tree, entry.owner_ns_frame) >= 0) {
                    diagnostic::report(diag, {base->file_id, base->tok,
                        "Pointers to methods are not supported.",
                        {{entry.file_id, entry.tok, "method declared here"}}});
                    return;
                }
                base->resolved_entry_id = id;
                return;
            }
            // Addressable = a storage-backed variable: a local (stack alloca; params
            // and the address-aliased receiver are kLocalVar too) or a global (static
            // `@`-storage). The rest of EntryKind has no runtime slot to point at —
            // kConst is substituted, kAlias/kNamespace/kClass are type/scope names,
            // kFunction is code. codegen's emitLvalueAddr addresses exactly these two.
            if (entry.kind != parse::EntryKind::kLocalVar
                && entry.kind != parse::EntryKind::kGlobalVar) {
                diagnostic::report(diag, {base->file_id, base->tok,
                    "Cannot take the address of '" + base->name + "'.",
                    {{entry.file_id, entry.tok, "declared here"}}});
                return;
            }
            base->resolved_entry_id = id;
            // Taking an address aliases the variable — it may be read or written
            // through the pointer. Mark it assigned (so the alias is not a
            // use-before-init) and read (so it is not swept as unused). Arrays
            // use the monotonic may-set, scalars the strict must-set. In an
            // unevaluated context (`sizeof(^x)`) no address is actually taken, so
            // the var is NOT marked assigned (a later real read still errors);
            // the read-mark below still fires.
            if (!unevaluated) {
                if (isArrayType(entry.slids_type)) tree.assigned_arrays.insert(id);
                else tree.initialized_locals.insert(id);
            }
            tree.read_locals.insert(id);
            noteCapture(tree, id);
            return;
        }
        case parse::Kind::kDerefExpr:
            // `value^` — dereference. The operand is a reference/iterator value;
            // resolve it normally (read-mark + definite-assignment). classify
            // verifies it is a pointer type and supplies the pointee type.
            if (e.children[0]) resolveExpr(tree, *e.children[0], diag, unevaluated);
            return;
        case parse::Kind::kIndexExpr:
            // `base[index]` rvalue read: resolve the base (an array read -> its
            // definite-assignment is required) and the index expression.
            for (auto& ch : e.children) {
                if (ch) resolveExpr(tree, *ch, diag, unevaluated);
            }
            return;
        case parse::Kind::kFieldExpr:
            // `base.field` — resolve the base lvalue. The field NAME is a member
            // of the base's class, resolved by classify against the ClassInfo
            // (which knows the field set); resolve only walks the base.
            if (e.children[0]) resolveExpr(tree, *e.children[0], diag, unevaluated);
            return;
        case parse::Kind::kMethodCallStmt:
            // A method-call EXPRESSION (`x = obj.method(args)`). Resolve the
            // receiver (children[0]) and args (children[1..]); classify binds the
            // method against the receiver's class and stamps the return type. An
            // explicit template type-list resolves here, in the call's scope.
            resolveTmplArgs(tree, e, diag);
            resolveMethodCallArgs(tree, e, diag, unevaluated);
            return;
        case parse::Kind::kCastExpr: {
            // `<Type^> operand` — resolve the operand as a read, then substitute
            // and validate the target type spelling (alias chains, void[] reject,
            // unknown-type). classify enforces the cast legality rules.
            if (e.children[0]) resolveExpr(tree, *e.children[0], diag, unevaluated);
            // `<const>` / `<mutable>` qualifier casts carry no target type (the
            // result is derived from the operand in classify) — nothing to resolve.
            if (e.text == "const" || e.text == "mutable") return;
            resolveDeclType(tree, e.return_type, e.file_id, e.tok, diag,
                            &e.return_type_seg_toks);
            return;
        }
        case parse::Kind::kConvertExpr: {
            // `(Type=operand)` — resolve the operand as a read, then substitute
            // and validate the target value type. classify enforces the grid
            // legality (value/pointer source, non-pointer target).
            resolveExpr(tree, *e.children[0], diag, unevaluated);
            resolveDeclType(tree, e.return_type, e.file_id, e.tok, diag,
                            &e.return_type_seg_toks);
            return;
        }
        case parse::Kind::kNewExpr: {
            // new T / new T[n] / new(addr) T[n]. Validate + alias-resolve the
            // element type, then resolve the array-size and placement-address
            // sub-expressions as value reads. classify computes the result type
            // (T^ / T[]) and checks the size is integer / the addr is buffer-class.
            resolveDeclType(tree, e.return_type, e.file_id, e.tok, diag);
            if (e.children[0]) resolveExpr(tree, *e.children[0], diag, unevaluated);  // size
            if (e.children[1]) resolveExpr(tree, *e.children[1], diag, unevaluated);  // addr
            if (e.children.size() > 2 && e.children[2])
                resolveExpr(tree, *e.children[2], diag, unevaluated);                 // ctor-args
            return;
        }
        case parse::Kind::kSizeofExpr: {
            // sizeof(T): grammar parsed a type spelling onto return_type — alias-
            // resolve + validate it. sizeof(expr): the operand is an expression;
            // an ident NAMING a type (alias / enum facet, bare or qualified) is
            // measured as that type (stamp the underlying on return_type, like
            // ##type), and any other operand is a value whose type classify
            // measures. sizeof never evaluates the operand.
            if (e.return_type != widen::kNoType) {
                resolveDeclType(tree, e.return_type, e.file_id, e.tok, diag);
                return;
            }
            parse::Node& operand = *e.children[0];
            if (operand.kind != parse::Kind::kIdentExpr) {
                resolveExpr(tree, operand, diag, /*unevaluated=*/true);
                return;
            }
            bool qualified = isQualified(operand);
            int id = qualified ? resolveQualifiedRef(tree, operand, diag)
                               : resolveName(tree, operand.name);
            if (id >= 0) {
                parse::EntryKind k = tree.entries[id].kind;
                if (k == parse::EntryKind::kClass) {
                    // A class TEMPLATE has no size — the type-list is required.
                    if (tree.entries[id].is_template) {
                        diagnostic::report(diag, {operand.file_id, operand.tok,
                            "Class template '" + operand.name
                            + "' requires a type-argument list.", {}});
                        return;
                    }
                    // A class name is a type; measure it via its slotful kSlid
                    // (classify lowers to the runtime __$sizeof). Drop the operand
                    // so it reads as a type sizeof.
                    e.return_type = tree.entries[id].slids_type;
                    e.children.clear();
                    return;
                }
                bool is_type = (k == parse::EntryKind::kAlias)
                    || (k == parse::EntryKind::kNamespace
                        && tree.entries[id].slids_type != widen::kNoType);   // enum facet
                if (k == parse::EntryKind::kAlias) {
                    // Measure the alias as a type, PRESERVING the alias wrapper
                    // (don't flatten to the target spelling): sizeof sees through it
                    // for the size, and keeping the kAlias lets constfold refresh a
                    // const-expression dim in the alias target (`alias V = int[N]`).
                    e.return_type =
                        widen::internAlias(tree.entries[id].name, tree.entries[id].slids_type);
                    return;
                }
                if (is_type) {
                    // Enum facet only here (kClass / kAlias returned above): its
                    // underlying primitive is the handle on the entry, and `id` is
                    // already scope-resolved (line above) — use it directly.
                    e.return_type = tree.entries[id].slids_type;
                    return;
                }
                if (k == parse::EntryKind::kLocalVar
                    || k == parse::EntryKind::kConst) {
                    if (qualified) operand.resolved_entry_id = id;
                    else resolveExpr(tree, operand, diag, /*unevaluated=*/true);
                    return;
                }
                char const* what = (k == parse::EntryKind::kFunction)
                    ? "function" : "namespace";
                diagnostic::report(diag, {operand.file_id, operand.tok,
                    "'" + operand.name + "' is a " + what
                        + ", not a value or a type.", {}});
                return;
            }
            // id < 0: every class has a kClass entry (handled above), so a bare
            // unresolved name here is genuinely unknown.
            // a qualified ref already reported its own resolution failure
            // (resolveQualifiedRef); only a bare unresolved name needs reporting.
            if (!qualified) {
                diagnostic::report(diag, {operand.file_id, operand.tok,
                    "'" + operand.name + "' is not a value or a type.", {}});
            }
            return;
        }
        case parse::Kind::kStringifyType: {
            // ##type's operand is either a VALUE (resolve it; classify reports its
            // labeled type) or a TYPE NAME — an alias or an enum's transparent type
            // facet, bare OR namespace-qualified — in which case ##type reports the
            // UNDERLYING (stamped on return_type for classify). A name that is
            // neither (a namespace, a function, undefined) is rejected here. A
            // non-ident operand is a value expression.
            parse::Node& operand = *e.children[0];
            if (operand.kind != parse::Kind::kIdentExpr) {
                for (auto& ch : e.children) {
                    if (ch) resolveExpr(tree, *ch, diag, /*unevaluated=*/true);
                }
                return;
            }
            bool qualified = isQualified(operand);
            int id = qualified ? resolveQualifiedRef(tree, operand, diag)
                               : resolveName(tree, operand.name);
            if (id >= 0) {
                // A bare FIELD -> `_$recv^.field`, so ##type reports the FIELD's type.
                if (tree.entries[id].kind == parse::EntryKind::kField) {
                    lowerFieldRef(tree, operand, id, diag);
                    return;
                }
                parse::EntryKind k = tree.entries[id].kind;
                if (k == parse::EntryKind::kClass) {
                    // A class name is a type; ##type reports the class itself.
                    e.return_type = tree.entries[id].slids_type;
                    return;
                }
                bool is_type = (k == parse::EntryKind::kAlias)
                    || (k == parse::EntryKind::kNamespace
                        && tree.entries[id].slids_type != widen::kNoType);   // enum facet
                if (is_type) {
                    // ##type of a TYPE NAME reports its UNDERLYING (intentional: a
                    // VALUE keeps its alias/enum label via classify's alias_label
                    // channel; a type name flattens). Resolve the entry's type through
                    // the canonical handle resolver — an alias target chases to its
                    // underlying, an enum facet already holds the primitive — then
                    // deep-strip the transparent layers; classify spells the result.
                    std::set<std::string> visiting;
                    bool reported = false;
                    widen::TypeRef u = resolveTypeRef(tree, tree.entries[id].slids_type,
                        visiting, reported, operand.file_id, operand.tok, diag);
                    e.return_type = widen::deepStrip(u);
                    return;
                }
                if (k == parse::EntryKind::kLocalVar
                    || k == parse::EntryKind::kConst) {
                    if (qualified) operand.resolved_entry_id = id;  // already resolved
                    else resolveExpr(tree, operand, diag, /*unevaluated=*/true);  // read-mark, no DA
                    return;
                }
                if (!e.quiet_diag) {
                    char const* what = (k == parse::EntryKind::kFunction)
                        ? "function" : "namespace";
                    diagnostic::report(diag, {operand.file_id, operand.tok,
                        "'" + operand.name + "' is a " + what
                            + ", not a value or an alias.", {}});
                }
                return;
            }
            // qualified: resolveQualifiedRef already reported the resolution error.
            // quiet_diag (`#x`): the sibling `^x` reports the unresolved operand.
            if (!qualified && !e.quiet_diag) {
                diagnostic::report(diag, {operand.file_id, operand.tok,
                    "'" + operand.name + "' is not a value or an alias.", {}});
            }
            return;
        }
        case parse::Kind::kStringLiteral:
        case parse::Kind::kIntLiteral:
        case parse::Kind::kUintLiteral:
        case parse::Kind::kCharLiteral:
        case parse::Kind::kBoolLiteral:
        case parse::Kind::kFloatLiteral:
        case parse::Kind::kNullptrLiteral:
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
        case parse::Kind::kDeleteStmt:
        case parse::Kind::kDtorCallStmt:
        case parse::Kind::kCallStmt:
        case parse::Kind::kExprStmt:
        case parse::Kind::kAliasDecl:
        case parse::Kind::kNamespaceDecl:
        case parse::Kind::kClassDef:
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
        case parse::Kind::kParam:
            assert(false && "resolveExpr: not an expression kind");
            return;
    }
}

// Write target (assign / aug-assign lhs) — must point at a LocalVar entry.
bool resolveAssignTarget(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    int id = isQualified(s) ? resolveQualifiedRef(tree, s, diag)
                            : resolveName(tree, s.name);
    if (id < 0) {
        if (!isQualified(s)) {
            diagnostic::report(diag, {s.file_id, s.tok,
                "Cannot assign to undeclared variable '" + s.name + "'.", {}});
        }
        return false;
    }
    parse::Entry const& entry = tree.entries[id];
    // Allowlist: a local variable (incl. a param) or a GLOBAL variable is an
    // assignable lvalue. Every other kind rejects — the kind is named by the shared
    // entryKindNoun (class -> "class", enum -> "enum", ...), matching the funnel's
    // reuse-reject and resolveCallTarget word-for-word.
    if (entry.kind != parse::EntryKind::kLocalVar
        && entry.kind != parse::EntryKind::kGlobalVar) {
        std::string what = entryKindNoun(entry);
        diagnostic::report(diag, {s.file_id, s.name_tok,
            "Cannot assign to " + what + " '" + s.name + "'.",
            {{entry.file_id, entry.tok, what + " declared here"}}});
        return false;
    }
    if (entry.kind == parse::EntryKind::kLocalVar)
        noteCapture(tree, id);   // an assigned host local is a (by-ref) capture
    s.resolved_entry_id = id;
    stampUsurp(tree, s, id);
    return true;
}

// Call target — must point at a Function entry.
bool resolveCallTarget(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    int id;
    if (isQualified(s)) {
        id = resolveQualifiedRef(tree, s, diag);
        if (id < 0) return false;
    } else {
        id = resolveName(tree, s.name);
        if (id < 0) {
            if (reportPrivateNameInInline(tree, s.name, s.file_id, s.tok,
                                          "calls", diag)) {
                return false;
            }
            if (reportPrivateImport(tree, s.name, s.file_id, s.tok, diag))
                return false;
            if (namespaceMemberExists(tree, s.name)) {
                diagnostic::report(diag, {s.file_id, s.tok,
                    "'" + s.name + "' needs a namespace qualifier.", {}});
            } else {
                diagnostic::report(diag, {s.file_id, s.tok,
                    "Unknown function '" + s.name + "'.", {}});
            }
            return false;
        }
    }
    parse::Entry const& entry = tree.entries[id];
    // A name resolving to a CLASS is a `Class(args)` construction, not a function
    // call — accept it (resolveUserCall branches to construction on this). The
    // arity is checked against the class fields in classify, not here.
    if (entry.kind == parse::EntryKind::kClass) {
        // Inside a class template's own instantiation, its bare name constructs
        // THE INSTANCE (self-construction in a method body).
        if (entry.is_template) {
            for (auto it = tree.tmpl_self_stack.rbegin();
                 it != tree.tmpl_self_stack.rend(); ++it) {
                if (templateFamily(tree, it->tmpl_entry) == templateFamily(tree, id)) {
                    id = it->instance_entry;
                    break;
                }
            }
        }
        s.resolved_entry_id = id;
        s.is_construction = true;
        return true;
    }
    // A bare `Name;` statement. A class constructs (above); a VALUE is a discarded read
    // (rewritten in resolveUserCall before reaching here). What remains: a FUNCTION name
    // is a call missing its `()` (never silently invoked); a namespace / type is not a
    // statement.
    if (s.parenless) {
        if (entry.kind == parse::EntryKind::kFunction) {
            diagnostic::report(diag, {s.file_id, s.name_tok,
                "Function call is missing parameter list '()'.", {}});
        } else {
            diagnostic::report(diag, {s.file_id, s.name_tok,
                "'" + s.name + "' is not a statement.", {}});
        }
        return false;
    }
    if (entry.kind != parse::EntryKind::kFunction) {
        std::string what = entryKindNoun(entry);
        if (widen::isFunctionPointer(entry.slids_type)) {
            diagnostic::report(diag, {s.file_id, s.name_tok,
                "'" + s.name + "' is a function pointer; call it as '" + s.name
                + "^(args)'.", {{entry.file_id, entry.tok, what + " declared here"}}});
            return false;
        }
        diagnostic::report(diag, {s.file_id, s.name_tok,
            "'" + s.name + "' is a " + what + ", not a function.",
            {{entry.file_id, entry.tok, what + " declared here"}}});
        return false;
    }
    // ARITY-ONLY TEMPLATE OVERLOADING: the argument count selects among the
    // same-scope same-name templates (their ranges are disjoint by
    // registration) — retarget BEFORE the type-list checks read the stamped
    // def. An EXPLICIT type-list forces the template even off a PLAIN stamp
    // (plain-beats-template applies to inference-dispatched calls only).
    // No fit leaves the original stamp; the existing arity/inference
    // diagnostics fire downstream.
    if (entry.is_template || !s.tmpl_args.empty()) {
        int pick = retargetTemplateByArity(tree, id, s.children.size());
        if (pick >= 0) id = pick;
    }
    s.resolved_entry_id = id;
    return true;
}

// User-function call (statement or expression form): resolve the target,
// check arity against the entry's param list, and cache return + param types
// for downstream stages. Then recurse into the argument expressions.
void resolveUserCall(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    AccessFileScope afs(tree, s.file_id);
    // A bare `Name;` STATEMENT (parenless, unqualified) that resolves to a VALUE
    // (variable / param / const) is a discarded READ — it "uses" the name (so the
    // unused-local sweep stays quiet) and evaluates to nothing. Rewrite it to a
    // kExprStmt holding the read; the pipeline evaluates-and-discards, exactly like a
    // postfix `arr[0];`. (A class name constructs, a function is a call missing its
    // `()`, a namespace/type is not a statement — all fall through to resolveCallTarget.)
    if (s.parenless && !isQualified(s)) {
        int id = resolveName(tree, s.name);
        if (id >= 0) {
            parse::EntryKind k = tree.entries[id].kind;
            if (k == parse::EntryKind::kLocalVar || k == parse::EntryKind::kConst) {
                auto rd = std::make_unique<parse::Node>();
                rd->kind = parse::Kind::kIdentExpr;
                rd->name = s.name;
                rd->name_tok = s.name_tok;
                rd->file_id = s.file_id;
                rd->tok = s.tok;
                s.kind = parse::Kind::kExprStmt;
                s.name.clear();
                s.children.clear();
                s.children.push_back(std::move(rd));
                resolveExpr(tree, *s.children[0], diag);
                return;
            }
        }
    }
    // A base-qualified call STATEMENT (`Base:method();`) is the static bypass: reframe it
    // to a method call on the base subobject and mark it (bypass_virtual) so desugar skips
    // vtable dispatch. Must run BEFORE resolveCallTarget's bare-method rewrite, which would
    // otherwise drop the `Base:` and rebind it as a dispatched `self.method()`. (The
    // expression form is handled by tryResolveBaseQualifier inside resolveExpr.)
    if (tryResolveBaseQualifier(tree, s, diag, /*unevaluated=*/false)) return;
    if (resolveCallTarget(tree, s, diag)) {
        // `Class(args)` construction: resolveCallTarget marked it (is_construction)
        // and stamped the class entry. There is no function arity / method / nested
        // logic to apply — classify validates the args against the class fields and
        // builds the per-field construction tuple. Just resolve the arg expressions
        // so names used in the args bind.
        if (s.is_construction) {
            // A class-TEMPLATE construction `Vec<int>(args)`: the type-list is
            // required; resolve it in the call's scope, canonicalize, instantiate
            // (memoized), and retarget the node at the instance — an ordinary
            // class construction from here on.
            if (tree.entries[s.resolved_entry_id].is_template) {
                int tid = s.resolved_entry_id;
                if (s.tmpl_args.empty()) {
                    diagnostic::report(diag, {s.file_id, s.name_tok,
                        "Class template '" + s.name
                        + "' requires a type-argument list.", {}});
                    return;
                }
                auto ti = tree.templates.find(tid);
                if (ti == tree.templates.end()) return;   // registration errored
                bool takes = false;
                std::string arities =
                    classFamilyArities(tree, tid, s.tmpl_args.size(), takes);
                if (!takes) {
                    diagnostic::report(diag, {s.file_id, s.name_tok,
                        "Wrong number of template arguments for '" + s.name + "': "
                        + arities + " expected, got " + std::to_string(s.tmpl_args.size())
                        + ".", {}});
                    return;
                }
                resolveTmplArgs(tree, s, diag);
                std::vector<widen::TypeRef> args;
                for (widen::TypeRef a : s.tmpl_args)
                    args.push_back(widen::removeConst(widen::deepStrip(a)));
                int iid = instantiateClassTemplate(tree, tid, args,
                                                   s.file_id, s.name_tok, diag);
                if (iid < 0) return;
                s.resolved_entry_id = iid;
                s.tmpl_args.clear();
                s.tmpl_arg_toks.clear();
            } else if (!s.tmpl_args.empty()) {
                diagnostic::report(diag, {s.file_id, s.name_tok,
                    "'" + s.name + "' is not a template class.", {}});
                return;
            }
            for (auto& ch : s.children) {
                if (ch) resolveExpr(tree, *ch, diag);
            }
            return;
        }
        parse::Entry const& callee = tree.entries[s.resolved_entry_id];
        // Explicit template arguments: only a template callee takes them; resolve
        // each in the CALL's scope (aliases, local classes) and check the count
        // against the template-list here, where the definition is at hand.
        if (!s.tmpl_args.empty() && !callee.is_template) {
            diagnostic::report(diag, {s.file_id, s.name_tok,
                "'" + s.name + "' is not a template function.", {}});
            return;
        }
        if (callee.is_template && !s.tmpl_args.empty()) {
            auto ti = tree.templates.find(s.resolved_entry_id);
            if (ti != tree.templates.end()
                && s.tmpl_args.size() != ti->second.def->type_params.size()) {
                diagnostic::report(diag, {s.file_id, s.name_tok,
                    "Wrong number of template arguments for '" + s.name + "': "
                    + std::to_string(ti->second.def->type_params.size())
                    + " expected, got " + std::to_string(s.tmpl_args.size()) + ".", {}});
                return;
            }
            resolveTmplArgs(tree, s, diag);
        }
        // A bare call that resolved to a sibling class METHOD (its owner frame is
        // a class). Author-speak: an implicit `self.method(args)`. Compiler-speak:
        // a method call on the receiver object `_$recv^`. Rewrite it to exactly
        // that — the receiver built from `_$recv` directly (buildRecvDeref),
        // mirroring the bare-FIELD rewrite, so a bare method call has the SAME
        // reach as a bare field access. classify binds the method against the
        // receiver's class + arity-checks; lowering prepends `_$recv` as the
        // implicit receiver. (The name resolved only because we are lexically
        // inside the class body, where `_$recv` is in scope; a member shadowed by
        // a local never reaches here and needs the explicit `self.method()` form.)
        if (callee.kind == parse::EntryKind::kFunction
            && callee.owner_ns_frame >= 0
            && parse::classEntryForFrame(tree, callee.owner_ns_frame) >= 0
            && !callee.is_foreign) {   // a class-scoped FOREIGN import is a namespace-style
                                       // member (no `self`), not a method — a plain call
            // A QUALIFIED spelling reaching here names a class OUTSIDE the self
            // chain (`A:fm()` from an unrelated class, an instance-qualified
            // `VB<int8>:tagv()` from a `VB<int>` derived, file scope): the
            // self-chain bypass already claimed `Self:`/`Base:`, and a method
            // has no receiver here. The rewrite below would DROP the qualifier
            // and rebind against the CURRENT class — a silent wrong target.
            if (isQualified(s)) {
                int cid = parse::classEntryForFrame(tree, callee.owner_ns_frame);
                std::string cls = tree.entries[cid].name;
                diagnostic::report(diag, {s.file_id, s.name_tok,
                    "Cannot call method '" + s.name + "' of class '" + cls
                    + "' without an instance: '" + cls + "' is not the current "
                    "class or one of its bases. Call it through an object "
                    "('obj." + s.name + "(...)').",
                    {{callee.file_id, callee.tok, "declared here"}}});
                return;
            }
            int owner_cls = parse::classEntryForFrame(tree, callee.owner_ns_frame);
            std::vector<int> cands = callee.is_template ? std::vector<int>{}
                : methodCandidates(tree, tree.entries[owner_cls].slids_type, callee.name);
            s.children.insert(s.children.begin(), buildRecvDeref(s.file_id, s.tok));
            s.kind = parse::Kind::kMethodCallStmt;
            s.resolved_entry_id = -1;   // classify re-binds via class-member lookup
            resolveExpr(tree, *s.children[0], diag);   // the receiver
            resolveCallArgs(tree, s, /*first=*/1, cands, /*offset=*/1, diag);
            return;
        }
        bool callee_nested = callee.kind == parse::EntryKind::kFunction
                          && callee.parent_frame_id != kGlobalFrame;
        if (tree.capture_floor >= 0 && tree.capture_node) {
            // Inside a nested function: calling another nested function (a
            // sibling) is unsupported; self-recursion is fine.
            if (callee_nested
                && s.resolved_entry_id != tree.capture_node->resolved_entry_id) {
                diagnostic::report(diag, {s.file_id, s.tok,
                    "Calling a sibling nested function is not supported.", {}});
            }
        } else if (callee_nested) {
            // Host-level call to a nested function: every captured host variable
            // must be definitely-assigned here. Deferred — the callee's captures
            // are known only after its body resolves (it may be defined later).
            // "Set" is the read path's rule: an in-place aggregate (array / tuple)
            // also counts when a slot was stored (assigned_arrays, the may-set,
            // which holds only aggregates) — so the snapshot is the union.
            std::set<int> set_here = tree.initialized_locals;
            set_here.insert(tree.assigned_arrays.begin(), tree.assigned_arrays.end());
            tree.nested_call_checks.push_back(
                {s.resolved_entry_id, std::move(set_here), s.file_id, s.tok});
        }
        // Count same-name free-function overloads in the callee's scope (file scope
        // for an unqualified call, or the callee's NAMESPACE however it is reached).
        // With more than one, the pick needs argument TYPES, which only exist after
        // inference — defer the arity check + signature cache to classify. A
        // single candidate keeps the precise arity error here.
        int overloads = 0;
        // An UNQUALIFIED call sees every scope whose same-name functions are bare-
        // visible here — each open namespace (`alias Ns;`, an enclosing namespace)
        // and file scope — as ONE overload set: a file-scope `print(Mine^)` does not
        // hide an imported `slids:print(String^)`. A nested (block) callee keeps its
        // shadowing single pick.
        s.overload_frames.clear();
        if (!isQualified(s) && callee.kind == parse::EntryKind::kFunction
            && (callee.owner_ns_frame >= 0 || callee.parent_frame_id == kGlobalFrame)) {
            std::string const name = callee.name;
            std::vector<int> frames;
            for (auto it = tree.open_ns_frames.rbegin();
                 it != tree.open_ns_frames.rend(); ++it) {
                int f = *it;
                if (std::find(frames.begin(), frames.end(), f) != frames.end()) continue;
                if (parse::classEntryForFrame(tree, f) >= 0) continue;   // methods: own path
                for (int id : tree.live_entry_ids) {
                    parse::Entry const& e = tree.entries[id];
                    if (e.kind == parse::EntryKind::kFunction && e.owner_ns_frame == f
                        && e.name == name && entryVisible(tree, id)) {
                        frames.push_back(f);
                        break;
                    }
                }
            }
            for (int id : tree.live_entry_ids) {
                parse::Entry const& e = tree.entries[id];
                if (e.kind == parse::EntryKind::kFunction && e.owner_ns_frame < 0
                    && e.parent_frame_id == kGlobalFrame && e.name == name
                    && entryVisible(tree, id)) {
                    frames.push_back(-1);
                    break;
                }
            }
            if (frames.size() > 1) {
                s.overload_frames = frames;
                overloads = 2;   // ranked by classify, whatever the count
            }
        }
        if (overloads == 0 && (!isQualified(s) || callee.owner_ns_frame >= 0)) {
            int owner = callee.owner_ns_frame;
            std::string const name = callee.name;
            for (parse::Entry const& e : tree.entries) {
                if (e.kind == parse::EntryKind::kFunction
                    && (owner < 0 ? e.owner_ns_frame < 0 : e.owner_ns_frame == owner)
                    && e.name == name) {
                    overloads++;
                }
            }
        }
        if (overloads <= 1) {
            parse::Entry const& entry = tree.entries[s.resolved_entry_id];
            std::size_t total = entry.param_types.size();
            std::size_t req = (std::size_t)entry.num_required;
            if (s.children.size() < req || s.children.size() > total) {
                std::string want = (req == total)
                    ? std::to_string(total)
                    : std::to_string(req) + " to " + std::to_string(total);
                diagnostic::report(diag, {s.file_id, s.tok,
                    "Function '" + s.name + "' expects " + want
                    + " arguments, got "
                    + std::to_string(s.children.size()) + ".", {}});
            } else {
                s.return_type = entry.slids_type;
                s.param_types = entry.param_types;
            }
        }
    }
    // ENUM CONTEXT for the arguments: the candidates are the callee's same-name
    // overloads in its own scope, plus every open scope the overload set spans.
    std::vector<int> cands;
    if (s.resolved_entry_id >= 0
        && tree.entries[s.resolved_entry_id].kind == parse::EntryKind::kFunction
        && !tree.entries[s.resolved_entry_id].is_template) {
        parse::Entry const& f = tree.entries[s.resolved_entry_id];
        for (int i = 0; i < static_cast<int>(tree.entries.size()); i++) {
            parse::Entry const& g = tree.entries[i];
            if (g.kind != parse::EntryKind::kFunction || g.name != f.name) continue;
            bool same = g.parent_frame_id == f.parent_frame_id
                     && g.owner_ns_frame == f.owner_ns_frame;
            for (int fr : s.overload_frames) {
                if (fr < 0 ? (g.owner_ns_frame < 0 && g.parent_frame_id == kGlobalFrame)
                           : g.owner_ns_frame == fr)
                    same = true;
            }
            if (same) cands.push_back(i);
        }
    }
    resolveCallArgs(tree, s, /*first=*/0, cands, /*offset=*/0, diag);
}

// ---- ENUM CONTEXT: call arguments --------------------------------------------
// A call argument lends no TARGET type at resolve — the overload is picked later,
// in classify — so the context comes from the CANDIDATES: every overload the call
// could reach whose parameter count fits. Per argument position, the enums those
// candidates' parameters are typed with:
//   * a bare name that resolves to nothing else is looked up in each of them —
//     exactly one enum having the member resolves it (MEMBERSHIP: `func(kLeft)`
//     is legal across `func(Hand)` / `func(Morality)`), two or more is ambiguous;
//   * any other argument is in context when exactly one enum is in play.
// Fallback only, like every other site. Templates are no candidates (a pattern
// parameter may name a type parameter).

// The methods named `name` across class `cls` and its bases (no templates).
std::vector<int> methodCandidates(parse::Tree& tree, widen::TypeRef cls,
                                  std::string const& name) {
    std::vector<int> ids;
    cls = widen::strip(widen::removeConst(widen::strip(cls)));
    if (widen::form(cls) != widen::Type::Form::kSlid) return ids;
    std::vector<int> frames = parse::classAndBaseFrames(tree, cls);
    for (int i = 0; i < static_cast<int>(tree.entries.size()); i++) {
        parse::Entry const& g = tree.entries[i];
        if (g.kind == parse::EntryKind::kFunction && g.name == name && !g.is_template
            && std::find(frames.begin(), frames.end(), g.owner_ns_frame) != frames.end())
            ids.push_back(i);
    }
    return ids;
}

// Resolve call args s.children[first..]: candidate parameter i + offset types arg i
// (offset 1 skips a method's receiver parameter).
void resolveCallArgs(parse::Tree& tree, parse::Node& s, std::size_t first,
                     std::vector<int> const& cands, std::size_t offset,
                     diagnostic::Sink& diag, bool unevaluated) {
    std::size_t nargs = s.children.size() > first ? s.children.size() - first : 0;
    // The candidates whose parameter count fits the call.
    std::vector<int> fit;
    for (int id : cands) {
        parse::Entry const& f = tree.entries[id];
        std::size_t total = f.param_types.size();
        std::size_t req = f.num_required > 0 ? static_cast<std::size_t>(f.num_required) : 0;
        if (total < offset) continue;
        std::size_t umin = req > offset ? req - offset : 0;
        if (nargs >= umin && nargs <= total - offset) fit.push_back(id);
    }
    for (std::size_t i = first; i < s.children.size(); i++) {
        if (!s.children[i]) continue;
        parse::Node& arg = *s.children[i];
        std::vector<int> frames;   // the distinct enums this position takes
        for (int id : fit) {
            int f = enumFrameForType(tree, tree.entries[id].param_types[i - first + offset]);
            if (f >= 0 && std::find(frames.begin(), frames.end(), f) == frames.end())
                frames.push_back(f);
        }
        int frame = frames.size() == 1 ? frames[0] : -1;
        if (frames.size() > 1 && arg.kind == parse::Kind::kIdentExpr && !isQualified(arg)
            && resolveName(tree, arg.name) < 0) {
            std::vector<int> hits;
            for (int f : frames)
                if (findMemberLive(tree, f, arg.name) >= 0) hits.push_back(f);
            if (hits.size() > 1) {
                diagnostic::report(diag, {arg.file_id, arg.tok,
                    "'" + arg.name + "' is ambiguous: it is a member of more than one "
                    "enum this argument's parameter may take. Qualify it.", {}});
                continue;
            }
            if (hits.size() == 1) frame = hits[0];
        }
        // A bare local ARRAY decays to a pointer to its storage. Passed where every
        // fitting candidate's param is `mutable`, the callee may WRITE it — an
        // alias like `^arr`: it counts as set (no use-before-init) and used. A
        // non-mutable param only reads through it, so the ordinary read check stays.
        if (!unevaluated && !fit.empty() && arg.kind == parse::Kind::kIdentExpr
            && !isQualified(arg)) {
            int id = resolveName(tree, arg.name);
            bool all_mutable = true;
            for (int fid : fit) {
                std::vector<bool> const& pm = tree.entries[fid].param_mutables;
                std::size_t pos = i - first + offset;
                if (pos >= pm.size() || !pm[pos]) { all_mutable = false; break; }
            }
            if (all_mutable && id >= 0
                && tree.entries[id].kind == parse::EntryKind::kLocalVar
                && isArrayType(tree.entries[id].slids_type))
                tree.assigned_arrays.insert(id);
        }
        EnumContext ectx(tree, frame);
        resolveExpr(tree, arg, diag, unevaluated);
    }
}

// A method-call node's receiver (children[0]) and args (children[1..]): the
// receiver resolves first, as a read; the args resolve in ENUM CONTEXT against the
// receiver class's same-name methods (the receiver's type PEEKED, through one
// pointer level — the same peek a call's return reads).
void resolveMethodCallArgs(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag,
                           bool unevaluated) {
    std::vector<int> cands;
    if (!s.children.empty() && s.children[0] && s.tmpl_args.empty()
        && !s.bypass_virtual) {
        widen::TypeRef b = widen::strip(
            peekIterableType(tree, *s.children[0], diag, /*peek_calls=*/true));
        if (widen::form(b) == widen::Type::Form::kPointer
            || widen::form(b) == widen::Type::Form::kIterator)
            b = widen::strip(widen::get(b).pointee);
        cands = methodCandidates(tree, b, s.name);
    }
    bool bare_arg = false;
    for (std::size_t i = 1; i < s.children.size(); i++)
        if (s.children[i] && isBareEnumMember(tree, *s.children[i])) bare_arg = true;
    if (bare_arg && reportMissingMethod(tree, s, diag)) return;
    if (!s.children.empty() && s.children[0])
        resolveExpr(tree, *s.children[0], diag, unevaluated);
    resolveCallArgs(tree, s, /*first=*/1, cands, /*offset=*/1, diag, unevaluated);
}

// Whether a statement (or statement list) can fall through to its successor.
// Abrupt = it always transfers control elsewhere (return / break / continue).
// Drives the if/else join (an abrupt arm doesn't constrain the post-merge
// init-set) and 2A unreachable-statement detection.
enum class Completion { Normal, Abrupt };

// Intersection of two definite-assignment init-sets (a "must" join).
std::set<int> intersectInit(std::set<int> const& a, std::set<int> const& b) {
    std::set<int> out;
    for (int id : a) {
        if (b.count(id) > 0) out.insert(id);
    }
    return out;
}

// Fold one break/continue point's init-set into a loop-frame accumulator. The
// first fold seeds it (top ∩ X = X); later folds intersect. `seen` carries the
// top sentinel so "no break/continue yet" stays distinct from "intersected to {}".
void foldLoopExit(std::set<int>& accum, bool& seen, std::set<int> const& cur) {
    if (!seen) { accum = cur; seen = true; }
    else        accum = intersectInit(accum, cur);
}

// Resolve a statement list, threading Completion: once a statement is Abrupt,
// the next reachable statement is flagged "Unreachable statement." (2A) and the
// rest of the list is skipped (dead code declares no locals). Returns Abrupt if
// any statement in the list completes abruptly.
Completion resolveStmtList(parse::Tree& tree,
                           std::vector<std::unique_ptr<parse::Node>>& stmts,
                           diagnostic::Sink& diag);
Completion resolveStmt(parse::Tree& tree, parse::Node& s,
                       diagnostic::Sink& diag);

// Understand `for (var : arr) {body}` over a fixed-size 1-D array WITHOUT
// lowering: register the loop var bound to the element, resolve the body with it
// in scope, run definite-assignment, and validate (one-dimensional; a by-ref
// var's base type must equal the element type). desugar builds the `_$idx`
// counter + the per-iteration element binding (by ref `v = ^arr[i]`, by value
// `v = arr[i]`, or typeless by value reusing/declaring v). The node is re-tagged
// kForArrayStmt; s.children stay [loop-var decl, array ident, body].

// Bind a for-loop variable through registerDeclarator: normal lexical scoping (a for-var
// may shadow an enclosing const / fn / class), a typeless one REUSES a visible local
// (DeclareOrReuse). The loop frame is already pushed, so the for-var lives in its own
// scope and an enclosing same-name entry is a legal shadow. A typeless one naming a FIELD
// drives the field: the node becomes a kStoreStmt holding just the `self.field` target
// ([0]); desugar supplies the element as the rhs. `infer_type` types a freshly-
// declared typeless var (the element type, or kNoType when classify infers it). Sets the
// loop-var node and flags a reuse as a store.
int forVarFieldId(parse::Tree const& tree, parse::Node const& var_decl) {
    if (var_decl.return_type != widen::kNoType) return -1;   // typed: a fresh local
    int id = resolveName(tree, var_decl.name);
    return (id >= 0 && tree.entries[id].kind == parse::EntryKind::kField) ? id : -1;
}

// The existing variable a TYPELESS for-variable names — a local, a global or a field —
// or -1. Canon: a loop variable is re-used if it exists in an enclosing scope.
int forVarReuseId(parse::Tree const& tree, parse::Node const& var_decl) {
    if (var_decl.return_type != widen::kNoType) return -1;   // typed: a fresh local
    int id = resolveName(tree, var_decl.name);
    if (id < 0) return -1;
    parse::EntryKind k = tree.entries[id].kind;
    return (k == parse::EntryKind::kLocalVar || k == parse::EntryKind::kGlobalVar
         || k == parse::EntryKind::kField) ? id : -1;
}

// A TYPELESS for-variable naming something that is not a variable (a constant, a function,
// a class, ...) is the error an assignment to it would be, never a silent shadow — the
// registrar's rule, for the array / class heads that settle their type before (or
// without) reaching it. True when rejected.
bool rejectForVarName(parse::Tree const& tree, parse::Node const& var_decl,
                      diagnostic::Sink& diag) {
    if (var_decl.return_type != widen::kNoType
        || forVarReuseId(tree, var_decl) >= 0) return false;
    int id = resolveName(tree, var_decl.name);
    if (id < 0) return false;
    parse::Entry const& prev = tree.entries[id];
    std::string what = entryKindNoun(prev);
    diagnostic::report(diag, {var_decl.file_id, var_decl.name_tok,
        "Cannot assign to " + what + " '" + var_decl.name + "'.",
        {{prev.file_id, prev.tok, what + " declared here"}}});
    return true;
}

void bindForVar(parse::Tree& tree, parse::Node& var_decl, widen::TypeRef infer_type,
                diagnostic::Sink& diag) {
    if (int fid = forVarFieldId(tree, var_decl); fid >= 0) {
        var_decl.children.push_back(buildFieldLvalue(tree, var_decl.name, fid,
            var_decl.file_id, var_decl.name_tok, diag));
        var_decl.kind = parse::Kind::kStoreStmt;
        return;
    }
    bool typeless = (var_decl.return_type == widen::kNoType);
    DeclInfo d;
    d.name = var_decl.name;
    d.file_id = var_decl.file_id;
    d.name_tok = var_decl.name_tok;
    d.type = typeless ? infer_type : var_decl.return_type;
    bool reused = false;
    var_decl.resolved_entry_id = registerDeclarator(
        tree, d, typeless ? BindMode::DeclareOrReuse : BindMode::Declare,
        reused, diag);
    if (reused) var_decl.kind = parse::Kind::kAssignStmt;
}

Completion understandForArray(parse::Tree& tree, parse::Node& s, int arr_id,
                              diagnostic::Sink& diag) {
    parse::Node& arr_ref = *s.children[1];
    parse::Node& var_decl = *s.children[0];
    if (rejectForVarName(tree, var_decl, diag)) return Completion::Normal;
    // Element type + length come off the array handle STRUCTURALLY (one subscript
    // strips the first dim). strip() sees through an alias-typed array.
    widen::TypeRef arrS = widen::strip(tree.entries[arr_id].slids_type);
    // A NON-MUTABLE sized-array PARAM munges to a pointer-to-const-array (`int[3]`
    // -> `((const int)[3])^`) — but only AFTER bodies resolve, so the entry still
    // reads plain here. Apply the same element-wise promise now: a by-ref loop var
    // carries the const (a body write hits the wall), a declared plain `T^`
    // mismatches, and a by-value read is unaffected.
    if (tree.entries[arr_id].is_param && !tree.entries[arr_id].param_mutable) {
        arrS = widen::strip(widen::deepConst(arrS));
    }
    widen::TypeRef aelem = widen::get(arrS).elem;
    std::vector<int> adims = widen::get(arrS).dims;
    widen::TypeRef elemRef = (adims.size() <= 1)
        ? aelem
        : widen::internArray(aelem, std::vector<int>(adims.begin() + 1, adims.end()));
    int afile = arr_ref.file_id, atok = arr_ref.tok;
    // A multi-dim array iterates its OUTER dim; each element is the (N-1)-D
    // sub-array `elemRef` — a non-primitive element, forced by-ref below.
    int vfile = var_decl.file_id, vtok = var_decl.name_tok;
    // Resolve the loop var's declared type (alias leaf) so it matches the
    // already-resolved element type and the desugared binding carries the alias.
    if (var_decl.return_type != widen::kNoType) {
        std::set<std::string> visiting;
        bool reported = false;
        var_decl.return_type = resolveTypeRef(tree, var_decl.return_type, visiting,
                                              reported, vfile, vtok, diag);
    }
    // A const-expression dim in the loop var's TYPE (a tuple slot) — resolve in the
    // enclosing scope (before the loop frame) so constfold folds + bakes it.
    for (auto& d : var_decl.dim_exprs)
        if (d) resolveExpr(tree, *d, diag);
    bool by_ref = isReferenceType(var_decl.return_type);
    if (by_ref) {
        // A by-ref loop var `T^` references the element type T (pointee == elem).
        // CONST FLOW: a const element keeps its const through the reference — a
        // declared plain `T^` over `const T` elements would drop it (writes
        // through the loop var would land in const storage), so it mismatches.
        widen::TypeRef pointeeRef = widen::get(widen::strip(var_decl.return_type)).pointee;
        if (widen::strip(pointeeRef) != widen::strip(elemRef)
            || (elemRef != widen::removeConst(elemRef)
                && pointeeRef == widen::removeConst(pointeeRef))) {
            // The loop var is a reference whose pointee ISN'T the element. If the
            // loop var type IS the element type, this is a by-VALUE copy of a
            // reference-typed element (`int^ v : int^[]` — a by-ref binding would
            // need `int^^ v`); otherwise it's a genuine mismatch.
            if (widen::deepStrip(var_decl.return_type) == widen::deepStrip(elemRef)) {
                by_ref = false;
            } else {
                diagnostic::report(diag, {vfile, vtok,
                    "Loop variable type '" + widen::spellOrEmpty(var_decl.return_type)
                        + "' does not match the array element type '"
                        + widen::spell(elemRef) + "'.", {}});
                return Completion::Normal;
            }
        }
    }
    // A NON-PRIMITIVE element (a sub-array of a multi-dim array, a tuple, or a
    // slid) can't be bound by value — it must be iterated by REFERENCE. A typeless
    // loop var is FORCED to a reference (`^arr[i]`); a declared by-value one errors.
    widen::Type::Form ef = widen::form(widen::strip(elemRef));
    bool elem_aggregate = (ef == widen::Type::Form::kArray
                        || ef == widen::Type::Form::kTuple
                        || ef == widen::Type::Form::kSlid);
    if (elem_aggregate && !by_ref) {
        if (var_decl.return_type != widen::kNoType) {
            diagnostic::report(diag, {vfile, vtok,
                "A for-loop over an array with non-primitive elements must use a "
                "reference loop variable.", {}});
            return Completion::Normal;
        }
        // A REUSED variable keeps its own type (classify checks it IS a compatible
        // reference).
        if (forVarReuseId(tree, var_decl) < 0)
            var_decl.return_type = widen::internPointer(elemRef);   // -> `^arr[i]`
        by_ref = true;
    }
    // `ref^ :` — infer-as-reference over a primitive element (an aggregate element
    // already forced the reference above). A visible same-name local may be REUSED
    // only if it IS a compatible reference — `Elem^` or `(const Elem)^` (the binding
    // reseats the reference, which a const POINTEE permits); a primitive or an
    // iterator of the same name is a compile error, never a silent shadow. A
    // const ELEMENT must keep its const through the reference (the flow rule).
    if (var_decl.infer_ref && !by_ref) {
        int prev = resolveName(tree, var_decl.name);
        if (forVarFieldId(tree, var_decl) >= 0) {
            // A field may still be untyped here; classify applies the same rule.
        } else if (prev >= 0
            && (tree.entries[prev].kind == parse::EntryKind::kLocalVar
             || tree.entries[prev].kind == parse::EntryKind::kGlobalVar)) {
            widen::TypeRef pt = widen::strip(parse::entryType(tree, prev));
            bool ok = widen::form(pt) == widen::Type::Form::kPointer
                && widen::deepStrip(widen::get(pt).pointee)
                       == widen::deepStrip(elemRef)
                && (elemRef == widen::removeConst(elemRef)
                    || widen::get(pt).pointee
                           != widen::removeConst(widen::get(pt).pointee));
            if (!ok) {
                diagnostic::report(diag, {vfile, vtok,
                    "'" + var_decl.name + "' is declared '"
                    + widen::spellOrEmpty(parse::entryType(tree, prev))
                    + "'; an infer-as-reference loop variable must reuse a "
                      "reference to the element type ('"
                    + widen::spell(widen::internPointer(elemRef)) + "').",
                    {{tree.entries[prev].file_id, tree.entries[prev].tok,
                      "declared here"}}});
                return Completion::Normal;
            }
        } else {
            // Fresh: the loop var declares as `Elem^` (a const element rides).
            var_decl.return_type = widen::internPointer(elemRef);
        }
        by_ref = true;
    }
    // Stamp the ident (classify asserts resolve did) and apply the definite-
    // assignment side effects the desugared element binding used to carry:
    //  - by REFERENCE (`^arr[_$idx]`): the array is FILLED through element
    //    references — it need not be initialized first, and is marked assigned.
    //  - by VALUE (`arr[_$idx]`): each element is READ, so the array must already
    //    be initialized (mirrors the read-before-write check). A GLOBAL has static /
    //    lazy storage — always initialized (its first touch constructs it) — so the
    //    definite-assignment check does not apply to it.
    // Either way the array is read every iteration, so it is never unused.
    arr_ref.resolved_entry_id = arr_id;
    if (by_ref) {
        tree.assigned_arrays.insert(arr_id);
    } else if (tree.entries[arr_id].kind != parse::EntryKind::kGlobalVar
            && tree.assigned_arrays.count(arr_id) == 0) {
        diagnostic::report(diag, {afile, atok,
            "Use of uninitialized variable '" + tree.entries[arr_id].name + "'.",
            {}});
    }
    tree.read_locals.insert(arr_id);
    // Scope the loop var to the loop, resolve the body with it bound to an element.
    parse::pushFrame(tree);
    std::vector<int> saved_body_locals = std::move(tree.body_locals);
    tree.body_locals.clear();
    std::set<int> entry_set = tree.initialized_locals;   // S (possibly-zero body)
    // Bind the loop var through the shared registrar (typeless declares as the element).
    bindForVar(tree, var_decl, elemRef, diag);
    // An infer-as-reference REUSE keeps the enclosing reference's own type
    // (`(const Elem)^` stays const); stamp it on the decl node so desugar's
    // by-ref test (node type = pointer-to-element) sees the reused reference.
    if (var_decl.infer_ref && var_decl.kind == parse::Kind::kAssignStmt
        && var_decl.resolved_entry_id >= 0) {
        var_decl.return_type = parse::entryType(tree, var_decl.resolved_entry_id);
    }
    // The loop var is (re)bound at the top of every iteration, so the body sees
    // it initialized; whether it is READ is left to the body (an unused loop var
    // is swept like any other).
    if (var_decl.resolved_entry_id >= 0) {
        tree.initialized_locals.insert(var_decl.resolved_entry_id);
    }
    tree.loop_stack.push_back({});
    tree.loop_stack.back().name = s.label.empty() ? "for" : s.label;
    resolveStmt(tree, *s.children[2], diag);   // body
    tree.loop_stack.pop_back();
    sweepUnusedLocals(tree, diag);
    tree.body_locals = std::move(saved_body_locals);
    parse::popFrame(tree);
    tree.initialized_locals = std::move(entry_set);   // possibly-zero: after = S
    s.kind = parse::Kind::kForArrayStmt;   // understood; desugar lowers it
    return Completion::Normal;
}

// The return type every overload in an overload set DECLARES, or kNoType when they
// disagree (the winner is picked only by classify's ranking) or one is a template
// (its return may name a template parameter). A function entry's slids_type IS its
// return type.
widen::TypeRef unanimousReturn(parse::Tree& tree, std::vector<int> const& ids) {
    widen::TypeRef ret = widen::kNoType;
    for (int id : ids) {
        parse::Entry const& f = tree.entries[id];
        if (f.is_template || f.slids_type == widen::kNoType) return widen::kNoType;
        if (ret == widen::kNoType) ret = f.slids_type;
        else if (f.slids_type != ret) return widen::kNoType;
    }
    return ret;
}

// The return type every overload of method `name` declares across class `cls`
// and its bases (unanimousReturn), or kNoType. `cls` may arrive const-wrapped.
widen::TypeRef peekMethodReturn(parse::Tree& tree, widen::TypeRef cls,
                                std::string const& name) {
    cls = widen::strip(widen::removeConst(widen::strip(cls)));
    if (widen::form(cls) != widen::Type::Form::kSlid) return widen::kNoType;
    std::vector<int> frames = parse::classAndBaseFrames(tree, cls);
    std::vector<int> ids;
    for (int i = 0; i < static_cast<int>(tree.entries.size()); i++) {
        parse::Entry const& g = tree.entries[i];
        if (g.kind == parse::EntryKind::kFunction && g.name == name
            && std::find(frames.begin(), frames.end(), g.owner_ns_frame) != frames.end())
            ids.push_back(i);
    }
    return unanimousReturn(tree, ids);
}

// A CALL's return type at resolve, for ENUM CONTEXT — QUIET (a peek never reports;
// the call's own resolution does). `f(args)`: the unqualified name's overloads (same
// frame, same owner); `recv.m(args)`: the receiver's type peeked (through one pointer
// level), then the method's overloads across the class and its bases. Either way the
// answer stands only when every overload agrees (unanimousReturn).
widen::TypeRef peekCallReturn(parse::Tree& tree, parse::Node& e, diagnostic::Sink& diag) {
    std::vector<int> ids;
    if (e.kind == parse::Kind::kCallExpr) {
        if (isQualified(e) || !e.tmpl_args.empty()) return widen::kNoType;
        int id = resolveName(tree, e.name);
        if (id < 0 || tree.entries[id].kind != parse::EntryKind::kFunction)
            return widen::kNoType;
        parse::Entry const& f = tree.entries[id];
        for (int i = 0; i < static_cast<int>(tree.entries.size()); i++) {
            parse::Entry const& g = tree.entries[i];
            if (g.kind == parse::EntryKind::kFunction && g.name == f.name
                && g.parent_frame_id == f.parent_frame_id
                && g.owner_ns_frame == f.owner_ns_frame)
                ids.push_back(i);
        }
        return unanimousReturn(tree, ids);
    }
    if (e.children.empty() || !e.children[0] || !e.tmpl_args.empty())
        return widen::kNoType;
    widen::TypeRef b = widen::strip(
        peekIterableType(tree, *e.children[0], diag, /*peek_calls=*/true));
    if (widen::form(b) == widen::Type::Form::kPointer
        || widen::form(b) == widen::Type::Form::kIterator)
        b = widen::strip(widen::get(b).pointee);
    return peekMethodReturn(tree, b, e.name);
}

// A cast's target-type SPELLING, read QUIETLY for a peek that may run before the
// cast resolves (a comparison peeks its operands first): a bare alias / class
// name follows to its target through pointer / iterator / array / const layers.
// Never diagnoses, never instantiates — a qualified or template spelling stays as
// written (no context). An already-resolved type passes through unchanged.
widen::TypeRef peekSpelledType(parse::Tree& tree, widen::TypeRef t, int depth = 0) {
    using F = widen::Type::Form;
    if (t == widen::kNoType || depth > 64) return t;
    widen::Type const& ty = widen::get(t);
    switch (ty.form) {
        case F::kPointer:
            return widen::internPointer(peekSpelledType(tree, ty.pointee, depth + 1));
        case F::kIterator:
            return widen::internIterator(peekSpelledType(tree, ty.pointee, depth + 1));
        case F::kArray: {
            std::vector<int> dims = ty.dims;
            return widen::internArray(peekSpelledType(tree, ty.elem, depth + 1), dims);
        }
        case F::kConst:
            return widen::internConst(peekSpelledType(tree, ty.underlying, depth + 1));
        case F::kSlid: {
            if (ty.def_id == widen::kTmplParamDefId) return t;
            if (ty.name.find(':') != std::string::npos) return t;
            int id = resolveName(tree, ty.name);
            if (id < 0 || tree.entries[id].is_template) return t;
            if (tree.entries[id].kind == parse::EntryKind::kClass)
                return tree.entries[id].slids_type;
            if (tree.entries[id].kind == parse::EntryKind::kAlias)
                return peekSpelledType(tree, tree.entries[id].slids_type, depth + 1);
            return t;
        }
        case F::kAlias:
        case F::kTuple:
        case F::kTmplUse:
        case F::kFunction:
        case F::kNone:
        case F::kPrimitive:
        case F::kVoid:
        case F::kAnyptr:
            return t;
    }
    return t;
}

// Best-effort tuple/array type of a for-iterable, derived at RESOLVE time (before
// classify) for the forms whose type is structural: a variable, a deref of a
// typed pointer (`ref^`), an array element / tuple slot index, a function call's
// return. Returns kNoType when the type isn't resolvable here (e.g. a computed
// tuple rvalue — that needs classify). Only LOOKS NAMES UP (resolveName /
// resolveCallTarget), so the iterable's real resolution still happens when the
// rebuilt kForLongStmt is re-resolved.
widen::TypeRef peekIterableType(parse::Tree& tree, parse::Node& e,
                                diagnostic::Sink& diag, bool peek_calls) {
    // if/else (not a switch — -Wswitch-enum would demand every parse::Kind).
    if (e.kind == parse::Kind::kIdentExpr) {
        int id = isQualified(e) ? resolveQualifiedRef(tree, e, diag)
                                : resolveName(tree, e.name);
        if (id < 0) return widen::kNoType;
        // Any STORAGE-backed name peeks its declared type: a local, a global, a
        // (runtime) const, or a class FIELD (a bare field as a member-expr BASE —
        // the field-access lowering fires when the iterable itself resolves).
        parse::EntryKind k = tree.entries[id].kind;
        if (k != parse::EntryKind::kLocalVar && k != parse::EntryKind::kGlobalVar
            && k != parse::EntryKind::kConst && k != parse::EntryKind::kField)
            return widen::kNoType;
        if (tree.entries[id].slids_type == widen::kNoType)
            return tree.entries[id].peek_type;   // inferred: `p = new T;`
        return tree.entries[id].slids_type;
    }
    if (e.kind == parse::Kind::kFieldExpr) {
        // `base.field` — the field's declared type off the base class's layout.
        // The base may peek as the class itself or as a pointer to it (`self`
        // arrives as the receiver's pointee; a convention param as `(const T)^`
        // — classify auto-derefs its uses, so peek reads through one level).
        if (e.children.empty() || !e.children[0]) return widen::kNoType;
        widen::TypeRef b = widen::strip(peekIterableType(tree, *e.children[0], diag, peek_calls));
        if (widen::form(b) == widen::Type::Form::kPointer
            || widen::form(b) == widen::Type::Form::kIterator) {
            b = widen::strip(widen::get(b).pointee);
        }
        b = widen::strip(widen::removeConst(b));
        // An inherited field (or field alias): walk the base chain until a class
        // declares it.
        return peekMemberType(tree, b, e.name);
    }
    if (e.kind == parse::Kind::kDerefExpr) {
        widen::TypeRef b = widen::strip(peekIterableType(tree, *e.children[0], diag, peek_calls));
        if (widen::form(b) == widen::Type::Form::kPointer
            || widen::form(b) == widen::Type::Form::kIterator) {
            return widen::get(b).pointee;
        }
        return widen::kNoType;
    }
    if (e.kind == parse::Kind::kIndexExpr) {
        widen::TypeRef b = widen::strip(peekIterableType(tree, *e.children[0], diag, peek_calls));
        if (widen::form(b) == widen::Type::Form::kArray) {
            std::vector<int> dims = widen::get(b).dims;
            if (dims.size() <= 1) return widen::get(b).elem;
            return widen::internArray(widen::get(b).elem,
                std::vector<int>(dims.begin() + 1, dims.end()));
        }
        if (widen::form(b) == widen::Type::Form::kTuple
            && e.children[1]->kind == parse::Kind::kIntLiteral) {
            long k = std::strtol(e.children[1]->text.c_str(), nullptr, 10);
            std::vector<widen::TypeRef> const& slots = widen::get(b).slots;
            if (k >= 0 && k < static_cast<long>(slots.size())) return slots[k];
        }
        // A CLASS base indexes through op[]: the element is what op[] declares
        // (a returned reference names the element lvalue itself). Only the base
        // must be typed — the index's type matters only to overloads that
        // disagree, and then unanimousReturn already gives up.
        widen::TypeRef r = peekMethodReturn(tree, b, "op[]");
        if (widen::form(widen::strip(r)) == widen::Type::Form::kPointer)
            return widen::get(widen::strip(r)).pointee;
        return r;
    }
    if (e.kind == parse::Kind::kAddrOfExpr) {
        // `^lvalue` — a reference to whatever the operand peeks as.
        if (e.children.empty() || !e.children[0]) return widen::kNoType;
        widen::TypeRef b = peekIterableType(tree, *e.children[0], diag, peek_calls);
        return b == widen::kNoType ? widen::kNoType : widen::internPointer(b);
    }
    if (peek_calls && (e.kind == parse::Kind::kCastExpr
                       || e.kind == parse::Kind::kConvertExpr)) {
        // The target type is SPELLED: `<T^> p` / `(T = x)`. A `<const>` /
        // `<mutable>` qualifier cast spells none — its type is the operand's.
        // Gated with the calls, so the for-iterable dispatch is untouched.
        if (e.kind == parse::Kind::kCastExpr && (e.text == "const" || e.text == "mutable"))
            return e.children[0] ? peekIterableType(tree, *e.children[0], diag, peek_calls)
                                 : widen::kNoType;
        return peekSpelledType(tree, e.return_type);
    }
    if (peek_calls && (e.kind == parse::Kind::kCallExpr
                       || e.kind == parse::Kind::kMethodCallStmt))
        return peekCallReturn(tree, e, diag);
    if (e.kind == parse::Kind::kCallExpr) {
        // A function entry's slids_type IS its return type (parse::Entry).
        if (!resolveCallTarget(tree, e, diag)) return widen::kNoType;
        return tree.entries[e.resolved_entry_id].slids_type;
    }
    return widen::kNoType;
}
// (The lvalue-vs-spill test for a for-iterable is parse::iterableIsLvalue —
// shared with desugar's lowerForTuple, which re-derives the same decision.)

// Understand `for (v : <iterable>) {body}` over a homogeneous tuple WITHOUT
// lowering: validate (non-literal homogeneity), register the loop var bound to a
// slot, resolve the iterable + body, run definite-assignment, and re-tag the node
// kForTupleStmt. The iterable is a tuple LITERAL (is_literal), an LVALUE (a var /
// `ref^` deref / index — iterated IN PLACE), or an rvalue call (SPILLED to a temp
// in desugar). desugar builds the `_$idx` counter, the `_$iter` walking iterator
// (as `<T[]><void^>` of the storage address, so a `ref^` iterable dodges
// addr-of-through-deref) and the per-iteration binding. A literal's slot
// homogeneity is checked in classify (slot types aren't known here); `tuple_type`
// is kNoType for a literal.
Completion understandForTuple(parse::Tree& tree, parse::Node& s,
                              widen::TypeRef tuple_type, bool is_literal,
                              bool is_lvalue, diagnostic::Sink& diag) {
    parse::Node& it_ref = *s.children[1];     // the iterable expression
    parse::Node& var_decl = *s.children[0];
    int ifile = it_ref.file_id, itok = it_ref.tok;
    (void)is_lvalue;   // desugar re-derives spill-vs-in-place from it_ref's kind
    // A non-literal with a KNOWN type has its slot types here, so check homogeneity
    // (the iterator strides by one slot type). A literal — or a TYPELESS local,
    // kNoType until classify — defers the check (and the is-it-a-tuple guard).
    if (!is_literal && tuple_type != widen::kNoType) {
        std::vector<widen::TypeRef> slots = widen::get(widen::strip(tuple_type)).slots;
        for (std::size_t i = 1; i < slots.size(); i++) {
            if (widen::deepStrip(slots[i]) != widen::deepStrip(slots[0])) {
                diagnostic::report(diag, {ifile, itok,
                    "A for-loop over a tuple requires a homogeneous tuple.", {}});
                return Completion::Normal;
            }
        }
    }
    int vfile = var_decl.file_id, vtok = var_decl.name_tok;
    if (var_decl.return_type != widen::kNoType) {   // resolve alias leaves in T^
        std::set<std::string> visiting;
        bool reported = false;
        var_decl.return_type = resolveTypeRef(tree, var_decl.return_type, visiting,
                                              reported, vfile, vtok, diag);
    }
    // A const-expression dim in the loop var's TYPE (a tuple slot) — resolve in the
    // enclosing scope (before the loop frame) so constfold folds + bakes it.
    for (auto& d : var_decl.dim_exprs)
        if (d) resolveExpr(tree, *d, diag);
    // Resolve the iterable: an lvalue (var / `ref^` / index) is read + init-checked
    // + use-marked; a literal's / call's sub-expressions resolve.
    resolveExpr(tree, it_ref, diag);
    // Scope the loop var to the loop; resolve the body with it bound to a slot.
    parse::pushFrame(tree);
    std::vector<int> saved_body_locals = std::move(tree.body_locals);
    tree.body_locals.clear();
    std::set<int> entry_set = tree.initialized_locals;   // S (possibly-zero body)
    // Bind the loop var through the shared registrar (typeless tuple slot type is
    // classify-inferred from slot 0, so infer_type is kNoType).
    bindForVar(tree, var_decl, widen::kNoType, diag);
    if (var_decl.resolved_entry_id >= 0) {
        tree.initialized_locals.insert(var_decl.resolved_entry_id);
    }
    tree.loop_stack.push_back({});
    tree.loop_stack.back().name = s.label.empty() ? "for" : s.label;
    resolveStmt(tree, *s.children[2], diag);   // body
    tree.loop_stack.pop_back();
    sweepUnusedLocals(tree, diag);
    tree.body_locals = std::move(saved_body_locals);
    parse::popFrame(tree);
    tree.initialized_locals = std::move(entry_set);   // possibly-zero: after = S
    s.kind = parse::Kind::kForTupleStmt;   // understood; desugar lowers it
    return Completion::Normal;
}

// ---- for-class: iterate a user class by protocol -------------------------------
// A class is iterable if it defines begin/end/next (arity 0/0/1, all returning the
// SAME type, which next also takes) OR size/op[] (arity 0/1, op[] returning a
// reference). Unlike array/tuple (understood here, lowered in desugar), for-class
// LOWERS AT RESOLVE — it rebuilds the node as a kForLongStmt over METHOD CALLS and
// re-resolves it, so classify's ordinary pass infers the calls (a call synthesized
// in desugar would never be classified). Same model as enum-for.

// Find a class METHOD by name across the class's own frame and its bases (most-
// derived first); -1 if none. Name-based (not overload-aware): the protocol methods
// are identified by name, and a malformed one is caught by the arity/return checks.
int findClassMethodByName(parse::Tree const& tree, widen::TypeRef cls,
                          std::string const& name) {
    for (int fr : parse::classAndBaseFrames(tree, cls)) {
        int id = parse::findMemberDeclared(tree, fr, name);
        if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kFunction)
            return id;
    }
    return -1;
}

// The classification of one for-class protocol family. A method's param_types
// carries the `_$recv` receiver at [0], so user-arity == param_types.size() - 1.
struct ForClassProto {
    enum Status { Absent, Bad, Good } status = Absent;
    std::string reason;
    widen::TypeRef ret = widen::kNoType;   // begin's iterator / op[]'s element ref
};

ForClassProto classifyBeginEndNext(parse::Tree const& tree, widen::TypeRef cls,
                                   std::string const& cname) {
    int b = findClassMethodByName(tree, cls, "begin");
    int e = findClassMethodByName(tree, cls, "end");
    int n = findClassMethodByName(tree, cls, "next");
    ForClassProto d;
    int present = (b >= 0) + (e >= 0) + (n >= 0);
    if (present == 0) return d;                       // Absent
    if (present < 3) {
        std::string missing;
        auto add = [&](char const* nm) {
            if (!missing.empty()) missing += ", ";
            missing += nm;
        };
        if (b < 0) add("begin");
        if (e < 0) add("end");
        if (n < 0) add("next");
        d.status = ForClassProto::Bad;
        d.reason = "Type '" + cname + "' defines some of begin/end/next but not all; "
                   "missing " + missing + ".";
        return d;
    }
    if (tree.entries[b].param_types.size() != 1
        || tree.entries[e].param_types.size() != 1
        || tree.entries[n].param_types.size() != 2) {
        d.status = ForClassProto::Bad;
        d.reason = "Methods begin/end/next on type '" + cname
                 + "' must have arity 0/0/1.";
        return d;
    }
    widen::TypeRef rb = tree.entries[b].slids_type;
    if (widen::strip(rb) != widen::strip(tree.entries[e].slids_type)
        || widen::strip(rb) != widen::strip(tree.entries[n].slids_type)
        || widen::strip(rb) != widen::strip(tree.entries[n].param_types[1])) {
        d.status = ForClassProto::Bad;
        d.reason = "Methods begin/end/next on type '" + cname
                 + "' must all return, and next must take, the same type.";
        return d;
    }
    d.status = ForClassProto::Good;
    d.ret = rb;
    return d;
}

ForClassProto classifySizeOpIndex(parse::Tree const& tree, widen::TypeRef cls,
                                  std::string const& cname) {
    int sz = findClassMethodByName(tree, cls, "size");
    int op = findClassMethodByName(tree, cls, "op[]");
    ForClassProto d;
    if (sz < 0 && op < 0) return d;                   // Absent
    if (sz < 0 || op < 0) {
        d.status = ForClassProto::Bad;
        d.reason = "Type '" + cname + "' defines "
                 + std::string(op >= 0 ? "op[] but not size." : "size but not op[].");
        return d;
    }
    if (tree.entries[sz].param_types.size() != 1
        || tree.entries[op].param_types.size() != 2) {
        d.status = ForClassProto::Bad;
        d.reason = "Methods size/op[] on type '" + cname + "' must have arity 0/1.";
        return d;
    }
    if (!isReferenceType(tree.entries[op].slids_type)) {
        d.status = ForClassProto::Bad;
        d.reason = "Method op[] on type '" + cname + "' must return a reference.";
        return d;
    }
    d.status = ForClassProto::Good;
    d.ret = tree.entries[op].slids_type;             // element reference T^
    return d;
}

Completion understandForClass(parse::Tree& tree, parse::Node& s,
                              widen::TypeRef cls, diagnostic::Sink& diag) {
    parse::Node& var_decl = *s.children[0];
    parse::Node& cont = *s.children[1];
    int cfile = cont.file_id, ctok = cont.tok;
    int vfile = var_decl.file_id, vtok = var_decl.name_tok;
    std::string cname = widen::spellOrEmpty(cls);

    if (var_decl.return_type != widen::kNoType) {     // resolve alias leaf
        std::set<std::string> visiting; bool reported = false;
        var_decl.return_type = resolveTypeRef(tree, var_decl.return_type, visiting,
                                              reported, vfile, vtok, diag);
    }
    bool has_type = (var_decl.return_type != widen::kNoType);
    bool lv_is_ref = has_type && isReferenceType(var_decl.return_type);

    // A TYPELESS head naming an EXISTING variable (local, global, field) REUSES it: no
    // loop variable is declared, and the writes below land in the existing one. Its type
    // then steers the protocol / shape choice exactly as a declared type does. A local
    // whose type is still being inferred has none to offer here; it takes the inferred
    // head's defaults and classify judges the writes.
    if (rejectForVarName(tree, var_decl, diag)) return Completion::Normal;
    int reuse_id = forVarReuseId(tree, var_decl);
    if (reuse_id >= 0) {
        widen::TypeRef pt = parse::entryType(tree, reuse_id);
        widen::Type::Form pf = pt == widen::kNoType
            ? widen::Type::Form::kNone : widen::form(widen::strip(pt));
        // A class / tuple / array can never BE the loop variable.
        if (pf == widen::Type::Form::kSlid) {
            diagnostic::report(diag, {vfile, vtok,
                "'" + var_decl.name + "' is a class variable; the for-loop "
                "variable must be a scalar or a reference.", {}});
            return Completion::Normal;
        }
        if (pf == widen::Type::Form::kTuple || pf == widen::Type::Form::kArray) {
            diagnostic::report(diag, {vfile, vtok,
                "'" + var_decl.name + "' has type '" + widen::spell(pt)
                + "'; the for-loop variable must be a scalar or a reference.", {}});
            return Completion::Normal;
        }
        if (pt != widen::kNoType) {
            var_decl.return_type = pt;
            has_type = true;
            lv_is_ref = isReferenceType(pt);
        }
    }

    ForClassProto bnn = classifyBeginEndNext(tree, cls, cname);
    ForClassProto soi = classifySizeOpIndex(tree, cls, cname);
    bool bnnGood = bnn.status == ForClassProto::Good;
    bool soiGood = soi.status == ForClassProto::Good;

    if (!bnnGood && !soiGood) {
        if (bnn.status == ForClassProto::Bad || soi.status == ForClassProto::Bad) {
            std::string msg;
            if (bnn.status == ForClassProto::Bad) msg += bnn.reason;
            if (soi.status == ForClassProto::Bad) {
                if (!msg.empty()) msg += " ";
                msg += soi.reason;
            }
            diagnostic::report(diag, {cfile, ctok, msg, {}});
        } else {
            diagnostic::report(diag, {cfile, ctok, "Type '" + cname
                + "' is not iterable: it defines neither begin/end/next nor "
                  "size/op[].", {}});
        }
        return Completion::Normal;
    }

    // SCALAR = trivially copied: a primitive (bool/char/ints/floats, an enum
    // strips to one) or a pointer / iterator. A scalar element binds by value.
    auto isScalar = [](widen::TypeRef t) {
        widen::Type::Form f = widen::form(widen::strip(t));
        return f == widen::Type::Form::kPrimitive
            || f == widen::Type::Form::kPointer
            || f == widen::Type::Form::kIterator; };
    // Reference levels (`T^`) on a type — the declared loop var is a reference
    // exactly when it has MORE levels than the element, so over a `Pair^`
    // element `Pair^ v` is by value and `Pair^^ v` is by reference (the
    // spelling's trailing `^` alone can't tell them apart).
    auto refDepth = [](widen::TypeRef t) {
        int n = 0;
        for (t = widen::strip(t); widen::form(t) == widen::Type::Form::kPointer;
             t = widen::strip(widen::get(t).pointee))
            ++n;
        return n;
    };
    auto declByRef = [&](widen::TypeRef elem) {
        return has_type && refDepth(var_decl.return_type) > refDepth(elem); };
    // The ELEMENT a good protocol yields: the pointee of the reference it
    // hands back, or the value itself for a value-returning begin/end/next.
    auto elemOf = [](ForClassProto const& p) -> widen::TypeRef {
        if (p.ret == widen::kNoType) return widen::kNoType;
        if (isReferenceType(p.ret))
            return widen::get(widen::strip(p.ret)).pointee;
        return p.ret;
    };
    // The canon rule behind every arm below: the loop VARIABLE must be a
    // scalar or a reference — a class element binds by reference, never
    // by value (a by-value class loop var would be a whole-class copy per
    // iteration).
    auto rejectClassByValue = [&](widen::TypeRef elem) {
        diagnostic::report(diag, {vfile, vtok, "The element type '"
            + widen::spellOrEmpty(elem) + "' is a class; the for-loop "
            "variable must be a reference ('" + widen::spellOrEmpty(elem)
            + "^').", {}});
    };

    // Select the protocol (option D): when both are defined the loop var's
    // SHAPE picks — a value picks size/op[], a reference picks begin/end/next.
    // An INFERRED head defaults by value (a bare var is the contained scalar);
    // the author spells `ref^` — or the element is a class, whose one legal
    // shape is a reference — to select begin/end/next. (The old "both sets need
    // an explicit type" rejection is repealed by the `ref^` spelling.) An
    // explicit type is a reference when it is deeper than the size/op[] element.
    bool use_bnn;
    if (bnnGood && soiGood) {
        if (!has_type) {
            use_bnn = var_decl.infer_ref
                   || (!isScalar(elemOf(bnn)) && !isScalar(elemOf(soi)));
        } else {
            use_bnn = declByRef(elemOf(soi));
        }
    } else {
        use_bnn = bnnGood;
    }

    // Decide the desugar shape and finalize the loop var's type.
    //   1: begin/end/next return a VALUE  — loop var IS the iterator value
    //   2: begin/end/next return a REF, loop var by-VALUE (hidden ref + deref)
    //   3: begin/end/next return a REF, loop var by-REF (loop var IS the iterator)
    //   4: size/op[], loop var by-VALUE (var = c[i])
    //   5: size/op[], loop var by-REF  (ref = ^c[i])
    int shape;
    widen::TypeRef size_ret = widen::kNoType, count_ty = widen::kNoType;
    if (use_bnn) {
        widen::TypeRef iter = bnn.ret;
        if (isReferenceType(iter)) {
            widen::TypeRef elem = widen::get(widen::strip(iter)).pointee;
            if (!has_type) {
                bool as_ref = var_decl.infer_ref || !isScalar(elem);
                shape = as_ref ? 3 : 2;
                var_decl.return_type = as_ref ? iter : elem;
            } else {
                bool by_ref = declByRef(elem);
                if (!by_ref && !isScalar(elem)) {
                    rejectClassByValue(elem);
                    return Completion::Normal;
                }
                shape = by_ref ? 3 : 2;
            }
        } else {
            if (lv_is_ref || var_decl.infer_ref) {
                diagnostic::report(diag, {vfile, vtok, "begin/end/next on type '"
                    + cname + "' return a value; the for-loop variable cannot be a "
                      "reference.", {}});
                return Completion::Normal;
            }
            shape = 1;
            if (!has_type) var_decl.return_type = iter;
            // The loop variable IS the iterator: it is handed back to next(), so it
            // may not be WIDER than what begin/end/next trade in. (Any other misfit
            // is reported by the begin() assignment itself.)
            widen::TypeKind vk, ik;
            widen::TypeRef common;
            if (widen::classify(var_decl.return_type, vk) && widen::classify(iter, ik)
                && vk.cat == ik.cat && vk.bits != ik.bits
                && widen::commonType(var_decl.return_type, iter, common)
                && widen::deepStrip(common) == widen::deepStrip(var_decl.return_type)) {
                diagnostic::report(diag, {vfile, vtok,
                    "'" + var_decl.name + "' has type '"
                    + widen::spell(var_decl.return_type)
                    + "'; begin/end/next on type '" + cname + "' return '"
                    + widen::spell(iter) + "' values, so the for-loop variable cannot "
                      "be wider.", {}});
                return Completion::Normal;
            }
        }
    } else {
        int op_id = findClassMethodByName(tree, cls, "op[]");
        int sz_id = findClassMethodByName(tree, cls, "size");
        size_ret = tree.entries[sz_id].slids_type;
        count_ty = tree.entries[op_id].param_types[1];
        widen::TypeRef elem = widen::get(widen::strip(soi.ret)).pointee;
        if (!has_type) {
            bool as_ref = var_decl.infer_ref || !isScalar(elem);
            shape = as_ref ? 5 : 4;
            var_decl.return_type = as_ref ? widen::internPointer(elem) : elem;
        } else {
            bool by_ref = declByRef(elem);
            if (!by_ref && !isScalar(elem)) {
                rejectClassByValue(elem);
                return Completion::Normal;
            }
            shape = by_ref ? 5 : 4;
        }
    }

    // `ref^ :` reusing a variable that is not a reference to the element.
    if (reuse_id >= 0 && var_decl.infer_ref && shape != 3 && shape != 5) {
        widen::TypeRef elem = elemOf(use_bnn ? bnn : soi);
        diagnostic::report(diag, {vfile, vtok,
            "'" + var_decl.name + "' is declared '"
            + widen::spellOrEmpty(var_decl.return_type)
            + "'; an infer-as-reference loop variable must reuse a "
              "reference to the element type ('"
            + widen::spell(widen::internPointer(elem)) + "').", {}});
        return Completion::Normal;
    }

    // ---- lower to a kForLongStmt over the protocol's method calls --------------
    int fid = s.file_id, tk = s.tok;
    std::unique_ptr<parse::Node> loopVar = std::move(s.children[0]);
    std::unique_ptr<parse::Node> contNode = std::move(s.children[1]);
    std::unique_ptr<parse::Node> body = std::move(s.children[2]);
    std::string lv = loopVar->name;
    // Synthesized locals are suffixed with the loop's token so NESTED for-class
    // loops never share a name (each is unique across the whole function).
    std::string sfx = "_" + std::to_string(tk);
    std::string sEnd = "_$fc_end" + sfx, sRef = "_$fc_ref" + sfx,
                sSize = "_$fc_size" + sfx, sCount = "_$fc_count" + sfx,
                sRecv = "_$fc_recv" + sfx;
    // A re-readable lvalue container (a var, `ptr^`, an index, a FIELD chain) is
    // cloned per method call; an rvalue (a construction / call) is SPILLED to a
    // for-scope local built ONCE, so every begin/size/next/op[] hits the same
    // object (and it is destructed when the loop scope exits). Lvalue kinds
    // re-read with no side effect — the shared iterableIsLvalue test, so a field
    // container is iterated IN PLACE (a spill would copy the object and lose
    // by-ref writes).
    bool spill_recv = !iterableIsLvalue(*contNode);

    auto ident = [&](std::string nm) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kIdentExpr; n->name = std::move(nm);
        n->file_id = fid; n->tok = tk; n->name_tok = tk;
        return n;
    };
    auto recv = [&]() -> std::unique_ptr<parse::Node> {
        return spill_recv ? ident(sRecv) : cloneExpr(*contNode);
    };
    auto mcall = [&](std::string method, std::unique_ptr<parse::Node> arg) {
        auto c = std::make_unique<parse::Node>();
        c->kind = parse::Kind::kMethodCallStmt;
        c->name = std::move(method); c->file_id = fid; c->tok = tk; c->name_tok = tk;
        c->children.push_back(recv());
        if (arg) c->children.push_back(std::move(arg));
        return c;
    };
    auto bin = [&](std::string op, std::unique_ptr<parse::Node> a,
                   std::unique_ptr<parse::Node> b) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kBinaryExpr; n->text = std::move(op);
        n->file_id = fid; n->tok = tk;
        n->children.push_back(std::move(a)); n->children.push_back(std::move(b));
        return n;
    };
    auto intlit = [&](char const* v) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kIntLiteral; n->text = v;
        n->file_id = fid; n->tok = tk;
        return n;
    };
    auto un = [&](parse::Kind k, std::unique_ptr<parse::Node> a) {
        auto n = std::make_unique<parse::Node>();
        n->kind = k; n->file_id = fid; n->tok = tk;
        n->children.push_back(std::move(a));
        return n;
    };
    auto vdecl = [&](std::string nm, widen::TypeRef ty,
                     std::unique_ptr<parse::Node> init) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kVarDeclStmt; n->name = std::move(nm); n->name_tok = tk;
        n->return_type = ty; n->file_id = fid; n->tok = tk;
        if (init) n->children.push_back(std::move(init));
        return n;
    };
    auto assign = [&](std::string nm, std::unique_ptr<parse::Node> rhs) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kAssignStmt; n->name = std::move(nm); n->name_tok = tk;
        n->file_id = fid; n->tok = tk;
        n->children.push_back(std::move(rhs));
        return n;
    };
    auto blk = [&](std::vector<std::unique_ptr<parse::Node>> stmts) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kBlockStmt; n->file_id = fid; n->tok = tk;
        for (auto& st : stmts) n->children.push_back(std::move(st));
        return n;
    };
    auto prepend = [&](std::unique_ptr<parse::Node> st) {
        body->children.insert(body->children.begin(), std::move(st)); };

    std::vector<std::unique_ptr<parse::Node>> varlist;
    // The rvalue container is spilled to a class local that WRAPS the loop in a
    // block scope — a for-long varlist local is not destructed at loop scope, a
    // block local is — so the temp is built once before the loop and destructed
    // when the block exits.
    std::unique_ptr<parse::Node> spillDecl;
    if (spill_recv) spillDecl = vdecl(sRecv, cls, std::move(contNode));
    std::unique_ptr<parse::Node> cond, update;

    if (shape == 1 || shape == 3) {
        // loop var IS the iterator: init = begin(), advance = next(loopvar).
        if (reuse_id >= 0) {
            varlist.push_back(assign(lv, mcall("begin", nullptr)));
        } else {
            loopVar->children.clear();
            loopVar->children.push_back(mcall("begin", nullptr));
            varlist.push_back(std::move(loopVar));
        }
        varlist.push_back(vdecl(sEnd, bnn.ret, mcall("end", nullptr)));
        cond = bin("!=", ident(lv), ident(sEnd));
        std::vector<std::unique_ptr<parse::Node>> up;
        up.push_back(assign(lv, mcall("next", ident(lv))));
        update = blk(std::move(up));
    } else if (shape == 2) {
        // hidden reference iterator; loop var = element by value.
        varlist.push_back(vdecl(sRef, bnn.ret, mcall("begin", nullptr)));
        varlist.push_back(vdecl(sEnd, bnn.ret, mcall("end", nullptr)));
        if (reuse_id < 0) varlist.push_back(std::move(loopVar));
        cond = bin("!=", ident(sRef), ident(sEnd));
        std::vector<std::unique_ptr<parse::Node>> up;
        up.push_back(assign(sRef, mcall("next", ident(sRef))));
        update = blk(std::move(up));
        prepend(assign(lv, un(parse::Kind::kDerefExpr, ident(sRef))));
    } else {
        // size/op[]: index 0.._$fc_size-1; by-value var = c[i], by-ref ref = ^c[i].
        varlist.push_back(vdecl(sSize, size_ret, mcall("size", nullptr)));
        varlist.push_back(vdecl(sCount, count_ty, intlit("0")));
        if (reuse_id < 0) varlist.push_back(std::move(loopVar));
        cond = bin("<", ident(sCount), ident(sSize));
        std::vector<std::unique_ptr<parse::Node>> up;
        up.push_back(assign(sCount, bin("+", ident(sCount), intlit("1"))));
        update = blk(std::move(up));
        // op[] returns the element REFERENCE. By-value derefs it (`c.op[](i)^`);
        // by-ref binds it directly (`c.op[](i)`). Built as the method call, not the
        // `c[i]` subscript sugar (which always derefs, and whose `^c[i]` address is
        // not a plain variable codegen's addr-of accepts).
        std::unique_ptr<parse::Node> elem = mcall("op[]", ident(sCount));
        if (shape == 4) elem = un(parse::Kind::kDerefExpr, std::move(elem));
        prepend(assign(lv, std::move(elem)));
    }

    auto buildForLong = [&](parse::Node& n) {
        n.kind = parse::Kind::kForLongStmt;
        n.for_reuse_id = reuse_id;
        if (reuse_id >= 0) { n.name = lv; n.name_tok = vtok; }
        n.children.clear();
        n.children.push_back(std::move(cond));     // [0]
        n.children.push_back(std::move(update));   // [1]
        n.children.push_back(std::move(body));     // [2]
        for (auto& v : varlist) n.children.push_back(std::move(v));   // [3..]
    };
    if (spill_recv) {
        // { _$fc_recv = <container>; for (...) {...} } — the block owns the temp's
        // lifetime; the loop keeps the label so break/continue still target it.
        auto forNode = std::make_unique<parse::Node>();
        forNode->file_id = fid; forNode->tok = tk; forNode->label = s.label;
        buildForLong(*forNode);
        s.kind = parse::Kind::kBlockStmt;
        s.label.clear(); s.text.clear(); s.name.clear();
        s.children.clear();
        s.children.push_back(std::move(spillDecl));
        s.children.push_back(std::move(forNode));
        return resolveStmt(tree, s, diag);
    }
    s.text.clear(); s.name.clear();
    buildForLong(s);
    return resolveStmt(tree, s, diag);
}

// The enum frame a STORE target is typed with (`obj.field`, `p^.field`, `ref^`,
// `arr[i]`) — the target's type PEEKED structurally (a field reads its declared
// type off the class layout), or -1. The ENUM CONTEXT for the store's rhs.
int storeEnumFrame(parse::Tree& tree, parse::Node& lv, diagnostic::Sink& diag) {
    return enumFrameForType(tree, peekIterableType(tree, lv, diag, /*peek_calls=*/true));
}

// Resolve a store lvalue (the target of a kStoreStmt). An index store WRITES
// its base array — mark it initialized (whole-array definite-assignment; a
// subscript write assigns the array) but don't require it and don't read-mark
// it, so a write-only array is still swept as unused — and READS its index
// expressions. A deref store READS its pointer operand (it must be initialized
// to store through it).
void resolveStoreTarget(parse::Tree& tree, parse::Node& lv,
                        diagnostic::Sink& diag) {
    AccessFileScope afs(tree, lv.file_id);
    if (lv.kind == parse::Kind::kIndexExpr) {
        if (lv.children[1]) resolveExpr(tree, *lv.children[1], diag);
        resolveStoreTarget(tree, *lv.children[0], diag);
        return;
    }
    if (lv.kind == parse::Kind::kIdentExpr) {
        int id = isQualified(lv) ? resolveQualifiedRef(tree, lv, diag)
                                 : resolveName(tree, lv.name);
        // A bare index/deref base that is a class FIELD lowers to `_$recv^.field` — the
        // SAME rewrite the read path gets (this was the missing site: `field[i] = v`
        // never reached `self` and errored "undeclared"). lowerFieldRef leaves a resolved
        // kFieldExpr; the enclosing index/deref store then targets the field's element.
        if (lowerFieldRef(tree, lv, id, diag)) return;
        if (id < 0) {
            if (!isQualified(lv)) {
                diagnostic::report(diag, {lv.file_id, lv.tok,
                    "Cannot assign to undeclared variable '" + lv.name + "'.",
                    {}});
            }
            return;
        }
        parse::Entry const& entry = tree.entries[id];
        if (entry.kind != parse::EntryKind::kLocalVar
            && entry.kind != parse::EntryKind::kGlobalVar) {
            diagnostic::report(diag, {lv.file_id, lv.tok,
                "Cannot assign to '" + lv.name + "'.",
                {{entry.file_id, entry.tok, "declared here"}}});
            return;
        }
        lv.resolved_entry_id = id;
        // A global has static storage — always initialized, never swept — so it needs
        // no definite-assignment / unused tracking; an element/field store just stands.
        if (entry.kind == parse::EntryKind::kGlobalVar) return;
        // A host local stored THROUGH (`arr[i] = v`, `v[i] += x`) from a nested function
        // is a capture like a read or a bare-name write — else the nested function has
        // no address for it.
        noteCapture(tree, id);
        if (isInPlaceAggregate(entry.slids_type)) {
            // An array/tuple slot store assigns the aggregate (monotonic may-set).
            tree.assigned_arrays.insert(id);
        } else {
            // An iterator base (`it[i] = v`): the pointer value is READ to store
            // through it, so it must already be initialized — and counts as a
            // use, not a write (a store-only iterator is still unused).
            if (!isCaptureLocal(tree, id)
                && tree.initialized_locals.count(id) == 0) {
                diagnostic::report(diag, {lv.file_id, lv.tok,
                    "Use of uninitialized variable '" + lv.name + "'.", {}});
            } else {
                tree.read_locals.insert(id);
            }
        }
        return;
    }
    // A deref store (`ref^ = v`): the pointer operand is read (must be init).
    resolveExpr(tree, lv, diag);
}

// Mark the base local of an lvalue chain as READ — for an augmented assign,
// which is a read-modify-write (`arr[i] += v` reads arr[i]). resolveStoreTarget
// does only the write/may-set side, so the base would otherwise look store-only
// and trip the unused-local sweep, unlike a bare `x += v` (read-marked) or a
// deref `p^ += v` (resolveExpr marks the pointer). The walk to the innermost
// ident is idempotent for the deref case.
void markLvalueBaseRead(parse::Tree& tree, parse::Node& lv) {
    parse::Node* n = &lv;
    while (n->kind == parse::Kind::kIndexExpr
           || n->kind == parse::Kind::kFieldExpr
           || n->kind == parse::Kind::kDerefExpr) {
        if (n->children.empty() || !n->children[0]) return;
        n = n->children[0].get();
    }
    if (n->kind == parse::Kind::kIdentExpr && n->resolved_entry_id >= 0
        && tree.entries[n->resolved_entry_id].kind == parse::EntryKind::kLocalVar) {
        tree.read_locals.insert(n->resolved_entry_id);
    }
}

// Resolve an lvalue operand of a move / swap. An index/deref target reuses
// resolveStoreTarget (a store-through — its DA reads the base). A bare-name
// target is checked assignable here: `read` (swap, and the moved-from leaf) means
// it must already be initialized and counts as a use; the target always ends up
// initialized (a move/swap writes it). Only an lvalue can be addressed this way:
// BOTH swap operands and a move's LHS must be lvalues (a move's RHS may be an
// rvalue — it is read, not written, so it is resolved by resolveExpr, not here).
// A swap rhs is parsed as a general expression, so a literal / arithmetic / call
// rvalue can reach here and must be rejected (`what` names the offender — "A swap
// operand" / "A move target") rather than crash codegen with no address.
void resolveMoveSwapLvalue(parse::Tree& tree, parse::Node& lv,
                           bool read, char const* what, diagnostic::Sink& diag) {
    if (lv.kind == parse::Kind::kIndexExpr || lv.kind == parse::Kind::kDerefExpr
        || lv.kind == parse::Kind::kFieldExpr) {
        resolveStoreTarget(tree, lv, diag);
        return;
    }
    // A bare field NAME target: lower `field` -> `self.field` and store through it,
    // the SAME funnel the read / index / deref paths use (lowerFieldRef). Mirrors the
    // kAssignStmt / kAugAssignStmt bare-field rewrite; without it a field reaches
    // resolveAssignTarget's local/global-only allowlist and is wrongly rejected.
    if (lv.kind == parse::Kind::kIdentExpr && !isQualified(lv)) {
        int fid = resolveName(tree, lv.name);
        if (lowerFieldRef(tree, lv, fid, diag)) {   // fires only for a kField
            resolveStoreTarget(tree, lv, diag);
            return;
        }
    }
    if (lv.kind != parse::Kind::kIdentExpr) {
        resolveExpr(tree, lv, diag);   // resolve sub-exprs so inner errors surface
        diagnostic::report(diag, {lv.file_id, lv.tok,
            std::string(what) + " must be an lvalue.", {}});
        return;
    }
    if (!resolveAssignTarget(tree, lv, diag)) return;
    // resolveAssignTarget returns true ONLY for a kLocalVar (id >= 0); this guard
    // is defensive (unreachable in practice) so the DA below is unconditionally
    // safe. user notified, accepts state.
    int id = lv.resolved_entry_id;
    if (id < 0 || tree.entries[id].kind != parse::EntryKind::kLocalVar) return;
    if (read) {
        if (!isCaptureLocal(tree, id) && tree.initialized_locals.count(id) == 0) {
            diagnostic::report(diag, {lv.file_id, lv.tok,
                "Use of uninitialized variable '" + lv.name + "'.", {}});
        } else {
            tree.read_locals.insert(id);
        }
    }
    tree.initialized_locals.insert(id);
    if (isArrayType(tree.entries[id].slids_type)) tree.assigned_arrays.insert(id);
}

// A loop condition that is a constant-true literal: bool `true`, or a non-zero
// int/uint/char. The grammar synthesizes an empty `()` condition as bool true,
// so an empty-condition loop lands here too. Detected SYNTACTICALLY (resolve
// runs before constfold), so a named-const-true condition is not caught — that
// path keeps the possibly-completing behavior. Float conditions (exotic) are
// not treated as constant-true. Mirrors the literal side of classify's constTruth.
bool condIsConstTrue(parse::Node const& c) {
    if (c.kind == parse::Kind::kBoolLiteral
        || c.kind == parse::Kind::kIntLiteral
        || c.kind == parse::Kind::kUintLiteral
        || c.kind == parse::Kind::kCharLiteral) {
        return !c.text.empty() && c.text != "0";
    }
    return false;
}

// Resolve a destructure's slots (node.children[1..]; [0] is the rhs, handled by the
// caller). A TYPED slot declares a fresh local (dup-checked); a TYPELESS slot reuses
// an enclosing local (flipped to kAssignStmt) or declares a fresh inferred one; a
// NESTED `(...)` slot (a kDestructureStmt with no rhs) recurses; null is a discard.
// `seen` carries the names already targeted by THIS destructure (across nested
// sub-patterns); a name may appear at most once, whether it declares or reuses.
void resolveDestructureSlots(parse::Tree& tree, parse::Node& node,
                             std::map<std::string, std::pair<int, int>>& seen,
                             diagnostic::Sink& diag) {
    for (std::size_t i = 1; i < node.children.size(); i++) {
        parse::Node* slot = node.children[i].get();
        if (!slot) continue;   // discard
        if (slot->kind == parse::Kind::kDestructureStmt) {
            resolveDestructureSlots(tree, *slot, seen, diag);   // nested sub-pattern
            continue;
        }
        // One name per destructure: a repeat is a duplicate target whether it
        // would declare (`(y, y)`) or reuse an existing variable (`(a, a)`).
        if (auto it = seen.find(slot->name); it != seen.end()) {
            diagnostic::report(diag, {slot->file_id, slot->name_tok,
                "Duplicate destructure target '" + slot->name + "'.",
                {{it->second.first, it->second.second, "first targeted here"}}});
            continue;
        }
        seen.emplace(slot->name, std::make_pair(slot->file_id, slot->name_tok));
        // A typed slot DECLARES (dup-errors same-frame); a typeless slot REUSES a visible
        // local, dup-errors a same-frame non-local, else declare-inferred — both through
        // the shared registrar (SameFrame: an enclosing name is a legal shadow).
        DeclInfo d;
        d.name = slot->name;
        d.file_id = slot->file_id;
        d.name_tok = slot->name_tok;
        bool typed = (slot->return_type != widen::kNoType);
        if (typed) {
            resolveDeclType(tree, slot->return_type, slot->file_id,
                            slot->tok, diag);   // caret the TYPE, not the name
            d.type = slot->return_type;
        }   // else kNoType — classify stamps it from the slot
        bool reused = false;
        slot->resolved_entry_id = registerDeclarator(
            tree, d, typed ? BindMode::Declare : BindMode::DeclareOrReuse,
            reused, diag);
        if (reused) slot->kind = parse::Kind::kAssignStmt;   // reuse -> a store
        if (slot->resolved_entry_id >= 0)
            tree.initialized_locals.insert(slot->resolved_entry_id);
    }
}

// A bare-name UNDECLARED target of `<--` / `<-->` is an inferred move/swap-INIT,
// symmetric to `cls = e` (copy): declare a fresh inferred local through the SAME funnel
// (registerDeclarator DeclareOrReuse), flip the stmt to a kVarDeclStmt with
// default_move_init / default_swap_init, and resolve its source — so classify's inferred
// decl-init dispatch runs op<-- (or default-constructs-then-swaps), exactly like the typed
// `Class cls <-- e` form. Returns true iff it handled the stmt. A bare FIELD or an existing
// variable returns false -> the normal move/swap path (a store / a reuse). Mirrors the
// kAssignStmt inferred-init promotion so all four init shapes declare-if-fresh alike.
bool tryInferredMoveSwapInit(parse::Tree& tree, parse::Node& s, bool swap,
                             diagnostic::Sink& diag) {
    parse::Node* lhs = s.children.empty() ? nullptr : s.children[0].get();
    if (!lhs || lhs->kind != parse::Kind::kIdentExpr) return false;
    if (resolveName(tree, lhs->name) >= 0)
        return false;   // an existing variable / a bare field -> the normal path
    DeclInfo d;
    d.name = lhs->name;
    d.file_id = lhs->file_id;
    d.name_tok = lhs->name_tok;
    d.type = widen::kNoType;   // classify stamps it from the source
    bool reused = false;
    int id = registerDeclarator(tree, d, BindMode::DeclareOrReuse, reused, diag);
    if (id < 0) return true;   // non-assignable reuse rejected (diagnostic reported)
    // resolveName<0 above guarantees a fresh declare (never a reuse); the source is
    // children[1] for both forms (move [target, rhs] / swap [target, other]).
    std::string nm = lhs->name;
    int nt = lhs->name_tok;
    auto src = s.children.size() > 1 ? std::move(s.children[1]) : nullptr;
    s.kind = parse::Kind::kVarDeclStmt;
    s.name = nm;
    s.name_tok = nt;
    s.resolved_entry_id = id;
    if (swap) s.default_swap_init = true;
    else      s.default_move_init = true;
    s.children.clear();
    s.children.push_back(std::move(src));
    if (s.children[0]) resolveExpr(tree, *s.children[0], diag);
    tree.initialized_locals.insert(id);
    return true;
}

Completion resolveStmt(parse::Tree& tree, parse::Node& s, diagnostic::Sink& diag) {
    switch (s.kind) {
        case parse::Kind::kVarDeclStmt: {
            // A qualified const targeting a LOCAL class was physically moved into it by
            // relocateOutOfLineMembers; one targeting a remote NAMESPACE was registered
            // in place (registerQualifiedLeaf) and left here so constfold folds its init.
            // Either way it is already a member, not a local — skip it.
            if (isQualified(s)) return Completion::Normal;
            // Const-expression array dims (`arr[N]`, `arr[sizeof(int)]`): resolve
            // each so its const refs / sizeof resolve; constfold folds + bakes the
            // size into the type spelling (provisional `[1]` until then).
            for (auto& d : s.dim_exprs) {
                if (d) resolveExpr(tree, *d, diag);
            }
            // Consts in function bodies are pre-created in the forward-decl
            // pre-pass (resolveFunctionBody). If resolved_entry_id is set,
            // entry already exists; skip creation and dup-check.
            if (s.resolved_entry_id < 0) {
                std::string declared = widen::spellOrEmpty(s.return_type);   // pre-erasure spelling
                // A typeless const (block scope) defers type inference to constfold.
                if (s.return_type != widen::kNoType) {
                    resolveDeclType(tree, s.return_type, s.file_id, s.tok, diag,
                                    &s.return_type_seg_toks);
                }
                // A const whose type isn't a foldable scalar is a not-mutable VARIABLE,
                // not a substituted constant (constNeedsStorage) — a local with a deep-
                // const type. A block-scope `global` is a scoped STATIC (kGlobalVar): one
                // persistent cell, static-initialized, exempt from the unused/DA tracking.
                // const is not yet enforced (Phase 6). The dup-check + addEntry funnel
                // through registerDeclarator; the kind / alias-label / body-tracking are
                // this site's specifics, passed in.
                bool needs_storage = constNeedsStorage(s.return_type);
                bool as_const = s.is_const && !needs_storage;
                DeclInfo d;
                d.name = s.name;
                d.file_id = s.file_id;
                d.name_tok = s.name_tok;   // caret at the ident, not at 'const'/type
                d.kind = s.is_global ? parse::EntryKind::kGlobalVar
                       : as_const    ? parse::EntryKind::kConst
                                     : parse::EntryKind::kLocalVar;
                // A named type (alias / enum / qualified) erased to a different underlying
                // — keep the as-declared spelling as the ##type label. Compare BEFORE the
                // const-wrap so the wrap isn't read as erasure.
                if (declared != widen::spellOrEmpty(s.return_type)) d.alias_label = declared;
                if (s.is_const && needs_storage) s.return_type = widen::deepConst(s.return_type);
                d.type = s.return_type;
                // A substituted const folds away (never swept); a scoped-global static is
                // tracked separately — only a real local goes on the body-sweep list.
                d.track_body_local = !as_const && !s.is_global;
                bool reused = false;
                s.resolved_entry_id = registerDeclarator(tree, d, BindMode::Declare,
                                                         reused, diag);
            }
            // Resolve the initializer (if any) BEFORE marking the local
            // initialized, so a self-reference reads as uninitialized
            // (`int x = x;` fires on the rhs). The kLocalVar guard intentionally
            // skips a kConst target (no definite-assignment tracking — consts
            // are required-init by grammar and substituted away) and a qualified
            // namespace-member decl (handled above, never reaches here).
            {
                EnumContext ectx(tree, entryEnumFrame(tree, s.resolved_entry_id));
                for (auto& ch : s.children) {
                    if (ch) resolveExpr(tree, *ch, diag);
                }
            }
            if (s.resolved_entry_id >= 0
                && tree.entries[s.resolved_entry_id].kind
                       == parse::EntryKind::kLocalVar) {
                // A class — or an array/tuple whose leaves are classes — is
                // always constructed on declaration (its fields take default /
                // zero values), so such a decl is definitely initialized even
                // with no explicit initializer.
                bool constructed = widen::hasInPlaceClass(
                    tree.entries[s.resolved_entry_id].slids_type);
                if (!s.children.empty() || constructed) {
                    tree.initialized_locals.insert(s.resolved_entry_id);
                    // A whole-array initializer (`int a[3] = (1,2,3)`) assigns the
                    // entire array — mark it in the array may-set too.
                    if (isArrayType(tree.entries[s.resolved_entry_id].slids_type))
                        tree.assigned_arrays.insert(s.resolved_entry_id);
                }
            }
            return Completion::Normal;
        }
        case parse::Kind::kAssignStmt: {
            // `name (group) = rhs;` whose group parsed both as TYPES (the conversion
            // shorthand, children[0]) and as VALUES (the nameless assignment, children[1]).
            // The group's names decide: all TYPES -> the shorthand; all VALUES (or names
            // that don't resolve — the value path reports them) -> the nameless
            // assignment; a MIX is neither.
            assert(!s.ambiguous_decl && "decl-or-shorthand reached the walk unsettled");
            if (s.ambiguous_group) {
                assert(s.children.size() == 2 && s.children[1]
                       && s.children[1]->kind == parse::Kind::kStoreStmt
                       && "ambiguous_group needs both readings");
                parse::Node& call = *s.children[1]->children[0];
                int ntypes = 0, nvalues = 0;
                for (auto const& arg : call.children) {
                    parse::Node const* n = arg.get();
                    while (n && n->kind != parse::Kind::kIdentExpr && !n->children.empty())
                        n = n->children[0].get();
                    int id = -1;
                    if (n && n->kind == parse::Kind::kIdentExpr) {
                        if (isQualified(*n)) {
                            parse::Node probe = parse::Node();
                            probe.name = n->name;
                            probe.qualifier = n->qualifier;
                            probe.qualifier_toks = n->qualifier_toks;
                            probe.global_qualified = n->global_qualified;
                            probe.file_id = n->file_id;
                            probe.name_tok = n->name_tok;
                            std::size_t before = diag.records.size();
                            id = resolveQualifiedRef(tree, probe, diag);
                            diag.records.resize(before);   // the chosen path reports
                        } else {
                            id = resolveName(tree, n->name);
                        }
                    }
                    parse::EntryKind k = id >= 0 ? tree.entries[id].kind
                                                 : parse::EntryKind::kLocalVar;
                    if (k == parse::EntryKind::kClass || k == parse::EntryKind::kAlias
                        || k == parse::EntryKind::kTypeSet) {
                        ntypes++;
                    } else {
                        nvalues++;
                    }
                }
                s.ambiguous_group = false;
                if (ntypes > 0 && nvalues > 0) {
                    diagnostic::report(diag, {call.file_id, call.tok,
                        "The group in '" + s.name + "(...) = ...' mixes types and "
                        "values: a value group is a nameless assignment, a type group "
                        "a conversion.", {}});
                    return Completion::Normal;
                }
                if (ntypes == 0) {
                    std::unique_ptr<parse::Node> alt = std::move(s.children[1]);
                    s = std::move(*alt);
                    return resolveStmt(tree, s, diag);
                }
                s.children.pop_back();   // the TYPE reading: the shorthand, as before
            }
            // A bare assignment target matching a class FIELD (no local shadows it)
            // is a field STORE through `self.field` — the write-side mirror of the
            // read rewrite. Without this it would fall into the inferred-init path
            // below and invent a phantom local that shadows the field. Becomes a
            // kStoreStmt [self.field, rhs]; the rhs's own field reads rewrite too.
            if (int fid = isQualified(s) ? -1 : resolveName(tree, s.name);
                fid >= 0 && tree.entries[fid].kind == parse::EntryKind::kField) {
                s.children.insert(s.children.begin(),
                    buildFieldLvalue(tree, s.name, fid, s.file_id, s.name_tok, diag));
                s.kind = parse::Kind::kStoreStmt;
                if (s.children.size() > 1 && s.children[1]) {
                    EnumContext ectx(tree, storeEnumFrame(tree, *s.children[0], diag));
                    resolveExpr(tree, *s.children[1], diag);
                }
                return Completion::Normal;
            }
            // A bare CLASS name target (`Class = rhs;`) assigns a NAMELESS object (spec:
            // nameless.sl). Becomes a kStoreStmt [Class, rhs] whose target resolves as a
            // value — a construction, exactly as `Class` does in any evaluated position.
            // Classify picks the op= and with it the form (scope-lifetime local or temp).
            {
                int cid = -1;
                if (isQualified(s)) {
                    cid = resolveQualifiedRef(tree, s, diag);
                    if (cid < 0) return Completion::Normal;
                } else {
                    cid = resolveName(tree, s.name);
                }
                if (cid >= 0 && tree.entries[cid].kind == parse::EntryKind::kClass) {
                    auto tgt = std::make_unique<parse::Node>();
                    tgt->kind = parse::Kind::kIdentExpr;
                    tgt->name = s.name;
                    tgt->name_tok = s.name_tok;
                    tgt->qualifier = s.qualifier;
                    tgt->qualifier_toks = s.qualifier_toks;
                    tgt->global_qualified = s.global_qualified;
                    tgt->file_id = s.file_id;
                    tgt->tok = s.tok;
                    s.children.insert(s.children.begin(), std::move(tgt));
                    s.kind = parse::Kind::kStoreStmt;
                    s.name.clear();
                    s.qualifier.clear();
                    s.qualifier_toks.clear();
                    s.global_qualified = false;
                    resolveExpr(tree, *s.children[0], diag);
                    if (s.children.size() > 1 && s.children[1])
                        resolveExpr(tree, *s.children[1], diag);
                    return Completion::Normal;
                }
            }
            // Inferred-init / reassign: a typeless bare-name assign. The declare-vs-reuse
            // decision goes through the ONE funnel: an UNDECLARED name declares a fresh
            // local (type inferred from the rhs); an existing assignable variable reuses it
            // (falls through to the assignment path below for capture / DA); a non-assignable
            // target (const / class / enum / ...) is rejected there — the same wording an
            // explicit assignment to it raises.
            if (!isQualified(s)) {
                DeclInfo d;
                d.name = s.name;
                d.file_id = s.file_id;
                d.name_tok = s.name_tok;
                d.type = widen::kNoType;   // classify stamps it from the rhs
                bool reused = false;
                int id = registerDeclarator(tree, d, BindMode::DeclareOrReuse,
                                            reused, diag);
                if (id < 0) return Completion::Normal;   // non-assignable reuse rejected
                if (!reused) {
                    s.resolved_entry_id = id;
                    tree.entries[id].inferred = true;
                    s.kind = parse::Kind::kVarDeclStmt;   // fresh: alloca + classify infer
                    // rhs BEFORE marking initialized, so `x = x` reads x uninitialized.
                    for (auto& ch : s.children) {
                        if (ch) resolveExpr(tree, *ch, diag);
                    }
                    stampInferredEnum(tree, s.resolved_entry_id,
                                      s.children.empty() ? nullptr : s.children[0].get());
                    stampInferredPeekType(tree, s.resolved_entry_id,
                                          s.children.empty() ? nullptr : s.children[0].get(),
                                          diag);
                    tree.initialized_locals.insert(s.resolved_entry_id);
                    return Completion::Normal;
                }
                // an existing assignable variable -> the assignment path below.
            }
            bool target_ok = resolveAssignTarget(tree, s, diag);
            // rhs BEFORE marking, so `x = x;` with x uninitialized still fires.
            {
                EnumContext ectx(tree, target_ok
                    ? entryEnumFrame(tree, s.resolved_entry_id) : -1);
                for (auto& ch : s.children) {
                    if (ch) resolveExpr(tree, *ch, diag);
                }
            }
            if (s.resolved_entry_id >= 0
                && tree.entries[s.resolved_entry_id].kind
                       == parse::EntryKind::kLocalVar) {
                tree.initialized_locals.insert(s.resolved_entry_id);
                // A whole-array assign (`a = (4,5,6)`) assigns the entire array.
                if (isArrayType(tree.entries[s.resolved_entry_id].slids_type))
                    tree.assigned_arrays.insert(s.resolved_entry_id);
            }
            return Completion::Normal;
        }
        case parse::Kind::kAugAssignStmt: {
            // A BARE aug-assign target matching a class FIELD is `self.field op= rhs`
            // — rewrite to the complex-lvalue form [self.field, rhs] (mirror of the
            // kAssignStmt field rewrite). Without this the bare name falls into
            // resolveAssignTarget and errors "undeclared variable".
            if (int fid = (s.children.size() == 1 && !isQualified(s))
                              ? resolveName(tree, s.name) : -1;
                fid >= 0 && tree.entries[fid].kind == parse::EntryKind::kField) {
                s.children.insert(s.children.begin(),
                    buildFieldLvalue(tree, s.name, fid, s.file_id, s.name_tok, diag));
                s.name.clear();
            }
            // Complex lvalue form (`arr[i] += v`): [0]=lvalue chain, [1]=rhs.
            // resolveStoreTarget does the same read-and-write DA a store does
            // (it reads the base, marks an aggregate assigned); the rhs reads.
            // The bare-name form has the target name on the node + [0]=rhs.
            if (s.children.size() == 2) {
                resolveStoreTarget(tree, *s.children[0], diag);
                markLvalueBaseRead(tree, *s.children[0]);   // RMW reads the target
                if (s.children[1]) resolveExpr(tree, *s.children[1], diag);
                return Completion::Normal;
            }
            if (resolveAssignTarget(tree, s, diag)) {
                // Cache lvalue type on the stmt so desugar's synthesized
                // IdentExpr inherits it without re-walking entries.
                s.return_type = parse::entryType(tree, s.resolved_entry_id);
                // An aug-assign READS the target before writing it, so it must
                // already be initialized (`x += 1` on an uninitialized x is an
                // error). resolveAssignTarget doesn't route through resolveExpr,
                // so check here, then mark written.
                // A CAPTURED host local is checked at the nested function's call
                // sites instead (nested_call_checks), as the read path does.
                int id = s.resolved_entry_id;
                if (tree.entries[id].kind == parse::EntryKind::kLocalVar
                    && !isCaptureLocal(tree, id)
                    && tree.initialized_locals.count(id) == 0) {
                    diagnostic::report(diag, {s.file_id, s.name_tok,
                        "Use of uninitialized variable '" + s.name + "'.", {}});
                } else if (tree.entries[id].kind
                               == parse::EntryKind::kLocalVar) {
                    // An aug-assign reads the target's value (like `x++`), so it
                    // counts as a use for the unused sweep, then re-writes it.
                    tree.read_locals.insert(id);
                    tree.initialized_locals.insert(id);
                }
            }
            for (auto& ch : s.children) {
                if (ch) resolveExpr(tree, *ch, diag);
            }
            return Completion::Normal;
        }
        case parse::Kind::kStoreStmt: {
            // `name^ = rhs` whose bare-name base is UNDECLARED (not a local, a
            // global, a field, or any other entry): an infer-as-REFERENCE decl —
            // the mirror of the kAssignStmt inferred-init promotion. Declare a
            // fresh local (classify infers `T^` from the rhs, which must be an
            // address) and flip the stmt to a kVarDeclStmt init. An in-scope name
            // keeps today's meaning: a store THROUGH the reference.
            parse::Node& lv0 = *s.children[0];
            if (lv0.kind == parse::Kind::kDerefExpr
                && lv0.children.size() == 1
                && lv0.children[0]->kind == parse::Kind::kIdentExpr
                && !isQualified(*lv0.children[0])
                && resolveName(tree, lv0.children[0]->name) < 0) {
                parse::Node& base = *lv0.children[0];
                DeclInfo d;
                d.name = base.name;
                d.file_id = base.file_id;
                d.name_tok = base.name_tok;
                d.type = widen::kNoType;   // classify stamps `T^` from the rhs
                bool reused = false;
                int id = registerDeclarator(tree, d, BindMode::DeclareOrReuse,
                                            reused, diag);
                if (id < 0) return Completion::Normal;
                std::string nm = base.name;
                int nt = base.name_tok;
                s.name = std::move(nm);
                s.name_tok = nt;
                s.resolved_entry_id = id;
                s.infer_ref = true;
                s.kind = parse::Kind::kVarDeclStmt;
                s.children.erase(s.children.begin());   // drop the deref target
                // rhs BEFORE marking initialized, so `p^ = ^p` reads p undeclared.
                for (auto& ch : s.children) {
                    if (ch) resolveExpr(tree, *ch, diag);
                }
                tree.initialized_locals.insert(id);
                return Completion::Normal;
            }
            // Store through an lvalue expression: `ref^ = rhs` or `arr[i] = rhs`.
            // children[0] = lvalue (kDerefExpr / kIndexExpr), [1] = rhs.
            resolveStoreTarget(tree, *s.children[0], diag);
            // `name(args) = rhs` is a NAMELESS ASSIGNMENT only when name is a CLASS (the
            // construction); a FUNCTION call's result is no assignable object.
            if (s.children[0]->kind == parse::Kind::kCallExpr
                && !s.children[0]->is_construction && !diagnostic::hasErrors(diag)) {
                diagnostic::report(diag, {s.file_id, s.tok,
                    "Cannot assign to the result of a function call.", {}});
                return Completion::Normal;
            }
            if (s.children.size() > 1 && s.children[1]) {
                EnumContext ectx(tree, storeEnumFrame(tree, *s.children[0], diag));
                resolveExpr(tree, *s.children[1], diag);
            }
            return Completion::Normal;
        }
        case parse::Kind::kMoveStmt:
            // `a <-- b;` — a is a WRITE destination (need not be pre-initialized);
            // b is a READ (the copy reads it; pointer leaves are then nulled but b
            // stays initialized and valid). rhs FIRST so `x <-- x` reads x before
            // the write. classify checks copy compatibility. A bare UNDECLARED target
            // is an inferred move-INIT (declare fresh), symmetric to `cls = e`.
            if (tryInferredMoveSwapInit(tree, s, /*swap=*/false, diag))
                return Completion::Normal;
            if (s.children[1]) resolveExpr(tree, *s.children[1], diag);
            resolveMoveSwapLvalue(tree, *s.children[0], /*read=*/false,
                                  "A move target", diag);
            return Completion::Normal;
        case parse::Kind::kSwapStmt:
            // `a <--> b;` — both operands are READ and WRITTEN (exchanged), so
            // both must already be initialized lvalues. classify checks same-type.
            // A bare UNDECLARED target is an inferred swap-INIT (declare fresh +
            // default_swap_init), symmetric to `cls = e`.
            if (tryInferredMoveSwapInit(tree, s, /*swap=*/true, diag))
                return Completion::Normal;
            resolveMoveSwapLvalue(tree, *s.children[0], /*read=*/true,
                                  "A swap operand", diag);
            resolveMoveSwapLvalue(tree, *s.children[1], /*read=*/true,
                                  "A swap operand", diag);
            return Completion::Normal;
        case parse::Kind::kDestructureStmt:
            // children[0] = rhs (read FIRST), [1..] = declarator / nested slots.
            if (s.children[0]) resolveExpr(tree, *s.children[0], diag);
            {
                std::map<std::string, std::pair<int, int>> seen;
                resolveDestructureSlots(tree, s, seen, diag);
            }
            return Completion::Normal;
        case parse::Kind::kDeleteStmt: {
            // delete <ptr>; — frees the pointer and, if it is an LVALUE, nulls it
            // back. The operand is ANY pointer EXPRESSION: a variable / field / array
            // element / tuple slot / deref (an lvalue, nulled back), or a call return
            // / op result (an rvalue, freed only). resolveExpr resolves it as a read
            // (you can't delete an uninitialized pointer; the free reads it); classify
            // checks it is a pointer type. A bad operand (non-pointer, wrong-kind
            // name) is reported by resolveExpr / classify.
            parse::Node& operand = *s.children[0];
            resolveExpr(tree, operand, diag);
            return Completion::Normal;
        }
        case parse::Kind::kDtorCallStmt: {
            // lvalue.~(); — explicit destructor call (placement cleanup, no free).
            // Resolve the receiver as a read; classify checks it is a class lvalue.
            resolveExpr(tree, *s.children[0], diag);
            return Completion::Normal;
        }
        case parse::Kind::kCallStmt: {
            resolveUserCall(tree, s, diag);
            return Completion::Normal;
        }
        case parse::Kind::kMethodCallStmt: {
            // Resolve the receiver (children[0]) and the args (children[1..]); the
            // method name binds in classify against the receiver's class type — a
            // qualified `recv.X:m()` there too (qualifiedMethodReceiver). An
            // explicit template type-list resolves here, in the call's scope.
            resolveTmplArgs(tree, s, diag);
            resolveMethodCallArgs(tree, s, diag);
            return Completion::Normal;
        }
        case parse::Kind::kAliasDecl: {
            // Bare `alias Ns;` / `alias Ns:Sub;` (NO target) imports a namespace's
            // members into this scope — checked FIRST, so a qualified import isn't
            // mistaken for a member decl. (A TYPE SET also has no target type —
            // it registers below, through registerAlias's set branch.)
            if (s.return_type == widen::kNoType && !s.type_set) {
                resolveBareAlias(tree, s, diag);
                return Completion::Normal;
            }
            if (s.type_set) {
                registerAlias(tree, s, diag);
                return Completion::Normal;
            }
            // A qualified alias WITH a target (`alias C:Num = int;`) was relocated into a
            // LOCAL class, or registered into a remote NAMESPACE's frame in place — either
            // way it is already a member, so skip it here.
            if (isQualified(s)) return Completion::Normal;
            // Function-scope value alias: register in the body frame (unless the
            // scope's pre-pass, registerLocalClasses, already did), then validate
            // the target.
            if (s.resolved_entry_id < 0) registerAlias(tree, s, diag);
            // A body-scope alias TEMPLATE builds its PATTERN here (this is its
            // natural scope point); the node's own target stays pristine.
            if (!s.type_params.empty()) {
                validateAliasTemplate(tree, s, diag);
                return Completion::Normal;
            }
            // A const-expression dim in the alias TARGET (`alias V = int[N]`) —
            // resolve in the body frame so constfold folds + bakes + refreshes it.
            for (auto& d : s.dim_exprs) {
                if (d) resolveExpr(tree, *d, diag);
            }
            resolveDeclType(tree, s.return_type, s.file_id, s.tok, diag);
            return Completion::Normal;
        }
        case parse::Kind::kNamespaceDecl: {
            // A namespace opened in a function body: NAME phase (members + any nested
            // classes, collected) -> class BODY phase -> TYPES -> bodies. The SAME
            // routines as file scope, applied to this local subtree; lifetime = this
            // body frame. Parent is the global namespace (a function body isn't one).
            int ns = openNamespace(tree, s.name, s.name_tok, s.file_id,
                                   kGlobalFrame, diag);
            if (ns >= 0) {
                s.resolved_entry_id = ns;
                std::vector<parse::Node*> classes;
                registerScopeNames(tree, s, ns, classes, diag);        // NAME
                resolveScopeTypes(tree, s, /*isClass=*/false, diag);   // TYPES (+ fields)
                checkClassCyclesAndNeeds(tree, classes, diag);         // cycle + needs
                resolveScopeBodies(tree, s, /*isClass=*/false, diag);  // BODY
            }
            return Completion::Normal;
        }
        case parse::Kind::kEnumDecl: {
            // A qualified enum (`enum int C:E(…)` / `enum int Space:E(…)`) was moved into
            // a local class, or registered into a remote namespace's frame in place —
            // already a member, so skip it.
            if (isQualified(s)) return Completion::Normal;
            // An enum opened in a function body: registers its alias+namespace+
            // members (named) or bare consts (anonymous) in the current frame.
            // All enclosing-scope entries already exist here, so resolve the
            // member inits right away.
            registerEnum(tree, s, kGlobalFrame, diag);
            resolveEnumMemberInits(tree, s, diag);
            return Completion::Normal;
        }
        case parse::Kind::kExprStmt: {
            for (auto& ch : s.children) {
                if (ch) resolveExpr(tree, *ch, diag);
            }
            return Completion::Normal;
        }
        case parse::Kind::kReturnStmt: {
            // A long-for's update clause may not return (the spec; it runs at the
            // tail of each iteration). Banned transitively through the update.
            if (tree.in_for_update) {
                diagnostic::report(diag, {s.file_id, s.tok,
                    "A 'return' statement is not allowed in a for-loop update "
                    "clause.", {}});
            }
            {
                EnumContext ectx(tree, tree.ctx_ret_enum);
                for (auto& ch : s.children) {
                    if (ch) resolveExpr(tree, *ch, diag);
                }
            }
            // A return transfers control out of the function — it never falls
            // through to its successor.
            return Completion::Abrupt;
        }
        case parse::Kind::kBlockStmt: {
            // A nested lexical scope. Push a frame so block-local decls live and
            // die with the block (and may shadow an outer name via the
            // innermost-first lookup). Definite-assignment state FLOWS THROUGH:
            // initialized_locals / read_locals are scoped, not isolated — an
            // assignment or read inside the block affects the enclosing local.
            // Only body_locals (declaration tracking for the unused sweep) is
            // block-scoped: save/clear on entry, sweep at block exit, restore.
            parse::pushFrame(tree);
            std::vector<int> saved_body_locals = std::move(tree.body_locals);
            tree.body_locals.clear();
            Completion c = resolveStmtList(tree, s.children, diag);
            sweepUnusedLocals(tree, diag);   // this block's declarations
            tree.body_locals = std::move(saved_body_locals);
            parse::popFrame(tree);
            // A block is Abrupt iff its statement list is.
            return c;
        }
        case parse::Kind::kIfStmt: {
            // children[0] = condition, [1] = then-block, [2] = optional else.
            // THE JOIN: snapshot the init-set S, resolve the then-arm from S,
            // restore S, resolve the else-arm from S; the post-merge set is the
            // INTERSECTION of the arms' contributions. An abrupt arm (one that
            // returns) never reaches the merge, so it contributes top (the
            // universal set) and is skipped from the ∩. A missing else arm
            // contributes S unchanged (T ∩ S = S — an else-less if never adds an
            // initialization). read_locals is NOT snapshotted: a read on any path
            // is a use (monotonic union).
            assert(s.children.size() >= 2 && "kIfStmt needs condition + then");
            resolveExpr(tree, *s.children[0], diag);
            std::set<int> entry = tree.initialized_locals;

            Completion then_c = resolveStmt(tree, *s.children[1], diag);
            std::set<int> then_out = std::move(tree.initialized_locals);

            tree.initialized_locals = entry;   // restore S for the else arm
            bool has_else = s.children.size() > 2 && s.children[2];
            Completion else_c = Completion::Normal;
            std::set<int> else_out;
            if (has_else) {
                else_c = resolveStmt(tree, *s.children[2], diag);
                else_out = std::move(tree.initialized_locals);
            } else {
                else_out = entry;   // no-else: the fall-through path keeps S
            }

            // Join: ∩ of normally-completing arms; abrupt arms skipped (top).
            std::set<int> joined;
            bool then_in = (then_c == Completion::Normal);
            bool else_in = (else_c == Completion::Normal);
            if (then_in && else_in) {
                for (int id : then_out) {
                    if (else_out.count(id) > 0) joined.insert(id);
                }
            } else if (then_in) {
                joined = std::move(then_out);
            } else if (else_in) {
                joined = std::move(else_out);
            } else {
                // Both arms abrupt: the merge is unreachable. The init-set is
                // moot; keep S so an erroneous downstream read still attributes.
                joined = std::move(entry);
            }
            tree.initialized_locals = std::move(joined);

            // The if is Abrupt iff every path through it is — both arms abrupt,
            // and an else exists (an else-less if always has a fall-through).
            if (has_else && then_c == Completion::Abrupt
                && else_c == Completion::Abrupt) {
                return Completion::Abrupt;
            }
            return Completion::Normal;
        }
        case parse::Kind::kWhileStmt: {
            // children[0] = condition, [1] = body block. Per 3B every pre-
            // condition loop is possibly-zero: the condition is tested before the
            // body, so its reads must be satisfied by the entry set S; the body
            // resolves from S but its inits do NOT escape (the loop may run zero
            // times), so the post-loop set is S again — regardless of any break
            // (the zero-iteration exit always contributes S, which dominates the
            // ∩). A while always completes Normally — it can fall through to its
            // exit (even an apparent while(true) is treated as possibly-zero; no
            // constant-true special case). The loop frame is pushed only so a
            // break/continue has a target + legality; its accumulators are unused.
            assert(s.children.size() == 2 && "kWhileStmt needs condition + body");
            resolveExpr(tree, *s.children[0], diag);
            std::set<int> entry = tree.initialized_locals;
            tree.loop_stack.push_back({});
            tree.loop_stack.back().name = s.label.empty() ? "while" : s.label;
            resolveStmt(tree, *s.children[1], diag);   // body block, from S
            parse::Tree::LoopFrame lf = std::move(tree.loop_stack.back());
            tree.loop_stack.pop_back();
            tree.initialized_locals = std::move(entry);   // after = S
            // A constant-true condition with no break targeting THIS loop never
            // exits (3B exception): the loop is non-completing, so its after-point
            // is unreachable (Abrupt drives 2A) and it is a return-terminator.
            if (condIsConstTrue(*s.children[0]) && !lf.break_seen) {
                s.non_completing = true;
                return Completion::Abrupt;
            }
            return Completion::Normal;
        }
        case parse::Kind::kDoWhileStmt: {
            // children[0] = condition, [1] = body block. The body runs AT LEAST
            // once, so its inits escape — but a break can cut the after-set short
            // and a continue can reach the condition with fewer inits. Resolve the
            // body from S (the first iteration's entry, which is also the
            // must-analysis fixpoint for the back-edge); the body's normal-
            // completion out-set is B. The condition is tested after a normal
            // fall-through OR a continue, so its reads must hold on B ∩
            // continue_accum. The loop exits via the condition (init-set =
            // cond_in, since the test adds nothing) or via a break, so
            // after = cond_in ∩ break_accum.
            assert(s.children.size() == 2 && "kDoWhileStmt needs condition + body");
            // No S snapshot: the body resolves from the current init-set (= S)
            // and a do-while never restores S (its inits escape), unlike if/while.
            tree.loop_stack.push_back({});
            tree.loop_stack.back().name = s.label.empty() ? "while" : s.label;
            resolveStmt(tree, *s.children[1], diag);   // body block, from S
            parse::Tree::LoopFrame lf = std::move(tree.loop_stack.back());
            tree.loop_stack.pop_back();

            std::set<int> body_out = tree.initialized_locals;       // B
            std::set<int> cond_in = lf.continue_seen
                ? intersectInit(body_out, lf.continue_init)         // B ∩ continues
                : body_out;
            tree.initialized_locals = cond_in;
            resolveExpr(tree, *s.children[0], diag);   // condition reads from cond_in

            std::set<int> after = lf.break_seen
                ? intersectInit(cond_in, lf.break_init)             // ∩ break exits
                : cond_in;
            tree.initialized_locals = std::move(after);
            // A constant-true post-condition with no break never exits (the body
            // loops forever): the loop is non-completing — Abrupt (unreachable
            // after) and a return-terminator. (Otherwise Normal-completing: even a
            // body that always returns is assumed able to reach its exit.)
            if (condIsConstTrue(*s.children[0]) && !lf.break_seen) {
                s.non_completing = true;
                return Completion::Abrupt;
            }
            return Completion::Normal;
        }
        case parse::Kind::kForLongStmt: {
            // children[0]=cond, [1]=update block, [2]=body block, [3..]=varlist.
            // Three scope frames: a for-scope holds the varlist, with the update
            // and body as sibling nested blocks (each pushes its own frame, so the
            // body may shadow a for-var). Pre-condition / possibly-zero, so the
            // post-loop init-set is the entry set S — body/update inits don't
            // escape, and the for-vars leave scope (like a pre-condition while).
            assert(s.children.size() >= 3 && "kForLongStmt needs cond+update+body");
            parse::pushFrame(tree);                            // for-scope
            std::vector<int> saved_body_locals = std::move(tree.body_locals);
            tree.body_locals.clear();
            // varlist decls live in the for-scope (explicit type) OR reuse an
            // enclosing local (typeless). The varlist initializers run once
            // unconditionally before the first test, so their inits escape the
            // loop (after = S', captured below) — distinct from the possibly-zero
            // body/update, whose inits don't escape. A fresh for-var leaves scope
            // but its id is unique, so its presence in S' is inert. S -> S'.
            for (std::size_t i = 3; i < s.children.size(); i++) {
                if (!s.children[i]) continue;
                parse::Node& d = *s.children[i];
                // A typeless varlist decl (no explicit type). WITH an initializer it
                // routes through the kAssignStmt path — an in-scope assignable name is
                // reused (observable after), an unknown name becomes a fresh inferred-init
                // local (classify types it from the rhs), and a non-assignable target is
                // rejected — all by the ONE funnel. WITHOUT an initializer there is no type
                // to infer: a bare name is not a valid declaration.
                if (d.kind == parse::Kind::kVarDeclStmt && !d.is_const
                    && d.return_type == widen::kNoType && !isQualified(d)) {
                    if (!d.children.empty()) {
                        d.kind = parse::Kind::kAssignStmt;
                        resolveStmt(tree, d, diag);
                        continue;
                    }
                    // Typeless AND no initializer — a structural error, independent of what
                    // the name resolves to (`int x; for (x)` is an error even though x is in
                    // scope: a varlist slot may not be a bare "touch"). Canon: flow/forlong.sl.
                    diagnostic::report(diag, {d.file_id, d.name_tok,
                        "A variable declaration needs an explicit type or an initializer.",
                        {}});
                    // Resolve an existing name / register a placeholder through the ONE
                    // funnel so cond/update/body reads don't cascade; main bails after
                    // resolve, so this is inert (resolveName<0 => not in-frame either, so
                    // the funnel's Declare path always fresh-declares, never conflicts).
                    int existing = resolveName(tree, d.name);
                    if (existing >= 0) {
                        d.resolved_entry_id = existing;
                    } else {
                        DeclInfo ph;
                        ph.name = d.name;
                        ph.file_id = d.file_id;
                        ph.name_tok = d.name_tok;
                        ph.track_body_local = false;   // error-recovery dummy, not swept
                        bool reused = false;
                        d.resolved_entry_id =
                            registerDeclarator(tree, ph, BindMode::Declare, reused, diag);
                        if (d.resolved_entry_id >= 0)
                            tree.initialized_locals.insert(d.resolved_entry_id);
                    }
                    d.kind = parse::Kind::kBlockStmt;   // neutralize the slot
                    d.children.clear();
                    continue;
                }
                resolveStmt(tree, d, diag);
            }
            std::set<int> after_varlist = tree.initialized_locals;   // S'
            // The condition is tested before the body, so its reads must hold on
            // the post-varlist set S' (the first iteration's entry, also the
            // back-edge fixpoint).
            resolveExpr(tree, *s.children[0], diag);
            // Body FIRST (execution is body-then-update): break/continue target
            // the for; continue folds into the loop frame's continue accumulator.
            tree.loop_stack.push_back({});
            tree.loop_stack.back().name = s.label.empty() ? "for" : s.label;
            resolveStmt(tree, *s.children[2], diag);   // body block, from S'
            parse::Tree::LoopFrame lf = std::move(tree.loop_stack.back());
            tree.loop_stack.pop_back();
            // The update runs after the body completes normally OR after a
            // continue, so its reads must hold on body-out ∩ continue_accum (this
            // lets the update see body-assigned vars, but not ones a continue
            // skipped). break_accum is moot — possibly-zero, so after = S anyway.
            std::set<int> body_out = tree.initialized_locals;
            if (lf.continue_seen) {
                tree.initialized_locals = intersectInit(body_out, lf.continue_init);
            }
            // Update clause: restricted (no break/continue/return) and NOT a loop
            // target — resolved with the for's loop frame already popped.
            bool saved_in_update = tree.in_for_update;
            int saved_floor = tree.for_update_floor;
            tree.in_for_update = true;
            tree.for_update_floor = (int)tree.loop_stack.size();
            resolveStmt(tree, *s.children[1], diag);   // update block
            tree.in_for_update = saved_in_update;
            tree.for_update_floor = saved_floor;
            // Sweep the for-scope-declared locals (the varlist) for unused.
            sweepUnusedLocals(tree, diag);
            tree.body_locals = std::move(saved_body_locals);
            parse::popFrame(tree);
            tree.initialized_locals = std::move(after_varlist);   // after = S'
            // A constant-true condition with no break targeting THIS for never
            // exits: non-completing — Abrupt (unreachable after) + a terminator.
            if (condIsConstTrue(*s.children[0]) && !lf.break_seen) {
                s.non_completing = true;
                return Completion::Abrupt;
            }
            return Completion::Normal;
        }
        case parse::Kind::kForRangedStmt: {
            // [0]=loop-var decl (init=start), [1]=end, [2]=step|null, [3]=body.
            // text=cmp, name=op. UNDERSTOOD here in scope (loop var registered,
            // bounds + body resolved, definite-assignment run) but NOT lowered —
            // desugar builds the kForLongStmt with fresh `_$end`/`_$step` ids.
            // Mirrors the kForLongStmt DA: the bounds run once (inits escape to S'),
            // the body is possibly-zero (after = S'), break/continue target here.
            assert(s.children.size() == 4
                && "kForRangedStmt needs var+end+step+body");
            // A range yields VALUES (there is no element to reference) — the
            // infer-as-reference head (`ref^ :`) has nothing to bind.
            if (s.children[0]->infer_ref) {
                diagnostic::report(diag, {s.children[0]->file_id,
                    s.children[0]->name_tok,
                    "A for-loop over a range yields values; the for-loop "
                    "variable cannot be a reference.", {}});
                return Completion::Normal;
            }
            parse::pushFrame(tree);                            // for-scope
            std::vector<int> saved_body_locals = std::move(tree.body_locals);
            tree.body_locals.clear();
            // Loop var: a typeless decl WITH an initializer reuses an enclosing
            // local or declares a fresh inferred one (the kAssignStmt path, exactly
            // as the kForLongStmt varlist does — resolveStmt flips an undeclared
            // name back to a fresh kVarDeclStmt, a reuse stays a kAssignStmt); an
            // explicitly-typed decl declares fresh. The loop var always has `start`.
            parse::Node& lv = *s.children[0];
            if (lv.kind == parse::Kind::kVarDeclStmt && !lv.is_const
                && lv.return_type == widen::kNoType && !isQualified(lv)
                && !lv.children.empty()) {
                lv.kind = parse::Kind::kAssignStmt;
                // A bare CLASS name is not a loop variable: as an assignment target it
                // would store to a NAMELESS object, which the cond/update cannot read
                // back. Rejected with the funnel's non-assignable wording.
                int cid = resolveName(tree, lv.name);
                if (cid >= 0 && tree.entries[cid].kind == parse::EntryKind::kClass) {
                    parse::Entry const& ce = tree.entries[cid];
                    diagnostic::report(diag, {lv.file_id, lv.name_tok,
                        "Cannot assign to class '" + lv.name + "'.",
                        {{ce.file_id, ce.tok, "class declared here"}}});
                    tree.body_locals = std::move(saved_body_locals);
                    parse::popFrame(tree);
                    return Completion::Normal;
                }
            }
            // A bare FIELD name becomes a kStoreStmt [self.field, start] here (the
            // ordinary field-write rewrite): the loop drives the field itself.
            resolveStmt(tree, lv, diag);
            // The cond/update read the loop var on every pass, so it is never an
            // unused local — mark it read (the body alone may not touch it).
            if (lv.resolved_entry_id >= 0) {
                tree.read_locals.insert(lv.resolved_entry_id);
            }
            // end + step run once before the loop (reads on the entry set); their
            // values become the desugar-minted `_$end`/`_$step` locals.
            resolveExpr(tree, *s.children[1], diag);
            if (s.children[2]) resolveExpr(tree, *s.children[2], diag);
            std::set<int> after = tree.initialized_locals;     // S'
            // Body from S', break/continue target this loop.
            tree.loop_stack.push_back({});
            tree.loop_stack.back().name = s.label.empty() ? "for" : s.label;
            resolveStmt(tree, *s.children[3], diag);
            tree.loop_stack.pop_back();
            // Possibly-zero body: after = S' (body inits don't escape). The update
            // `var = var op step` reads only already-initialized locals, so the
            // continue-accum intersection a long-for does for its update is moot.
            sweepUnusedLocals(tree, diag);
            tree.body_locals = std::move(saved_body_locals);
            parse::popFrame(tree);
            tree.initialized_locals = std::move(after);
            // A ranged condition is `var cmp end` (idents, never a constant), so —
            // unlike a long-for — it is never constant-true / non-completing.
            return Completion::Normal;
        }
        case parse::Kind::kForArrayStmt:
            // Produced by understandForArray's retag inside the kForEnumStmt case
            // (which already resolved it); it is never dispatched here directly.
            assert(false && "resolveStmt: kForArrayStmt resolved via kForEnumStmt");
            return Completion::Normal;
        case parse::Kind::kForTupleStmt:
            // Produced by understandForTuple's retag inside the kForEnumStmt case;
            // already resolved there, never dispatched here directly.
            assert(false && "resolveStmt: kForTupleStmt resolved via kForEnumStmt");
            return Completion::Normal;
        case parse::Kind::kForEnumStmt: {
            // children[0]=loop-var decl, [1]=enum-ref, [2]=body. Rewrite IN PLACE
            // into a kForLongStmt over the enum's first..last defined members,
            // then resolve that (so the whole for-long pipeline is reused). The
            // first/last kConst members are referenced by qualified name, so the
            // normal resolve+constfold path fills their values; an empty/descending
            // enum (first > last) then trips the empty-range check ("Invalid
            // range." on the enum name, via range_dotdot_tok).
            assert(s.children.size() == 3 && "kForEnumStmt needs var+enum+body");
            parse::Node& enum_ref = *s.children[1];
            // A tuple LITERAL iterable — `for (x : (7,4,2))`. Spill + iterate.
            if (enum_ref.kind == parse::Kind::kTupleExpr) {
                return understandForTuple(tree, s, widen::kNoType,
                                       /*is_literal=*/true, /*is_lvalue=*/false, diag);
            }
            // Any non-name, non-literal EXPRESSION — `for (x : ref^)`, `f()`,
            // `arr[i]`. Peek its type: a homogeneous tuple iterates (in place for
            // an lvalue deref/index, spilled for an rvalue call). A tuple is the
            // ONLY iterable expression form, so an UNKNOWN-typed expression (an
            // inferred ref/index — peek yields kNoType) is routed as a tuple with a
            // deferred type; classify guards it (errors if it isn't one). A KNOWN
            // non-tuple type errors here.
            // ONE dispatch for every EXPRESSION iterable (and for a bare FIELD,
            // lowered to one below): peek the type, route on its form. The
            // in-place-vs-spill decision rides iterableIsLvalue (a field chain
            // rooted in storage iterates IN PLACE — spilling would copy and lose
            // by-ref writes).
            auto dispatchIterExpr = [&](widen::TypeRef ity) -> Completion {
                bool lval = iterableIsLvalue(enum_ref);
                // A tuple OR array EXPRESSION iterable (`sub^`, `t[i]`, `o.f`)
                // routes through the iterator-based for-tuple path — an array is
                // a homogeneous tuple (the loop var binds each element in place).
                if (widen::form(widen::strip(ity)) == widen::Type::Form::kTuple
                    || widen::form(widen::strip(ity)) == widen::Type::Form::kArray) {
                    return understandForTuple(tree, s, ity, /*is_literal=*/false,
                                           lval, diag);
                }
                // A CLASS EXPRESSION iterable — `ptr^`, a construction `C(..)`, a
                // call `fn()`, a field. understandForClass spills a non-lvalue
                // (rvalue) to a for-scope temp so its protocol methods hit one
                // object.
                if (widen::form(widen::strip(ity)) == widen::Type::Form::kSlid) {
                    return understandForClass(tree, s, widen::strip(ity), diag);
                }
                if (ity == widen::kNoType) {
                    return understandForTuple(tree, s, widen::kNoType,
                                           /*is_literal=*/false, lval, diag);
                }
                diagnostic::report(diag, {enum_ref.file_id, enum_ref.tok,
                    "A for-loop operand must be an array, an enum, a class, or a tuple.", {}});
                return Completion::Normal;
            };
            if (enum_ref.kind != parse::Kind::kIdentExpr) {
                return dispatchIterExpr(peekIterableType(tree, enum_ref, diag));
            }
            int enum_id = isQualified(enum_ref)
                ? resolveQualifiedRef(tree, enum_ref, diag)
                : resolveName(tree, enum_ref.name);
            if (enum_id < 0) {
                if (!isQualified(enum_ref)) {
                    diagnostic::report(diag, {enum_ref.file_id, enum_ref.tok,
                        "Unknown enum '" + enum_ref.name + "'.", {}});
                }
                return Completion::Normal;
            }
            // A bare FIELD iterable: lower it to `_$recv^.field` through the one
            // field-access funnel, then dispatch it as the member EXPRESSION it
            // now is — the field's declared type routes it (kNoType for an
            // inferred-typed field defers to classify like any unknown).
            if (tree.entries[enum_id].kind == parse::EntryKind::kField) {
                widen::TypeRef fty = tree.entries[enum_id].slids_type;
                lowerFieldRef(tree, enum_ref, enum_id, diag);
                return dispatchIterExpr(fty);
            }
            // The colon-form also iterates a fixed-size ARRAY local — `for (v :
            // arr)` — or a TUPLE local — `for (v : tuple)`. Dispatch on what the
            // name resolved to. A for-iterable is a storage-backed VARIABLE — a local
            // OR a global (a global array/tuple iterates exactly like a local; only
            // the storage class differs, and codegen touches the lazy global via the
            // element access / iterator-base `^` inside the loop).
            bool iter_var = tree.entries[enum_id].kind == parse::EntryKind::kLocalVar
                         || tree.entries[enum_id].kind == parse::EntryKind::kGlobalVar;
            if (iter_var && isArrayType(tree.entries[enum_id].slids_type)) {
                return understandForArray(tree, s, enum_id, diag);
            }
            // A CLASS local/global — iterate by its begin/end/next or size/op[]
            // protocol (understood + lowered to a kForLongStmt at resolve).
            if (iter_var
                && widen::form(widen::strip(tree.entries[enum_id].slids_type))
                       == widen::Type::Form::kSlid) {
                return understandForClass(tree, s,
                    widen::strip(tree.entries[enum_id].slids_type), diag);
            }
            if (iter_var
                && widen::form(widen::strip(tree.entries[enum_id].slids_type))
                       == widen::Type::Form::kTuple) {
                return understandForTuple(tree, s, tree.entries[enum_id].slids_type,
                                       /*is_literal=*/false, /*is_lvalue=*/true, diag);
            }
            // A TYPELESS local (`t = (1,2,4)`) is still kNoType at resolve (classify
            // infers it). Arrays are always explicitly typed, so a typeless local
            // used as an iterable can only be a tuple — route it as one with a
            // deferred type (homogeneity + arity resolve in classify); classify
            // errors if it doesn't actually infer to a tuple.
            // A typeless local whose initializer PEEKED as a class (`w = v;`,
            // `r = grid[0];`) iterates as that class — a by-value local, so const
            // drops.
            if (iter_var && tree.entries[enum_id].slids_type == widen::kNoType
                && widen::form(widen::strip(widen::removeConst(widen::strip(
                       tree.entries[enum_id].peek_type)))) == widen::Type::Form::kSlid) {
                return understandForClass(tree, s, widen::strip(widen::removeConst(
                    widen::strip(tree.entries[enum_id].peek_type))), diag);
            }
            if (iter_var && tree.entries[enum_id].slids_type == widen::kNoType) {
                return understandForTuple(tree, s, widen::kNoType,
                                       /*is_literal=*/false, /*is_lvalue=*/true, diag);
            }
            // A TYPELESS CONST (`const a = arr;`) is still kConst/kNoType at
            // resolve — constfold may substitute it, or classify may flip it to a
            // runtime const local (an aggregate / runtime rhs). Route it as a
            // deferred tuple like a typeless local; classify errors if the
            // inferred type isn't iterable.
            if (tree.entries[enum_id].kind == parse::EntryKind::kConst
                && tree.entries[enum_id].slids_type == widen::kNoType) {
                return understandForTuple(tree, s, widen::kNoType,
                                       /*is_literal=*/false, /*is_lvalue=*/true, diag);
            }
            // Otherwise it must be an enum: a kNamespace carrying an underlying
            // type (transparent).
            if (tree.entries[enum_id].kind != parse::EntryKind::kNamespace
                || tree.entries[enum_id].slids_type == widen::kNoType) {
                parse::Entry const& bad = tree.entries[enum_id];
                diagnostic::report(diag, {enum_ref.file_id, enum_ref.tok,
                    "'" + enum_ref.name + "' is not an array, enum, class, or tuple.",
                    {{bad.file_id, bad.tok, "declared here"}}});
                return Completion::Normal;
            }
            // An enum yields member VALUES (constants — no storage to reference),
            // so the infer-as-reference head has nothing to bind.
            if (s.children[0]->infer_ref) {
                diagnostic::report(diag, {s.children[0]->file_id,
                    s.children[0]->name_tok,
                    "A for-loop over an enum yields values; the for-loop "
                    "variable cannot be a reference.", {}});
                return Completion::Normal;
            }
            int member_frame = tree.entries[enum_id].ns_frame_id;
            int first = -1, last = -1;
            for (std::size_t i = 0; i < tree.entries.size(); i++) {
                parse::Entry const& m = tree.entries[i];
                if (m.kind == parse::EntryKind::kConst
                    && m.owner_ns_frame == member_frame) {
                    if (first < 0) first = (int)i;
                    last = (int)i;
                }
            }
            if (first < 0) {
                diagnostic::report(diag, {enum_ref.file_id, enum_ref.tok,
                    "Enum '" + enum_ref.name + "' has no members to iterate.", {}});
                return Completion::Normal;
            }
            // Capture enum-ref shape before we rebuild s.children.
            std::vector<std::string> en_qual = enum_ref.qualifier;
            std::vector<int> en_qtoks = enum_ref.qualifier_toks;
            std::string en_name = enum_ref.name;
            bool en_global = enum_ref.global_qualified;
            int en_file = enum_ref.file_id;
            int en_tok = enum_ref.tok;
            int en_nametok = enum_ref.name_tok >= 0 ? enum_ref.name_tok : enum_ref.tok;

            auto ident = [&](std::string nm, int tok) {
                auto n = std::make_unique<parse::Node>();
                n->kind = parse::Kind::kIdentExpr;
                n->name = std::move(nm);
                n->file_id = en_file; n->tok = tok; n->name_tok = tok;
                return n;
            };
            // A qualified ref `<enum-path>:member` to a first/last member.
            auto memberRef = [&](int mid) {
                auto r = ident(tree.entries[mid].name, en_tok);
                r->qualifier = en_qual;
                r->qualifier.push_back(en_name);
                r->qualifier_toks = en_qtoks;
                r->qualifier_toks.push_back(en_nametok);
                r->global_qualified = en_global;
                return r;
            };

            // An enum-for IS a ranged-for over the member VALUES first..last
            // (inclusive, `<=`, step +1): build a kForRangedStmt and resolve it
            // through that path. desugar lowers it, minting `_$end` with a fresh id
            // — so the old nested-typeless-`_$end` clobber can't arise.
            std::unique_ptr<parse::Node> var_decl = std::move(s.children[0]);
            var_decl->children.push_back(memberRef(first));   // init = first member
            std::unique_ptr<parse::Node> end = memberRef(last);
            std::unique_ptr<parse::Node> body = std::move(s.children[2]);

            s.kind = parse::Kind::kForRangedStmt;
            s.text = "<=";                 // var <= last
            s.name = "+";                  // step +1
            s.range_dotdot_tok = en_tok;   // empty-range caret on the enum name
            s.children.clear();
            s.children.push_back(std::move(var_decl));   // [0] loop-var (init=first)
            s.children.push_back(std::move(end));        // [1] end = last
            s.children.push_back(nullptr);               // [2] step (null => +1)
            s.children.push_back(std::move(body));       // [3] body
            return resolveStmt(tree, s, diag);
        }
        case parse::Kind::kVoidStmt:
            // `void;` — a no-op. Its reachability-marking side effect is read by
            // resolveStmtList (2A) and classify's reportUnreachableBranch, which
            // scan a statement list for the kind; nothing to resolve.
            return Completion::Normal;
        case parse::Kind::kBreakStmt:
        case parse::Kind::kContinueStmt: {
            // A loop/switch exit / loop restart: transfers control (Abrupt). The
            // target depends on the argument — named (s.name), numbered (s.text),
            // or naked. The current init-set folds into the TARGET frame's
            // accumulator (so a do-while / for can intersect it), and the node is
            // stamped with the hops to the target for codegen.
            bool is_break = (s.kind == parse::Kind::kBreakStmt);
            char const* what = is_break ? "break" : "continue";
            // No break/continue of ANY flavor directly in a long-for update clause
            // (a loop/switch nested in the update absorbs its own and raises the
            // stack above the floor, so this only fires at the update's own level).
            if (tree.in_for_update
                && (int)tree.loop_stack.size() == tree.for_update_floor) {
                diagnostic::report(diag, {s.file_id, s.tok,
                    std::string("A '") + what
                        + "' statement is not allowed in a for-loop update "
                          "clause.", {}});
                return Completion::Abrupt;
            }
            int n = (int)tree.loop_stack.size();
            int target = -1;
            if (!s.name.empty()) {
                // NAMED: the nearest enclosing LOOP whose name matches (switches
                // carry no name); innermost match wins.
                for (int t = n - 1; t >= 0; --t) {
                    if (!tree.loop_stack[t].is_switch
                        && tree.loop_stack[t].name == s.name) {
                        target = t;
                        break;
                    }
                }
                if (target < 0) {
                    diagnostic::report(diag, {s.file_id, s.name_tok,
                        "No enclosing loop labeled '" + s.name + "'.", {}});
                    return Completion::Abrupt;
                }
            } else if (!s.text.empty()) {
                // NUMBERED: the Nth enclosing LOOP outward, skipping switches.
                long count = std::strtol(s.text.c_str(), nullptr, 10);
                if (count < 1) {
                    diagnostic::report(diag, {s.file_id, s.name_tok,
                        std::string(is_break ? "Break" : "Continue")
                            + " count must be at least 1.", {}});
                    return Completion::Abrupt;
                }
                long seen = 0;
                for (int t = n - 1; t >= 0; --t) {
                    if (tree.loop_stack[t].is_switch) continue;
                    if (++seen == count) { target = t; break; }
                }
                if (target < 0) {
                    diagnostic::report(diag, {s.file_id, s.name_tok,
                        std::string(is_break ? "Break" : "Continue")
                            + " count exceeds the enclosing loop nesting.", {}});
                    return Completion::Abrupt;
                }
            } else if (is_break) {
                // NAKED break: the nearest enclosing loop (switch is transparent —
                // it is no longer a break target).
                for (int t = n - 1; t >= 0; --t) {
                    if (!tree.loop_stack[t].is_switch) { target = t; break; }
                }
                if (target < 0) {
                    diagnostic::report(diag, {s.file_id, s.tok,
                        "A 'break' statement must be inside a loop.", {}});
                    return Completion::Abrupt;
                }
            } else {
                // NAKED continue: the nearest enclosing LOOP (switch transparent).
                for (int t = n - 1; t >= 0; --t) {
                    if (!tree.loop_stack[t].is_switch) { target = t; break; }
                }
                if (target < 0) {
                    diagnostic::report(diag, {s.file_id, s.tok,
                        "A 'continue' statement must be inside a loop.", {}});
                    return Completion::Abrupt;
                }
            }
            parse::Tree::LoopFrame& lf = tree.loop_stack[target];
            if (is_break) {
                foldLoopExit(lf.break_init, lf.break_seen, tree.initialized_locals);
            } else {
                foldLoopExit(lf.continue_init, lf.continue_seen,
                             tree.initialized_locals);
            }
            s.loop_levels = (n - 1) - target;   // hops outward for codegen
            return Completion::Abrupt;
        }
        case parse::Kind::kSwitchStmt: {
            // children[0] = scrutinee, [1..] = kCaseClause. A clause is a label-list
            // (children[0..n-2], null = default) + a body block (children.back());
            // clause.text == "continue" marks a trailing fall-through into the next
            // clause. There is NO implicit fall-through: a clause exits the switch at
            // its body's `}` unless it carries the trailing continue (the last
            // clause's continue falls off the bottom). switch is transparent to
            // break/continue — both bind to the enclosing loop — so no switch frame
            // is pushed. Each clause body ENTERS from S (any case is a direct
            // dispatch target, so the direct-entry init-set dominates the join).
            assert(!s.children.empty() && "kSwitchStmt needs a scrutinee");
            // ENUM CONTEXT for the labels: the scrutinee's enum, PEEKED before it
            // resolves — the same shapes a comparison operand lends (a variable, a
            // bare class FIELD, `obj.f`, `p^.f`, `arr[i]`, a call). Read after resolving,
            // a bare field had already lowered to `_$recv^.field` and lent nothing.
            int sw_enum = peekEnumFrame(tree, *s.children[0], diag);
            // A scrutinee calling a missing method: that is the error, reported once —
            // not each bare label it left without a context.
            bool bare_label = false;
            for (std::size_t i = 1; i < s.children.size(); i++) {
                auto const& ch = s.children[i]->children;   // labels..., body
                for (std::size_t j = 0; j + 1 < ch.size(); j++)
                    if (ch[j] && isBareEnumMember(tree, *ch[j])) bare_label = true;
            }
            bool no_method = bare_label && reportMissingMethod(tree, *s.children[0], diag);
            if (!no_method) resolveExpr(tree, *s.children[0], diag);
            std::set<int> entry = tree.initialized_locals;   // S
            bool has_default = false;
            std::set<int> after;
            bool have = false;
            bool normal_exit = false;
            auto fold = [&](std::set<int> const& set) {
                after = have ? intersectInit(after, set) : set;
                have = true;
                normal_exit = true;
            };
            for (std::size_t i = 1; i < s.children.size(); i++) {
                parse::Node& clause = *s.children[i];   // kCaseClause
                std::size_t nlabel = clause.children.size() - 1;   // body = back()
                for (std::size_t j = 0; j < nlabel; j++) {
                    if (clause.children[j]) {
                        if (no_method && isBareEnumMember(tree, *clause.children[j]))
                            continue;
                        EnumContext ectx(tree, sw_enum);
                        resolveExpr(tree, *clause.children[j], diag);
                    } else {
                        has_default = true;
                    }
                }
                tree.initialized_locals = entry;                    // enter from S
                Completion c = resolveStmt(tree, *clause.children.back(), diag);
                bool is_last = (i + 1 == s.children.size());
                bool has_cont = (clause.text == "continue");
                // A clause that completes Normally exits the switch — at its body's
                // end (no continue) or off the bottom (last clause's continue). A
                // continue on a non-last clause falls into the next clause instead,
                // contributing no exit path.
                if (c == Completion::Normal && (!has_cont || is_last)) {
                    fold(tree.initialized_locals);
                }
            }
            bool empty_body = (s.children.size() == 1);
            if (!has_default || empty_body) fold(entry);   // no-match path = S
            tree.initialized_locals = have ? std::move(after) : std::move(entry);
            return normal_exit ? Completion::Normal : Completion::Abrupt;
        }
        case parse::Kind::kFunctionDef:
            // A nested function definition: signature registered by the host's
            // nested pre-pass; its BODY is resolved AFTER the whole host body
            // (resolveFunctionBody's deferred pass), so it can reference any of the
            // host's top-level locals regardless of textual order (forward
            // capture). Nothing to do at the statement position.
            return Completion::Normal;
        case parse::Kind::kFunctionDecl:
            // A nested forward declaration: signature-only, registered by the
            // pre-pass; no body to resolve. (Never defined -> the pass-3 orphan
            // check reports it, like a file-scope declaration.)
            return Completion::Normal;
        case parse::Kind::kClassDef:
            // A local class: registered and member-resolved by resolveStmtList's
            // pre-pass before this statement is reached. The no-op here RELIES on
            // that, so assert it — a kClassDef arriving unregistered means a body
            // path bypassed the pre-pass (the Finding-1 silent-drop), not a case
            // to swallow quietly. EXCEPTION: the pre-pass ran but registration
            // itself rejected the class (every error return leaves the node
            // unregistered by design) — the diagnostic is already recorded, so
            // return and let it render instead of aborting on the assert.
            if (s.resolved_entry_id < 0 && diagnostic::hasErrors(diag))
                return Completion::Normal;
            assert(s.resolved_entry_id >= 0
                   && "kClassDef reached resolveStmt unregistered — a body path "
                      "skipped resolveStmtList's local-class pre-pass");
            return Completion::Normal;
        case parse::Kind::kGlobalScopeStmt:
            // `global;` opens the global lifetime for its scope. Nothing to resolve;
            // placement rules (main-only, at most one) are checked by a dedicated
            // pass, and codegen registers the dtor-registry call at scope exit.
            return Completion::Normal;
        case parse::Kind::kProgram:
        case parse::Kind::kStringLiteral:
        case parse::Kind::kIntLiteral:
        case parse::Kind::kUintLiteral:
        case parse::Kind::kCharLiteral:
        case parse::Kind::kBoolLiteral:
        case parse::Kind::kFloatLiteral:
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
        case parse::Kind::kFieldExpr:
        case parse::Kind::kCastExpr:
        case parse::Kind::kConvertExpr:
        case parse::Kind::kNewExpr:
        case parse::Kind::kSizeofExpr:
        case parse::Kind::kStringifyType:
        case parse::Kind::kCallExpr:
        case parse::Kind::kIndirectCallExpr:
        case parse::Kind::kCaseClause:
        case parse::Kind::kParam:
            assert(false && "resolveStmt: not a statement kind");
            return Completion::Normal;
    }
    assert(false && "resolveStmt: unhandled parse::Kind");
    return Completion::Normal;
}

// ---- Function templates ------------------------------------------------------
// A template registers like a function but resolves NOTHING of its body — the body
// stays in pristine parse state until classify demands an instance. Registration
// builds the entry's PATTERN signature (each `T` a kTmplParamDefId marker leaf) so
// classify can unify call arguments against it, records the definition node + host
// list, and — at the point the body WOULD have resolved — snapshots resolve's
// transient scope state so instantiation can re-enter resolution there later.

void collectBodyNames(parse::Node const& n, std::set<std::string>& out);

// Do two template heads carry the SAME specialization constraint (both none,
// or same kind + names + binders)? Guards the cross-TU decl/def merge — a
// constrained definition must not silently complete an unconstrained header
// declaration (or a differently-constrained one).
bool specMatches(parse::SpecConstraint const* a, parse::SpecConstraint const* b) {
    if (!a || !b) return !a && !b;
    if (a->kind != b->kind
        || a->set_name != b->set_name
        || a->type_spelling != b->type_spelling
        || a->elem_binder != b->elem_binder
        || a->dim_binders != b->dim_binders
        || a->arity_binder != b->arity_binder) return false;
    if (a->kind != parse::SpecConstraint::K::kInlineSet) return true;
    // Inline sets compare structurally, term by term.
    if (!a->inline_set || !b->inline_set)
        return !a->inline_set && !b->inline_set;
    parse::TypeSetDecl const& x = *a->inline_set;
    parse::TypeSetDecl const& y = *b->inline_set;
    if (x.complement != y.complement || x.terms.size() != y.terms.size())
        return false;
    for (std::size_t i = 0; i < x.terms.size(); i++) {
        parse::SetTerm const& s = x.terms[i];
        parse::SetTerm const& t = y.terms[i];
        if (s.kind != t.kind || s.remove != t.remove || s.ident != t.ident
            || s.spelling != t.spelling || s.array_depth != t.array_depth)
            return false;
    }
    return true;
}

void reportTemplateNameClash(diagnostic::Sink& diag, parse::Node const& node,
                             parse::Entry const& prev) {
    diagnostic::report(diag, {node.file_id, node.name_tok,
        "A template function may not share its name with another function "
        "unless both are templates with distinct parameter counts; '"
        + node.name + "' collides (overloading is by ARITY only).",
        {{prev.file_id, prev.tok, "first declared here"}}});
}

// Register a function TEMPLATE definition in the current scope. `owner` >= 0 puts it
// in a namespace member frame; `nested` marks a body (block) scope, where instances
// become nested functions. The body is NOT resolved.
void registerTemplateFunction(parse::Tree& tree, parse::Node& node,
                              std::vector<std::unique_ptr<parse::Node>>* host_list,
                              bool nested, int owner, diagnostic::Sink& diag) {
    // A BODYLESS template declaration (`T add<T>(T a, T b);`) is the
    // header-side spelling of a cross-TU template — its definition lives in
    // the header's same-named source. In a NON-imported file it declares
    // nothing anyone can define.
    if (node.kind == parse::Kind::kFunctionDecl
        && !fileIsImported(tree, node.file_id)) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A template function must have a body.", {}});
        return;
    }
    // Template forms of the TRANSFER-FAMILY operators are excluded (canon
    // tmpl_operator.sl): op= threads the value-init probe and op<-- / op<-->
    // the transfer invariant's canonical ops — funnels where "the operator"
    // is structural, not a name-dispatched call.
    if (node.name == "op=" || node.name == "op<--" || node.name == "op<-->") {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A template '" + node.name + "' is not supported; the "
            "assignment and transfer operators take concrete types.", {}});
        return;
    }
    if (node.spec) {
        // Specialization is a FREE-FUNCTION feature (canon tmpl_special.sl) —
        // a method template's receiver already dispatches by class.
        for (auto const& p : node.params) {
            if (p && p->name == "_$recv") {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "A specialization constraint is not supported on a "
                    "method template.", {}});
                return;
            }
        }
        // An UNUSED element-type binder is a compile error (canon: "A2 is not
        // used") — a misspelled type would otherwise silently become a
        // wildcard. Size binders are required by the pattern's spelling and
        // may go unused.
        if (node.spec->kind == parse::SpecConstraint::K::kArray
            && !node.spec->elem_binder.empty()) {
            std::vector<std::string> b = {node.spec->elem_binder};
            bool used = node.return_type != widen::kNoType
                && !findUnknownLeafNamed(node.return_type, b).empty();
            for (auto const& p : node.params) {
                if (p && p->return_type != widen::kNoType
                    && !findUnknownLeafNamed(p->return_type, b).empty())
                    used = true;
            }
            if (!used) {
                std::set<std::string> names;
                for (auto const& c : node.children)
                    if (c) collectBodyNames(*c, names);
                used = names.count(node.spec->elem_binder) > 0;
            }
            if (!used) {
                diagnostic::report(diag, {node.file_id,
                    node.spec->elem_binder_tok >= 0
                        ? node.spec->elem_binder_tok : node.name_tok,
                    "The pattern type '" + node.spec->elem_binder
                    + "' is not used.", {}});
                return;
            }
        }
    }
    // Collision scan — ARITY-ONLY OVERLOADING: same-name TEMPLATES coexist
    // when their arity ranges are DISJOINT (the call's argument count then
    // selects; there is no type-based ranking). A same-name PLAIN function
    // still clashes (template-vs-plain overloading unsupported), as does an
    // OVERLAPPING range. The cross-TU decl/def MERGE picks the matching
    // header declaration AMONG the siblings (same type-list + same params).
    int this_lo = 0, this_hi = 0;
    for (auto const& p : node.params) {
        if (!p || p->name == "_$recv") continue;
        this_hi++;
        if (p->children.empty()) this_lo++;
    }
    int merge_target = -1;    // the header decl this definition completes
    int header_owned = -1;    // any header-owned same-name sibling
    int overlap_clash = -1;   // a template sibling with an overlapping range
    int first_header_decl = -1;
    bool module_def = false;  // this node is the header's own module defining
    int cur_frame = parse::currentFrameId(tree);
    for (std::size_t id0 = 0; id0 < tree.entries.size(); id0++) {
        parse::Entry const& c = tree.entries[id0];
        if (c.kind != parse::EntryKind::kFunction || c.name != node.name)
            continue;
        if (!c.tmpl_args.empty()) continue;   // an instance shares the name
        if (owner >= 0 ? c.owner_ns_frame != owner
                       : (c.owner_ns_frame >= 0
                          || c.parent_frame_id != cur_frame)) continue;
        // A same-name PLAIN function COEXISTS: plain-beats-template dispatch
        // (the plain overload set is tried first; the template is the
        // fallback) — so `op+=(int)` and `op+=<T>(T)` live side by side.
        if (!c.is_template) continue;
        auto pit = tree.templates.find((int)id0);
        bool c_header = pit != tree.templates.end() && pit->second.def
            && fileIsImported(tree, c.file_id);
        bool c_header_decl = c_header
            && pit->second.def->kind == parse::Kind::kFunctionDecl;
        // Only the header's OWN MODULE supplies definitions: a loaded
        // template source, or the sibling TU compiling itself.
        bool def_here = node.kind == parse::Kind::kFunctionDef
            && (fileIsTemplateSource(tree, node.file_id)
                || (!fileIsImported(tree, node.file_id)
                    && fileIsSibling(tree, c.file_id)));
        if (def_here) module_def = true;
        if (c_header_decl && first_header_decl < 0)
            first_header_decl = (int)id0;
        if (c_header_decl && def_here
            && node.type_params == pit->second.def->type_params
            && node.params.size() == pit->second.def->params.size()
            && specMatches(node.spec.get(), pit->second.def->spec.get())) {
            merge_target = (int)id0;
            break;
        }
        if (c_header) header_owned = (int)id0;
        int lo, hi;
        templateArityRange(tree, (int)id0, lo, hi);
        if (!(this_hi < lo || hi < this_lo)) {
            // Same-arity siblings coexist when EITHER carries `T=`: two
            // constrained arms select by membership, and a constrained arm
            // plus ONE unconstrained sibling is the sanctioned catch-all mix
            // (the specialized arm matches first; canon tmpl_special.sl).
            // Only two UNCONSTRAINED siblings still clash — nothing would
            // ever select between them.
            bool either_spec = node.spec != nullptr
                || (pit != tree.templates.end() && pit->second.def
                    && pit->second.def->spec != nullptr);
            if (!either_spec) overlap_clash = (int)id0;
        }
    }
    if (merge_target >= 0) {
        // Adopt the DEFINITION as the pattern (it has the body to clone);
        // the entry — and its resolved pattern signature — stays.
        auto pit = tree.templates.find(merge_target);
        pit->second.def = &node;
        pit->second.host_list = host_list;
        node.resolved_entry_id = merge_target;
        tree.entries[merge_target].def_file_id = node.file_id;
        tree.entries[merge_target].def_tok = node.name_tok;
        return;
    }
    if (module_def && first_header_decl >= 0) {
        // The module's own definition matched NO header declaration.
        auto pit = tree.templates.find(first_header_decl);
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "The template definition does not match the header's "
            "declaration of '" + node.name + "'.",
            {{pit->second.def->file_id, pit->second.def->name_tok,
              "declared here"}}});
        return;
    }
    if (header_owned >= 0 && node.kind == parse::Kind::kFunctionDef
        && !fileIsImported(tree, node.file_id)
        && !fileIsTemplateSource(tree, node.file_id)) {
        // A CONSUMER's same-name definition must not merge — it would be
        // silently ignored while shadowing the real one — nor overload it.
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A template declared in a header is defined by its module's "
            "source file; '" + node.name + "' cannot be defined here.",
            {{tree.entries[header_owned].file_id,
              tree.entries[header_owned].tok, "declared here"}}});
        return;
    }
    if (overlap_clash >= 0) {
        reportTemplateNameClash(diag, node, tree.entries[overlap_clash]);
        return;
    }
    int other = owner >= 0 ? findMemberDeclared(tree, owner, node.name)
                           : parse::findInFrame(tree, parse::currentFrameId(tree),
                                                node.name);
    // A same-name FUNCTION is a vetted neighbor — a template is an arity
    // sibling (the scan above passed it), a plain function coexists under
    // plain-beats-template dispatch. Only a NON-function occupant collides.
    if (other >= 0
        && tree.entries[other].kind != parse::EntryKind::kFunction) {
        parse::Entry const& pe = tree.entries[other];
        reportNameCollision(diag, "Duplicate declaration of '" + node.name + "'.",
                            pe.file_id, pe.tok, node.file_id, node.name_tok);
        return;
    }
    int nreq = 0;
    bool seen_default = false;
    std::vector<widen::TypeRef> raw;
    for (auto& p : node.params) {
        if (!p) continue;
        bool has_default = !p->children.empty();
        if (p->return_type == widen::kNoType && !has_default) {
            diagnostic::report(diag, {p->file_id, p->name_tok,
                "Parameter '" + p->name
                    + "' needs an explicit type or a default value.", {}});
        }
        if (has_default) {
            seen_default = true;
        } else {
            if (seen_default) {
                diagnostic::report(diag, {p->file_id, p->name_tok,
                    "A required parameter cannot follow an optional parameter.", {}});
            }
            nreq++;
        }
        raw.push_back(p->return_type);
    }
    parse::Entry e;
    e.kind = parse::EntryKind::kFunction;
    e.name = node.name;
    e.slids_type = node.return_type;    // provisional — resolveTemplatePatterns
    e.param_types = std::move(raw);     //   rewrites both to PATTERN types
    e.num_required = nreq;
    e.file_id = node.file_id;
    e.tok = node.name_tok;
    e.is_template = true;
    e.defined = true;   // the template IS its definition (never an orphan; a call
                        // never emits its symbol — instances carry the code)
    e.def_file_id = node.file_id;
    e.def_tok = node.name_tok;
    if (owner >= 0) e.owner_ns_frame = owner;
    node.resolved_entry_id = parse::addEntry(tree, std::move(e));

    parse::TemplateInfo ti;
    ti.def = &node;
    ti.host_list = host_list;
    ti.nested = nested;
    tree.templates[node.resolved_entry_id] = std::move(ti);
}

// PATTERN signature: resolve COPIES of the template's declared types in a frame
// where each type parameter aliases a kTmplParamDefId marker leaf, writing the
// results to the ENTRY. The node's own types stay pristine — the instance clone
// re-resolves them against the real bound types. Called where the surrounding
// scope's signatures resolve (file/nested: at registration, every name is known
// there; namespace member: the TYPES phase, for forward refs).
void resolveTemplatePatterns(parse::Tree& tree, parse::Node& node, int entry_id,
                             diagnostic::Sink& diag) {
    parse::pushFrame(tree);
    bindTypeParamMarkers(tree, node);
    // A constraint's ELEMENT-TYPE binder resolves like a type parameter while
    // the pattern signature builds (the instance clone binds it for real).
    if (node.spec && !node.spec->elem_binder.empty()) {
        parse::Entry a;
        a.kind = parse::EntryKind::kAlias;
        a.name = node.spec->elem_binder;
        a.slids_type = widen::internSlid(node.spec->elem_binder, {},
                                         widen::kTmplParamDefId);
        a.file_id = node.file_id;
        a.tok = node.spec->elem_binder_tok >= 0 ? node.spec->elem_binder_tok
                                                : node.name_tok;
        parse::addEntry(tree, std::move(a));
    }
    std::vector<widen::TypeRef> ptypes;
    for (auto& p : node.params) {
        if (!p) continue;
        widen::TypeRef t = p->return_type;   // a COPY — the param node stays pristine
        // A param spelled through the constraint's binders
        // (`countof<T=A[N]>(A arg[N])`) IS the constrained parameter — its
        // PATTERN type is the bare T (the whole matched type), exactly like
        // the `(T arg)` spelling. The clone still resolves the spelled form;
        // the binders bind there.
        if (node.spec && !node.spec->elem_binder.empty() && t != widen::kNoType
            && !findUnknownLeafNamed(t, {node.spec->elem_binder}).empty()) {
            t = widen::internSlid(node.type_params[0], {},
                                  widen::kTmplParamDefId);
        } else if (t != widen::kNoType) {
            resolveDeclType(tree, t, p->file_id, p->tok, diag);
        }
        ptypes.push_back(t);
    }
    widen::TypeRef ret = node.return_type;
    if (ret != widen::kNoType)
        resolveDeclType(tree, ret, node.file_id, node.tok, diag);
    parse::popFrame(tree);
    parse::Entry& e = tree.entries[entry_id];
    e.slids_type = ret;
    e.param_types = std::move(ptypes);
}

// Resolve a `T=Name` constraint: the name is a TYPE SET or a concrete type (a
// single-type set — full specialization). Runs at the SNAPSHOT point (where the
// body would have resolved), not at registration — the function pre-pass
// registers templates before the surrounding scope's aliases, but statement
// order holds here, so a set declared above the template is live.
// One constraint's target into set_id / type / inline_set — the function arm's
// single `spec` and each of a class arm's per-parameter constraints alike.
void resolveOneSpec(parse::Tree& tree, parse::SpecConstraint const& sp, int file_id,
                    int fallback_tok, int& set_id, widen::TypeRef& type,
                    parse::TypeSet& inline_set, diagnostic::Sink& diag) {
    // An INLINE set (`T=<int|float>`): resolve the terms into the template's
    // own TypeSet — anonymous, no entry.
    if (sp.kind == parse::SpecConstraint::K::kInlineSet) {
        if (sp.inline_set) {
            resolveSetTermsInto(tree, *sp.inline_set, inline_set, file_id,
                                fallback_tok, diag);
        }
        return;
    }
    if (sp.kind != parse::SpecConstraint::K::kSetName) return;
    int spec_tok = sp.name_tok >= 0 ? sp.name_tok : fallback_tok;
    // A full TYPE SPELLING (`T=int`, `T=int^`, `T=(int,int)`) — a one-type
    // set; no name to look up.
    if (sp.type_spelling != widen::kNoType) {
        widen::TypeRef ty = sp.type_spelling;
        // A QUALIFIED name parses as a spelling (`T=Space:Whole`): a member SET
        // is a set, not a one-type spelling.
        if (widen::form(ty) == widen::Type::Form::kSlid) {
            bool reported = false;
            int rid = lookupAliasTemplateEntry(tree, widen::get(ty).name,
                                               file_id, spec_tok, diag,
                                               reported);
            if (reported) return;
            if (rid >= 0 && tree.entries[rid].kind == parse::EntryKind::kTypeSet) {
                set_id = rid;
                return;
            }
        }
        resolveDeclType(tree, ty, file_id, spec_tok, diag);
        type = canonSetType(ty);
        return;
    }
    // Bare or QUALIFIED (`T=Space:Whole`) — a set may be a namespace member.
    bool reported = false;
    int rid = lookupAliasTemplateEntry(tree, sp.set_name, file_id,
                                       spec_tok, diag, reported);
    if (reported) return;
    if (rid >= 0 && tree.entries[rid].kind == parse::EntryKind::kTypeSet) {
        set_id = rid;
        return;
    }
    widen::TypeRef ty = widen::internOrNone(sp.set_name);
    resolveDeclType(tree, ty, file_id, spec_tok, diag);
    type = canonSetType(ty);
}

void resolveSpecConstraint(parse::Tree& tree, parse::Node& node,
                           diagnostic::Sink& diag) {
    if (!node.spec) return;
    auto ti = tree.templates.find(node.resolved_entry_id);
    if (ti == tree.templates.end()) return;
    resolveOneSpec(tree, *node.spec, node.file_id, node.name_tok,
                   ti->second.spec_set_id, ti->second.spec_type,
                   ti->second.spec_inline, diag);
}

// Every name mentioned anywhere in a subtree (idents, callees, assign targets).
void collectBodyNames(parse::Node const& n, std::set<std::string>& out) {
    if (!n.name.empty()) out.insert(n.name);
    for (auto const& c : n.children) if (c) collectBodyNames(*c, out);
    for (auto const& p : n.params) if (p) collectBodyNames(*p, out);
}

// Capture resolve's transient scope state at the template's body-resolution point —
// the same visibility an ordinary body would have had (all forward refs registered,
// the enclosing frames live). Instantiation re-installs this to re-enter resolution.
void snapshotTemplate(parse::Tree& tree, parse::Node& node,
                      diagnostic::Sink& diag) {
    auto it = tree.templates.find(node.resolved_entry_id);
    if (it == tree.templates.end()) return;   // registration failed (collision)
    AccessFileScope afs(tree, node.file_id);
    parse::TemplateInfo& ti = it->second;
    resolveSpecConstraint(tree, node, diag);
    ti.frame_id_stack = tree.frame_id_stack;
    ti.frame_entries_start_stack = tree.frame_entries_start_stack;
    ti.live_entry_ids = tree.live_entry_ids;
    ti.open_ns_frames = tree.open_ns_frames;
    ti.initialized_locals = tree.initialized_locals;
    ti.assigned_arrays = tree.assigned_arrays;
    ti.current_class_name = tree.current_class_name;   // a METHOD template's body
    ti.current_base_name = tree.current_base_name;     //   resolves as a member's
    ti.access_file = tree.access_file;   // THE VISIBILITY RULE: the template's OWN
                                         //   file decides what its body may name,
                                         //   never the instantiator's
    ti.tmpl_self_stack = tree.tmpl_self_stack;   // a pattern inside a class-template
                                                 //   instantiation keeps its flavor's
                                                 //   bare-name redirect
    ti.snapshot_taken = true;
    // A BLOCK template's body may CAPTURE host locals — but it resolves only at
    // instantiation, after the host's unused-local sweep. Mark every host local
    // the body names as READ now, so a local used only inside the template
    // doesn't trip "set but never used". (Name-based and so conservative: a
    // shadowed or unresolvable name marks nothing that isn't a live local.)
    if (ti.nested) {
        std::set<std::string> used;
        for (auto const& c : node.children) if (c) collectBodyNames(*c, used);
        for (std::string const& nm : used) {
            int id = resolveName(tree, nm);
            if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kLocalVar)
                tree.read_locals.insert(id);
        }
    }
}

// NESTED-FUNCTION SIGNATURE PRE-PASS, per SCOPE. Register each nested function declared
// DIRECTLY in this scope so a call may precede the definition (the canon `call_before`
// shape) and so the function can recurse on itself. Runs for EVERY scoped statement list —
// a function body's top level, a bare block, an if/else arm, a loop body, a switch case —
// exactly like the local-class pre-pass right above it, and for the same reason: the name
// belongs to THIS frame, so it shadows and drops with this scope. (It used to run only over
// a function body's DIRECT children, so a function written inside a block was never
// registered at all: calling it said "Unknown function", and NOT calling it left its body
// unresolved, which crashed classify on an unstamped identifier.)
//
// A nested function inside a BLOCK captures that block's locals. That is sound for the same
// reason a top-level capture is: a capture is the host alloca's ADDRESS, all allocas live in
// the one function frame, and the function can only be CALLED from inside the block where
// its captures are live.
void registerNestedFunctions(parse::Tree& tree,
                             std::vector<std::unique_ptr<parse::Node>>& stmts,
                             diagnostic::Sink& diag) {
    for (auto& ch : stmts) {
        if (!ch || (ch->kind != parse::Kind::kFunctionDef
                    && ch->kind != parse::Kind::kFunctionDecl)) {
            continue;
        }
        // capture_floor >= 0 means we are resolving inside a NESTED function's body (at its
        // top level or in one of its blocks) — a further nesting level.
        if (tree.capture_floor >= 0) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "Nested functions may not contain further nested functions.", {}});
            continue;
        }
        // A block-scope TEMPLATE: register (pattern signature + host list), no body
        // resolution — the deferred-body pass below takes its scope snapshot instead.
        if (!ch->type_params.empty()) {
            registerTemplateFunction(tree, *ch, &stmts, /*nested=*/true,
                                     /*owner=*/-1, diag);
            if (ch->resolved_entry_id >= 0)
                resolveTemplatePatterns(tree, *ch, ch->resolved_entry_id, diag);
            continue;
        }
        std::vector<widen::TypeRef> ptypes;
        int nreq = 0;
        bool seen_default = false;
        for (auto& p : ch->params) {
            if (!p) continue;
            bool has_default = !p->children.empty();
            if (p->return_type == widen::kNoType && !has_default) {
                diagnostic::report(diag, {p->file_id, p->name_tok,
                    "Parameter '" + p->name
                        + "' needs an explicit type or a default value.", {}});
            }
            if (has_default) {
                seen_default = true;
            } else {
                if (seen_default) {
                    diagnostic::report(diag, {p->file_id, p->name_tok,
                        "A required parameter cannot follow an optional "
                        "parameter.", {}});
                }
                nreq++;
            }
            if (p->return_type != widen::kNoType) {
                resolveDeclType(tree, p->return_type, p->file_id, p->tok, diag);
            }
            ptypes.push_back(p->return_type);
        }
        resolveDeclType(tree, ch->return_type, ch->file_id, ch->tok, diag);
        bool is_def = (ch->kind == parse::Kind::kFunctionDef);
        // A nested function may be forward-declared (signature only) and defined later in
        // the same scope — match an existing same-name entry: the signature must agree, and
        // a second definition is a duplicate.
        int existing = parse::findInFrame(tree, parse::currentFrameId(tree), ch->name);
        // A block-scope TEMPLATE sibling coexists (plain-beats-template
        // dispatch); the decl/def merge below pairs PLAIN entries only.
        if (existing >= 0
            && tree.entries[existing].kind == parse::EntryKind::kFunction
            && tree.entries[existing].is_template) {
            existing = -1;
        }
        if (existing >= 0) {
            parse::Entry& prev = tree.entries[existing];
            if (prev.kind != parse::EntryKind::kFunction
                || !widen::sameReturnType(prev.slids_type, ch->return_type)
                || prev.param_types != ptypes) {
                diagnostic::report(diag, {ch->file_id, ch->name_tok,
                    "Duplicate declaration of '" + ch->name + "'.",
                    {{prev.file_id, prev.tok, "first declared here"}}});
                continue;
            }
            if (is_def && prev.defined) {
                diagnostic::report(diag, {ch->file_id, ch->name_tok,
                    "Duplicate definition of '" + ch->name + "'.",
                    {{prev.def_file_id, prev.def_tok, "first defined here"}}});
                continue;
            }
            if (is_def) {
                prev.defined = true;
                prev.def_file_id = ch->file_id;
                prev.def_tok = ch->name_tok;
            }
            ch->resolved_entry_id = existing;
            continue;
        }
        parse::Entry e;
        e.kind = parse::EntryKind::kFunction;
        e.name = ch->name;
        e.slids_type = ch->return_type;
        e.param_types = std::move(ptypes);
        e.param_mutables = paramMutables(*ch);
        e.num_required = nreq;
        e.file_id = ch->file_id;
        e.tok = ch->name_tok;
        e.defined = is_def;
        e.is_external = !is_def && fileIsImported(tree, ch->file_id);
        e.is_foreign = ch->is_foreign;
        if (is_def) {
            e.def_file_id = ch->file_id;
            e.def_tok = ch->name_tok;
        }
        ch->resolved_entry_id = parse::addEntry(tree, std::move(e));
    }
}

// DEFERRED nested-function BODY pass, per SCOPE. Runs AFTER this scope's statements, with
// this scope's frame still OPEN — so a nested function may reference any local of the scope
// it lives in, declared anywhere in it (forward capture). Captures are published on the
// nested entry here, before the host's call-site definite-assignment check reads them.
void resolveNestedFunctionBodies(parse::Tree& tree,
                                 std::vector<std::unique_ptr<parse::Node>>& stmts,
                                 diagnostic::Sink& diag) {
    for (auto& ch : stmts) {
        if (ch && ch->kind == parse::Kind::kFunctionDef) {
            // A TEMPLATE's body stays pristine — capture the scope state its body
            // WOULD have resolved under (this scope's frame open, forward captures
            // included) for classify's on-demand instantiation.
            if (!ch->type_params.empty()) {
                snapshotTemplate(tree, *ch, diag);
                continue;
            }
            resolveFunctionBody(tree, *ch, diag, /*nested=*/true);
        }
    }
}

// Does the type spelling `t` name a type in the current scope? `scope` is the
// statement list being settled: a class / alias / enum defined DIRECTLY in it is not
// registered yet (the local-class pre-pass runs after the settle), so it is matched
// by name. Otherwise resolve the spelling on a copy with the diagnostics discarded.
static bool spellsTypeHere(parse::Tree& tree,
                           std::vector<std::unique_ptr<parse::Node>> const& scope,
                           widen::TypeRef t, std::vector<int> const& seg_toks,
                           int file_id, int tok, diagnostic::Sink& diag) {
    if (t == widen::kNoType) return false;
    using F = widen::Type::Form;
    widen::TypeRef leaf = t;
    for (;;) {
        widen::Type const& ty = widen::get(leaf);
        if (ty.form == F::kConst) { leaf = ty.underlying; continue; }
        if (ty.form == F::kPointer || ty.form == F::kIterator) { leaf = ty.pointee; continue; }
        if (ty.form == F::kArray) { leaf = ty.elem; continue; }
        break;
    }
    if (widen::get(leaf).form == F::kSlid) {
        std::string const& name = widen::get(leaf).name;
        for (auto const& st : scope) {
            if (!st || !st->qualifier.empty() || st->name != name) continue;
            if (st->kind == parse::Kind::kClassDef || st->kind == parse::Kind::kAliasDecl
                || st->kind == parse::Kind::kEnumDecl) return true;
        }
    }
    std::size_t before = diag.records.size();
    widen::TypeRef probe = t;
    std::vector<int> toks = seg_toks;
    resolveDeclType(tree, probe, file_id, tok, diag, &toks);
    bool ok = diag.records.size() == before;
    diag.records.resize(before);
    return ok;
}

// THE DECL-OR-SHORTHAND SETTLE (canon assign/typeconv.sl, convention of convenience
// #2). An ambiguous_decl statement carries both readings of `L T = e;` — children[0]
// the declaration (type L, name T), children[1] the conversion shorthand (lvalue L,
// conv type T; its last child the conversion). They are exclusive once names are
// known: the decl needs L to be a TYPE, the shorthand needs L not to be one. So: L
// names a type -> the decl; else T names a type -> the shorthand; else the decl, whose
// diagnostic stands. Runs at the HEAD of every scope, before any pre-pass
// (relocation, local classes, the const forward pass), so none of them ever sees the
// wrapper — from here on the statement is exactly the long form's shape.
// A decl reading the grammar parsed with a deferred top-level sized dim (`E[3] x = e`,
// misplaced_dim_tok) is still the decl when L names a type — but an invalid one: the
// settle reports "size belongs on the name" there and returns false (the caller stops,
// first-error policy). L not a type -> the shorthand on an indexed lvalue, as before.
static bool settleDeclOrConvShorthand(parse::Tree& tree,
                                      std::vector<std::unique_ptr<parse::Node>>& stmts,
                                      diagnostic::Sink& diag) {
    for (auto& st : stmts) {
        if (!st || !st->ambiguous_decl) continue;
        assert(st->children.size() == 2 && st->children[0] && st->children[1]
               && st->children[0]->kind == parse::Kind::kVarDeclStmt
               && !st->children[1]->children.empty()
               && "ambiguous_decl needs both readings");
        parse::Node const& decl = *st->children[0];
        parse::Node const& conv = *st->children[1]->children.back();
        bool shorthand =
            !spellsTypeHere(tree, stmts, decl.return_type, decl.return_type_seg_toks,
                            decl.file_id, decl.tok, diag)
            && spellsTypeHere(tree, stmts, conv.return_type, conv.return_type_seg_toks,
                              conv.file_id, conv.tok, diag);
        if (!shorthand && decl.misplaced_dim_tok >= 0) {
            diagnostic::report(diag, {decl.file_id,
                decl.misplaced_dim_tok,
                "An array size belongs on the declared name; "
                "write 'T name[N]', not 'T[N] name'.", {}});
            return false;
        }
        std::unique_ptr<parse::Node> keep = std::move(st->children[shorthand ? 1 : 0]);
        st = std::move(keep);
    }
    return true;
}

Completion resolveStmtList(parse::Tree& tree,
                           std::vector<std::unique_ptr<parse::Node>>& stmts,
                           diagnostic::Sink& diag) {
    // Settle every decl-or-shorthand statement first — before any pre-pass below.
    if (!settleDeclOrConvShorthand(tree, stmts, diag)) return Completion::Normal;
    // Local-class pre-pass: register every class defined DIRECTLY in this scope
    // (its entry + members land in the current frame, so they shadow and drop
    // with the scope) before resolving statements — so a use may precede the
    // definition. Every scoped body (function body, bare block, if/else arm,
    // loop body, switch case) resolves its statements through here, so a local
    // class works in any of them. Idempotent: a function body's top-level classes
    // were already registered by resolveFunctionBody (ahead of the nested-fn
    // signature pre-pass), so registerLocalClasses skips an already-registered one.
    // First relocate any external qualified defs (`int C:m(){}`, `C:Ns{}`, `C:R(){}`)
    // into their target — the external re-open form in a function body / nested block
    // — so the pre-pass registers them as members of that class/namespace.
    relocateOutOfLineMembers(tree, stmts, diag, /*runtime_scope=*/true);
    registerLocalClasses(tree, stmts, diag);
    // A REFINEMENT's usurper is registered now, so the scope's retarget map can be
    // built. Pushed around EVERYTHING below — canon: a refinement applies to the
    // entire scope, not just the statements after it, exactly as a class needs no
    // forward declaration.
    pushUsurpScope(tree, stmts);
    struct UsurpPop {
        parse::Tree& t;
        ~UsurpPop() { t.usurp_stack.pop_back(); }
    } usurp_pop{tree};
    // Nested-function SIGNATURES, after the classes (so a nested function may name a
    // scope-local class in its signature) and before any statement — so a call may precede
    // the definition.
    registerNestedFunctions(tree, stmts, diag);
    // A top-level `void;` anywhere in THIS list marks the list's dead tail as
    // intentional: on an abrupt statement the 2A report is suppressed and the
    // tail is resolved like live code (locals declared — so the unused sweep and
    // DA apply to it unchanged) but marked dead_code so desugar drops it (codegen
    // must never emit an instruction after a terminator). Definitions are not
    // executable code: never marked, they stay compiled (a live call above the
    // `return` may target a function defined below it).
    bool void_marked = false;
    for (auto const& st : stmts) {
        if (st && st->kind == parse::Kind::kVoidStmt) { void_marked = true; break; }
    }
    Completion result = Completion::Normal;
    for (std::size_t i = 0; i < stmts.size(); i++) {
        if (!stmts[i]) continue;
        Completion c = resolveStmt(tree, *stmts[i], diag);
        // A dead-tail statement resolves like live code (first-error policy
        // included) but its completion is meaningless — control never reaches it.
        if (stmts[i]->dead_code) {
            if (diagnostic::hasErrors(diag)) return result;
            continue;
        }
        // Stop at the first error (the design's first-error policy): resolving
        // later statements after one failed only spawns cascading follow-on
        // diagnostics (e.g. a bad for-iterable leaves its body-var undeclared).
        // No nested-function bodies are resolved on this path — main short-circuits
        // before classify, so an unresolved body never reaches it.
        if (diagnostic::hasErrors(diag)) return c;
        if (c == Completion::Abrupt) {
            result = Completion::Abrupt;
            if (void_marked) {
                // Suppressed: mark the tail dead (skipping definitions) and keep
                // resolving it via the dead_code arm above.
                for (std::size_t j = i + 1; j < stmts.size(); j++) {
                    if (!stmts[j]) continue;
                    if (stmts[j]->kind == parse::Kind::kFunctionDef
                        || stmts[j]->kind == parse::Kind::kFunctionDecl) continue;
                    stmts[j]->dead_code = true;
                }
                continue;
            }
            // 2A: every statement after an abrupt one is unreachable. Flag the
            // next real statement (if any) once, then stop — dead code declares
            // no locals (so it can't trip the unused sweep) and resolving it
            // would only spawn follow-on diagnostics.
            for (std::size_t j = i + 1; j < stmts.size(); j++) {
                if (!stmts[j]) continue;
                diagnostic::report(diag, {stmts[j]->file_id, stmts[j]->tok,
                    "Unreachable statement.",
                    {{stmts[j]->file_id, stmts[j]->tok,
                      "A 'void;' statement in the block suppresses the error message."}}});
                break;
            }
            break;
        }
    }
    // Nested-function BODIES last, with this scope's frame still open. Runs on the ABRUPT
    // path too: a definition after a `return` is unreachable CODE, but its body must still
    // be resolved or classify meets an unstamped identifier.
    resolveNestedFunctionBodies(tree, stmts, diag);
    return result;
}

// Collect every field reachable BARE in a method of class `cls`: its own fields (depth
// 0) then transitive base fields (depth 1…), a derived field SHADOWING a same-named base
// one (first-seen wins). Skips the internal `_$base` slot. Populates the method's field
// frame with kField entries — replacing the old method_fields name-list + baseFieldDepth
// per-site walk.
void collectMethodFields(parse::Tree& tree, widen::TypeRef cls,
                         std::vector<std::tuple<std::string, widen::TypeRef, int,
                                                int, int>>& out) {
    std::set<std::string> seen;
    int guard = static_cast<int>(tree.classes.size()) + 2;
    for (int depth = 0; cls != widen::kNoType && guard-- > 0; depth++) {
        auto it = tree.classes.find(cls);
        if (it == tree.classes.end()) break;
        parse::ClassInfo const& info = it->second;
        for (std::size_t i = 0; i < info.field_names.size(); i++) {
            std::string const& n = info.field_names[i];
            if (n == "_$base") continue;                 // internal base subobject slot
            if (!seen.insert(n).second) continue;        // a derived field shadows a base's
            widen::TypeRef ty = i < info.field_types.size()
                                    ? info.field_types[i] : widen::kNoType;
            // The field's DECLARATION location, off its stable kParam node — so a
            // diagnostic citing the kField entry points at the field in the class
            // list, not at the method whose frame registered it.
            parse::Node const* p = i < info.field_params.size()
                                       ? info.field_params[i] : nullptr;
            out.emplace_back(n, ty, depth,
                             p ? p->file_id : info.def_file_id,
                             p ? p->name_tok : info.def_tok);
        }
        // A FIELD ALIAS is reachable bare exactly like a field: `r` lowers to
        // `_$recv^.r` and classify expands it. Its type is the peeked path's.
        for (parse::Node const* a : info.alias_params) {
            if (!seen.insert(a->name).second) continue;
            out.emplace_back(a->name, peekMemberType(tree, cls, a->name), depth,
                             a->file_id, a->name_tok);
        }
        cls = parse::baseTypeOf(info);
    }
}

void resolveFunctionBody(parse::Tree& tree, parse::Node& fn,
                         diagnostic::Sink& diag, bool nested,
                         bool signature_resolved) {
    AccessFileScope afs(tree, fn.file_id);   // the visibility rule's use site
    if (!nested) tree.nested_call_checks.clear();   // per top-level function body
    // Signature const-exprs (defaults, dims) — before the body frame is pushed
    // (see resolveSignatureConstExprs; constfold then folds them and classify
    // requires the result to be a literal constant). A LAZY method resolved them
    // when its body was deferred (signature_resolved) — never twice.
    if (!signature_resolved) resolveSignatureConstExprs(tree, fn, diag);
    // ENUM CONTEXT for `return member;` — the declared return enum, if any;
    // restored on exit (a nested body sets its own).
    struct RetCtx {
        parse::Tree& t;
        int saved;
        RetCtx(parse::Tree& tr, int f) : t(tr), saved(tr.ctx_ret_enum) { t.ctx_ret_enum = f; }
        ~RetCtx() { t.ctx_ret_enum = saved; }
    } ret_ctx(tree, enumFrameForType(tree, fn.return_type));
    int saved_floor = tree.capture_floor;
    parse::Node* saved_capture_node = tree.capture_node;
    // A METHOD body resolves inside a transient FIELD FRAME (pushed OUTSIDE the body
    // frame): the class's fields — own + base — are kField entries, so a bare `f`
    // resolves like a local and is SHADOWED by a same-named body local (pushed inside).
    // Detected by the receiver param `_$recv`; a free/nested function has none. This
    // replaces tree.method_fields entirely.
    int field_frame_pushed = 0;
    for (auto& p : fn.params) {
        if (!p || p->name != "_$recv") continue;
        // strip() the pointee too: a template INSTANCE's receiver resolves
        // through the instantiation frame's self-name alias, so it arrives
        // alias-wrapped (`kAlias("Vec", Vec<int>)`), and tree.classes keys on
        // the stripped kSlid.
        widen::TypeRef cls =
            widen::strip(widen::get(widen::strip(p->return_type)).pointee);
        if (cls == widen::kNoType) break;
        parse::pushFrame(tree);
        field_frame_pushed = 1;
        std::vector<std::tuple<std::string, widen::TypeRef, int, int, int>> fields;
        collectMethodFields(tree, cls, fields);
        for (auto& [n, ty, d, ffile, ftok] : fields) {
            parse::Entry fe;
            fe.kind = parse::EntryKind::kField;
            fe.name = n;
            fe.slids_type = ty;
            fe.field_depth = d;
            fe.file_id = ffile;
            fe.tok = ftok;
            parse::addEntry(tree, std::move(fe));
        }
        break;
    }
    parse::pushFrame(tree);
    if (nested) {
        // A kLocalVar resolved below this frame (a host local/param) is a capture.
        tree.capture_floor = parse::currentFrameId(tree);
        tree.capture_node = &fn;
    }
    // Bare `alias Ns;` imports inside this body extend the open-namespace chain;
    // restore it on exit so imports don't leak to sibling functions.
    std::size_t open_ns_at_entry = tree.open_ns_frames.size();
    // Definite-assignment + unused-local state is per-body; clear on entry and
    // restore on exit so one function's locals don't leak into the next.
    std::set<int> saved_initialized = std::move(tree.initialized_locals);
    std::set<int> saved_read = std::move(tree.read_locals);
    std::vector<int> saved_body_locals = std::move(tree.body_locals);
    tree.initialized_locals.clear();
    tree.assigned_arrays.clear();
    tree.read_locals.clear();
    tree.body_locals.clear();
    // Params become LocalVar entries in the body frame. Type spellings were
    // already validated in pass 1. A param arrives initialized (the caller
    // supplied its value), so it is seeded into initialized_locals.
    for (auto& p : fn.params) {
        if (!p) continue;
        int existing = parse::findInFrame(tree, parse::currentFrameId(tree), p->name);
        if (existing >= 0) {
            parse::Entry const& prev = tree.entries[existing];
            diagnostic::report(diag, {p->file_id, p->tok,
                "Duplicate parameter name '" + p->name + "'.",
                {{prev.file_id, prev.tok, "first declared here"}}});
            continue;
        }
        parse::Entry e;
        e.kind = parse::EntryKind::kLocalVar;
        e.name = p->name;
        e.slids_type = p->return_type;
        e.alias_label = p->alias_label;   // alias/enum spelling captured in pass 1
        e.file_id = p->file_id;
        e.tok = p->name_tok;
        e.is_param = true;   // the const-lvalue wall skips param const facets
                             // (the munge's const; enforcement deferred)
        e.param_mutable = p->is_mutable;   // pre-munge sites read the promise here
        p->resolved_entry_id = parse::addEntry(tree, std::move(e));
        tree.initialized_locals.insert(p->resolved_entry_id);
        // An ARRAY param arrives initialized too — seed the monotonic may-set so a
        // read isn't a use-before-init (a direct `int a[3]` / `int a[N]`; the alias
        // form `A3 a` reads as non-array so it uses initialized_locals above).
        if (isArrayType(p->return_type))
            tree.assigned_arrays.insert(p->resolved_entry_id);
    }
    // `self` — the receiver OBJECT in a method / ctor / dtor body. CANONICAL
    // author<->compiler mapping (the transmogrification):
    //     author  self          ==  compiler  _$recv^   (the object)
    //     author  self.field    ==  compiler  _$recv^.field
    //     author  self.method() ==  compiler  _$recv^.method()
    //     author  ^self         ==  compiler  _$recv     (address-of-object = the pointer)
    // `self` is the AUTHOR's view (an object); `_$recv` is the COMPILER's view (a
    // `Class^` reference to that object). `self` is NEVER a pointer, so `self^` is
    // nonsense in both views — internal code names the receiver machinery `_$recv`
    // / `_$recv^`, never "self". Here `self` is registered as an address-aliased
    // LOCAL of the class type whose storage IS `_$recv^`, so the explicit author
    // forms `self`, `self.field`, `self.method()`, and `^self` all flow through the
    // ordinary local-variable machinery; codegen binds its address to `_$recv^` at
    // the prologue. (Implicit bare `field` / `method()` don't use this local — they
    // rewrite to `_$recv^.field` / `_$recv^.method()` directly; see buildRecvDeref.)
    // Registered like a param (NOT in body_locals, so the unused-local sweep
    // ignores it); `self` is a reserved word so it never collides with a user name.
    for (auto& p : fn.params) {
        if (!p || p->name != "_$recv") continue;
        widen::TypeRef recv_ty = tree.entries[p->resolved_entry_id].slids_type;
        parse::Entry se;
        se.kind = parse::EntryKind::kLocalVar;
        se.name = "self";
        se.slids_type = widen::get(widen::strip(recv_ty)).pointee;
        se.file_id = fn.file_id;
        se.tok = fn.name_tok;
        fn.self_entry_id = parse::addEntry(tree, std::move(se));
        tree.initialized_locals.insert(fn.self_entry_id);
        break;
    }
    // Local-class pre-pass for the body's TOP LEVEL. BEFORE the const pre-pass
    // (so a const decl whose type names a body-local class — `const Class c = ...`
    // — resolves) AND before the nested-function pre-pass (so a nested function may
    // name a body-local class in its signature, `void use(LocalClass^ p)`).
    // resolveStmtList's own pre-pass (covering nested blocks) is idempotent — it
    // skips a class already registered here — so these don't double-register.
    // Relocate external qualified defs first (so a `int C:m(){}` beside a body-local
    // `C` registers as C's method before this pre-pass runs).
    // Every decl-or-shorthand statement is settled before any of these pre-passes.
    settleDeclOrConvShorthand(tree, fn.children, diag);
    relocateOutOfLineMembers(tree, fn.children, diag, /*runtime_scope=*/true);
    registerLocalClasses(tree, fn.children, diag);
    // Forward-decl pre-pass for kConst: pre-create entries so const init
    // expressions can reference later-declared consts in the same body.
    // Dup detection is deferred to the main pass below (which emits a single
    // "Duplicate declaration" diagnostic with a multi-source note).
    for (auto& ch : fn.children) {
        if (!ch || ch->kind != parse::Kind::kVarDeclStmt || !ch->is_const) continue;
        if (isQualified(*ch)) continue;  // qualified const is a namespace member
        if (parse::findInFrame(tree, parse::currentFrameId(tree), ch->name) >= 0) {
            continue;  // pre-pass yields to main-pass dup detection
        }
        // A typeless const has no spelling to validate; constfold infers its
        // type from the rhs and stamps slids_type later.
        if (ch->return_type != widen::kNoType) {
            resolveDeclType(tree, ch->return_type, ch->file_id, ch->tok, diag);
        }
        // A const whose type isn't a foldable scalar (array/tuple/class/pointer) is
        // a not-mutable VARIABLE, not a substituted constant: route it to a local
        // (allocated + initialized) with a deep-const-qualified type. const is not
        // yet enforced (Phase 6), so it behaves as an ordinary local for now.
        bool needs_storage = constNeedsStorage(ch->return_type);
        if (needs_storage) ch->return_type = widen::deepConst(ch->return_type);
        parse::Entry e;
        e.kind = needs_storage ? parse::EntryKind::kLocalVar
                               : parse::EntryKind::kConst;
        e.name = ch->name;
        e.slids_type = ch->return_type;
        e.file_id = ch->file_id;
        e.tok = ch->name_tok;
        ch->resolved_entry_id = parse::addEntry(tree, std::move(e));
        if (needs_storage) tree.body_locals.push_back(ch->resolved_entry_id);
    }
    // Local classes AND nested functions (signatures, then bodies) are registered by
    // resolveStmtList's per-SCOPE pre-passes — which run for every scope, including nested
    // blocks / if-arms / loop bodies / switch cases. So a function nested in a BLOCK is
    // registered in that block's frame and its body is resolved with that frame open,
    // exactly as a top-level nested function is with the body frame open.
    resolveStmtList(tree, fn.children, diag);
    if (!nested) {
        // Now every nested function's captures are known: a host-level call must
        // have each captured host variable definitely-assigned at the call.
        for (auto const& chk : tree.nested_call_checks) {
            for (int cap : tree.entries[chk.entry].captures) {
                if (chk.snapshot.count(cap) == 0) {
                    diagnostic::report(diag, {chk.file_id, chk.tok,
                        "Use of uninitialized variable '"
                            + tree.entries[cap].name + "'.", {}});
                }
            }
        }
        tree.nested_call_checks.clear();
    }
    sweepUnusedLocals(tree, diag);   // function-body declarations
    tree.body_locals = std::move(saved_body_locals);
    // A captured host local is used by the nested function — count it as read in
    // the HOST's unused-local sweep (its reads happened in the cleared nested
    // body state).
    for (int c : fn.captures) saved_read.insert(c);
    tree.read_locals = std::move(saved_read);
    tree.initialized_locals = std::move(saved_initialized);
    tree.open_ns_frames.resize(open_ns_at_entry);
    if (nested && fn.resolved_entry_id >= 0) {
        // Publish the captured-entry list on the function entry so call sites
        // (classify) and codegen can pass / receive the captures.
        tree.entries[fn.resolved_entry_id].captures = fn.captures;
    }
    tree.capture_floor = saved_floor;
    tree.capture_node = saved_capture_node;
    parse::popFrame(tree);
    if (field_frame_pushed) parse::popFrame(tree);   // drop the method's field frame
}

void registerClassName(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag,
                       int member_of = -1, bool file_scope_def_id = false,
                       int scope_def_id = -1);
void registerClassBody(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag);
void checkClassByValueAcyclic(parse::Tree& tree, parse::Node& node,
                              diagnostic::Sink& diag);

// The NAME phase for a scope (a namespace or a class — and via run() the program):
// register every member's NAME / entry into `frame`, recursing through nested
// namespaces AND classes. ONE routine replaces registerClassMembers +
// registerNamespaceTree + registerMemberSignature + the cross-registration arms.
// Order: nested TYPE names first (class names via name-only registerClassName +
// recurse, namespace frames via openNamespace + recurse, enums), then member ALIASES
// (target may now name a sibling class), then VALUE members (const, function/method)
// whose entries carry PROVISIONAL signature types — resolveScopeTypes resolves those
// after every name across every scope exists. Each nested class NODE is appended to
// `classes` so the caller can run the global BODY phase (registerClassBody) after ALL
// names, letting a field forward-reference any class regardless of scope.
// Build + register a simple variable entry (const / global) from a var-decl node,
// carrying its provisional type. `owner_ns_frame < 0` (the default) resolves bare;
// a namespace/class member passes its owning frame. Returns the new entry id.
int addVarEntry(parse::Tree& tree, parse::EntryKind kind, parse::Node const& d,
                int owner_ns_frame = -1) {
    parse::Entry e;
    e.kind = kind;
    e.name = d.name;
    e.slids_type = d.return_type;
    e.file_id = d.file_id;
    e.tok = d.name_tok;
    e.owner_ns_frame = owner_ns_frame;
    // A GLOBAL declared in an imported `.slh` is a cross-TU DECLARATION (external),
    // defined in exactly one linked `.sl`; a `.sl` global is a definition. (A const is
    // always local — its value is substituted, so there is nothing to link.)
    if (kind == parse::EntryKind::kGlobalVar) {
        e.is_external = fileIsImported(tree, d.file_id);
        e.defined = !e.is_external;
    }
    return parse::addEntry(tree, std::move(e));
}

// A header-declared global (is_external) MERGES with its definition in this TU — the
// same decl+def merge a namespace function gets. Returns the merged entry id, or -1 if
// `prev` is not a mergeable header-global declaration.
int tryMergeGlobalDecl(parse::Tree& tree, int prev, parse::Node const& d) {
    if (prev < 0 || !d.is_global) return -1;
    parse::Entry& pe = tree.entries[prev];
    if (pe.kind != parse::EntryKind::kGlobalVar || !pe.is_external) return -1;
    if (fileIsImported(tree, d.file_id)) return -1;   // another header decl, not a def
    pe.is_external = false;
    pe.defined = true;
    pe.def_file_id = d.file_id;
    pe.def_tok = d.name_tok;
    return prev;
}

// Register a CLASS TEMPLATE definition: the node is a PATTERN — no ClassInfo, no
// member registration, no type — and its body stays in pristine parse state until
// a use supplies a type-list (resolveTypeRef's kTmplUse arm instantiates on
// demand). The entry is a kClass with is_template set and NO slids_type/ns_frame,
// so nothing downstream can mistake it for a real class. A template owns its name
// in its scope. `owner` >= 0 registers a namespace/class member.
// A CONSUMER may re-open a HEADER template with FIELD ALIASES only: they expand in
// the consumer's own classify, so no flavor symbol changes. Any member (a method, a
// hook, a const ...) or field would grow the flavor in this TU alone — and the
// --instantiate stage defining the flavor never sees it.
bool aliasesOnlyOpening(parse::Node const& n) {
    for (auto const& p : n.params)
        if (p && p->name != "_$vptr") return false;
    for (auto const& m : n.children)
        if (m) return false;
    return true;
}

// A consumer's FILTER may add what stays inside its own TU: field aliases and methods
// with bodies, emitted internal (Entry.tu_local_instance), so the flavor's layout and
// symbols are the same in every TU. Excluded: a bodyless method (nothing would define
// it), a virtual (the template source owns the vtable), the implicitly-invoked members
// (every TU must agree on them), a template method, and any non-method member.
bool consumerFilterOpening(parse::Node const& n) {
    for (auto const& p : n.params)
        if (p && p->name != "_$vptr") return false;
    for (auto const& m : n.children) {
        if (!m) continue;
        if (m->kind != parse::Kind::kFunctionDef || m->is_virtual
            || !m->type_params.empty() || parse::isImplicitMember(m->name))
            return false;
    }
    return true;
}

// A HEADER's filter of ANOTHER module's template may DECLARE methods: non-virtual,
// non-template, not an implicitly-invoked member, and bodyless (the last two hold for
// every header already) — the header's own
// source file defines them (a .sl filter of the same flavor), exported, so every
// importer of the header calls one definition. Layout, vtable and the flavor's own
// symbols stay the template module's. Returns false (after reporting the first
// offending member) when the opening holds anything else; a member of another kind
// (const, alias, enum, class) is left to the caller's generic rejection.
bool headerFilterOpening(parse::Node const& n, diagnostic::Sink& diag, bool& reported) {
    reported = false;
    for (auto const& p : n.params)
        if (p && p->name != "_$vptr") return false;
    for (auto const& m : n.children) {
        if (!m) continue;
        bool fn = m->kind == parse::Kind::kFunctionDef
               || m->kind == parse::Kind::kFunctionDecl;
        if (!fn) return false;
        std::string why;
        if (parse::isImplicitMember(m->name))
            why = "cannot add a constructor, destructor or transfer operator: those "
                  "belong to the template's module.";
        else if (m->is_virtual)
            why = "cannot add a virtual method: the template's module owns its vtable.";
        // (A body — "A header file holds declarations only." — and a template method
        // are rejected for every header before a filter registers.)
        if (why.empty()) continue;
        diagnostic::report(diag, {m->file_id, m->name_tok >= 0 ? m->name_tok : m->tok,
            "A header's re-open of another module's template " + why, {}});
        reported = true;
        return false;
    }
    return true;
}

// AN OPENING FROM OUTSIDE A HEADER CLASS'S MODULE that only adds members — the plain-class
// counterpart of a consumer's / another header's template filter. The class is declared
// in a header; this opening sits in another header, or in a source file that is not that
// header's sibling; it carries no fields, no field aliases, no `...` and no
// constructor/destructor. Such an
// opening never closes an incomplete class (it is not the class's to close): every TU
// sees the class as its header leaves it. Its methods are stamped afterwards
// (stampForeignClassMethods): a source file's are private to its TU, a header's are
// declarations its own source file defines under a module-qualified symbol.
bool foreignMemberOpening(parse::Tree const& tree, parse::Node const& node,
                          parse::ClassInfo const& info, bool has_fields) {
    // (A field-alias opening still completes, as a template's does: it spells `...`.)
    if (has_fields || node.is_incomplete || !node.field_aliases.empty()) return false;
    if (!fileIsImported(tree, info.def_file_id) || node.file_id == info.def_file_id)
        return false;
    if (fileIsTemplateSource(tree, node.file_id)) return false;
    if (!fileIsImported(tree, node.file_id) && fileIsSibling(tree, info.def_file_id))
        return false;
    for (auto const& m : node.children)
        if (m && (m->name == "_$ctor" || m->name == "_$dtor")) return false;
    return true;
}

// Every opening of each plain (non-template) class, keyed by the class entry.
void collectClassOpenings(std::vector<std::unique_ptr<parse::Node>> const& list,
                          std::map<int, std::vector<parse::Node const*>>& out) {
    for (auto const& ch : list) {
        if (!ch) continue;
        if (ch->kind == parse::Kind::kNamespaceDecl) {
            collectClassOpenings(ch->children, out);
        } else if (ch->kind == parse::Kind::kClassDef && ch->type_params.empty()) {
            if (ch->resolved_entry_id >= 0) out[ch->resolved_entry_id].push_back(ch.get());
            collectClassOpenings(ch->children, out);
        }
    }
}

// THE METHODS AN OUTSIDE MODULE ADDS TO A HEADER CLASS (foreignMemberOpening's openings),
// stamped after the TYPES phase, when param_types are known:
//   - ANOTHER HEADER's opening declares methods: each is stamped header_filter (symbol
//     `<name>$in$<module>`), defined by that header's own source file. It may not add
//     fields, a constructor/destructor/transfer operator, a virtual or a template method.
//   - a SOURCE file's method matching such a declaration is its definition — only the
//     declaring header's sibling may supply it.
//   - a SOURCE file's method no header declares, in a file that is not the class
//     header's sibling, is private to this TU (tu_local_instance: `define internal`).
//     A template method is rejected there (ctor/dtor/transfer and virtual have their
//     own per-class rejections).
void stampForeignClassMethods(parse::Tree& tree, parse::Node const& program,
                              diagnostic::Sink& diag) {
    std::map<int, std::vector<parse::Node const*>> openings;
    collectClassOpenings(program.children, openings);
    for (auto const& [cid, list] : openings) {
        parse::Entry const& ce = tree.entries[cid];
        if (ce.kind != parse::EntryKind::kClass || !ce.tmpl_args.empty()) continue;
        auto it = tree.classes.find(widen::strip(ce.slids_type));
        if (it == tree.classes.end()) continue;
        int hf = it->second.def_file_id;
        if (!fileIsImported(tree, hf)) continue;
        struct Decl { int id; parse::Node const* node; };
        std::vector<Decl> foreign_decls;
        std::vector<Decl> own_decls;
        for (parse::Node const* o : list) {
            if (!fileIsImported(tree, o->file_id) || fileIsTemplateSource(tree, o->file_id))
                continue;
            bool foreign = o->file_id != hf;
            if (foreign) {
                for (auto const& p : o->params) {
                    if (!p || p->name == "_$vptr" || p->name == "_$base") continue;
                    diagnostic::report(diag, {p->file_id, p->name_tok,
                        "A header's re-open of another module's class cannot add fields.",
                        {{hf, ce.tok, "class declared here"}}});
                    break;
                }
            }
            for (auto const& m : o->children) {
                if (!m || (m->kind != parse::Kind::kFunctionDecl
                           && m->kind != parse::Kind::kFunctionDef)) continue;
                if (!foreign) {
                    if (m->resolved_entry_id >= 0) own_decls.push_back({m->resolved_entry_id, m.get()});
                    continue;
                }
                std::string why;
                if (parse::isImplicitMember(m->name))
                    why = "cannot add a constructor, destructor or transfer operator: "
                          "those belong to the class's module.";
                else if (m->is_virtual)
                    why = "cannot add a virtual method: the class's module owns its vtable.";
                else if (!m->type_params.empty())
                    why = "cannot add a template method.";
                if (!why.empty()) {
                    diagnostic::report(diag, {m->file_id,
                        m->name_tok >= 0 ? m->name_tok : m->tok,
                        "A header's re-open of another module's class " + why,
                        {{hf, ce.tok, "class declared here"}}});
                    continue;
                }
                if (m->resolved_entry_id < 0) continue;
                parse::Entry& e = tree.entries[m->resolved_entry_id];
                e.header_filter = true;
                e.header_filter_file = o->file_id;
                foreign_decls.push_back({m->resolved_entry_id, m.get()});
            }
        }
        bool own_module_source = fileIsSibling(tree, hf);
        for (parse::Node const* o : list) {
            if (fileIsImported(tree, o->file_id) || fileIsTemplateSource(tree, o->file_id))
                continue;
            for (auto const& m : o->children) {
                if (!m || (m->kind != parse::Kind::kFunctionDecl
                           && m->kind != parse::Kind::kFunctionDef)) continue;
                if (parse::isImplicitMember(m->name)) continue;
                if (!m->type_params.empty()) {
                    bool declared = false;
                    for (Decl const& d : own_decls)
                        if (d.node->name == m->name && !d.node->type_params.empty())
                            declared = true;
                    if (!declared && !own_module_source)
                        diagnostic::report(diag, {m->file_id, m->name_tok,
                            "A source file's re-open of another module's class cannot "
                            "add a template method.",
                            {{hf, ce.tok, "class declared here"}}});
                    continue;
                }
                if (m->resolved_entry_id < 0) continue;
                parse::Entry& e = tree.entries[m->resolved_entry_id];
                auto same = [&](Decl const& d) {
                    parse::Entry const& de = tree.entries[d.id];
                    return d.id != m->resolved_entry_id && de.name == e.name
                        && de.param_types == e.param_types;
                };
                bool in_own = false;
                for (Decl const& d : own_decls) if (same(d)) in_own = true;
                if (in_own) continue;
                Decl const* own = nullptr;
                Decl const* other = nullptr;
                for (Decl const& d : foreign_decls) {
                    if (!same(d)) continue;
                    if (fileIsSibling(tree, d.node->file_id)) { if (!own) own = &d; }
                    else if (!other) other = &d;
                }
                if (own) {
                    e.header_filter = true;
                    e.header_filter_file = own->node->file_id;
                } else if (other) {
                    diagnostic::report(diag, {m->file_id, m->name_tok,
                        "'" + m->name + "' is declared by another header's re-open of "
                        "this class; only that header's source file may define it.",
                        {{other->node->file_id, other->node->name_tok, "declared here"}}});
                } else if (!own_module_source) {
                    e.tu_local_instance = true;
                }
            }
        }
    }
}

// The opening would COMPLETE `def`'s incomplete header template outside its module
// (no trailing `...`): that file is not the template's to close.
void reportForeignCompletion(diagnostic::Sink& diag, parse::Node const& node,
                             parse::Node const& decl) {
    diagnostic::report(diag, {node.file_id, node.name_tok,
        "This opening completes '" + node.name + "', which its module defines; add a "
        "trailing '...' to keep it open.",
        {{decl.file_id, decl.name_tok, "declared here"}}});
}

// Does this class-template opening carry any `T=` constraint?
bool classTemplateConstrained(parse::Node const& n) {
    for (auto const& sp : n.type_param_specs)
        if (sp) return true;
    return false;
}

// A constraint's identity for the duplicate check — the set-name / type-spelling
// form only (an inline set or a pattern compares as unknown, "", and two arms
// that overlap that way meet the ambiguity at selection instead).
std::string classSpecKey(parse::SpecConstraint const* sp) {
    if (!sp) return "*";
    if (sp->kind != parse::SpecConstraint::K::kSetName) return "";
    return sp->type_spelling != widen::kNoType ? widen::spellOrEmpty(sp->type_spelling)
                                               : sp->set_name;
}

// Register `node` as a further ARM of the class-template family headed by `head`:
// its own template entry (under an internal name — a lookup finds only the head)
// and TemplateInfo, listed on the head.
void addClassTemplateArm(parse::Tree& tree, parse::Node& node, int head,
                         std::vector<std::unique_ptr<parse::Node>>* host_list,
                         int owner, diagnostic::Sink& diag) {
    parse::Node const* hdef = tree.templates.at(head).def;
    if (fileIsImported(tree, hdef->file_id) && !fileIsImported(tree, node.file_id)
        && !fileIsTemplateSource(tree, node.file_id)
        && !fileIsSibling(tree, hdef->file_id)) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A template declared in a header is defined by its module's source "
            "file; '" + node.name + "' cannot be re-opened here.",
            {{hdef->file_id, hdef->name_tok, "declared here"}}});
        return;
    }
    // A header template's ARMS are its header's: every TU must see the same family,
    // so the template source re-opens the arms (an exact match joins one) but never
    // adds one of its own.
    if (fileIsImported(tree, hdef->file_id) && !fileIsImported(tree, node.file_id)) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "An arm of class template '" + node.name + "' must be declared in its "
            "header.", {{hdef->file_id, hdef->name_tok, "declared here"}}});
        return;
    }
    std::vector<int> arms = tree.templates.at(head).arms;
    if (arms.empty()) arms.push_back(head);
    for (int a : arms) {
        parse::Node const* ad = tree.templates.at(a).def;
        if (ad->type_params.size() != node.type_params.size()) continue;
        bool same = true;
        for (std::size_t i = 0; i < node.type_params.size() && same; i++) {
            parse::SpecConstraint const* x =
                i < node.type_param_specs.size() ? node.type_param_specs[i].get() : nullptr;
            parse::SpecConstraint const* y =
                i < ad->type_param_specs.size() ? ad->type_param_specs[i].get() : nullptr;
            std::string kx = classSpecKey(x), ky = classSpecKey(y);
            same = !kx.empty() && kx == ky;
        }
        if (same) {
            diagnostic::report(diag, {node.file_id, node.name_tok,
                "Duplicate specialization of class template '" + node.name + "'.",
                {{ad->file_id, ad->name_tok, "first defined here"}}});
            return;
        }
    }
    parse::Entry e;
    e.kind = parse::EntryKind::kClass;
    e.name = node.name + "#" + std::to_string(arms.size());   // never a lookup hit
    e.is_template = true;
    e.defined = true;
    e.file_id = node.file_id;
    e.tok = node.name_tok;
    if (owner >= 0) e.owner_ns_frame = owner;
    int id = parse::addEntry(tree, std::move(e));
    node.resolved_entry_id = id;
    parse::TemplateInfo ti;
    ti.def = &node;
    ti.host_list = host_list;
    ti.cls_open = node.is_incomplete;
    ti.family = head;
    tree.templates[id] = std::move(ti);
    parse::TemplateInfo& h = tree.templates.at(head);
    if (h.arms.empty()) {
        h.arms.push_back(head);
        h.family = head;
    }
    h.arms.push_back(id);
}

// Register a FILTERING re-open on the family head: a constrained, field-less opening
// matching no arm exactly. It adds members (aliases, methods, operators — never
// fields, never a `...`) to the flavors whose arguments it admits, of any arm of its
// arity; instantiateClassTemplate clones it into each.
void addClassTemplateFilter(parse::Tree& tree, parse::Node& node, int head,
                            diagnostic::Sink& diag) {
    parse::Node const* hdef = tree.templates.at(head).def;
    // A LOADED template source's filter of ANOTHER module's template is that source's
    // own TU's business: its aliases are names, its methods are TU-internal
    // (consumerFilterOpening, tu_local_instance) and emitted by that TU. Where the
    // source is merely loaded (the instantiation stage, an `import+`), the strip kept
    // it only for its template list — while dropping the private classes its
    // constraints may name. Not registered: no flavor here admits it, and its
    // constraints are never resolved. A filter of the source's OWN module's template
    // (defined in the source or its paired header) is module content and stays.
    if (fileIsTemplateSource(tree, node.file_id)) {
        int paired = node.file_id < static_cast<int>(tree.file_imported_by.size())
            ? tree.file_imported_by[node.file_id] : -1;
        if (hdef->file_id != node.file_id && hdef->file_id != paired) return;
    }
    // A header template's filters: its header declares them (the members every TU
    // sees), its template source defines their bodies. A CONSUMER's source file may add
    // a filter of field aliases and TU-internal methods; ANOTHER header, field aliases
    // and method DECLARATIONS its own source file defines (headerFilterOpening).
    if (fileIsImported(tree, hdef->file_id)) {
        bool rejected = false;
        if (!fileIsImported(tree, node.file_id)) {
            rejected = !fileIsTemplateSource(tree, node.file_id)
                    && !fileIsSibling(tree, hdef->file_id)
                    && !consumerFilterOpening(node);
        } else if (node.file_id != hdef->file_id
                   && !fileIsTemplateSource(tree, node.file_id)
                   && !aliasesOnlyOpening(node)) {
            bool reported = false;
            if (!headerFilterOpening(node, diag, reported)) {
                if (reported) return;
                rejected = true;
            }
        }
        if (rejected) {
            diagnostic::report(diag, {node.file_id, node.name_tok,
                "A template declared in a header is defined by its module's source "
                "file; '" + node.name + "' cannot be re-opened here.",
                {{hdef->file_id, hdef->name_tok, "declared here"}}});
            return;
        }
    }
    std::vector<int> arms = tree.templates.at(head).arms;
    if (arms.empty()) arms.push_back(head);
    bool arity_seen = false;
    for (int a : arms)
        if (tree.templates.at(a).def->type_params.size() == node.type_params.size())
            arity_seen = true;
    if (!arity_seen) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A re-open's template list must match class template '" + node.name + "'s.",
            {{hdef->file_id, hdef->name_tok, "first declared here"}}});
        return;
    }
    if (node.is_incomplete) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A constrained re-open of '" + node.name + "' cannot carry a trailing "
            "'...': it adds members, not layout.", {}});
        return;
    }
    node.resolved_entry_id = head;
    parse::TemplateInfo::FilterReopen f;
    f.node = &node;
    tree.templates.at(head).filter_reopens.push_back(std::move(f));
}

void registerClassTemplate(parse::Tree& tree, parse::Node& node,
                           std::vector<std::unique_ptr<parse::Node>>* host_list,
                           int owner, diagnostic::Sink& diag) {
    // A CONSTRAINED opening (below): with fields, a SPECIALIZATION ARM; field-less, a
    // constrained RE-OPEN — of the arm whose constraints it matches exactly, else a
    // FILTER over the flavors it admits.
    int constrained_tok = -1;
    for (std::size_t i = 0; i < node.type_param_specs.size(); i++)
        if (node.type_param_specs[i] && constrained_tok < 0)
            constrained_tok = node.type_param_toks[i];
    bool opening_has_fields = false;
    for (auto& p : node.params)
        if (p && p->name != "_$vptr" && p->name != "_$base") {
            opening_has_fields = true;
            break;
        }
    // The deferred forms, rejected up front (they would otherwise ride the
    // clone). Both scans run before the re-open divert below, so they cover
    // EVERY opening, and both fire only for a HEADER-owned template — a
    // TU-local template keeps its nested classes (tmpl_class.sl Kit:Sub) AND
    // its template methods (tmpl_nested.sl): the flavor clone re-registers
    // them per instance through the ordinary member diverts. A header's
    // flavors are declaration-only with bodies built by the instantiation stage,
    // and an inner pattern's instances aren't knowable there — no delivery
    // channel, so both forms stay rejected cross-TU. fileIsImported covers
    // the header's openings AND a loaded template source's re-opens alike.
    for (auto& m : node.children) {
        if (!m) continue;
        if (!fileIsImported(tree, node.file_id)) break;
        if ((m->kind == parse::Kind::kFunctionDef
             || m->kind == parse::Kind::kFunctionDecl)
            && !m->type_params.empty()) {
            diagnostic::report(diag, {m->file_id, m->name_tok,
                "A class template declared in a header may not contain a "
                "template method (not supported yet).", {}});
            return;
        }
        if (m->kind == parse::Kind::kClassDef) {
            diagnostic::report(diag, {m->file_id, m->name_tok,
                "A class template declared in a header may not contain a "
                "nested class (not supported yet).", {}});
            return;
        }
    }
    int prev = owner >= 0
        ? findMemberDeclared(tree, owner, node.name)
        : parse::findInFrame(tree, parse::currentFrameId(tree), node.name);
    if (prev >= 0) {
        // A same-scope same-name CLASS TEMPLATE: this opening is a RE-OPEN.
        // Record it pristine; instantiation clones every opening and the
        // clones re-run the plain-class merge. The `...` state machine runs
        // HERE, at the pattern, so the field rules fire at the declaration
        // whether or not anyone instantiates.
        if (tree.entries[prev].kind == parse::EntryKind::kClass
            && tree.entries[prev].is_template) {
            // THE ARMS. A constrained primary, or a field-bearing one no
            // unconstrained arm of its ARITY claims, is a NEW ARM of the family
            // (a specialization, a catch-all beside specializations, an arity
            // overload). A field-less opening is a RE-OPEN of the catch-all of its
            // arity; a field-bearing one meets that catch-all's `...` rules.
            int head = templateFamily(tree, prev);
            auto hit = tree.templates.find(head);
            if (hit == tree.templates.end()) return;   // registration errored
            std::vector<int> arms = hit->second.arms;
            if (arms.empty()) arms.push_back(head);
            int plain = -1;
            bool arity_seen = false;
            for (int a : arms) {
                parse::Node const* ad = tree.templates.at(a).def;
                if (ad->type_params.size() != node.type_params.size()) continue;
                arity_seen = true;
                if (!classTemplateConstrained(*ad)) plain = a;
            }
            if (constrained_tok >= 0) {
                // The arm whose constraints this opening spells EXACTLY: a re-open of
                // that arm (an incomplete specialization closes this way). Otherwise
                // fields make a new arm and a field-less opening FILTERS.
                int exact = -1;
                for (int a : arms) {
                    parse::Node const* ad = tree.templates.at(a).def;
                    if (ad->type_params.size() != node.type_params.size()) continue;
                    bool same = true;
                    for (std::size_t i = 0; i < node.type_params.size() && same; i++) {
                        std::string kx = classSpecKey(i < node.type_param_specs.size()
                            ? node.type_param_specs[i].get() : nullptr);
                        std::string ky = classSpecKey(i < ad->type_param_specs.size()
                            ? ad->type_param_specs[i].get() : nullptr);
                        same = !kx.empty() && kx == ky;
                    }
                    if (same) exact = a;
                }
                if (exact < 0 || (opening_has_fields && !tree.templates.at(exact).cls_open)) {
                    if (opening_has_fields)
                        addClassTemplateArm(tree, node, head, host_list, owner, diag);
                    else
                        addClassTemplateFilter(tree, node, head, diag);
                    return;
                }
                prev = exact;
            } else if (opening_has_fields && plain < 0) {
                addClassTemplateArm(tree, node, head, host_list, owner, diag);
                return;
            }
            if (constrained_tok < 0 && plain < 0 && arity_seen) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "Class template '" + node.name + "' has no unconstrained arm "
                    "taking " + std::to_string(node.type_params.size())
                    + " parameter(s) to re-open.",
                    {{hit->second.def->file_id, hit->second.def->name_tok,
                      "first declared here"}}});
                return;
            }
            if (constrained_tok < 0 && plain >= 0) prev = plain;   // its arity's catch-all
            auto it = tree.templates.find(prev);
            if (it == tree.templates.end()) return;   // registration errored
            parse::TemplateInfo& ti = it->second;
            // A HEADER template's openings belong to its module: further
            // header openings and the loaded/compiling source's. A CONSUMER
            // re-open would grow the flavors in THIS TU only — silently
            // diverging from every other TU's (and from the aggregated
            // definitions).
            bool consumer_aliases = false;
            if (fileIsImported(tree, ti.def->file_id)
                && !fileIsImported(tree, node.file_id)
                && !fileIsTemplateSource(tree, node.file_id)
                && !fileIsSibling(tree, ti.def->file_id)) {
                // ...except with FIELD ALIASES only. Such an opening follows the
                // HEADER's completeness, never the TU's view of it (a TU that side-
                // loads the template source has seen the completion; one that does
                // not has not): `...` exactly when the header declares the template
                // incomplete, and it changes nothing.
                if (!aliasesOnlyOpening(node)) {
                    diagnostic::report(diag, {node.file_id, node.name_tok,
                        "A template declared in a header is defined by its "
                        "module's source file; '" + node.name
                        + "' cannot be re-opened here.",
                        {{ti.def->file_id, ti.def->name_tok, "declared here"}}});
                    return;
                }
                if (ti.def->is_incomplete && !node.is_incomplete) {
                    reportForeignCompletion(diag, node, *ti.def);
                    return;
                }
                if (!ti.def->is_incomplete && node.is_incomplete) {
                    diagnostic::report(diag, {node.file_id, node.name_tok,
                        "Class template '" + node.name + "' is already complete; it "
                        "cannot be re-opened as incomplete.",
                        {{ti.def->file_id, ti.def->name_tok, "first defined here"}}});
                    return;
                }
                consumer_aliases = true;
            }
            if (node.type_params.size() != ti.def->type_params.size()) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "A re-open's template list must match class template '"
                    + node.name + "'s.",
                    {{ti.def->file_id, ti.def->name_tok, "first declared here"}}});
                return;
            }
            // The re-open may spell the list under ITS OWN NAMES — binding is
            // BY POSITION (the out-of-line member rule's twin): re-spell the
            // opening to the primary's names, then it merges as before.
            if (node.type_params != ti.def->type_params) {
                std::map<std::string, std::string> m;
                for (std::size_t i = 0; i < node.type_params.size(); i++)
                    if (node.type_params[i] != ti.def->type_params[i])
                        m[node.type_params[i]] = ti.def->type_params[i];
                // Not renameTypeParams(node): the node's OWN type_params are
                // the map's keys, which its shadow rule would erase.
                node.text = renameIdentsInSpelling(node.text, m);
                for (auto& c : node.children) if (c) renameTypeParams(*c, m);
                for (auto& p : node.params) if (p) renameTypeParams(*p, m);
                node.type_params = ti.def->type_params;
            }
            bool has_fields = false;
            for (auto& p : node.params)
                if (p && p->name != "_$vptr" && p->name != "_$base") {
                    has_fields = true;
                    break;
                }
            if (consumer_aliases) {
                // completeness is the header's (above)
            } else if (ti.cls_open) {
                ti.cls_open = node.is_incomplete;   // no trailing `...` -> closed
            } else if (has_fields) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "Duplicate definition of class template '" + node.name
                    + "'; a re-open cannot add fields (use '" + node.name
                    + "<...>()' to add members).",
                    {{ti.def->file_id, ti.def->name_tok, "first defined here"}}});
                return;
            } else if (node.is_incomplete) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "Class template '" + node.name + "' is already complete; it "
                    "cannot be re-opened as incomplete.",
                    {{ti.def->file_id, ti.def->name_tok, "first defined here"}}});
                return;
            }
            node.resolved_entry_id = prev;
            ti.reopens.push_back(&node);
            return;
        }
        parse::Entry const& pe = tree.entries[prev];
        reportNameCollision(diag, "Duplicate declaration of '" + node.name + "'.",
                            pe.file_id, pe.tok, node.file_id, node.name_tok);
        return;
    }
    if (constrained_tok >= 0 && !opening_has_fields) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            "A constrained re-open needs the class template '" + node.name
            + "' declared before it.", {}});
        return;
    }
    parse::Entry e;
    e.kind = parse::EntryKind::kClass;
    e.name = node.name;
    e.is_template = true;
    e.defined = true;
    e.file_id = node.file_id;
    e.tok = node.name_tok;
    if (owner >= 0) e.owner_ns_frame = owner;
    node.resolved_entry_id = parse::addEntry(tree, std::move(e));

    parse::TemplateInfo ti;
    ti.def = &node;
    ti.host_list = host_list;
    ti.cls_open = node.is_incomplete;   // trailing `...` — re-opens may append
    tree.templates[node.resolved_entry_id] = std::move(ti);

    // A NESTED (hoisted) template registers NO file-scope sub-pattern: every
    // nested member is PER FLAVOR. The flavor clone re-registers each nested
    // class/alias template per instance through the ordinary member diverts,
    // where the flavor's own list is bound — so a nested pattern's body uses
    // the outer parameters through the qualifier's binding, and its instances
    // are distinct types per outer flavor. A pattern qualifier with no list
    // is an error (resolveNamespaceSegments); the members with no dependency
    // on the list are reachable through the LISTLESS flavor (`TClass<>`).
}

void registerScopeNames(parse::Tree& tree, parse::Node& node, int frame,
                        std::vector<parse::Node*>& classes,
                        diagnostic::Sink& diag) {
    // External qualified defs among this scope's members (`int Sib:m(){}`, `Sib:Ns{}`,
    // `Sib:R(){}` targeting a sibling class/namespace declared here) relocate into
    // their target BEFORE we register anything — the external re-open form in a
    // namespace / class body.
    relocateOutOfLineMembers(tree, node.children, diag);
    auto isDup = [&](parse::Node& m) {
        int prev = findMemberDeclared(tree, frame, m.name);
        if (prev >= 0) {
            parse::Entry const& pe = tree.entries[prev];
            diagnostic::report(diag, {m.file_id, m.name_tok,
                "Duplicate declaration of '" + m.name + "'.",
                {{pe.file_id, pe.tok, "first declared here"}}});
            return true;
        }
        return false;
    };
    // The frame is OPEN so a member alias target / nested-class field name resolves
    // bare via the scope frame stack.
    tree.open_ns_frames.push_back(frame);
    // Type names first: nested classes (name-only, collected for the body phase),
    // nested namespace frames, enums. (This loop visits every child, so the assert
    // guards the whole member set — NO silent default — for all three sub-passes.)
    for (auto& m : node.children) {
        if (!m) continue;
        assert(isScopeMember(*m) && "unexpected scope-member kind in NAME phase");
        if (m->kind == parse::Kind::kClassDef) {
            // A member CLASS TEMPLATE: register the pattern (no members, no
            // ClassInfo — the body stays pristine); uses instantiate it.
            if (!m->type_params.empty()) {
                registerClassTemplate(tree, *m, &node.children, frame, diag);
                continue;
            }
            registerClassName(tree, *m, diag, frame);
            if (!m->is_reopen) classes.push_back(m.get());   // a re-open owns no body
            if (m->resolved_entry_id >= 0)
                registerScopeNames(tree, *m,
                    tree.entries[m->resolved_entry_id].ns_frame_id, classes, diag);
        } else if (m->kind == parse::Kind::kNamespaceDecl) {
            int ns = openNamespace(tree, m->name, m->name_tok, m->file_id, frame, diag);
            if (ns < 0) continue;
            m->resolved_entry_id = ns;
            registerScopeNames(tree, *m, ns, classes, diag);
        } else if (m->kind == parse::Kind::kEnumDecl) {
            // A qualified enum was moved into a local class, or (remote namespace)
            // registered in place by relocation — already done; skip.
            if (isQualified(*m)) continue;
            registerEnum(tree, *m, frame, diag);
        }
    }
    // Member aliases — entry with a PROVISIONAL target (resolveScopeTypes resolves
    // the target after all names exist, so an alias may name any class). A qualified
    // external alias was moved into a local class, or (remote namespace) registered in
    // place by relocation — only local aliases (and bare imports) remain here.
    for (auto& m : node.children) {
        if (!m || m->kind != parse::Kind::kAliasDecl) continue;
        if (isQualified(*m) && m->return_type != widen::kNoType) continue;
        // A FUNCTION alias merges into the overload set later — no kAlias entry (which
        // would collide with a same-name function), just a deferred duplication request.
        if (isFuncAlias(tree, *m)) { recordFuncAlias(tree, *m, frame); continue; }
        if (isDup(*m)) continue;
        // A TYPE SET member (`alias Whole = <int|int64>;`): its entry now, its terms in
        // the TYPES phase (they may name any class) — the file-scope split.
        if (m->type_set) {
            parse::Entry e;
            e.kind = parse::EntryKind::kTypeSet;
            e.name = m->name;
            e.file_id = m->file_id;
            e.tok = m->name_tok;
            e.owner_ns_frame = frame;
            m->resolved_entry_id = parse::addEntry(tree, std::move(e));
            continue;
        }
        parse::Entry e;
        e.kind = parse::EntryKind::kAlias;
        e.name = m->name;
        e.slids_type = m->return_type;   // provisional
        e.file_id = m->file_id;
        e.tok = m->name_tok;
        e.owner_ns_frame = frame;
        m->resolved_entry_id = parse::addEntry(tree, std::move(e));
        if (!m->type_params.empty()) registerAliasTemplate(tree, *m);
    }
    // Value members — const + function/method. Entries carry PROVISIONAL signature
    // types (resolveScopeTypes resolves them); a method's param_types includes the
    // implicit `_$recv` at [0]. ctor/dtor (`_$ctor`/`_$dtor`) are hooks, not entries.
    for (auto& m : node.children) {
        if (!m) continue;
        if (m->kind == parse::Kind::kVarDeclStmt && (m->is_const || m->is_global)) {
            if (isQualified(*m)) continue;   // remote-namespace member, done by relocation
            int merged = tryMergeGlobalDecl(tree, findMemberDeclared(tree, frame, m->name), *m);
            if (merged >= 0) { m->resolved_entry_id = merged; continue; }
            if (isDup(*m)) continue;
            parse::EntryKind kind = m->is_global ? parse::EntryKind::kGlobalVar
                                                 : parse::EntryKind::kConst;
            m->resolved_entry_id = addVarEntry(tree, kind, *m, frame);
        } else if (m->kind == parse::Kind::kFunctionDef
                || m->kind == parse::Kind::kFunctionDecl) {
            if (m->name == "_$ctor" || m->name == "_$dtor") continue;
            // A MEMBER template — namespace function or class METHOD (the parse
            // spliced `_$recv` into a method's params like any method): register
            // with this frame as owner; patterns resolve in the TYPES phase, the
            // scope-bodies pass takes the snapshot.
            if (!m->type_params.empty()) {
                registerTemplateFunction(tree, *m, &node.children,
                                         /*nested=*/false, frame, diag);
                continue;
            }
            // A plain member beside a same-name TEMPLATE member is legal:
            // plain-beats-template dispatch (the plain set is tried first,
            // the template is the fallback) — `op+=(int)` + `op+=<T>(T)`.
            // A same-name function — CLASS METHOD or NAMESPACE function — is an
            // OVERLOAD: register it as a separate entry (classify picks among them by
            // signature). A same-name NON-function member (a const / alias / enum /
            // nested class — a field is a slot, not a frame member) is a true
            // duplicate. Parameter types are provisional here, so a NAMESPACE
            // function's same-signature pair (a decl + its def — routine, since a
            // header declares `void Space:goodbye_world();` and its source defines
            // it) merges in the TYPES phase (mergeNamespaceFunction), the file-scope
            // rule. (A CLASS frame keeps separate entries for the pair — desugar's
            // methodSymbol counts distinct SIGNATURES so it does not read as two.)
            int prev = findMemberDeclared(tree, frame, m->name);
            if (prev >= 0 && tree.entries[prev].kind != parse::EntryKind::kFunction) {
                parse::Entry const& pe = tree.entries[prev];
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "Duplicate declaration of '" + m->name + "'.",
                    {{pe.file_id, pe.tok, "first declared here"}}});
                continue;
            }
            std::vector<widen::TypeRef> ptypes;
            // num_required from this first spelling, as file scope does: resolve's
            // call arity check runs before classify's signature pre-pass finalizes it.
            int nreq = 0;
            bool seen_default = false;
            for (auto& p : m->params) {
                if (!p) continue;
                ptypes.push_back(p->return_type);   // provisional
                if (!p->children.empty()) seen_default = true;
                else if (!seen_default) nreq++;
            }
            parse::Entry e;
            e.kind = parse::EntryKind::kFunction;
            e.name = m->name;
            e.slids_type = m->return_type;   // provisional
            e.param_types = std::move(ptypes);
            e.num_required = nreq;
            e.param_mutables = paramMutables(*m);
            e.file_id = m->file_id;
            e.tok = m->name_tok;
            e.defined = (m->kind == parse::Kind::kFunctionDef);
            // A DELETED method has no definition anywhere, so it is never external.
            e.is_deleted = m->is_deleted;
            if (e.is_deleted && parse::isImplicitMember(e.name))
                tree.any_deleted_transfer = true;
            e.is_external = !e.defined && !e.is_deleted
                         && fileIsImported(tree, m->file_id);
            e.is_virtual = m->is_virtual;
            e.is_pure = m->is_pure;
            e.is_foreign = m->is_foreign;
            e.is_const_method = m->const_method;
            if (e.defined) { e.def_file_id = m->file_id; e.def_tok = m->name_tok; }
            e.owner_ns_frame = frame;
            m->resolved_entry_id = parse::addEntry(tree, std::move(e));
        }
    }
    tree.open_ns_frames.pop_back();
}

bool fieldContributesNeed(parse::Tree const& tree, widen::TypeRef ft, bool ctor);

// Class registration is TWO-PHASE so a class field may forward-reference a
// sibling class defined later: registerClassName makes every class NAME a known
// type (a kClass entry + a SLOTLESS interned handle + a placeholder ClassInfo),
// then registerClassBody resolves field types (now all sibling names validate)
// and attaches the slots. The kSlid HANDLE is stable across slotless->slotful —
// structKey is "S"+name(+"#def_id"), slots are not in the key — so a field that
// referenced the forward class shares the very handle that later gains its layout.

// Phase 1: register the class NAME. A LOCAL class disambiguates by its defining
// FRAME id (the kSlid's def_id), NOT a mangled name — the name stays bare
// everywhere. A duplicate is a same-named class already declared in THIS frame.
// `member_of >= 0`: a HOISTED class — a namespace-member of that host class frame
// (owner_ns_frame = member_of, def_id = member_of so `Host:Inner` is distinct,
// dup-checked among the host's members); reached only via `Host:Inner`, not bare.
// The stable SCOPE PATH of a member frame for a class's symbol (widen classSymbol):
// the namespace / class names from file scope down to `frame`, `.`-joined
// (`slids`, `slids.Outer`). A host class that already has a path contributes it
// whole. "" when the chain leaves file scope — a namespace opened in a function
// body, or a host that is itself a local class — whose class stays TU-local and
// keeps its `.<frame>` suffix.
std::string memberSymbolPath(parse::Tree const& tree, int frame) {
    std::vector<std::string> segs;
    int guard = static_cast<int>(tree.entries.size()) + 2;
    while (guard-- > 0) {
        int found = -1;
        for (std::size_t i = 0; i < tree.entries.size(); i++) {
            parse::Entry const& q = tree.entries[i];
            if (q.ns_frame_id == frame
                && (q.kind == parse::EntryKind::kNamespace
                    || q.kind == parse::EntryKind::kClass)) {
                found = static_cast<int>(i);
                break;
            }
        }
        if (found < 0) return "";
        parse::Entry const& e = tree.entries[found];
        if (e.kind == parse::EntryKind::kClass) {
            widen::Type const& ct = widen::get(widen::strip(e.slids_type));
            if (!ct.symbol_path.empty()) { segs.push_back(ct.symbol_path); break; }
            if (ct.def_id >= 0) return "";   // a local host: TU-local
        }
        segs.push_back(e.name);
        if (e.owner_ns_frame < 0) {
            if (e.parent_frame_id != kGlobalFrame) return "";   // opened in a body
            break;
        }
        frame = e.owner_ns_frame;
    }
    std::string out;
    for (auto it = segs.rbegin(); it != segs.rend(); ++it)
        out += (out.empty() ? "" : ".") + *it;
    return out;
}

void registerClassName(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag,
                       int member_of, bool file_scope_def_id, int scope_def_id) {
    int decl_frame = parse::currentFrameId(tree);
    // file_scope_def_id: a cross-TU template INSTANCE registers in a transient
    // frame, not there: its def_id is scope_def_id — -1 for a file-scope template,
    // else its template's OWNER frame, so same-named templates in two namespaces
    // (`la:Twin<int>`, `lb:Twin<int>`) are two types. Its SYMBOL stays stable across
    // TUs through the scope path the caller sets (Type::symbol_path), as a member
    // class's does.
    int def_id = file_scope_def_id ? scope_def_id
               : member_of >= 0 ? member_of
               : (decl_frame == kGlobalFrame) ? -1 : decl_frame;
    // A REFINEMENT's usurper is spelled `$Class` (a distinct type) but ENTERS the
    // frame under the class it refines, so every later use of that name in the scope
    // finds it first — the name usurpation canon calls an illusion.
    std::string const& entry_name = node.is_usurper ? node.text : node.name;
    int prev_id = member_of >= 0
        ? findMemberDeclared(tree, member_of, entry_name)
        : parse::findInFrame(tree, decl_frame, entry_name);
    if (prev_id >= 0) {
        parse::Entry const& prev = tree.entries[prev_id];
        // A same-name CLASS already declared in this frame is a RE-OPEN: the new
        // opening merges its members into the existing class frame. It may add NO
        // fields (the layout is the primary's) — a field-bearing re-open is an
        // error. Point this node at the primary's entry so the caller's member
        // recursion registers into the shared frame; the class BODY passes
        // (registerClassBody / cycle / needs) skip a reopen node.
        if (prev.kind == parse::EntryKind::kClass) {
            // A class TEMPLATE owns its name: a LISTLESS opening is no re-open
            // (every opening spells the template list — the divert above takes
            // those), and a plain class cannot share the name.
            if (prev.is_template) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "A class template owns its name; a re-open of '" + node.name
                    + "' must repeat its template list.",
                    {{prev.file_id, prev.tok, "template declared here"}}});
                return;
            }
            // The synthetic `_$vptr` / `_$base` are not user fields — a re-open whose
            // segment has a `virtual` member picks up a spurious `_$vptr` from the parser
            // (it does not know yet this is a re-open); ignore it.
            parse::ClassInfo& info = tree.classes.at(widen::strip(prev.slids_type));
            bool has_fields = false;
            for (auto& p : node.params)
                if (p && p->name != "_$vptr" && p->name != "_$base") { has_fields = true; break; }
            // The re-open rule is stateful on the class's OPEN (incomplete) flag:
            //   open   + fields  -> APPEND to the layout (still growing)
            //   open   + none    -> just merge body members
            //   closed + fields  -> error: a complete class adds no fields
            //   closed + `...`   -> error: a complete class cannot re-open incomplete
            // Either way the re-open closes (or keeps) the class per its own `...`.
            if (node.completeness_neutral) {
                // a consumer's alias opening of a header template's flavor: aliases only
            } else if (info.is_open && foreignMemberOpening(tree, node, info, has_fields)) {
                // another module's opening that only adds members: it neither appends
                // nor closes (stampForeignClassMethods decides its methods' linkage)
            } else if (info.is_open) {
                // Point at the appended fields; leave them OWNED by this re-open node so
                // the body phase resolves their default exprs (resolveClassMemberBodies
                // walks node.params with the class frame open). registerClassBody interns
                // them onto the primary's layout.
                if (has_fields)
                    for (auto& p : node.params)
                        if (p && p->name != "_$vptr" && p->name != "_$base")
                            info.pending_fields.push_back(p.get());
                info.is_open = node.is_incomplete;   // no trailing `...` -> now closed
                if (!node.is_incomplete) info.closer = &node;
            } else if (has_fields) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "Duplicate definition of class '" + node.name + "'; a re-open "
                    "cannot add fields (use '" + node.name + "()' to add members).",
                    {{prev.file_id, prev.tok, "first defined here"}}});
                return;
            } else if (node.is_incomplete) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "Class '" + node.name + "' is already complete; it cannot be "
                    "re-opened as incomplete.",
                    {{prev.file_id, prev.tok, "first defined here"}}});
                return;
            }
            // A re-open's implicitly-invoked members are the PRIMARY's lifecycle: point at
            // them so registerClassBody's per-class scans see every opening (they stay
            // owned by this node, so the body phase resolves them here). Without this the
            // primary reads has_ctor=false and the hook is never called.
            for (auto& m : node.children)
                if (m && parse::isImplicitMember(m->name))
                    info.pending_hooks.push_back(m.get());
            // A re-open's FIELD ALIASES are legal open or closed (no storage, no
            // slot): they join the class's set in registerClassBody.
            for (auto& a : node.field_aliases)
                if (a) info.pending_aliases.push_back(a.get());
            // The layout is the primary's regardless (a re-open node skips the class
            // BODY passes); any appended fields flow to the primary via pending_fields.
            node.is_reopen = true;
            node.resolved_entry_id = prev_id;
            node.return_type = prev.slids_type;
            return;
        }
        // A same-name NON-class entry (alias/enum/namespace/const/function) collides.
        reportNameCollision(diag, "Duplicate declaration of '" + node.name + "'.",
                            prev.file_id, prev.tok, node.file_id, node.name_tok);
        return;
    }
    // Slotless handle now; registerClassBody re-interns with the field slots (same
    // handle). The name becomes a KNOWN type immediately (placeholder ClassInfo).
    widen::TypeRef type = widen::internSlid(node.name, {}, def_id);
    // A member class registered at FILE scope (not in a function body, where even a
    // re-opened file-scope namespace holds a run-time-scoped class) is named by its
    // scope path in symbols — the same in every TU (classSymbol).
    if (member_of >= 0 && def_id >= 0 && decl_frame == kGlobalFrame) {
        std::string path = memberSymbolPath(tree, member_of);
        if (!path.empty()) widen::setSlidSymbolPath(type, path + "." + node.name);
    }
    node.return_type = type;
    int cls_frame = parse::allocFrameId(tree);
    parse::Entry e;
    e.kind = parse::EntryKind::kClass;
    e.name = entry_name;
    e.ns_frame_id = cls_frame;
    e.slids_type = type;
    e.owner_ns_frame = member_of;   // -1 lexical, else a member of the host frame
    e.file_id = node.file_id;
    e.tok = node.name_tok;
    node.resolved_entry_id = parse::addEntry(tree, std::move(e));
    // Emplace the placeholder ClassInfo BEFORE registering members, so a method
    // whose signature names its OWN class (`Self^ m(Self^)`) sees a KNOWN type
    // (requireKnownType -> leafIsKnownClass checks tree.classes). The slots are
    // still filled in Phase 2 (registerClassBody); only type-known-ness matters here.
    parse::ClassInfo info;
    info.name = node.name;           // bare; def_id carries the scope distinction
    info.def_file_id = node.file_id;
    info.def_tok = node.name_tok;
    info.base_spelling = node.text;      // every opening opens THIS base chain
    info.type = type;
    info.is_open = node.is_incomplete;   // an INCOMPLETE primary accepts appended fields
    info.declared_incomplete = node.is_incomplete;   // persistent (see ClassInfo)
    tree.classes.emplace(type, std::move(info));   // placeholder; fields filled in Phase 2
    // NAME-only: the class's members are registered by the caller (registerScopeNames
    // recurses into this class's frame), so all class NAMES across all scopes register
    // before any field BODY resolves (the global two-phase, cross-scope forward refs).
    (void)cls_frame;
}

// Resolve the field types (every class name is known now, so a forward field
// reference validates) and attach the slots to the class's handle; set the direct
// ctor/dtor needs. The CALLER (resolveScopeTypes) has already pushed this class's
// frame AND its enclosing chain (the TYPES recursion), so a field may name a hoisted
// member / enclosing sibling bare — this routine touches no frames.
void registerClassBody(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag) {
    if (node.resolved_entry_id < 0) return;        // a duplicate (Phase 1 skipped it)
    if (node.is_reopen) return;                    // a re-open adds no fields; the
                                                   // primary owns the layout + lifecycle
    widen::TypeRef type = node.return_type;
    parse::ClassInfo& info = tree.classes.at(widen::strip(type));
    int def_id = widen::get(widen::strip(type)).def_id;
    std::vector<std::pair<int, int>> field_locs;   // first-seen loc per field name
    // One field-slot funnel for the primary's own fields AND the fields appended by
    // open re-opens of an INCOMPLETE class (info.pending_fields) — so the layout is
    // interned in exactly one place regardless of how many re-opens grew it.
    auto addField = [&](parse::Node* p) {
        if (!p) return;
        int dup = info.fieldIndex(p->name);
        if (dup >= 0) {
            diagnostic::report(diag, {p->file_id, p->name_tok,
                "Duplicate field '" + p->name + "' in class '" + node.name + "'.",
                {{field_locs[dup].first, field_locs[dup].second,
                  "first declared here"}}});
            return;
        }
        if (p->return_type == widen::kNoType) {
            // A typeless field with a DEFAULT infers its type from that default — but
            // the field is a kSlid LAYOUT slot and the default isn't folded yet, so
            // DEFER: register a kNoType slot now; classify's classifyClassSignature
            // folds the default, infers the type, and re-interns the handle (same
            // name+def_id key). With NO default there is nothing to infer from.
            if (p->children.empty() || !p->children[0]) {
                diagnostic::report(diag, {p->file_id, p->name_tok,
                    "Field '" + p->name + "' needs an explicit type.", {}});
                return;
            }
        } else if (!(node.is_usurper && p->name == "_$base")) {
            // A usurper's base slot already holds the refined class's HANDLE; the
            // spelling would resolve back to the usurper (it owns the name here).
            resolveDeclType(tree, p->return_type, p->file_id, p->tok, diag);
        }
        info.field_names.push_back(p->name);
        info.field_types.push_back(p->return_type);   // kNoType -> inferred in classify
        info.field_params.push_back(p);   // stable; default read live later
        field_locs.push_back({p->file_id, p->name_tok});
    };
    for (auto& p : node.params) addField(p.get());
    for (parse::Node* p : info.pending_fields) addField(p);
    // FIELD ALIASES, over every opening. A pseudonym shares the class's member
    // namespace: a field, another alias, or any member (method, nested type, const)
    // of the same name is a duplicate. The path is checked in classify, once the
    // field types are final (validateFieldAliases).
    {
        int cls_frame = tree.entries[node.resolved_entry_id].ns_frame_id;
        auto addAlias = [&](parse::Node* a) {
            if (!a) return;
            int fdup = info.fieldIndex(a->name);
            int adup = info.aliasIndex(a->name);
            int mdup = (fdup < 0 && adup < 0 && cls_frame >= 0)
                ? findMemberDeclared(tree, cls_frame, a->name) : -1;
            if (fdup >= 0 || adup >= 0 || mdup >= 0) {
                int nf = fdup >= 0 ? field_locs[fdup].first
                       : adup >= 0 ? info.alias_params[adup]->file_id
                       : tree.entries[mdup].file_id;
                int nt = fdup >= 0 ? field_locs[fdup].second
                       : adup >= 0 ? info.alias_params[adup]->name_tok
                       : tree.entries[mdup].tok;
                diagnostic::report(diag, {a->file_id, a->name_tok,
                    "Duplicate member '" + a->name + "' in class '" + node.name + "'.",
                    {{nf, nt, "first declared here"}}});
                return;
            }
            info.alias_params.push_back(a);
        };
        for (auto& a : node.field_aliases) addAlias(a.get());
        for (parse::Node* a : info.pending_aliases) addAlias(a);
        info.pending_aliases.clear();
    }
    // Constructor / destructor presence (parsed as `_$ctor`/`_$dtor` members), over
    // EVERY opening: the primary's own members plus the hooks re-opens contributed
    // (info.pending_hooks). The DECLARATION `_();` and the DEFINITION `_(){}` may sit
    // in different openings — the author reads them as one class definition — so both
    // the presence answer and the obligation a declaration creates are per CLASS, and
    // this is the only place that sees the whole class.
    // WHERE THE CLASS IS DECLARED, and WHAT THIS TU'S OPENINGS DO, decide how this TU
    // emits its symbols — set below, after the hook scan (THE OWNING FILE).
    bool header_class = fileIsImported(tree, node.file_id);
    // This TU CLOSES an incomplete header class: the closing re-open is in a source here.
    bool closed_here = header_class && info.declared_incomplete && info.closer
        && !fileIsImported(tree, info.closer->file_id);
    // OPAQUE cross-TU: a HEADER class declared incomplete (a `...`) has private fields an
    // importer cannot see — its size is a runtime function, not a folded constant. True in
    // the completer too (it must export the size for importers). A `.sl`-local incomplete
    // class is complete within its own TU (no importer), so it is never opaque.
    //
    // An incomplete header class-template is NO MORE SPECIAL than an incomplete header
    // class: an AGGREGATED flavor is opaque in every TU, its completer being the
    // instantiation stage, or the template source's own TU for a flavor it uses itself
    // (kDefine there, exporting the layout). The flag rides
    // only facts every TU computes alike — the header's `...` and the flavor's mode — never
    // "is the source loaded here": a consumer strips the source's completing re-open's fields
    // from an aggregated clone (instantiateClassTemplate), exactly as a plain class's
    // completion is stripped. The one exception is an INLINE-local flavor (Entry.tu_local_instance): only
    // this TU can spell it, so, like a `.sl`-local incomplete class, it is laid out here.
    bool tmpl_instance = node.resolved_entry_id >= 0
        && !tree.entries[node.resolved_entry_id].tmpl_args.empty();
    bool tu_local_flavor = tmpl_instance
        && tree.entries[node.resolved_entry_id].tu_local_instance;
    widen::setSlidOpaque(widen::strip(type),
                         header_class && info.declared_incomplete && !tu_local_flavor);
    // A source file cannot ADD an implicitly-invoked member to a class declared in a
    // HEADER. The five are called without the author naming them, so every importing TU
    // emits those calls off the header ALONE: one that exists only in some `.sl` would
    // make that TU disagree, silently, with every other about what constructing or
    // copying the class does — and its symbol would collide with the sibling's
    // synthesized default besides.
    //
    // The ban is on ADDING, not on defining. A member the header DECLARES may be defined
    // in any one source (that is the whole `_();` + `_(){}` pattern), so the question this
    // asks is whether the HEADER declared it — never where the definition lives. Asked per
    // CLASS, over every opening, because a re-open in a `.sl` is one of the spellings that
    // adds one. The one exception: the file that CLOSES an incomplete header class adds
    // its `_`/`~` — it must (THE OWNING FILE below) — and that is safe, because an importer
    // of an opaque class calls the complete ctor/dtor whatever its header says.
    if (header_class) {
        for (char const* member : {"_$ctor", "_$dtor", "op=", "op<--", "op<-->"}) {
            if (closed_here && (std::string(member) == "_$ctor"
                                || std::string(member) == "_$dtor"))
                continue;
            parse::Node const* added = nullptr;
            bool in_header = false;
            auto scanAdd = [&](parse::Node const* m) {
                if (!m || m->name != member) return;
                if (m->kind != parse::Kind::kFunctionDef
                    && m->kind != parse::Kind::kFunctionDecl) return;
                if (fileIsImported(tree, m->file_id)) in_header = true;
                else if (!added) added = m;
            };
            for (auto& m : node.children) scanAdd(m.get());
            for (parse::Node* m : info.pending_hooks) scanAdd(m);
            if (added && !in_header) {
                diagnostic::report(diag, {added->file_id, added->name_tok,
                    "A source file cannot add "
                    + std::string(parse::implicitMemberNoun(member)) + " to class '"
                    + node.name + "', which is declared in a header.",
                    {{node.file_id, node.name_tok, "class declared here"}}});
            }
        }
    }
    // A DUPLICATE hook is diagnosed here too, and for the same reason: the two definitions
    // may sit in different openings. Keeping the first def node gives the "first defined
    // here" note a method's duplicate already gets.
    bool ctor_declared = false, dtor_declared = false;
    parse::Node const* ctor_def = nullptr;
    parse::Node const* dtor_def = nullptr;
    auto scanHook = [&](parse::Node const* m) {
        if (!m) return;
        bool is_ctor = (m->name == "_$ctor");
        if (!is_ctor && m->name != "_$dtor") return;
        bool& declared = is_ctor ? ctor_declared : dtor_declared;
        parse::Node const*& def = is_ctor ? ctor_def : dtor_def;
        if (m->kind != parse::Kind::kFunctionDef) { declared = true; return; }
        if (def) {
            diagnostic::report(diag, {m->file_id, m->name_tok,
                is_ctor ? "Duplicate constructor." : "Duplicate destructor.",
                {{def->file_id, def->name_tok, "first defined here"}}});
            return;
        }
        def = m;
    };
    for (auto& m : node.children) scanHook(m.get());
    for (parse::Node* m : info.pending_hooks) scanHook(m);
    bool ctor_defined = (ctor_def != nullptr);
    bool dtor_defined = (dtor_def != nullptr);
    bool has_ctor = ctor_declared || ctor_defined;
    bool has_dtor = dtor_declared || dtor_defined;
    // The ctor/dtor contract, over the whole class. Both halves are reported here and
    // not returned on: the layout below still interns, so the rest of resolve sees a
    // well-formed class and piles no cascade on top of the one real error.
    // A ctor and dtor are hooks for the same scope boundary; one without the other is a
    // contract error — and it gates the obligation check below, so a lone `_();` reports
    // the missing dtor once rather than that plus "must be defined".
    if (has_ctor != has_dtor) {
        diagnostic::report(diag, {node.file_id, node.name_tok,
            has_ctor ? "A constructor requires a matching destructor."
                     : "A destructor requires a matching constructor.", {}});
    } else {
        // A forward-declared hook must be defined in SOME opening of the class — but only
        // for a class this TU OWNS. A hook declared in an imported HEADER may be defined in
        // any other `.sl`, which this TU cannot see, so "is it defined?" is a LINK-time
        // question there (an undefined `@C__$ctor__impl`), not a compile-time one.
        if (!header_class) {
            if (ctor_declared && !ctor_defined)
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "A forward-declared constructor must be defined.", {}});
            if (dtor_declared && !dtor_defined)
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "A forward-declared destructor must be defined.", {}});
        }
    }
    // THE OWNING FILE. A `.sl` class is private to this TU (kInternal — nothing outside
    // can name it, so two unrelated sources may each declare a class of the same name).
    // A `.slh` class is shared, and its owner is decided by CONTENT, never by file name:
    //   - the file that defines its `_` and `~` owns it (kDefine: it exports the
    //     synthesized symbols — complete ctor/dtor, copy/move/swap, an opaque class's
    //     size and offsets); every other importer declares them (kDeclare);
    //   - an INCOMPLETE class's owner is also the file that CLOSES it, so the closer must
    //     define both hooks, and a file that does not close it may define neither;
    //   - a COMPLETE class whose header declares no `_`/`~` has no owner (kPerTU): every
    //     TU sees its whole layout and emits the synthesized symbols internal.
    // `_` and `~` are one contract, so they are defined in the same file. Methods the
    // author declared may be defined in any one file (a link error otherwise).
    // A header TEMPLATE instance keeps the template rule: the template source defines.
    bool ctor_in_header = false, dtor_in_header = false;
    auto scanHeaderHook = [&](parse::Node const* m) {
        if (!m || !fileIsImported(tree, m->file_id)) return;
        if (m->name == "_$ctor") ctor_in_header = true;
        if (m->name == "_$dtor") dtor_in_header = true;
    };
    for (auto& m : node.children) scanHeaderHook(m.get());
    for (parse::Node* m : info.pending_hooks) scanHeaderHook(m);
    widen::Type::Linkage linkage = widen::Type::Linkage::kInternal;
    if (header_class && tmpl_instance) {
        linkage = fileIsSibling(tree, node.file_id) ? widen::Type::Linkage::kDefine
                                                    : widen::Type::Linkage::kDeclare;
    } else if (header_class) {
        if (ctor_defined != dtor_defined && has_ctor == has_dtor) {
            parse::Node const* one = ctor_defined ? ctor_def : dtor_def;
            diagnostic::report(diag, {one->file_id, one->name_tok,
                "The constructor and destructor of class '" + node.name
                + "' must be defined in the same source file.", {}});
        }
        if (info.declared_incomplete) {
            bool closer_adds_fields = false;
            if (info.closer)
                for (auto const& p : info.closer->params)
                    if (p && p->name != "_$vptr" && p->name != "_$base")
                        closer_adds_fields = true;
            if (closed_here && !(ctor_defined && dtor_defined) && !closer_adds_fields) {
                // An opening adding NO fields completed it — an alias or member
                // opening that forgot its `...`, not the class's real closer.
                reportForeignCompletion(diag, *info.closer, node);
            } else if (closed_here && !(ctor_defined && dtor_defined)) {
                diagnostic::report(diag, {info.closer->file_id, info.closer->name_tok,
                    "The file that closes class '" + node.name
                    + "' must define its constructor and destructor.",
                    {{node.file_id, node.name_tok, "class declared here"}}});
            } else if (!closed_here && (ctor_defined || dtor_defined)) {
                parse::Node const* one = ctor_defined ? ctor_def : dtor_def;
                diagnostic::report(diag, {one->file_id, one->name_tok,
                    "The constructor and destructor of incomplete class '" + node.name
                    + "' must be defined in the file that closes it.",
                    {{node.file_id, node.name_tok, "class declared here"}}});
            }
        }
        // The closer owns even when its hooks are missing (reported above), so the
        // owner-side checks — the exported layout's foldability — still run.
        if (ctor_defined || dtor_defined || closed_here)
            linkage = widen::Type::Linkage::kDefine;
        else if (!info.declared_incomplete && !ctor_in_header && !dtor_in_header)
            linkage = widen::Type::Linkage::kPerTU;
        else
            linkage = widen::Type::Linkage::kDeclare;
    }
    widen::setSlidLinkage(widen::strip(type), linkage);
    info.needs_ctor = has_ctor;
    info.needs_dtor = has_dtor;
    widen::internSlid(node.name, info.field_types, def_id);  // attach slots to `type`
    widen::setSlidLifecycle(type, has_ctor, has_dtor);
    // WHO DEFINES THE HOOK BODY, as opposed to whether the class has one. A hook DEF node
    // exists in this tree only if some `.sl` compiled into THIS TU wrote it: a header may
    // not hold a body at all (grammar rejects one), so a `_$ctor` kFunctionDef is proof
    // the body is ours. `ctor_defined` is that answer over EVERY opening, which is the
    // only place it can be taken — the declaration and the definition may sit in
    // different ones. Codegen turns it into `call an impl I define` vs `declare the
    // impl somebody else defines`.
    widen::setSlidHookHere(type, ctor_defined, dtor_defined);
}

// The method entry across `frames` matching (name, user-params), other than `exclude`;
// -1 if none. `frames` is most-derived first, so the first hit is the closest
// declaration. Per-frame lookup + signature equality are the shared parse:: primitives.
int findMethodInFrames(parse::Tree const& tree, std::vector<int> const& frames,
                       std::string const& name,
                       std::vector<widen::TypeRef> const& params, int exclude) {
    for (int fr : frames) {
        int id = parse::findMethodInFrame(tree, fr, name, params, exclude);
        if (id >= 0) return id;
    }
    return -1;
}

// The DELETED-method rules on ONE opening of a class (canon class/method.sl,
// inheritance.sl): a class deletes its own copy / move / swap, or a method it inherits;
// anything else does not exist. A deletion is the only spelling of its signature in the
// class. And a class declared in a header is deleted from THERE: an importer reads
// nothing else, so a deletion in another file would leave two files disagreeing.
void validateDeletedMethods(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag) {
    if (node.resolved_entry_id < 0) return;
    widen::TypeRef cls = widen::strip(node.return_type);
    auto it = tree.classes.find(cls);
    if (it == tree.classes.end()) return;
    parse::ClassInfo const& info = it->second;
    std::vector<int> frames = parse::classAndBaseFrames(tree, cls);
    // Exact types past the receiver: an alias spells a distinct overload.
    auto sameSig = [&](parse::Entry const& a, parse::Entry const& b) {
        return a.kind == parse::EntryKind::kFunction && !a.is_template
            && a.name == b.name && a.param_types.size() == b.param_types.size()
            && !a.param_types.empty()
            && std::equal(a.param_types.begin() + 1, a.param_types.end(),
                          b.param_types.begin() + 1);
    };
    for (auto& m : node.children) {
        if (!m || !m->is_deleted || m->resolved_entry_id < 0 || frames.empty()) continue;
        int self = m->resolved_entry_id;
        parse::Entry const& e = tree.entries[self];
        if (fileIsImported(tree, info.def_file_id) && m->file_id != info.def_file_id) {
            // The header-class ADD rule already reports a transfer operator the header
            // does not declare at all (registerClassBody).
            bool reported = parse::isImplicitMember(e.name)
                         && !fileIsImported(tree, m->file_id);
            for (parse::Entry const& q : tree.entries)
                if (q.owner_ns_frame == frames[0] && q.name == e.name
                    && q.kind == parse::EntryKind::kFunction && !q.synthesized
                    && fileIsImported(tree, q.file_id)) reported = false;
            if (!reported)
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "'" + e.name + "' must be deleted in the header that declares class '"
                    + info.name + "'.",
                    {{info.def_file_id, info.def_tok, "class declared here"}}});
            continue;
        }
        int clash = -1, inherited = -1;
        for (std::size_t id = 0; id < tree.entries.size(); id++) {
            parse::Entry const& q = tree.entries[id];
            if ((int)id == self || !sameSig(q, e)) continue;
            // Two deletions of one signature report once, at the later one.
            if (q.owner_ns_frame == frames[0] && clash < 0
                && !(q.is_deleted && (int)id > self)) clash = (int)id;
            if (std::find(frames.begin() + 1, frames.end(), q.owner_ns_frame)
                != frames.end()) inherited = (int)id;
        }
        if (clash >= 0) {
            parse::Entry const& q = tree.entries[clash];
            diagnostic::report(diag, {m->file_id, m->name_tok,
                q.is_deleted ? "'" + e.name + "' is deleted twice in class '"
                                   + info.name + "'."
                             : "'" + e.name + "' is both declared and deleted in class '"
                                   + info.name + "'.",
                {{q.file_id, q.tok, q.is_deleted ? "first deleted here"
                                                 : "declared here"}}});
            continue;
        }
        if (inherited < 0 && !parse::isSelfTransferOp(e, cls))
            diagnostic::report(diag, {m->file_id, m->name_tok,
                "Cannot delete '" + e.name + "': class '" + info.name
                + "' inherits no method with this signature"
                // In a virtual class the likelier slip is a pure method missing its
                // keyword.
                + (parse::classIsVirtual(tree, cls)
                       ? "; a pure method ('= delete') must be virtual." : "."), {}});
    }
}

// Enforce the virtual-class rules on ONE class declaration node: the base of a virtual
// class must be virtual; an explicit destructor must be virtual; an override must agree
// with the inherited method on virtual-ness and return type; a re-open may not add a new
// virtual method.
void validateVirtualClass(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag) {
    if (node.resolved_entry_id < 0) return;
    widen::TypeRef cls = widen::strip(node.return_type);
    auto it = tree.classes.find(cls);
    if (it == tree.classes.end()) return;
    parse::ClassInfo const& info = it->second;
    widen::TypeRef base = parse::baseTypeOf(info);

    // `virtual` MATCHES on every declaration and definition of a member — the primary
    // body, a re-open, the out-of-line `Class:m` form, a header and its source alike.
    // Checked BEFORE the not-a-virtual-class early return: a mismatched spelling can be
    // exactly what leaves an opening looking non-virtual.
    //
    // A method: its same-signature entries in the class's OWN frame (a class frame keeps
    // a separate entry per declaration / definition). Each entry is compared with the
    // EARLIER ones only, so one mismatched pair reports once, at the later spelling.
    std::vector<int> own_frames = parse::classAndBaseFrames(tree, cls);
    int own_frame = own_frames.empty() ? -1 : own_frames.front();
    for (auto& m : node.children) {
        if (!m || m->resolved_entry_id < 0 || own_frame < 0) continue;
        if (m->kind != parse::Kind::kFunctionDef && m->kind != parse::Kind::kFunctionDecl)
            continue;
        if (parse::isImplicitMember(m->name)) continue;
        parse::Entry const& em = tree.entries[m->resolved_entry_id];
        if (em.kind != parse::EntryKind::kFunction || em.owner_ns_frame != own_frame)
            continue;
        for (int id = 0; id < m->resolved_entry_id; id++) {
            parse::Entry const& ep = tree.entries[id];
            if (ep.kind != parse::EntryKind::kFunction || ep.owner_ns_frame != own_frame
                || ep.name != em.name || ep.is_virtual == m->is_virtual
                || !parse::userParamsEqual(ep.param_types, em.param_types))
                continue;
            diagnostic::report(diag, {m->file_id, m->name_tok,
                "'" + m->name + "' is " + (m->is_virtual ? "" : "not ") + "'virtual' "
                "here but is " + (ep.is_virtual ? "" : "not ") + "'virtual' where it is "
                "first declared; 'virtual' must match on every declaration and "
                "definition.", {{ep.file_id, ep.tok, "first declared here"}}});
            break;
        }
    }
    // The destructor is a hook, not an entry: compare every opening's `~` at once, from
    // the PRIMARY node (its children, then the re-opens' pending_hooks) — once per class.
    if (!node.is_reopen) {
        std::vector<parse::Node const*> dtors;
        for (auto& m : node.children)
            if (m && m->name == "_$dtor") dtors.push_back(m.get());
        for (parse::Node const* m : info.pending_hooks)
            if (m && m->name == "_$dtor") dtors.push_back(m);
        bool mismatch = false;
        for (std::size_t i = 1; i < dtors.size(); i++) {
            if (dtors[i]->is_virtual == dtors[0]->is_virtual) continue;
            mismatch = true;
            diagnostic::report(diag, {dtors[i]->file_id, dtors[i]->name_tok,
                std::string("The destructor is ") + (dtors[i]->is_virtual ? "" : "not ")
                + "'virtual' here but is " + (dtors[0]->is_virtual ? "" : "not ")
                + "'virtual' where it is first declared; 'virtual' must match on every "
                "declaration and definition.",
                {{dtors[0]->file_id, dtors[0]->name_tok, "first declared here"}}});
        }
        // A virtual destructor spelled ONLY outside the primary body (a re-open or the
        // out-of-line `Class:~()`) would make a non-virtual class virtual after the fact —
        // the vtable pointer is placed by the class's original declaration.
        bool in_primary_body = false;
        for (auto& m : node.children)
            if (m && m->name == "_$dtor" && !m->out_of_line) in_primary_body = true;
        if (!mismatch && !in_primary_body && !dtors.empty() && dtors[0]->is_virtual
            && !parse::classIsVirtual(tree, cls)) {
            diagnostic::report(diag, {dtors[0]->file_id, dtors[0]->name_tok,
                "Class '" + node.name + "' may not add a virtual destructor in a re-open "
                "or an out-of-line definition; every virtual member must be in the "
                "original declaration (the first one places a vtable pointer at offset "
                "0).", {}});
        }
    }

    // Own declared virtual-ness (from this node's members — a re-open node carries only
    // its own segment's members). An OUT-OF-LINE member relocated here is a re-open
    // spelling, not part of this body: it never makes the class virtual (`added_virtual`
    // only keeps the override / new-virtual checks below running for it), and its `~`
    // is the match check's business above, not the explicit-dtor rule's.
    bool has_own_virtual = false;
    bool added_virtual = false;
    parse::Node* dtor = nullptr;
    for (auto& m : node.children) {
        if (!m) continue;
        if (m->kind != parse::Kind::kFunctionDef && m->kind != parse::Kind::kFunctionDecl)
            continue;
        if (m->name == "_$ctor") continue;
        if (m->out_of_line) { if (m->is_virtual) added_virtual = true; continue; }
        if (m->name == "_$dtor") dtor = m.get();
        if (m->is_virtual) has_own_virtual = true;
    }
    bool base_virtual = (base != widen::kNoType) && parse::classIsVirtual(tree, base);
    bool is_virtual_class = has_own_virtual || base_virtual;
    if (!is_virtual_class && !added_virtual) return;   // nothing virtual to check

    if (is_virtual_class) {
        // A virtual class ALWAYS needs construction (to stamp its vtable pointer at
        // offset 0) and destruction (its vtable dtor slot + the field/base chain), even
        // with no user ctor/dtor and no hook fields — so the construct/destruct hooks are
        // emitted for it.
        it->second.needs_ctor = true;
        it->second.needs_dtor = true;
        widen::setSlidNeeds(cls, true, true);

        // The base of a virtual class must itself be virtual. (Checked on the PRIMARY
        // node — a re-open carries the same base and would only double-report.)
        if (!node.is_reopen && has_own_virtual && base != widen::kNoType && !base_virtual) {
            diagnostic::report(diag, {node.file_id, node.name_tok,
                "The base class of a virtual class must itself be virtual.", {}});
        }
        // An explicitly declared destructor of a virtual class must be virtual.
        if (dtor && !dtor->is_virtual) {
            diagnostic::report(diag, {dtor->file_id, dtor->name_tok,
                "The destructor of a virtual class must be virtual.", {}});
        }
    }

    std::vector<int> base_frames = (base != widen::kNoType)
        ? parse::classAndBaseFrames(tree, base) : std::vector<int>{};
    std::vector<int> self_and_base = parse::classAndBaseFrames(tree, cls);
    for (auto& m : node.children) {
        if (!m || m->resolved_entry_id < 0) continue;
        if (m->kind != parse::Kind::kFunctionDef && m->kind != parse::Kind::kFunctionDecl)
            continue;
        if (m->name == "_$ctor" || m->name == "_$dtor") continue;
        parse::Entry const& em = tree.entries[m->resolved_entry_id];
        int inh = findMethodInFrames(tree, base_frames, em.name, em.param_types, -1);
        if (inh >= 0) {
            parse::Entry const& ei = tree.entries[inh];
            if (ei.is_virtual && !m->is_virtual) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "'" + m->name + "' overrides a virtual method and must be declared "
                    "'virtual' (a non-virtual method cannot shadow a virtual one).", {}});
            } else if (!ei.is_virtual && m->is_virtual) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "'" + m->name + "' is 'virtual' but the inherited method it shadows "
                    "is not (a virtual method cannot shadow a non-virtual one).", {}});
            } else if (ei.is_virtual && m->is_virtual
                       && widen::deepStrip(em.slids_type) != widen::deepStrip(ei.slids_type)) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "The return type of override '" + m->name + "' must match the "
                    "inherited method.", {}});
            }
        } else if (m->is_virtual && (node.is_reopen || m->out_of_line)) {
            // A re-open may implement/override an existing slot (found above) but not
            // introduce a NEW virtual method — unless a matching slot was declared in the
            // class's PRIMARY body (same frame, a different entry).
            // The message must NOT call the class virtual: this ALSO fires when the class
            // is not virtual yet and the re-open is what would make it — the more damaging
            // case, since the first virtual method inserts `_$vptr` at slot 0 and shifts
            // every field an importer already folded from the class's declaration. Naming
            // the consequence is the point; "a re-opened virtual class" described a
            // situation the author may not even be in.
            if (findMethodInFrames(tree, self_and_base, em.name, em.param_types,
                                   m->resolved_entry_id) < 0) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "Class '" + node.name + "' may not add the new virtual method '"
                    + m->name + "' in a re-open or an out-of-line definition; every "
                    "virtual method must be in the "
                    "original declaration (the first one places a vtable pointer at "
                    "offset 0 and fixes the slot layout).", {}});
            }
        }
    }
}

// Reject by-value cycles and run the transitive ctor/dtor-needs fixpoint over a
// class set whose field types were already resolved by resolveScopeTypes (the TYPES
// phase). Used for a LOCAL set (a function-body class / local namespace), which the
// whole-program fixpoint in run() doesn't sweep.
void checkClassCyclesAndNeeds(parse::Tree& tree, std::vector<parse::Node*> const& classes,
                              diagnostic::Sink& diag) {
    for (parse::Node* c : classes) checkClassByValueAcyclic(tree, *c, diag);
    bool changed = true;
    while (changed) {
        changed = false;
        for (parse::Node* c : classes) {
            if (c->resolved_entry_id < 0) continue;
            parse::ClassInfo& info = tree.classes.at(widen::strip(c->return_type));
            for (widen::TypeRef ft : info.field_types) {
                if (!info.needs_ctor && fieldContributesNeed(tree, ft, true))  { info.needs_ctor = true; changed = true; }
                if (!info.needs_dtor && fieldContributesNeed(tree, ft, false)) { info.needs_dtor = true; changed = true; }
            }
        }
    }
    for (parse::Node* c : classes) {
        if (c->resolved_entry_id < 0) continue;
        parse::ClassInfo const& info = tree.classes.at(widen::strip(c->return_type));
        widen::setSlidNeeds(c->return_type, info.needs_ctor, info.needs_dtor);
        validateVirtualClass(tree, *c, diag);
        validateDeletedMethods(tree, *c, diag);
    }
}

// The class types a field DEPENDS ON BY VALUE — a kSlid field, or an array / tuple
// of one (recursively). A pointer / iterator field does NOT (it breaks a size
// cycle). Mirrors fieldContributesNeed's shape.
void collectByValueClasses(widen::TypeRef ft, std::vector<widen::TypeRef>& out) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(ft);
    switch (widen::form(s)) {
        case F::kSlid:  out.push_back(s); break;
        case F::kArray: collectByValueClasses(widen::get(s).elem, out); break;
        case F::kTuple:
            for (widen::TypeRef sl : widen::get(s).slots) collectByValueClasses(sl, out);
            break;
        // A pointer / iterator field breaks the size cycle; primitives carry none;
        // alias was stripped; none/void/anyptr can't be a by-value class. An
        // unresolved template-alias use never survives resolve to reach here.
        case F::kPointer: case F::kIterator: case F::kPrimitive:
        case F::kVoid: case F::kAnyptr: case F::kAlias: case F::kConst: case F::kNone:
        case F::kTmplUse: case F::kFunction:
            break;   // kConst can't reach here — strip() peeled it above
    }
}

// A class this TU only IMPORTS whose layout is hidden (declared incomplete in a header,
// completed by another module). Its size/field-offsets are unknown here, so it may only
// be a bare local (Slice 2 sizes it at runtime), a pointer, or a `new` — never embedded
// by value in an aggregate.
bool isImportOpaque(widen::TypeRef s) {
    return widen::form(s) == widen::Type::Form::kSlid && widen::slidOpaque(s)
        && widen::slidLinkage(s) == widen::Type::Linkage::kDeclare;
}

// A class DERIVING from an opaque class (directly or down a chain) needs no layout
// machinery of its own: its base is slot 0 with a dynamic size, so — complete in its
// header, its own fields visible everywhere — it is simply a COMPUTED-layout class,
// laid out by the convention in every TU off the base's `__$sizeof` word (an
// incomplete one is opaque by its own `...`). Construction routes the base through the
// opaque class's split ctor like any opaque field. One form is still REJECTED: a
// VIRTUAL class over such a base — the vptr wants offset 0 and the base holds it.
void checkOpaqueBaseVirtual(parse::Tree& tree, std::vector<parse::Node*> const& classes,
                            diagnostic::Sink& diag) {
    for (parse::Node* c : classes) {
        if (!c || c->resolved_entry_id < 0) continue;
        widen::TypeRef self = widen::strip(c->return_type);
        if (widen::form(self) != widen::Type::Form::kSlid) continue;
        auto it = tree.classes.find(self);
        if (it == tree.classes.end()) continue;
        // Walk the BASE CHAIN for an opaque class — bounded, never through slots: this
        // runs before the by-value cycle check, so a self/mutual inheritance cycle is
        // still live here (a slot walk like sizeIsDynamic would never return).
        widen::TypeRef base = widen::strip(parse::baseTypeOf(it->second));
        widen::TypeRef opaque_base = widen::kNoType;
        int guard = static_cast<int>(tree.classes.size()) + 2;
        for (widen::TypeRef b = base; b != widen::kNoType && guard-- > 0; ) {
            if (widen::slidOpaque(b)) { opaque_base = b; break; }
            auto bi = tree.classes.find(b);
            if (bi == tree.classes.end()) break;
            b = widen::strip(parse::baseTypeOf(bi->second));
        }
        if (opaque_base == widen::kNoType) continue;
        auto bit = tree.classes.find(opaque_base);
        std::string bname = bit != tree.classes.end() ? bit->second.name : "?";
        for (auto& m : c->children) {
            if (m && m->is_virtual) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "Class '" + c->name + "' cannot be virtual: it derives from imported "
                    "incomplete class '" + bname + "', whose sub-object occupies the slot "
                    "the vtable pointer needs.", {}});
                break;
            }
        }
    }
}

// A class whose by-value field graph cycles back to itself has INFINITE size —
// reject it (classify's recursive construction and codegen's struct lowering both
// recurse forever otherwise: a SIGSEGV, not a diagnostic). A `^` / `[]` field
// breaks the cycle. Now that the two-phase makes a class's own name known while
// its fields resolve, this is reachable (`Foo(Foo f_)`, mutual `A(B)`/`B(A)`).
// (Embedding an imported OPAQUE class by value used to be rejected here; it is
// legal now — the enclosing class gets a COMPUTED LAYOUT.)
void checkClassByValueAcyclic(parse::Tree& tree, parse::Node& node,
                              diagnostic::Sink& diag) {
    if (node.resolved_entry_id < 0) return;
    widen::TypeRef self = widen::strip(node.return_type);
    auto it = tree.classes.find(self);
    if (it == tree.classes.end()) return;
    std::set<widen::TypeRef> seen;
    std::vector<widen::TypeRef> stack;
    for (std::size_t i = 0; i < it->second.field_types.size(); i++)
        collectByValueClasses(it->second.field_types[i], stack);
    while (!stack.empty()) {
        widen::TypeRef cur = stack.back();
        stack.pop_back();
        if (cur == self) {
            diagnostic::report(diag, {node.file_id, node.name_tok,
                "Class '" + node.name + "' contains itself by value (infinite "
                "size); use a reference '^' field.", {}});
            return;
        }
        // (Embedding an imported OPAQUE class by value is LEGAL now — the enclosing
        // class becomes a COMPUTED LAYOUT: every TU lays it out by the kOpaqueAlign
        // convention off the completer's exported `__$sizeof` word. The walk
        // does not descend into an opaque class's fields — an importer can't see
        // them. A completer that cannot fold its own export is OWNER-COMPUTED and fills
        // its layout words at run time; see widen::slidOwnerComputed.)
        if (isImportOpaque(cur)) continue;
        if (!seen.insert(cur).second) continue;
        auto cit = tree.classes.find(cur);
        if (cit == tree.classes.end()) continue;
        for (widen::TypeRef ft : cit->second.field_types)
            collectByValueClasses(ft, stack);
    }
}

// Register the classes defined DIRECTLY in one scope (a statement list), TWO-PHASE
// like the file-scope passes, so a local class field may forward-reference a
// sibling. Only processes not-yet-registered classes (idempotent — a function
// body's top-level classes are registered ahead of the nested-fn pre-pass, and
// resolveStmtList(fn.children) then skips them). Members + ctor/dtor bodies and
// the TRANSITIVE-needs fixpoint run after both phases, all scoped to these
// siblings (their field classes are already published, or in this very set).
void registerLocalClasses(parse::Tree& tree,
                          std::vector<std::unique_ptr<parse::Node>>& stmts,
                          diagnostic::Sink& diag) {
    // The scope's type ALIASES join the pre-pass — the class-body NAME phase's rule
    // (alias entries with a provisional target, resolved at use): a local class's
    // field may name a local alias, and the alias may name a local class
    // (`alias Ms = Vector<M>; Bloc(Ms ms_)`), in either source order. A bare
    // import, a type set, a function alias, and a qualified alias (relocated)
    // keep their statement-order paths; so does a const-expression dim target
    // (`int[N]` folds at its statement). The kAliasDecl statement skips an alias
    // registered here and still validates its target.
    for (auto& s : stmts) {
        if (!s || s->kind != parse::Kind::kAliasDecl || s->resolved_entry_id >= 0)
            continue;
        if (s->return_type == widen::kNoType || s->type_set || isQualified(*s)
            || !s->dim_exprs.empty() || isFuncAlias(tree, *s))
            continue;
        registerAlias(tree, *s, diag);
    }
    std::vector<parse::Node*> fresh;
    for (auto& s : stmts) {
        if (!s || s->kind != parse::Kind::kClassDef || s->resolved_entry_id >= 0)
            continue;
        // A block-scope CLASS TEMPLATE: register the pattern and snapshot right
        // here — the current state IS its definition-point visibility (the same
        // move a block-scope function template makes). A RE-OPEN opening also
        // lands here (registerClassTemplate records it); only the PRIMARY
        // snapshots — the template has ONE definition-point state.
        if (!s->type_params.empty()) {
            registerClassTemplate(tree, *s, &stmts, /*owner=*/-1, diag);
            if (s->resolved_entry_id >= 0) {
                auto it = tree.templates.find(s->resolved_entry_id);
                if (it != tree.templates.end() && it->second.def == s.get())
                    snapshotTemplate(tree, *s, diag);
            }
            continue;
        }
        fresh.push_back(s.get());
    }
    if (fresh.empty()) return;
    // The four phases over this local set, scoped to a function body's lifetime:
    // NAME (each local class name + its members, recursing + collecting nested) ->
    // TYPES (resolveScopeTypes resolves aliases + FIELD types + signatures, recursing)
    // -> cycle + needs-fixpoint over the collected set (the whole-program fixpoint in
    // run() doesn't sweep a local set) -> BODY. Names register before any field type,
    // so a local sibling field forward-references a later sibling.
    std::vector<parse::Node*> classes;
    for (parse::Node* c : fresh) {
        registerClassName(tree, *c, diag);   // local scope: def_id via currentFrameId
        classes.push_back(c);
        if (c->resolved_entry_id >= 0)
            registerScopeNames(tree, *c,
                tree.entries[c->resolved_entry_id].ns_frame_id, classes, diag);
    }
    // A qualified external const / alias / enum declared beside a local class was
    // relocated into that class's children by relocateOutOfLineMembers (run over the
    // stmt list before this), so registerScopeNames above already registered it as an
    // ordinary member — no separate qualified-member pass is needed here.
    for (parse::Node* c : fresh) resolveScopeTypes(tree, *c, /*isClass=*/true, diag);
    checkClassCyclesAndNeeds(tree, classes, diag);
    for (parse::Node* c : fresh) resolveScopeBodies(tree, *c, /*isClass=*/true, diag);
}

// Does a field type carry a ctor (or dtor) need into its container — a hook class,
// OR an array / tuple of one (recursive)? Reads the ClassInfo needs being computed
// by the transitive fixpoint (NOT the widen flags, which are published after).
bool fieldContributesNeed(parse::Tree const& tree, widen::TypeRef ft, bool ctor) {
    using F = widen::Type::Form;
    widen::TypeRef s = widen::strip(ft);
    F f = widen::form(s);
    if (f == F::kSlid) {
        // An OPAQUE field always contributes BOTH needs, hooks or not: its
        // construction/destruction is a routed obligation (an importer cannot
        // fill or tear down fields it can't see — the POD-opaque rule), so the
        // container must own hooks that route it.
        if (widen::slidOpaque(s)) return true;
        auto it = tree.classes.find(s);
        if (it == tree.classes.end()) return false;
        return ctor ? it->second.needs_ctor : it->second.needs_dtor;
    }
    if (f == F::kArray) return fieldContributesNeed(tree, widen::get(s).elem, ctor);
    if (f == F::kTuple) {
        for (widen::TypeRef slot : widen::get(s).slots)
            if (fieldContributesNeed(tree, slot, ctor)) return true;
    }
    return false;
}

// mungeParamTypes — the param-type rewrite hook (see plan-declarator.txt PASSING).
// The spec: primitives pass by value; everything else by pointer. So a parameter's
// resolved type must be primitive, a pointer (reference `^` / iterator `[]`), or an
// array (the `int a[3]` shorthand, rewritten here to a pointer to the array — the
// body indexes WITHOUT an explicit `^`); a TUPLE or CLASS value parameter is a
// COMPILE ERROR. Runs after param types are resolved (alias-substituted).
//
// THE DEFAULT CONTRACT (const munge): calling a function is not permission to
// modify the caller's data. So a reference / iterator parameter's POINTEE
// becomes const — `T^` -> `(const T)^`, `T[]` -> `(const T)[]` — and an array
// (passed by pointer) becomes a pointer to a const array — `T[N]` -> `const T[N]`
// then `^`. The `mutable` qualifier opts a pointer/iterator/array OUT (the
// function may write through it). A primitive passes by value (its own copy —
// no const). The synthesized method receiver `_$recv` is skipped: const methods
// (a const receiver) are a Phase-6 concern, so the receiver stays plain `Class^`.
void mungeParamType(parse::Tree& /*tree*/, parse::Node& p, diagnostic::Sink& diag) {
    if (p.return_type == widen::kNoType) return;   // typeless: inferred from a default
    using F = widen::Type::Form;
    widen::TypeRef st = widen::strip(p.return_type);   // see through alias for the form
    F f = widen::form(st);
    // tmpl_value_param is IN/OUT: on entry, "the pattern spelled a bare `T`";
    // on exit, "the convention arm REWROTE this param" — only that arm re-sets
    // it, so the caller's entry-flag sync can't confuse a class binding
    // (rewritten, uses auto-deref) with a pointer binding (by value — the
    // pointer arm's ordinary const-pointee applies, no deref).
    bool conv = p.tmpl_value_param;
    p.tmpl_value_param = false;
    bool already_const = (widen::form(p.return_type) == F::kConst);
    bool is_recv = (p.name == "_$recv");   // synthesized method receiver — const-method = Phase 6

    // `mutable` is valid only on a pointer (reference / iterator) or array
    // parameter — EXCEPT on a template's BARE-T param (canon 2026-08-18),
    // where it modulates the CONVERTED form: a class / tuple binding falls
    // through to the convention arm below, which mints the reference and
    // lets `is_mutable` keep the const off it (body writes reach the
    // caller); any by-value binding has no pointer to opt out of, so the
    // keyword is IGNORED (cleared, so no downstream check reads a mutable
    // that never materialized). A pointer binding never reaches this gate —
    // its form is admitted — and its arm below already skips the pointee
    // munge on `is_mutable`, which is exactly the un-munged footgun the
    // canon documents. A CONCRETE non-pointer param keeps the rejection.
    if (p.is_mutable && f != F::kPointer && f != F::kIterator && f != F::kArray) {
        if (conv) {
            if (f != F::kTuple && f != F::kSlid) p.is_mutable = false;
        } else {
            diagnostic::report(diag, {p.file_id, p.tok,
                "The 'mutable' qualifier applies only to a pointer "
                "(reference / iterator) or array parameter.", {}});
            return;
        }
    }

    if (f == F::kArray) {
        // Array-by-pointer arm: rewrite `int[3]` to a pointer to the array.
        // The ELEMENTS are const unless `mutable` (or already written const)
        // — `int[3]` -> `((const int)[3])^`, element-wise like deepConst
        // spells it (canon ruling 2026-07-26: `fn(int arr[3])` ->
        // `fn((const int) arr[3])`), so the wall's element step sees it.
        widen::TypeRef arr = p.return_type;
        if (p.unmunged_type == widen::kNoType) p.unmunged_type = widen::internPointer(arr);
        if (!p.is_mutable && !already_const) arr = widen::deepConst(arr);
        p.return_type = widen::internPointer(arr);
        return;
    }
    if (f == F::kTuple || f == F::kSlid) {
        // THE CONVENTION OF CONVENIENCE: a template instance's BARE-`T` param
        // whose binding is a class / tuple becomes `(const T)^` — the array
        // model, so the same generic body serves a primitive binding (by
        // value, no arm fires) and a non-primitive one (by reference to
        // const; "nothing better until const-correctness lands"). classify
        // auto-derefs its uses off Entry.tmpl_ref_param (synced below).
        if (conv) {
            widen::TypeRef v = p.return_type;
            if (!p.is_mutable && !already_const)
                v = widen::internConst(widen::deepConst(v));   // the recursive promise
            p.return_type = widen::internPointer(v);
            p.tmpl_value_param = true;   // OUT: the arm fired — uses auto-deref
            return;
        }
        diagnostic::report(diag, {p.file_id, p.tok,   // caret the TYPE, not the name
            "A non-primitive parameter must be a pointer (reference / iterator) or "
            "an array; got '" + widen::spellOrEmpty(p.return_type) + "'.", {}});
        return;
    }
    // A FUNCTION-POINTER param keeps its pointee: code is never written, so the
    // default contract has nothing to const (widen::mungeParam's same rule).
    if ((f == F::kPointer || f == F::kIterator)
        && !p.is_mutable && !already_const && !is_recv
        && widen::form(widen::strip(widen::get(st).pointee)) != F::kFunction) {
        // Const the POINTEE (the caller's data), leaving the pointer itself
        // writable: `T^` -> `(const T)^`, `T[]` -> `(const T)[]`. DEEP —
        // const is the RECURSIVE promise (canon): a tuple pointee's pointer
        // slots freeze what THEY reach too, so `(char[], ...)^` munges to a
        // pointee whose slots are effectively `(const char)[]` — which is
        // what lets a literal-built `#x` tuple flow into a `dump` param
        // spelled with plain `char[]` slots.
        if (p.unmunged_type == widen::kNoType) p.unmunged_type = p.return_type;
        widen::TypeRef cpointee =
            widen::internConst(widen::deepConst(widen::get(st).pointee));
        p.return_type = (f == F::kPointer) ? widen::internPointer(cpointee)
                                           : widen::internIterator(cpointee);
    }
}

// Re-sync what a parameter MUNGE rewrote into the entries that captured the
// pre-munge types: the function entry's param_types, each body-frame param entry
// (and its convention auto-deref mark), and `self`. Runs right after the munge —
// and again for a LAZY method, whose body entries are registered only when its
// first use builds it (the node's params were munged long before).
void resyncMungedParams(parse::Tree& tree, parse::Node& node) {
    // Re-sync the function entry's param_types so call-site stamping at
    // classify sees the rewritten (pointer) types.
    if (node.resolved_entry_id >= 0
        && node.resolved_entry_id < static_cast<int>(tree.entries.size())) {
        parse::Entry& e = tree.entries[node.resolved_entry_id];
        for (std::size_t i = 0;
             i < node.params.size() && i < e.param_types.size(); i++) {
            if (node.params[i]) e.param_types[i] = node.params[i]->return_type;
        }
    }
    // Re-sync each body-frame param entry's slids_type so SymTab seeding at
    // codegen and identifier resolution at classify see the rewrite. A
    // convention param that became a pointer marks its entry so classify's
    // ident arm auto-derefs every use (the body stays generic).
    for (auto& p : node.params) {
        if (p && p->resolved_entry_id >= 0
            && p->resolved_entry_id < static_cast<int>(tree.entries.size())) {
            tree.entries[p->resolved_entry_id].slids_type = p->return_type;
            tree.entries[p->resolved_entry_id].unmunged_type = p->unmunged_type;
            if (p->tmpl_value_param
                && widen::form(widen::strip(p->return_type))
                   == widen::Type::Form::kPointer) {
                tree.entries[p->resolved_entry_id].tmpl_ref_param = true;
            }
        }
    }
    // `self` mirrors the receiver's pointee and was registered PRE-munge
    // — re-sync it so a CONST method's `self` is `const Class` (writes
    // through self.field then hit the wall like any const chain).
    if (node.self_entry_id >= 0
        && node.self_entry_id < static_cast<int>(tree.entries.size())) {
        for (auto& p : node.params) {
            if (!p || p->name != "_$recv") continue;
            widen::TypeRef st2 = widen::strip(p->return_type);
            if (widen::form(st2) == widen::Type::Form::kPointer)
                tree.entries[node.self_entry_id].slids_type =
                    widen::get(st2).pointee;
            break;
        }
    }
}

// Walk every function (file-scope / nested / method / namespace member) and munge
// its parameter types. Recurses through children (nested fns, class methods, ns
// members all live there). After rewriting the param's parse-node type, re-syncs
// the function entry's param_types AND the body-frame param entry's slids_type,
// which were both captured pre-rewrite during body resolution.
void mungeParamTypes(parse::Tree& tree, parse::Node& node, diagnostic::Sink& diag) {
    // A TEMPLATE definition stays pristine (params AND body) — its instances are
    // munged individually after their types resolve (instantiateTemplate).
    if (!node.type_params.empty()) return;
    if (node.kind == parse::Kind::kFunctionDef
        || node.kind == parse::Kind::kFunctionDecl) {
        for (auto& p : node.params) {
            if (p) mungeParamType(tree, *p, diag);
        }
        // A CONST METHOD's receiver: `(const Class)^`, DEEP (the recursive
        // promise) — the body then cannot write self through any chain (the
        // wall), cannot leak a mutable field address (the flow rule), and
        // its self-calls require const targets (classify's gate). A const
        // marker with NO receiver is not a method — reject focused.
        if (node.const_method) {
            parse::Node* recv = nullptr;
            for (auto& p : node.params)
                if (p && p->name == "_$recv") { recv = p.get(); break; }
            if (!recv) {
                diagnostic::report(diag, {node.file_id, node.name_tok,
                    "Only a method may be 'const' (a free function has no "
                    "'self' to promise about).", {}});
            } else {
                widen::TypeRef st = widen::strip(recv->return_type);
                if (widen::form(st) == widen::Type::Form::kPointer) {
                    recv->return_type = widen::internPointer(
                        widen::internConst(
                            widen::deepConst(widen::get(st).pointee)));
                }
            }
        }
        resyncMungedParams(tree, node);
    }
    for (auto& c : node.children) {
        if (c) mungeParamTypes(tree, *c, diag);
    }
}

}  // namespace

// The header-declared membership entry points (classify's arm selection).
bool typeInSet(parse::Tree const& tree, widen::TypeRef t, int set_id) {
    return typeInSetImpl(tree, t, set_id);
}
bool typeInSetValue(parse::Tree const& tree, widen::TypeRef t,
                    parse::TypeSet const& ts) {
    return typeInSetValueImpl(tree, t, ts);
}

bool specAdmits(parse::Tree const& tree, parse::SpecConstraint const& sp, int set_id,
                widen::TypeRef type, parse::TypeSet const& inline_set,
                widen::TypeRef T) {
    using F = widen::Type::Form;
    widen::TypeRef t = widen::deepAliasStrip(T);
    while (widen::form(t) == F::kConst) t = widen::get(t).underlying;
    switch (sp.kind) {
        case parse::SpecConstraint::K::kSetName:
            if (set_id >= 0) return typeInSetImpl(tree, t, set_id);
            return type != widen::kNoType && t == type;
        case parse::SpecConstraint::K::kInlineSet:
            return typeInSetValueImpl(tree, t, inline_set);
        case parse::SpecConstraint::K::kArray:
            return widen::form(t) == F::kArray
                && widen::get(t).dims.size() == sp.dim_binders.size();
        case parse::SpecConstraint::K::kTuple:
            return widen::form(t) == F::kTuple;
    }
    return false;
}

// Find a class def node named `name` directly among `nodes` (the first opening).
// Collect every class OR namespace def node named `name` among `scope` (ALL
// openings of it) — a qualifier segment may be either a class or a namespace.
void collectScopeOpenings(std::vector<std::unique_ptr<parse::Node>>& scope,
                          std::string const& name, std::vector<parse::Node*>& out) {
    for (auto& n : scope) {
        if (!n) continue;
        if (n->kind != parse::Kind::kClassDef
            && n->kind != parse::Kind::kNamespaceDecl) continue;
        // A REFINEMENT's usurper answers to the name it refines (that is what it
        // usurps), though its own spelling is `$Name` — so an external
        // `void Class:m(){ }` in the scope relocates into it as an ordinary sibling.
        if (n->name == name || (n->is_usurper && n->text == name))
            out.push_back(n.get());
    }
}

// Join a qualified def's path (`qualifier[0]:…:name`) for diagnostics.
std::string qualifiedPath(parse::Node const& n) {
    std::string p;
    for (auto const& seg : n.qualifier) p += seg + ":";
    return p + n.name;
}

// Register a qualified LEAF member (const / alias / enum) into an already-resolved target
// FRAME — the remote-namespace case of the external re-open form (a namespace opens in
// any scope, so a nested scope may add a member to it). The caller has verified the frame
// and consumes (nulls) the node afterward, so no later pass re-processes it.
void registerQualifiedLeaf(parse::Tree& tree, parse::Node& s, int frame,
                           diagnostic::Sink& diag) {
    if (s.kind == parse::Kind::kEnumDecl) {
        registerEnum(tree, s, frame, diag);
        resolveEnumMemberInits(tree, s, diag);
        return;
    }
    if (int prev = findMemberDeclared(tree, frame, s.name); prev >= 0) {
        parse::Entry const& pe = tree.entries[prev];
        diagnostic::report(diag, {s.file_id, s.name_tok,
            "Duplicate declaration of '" + s.name + "'.",
            {{pe.file_id, pe.tok, "first declared here"}}});
        return;
    }
    parse::Entry e;
    e.name = s.name;
    e.slids_type = s.return_type;
    e.file_id = s.file_id;
    e.tok = s.name_tok;
    e.owner_ns_frame = frame;
    if (s.kind == parse::Kind::kAliasDecl) {
        e.kind = parse::EntryKind::kAlias;
        s.resolved_entry_id = parse::addEntry(tree, std::move(e));
        for (auto& d : s.dim_exprs) if (d) resolveExpr(tree, *d, diag);
        resolveDeclType(tree, s.return_type, s.file_id, s.tok, diag);
        return;
    }
    // const
    e.kind = parse::EntryKind::kConst;
    resolveDeclType(tree, s.return_type, s.file_id, s.tok, diag);
    if (constNeedsStorage(s.return_type)) {
        diagnostic::report(diag, {s.file_id, s.name_tok,
            "A const variable of a non-scalar type (array, tuple, class, or "
            "pointer) requires global storage, which is not yet supported.", {}});
    }
    s.resolved_entry_id = parse::addEntry(tree, std::move(e));
    for (auto& init : s.children) if (init) resolveExpr(tree, *init, diag);
}

// Rename whole-identifier occurrences inside a SPELLING, simultaneously (a
// positional re-spelling may SWAP names) and ident-bounded, so `T` renames in
// "Kit<T>" but never inside "Tail".
std::string renameIdentsInSpelling(std::string const& s,
                                   std::map<std::string, std::string> const& m) {
    auto isIdent = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || c == '_' || c == '$';
    };
    std::string out;
    std::size_t i = 0;
    while (i < s.size()) {
        if (isIdent(s[i])) {
            std::size_t j = i;
            while (j < s.size() && isIdent(s[j])) j++;
            std::string word = s.substr(i, j - i);
            auto it = m.find(word);
            out += (it != m.end()) ? it->second : word;
            i = j;
        } else {
            out += s[i++];
        }
    }
    return out;
}

widen::TypeRef renameSpelledType(widen::TypeRef t,
                                 std::map<std::string, std::string> const& m) {
    if (t == widen::kNoType) return t;
    std::string s = widen::spell(t);
    std::string r = renameIdentsInSpelling(s, m);
    return r == s ? t : widen::intern(r);
}

// POSITIONAL BINDER RENAME over a pristine subtree: an out-of-line template
// member (`U Vec<U>:m(U s)`) or a re-open (`Vec<U>() { ... }`) may spell the
// pattern's list under its own names — binding is BY POSITION, so the subtree
// re-spells to the pattern's names before it joins the pattern. Simultaneous
// (one map, one walk — a re-spelling may swap two names) and shadow-aware: a
// subtree RE-LISTING a mapped name in its own template list keeps it (the
// innermost binding wins, the language-wide rule). Touches every place a bare
// type-param name lives pre-resolve: type spellings (return_type, tmpl_args —
// renamed via spell/intern round-trip, safe on pristine parse-state types),
// identifier names, qualifier segments, and a class node's base spelling
// (text; other kinds keep text — a string literal's content is not a name).
void renameTypeParams(parse::Node& n,
                      std::map<std::string, std::string> const& m0) {
    std::map<std::string, std::string> m = m0;
    for (auto const& own : n.type_params) m.erase(own);   // innermost wins
    if (m.empty()) return;
    auto it = m.find(n.name);
    if (it != m.end()) n.name = it->second;
    if (n.kind == parse::Kind::kClassDef)
        n.text = renameIdentsInSpelling(n.text, m);
    for (auto& q : n.qualifier) q = renameIdentsInSpelling(q, m);
    n.return_type = renameSpelledType(n.return_type, m);
    for (auto& t : n.tmpl_args) t = renameSpelledType(t, m);
    for (auto& c : n.children) if (c) renameTypeParams(*c, m);
    for (auto& p : n.params) if (p) renameTypeParams(*p, m);
    for (auto& d : n.dim_exprs) if (d) renameTypeParams(*d, m);
}

// Split an out-of-line qualifier segment into its base name and BINDER names
// ("Vec<T, U>" -> "Vec" + {T, U}; no '<' -> the base alone). Grammar vetted
// the names (identifiers, no duplicates) for the function-definition head —
// the only kind that reaches the binder path.
void splitBinderSegment(std::string const& seg, std::string& base,
                        std::vector<std::string>& names) {
    std::size_t lt = seg.find('<');
    if (lt == std::string::npos) { base = seg; return; }
    base = seg.substr(0, lt);
    std::string cur;
    for (std::size_t i = lt + 1; i + 1 < seg.size(); i++) {
        char c = seg[i];
        if (c == ',') { names.push_back(cur); cur.clear(); }
        else if (c != ' ') cur += c;
    }
    names.push_back(cur);
}

// REFINEMENTS — the usurper funnel. A class re-opened from a RUN-TIME scope that is
// not its own is refined: the opening does not join the class, it mints an anonymous
// zero-field DERIVED class in THIS scope, registered under the refined class's own
// name so every later use of that name in the scope means the usurper. The refined
// members SHADOW the base's through the ordinary most-derived-frame rule, and the
// base is layout-identical, so an instance declared outside the scope can be viewed
// as a usurper for free (see stampUsurp).

// The class an opening in this run-time scope REFINES: `name` resolves to a plain
// class that is not a real local sibling. -1 for an unknown name, a non-class, a
// template, or an ordinary same-scope re-open (a local sibling opening exists).
int refinedClassEntry(parse::Tree& tree,
                      std::vector<std::unique_ptr<parse::Node>>& children,
                      std::string const& name, parse::Node const* self = nullptr) {
    std::vector<parse::Node*> local;
    collectScopeOpenings(children, name, local);
    for (parse::Node* n : local) {
        // A BLOCK-form opening is itself a sibling of that name — it must not
        // disqualify itself. Any OTHER real opening means the class is declared
        // here after all, and this is an ordinary same-scope re-open.
        if (n == self) continue;
        if (!n->is_usurper) return -1;
    }
    int id = resolveName(tree, name);
    if (id < 0) return -1;
    parse::Entry const& e = tree.entries[id];
    if (e.kind != parse::EntryKind::kClass || e.is_template) return -1;
    if (e.slids_type == widen::kNoType) return -1;
    return id;
}

// FIND-OR-CREATE, the one funnel both trigger forms share, so every opening in a
// scope merges into ONE usurper. The `_$base` param carries the refined class's
// ALREADY-RESOLVED handle: in this frame the spelling means the usurper itself, so
// registerClassBody and pushBaseChain read the handle instead of re-resolving (both
// guarded by is_usurper).
parse::Node* usurperFor(parse::Tree& tree,
                        std::vector<std::unique_ptr<parse::Node>>& children,
                        std::vector<std::unique_ptr<parse::Node>>& minted,
                        std::string const& name, int refined, int file_id, int tok) {
    for (auto& n : children)
        if (n && n->kind == parse::Kind::kClassDef && n->is_usurper && n->text == name)
            return n.get();
    for (auto& n : minted)
        if (n->text == name) return n.get();
    auto u = std::make_unique<parse::Node>();
    u->kind = parse::Kind::kClassDef;
    // The usurper's own name is `$Class` — a SPELLING distinct from the class it
    // refines, because only a kSlid handle carries a def_id: every composite built
    // over it (`Data[5]`, `Data^`, `Data[]`) interns by SPELLING alone, so sharing the
    // refined name would make `$Data[5]` and `Data[5]` the same type and the whole
    // retarget a no-op. Its ENTRY still registers under the refined name (see
    // registerClassName) — that shadowing is what usurps the name for the scope.
    u->name = "$" + name;
    u->text = name;                 // the refined class: base spelling + entry name
    u->is_usurper = true;
    u->file_id = file_id;
    u->tok = tok;
    u->name_tok = tok;
    auto bp = std::make_unique<parse::Node>();
    bp->kind = parse::Kind::kParam;
    bp->name = "_$base";
    bp->file_id = file_id;
    bp->tok = tok;
    bp->name_tok = tok;
    bp->return_type = tree.entries[refined].slids_type;   // pre-resolved; never re-looked-up
    u->params.push_back(std::move(bp));
    minted.push_back(std::move(u));
    return minted.back().get();
}

// Mint this run-time scope's usurpers and fold the BLOCK form into them. Runs before
// the relocation loop, so an external `void Class:m(){ }` finds the usurper as an
// ordinary local sibling and relocates in with no special-casing. Idempotent: a
// function body relocates twice (resolveFunctionBody then resolveStmtList), and by
// the second pass the block openings are consumed and the usurpers already exist.
void mintUsurpers(parse::Tree& tree,
                  std::vector<std::unique_ptr<parse::Node>>& children) {
    std::vector<std::unique_ptr<parse::Node>> minted;
    // BLOCK form: `Class() { ... }` — an EMPTY field list, exactly as a same-scope
    // re-open. A field-BEARING `Class(int y) { }` is not a re-open in any scope; it
    // declares a new local class that happens to shadow, and stays one.
    for (auto& ch : children) {
        if (!ch || ch->kind != parse::Kind::kClassDef) continue;
        if (ch->is_usurper || !ch->qualifier.empty()) continue;
        if (!ch->type_params.empty()) continue;   // a local class template
        // EMPTY field list, exactly as a same-scope re-open. The synthetic `_$vptr` /
        // `_$base` are not user fields — an opening with a `virtual` member picks up a
        // spurious `_$vptr` from the parser, which does not know yet that this is not
        // a primary (the same filter the re-open path applies).
        bool has_fields = false;
        for (auto& p : ch->params)
            if (p && p->name != "_$vptr" && p->name != "_$base") { has_fields = true; break; }
        if (has_fields) continue;
        int refined = refinedClassEntry(tree, children, ch->name, ch.get());
        if (refined < 0) continue;
        parse::Node* u = usurperFor(tree, children, minted, ch->name, refined,
                                    ch->file_id, ch->name_tok);
        // Merge this opening's members into the usurper and consume the node; two
        // block openings in one scope therefore land in one class, as they would
        // in the same-scope re-open they imitate.
        for (auto& m : ch->children)
            if (m) u->children.push_back(std::move(m));
        for (auto& a : ch->field_aliases)
            if (a) u->field_aliases.push_back(std::move(a));
        ch.reset();
    }
    // EXTERNAL form: ensure the target exists before the relocation walk looks for it.
    for (auto& ch : children) {
        if (!ch || ch->qualifier.empty()) continue;
        // Only the DEFINITION kinds relocation handles — a qualified EXPRESSION
        // statement (`Host:Inner(90);`, a nameless construction) also carries a
        // qualifier and must not be mistaken for an opening.
        bool is_def = ch->kind == parse::Kind::kFunctionDef
                   || ch->kind == parse::Kind::kFunctionDecl
                   || ch->kind == parse::Kind::kNamespaceDecl
                   || ch->kind == parse::Kind::kClassDef
                   || ch->kind == parse::Kind::kEnumDecl
                   || (ch->kind == parse::Kind::kVarDeclStmt && ch->is_const)
                   || (ch->kind == parse::Kind::kAliasDecl
                       && ch->return_type != widen::kNoType);
        if (!is_def) continue;
        std::string base;
        std::vector<std::string> binders;
        splitBinderSegment(ch->qualifier[0], base, binders);
        if (!binders.empty()) continue;          // a template binder list, not a refinement
        int refined = refinedClassEntry(tree, children, base);
        if (refined < 0) continue;
        usurperFor(tree, children, minted, base, refined,
                   ch->file_id, ch->qualifier_toks[0]);
    }
    // At the FRONT, not appended: a refinement applies to the ENTIRE scope, so its
    // declaration belongs ahead of every statement — and appending would drop it after
    // a trailing `return`, where the unreachable-statement check flags it.
    children.insert(children.begin(), std::make_move_iterator(minted.begin()),
                    std::make_move_iterator(minted.end()));
}

// The two things a refinement may not change (refine.sl canon): a ctor/dtor, and a
// method that is VIRTUAL in the refined class. Both would break the illusion — the
// usurper's lifecycle would run for instances declared in the scope but not for the
// ones retargeted into it, and a virtual override cannot reach an existing instance's
// vptr. Checked after relocation, when every opening's members have arrived.
void checkUsurpers(parse::Tree& tree,
                   std::vector<std::unique_ptr<parse::Node>>& children,
                   diagnostic::Sink& diag) {
    for (auto& u : children) {
        if (!u || u->kind != parse::Kind::kClassDef || !u->is_usurper) continue;
        if (u->usurper_vetted) continue;
        u->usurper_vetted = true;
        widen::TypeRef base = widen::kNoType;
        for (auto& p : u->params)
            if (p && p->name == "_$base") base = widen::strip(p->return_type);
        for (auto& m : u->children) {
            if (!m) continue;
            if (parse::isImplicitMember(m->name)
                && (m->name == "_$ctor" || m->name == "_$dtor")) {
                diagnostic::report(diag, {m->file_id, m->name_tok >= 0 ? m->name_tok : m->tok,
                    "A refinement cannot define " + std::string(
                        parse::implicitMemberNoun(m->name)) + " for '" + u->text + "'.", {}});
                continue;
            }
            if (m->is_virtual) {
                diagnostic::report(diag, {m->file_id, m->name_tok >= 0 ? m->name_tok : m->tok,
                    "A refinement cannot add a virtual method ('" + m->name + "').", {}});
                continue;
            }
            if (m->kind != parse::Kind::kFunctionDef
                && m->kind != parse::Kind::kFunctionDecl) continue;
            // Refining a method the base declared VIRTUAL is an override that could
            // never reach an instance created before the scope was entered.
            for (int fr : parse::classAndBaseFrames(tree, base)) {
                if (fr < 0) continue;
                int prev = findMemberDeclared(tree, fr, m->name);
                if (prev < 0) continue;
                if (tree.entries[prev].is_virtual) {
                    parse::Entry const& pe = tree.entries[prev];
                    diagnostic::report(diag, {m->file_id,
                        m->name_tok >= 0 ? m->name_tok : m->tok,
                        "A refinement cannot refine the virtual method '" + m->name
                        + "'.", {{pe.file_id, pe.tok, "declared virtual here"}}});
                }
                break;
            }
        }
    }
}

// Build this scope's refined-class -> usurper map and push it. CHAIN-CLOSED: every
// ancestor of the usurper maps to it, so a nested refinement retargets an instance
// declared outside BOTH scopes in one lookup, and the innermost scope wins.
void pushUsurpScope(parse::Tree& tree,
                    std::vector<std::unique_ptr<parse::Node>>& children) {
    std::map<widen::TypeRef, widen::TypeRef> m;
    for (auto& u : children) {
        if (!u || u->kind != parse::Kind::kClassDef || !u->is_usurper) continue;
        widen::TypeRef ut = widen::strip(u->return_type);
        if (ut == widen::kNoType) continue;
        auto it = tree.classes.find(ut);
        if (it == tree.classes.end()) continue;
        int guard = static_cast<int>(tree.classes.size()) + 2;
        for (widen::TypeRef b = parse::baseTypeOf(it->second);
             b != widen::kNoType && guard-- > 0; ) {
            b = widen::strip(b);
            m[b] = ut;
            auto bi = tree.classes.find(b);
            if (bi == tree.classes.end()) break;
            b = parse::baseTypeOf(bi->second);
        }
    }
    tree.usurp_stack.push_back(std::move(m));
}

// OUT-OF-LINE MEMBER RELOCATION. A qualified definition — the external
// re-open form — desugars to a member of the scope named by its qualifier path:
//   `Ret Class:method(...)`  -> a method of Class      (`node->qualifier = [Class]`)
//   `Class:Namespace { }`    -> a namespace of Class   (`qualifier = [Class]`, ns node)
//   `Class:Reopen() { }`     -> a hoisted class of Class (`qualifier = [Class]`, cls node)
//   `const int Class:k = 7;` -> a const of Class       (`qualifier = [Class]`, var node)
//   `alias Class:A = int;`   -> an alias of Class       (`qualifier = [Class]`, alias node)
//   `enum int Class:E ( … );`-> an enum of Class        (`qualifier = [Class]`, enum node)
// Move the node into the target scope's children, so ALL the in-scope machinery
// (registration, signatures, self-binding body resolution, the `<Class>__method`
// lift, namespace/class re-open merge) handles it with no special-casing. A method
// whose immediate scope is a CLASS gets the implicit `_$recv` receiver spliced in;
// a namespace/class node — or a free function whose scope is a namespace — gets none;
// a const/alias/enum leaf gets none. Runs per-scope (over `children`), BEFORE that
// scope registers its members, so the target opening is a SIBLING in the same
// `children` (same-scope re-open). A multi-segment path (`A:B:m`, `Class1:Ns1:Class2:m`)
// walks scope-in-scope through classes AND namespaces, searching ALL openings at each
// level — a nested scope may be introduced in a re-open, so every opening of the
// enclosing scope is a candidate parent.
//
// A CLASS re-open is SAME-SCOPE only: the target class must be a sibling opening in THIS
// `children` — a class merely VISIBLE from an enclosing scope is NOT searched, so
// re-opening it from a non-declaring scope (refine) is rejected per-segment. A NAMESPACE,
// by contrast, may be opened in ANY scope: a qualified LEAF (const/alias/enum) whose first
// segment names an enclosing-scope namespace is registered into that namespace's frame in
// place (registerQualifiedLeaf) rather than physically moved.
// Does this class opening name `base` as its base class? The base is spelled on the
// primary (`Base : Name(...)`, kept on Node::text); compare its LAST segment, list
// stripped, with a qualifier segment's base name. A usurper's text is the class it
// refines, not a base spelling.
bool openingDerivesFrom(parse::Node const* n, std::string const& base) {
    if (!n || n->kind != parse::Kind::kClassDef || n->is_usurper || n->text.empty())
        return false;
    std::string b = n->text;
    std::size_t lt = b.find('<');
    if (lt != std::string::npos) b.resize(lt);
    std::size_t c = b.rfind(':');
    if (c != std::string::npos) b = b.substr(c + 1);
    return b == base;
}

// Every DISTINCT namespace import path (`alias Ns;`, `alias A:B;`) among `children`:
// a namespace aliased twice, in one file or across imports, is one namespace.
std::vector<std::vector<std::string>> aliasedNamespacePaths(
        std::vector<std::unique_ptr<parse::Node>>& children) {
    std::vector<std::vector<std::string>> paths;
    for (auto& ch : children)
        if (ch && ch->kind == parse::Kind::kAliasDecl
            && ch->return_type == widen::kNoType && !ch->type_set
            && !ch->global_qualified) {
            std::vector<std::string> p = ch->qualifier;
            p.push_back(ch->name);
            if (std::find(paths.begin(), paths.end(), p) == paths.end())
                paths.push_back(std::move(p));
        }
    return paths;
}

// The child lists of every opening at `path`, walked from `children`. Empty when a
// segment names nothing.
std::vector<std::vector<std::unique_ptr<parse::Node>>*> scopeListsAt(
        std::vector<std::unique_ptr<parse::Node>>& children,
        std::vector<std::string> const& path) {
    std::vector<std::vector<std::unique_ptr<parse::Node>>*> lists{&children};
    for (std::string const& seg : path) {
        std::vector<parse::Node*> openings;
        for (auto* list : lists) collectScopeOpenings(*list, seg, openings);
        lists.clear();
        for (parse::Node* n : openings) lists.push_back(&n->children);
    }
    return lists;
}

// A re-open THROUGH AN ALIAS: `alias X = Plain; X() { }` is `Plain() { }`, and
// `alias X = Ns:Box<int>; X() { }` is the FILTER `Ns:Box<_$a0=int>() { }` — the
// spelling the author could have written, so it obeys every rule that spelling does.
// Only an alias naming a class or a class-template use qualifies; a target that is
// not a class in reach of THIS scope leaves the opening alone (it still collides),
// since a re-open is a same-scope construct and a bare constrained opening of a
// merely-visible template would otherwise mint a new one. Runs before registration,
// so it reads the SYNTAX, like qualifyAliasedReopens, which runs just before it.
void rewriteAliasReopens(parse::Tree& tree,
                         std::vector<std::unique_ptr<parse::Node>>& children,
                         diagnostic::Sink& diag) {
    using F = widen::Type::Form;
    std::vector<std::vector<std::string>> const ns_paths = aliasedNamespacePaths(children);
    auto aliasIn = [&](std::vector<std::string> const& path, std::string const& name,
                       int access_file) -> parse::Node* {
        for (auto* list : scopeListsAt(children, path))
            for (auto& n : *list)
                if (n && n->kind == parse::Kind::kAliasDecl && n->name == name
                    && n->qualifier.empty() && n->return_type != widen::kNoType
                    && !n->type_set && n->type_params.empty()
                    && parse::declVisibleAt(tree, n->file_id, access_file))
                    return n.get();
        return nullptr;
    };
    auto classIn = [&](std::vector<std::string> const& path, std::string const& name) {
        std::vector<parse::Node*> found;
        for (auto* list : scopeListsAt(children, path))
            collectScopeOpenings(*list, name, found);
        for (parse::Node* n : found)   // a QUALIFIED opening is headed elsewhere
            if (n->kind == parse::Kind::kClassDef && n->qualifier.empty()) return true;
        return false;
    };
    // The alias `name` names at `path`, and the path it sits at: its own scope, then
    // (for a bare name) the aliased namespaces. `ambiguous`: more than one candidate.
    auto findAlias = [&](std::vector<std::string>& path, std::string const& name,
                         int access_file, bool& ambiguous) -> parse::Node* {
        if (parse::Node* a = aliasIn(path, name, access_file)) return a;
        if (!path.empty()) return nullptr;
        parse::Node* hit = nullptr;
        std::vector<std::string> hit_path;
        bool class_hit = false;
        for (auto const& p : ns_paths) {
            if (classIn(p, name)) class_hit = true;
            parse::Node* a = aliasIn(p, name, access_file);
            if (!a || a == hit) continue;
            if (hit) ambiguous = true;
            hit = a;
            hit_path = p;
        }
        if (hit && class_hit) ambiguous = true;
        if (hit) path = std::move(hit_path);
        return hit;
    };
    for (auto& ch : children) {
        if (!ch || ch->kind != parse::Kind::kClassDef || ch->is_usurper
            || !ch->type_params.empty()) continue;
        bool shaped = true;   // a re-open: no fields and no base
        for (auto& p : ch->params)
            if (p && p->name != "_$vptr") { shaped = false; break; }
        if (!shaped) continue;
        bool instance_qualified = false;
        for (auto const& q : ch->qualifier)
            if (q.find('<') != std::string::npos) instance_qualified = true;
        if (instance_qualified) continue;
        std::vector<std::string> path = ch->qualifier;
        std::string name = ch->name;
        bool ambiguous = false;
        parse::Node* alias = findAlias(path, name, ch->file_id, ambiguous);
        if (ambiguous) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "'" + ch->name + "' names more than one member of the aliased "
                "namespaces; qualify the re-open.", {}});
            ch.reset();
            continue;
        }
        // Follow the chain to the class. `visited` stops an alias cycle, which
        // resolve reports at the alias itself.
        std::vector<parse::Node*> visited;
        widen::TypeRef target = widen::kNoType;
        while (alias && std::find(visited.begin(), visited.end(), alias) == visited.end()) {
            visited.push_back(alias);
            target = alias->return_type;
            F form = widen::form(target);
            if (form != F::kSlid && form != F::kTmplUse) { target = widen::kNoType; break; }
            // The target spells its path relative to the alias's scope.
            std::string spelled = widen::get(target).name;
            std::size_t start = 0, colon;
            while ((colon = spelled.find(':', start)) != std::string::npos) {
                path.push_back(spelled.substr(start, colon - start));
                start = colon + 1;
            }
            name = spelled.substr(start);
            if (form != F::kSlid) break;
            alias = findAlias(path, name, ch->file_id, ambiguous);
        }
        if (target == widen::kNoType || ambiguous) continue;
        // In reach of this scope? A bare target may also sit in an aliased namespace,
        // which qualifies it here: two openings of one target must not read as local
        // siblings of each other.
        if (!classIn(path, name)) {
            if (!path.empty()) continue;
            std::vector<std::vector<std::string>> hits;
            for (auto const& p : ns_paths)
                if (classIn(p, name)) hits.push_back(p);
            if (hits.empty()) continue;
            if (hits.size() > 1) {
                diagnostic::report(diag, {ch->file_id, ch->name_tok,
                    "'" + name + "' is a class in more than one aliased namespace; "
                    "qualify the re-open.", {}});
                ch.reset();
                continue;
            }
            path = hits[0];
        }
        ch->name = name;
        ch->qualifier = path;
        ch->qualifier_toks.assign(path.size(), ch->name_tok);
        if (widen::form(target) == F::kTmplUse) {
            std::vector<widen::TypeRef> const args = widen::get(target).slots;
            for (std::size_t i = 0; i < args.size(); i++) {
                ch->type_params.push_back("_$a" + std::to_string(i));
                ch->type_param_toks.push_back(ch->name_tok);
                auto spec = std::make_unique<parse::SpecConstraint>();
                spec->kind = parse::SpecConstraint::K::kSetName;
                spec->type_spelling = args[i];
                spec->name_tok = ch->name_tok;
                ch->type_param_specs.push_back(std::move(spec));
            }
        }
    }
    children.erase(std::remove(children.begin(), children.end(), nullptr),
                   children.end());
}

// `alias Ns;` puts Ns in the SAME scope: a bare re-open-shaped class opening (no
// fields, no base) whose name is no local sibling's but IS a class in an aliased
// namespace re-opens that class — rewritten to the explicit `Ns:X() { }` form, so
// the relocation below (and every rule the explicit form obeys) handles it. Runs
// before registration, so it reads the SYNTAX: the alias siblings' paths and the
// namespace openings in this `children`. A class in two aliased namespaces is an
// error — the re-open must be qualified.
void qualifyAliasedReopens(std::vector<std::unique_ptr<parse::Node>>& children,
                           diagnostic::Sink& diag) {
    std::vector<std::vector<std::string>> const paths = aliasedNamespacePaths(children);
    if (paths.empty()) return;
    for (auto& ch : children) {
        if (!ch || ch->kind != parse::Kind::kClassDef || !ch->qualifier.empty()
            || ch->is_usurper) continue;
        bool shaped = true;   // a re-open: no fields and no base
        for (auto& p : ch->params)
            if (p && p->name != "_$vptr") { shaped = false; break; }
        if (!shaped) continue;
        std::vector<parse::Node*> local;
        collectScopeOpenings(children, ch->name, local);
        // A same-scope class wins. A QUALIFIED sibling is headed elsewhere, so it is
        // not one — and neither is another re-open-shaped opening: two re-opens of
        // the aliased class are not local siblings of each other. Only an opening
        // that DECLARES (a field or a base) makes the name local.
        bool declared_here = false;
        for (parse::Node* n : local) {
            if (n == ch.get() || !n->qualifier.empty()) continue;
            if (n->kind != parse::Kind::kClassDef) { declared_here = true; break; }
            for (auto& p : n->params)
                if (p && p->name != "_$vptr") { declared_here = true; break; }
            if (declared_here) break;
        }
        if (declared_here) continue;
        std::vector<std::vector<std::string> const*> hits;
        for (auto const& path : paths) {
            std::vector<parse::Node*> level;
            collectScopeOpenings(children, path[0], level);
            for (std::size_t i = 1; i < path.size() && !level.empty(); i++) {
                std::vector<parse::Node*> next;
                for (parse::Node* n : level) collectScopeOpenings(n->children, path[i], next);
                level = std::move(next);
            }
            std::vector<parse::Node*> cls;
            for (parse::Node* n : level)
                if (n->kind == parse::Kind::kNamespaceDecl)
                    collectScopeOpenings(n->children, ch->name, cls);
            bool is_class = false;
            for (parse::Node* c : cls)
                if (c->kind == parse::Kind::kClassDef) is_class = true;
            if (is_class) hits.push_back(&path);
        }
        if (hits.size() > 1) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "'" + ch->name + "' is a class in more than one aliased namespace; "
                "qualify the re-open.", {}});
            ch.reset();
            continue;
        }
        if (hits.empty()) continue;
        ch->qualifier = *hits[0];
        ch->qualifier_toks.assign(ch->qualifier.size(), ch->name_tok);
    }
    children.erase(std::remove(children.begin(), children.end(), nullptr),
                   children.end());
}

void relocateOutOfLineMembers(parse::Tree& tree,
                              std::vector<std::unique_ptr<parse::Node>>& children,
                              diagnostic::Sink& diag, bool runtime_scope) {
    // In a RUN-TIME scope an opening that targets a merely-visible class is a
    // REFINEMENT: mint the usurper first, so the walk below finds it as an ordinary
    // local sibling. File / namespace / class scopes never refine — there a
    // non-local target still errors per segment.
    if (runtime_scope) mintUsurpers(tree, children);
    else {
        // In this order: a bare opening of a class in an aliased namespace is qualified
        // first, so the alias rewrite does not read it as a local class.
        qualifyAliasedReopens(children, diag);
        rewriteAliasReopens(tree, children, diag);
    }
    bool moved = false;
    for (auto& ch : children) {
        if (!ch) continue;
        if (ch->qualifier.empty()) continue;   // not the external out-of-line form
        bool is_fn = (ch->kind == parse::Kind::kFunctionDef
                      || ch->kind == parse::Kind::kFunctionDecl);
        bool is_scope = (ch->kind == parse::Kind::kNamespaceDecl
                         || ch->kind == parse::Kind::kClassDef);
        bool is_enum = (ch->kind == parse::Kind::kEnumDecl);
        bool is_const = (ch->kind == parse::Kind::kVarDeclStmt && ch->is_const);
        // A NON-FUNCTION definition whose qualifier carries a type-arg group
        // (`int Kit<int>:kNew = 5;`) is never a registration target: a
        // flavor's members come only from the template's own openings, and a
        // template's consts / aliases / enums / nested classes are added by a
        // RE-OPEN (`Kit<T>() { ... }`). Reject focused, before the sibling
        // walk mis-blames the scope. A FUNCTION definition's group is the
        // out-of-line BINDER list (`T Vec<T>:m(...)`) — handled in the walk.
        if (!is_fn
            && (is_scope || is_enum
                || (ch->kind == parse::Kind::kAliasDecl
                    && ch->return_type != widen::kNoType)
                || ch->kind == parse::Kind::kVarDeclStmt)) {
            bool inst = false;
            for (auto const& q : ch->qualifier)
                if (q.find('<') != std::string::npos) { inst = true; break; }
            if (inst) {
                diagnostic::report(diag, {ch->file_id, ch->qualifier_toks[0],
                    "Cannot add a member to a template instance; re-open the "
                    "template itself so every flavor gets it.", {}});
                ch.reset();
                moved = true;
                continue;
            }
        }
        // A qualified alias with a TARGET is an external member; a bare qualified alias
        // (`alias Ns:Sub;`, kNoType) is a namespace IMPORT resolved at its use scope —
        // leave it in place.
        bool is_alias = (ch->kind == parse::Kind::kAliasDecl
                         && ch->return_type != widen::kNoType);
        // A qualified MUTABLE var (`int C:x = 5;`) is not a re-openable member — only
        // constants / aliases / enums (and whole method / namespace / class defs) are.
        // Report and drop it so no later pass mis-registers a stray qualified var.
        if (ch->kind == parse::Kind::kVarDeclStmt && !ch->is_const) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "Only constants, aliases, and enums may be defined by qualified name.",
                {}});
            ch.reset();
            moved = true;
            continue;
        }
        if (!is_fn && !is_scope && !is_enum && !is_const && !is_alias) continue;
        // Split each segment into base + BINDER names (`Vec<T>` -> Vec + {T});
        // the walk matches openings by BASE name.
        std::vector<std::string> bases(ch->qualifier.size());
        std::vector<std::vector<std::string>> binders(ch->qualifier.size());
        for (std::size_t i = 0; i < ch->qualifier.size(); i++)
            splitBinderSegment(ch->qualifier[i], bases[i], binders[i]);
        // A segment landing on a CLASS-TEMPLATE pattern must SPELL the
        // pattern's list — the binder surface for the definition ("how do we
        // know what T is"): bare-owner is out of the syntax. The names are
        // the definition's own choice, bound BY POSITION — differing names
        // join the rename map and the subtree re-spells to the pattern's
        // (the re-open rule's twin). A list on a NON-template is an error.
        std::map<std::string, std::string> rename;
        auto checkSegment = [&](std::size_t i,
                                std::vector<parse::Node*> const& lvl) -> bool {
            parse::Node const* pat = nullptr;
            for (parse::Node* p : lvl)
                if (!p->type_params.empty()) { pat = p; break; }
            if (!pat) {
                if (!binders[i].empty()) {
                    diagnostic::report(diag, {ch->file_id, ch->qualifier_toks[i],
                        "'" + bases[i] + "' is not a class template; only a "
                        "class template's out-of-line member spells a "
                        "template list.", {}});
                    return false;
                }
                return true;
            }
            if (binders[i].empty()) {
                diagnostic::report(diag, {ch->file_id, ch->qualifier_toks[i],
                    "'" + bases[i] + "' is a class template: an out-of-line "
                    "member spells its template list ('" + bases[i]
                    + "<...>:') to bind the parameter names — or a re-open "
                    "('" + bases[i] + "<...>() { }') adds members.", {}});
                return false;
            }
            if (binders[i].size() != pat->type_params.size()) {
                diagnostic::report(diag, {ch->file_id, ch->qualifier_toks[i],
                    "The out-of-line template list must match class template '"
                    + bases[i] + "'s: " + std::to_string(pat->type_params.size())
                    + " parameter(s) expected, got "
                    + std::to_string(binders[i].size()) + ".", {}});
                return false;
            }
            for (std::size_t j = 0; j < binders[i].size(); j++)
                if (binders[i][j] != pat->type_params[j])
                    rename[binders[i][j]] = pat->type_params[j];
            return true;
        };
        // Walk the qualifier path to the target scope. Each STEP is a MEMBER step —
        // the next segment is a class/namespace among the children of this level's
        // openings — or, failing that, a BASE step — this level is a CLASS and the
        // next segment is a class BESIDE it (same holders) spelled as deriving from
        // it (`A:B:C` with B : C). The member step is tried first: `Class:Reopen()`
        // names the nested class even when a sibling also derives from Class. The
        // target is the first opening of the final segment (appending to any opening
        // is equivalent — they share one frame).
        std::vector<parse::Node*> level;
        std::vector<parse::Node*> holders;      // the openings holding `level`; empty = `children`
        auto namedIn = [&](std::vector<parse::Node*> const& hs, std::string const& nm) {
            std::vector<parse::Node*> out;
            if (hs.empty()) collectScopeOpenings(children, nm, out);
            else for (parse::Node* h : hs) collectScopeOpenings(h->children, nm, out);
            return out;
        };
        auto allClasses = [](std::vector<parse::Node*> const& lvl) {
            for (parse::Node* p : lvl)
                if (p->kind != parse::Kind::kClassDef) return false;
            return !lvl.empty();
        };
        auto derivedBeside = [&](std::string const& from, std::string const& nm) {
            std::vector<parse::Node*> sib = namedIn(holders, nm);
            for (parse::Node* s : sib)
                if (openingDerivesFrom(s, from)) return sib;
            return std::vector<parse::Node*>{};
        };
        collectScopeOpenings(children, bases[0], level);
        std::size_t fail_i = 0;                 // segment index where the walk emptied
        bool fail_beside = false;               // ...beside a class it does not derive from
        bool seg_error = false;
        // The single-segment `A:B() {}` shape defers segment 0's template
        // check to the AMBIGUITY block below: with no member B it is
        // INHERITANCE (`A : B`), where a bare template base gets its own
        // "requires a type-argument list" downstream, not the member rule.
        bool defer0 = (ch->kind == parse::Kind::kClassDef
                       && ch->qualifier.size() == 1 && binders[0].empty());
        if (!level.empty() && !defer0 && !checkSegment(0, level))
            seg_error = true;
        for (std::size_t i = 1;
             i < ch->qualifier.size() && !level.empty() && !seg_error; i++) {
            std::vector<parse::Node*> next;
            for (parse::Node* p : level)
                collectScopeOpenings(p->children, bases[i], next);
            fail_i = i;
            if (!next.empty()) {
                holders = level;                // member step: one level down
            } else if (allClasses(level)) {
                next = derivedBeside(bases[i - 1], bases[i]);   // base step: same holders
                if (next.empty())
                    for (parse::Node* s : namedIn(holders, bases[i]))
                        if (s->kind == parse::Kind::kClassDef) fail_beside = true;
            }
            level = std::move(next);
            if (!level.empty() && !checkSegment(i, level)) seg_error = true;
        }
        if (seg_error) {
            ch.reset();
            moved = true;
            continue;
        }
        // Reinterpret a single-segment `A:B() { }` as a derived class of the CURRENT
        // scope: mirror grammar's inheritance setup (base name on ->text + the unnamed
        // `_$base` slot-0 field of type A) and leave the node in place with the
        // qualifier cleared, so ordinary registration handles it as `A : B()`.
        auto asInheritance = [&]() {
            auto bp = std::make_unique<parse::Node>();
            bp->kind = parse::Kind::kParam;
            bp->name = "_$base";
            bp->file_id = ch->file_id;
            bp->tok = ch->name_tok;
            bp->name_tok = ch->name_tok;
            bp->return_type = widen::internOrNone(ch->qualifier[0]);
            ch->text = ch->qualifier[0];
            ch->params.insert(ch->params.begin(), std::move(bp));
            ch->qualifier.clear();
            ch->qualifier_toks.clear();
        };
        if (level.empty()) {
            // `A:B() { }` whose A is no local scope at all is not a qualified re-open:
            // it is the inheritance spelling (`TreeNode : MapNode<K, V>() { }` with
            // TreeNode declared in another opening or file).
            if (ch->kind == parse::Kind::kClassDef && ch->qualifier.size() == 1) {
                asInheritance();
                continue;
            }
            // A LEAF whose FIRST segment is not a local sibling may still target a
            // NAMESPACE opened in an enclosing scope (namespaces open in any scope):
            // register it into that namespace's frame in place, then drop the node. A
            // CLASS first segment is NOT accepted here — a class re-open is same-scope
            // only, so a non-local class (refine) falls through to the per-segment error.
            if (fail_i == 0 && (is_const || is_alias || is_enum)) {
                // Idempotent: relocation runs more than once over a function body
                // (resolveFunctionBody + resolveStmtList), so register the leaf once.
                if (ch->resolved_entry_id >= 0) continue;
                int seg0 = resolveName(tree, ch->qualifier[0]);
                if (seg0 >= 0
                    && tree.entries[seg0].kind == parse::EntryKind::kNamespace) {
                    int frame = resolveNamespaceSegments(tree, ch->qualifier,
                        ch->qualifier_toks, ch->global_qualified, ch->file_id, diag);
                    if (frame >= 0) registerQualifiedLeaf(tree, *ch, frame, diag);
                    // Leave the node in place (qualifier intact) so constfold folds its
                    // init; the intermediate resolve passes skip a qualified leaf.
                    continue;
                }
            }
            // Caret the SPECIFIC segment that could not be resolved (fail_i), named
            // against its parent scope — not the whole prefix as an undifferentiated
            // unit (which mis-carets and over-blames when an earlier segment is the
            // one missing).
            std::string const& seg = ch->qualifier[fail_i];
            std::string msg;
            if (fail_i == 0) {
                msg = "'" + seg + "' is not a class or namespace in scope.";
            } else if (fail_beside) {
                // Neither step holds: not a member, and the class of that name beside
                // it does not derive from it.
                msg = "'" + seg + "' is neither a member of '" + ch->qualifier[fail_i - 1]
                    + "' nor derived from it.";
            } else {
                std::string parent = ch->qualifier[0];
                for (std::size_t i = 1; i < fail_i; i++)
                    parent += ":" + ch->qualifier[i];
                msg = "'" + parent + "' has no class or namespace member '"
                    + seg + "'.";
            }
            diagnostic::report(diag,
                {ch->file_id, ch->qualifier_toks[fail_i], msg, {}});
            continue;
        }
        // The FINAL segment's base step: a CLASS opening that is no member of the
        // last level but names a class beside it deriving from it (`Ns:Base:Cls() { }`
        // with Base : Cls) re-opens THAT class — it moves to the holders (or, when
        // they are this scope, simply stays here, unqualified). The member reading
        // wins, so this fires only when the last level has no such member.
        parse::Node* base_target = nullptr;
        if (ch->kind == parse::Kind::kClassDef && allClasses(level)) {
            std::vector<parse::Node*> member;
            for (parse::Node* p : level)
                collectScopeOpenings(p->children, ch->name, member);
            if (member.empty()
                && !derivedBeside(bases.back(), ch->name).empty()) {
                if (holders.empty()) {
                    ch->qualifier.clear();
                    ch->qualifier_toks.clear();
                    continue;
                }
                base_target = holders.front();
                for (parse::Node* h : holders) {
                    std::vector<parse::Node*> m;
                    collectScopeOpenings(h->children, ch->name, m);
                    if (!m.empty()) { base_target = h; break; }
                }
            }
        }
        // AMBIGUITY: `A:B() {}` (a qualified class re-open, empty parens) is
        // token-identical to an empty-field DERIVED class `A : B() {}`. Disambiguate
        // semantically: if `A` is a CLASS that does NOT already contain a class/namespace
        // `B`, read it as INHERITANCE (B derives from A) rather than creating a nested
        // A::B. (B already an opening of A -> re-open, relocated below; A a namespace ->
        // create nested, below.) Only the single-segment `A:B` form — a multi-segment
        // path is a genuine nested-scope target.
        if (!base_target
            && ch->kind == parse::Kind::kClassDef && ch->qualifier.size() == 1
            && level.front()->kind == parse::Kind::kClassDef) {
            std::vector<parse::Node*> b_openings;
            for (parse::Node* a_open : level)
                collectScopeOpenings(a_open->children, ch->name, b_openings);
            if (b_openings.empty()) {
                asInheritance();
                continue;
            }
        }
        // The DEFERRED segment-0 template check (see defer0 above): B is a
        // member of A, so this IS the external re-open route after all — a
        // bare template qualifier gets the member rule here.
        if (!base_target && defer0 && !checkSegment(0, level)) {
            ch.reset();
            moved = true;
            continue;
        }
        parse::Node* target = base_target ? base_target : level.front();
        // A CLASS re-open joins the opening that already HOLDS the class, so it lands
        // after the primary: a namespace opened in several files (`slids` in string.slh
        // and vector.slh) would otherwise take it into an opening registered BEFORE the
        // class exists, and the re-open would become the primary.
        if (!base_target && ch->kind == parse::Kind::kClassDef)
            for (parse::Node* p : level) {
                std::vector<parse::Node*> m;
                collectScopeOpenings(p->children, ch->name, m);
                if (!m.empty()) { target = p; break; }
            }
        // An external member of a CLASS TEMPLATE (`T Vec<T>:m() { }`, binder
        // list spelled, checked + renamed above) relocates into the PATTERN's
        // children — before registration reads them — and so rides every
        // instance clone.
        // An out-of-line TEMPLATE definition relocates like any external member
        // — registration's member-template divert takes it from there. The
        // NAMESPACE flavor (`T Space:f<T>(v) { }`) is an external namespace
        // function that happens to be a template; the CLASS flavor
        // (`T Gauge:scaled<T>(T v) { }`, a PLAIN class owner) is the
        // sibling-side BODY of a header class's member-template declaration —
        // the decl/def merge in registerTemplateFunction pairs them.
        // A ctor/dtor is CLASS-only. The bare form is rejected in the parser ("A
        // constructor or destructor may only appear in a class body"); the QUALIFIED
        // spelling must not be a way around that restriction — a namespace has no
        // lifecycle. Without this the hook relocates in as a receiver-less free
        // function and codegen emits a stray top-level `@_$ctor`.
        if (is_fn && target->kind != parse::Kind::kClassDef
            && (ch->name == "_$ctor" || ch->name == "_$dtor")) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "A constructor or destructor may only appear in a class body.", {}});
            continue;
        }
        // `virtual` names a vtable slot — a namespace function has none.
        if (is_fn && ch->is_virtual && target->kind != parse::Kind::kClassDef) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "'" + ch->name + "' is not a method; only a method or the destructor "
                "can be virtual.", {}});
            continue;
        }
        if (is_fn && ch->is_deleted && target->kind != parse::Kind::kClassDef) {
            diagnostic::report(diag, {ch->file_id, ch->name_tok,
                "Only a method can be deleted.", {}});
            continue;
        }
        // The out-of-line head spelled the owner's list under its own names:
        // re-spell the member to the pattern's names (positional binding)
        // before it joins the pattern — from here it is an ordinary member.
        if (!rename.empty()) renameTypeParams(*ch, rename);
        // A method (function whose immediate scope is a class) needs the implicit
        // receiver `_$recv` of type `Class^`. A namespace/class node, or a free
        // function in a namespace, has no receiver.
        if (is_fn && target->kind == parse::Kind::kClassDef) {
            // The receiver is a SPELLING, resolved later by name — so a usurper must
            // be spelled by the name it usurped (`Data^`, which resolves to it in this
            // scope). Its own `$Data` is no entry name and would resolve to nothing.
            std::string const& recv_name =
                target->is_usurper ? target->text : target->name;
            ch->params.insert(ch->params.begin(),
                parse::makeReceiverParam(widen::internOrNone(recv_name + "^"),
                                         ch->file_id, ch->name_tok));
            ch->out_of_line = true;   // a re-open for the virtual rules (validateVirtualClass)
        }
        ch->qualifier.clear();
        ch->qualifier_toks.clear();
        target->children.push_back(std::move(ch));   // leaves a null slot behind
        moved = true;
    }
    if (moved)
        children.erase(std::remove(children.begin(), children.end(), nullptr),
                       children.end());
    // Every opening has arrived — vet what the refinements contain, BEFORE the caller
    // registers them (a refined ctor otherwise trips the lifecycle-pairing rules first
    // and buries the real reason). Vetting marks each usurper, so the second relocation
    // pass over a function body reports nothing twice.
    if (runtime_scope) checkUsurpers(tree, children, diag);
}

// Does this subtree open the global scope itself (a `global;` at any depth, NOT
// crossing into a nested function)? If not, desugar auto-inserts one over all of main.
bool subtreeOpensGlobalScope(parse::Node const& n) {
    if (n.kind == parse::Kind::kGlobalScopeStmt) return true;
    if (n.kind == parse::Kind::kFunctionDef
        || n.kind == parse::Kind::kFunctionDecl) return false;   // its own scope
    for (auto const& c : n.children)
        if (c && subtreeOpensGlobalScope(*c)) return true;
    return false;
}

// The `global;` REGION check over main's body. `active` is inherited into children and
// advanced across SIBLINGS — a `global;` opens the rest of its block AND everything
// nested in that rest — but is passed BY VALUE, so it does not leak out of a block.
//   - a global USE (an ident / assign target resolving to a kGlobalVar) while inactive
//     is "outside the global scope"
//   - a second `global;` while already active is a double instantiation
// A nested function is a separate scope (skipped): its global uses run during the
// scope dynamically, like a lazy group's ctor.
void checkGlobalRegion(parse::Tree& tree, parse::Node& n, bool active,
                       diagnostic::Sink& diag) {
    if (n.resolved_entry_id >= 0
        && tree.entries[n.resolved_entry_id].kind == parse::EntryKind::kGlobalVar
        && !active) {
        diagnostic::report(diag, {n.file_id, n.tok,
            "A global variable is accessed outside the 'global;' scope.", {}});
    }
    bool local = active;
    for (auto& c : n.children) {
        if (!c) continue;
        if (c->kind == parse::Kind::kFunctionDef
            || c->kind == parse::Kind::kFunctionDecl) continue;
        if (c->kind == parse::Kind::kGlobalScopeStmt) {
            if (local)
                diagnostic::report(diag, {c->file_id, c->tok,
                    "A second 'global;' — the global scope is already open.", {}});
            local = true;
            continue;
        }
        checkGlobalRegion(tree, *c, local, diag);
    }
}

// Explode anonymous global groups (`global (a=…, b=…) {…}`, an EMPTY-name is_global
// namespace) BEFORE registration: splice each group's members into its enclosing scope,
// so they register through the ordinary bare-global path — reached bare / via `::` at
// file scope, `Enclosing:member` in a namespace. A named group keeps its namespace
// (`name:member`); only the name-less form is dissolved.
//
// A STATIC anon group (empty body) just splices its members. A LAZY anon group (with a
// ctor/dtor) has no namespace to anchor its shared lifetime, so it is DISSOLVED: its
// members splice into the enclosing scope as bare siblings, and its ctor/dtor move into
// a GENERATED plain namespace of the enclosing scope (`$glazy<id>`) — a receiver-less
// home whose function bodies resolve the members bare UP the frame chain (works at
// file / namespace / class scope alike). Members and ctor/dtor share a fresh group id;
// collectGlobals rebuilds the shared lazy GlobalGroup from it.
void explodeAnonGlobalGroups(parse::Node& scope, int& gid_counter) {
    for (auto& c : scope.children)
        if (c) explodeAnonGlobalGroups(*c, gid_counter);
    bool any = false;
    for (auto& c : scope.children)
        if (c && c->kind == parse::Kind::kNamespaceDecl && c->is_global
            && c->name.empty()) { any = true; break; }
    if (!any) return;
    std::vector<std::unique_ptr<parse::Node>> flat;
    for (auto& c : scope.children) {
        if (!(c && c->kind == parse::Kind::kNamespaceDecl && c->is_global
              && c->name.empty())) {
            flat.push_back(std::move(c));
            continue;
        }
        bool lazy = false;
        for (auto& m : c->children)
            if (m && m->kind == parse::Kind::kFunctionDef
                && (m->name == "_$gctor" || m->name == "_$gdtor")) { lazy = true; break; }
        if (!lazy) {
            // A hook-less anon group is still ONE group: its members share a gate so
            // touching any compound member constructs them all. Tag members with a fresh
            // gid (no ctor/dtor bodies, so no `$glazy` home is generated); desugar
            // decides which are gated vs static, and drops a purely-scalar group.
            int gid = gid_counter++;
            for (auto& m : c->children) {
                if (!m) continue;
                if (m->kind == parse::Kind::kVarDeclStmt) m->global_group_id = gid;
                flat.push_back(std::move(m));   // dissolve into enclosing scope
            }
            continue;
        }
        int gid = gid_counter++;
        auto genns = std::make_unique<parse::Node>();
        genns->kind = parse::Kind::kNamespaceDecl;
        genns->name = "$glazy" + std::to_string(gid);
        genns->file_id = c->file_id;
        genns->tok = c->tok;
        genns->name_tok = c->name_tok;
        for (auto& m : c->children) {
            if (!m) continue;
            if (m->kind == parse::Kind::kFunctionDef) {
                m->name = (m->name == "_$gctor" ? "_$glazyctor_" : "_$glazydtor_")
                          + std::to_string(gid);
                m->name_tok = c->name_tok;
                m->global_group_id = gid;
                genns->children.push_back(std::move(m));
            } else if (m->kind == parse::Kind::kVarDeclStmt) {
                m->global_group_id = gid;
                flat.push_back(std::move(m));   // dissolve into enclosing scope
            }
        }
        flat.push_back(std::move(genns));
    }
    scope.children = std::move(flat);
}

// `recv^.field` — the field of a receiver/argument pointer, as a source-level lvalue
// (a kFieldExpr over a kDerefExpr over the param ident). resolve/classify resolve the
// names and types like any hand-written access.
std::unique_ptr<parse::Node> makeRecvFieldAccess(std::string const& recv,
                                                 std::string const& field,
                                                 int file, int tok) {
    auto id = std::make_unique<parse::Node>();
    id->kind = parse::Kind::kIdentExpr;
    id->name = recv;
    id->file_id = file; id->tok = tok; id->name_tok = tok;
    auto deref = std::make_unique<parse::Node>();
    deref->kind = parse::Kind::kDerefExpr;
    deref->file_id = file; deref->tok = tok;
    deref->children.push_back(std::move(id));
    auto fld = std::make_unique<parse::Node>();
    fld->kind = parse::Kind::kFieldExpr;
    fld->name = field;
    fld->file_id = file; fld->tok = tok; fld->name_tok = tok;
    fld->children.push_back(std::move(deref));
    return fld;
}

// True iff the class frame already DECLARES a user same-type operator `opname`
// (signature `(Self^)`), which shadows the synthesized default.
bool classHasUserSelfOp(parse::Tree const& tree, int frame,
                        std::string const& opname, widen::TypeRef cstrip) {
    for (parse::Entry const& e : tree.entries) {
        if (e.kind != parse::EntryKind::kFunction || e.owner_ns_frame != frame
            || e.name != opname || e.param_types.size() != 2)
            continue;
        widen::TypeRef p = widen::strip(e.param_types[1]);
        if (widen::form(p) != widen::Type::Form::kPointer) continue;
        if (widen::deepStrip(widen::get(p).pointee) == widen::deepStrip(cstrip))
            return true;
    }
    return false;
}

// Synthesize the default same-type transfer operators — op=(Self^) copy, op<--(Self^)
// move, op<-->(Self^) swap — for every class that does not DECLARE one (a user op
// shadows). They are REAL methods (a kFunctionDef + a kFunction entry in the class
// frame), so findClassOperator finds them like any operator and every copy/move/swap
// site dispatches them uniformly — no bespoke default path anywhere. Each body is
// by-slot iterative and recursive: one statement per field, `_$recv^.fi OP _$src^.fi`,
// which classify dispatches to THAT field's op — a class field recurses into its own
// synthesized op, a primitive/pointer leaf bottoms out at a plain store/move/swap. The
// vtable ptr is not a field, so it is never transferred; a base subobject (`_$base`,
// slot 0) IS a field, so it transfers via the base's op. Runs after the TYPES phase
// (fields + all user ops — including re-open members — registered) and before body
// resolution, so resolveScopeBodies + classify + desugar + codegen process the
// synthesized bodies exactly like user methods.
void synthesizeClassTransferOps(parse::Tree& tree, parse::Node& cnode,
                                diagnostic::Sink& diag) {
    if (cnode.resolved_entry_id < 0) return;
    parse::Entry const& ce = tree.entries[cnode.resolved_entry_id];
    widen::TypeRef cstrip = widen::strip(ce.slids_type);
    int frame = ce.ns_frame_id;
    auto itc = tree.classes.find(cstrip);
    if (itc == tree.classes.end()) return;
    // src_mutable: move / swap MUTATE the source (null it / exchange), so their pointer
    // param must be `mutable` (opts out of the by-pointer-to-const munge); copy reads a
    // const source.
    struct OpSpec { char const* name; parse::Kind stmt; bool src_mutable; };
    OpSpec const ops[] = {
        {"op=",    parse::Kind::kStoreStmt, false},
        {"op<--",  parse::Kind::kMoveStmt,  true},
        {"op<-->", parse::Kind::kSwapStmt,  true},
    };
    widen::TypeRef voidTy = widen::internOrNone("void");
    int file = cnode.file_id, tok = cnode.name_tok;
    widen::TypeRef selfPtr = widen::internPointer(cstrip);   // `C^`
    // Capture the field-name list BEFORE minting (addEntry / intern can move; the
    // ClassInfo ref could dangle — copy the names out).
    std::vector<std::string> fields = itc->second.field_names;
    for (OpSpec const& op : ops) {
        // Idempotent: classHasUserSelfOp matches a user OR an already-synthesized op, so
        // re-running this on the same class (or a class reached by two drivers) is a no-op.
        if (classHasUserSelfOp(tree, frame, op.name, cstrip)) continue;
        // A by-value field (the base included) that lacks this transfer denies it to the
        // class: the default is minted DELETED — an entry with no body, so a use finds it
        // and errors instead of falling through to a base's operator. Not an error here:
        // a class nobody copies need not be copyable.
        std::vector<parse::DeletedHop> trail;
        int denied = parse::deletedTransfer(tree, cstrip, op.name, &trail);
        if (denied >= 0) {
            parse::ClassInfo const& info = tree.classes.at(cstrip);
            // An importer of an INCOMPLETE header class cannot see the field, and would
            // call an operator that is never emitted: the header has to say it. (A template
            // flavor cannot — its header is one spelling for every flavor.)
            int k = trail.empty() ? -1 : trail.front().field;
            parse::Node const* p = k >= 0 && k < (int)info.field_params.size()
                ? info.field_params[k] : nullptr;
            if (p && info.declared_incomplete && fileIsImported(tree, info.def_file_id)
                && !fileIsImported(tree, p->file_id)
                && info.name.find('<') == std::string::npos) {
                std::string word = std::string(op.name) == "op=" ? "copyable"
                    : std::string(op.name) == "op<--" ? "movable" : "swappable";
                diagnostic::report(diag, {p->file_id, p->name_tok,
                    "Private field '" + p->name + "' makes class '" + info.name
                    + "' not " + word + "; its header must declare '" + op.name + "("
                    + (op.src_mutable ? "mutable " : "") + info.name
                    + "^ rhs) = delete;'.",
                    {{info.def_file_id, info.def_tok, "class declared here"},
                     {tree.entries[denied].file_id, tree.entries[denied].tok,
                      "deleted here"}}});
            }
            parse::Entry e;
            e.kind = parse::EntryKind::kFunction;
            e.name = op.name;
            e.slids_type = voidTy;
            e.param_types = {selfPtr, selfPtr};
            e.synthesized = true;
            e.is_deleted = true;
            e.file_id = file;
            e.tok = tok;
            e.owner_ns_frame = frame;
            parse::addEntry(tree, std::move(e));
            continue;
        }
        auto fn = std::make_unique<parse::Node>();
        fn->kind = parse::Kind::kFunctionDef;
        fn->name = op.name;
        fn->file_id = file; fn->tok = tok; fn->name_tok = tok;
        fn->return_type = voidTy;
        fn->params.push_back(parse::makeReceiverParam(selfPtr, file, tok));
        auto src = std::make_unique<parse::Node>();
        src->kind = parse::Kind::kParam;
        src->name = "_$src";
        src->file_id = file; src->tok = tok; src->name_tok = tok;
        src->return_type = selfPtr;
        src->is_mutable = op.src_mutable;
        fn->params.push_back(std::move(src));
        for (std::string const& f : fields) {
            auto st = std::make_unique<parse::Node>();
            st->kind = op.stmt;
            st->file_id = file; st->tok = tok;
            st->children.push_back(makeRecvFieldAccess("_$recv", f, file, tok));
            st->children.push_back(makeRecvFieldAccess("_$src", f, file, tok));
            fn->children.push_back(std::move(st));
        }
        parse::Entry e;
        e.kind = parse::EntryKind::kFunction;
        e.name = op.name;
        e.slids_type = voidTy;
        e.param_types = {selfPtr, selfPtr};
        e.defined = true;
        e.synthesized = true;
        e.def_file_id = file;
        e.def_tok = tok;
        e.owner_ns_frame = frame;
        fn->resolved_entry_id = parse::addEntry(tree, std::move(e));
        cnode.children.push_back(std::move(fn));
    }
}

// THE ANCHORED PREFIX of an opaque class: the number of leading fields an IMPORTER can
// see, i.e. the ones declared in the HEADER, before the first field the completing re-open
// supplied. It is the one number the two TUs split construction on — the SITE fills
// [0, k) and @C__$ctor fills [k, n) — so both must compute it identically, and they do,
// because it is a property of the HEADER and not of the viewer: an importer's whole field
// list IS the prefix (its completion was stripped), and the completer counts the leading
// run whose declaring `kParam` sits in the imported header. A class with no `...` has no
// completion, so every field is anchored.
int anchoredPrefixCount(parse::Tree const& tree, parse::ClassInfo const& info) {
    std::size_t k = 0;
    for (; k < info.field_params.size(); k++) {
        parse::Node const* p = info.field_params[k];
        // A loaded template source is imported too, but its fields are the
        // completion's, not the header's prefix.
        if (!p || !fileIsImported(tree, p->file_id)
            || fileIsTemplateSource(tree, p->file_id)) break;
    }
    return static_cast<int>(k);
}

// Synthesize @C__$ctor — the COMPLETE constructor of an OPAQUE class (one declared
// incomplete in a header, completed by its sibling `.sl`). An importer sees the class as
// opaque: it knows the class exists and can name its methods, but not its fields, size, or
// offsets, so it cannot construct one itself. The completer — the only TU with the layout —
// exports @C__$ctor, which fully default-constructs an object at a caller-provided address.
//
// The body is a PLACEMENT NEW into the receiver pointer: `new(_$recv) C`. That reuses THE
// construction funnel wholesale — classifyClassInit fills every field with its author
// default, else zero, recursing into class / array / tuple fields, and emitConstructHooks
// runs the ctor hooks (which, for an opaque class, dispatch to @C__$pctor). So the exact
// same rules a normal `C c;` site obeys apply here; nothing is re-derived by hand. Only the
// completer (kDefine) synthesizes it; a `.sl`-local incomplete class is never opaque.
//
// It is a METHOD whose receiver IS the object (`void @C__$ctor(ptr %o)` — one pointer, the
// storage to construct into), matching the call emitConstructHooks makes at an importer.
void synthesizeOpaqueCtor(parse::Tree& tree, parse::Node& cnode,
                          diagnostic::Sink& diag) {
    (void)diag;
    if (cnode.resolved_entry_id < 0) return;
    parse::Entry const& ce = tree.entries[cnode.resolved_entry_id];
    widen::TypeRef cstrip = widen::strip(ce.slids_type);
    if (!widen::slidOpaque(cstrip)) return;
    if (widen::slidLinkage(cstrip) != widen::Type::Linkage::kDefine) return;
    int frame = ce.ns_frame_id;
    // Idempotent: a class reached by two drivers (primary + re-open) must synth once.
    for (parse::Entry const& e : tree.entries)
        if (e.kind == parse::EntryKind::kFunction && e.owner_ns_frame == frame
            && e.name == "_$octor")
            return;
    widen::TypeRef voidTy = widen::internOrNone("void");
    widen::TypeRef voidPtr = widen::internOrNone("void^");   // buffer ptr for placement
    widen::TypeRef selfPtr = widen::internPointer(cstrip);   // `C^`
    int file = cnode.file_id, tok = cnode.name_tok;
    auto ident = [&](std::string nm) {
        auto n = std::make_unique<parse::Node>();
        n->kind = parse::Kind::kIdentExpr;
        n->name = std::move(nm);
        n->file_id = file; n->tok = tok; n->name_tok = tok;
        return n;
    };
    auto fn = std::make_unique<parse::Node>();
    fn->kind = parse::Kind::kFunctionDef;
    fn->name = "_$octor";
    fn->file_id = file; fn->tok = tok; fn->name_tok = tok;
    fn->return_type = voidTy;
    fn->params.push_back(parse::makeReceiverParam(selfPtr, file, tok));
    // void^ _p = _$recv;   (a placement address must be a buffer pointer; C^ converts)
    auto decl = std::make_unique<parse::Node>();
    decl->kind = parse::Kind::kVarDeclStmt;
    decl->name = "_p";
    decl->file_id = file; decl->tok = tok; decl->name_tok = tok;
    decl->return_type = voidPtr;
    decl->children.push_back(ident("_$recv"));
    fn->children.push_back(std::move(decl));
    // _p = new(_p) C;      (placement construct AT _p; result discarded back into _p, so _p
    // is read — no unused-variable halt — and the object is default-built + hooked in place)
    auto newx = std::make_unique<parse::Node>();
    newx->kind = parse::Kind::kNewExpr;
    newx->return_type = cstrip;
    newx->file_id = file; newx->tok = tok; newx->name_tok = tok;
    newx->children.push_back(nullptr);        // [0] array size — single object
    newx->children.push_back(ident("_p"));    // [1] placement address
    newx->children.push_back(nullptr);        // [2] ctor args — none => all defaults
    // ...except the ANCHORED PREFIX, which the SITE already stored: an importer fills the
    // fields it can see and then calls this symbol for the rest. Filling them again here
    // would overwrite the values the site placed — the hooks below must see what was
    // passed, not the defaults. k == 0 (an all-private class) fills everything, as before.
    {
        auto ci = tree.classes.find(cstrip);
        if (ci != tree.classes.end())
            newx->fill_from_slot = anchoredPrefixCount(tree, ci->second);
    }
    auto asn = std::make_unique<parse::Node>();
    asn->kind = parse::Kind::kAssignStmt;
    asn->name = "_p";
    asn->file_id = file; asn->tok = tok; asn->name_tok = tok;
    asn->children.push_back(std::move(newx));
    fn->children.push_back(std::move(asn));
    parse::Entry e;
    e.kind = parse::EntryKind::kFunction;
    e.name = "_$octor";
    e.slids_type = voidTy;
    e.param_types = {selfPtr};
    e.defined = true;
    e.synthesized = true;
    e.def_file_id = file;
    e.def_tok = tok;
    e.owner_ns_frame = frame;
    fn->resolved_entry_id = parse::addEntry(tree, std::move(e));
    cnode.children.push_back(std::move(fn));
}

// ---- Template instantiation (called from classify) ---------------------------

// Deep copy of a pristine (parse-stage) subtree — now parse::cloneNode (the
// param-default fill in classify clones too); this alias keeps the local name.
static std::unique_ptr<parse::Node> cloneDeep(parse::Node const& n) {
    return parse::cloneNode(n);
}

static widen::TypeRef firstLocalArg(parse::Tree& tree,
                                    std::vector<widen::TypeRef> const& args);
static bool anyArgLocal(parse::Tree& tree,
                        std::vector<widen::TypeRef> const& args);
static bool requirePrivateInstanceSource(parse::Tree& tree, int tmpl_entry_id,
                                         std::vector<widen::TypeRef> const& args,
                                         int use_file, int use_tok,
                                         diagnostic::Sink& diag);

// THE CONVENTION OF CONVENIENCE (canon tmpl_function.sl): a parameter whose
// PATTERN type is a BARE template type parameter (`T v`) passes by value when
// T binds a primitive (or reference — references are primitives) and as
// `(const T)^` otherwise — mungeParamType's array model, extended. Detection
// is spelling-based, at the pattern: EXACTLY a type-parameter name, no
// suffix / qualifier — a concrete class param (`Gauge v`) keeps the plain
// rejection. Uniform across every template kind and nesting (fn, method,
// class-template methods, member templates — no exceptions).
bool isBareTypeParam(widen::TypeRef t, std::vector<std::string> const& names) {
    if (t == widen::kNoType) return false;
    if (widen::form(t) != widen::Type::Form::kSlid) return false;
    std::string const& n = widen::get(t).name;
    for (auto const& p : names) {
        if (p == n) return true;
    }
    return false;
}

// The ARITY RANGE of a template pattern: [required, total] USER parameters
// (`_$recv` excluded). ARITY-ONLY OVERLOADING: same-name templates in one
// scope are legal iff their ranges are DISJOINT — a call's argument count
// then selects exactly one candidate, and no type-based ranking is needed.
void templateArityRange(parse::Tree const& tree, int tid, int& lo, int& hi) {
    lo = 0;
    hi = 0;
    auto it = tree.templates.find(tid);
    if (it == tree.templates.end() || !it->second.def) return;
    for (auto const& p : it->second.def->params) {
        if (!p || p->name == "_$recv") continue;
        hi++;
        if (p->children.empty()) lo++;   // no default -> required
    }
}

// The same-scope template SIBLING whose arity range admits `nargs` — the
// entry itself when it fits, a same-name sibling otherwise, -1 when none
// does. The selection half of arity-only overloading; shared by the free-
// call retarget (resolveCallTarget), classify's method funnel, and the
// --instantiate demand loop.
int retargetTemplateByArity(parse::Tree const& tree, int tid,
                            std::size_t nargs) {
    parse::Entry const& e = tree.entries[tid];
    for (std::size_t id = 0; id < tree.entries.size(); id++) {
        parse::Entry const& c = tree.entries[id];
        if (c.kind != parse::EntryKind::kFunction || !c.is_template
            || !c.tmpl_args.empty()   // an instance shares its template's name
            || c.name != e.name
            || c.owner_ns_frame != e.owner_ns_frame
            || c.parent_frame_id != e.parent_frame_id) continue;
        int lo, hi;
        templateArityRange(tree, (int)id, lo, hi);
        if ((int)nargs >= lo && (int)nargs <= hi) return (int)id;
    }
    return -1;
}

int instantiateTemplate(parse::Tree& tree, int tmpl_entry_id,
                        std::vector<widen::TypeRef> const& args,
                        int file_id, int tok, diagnostic::Sink& diag,
                        bool& created, parse::Node*& instance_node) {
    created = false;
    instance_node = nullptr;
    auto it = tree.templates.find(tmpl_entry_id);
    if (it == tree.templates.end()) return -1;
    parse::TemplateInfo& ti = it->second;
    auto memo = ti.instances.find(args);
    if (memo != ti.instances.end()) return memo->second;
    if (!ti.snapshot_taken) return -1;   // registration errored upstream

    // MODE (the class twin's rule): a HEADER-declared template's flavor is
    // AGGREGATED (all args header-visible: a declaration-only instance here,
    // defined by the instantiation stage) or INLINE (a LOCAL arg: the
    // body clones from the loaded template source, emitted internal — nobody
    // else can). The sibling — and a TU-local template — defines as before.
    bool header_tmpl =
        fileIsImported(tree, tree.entries[tmpl_entry_id].file_id);
    bool here_sibling =
        fileIsSibling(tree, tree.entries[tmpl_entry_id].file_id);
    bool inline_local = header_tmpl && !here_sibling && anyArgLocal(tree, args);
    bool declare_only = header_tmpl && !here_sibling && !inline_local;
    if (inline_local
        && !requirePrivateInstanceSource(tree, tmpl_entry_id, args, file_id, tok, diag))
        return -1;
    if (inline_local && ti.def->kind != parse::Kind::kFunctionDef) {
        diagnostic::report(diag, {file_id, tok,
            "Instantiating '" + parse::templateName(tree, tmpl_entry_id)
            + "' with a local type needs its template source (the .sl beside "
            "its header), which was not found.", {}});
        return -1;
    }

    // Save the caller's transient scope state (empty at classify time; mid-pipeline
    // values during a chained instantiation), install the definition-point snapshot.
    auto sv_frames = std::move(tree.frame_id_stack);
    auto sv_starts = std::move(tree.frame_entries_start_stack);
    auto sv_live   = std::move(tree.live_entry_ids);
    auto sv_ns     = std::move(tree.open_ns_frames);
    auto sv_init   = std::move(tree.initialized_locals);
    auto sv_arrays = std::move(tree.assigned_arrays);
    auto sv_checks = std::move(tree.nested_call_checks);
    auto sv_class  = std::move(tree.current_class_name);
    auto sv_base   = std::move(tree.current_base_name);
    auto sv_self   = std::move(tree.tmpl_self_stack);
    tree.frame_id_stack = ti.frame_id_stack;
    tree.frame_entries_start_stack = ti.frame_entries_start_stack;
    tree.live_entry_ids = ti.live_entry_ids;
    tree.open_ns_frames = ti.open_ns_frames;
    tree.initialized_locals = ti.initialized_locals;
    tree.assigned_arrays = ti.assigned_arrays;
    tree.current_class_name = ti.current_class_name;
    tree.current_base_name = ti.current_base_name;
    tree.tmpl_self_stack = ti.tmpl_self_stack;   // a class-template flavor's member
                                                 //   pattern re-enters with its bare-
                                                 //   name redirect live (recv, self)
    tree.nested_call_checks.clear();

    // A frame binding each type parameter as a transparent alias to its bound type —
    // the clone's `T`s then resolve exactly like any aliased type.
    parse::pushFrame(tree);
    for (std::size_t i = 0; i < ti.def->type_params.size() && i < args.size(); i++) {
        parse::Entry a;
        a.kind = parse::EntryKind::kAlias;
        a.name = ti.def->type_params[i];
        a.slids_type = args[i];
        a.file_id = ti.def->file_id;
        a.tok = ti.def->name_tok;
        parse::addEntry(tree, std::move(a));
    }
    // SPECIALIZATION binders derive from the bound T: the array element type
    // binds as a transparent alias, each array size — and a tuple's arity — as
    // an `intptr` constant (pre-captured, so constfold substitutes it into the
    // clone's dims and body like any named constant).
    if (ti.def->spec && !args.empty()) {
        widen::TypeRef T = canonSetType(args[0]);
        auto bindConst = [&](std::string const& name, long long v) {
            if (name.empty()) return;
            parse::Entry c;
            c.kind = parse::EntryKind::kConst;
            c.name = name;
            c.slids_type = widen::intern("intptr");
            c.const_strong_type = c.slids_type;
            c.literal_text = std::to_string(v);
            c.literal_kind = parse::Kind::kIntLiteral;
            c.file_id = ti.def->file_id;
            c.tok = ti.def->name_tok;
            parse::addEntry(tree, std::move(c));
        };
        parse::SpecConstraint const& sp = *ti.def->spec;
        if (sp.kind == parse::SpecConstraint::K::kArray
            && widen::form(T) == widen::Type::Form::kArray) {
            widen::TypeRef elem = widen::get(T).elem;
            std::vector<int> dims = widen::get(T).dims;
            if (!sp.elem_binder.empty()) {
                parse::Entry a;
                a.kind = parse::EntryKind::kAlias;
                a.name = sp.elem_binder;
                a.slids_type = elem;
                a.file_id = ti.def->file_id;
                a.tok = ti.def->name_tok;
                parse::addEntry(tree, std::move(a));
            }
            for (std::size_t i = 0;
                 i < sp.dim_binders.size() && i < dims.size(); i++)
                bindConst(sp.dim_binders[i], dims[i]);
        } else if (sp.kind == parse::SpecConstraint::K::kTuple
                   && widen::form(T) == widen::Type::Form::kTuple) {
            bindConst(sp.arity_binder,
                      (long long)widen::get(T).slots.size());
        }
    }

    // Clone the pristine definition; the clone is an ORDINARY function from here on.
    auto clone = cloneDeep(*ti.def);
    clone->type_params.clear();
    clone->type_param_toks.clear();
    // The convention of convenience: flag each param the PATTERN spelled as a
    // bare template type parameter — the template's own list, plus any
    // ENCLOSING class template's (a flavor's member template spells the outer
    // T bare; the snapshot records its enclosing instantiations).
    {
        std::vector<std::string> tp_names = ti.def->type_params;
        for (auto const& sf : ti.tmpl_self_stack) {
            auto eti = tree.templates.find(sf.tmpl_entry);
            if (eti != tree.templates.end() && eti->second.def) {
                for (auto const& n : eti->second.def->type_params)
                    tp_names.push_back(n);
            }
        }
        for (std::size_t i = 0;
             i < clone->params.size() && i < ti.def->params.size(); i++) {
            if (clone->params[i] && ti.def->params[i]
                && isBareTypeParam(ti.def->params[i]->return_type, tp_names))
                clone->params[i]->tmpl_value_param = true;
        }
        // A param spelled through the constraint's binders (`(A arg[N])`) IS
        // the constrained T — substitute the BOUND type directly (concrete
        // dims and all), so the spelling needs no per-instance dim bake. The
        // binder entries above still serve the body's uses of A / N.
        if (ti.def->spec && !ti.def->spec->elem_binder.empty()
            && !args.empty()) {
            for (auto& p : clone->params) {
                if (p && p->return_type != widen::kNoType
                    && !findUnknownLeafNamed(p->return_type,
                           {ti.def->spec->elem_binder}).empty()) {
                    p->return_type = canonSetType(args[0]);
                    p->dim_exprs.clear();
                }
            }
        }
    }
    // An AGGREGATED flavor keeps the signature, sheds the body (the loaded
    // template source supplied one): declaration-only here.
    if (declare_only && clone->kind == parse::Kind::kFunctionDef) {
        clone->kind = parse::Kind::kFunctionDecl;
        clone->children.clear();
    }

    // Register the instance entry — the clone's signature types resolve through the
    // type-parameter alias frame.
    if (clone->return_type != widen::kNoType)
        resolveDeclType(tree, clone->return_type, clone->file_id, clone->tok, diag);
    std::vector<widen::TypeRef> ptypes;
    int nreq = 0;
    bool seen_default = false;
    for (auto& p : clone->params) {
        if (!p) continue;
        if (!p->children.empty()) seen_default = true;
        else if (!seen_default) nreq++;
        if (p->return_type != widen::kNoType)
            resolveDeclType(tree, p->return_type, p->file_id, p->tok, diag);
        ptypes.push_back(p->return_type);
    }
    parse::Entry e;
    e.kind = parse::EntryKind::kFunction;
    e.name = clone->name;
    e.slids_type = clone->return_type;
    e.param_types = std::move(ptypes);
    e.param_mutables = paramMutables(*clone);
    e.num_required = nreq;
    e.file_id = tree.entries[tmpl_entry_id].file_id;
    e.tok = tree.entries[tmpl_entry_id].tok;
    e.defined = true;
    e.tmpl_args = args;
    e.def_file_id = ti.def->file_id;
    e.def_tok = ti.def->name_tok;
    int iid = parse::addEntry(tree, std::move(e));
    // The instance is reached ONLY through resolved_entry_id stamps, never by name
    // — drop it from the live set, or a recursive call in the body would resolve
    // to THIS instance instead of the template and pin T to this binding (wrong
    // whenever the recursion re-binds, e.g. `deeper(^p)` needing T^).
    tree.live_entry_ids.pop_back();
    // The instance LIVES where its template does — the overload-candidate filters
    // and symbolFor's nested-vs-file test read these scope fields.
    tree.entries[iid].parent_frame_id = tree.entries[tmpl_entry_id].parent_frame_id;
    tree.entries[iid].owner_ns_frame = tree.entries[tmpl_entry_id].owner_ns_frame;
    clone->resolved_entry_id = iid;
    // Memo BEFORE the body resolves, so a self-recursive call inside lands here.
    ti.instances[args] = iid;

    if (clone->kind == parse::Kind::kFunctionDef) {
        // An inline-local body resolves under the private-name diagnostic
        // context: a reference to a name the template-source strip dropped
        // reports the full cross-TU chain at THIS use site.
        if (inline_local)
            tree.inline_inst_ctx.push_back(
                {tmpl_entry_id, file_id, tok, firstLocalArg(tree, args)});
        resolveFunctionBody(tree, *clone, diag, /*nested=*/ti.nested);
        if (inline_local) tree.inline_inst_ctx.pop_back();
        mungeParamTypes(tree, *clone, diag);
        // An INLINE-local flavor is this TU's own function: re-home the entry
        // to the root file so the linkage decision (declared-in-header ->
        // external) reads it as file-local — emitted `define internal`. The
        // flag is the METHOD carve-out: a member instance's linkage follows
        // its OWNER class (declare-only here), and liftMember overrides that
        // for a flavor nobody else can spell.
        if (inline_local) {
            tree.entries[iid].file_id = 0;
            tree.entries[iid].tu_local_instance = true;
        }
    } else {
        // A DECLARATION-ONLY instance: the pattern is a header's bodyless
        // template declaration and this TU is a consumer — the body is
        // emitted by the instantiation stage. The entry
        // becomes an external declaration (munged, so the extern signature
        // matches the definition's); the node splices as a plain kFunctionDecl
        // and codegen `declare`s it on use.
        mungeParamTypes(tree, *clone, diag);
        tree.entries[iid].defined = false;
        tree.entries[iid].is_external = true;
    }

    parse::popFrame(tree);
    tree.frame_id_stack = std::move(sv_frames);
    tree.frame_entries_start_stack = std::move(sv_starts);
    tree.live_entry_ids = std::move(sv_live);
    tree.open_ns_frames = std::move(sv_ns);
    tree.initialized_locals = std::move(sv_init);
    tree.assigned_arrays = std::move(sv_arrays);
    tree.nested_call_checks = std::move(sv_checks);
    tree.current_class_name = std::move(sv_class);
    tree.current_base_name = std::move(sv_base);
    tree.tmpl_self_stack = std::move(sv_self);

    // Park the instance for the end-of-classify splice into its host list; hand the
    // caller the node for the remaining stages (constfold + classify).
    instance_node = clone.get();
    tree.pending_tmpl_instances.push_back({ti.host_list, ti.def, std::move(clone)});
    created = true;
    return iid;
}

// ---- CLASS-template instantiation (from resolveTypeRef / the construction arm) --
//
// The instance's NAME/TYPES/needs phases run HERE, at the triggering use — the
// caller needs a complete TYPE in hand (layout, sizeof, hooks). The BODY phase
// defers: during resolve, to the end-of-resolve drain (file-scope visibility is
// complete there); after resolve (a use inside a function template's body,
// instantiated at classify), it runs synchronously — everything is registered by
// then — and classify runs the late stages over the node.
//
// The instantiation frame binds each T as a transparent alias AND the template's
// own bare name as an alias to the instance type — the receiver (`Vec^`), a
// self-typed member, and a recursive `Vec<T>` in the body all resolve through
// them. The instance is NAMED by its canonical spelling (`Vec<int>`, resolved
// args); widen::classSymbol sanitizes that name for LLVM symbols.

// Bind the T aliases in the CURRENT frame. (The template's OWN name is NOT
// aliased — it resolves to the template entry and the tmpl_self_stack redirects
// it to the instance. An alias would shadow the template and break a recursive
// `Node<T>` use inside the body, which must reach the kTmplUse machinery.)
// ---- The LISTLESS flavor (`TClass<>`) ----------------------------------------

// True when `name` appears as a whole identifier inside `s` (a base spelling or
// an absorbed qualifier segment like "Kit<T>") — bounded by non-identifier
// characters, so `T` matches in "Kit<T>" but not in "Tail".
bool spellingMentions(std::string const& s, std::string const& name) {
    auto isIdent = [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')
            || (ch >= '0' && ch <= '9') || ch == '_' || ch == '$';
    };
    for (std::size_t p = s.find(name); p != std::string::npos;
         p = s.find(name, p + 1)) {
        bool lb = p == 0 || !isIdent(s[p - 1]);
        bool rb = p + name.size() >= s.size() || !isIdent(s[p + name.size()]);
        if (lb && rb) return true;
    }
    return false;
}

// Does this member's subtree reach any of `names` — a type leaf, an identifier
// use, a qualifier segment, a nested class's base spelling? A subtree that
// RE-LISTS a name in its own template list SHADOWS it (the innermost binding
// wins), so the name drops for that subtree. NAME-BASED and so conservative:
// a coincidental re-use of a stripped name reads as a dependency (the member
// strips, and its uses get the listless remedy — never a definition-site error).
bool memberDependsOn(parse::Node const& n, std::vector<std::string> const& names) {
    std::vector<std::string> active;
    for (auto const& nm : names) {
        bool shadowed = false;
        for (auto const& own : n.type_params) if (own == nm) shadowed = true;
        if (!shadowed) active.push_back(nm);
    }
    if (active.empty()) return false;
    if (n.return_type != widen::kNoType
        && !findUnknownLeafNamed(n.return_type, active).empty()) return true;
    for (auto t : n.tmpl_args)
        if (t != widen::kNoType && !findUnknownLeafNamed(t, active).empty())
            return true;
    for (auto const& nm : active) {
        if (n.name == nm) return true;
        if (n.kind == parse::Kind::kClassDef && spellingMentions(n.text, nm))
            return true;   // the base spelling (`VW<S> : HV<S>`)
        for (auto const& q : n.qualifier)
            if (spellingMentions(q, nm)) return true;
    }
    for (auto const& ch : n.children)
        if (ch && memberDependsOn(*ch, active)) return true;
    for (auto const& p : n.params)
        if (p && memberDependsOn(*p, active)) return true;
    return false;
}

// Strip a LISTLESS clone down to the members with no dependency on the unbound
// list. Fields, hooks, methods, and the base go UNCONDITIONALLY — no object of
// `TClass<>` can ever exist, so nothing can receive them — which also removes
// every body that reads a field. The remaining member kinds (aliases, alias
// templates, nested classes and templates, enums, consts, globals) strip by
// DEPENDENCY, iterated to a fixpoint so a member reaching a stripped sibling
// strips with it. Every stripped name is recorded for the use-site diagnostic.
void stripListlessClone(parse::Node& c,
                        std::vector<std::string> const& tparams,
                        std::set<std::string>& stripped) {
    std::vector<std::string> names(tparams);
    for (auto& p : c.params) {
        if (p && p->name.compare(0, 2, "_$") != 0) {
            stripped.insert(p->name);
            names.push_back(p->name);   // an initializer naming a field depends
        }
    }
    c.params.clear();   // fields, incl. the `_$base`/`_$vptr` slots
    c.text.clear();     // the base name — nothing lays out or constructs
    for (auto& m : c.children) {
        if (!m) continue;
        if (m->kind == parse::Kind::kFunctionDef
            || m->kind == parse::Kind::kFunctionDecl) {
            if (m->name != "_$ctor" && m->name != "_$dtor") {
                stripped.insert(m->name);
                names.push_back(m->name);
            }
            m.reset();
        }
    }
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto& m : c.children) {
            if (!m) continue;
            if (memberDependsOn(*m, names)) {
                stripped.insert(m->name);
                names.push_back(m->name);
                m.reset();
                changed = true;
            }
        }
    }
    c.children.erase(std::remove(c.children.begin(), c.children.end(), nullptr),
                     c.children.end());
}

// Per-flavor NESTED CLASS-TEMPLATE patterns bind the OUTER list from THIS
// flavor — but their snapshot normally lands in the BODY phase (the drain),
// and a use can instantiate them BEFORE the drain, where the outer parameter
// would be unresolvable. Snapshot each one NOW, while the flavor's T-alias
// frame and self-redirect are live (snapshot_taken keeps the body-phase call
// single). Recurses through PLAIN nested classes — their frame opened as the
// body phase would — so a depth-2 pattern (`P` holding `E<U>`) captures its
// chain too. A nested TEMPLATE's own nested patterns register only at ITS
// instantiation, which runs this walk again at that level.
void snapshotNestedClassPatterns(parse::Tree& tree, parse::Node& node,
                                 diagnostic::Sink& diag) {
    for (auto& m : node.children) {
        if (!m || m->kind != parse::Kind::kClassDef) continue;
        if (!m->type_params.empty()) {
            if (m->resolved_entry_id < 0) continue;
            auto it = tree.templates.find(m->resolved_entry_id);
            if (it != tree.templates.end() && !it->second.snapshot_taken)
                snapshotTemplate(tree, *m, diag);
            continue;
        }
        if (m->resolved_entry_id < 0) continue;
        tree.open_ns_frames.push_back(
            tree.entries[m->resolved_entry_id].ns_frame_id);
        snapshotNestedClassPatterns(tree, *m, diag);
        tree.open_ns_frames.pop_back();
    }
}

static void bindInstanceAliases(parse::Tree& tree, int tmpl_entry_id,
                                std::vector<widen::TypeRef> const& args) {
    parse::Node* def = tree.templates.at(tmpl_entry_id).def;
    for (std::size_t i = 0; i < def->type_params.size() && i < args.size(); i++) {
        parse::Entry a;
        a.kind = parse::EntryKind::kAlias;
        a.name = def->type_params[i];
        a.slids_type = args[i];
        a.file_id = def->file_id;
        a.tok = def->name_tok;
        parse::addEntry(tree, std::move(a));
    }
}

// The transient-scope-state save/install/restore of instantiateTemplate, shared
// by the class instantiation and the body drain. Default-constructed `Saved`
// holds the caller's state after save(); restore() puts it back.
struct SavedResolveState {
    std::vector<int> frames, live, ns;
    std::vector<std::size_t> starts;
    std::set<int> init, arrays;
    std::vector<parse::Tree::NestedCallCheck> checks;
    std::string cls, base;
    int access_file = -1;
};
static SavedResolveState saveResolveState(parse::Tree& tree) {
    SavedResolveState s;
    s.frames = std::move(tree.frame_id_stack);
    s.starts = std::move(tree.frame_entries_start_stack);
    s.live   = std::move(tree.live_entry_ids);
    s.ns     = std::move(tree.open_ns_frames);
    s.init   = std::move(tree.initialized_locals);
    s.arrays = std::move(tree.assigned_arrays);
    s.checks = std::move(tree.nested_call_checks);
    s.cls    = std::move(tree.current_class_name);
    s.base   = std::move(tree.current_base_name);
    s.access_file = tree.access_file;
    return s;
}
static void installSnapshot(parse::Tree& tree, parse::TemplateInfo const& ti) {
    tree.frame_id_stack = ti.frame_id_stack;
    tree.frame_entries_start_stack = ti.frame_entries_start_stack;
    tree.live_entry_ids = ti.live_entry_ids;
    tree.open_ns_frames = ti.open_ns_frames;
    tree.initialized_locals = ti.initialized_locals;
    tree.assigned_arrays = ti.assigned_arrays;
    tree.current_class_name = ti.current_class_name;
    tree.current_base_name = ti.current_base_name;
    tree.access_file = ti.access_file;
    tree.nested_call_checks.clear();
}
static void restoreResolveState(parse::Tree& tree, SavedResolveState& s) {
    tree.frame_id_stack = std::move(s.frames);
    tree.frame_entries_start_stack = std::move(s.starts);
    tree.live_entry_ids = std::move(s.live);
    tree.open_ns_frames = std::move(s.ns);
    tree.initialized_locals = std::move(s.init);
    tree.assigned_arrays = std::move(s.arrays);
    tree.nested_call_checks = std::move(s.checks);
    tree.current_class_name = std::move(s.cls);
    tree.current_base_name = std::move(s.base);
    tree.access_file = s.access_file;
}

// A class template's FIELD ALIAS roots, checked at the DEFINITION — used or not
// (an unused template never instantiates, so classify's per-class validation
// never sees it). The root must name a field or alias of some opening, or a
// field / alias up the base chain when the base spelling is independent of the
// template's list (a dependent base is only knowable per flavor). The rest of the
// path is per-flavor and stays classify's.
static void checkTemplateAliasRoots(parse::Tree& tree, diagnostic::Sink& diag) {
    for (auto& [tid, ti] : tree.templates) {
        if (!ti.def || ti.def->kind != parse::Kind::kClassDef) continue;
        std::vector<parse::Node*> openings{ti.def};
        for (parse::Node* r : ti.reopens) openings.push_back(r);
        std::set<std::string> known;
        bool any = false;
        for (parse::Node* o : openings) {
            for (auto& p : o->params) if (p) known.insert(p->name);
            for (auto& a : o->field_aliases)
                if (a) { known.insert(a->name); any = true; }
        }
        if (!any) continue;
        // The base's fields, when the base is a concrete class.
        bool base_unknown = false;
        parse::Node const* base_param = nullptr;
        for (auto& p : ti.def->params)
            if (p && p->name == "_$base") base_param = p.get();
        if (base_param) {
            for (std::string const& tp : ti.def->type_params)
                if (spellingMentions(ti.def->text, tp)) base_unknown = true;
            if (!ti.snapshot_taken) base_unknown = true;
        }
        if (base_param && !base_unknown) {
            SavedResolveState saved = saveResolveState(tree);
            installSnapshot(tree, ti);
            diagnostic::Sink quiet;
            widen::TypeRef bt = base_param->return_type;
            resolveDeclType(tree, bt, base_param->file_id, base_param->tok, quiet);
            restoreResolveState(tree, saved);
            bt = widen::strip(bt);
            if (!quiet.records.empty() || widen::form(bt) != widen::Type::Form::kSlid)
                base_unknown = true;
            int guard = static_cast<int>(tree.classes.size()) + 2;
            for (widen::TypeRef c = bt; !base_unknown && c != widen::kNoType
                                        && guard-- > 0; c = parse::classBaseType(tree, c)) {
                auto ci = tree.classes.find(c);
                if (ci == tree.classes.end()) { base_unknown = true; break; }
                for (std::string const& f : ci->second.field_names) known.insert(f);
                for (parse::Node const* a : ci->second.alias_params) known.insert(a->name);
            }
        }
        if (base_unknown) continue;
        for (parse::Node* o : openings) {
            if (fileIsImported(tree, o->file_id)) continue;   // its own TU checks it
            for (auto& a : o->field_aliases) {
                if (!a || a->children.empty() || !a->children[0]) continue;
                parse::Node const* h = a->children[0].get();
                while (h->kind != parse::Kind::kIdentExpr && !h->children.empty()
                       && h->children[0])
                    h = h->children[0].get();
                if (h->kind != parse::Kind::kIdentExpr || known.count(h->name)) continue;
                diagnostic::report(diag, {h->file_id, h->tok,
                    "Class template '" + ti.def->name + "' has no field '"
                    + h->name + "'.", {}});
            }
        }
    }
    // A FILTERING re-open's alias roots: a field or alias of SOME arm of its arity
    // (which flavors it reaches is per use). An arm with a base is not followed —
    // skipped, like a base the check above cannot resolve.
    for (auto& [hid, hti] : tree.templates) {
        if (hti.filter_reopens.empty()) continue;
        std::vector<int> arms = hti.arms;
        if (arms.empty()) arms.push_back(hid);
        for (auto const& f : hti.filter_reopens) {
            if (f.node->field_aliases.empty()) continue;
            std::set<std::string> known;
            bool has_base = false;
            for (int a : arms) {
                parse::TemplateInfo const& at = tree.templates.at(a);
                if (at.def->type_params.size() != f.node->type_params.size()) continue;
                std::vector<parse::Node*> openings{at.def};
                for (parse::Node* r : at.reopens) openings.push_back(r);
                for (parse::Node* o : openings) {
                    for (auto& p : o->params) {
                        if (!p) continue;
                        if (p->name == "_$base") has_base = true;
                        known.insert(p->name);
                    }
                    for (auto& a2 : o->field_aliases) if (a2) known.insert(a2->name);
                }
            }
            for (auto const& g : hti.filter_reopens)
                for (auto& a2 : g.node->field_aliases) if (a2) known.insert(a2->name);
            if (has_base) continue;
            for (auto& a : f.node->field_aliases) {
                if (!a || a->children.empty() || !a->children[0]) continue;
                parse::Node const* h = a->children[0].get();
                while (h->kind != parse::Kind::kIdentExpr && !h->children.empty()
                       && h->children[0])
                    h = h->children[0].get();
                if (h->kind != parse::Kind::kIdentExpr || known.count(h->name)) continue;
                diagnostic::report(diag, {h->file_id, h->tok,
                    "Class template '" + hti.def->name + "' has no field '"
                    + h->name + "'.", {}});
            }
        }
    }
}

// The first type argument whose class is declared in THIS TU's own source
// (not an imported header) — kNoType if none. Such a flavor cannot aggregate:
// its spelling means nothing to the template source's compile, so it
// instantiates INLINE, internal. The returned class also names the
// private-name diagnostic's "local class" note.
static widen::TypeRef firstLocalArg(parse::Tree& tree,
                                    std::vector<widen::TypeRef> const& args) {
    for (widen::TypeRef a : args) {
        widen::TypeRef s = widen::strip(a);
        // Peel to the class leaf: through pointers / iterators, and through
        // ARRAYS — `Item[4]` is as unspellable elsewhere as `Item`.
        while (widen::form(s) == widen::Type::Form::kPointer
               || widen::form(s) == widen::Type::Form::kIterator
               || widen::form(s) == widen::Type::Form::kArray) {
            s = widen::strip(widen::form(s) == widen::Type::Form::kArray
                             ? widen::get(s).elem : widen::get(s).pointee);
        }
        if (widen::form(s) != widen::Type::Form::kSlid) continue;
        auto ci = tree.classes.find(s);
        if (ci != tree.classes.end()
            && !fileIsImported(tree, ci->second.def_file_id)) return s;
        // An imported TEMPLATE's flavor is still LOCAL when its own type-args
        // are (`Vector<Container>` with a TU-local Container): the flavor was
        // emitted inline/internal HERE — no other TU can spell it, so a
        // template taking it cannot aggregate either. Recurse through the
        // instance entry's type-args.
        int ce = parse::classEntryForType(tree, widen::deepStrip(s));
        if (ce >= 0 && !tree.entries[ce].tmpl_args.empty()) {
            widen::TypeRef inner =
                firstLocalArg(tree, tree.entries[ce].tmpl_args);
            if (inner != widen::kNoType) return inner;
        }
    }
    return widen::kNoType;
}
static bool anyArgLocal(parse::Tree& tree,
                        std::vector<widen::TypeRef> const& args) {
    return firstLocalArg(tree, args) != widen::kNoType;
}

// THE SOURCE IS THE AUTHOR'S CALL. An instance of a HEADER template over a locally
// defined private class clones its bodies from the template source, which loads only
// for `import+` (lex makeFull). Loaded: mark it USED — the root's `import+` is needed —
// and go on. Not loaded: the error points at the IMPORT STATEMENT in the file that
// instantiates (that is where the fix goes; with none there — the header reached
// through another — at the instantiation), with notes at the instantiation, the
// template, and the private class. One error per statement.
static bool requirePrivateInstanceSource(parse::Tree& tree, int tmpl_entry_id,
                                         std::vector<widen::TypeRef> const& args,
                                         int use_file, int use_tok,
                                         diagnostic::Sink& diag) {
    int h = tree.entries[tmpl_entry_id].file_id;
    if (h >= 0 && h < static_cast<int>(tree.header_source_loaded.size())
        && tree.header_source_loaded[h]) {
        tree.header_source_used[h] = true;
        return true;
    }
    std::string module;
    int stmt = -1;
    for (std::size_t i = 0; i < tree.import_stmts.size(); i++) {
        token::ImportStmt const& st = tree.import_stmts[i];
        if (st.header_file_id != h) continue;
        if (module.empty()) module = st.module;
        if (st.file_id == use_file) { stmt = static_cast<int>(i); module = st.module; break; }
    }
    if (module.empty()) module = "?";
    int key = stmt >= 0 ? stmt : -1 - h;
    if (!tree.import_plus_reported.insert(key).second) return false;
    std::vector<diagnostic::Note> notes;
    if (stmt >= 0)
        notes.push_back({use_file, use_tok, "'" + parse::instanceSpelling(tree,
            tmpl_entry_id, args) + "' is instantiated here"});
    notes.push_back({tree.entries[tmpl_entry_id].file_id, tree.entries[tmpl_entry_id].tok,
        "template '" + parse::templateName(tree, tmpl_entry_id) + "' is declared here"});
    widen::TypeRef loc = firstLocalArg(tree, args);
    auto ci = tree.classes.find(loc);
    if (ci != tree.classes.end())
        notes.push_back({ci->second.def_file_id, ci->second.def_tok,
            "private class '" + ci->second.name + "' is defined here"});
    int pfile = stmt >= 0 ? tree.import_stmts[stmt].file_id : use_file;
    int ptok = stmt >= 0 ? tree.import_stmts[stmt].tok : use_tok;
    diagnostic::report(diag, {pfile, ptok,
        "A template declared in '" + token::modulePath(module) + ".slh' is used with a locally defined "
        "private class; write 'import+ " + module + ";' so its source is loaded.",
        notes});
    return false;
}

// An entry's OWNER CHAIN — the namespace / class frames enclosing it, innermost
// first (empty at file scope). Pushed outermost-first onto open_ns_frames, it is
// the bare-name visibility of the entry's own body.
std::vector<int> ownerChain(parse::Tree const& tree, int entry_id) {
    std::vector<int> chain;
    int guard = static_cast<int>(tree.entries.size()) + 2;
    for (int owner = tree.entries[entry_id].owner_ns_frame;
         owner >= 0 && guard-- > 0; ) {
        chain.push_back(owner);
        int oid = -1;
        for (std::size_t i = 0; i < tree.entries.size(); i++)
            if (tree.entries[i].ns_frame_id == owner) { oid = (int)i; break; }
        owner = oid >= 0 ? tree.entries[oid].owner_ns_frame : -1;
    }
    return chain;
}

// A type set an arm's constraint names, with the sets ITS terms name: resolve their
// terms now if the file-scope pass has not reached them yet.
void ensureTypeSetResolved(parse::Tree& tree, int set_id, std::set<int>& seen,
                           diagnostic::Sink& diag) {
    if (set_id < 0 || !seen.insert(set_id).second) return;
    if (!tree.typesets.count(set_id)) {
        auto d = tree.typeset_decls.find(set_id);
        if (d != tree.typeset_decls.end()) resolveTypeSetTerms(tree, *d->second, diag);
    }
    auto ts = tree.typesets.find(set_id);
    if (ts == tree.typesets.end()) return;
    std::vector<int> refs;
    for (auto const& t : ts->second.terms)
        if (t.kind == parse::TypeSet::Term::K::kSetRef) refs.push_back(t.set_id);
    for (int r : refs) ensureTypeSetResolved(tree, r, seen, diag);
}

// Resolve an opening's per-parameter constraint targets, in the template's own
// scope: the opening's file visibility and the template's owner chain open.
void resolveSpecsOf(parse::Tree& tree, parse::Node const& def, int scope_entry,
                    std::vector<parse::TemplateInfo::ClassSpec>& out,
                    diagnostic::Sink& diag) {
    AccessFileScope afs(tree, def.file_id);
    std::vector<int> chain = ownerChain(tree, scope_entry);
    for (auto c = chain.rbegin(); c != chain.rend(); ++c) tree.open_ns_frames.push_back(*c);
    std::vector<parse::TemplateInfo::ClassSpec> specs(def.type_params.size());
    for (std::size_t i = 0; i < def.type_params.size(); i++) {
        if (i >= def.type_param_specs.size() || !def.type_param_specs[i]) continue;
        resolveOneSpec(tree, *def.type_param_specs[i], def.file_id, def.type_param_toks[i],
                       specs[i].set_id, specs[i].type, specs[i].inline_set, diag);
        std::set<int> seen;
        ensureTypeSetResolved(tree, specs[i].set_id, seen, diag);
        for (auto const& t : specs[i].inline_set.terms)
            if (t.kind == parse::TypeSet::Term::K::kSetRef)
                ensureTypeSetResolved(tree, t.set_id, seen, diag);
    }
    for (std::size_t i = 0; i < chain.size(); i++) tree.open_ns_frames.pop_back();
    out = std::move(specs);
}

// An arm's constraint targets, resolved once.
void resolveClassSpecs(parse::Tree& tree, int arm, diagnostic::Sink& diag) {
    if (tree.templates.at(arm).class_specs_resolved) return;
    tree.templates.at(arm).class_specs_resolved = true;
    std::vector<parse::TemplateInfo::ClassSpec> specs;
    resolveSpecsOf(tree, *tree.templates.at(arm).def, arm, specs, diag);
    tree.templates.at(arm).class_specs = std::move(specs);
}

// Does every constrained parameter of `def` admit its argument?
bool specsAdmit(parse::Tree& tree, parse::Node const& def,
                std::vector<parse::TemplateInfo::ClassSpec> const& specs,
                std::vector<widen::TypeRef> const& args) {
    for (std::size_t i = 0; i < args.size() && i < def.type_param_specs.size(); i++) {
        parse::SpecConstraint const* sp = def.type_param_specs[i].get();
        if (!sp || i >= specs.size()) continue;
        parse::TemplateInfo::ClassSpec const& cs = specs[i];
        if (!specAdmits(tree, *sp, cs.set_id, cs.type, cs.inline_set, args[i]))
            return false;
    }
    return true;
}

bool classArmAdmits(parse::Tree& tree, int arm, std::vector<widen::TypeRef> const& args) {
    parse::TemplateInfo const& ti = tree.templates.at(arm);
    return specsAdmit(tree, *ti.def, ti.class_specs, args);
}

// The FILTERING re-opens of `arm`'s family that admit `args` (resolving each
// one's constraints at its first test).
std::vector<parse::Node*> admittedFilters(parse::Tree& tree, int arm,
                                          std::vector<widen::TypeRef> const& args,
                                          diagnostic::Sink& diag) {
    std::vector<parse::Node*> out;
    int head = templateFamily(tree, arm);
    auto hit = tree.templates.find(head);
    if (hit == tree.templates.end() || args.empty()) return out;
    for (std::size_t k = 0; k < tree.templates.at(head).filter_reopens.size(); k++) {
        parse::TemplateInfo::FilterReopen& f = tree.templates.at(head).filter_reopens[k];
        if (f.node->type_params.size() != args.size()) continue;
        if (!f.resolved) {
            f.resolved = true;
            std::vector<parse::TemplateInfo::ClassSpec> specs;
            resolveSpecsOf(tree, *f.node, head, specs, diag);
            tree.templates.at(head).filter_reopens[k].specs = std::move(specs);
        }
        parse::TemplateInfo::FilterReopen const& g = tree.templates.at(head).filter_reopens[k];
        if (specsAdmit(tree, *g.node, g.specs, args)) out.push_back(g.node);
    }
    return out;
}

// The arities a class-template family takes, ascending, spelled for a message
// ("1", "1 or 2"); `takes` reports whether `n` is among them.
std::string classFamilyArities(parse::Tree const& tree, int tid, std::size_t n,
                               bool& takes) {
    int head = templateFamily(tree, tid);
    auto hit = tree.templates.find(head);
    std::set<std::size_t> ns;
    if (hit != tree.templates.end()) {
        std::vector<int> arms = hit->second.arms;
        if (arms.empty()) arms.push_back(head);
        for (int a : arms) ns.insert(tree.templates.at(a).def->type_params.size());
    }
    takes = ns.count(n) > 0;
    std::string s;
    std::size_t k = 0;
    for (std::size_t v : ns) {
        if (k) s += (k + 1 == ns.size()) ? " or " : ", ";
        s += std::to_string(v);
        k++;
    }
    return s;
}

// SELECT THE ARM a use instantiates: among the family's arms of this ARITY, the one
// constrained arm whose constraints admit the arguments; none -> the unconstrained
// arm (the CATCH-ALL); two -> ambiguous (an exact-type arm has no priority over a
// set containing it, and a catch-all never rescues the ambiguity — the function
// rules). Returns the arm's entry id, `tid` itself for a lone template, -1 reported.
int selectClassArm(parse::Tree& tree, int tid, std::vector<widen::TypeRef> const& args,
                   int file_id, int tok, diagnostic::Sink& diag) {
    int head = templateFamily(tree, tid);
    auto hit = tree.templates.find(head);
    if (hit == tree.templates.end() || args.empty()) return tid;
    std::vector<int> arms = hit->second.arms;
    if (arms.empty()) {
        // A LONE template: nothing to choose, but a constrained one still admits.
        if (!classTemplateConstrained(*hit->second.def)) return tid;
        arms.push_back(head);
    }
    std::string tname = hit->second.def->name;
    std::vector<int> admitted;
    int catch_all = -1;
    for (int a : arms) {
        parse::Node const* ad = tree.templates.at(a).def;
        if (ad->type_params.size() != args.size()) continue;
        if (!classTemplateConstrained(*ad)) { catch_all = a; continue; }
        resolveClassSpecs(tree, a, diag);
        if (classArmAdmits(tree, a, args)) admitted.push_back(a);
    }
    std::string use = tname + "<";
    for (std::size_t i = 0; i < args.size(); i++) {
        if (i) use += ", ";
        use += widen::spellOrEmpty(args[i]);
    }
    use += ">";
    if (admitted.size() > 1) {
        std::vector<diagnostic::Note> notes;
        for (int a : admitted) {
            parse::Node const* d = tree.templates.at(a).def;
            notes.push_back({d->file_id, d->name_tok, "admits it"});
        }
        diagnostic::report(diag, {file_id, tok,
            "Ambiguous specialization: '" + use + "' is admitted by more than one "
            "arm of class template '" + tname + "'.", std::move(notes)});
        return -1;
    }
    if (admitted.size() == 1) return admitted[0];
    if (catch_all >= 0) return catch_all;
    std::vector<diagnostic::Note> notes;
    for (int a : arms) {
        parse::Node const* d = tree.templates.at(a).def;
        if (d->type_params.size() == args.size())
            notes.push_back({d->file_id, d->name_tok, "does not admit it"});
    }
    diagnostic::report(diag, {file_id, tok,
        "No specialization of class template '" + tname + "' admits '" + use + "'.",
        std::move(notes)});
    return -1;
}

// HEADER-FILTER METHODS of one flavor (headerFilterOpening). A clone of a foreign
// header's filter (an imported file that is neither the template's header nor a
// template source) holds DECLARATIONS: each entry is stamped header_filter — no demand
// on the stage. A method the compiling file's own filter DEFINES with the same name and
// signature is that declaration's definition: only the declaring header's source file
// (its sibling) may supply it; there it is stamped header_filter too (eager, exported —
// not tu_local_instance). Runs after the TYPES phase, when param_types are known.
void stampHeaderFilterMethods(parse::Tree& tree, parse::Node const& def,
                              std::vector<std::unique_ptr<parse::Node>> const& clones,
                              diagnostic::Sink& diag) {
    struct Decl { int id; parse::Node const* node; };
    std::vector<Decl> decls;
    for (auto const& c : clones) {
        if (!c || c->file_id == def.file_id || !fileIsImported(tree, c->file_id)
            || fileIsTemplateSource(tree, c->file_id)) continue;
        for (auto const& m : c->children) {
            if (!m || m->kind != parse::Kind::kFunctionDecl || m->resolved_entry_id < 0)
                continue;
            tree.entries[m->resolved_entry_id].header_filter = true;
            tree.entries[m->resolved_entry_id].header_filter_file = c->file_id;
            decls.push_back({m->resolved_entry_id, m.get()});
        }
    }
    if (decls.empty()) return;
    for (auto const& c : clones) {
        if (!c || fileIsImported(tree, c->file_id) || fileIsTemplateSource(tree, c->file_id))
            continue;
        for (auto const& m : c->children) {
            if (!m || m->kind != parse::Kind::kFunctionDef || m->resolved_entry_id < 0)
                continue;
            parse::Entry& e = tree.entries[m->resolved_entry_id];
            // This file's OWN header's declaration claims the definition; another
            // module's same-signature declaration (both headers visible here) is its
            // own method — distinct symbol — and no conflict.
            Decl const* own = nullptr;
            Decl const* other = nullptr;
            for (Decl const& d : decls) {
                parse::Entry const& de = tree.entries[d.id];
                if (de.name != e.name || de.param_types != e.param_types) continue;
                if (fileIsSibling(tree, d.node->file_id)) { if (!own) own = &d; }
                else if (!other) other = &d;
            }
            if (own) {
                e.header_filter = true;
                e.header_filter_file = own->node->file_id;
                e.tu_local_instance = false;
            } else if (other) {
                diagnostic::report(diag, {m->file_id, m->name_tok,
                    "'" + m->name + "' is declared by another header's re-open of "
                    "this template; only that header's source file may define it.",
                    {{other->node->file_id, other->node->name_tok, "declared here"}}});
            }
        }
    }
}

int instantiateClassTemplate(parse::Tree& tree, int tmpl_entry_id,
                             std::vector<widen::TypeRef> const& args,
                             int file_id, int tok, diagnostic::Sink& diag) {
    // A family of ARMS: the use names the family; pick the arm here, once, for every
    // caller (type uses, constructions, qualifiers, demands).
    tmpl_entry_id = selectClassArm(tree, tmpl_entry_id, args, file_id, tok, diag);
    if (tmpl_entry_id < 0) return -1;
    auto it = tree.templates.find(tmpl_entry_id);
    if (it == tree.templates.end()) return -1;
    {
        auto memo = it->second.instances.find(args);
        if (memo != it->second.instances.end()) return memo->second;
    }
    // MODE (spelled out below, where the clones are made).
    bool header_tmpl = fileIsImported(tree, tree.entries[tmpl_entry_id].file_id);
    bool here_sibling = fileIsSibling(tree, tree.entries[tmpl_entry_id].file_id);
    bool inline_local = header_tmpl && !here_sibling && anyArgLocal(tree, args);
    bool declare_only = header_tmpl && !here_sibling && !inline_local;
    if (inline_local
        && !requirePrivateInstanceSource(tree, tmpl_entry_id, args, file_id, tok, diag))
        return -1;
    // A never-completed INCOMPLETE template has no layout to instantiate — where
    // its completion should be visible. Cross-TU completion WORKS (a header's
    // `Tmpl<T>(...)` closes via the template source's completing re-open —
    // canon test/import Grow). THE GUARD: an AGGREGATED flavor in a TU that did
    // not load the source is OPAQUE here, its completion the instantiation
    // stage's business — exactly an incomplete header class an importer never sees
    // closed, so it is no error. (The end-of-resolve sweep catches the
    // never-USED case; open_reported keeps the two sites to one diagnostic.)
    bool source_unseen = header_tmpl && !here_sibling
        && !tree.header_source_loaded[tree.entries[tmpl_entry_id].file_id];
    if (it->second.cls_open && !(declare_only && source_unseen)) {
        if (!it->second.open_reported) {
            it->second.open_reported = true;
            diagnostic::report(diag, {file_id, tok,
                "Class template '" + parse::templateName(tree, tmpl_entry_id)
                + "' is declared incomplete ('...') and never completed; "
                "close it with a re-open that omits the '...'.", {}});
        }
        return -1;
    }
    // Errors in the flavor's layout (and, for a late instance, its body) say which
    // use required it.
    diagnostic::InstantiationScope ictx(diag, file_id, tok,
                                        parse::instanceSpelling(tree, tmpl_entry_id, args));
    // MODE. A HEADER-declared template's flavor is either AGGREGATED — every
    // argument header-visible: declaration-only here (method bodies stripped
    // from the clones), stable file-scope symbols, kDeclare linkage, defined
    // once by the instantiation stage — or INLINE: an argument is
    // LOCAL to this TU, so nobody else can emit the flavor; the bodies clone
    // from the loaded template source and the instance is internal, def_id-
    // suffixed. The header's SIBLING defines externally, as before.
    if (inline_local) {
        // The bodies must exist HERE — the template source beside the header.
        bool has_bodies = false, has_decls = false;
        auto scan = [&](parse::Node* o) {
            for (auto& m : o->children) {
                if (!m) continue;
                if (m->kind == parse::Kind::kFunctionDef) has_bodies = true;
                if (m->kind == parse::Kind::kFunctionDecl) has_decls = true;
            }
        };
        scan(it->second.def);
        for (parse::Node* r : it->second.reopens) scan(r);
        if (has_decls && !has_bodies) {
            diagnostic::report(diag, {file_id, tok,
                "Instantiating '" + parse::templateName(tree, tmpl_entry_id)
                + "' with a local type needs its template source (the .sl "
                "beside its header), which was not found.", {}});
            return -1;
        }
    }
    if (tree.tmpl_instantiation_depth >= 64
        || tree.class_instance_total >= 512) {
        diagnostic::report(diag, {file_id, tok,
            "Template instantiation depth limit exceeded (a runaway recursive "
            "instantiation?).", {}});
        return -1;
    }
    tree.tmpl_instantiation_depth++;
    tree.class_instance_total++;

    // Install the definition-point snapshot when it exists. A trigger BEFORE the
    // snapshot pass (another class's field type, Pass 1a-types) runs on the
    // current state — which at that point IS file scope, mid-registration, the
    // right visibility for the NAME/TYPES phases run here.
    bool installed = it->second.snapshot_taken;
    SavedResolveState saved;
    if (installed) {
        saved = saveResolveState(tree);
        installSnapshot(tree, it->second);
    }
    // ...but a NAMESPACE member template's body resolves with its owner chain open
    // (the snapshot pass pushes it around the capture): open it here too, or a body
    // naming its own template `Vector<T>` — or a sibling — misses when the trigger
    // sits outside the namespace (`slids:Vector<float64>` in a consumer's field).
    struct ChainGuard {
        parse::Tree& t;
        std::size_t n = 0;
        ~ChainGuard() { for (std::size_t i = 0; i < n; i++) t.open_ns_frames.pop_back(); }
    } chain_guard{tree};
    if (!installed) {
        std::vector<int> chain = ownerChain(tree, tmpl_entry_id);
        for (auto c = chain.rbegin(); c != chain.rend(); ++c)
            tree.open_ns_frames.push_back(*c);
        chain_guard.n = chain.size();
    }
    parse::pushFrame(tree);
    std::size_t live_mark = tree.live_entry_ids.size();
    bindInstanceAliases(tree, tmpl_entry_id, args);

    // Clone EVERY opening — the primary, then each re-open, in source order —
    // named by the canonical use spelling. The re-open clones hit the ordinary
    // plain-class merge at registration (is_reopen, pending_fields,
    // pending_hooks), so appended fields, contributed hooks, and member sets
    // land per instance exactly as a plain class's openings do.
    parse::Node* def = tree.templates.at(tmpl_entry_id).def;
    std::string iname = def->name + "<";
    for (std::size_t i = 0; i < args.size(); i++) {
        if (i) iname += ", ";
        iname += widen::spell(args[i]);
    }
    iname += ">";
    std::vector<std::unique_ptr<parse::Node>> clones;
    {
        std::vector<parse::Node*> openings;
        openings.push_back(def);
        for (parse::Node* r : tree.templates.at(tmpl_entry_id).reopens)
            openings.push_back(r);
        // The family's FILTERING re-opens that admit this flavor, after the arm's own.
        std::vector<parse::Node*> filters =
            admittedFilters(tree, tmpl_entry_id, args, diag);
        for (parse::Node* r : filters) openings.push_back(r);
        for (parse::Node* o : openings) {
            auto c = cloneDeep(*o);
            // A filter is spelled under its own names: bind them BY POSITION to this
            // arm's (the registration-time rename of an ordinary re-open).
            if (std::find(filters.begin(), filters.end(), o) != filters.end()
                && o->type_params != def->type_params) {
                std::map<std::string, std::string> m;
                for (std::size_t i = 0; i < o->type_params.size(); i++)
                    if (o->type_params[i] != def->type_params[i])
                        m[o->type_params[i]] = def->type_params[i];
                c->text = renameIdentsInSpelling(c->text, m);
                for (auto& ch : c->children) if (ch) renameTypeParams(*ch, m);
                for (auto& p : c->params) if (p) renameTypeParams(*p, m);
            }
            c->type_params.clear();
            c->type_param_specs.clear();
            // A CONSUMER's aliases-only opening of a header template: completeness
            // stays the header's (registerClassTemplate checked its `...`).
            if (o != def && fileIsImported(tree, def->file_id)
                && !fileIsImported(tree, o->file_id) && aliasesOnlyOpening(*o))
                c->completeness_neutral = true;
            c->type_param_toks.clear();
            c->name = iname;
            c->resolved_entry_id = -1;   // a re-open pattern points at the
                                         // template entry; the clone re-binds
            // A DECLARE-ONLY flavor is the HEADER's interface alone. The
            // primary's members are declarations already; a RE-OPEN clone
            // (the loaded template source's bodies) sheds its function
            // members entirely — a stripped twin would sit beside the
            // header's declaration as an ambiguous duplicate, and the bodies
            // are defined once, externally, by the instantiation stage. It
            // sheds its FIELDS too: the flavor is OPAQUE here, so the source's
            // fields are the completer's to place (@C__$ctor) and must not be
            // slots — the consumer's slot list is the header's public prefix,
            // exactly as for a plain incomplete class. (Their names are kept
            // for the private-field diagnostic: source_private_fields.)
            if (declare_only && o != def) c->params.clear();
            // The source's FIELD ALIASES are private to it like its fields (they
            // may name them); a consumer's own aliasing re-open keeps its aliases.
            if (declare_only && o != def && o->file_id >= 0
                && o->file_id < static_cast<int>(tree.file_template_source.size())
                && tree.file_template_source[o->file_id])
                c->field_aliases.clear();
            // A HEADER opening beyond the primary (an arm's filter, a header re-open)
            // is interface like the primary: its members are declarations to keep.
            // Only the template source's openings shed their bodies.
            bool header_opening = o == def
                || (fileIsImported(tree, o->file_id) && o->file_id >= 0
                    && o->file_id < static_cast<int>(tree.file_template_source.size())
                    && !tree.file_template_source[o->file_id]);
            // An opening in the file being compiled is a consumer's filter: its methods
            // keep their bodies, internal to this TU (stamped below).
            if (declare_only && fileIsImported(tree, o->file_id)) {
                if (header_opening) {
                    for (auto& m : c->children) {
                        if (m && m->kind == parse::Kind::kFunctionDef) {
                            m->kind = parse::Kind::kFunctionDecl;
                            m->children.clear();
                        }
                    }
                } else {
                    for (auto& m : c->children) {
                        if (m && (m->kind == parse::Kind::kFunctionDef
                                  || m->kind == parse::Kind::kFunctionDecl))
                            m.reset();
                    }
                    c->children.erase(
                        std::remove(c->children.begin(), c->children.end(),
                                    nullptr),
                        c->children.end());
                }
            }
            clones.push_back(std::move(c));
        }
    }
    // The LISTLESS flavor (`TClass<>`): no argument binds, so the clones strip
    // to the members with no dependency on the list — the qualifier-only
    // pseudo-flavor. The stripped names feed the use-site diagnostic.
    bool listless = args.empty();
    std::set<std::string> stripped;
    if (listless) {
        for (auto& c : clones)
            stripListlessClone(*c, def->type_params, stripped);
    }
    // The convention of convenience for the flavor's METHODS: flag each param
    // the pattern spelled as a bare `T` of the class's own list. A member
    // TEMPLATE's params stamp at ITS instantiation (which also sees the outer
    // list through the snapshot's tmpl_self_stack) — skip them here.
    for (auto& c : clones) {
        for (auto& m : c->children) {
            if (!m || (m->kind != parse::Kind::kFunctionDef
                       && m->kind != parse::Kind::kFunctionDecl)) continue;
            if (!m->type_params.empty()) continue;
            for (auto& p : m->params) {
                if (p && isBareTypeParam(p->return_type, def->type_params))
                    p->tmpl_value_param = true;
            }
        }
    }

    // The NAME phase: entry + frame + placeholder ClassInfo (unique: the name
    // carries the args, and the def_id carries this transient frame — except a
    // cross-TU AGGREGATED flavor, whose symbol must be the same in every TU:
    // file-scope def_id, the canonical spelling alone. An INLINE-local flavor
    // keeps the frame def_id — it is this TU's private class.)
    registerClassName(tree, *clones[0], diag, /*member_of=*/-1,
                      /*file_scope_def_id=*/header_tmpl && !inline_local,
                      /*scope_def_id=*/header_tmpl && !inline_local
                          ? tree.entries[tmpl_entry_id].owner_ns_frame : -1);
    int iid = clones[0]->resolved_entry_id;
    if (iid < 0) {
        parse::popFrame(tree);
        if (installed) restoreResolveState(tree, saved);
        tree.tmpl_instantiation_depth--;
        return -1;
    }
    // A cross-TU flavor's SYMBOL follows the class rule: the template's scope path
    // (`slids.Vector<int>`, like `slids.String`), so same-named templates in two
    // namespaces never share a class symbol (hooks, transfer ops, __$sizeof). Stable
    // across TUs — the path is names, never frame ids. (registerClassName could not
    // set it: the flavor registers in a transient frame, its owner stamped later.)
    if (header_tmpl && !inline_local) {
        int owner = tree.entries[tmpl_entry_id].owner_ns_frame;
        std::string path = owner >= 0 ? memberSymbolPath(tree, owner) : std::string();
        if (!path.empty())
            widen::setSlidSymbolPath(widen::strip(tree.entries[iid].slids_type),
                                     path + "." + clones[0]->name);
    }
    // From here the template's bare name means THE INSTANCE (the receiver
    // `Vec^`, a self-typed member, self-construction) via the stack redirect.
    tree.tmpl_self_stack.push_back({tmpl_entry_id, iid});
    // Memo BEFORE the member phases, so a recursive `Vec<T>^` field lands here.
    tree.templates.at(tmpl_entry_id).instances[args] = iid;
    tree.entries[iid].tmpl_args = args;
    // Read by registerClassBody's opaque rule: an inline-local flavor is laid out here.
    tree.entries[iid].tu_local_instance = inline_local;
    if (declare_only) {
        parse::ClassInfo& cinfo =
            tree.classes.at(widen::strip(tree.entries[iid].slids_type));
        for (parse::Node* r : tree.templates.at(tmpl_entry_id).reopens)
            for (auto& p : r->params)
                if (p) cinfo.source_private_fields.push_back(p.get());
    }
    if (listless) {
        tree.entries[iid].listless = true;
        tree.listless_stripped[tree.entries[iid].ns_frame_id] =
            {def->name, std::move(stripped)};
    }

    // NAME (members, opening by opening — a re-open clone finds the primary
    // clone in this frame and merges) -> TYPES per opening (registerClassBody
    // runs once, on the primary; a re-open's members still type) -> cycle +
    // needs + the virtual rules (the re-open flavor runs on the re-open
    // clones, as the file-scope passes do on re-open nodes).
    std::vector<parse::Node*> classes;
    classes.push_back(clones[0].get());
    registerScopeNames(tree, *clones[0], tree.entries[iid].ns_frame_id, classes,
                       diag);
    for (std::size_t i = 1; i < clones.size(); i++) {
        registerClassName(tree, *clones[i], diag);
        if (clones[i]->resolved_entry_id >= 0)
            registerScopeNames(tree, *clones[i], tree.entries[iid].ns_frame_id,
                               classes, diag);
    }
    // A consumer's filter methods on a declare-only flavor: liftMember emits them
    // `define internal` under the kDeclare owner, and they are no demand on the source.
    if (declare_only) {
        for (auto& c : clones) {
            if (fileIsImported(tree, c->file_id)) continue;
            for (auto& m : c->children)
                if (m && m->kind == parse::Kind::kFunctionDef && m->resolved_entry_id >= 0)
                    tree.entries[m->resolved_entry_id].tu_local_instance = true;
        }
    }
    // The instance LIVES where its template does (the symbol's scope path).
    // Stamped only NOW: findInFrame skips owner-bearing entries (a namespace
    // member is not a lexical occupant), so setting this before the re-open
    // clones registered would hide the primary from their merge lookup — a
    // namespace-member template's re-open then re-registered as a SECOND class
    // and its synthesized transfer ops emitted twice (invalid IR at llc).
    tree.entries[iid].owner_ns_frame = tree.entries[tmpl_entry_id].owner_ns_frame;
    for (auto& c : clones) resolveScopeTypes(tree, *c, /*isClass=*/true, diag);
    stampHeaderFilterMethods(tree, *def, clones, diag);
    // Eager sub-pattern snapshots: a nested class template's outer parameters
    // bind from THIS flavor's live T-alias frame — captured now, because a use
    // may instantiate the sub-pattern before the drain's body phase gets there.
    for (auto& c : clones) {
        tree.open_ns_frames.push_back(tree.entries[iid].ns_frame_id);
        snapshotNestedClassPatterns(tree, *c, diag);
        tree.open_ns_frames.pop_back();
    }
    // registerClassBody stamped linkage off the clone's HEADER file_id
    // (kDeclare here, a pure consumer) — an INLINE-local flavor is this TU's
    // own class: internal, bodies emitted here, nobody else names it.
    if (inline_local) {
        widen::setSlidLinkage(widen::strip(clones[0]->return_type),
                              widen::Type::Linkage::kInternal);
    }
    checkClassCyclesAndNeeds(tree, classes, diag);
    for (std::size_t i = 1; i < clones.size(); i++) {
        validateVirtualClass(tree, *clones[i], diag);
        validateDeletedMethods(tree, *clones[i], diag);
    }

    bool late = tree.resolve_done;
    if (late) {
        // Post-resolve (classify demanded this instance): everything is
        // registered, so the bodies resolve right here, under this frame's T
        // bindings; classify runs the late stages over the parked nodes.
        // Inline-local bodies carry the private-name diagnostic context.
        if (inline_local)
            tree.inline_inst_ctx.push_back(
                {tmpl_entry_id, file_id, tok, firstLocalArg(tree, args)});
        for (auto& c : clones) {
            // LAZY TEMPLATE METHODS: each opening's eligible methods defer.
            parse::Tree::LazyMethod lazy_ctx{nullptr, c.get(), tmpl_entry_id, iid,
                                             args, inline_local};
            parse::Tree::LazyMethod const* saved_lazy = tree.lazy_flavor;
            tree.lazy_flavor = &lazy_ctx;
            resolveScopeBodies(tree, *c, /*isClass=*/true, diag);
            tree.lazy_flavor = saved_lazy;
            mungeParamTypes(tree, *c, diag);
        }
        if (inline_local) tree.inline_inst_ctx.pop_back();
    }

    tree.tmpl_self_stack.pop_back();
    // The instantiation frame dies here, but the instance's MEMBERS must stay
    // LIVE (findMemberLive filters on liveness — a base-member bare reference,
    // a member const, a synthesized operator). Collect every member entry the
    // phases registered (owner_ns_frame >= 0 — the T aliases are lexical and
    // rightly die) and re-publish them past the pop/restore. The list also
    // rides the pending entries: the drain installs the template's snapshot,
    // whose live set predates this instance.
    std::vector<int> keep;
    for (std::size_t k = live_mark; k < tree.live_entry_ids.size(); k++) {
        int eid = tree.live_entry_ids[k];
        if (tree.entries[eid].owner_ns_frame >= 0) keep.push_back(eid);
    }
    for (auto& c : clones) {
        parse::TemplateInfo& ti = tree.templates.at(tmpl_entry_id);
        tree.pending_class_instances.push_back(
            {ti.host_list, ti.def, std::move(c), tmpl_entry_id, iid, args,
             keep, /*body_resolved=*/late, file_id, tok});
    }
    if (iid >= 0) tree.instance_use_site.emplace(iid, std::make_pair(file_id, tok));
    parse::popFrame(tree);
    if (installed) restoreResolveState(tree, saved);
    tree.live_entry_ids.insert(tree.live_entry_ids.end(), keep.begin(), keep.end());
    tree.tmpl_instantiation_depth--;
    return iid;
}

// The end-of-resolve drain: resolve every queued instance BODY (a body may mint
// further instances — the index loop picks them up), then splice every instance
// node into its host list right after its template's definition node.
void drainClassTemplateBodies(parse::Tree& tree, diagnostic::Sink& diag) {
    for (std::size_t i = 0; i < tree.pending_class_instances.size(); i++) {
        // NEVER hold a reference across the body resolve — it may push new
        // entries and reallocate the vector. Copy what the re-entry needs.
        if (tree.pending_class_instances[i].body_resolved) continue;
        tree.pending_class_instances[i].body_resolved = true;
        int tid = tree.pending_class_instances[i].tmpl_entry_id;
        int iid = tree.pending_class_instances[i].instance_entry_id;
        parse::Node* node = tree.pending_class_instances[i].node.get();
        std::vector<widen::TypeRef> args = tree.pending_class_instances[i].args;
        std::vector<int> members = tree.pending_class_instances[i].member_entries;
        int use_file = tree.pending_class_instances[i].use_file;
        int use_tok = tree.pending_class_instances[i].use_tok;
        auto ti = tree.templates.find(tid);
        if (ti == tree.templates.end() || !node) continue;
        // Inline-local bodies drain under the private-name diagnostic context
        // (mode recomputed — the pending entry predates the drain).
        bool inl = fileIsImported(tree, tree.entries[tid].file_id)
            && !fileIsSibling(tree, tree.entries[tid].file_id)
            && anyArgLocal(tree, args);
        if (inl)
            tree.inline_inst_ctx.push_back(
                {tid, use_file, use_tok, firstLocalArg(tree, args)});
        diagnostic::InstantiationScope ictx(diag, use_file, use_tok,
                                            parse::instanceSpelling(tree, tid, args));

        SavedResolveState saved = saveResolveState(tree);
        installSnapshot(tree, ti->second);
        parse::pushFrame(tree);
        // The snapshot's live set predates this instance — re-publish its
        // members so a body's bare member reference (a const, an enum member)
        // resolves. Appended above the frame watermark, they drop with the pop;
        // the caller's own live set already carries them.
        tree.live_entry_ids.insert(tree.live_entry_ids.end(),
                                   members.begin(), members.end());
        std::size_t live_mark = tree.live_entry_ids.size();
        bindInstanceAliases(tree, tid, args);
        tree.tmpl_self_stack.push_back({tid, iid});
        // LAZY TEMPLATE METHODS: this opening's eligible methods defer.
        parse::Tree::LazyMethod lazy_ctx{nullptr, node, tid, iid, args, inl};
        parse::Tree::LazyMethod const* saved_lazy = tree.lazy_flavor;
        tree.lazy_flavor = &lazy_ctx;
        resolveScopeBodies(tree, *node, /*isClass=*/true, diag);
        tree.lazy_flavor = saved_lazy;
        tree.tmpl_self_stack.pop_back();
        if (inl) tree.inline_inst_ctx.pop_back();
        // Keep the members the BODY phase registered (the synthesized transfer
        // operators) live past the pop/restore — same move as instantiation.
        std::vector<int> keep;
        for (std::size_t k = live_mark; k < tree.live_entry_ids.size(); k++) {
            int eid = tree.live_entry_ids[k];
            if (tree.entries[eid].owner_ns_frame >= 0) keep.push_back(eid);
        }
        parse::popFrame(tree);
        restoreResolveState(tree, saved);
        tree.live_entry_ids.insert(tree.live_entry_ids.end(),
                                   keep.begin(), keep.end());
    }
    for (auto& pci : tree.pending_class_instances) {
        if (!pci.host_list || !pci.node) continue;
        auto& list = *pci.host_list;
        std::size_t at = 0;   // def-not-found fallback: the FRONT, like a
                              // function instance
        for (std::size_t j = 0; j < list.size(); j++) {
            if (list[j].get() == pci.after) { at = j + 1; break; }
        }
        list.insert(list.begin() + at, std::move(pci.node));
    }
    tree.pending_class_instances.clear();
}

// A function subtree's munge re-sync (resyncMungedParams) for every function in it
// — the method itself and any nested function / local-class method its body holds.
static void resyncMungedTree(parse::Tree& tree, parse::Node& n) {
    if (!n.type_params.empty()) return;   // a template pattern stays pristine
    if (n.kind == parse::Kind::kFunctionDef || n.kind == parse::Kind::kFunctionDecl)
        resyncMungedParams(tree, n);
    for (auto& c : n.children)
        if (c) resyncMungedTree(tree, *c);
}

// LAZY TEMPLATE METHODS — the resolve half of building one deferred method (see
// Tree::lazy_methods): re-enter its flavor's definition-point scope exactly as the
// drain does for the whole class (snapshot, the flavor's members live, T bound,
// the template's bare name meaning THE INSTANCE, the class frame + base chain open)
// and resolve the body. The parameter munge already ran on the node, so its body
// entries re-sync after. The use that required it is the instantiation context.
// False when `entry_id` is no pending lazy method.
bool resolveLazyMethod(parse::Tree& tree, int entry_id, int use_file, int use_tok,
                       diagnostic::Sink& diag) {
    auto it = tree.lazy_methods.find(entry_id);
    if (it == tree.lazy_methods.end() || !it->second.fn || !it->second.fn->lazy_body)
        return false;
    parse::Tree::LazyMethod lm = it->second;   // copy: resolution may add entries
    lm.fn->lazy_body = false;
    auto ti = tree.templates.find(lm.tmpl_entry_id);
    if (ti == tree.templates.end() || !lm.cls) return false;
    int frame = tree.entries[lm.instance_entry_id].ns_frame_id;
    // The flavor's members — everything whose owner chain reaches its frame —
    // re-published live (the snapshot's live set predates the flavor).
    std::map<int, int> owner_of;   // ns frame -> its owner frame
    for (parse::Entry const& e : tree.entries)
        if (e.ns_frame_id >= 0
            && (e.kind == parse::EntryKind::kClass
                || e.kind == parse::EntryKind::kNamespace))
            owner_of.emplace(e.ns_frame_id, e.owner_ns_frame);
    std::vector<int> members;
    for (std::size_t i = 0; i < tree.entries.size(); i++) {
        int f = tree.entries[i].owner_ns_frame;
        for (int guard = 64; f >= 0 && guard-- > 0; ) {
            if (f == frame) { members.push_back(static_cast<int>(i)); break; }
            auto o = owner_of.find(f);
            f = o == owner_of.end() ? -1 : o->second;
        }
    }
    if (lm.inline_local)
        tree.inline_inst_ctx.push_back(
            {lm.tmpl_entry_id, use_file, use_tok, firstLocalArg(tree, lm.args)});
    diagnostic::InstantiationScope ictx(diag, use_file, use_tok,
        parse::instanceSpelling(tree, lm.tmpl_entry_id, lm.args));
    SavedResolveState saved = saveResolveState(tree);
    installSnapshot(tree, ti->second);
    parse::pushFrame(tree);
    tree.live_entry_ids.insert(tree.live_entry_ids.end(),
                               members.begin(), members.end());
    bindInstanceAliases(tree, lm.tmpl_entry_id, lm.args);
    tree.tmpl_self_stack.push_back({lm.tmpl_entry_id, lm.instance_entry_id});
    {
        // The class context resolveScopeBodies gives every member body.
        parse::Node& cls = *lm.cls;
        AccessFileScope afs(tree, cls.file_id);
        int base_pushed = pushBaseChain(tree, cls);
        tree.open_ns_frames.push_back(frame);
        std::string saved_base = tree.current_base_name;
        std::string saved_class = tree.current_class_name;
        tree.current_base_name = openingBaseSpelling(tree, cls);
        auto ci = tree.classes.find(widen::strip(cls.return_type));
        tree.current_class_name = ci != tree.classes.end() ? ci->second.name : "";
        resolveFunctionBody(tree, *lm.fn, diag, /*nested=*/false,
                            /*signature_resolved=*/true);
        resyncMungedTree(tree, *lm.fn);
        tree.current_base_name = saved_base;
        tree.current_class_name = saved_class;
        tree.open_ns_frames.pop_back();
        for (int i = 0; i < base_pushed; i++) tree.open_ns_frames.pop_back();
    }
    tree.tmpl_self_stack.pop_back();
    parse::popFrame(tree);
    restoreResolveState(tree, saved);
    if (lm.inline_local) tree.inline_inst_ctx.pop_back();
    return true;
}

// Post-resolve instances (minted at classify): hand the nodes to the caller for
// the late stages, and move each into pending_tmpl_instances so classify's
// end-of-walk splice places it like a function instance.
std::vector<parse::Node*> takeResolvedClassInstances(parse::Tree& tree) {
    std::vector<parse::Node*> out;
    for (auto& pci : tree.pending_class_instances) {
        if (!pci.node) continue;
        out.push_back(pci.node.get());
        tree.pending_tmpl_instances.push_back(
            {pci.host_list, pci.after, std::move(pci.node)});
    }
    tree.pending_class_instances.clear();
    return out;
}

void run(parse::Tree& tree, diagnostic::Sink& diag) {
    parse::Node* program = nullptr;
    for (auto& n : tree.nodes) {
        if (n && n->kind == parse::Kind::kProgram) {
            program = n.get();
            break;
        }
    }
    if (!program) return;

    parse::pushFrame(tree);   // program frame

    // TEMPLATE-SOURCE files (a `vector.sl` loaded beside its imported header so
    // LOCAL-type instances have bodies to clone): only their TEMPLATE content
    // participates in this TU — template function definitions (including the
    // qualified out-of-line member form), class-template openings, and alias
    // templates. Everything else — private helpers, plain classes and their
    // out-of-line bodies, consts, globals — is the template source's own TU's
    // business and is DROPPED here, before relocation or registration can see
    // it. (Consequence: a template body that references a TU-private name
    // fails with the natural unresolved-name error when instantiated with a
    // local type — such a body is only emittable by its own TU.)
    // A NAMESPACE in a template source (the library's `slids { }`) is a scope, not
    // content: it stays, with its own members filtered by the same rule, nested
    // namespaces likewise; one left empty is dropped.
    // PRIVATE HELPERS REACHED BY TEMPLATE BODIES are the exception: a private
    // (header-undeclared) plain FUNCTION or CONST that a kept template body names —
    // directly or through another kept helper, by NAME, to a fixed point — stays,
    // and emits internal here (private by default), one copy per hosting TU. A
    // name some imported header declares is the source's PUBLIC function, defined
    // external in its own TU: never copied. A const is immutable, so its copy is as
    // harmless as a function's. Private mutable globals, classes and out-of-line
    // members still drop (a body reaching one gets the chain).
    std::set<parse::Node const*> keep_private;
    {
        auto isTmplKeep = [](parse::Node const& n) {
            return !n.type_params.empty()
                && (n.kind == parse::Kind::kFunctionDef
                    || n.kind == parse::Kind::kClassDef
                    || n.kind == parse::Kind::kAliasDecl);
        };
        std::set<std::string> header_fns;
        std::vector<parse::Node const*> roots, candidates;
        std::function<void(std::vector<std::unique_ptr<parse::Node>> const&)> scan =
            [&](std::vector<std::unique_ptr<parse::Node>> const& list) {
            for (auto const& ch : list) {
                if (!ch) continue;
                if (ch->kind == parse::Kind::kNamespaceDecl) { scan(ch->children); continue; }
                if (fileIsTemplateSource(tree, ch->file_id)) {
                    if (isTmplKeep(*ch)) roots.push_back(ch.get());
                    else if ((ch->kind == parse::Kind::kFunctionDef
                              || (ch->kind == parse::Kind::kVarDeclStmt && ch->is_const))
                             && ch->qualifier.empty() && !ch->name.empty())
                        candidates.push_back(ch.get());
                } else if (fileIsImported(tree, ch->file_id)
                           && ch->kind == parse::Kind::kFunctionDecl) {
                    header_fns.insert(ch->name);
                }
            }
        };
        scan(program->children);
        std::set<std::string> named;
        std::function<void(parse::Node const&)> collect = [&](parse::Node const& n) {
            if ((n.kind == parse::Kind::kCallExpr || n.kind == parse::Kind::kCallStmt
                 || n.kind == parse::Kind::kIdentExpr) && !n.name.empty())
                named.insert(n.name);
            for (auto const* v : {&n.children, &n.params, &n.dim_exprs, &n.field_aliases})
                for (auto const& c : *v) if (c) collect(*c);
        };
        for (auto const* r : roots) collect(*r);
        for (bool grew = true; grew;) {
            grew = false;
            for (auto const* c : candidates) {
                if (keep_private.count(c) || header_fns.count(c->name)
                    || !named.count(c->name)) continue;
                keep_private.insert(c);
                collect(*c);
                grew = true;
            }
        }
        // A kept helper is the SOURCE's name, not this TU's: it takes a per-source
        // hidden name (`_$tsrc<file>_<name>`), and so do the unqualified CALLS to a
        // helper (and bare READS of a const) inside that source's kept template bodies
        // and helpers — by name, so a body local shadowing a kept const's name is
        // renamed too, and a helper taken by `^name` is not — so a same-named
        // function of the importer (or of another source) neither collides nor
        // overloads with it.
        std::map<int, std::set<std::string>> kept_names;   // file -> helper names
        std::map<int, std::set<std::string>> kept_consts;  // file -> const names
        for (auto const* k : keep_private)
            (k->kind == parse::Kind::kVarDeclStmt ? kept_consts : kept_names)
                [k->file_id].insert(k->name);
        auto hidden = [](int fid, std::string const& nm) {
            return "_$tsrc" + std::to_string(fid) + "_" + nm;
        };
        std::function<void(parse::Node&, int)> rename = [&](parse::Node& n, int fid) {
            if ((n.kind == parse::Kind::kCallExpr || n.kind == parse::Kind::kCallStmt)
                && n.qualifier.empty() && !n.global_qualified
                && kept_names[fid].count(n.name))
                n.name = hidden(fid, n.name);
            else if (n.kind == parse::Kind::kIdentExpr && n.qualifier.empty()
                     && !n.global_qualified && kept_consts[fid].count(n.name))
                n.name = hidden(fid, n.name);
            for (auto* v : {&n.children, &n.params, &n.dim_exprs, &n.field_aliases})
                for (auto& c : *v) if (c) rename(*c, fid);
        };
        for (auto const* r : roots)
            if (kept_names.count(r->file_id))
                rename(const_cast<parse::Node&>(*r), r->file_id);
        for (auto const* k : keep_private) {
            parse::Node& kn = const_cast<parse::Node&>(*k);
            rename(kn, kn.file_id);
            kn.name = hidden(kn.file_id, kn.name);
        }
    }
    {
        std::function<void(std::vector<std::unique_ptr<parse::Node>>&)> strip =
            [&](std::vector<std::unique_ptr<parse::Node>>& list) {
            bool dropped = false;
            for (auto& ch : list) {
                if (!ch || !fileIsTemplateSource(tree, ch->file_id)) continue;
                if (ch->kind == parse::Kind::kNamespaceDecl
                    && !ch->is_global && !ch->name.empty()) {
                    strip(ch->children);
                    if (!ch->children.empty()) continue;
                }
                // In the STAGE a source's bare `alias Ns;` stays too: the stage's
                // root has no imports of its own for the bodies to lean on. (In a
                // consumer it would open the namespace for the consumer's own file.)
                bool keep = (!ch->type_params.empty()
                    && (ch->kind == parse::Kind::kFunctionDef
                        || ch->kind == parse::Kind::kClassDef
                        || ch->kind == parse::Kind::kAliasDecl))
                    || keep_private.count(ch.get())
                    || (tree.inst_stage && ch->kind == parse::Kind::kAliasDecl
                        && ch->return_type == widen::kNoType && !ch->type_set);
                if (!keep) {
                    // Remember the dropped NAME: an inline-local instance body
                    // that references it gets the full private-name chain instead
                    // of a bare "Unknown ...". (The tokens survive the drop, so
                    // the record can caret the private definition.)
                    if (!ch->name.empty()) {
                        char const* kind =
                            ch->kind == parse::Kind::kFunctionDef  ? "function"
                            : ch->kind == parse::Kind::kClassDef   ? "class"
                            : ch->kind == parse::Kind::kAliasDecl  ? "alias"
                            : ch->kind == parse::Kind::kEnumDecl   ? "enum"
                            : ch->kind == parse::Kind::kNamespaceDecl ? "namespace"
                                                                   : "declaration";
                        tree.stripped_privates.emplace(ch->name,
                            parse::Tree::StrippedPrivate{kind, ch->file_id,
                                                         ch->name_tok});
                    }
                    ch.reset();
                    dropped = true;
                }
            }
            if (dropped) {
                list.erase(std::remove(list.begin(), list.end(), nullptr),
                           list.end());
            }
        };
        strip(program->children);
    }

    // Out-of-line member defs — every external re-open form (`Ret Class:method(){…}`,
    // `Class:Ns{}`, `Class:R(){}`, `const int Class:k=…;`, `alias Class:A=…;`,
    // `enum int Class:E(…);`) — move into their target class before any registration
    // pass sees them, so what remains here is only same-scope (non-qualified) members.
    relocateOutOfLineMembers(tree, program->children, diag);

    // Dissolve anonymous global groups into bare members in their enclosing scope
    // (all depths), before any name registration sees them.
    int anon_group_counter = 0;
    explodeAnonGlobalGroups(*program, anon_group_counter);

    // Every function name, so alias registration can tell a FUNCTION alias from a TYPE
    // alias (a function alias merges into the overload set; it must not mint a kAlias).
    collectFunctionNames(*program, tree.all_function_names);

    // Pass 1a-alias — register all file-scope value aliases first, so any decl
    // below (in any order) can resolve through them. Targets are validated after
    // enums / namespaces / classes register (an alias may target one of those —
    // `alias Time = Space;`). Bare `alias Ns;` (no target) is a namespace import,
    // handled at use scope. A qualified alias was relocated above.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (!ch || ch->kind != parse::Kind::kAliasDecl) continue;
        if (ch->type_set) {
            // A TYPE SET registers its entry now; its terms may name classes
            // (registered below), so they resolve in the alias-validate pass.
            registerTypeSet(tree, *ch, diag, /*resolve_terms=*/false);
        } else if (ch->return_type != widen::kNoType) {
            if (isFuncAlias(tree, *ch)) recordFuncAlias(tree, *ch, kGlobalFrame);
            else registerAlias(tree, *ch, diag);
        }
    }

    // Pass 1a-enum — register every file-scope enum (alias + namespace + member
    // consts, or bare consts for anonymous) before namespaces / bare aliases so
    // a later `alias EnumName;` import and qualified `Enum:member` both resolve.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kEnumDecl) {
            registerEnum(tree, *ch, kGlobalFrame, diag);
        }
    }

    // Pass 1a-names — the global NAME phase: one recursive registerScopeNames over
    // every file-scope namespace and class registers all member NAMES + frames +
    // slotless kSlid + placeholder ClassInfo (NO type resolution), recursing through
    // nested namespaces AND classes uniformly. Every class NODE — file-scope,
    // namespace-nested, hoisted, any depth — is collected into `all_classes`.
    std::vector<parse::Node*> all_classes;
    // Re-open nodes are held out of all_classes (they own no layout body) but still carry
    // their own member set — collected here so the virtual-class rules (notably: a re-open
    // may not add a NEW virtual method) run on them too.
    std::vector<parse::Node*> reopen_classes;
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (!ch) continue;
        if (ch->kind == parse::Kind::kNamespaceDecl) {
            int ns = openNamespace(tree, ch->name, ch->name_tok, ch->file_id,
                                   kGlobalFrame, diag);
            if (ns < 0) continue;
            ch->resolved_entry_id = ns;
            registerScopeNames(tree, *ch, ns, all_classes, diag);
        } else if (ch->kind == parse::Kind::kClassDef) {
            // A file-scope CLASS TEMPLATE: register the pattern only — no members,
            // no ClassInfo, no layout passes; uses instantiate it on demand.
            if (!ch->type_params.empty()) {
                registerClassTemplate(tree, *ch, &program->children,
                                      /*owner=*/-1, diag);
                continue;
            }
            registerClassName(tree, *ch, diag);   // file scope: member_of = -1
            if (ch->is_reopen) reopen_classes.push_back(ch.get());
            else all_classes.push_back(ch.get());   // re-open owns no body
            if (ch->resolved_entry_id >= 0)
                registerScopeNames(tree, *ch,
                    tree.entries[ch->resolved_entry_id].ns_frame_id, all_classes, diag);
        }
    }

    // Pass 1a-import — file-scope bare `alias Ns;`. Opens the namespace for the
    // whole file: pushed onto open_ns_frames and never popped within run() (file
    // scope = the whole file). It runs right after the NAME phase — every namespace
    // exists — and BEFORE any type resolves, so EVERY file-scope use sees the
    // members unqualified: field and signature types (a class TEMPLATE `Vector<T>`
    // through `alias slids;` included), const inits, and function bodies alike.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kAliasDecl
            && ch->return_type == widen::kNoType && !ch->type_set) {
            resolveBareAlias(tree, *ch, diag);
        }
    }

    // Pass 1a-types — the global TYPES phase: every name now exists, so one recursive
    // resolveScopeTypes per file-scope namespace/class resolves EVERY declared type —
    // member alias targets, class FIELD types (attach slots), and const / function /
    // method SIGNATURE types — recursing with frames open. Deferring all type
    // resolution out of registration is what lets a member type name ANY class
    // regardless of pass order (the forward-ref bugs). File-scope function entries
    // resolve in their own pass below (already after classes).
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kClassDef)
            resolveScopeTypes(tree, *ch, /*isClass=*/true, diag);
        else if (ch && ch->kind == parse::Kind::kNamespaceDecl)
            resolveScopeTypes(tree, *ch, /*isClass=*/false, diag);
    }

    // Pass 1a-layout — a class deriving from an opaque base is computed-layout; only a
    // VIRTUAL one is rejected.
    stampForeignClassMethods(tree, *program, diag);

    checkOpaqueBaseVirtual(tree, all_classes, diag);

    // Pass 1a-cycle — reject infinite-size by-value cycles now that every field type
    // is resolved + slotted (the transitive needs-fixpoint runs below over tree.classes).
    for (parse::Node* c : all_classes) checkClassByValueAcyclic(tree, *c, diag);

    // Pass 1a-alias-validate — now that enums, namespaces, and classes exist,
    // validate each alias target (an alias may name any of them). An alias
    // TEMPLATE builds (and thereby checks) its PATTERN instead — the node's
    // own target stays pristine.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (!ch || ch->kind != parse::Kind::kAliasDecl) continue;
        if (ch->type_set) {
            // A TYPE SET's terms resolve here — classes exist now. (Membership
            // evaluates by entry id at query time, so resolution order across
            // sets does not matter.)
            resolveTypeSetTerms(tree, *ch, diag);
            continue;
        }
        if (ch->return_type != widen::kNoType && !isFuncAlias(tree, *ch)) {
            if (!ch->type_params.empty()) {
                validateAliasTemplate(tree, *ch, diag);
                continue;
            }
            resolveDeclType(tree, ch->return_type, ch->file_id, ch->tok, diag);
        }
    }

    // Transitive lifecycle: a class needs a ctor/dtor if a by-value field's class
    // does (its hooks must run when the container is built / torn down). Fixpoint
    // over the field graph, then publish to the kSlid type flags codegen reads.
    {
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& [cname, info] : tree.classes) {
                for (widen::TypeRef ft : info.field_types) {
                    // A by-value field that IS a hook class, or an array / tuple
                    // OF one, makes its container need the matching hook.
                    if (!info.needs_ctor && fieldContributesNeed(tree, ft, true)) {
                        info.needs_ctor = true; changed = true;
                    }
                    if (!info.needs_dtor && fieldContributesNeed(tree, ft, false)) {
                        info.needs_dtor = true; changed = true;
                    }
                }
            }
        }
        for (auto& [ctype, info] : tree.classes) {
            widen::setSlidNeeds(ctype, info.needs_ctor, info.needs_dtor);
        }
    }
    // Virtual-class rules (base-must-be-virtual, dtor-must-be-virtual, override + re-open
    // rules) — method signatures are resolved by now.
    for (parse::Node* c : all_classes) validateVirtualClass(tree, *c, diag);
    for (parse::Node* c : reopen_classes) validateVirtualClass(tree, *c, diag);
    for (parse::Node* c : all_classes) validateDeletedMethods(tree, *c, diag);
    for (parse::Node* c : reopen_classes) validateDeletedMethods(tree, *c, diag);

    // Pass 1a — collect entries at program scope WITHOUT walking init
    // expressions. This lets globals reference each other regardless of
    // declaration order (forward-decl semantics).
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (!ch) continue;
        if (ch->kind == parse::Kind::kFunctionDef
         || ch->kind == parse::Kind::kFunctionDecl) {
            // A file-scope TEMPLATE: register + resolve its pattern signature (every
            // class/alias name exists by this pass); the body-resolution pass below
            // takes its scope snapshot instead of resolving the body.
            if (!ch->type_params.empty()) {
                registerTemplateFunction(tree, *ch, &program->children,
                                         /*nested=*/false, /*owner=*/-1, diag);
                if (ch->resolved_entry_id >= 0)
                    resolveTemplatePatterns(tree, *ch, ch->resolved_entry_id, diag);
                continue;
            }
            resolveDeclType(tree, ch->return_type, ch->file_id, ch->tok, diag);
            std::vector<widen::TypeRef> param_types;
            int num_required = 0;
            bool seen_default = false;
            for (auto& p : ch->params) {
                if (!p) continue;
                bool has_default = !p->children.empty();
                if (p->return_type == widen::kNoType && !has_default) {
                    diagnostic::report(diag, {p->file_id, p->name_tok,
                        "Parameter '" + p->name
                            + "' needs an explicit type or a default value.", {}});
                }
                if (has_default) {
                    seen_default = true;
                } else {
                    if (seen_default) {
                        diagnostic::report(diag, {p->file_id, p->name_tok,
                            "A required parameter cannot follow an optional "
                            "parameter.", {}});
                    }
                    num_required++;
                }
                if (p->return_type != widen::kNoType) {
                    std::string declared = widen::spellOrEmpty(p->return_type);   // pre-erasure
                    resolveDeclType(tree, p->return_type, p->file_id, p->tok, diag);
                    if (declared != widen::spellOrEmpty(p->return_type)) p->alias_label = declared;
                }
                param_types.push_back(p->return_type);
            }
            bool is_def = (ch->kind == parse::Kind::kFunctionDef);
            // Overloading: a same-name function with a DIFFERENT parameter list is
            // a new overload. We match an earlier entry only when the parameter
            // types are identical (a redeclaration / the definition of a forward
            // decl). Two same-parameter entries with different RETURN types are
            // not overloadable — an error.
            int existing = -1;
            for (std::size_t idx = 0; idx < tree.entries.size(); idx++) {
                parse::Entry const& pe = tree.entries[idx];
                if (pe.kind == parse::EntryKind::kFunction && pe.owner_ns_frame < 0
                    && pe.name == ch->name && pe.param_types == param_types) {
                    existing = (int)idx;
                    break;
                }
            }
            if (existing >= 0) {
                // The entry keeps its FIRST spelling's required count: a definition
                // may omit the declaration's defaults (classify's reconcileDefaults
                // checks that it adds or changes none).
                mergeFunctionRedecl(tree, existing, *ch, diag);
                continue;
            }
            // A plain function beside a same-name TEMPLATE is legal:
            // plain-beats-template dispatch (plain set first, template
            // fallback).
            // No matching-signature function. A same-name NON-function entry (a
            // class / alias / enum / namespace / const) is a collision, not an
            // overload — find one and report.
            int clash = -1;
            for (int id : tree.live_entry_ids) {
                parse::Entry const& pe = tree.entries[id];
                if (pe.name == ch->name && pe.owner_ns_frame < 0
                    && pe.parent_frame_id == parse::currentFrameId(tree)
                    && pe.kind != parse::EntryKind::kFunction) {
                    clash = id;
                    break;
                }
            }
            if (clash >= 0) {
                parse::Entry const& prev = tree.entries[clash];
                reportNameCollision(diag, "Duplicate declaration of '" + ch->name + "'.",
                                    prev.file_id, prev.tok, ch->file_id, ch->name_tok);
                continue;
            }
            parse::Entry e;
            e.kind = parse::EntryKind::kFunction;
            e.name = ch->name;
            e.slids_type = ch->return_type;
            e.param_types = std::move(param_types);
            e.param_mutables = paramMutables(*ch);
            e.num_required = num_required;
            e.file_id = ch->file_id;
            e.tok = ch->name_tok;
            e.defined = is_def;
            e.is_external = !is_def && fileIsImported(tree, ch->file_id);
            e.is_foreign = ch->is_foreign;
            if (is_def) {
                e.def_file_id = ch->file_id;
                e.def_tok = ch->name_tok;
            }
            ch->resolved_entry_id = parse::addEntry(tree, std::move(e));
            continue;
        }
        if (ch->kind == parse::Kind::kVarDeclStmt && ch->is_const) {
            // A qualified file-scope const (`const int C:k = 7;`) was relocated into
            // its target class by relocateOutOfLineMembers, so only a local const is
            // here.
            resolveDeclType(tree, ch->return_type, ch->file_id, ch->tok, diag);
            // A non-scalar const at file scope is a not-mutable GLOBAL (allocated,
            // not substituted). Globals now have storage (the compound-lazy path,
            // desugar.cpp:2489), but the const path has not been routed through it
            // yet, so this stays a diagnostic — see todo.txt FEATURES.
            if (constNeedsStorage(ch->return_type)) {
                diagnostic::report(diag, {ch->file_id, ch->name_tok,
                    "A const variable of a non-scalar type (array, tuple, class, or "
                    "pointer) requires global storage, which is not yet supported.", {}});
            }
            int existing = parse::findInFrame(tree, parse::currentFrameId(tree), ch->name);
            if (existing >= 0) {
                parse::Entry const& prev = tree.entries[existing];
                reportNameCollision(diag, "Duplicate declaration of '" + ch->name + "'.",
                                    prev.file_id, prev.tok, ch->file_id, ch->name_tok);
                continue;
            }
            ch->resolved_entry_id = addVarEntry(tree, parse::EntryKind::kConst, *ch);
            continue;
        }
        if (ch->kind == parse::Kind::kVarDeclStmt && ch->is_global) {
            // A file-scope GLOBAL — mutable static storage in the unnamed global
            // namespace (reached bare or via `::`). Register a kGlobalVar in the
            // global frame (owner_ns_frame < 0 so it resolves bare); constfold
            // folds its init, codegen emits the `internal @`-global.
            if (ch->return_type != widen::kNoType)
                resolveDeclType(tree, ch->return_type, ch->file_id, ch->tok, diag);
            int existing = parse::findInFrame(tree, parse::currentFrameId(tree), ch->name);
            if (existing >= 0) {
                // A header-declared global MERGES with its definition here (decl+def).
                int merged = tryMergeGlobalDecl(tree, existing, *ch);
                if (merged >= 0) { ch->resolved_entry_id = merged; continue; }
                parse::Entry const& prev = tree.entries[existing];
                reportNameCollision(diag, "Duplicate declaration of '" + ch->name + "'.",
                                    prev.file_id, prev.tok, ch->file_id, ch->name_tok);
                continue;
            }
            // kNoType stays as-is when inferred — classify fills it.
            ch->resolved_entry_id = addVarEntry(tree, parse::EntryKind::kGlobalVar, *ch);
            continue;
        }
        if (ch->kind == parse::Kind::kAliasDecl) continue;     // handled above
        if (ch->kind == parse::Kind::kNamespaceDecl) continue; // handled above
        if (ch->kind == parse::Kind::kClassDef) continue;      // handled above
        if (ch->kind == parse::Kind::kEnumDecl) continue;      // handled above
        // Other top-level shapes not supported today. Grammar rejects them; if one
        // slips through, it's a grammar bug.
        diagnostic::report(diag, {ch->file_id, ch->tok,
            "Only function definitions, function declarations, "
            "constants, and globals are allowed at file scope.", {}});
    }

    // Pass 1b-enum — resolve file-scope enum member init expressions now that
    // every program-scope entry is registered, so a member init can reference a
    // file-scope const (registration happened early in Pass 1a-enum).
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kEnumDecl) {
            resolveEnumMemberInits(tree, *ch, diag);
        }
    }

    // Pass 1a-func-alias — every function (namespace AND file-scope) is now registered
    // with a RESOLVED signature, so duplicate each function alias's target overloads
    // under the alias name; they join the overload set for the passes below.
    processFuncAliases(tree, diag);

    // Pass 1a-class-tmpl-snapshot — every file-scope entry is registered and the
    // file-level namespace imports are open, so capture each CLASS template's
    // definition-point visibility now, BEFORE the first expression/body walks
    // (Pass 1b / Pass 2) can demand an instance. A namespace member's body
    // resolves with its owner chain open — reconstruct and push that chain
    // around the capture. (A block-scope template snapshots at its own site;
    // resolveScopeBodies refreshes a member's snapshot with the natural chain.)
    for (auto& [tid, ti] : tree.templates) {
        if (!ti.def || ti.def->kind != parse::Kind::kClassDef) continue;
        if (ti.snapshot_taken) continue;
        std::vector<int> chain = ownerChain(tree, tid);
        for (auto it = chain.rbegin(); it != chain.rend(); ++it)
            tree.open_ns_frames.push_back(*it);
        snapshotTemplate(tree, *ti.def, diag);
        for (std::size_t i = 0; i < chain.size(); i++)
            tree.open_ns_frames.pop_back();
    }

    // Pass 1b — walk each top-level const's / global's init expression to resolve
    // ident references. By now every program-scope entry is in the table,
    // so forward refs between globals resolve cleanly.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (!ch || ch->kind != parse::Kind::kVarDeclStmt
            || !(ch->is_const || ch->is_global)) continue;
        if (isQualified(*ch)) continue;   // inline member init resolved above
        for (auto& init : ch->children) {
            if (init) resolveExpr(tree, *init, diag);
        }
        // A global's const-expression array dims (`g_a[kN]`); constfold bakes them.
        for (auto& d : ch->dim_exprs) {
            if (d) resolveExpr(tree, *d, diag);
        }
    }

    // Pass 1b-alias-dims — resolve a const-expression array dim in a file-scope
    // alias TARGET (`alias V = int[N]`) now every program-scope const exists.
    // constfold folds + bakes it and refreshes the alias's eager uses.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kAliasDecl) {
            for (auto& d : ch->dim_exprs) {
                if (d) resolveExpr(tree, *d, diag);
            }
        }
    }

    // (Default copy/move/swap ops are synthesized inside resolveScopeBodies — the single
    // choke point every class-body pass funnels through — so file-scope AND local classes
    // are covered by one mechanism; no per-driver synthesis pass here.)

    // Pass 2 — walk each top-level function body. A TEMPLATE's body stays pristine;
    // this is where its scope snapshot is taken (every file-scope entry is registered
    // by now, so the snapshot has the same forward-ref visibility a real body would).
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (!ch) continue;
        // A header's BODYLESS template declaration still snapshots (a consumer
        // instantiates a declaration-only instance from it — the signature
        // resolution needs the same visibility).
        if (ch->kind == parse::Kind::kFunctionDecl && !ch->type_params.empty()) {
            if (tree.templates.count(ch->resolved_entry_id))
                snapshotTemplate(tree, *ch, diag);
            continue;
        }
        if (ch->kind == parse::Kind::kFunctionDecl) {
            // A file-scope forward decl (header or local) has no body pass; its
            // signature const-exprs still resolve — the one funnel.
            resolveSignatureConstExprs(tree, *ch, diag);
            continue;
        }
        if (ch->kind != parse::Kind::kFunctionDef) continue;
        if (!ch->type_params.empty()) { snapshotTemplate(tree, *ch, diag); continue; }
        resolveFunctionBody(tree, *ch, diag);
    }

    // Pass 2-global-region — the `global;` scope rules over `main`. If main opens the
    // scope itself, access before/after it (and a second `global;`) is an error; if it
    // does not, the scope is auto-inserted over all of main, so everything is active.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kFunctionDef && ch->name == "main") {
            // Check main's CHILDREN for an explicit `global;` (main itself is a
            // kFunctionDef, which subtreeOpensGlobalScope treats as a scope boundary).
            bool opens = false;
            for (auto& c : ch->children)
                if (c && subtreeOpensGlobalScope(*c)) { opens = true; break; }
            checkGlobalRegion(tree, *ch, /*active=*/!opens, diag);
        }
    }

    // Pass 2-scope — the BODY phase for every file-scope namespace and class:
    // field-default exprs, member const/enum inits, and member function bodies
    // (methods/ctor/dtor or free functions), recursing into nested scopes — a
    // class in a namespace, a namespace in a class — through the ONE
    // resolveScopeBodies routine. Every entry/type exists by now (registration +
    // the global two-phase + the lifecycle fixpoint all ran), so this folds in the
    // former 1b member-init / field-default passes: order within the body phase is
    // free.
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch && ch->kind == parse::Kind::kClassDef) {
            if (!ch->type_params.empty()) continue;   // a pattern has no body phase
            resolveScopeBodies(tree, *ch, /*isClass=*/true, diag);
        } else if (ch && ch->kind == parse::Kind::kNamespaceDecl) {
            resolveScopeBodies(tree, *ch, /*isClass=*/false, diag);
        }
    }

    // Instantiation-stage demands (this TU is every loaded source's sibling): the CLASS
    // flavors instantiate here — a demanded spelling rides resolveDeclType
    // exactly like a local use, memoized against any use this file already
    // made. Function / method flavors wait for classify, where those
    // instances mint. Runs BEFORE the drain so demanded bodies drain with
    // everything else.
    for (auto& d : tree.inst_demands) {
        widen::TypeRef t = widen::intern(d.spelling);
        if (widen::form(t) != widen::Type::Form::kTmplUse) {
            diagnostic::report(diag, {-1, -1,
                "Bad instantiation demand '" + d.spelling + "'.", {}});
            d.consumed = true;
            continue;
        }
        std::string name = widen::get(t).name;
        bool reported = false;
        int id = lookupAliasTemplateEntry(tree, name, -1, -1, diag, reported);
        if (id >= 0 && tree.entries[id].kind == parse::EntryKind::kClass
            && tree.entries[id].is_template) {
            resolveDeclType(tree, t, -1, -1, diag);
            d.consumed = true;
            // A METHOD demand: classify's lazy sweep builds it in this flavor.
            if (!d.method.empty()) tree.method_demands.push_back({t, d.method});
            continue;
        }
        // else: a function / method template spelling — classify's turn — or
        // an unknown name, reported as a leftover there. Its type arguments
        // resolve HERE, like any use: a class-template spelling becomes the
        // instance type a call inside this source binds, so the two share one
        // instance (the bare spelling keyed a second, duplicate one).
        for (widen::TypeRef a : widen::get(t).slots) {
            resolveDeclType(tree, a, -1, -1, diag);
            d.args.push_back(a);
        }
    }

    // Pass 2-tmpl-class — the deferred BODY phase for every class-template
    // instance minted during resolve: every file-scope body has resolved and
    // every snapshot is taken, so re-enter each instance under its template's
    // snapshot (T re-bound). A body may demand further instances — the drain
    // loops to empty — then every instance node splices into its host list
    // after its template, where the remaining passes (munge below, then
    // constfold/classify/desugar/codegen) walk it like any class. (The alias
    // check first: resolving a concrete base may mint a flavor to drain.)
    checkTemplateAliasRoots(tree, diag);
    drainClassTemplateBodies(tree, diag);

    // A class template whose `...` was never closed — used or not — errors.
    // Cross-TU completion works (the header's incomplete template closes via
    // the loaded source's completing re-open — canon test/import Grow), so
    // reaching here means NO loaded opening closed it. (A USED open template
    // reported at its use; open_reported keeps this to one diagnostic.)
    for (auto& [tid, ti] : tree.templates) {
        if (!ti.def || ti.def->kind != parse::Kind::kClassDef) continue;
        // THE GUARD: a header template whose source this TU did not load is
        // completed elsewhere (the instantiation stage), like any incomplete
        // header class.
        int hf = ti.def->file_id;
        if (fileIsImported(tree, hf) && !fileIsSibling(tree, hf)
            && !tree.header_source_loaded[hf]) continue;
        if (ti.cls_open && !ti.open_reported) {
            ti.open_reported = true;
            diagnostic::report(diag, {ti.def->file_id, ti.def->name_tok,
                "Class template '" + ti.def->name + "' is declared incomplete "
                "('...') and never completed; close it with a re-open that "
                "omits the '...'.", {}});
        }
    }
    tree.resolve_done = true;

    // Pass 3 — orphan declarations. A function declared but never defined
    // (anywhere, used or not) is a compile error: a call to it would emit a
    // `declare` with no `define` and llc would reject the IR. Caret at the
    // declaration's name. (Cross-TU `.slh` headers legitimately declare-only —
    // their entries are flagged is_external at registration and skipped below.)
    for (parse::Entry const& e : tree.entries) {
        // A PURE virtual (`= delete`) is intentionally bodyless — not an orphan.
        // An EXTERNAL declaration (from an imported `.slh`) is defined in another
        // translation unit and linked in — also not an orphan here. A FOREIGN import
        // (`= import`) binds a C library symbol at link — likewise (stage 1 gates it to
        // file / namespace scope at PARSE, so no block/class foreign entry reaches here).
        // A DELETED method has no definition by design.
        if (e.kind == parse::EntryKind::kFunction && !e.defined && !e.is_pure
            && !e.is_deleted
            && !e.is_external && !e.is_foreign
            && !e.name.empty()) {   // a RETIRED entry (mergeNamespaceFunction) is no decl
            // A forward declaration is SATISFIED by a same-signature DEFINITION in
            // the same scope. A free function merges its decl + def into ONE entry
            // (Pass 1a, matched by signature); a class METHOD's decl + def stay
            // SEPARATE entries (registered before types resolve), so match them here
            // — parity with bare functions ("a method is a function").
            bool defined_elsewhere = false;
            for (parse::Entry const& q : tree.entries) {
                // Same EXACT scope: owner_ns_frame (class/namespace) AND
                // parent_frame_id (a nested function's host body) — else a nested
                // `bar` in one host would wrongly satisfy a decl in another.
                if (&q != &e && q.kind == parse::EntryKind::kFunction && q.defined
                    && q.name == e.name && q.owner_ns_frame == e.owner_ns_frame
                    && q.parent_frame_id == e.parent_frame_id
                    && q.param_types == e.param_types) {
                    defined_elsewhere = true;
                    break;
                }
            }
            if (defined_elsewhere) continue;
            diagnostic::report(diag, {e.file_id, e.tok,
                "Function '" + e.name + "' is declared but never defined.", {}});
        }
    }

    // mungeParamTypes — non-primitive params must be pointers or arrays; a tuple /
    // class VALUE param is rejected (param types are now resolved).
    for (auto& ch : program->children) {
        // THE VISIBILITY RULE: this child's file is the use site.
        AccessFileScope afs(tree, ch ? ch->file_id : -1);
        if (ch) mungeParamTypes(tree, *ch, diag);
    }

    // A GLOBAL of a RUNTIME-SIZED type (a bare imported-opaque class, a computed-
    // layout class, a tuple/array embedding one — sizeIsDynamic) is LEGAL since
    // 2026-09-16: static storage cannot be sized by a link-time value, so codegen
    // gives the symbol a POINTER SLOT and the global's first-touch thunk heap-
    // allocates the object (readme.txt GLOBALS; readme-classes.txt OPAQUE CLASSES).

    parse::popFrame(tree);
}

}  // namespace resolve
