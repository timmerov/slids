#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "diagnostic.h"
#include "token.h"   // token::ImportStmt — the consumed import statements
#include "widen.h"   // widen::TypeRef — the structured type handle

namespace parse {

enum class Kind {
    kProgram,
    kFunctionDef,
    kFunctionDecl,
    kVarDeclStmt,
    kAssignStmt,
    kAugAssignStmt,  // name = lhs, text = op (e.g. "+", "&&"); children[0] = rhs
    kStoreStmt,      // store through an lvalue EXPRESSION (not a bare name):
                     // children[0] = lvalue expr (e.g. kDerefExpr), [1] = rhs.
                     // Used for `ref^ = v`; future array/field stores route here.
    kDestructureStmt,// `(a, b, ) = tuple;` — children[0] = rhs tuple expr,
                     // [1..] = target lvalues in slot order; a NULL child is an
                     // empty/skipped slot. Arity must match the rhs tuple.
    kMoveStmt,       // `a <-- b;` — a specialized assignment: children[0] = lhs
                     // lvalue expr, [1] = rhs. Copies rhs into lhs (widen / ptr-
                     // cast rules), then NULLS every addressable pointer leaf of
                     // the rhs. Desugar lowers it to a copy-assign + nullptr-
                     // stores; never reaches codegen.
    kSwapStmt,       // `a <--> b;` — exchange. children[0]/[1] = the two lvalue
                     // exprs (EXACTLY the same type). Desugar lowers it to a temp
                     // + three assigns; never reaches codegen.
    kDeleteStmt,   // delete p; — frees the pointer and nulls it. children[0] = the
                   // pointer lvalue (a variable). Phase 4: lowers to free() + store
                   // null; destructors land with classes (Phase 5).
    kDtorCallStmt, // lvalue.~(); — explicit destructor call (placement cleanup):
                   // runs the dtor on the receiver, NO free. children[0] = the class
                   // lvalue (the object whose destructor runs).
    kCallStmt,
    kMethodCallStmt, // obj.method(args); — name = method, children[0] = receiver
                     // lvalue, children[1..] = args. Desugar lowers to a normal
                     // call of the lifted <Class>__method with `^receiver` prepended.
    kCallExpr,     // value-producing call; name = callee, children = args
    kIndirectCallExpr, // a call THROUGH a function pointer, `fp^(args)`: children[0] =
                   // the function-pointer VALUE (`fp`, not the deref), children[1..] =
                   // the args. classify types it from the pointer's signature (the
                   // param_types / return_type it stamps); desugar lowers it to an
                   // ast kCallExpr flagged `indirect`.
    kExprStmt,     // expression evaluated for effect, value discarded; children[0] = expr
    kAliasDecl,    // alias Name = Type; name = alias, return_type = target spelling
                   // bare `alias Ns;` (no `=`): name = last segment, qualifier =
                   // leading namespace segments, global_qualified for `::`
    kNamespaceDecl,// Name { members }; name = namespace, children = member decls.
                   // Consumed by resolve+desugar; never reaches codegen.
    kClassDef,     // Name(field-list){body} — a class. name = class, params =
                   // kParam fields (children[0] = optional default value), children
                   // = body member defs (definitions only; empty in the trivial
                   // bucket). resolve records a ClassInfo + interns the named-tuple
                   // type; desugar drops the node (construction lowers at the use
                   // site). A class "is a namespace + a named tuple".
    kFieldExpr,    // postfix `base.name` — a named field of a class lvalue.
                   // children[0] = base (a class lvalue), name = field name.
                   // classify infers it to the field type (via the class's
                   // ClassInfo); desugar lowers it to a kIndexExpr over the field's
                   // slot index, so it never reaches codegen (a class is a named
                   // tuple — slot access by name).
    kEnumDecl,     // enum [type] [Name] ( members ); name = enum (empty =
                   // anonymous), return_type = underlying type (default int),
                   // children = kVarDeclStmt members (is_const, optional init).
                   // Resolve lowers to alias + namespace + consts (named) or
                   // bare consts (anonymous); desugar drops it.
    kReturnStmt,
    kBlockStmt,    // { stmts } — a nested lexical scope; children = statements.
    kIfStmt,       // if (cond) then [else else]; children[0] = condition expr,
                   // [1] = then-branch (kBlockStmt), [2] = optional else-branch
                   // (kBlockStmt, or kIfStmt for `else if`).
    kWhileStmt,    // while (cond) body; children[0] = condition expr,
                   // [1] = body (kBlockStmt). Pre-condition: body may run zero
                   // times.
    kDoWhileStmt,  // post-condition while — slids `while { body } (cond);`.
                   // children[0] = condition expr, [1] = body (kBlockStmt). Body
                   // runs at least once; condition tested after each iteration.
    kForLongStmt,  // long-form for — `for (varlist) (cond) {update} {body}`.
                   // children[0] = condition, [1] = update (kBlockStmt),
                   // [2] = body (kBlockStmt), [3..] = varlist (kVarDeclStmt each).
                   // The canonical for node; other for shapes desugar TO this.
    kForEnumStmt,  // `for (var : Enum) {body}`. children[0] = loop-var decl,
                   // [1] = enum-ref (kIdentExpr), [2] = body. resolve rewrites it
                   // in place into a kForLongStmt over the enum's first..last
                   // members; never survives to constfold/classify/codegen.
    kForArrayStmt, // `for ([type] var : arr) {body}` over a fixed-size 1-D array.
                   // The grammar emits a kForEnumStmt carrier; resolve discovers
                   // the array iterable, UNDERSTANDS it in scope (loop var bound to
                   // the element, body resolved, DA run, one-dim / by-ref-match
                   // validated) and re-tags the node to this kind WITHOUT lowering.
                   // desugar lowers it to a kForLongStmt (a `_$idx` counter + a
                   // per-iteration element binding). children[0] = loop-var decl
                   // (no init — the binding is synthesized; kind flipped to
                   // kAssignStmt to flag a typeless REUSE), [1] = array ident,
                   // [2] = body (kBlockStmt).
    kForTupleStmt, // `for ([type] var : tup) {body}` over a homogeneous tuple —
                   // a literal `(7,4,2)` (spilled to a temp), an lvalue (a tuple
                   // local / `ref^` / index, iterated in place), or an rvalue call
                   // (spilled). The grammar emits a kForEnumStmt carrier; resolve
                   // discovers the tuple iterable, UNDERSTANDS it in scope (loop
                   // var bound to a slot, body resolved, DA run, homogeneity
                   // validated for non-literals) and re-tags this kind WITHOUT
                   // lowering. desugar lowers it to a kForLongStmt: a `_$idx`
                   // counter + a `_$iter` iterator that walks the slots (built as
                   // `<T[]><void^>` of the storage address, so a `ref^` iterable
                   // dodges addr-of-through-deref) + a per-iteration binding (by
                   // value `v = _$iter^`, by ref `v = _$iter`). children[0] =
                   // loop-var decl (kind flipped to kAssignStmt to flag a typeless
                   // REUSE), [1] = iterable expr, [2] = body.
    kForRangedStmt,// `for ([type] var : start .. [cmp] end [op step]) {body}` —
                   // the short ranged form, kept intact through resolve/constfold/
                   // classify (which UNDERSTAND it in scope) and lowered to a
                   // kForLongStmt by desugar. children[0] = loop-var decl (init =
                   // start), [1] = end expr, [2] = step expr (or null => 1),
                   // [3] = body (kBlockStmt). text = cmp ("<"/"<="/">"/">="/"!="),
                   // name = op ("+"/"-"/"*"/"/"/"<<"/">>"; when omitted, "-"
                   // for ">"/">=", else "+"). range_dotdot_tok = the
                   // `..` token (empty-range caret); label = the loop's `:label`.
    kBreakStmt,    // break; — exits the nearest enclosing loop OR switch.
    kContinueStmt, // continue; — jumps to the nearest enclosing loop's test
                   // (switch frames are transparent to continue).
    kVoidStmt,     // void; — a no-op statement, legal anywhere in a runtime code
                   // block. Its only effect: the block that directly contains one
                   // is treated as reachable — the unreachable-statement
                   // diagnostic (constant-condition dead branches in classify,
                   // 2A dead tails in resolve) is suppressed for that block. No
                   // effect on any other diagnostic. desugar drops it on copy.
    kGlobalScopeStmt, // `global;` — opens the global lifetime for its enclosing
                   // scope; at that scope's exit the lazy-global dtor registry runs.
                   // Auto-inserted at the top of `main` when absent.
    kSwitchStmt,   // switch (value) { C: {..} default: {..} }. children[0] =
                   // scrutinee expr, [1..] = kCaseClause (source order).
    kCaseClause,   // one clause of a switch: a label-list + a body block.
                   // children[0..n-2] = labels (each a const-expr; nullptr => a
                   // `default` label), children.back() = body kBlockStmt. text ==
                   // "continue" marks a trailing fall-through into the next clause
                   // (else the clause exits the switch at its body's `}`).
    kStringLiteral,
    kIntLiteral,
    kUintLiteral,
    kCharLiteral,
    kBoolLiteral,
    kFloatLiteral,
    kNullptrLiteral,// `nullptr` — a typeless null pointer (internal type
                    // "anyptr"); coerces to any reference/iterator type.
    kIdentExpr,
    kUnaryExpr,    // text = op ("+", "-", "!", "~"); children[0] = operand
    kBinaryExpr,   // text = op (e.g. "+", "<<", "&&"); children[0] = lhs, [1] = rhs
    kPreIncExpr,   // text = op ("++"/"--"); children[0] = operand lvalue
    kPostIncExpr,  // text = op ("++"/"--"); children[0] = operand lvalue
    kAddrOfExpr,   // prefix `^lvalue` — address-of; yields a reference (T^).
                   // children[0] = operand lvalue.
    kDerefExpr,    // postfix `lvalue^` — dereference; yields the pointee as an
                   // lvalue. children[0] = operand (a reference/iterator).
    kIndexExpr,    // postfix `base[index]` — array subscript, an element lvalue.
                   // children[0] = base (array or a nested kIndexExpr),
                   // [1] = index expr. `a[x][y]` nests: ((a[x])[y]).
    kTupleExpr,    // anonymous tuple literal `(e0, e1, ...)` — children = slots.
                   // (size-1 collapses to the bare expr at parse; the comma marks
                   // a tuple.) inferred_type = the kTuple type from classify.
    kCastExpr,     // prefix `<Type^> operand` — pointer reinterpret cast.
                   // return_type = target type spelling; children[0] = operand.
                   // The address is unchanged; only the static type changes.
    kConvertExpr,  // `(Type=expr)` value/type conversion — assignment to a temp.
                   // return_type = target value type; children[0] = operand. Unlike
                   // kCastExpr (reinterpret bits), this CHANGES the bits (trunc /
                   // ext / fp<->int / sign reinterpret / non-null test). Chains
                   // `(A=B=expr)` nest right-to-left as one kConvertExpr per link.
    kNewExpr,      // new T / new T[n] / new(addr) T[n] — heap or placement alloc.
                   // return_type = element type T; children[0] = array-size expr
                   // (or null for a single object), [1] = placement-address expr
                   // (or null for a heap allocation). Yields T^ (single) or T[]
                   // (array). Phase 4: primitives only (no constructors).
    kSizeofExpr,   // sizeof(T) / sizeof(expr) — byte size as an `intptr`.
                   // return_type = a type-operand spelling (grammar) OR the
                   // underlying of an ident naming a type (resolve); else
                   // children[0] = the value expression whose type is measured.
                   // classify computes the size and rewrites this to kIntLiteral.
    kStringifyType,// ##type(expr) — children[0] = operand expression. classify
                   // infers the operand's type and rewrites this node in place
                   // to a kStringLiteral holding the type name; never survives
                   // classify. (The other ## macros are kStringLiteral at parse.)
    kParam,        // function parameter; name = ident, return_type = declared type
};

// One `|`-term of a TYPE SET (`alias Name = <a|b|!c>;`) in parse (spelling) form.
// Resolve turns the list into a Tree::typesets TypeSet (names looked up, type
// spellings resolved); membership is then tested left to right.
struct SetTerm {
    enum class K {
        kType,      // a type spelling (`int`, `int^`, `(int,int)`, `Vec<int>`) or a
                    //   bare identifier (a set name or a class/alias name — resolve
                    //   decides which)
        kAnyRef,    // `^`   — any reference/pointer type (any pointee, any depth)
        kAnyIter,   // `[]`  — any iterator type
        kArray,     // `[N]` / `[N][M]` — a fixed-size array of EXACTLY array_depth
                    //   dimensions (depth-exact: a 2-D array does not match `[N]`).
                    //   The bracket identifiers are wildcards here; they BIND only
                    //   in a template's `T=` constraint (SpecConstraint).
        kAnyTuple,  // `()` / `(N)` — any unnamed tuple (slids has no 1-tuples, so a
                    //   lone identifier in parens is always an arity wildcard)
    };
    K kind = K::kType;
    bool remove = false;            // `|!term` — a match REMOVES (sets are built L2R)
    std::string ident;              // kType: bare-identifier element; else empty
    widen::TypeRef spelling = widen::kNoType;  // kType: full type spelling otherwise
    int array_depth = 0;            // kArray: number of `[..]` groups
    int tok = -1;
};

// The `= <...>` / `= !<...>` payload of a TYPE-SET alias declaration.
struct TypeSetDecl {
    bool complement = false;        // leading `!` — matches everything EXCEPT members
    std::vector<SetTerm> terms;
};

// A function template's SPECIALIZATION constraint (`countof<T=...>`). The
// constraint restricts which deduced T selects this arm, and its fresh
// identifiers BIND at instantiation: an array pattern's element type (elem_binder,
// a type) and per-dimension extents (dim_binders, compile-time intptr consts);
// a tuple pattern's arity (arity_binder, an intptr const). Only an unused
// ELEMENT-TYPE binder is an error — a size binder is syntactically required to
// spell the pattern and may go unused (canon tmpl_special.sl).
struct SpecConstraint {
    enum class K {
        kSetName,    // `T=Primitives` — a type-set name, or a concrete type name
        kArray,      // `T=A[N]` / `T=[N]` / `T=[N][M]` — depth-exact fixed array
        kTuple,      // `T=()` / `T=(N)` — any unnamed tuple
        kInlineSet,  // `T=<int|float>` / `T=!<...>` — an anonymous type set,
                     //   the full term grammar; patterns are wildcards here
                     //   (an inline set BINDS nothing — binders need the
                     //   direct kArray / kTuple constraint forms)
    };
    K kind = K::kSetName;
    std::string set_name;                   // kSetName: a bare identifier (set
                                            //   or type name — resolve decides)
    widen::TypeRef type_spelling = widen::kNoType;  // kSetName: a full TYPE
                                            //   spelling instead (`T=int`,
                                            //   `T=int^`, `T=(int,int)`,
                                            //   `T=Vec<int>`) — a one-type set
    int name_tok = -1;
    std::string elem_binder;                // kArray: optional element-type binder
    int elem_binder_tok = -1;
    std::vector<std::string> dim_binders;   // kArray: one identifier per dimension
    std::string arity_binder;               // kTuple: optional arity binder
    std::unique_ptr<TypeSetDecl> inline_set;  // kInlineSet: the term list
};

struct Node {
    Kind kind;
    std::string name;            // function name, callee name, variable name
    std::string text;            // literal value (string / int as text / char codepoint)
    widen::TypeRef return_type = widen::kNoType;  // function return / VarDecl declared type
    std::vector<std::unique_ptr<Node>> dim_exprs;  // kVarDeclStmt array dims that are
                                 // const-EXPRESSIONS (not literals): one slot per
                                 // array dim, null for a literal dim, the expr for
                                 // a const-expr dim. The type spelling carries a
                                 // provisional `[1]` at each; constfold folds the
                                 // expr and bakes the real size in. Empty when the
                                 // decl has no const-expr dim.
    std::vector<int> return_type_seg_toks;  // per-segment tokens of a qualified type
                                 // spelling in return_type (for precise carets);
                                 // empty for primitives / non-captured sites
    widen::TypeRef nominal_type = widen::kNoType;   // literal nodes: from constfold
    widen::TypeRef inferred_type = widen::kNoType;  // classify: expr in-context type
    widen::TypeRef op_type = widen::kNoType;        // classify: binary's computational type
    std::string alias_label;     // classify: the alias/enum NAME this expr carries as
                                 // a label (else empty). inferred_type/op_type stay
                                 // the erased underlying for width math + codegen;
                                 // this parallel label is what ##type reports. Sticky
                                 // alias+alias / alias+literal, dropped on a mismatch.
    widen::TypeRef strong_type = widen::kNoType;  // constfold: a folded/substituted literal that came
                                 // from a STRONG (typed) const carries that const's
                                 // type here (empty = weak literal). Propagated through
                                 // the fold so an inferred typeless const can tell a
                                 // strong rhs (takes its type) from a bare-literal rhs.
    int file_id = -1;            // source file of the construct
    int tok = -1;                // index into token::List::tokens for error attribution
    int name_tok = -1;           // ident token for named constructs (VarDecl, FunctionDef/Decl, Param)
    int resolved_entry_id = -1;  // classify: ident / lhs / callee -> Tree::entries index
    int range_dotdot_tok = -1;   // kForRangedStmt (and the kForLongStmt an enum-for
                                 // lowers to): the `..` token (>= 0 marks
                                 // range-derived; the caret for the "Invalid
                                 // range." empty-range check)
    int for_reuse_id = -1;       // kForLongStmt a for-class lowers to: the EXISTING
                                 // variable its typeless head reuses (Tree::entries
                                 // index; name / name_tok = the head's). classify
                                 // judges its type, which resolve may not know yet.
    // A loop's explicit `:label` (empty = the keyword default for/while), parsed
    // after the body. On a kBreakStmt/kContinueStmt: `text` holds a numbered
    // argument (digits), `name` a named argument (label, incl. the for/while
    // keyword); both empty = naked. resolve stamps loop_levels = hops outward in
    // the loop/switch context stack to the resolved target (0 = innermost),
    // consumed by codegen; -1 until resolved.
    std::string label;
    int loop_levels = -1;
    bool is_const = false;       // kVarDeclStmt: declared with leading `const`
    bool const_method = false;   // kFunctionDef: a `const` between the return type and the
                                 // method/operator name (`Ret const m(...)`) — const receiver.
                                 // PARSE-ONLY today; the const-self semantics are deferred.
    bool is_global = false;      // kVarDeclStmt: a GLOBAL variable (`global T x=…;`
                                 // or a bare file-scope decl) — mutable static
                                 // storage; resolve registers it as kGlobalVar.
    int global_group_id = -1;    // >=0: a member var-decl / ctor / dtor dissolved from
                                 // a LAZY anonymous group (resolve explodes it into
                                 // bare siblings); collectGlobals rebuilds the shared
                                 // sentinel/ctor/dtor GlobalGroup keyed by this id.
    bool is_reopen = false;      // kClassDef: a RE-OPEN of an existing class (resolve
                                 // points resolved_entry_id at the primary's entry; the
                                 // class BODY passes skip this node). A re-open adds only
                                 // body members, EXCEPT an INCOMPLETE class (see
                                 // is_incomplete), where a re-open may append fields.
    bool is_incomplete = false;  // kClassDef: the field tuple ends with a trailing `...`
                                 // — an INCOMPLETE class. A later same-scope re-open may
                                 // append fields until one CLOSES it (a re-open whose
                                 // field tuple omits the trailing `...`).
    bool completeness_neutral = false;  // kClassDef: a flavor's clone of a CONSUMER's
                                 // aliases-only re-open of a header template — the
                                 // per-flavor merge takes its aliases but never
                                 // reads or changes the class's open/closed state
                                 // (that is the header's, checked at registration).
    bool is_usurper = false;     // kClassDef: the anonymous zero-field DERIVED class a
                                 // REFINEMENT desugars to — `Class : $Class()` minted in a
                                 // run-time scope, registered under the REFINED class's own
                                 // name so it shadows it for the whole scope. Its `_$base`
                                 // param carries the refined class's ALREADY-RESOLVED handle
                                 // (registerClassBody must not re-resolve the spelling — in
                                 // this frame the name means the usurper itself).
    bool usurper_vetted = false; // kClassDef[is_usurper]: checkUsurpers has already run
                                 // over this node's members. Relocation runs TWICE over
                                 // a function body (resolveFunctionBody, then
                                 // resolveStmtList), and a rejection must be reported
                                 // once.
    widen::TypeRef usurped_type = widen::kNoType;
                                 // kIdentExpr: an instance whose DECLARED type mentions a
                                 // class refined in this scope, re-typed through the usurper
                                 // (`Data[5]` -> `$Data[5]`). resolve stamps it — only
                                 // resolve knows the scope; classify reads it instead of the
                                 // entry's type, so the use finds the refined members while
                                 // the declaration outside keeps its own type.
    bool is_construction = false; // kCallStmt/kCallExpr: a `Class(args)` nameless
                                 // class construction (target resolved to a kClass),
                                 // NOT a function call. resolve sets it; classify
                                 // builds the per-field construction tuple; desugar
                                 // lowers it to a synthetic kVarDeclStmt.
    bool is_temp_init = false;   // kConvertExpr: a `Type(value)` NAMELESS PRIMITIVE
                                 // TEMPORARY — bound by the DECL-INIT rules (fit-check,
                                 // no implicit narrow), NOT the truncating conversion
                                 // grid. The primitive twin of `Class(args)`.
    bool ctor_no_args = false;   // kCallExpr[is_construction]: the source named NO ctor
                                 // arguments (`Class` / `Class()`), so the object is
                                 // DEFAULT-constructed. Read by the operator-chain lowering:
                                 // a DEFAULT head may be seeded with the cheaper `op=`, but a
                                 // head built WITH args must use `op<OP>=` — an `op=` there
                                 // would discard the very arguments it was constructed with.
    bool ctor_lowered = false;   // kCallExpr[is_construction]: classifyConstruction has
                                 // ALREADY wrapped the args into the per-field construction
                                 // tuple. inferExpr has no re-entry guard and an OVERLOADED
                                 // call infers its args TWICE — context-free to rank, then
                                 // again with the chosen param type — so a second lowering
                                 // would wrap the FIRST pass's tuple as a lone initializer
                                 // and check it against the class's field count.
    bool class_op_chain = false; // kBinaryExpr / kUnaryExpr: a class-PRODUCING operator.
                                 // classify RESOLVES it and STAMPS it (the candidate ids below +
                                 // inferred_type = the result class = the OPERAND's class — the
                                 // LHS operand of a binary) but does NOT lower it — desugar's
                                 // chain lowering builds the
                                 // accumulator and the op calls, because eliding the temp into
                                 // the destination needs the chain AND its destination together
                                 // and only a whole statement has both. The last child is the
                                 // result class's DEFAULT field-init tuple (the accumulator's
                                 // construction value), parked here by classify: children[2] on
                                 // a binary [lhs, rhs, tuple], children[1] on a UNARY
                                 // [operand, tuple]. A unary runs exactly one operator
                                 // (op_un_eid) — it produces the accumulator's whole value — so
                                 // the seed / fuse / 2-arg ids below are unused on it.
    bool op_collapse_head = false; // kBinaryExpr[class_op_chain]: the head CONSTRUCTION is the
                                 // accumulator itself (built into it, never an operand — one
                                 // temp saved). THE ROLE IS DECIDED HERE, ONCE, and desugar
                                 // OBEYS it: the collapse is an OPTIMIZATION, and when it does
                                 // not fit (a head built WITH args needs `op<OP>=`, and the
                                 // class may only have the 2-arg `op<OP>`) classify declines it
                                 // and the construction becomes an ORDINARY rvalue operand.
                                 // desugar used to RE-DERIVE the role from the AST
                                 // (lhs.is_construction), so it could not be told.
    int op_bin_eid = -1;         // 2-arg `op<OP>(lhs, rhs)`  — the head pair in one call
    int op_un_eid = -1;          // 1-arg `op<OP>(operand)`   — an arity-1 UNARY produce-self
    int op_aug_eid = -1;         // 1-arg `op<OP>=(rhs)`      — the fuse
    int op_eq_lhs_eid = -1;      // 1-arg `op=(lhs)`          — the seed of a decomposed head
    int op_eq_rhs_eid = -1;      // 1-arg `op=(rhs)`          — the seed of a COLLAPSED head
    int op_move_eid = -1;        // 1-arg `op<--(Self^)`      — the move INTO a live target.
                                 // Resolved here so desugar can CALL the operator by name.
                                 // A transfer synthesized after classify has no other way to
                                 // reach it: a bare move node would rely on codegen's funnel
                                 // to dispatch, and a whole-class transfer must ALWAYS run
                                 // the class's move function, never a blit twin.
    bool parenless = false;      // kCallStmt: a bare `Name;` statement (no `()`). Only
                                 // valid when Name is a class — a parenless default
                                 // construction (`Name` == `Name()`); resolveCallTarget
                                 // rejects a parenless non-class so `f;` is not a call.
    int fill_from_slot = 0;      // kTupleExpr / kNewExpr: the first slot this
                                 // construction FILLS. Nonzero only inside an opaque
                                 // class's synthesized @C__$ctor, where the slots
                                 // before it are the ANCHORED prefix the SITE owns —
                                 // see readme-classes.txt THE ANCHORED PREFIX.
    bool class_conversion = false; // kConvertExpr: a `(Class = src)` conversion whose
                                 // TARGET is a class — classify rewrites its children to
                                 // [default-construct `_$cret` decl, `_$cret.op=(src)`
                                 // call] and stamps resolved_entry_id = the `_$cret` id;
                                 // desugar lifts the two into a `_$cret` temp (an rvalue
                                 // via op=), the class analog of a construction lift.
    bool alias_literal = false;  // kVarDeclStmt: a LOCAL const char array bound to a
                                 // string literal (children[0]) — no storage of its own;
                                 // codegen gives it the pooled constant's address.
    bool agg_conv_spill = false; // kConvertExpr: an AGGREGATE conversion whose source
                                 // was side-effecting, so classify spilled it once into a
                                 // `_$cinit` temp — children = [spill decl, the per-slot
                                 // tuple that indexes the temp]. desugar hoists the spill
                                 // decl and yields the tuple (like a construction lift).
    bool value_discarded = false; // kIndirectCallExpr: the whole expression of a
                                 // `fp^(args);` statement — its value is dropped, so a
                                 // `void` signature is legal here (classify stamps it).
    bool is_mutable = false;     // kParam: declared with leading `mutable` — opts OUT
                                 // of the default const-pointee munge (mungeParamType)
    widen::TypeRef unmunged_type = widen::kNoType;  // kParam: the type before
                                 // mungeParamType consted its pointee — what the param
                                 // is when RETURNED (Entry::unmunged_type).
    bool returned_param = false; // kIdentExpr: the param a `return` hands back
                                 // (markReturnedParam) — reads at its unmunged type.
    bool zero_tail_ok = false;   // kParam: a CLASS FIELD — its outermost dim may be 0
                                 // (the zero-length tail; must be the last field)
    bool tmpl_value_param = false;  // The convention of convenience, three roles:
                                 // kParam BEFORE munge — the pattern spelled this
                                 // param's type as a BARE template type parameter
                                 // (`T v`); kParam AFTER munge — the convention arm
                                 // FIRED (class/tuple binding rewritten `(const T)^`;
                                 // a primitive/pointer binding clears it); kIdentExpr —
                                 // classify's auto-deref already wrapped this ident
                                 // (re-entrant infer must not double-deref).
    bool is_virtual = false;     // kFunctionDef/kFunctionDecl (a class method or the
                                 // `_$dtor`): declared with leading `virtual` — dispatched
                                 // through the vtable. A class with >=1 virtual method is
                                 // a virtual class.
    bool out_of_line = false;    // kFunctionDef/kFunctionDecl: relocated into its class from
                                 // the out-of-line `T Class:m()` spelling (resolve
                                 // relocateOutOfLineMembers) — a re-open for the virtual
                                 // rules, though it may land in the primary's children.
    bool is_deleted = false;    // kFunctionDecl: a DELETED non-virtual method
                                // (`T m() = delete;`): it is found, never usable.
    bool is_pure = false;       // kFunctionDecl: a pure virtual (`virtual T m() = delete;`)
                                 // — no body; a class with a pure method is abstract (not
                                 // instantiable). Always accompanies is_virtual.
    bool is_foreign = false;     // kFunctionDecl: a foreign C function (`T f(...) = import;`
                                 // or inside an `import { }` block) — no slids body, its
                                 // symbol is the BARE C name (no mangling), bound at link.
    bool bypass_virtual = false; // kMethodCallStmt/kMethodCallExpr: a `Base:method()`
                                 // qualified call — resolve reframed the receiver to the
                                 // base subobject and this call STATICALLY targets that
                                 // ancestor's method (skips vtable dispatch).
    bool default_move_init = false;      // kVarDeclStmt: initialized with `<--` (a move),
                                 // so desugar nulls the init's pointer leaves
    bool default_swap_init = false;      // kVarDeclStmt: initialized with `<-->` (a swap);
                                 // classify default-constructs then re-dispatches as a
                                 // kSwapStmt (never reaches desugar as a var-decl)
    bool ambiguous_group = false;        // kAssignStmt: `name (group) = rhs;` whose group
                                 // parsed BOTH as values and as types — children[0] = the
                                 // conversion-shorthand rhs (the TYPE reading), children[1]
                                 // = the kStoreStmt [name(args), rhs] (the VALUE reading,
                                 // a nameless assignment). Resolve keeps one by what the
                                 // group's names ARE (types vs values).
    bool ambiguous_decl = false;         // kAssignStmt: `L T = e;` that parsed BOTH as a
                                 // declaration (type L, name T) and as the conversion
                                 // shorthand (lvalue L, conv type T) — children[0] = the
                                 // decl reading (kVarDeclStmt), children[1] = the
                                 // shorthand reading (kAssignStmt / kStoreStmt /
                                 // kVarDeclStmt, its last child the conversion). Settled
                                 // at the head of its scope (settleDeclOrConvShorthand):
                                 // L names a type -> the decl, else the shorthand.
    int misplaced_dim_tok = -1;          // kVarDeclStmt, the DECL reading of an
                                 // ambiguous_decl: the token where the grammar deferred
                                 // a top-level sized dim on the type (`E[3] x = e`). If
                                 // the settle keeps the decl it reports "An array size
                                 // belongs on the declared name" there.
    bool construction_init = false;      // kVarDeclStmt: the `Type name(args)` paren-init
                                 // form (vs `= init`) — a FIELD-LIST construction that
                                 // is ALWAYS built in place, never value-init. Both forms
                                 // lower the args to a kTupleExpr, so this flag is the only
                                 // thing that tells `Class c(1,2,3)` (field-list) from
                                 // `Class c = (1,2,3)` (tries a tuple op= first).
    bool infer_ref = false;      // kVarDeclStmt: an infer-as-REFERENCE typeless decl —
                                 // `name^ = rhs` / `const name^ = rhs` / `for (name^ : it)`.
                                 // The inferred type is a reference: to the rhs's pointee
                                 // (a decl init must be an address), or to the iterated
                                 // element (the loop var binds each element's address).
    bool quiet_diag = false;     // kStringifyType inside a `#x` desugar: the same
                                 // operand is also resolved by the sibling `^x`, so
                                 // suppress THIS arm's undefined-operand diagnostic
                                 // (the `^x` arm reports the real error once).
    bool require_homogeneous = false; // kVarDeclStmt: a for-tuple LITERAL spill
                                 // temp — classify rejects a non-homogeneous
                                 // inferred tuple (the iterator strides by slot 0).
    bool non_completing = false; // while/do-while/for-long: a constant-true
                                 // condition with no escaping break — the loop
                                 // never exits. Set in resolve (Abrupt completion
                                 // / unreachable-after), read in classify
                                 // (endsInReturnNode: a return-terminator).
    bool dead_code = false;      // statement in a `void;`-suppressed dead tail
                                 // (after an abrupt statement in the same list).
                                 // Set in resolve's 2A; desugar drops the node on
                                 // copy (codegen must never emit an instruction
                                 // after a terminator). Never set on a
                                 // kFunctionDef/kFunctionDecl — a definition is
                                 // not executable code and stays compiled.
    // Qualified name (ident / call / inline decl / bare alias): leading namespace
    // segments before `name`. `Space:Nested:kFour` -> qualifier {Space, Nested},
    // name kFour. `global_qualified` marks a leading `::` (global root). Consumed
    // by resolve, which rewrites the node to a plain resolved reference.
    std::vector<std::string> qualifier;
    std::vector<int> qualifier_toks;   // token index per qualifier segment (carets)
    bool global_qualified = false;
    std::vector<std::unique_ptr<Node>> children;
    std::vector<std::unique_ptr<Node>> params;   // kFunctionDef/Decl: kParam nodes
    // kClassDef: the FIELD ALIASES of this opening (`alias name = path` in the field
    // list) — kParam nodes, name = the alias, children[0] = the PATH (a kIdentExpr
    // root field, then kFieldExpr / constant-index kIndexExpr hops). Not slots: kept
    // out of `params` so layout, construction and codegen never see them. classify
    // expands a use `obj.name` to the path rooted at `obj`.
    std::vector<std::unique_ptr<Node>> field_aliases;
    // Function TEMPLATES. On a kFunctionDef, a non-empty type_params marks a TEMPLATE
    // definition (`T add<T>(T a, T b)`): its body stays in pristine parse state — every
    // stage skips it — until a call site binds the type-list and classify clones +
    // instantiates it. On a kCallStmt/kCallExpr, tmpl_args carries the EXPLICIT
    // `<type-list>` arguments (parse-interned spellings; resolve resolves them in scope).
    std::vector<std::string> type_params;
    std::vector<int> type_param_toks;            // token per template-list name (carets)
    std::vector<widen::TypeRef> tmpl_args;
    std::vector<int> tmpl_arg_toks;
    // TYPE-SET SPECIALIZATION. On a kAliasDecl, type_set holds a `= <...>` set
    // payload (the node then declares a type SET, not a type). On a kFunctionDef
    // template, spec holds the `<T=...>` constraint. Null on every other node.
    std::unique_ptr<TypeSetDecl> type_set;
    std::unique_ptr<SpecConstraint> spec;
    // kClassDef template: one CONSTRAINT slot per type_params entry (null =
    // unconstrained) — `Box<T=int>`, `MapNode<Key=Rankings, Value=Bloc>`. (A function
    // arm keeps its single constraint in `spec`.)
    std::vector<std::unique_ptr<SpecConstraint>> type_param_specs;
    std::vector<widen::TypeRef> param_types;     // kCallStmt/kCallExpr: classify-cached resolved fn's param types
    // kCallStmt/kCallExpr, UNQUALIFIED: the scopes whose same-name functions are all
    // visible bare at the call — each open namespace frame (an `alias Ns;` import,
    // an enclosing namespace) holding one, plus -1 for FILE scope. Resolve stamps it
    // only when 2+ scopes contribute; classify then ranks their UNION. Empty: the
    // anchor's own scope, as before.
    std::vector<int> overload_frames;
    // kFunctionDef, a METHOD of a class-template flavor: its body is LAZY — not yet
    // resolved, so constfold / classify / desugar pass it by (signature only). The
    // first use builds it (Tree::lazy_methods) and clears the flag.
    bool lazy_body = false;
    // A NESTED function (kFunctionDef in a body) and each call to it carry the
    // entry ids of the enclosing-function locals/params it captures — passed
    // by reference (the host alloca's address) when the nested function is
    // lifted to a top-level function in codegen. capture_types (on the
    // kFunctionDef, parallel to captures) is each captured var's slids type, for
    // emitting the lifted function's by-ref params.
    std::vector<int> captures;
    std::vector<widen::TypeRef> capture_types;
    // A method / ctor / dtor body's `self` — an address-aliased local of the
    // class type, whose storage IS the target of the implicit `_$recv` pointer.
    // resolve registers it (so `self` / `self.field` / `^self` resolve as an
    // ordinary local); codegen binds its address to `_$recv^` at the prologue.
    // -1 for a free function (no receiver).
    int self_entry_id = -1;
};

// A for-iterable expression that denotes STORAGE — iterated in place (for-tuple /
// for-array) or re-read per protocol call (for-class): a named variable, a deref,
// an index, or a FIELD CHAIN rooted in one of those. A call / construction /
// literal is an rvalue — spilled once to a for-scope temp. ONE test, shared by
// resolve (the for-head dispatch, understandForClass's spill decision) and
// desugar (lowerForTuple's re-derivation), so the stages can never disagree on
// what iterates in place.
inline bool iterableIsLvalue(Node const& e) {
    if (e.kind == Kind::kIdentExpr
        || e.kind == Kind::kDerefExpr
        || e.kind == Kind::kIndexExpr) return true;
    if (e.kind == Kind::kFieldExpr)
        return !e.children.empty() && e.children[0]
            && iterableIsLvalue(*e.children[0]);
    return false;
}

enum class EntryKind {
    kFunction,
    kLocalVar,
    kConst,
    kGlobalVar,    // a file-local GLOBAL variable — mutable static storage (an
                   // `internal @`-global), reached like a namespace member. Unlike
                   // kConst it is NOT substituted; unlike kLocalVar it has static
                   // (not stack) storage. slids_type = declared/inferred type;
                   // literal_text/literal_kind carry the folded static initializer.
    kAlias,        // type alias; slids_type = target spelling (may be another alias)
    kTypeSet,      // a TYPE SET (`alias Name = <type-list>;`) — a specialization
                   // constraint, NOT a type (using one in a type position errors).
                   // The resolved term list lives in Tree::typesets[entry id].
    kNamespace,    // namespace name; ns_frame_id identifies its member set
    kClass,        // class name; a type (slids_type = its kSlid) AND a namespace
                   // (ns_frame_id holds its member aliases/consts/enums).
    kField,        // a CLASS FIELD, registered as a transient lexical entry in a
                   // method body's field frame (so a bare `f` resolves like a local and
                   // is shadowed by a same-named body local). A reference to one is
                   // lowered to `_$recv^.f` (field_depth base hops) at resolution.
                   // slids_type = the field's type; NOT storage (never a store target
                   // directly — the lowering turns it into a field access first).
};

struct Entry {
    EntryKind kind;
    std::string name;
    widen::TypeRef slids_type = widen::kNoType;  // LocalVar / Const: declared type;
                                  // Function: return type; Namespace: kNoType, or the
                                  // underlying type when it is an enum's
                                  // namespace facet (transparent type alias).
    std::string alias_label;      // LocalVar / param: the as-declared alias/enum
                                  // spelling when the declared type was a named
                                  // type (else empty). slids_type holds the erased
                                  // underlying; this is what ##type(var) reports.
    int enum_frame = -1;          // ENUM CONTEXT: the enum namespace frame an
                                  // INFERRED variable took from its member-ref init
                                  // (`l = Lang:kC;`); a declared enum type is read
                                  // off slids_type's alias node instead.
    widen::TypeRef peek_type = widen::kNoType;  // RESOLVE-time peek of an INFERRED
                                  // variable whose init's type reads off its structure
                                  // (`p = new T;` -> T^; `p = q;` / `p = obj.f;` peek;
                                  // never a call), so a later `p^.field = kC;` or
                                  // `l2 = kC;` reads in ENUM CONTEXT. classify still
                                  // stamps slids_type from the rhs; only
                                  // peekIterableType and entryEnumFrame read this.
    bool inferred = false;        // LocalVar: declared WITHOUT a type (`x = rhs;`) —
                                  // slids_type is stamped by classify. Diagnostics
                                  // name it when resolve could not see its type.
    std::vector<widen::TypeRef> param_types;  // Function only
    // Function only — parallel to param_types: the param was declared `mutable`.
    // Resolve reads it at a CALL (a bare array argument to a mutable param is
    // written through, like `^arr`) — before mungeParamTypes consts the others.
    std::vector<bool> param_mutables;
    // Function only — default parameters. num_required = count of leading params
    // without a default (required); params [num_required..param_types.size()) are
    // optional. param_defaults (parallel to param_types) points at each optional
    // param's FOLDED CONSTANT default node (the def node's params[i].children[0],
    // stable across stages — the same live-node model as ClassInfo::field_params);
    // classify's signature pre-pass validates it (A DEFAULT IS DATA, the
    // globals/fields isConstantInit rule) and stamps the slot; fillDefaults
    // CLONES it per call site. null = required, or a REJECTED default
    // (diagnosed at the definition; never filled).
    int num_required = 0;
    std::vector<Node*> param_defaults;
    // Function only — the SPELLING (declaration / definition node) whose defaults
    // param_defaults + num_required carry: the first one classify's signature pre-pass
    // stamped. A later spelling of the same function (a free function's definition of
    // its forward declaration shares this entry) is CHECKED against it, never
    // re-stamps it: defaults may be omitted or restated, not added or changed.
    Node const* defaults_owner = nullptr;
    std::vector<int> captures;    // kFunction (nested): captured host entry ids
    int parent_frame_id = -1;
    int file_id = -1;
    int tok = -1;
    bool defined = false;         // Function: true once a body has been seen
    bool synthesized = false;     // kFunction: a COMPILER-synthesized default op=/op<--/
                                  // op<-->(Self^) (not user-written). Resolves like any
                                  // operator, but is ELIDABLE — from a class RVALUE source
                                  // a binding builds in place rather than materialize +
                                  // default-copy (a user op wins over elision instead).
    bool is_virtual = false;      // kFunction (a class method): declared `virtual` —
                                  // dispatched through the vtable. Copied from the
                                  // method's parse::Node is_virtual at registration.
    bool is_pure = false;         // kFunction: a pure virtual (`= delete`) — no body,
                                  // never an orphan; a class with an un-overridden pure
                                  // method is abstract (not instantiable).
    bool is_deleted = false;      // kFunction: a DELETED method (`= delete`, not virtual),
                                  // or a synthesized transfer op whose base / field has
                                  // that op deleted. It has no body and no symbol, but it
                                  // STAYS a lookup candidate: it hides an inherited method
                                  // and takes part in overload ranking, and selecting it
                                  // is the error (reportDeletedUse).
    bool is_foreign = false;      // kFunction: a foreign C function (`= import` / an
                                  // `import { }` block) — no slids body, defined by a C
                                  // library (linked, e.g. `-lm`), so undefined here is NOT
                                  // an orphan. symbolFor emits the BARE C name (no mangle).
    bool is_template = false;     // kFunction: a function TEMPLATE — param_types hold
                                  // PATTERNS (type-param leaves, def_id ==
                                  // widen::kTmplParamDefId), the body is unresolved, and
                                  // no call targets it directly: classify instantiates on
                                  // demand. A template owns its name — any same-scope
                                  // same-name function (or template) is a compile error.
    std::vector<widen::TypeRef> tmpl_args;  // kFunction: an INSTANCE's bound type args in
                                  // template-list order. Non-empty marks an instance:
                                  // excluded from overload-candidate gathering (it shares
                                  // the template's name), and symbolFor appends the
                                  // Itanium `I..E` encoding so instances get distinct
                                  // symbols even with identical parameter lists.
    int alias_of = -1;            // kFunction: a FUNCTION ALIAS (`alias sin = sinf;`) — a
                                  // duplicate of the target overload registered under the
                                  // alias name so it joins the overload set; it emits the
                                  // TARGET's symbol (symbolFor follows this to that entry).
    bool header_filter = false;   // kFunction: a method a HEADER's filter adds to ANOTHER
                                  // module's template flavor (declared there, bodyless),
                                  // or its definition in that header's own source file.
                                  // Owned by the declaring module, not the template's:
                                  // never a demand on the instantiation stage, never
                                  // lazy (the owning TU defines it, external), never
                                  // tu_local_instance.
    int header_filter_file = -1;  // kFunction with header_filter: the DECLARING
                                  // header's file_id (for its definition too). Its
                                  // module joins the symbol (symbolFor), so two
                                  // modules adding one name to one flavor never
                                  // collide at link.
    bool tu_local_instance = false;  // kFunction: a template INSTANCE whose type-list
                                  // names a TU-LOCAL type. The flavor is unspellable
                                  // anywhere else, so it emits HERE, `define internal` —
                                  // the ONE sanctioned exception to the owner-linkage
                                  // rule when its owner class is declare-only (desugar
                                  // liftMember). kClass: the INLINE-local flavor of a
                                  // header class template — never opaque (laid out here).
    bool listless = false;        // kClass: the LISTLESS flavor (`TClass<>`) — a
                                  // qualifier-only pseudo-flavor exposing the members
                                  // with no dependency on the template list. Never a
                                  // storage type (resolveDeclType rejects it), never
                                  // constructed, no transfer ops synthesized.
    bool is_const_method = false; // kFunction: a CONST method (`Ret const m(...)`)
                                  // — its receiver munges `(const Class)^`, so the
                                  // body cannot write self; the promise is
                                  // TRANSITIVE through self (a const method's
                                  // self-calls require const targets). Never
                                  // REQUIRED: external receivers are ungated.
    bool is_param = false;        // kLocalVar: a function PARAMETER (registered by
                                  // resolveFunctionBody). The const-lvalue wall
                                  // ignores a parameter's const facets — the param
                                  // munge makes every reference pointee const, and
                                  // PARAM enforcement is deferred (todo Phase 6).
    bool param_mutable = false;   // kLocalVar param: declared `mutable`. Bodies
                                  // resolve BEFORE mungeParamTypes rewrites the
                                  // entry's type, so a site that must apply the
                                  // munge's promise DURING body resolution (the
                                  // for-array element const) reads the flag, not
                                  // the not-yet-rewritten type.
    widen::TypeRef unmunged_type = widen::kNoType;  // kLocalVar: a pointer / array
                                  // PARAM's type as declared, without the implied const.
                                  // That const promises the body won't write through the
                                  // param; handing it back is not a write, so a `return`
                                  // reads this type.
    bool tmpl_ref_param = false;  // kLocalVar: a template instance's BARE-T parameter
                                  // that munged to `(const T)^` (tmpl_value_param, class/
                                  // tuple binding). classify's ident arm auto-derefs
                                  // every use, so the body stays generic (`s` is a T
                                  // lvalue for every binding).
    bool is_external = false;     // kFunction: DECLARED in an imported `.slh` header —
                                  // its definition legitimately lives in another
                                  // translation unit (linked in), so being undefined
                                  // in THIS unit is not an orphan. Codegen emits a
                                  // `declare` for it when it is called (see the ast
                                  // Node.external_decl flag it feeds).
    int def_file_id = -1;         // Function: source of the first definition
    int def_tok = -1;             // Function: token of the first definition (for
                                  // "first defined here"; distinct from tok, which
                                  // is the first *declaration* for "first declared here")
    // kNamespace: identity of its member set (members carry owner_ns_frame ==
    // this). A persistent id, distinct from any lexical frame; reopens reuse it.
    int ns_frame_id = -1;
    // kNamespace: the file of every LATER opening (file_id is the first). A namespace
    // is ONE name however many files open it, so THE VISIBILITY RULE asks whether ANY
    // opening is visible — the first opener may be a header reached only through some
    // template source while a public header opens the same namespace (entryVisibleAt).
    std::vector<int> opening_files;
    // Members (kConst / kFunction / kNamespace declared inside a namespace):
    // the ns_frame_id of the owning namespace. -1 for ordinary (non-member)
    // entries. The entry still lives at parent_frame_id for lifetime.
    int owner_ns_frame = -1;
    // kField: the number of `_$base` hops from the method's own class to the class that
    // declares this field (0 = an own field -> `_$recv^.f`; N -> `_$recv^._$base…f`).
    int field_depth = 0;
    // kConst — filled by constfold; substitution at use sites reads these.
    std::string literal_text;     // canonical-precision text at declared type
    Kind literal_kind = Kind::kProgram;  // sentinel; valid after constfold capture
    widen::TypeRef const_strong_type = widen::kNoType;  // kConst: the const's STRONG type (kNoType = weak,
                                    // i.e. a named literal). Explicit-typed consts and
                                    // typeless consts inferred from a strong rhs are
                                    // strong; a typeless const from a bare literal is
                                    // weak. Substitution stamps it onto the literal.
};

// A class's field layout — the named-tuple half of "a class is a namespace + a
// named tuple". Built by resolve from a kClassDef node, keyed by class name in
// Tree::classes. Parse-side only: classify reads it to type field access and to
// fill defaults at construction; desugar reads it to map a field name to its
// slot index. Codegen never needs it (the layout also rides on the kSlid type).
struct ClassInfo {
    std::string name;          // the bare source name (a local class disambiguates
                               // by its type's def_id, not by its name).
    std::vector<std::string> field_names;
    std::vector<widen::TypeRef> field_types;
    // The kParam node for each field (STABLE across stages). Its children[0] is
    // the author default expression, read LIVE at construction time — constfold
    // may REPLACE a default node in place (folding `BASE+5`->`15`), so a cached
    // pointer to the default itself would dangle; the kParam node does not move.
    std::vector<Node*> field_params;
    // An AGGREGATED flavor of a header template, in a consumer: the fields its
    // template source's completion supplies. Opaque here, so they are NOT slots
    // (the completer's @C__$ctor places them); kept, as the PATTERN's kParams, only
    // so a consumer naming one hears "private to its template source".
    std::vector<Node const*> source_private_fields;
    widen::TypeRef type = widen::kNoType; // the interned kSlid{name, slots}
    int def_file_id = -1;                // the class def's location (for the
    int def_tok = -1;                    // "first defined here" dup note)
    // The PRIMARY opening's base spelling (its node.text; "" if not derived). A
    // re-open carries no base of its own — every opening's body still opens the base
    // chain and the `Base:` reframe through this one spelling.
    std::string base_spelling;
    bool needs_ctor = false;             // layout: false in the trivial bucket
    bool needs_dtor = false;
    // INCOMPLETE class: `is_open` is true while the class still carries a trailing
    // `...` (a re-open may append fields); it flips false at the closing re-open.
    // `pending_fields` points at the field kParams appended by open re-opens (still
    // OWNED by their re-open node, so the body phase resolves their default exprs with
    // the class frame open). registerClassBody interns them onto the layout after the
    // primary's own fields — the whole feature freezes the layout in ONE place
    // (single-file: all appends are seen in Phase 1 before Phase 2 interns).
    bool is_open = false;
    // PERSISTENT (unlike is_open, which the closing re-open clears): the class was declared
    // incomplete at some opening (a trailing `...`). Stays true after completion, so the
    // COMPLETER still knows the class is opaque to importers. With a header declaration this
    // makes the class OPAQUE cross-TU (widen::Type::opaque).
    bool declared_incomplete = false;
    // The opening whose re-open CLOSED an incomplete class (no trailing `...`), or null.
    // A header class's closer must be its OWNING file (registerClassBody).
    Node const* closer = nullptr;
    std::vector<Node*> pending_fields;
    // The IMPLICITLY-INVOKED members contributed by RE-OPENS — ctor, dtor, copy, move,
    // swap (still OWNED by their re-open node, like pending_fields). A class's lifecycle
    // is the union of every opening — "as if everything was declared within a single
    // class definition" — but a re-open node skips the class BODY passes, so these would
    // otherwise be invisible to registerClassBody, which is the only place that sees the
    // whole class and so is where every per-CLASS lifecycle question is answered (the
    // hook scan: has_ctor false -> the hook is never called and its `__impl` is emitted
    // dead; and the header-class ADD check).
    std::vector<Node*> pending_hooks;
    // FIELD ALIASES over every opening (the primary's + each re-open's kParam alias
    // nodes, still OWNED by their opening). Not slots. `pending_aliases` collects a
    // re-open's until registerClassBody folds them into `alias_params`.
    // `aliases_checked`: classify validated every path once (validateFieldAliases).
    std::vector<Node*> alias_params;
    std::vector<Node*> pending_aliases;
    bool aliases_checked = false;
    int fieldIndex(std::string const& f) const {
        for (std::size_t i = 0; i < field_names.size(); ++i)
            if (field_names[i] == f) return static_cast<int>(i);
        return -1;
    }
    int aliasIndex(std::string const& f) const {
        for (std::size_t i = 0; i < alias_params.size(); ++i)
            if (alias_params[i]->name == f) return static_cast<int>(i);
        return -1;
    }
};

// One live "the template's bare name means THE INSTANCE" redirect — the
// element of Tree::tmpl_self_stack (hoisted so TemplateInfo can snapshot it).
struct TmplSelf { int tmpl_entry; int instance_entry; };

// A RESOLVED type set — the evaluation form of a TypeSetDecl. Membership walks
// the terms LEFT TO RIGHT: an add-term match puts the type in, a remove-term
// match takes it out; the complement flag flips the final answer. Referenced
// sets stay references (kSetRef) and evaluate recursively — declaration order
// (an alias must precede its use) makes cycles impossible.
struct TypeSet {
    struct Term {
        enum class K { kConcrete, kSetRef, kAnyRef, kAnyIter, kArray, kAnyTuple };
        K kind = K::kConcrete;
        bool remove = false;
        widen::TypeRef type = widen::kNoType;  // kConcrete: canonical (alias-shed,
                                               //   outer const peeled, buried kept)
        int set_id = -1;                       // kSetRef: the referenced set's entry
        int depth = 0;                         // kArray: exact dimension count
    };
    bool complement = false;
    std::vector<Term> terms;
};

// A registered function TEMPLATE: the pristine definition node plus the resolve-state
// snapshot needed to re-enter resolution at the definition point when classify demands
// an instance. Resolve's scope state (frames, live entries, open namespaces,
// definite-assignment) is transient to its run, so it is captured at the point the
// template's body WOULD have resolved — which gives the body the same visibility an
// ordinary function body has (all forward refs included).
struct TemplateInfo {
    Node* def = nullptr;               // the kFunctionDef, body in pristine parse state
    std::vector<std::unique_ptr<Node>>* host_list = nullptr;  // the statement/member list
                                       // holding `def`; instances splice in here (at the
                                       // END of classify — a mid-walk splice would
                                       // invalidate the walker's iterators)
    bool nested = false;               // defined in a body scope: instances are nested
                                       // functions (captures, lifted symbol)
    bool snapshot_taken = false;
    // A METHOD template's body resolves under the class-member context strings
    // resolveScopeBodies sets around members (base-qualified refs read them);
    // captured with the scope snapshot, installed at instantiation.
    std::string current_class_name;
    std::string current_base_name;
    // THE ACCESS FILE at the snapshot point — the template's own file. A body
    // instantiated from a consumer must keep its DECLARING file's visibility, or
    // a library template that legitimately uses a privately imported name would
    // stop resolving the moment someone else instantiated it.
    int access_file = -1;
    // ALIAS templates (`alias Ref<T> = T^;`) ride this same table (keyed by their
    // kAlias entry): only `def` and this flag are used — a type expansion needs no
    // snapshot or instance list. True once the TARGET has been resolved into the
    // entry's PATTERN (lazily at first use, or at the validate pass).
    bool pattern_built = false;
    // CLASS templates: the template's further OPENINGS (re-opens, each repeating
    // the primary's template list), recorded pristine like `def`; instantiation
    // clones every opening in source order and the clones re-run the plain-class
    // merge (appended fields, contributed hooks, member sets) per instance.
    // cls_open mirrors ClassInfo.is_open at the PATTERN level — true while the
    // latest opening carried a trailing `...` — so the re-open field rules fire
    // at the declaration. open_reported dedupes the never-completed diagnostic
    // (a use site and the end-of-resolve sweep can both see it).
    std::vector<Node*> reopens;
    bool cls_open = false;
    bool open_reported = false;
    std::vector<int> frame_id_stack;
    std::vector<std::size_t> frame_entries_start_stack;
    std::vector<int> live_entry_ids;
    std::vector<int> open_ns_frames;
    std::set<int> initialized_locals;
    std::set<int> assigned_arrays;
    // The self-redirects live at the definition point — nonempty only for a
    // pattern registered INSIDE a class-template instantiation (a template
    // method of a class template): its bare receiver/self spellings must
    // rebind to that flavor when classify re-enters here.
    std::vector<TmplSelf> tmpl_self_stack;
    std::map<std::vector<widen::TypeRef>, int> instances;  // bound types -> instance entry
    // SPECIALIZED templates (def->spec != null): the resolved constraint target.
    // A kSetName constraint resolves to a type-set entry (spec_set_id) OR a
    // concrete type (spec_type) — exactly one is set; a kInlineSet constraint
    // resolves its terms into spec_inline (no entry — an inline set has no
    // name). Filled at the snapshot point, read by classify's arm selection.
    int spec_set_id = -1;
    widen::TypeRef spec_type = widen::kNoType;
    TypeSet spec_inline;
    // CLASS-TEMPLATE ARMS. Every same-name same-scope PRIMARY (a specialization
    // `Box<T=int>(..)`, an arity overload `Box<T, U>(..)`, the catch-all) is its own
    // template entry with its own TemplateInfo; the FIRST registered is the family
    // HEAD, which lists them all (`arms`, head first) — the others register under an
    // internal name so a name lookup only ever finds the head. `family` is the head's
    // id on every arm once a second one joins (-1 = a lone template). Selection by
    // arity + membership happens once, in instantiateClassTemplate.
    int family = -1;
    std::vector<int> arms;
    // Per type param (def->type_param_specs): the resolved constraint target, as
    // spec_set_id / spec_type / spec_inline are for a function arm's one constraint.
    // Resolved at the arm's first selection.
    struct ClassSpec {
        int set_id = -1;
        widen::TypeRef type = widen::kNoType;
        TypeSet inline_set;
    };
    std::vector<ClassSpec> class_specs;
    bool class_specs_resolved = false;
    // FILTERING RE-OPENS (on the family head, or a lone template): a constrained,
    // field-less opening whose constraints match no arm exactly. It joins every
    // flavor — of any arm of its arity — whose arguments its constraints admit,
    // cloned after that arm's own openings and re-spelled to the arm's names.
    struct FilterReopen {
        Node* node = nullptr;
        std::vector<ClassSpec> specs;
        bool resolved = false;
    };
    std::vector<FilterReopen> filter_reopens;
};

struct Tree {
    std::vector<std::unique_ptr<Node>> nodes;

    // Symbol table — populated by classify, consumed by later stages.
    std::vector<Entry> entries;
    int next_frame_id = 0;

    // Function templates, keyed by the template's entry id. Filled at resolve
    // (registration + snapshot); consumed by classify's on-demand instantiation.
    std::map<int, TemplateInfo> templates;
    // Type sets, keyed by their kTypeSet entry id. Filled at registration
    // (terms resolved eagerly, in declaration order); read by membership tests.
    std::map<int, TypeSet> typesets;
    // kTypeSet entry id -> its declaring node, so a set a CLASS-template arm's
    // constraint names can resolve on demand: an arm is selected at its first
    // instantiation, which a field type triggers before the file-scope sets'
    // terms resolve (resolve's ensureTypeSetResolved).
    std::map<int, Node*> typeset_decls;
    // Instance kFunctionDef nodes minted during classify's walk, each waiting to be
    // spliced into its host list once the walk is over. Spliced right AFTER the
    // template's own definition node (`after`) — never at the list's end, where a
    // statement after a `return` would break trailing-return analysis.
    struct PendingInstance {
        std::vector<std::unique_ptr<Node>>* host_list = nullptr;
        Node* after = nullptr;              // the template definition node
        std::unique_ptr<Node> node;
    };
    std::vector<PendingInstance> pending_tmpl_instances;
    int tmpl_instantiation_depth = 0;   // runaway `f<T>` -> `f<T^>` recursion guard

    // CLASS-template instances. The instance's NAME/TYPES/needs phases run at the
    // triggering use (the type must exist there), but its BODY defers: during resolve
    // to the end-of-resolve drain (where file-scope visibility is complete), so each
    // entry carries what the drain needs to re-enter — the template (snapshot), the
    // bound args (the T re-bind), and the instance entry (the self-name re-bind).
    // An instance minted AFTER resolve (a class template used inside a function
    // template's body, instantiated at classify) resolves its body synchronously
    // (body_resolved = true); classify runs the late stages over it. Either way the
    // node splices into host_list after `after`, exactly like a function instance.
    struct PendingClassInstance {
        std::vector<std::unique_ptr<Node>>* host_list = nullptr;
        Node* after = nullptr;              // the template definition node
        std::unique_ptr<Node> node;
        int tmpl_entry_id = -1;
        int instance_entry_id = -1;
        std::vector<widen::TypeRef> args;
        // The instance's MEMBER entries (methods, consts, enum members, nested
        // classes) registered at instantiation. The drain installs the
        // template's snapshot — whose live set predates the instance — so these
        // are re-appended there for the body's bare member references.
        std::vector<int> member_entries;
        bool body_resolved = false;
        int use_file = -1;   // the triggering use — the private-name
        int use_tok = -1;    // diagnostic's primary caret at the drain
    };
    std::vector<PendingClassInstance> pending_class_instances;
    int class_instance_total = 0;   // lifetime count across all class templates. A
                                 // runaway that recurses through METHOD BODIES
                                 // (`Way<T>` declaring a `Way<T^>`) reaches the
                                 // drain FLAT — every instantiation at depth 1 —
                                 // so the nesting guard never fires; this cap does.
    bool resolve_done = false;   // flips at the end of resolve::run — a later class
                                 // instantiation (from classify) resolves its body
                                 // synchronously instead of queueing for the drain
    // THE INSTANTIATION STAGE: every demand spelling read from the .sli pool
    // (all targets; this TU is every loaded template source's sibling). CLASS flavors are
    // consumed by resolve (a type exists at resolve); FUNCTION / METHOD
    // flavors by classify (where those instances mint). A leftover errors.
    // `args`: a FUNCTION-template demand's type arguments, RESOLVED at resolve (a class
    // spelling becomes its instance type) — the same TypeRefs a call inside the library
    // binds, so the instance memo hits instead of minting a duplicate. Empty until then.
    // `method`: a METHOD demand (`Flavor<args>:name` in the .sli) — the consumer
    // called this lazy method of the aggregated flavor, so the source builds it
    // (every overload of the name). Empty for a flavor / function demand.
    struct InstDemand {
        std::string spelling;
        bool consumed = false;
        std::vector<widen::TypeRef> args;
        std::string method;
    };
    std::vector<InstDemand> inst_demands;
    // THE INSTANTIATION STAGE (`slidsc --instantiate <dir>`, no root source): this TU
    // is every loaded template source's sibling, and hosts nothing of its own.
    bool inst_stage = false;
    // LAZY TEMPLATE METHODS. A method of a class-template flavor is built — body
    // resolved, folded, typed, emitted — only when USED. The drain marks each
    // eligible method (not a hook, a transfer operator, a virtual, or synthesized)
    // Node::lazy_body and records here how to re-enter its flavor's scope later;
    // classify's lazy sweep builds every one some classified code references.
    // Keyed by the METHOD's entry id; `fn` and `cls` are stable (unique_ptr-owned).
    struct LazyMethod {
        Node* fn = nullptr;            // the method's kFunctionDef
        Node* cls = nullptr;           // the flavor's class node (opening) holding it
        int tmpl_entry_id = -1;
        int instance_entry_id = -1;
        std::vector<widen::TypeRef> args;
        bool inline_local = false;     // drains under the private-name context
    };
    std::map<int, LazyMethod> lazy_methods;
    // The flavor whose bodies resolveScopeBodies is resolving with laziness on
    // (set around the drain's / late path's call): its direct eligible methods are
    // deferred instead of resolved. nullptr everywhere else.
    LazyMethod const* lazy_flavor = nullptr;
    // RESOLVED method demands (the --instantiate TU): {the flavor type, method name}.
    // classify's lazy sweep builds every overload of the name in the flavor.
    std::vector<std::pair<widen::TypeRef, std::string>> method_demands;
    // The methods this TU CALLS on an AGGREGATED flavor (declare-only here): flavor
    // entry id -> method names. The .sli writer demands each, so the template source
    // builds exactly the methods its consumers use.
    std::map<int, std::set<std::string>> demanded_methods;
    // A LISTLESS flavor's DROPPED members, keyed by the flavor's ns_frame_id:
    // {the template's name, the names stripped from the clone (fields, methods,
    // and every member depending on the unbound list)}. The qualified-lookup
    // failure sites consult this so `TClass<>:HoistT` gets the dependency rule
    // and the real-list remedy, not a generic "no member".
    std::map<int, std::pair<std::string, std::set<std::string>>> listless_stripped;
    // A CLASS-template instance entry -> the use that first required it {file, tok}.
    // Its body is checked LATER (resolve's drain, classify's class walk), after the
    // use site has left the stack, so the instantiation-context note reads it here.
    std::map<int, std::pair<int, int>> instance_use_site;
    // While a CLASS-template instance's phases run, the template's bare name
    // means THE INSTANCE — the receiver (`Vec^`), a self-typed member, a
    // self-construction. Needed as a stack (an instance body may demand another
    // instance) and as an explicit map: a NAMESPACE-member template's name
    // resolves through the open-ns chain to the TEMPLATE entry, over any
    // transient frame alias.
    std::vector<TmplSelf> tmpl_self_stack;
    // TEMPLATE-SOURCE strip records: the top-level names dropped from a loaded
    // template source (private to the template's own TU). When an INLINE-LOCAL
    // instance's body references one, the generic unknown-name error upgrades
    // to the full cross-TU chain (use site, local class, template, reference
    // site, private definition, remedy). First-seen wins.
    struct StrippedPrivate {
        std::string kind;
        int file_id = -1;
        int name_tok = -1;
    };
    std::map<std::string, StrippedPrivate> stripped_privates;
    // The INLINE-LOCAL instantiation context, pushed around an inline
    // instance's BODY resolution so the unknown-name arms can compose that
    // chain. A stack: inline bodies may demand further inline instances.
    struct InlineInstCtx {
        int tmpl_entry = -1;
        int use_file = -1;
        int use_tok = -1;
        widen::TypeRef local_arg = widen::kNoType;
    };
    std::vector<InlineInstCtx> inline_inst_ctx;

    // Indexed by file_id (token::List file order): true if that file was pulled
    // in via `import` (a `.slh` header — token::File::imported_by != -1). Filled
    // by grammar from the token list. Consumed by resolve to mark a declaration
    // whose file is imported as external (its definition is in another TU).
    std::vector<bool> file_imported;

    // Indexed by file_id: true if that file is an imported header whose TEMPLATE SOURCE
    // (`<stem>.sl` in the header's own directory, token::templateSourcePath) IS the
    // primary source — compared by PATH, never by name. Only TEMPLATE machinery asks
    // (which TU supplies a header template's definitions / instances). A plain header
    // CLASS's owner is decided by content, not by this: the file that defines its
    // `_`/`~` (resolve registerClassBody).
    std::vector<bool> file_sibling;

    // Indexed by file_id: true if that file is a TEMPLATE SOURCE loaded beside
    // its imported header (`vector.sl` next to `vector.slh`) — pulled in so a
    // LOCAL-type instance has bodies to clone. Resolve STRIPS everything but
    // its template content before registration; the template decl/def merge
    // accepts a definition from such a file.
    std::vector<bool> file_template_source;

    // Indexed by file_id: the file that pulled this one in (token::File::imported_by;
    // -1 for the primary source). For a loaded template source this is its PAIRED
    // HEADER — the same module's public half — which the field-privacy gate treats
    // as library-side (synthesized members carry the class def's header position).
    std::vector<int> file_imported_by;

    // Indexed by file_id: the file's MODULE IDENTITY (token::File::module —
    // `slids.vector` for vector.slh and vector.sl alike). symbolFor reads it for a
    // HEADER-FILTER method, whose symbol names its declaring module.
    std::vector<std::string> file_module;

    // `import` / `import+` (token::List::import_stmts, copied by grammar): every import
    // statement the lexer consumed, its keyword token parked past kEndOfInput.
    std::vector<token::ImportStmt> import_stmts;
    // Indexed by file_id: a HEADER whose template source is loaded in this TU (it was
    // `import+`ed, or reached transitively from one that was).
    std::vector<bool> header_source_loaded;
    // Indexed by file_id: a header whose loaded source an instance over a locally
    // defined private class DREW on (resolve / classify set it). A root `import+` none
    // of whose full_headers is marked is not needed.
    std::vector<bool> header_source_used;
    // The import statements (and, keyed -1 - header, the headers with no statement in
    // the use file) already given the missing-`import+` error — one per statement.
    std::set<int> import_plus_reported;

    // THE VISIBILITY RULE. Indexed by file_id: the PRIVACY OWNER
    // (token::File::private_owner) — the side-loaded template source this file
    // was first reached through, or -1 when a chain of headers alone reached it.
    // Everything a header declares is public; everything a template source
    // supplies — its own `import` lines included — is private to that source's
    // zone. Consumed by declVisibleAt.
    std::vector<int> file_private_owner;

    // THE ACCESS FILE: the file whose code resolve is currently resolving, as
    // the visibility rule's use site. Set from the node being walked, so a
    // CLONED template body — which keeps its source's file_id — is judged
    // library-side wherever it is instantiated. -1 (no file) sees nothing
    // private, which is the safe direction: a missed set fails loudly.
    int access_file = -1;

    // Class layouts keyed by the class's interned kSlid handle (which is unique
    // per definition via def_id — see ClassInfo). Populated by resolve's class
    // pre-pass; read by classify + desugar.
    std::map<widen::TypeRef, ClassInfo> classes;
    // Some class deletes a transfer operator: until then deletedTransfer has no work.
    bool any_deleted_transfer = false;

    // The immediate base class name while resolving a DERIVED class member body, else
    // empty. A qualified `Base:member` whose qualifier is this base reframes `self` to
    // the base sub-object (slot 0): `Base:member` -> `self._$base.member`.
    std::string current_base_name;
    // The OWN class name while resolving a class member body, else empty. A qualified
    // `Self:method()` (own-class qualifier) is a static dispatch bypass with `self`
    // unchanged (0 base hops) — the self-referential twin of `current_base_name`.
    std::string current_class_name;

    // Transient scope state — valid only during classify's run.
    std::vector<int> frame_id_stack;
    std::vector<std::size_t> frame_entries_start_stack;
    std::vector<int> live_entry_ids;
    // Transient — valid during resolve's run. The set of namespace frames whose
    // members are reachable unqualified at the current point (the open-namespace
    // chain plus any `alias Ns;` imports in scope).
    std::vector<int> open_ns_frames;
    // Transient — valid during resolve's body walk. One entry per enclosing
    // REFINE scope, innermost last: refined class type -> that scope's usurper
    // type. Each map is CHAIN-CLOSED (every ancestor of the usurper maps to it),
    // so an instance declared outside a doubly-refining nest still retargets in
    // one lookup and the innermost scope wins.
    std::vector<std::map<widen::TypeRef, widen::TypeRef>> usurp_stack;
    // Transient — valid during resolve's body walk. Entry ids of kLocalVar
    // entries that are definitely initialized at the current point (params +
    // any local that a decl-with-init or an assignment has written). Reading a
    // kLocalVar absent from this set is "use of uninitialized variable".
    std::set<int> initialized_locals;
    // Transient — kLocalVar entry ids of ARRAY locals written at least once on
    // SOME prior path. Whole-array definite-assignment is a may-analysis: an
    // array can't be fully initialized in one statement (no initializer lists),
    // and a fill loop's element writes wouldn't survive the must-set's loop
    // join. So an array read requires only that some earlier subscript write
    // exists (monotonic, never rolled back) — reading before ANY write errors.
    std::set<int> assigned_arrays;
    // Transient — kLocalVar entry ids that have been READ at least once in the
    // current body (value-position use via resolveExpr). Drives the unused-local
    // sweep at end of body.
    std::set<int> read_locals;
    // Transient — kLocalVar entry ids DECLARED in the current body (not params),
    // in declaration order. At end of body, any not in read_locals is unused:
    // "set but never used" if also in initialized_locals, else "unused".
    std::vector<int> body_locals;
    // Transient — one frame per enclosing loop during resolve's body walk; empty
    // outside any loop (a break/continue there is an error). Each frame
    // accumulates the definite-assignment init-set at every break / continue
    // targeting that loop, INTERSECTED (a "must" join); `*_seen` distinguishes
    // "no break/continue yet" (top, the ∩-identity) from "intersected to empty".
    // A do-while consumes them (body runs once, so its inits escape, but a break
    // can shrink the after-set and a continue the condition's reachable reads);
    // a pre-condition while ignores them (after = entry set S regardless).
    struct LoopFrame {
        std::set<int> break_init;
        bool break_seen = false;
        std::set<int> continue_init;
        bool continue_seen = false;
        bool is_switch = false;   // a switch frame: a break target, but transparent
                                  // to continue (continue skips it to the nearest loop)
        std::string name;         // loop frame: its label (explicit `:name` or the
                                  // keyword default for/while); empty for switches.
                                  // Named break/continue match this; numbered count
                                  // loop frames (is_switch=false) outward.
    };
    std::vector<LoopFrame> loop_stack;
    // Transient — while resolving a NESTED function body: capture_floor is the
    // nested function's frame id (a kLocalVar resolved in a frame between the
    // global frame and the floor is a capture); capture_node points at the
    // nested kFunctionDef whose `captures` list is being built.
    int capture_floor = -1;
    Node* capture_node = nullptr;
    // Transient — host-level calls to nested functions, checked after the host
    // body resolves (captures are known by then): each captured host var must be
    // definitely-assigned at the call (snapshot of initialized_locals).
    struct NestedCallCheck {
        int entry;
        std::set<int> snapshot;
        int file_id;
        int tok;
    };
    std::vector<NestedCallCheck> nested_call_checks;
    // A FUNCTION ALIAS (`alias name = target;` whose target is a function) recorded at
    // name registration; processed AFTER types resolve (the target's signature must be
    // final before it is copied). Each duplicates the target's overloads under `name`.
    struct FuncAliasReq {
        std::string name;
        std::string target;
        int frame;
        int file_id;
        int tok;
    };
    std::vector<FuncAliasReq> func_alias_reqs;
    // Every name declared as a function ANYWHERE (scope-blind) — lets alias registration
    // tell a FUNCTION alias (`alias sin = sinf`) from a TYPE alias before the target's
    // frame is known, so a function alias never mints a (colliding) kAlias entry.
    std::set<std::string> all_function_names;
    // Transient — set while resolving a long-for's UPDATE clause, which may not
    // break / continue / return. in_for_update is true throughout the update
    // subtree (guards return, transitively). for_update_floor is loop_stack.size()
    // at update entry: a break/continue is illegal when loop_stack hasn't grown
    // past it (i.e. it targets the for, not a nested loop introduced inside the
    // update). Both saved/restored around the update walk.
    bool in_for_update = false;
    int  for_update_floor = -1;
    // ENUM CONTEXT — the enum namespace frame a BARE member name falls back to
    // when ordinary lookup finds nothing, set around the rhs of a site whose
    // TARGET is enum-typed (decl init, assignment, param / field default, return,
    // switch labels, a comparison's other operand). Fallback ONLY: it never wins
    // over a name that resolves today, so `int x = kMix;` still needs its
    // qualifier. ctx_ret_enum is the enclosing function's return enum.
    int ctx_enum_frame = -1;
    int ctx_ret_enum = -1;
};

constexpr int kGlobalFrame = 0;   // the file/program scope frame id

// Symbol-table APIs. All storage + walking lives here; classify only decides
// what to add and what to look up.
int  pushFrame(Tree& t);                                  // returns new frame id
void popFrame(Tree& t);
int  allocFrameId(Tree& t);                               // id only, no push (ns identity)
int  currentFrameId(Tree const& t);
int  addEntry(Tree& t, Entry e);                          // returns entry id

// DELETED METHODS. Is `e` a same-type transfer operator (`op=` / `op<--` / `op<-->`
// taking `cls^`)?
bool isSelfTransferOp(Entry const& e, widen::TypeRef cls);
// One hop from a class to the by-value field (or `_$base`) that denies it a transfer,
// and the class that field holds (itself, or in its array / tuple).
struct DeletedHop { widen::TypeRef cls; int field; widen::TypeRef held; };
// The author's `= delete` entry that denies `cls` the transfer `opname`, or -1. The
// class's own operator answers first (one the author wrote makes the class
// transferable whatever its fields are); otherwise every by-value field must have it,
// the base included. `trail` receives the hops from `cls` to the deleting class.
int deletedTransfer(Tree const& t, widen::TypeRef cls, std::string const& opname,
                    std::vector<DeletedHop>* trail = nullptr);
// "Variables of type 'C' are not copyable." with a note per cause.
diagnostic::Record deletedTransferRecord(Tree const& t, widen::TypeRef cls,
                                         std::string const& opname, int file_id, int tok);
// The error for SELECTING deleted entry `id` on a receiver of class `recv_cls`
// (`recv` = its spelling, or "" when it is not a plain name).
void reportDeletedUse(Tree const& t, int id, widen::TypeRef recv_cls,
                      std::string const& recv, int file_id, int tok,
                      diagnostic::Sink& diag);
int  findInFrame(Tree const& t, int frame_id, std::string const& name);
// A namespace/class MEMBER by name in its owning frame (owner_ns_frame == ns_frame;
// at kGlobalFrame, a file-scope non-member). Returns entry id or -1.
int  findMemberDeclared(Tree const& t, int ns_frame, std::string const& name);
// Signature equality of two method parameter lists, skipping param 0 (`_$recv`) — the
// receiver differs by class between a base method and its override, so it is not part of
// the user-visible signature. THE single decode of "same method signature".
bool userParamsEqual(std::vector<widen::TypeRef> const& a,
                     std::vector<widen::TypeRef> const& b);
// The method entry in `ns_frame` matching (name, user-params), other than `exclude`
// (-1 for none); -1 if no match. The overload-aware sibling of findMemberDeclared.
int  findMethodInFrame(Tree const& t, int ns_frame, std::string const& name,
                       std::vector<widen::TypeRef> const& params, int exclude);
// THE VISIBILITY RULE, one predicate. Everything a header (`.slh`) declares is
// public; everything its template source (`.sl`) SUPPLIES — including the
// declarations its own `import` lines pull in — is private to that source and to
// the files in its privacy zone (file_private_owner). True if a declaration
// positioned in `decl_file` may be NAMED by code positioned in `access_file`.
//
// This gates NAMES. The sibling rule for a header class's FIELDS — public
// layout, private field names — is fieldVisibleAt in classify, keyed on the same
// use-site file for the same reason: a cloned template body keeps its source's
// file_id, so it passes the test from inside a consumer TU.
bool declVisibleAt(Tree const& t, int decl_file, int access_file);
// declVisibleAt for an ENTRY: its declaring file, or for a namespace any opening's.
bool entryVisibleAt(Tree const& t, Entry const& e, int access_file);
// True if `info` declares a field named `name`. The synthetic base slot `_$base`
// is included, but a user field name never collides with it (the `_$` prefix is
// reserved), so callers checking a user name need no special-case.
bool classHasField(ClassInfo const& info, std::string const& name);
// The base class TYPE of a DERIVED class — its unnamed first field `_$base` (slot 0),
// stripped; kNoType for a non-derived class. THE single decode of the `_$base` slot-0
// inheritance convention — every base-chain walk (resolve + classify) steps through it
// rather than re-spelling `field_names[0] == "_$base"`. baseTypeOf decodes a ClassInfo
// directly (no map lookup); classBaseType is the lookup-then-decode for a TypeRef.
widen::TypeRef baseTypeOf(ClassInfo const& info);
// A class's BARE name — no namespace qualifier, no template type list (`Space:Base` ->
// `Base`, `VB<int>` -> `VB`). How a derived class names an ancestor: `d.Base`, `Base:m()`.
std::string bareClassName(std::string const& name);
widen::TypeRef classBaseType(Tree const& t, widen::TypeRef cls);
// True for a ROOT virtual class carrying its own hidden `_$vptr` at slot 0 (the vtable
// pointer). Derived virtual classes inherit it via `_$base` and have no `_$vptr`.
bool hasVptr(ClassInfo const& info);
// True if `cls` (or an ancestor) is a WELL-FORMED virtual class — one that carries a
// vtable pointer. Walks to the root and checks hasVptr, so it answers the whole chain —
// including a class whose only virtual member is its destructor (no method slots).
bool classIsVirtual(Tree const& t, widen::TypeRef cls);
// A class's own member frame + every transitive base frame (most-derived first), for
// member lookup / scope-opening that sees inherited members. The shared chain iterator.
std::vector<int> classAndBaseFrames(Tree const& t, widen::TypeRef cls);
// The kClass entry for a class TYPE (slids_type match) / for its member FRAME
// (ns_frame_id match). The one place a class type <-> its entry is bridged.
int  classEntryForType(Tree const& t, widen::TypeRef classType);
int  classEntryForFrame(Tree const& t, int ns_frame);
// A template instance as the author would spell it — `quicksort<NoLess[2]>` — for the
// instantiation-context notes (diagnostic::InstantiationScope).
std::string instanceSpelling(Tree const& t, int tmpl_entry,
                             std::vector<widen::TypeRef> const& args);
// A template's name as written — its definition's name, so a class-template ARM
// (registered under an internal name) reads as the family's.
std::string templateName(Tree const& t, int tmpl_entry);
// A class TYPE -> its own member frame (ns_frame_id); -1 if not a registered class.
// The class->frame bridge (inverse of classEntryForFrame), built on classEntryForType.
int  classNsFrame(Tree const& t, widen::TypeRef cls);
widen::TypeRef entryType(Tree const& t, int entry_id);

// The IMPLICITLY-INVOKED members, by member name: the constructor, the destructor, and
// the copy / move / swap operators. What sets these five apart from every other method
// is that a call to one is emitted WITHOUT the author naming it — from a declaration
// going out of scope, from a `=`, from a slot-wise transfer. THE single spelling of the
// list; `noun` is the phrase a diagnostic uses ("a constructor"), "" for a non-member.
bool        isImplicitMember(std::string const& name);
char const* implicitMemberNoun(std::string const& name);

// Build the implicit method-receiver param `_$recv` of the given (already-interned)
// type, stamped at `file_id`/`tok`. THE one construction of the receiver-param node —
// the in-class method form and the ctor/dtor form (grammar) and the out-of-line
// relocation (resolve) all splice this same node in at params[0].
std::unique_ptr<Node> makeReceiverParam(widen::TypeRef type, int file_id, int tok);

// Deep copy of a subtree (every Node field, null slots preserved). Template
// instantiation (resolve) and the param-default call-site fill (classify).
std::unique_ptr<Node> cloneNode(Node const& n);

// THE canonical walk over a class and its HOISTED descendants (a class's hoisted
// classes are exactly its kClassDef-kind children, recursively). One place owns
// the recursion so a new per-class step or nesting rule lands once — resolve,
// classify, and any future stage call this rather than re-rolling the descent.
// `enter(cls)` runs before descending into cls's nested classes; `exit(cls)` after
// (so a frame opened in enter stays open across the descent and pops in exit).
template <class Enter, class Exit>
void forEachHoistedClass(Node& cls, Enter enter, Exit exit) {
    enter(cls);
    for (auto& m : cls.children) {
        if (m && m->kind == Kind::kClassDef)
            forEachHoistedClass(*m, enter, exit);
    }
    exit(cls);
}

}  // namespace parse
