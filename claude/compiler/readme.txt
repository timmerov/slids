compiler — slids compiler rewrite, in-progress

(Companion docs: plan.txt = the phase roadmap / main quest; todo.txt = open
side-quests — bugs, reach goals, deferrals; readme-classes.txt = the CLASS-cluster
per-stage notes, spun out of this file. This file = per-stage current-state
notes: what each stage does today.)

PIPELINE (each stage consumes its predecessor's output, produces its successor's input):

    source text
      => lex       => token::List
      => numeric   => token::List (literal tokens canonicalized + validated)
      => grammar   => parse::Tree
      => resolve   => parse::Tree annotated (symbol refs; const idents substituted)
      => constfold => parse::Tree (literal sub-trees collapsed + nominal-typed)
      => classify  => parse::Tree annotated (types: inferred_type + op_type)
      => desugar   => ast::Tree (mangled names baked in by functionSymbol)
      => optimize  => ast::Tree annotated (perf rewrites in place)
      => codegen   => .ll text

main.cpp drives the chain per TU and runs `diagnostic::hasErrors(diag)` between
each stage to short-circuit on errors. There is no separate layout stage: LLVM
owns the struct layout (codegen GEPs fields by INDEX, sizes via the GEP-null /
ptrtoint helper), name mangling happens at the parse->ast seam (desugar), and the
per-class derived facts (needs_ctor/dtor) are computed in resolve.

COMMAND LINE: compiler/help.txt IS the --help text. The Makefile wraps it in a raw
string literal (build/compiler/help.inc, #included by main.cpp — editing help.txt
rebuilds main.o). Its first paragraph doubles as the short usage printed (stderr,
exit 1) on no arguments and after every usage error. Options and the source may come
in any order; an unknown option, a missing option value, a second source, or no source
is an error. `--instantiate` anywhere selects the stage. `-h` / `-?` / `--help` print
help.txt (stdout, exit 0). `--type-selftest` stays hidden (argv[1] only).

DESIGN PRINCIPLES

  * Stages = code (executive decisions). Products = data + ALL manipulation APIs.
    Stage files never touch storage directly; they only call product APIs.
  * Three product types only: token, parse, ast. No side tables.
  * One error pipe: diagnostic::report. Error rendering may cross stage
    boundaries (it reads token::List to look up source attribution).
  * Lean unwind, no throw. Stop at first error today; sink can grow an
    N-error threshold without changing report sites.
  * No silent defaults. Every default arm is documented no-op, unreachable
    assert, or error path. Enforced by `-Werror -Wswitch-enum`.
  * One assignment relation. Every assignment-like operation — decl-init,
    assign, store, move, call/method args, return, field-init, and the
    element/slot pairs from destructure + array/tuple recursion — routes
    through ONE check (classify) and ONE lowering (codegen). Swap is the lone
    exception (exact type). See ASSIGNMENT RELATION.

TYPE REPRESENTATION (the carrier; not a stage)

  * Types are STRUCTURED, never strings. A type is a widen::TypeRef — a handle
    into a process-lifetime interned arena (widen::intern / widen::spell). A
    widen::Type carries a Form (kNone / kPrimitive / kVoid / kAnyptr / kPointer /
    kIterator / kArray / kSlid / kTuple / kAlias / kConst / kFunction) plus its
    payload (cat+bits, pointee, elem+dims, slots, underlying). kFunction is a
    signature (elem = return, slots = params); it only ever sits behind a `^` —
    see FUNCTION POINTERS. spell(intern(s)) == s exactly
    (bar kAlias, which is minted not parsed), guarded by `slidsc --type-selftest`.
  * Dedup is STRUCTURAL (by_struct, keyed on form + child handles), NOT by
    spelling — int / int32 / intptr still stay DISTINCT (their spellings differ)
    yet share cat()/bits(), but an alias-bearing composite (`(Dir,bool)`, `Dir^`)
    is now distinct from its kSlid-leaf form, which a spelling key could not do
    (grammar interns spellings with kSlid leaves BEFORE resolve knows they are
    aliases). intern(spelling) parses then structurally interns; by_spelling is
    only a parse memo. Structural constructors build a composite from child
    HANDLES: internPointer / internIterator / internArray / internTuple, and
    internAlias(name, underlying) — the last minted ONLY by resolve (which has the
    symbol table). strip() peels one alias layer; deepStrip() removes all (so
    `Integer^` and `IntPtr=int^` compare equal modulo aliases).
    get(ref) returns a `Type const&` INTO the arena, which is a `std::deque<Type>`
    (NOT a vector) precisely so a `push_back` on intern never relocates existing
    elements — outstanding refs stay valid across an intern*. TypeRef is an integer
    index, so `operator[]` indexing is unchanged. (Before the deque, a vector realloc
    dangled every held ref, and a capture-before-intern discipline held it together
    per-site; the deque removes that requirement and the whole bug class.)
  * kAlias is a TRANSPARENT type: spells as its name (for ##type/diagnostics) but
    sees through to `underlying` for every structural query (classify / llvm /
    size / known / the form-predicate cluster via strip). Aliases + enum type
    facets are kAlias; alias_label is now a derived display cache, not a channel.
  * kConst is the const qualifier — a facet wrapping `underlying`, like kAlias:
    TRANSPARENT for matching (strip / deepStrip / classify / isKnownType /
    typeByteSize see through it; deepStrip ERASES it, so `(const T)^` == `T^` for
    equality) but VISIBLE in spell() (`const T`, and a const child under a `^`/`[]`/
    `[N]` suffix parenthesizes to `(const T)^`). ENFORCEMENT: the const-LVALUE
    WRITE WALL is landed (2026-07-26, classify — see the wall block at the top
    of classify.cpp; canon assign/lvalue.sl): a const value cannot be the
    target of `=` / the augmented family / `++ --` / a move's TARGET, walked
    over the chain's DECLARED types (constAwareLvalueType — the stamped caches
    strip const; a const aggregate freezes its parts, a const pointee the
    deref; a pointer's stored value is the address alone, so a shallow
    `(const T)^` reseats). DELETE and a MOVE'S SOURCE are exempt BY CANON
    (the lifecycle rule: the compiler's null afterward is a tombstone, not a
    mutation — uniform, no carve-out). PARAM ENFORCEMENT is landed too (same
    day): the munge's const is REAL — a body writes through a reference /
    iterator / sized-array param only when it is `mutable`; the ONE
    exemption left on Entry.is_param is the RECEIVER `_$recv`/`self`
    of a PLAIN method (field writes through it stay legal — const on a
    method is the author's option). The SIZED-ARRAY munge gap is CLOSED (canon ruling: `int a[3]`
    munges ELEMENT-WISE, deepConst — `((const int)[3])^` behind the
    by-pointer rewrite, multi-dim + alias-spelled included), and the
    wall's index step sees through the by-pointer AUTO-deref and consumes
    ONE DIM per index (a multi-dim array is one kArray with a dims
    vector). THE CALLER SIDE is landed too (same day): a const value
    cannot flow into a parameter that declared it will WRITE — an
    un-const pointee only arises from `mutable` — checked in
    checkArgAssign, the ONE arg/param funnel (the receiver never routes
    through it — method calls on a const receiver stay legal, the
    const-methods rule below is a BODY contract). Sources caught: const-pointee pointer /
    iterator values, addressed const lvalues (kAddrOfExpr MINTS a const
    pointee off the wall's oracle), const arrays, string literals (the
    context-decay now KEEPS the pool's const instead of taking the
    context verbatim), and const classes into `mutable T^`.
    `<mutable>` casts through. coerceOperandToClass DECLINES an operand
    that is already a reference to the wanted class — the only mismatch
    landing one there is constness, and the temp it would build silently
    breaks the aliasing (the retry then re-reports the real rejection).
    THE BARE-T CONVENTION is const by DEFAULT; `mutable T` is the
    explicit opt-out (canon 2026-08-18, repealing the 2026-07-26
    rejection), judged on the CONVERTED form: a by-value (primitive)
    binding has no pointer to opt out of, so the keyword is IGNORED
    (flag cleared); a class/tuple binding's convention reference is
    minted MUTABLE — body writes reach the caller (an RVALUE argument
    is allowed and the mutation discards into the temp); a POINTER
    binding arrives UN-MUNGED with no deref rewrite — the documented
    footgun: the same param spelling, but T is the pointer (sizeof(T)
    is the witness; ##type spells `T` for every mutable binding since
    no munge rebuilds the type). A CONCRETE non-pointer param keeps
    the rejection. Without the keyword nothing changes: a POINTER
    binding's pointee munges const (`fn<Cp^>` -> `(const Cp)^`), so the
    body can't write through it or store it in a mutable slot, but it
    may RETURN it (RETURNING A PARAM, below). An ALREADY-const pointer
    binding keeps its const (canon 2026-08-18): T KEEPS a binding's
    buried const, so `same<(const int)^>` (either spelling — a leading
    const on a type-arg applies the recursive promise) returns a
    `(const int)^`.
    RETURNING A PARAM (2026-12-22; canon return_fn.sl, method.sl,
    template/function.sl, method_tmpl.sl). The munge's const is IMPLIED:
    it promises the body won't write through the param. Handing the
    pointer back is not a write, so a `return` reads the param at its
    DECLARED type: `int^ pick(bool b, int^ t, int^ f)` may `return t;`.
    mungeParamType records the pre-munge type (Node / Entry
    unmunged_type); classify's markReturnedParam flags the root ident of
    the returned pointer (Node.returned_param), through casts, `+ -`,
    `^` / deref / index / field chains, and per slot of a tuple literal.
    Both readers of an ident's type honor the flag: inferExpr's ident arm
    and constAwareLvalueType (which addresses consult). A const the author
    WROTE is in the declared type, so the flow rule still catches it; a
    copy in a local is not followed; self is not a param. Accepted hole:
    a caller's const argument comes back mutable. Open hole: a param
    reassigned in the body (`t = c; return t;`) returns at its declared
    type, whatever it now points to.
    THE FLOW RULE is landed (2026-07-26; canon mutable.sl): a value flows
    into a slot that PRESERVES or ADDS const, never one that DROPS it —
    at every position and depth (constWriteLayerOk, a positional
    lockstep walk; adding const at depth accepts C++'s obscure deep-add
    loophole by canon). TWO LAYERS per the value-category rule: the
    COPY layer is const-blind (`int y = const_x`; a const array copies
    into a mutable one — values, not aliases; constCopyLayerOk), and
    the walk turns directional the moment it crosses a POINTEE. One arm
    in checkValueAssign covers decl-init / assign / store / move /
    return / field-init / destructure at once; `<mutable>` erases the
    const so a cast passes untouched. STRING LITERALS are STRICT by
    canon: `char[] s = "hi"` is the lying middle (a mutable alias to
    the read-only pool) and rejects — spell `(const char)[]` / deep
    `const char[]` for the alias, or the sized-array COPY `char s[3] =
    "hi"` for writable storage; the literal's context decay keeps its
    const. A LEADING
    const MATERIALIZES DEEP — and RECURSIVELY (canon, mutable.sl top
    comment: const is a promise over the value AND anything it reaches,
    iteratively and recursively). materializeDeepConst at resolveDeclType
    (the one declared-type funnel) rewrites EVERY kConst node — leading
    OR buried in a pointee / slot / element — to internConst∘deepConst,
    so `const int^^^^ a` and `(const int^^^)^ b` agree that `a^` and
    `b^` are ONE type (intern records only the facet; the const-led
    function-def lookahead also lets deep-const RETURN types parse).
    THE MUNGE IS TRANSITIVE for the same reason: a non-mutable pointee
    munges internConst∘deepConst, so a `(char[], ...)^` param's tuple
    pointee freezes what its slot POINTERS reach too — which is why a
    literal-built `#x` tuple flows into a dump param spelled with plain
    `char[]` slots (the author writes the natural slots; the param
    contract supplies the recursive const). CONST METHODS are landed
    (same day): `Ret const name(args)` (node.const_method, parsed
    between return type and name) munges the RECEIVER
    `(const Class)^` — deep, like any const param — so the body faces
    the write wall and the flow rule through self (the self entry
    re-syncs to the munged pointee in mungeParamTypes; the wall's
    oracle no longer exempts the receiver's declared type). Const is
    NEVER REQUIRED: external receivers are ungated — a const-typed
    lvalue may call a plain method (the author opts readers in; an
    optimizer may exploit the promise). TRANSITIVE through SELF only:
    inferMethodCall rejects a const method calling a non-const method
    on a SELF-shaped receiver (bare sibling / self.m / operators on
    self) — keying on general receiver-const would make const viral
    through every munged param. Hooks reject focused (a ctor writes
    the fields; a dtor tears the object down — a const object still
    dies, the lifecycle canon), and a const FREE function rejects
    ("only a method has a self to promise about"). Still deferred
    from Phase 6: SWAP on const operands. Placement encodes deep vs
    shallow: an OUTER kConst is `const T^` (the whole pointer + its data are const);
    a kConst on the pointee is `(const T)^` (mutable pointer, const data). intern()
    peels a leading `const ` FIRST so the prefix binds loosest (deep); the
    parenthesized form keeps const inside, so the suffix lands outside (shallow).
    Helpers: internConst (collapses const-const, drops on kNoType), removeConst
    (strips every const, rebuilding wrappers; preserves aliases — the `<mutable>`
    transform), deepConst (the MIRROR — const-qualifies every MUTABLE position:
    array elem, tuple slot, pointer + pointee; the `const`-declared-variable
    transform). leafIsKnownClass / requireKnownType's leaf-walk peel kConst too.
    A `const`-declared LOCAL whose type is a foldable SCALAR is a SUBSTITUTED named
    constant; a non-scalar one (array / tuple / class / pointer / iterator) is a
    not-mutable VARIABLE — resolve's constNeedsStorage gate routes it to a kLocalVar
    with a deepConst type instead of the substitution path (unenforced; behaves as an
    ordinary local). At a NON-RUNTIME scope (file / namespace / class body) a
    non-scalar const still errors "requires global storage" — globals now HAVE storage
    (the compound-lazy path), but the const path isn't routed through it yet (todo.txt). ast
    `is_const` means "substituted constant", set from the entry kind in desugar.
    A TYPELESS const (`const x = rhs`, no declared type) is the SAME split but
    decided in CLASSIFY (the type is unknown at resolve): constfold DEFERS a typeless
    const it can't fold (slids_type still kNoType), then classify infers the rhs type
    and flips it to a kLocalVar + deepConst — ANY type, scalar included: `const x = y`
    with a runtime rhs is a runtime const local (`const int`). Only a FOLDABLE rhs
    substitutes, and the split is invisible in ##type: a substituted const's direct
    ident read spells "const T" (the kStringifyType arm), the runtime local's type IS
    deep-const — both say const. A BARE inferred copy of a const (`ci = kFive`) stays
    MUTABLE; const rides only when the decl spells it, or through an address.
    `const name^ = rhs` composes with infer-as-reference (below): infer the reference
    first, then deepConst — the explicit `const int^` twin's type exactly.
    INFER-AS-REFERENCE (`name^ = rhs`, statement position): a kStoreStmt whose deref
    target's bare-name base is UNDECLARED is promoted at resolve into an inferred
    reference DECL (the mirror of the kAssignStmt inferred-init promotion; an
    in-scope name keeps the store-through meaning). Classify's inferred-decl arm
    then requires an ADDRESS rhs — a reference stays itself, an iterator (`^arr[i]`
    is T[]) demotes to `T^` (inferReferenceFrom, const pointee riding); a value rhs
    is "not an address". Bare inference from an address needs no spelling: an
    array-element address infers the ITERATOR (int[]), a scalar address the
    reference (int^) — `^` on the NAME is the opt-in that turns the iterator form
    into a reference.
  * Every type FIELD is a TypeRef: Node.return_type / inferred_type / op_type /
    nominal_type / strong_type and Entry.slids_type / const_strong_type /
    param_types / capture_types (both parse:: and ast::), plus codegen::VarInfo.
    alias_label stays a std::string — it is a display NAME, not a type.
  * Structure is the single source of truth. Spellings are RENDERED on demand
    ONLY at genuine edges: diagnostics, ##type, the no-width commonType rule, and
    the classify primitive-name lexer. NEVER cache a canonical spelling — storing
    a type-string is what killed v1. codegen + the classify/resolve
    predicate+cast-rule cluster read structure off the handle (form/cat/bits);
    upstream stages that still compute spellings bridge at field boundaries via
    widen::spellOrEmpty (read) / widen::internOrNone (write).
  * kNoType is the "no type" handle (empty spelling). get(kNoType) reads as
    Form::kNone, so every predicate returns false/none on it AND a form==kVoid
    test can never mistake a no-type for void — a stray no-type surfaces loudly
    (e.g. llvmForRef assert) rather than silently lowering as void.

ASSIGNMENT RELATION (the one implicit-conversion matrix; spans classify + codegen)

  The single relation governing whether a source value may flow into a target
  slot, and with what implicit conversion. Rows = target, columns = source.
  Each cell is: a delegated sub-rule, a terminal accept, recurse, op=, or error.

    target \ source | integer | float | pointer | nullptr | tup/arr | class
    ----------------+---------+-------+---------+---------+---------+------
    integer         | widen   | error | error   | error   | error   | error
    float           | error   | widen | error   | error   | error   | error
    intptr          | widen   | error | accept  | accept  | error   | error
    pointer         | error   | error | ptr     | accept  | error   | error
    void^           | error   | error | accept  | accept  | error   | error
    tuple / array   | error   | error | error   | error   | recurse | error
    class           | op=     | op=   | op=     | op=     | op=     | op=

  * widen  — the established numeric rules: a weak literal flexes; a strong-const
    or typed value widens WITHIN family only (narrow / sign-cross / int<->float
    cross-family reject). intptr is in the integer family here.
    THE ONE cross-family admission is THE ARITHMETIC CONVENIENCE (canon
    widen.sl rule 1a + fold.sl 43-46): for + - * / % (and their aug twins on
    a FLOAT lvalue) an INTEGER operand silently converts to the float
    operand's type — classify's binary/aug arms try arithFloatMix after
    commonType fails, an int LITERAL re-kinds as a weak float literal in
    place (flexIntLiteralToFloat), constfold folds mixed literal pairs on
    the float path, and widen::convert's int->float arm (sitofp/uitofp)
    lowers the runtime operand. bool stays excluded (its own kind); an int
    lvalue aug (`i += f`) still rejects (the store-back would narrow);
    comparisons / shifts / bitwise keep the family wall — the 2^53 equality
    trap stays fenced. ASSIGNMENT is untouched: `float64 x = i;` still
    rejects — the convenience is an expression rule, not a conversion rule.
  * ptr    — pointer rules (classify ptrImplicitOk): a typed pointer target needs
    a MATCHING pointee, or an iterator->reference demote of the same pointee.
    Unrelated pointees are an error (an explicit cast is required). A STRING LITERAL is
    `const char[N]` (storage, N counting the NUL), so it reaches a `char[]` / `char^`
    target through the ARRAY DECAY below, not as a pointer of its own — and it takes a
    pointer type from CONTEXT (classify's kStringLiteral arm, the same trick nullptr
    uses), because the decay funnel re-infers and would otherwise re-stamp it as the
    array. OPERATIONS on a literal (2026-10-24, canon constfold/string_literal.sl):
    constant index reads fold in constfold (tryFoldLiteralIndex), a runtime index
    and `^"lit"[i]` address the pool constant (emitElementAddr's kStringLiteral
    base; `(const char)[]`), every built-in operator rejects a literal operand
    (rejectStringLiteralOperand), an N-1 / non-char aggregate init or destructure
    sees it as a tuple of chars (stringLiteralAsTuple), a for-loop skips the NUL
    (lowerForTuple), and a LOCAL const char array bound to one aliases the pool
    constant (Node::alias_literal — no alloca). See plan.txt STRING LITERAL
    OPERATIONS. A TYPELESS binding (2026-11-13): a local `x = "lit"` and a field
    `Foo(f = "lit")` infer `(const char)[]` (the literal takes the iterator from
    context — classify's decl-init arm / classifyClassSignature, constCharIterator);
    a typeless local `const x = "lit"` skips constfold's string branch and keeps
    `const char[N]`, deep-consted (`const (const char)[N]`), aliased. Globals still
    reject a literal (todo). A COMPARISON
    uses these same rules — ptrImplicitOk plus ptrBaseUpcastOk (derived->base, the
    base at offset 0, but NOT for both pointer kinds alike: a REFERENCE names one
    object and always demotes, while an ITERATOR strides by its pointee, so it
    demotes only between SAME-SIZE classes. A class size is no compile-time constant
    here, so classChainSameSize asks the structural equivalent — no step from the
    derived down to the ancestor adds a field of its own beyond the `_$base` slot.
    The array->element decay rides the same gate, since it decays TO an iterator)
    — to settle on the type BOTH operands convert to, rather than
    demanding the two sides already match. So `Base^ == Derived^`, `intptr == ptr`,
    and `T^ == T[]` all compare, and a comparison can never disagree with a call
    about what a pointer implicitly becomes. Direction is forced, not chosen:
    pointer->intptr is implicit while intptr->pointer needs an explicit cast, so a
    mixed pair settles on intptr; a derived/base pair settles on the base. A
    reference still admits only `==` / `!=` (no sequence position), which also
    rejects ordering an iterator AGAINST one — the pair settles on the reference.
    Canon test/expression/compare.sl. An ARRAY source
    DECAYS to a pointer: a bare array implicitly casts to the ELEMENT pointer
    `Type[]`/`Type^`, or to `void^` (2026-12-04, canon test/pointer/cast.sl "or
    void^") — classify rewrites it to `^arr[0]` (checkValueAssign /
    wrapArrayAsElemAddr), so it flows through the normal pointer path, which strips
    the decayed element pointer to void^ and keeps a const array's const.
    arrayDecaysTo is the one predicate (element type or void) at all four decay
    sites: argConvertCost, autoRefPointee, checkValueAssign, the class-operator
    argument. As an argument, array -> void^ costs rung 3 — behind the element
    decay's 2, so `f(T[])` beats `f(void^)`. A string literal takes a `void^`
    context like a `char^` one (typed `(const char)^`, or the context itself when
    already const), so it reaches a `(const void)^`. A COMPUTED
    array (`arr + c` explodes to a per-slot tuple; anything not a bare lvalue)
    has no address: the funnel first spills it to a SEQ-placed `_$decay` temp
    (spillComputedArray — dies at the semicolon) and decays the temp (2026-10-24;
    canon test/pointer/iterator.sl). desugar's agg_conv_spill arm lifts a spill
    nested in another spill's decl first. OPEN (todo.txt): the spill also fires
    for a decl / assign / return / cast pointer target, which dangles. The
    WHOLE-array ref `Type[N]^` is NOT implicit from a bare array (write `^arr`);
    only a function ARGUMENT gets the whole-ref convenience (`fn(arr)`==`fn(^arr)`).
  * accept — terminal. intptr <- pointer/nullptr lowers to ptrtoint; pointer/
    void^ <- nullptr is the null store. void^ <- ANY pointer is the universal
    erase (the `to == void^` arm) — accept-in, cast-out: a void^ SOURCE into a
    typed pointer falls under `ptr` and is rejected.
  * recurse — the aggregate x aggregate block: match slot/element count, then each
    element/slot pair RE-ENTERS this matrix. Self-similar to any depth.
  * op=    — the class row dispatches the class's assignment operator: a matching
    user `op=` (classify rewrites the assign / store / field / deref / index target
    to a method call) or, absent one, the default same-type copy / move; a source with
    no match is an error. LANDED (operator overloading + the declarator dispatch funnel).
    A `class <- tuple` as a ctor is CONSTRUCTION (below), not this cell. A `= (tuple)` value
    that a user op= accepts DOES dispatch it now (2026-07-15): classify::buildClassFromValue
    routes a class-from-a-VALUE at every declarator site — root decl, tuple slot, array
    element, return — through op= (else field-list), and the transfer peel builds it in place;
    `Class c(args)` (parser `construction_init`) stays field-list — and a field-list may carry
    EMPTY slots (`Class c(,2,3)`), each defaulting that field (2026-07-15); the `= (tuple)` form
    may not. SINCE 2026-10-15 THE TWO SPELLINGS ARE TWO OPERATIONS whether or not an op= matches:
    `= value` default-constructs, runs the ctor hook, and THEN assigns the rhs elements per
    field (classify's ValuePeel — a sink on the one construction walk), so the hook reads the
    DEFAULTS; `(args)` fills the fields first, so the hook reads what was passed. See
    readme-classes.txt.
  * error  — everything else.

  intptr-as-source falls in the integer column, so `pointer <- intptr` is an error
  (implicit); the intptr<->pointer accept is one-directional (intptr <- pointer).
  The ptrtoint lowering is the EXPRESSION's job, not the store's: codegen's
  kAddrOfExpr arm routes its result through widen::convert(inferred_type, dest_type),
  so `^lvalue` into an `intptr` lvalue emits `ptrtoint` (ptr->ptr stays a no-op,
  kNoType is "no conversion"). Before this it returned the raw `ptr` and stored it
  into an i64 slot — invalid IR (`store i64 <ptr>`); canon test/class/empty.sl.

  A SIZE-1 CONSTRUCTION TUPLE collapses BEFORE this matrix. The `Type name(value)`
  form builds an explicit 1-element kTupleExpr (grammar); for a NUMBER or POINTER
  target checkValueAssign unwraps it to its element (the node-level 1-tuple==scalar
  collapse — the `=`-grouping form gets it at parse), so the element then flows
  through the normal integer / float / pointer cell. `int x(42)` == `int x = 42`
  (this is why the `integer <- tup/arr = error` cell does not fire); a 0- or
  2+-element `(args)` on a scalar stays the tuple-vs-scalar mismatch. Without the
  collapse the tuple node reached codegen's scalar fill and segfaulted.

  PRIMITIVE TEMPORARY `Type(value)` — the NAMELESS, EXPRESSION-position twin of that
  named `int x(42)` decl (and the primitive analog of the nameless class `Class(args)`).
  It binds `value` through THIS relation — a DECL-INIT, NOT the truncating `(Type=value)`
  conversion — so `int32(0x8000_0000)` / `float64(5)` ERROR (don't-fit / cross-family) where
  the conversion would truncate / is a distinct op. It is a kConvertExpr flagged is_temp_init
  (grammar parsePrimTemp: a primitive keyword + `(` in EXPRESSION position, exactly one value;
  bare type / statement position / zero-/multi-arg error). constfold SKIPS an is_temp_init node
  (else it truncation-folds the literal past the fit-check); classify infers the operand WITH
  the target as context + checkValueAssign; codegen emits the operand AGAINST the target (fit-
  checking a literal vs it) then widens up. Canon test/expression/int.sl + nonint.sl.

  Construction (a class ctor at a decl / `new`) is a SEPARATE operation, not this
  matrix — class <- tuple as a ctor lives outside it. Swap (`<-->`) is also outside:
  it requires the EXACT same type both ways, since it cannot convert both directions.

  INTEGER (the `widen` cell, integer family) -- per target, the source kinds
  accepted. Shorthand: N = the row's width, M = any valid width < N (signed widths
  8/16/32/64; unsigned 1/8/16/32/64, where uint1 = bool). intM / uintM
  = the SET of signed / unsigned types narrower than N; intN / uintN = width N.
  flexK / uflexK = a literal whose single nominal type is intK / uintK. Folded:
  int = signed 32, uint = unsigned 32, intptr = signed 64 (int64 ==
  intptr). int = the intN row at N=32, uint = the uintN row at N=32.
  CHAR IS ITS OWN KIND (Category::kChar, canon expression/widen.sl +
  function/overload_fn.sl): the rule is DIRECTIONAL — as a SOURCE char widens
  out like an 8-bit unsigned (the char cells in the intN/uintN rows); as a
  TARGET it accepts ONLY char. No integer type, integer literal, bool, or
  float ever implicitly converts to char — `(char=x)` is the explicit escape.
  The ONE exception is char ARITHMETIC: a weak int literal beside a char
  operand ABSORBS into char when its value fits 0..255 (`'A' + 1` is 'B',
  fold and runtime alike; classify::absorbLiteralIntoChar re-kinds the node,
  emitIntResult/charLiteralRangeOk are the fold half). char is excluded from
  the int->float arithmetic convenience.

    target |  N      | accepted
    -------+---------+----------------------------------------------------
    bool   |  1      | bool, uflex1 ¹
    char   |  8      | char ²
    int8   |  8      | bool, int8, uflex1, flex8
    intN   |  16..64 | bool, char, intM, intN, uintM, flexM, flexN, uflexM
    intptr |  64     | bool, char, intM, intN, uintM, flexM, flexN, uflexM
    uintN  |  8..64  | bool, char, uintM, uintN, uflexM, uflexN, flex+ ³

  Inferred targets -- the source passes through to its own spelling (a weak literal
  presents at the preferred no-width spelling when it fits the 32-bit default, else
  at its nominal width):

    target          |  N      | accepted
    ----------------+---------+----------------------------------
    inferred bool   |  1      | bool
    inferred char   |  8      | char
    inferred int8   |  8      | int8
    inferred int    |  32     | int, flexM, flex32
    inferred uint   |  32     | uint, uflexM, uflex32
    inferred intN   |  16..32 | intN
    inferred uintN  |  8..32  | uintN
    inferred int64  |  64     | int64, flex64
    inferred uint64 |  64     | uint64, uflex64
    inferred intptr |  64     | intptr

  * uflex1 -- literal with nominal uint1 (value 0 or 1); the only literal that fits
    bool. On the wider rows it is just the smallest uflexM.
  * char accepts char alone — only char matches char. An integer literal against
    a char TARGET rejects loudly ("only char matches char"), EXCEPT the literal 0
    (2026-12-04, canon widen.sl / constant.sl / overload_fn.sl: `char x = 0;`,
    `const char x = 0;`, `f(0)` to a char param) — both fit checks answer it, the
    silent intLiteralFitsKind (classify flex, ranking, defaults, constfold capture)
    and the loud checkIntFitsCore (codegen's literal-fit). A WEAK zero counts
    (`const k = 0;`, a folded `1 - 1`); a strong zero (`const int8 z = 0;`) is a
    typed value and still rejects. Overloads: an `int` param stays exact for `0`;
    char (rung 6) outranks a cross-sign uint64 (8). Otherwise the fold/arithmetic
    ABSORPTION above is the sole way a bare number becomes a char.
  * flex+ -- a signed-kind literal reaches an unsigned target only by VALUE (non-
    negative, in range): `uint x = 5` ok, `uint x = -1` errors. The nominal category
    cannot express it.

  int8 stands apart from intN: at N=8 it accepts neither char (char -> int8 is a
  same-width unsigned-like -> signed, rejected: "char to same-width signed") nor
  any narrower width -- only bool, itself, flex8, and uflex1. Every intN with N>8
  admits char outright. The width cells compress into M<N; the footnoted cells are
  the value/sign seams where a nominal category stops lining up with a width
  boundary.

  UPPER-BITS NOMINAL -- a uflexN's nominal width is the smallest width whose upper
  bits are uniform (all 0 or all 1), NOT the raw magnitude: constfold nominalForUint
  flips the value when bit 63 is set ("absolute value"), then runs the normal width
  ladder. So `~0x0F` (value 0xFF..FFF0) is uflex8, not uflex64 -- it presents as a
  uflexM into intptr and shares a common type with a signed value. Its value then
  EXCEEDS int64's positive range, so the magnitude fit-check (checkIntLiteralFits)
  would reject it; the widen is instead admitted on the NOMINAL by
  widen::nominalWidensTo -- an integer-class nominal widens to any STRICTLY WIDER
  integer-class target, never signed -> unsigned -- and the value materializes by
  direct bit-truncation (0xFF..FFF0 -> -16). This gate is consulted at BOTH the
  classify literal-flex (literalFitsContext, so the flex succeeds) and the codegen
  literal emit (emitExpr skips the magnitude check when the nominal widens). A
  SAME-WIDTH step (uflex64 -> int64, e.g. 9223372036854775808) is not wider, so a
  genuine large literal is still rejected. This is the canonical "a constant's value
  need not fit its nominal type" case (fold.sl): the NOMINAL drives type
  compatibility, the full 64-bit VALUE drives materialization.

  FLOAT (the `widen` cell, float family) -- per target, the source kinds accepted;
  for an INFERRED target, the sources that resolve to that spelling. float / float32
  / float64 are the strong types (no-width / 32 / 64); flex is a weak float literal.

    target           | accepted sources
    -----------------+----------------------------------------
    float32          | flex32, float, float32
    float64          | flex32, flex64, float, float32, float64
    inferred float   | flex32, float
    inferred float32 | float32
    inferred float64 | flex64, float64

  * flex32 -- a float literal whose value fits float32 (nominal type float32).
  * flex64 -- a float literal whose value is too large for float32 (nominal type
    float64).

  POINTER (the `ptr` cell, expanded) -- keys on the POINTEE. Shorthand: T = the
  target's pointee; U = any DIFFERENT pointee (U != T). Kinds: T^ reference, T[]
  iterator, void^ the universal reference, intptr the integer bridge, nullptr the
  null literal (internally anyptr).

    target | accepted
    -------+--------------------------------------------------
    T^     | T^, T[], nullptr
    T[]    | T[], nullptr
    void^  | T^, T[], U^, U[], void^, nullptr   (= any pointer)
    intptr | T^, T[], U^, U[], void^, nullptr   (= any pointer) ⁴

  Inferred target -- the source passes through to its own type:

    inferred T^    | T^
    inferred T[]   | T[]
    inferred void^ | void^

  * iterator -> reference is one-way: T[] -> T^ accepts (demote, loses arithmetic),
    so T[] is in the T^ row; the reverse T^ -> T[] rejects (no implicit arithmetic
    gain), so T^ is absent from the T[] row.
  * pointee must match: U^ / U[] reject for T^ / T[]; only void^ / intptr take any
    pointee (U^ -> T^ needs an explicit cast, the chain-through-void^ rule).
  * void^ is accept-in, cast-out: any pointer erases TO void^, but a void^ SOURCE
    into a typed T^ / T[] falls under the pointee rule and rejects. Only void^ is the
    implicit universal sink; int8^ / uint8^ -- "buffer-class" for EXPLICIT casts and
    placement-new -- are ordinary T^ here.
  * ⁴ intptr <- pointer is ptrtoint, one-way: accepts any pointer; the reverse
    pointer <- intptr is not implicit (integer column, rejects).
  * nullptr is source-only -- it fits any pointer target but, having no pointee,
    cannot drive an inferred declaration, so it has no inferred row.

  TUPLE / ARRAY (the `recurse` cell) -- no grid: one rule covers all four
  aggregate x aggregate combos (tuple<-tuple, array<-tuple, tuple<-array,
  array<-array):

    SHAPE must match, and each slot/element pair must be COMPATIBLE -- every pair
    RE-ENTERS this matrix, source-slot -> target-element.

  Shape = same slot/element count (and matching dims for multi-dim arrays / nested
  tuples). Compatibility is DIRECTIONAL, like the scalar matrices:

    (bool, char, int8, uint16) -> int[4]   works  -- each slot widens to int
    int[4] -> (bool, char, int8, uint16)   rejects -- each int narrows / sign-flips

  * scalar <-> aggregate is an error (the aggregate/scalar boundary).
  * per-element compatibility means an aggregate assign LOWERS to per-element
    assignments, each running its own conversion (the tuple->int[4] above is four
    distinct converts) -- NOT a whole-aggregate copy. A single memcpy/aggregate
    store is only the degenerate case where every element is already identical.
    Landed end-to-end, FORM-AGNOSTIC (an array IS a homogeneous tuple):
    classify::checkAggregateShapeMatch matches array and tuple as the SAME shape at
    every level -- slot COUNT (aggregateSlotCount) per level + a per-leaf widen
    (checkValueWiden), so cross-form (`(int[2],int[2]) <-> (int,int)[2]`, any
    nesting) is accepted and a leaf NARROW is rejected at classify (was a codegen
    assert). Every cross-form value copy routes through it; the old count-only
    classifyArray/TupleFrom*Value arms + tupleFlatSlotCount are DELETED. The COPY
    itself is lowered BY SLOT in desugar (lowerAggregateList: a cross-form / leaf-
    widen copy at a decl/assign/store becomes per-leaf kStoreStmts over a form-
    agnostic kIndexExpr chain `dst[i] = src[i]`, recursing; a TUPLE LITERAL source is
    NOT a cross-form copy at all and is skipped — a literal is not an OBJECT to be read
    once and re-indexed, it IS elements, and every binding site already distributes one
    by slot at the destination's element type (emitInitFill's array<->tuple bridge), so
    spilling it would materialize the whole aggregate for nothing;
    a non-lvalue source
    spills to `_$agg`, and a side-effecting index/operand of an LVALUE source is
    hoisted to a `_$ix` temp (hoistLvalueSideEffects) so the source — and a move's
    per-leaf null — is evaluated ONCE, not per slot), so codegen sees only scalar
    leaves there. MOVE and RETURN
    lower by slot in desugar too: a cross-form / leaf-widen MOVE adds a per-leaf
    source null (emitAggNullLeaves, the desugar analogue of codegen::emitNullLeaves);
    a cross-form / leaf-widen RETURN materializes a `_$ret` temp of the return type
    and copies into it by slot, so codegen's kMoveStmt / kReturnStmt see only a
    SAME-type whole-value op. (A non-primitive return is then emitted via sret — see
    NON-PRIMITIVE RETURN below — so kReturnStmt CONSTRUCTS that value into the
    caller's slot rather than returning it by value.) The residual seams desugar does not
    visit (call-arg, const-decl) use the now FORM-AGNOSTIC codegen::emitImplicit-
    AggregateConvert (extractvalue index i is identical for an LLVM array and a struct,
    so one walk converts both forms); the four old flatten HACKS (emitArrayFromTuple-
    Value / emitTupleFromArrayValue / emitTupleLeafStores / emitArrayElemStores) are
    DELETED. The all-identical fast path keeps the whole-aggregate store. Call-site uses classify::
    shapesAndLeavesMatch in argConvertCost to rank shape-match-with-elem-widen as
    a per-leaf widen rung (leafWidenRung; exact still wins overloads). NUMERIC END-STATE:
    classify::checkValueWiden ports widen::convert's reject rules (narrowing /
    cross-family / sign-change) and runs at the classify level (every
    assignment-family site + kAugAssignStmt + kForRangedStmt + kForArrayStmt).
    widen::convert is now pure lowering -- its narrow/convertErr paths ASSERT
    if a classify gate is missing.

NON-PRIMITIVE RETURN — sret + RVO / NRVO (landed; [[project_aggregate_return_roadmap]] step 3)

  A function returning a class / array / tuple is lowered to sret: codegen emits
  `void @fn(ptr %sret.in, <params>)` (isSretReturn = array/tuple/slid), and the body
  CONSTRUCTS its result into the caller-provided slot `%sret.in` and never destructs
  it (the caller owns the dtor). Primitive / pointer returns are unchanged (by value).

  * FUNCTION side (kReturnStmt, when isSretReturn(fn_return_type)):
    - NRVO: a returned local L of the exact return type whose lifetime is DISJOINT
      from every other returned local (and from any slot-writing return) is built
      directly in %sret.in. desugar::analyzeNrvo computes ineligibility by a scope walk
      (a candidate is out if another returned-local is live at its decl, or it is live
      at a slot-writing return — decl-point liveness, so good()/q-after-if/if-else are
      eligible and both bad() shapes are not), then marks each eligible L's decl + its
      `return L` `nrvo`. codegen gives L NO alloca (its storage IS %sret.in), builds it
      in place, does NOT register it for destruction, and `return L` is a bare
      `ret void`. MULTIPLE disjoint locals (good(): a different local per arm) all
      alias %sret.in safely — only one is live per path; overlapping locals (bad())
      fall back to the move. Applies to ANY sret return (analyzeNrvo gates on array/tuple/slid):
      a HOOK return becomes one construct / one destruct (the caller's); a POD
      aggregate / class elides the copy into the slot. The cross-form / leaf-widen
      case rides along too — the `_$ret` temp desugar materializes is itself a single
      exact-typed returned local, so it NRVOs and the by-slot copy writes %sret.in.
    - return-OF-call (`return g()`): forward — emitCall(g, sret_dst=%sret.in), so g
      builds directly into our slot; no temp, no extra ctor.
    - FALLBACK (a non-NRVO named local / rvalue): move-init %sret.in from the value —
      a whole-class source calls the class's move function `@<Class>__$move` (the user
      op<-- if defined, else the synthesized memberwise move + source-null), then the
      ctor runs; a named-local source is left a husk, dtor'd by the scope unwind. A
      defensive assert checks the value is exact-typed (desugar lowers any cross-form /
      leaf-widen return to an exact `_$ret` temp first).
  * CALLER side:
    - new decl, exact type (`Class x = fn()`): BUILD IN PLACE — emitCall(fn,
      sret_dst = the local's alloca); the local is constructed by the callee and
      registered for destruction (Phase-B case 1). ELIDE-WHENEVER-POSSIBLE: this holds
      EVEN when the class defines op= / op<-- (classify's dispatchAssignInit elides the
      op for a same-type class rvalue decl-init); the op fires only for the existing-var
      / lvalue-copy / non-exact cases below.
    - existing POD var, exact: OVERWRITE in place (case 2).
    - existing hook var, or non-exact: temp + assign fallback (case 3) — the `=` form
      calls the target class's copy function `@<Class>__$copy` (user op= or the
      synthesized memberwise copy), the temp then destroyed; the result temp reclaimed via
      stacksave/restore (no per-iteration stack growth).
    - discarded call (`fn();`): build a temp, destroy it (also stacksave-bracketed).
    - INLINE (expression) position (`g(mk())`, a nested call): desugar::liftSretCallList
      hoists the hook-returning call to a `_$cret = call;` temp decl (codegen's
      kVarDeclStmt sret-intercept then owns it), replacing the call with an ident.
      LIFETIME: the lifted temp is folded into a kSeqExpr wrapping the rhs, so it dies at
      the STATEMENT (liftSretCallList, 2026-07-11) — for EVERY rhs value form since
      2026-07-13. It used to be SCALAR-only: a CLASS-valued rhs is built IN PLACE by the
      statement's sret fast paths (kVarDeclStmt sret-intercept / kReturnStmt sret /
      kAssignStmt case 2/3), and those matched on the RAW call node, so a seq around it
      would hide the call and force an extra copy — the wrap was declined and the arg temp
      fell back to enclosing-scope lifetime (evaluate.sl case 7). Codegen now OPENS the seq
      at those three statements (`openRhsSeq` / `closeRhsSeq`, codegen.cpp): it constructs
      the seq's temps, hands the sret path the seq's VALUE child, then destroys them — so
      in-place construction and statement-scoped temps hold AT ONCE, and the form test is
      gone. The seq's effect children are emitted by one shared `emitSeqEffects`, so an
      expression seq and a statement-rhs seq give a temp the same lifetime.
      Positions the lift does NOT cover yet — a store target, a loop / if condition, a
      move/swap operand — are REJECTED at codegen (emitCall, value position) with
      "Returning a class by value in an expression position is not yet supported"
      rather than miscompiled.
  POD-aggregate returns ride the same sret ABI (behavior-neutral vs the old by-value
  return) and NRVO too (eliding the copy). Returning an unnamed temporary (`return Class;`
  / `return Class(7)`) now compiles (was a front-end gap). Canon:
  test/function/return_fn.sl.

ANONYMOUS TUPLES + #x (landed this phase; spans every stage)

  * A tuple is Form::kTuple (slots). LITERAL `(a,b,...)` is kTupleExpr (grammar:
    parsePrimary, comma after the first paren expr; size-1 collapses to the bare
    expr). TYPE `(T,T,...)` parses in parseType, each slot a ListSlot declarator
    (anonymous — a NAMED slot `(int x, int y)` is "too many names"); a `(`-led
    statement disambiguates via looksLikeTupleTypeDecl (a type-suffix run then a
    trailing name — the shared typeSuffixesThenName tail, so `(const int)[5]^ p`
    and `(int,int)[2]^ t` parse) / looksLikeTupleDestructure (`)=`).
  * Landed: construct + whole-copy + const-index read `t[k]` (extractvalue; a
    RUNTIME index on a tuple is rejected — heterogeneous slots); slot write
    `t[k]=v` (struct-GEP) + destructure `(a,b,)=t` (kDestructureStmt, each slot a
    BindSlot declarator; a null child = a skipped slot — a bare `,` OR a typed-no-name
    `int` discard); slot-wise arith + scalar broadcast (`(1,2,3)+7`); references
    (`(T,T)^` = ptr). A non-primitive RETURN goes via sret (see NON-PRIMITIVE
    RETURN), not by value. Codegen builds the aggregate via insertvalue; classify
    slot-types via internTuple.
    A non-primitive VALUE param is now a COMPILE ERROR (mungeParamTypes, resolve) — a
    tuple / class param must be a pointer (`(T,T)^`). The ARRAY SHORTHAND `int a[3]`
    (and `int[] p`) is the one exception: mungeParamType rewrites it to `(const int[3])^`
    (pointer-to-const array unless `mutable`) and classify + codegen implicit-deref it
    at each index (`a[i]`, no `^`), so it passes BY POINTER with no copy. Passing a
    bare ARRAY to a pointer param is no longer a special case — it is the general
    array->pointer decay (see `ptr` in the ASSIGNMENT RELATION): an array arg to an
    ITERATOR / element-reference param decays to `^arr[0]`, to a WHOLE-array-ref
    param passes `^arr` (autoRefPointee — the whole-ref via `^arr` is the convenience,
    EXACT rung 0); an array matching BOTH shapes picks the whole-ref over the element
    decay (cast rung 2) in argConvertCost — no longer ambiguous.
  * ARRAY from a tuple: `int a[3]=(1,2,3)`, `a=(4,5,6)`, multi-dim
    `int td[3][2]=((1,2),(3,4),(5,6))` (a NESTED tuple whose SHAPE — row × col —
    matches the standard-order dims). ELEMENT-AWARE: collectArrayElementNodes
    descends EXACTLY dims.size() levels and stops at the ELEMENT — so a scalar
    element flattens to leaves, but a tuple/array element stays an aggregate (this
    is how ARRAYS OF TUPLES `(int,int) a[3]` and TUPLE-OF-ARRAYS slots work; it
    replaced the old flatten-to-scalars + tupleMatchesArrayShape). A wrong nesting
    is "Array initializer shape does not match the dimensions of '<T>'"; each leaf
    widens into the element type. A SINGLE-ELEMENT array (flattened count 1 —
    `int[1]`, `int[1][1]`) takes a BARE SCALAR: the 1-tuple==scalar collapse leaves
    the lone element's initializer unwrapped, so checkValueAssign
    (isScalarIntoUnitArray) wraps it in dims-deep 1-tuples and routes it HERE. NOT a
    broadcast (`int[3]=5` stays rejected); a NON-scalar element (`(int,int) arr[1]`)
    is still un-spellable (todo). Also: array↔tuple VALUE copy both directions
    (`(int,int,int,int) t = a1` / `int a4[4] = t4`), incl. NESTED cross-form
    (`(int,int)[2] <-> (int[2],int[2])`) — lowered BY SLOT in desugar to per-leaf
    stores (see ASSIGNMENT RELATION); PARTIAL-index lvalues (sub-array assign
    `td[1]=(100,101)` + sub-array value read). LOWERING by position: a STATEMENT
    target (decl / assign / store) fills via emitArrayFromTuple (per-element store
    into the alloca); an RVALUE position (a `return (1,2,3)` for an int[3], or an
    operand like `fn() + (1,2,3)`) builds an `[N x T]` VALUE — emitExpr's kTupleExpr
    arm dispatches to emitArrayLiteralValue when the literal's type is an array (an
    array has no `.slots`, so the tuple-struct path would index empty). See
    [[project_v2_array_types]].
  * DESTRUCTURE — THE SOURCE MODEL (classify::desugarDestructure). Every form — COPY (`=`),
    MOVE (`<--`), SWAP (`<-->`) — lowers to PER-SLOT statements against the source, so each
    slot binds through the ordinary assignment path (dispatching a user op= / op<-- / op<-->).
    A destructure therefore reads its source ONCE PER SLOT, and the source's SHAPE decides how:
      - a tuple LITERAL is taken APART — element i binds to slot i directly, no temp. A
        DECLARING slot takes the element as its INIT (built in place); a LIVE slot is assigned
        from it. Elements keep their own nature: a LITERAL element flexes into the slot exactly
        as `int8 a = 1;` does (nothing is frozen at `int` first), and a CONSTRUCTION element
        bound to a live slot is materialized into a `_$delem` temp, since a live target cannot
        be assigned FROM a construction (no fresh slot to build into — see dispatchAssignInit).
      - an LVALUE source is INDEXED per slot — `src[i]`, cloned from the source EXPRESSION
        (cloneExpr), not re-minted from a name. So a NESTED slot recurses with `src[i]` as its
        sub-source and needs no machinery of its own: nesting works at any depth in ALL THREE
        forms, and mints no per-level temp. MOVE/SWAP require such a source (they null /
        exchange through the REAL storage); the predicate is isReReadableLvalue — isBareLvalue
        PLUS evaluation-count safety (an ident/field/deref/const-index chain), since `f()^` is
        an lvalue but re-runs f per slot.
      - anything else (a call, a chain) SPILLS to a `_$dsrc` temp: it must be evaluated exactly
        once. So must a LITERAL THAT READS A TARGET — per-slot stores run in order, so slot 0's
        store would be visible to slot 1's read, and `(sa, sb) = (sb, sa)` must SWAP. The alias
        guard (collectDestructureTargets / readsAny) is what keeps that true.
    Canon tuple/destructure.sl (semantics) + class/evaluate.sl blocks P/S4/V (object counts)
    and block Y (WHICH source got read, and HOW MANY TIMES: a nested rvalue source, a counted
    source evaluated exactly once, a spilling destructure per loop ITERATION, and a discard
    slot that drops its element's VALUE but not its EFFECTS).
  * THE SPILL FUNNEL (classify: `spillToTemp`). A SPILL materializes a source that must be
    evaluated exactly ONCE but is READ MORE THAN ONCE — indexed per slot, spread per field —
    into a temp local. Four sites hand-rolled the same three things (an Entry, a bare
    kVarDeclStmt, an ident reading it back); they now share one.
    THE DECISION to spill — is this source safe to re-read once per slot, or must it be
    evaluated once? — is likewise ONE helper: `spillIfNotReReadable` (the deep predicate
    `isReReadableOperand` -> `isReReadableLvalue`: a literal, or an access path with no side
    effect; anything else spills via spillToTemp and the caller places the decl). Every
    take-the-source-apart site funnels through it — `lowerAggregateConversion`, the class-field
    spread feeder (classifyStmt), and the slot-wise explode's `prepareOperand`. It replaced a
    SHALLOW per-site `isBareLvalue` gate that saw only the OUTERMOST node kind, so a side-
    effecting subscript or base (`arr[pick()]`, `get()^.f`) was cloned and re-run ONCE PER SLOT
    — a duplicated side effect, correct-valued but observable. The deep predicate recurses the
    access path (an index needs a const/ident subscript AND a re-readable base), so it spills
    exactly those. Canon tuple/combined.sl (the pick() block: subscript / base / move / explode /
    class-field-feeder positions, "pick" once per statement).
    THE TEMP'S LIFETIME IS THE CALLER'S ONE DECISION, and the funnel exists to make it one.
    A spill is a TEMPORARY: it dies at the SEMICOLON. Two placements do that:
      SEQ   — the temp is read by ONE expression (the statement's rhs). Park the decl ON THE
              NODE (`agg_conv_spill`, children = [decl, value]); desugar's liftSretCallExprs
              hoists it into the statement's kSeqExpr, whose teardown destroys it.
              (`_$cinit`: an aggregate conversion, and a class initialized from an rvalue
              aggregate — the source tuple spread across the fields.) The hoist must fire at
              EVERY consumer position, not just the decl / assign / return rhs: a STORE / MOVE
              source (`x <-- ((T) = arr[pick()])`) carries the same 2-child agg_conv_spill node,
              and codegen asserts on it (`kConvertExpr needs 1 operand`) if it is left inline.
              liftSretCallList's store/move arm scans for an agg_conv_spill child and hoists it
              (store/move sources are otherwise left in place); the move-into-live path was the
              last position to get this. Canon tuple/combined.sl (the `cmv` case).
              classify's kConvertExpr arm treats an agg_conv_spill node as ALREADY LOWERED
              (returns, like class_conversion): a node inferred twice (a decl-init's probe
              then its route, an overloaded call's args) never re-enters the 1-operand path.
      GROUP — the temp is read by SEVERAL SIBLING STATEMENTS. Put the decl and those
              statements in a BLOCK, and hoist any DECLARING slot OUT of it — a declared name
              has to outlive the block. (`_$dsrc`, `_$delem`: a destructure's per-slot stores.
              A nested destructure's declaring slots escape too, via the prelude.)
    Pushing the decl into the `prelude` is the third way and it is WRONG: a prelude statement
    is just another local of the ENCLOSING BLOCK, so the temp lives to the end of the SCOPE.
    Three sites did that — each having re-derived the lifetime by accident, which is what the
    duplication bought. Pinned by evaluate.sl block X.
  * A CLASS CAN ONLY BE COPIED INTO — it must EXIST first, so every binding is alloc, init,
    ctor, THEN the transfer. classify's `applyTransferSplit` peels a same-type class-bearing
    LVALUE out of a fresh decl's initializer and re-emits it as an assignment AFTER the decl,
    leaving the DEFAULT value in its place — the decl constructs a proper object, and the
    transfer copies into it. Otherwise the binding site FILLS the storage (which IS the copy)
    and only THEN runs the ctor hooks, so the constructor lands on top of the copied value.
    Applies PER SLOT of a tuple / array literal (a CONSTRUCTION slot still builds in place;
    only a copy is deferred), and to the whole value of any class-bearing target. It does NOT
    recurse into a class's FIELD tuple: a construction's args are field initializers and the
    ctor must SEE them, so that copy cannot be hoisted past it (readme-classes.txt / todo).
    The `= value` spelling reaches the fields by the OTHER peel — ValuePeel, which defaults them
    at the decl and assigns after the ctor — and the two share `placeAfterDecl`, so both produce
    the same order.
    A class CHAIN in a SLOT is peeled too (`(A,A) t = p + q`), and the reason is a limit of
    DESUGAR, not of the language: the tuple-literal distribution can hand a slot to a nested
    literal or a construction, but NOT to a chain — a chain's accumulator home is answered per
    STATEMENT, and a slot of a literal is not one. Unpeeled, the chain lifts to a temp, the
    tuple is formed from the temps, and the whole VALUE fills the storage, after which each
    slot's ctor runs ON TOP of the result (a writing ctor read back 99, not the sum). Peeled,
    the slot is constructed and the chain is assigned INTO it — an ordinary chain into a live
    target. At the ROOT a chain is NOT peeled: a decl whose whole rhs is a chain IS the
    accumulator (zero temps), which was always right.
    When the exploded rhs carries an agg_conv_spill SEQ (an operand that had to be evaluated
    once), the spill decls are LIFTED OUT and re-placed as a GROUP: the decl (now defaults)
    goes to the prelude, and the spill and the transfers share one BLOCK. Looking THROUGH the
    seq instead would leave the spill riding on the decl's rhs, so the temp would die at the
    DECL's semicolon — before the peeled transfers that read it.
    A chain slot always ASSIGNS into its constructed slot, even when the binding is a MOVE
    (a return's is): a move needs a source OBJECT to husk, and a chain has none — it IS the
    value. (Emitted as a kMoveStmt it reaches codegen unlowered and asserts.)
    THE RETURN SLOT IS STORAGE TOO, and it has the same rule — return_fn.sl's canon case 3
    spells the order out: `initialize ret^; ret^.ctor(); ret^ <-- a;`. Two halves, because an
    sret slot has no NAME for classify to address:
      - A tuple / array LITERAL with a transfer in a slot (`return (a, b);`) is BOUND TO A
        `_$ret` LOCAL (classify's return arm: `hasClassTransferSlot` -> `spillToTemp`), which
        gives the declarator funnel the target it needs — the peel above then orders each slot,
        and desugar's NRVO builds `_$ret` DIRECTLY in the caller's slot, so the name is free.
      - A whole-value LVALUE return (`return a;` from overlapping locals, `return p^;`) is
        ordered in CODEGEN: classify parks the class's DEFAULTS on the return node (children[1],
        via classZeroValue — codegen has no ClassInfo), and the sret arm FILLS them, runs the
        ctor, and only THEN emitInitFills the transfer. NRVO is the ELIDE of exactly that pair
        (canon case 2 — built in place, nothing to transfer), so an NRVO'd return emits neither.
        This is also the SAFETY NET for the first half: if NRVO declines `_$ret` (another
        returned-local is live there), the rewritten `return _$ret;` is an ordinary lvalue
        return and lands here — correct, one extra object.
    ONE SITE STILL HAS THE OLD WRONG ANSWER (todo.txt): that class FIELD. A GLOBAL also cannot
    be split (it has no statement list — `prelude` is null, hence the `is_global` guard — its
    initializer becomes a synth ctor instead), but it no longer needs to be: a global's
    initializer must be a CONSTANT (see the globals section), so a global class can only be
    built from a constant field list — BUILT IN PLACE, no copy to order wrongly.
  * A TUPLE OF CLASSES IS BUILT INTO THE STORAGE THAT OWNS IT — never materialized twice.
    Two halves. (1) DESUGAR: liftSretCallExprs, in an INTERCEPTED position (a decl / a return —
    storage the statement owns RAW), DISTRIBUTES a tuple literal instead of lifting its
    elements: a CONSTRUCTION element is unwrapped to its per-field tuple (the same unwrap
    liftSretCallList does for a root construction) and interception passes DOWN, so a nested
    literal of constructions never mints a temp. It does NOT pass to a live ASSIGN target — its
    slots are already objects, so they must be transferred INTO (op=), not built over. This
    generalizes past tuples: a construction as a class FIELD (`Holder h( B(3,4) )`) and inside
    a RETURNED tuple build in place for the same reason. (2) CODEGEN: emitInitFill distributes
    a class-bearing aggregate filled from a tuple literal SLOT BY SLOT (emitTupleFromTuple /
    emitArrayFromTuple's class arm) rather than building one whole value and storing it — which
    would BLIT past each element's op=. See readme-classes.txt, THE TRANSFER INVARIANT.
  * THE SLOT-WISE EXPLODE — A TUPLE DESUGARS TO THE OPERATION BY SLOT, ITERATIVELY AND
    RECURSIVELY (classify::explodeAggregateExpr / explodeAggregateAug). An ARRAY IS a
    homogeneous tuple, so this is every aggregate, and it is the ONLY aggregate machinery:
    `(a,b) + (c,d)` becomes the tuple literal `(a+c, b+d)`, and each element is then
    classified as an ORDINARY operation — class dispatch, literal flex, widen, the chain
    machinery — so NOTHING aggregate-specific survives past classify. A nested aggregate
    slot re-enters the rewrite when its own element is classified, so recursion is free.
    The result lands through the tuple-literal distribution the declarator funnel already
    has: element i is built into slot i of the storage that owns it.
    AN ARRAY STAYS AN ARRAY. The slots are carried in a kTupleExpr, which infers to a TUPLE
    type — so exploding an array RETYPED it, and every site downstream then saw a CROSS-FORM
    copy (array <- tuple) and lowered it by spilling the source to a temp and copying leaf by
    leaf (desugar's lowerAggCopyStmt). For a class-bearing array that temp cost a ctor and a
    dtor PER SLOT, copied in and immediately overwritten by the very operation that built it.
    The explode now re-forms its result as the ARRAY of the slot type (read off the SLOTS —
    widening may have changed the element type — with a nested array's dims folded back in).
    Covers `tuple op tuple`, `array op array`, mixed `array op tuple` (a mixed result is a
    TUPLE — the heterogeneous-capable shape), a scalar BROADCAST into any aggregate
    (`array + 1`, `100 - arr`, `tuple += 1`), SHIFT (an aggregate lhs shifts per slot; a
    scalar count broadcasts), the AUG-ASSIGN (which explodes into per-slot STATEMENTS, not
    one expression — the operator the author wrote is the COMPOUND one, so a class slot must
    reach its own `op+=`), and UNARY `+ - ~`. COMPARISON is still rejected on an aggregate
    (`(a,b) == (c,d)` is an open semantic question: a tuple of bools, or one all-slots-equal
    bool?), and so is `!`, for the same reason.
    THE ONE SHAPE RULE lives here: every aggregate operand must have the same slot count (a
    scalar broadcasts). Everything else — leaf types, narrowing, bitwise-on-a-float, a
    non-integer shift count — is asked of each SLOT by the ordinary arms, because a slot IS
    an ordinary operation. A nested shape mismatch needs no rule of its own: the nested pair
    explodes in its turn and asks the same question there.
    A CLASS LHS IS NOT BROADCAST (2026-10-20). Class dispatch is LHS-only, so a class LHS that
    stampClassBinary did not take has no per-slot meaning: `key_ + " - "` (a string literal is
    a `const char[N]`) is rejected "Operator '+' is not defined on class 'C'." at the head of
    the aggregate branch, before the explode. A class RHS IS a scalar broadcast operand
    (`pair + Acc(10)`, evaluate.sl Z4/Z9). Before this the explode rewrote the class operand
    into a spill and a class decl-init's second inference of it asserted. Pinned
    class/operator.sl (NoPlus).
    EVALUATED ONCE: an operand is read by every slot, so it goes through THE SPILL FUNNEL
    unless it is safe to re-read — the same trichotomy the destructure's source model uses (a
    tuple LITERAL is taken apart, a re-readable lvalue is indexed, anything else spills; a
    scalar broadcasts by cloning, or spills if it cannot).
    WHY IT IS HERE AND NOT IN CODEGEN — the reason aggregates kept breaking. A class
    operation needs an ADDRESS (a `^self` receiver, an sret destination). The old walkers
    (codegen::emitAggregateArith / emitAggregateShift, both DELETED) worked in the VALUE
    domain — extractvalue / insertvalue on SSA registers — where a slot has no address, so
    they could only ever emit a numeric instruction. And they did: a class-bearing aggregate
    emitted `add { i32 } %a, %b` — invalid IR, exit 0 (widen::commonType SUCCEEDS for two
    identical class types, so nothing caught it) — while the unary arm had no aggregate
    walker at all, so even `-(1, 2)` emitted `sub { i32, i32 } 0, %t`. Codegen now ASSERTS
    that an aggregate operand never reaches emitBinary. Canon tuple/anon.sl + array.sl +
    combined.sl (numeric), class/evaluate.sl block Z (classes).
    INC/DEC on an aggregate (`++array` / `--tuple`) also
    works — codegen's kBumpExpr walks the leaves and applies the SAME per-leaf bump
    (numeric ±1, iterator one element) it uses for a scalar, so it steps every leaf
    recursively in every PPID position (statement/expression, pre/post, complex
    lvalue, sub-phrase); classify accepts an aggregate whose leaves are each inc/dec-
    able (isIncDecable). Not the arith path — the bump IS the existing inc-dec, just
    leaf-walked.
  * ARRAY TYPES (`int[N]`): parseType parses sized dims, so array types compose —
    tuple slots `(int[3],int[4])`, alias RHS, params, returns `int[3] f()`. Every type
    site funnels through parseDeclarator(NamePolicy) — the UNIFIED declarator (see
    plan-declarator.txt): Required (var-decl / param / for-var, name-anchored
    `int x[3]`), Forbidden (return / alias-RHS / cast / conversion / sizeof / enum
    underlying), ListSlot (a tuple-TYPE slot — anonymous; a named slot is "too many
    names"), BindSlot (a destructure slot). AN EMPTY SLOT SPLITS ON DECLARE-vs-SUPPLY:
    a list that SUPPLIES values may omit one (`Class c(,2,3)` takes the field default;
    `(x,,z) = t` discards a tuple position), a list that DECLARES names may not —
    there is no name to omit. So parseParamList (fields / parameters / a `global (…)`
    group) and parseDestructureSlots are separate loops with opposite answers, and a
    TRAILING comma is the sharpest case: meaningful in the destructure loop (`(x,)` is
    two slots), an error in parseParamList. It is also the only empty-slot position
    parseParamList had to be taught — leading and interior ones already fail on the
    Required name policy, while a trailing one slipped past because that loop's only
    emptiness test is its top condition, which cannot distinguish an empty list from
    one with another item coming. reject_top_dim (set from the policy:
    Required / BindSlot, which bind a name) rejects a TOP-LEVEL sized dim — the size
    goes on the NAME; a dim nested in a `^` (`int[3]^`) or hidden behind an alias is
    always allowed. parseType is now internal (called only by parseDeclarator + its
    own const recursion); parseBracketGroup is the shared one-bracket dim primitive.
    A dim may be a const EXPRESSION in ANY type position: parseDeclarator always
    supplies a `dim_sink` into which a non-literal dim spells a provisional `[1]` and
    pushes its expr. constfold's
    bakeDimsWalk then folds + bakes them PRE-ORDER over the whole TypeRef tree
    (descends tuple slots + array elements, through ptr/iter/alias by handle-rebuild)
    — name dims outer, type-position dims inner. ALIAS targets refresh: resolve
    expands an alias use eagerly with the provisional `[1]`, so bakeNodeDims records
    an AliasRefresh when an alias target bakes and re-points every use (node types at
    walk-entry, entry types on bake) within the fixpoint, so a sizeof of an alias use
    folds against the real size (resolve keeps the kAlias wrapper on sizeof(Alias) so
    the refresh can reach it). WHERE A DIM'S NAMES RESOLVE: a function signature
    (resolveSignatureConstExprs), a local / function-internal global (resolveStmt), an
    alias target (run's Pass 1b-alias-dims), a CLASS FIELD (resolveScopeBodies, beside
    the field defaults, class frame open — so `b_[kN]` may name a file-scope, namespace
    or the class's own const), a file-scope GLOBAL (run's Pass 1b) and a namespace /
    class member global (resolveScopeBodies' member loop) (fields + globals 2026-12-15).
    THE CLASS LAYOUT FOLLOWS: resolve built each field's kSlid slot from the provisional
    type, so after the fixpoint constfold's refreshClassLayouts copies every BAKED field
    node's type (g_baked_nodes — only a baked one; a usurper's base node legitimately
    differs from its slot) and every alias-refreshed slot into ClassInfo::field_types and
    re-interns the kSlid by name+def_id (the classifyClassSignature mechanism), so an
    embedding class sees the real size too. Nothing reads a class size before it:
    sizeof(Class) is a codegen GEP expression, never a constfold literal. INDEXING is a per-segment walk in emitElementAddr:
    dispatch on the CURRENT type each step (array dim -> GEP; tuple slot -> struct
    GEP), composing alias-element nested arrays + array->tuple->array chains; the old
    codegen rank check (a buggy duplicate of classify's per-level over-index) was
    deleted.
  * FOR-TUPLE `for (v : tuple)` over a HOMOGENEOUS tuple: resolve understands it
    (understandForTuple, retagging the kForEnumStmt carrier to kForTupleStmt) and
    desugar lowers it (lowerForTuple) to a kForLongStmt walking an iterator
    `_$iter = <T[]><void^>base` (the void^ bridge — so a `ref^` deref iterable
    dodges addr-of-through-deref); a VARIABLE iterates in place (no copy, mutable
    by-ref writes back), a LITERAL or rvalue call spills to a `_$ftmp`. A
    non-primitive element forces by-ref; a by-ref var's pointee must match the
    element type. The loop var may be EXPLICITLY tuple-typed (`for ((int,int)^ e :
    pairs)`) — parseForVarHead accepts a `(`-led tuple type via looksLikeTupleTypeDecl
    (same as a param), which is how a const-dim rides a for-var type (a tuple slot).
  * #x desugars (grammar parseUnary) to the 5-tuple `(##file, ##line, ##type(x),
    ##name(x), ^x)`; x must be an lvalue. Passing an rvalue tuple to a reference
    param (`dump(#x)`) materializes it in a temp — emitCall brackets such a call
    in @llvm.stacksave/stackrestore so a materializing call in a loop doesn't leak.


THE LOOP VARIABLE of a short for (range / enum / array / tuple; for-class is in
readme-classes.txt)

  * a TYPED head is a fresh local. A TYPELESS one reuses a visible local, global or field
    (resolve forVarReuseId), else declares; any other name rejects as an assignment would
    (registerDeclarator, or rejectForVarName where the head never reaches it).
  * A FIELD has no entry, so the loop-var node becomes a kStoreStmt whose [0] is the
    `self.field` target. Range / enum: [self.field, start], made by the ordinary
    assignment path. Array / tuple: [self.field] ALONE, made by bindForVar — desugar
    supplies the element as the rhs. The lowerings copy that target wherever a local
    would be named, and take the variable's type from its inferred_type.
  * classify judges the variable by its own type (forVarType). rejectForVar: a class,
    tuple or array is never a loop variable; for a range this runs BEFORE the start
    store, which would otherwise dispatch a class op= and rewrite the node.
    checkForBinding (array / tuple): by reference iff the variable's type is a reference
    to the element, else by value under the implicit-conversion rules. desugar repeats
    the by-reference test on the same type, so the two must stay in step.
  * a tuple LITERAL's slots flex to a reused variable's type, as to a declared one.


CLASSES — moved to the companion file readme-classes.txt

  The class cluster (CLASSES + CTOR/DTOR; CLASSES: NEW / DELETE / SIZEOF + .~();
  CLASSES: AS A NAMESPACE + LOCAL; NAMESPACE ↔ CLASS; SINGLE INHERITANCE; RE-OPENING
  CLASSES + THE EXTERNAL FORM) now lives in readme-classes.txt. See it for the METHODS,
  CONSTRUCTION, hoisted/local-class, inheritance, and re-open notes.


GLOBALS (single-TU; the guiding principle: globals FALL OUT of the scope machinery)

  A global variable is a `kGlobalVar` entry registered in WHATEVER FRAME it is declared
  in — file, namespace, class, or function body. Bare access, `::` (the unnamed global
  root), and `Enclosing:member` all fall out of ordinary frame-chain name resolution;
  no per-scope code. Storage is an `internal @`-symbol (a `ptr`), so a global slots into
  the SymTab uniformly beside a `%`-alloca local — after emitFunction seeds the globals,
  every access site (read / lvalue / index-base / assign / address-of `^g` /
  for-iteration `for (v : g)`) treats them identically. Because a global IS a storage-backed variable, resolve's `^` addressability
  gate accepts kGlobalVar alongside kLocalVar (the only two storage kinds). All three
  address helpers must fire the lazy-init touch gate — emitLvalueAddr (bare var / deref),
  emitElementAddr (index / field), AND kAddrOfExpr; the last needed emitTouch ADDED to its
  bare-ident branch (2026-07-08), else `^` of a lazy global — INCLUDING a method receiver
  `^Global:g` (a `c.m()` call passes `^c`) — skipped construction, so the method's
  mutations were wiped when the first read later fired the ctor. So `^g` / `^garr[i]` /
  passing `^g` to a `T^` param / a method call on a global object all construct the global
  first, then hand out `@g`.

  SPELLINGS (all desugar to the same two shapes — a plain global or a named group):
    * SHORT / BARE — `global [Type] name = init;`, or at namespace/file scope the
      keyword is OPTIONAL (`int x = 0;` IS a global). Typed or inferred, and for a
      NON-scalar type too — an array (`a[N]`) or a tuple (`(int,bool) t`), not only a
      scalar. (The keyword-optional path routes through grammar's file-scope
      var-vs-function lookahead `looksLikeBareVarDecl`, which recognizes the full type
      grammar via the shared `skipTypeSuffixes` — a `(`-led tuple type, a type-first
      suffix run, and a postfix `name[N]` dims run — keeping the trailing `=`/`;` as the
      decl-vs-function discriminator.)
    * NAMED GROUP — `global name(decls){body}` is a NAMESPACE (`kNamespaceDecl`,
      is_global); members are `name:member`. Because namespaces nest in every scope
      (incl. functions), a named group works everywhere with no special casing.
    * ANONYMOUS GROUP — `global (decls){body}`: members promote into the ENCLOSING
      scope (bare / `::` / `Enclosing:member`), not under a group name. This is the ONE
      thing the resolver can't express natively, so resolve's `explodeAnonGlobalGroups`
      (the only globals-specific transform) dissolves it BEFORE registration: members
      splice in as bare siblings; a LAZY anon group's ctor/dtor move into a generated
      plain namespace `$glazy<id>` whose bodies resolve the members bare up the frame
      chain. After it, everything downstream sees only plain globals / named groups.

  A GLOBAL'S INITIALIZER IS DATA, AND DATA IS CONSTANT (classify's `isConstantInit`, asked
  at the TOP of the kVarDeclStmt arm, of EVERY global, whatever its type and whatever scope
  it is declared in — file / namespace / class / function-internal / group member). A
  literal, `nullptr`, a function's address `^fn` (a link-time constant), or a tuple
  literal of those. constfold has already run, so folded
  arithmetic, a substituted const and an enum member ARE literals by now.
    * NOT a CONSTRUCTION EXPRESSION: `global Widget w = Widget(5);` is an error, though the
      identical LOCAL is fine. Its arguments are constant, but a construction is exactly the
      thing that RUNS CODE. A class global takes its fields as DATA — `global Widget w(5);`
      (the declarator form: `(5)` is the FIELD LIST), or the same fill spelled `= 5` /
      `= (7, 9)`. That holds at any depth: a construction as a field's value or as an
      aggregate element is rejected too; the field-list spelling (`= ((5,7), 2)`,
      `= ((1,2),(3,4))`) is the one that builds them.
    * NOT a read of another variable (`= other_global`, `= ^g`) and NOT a call (`= f()`,
      `Widget w(f())`).
    * The class's field DEFAULTS obey the SAME rule (classifyScope's per-field check,
      the same isConstantInit predicate — canon test/class/field.sl): a default is data
      read at every defaulting fill, so a construction (any arity, zero-arg included)
      or call default is rejected at the class definition. Only the CTOR BODY is code
      and may do whatever it likes (allocate, call, touch other globals — canon does
      all three). That is what the lazy gate is for, and it is where a global built
      FROM another global belongs: `global (Widget c) { _() { c = w_; } ~() {} }`.
    * This is POLICY, not soundness — the first-touch gate orders cross-global reads
      correctly (a global's ctor touching another fires that one's gate first). It is
      rejected because an initializer that quietly reads another global looks like data and
      behaves like code. Say it in a ctor instead.
    * It also makes the class-copy-into-a-global ordering bug UNREACHABLE: a global class
      can only come from a constant field list, which BUILDS IN PLACE, so no copy exists to
      order wrongly (see "A CLASS CAN ONLY BE COPIED INTO" — the LOCAL's fix does not reach
      a global, whose initializer is lowered into a synth ctor rather than statements).
    Canon test/assign/global.sl (its positives AND the eleven `is not a constant expression`
    negatives).

  STATIC vs LAZY — the routing keys on the DECLARED TYPE, never on the shape of the
  initializer. (constfold's `tryCaptureConst` used to ask the latter: it is the CONST
  capture, reused for a global's static init, so ANY global whose rhs folded to a literal
  was dragged onto the static path and range-checked against its declared type — and
  `global Widget w = 5;` reported "Constant 'w' value '5' does not fit declared type
  'Widget'". 5 was never meant to fit a Widget; it is the Widget's first FIELD. It now bails
  for an array / tuple / class global, matching what `needsSynth` says below.)
    * A scalar with a foldable constant init is STATICALLY allocated (`@sym = internal
      global <ty> <const>`); constfold captures the literal. A global is static iff it
      carries NO touch gate (`touch_symbol` empty — the sole codegen discriminator for
      emitting a folded constant init vs zero-init storage).
    * A COMPOUND global (array / tuple / class, or any aggregate containing a class) is
      LAZY (the all-compound-lazy policy): zero-init storage + codegen SYNTHESIZES a
      ctor (fills the array/tuple init or the class construction-args + field-defaults,
      then fires the ctors on first touch) and, for a class-containing type, a dtor.
      classify runs a scope-level global through the SAME construction funnel as a local
      (classifyClassInit / classZeroValue), which types the aggregate init and builds
      the class field-default tuple.
    * A GROUP is the lazy unit — its compound MEMBERS are constructed as one on first
      touch of ANY member. desugar's `finalizeGroup` builds a GlobalGroup carrying the
      members in declaration order (`member_ids`) plus the user `_()`/`~()` symbols
      (`user_ctor_symbol` / `user_dtor_symbol`); codegen's synthesized group ctor thunk
      constructs each member in order THEN calls the user ctor, and the dtor thunk calls
      the user dtor THEN destructs members in reverse. A lone compound global is the
      degenerate one-member group (`synth_global_id`), built through the SAME per-global
      helper (`emitGlobalConstruct` / `emitGlobalDestruct`). `needsSynth` decides which
      members are gated: a foldable scalar stays static, a class/aggregate rides the gate
      — but a group WITH a user hook forces EVERY member onto the gate (so any access
      fires the ctor). A hook-less group still forms one shared gate around its compound
      members; a hook-less ANON group gets a shared group id in `explodeAnonGlobalGroups`
      so its members group too. A hook-bearing group MUST declare a member (grammar
      rejects a memberless one — nothing would trigger its gate).
    * FIRST-TOUCH gate + LIFO teardown: each lazy group has a sentinel bool + a touch
      thunk (checks/sets the sentinel, REGISTERS the group dtor thunk BEFORE running the
      ctor, so registration order == ctor-invocation order — each group registers exactly
      ONE dtor thunk). Access sites call the touch thunk; a never-touched group is neither
      built nor destroyed. The registry is a `linkonce_odr` singly-linked list — one head
      pointer + walker (`__$global_dtor_head` / `__$global_dtor_all`) every TU emits
      identically (the linker keeps one), plus a static per-group `{ next, fn }` node
      PREPENDED at touch. Size-independent, so it composes across TUs (v1's design; it
      replaced a per-TU fixed `[K x ptr]` array that could neither size nor compose).
    * A RUNTIME-SIZED GLOBAL LIVES ON THE HEAP (landed 2026-09-16). A global whose type
      has no static size in this TU — an imported opaque class, a computed-layout class,
      a tuple/array embedding one (widen::sizeIsDynamic) — cannot be static storage:
      an LLVM global needs a concrete type and a `.bss` reservation a literal size, and
      the size is a run-time value (the completer's exported word). So its `@`-symbol is a POINTER SLOT
      (`global ptr null`; `external global ptr` in an importer), and the lazy machinery
      above does the rest: the group's synthesized ctor thunk ALLOCATES (slids:memory:alloc) the size value
      (emitSizeValue — what a single `new` allocates), stores the pointer in the slot,
      and constructs THERE through the same emitConstructAt every global uses
      (emitGlobalConstruct); the dtor thunk destroys through the pointer, FREES, and
      nulls the slot (emitGlobalDestruct) — i.e. `global String s;` behaves exactly as
      `global (String $s^) { _() { $s = new String; } ~() { delete $s; } }` with every
      use of `s` read as `$s^`. Every access loads the slot AFTER the touch that fills
      it: codegen's ONE variable-address funnel `emitVarAddr(VarInfo)` (touch, then the
      symbol / alloca, or for VarInfo.indirect the loaded pointer) serves the bare read,
      the lvalue path, address-of, the index base and the assign target — a site cannot
      touch without deriving the right address. A mixed group keeps its static members
      static; only the runtime-sized member moves, in member order, so the user `_()`
      sees it built and the user `~()` runs while it lives. Never touched, never
      allocated. THE SHAPE IS UNIVERSAL: it keys on sizeIsDynamic, never on this TU's
      view of the layout (dynamicStorage), because a header global is ONE symbol every
      object file links — so the completer's own opaque global takes the slot too
      (canon library.sl's `hrope`). Cost: one pointer load per access after the touch
      call that already happens. Canon test/import consumer.sl g_rope / g_ropes /
      g_sack / g_tag / gmix + the header `hrope`.

  THE `global;` SCOPE STATEMENT — a real scope-registered lifetime (a `DtorScope`
  entry): at its scope's exit the `__$global_dtor_all` registry walker runs. Auto-
  inserted at the top of `main` when omitted; may be placed explicitly (incl. a nested
  block to scope teardown earlier); `main`-only. resolve's region check flags a global
  accessed OUTSIDE the open scope and a SECOND `global;`.

  FUNCTION / METHOD-INTERNAL — a block-scope global is a SCOPED STATIC: `kGlobalVar` in
  the body frame, so it persists across calls, is reached bare inside, and is invisible
  outside (a function is not a namespace). Two bodies' same-named internals are distinct.

  CROSS-TU (LANDED): a global declared in a `.slh` header is an EXTERNAL symbol visible
  to all linked files; a `.sl` global stays `internal`. Declaration site decides linkage,
  the same rule classes/functions follow — EXCEPT any one `.sl` may DEFINE it (a global is
  authored data, like a declared member, not synthesized), and the header decl + the
  definition MERGE (resolve's tryMergeGlobalDecl, both the file-scope and group-member
  registration sites). The symbol is STABLE (`__g_<scope>_<name>`, no per-TU entry id) so
  every TU mints it identically; codegen emits `global` in the definer, `external global`
  in an importer, `internal` for a `.sl`-local. A header-declared GROUP shares one external
  touch thunk (stable name); its sentinel/ctor/dtor/node stay internal to the definer, and
  an importer emits only a `declare` for the touch thunk + calls it. Two facts must agree
  across TUs even when the definer holds them: a group's `has_hook` (gates every member,
  so an importer's access fires the shared init) and that a cross-TU AGGREGATE is ALWAYS
  lazy (the importer can't see the definer's init). A group RE-OPENED across a header + its
  sibling merges into ONE GlobalGroup (keyed by entry id in desugar's `named` map), or two
  hooked openings emit the same symbols twice. A header initializer is a cross-check: a
  definition giving a DIFFERENT value is an error (desugar `sameInitConst`). Canon
  test/import. STILL DEFERRED: a never-defined header global is a link error, not a compile
  one (as with functions). Cross-TU CLASS model precedent: readme-classes.txt.


TEMPLATES — FUNCTIONS + ALIASES + METHODS + CLASSES, single-TU AND cross-TU
(the guiding principle: an instance / expansion is ORDINARY output, and a
template is a BOOKMARK into the machinery that would have made it; cross-TU,
each flavor is compiled ONCE per project, by the template's own source TU)

  A template (`T add<T>(T a, T b) { ... }`) registers as an ordinary kFunction entry
  (Entry.is_template) in whatever frame declares it — file, namespace, or block — so
  scoping, shadowing, and duplicate detection are the normal ones. ARITY-ONLY
  OVERLOADING: same-scope same-name TEMPLATES coexist iff their arity ranges —
  [required, total] user params, `_$recv` excluded (templateArityRange) — are
  DISJOINT; the call's ARGUMENT COUNT then selects (retargetTemplateByArity at
  resolveCallTarget for free/namespace/block calls; the tcands filter in
  classify's method funnel; the --instantiate demand loop instantiates EVERY
  fitting sibling, since a demand spelling carries no arity — an uncalled
  arity emits as unused external code, bloat not breakage — EXCEPT that a
  SPECIALIZED family selects like a call (2026-10-19): a constrained arm
  mints only if constraintAdmits the demanded T, the catch-all only if no
  arity-overlapping constrained arm admits it, else "No specialization of
  'X' matches instantiation demand". A demand's type args are RESOLVED at
  resolve (InstDemand.args — a `Vector<int>` spelling becomes the instance
  type, the same key a call inside the source binds; the bare spelling
  minted a DUPLICATE instance) and canonicalized by canonicalBinding, the
  one rule an explicit call list uses — buried const KEPT, so a demand for
  `quicksort<(const int)[3]>` is checked against the const wall). Overlapping
  ranges (including via DEFAULTS — [1,2] collides with [1,1]) stay compile
  errors: TEMPLATE siblings overload by ARITY only, never by type ranking.
  A same-name PLAIN function COEXISTS — PLAIN BEATS TEMPLATE: the plain
  overload set is probed first (silently when a template fallback exists; a
  plain wins whenever it MATCHES, widening included), the template binds
  what no plain takes, and an EXPLICIT type-list forces the template
  (resolveCallTarget retargets even off a plain stamp). Precedence: direct
  plain > direct template > coerced plain. The probe sites: classifyCall
  (free / namespace / block), inferMethodCall (methods AND the comparison /
  index / unary operator families it serves), the binary CHAIN
  (stampClassBinary's lazy fallbacks), and dispatchAssignInit (the
  compound-assign leg) — the last three via instantiateOperatorTemplate,
  which binds a template operator's pattern over the operands and hands
  back the instance id. The cross-TU decl/def merge picks the
  matching header declaration AMONG the siblings. Uniform across every
  template kind, declaration site, and class flavor.
  SPECIALIZATION + TYPE SETS (canon special.sl, 2026-08-18). A TYPE SET
  (`alias Name = <type-list>;`) registers a kTypeSet entry — a specialization
  constraint, NOT a type (a type position reports "is a type set, not a
  type"). Terms separate on `|`: a type spelling (`int`, `int^`, `(int,int)`,
  `Box<int>`), a bare identifier (a set or a type name — resolve decides), or
  a pattern — `^` any reference, `[]` any iterator, `[N]` / `[N][M]`
  DEPTH-EXACT fixed arrays (a 2-D array never matches `[N]`), `()` / `(N)`
  any unnamed tuple (slids has no 1-tuples, so a lone identifier in parens is
  always an arity wildcard). `|!term` REMOVES: membership walks the terms
  LEFT TO RIGHT (typeInSet — removing an absent member is a no-op) and a
  leading `!` complements the final answer. The kTypeSet entry lands in the
  file-scope alias pre-pass but its TERMS resolve in the alias-validate pass
  (a term may name a class, which registers between); a body-scope set
  resolves immediately (registerTypeSet / resolveTypeSetTerms). The resolved
  form (Tree::typesets) keeps referenced sets BY ENTRY ID and evaluates
  recursively; concrete members canonicalize exactly like T bindings —
  aliases shed, OUTER const peeled, buried const kept (canonSetType).
  A SPECIALIZED template (`countof<T=...>`, Node::spec) constrains its ONE
  type parameter: a set name — or a concrete TYPE, by bare name or by FULL
  SPELLING (`T=int`, `T=int^`, `T=(int,int)`, `T=int[]`, `T=Box<int>` —
  SpecConstraint.type_spelling; a bare identifier resolves set-first) — a
  one-type set, i.e. full specialization; resolved at snapshotTemplate,
  where statement order makes the sets above the template live; an INLINE
  set (`T=<int|float>` /
  `T=!<...>` — the full term grammar, anonymous: terms resolve at the same
  snapshot point into TemplateInfo.spec_inline, no entry minted; patterns
  inside are WILDCARDS — an inline set binds nothing; the `...>>` tail
  splits via splitRShift exactly like a nested type-arg group's), or a
  pattern with BINDERS (`A[N]`, `[N]`, `[N][M]`, `()`, `(N)`). Binders bind at instantiation from
  the matched T: the element type as a transparent alias, each dimension —
  and a tuple's arity — as an intptr CONST entry (pre-captured literal_text,
  so constfold substitutes it into dims and body like any named constant). A
  param spelled through the binders (`(A arg[N])`) IS the constrained T: its
  PATTERN is the bare-T marker and instantiation substitutes the bound type
  into the clone's param directly (no per-instance dim bake). Same-arity
  SIBLINGS coexist when EITHER carries `T=` (the registration overlap check
  clashes only two UNCONSTRAINED siblings — at most one CATCH-ALL per
  range); the cross-TU decl/def merge additionally requires specMatches so
  a constrained definition never completes an unconstrained (or different)
  header declaration. Selection is PER ARM at classifyTemplateCall: each
  constrained arity-fitting arm (specializationArms) deduces T against ITS
  OWN patterns with a scratch sink (arms may differ in parameter shape),
  membership (constraintAdmits) filters the successful binds, and exactly
  one must survive. None falls back to the family's unconstrained catch-all
  (catchAllSibling), bound against its own patterns with the real sink —
  full pattern language there, canon: specialized matches first. Several =
  "Ambiguous specialization" — a catch-all NEVER rescues an ambiguity, and
  an exact-type arm gets NO priority over a set containing it (the canon
  error<T=Integers>/error<T=int> example). With no catch-all: a bound-but-
  unadmitted T reports "No specialization"; nothing deducing at all re-runs
  the first arm's bind on the real sink so the pattern-mismatch /
  conflicting-bindings diagnostic surfaces. An EXPLICIT type-list binds
  once (all arms are single-T) and selects by the same membership. An UNUSED
  element-type binder errors at registration — a typo'd type name must not
  become a silent wildcard; size binders are required by the pattern's
  spelling and may go unused. Free functions only: a method template's `T=`
  is rejected (out-of-line at registration; the inline spelling never parses
  as a member). CLASS templates take constraints too — on EVERY parameter,
  binders excluded: CLASS-TEMPLATE ARMS below.
  TEMPLATE OPERATORS (canon operator_tmpl.sl) are template methods named
  `op<sym>` — the machinery rides whole. Grammar: the template-list parses
  after the MAX-MUNCHED symbol (the `<`-family needs whitespace — `op< <T>`;
  `op<<T>` is the shift symbol). Dispatch is INFERENCE-ONLY (an operator use
  has no type-list position); a T in no parameter is unusable. Type-
  dependent operator restrictions validate per INSTANCE
  (instantiateAndClassify). EXCLUDED: template op= / op<-- / op<--> —
  rejected at registration; the value-init probe and the transfer
  invariant's canonical operators take concrete types.
  Its BODY stays in pristine parse state
  — every stage skips a kFunctionDef with non-empty type_params (constfold's walk,
  classify's walks, desugar's copyNode/flattenScope/collectGlobals, resolve's munge) —
  until a call binds the type-list. An uninstantiated body is therefore UNCHECKED
  beyond parse (pinned by function.sl's nonsense template; todo).

  REGISTRATION (resolve) builds the entry's PATTERN signature: copies of the declared
  types resolved in a pushed frame where each type parameter aliases a marker leaf — a
  kSlid with def_id == widen::kTmplParamDefId (structKey has a "#tp" arm so the marker
  never collides with a real same-named class; resolveTypeRef treats it as terminal).
  The NODE's own types stay pristine for cloning. File/block templates resolve
  patterns at registration; a namespace member defers to the TYPES phase (forward
  refs), like every member signature. Because resolve's scope state is TRANSIENT,
  each template SNAPSHOTS it (frames, live entries, open namespaces, definite-
  assignment) at the point its body WOULD have resolved — same forward-ref visibility
  a real body gets — into tree.templates[entry] (TemplateInfo: def node, host list,
  nested flag, snapshot, instance memo). snapshotTemplate also name-scans the body
  and marks matching live host locals READ: a local used only inside a block
  template's body would otherwise trip the unused sweep, which runs before any
  instantiation exists.

  INSTANTIATION is demand-driven at classifyCall: a call whose resolved callee is a
  template diverts to classifyTemplateCall. Binding: an explicit type-list (resolved
  + arity-checked at resolve) or unification. Both canonicalize through
  widen::deepAliasStrip (canon 2026-08-18): aliases shed at every depth (add<Integer>
  IS add<int>) but BURIED const KEPT — a `(const int)^` argument or type-arg binds
  T = `(const int)^`, so the munged param flows back out through T (the
  `same<(const int)^>` legality). OUTER const still sheds (a value binding is a
  mutable copy — `same(ci)` binds T = int), and an explicit type-arg's LEADING const
  applies the recursive promise first (`const int^` == `(const int)^` as a binding).
  The old removeConst∘deepStrip pair erased const at depth and made every const-
  pointer binding a const drop at the identity's return. Unification's ONE job is
  finding T: a marker leaf binds its argument's type EXACTLY (conflicts error —
  widening never reconciles, and `int^` vs `(const int)^` CONFLICT; a
  BY-VALUE T meeting an array argument binds the ARRAY TYPE ITSELF — canon
  special.sl 2026-08-18, superseding the earlier decayed-iterator
  binding: arrays ride the class/tuple rung of the convention of convenience,
  the instance's param munges to a pointer-to-(const)-array and the call
  passes the whole-array reference; an iterator binding is still reachable
  with an explicit type-list), the NOT-template
  parts of a pattern impose no constraint (the
  instantiated call validates them through the normal machinery), and the shape
  conversions a normal call performs — array decay into a `T[]`/`T^` pattern, an
  element-address ITERATOR into a `T^` pattern (`^arr[i]` IS an iterator; the
  implicit iterator->reference reinterpretation reaches T through the pointee —
  FIXED 2026-09-17: before, the materialization aligner below it bound T to the
  iterator itself, so `dump(#arr[i])` instantiated `dump<int[]>` and the body's
  `tuple^[4]^` was still a pointer), rvalue materialization into a `(...)^`
  pattern — apply only to REACH the T positions (so `dump(#answer)` infers
  through a tuple-ref parameter). resolve::
  instantiateTemplate then memoizes by bound-type vector (memo inserted BEFORE the
  body resolves, so same-binding recursion lands on the instance being built), saves
  the caller's transient state, installs the snapshot, aliases each parameter to its
  bound type in a pushed frame, clones the pristine def, and runs the clone through
  the normal machinery: entry registration, resolveFunctionBody (nested= the
  template's flag, so block instances compute captures), mungeParamTypes; classify
  then runs constfold::runOn + classifyFunctionSignature + classifyFunctionBody on
  it. Two load-bearing invariants: the instance entry is NEVER name-live
  (live_entry_ids.pop right after addEntry — a recursive call must resolve the
  TEMPLATE and re-unify, or a re-binding recursion like `deeper(^p)` pins T to the
  outer binding), and the instance node SPLICES right AFTER its template's def node,
  at END of classify's walk (pending_tmpl_instances — mid-walk invalidates the
  walker's iterators; list-END would put a statement after `return` and break
  trailing-return analysis). A runaway re-binding chain is stopped by
  tmpl_instantiation_depth (cap 64).

  After the call retargets resolved_entry_id at the instance, it rides classifyCall's
  ordinary single-candidate path — defaults, widening, the coercion retry, nested-fn
  captures all come from existing code (candidate gathering excludes is_template
  entries and instances, which share the template's name). Downstream stages see
  nothing new: a file/namespace instance mangles the Itanium `I..E` type-args into
  symbolFor's existing scheme (`_Z3addIiE...`) — through mangleTmplArg, which is
  mangleType EXCEPT const-preserving (Itanium `K`) down pointer/iterator chains:
  parameter encodings strip const (overload-transparent), but two instances may
  differ only by a binding's buried const (`deref1<int^>` vs `deref1<(const int)^>`,
  canon 2026-08-18) and their symbols must stay distinct (tuple leaves already carry
  slot consts in their vendor spelling). A block instance keeps the nested
  `name.<entry-id>` symbol. Inside an instance the parameter is a transparent
  kAlias (T -> the bound type): structural queries see through it, ##type says "T".

  ALIAS TEMPLATES (`alias Ref<T> = T^;`) are the type-level twin, on the same marker
  machinery. A USE `Name<args>` is a structured widen Form (kTmplUse: name + args in
  slots), minted by intern from the spelling parseType builds (`Name<a1, a2>`, exact
  spell/intern round-trip; internTupleSlots and the use-splitter track ANGLE depth so
  a use inside a tuple type splits right). parseType owns the form, so every type
  position takes it — var decl, param, return, tuple slot, field, alias target, cast,
  new, global; sizeof needed its own gate (an identifier operand normally stays an
  expression). The decl-recognition lookaheads (and the statement dispatcher's
  trigger list) skip an optional `<...>` group between the identifier and the suffix
  run — a `<` that is a comparison fails the group scan and stays a statement.
  DEFINITION registers a kAlias entry (is_template, riding tree.templates — def +
  pattern_built only; a type expansion needs no snapshot); the TARGET resolves ONCE
  into a marker-leaf PATTERN — at each scope's validate point, or LAZILY at a first
  use that precedes it (class fields resolve in the TYPES phase, before file-scope
  alias-validate). A use expands in resolveTypeRef's kTmplUse arm: arguments resolve
  in the USE'S scope — which is where an enclosing function template's T lives, so
  `dump<T>(DumpTuple<T>^)` composes with zero cross-template code — then
  widen::substituteTypeParams swaps the markers and the expansion wraps in a
  transparent kAlias labeled with the use AS WRITTEN (##type says `Ref<int>`, or
  `Ref<Integer>` through an alias argument; two labels, one underlying — an ALIAS
  template's expansion; a CLASS template's use is a flavor label, below). A kTmplUse
  never survives resolve. Diagnostics: bare use (unqualified kSlid arm AND
  resolveQualifiedType — without the qualified guard the plain-alias path leaks the
  marker pattern), wrong arity, args on a non-template, cycles via the alias
  `visiting` set (ensure inserts its OWN name during the build; a mutually-recursive
  pair is caught at the validate pass with no use needed).

  TEMPLATE METHODS ride the function-template machinery WHOLE — the landing was
  diverts, not mechanisms. Registration is the same member divert namespaces use
  (the class-body parse splices `_$recv` before it, so the receiver is just a
  concrete slot in the pattern); patterns resolve in the TYPES phase, the snapshot
  is taken by the scope-bodies divert and carries TWO extra strings (the
  current_class_name / current_base_name member context); instances splice into the
  class node's children and lift through methodSymbol -> symbolFor's `I..E`. Call
  sites: the `(` and gated-`<` forms are ONE parse arm each (ident and field), and
  classify has ONE type-list binder — bindTemplateTypeList(recv_offset) — behind
  classifyTemplateCall (offset 0) and classifyTemplateMethodCall (offset 1, the
  receiver slot never binds T); a future operator template is a method call with
  the same binder. The retargeted call rides inferMethodCall's ordinary
  single-method path. Two funnel guards keep instances invisible where they must
  be: declaredMemberOverloads (the member funnel operators also read) drops
  entries with tmpl_args, and classifyFunctionSignature's method dup-DEFINITION
  check exempts template-ish entries — a T-free parameter list (`T fresh<T>()`)
  gives an instance the template's exact signature BY DESIGN.
  An EXTERNAL NAMESPACE template (`T Space:f<T>(v) { }`) is just an external member
  that happens to be a template: relocateOutOfLineMembers splices it into the
  namespace before any registration runs, and the member-template divert takes it
  from there — no template-specific relocation code. The qualified template head
  always PARSES; the target decides at relocation, where its kind is known: a CLASS
  target (an external template method) rejects there ("An out-of-line template
  definition is not supported yet") — deferred with the cross-TU bundle.
  RULES: a template method shares its name with ARITY-DISJOINT template
  siblings (the count selects) AND with plain methods — PLAIN BEATS
  TEMPLATE in the method funnel (plain set probed silently first, template
  fallback, explicit list forces); base-chain shadowing stays normal — a
  derived template shadows a base plain method and vice versa, and the
  static-bypass spelling (`Base:m(v)` / `Base:m<int>(v)`) pins the BASE's template
  through a shadow with NO template-specific code (the reframe makes the receiver
  the base subobject; the member walk does the rest). `virtual T m<T>` is rejected
  at the is_virtual STAMPING site in the class-body loop (parseDefinitionMember
  returns before virtual is stamped — a check inside it never fires). A templated
  HOOK is unspellable (`_`/`~` have no name position for a template-list — "Expected
  '('"); a template method beside VIRTUALS leaves the vtable undisturbed. A
  template method MAY share a FIELD's name (fields aren't frame members, so no
  collision fires; probed correct, pinned nowhere — user's call).

  CLASS TEMPLATES (`Vec<T>(T x_ = 0) { ... }`) keep the bookmark shape but move
  instantiation to RESOLVE — a type must exist at the use, with layout, sizeof,
  and synthesized hooks in hand. The DEFINITION parses via looksLikeClassDef /
  parseClassDef accepting a `<...>` group after the leading name (the group is
  the class's template-list when `(` follows, or an instance BASE's type-args
  when `:` follows — `Vec<int> : Der`; base args re-parse through parseType so
  the spelling round-trips). Registration mints a PATTERN entry: kClass +
  is_template with NO slids_type, NO ns_frame, NO ClassInfo — nothing downstream
  can mistake it for a real class — and the body stays pristine (every stage's
  kClassDef walks skip non-empty type_params, mirroring the function guards). A
  template OWNS its name against a LISTLESS opening or a plain class; template
  methods inside reject at registration.

  A template may be INCOMPLETE, RE-OPENED, and COMPLETED, like a plain class.
  Every opening repeats the template list, matched by COUNT — the names are
  the opening's own choice since 2026-07-26: a re-open spelling the list
  under different names is POSITIONALLY re-spelled to the primary's
  (renameTypeParams over the opening's subtree, one simultaneous map — a
  multi-param re-spelling may swap; node.type_params then set to the
  primary's so one T-binding serves every opening's clone). The openings
  are recorded pristine in TemplateInfo (def + reopens), and the `...` state
  machine runs at the PATTERN level in registerClassTemplate — open + fields
  appends, closed + fields / closed + `...` reject — so those errors fire at
  the declaration whether or not anyone instantiates. A NEVER-COMPLETED
  incomplete template is an error (at a use, or the end-of-resolve sweep;
  open_reported dedupes).
  CLASS-TEMPLATE ARMS + CONSTRAINED RE-OPENS (2026-10-24; canon special.sl,
  reopen_tmpl.sl, test/import Spec). A class template's list takes the
  function-arm constraint forms on ANY parameter (`MapNode<Key=Rankings,
  Value=Bloc>`): exact type, set name, inline set, complement, `()`;
  binders (`A[N]`, `(N)`) are "not supported yet". Grammar:
  parseClassTemplateList fills Node::type_param_specs (one slot per name,
  null = unconstrained); the class-def lookaheads pass skipTypeArgGroup's
  `constraints` flag so `=`, `|`, `!` are list vocabulary there only.
  ARMS: a constrained opening WITH FIELDS, or a field-bearing one no
  unconstrained arm of its ARITY claims, is a further PRIMARY — its own
  template entry + TemplateInfo, registered under an internal name
  (`Box#1`, never a lookup hit) and listed on the FAMILY HEAD (the first
  registered: TemplateInfo::arms; every arm's `family` names the head).
  So specializations, a catch-all beside them, and ARITY overloads
  (`Box<T>` beside `Box<T, U>`) all coexist. Names spell from the def
  (parse::templateName), and the "bare name means THE INSTANCE" redirects
  compare families (templateFamily). SELECTION is once, at the top of
  instantiateClassTemplate (every use funnels there): among the arms of the
  use's arity, the ONE constrained arm admitting the arguments
  (resolveClassSpecs resolves the targets at first selection, under the
  template's file + owner chain; specAdmits is the membership test shared
  with function arms); none -> the unconstrained arm, the CATCH-ALL; two ->
  "Ambiguous specialization" (exact type has no priority over a set
  containing it; a catch-all never rescues it); no arm -> "No
  specialization". A lone constrained template still admits. A set an arm
  names resolves ON DEMAND (ensureTypeSetResolved, via Tree::typeset_decls)
  — a field type selects an arm in the TYPES phase, before the file-scope
  alias-validate pass resolves set terms; resolveTypeSetTerms is idempotent.
  The two template-argument count checks report the family's arities ("1 or
  2 expected"). Duplicate arms compare set-name / type-spelling constraints
  (classSpecKey); inline-set overlaps meet the ambiguity at selection.
  RE-OPENS, rule (b) (user): a field-less opening with no constraints joins
  the catch-all of its arity; one spelling an arm's constraints EXACTLY
  joins that arm as an ordinary re-open (an incomplete specialization
  closes this way, fields and all); any other constrained one FILTERS
  (addClassTemplateFilter -> TemplateInfo::filter_reopens on the head): it
  joins every flavor, of any arm of its arity, whose arguments it admits —
  cloned after the arm's own openings and re-spelled positionally to the
  arm's names (admittedFilters — every filter of the arity has ALL its
  constraints resolved at its first test, whatever flavor asks; see the
  LOADED-SOURCE rule below). A filter adds aliases, methods, operators,
  and may implement a declared virtual; never fields, never a `...`; a
  duplicate member is caught as the flavor builds; its alias roots must
  name a field of some arm of its arity (checkTemplateAliasRoots). A
  constrained field-less opening with no template before it is an error —
  the shape an empty specialization would take (todo). cloneNode now copies
  `spec` and type_param_specs (a nested class template re-registers per
  flavor from its clone, arms included).
  ACROSS TUs: a header declares the arms and filters (interface — a
  declare_only flavor keeps every HEADER opening's declarations, sheds only
  the template source's bodies); the template source defines the bodies by
  re-opening (exact join / filter) and may NOT add an arm ("must be declared
  in its header"); a consumer may add an aliases-only filter or re-open
  (readme-classes.txt FIELD ALIASES, CONSUMER ALIAS RE-OPENS); another
  module's HEADER filter may also declare methods its own source defines
  (Entry::header_filter: no demand, eager, exported, the symbol names the
  declaring module — readme-classes.txt HEADER-FILTER METHODS). A PLAIN
  header class takes both forms too since 2026-12-01 (resolve
  foreignMemberOpening / stampForeignClassMethods — readme-classes.txt A PLAIN
  HEADER CLASS TAKES THE SAME TWO FORMS).
  THE LOADED-SOURCE RULE (2026-11-24, from user/guthrie runner.sl:296): a
  filter in a LOADED template source of ANOTHER module's template — the
  family's definition in neither that source nor its paired header
  (file_imported_by) — is NOT registered (addClassTemplateFilter). It is the
  source's own TU's business (aliases are names; methods are TU-internal,
  tu_local_instance), and where the source is merely loaded the strip kept it
  for its template list while dropping the private classes its constraints
  name — so the stage's first flavor of that family failed "Unknown type".
  The trigger is ordinary: a header holding a filter DECLARES A TEMPLATE
  lexically, so the stage loads its `.sl`. A source's filter of its OWN
  module's template is module content and stays. Canon test/import:
  library.slh's MapNode filter makes the stage load library.sl, whose own
  MapNode filter names the private LibVal (map_probe = 11055).
  OUT-OF-LINE MEMBERS OF A TEMPLATE (2026-07-26 — the todo item, landed):
  the owner SPELLS its template list — the definition's binder surface
  ("how do we know what T is") — for methods, method templates, hooks, and
  operators alike: `T Vec<T>:m(...)`, `T Vec<T>:mt<S>(...)`, `Oolh<T>:_()`.
  Grammar: the fn-def head's qualifier segments absorb an identifier-only
  `<binder-list>` when its closer is followed by ':' (absorbOwnerList — a
  concrete type there is "Expected a type-parameter name"), and the no-
  return-type lead reinterpretation counts absorbed-list tokens. resolve:
  relocateOutOfLineMembers splits each segment into base + binders
  (splitBinderSegment), walks by BASE name, and per level checks a
  template target — a BARE owner errors naming both remedies (spell the
  list / use a re-open), a list on a non-template errors, arity must
  match — collecting a positional rename map applied to the member before
  it joins the pattern (renameTypeParams: type spellings re-intern through
  renamed spellings, idents, qualifier segments, base text; a subtree
  re-listing a name in its own template list shadows it — innermost wins).
  From there the member is ordinary: it rides every instance clone through
  the landed per-flavor machinery. A template's CONSTS, ALIASES, and ENUMS
  are added by a RE-OPEN (`Ext<T>() { const ... }`) — the bare external
  leaf forms were repealed with the bare qualifier. One edge stays from
  the relocation disambiguator: `Ext:Zub() { }` with no member `Zub`
  reinterprets as inheritance from the bare template name and errors
  "requires a type-argument list" (segment 0's template check defers to
  the ambiguity block for exactly this shape).

  A USE instantiates in resolveTypeRef's kTmplUse arm — the same arm that
  expands alias templates, now branching on the entry's kind — plus the
  construction spelling (`Vec<int>(args)`, resolveUserCall's construction
  branch retargets at the instance) and sizeof's identifier gate. Arguments
  canonicalize (removeConst∘deepStrip) for the memo, so `Vec<Integer>` IS
  `Vec<int>`; the result wraps in a FLAVOR LABEL (widen::internFlavorLabel,
  Type::flavor_label, 2026-11-24): a kAlias keyed by the flavor ALONE, so every
  spelling — qualified or bare, `Vec<Integer>` or `Vec<int>` — is ONE handle (one
  parameter type, one symbol: mangleType mangles the flavor). Its name is the first
  spelling interned (what a diagnostic shows); ##type(var) keeps each variable's
  as-declared spelling (resolve's alias_label, which classify prefers for a flavor
  label). Every alias REBUILD goes through widen::rebuildAlias, which keeps the flag.
  Instantiation runs the registerLocalClasses FOUR-PHASE shape over a clone of
  EVERY OPENING — primary, then each re-open, source order — all renamed to
  the canonical spelling ("Vec<int>" — the def_id from the transient frame
  disambiguates same-spelled instances of same-named templates in different
  scopes — a CROSS-TU flavor takes its template's OWNER frame as def_id instead,
  registerClassName's scope_def_id, plus its template's scope path as
  Type::symbol_path, `slids.Vector<int>`, the class rule: `la:Twin<int>` and
  `lb:Twin<int>` are two types with two symbol sets, stable across TUs;
  widen::classSymbol $-escapes `<`/`>`/`,`/space at the ONE place
  class symbols mint): the primary clone registers, each re-open clone then
  hits registerClassName's ordinary plain-class MERGE arm under the instance
  name (is_reopen, pending_fields, pending_hooks), so appended fields,
  hooks contributed by different openings (a ctor declared in one, defined in
  another), member sets, overloads spanning openings, and the virtual re-open
  rules (validateVirtualClass runs on the re-open clones) all land per
  instance with NO new merge logic. registerScopeNames + resolveScopeTypes run
  per clone; the BODIES defer to an end-of-resolve drain (after Pass 2-scope,
  where every snapshot is taken and every file-scope body has resolved;
  drained bodies may enqueue more instances — the loop runs to empty — then
  every clone splices after its template's def). A trigger AFTER resolve (a
  `Vec<T>` inside a function-template body, instantiated at classify) resolves
  its bodies synchronously and classify runs the late stages over the parked
  nodes (takeResolvedClassInstances -> constfold::runOn + the class classify
  passes, ordered BEFORE the demanding function's body so constructions read
  folded field defaults). An early trigger (another class's field, Pass
  1a-types, before the snapshot mini-pass) runs on the CURRENT state — file
  scope mid-registration, the right visibility for the type phases.

  Four load-bearing mechanics, each bought with a bug:
  - owner stamped LATE: the instance entry's owner_ns_frame (the symbol's
    scope path — it makes a namespace template's instance mangle under the
    namespace) is written only AFTER every opening clone has registered.
    findInFrame skips owner-bearing entries (a namespace member is not a
    lexical occupant of its frame), so an early stamp hid the primary clone
    from a NAMESPACE-member re-open's merge lookup — the re-open re-registered
    a SECOND class and its synthesized transfer ops defined twice: invalid IR
    at llc, file/block scope unaffected (no owner frame).
  - tmpl_self_stack: inside its own instantiation the template's bare name
    means THE INSTANCE (the receiver `Vec^`, a self-typed member, a
    self-construction) via an explicit stack consulted by the kSlid arm,
    resolveCallTarget, and the bare-name value arm. NOT a frame alias: an
    alias shadows the template entry, so a recursive `Node<T>` field never
    reaches the kTmplUse machinery — and an open-ns member template outranks
    any frame alias anyway (resolveNameDetail's namespace-first order).
  - member liveness: the instantiation frame pops, but the instance's member
    entries (owner_ns_frame >= 0; the T aliases rightly die) re-publish past
    the pop/restore — findMemberLive filters on liveness — and the list rides
    the pending instance so the DRAIN re-installs it (the template snapshot's
    live set predates the instance; member consts and synthesized operators
    would otherwise vanish there).
  - the total-instantiation cap (class_instance_total, 512) behind the 64-deep
    nesting guard: a field chain (`Bad<T>` embedding `Bad<T^>^`) nests and the
    depth guard fires, but a METHOD-BODY chain (`Way<T>` declaring a `Way<T^>`)
    reaches the drain FLAT — every hop at depth 1 — and without the cap the
    queue grows forever: a compile-time hang, not an error.

  By splice time an instance IS an ordinary class: every init form, the
  transfer invariant, hooks, user + synthesized operators, virtuals (a root
  template gets `_$vptr` from the parse; validateVirtualClass is type-driven),
  inheritance BOTH directions, for-class, arrays, `new`, globals, and tuple
  slots all ride existing machinery. The one derived-side fix: pushBaseChain
  reads the `_$base` param's RESOLVED type when the base spelling ("Vec<int>")
  is no entry name — kNoType until the TYPES phase, which is fine: only the
  BODY phase needs the base chain open. The type-list is REQUIRED (no
  inference from construction arguments) — enforced at the kSlid arm, the
  construction branch, the bare-value arm, and sizeof.

  CROSS-TU TEMPLATES (functions, classes, methods, aliases; each flavor
  compiled ONCE per project). The MODEL: the header is the INTERFACE — a
  bodyless template declaration (`T tsum<T>(T a, T b);`, legal only in an
  imported file) or a class template whose members are declarations — and the
  header's SAME-NAMED source supplies every definition: a function template's
  decl/def MERGE (the def node becomes the pattern), a class template's
  RE-OPEN openings (the completion machinery, verbatim), and out-of-line
  member templates (`T Gauge:scaled<T>(T v) { }`). ONLY the module defines:
  a consumer's same-name definition or re-open of a header template rejects
  ("defined by its module's source") — both holes were found as silent-merge /
  per-TU-divergence bugs, and the check keys on the ENTRY's header origin,
  not the pattern node's kind (a loaded source merges a body onto the pattern
  before a consumer's definition is seen).

  Instantiation has THREE MODES, keyed on (entry file imported, this TU its
  sibling, any argument local — anyArgLocal peels pointers/iterators AND
  ARRAYS (2026-10-19; `Item[4]` was demanded from a library that cannot
  spell it) to the class leaf and asks whether its declaring file is
  imported):
  - AGGREGATED (header template, all args header-visible): a declaration-only
    instance — stable file-scope symbols (no def_id suffix; the canonical
    spelling identifies the flavor in every TU), kDeclare linkage riding
    registerClassBody off the clone's header file_id, function clones turned
    kFunctionDecl + is_external. A RE-OPEN clone sheds its function members
    ENTIRELY (a stripped twin beside the header's declaration is an ambiguous
    duplicate — found as "Ambiguous call to 'push'"); the header is the
    interface, so a source-only member (`priv2`) exists in the sibling's
    flavors and is "no method" in a consumer's. Source-only FIELDS drop too
    since 2026-10-21: an aggregated flavor of an incomplete header template is
    OPAQUE in a consumer (readme-classes AN INCOMPLETE TEMPLATE IS NO MORE
    SPECIAL THAN AN INCOMPLETE CLASS), so its layout comes from the
    instantiation stage's `__$sizeof` word (see SOURCE-PRIVATE FIELDS below for
    the diagnostic that survives). An aggregated flavor needs NO template
    source. The flavor is recorded in the .sli demand pool.
  - INLINE-LOCAL (an argument class is local to this TU): nobody else can
    emit the flavor, so it clones FULL bodies and emits internal, def_id-
    suffixed, excluded from the .sli. The bodies come from the TEMPLATE
    SOURCE, which lex loads only when the AUTHOR asks (`import+ <m>;` — THE
    SOURCE IS THE AUTHOR'S CALL, below): it lexes the
    `<m>.sl` in the header's OWN directory (token::templateSourcePath) — only
    when the header DECLARES a template (ImportWrapper::declaresTemplate: a
    name + balanced `<...>` followed by `(` or `=`; lexical, errs toward
    loading, a spurious load is stripped anyway), and skipped when that file
    IS the root, compared by PATH (token::samePath — never by stem: a consumer
    sharing the stem, test/lib/vector.sl, is not the module's source; the
    negative harness keeps a variant at the right path with a per-case
    symlink farm), marked template_source; grammar's declarations-only header check exempts
    it, and resolve STRIPS its non-template content before relocation (a NAMESPACE
    in the source — the library's `slids { }` — is a scope, not content: it is kept
    with its own members filtered by the same rule, recursively; one left empty
    drops). PRIVATE HELPERS SURVIVE (2026-11-16): a header-undeclared plain
    FUNCTION or CONST of the source that a kept template body names — directly
    or through another kept helper, BY NAME, to a fixed point — is kept and
    emits internal in the hosting TU (one copy per host; immutable, so
    harmless). It takes a per-source hidden name `_$tsrc<file>_<name>`, and so
    do the unqualified calls / bare const reads inside that source's kept
    bodies and helpers, so an importer's own same-named function neither
    collides nor overloads (limits in todo.txt: a shadowing local is renamed
    too, `^helper` is not). A name an imported header declares is the source's
    public function — never copied. Canon: test/import tmpl_test.sl (tpock
    over Loc/Lodd reaches tick -> tock; tbias<Lbias> reads kBias; the
    consumer's own tick()). A body referencing a private CLASS, MUTABLE
    GLOBAL or out-of-line member therefore cannot inline (negative: tcount
    reaching gCount) — and gets THE
    PRIVATE-NAME CHAIN, not a bare unknown-name error: the strip RECORDS every
    name it drops (kind + file + token — tokens outlive the freed nodes), an
    inline-instantiation context stack (template, use site, local class)
    wraps all three body-resolution paths, and the unknown-function /
    unresolved-identifier arms compose the full story — primary caret at the
    CONSUMER'S use site, then the local class, the template's declaration,
    the body's reference ("calls" / "references"), the private definition,
    and the remedy ("declare '<name>' or class '<local>' in a header file to
    make them public", attached to the last caret block — the renderer has no
    caretless note form). The aggregated flavor of the same template still
    works; the split-header remedy is verified (a_priv.slh pattern). A function instance re-homes its
    entry to the root file so the linkage decision emits `define internal`;
    a namespace-member instance rides the same re-home. A METHOD instance
    takes THE ONE SANCTIONED EXCEPTION to the owner-linkage rule: its owner
    class is declare-only here, but the flavor is unspellable anywhere else
    (no other TU can define it or collide with it), so
    Entry.tu_local_instance — stamped on the inline path — makes liftMember
    emit it `define internal` under the kDeclare owner. The exception keys
    on the FLAG plus the owner's LINKAGE, not "a plain header class", so a
    future kDeclare class-template owner inherits the rule. A source that is
    NOT loaded (plain `import`) is the missing-`import+` error below.
  - SIBLING: the template source's own compile — full bodies, external
    defines (the entry/clone file_ids are the header's, so the existing
    declared-in-header linkage rules emit them visible). "This TU is the
    sibling" is grammar's file_sibling: the root IS the header's
    templateSourcePath, by path. It is TEMPLATE-ONLY — a plain header class's
    owner is decided by content (readme-classes.txt THE OWNING FILE).

  An INCOMPLETE header template completes CROSS-TU: the header declares
  `Tmpl<T>(...)` (interface only — even fieldless), and the template source's
  completing re-open (no trailing `...`) closes it and supplies the field list
  + bodies through the ordinary incomplete-class machinery (pending_fields) —
  in the SIBLING (which exports the layout) and in a TU that `import+`ed it
  (an inline-local flavor is laid out there). Everywhere else an aggregated
  flavor is OPAQUE — like an incomplete header class an importer never sees
  closed. THE GUARD: instantiateClassTemplate's "never completed" refusal and
  the end-of-resolve sweep skip a header template whose source this TU did not
  load; they fire where the completion should be visible. Canon test/import
  Grow (tmpl_lib.slh/.sl, both consumers); the `Ngrow` negative fires in
  tmpl_lib.sl's own compile (run_negatives.sh compiles a template header's
  sibling `.sl` for a `.slh` case).

  THE SOURCE IS THE AUTHOR'S CALL — `import` / `import+` (landed 2026-10-21;
  design record plan-template.txt D). `import vector;` brings the header
  alone, never the source. `import+ vector;` brings the header AND vector.sl
  (in its own privacy zone, as before) — needed exactly when this file
  instantiates a template declared in vector.slh with a LOCALLY DEFINED
  PRIVATE CLASS (an inline-local flavor). There is no `import-`.
  - TRANSITIVE (spec 2). `import+ vector` also loads the template source of
    every template header vector.slh or vector.sl imports, recursively
    (lex ImportWrapper::makeFull) — vector.sl's body over T = Priv may mint
    Helper<Priv>. A transitive load is never judged.
  - CHAINING (the user's rule): the header DECLARING the instantiated template
    is the one to `import+`. main importing a.slh and instantiating
    Vector<Priv> needs `import+ vector;` even though vector.slh arrives
    through a.slh; instantiating A<Priv> needs `import+ a;`.
  - MISSING `import+` (resolve requirePrivateInstanceSource, called by
    instantiateClassTemplate and instantiateTemplate — functions and
    methods): primary at the IMPORT STATEMENT for that header in the file
    that instantiates ("A template declared in 'vector.slh' is used with a
    locally defined private class; write 'import+ vector;' so its source is
    loaded."), notes at the instantiation, the template declaration and the
    private class; one error per statement (Tree.import_plus_reported). No
    statement in that file (the chaining case): the primary is the
    instantiation. A loaded source is marked USED (Tree.header_source_used).
  - UNNEEDED `import+` (main.cpp, after classify — every instance is minted;
    skipped when an earlier stage halted): a ROOT `import+` none of whose
    full_headers was used — "import+ vector is not needed: no template
    declared in vector.slh uses a locally defined private class." There are
    no warnings, so it is an error. Covers a header with no template or no
    source too.
  - LEXICAL RULES (lex, reported once the statement's token is parked):
    `import+` in a `.slh` ("'import+' may not appear in a header file") — a
    header's classes are all public; and one file importing the same header
    both ways.
  - WHERE A STATEMENT LIVES. The lexer consumes import statements, so each is
    kept as a token::ImportStmt (file, module, plus, header_file_id,
    full_headers) and its `import` keyword is PARKED after kEndOfInput — the
    parser never reaches it, a diagnostic can still point at it. grammar's
    `>>` closer split, the one post-lex insertion, shifts the parked indices.
  - --scan-deps still loads EVERY template source (lex::run load_all_sources):
    the library list and the library-to-library ordering edges come from the
    sources. The compile's `.d` lists a source only when it was loaded.
  - The stage's generated root imports targets and provenance headers
    plainly; it loads every source anyway (load_all_sources).
  Canon: test/template complete.sl (`import+ vector` for Vector<Pt>;
  negatives: missing `import+ map`, unneeded `import+ map`, both ways);
  test/import (`import+ tmpl_lib` in tmpl_test/tmpl_test2/bird; the `.slh`
  negative in tmpl_lib.slh); user/guthrie electorate.sl (the chaining case:
  `import+ vector;` beside `import electorate;`).

  SOURCE-PRIVATE FIELDS (canon 2026-08-17): everything a header declares is
  PUBLIC; everything its template source supplies is PRIVATE to that file —
  importer-relative (the library's own TU, where the source is the PRIMARY
  file, sees everything; test/import partpriv is the witness that the same
  construction spelling maps MORE slots there, accepted deliberately).
  Methods already had this via the aggregated fn-member drop above. FIELDS
  of an AGGREGATED flavor are stripped too since 2026-10-21 — the flavor is
  opaque in a consumer, so they are the completer's to place — and survive
  only as ClassInfo.source_private_fields, consulted by the kFieldExpr arm
  so naming one still says PRIVATE. In an INLINE-local flavor (laid out
  here) they ride in as slots and get GATED. Provenance needs no new class state: a field's stable kParam
  carries its declaring file, file_template_source marks the loaded source,
  and the PAIRED HEADER (Tree::file_imported_by — the file that loaded it)
  counts as library-side too, because the synthesized memberwise operators
  build `_$recv^.field` accesses carrying the class def's HEADER position.
  Cloned template bodies keep their source file_id, so an inline-local
  instance's self-access (and other-instance access, vector.sl's op=)
  passes BY POSITION. Three gates, all classify: fieldVisibleAt at the
  kFieldExpr arm — direct AND the inherited base-walk (deriving does not
  launder), diagnostic says PRIVATE ("Field 'y' of class 'X' is private to
  its template source", note at the supplying completion, header remedy) —
  never "no field"; the construction walk (see readme-classes CONSTRUCTION:
  a private field IS NOT A SLOT); and flatVisibleFieldWidth as the arity
  cap (an all-private completion rejects "0 field(s)", byte-symmetric with
  a plain opaque class's starvation). Canon test/import Part/PDer/Sack.
  THE OPAQUE TWIN OF THAT ARITY CAP IS NO LONGER A COUNT (2026-10-14). An
  IMPORTED INCOMPLETE class with NOTHING VISIBLE refuses an initializer list
  outright — "has private fields that cannot be set using initializer list
  syntax", note at the incomplete declaration — at two depths: the whole
  object (`Rope s("x")`) and a FIELD of such a class (`Sack k(1, "x")`,
  which names the field and its owner, since only the field loop still
  knows them). It replaced a bare "0 field(s) but N initializer(s)", which
  was true of this TU's VIEW and read as a claim about the type.
  THE HYBRID SHAPE IS NOT THAT CASE ANY MORE (2026-10-15). Public fields
  before the `...` are the ANCHORED PREFIX: the site fills them and
  @C__$ctor fills the rest, so `Hyb h(10)` places the 10 and only an
  OVER-fill is rejected, by the ordinary count. See readme-classes OPAQUE
  CLASSES, THE ANCHORED PREFIX. Canon test/import Rope / Sack / Hyb.

  THE VISIBILITY RULE (canon 2026-10-14) — the NAME half of the sentence
  above, and the close of the IMPORT LEAK. Everything a header declares is
  public; everything its template source SUPPLIES — INCLUDING the
  declarations its own `import` lines pull in — is private to that source
  and to its zone. The leak: importing `<m>.slh` side-loaded `<m>.sl` (then
  always; since 2026-10-21 only for `import+`), whose
  own imports were processed into the same token stream and the same
  imported_once set, so a consumer silently inherited every header its
  libraries imported. Old and benign while the leaked headers were ones
  consumers imported anyway; the first leaked header to ADD AN OVERLOAD to
  an existing name turned one candidate into seven.
  It was not fixed by NOT loading the source — at the time a header
  template's layout lived there for every consumer (since 2026-10-21 an
  aggregated flavor is opaque and needs no source; see AN INCOMPLETE
  TEMPLATE IS NO MORE SPECIAL THAN AN INCOMPLETE CLASS in readme-classes, and
  plan-template.txt for making the load author-directed). The names were
  SCOPED instead.
  Provenance is one lex-computed int per file (token::File::private_owner,
  carried to Tree::file_private_owner by grammar) and one predicate,
  parse::declVisibleAt(decl_file, access_file): visible iff the declaring
  file has no owner, or its owner IS the access file, or both files sit in
  the SAME zone (which also covers decl_file == access_file, and lets a
  privately imported module's own `.sl` see its own `.slh`).
  A NAMESPACE is ONE name however many files open it: visible iff ANY
  opening's file is (2026-11-24). Entry.file_id is the first opener; a
  re-opening's file joins Entry.opening_files (openNamespace), and
  parse::entryVisibleAt — the entry form of declVisibleAt, used by
  resolve's entryVisible and reportPrivateImport — tries them all. Without
  it the first opener decided: in test/import's stage, `slids` was first
  opened by slids/string.slh, reached only through tmpl_lib.sl's private
  import, so library.sl's `alias slids;` read "'slids' is not a namespace"
  though the root imports slids.map publicly (import order decided it).
  Members stay gated by their own files.
  The USE SITE is Tree::access_file, maintained by resolve's AccessFileScope
  at every entry point that takes a node or a file_id (resolveDeclType,
  resolveExpr, resolveUserCall, resolveStoreTarget, resolveFunctionBody,
  resolveScopeBodies/Types, the enum/alias/typeset arms, snapshotTemplate)
  plus every program-children loop in run(), and SAVED INTO THE TEMPLATE
  SNAPSHOT — a library template's body keeps its OWN file's visibility
  wherever it is instantiated, which is what lets vector.sl's bodies go on
  using `dump` and `String` inside a consumer that imported neither. A
  CLONED body keeps its source's file_id, so it passes BY POSITION exactly
  as the field gate does. -1 (no file) sees nothing private: a missed set
  fails loudly, never silently.
  FOUR gates, because a name arrives four ways: findMemberLive and
  resolveNameDetail's lexical walk (plain names); requireKnownType and the
  kTmplUse arm (TYPE names — a private class is a perfectly KNOWN type, so
  tree.classes answers yes and the name filter alone cannot reject the
  spelling); and classifyCall's candidate gathering (the leak WAS an
  overload leak — resolve's anchor is the public declaration and classify
  re-gathers the whole set from scratch). REGISTRATION is not gated: a
  private declaration still exists, is still checked, still collides; it is
  only unnameable from outside. reportPrivateImport says PRIVATE ("'X' is
  private to the template source that imported it", note careting the
  declaration with the import-it-directly remedy) — never "unknown name" —
  and bails when ANY declaration of the name is visible, so an ordinary
  scope miss keeps its own message.
  NOT gated (open): declaredMemberOverloads — a private header RE-OPENING a
  public class to add a method would still leak that method. Bounded
  otherwise by class visibility, which the type gate covers.
  Canon test/import: tmpl_lib2.slh declares `pick(int8)` -> 3, a third
  overload of library.slh's `pick` (int -> 1, int64 -> 2), defined in
  tmpl_lib2.sl and LINKED INTO EVERY BINARY HERE — so nothing at link time
  stops the leak; only the rule does. consumer.sl imports tmpl_lib2 BY NAME
  and prints 3; tmpl_test.sl reaches the same header only through
  tmpl_lib.sl and prints 1. Measured: tmpl_test.ll DECLARES
  @_Z4picku4int8 and still calls @_Z4picku3int. Plus a negative on naming
  Wrap2. Both verified load-bearing by neutering the predicate (1 -> 3; the
  negative compiles clean).
  STICKY PUBLIC has no test. Every candidate import list in test/import is
  cross-TU coupled, and REORDERING A TU'S IMPORTS CHANGES def_id NUMBERING
  so two TUs stop agreeing — measured as `Vegetable.4` plus three undefined
  references after moving consumer.sl's `import string;` below `import
  library;`. Pinning it needs a module pair whose imports are not order-
  coupled to another TU.

  THE .SLI POOL (human-readable, slids-shaped — the block statements are the
  reference's explicit-instantiation spelling, so the format can graduate
  into the language unchanged). Each consumer compile writes `<out>.sli`
  beside its .ll: per target module, `import <target>;`, an `import <P>;`
  per PROVENANCE header (the declaring header of each class-type argument —
  what lets a cross-header argument like `Box<Bird>` aggregate), then
  `import <target> { Vector<int>; Gauge:scaled<int>; tsum<int8>; }` (targets
  and provenance imports are MODULE IDENTITIES — `import slids.vector { ... }`) in
  canonical spellings (aliases erased, so `Vector<Integer>` and `Vector<int>`
  are one line and one flavor), FULLY QUALIFIED (2026-10-22): the template's
  owner chain and every class argument's scope path (`slids:Map<slids:String,
  int>`) — the source's TU has none of the consumer's `alias Ns;` imports in
  force. The writer installs widen::setSlidSpeller around itself (a class-
  template-instance argument spells as its qualified template over its own
  arguments, recursively). A METHOD demand `Flavor<args>:name` (2026-10-22)
  names a lazy method the consumer called on an aggregated flavor (see LAZY
  TEMPLATE METHODS); the reader splits it at the flavor's bracket-matched `>`.

  THE INSTANTIATION STAGE (2026-11-16; replaces the per-source --instantiate
  compile). ONE stage per build directory:
  `slidsc --instantiate <dir> -o <bld>/slids_inst.ll [-I ...] [objs.o...]`,
  no source file ("--instantiate takes no source file" otherwise).
  - THE ROOT. A driver-side parser reads EVERY .sli under <dir> (recursively,
    every block, all targets), dedups the demands, and writes a generated
    root `<out>.stage.sl` importing every target module and provenance
    header. lex runs with load_all_sources, so every template source the
    closure reaches is loaded; the stage is every loaded source's SIBLING
    (Tree::file_sibling set per header whose source loaded; Tree::inst_stage
    set). The strip keeps each source's bare `alias Ns;` in the stage — the
    generated root has no imports of its own for the bodies to lean on — so
    those aliases are in force stage-wide.
  - THE DEMANDS feed the SAME memoized instantiation path a local use takes —
    classes at resolve (before the body drain), functions and methods at
    classify (classifyInstantiationDemands; `Owner:member<...>` reaches one
    qualifier level). N demands for one flavor emit one body set. A nested
    demand (an instance's body using another flavor, possibly of another
    library) is built in the same process, so cross-library cycles
    (Map<Vector<int>,int> + Vector<Map<int,int>>, test/lib map.sl) need no
    ordering at all.
  - THE FILTER. Every positional `.o` is read with `nm --defined-only`; on the
    finished IR a non-internal `define` of a symbol one of them already
    defines becomes a `declare` (a global becomes `external global`). Per
    SYMBOL, so a library defining some of a flavor's methods leaves the rest
    to the stage. It is load-bearing today: a TEMPLATE SOURCE compiles as an
    ordinary TU and defines (strong) the flavors its own code uses —
    tmpl_lib.o defines Part<int>'s hooks and Vector<int>:sum, which the stage
    then skips; and libslids.o's shipped instances. Nested demands are
    still built, then dropped.
  - THE BUILD (--scan-deps fragment): `<c>_TMPL_OBJS = <libs>.o
    <bld>/slids_inst.o`, `<bld>/slids_inst.ll: <bld>/<c>.ll <libs>.o`, and
    `.SECONDARY: <libs>.ll` (named only through its .o, a library's .ll
    would be an intermediate make deletes, and the next run — its .d names
    it — would rebuild it). The rule itself lives in lib/slids-install.mk
    and passes `$(filter %.o,$^)` as the filter objects, libslids.o among
    them. Hand-listed extra TUs add themselves as prerequisites (test/import:
    library.o bird.o extra.o) and mark their own .ll .SECONDARY. Template
    sources compile in no particular order.
  - THE LIBRARY'S STAGE. lib/Makefile runs the same stage over its own TUs'
    .sli (linpro.sl demands math:abs<int> / max<int>) and merges slids_inst.o
    into libslids.o — but not its copies of the template sources, which
    every consumer compiles itself. A consumer's stage then declares what
    libslids.o ships and builds the rest, per symbol (canon: test/lib
    algorithm.sl "math templates, prebuilt").
  - Stage-only fixes (a flavor built only in the stage reaches code a
    sibling-hosted one didn't): the anchored prefix stops at template-source
    files (a stage-built Grow<int64> ctor skipped source-private field
    defaults); a member-template instance of a hook-less header class
    (Gauge:scaled<int>) is not marked external in the stage, and the kPerTU
    on_demand rule no longer drops it as "synthesized".

  LAZY TEMPLATE METHODS (landed 2026-10-22). A class-template flavor's method is
  BUILT — body resolved, folded, typed, emitted — only when USED, so a method may
  require of T what not every T has (Vector's comparisons need T's op<; a
  Vector<Value> without one is fine until compared). ALWAYS built: hooks, op= /
  op<-- / op<--> (the declarator funnel and the transfer invariant call them),
  virtuals (the vtable names them), synthesized defaults — lazyEligible.
  - DEFER (resolve). The drain and the late path set Tree::lazy_flavor around
    resolveScopeBodies for each opening; a direct eligible method resolves only
    its signature const-exprs, gets Node::lazy_body, and is recorded in
    Tree::lazy_methods (entry id -> fn, opening, template, args, inline-local).
    constfold, classifyScope, desugar's flattenScope / collectGlobals skip a
    lazy body; classifyScopeSignatures still completes its signature.
  - BUILD (classify, buildLazyMethods, after classifyFreshClassInstances). Scan
    every classified node's uses (resolved_entry_id — never a decl's own — and
    the op_*_eid chain slots), build each pending lazy method used, repeat to a
    fixpoint (a built body may use more). One build: resolve::resolveLazyMethod
    re-enters the flavor's scope exactly as the drain (snapshot, members, T
    aliases, tmpl_self_stack, class frame + base chain), resolveFunctionBody with
    signature_resolved, then resyncMungedTree (the munge ran on the params long
    before — resyncMungedParams is the factored re-sync); constfold::runOn,
    classifyBodyScopeSignatures, classifyFunctionBody.
  - CONTEXT. Each build records its requiring use and the lazy method whose body
    holds it; the instantiation context replays the chain outermost first
    (`a < b` -> op< -> compare), so the note reaches the author's code.
  - ACROSS THE SEAM. The sweep records each method a consumer calls on a kDeclare
    flavor (Tree::demanded_methods); the .sli demands it; the source's resolve
    demand loop feeds Tree::method_demands and the sweep builds every overload of
    the name. A flavor nobody calls a method on emits only its eager set.
  - COST. An error in a method body nothing calls is not reported.

  THE SELF-INSTANTIATE STAGE — SPIKED, MEASURED, ROLLED BACK (2026-10-14).
  An INLINE-LOCAL flavor is the one flavor the instantiation stage cannot
  emit, because no other TU can spell its argument, so the main compile emits it
  here. A spike added a second per-TU stage (`--instantiate-self` + `--api-list`)
  plus an IR-merge build chain in test/import, so the main compile could
  eventually stop defining those flavors. It worked and it was inert: the main
  compile's `.ll` stayed byte-identical and internalize was a measured no-op on
  all 9 TUs. The follow-on phase — the main compile dropping the template-source
  load — was BLOCKED at its premise at the time (flavors were never opaque; that
  premise fell 2026-10-21, and the load became author-directed instead — THE
  SOURCE IS THE AUTHOR'S CALL above), and the IMPORT LEAK the stage was also meant to
  close was closed instead by scoping (THE VISIBILITY RULE above). With no
  reachable payoff the spike was REMOVED rather than left as dead branches in
  codegen; test/import goes `.ll` -> `.o` like every other test dir again.
  WHAT IT MEASURED, kept because it is what any retry needs:
  - An `internal` definition does NOT satisfy another module's `declare`.
    llvm-link DROPS it, silently, exit 0, in either link order (LLVM 21.1.8). So
    a flavor cannot be born `internal` in a separate module; the route is
    external linkage plus `opt -passes=internalize
    -internalize-public-api-file=<f>` after the merge. internalize is an
    ALLOW-list: `main` is NOT preserved automatically and neither are globals, so
    the list must be complete, and the linkonce_odr `__$global_dtor_head` /
    `__$global_dtor_all` must be on it or every TU gets its own dtor registry. An
    omission is an undefined reference at link, never a silent miscompile.
  - llvm-link is not transparent: it drops every UNREFERENCED local and linkonce
    symbol even with a SINGLE input (bird.ll, 14 defines -> 7; a bitcode
    round-trip keeps all 14), so a merged object has fewer `t`/`W` entries than a
    direct llc of the same `.ll`. Measured across all 9 TUs: no global definition
    ever lost, nothing added.
  - No duplicate-diagnostics code is needed. Every slidsc diagnostic is an error
    and render() runs only on failure, so a clean main compile prints nothing;
    order the self stage AFTER the main `.ll` in make and it only ever runs on a
    TU that already compiled clean.
  - A self-demand FILE is impossible: a local flavor's argument is often a
    function-local class with no file-scope spelling, so the `.sli` text format
    could never name it. The stage has to re-read the TU instead.
  - The flavor set wants an ast::Node / widen::Type `tu_local_flavor` pair, and
    the entry side must be stamped in desugar's copyNode, not only in liftMember:
    a FILE-SCOPE free function's instance is a child of the kProgram node and
    never reaches that lift.
  - An opaque class's synthesized placement-new `@C__$ctor` arrives through BOTH
    the program-scope path and the per-class loop, so a declare-only mode emits it
    twice — a repeated `declare` is invalid IR, not a no-op, and needs a dedup set.
  THE HAZARD IT GUARDED IS REAL AND STILL PINNED, independently of the stage: a
  flavor whose type-list names a TU-LOCAL type emits `define internal`, and a
  file-scope private class takes NO def_id suffix, so two TUs mangle such flavors
  to IDENTICAL strings. Canon test/import `Twin` (bird.sl + tmpl_test.sl, both
  objects in the one binary) — kept.

  HARD-WON: tree.entries is a VECTOR — an Entry& held across addEntry DANGLES
  (bindTypeParamMarkers and recursive resolution both addEntry; the pattern write
  went to freed memory: nondeterministic wrong types, then a segfault). Re-index
  tree.entries at every touch; never hold an Entry& across resolution. The
  entries-vector twin of the arena's retired capture-before-intern discipline.

  THE CONVENTION OF CONVENIENCE (canon function.sl + method_tmpl.sl): a
  parameter whose type is a BARE template type parameter (`T v`) passes by
  value when T binds a primitive — references are primitives; the pointer
  itself copies — and as `(const T)^` otherwise ("nothing better until
  const-correctness lands"), so ONE generic body serves every binding.
  UNIFORM, no exceptions: every template kind (function, method, member
  template, class-template method) at every declaration site (file scope,
  namespace, block, nested in templates) in every class flavor (plain,
  hoisted, derived, virtual, template). Three pieces:
  - DETECTION is spelling-based, at the PATTERN: exactly a type-parameter
    name — the template's own list, plus any ENCLOSING class template's
    (a flavor's member template spells the outer T bare; the enclosing
    lists arrive through the snapshot's tmpl_self_stack). Stamped on the
    instance clone's params (isBareTypeParam) at both instantiation
    funnels. A CONCRETE class param in a template (`Pair p`) never
    converts — the plain rejection stands.
  - THE MUNGE ARM (mungeParamType): a flagged param whose binding is a
    class/tuple becomes `(const T)^` — the array-by-pointer model verbatim.
    The flag is IN/OUT (pattern-spelled-bare in, arm-FIRED out) so the
    entry sync can't confuse a class binding with a POINTER binding
    (`T=int^` stays a by-value pointer with the ordinary const-pointee,
    returnable as T like any param;
    keying off the final form deref'd it — the landing's one real bug).
    `mutable T` (canon 2026-08-18) threads through this same arm: the
    "applies only to a pointer" gate exempts a conv-flagged param — a
    class/tuple binding falls through and `is_mutable` keeps the const
    off the minted reference, a pointer binding's arm already skipped
    the pointee munge on `is_mutable` (un-munged, no rewrite), and a
    by-value binding clears the flag (ignored). One gate change; the
    caller-side const wall ("Cannot pass a const value to a 'mutable'
    parameter") and rvalue spill were already in place.
  - ONE DEREF FUNNEL (classify's ident arm): a use of a converted param
    rewrites in place to `arg^`, so every consumer — field access,
    receiver, operand, return, argument — composes on the deref and the
    body stays generic (the canon's body-transform rule). `^arg` collapses
    through the `^X^` cancellation back to the reference; the generated
    inner ident is marked against re-entrant double-deref.

  NESTED TEMPLATES (canon test/template/nested_tmpl.sl). Three TU-local
  forms; the landing was diverts on existing machinery plus ONE mechanism:
  - a TEMPLATE METHOD inside a CLASS TEMPLATE: the flavor clone re-runs
    plain-class registration, whose member divert mints the method pattern
    PER FLAVOR (owned by the instance's frame); the scope-bodies divert then
    snapshots it under the flavor's installed state, so the outer T is bound
    INSIDE the snapshot by construction. The mechanism: TemplateInfo
    captures tmpl_self_stack and instantiateTemplate saves/installs/restores
    it — without it the pattern's bare receiver (`TClass`) re-enters at
    classify with no self-redirect and dies on "requires a type-argument
    list". Per-flavor patterns + memos, the name-ownership collision rule,
    re-open contributions, block scope, and mangling all rode as-is.
  - a HOISTED CLASS or ALIAS TEMPLATE inside a class template is PER FLAVOR
    (the 2026-07-26 repeal of the file-scope sub-pattern design): the
    pattern registers NOTHING at file scope — the flavor clone re-registers
    each nested class/alias template per instance through the ordinary
    member diverts (registerClassTemplate with the flavor frame as owner;
    the alias arm + registerAliasTemplate), so the QUALIFIER is the outer
    parameters' whole binding surface. The inner list binds only the
    member's own params; re-using an outer's name there SHADOWS it
    (innermost wins); an UNLISTED outer param arrives from the qualifier's
    binding (`Outc<int>:UsesT<float>` binds T=int) — for a nested class via
    the pattern's snapshot, for a nested alias because validateAliasTemplate
    builds the pattern in the flavor's TYPES phase, T-frame live. ONE new
    mechanism: snapshotNestedClassPatterns — instantiateClassTemplate
    snapshots each nested class pattern EAGERLY, right after the TYPES
    phase (T-alias frame + self-redirect live), because a use can
    instantiate the sub-pattern before the drain's body phase (the
    body-phase snapshotTemplate call stays, snapshot_taken keeps it
    single); it recurses through PLAIN nested classes (their frame pushed)
    so depth-2 patterns capture their chain. Distinct qualifiers mint
    DISTINCT TYPES (each flavor's members are its own entries/classes,
    even list-independent ones), and a flavor's enums, consts, and GLOBALS
    are per-flavor — a global is distinct STORAGE per qualifier. The bare
    inner name inside its own bodies still rides the tmpl_self spelled-name
    fallback; it resolves nowhere outside. A bare pattern qualifier
    (`TClass:member`, any depth) is a compile error naming both remedies
    (patternRejects in the chain walker).
  - the LISTLESS FLAVOR `TClass<>` (same landing): the one spelling for
    members with NO dependency on the list. Grammar accepts the empty
    group at the four `<...>` sites (an immediately-following max-munched
    `>>` splits first); widen already interned `Name<>` as kTmplUse with
    zero slots. The kTmplUse arm routes empty args to
    instantiateClassTemplate (memo key: the empty vector; header-owned
    templates reject `<>` — no cross-TU story), where stripListlessClone
    drops fields, hooks, methods, and the base UNCONDITIONALLY (no
    `TClass<>` object can exist) and then strips the remaining members by
    NAME-BASED dependency (memberDependsOn: type leaves via
    findUnknownLeafNamed, ident uses, qualifier segments, base spellings;
    a subtree re-listing the name in its own type_params shadows it) to a
    FIXPOINT — conservative by design: a coincidental re-use of a stripped
    name strips its user, erring toward the use-site remedy, never a
    definition-site error. The stripped names land in
    tree.listless_stripped (keyed by the flavor's frame); the three
    qualified-lookup failure sites consult it (reportListlessStripped) so
    a stripped member's use names the dependency rule + the real-list
    remedy. Entry.listless marks the instance: resolveDeclType rejects it
    as a storage type (reachesListlessFlavor — leaf, pointee, slot), the
    kTmplUse arg loop rejects it as a template argument, and
    resolveScopeBodies skips transfer-op synthesis for it. `<>` composes
    at depth (`Host2<int>:H<>:kH` — a nested pattern's own listless
    flavor rides the same machinery).
  - NESTED TEMPLATE TYPES (`Vec<Vec<int>>`): grammar-only. The two lookahead
    gates (skipTypeArgGroup / looksLikeTemplateCallArgs) count ANGLE depth —
    `>>` at angle >= 1 closes two levels; at angle 0 it never reads as a
    type, so `a < b >> c` stays an expression — and the two real closers
    (parseType's group, parseTemplateCallArgs) SPLIT the max-munched `>>` in
    place: grammar takes token::List& for exactly this; parse is a single
    forward pass, so rewriting `>>` to `>` and inserting the second `>`
    invalidates no recorded index. widen's spelling splitters were already
    depth-counting (intern/spell/##type round-trip unchanged) and resolve's
    kTmplUse arm already recursed into slots. Fallout fix: a self-NESTED
    alias use (`Ref<Ref<T>>`) is composition, not a cycle — a use's
    ARGUMENTS resolve BEFORE the alias name joins the visiting set.
  The BODY placements needed NOTHING: a class template, a local function
  template, or an alias template declared inside a TEMPLATE FUNCTION's or
  TEMPLATE METHOD's body rides the pristine-body + block-scope registration
  machinery as-is (the instance's body resolves, the block pre-passes
  register the nested pattern, it instantiates on the enclosing binding) —
  pinned in nested_tmpl.sl, zero compiler changes. Every form of the canon
  nesting list (alias/method/type/class/function × class/function/method
  hosts) is landed TU-local.
  Cross-TU: the nested BODY-CARRYING forms (nested class, template method)
  stay rejected in a HEADER-owned template — an aggregated flavor is
  declaration-only and an inner pattern's instances aren't knowable to
  --instantiate, no delivery channel — with focused messages; a nested
  ALIAS template is ALLOWED (2026-07-25): type-level, the header delivers
  it whole and the .sli records no demand, so the objection never applies
  — since the 2026-07-26 repeal the INSTANCE-QUALIFIED spelling is the
  one route from a consumer (bare-host is out of the syntax everywhere,
  and `<>` is rejected on header-owned templates — no cross-TU story for
  a listless flavor). Nested template TYPES cross the seam for
  free (the .sli spellings ride the same splitters) — pinned end-to-end
  2026-07-25: `Box<Vector<int>>` demanded by BOTH consumers dedups to one
  aggregated body; `Box<Box<int>>`; the function demand
  `tpick<Vector<int>^>`; and the comma-carrying `Box<TPair<int, int8>>`
  round-trips the .sli (an inner comma must not split the demand — it
  survives into the mangled symbol). Diagnostic: EVERY classify message
  that names a type spells it through quoteType — an ALIAS-labeled type
  spells label then target, 'T' ('float'), 'Integer' ('int'),
  'Rankings^' ('slids:Vector<int>^') (underlying via peelAliases: aliases
  peeled at any depth, const kept); an unlabeled type spells as before.
  Bare template-param labels were unreadable alone. resolve.cpp's messages
  still spell as written — except a qualified lookup's QUALIFIER: "'Q' has no
  member 'm'", "'s' is not a namespace member of 'Q'" and "'t' is not a type in
  'Q'" spell Q as the frame it RESOLVED to (resolvedQualText: frameQualText walks
  the owning namespace/class/enum entries out through owner_ns_frame, stopping at
  file scope or a function body; written text only when no entry owns the frame,
  e.g. `::`). Under `alias slids;`, `stdc:bar()` reports 'slids:stdc'. The member
  name stays as written.

  INSTANCE-QUALIFIED SPELLINGS (canon class.sl, the iq block). An
  instance's members are nameable from outside: `Kit<int>:Sub` (nested
  class — every type position: decl, signature, field, global, array,
  sizeof, new, alias target), `Kit<int>:Elem` (member alias),
  `Kit<int>:E` / `Kit<int>:E:eOne` (enum type / value, case labels
  included), `Kit<int>:kBase` (member const), and the `Base:` bypass can
  name an instance base (`VB<int>:tagv()`, all four spellings, any depth,
  `VB<T>:` inside the template's own body). GRAMMAR: one absorber
  (absorbInstanceArgs) — after a qualified-name segment, a `<` whose
  type-arg group's closer is immediately followed by `:` is an instance
  qualifier; the args re-parse through parseType and ride INSIDE the
  segment's spelling, canonically (", "). Wired into parseQualifiedName,
  the case-label variant, and looksLikeQualifiedTypedDecl (a group after
  EVERY segment). RESOLVE: the ONE chain walker (resolveNamespaceSegments)
  resolves a '<'-bearing segment's qualified prefix as a TYPE USE — the
  same kTmplUse arm as any use site, memoized, so a qualifier MINTS the
  flavor on demand — and continues in the instance's member frame; the
  spelling-level `:` splits are angle-aware (splitQualifiedSpelling). An
  ALIAS segment whose target is not a plain class/namespace name (an alias
  to an instance: `alias TI = Kit<int>; TI:Y`, any position in the chain)
  rides the same bridge: aliasFrame resolves the alias's slids_type through
  typeFrame — the one type -> frame helper instanceFrame also uses — so an
  aliased instance qualifies exactly like its spelled-out list. A target
  that names no class (`alias P = Kit<int>^;`) keeps "is not a namespace". The
  bypass matches an ancestor by BARE name; a qualifier that spells a
  template list must name that flavor, compared by resolved TYPE
  (resolve classMatchesQualifier / probeClassSpelling; baseClassDepth has
  the same memo-hit fallback for an instance or alias base name), so
  alias-spelled args match. An instance qualifier is never a REGISTRATION target
  (relocateOutOfLineMembers rejects the definition kinds focused). A
  hoisted nested template under a qualifier
  (`TClass<int>:SClass<float>`, `TClass<>:SClass<int>`) resolves through
  the per-flavor sub-pattern — since the 2026-07-26 repeal the ONLY
  route — and chains to ANY DEPTH (`A<int>:H<int>:D<int>`,
  `A<>:H<int>:D<int>`): each level's flavor owns the next level's
  pattern, so each instantiation names the next. A pattern segment
  with NO list (`A:H<int>`, `TClass:member` — any position) is a
  compile error (patternRejects): only a flavor has members, and the
  message names both remedies ("requires a type-argument list to
  reach its members"; `<>` for the list-independent ones). Member
  lookup falls back to the DECLARED set anywhere
  INSIDE an instance (findMemberLiveOrInstance + frameInsideInstance,
  walking class owners — a flavor's members' liveness dies with the
  scope that first minted it, and the fallback also serves a plain
  nested class's or enum facet's frame, `A<int>:N:kN`). The full
  species matrix rides the per-flavor machinery — nested classes
  derived from a SIBLING, a file-scope base, or an INSTANCE base
  spelled with the outer T (virtual, dispatchable); hooked and
  user-op= nested classes; hoisted templates derived from a file-scope
  base or an instance base of their OWN list; templates inside PLAIN
  nested classes; namespace-hosted chains (`Spc3:B<int>:C<float>`) —
  canon class.sl (Spec) + nested_tmpl.sl (Host2).

  DEFERRED: TYPE-ranked overloading AMONG templates (arity-only is landed —
  same-arity same-name TEMPLATES stay a collision; plain-beats-template
  coexistence with plain functions is landed),
  template op= / op<-- / op<--> (excluded by design — see TEMPLATE
  OPERATORS above), unary template operators (a T in no parameter is
  uninferable and operators take no explicit list),
  source REDIRECTION (`@impl`-style;
  the source must share the header's base name), a NESTED CLASS inside a
  header-owned class template (rejected — a header is declarations-only and
  a re-open cannot reach into a nested class, so its bodies have no delivery
  channel; note the asymmetry: a source re-open's nested class compiles in
  the sibling but rejects in every consumer at load, and the source side is
  unpinnable without harness support), a local-type instance of a template
  whose source is absent (focused message), the AUTHOR-side up-front
  header-visible-names check for template bodies (the CONSUMER side is
  covered: the private-name chain diagnostic; warning the library author at
  the template's own compile is a piece of two-phase checking, which slids
  does not have), explicit instantiation
  as COMPILABLE source (the .sli block spelling, ungrammared), the .sli
  demand DIAGNOSTICS unpinned (the negative harness cannot plant a crafted
  .sli + --instantiate), static-bypass beyond what falls out free.
  (Two former items retired: the out-of-line template-method form LANDED
  2026-07-26 — the binder-list head, above; the bare-host/instance-
  qualified UNIFICATION question dissolved with the 2026-07-26 per-flavor
  repeal — the bare-host spelling no longer exists.) Canon
  test/template/function.sl + alias_tmpl.sl + method_tmpl.sl +
  class.sl + complete.sl + nested_tmpl.sl; cross-TU canon
  test/import/tmpl_test.sl +
  tmpl_test2.sl + tmpl_lib.slh/.sl + tmpl_lib2.slh/.sl.


FUNCTION POINTERS (canon test/function/pointer_fn.sl header)

  * TYPE. widen Form::kFunction: elem = return type, slots = params, dims = a per-param
    flag (1 = spelled `mutable` on a still-unresolved leaf). Spelled `R(P0, P1)`; a const
    return is parenthesized `(const int)(int)`. It is not a value type: it only appears
    under a pointer (`bool(int, int)^`), and llvmForRef refuses it bare.
      - Params go through the SAME munge as a function's (widen::mungeParam): a non-
        `mutable` pointer param's pointee becomes deep const, so `int(int^)^` is
        `int((const int)^)^`; spell prints `mutable ` where the munge would have changed
        the slot. internFunction munges; a re-intern (resolveTypeRef, substitute, refresh)
        goes through rebuildFunction, which munges only the leaves that were unresolved —
        re-munging a `mutable` param would make it const.
      - Signature consts are EXACT: deepStrip of a kFunction is deepAliasStrip (aliases
        peel, const stays); removeConst / deepConst leave it alone. Two pointer types
        relate only if they match modulo aliases — no widening of returns or params.
      - Mangled `F<ret><params>E` (const kept).
  * GRAMMAR. A `(`...`)` group followed by `^`/`^^` is a signature (fnSigClose). The named
    form `bool cmp(int, int)^` and the nameless `bool(int, int)^ cmp` both parse; params
    may be named (names ignored), may lead with `mutable`, may not have defaults. A
    CLASS-name-led nameless signature at statement start (`Counter(int)^ x;`) still reads
    as a call — the named form or an alias is the workaround.
      - `fp^(args)` is kIndirectCallExpr (parsePostfix + finishLvalueChain; a chain ending
        in one before `;` is a kExprStmt). `^` followed by `(` is ALWAYS this call, so
        `a ^ (b)` is no longer xor. `^^(` stays logical xor: `fp^ ^(args)` double-derefs
        (todo: FUNCTION POINTER DOUBLE DEREF; reach goal: AMBIGUOUS PARSES DECIDED BY TYPE).
  * RESOLVE. `^fn` on a function name is admitted (kAddrOfExpr). Rejected: a template
    ("Pointers to template functions are not supported."), a method ("Pointers to methods
    are not supported."; a foreign class-scope import is a plain function and passes). A
    non-member's owner_ns_frame is -1, and a frameless class entry carries ns_frame_id -1
    too, so classEntryForFrame returns -1 for any negative frame rather than match it.
    Calling a pointer variable without the caret: "'fn' is a function pointer; call it as
    'fn^(args)'." checkSignatureParams applies the parameter rules (non-primitive by value,
    `void` param). A template TYPE-PARAMETER marker slot (kSlid, kTmplParamDefId) passes in
    a pattern signature — `bool less(S a, S b)^` — and the instance checks the bound type.
    Deduction binds S through the kFunction arm of the classify binder.
  * CLASSIFY. classifyFunctionAddress builds the overload set (same name / owner / parent
    frame, visible, no templates, deduped by signature). With a function-pointer context
    the exact deepStrip match wins ("No overload of 'X' matches 'T'."); without one a lone
    candidate passes through, several error ("Cannot infer a pointer to overloaded
    function 'X'; declare the pointer's type."). A capturing nested function is rejected
    — its captures are frame addresses only the direct call site supplies.
      - kIndirectCallExpr: the callee must be a function pointer, arity exact, each arg
        through checkArgAssign (with the one-level class-coercion retry); a void return
        is an error unless the value is discarded (kExprStmt sets value_discarded).
      - `fp^` not called is an error; only == and != compare function pointers.
      - isConstantInit accepts `^fn`, so it is a legal global initializer, field default
        and param default.
  * DESUGAR / CODEGEN. `^fn` lowers to ast kFuncAddrExpr (the function's symbol), emitted
    as `@sym`. kIndirectCallExpr lowers to kCallExpr with `indirect` set and the callee in
    params[0]; emitCall evaluates it first and calls through it. A kExprStmt of a call
    goes straight to emitCall, so a void indirect call works. GAP: the PPID pass does not
    visit params[0].


STAGE FILES (.h / .cpp pairs)

  lex       text -> tokens. Wraps the scanner in an ImportWrapper that
            recursively expands `import X;` at depth-0 file scope into one
            unified token list. A BARE `import X;` seeks `X.slh` in the
            IMPORTING SOURCE'S OWN DIRECTORY FIRST, then each `-I` dir in
            order — so a header sitting beside its importer can NOT be
            shadowed by a `-I`, and a tool that wants a substitute header
            (test/run_negatives.sh) must place the importing source beside
            it. A DOTTED `import a.b;` (2026-11-15) seeks `a/b.slh` in the
            `-I` dirs ONLY (findHeader): a package path is spelled from a
            root, never from the importer's directory. The library is the
            package `slids` (`import slids.vector;`). Each file is imported
            ONCE per compile (imported_once, keyed by CANONICAL path —
            token::canonicalPath — so two spellings of one path open once).
            THE MODULE IDENTITY (File::module, token::moduleIdentity, set for
            every file at the end of run()) is derived from WHERE a file is,
            never from how an import spelled it: its path relative to the
            DEEPEST `-I` root containing it, extension dropped, `/` as `.`
            (`<root>/slids/vector.slh` and its `vector.sl` are both
            `slids.vector`); under no root, the bare stem. One file has one
            name in every TU that passes the same roots — the .sli targets,
            the stage's generated imports, the --scan-deps library names
            and import_edges all key on it. Messages spell the path form
            (token::modulePath): "Cannot find 'slids/x.slh' on the import
            path."
            `import+ X;` ALSO lexes the TEMPLATE SOURCE `X.sl` beside it, and
            — spec 2 — the sources of the template headers X.slh / X.sl import
            (makeFull; marked template_source; skipped when the root IS that
            file, by path); plain `import` never does, except under
            --scan-deps (load_all_sources). Every consumed statement is a
            token::ImportStmt whose `import` token is PARKED after
            kEndOfInput. run() takes driver-injected extra imports
            (unused since the stage writes its own root), appended after
            the root's tokens — see TEMPLATES, cross-TU, THE SOURCE IS THE
            AUTHOR'S CALL.
            Computes THE PRIVACY OWNER per file (File::private_owner), the
            one piece of provenance THE VISIBILITY RULE runs on: the
            side-loaded template source a file was first reached THROUGH,
            or -1 on a chain of headers alone. The owner threads down
            every recursion; loadTemplateSource OPENS a zone (the source
            owns itself, or inherits an outer owner, so a template source
            that is itself a consumer shares one zone with the outer one).
            STICKY PUBLIC: imported_once dedups by PATH and imported_by is
            one int, so provenance is FIRST-COME — `import vector; import
            string;` would otherwise leave String owned by vector.sl. Each
            dedup early-return on a PUBLIC chain therefore calls
            publicize(), which clears the owner over the whole imported_by
            subtree. Load-bearing, not a nicety: without it the stdlib
            stops resolving. See THE VISIBILITY RULE under TEMPLATES.
            Tracks bracket-kind balance ( { [ only.
            Emits kEndOfFile per file, kEndOfInput once at the outermost
            return. Numeric literals: strips underscores, emits source-form
            text per kind (char/int/uint/float); rejects only structural
            errors (missing digits after 0x / 0b / e). Value parsing,
            escape interpretation, and overflow live in the numeric stage.
  numeric   tokens -> tokens. Validates and canonicalizes every literal
            token in place: char escapes ('A' -> 65, '\\n' -> 10); hex/
            binary -> decimal (0xFF -> 255, 0b1010 -> 10); float text via
            %.17g; bool "true"/"false" -> "1"/"0". Overflow assumes uint64
            / float64 storage; kIntLiteral whose value > INT64_MAX flips
            kind to kUintLiteral here. Codegen's float32-emit path now
            uses the hex bit-pattern form (item 7 landed) so lossy values
            like `3.14` reach llc successfully. One open item remains on
            the migration table — proper attribution for uint/char
            literal-fit errors.
  grammar   tokens -> parse tree. Pure syntax; every identifier is just a
            name string. Hand-written recursive descent.
            A RECOGNIZER IS NOT THE PARSER, and where the two disagree the
            recognizer wins by default: looksLikeFunctionDef gates a class body and
            a statement context but NOT namespace / program scope (which falls
            through to parseFunctionDef unconditionally, so `name();` forward decls
            parse). So a shape parseFunctionDef handles but the predicate cannot SEE
            works at file scope and fails in the other two — how the external
            operator form `bool C:op==(...)` stayed broken in a class and function
            body. Every member spelling that is NOT an identifier needs its own test
            in that predicate: isHookHead for `_(` / `~(`, skipOpName for `op<sym>`
            (readme-classes.txt, A NAME-SLOT THAT IS NOT A NAME).
            Parses: types
            (built-in primitives, an identifier type name, a namespace-qualified
            type name `Space:Dir` / `::A:B:T`, + T[] of any); a
            looksLikeQualifiedTypedDecl lookahead routes an identifier-typed decl
            to a var-decl (vs `Space:foo()` / `Space:kX = 1` / `p^ = v` /
            `arr[i] = v`, name-led statements): it scans the (qualified) name, then
            a type-suffix run, then requires the var name. The suffix run is the shared
            `skipTypeSuffixes` helper; typeSuffixesThenName = it + a trailing-name check,
            used by this gate, the `(`-led looksLikeTupleTypeDecl, AND the file-scope
            keyword-optional-global gate looksLikeBareVarDecl (which additionally accepts a
            `(`-led tuple core and a POSTFIX `name[N]` dims run — so a bare non-scalar
            global `int a[N] = …` / `(int,bool) t = …` parses, where it used to fall through
            to function parsing). It skips a MAXIMAL, interleaved
            run of `^`/`^^` (reference levels; `^^` is one logical-xor token read as
            TWO) and bracket groups — empty `[]` (iterator) OR sized `[N]`/`[a,b]`
            (scanned by bracket depth) — mirroring parseType's real suffix chain, so
            `Space:Dir x`, `Integer^ ref`, `Integer[] iter`, `Vec[5]^ v`,
            `(const int)[5]^ p` all parse. The TRAILING IDENTIFIER is the
            decl-vs-statement discriminator: a store/call puts an OPERATOR after the
            suffix run (never a bare name), so `arr[i] = v` stays a store and
            `p^ = v` a deref-store — bracket EMPTINESS no longer matters (a bare
            `a ^ b` still reads as a reference decl `a^ b`, a bare XOR being no
            statement form); a top-level sized dim (`(const int)[5] x`) is now
            RECOGNIZED as a decl and reaches parseType's "size belongs on the name"
            diagnostic, not a statement misparse. An
            array DIM (`Int nums[4]`) goes after the name -> the plain `Ident
            Ident` path; a bracket may hold a COMMA dim-list (`int g[3,5]`, the
            natural-order form) — each bracket's dims are appended REVERSED
            (`[a,..,z]` -> `[z]...[a]`), the same transpose parseSubscript applies
            to a `g[x,y]` read/store. A literal dim is validated for positivity
            here (a zero/negative literal -> "Array size must be a positive integer
            constant"); a const-EXPRESSION dim is validated in constfold;
            `alias Name = type;` + bare `alias Ns;` decls; namespace decls
            (`Name { members }`) and qualified member decls
            (`const int Space:kSix = 6;`, `alias`/`enum` likewise); enum decls
            (`enum [type] [Name] ( m1 [= v], ... )`, name may be qualified
            `Class:E`); function defs/decls with typed
            param lists; var-decls with optional leading `const` (file
            scope or function scope) — incl. a TYPELESS const (`const name =
            expr`, detected by `=` immediately after the name, parseType skipped
            so constfold infers the type); statements (var-decl incl. the
            `<ident> <ident>` typed-decl shape and a `<--` default-move-init form
            (`T x <-- y`, the default_move_init flag — `<-->` swap is not a decl), assign,
            aug-assign, move (`a <-- b`) / swap (`a <--> b`) — the name-led lvalue
            chain (array element / tuple slot / class field / deref / composed) takes
            `=`, the aug-assign family, `++`/`--`, and move/swap UNIFORMLY (lhs as an
            expr child); finishMoveSwap on both the bare-name and chain paths;
            the conversion SHORTHAND `lvalue type = expr;` (convention of
            convenience #2 — canon test/assign/typeconv.sl): a type spelling in
            the `=` slot of a name-led assign, a chained-lvalue store, or a
            decl init desugars AT PARSE into the long form's exact node
            (`lvalue = (type = expr);` — a kAssignStmt / kStoreStmt /
            kVarDeclStmt-init holding the kConvertExpr; resolve onward see
            nothing new). The trigger (startsConvShorthand) is a primitive
            keyword, an identifier-led target per looksLikeConvTarget, or a
            balanced `(...)` IMMEDIATELY followed by `=` (parenGroupThenEquals
            — the immediacy keeps `obj.m(a)^ = e` / `obj.m(a)[2] = e`
            method-call chains, which are VALID statements, out of the claim;
            the same gate excludes such a `(` from finishLvalueChain's
            method-call loop-head). A name-led `name (group) = rhs;` is ALSO the
            nameless assignment `Class(args) = rhs` (2026-11-17): a value group is
            never types, a type group never values, so the group is read BOTH
            ways speculatively (rewinding pos, `fatal` and the diagnostics of a
            failed reading). Values only -> a kStoreStmt [name(args), rhs]; types
            only -> the shorthand; both (a group of NAMES: `(n)`, `(a, b^)`) -> a
            kAssignStmt flagged ambiguous_group carrying both readings, and
            resolve keeps the one the names fit (all types / all values; a mix
            is an error). The value reading COPIES the statement's name — the
            `stamp` lambda MOVES it. THE DECL-OR-SHORTHAND FORK (2026-11-25):
            a decl-shaped statement — `x Amt = e` (`T name`), `p^ Amt = e`
            (`T^ name`), `Ns:g Amt = e`, `const c Amt = e` — is also the
            shorthand, and only names tell them apart (the decl needs its lead
            to be a TYPE, the shorthand needs it not to be one), so
            parseDeclOrConvShorthand parses BOTH readings with the same rewind.
            One parses -> that one (`arr[i] Amt = e`: a sized dim on a decl's
            type is a grammar error); neither -> the decl, re-parsed for its
            diagnostics; both, same end token -> a kAssignStmt flagged
            ambiguous_decl [decl, shorthand]. Resolve's
            settleDeclOrConvShorthand keeps one at the HEAD of every scope
            (resolveFunctionBody and resolveStmtList, before relocation, the
            local-class and const pre-passes): the lead names a type -> the
            decl; else the conv type names a type -> the shorthand; else the
            decl (its diagnostic). A class / alias / enum defined in the same
            scope is matched by name (not yet registered there). ONE
            decl-gate carve-out: `v Vec<int> = e` — `ident ident` whose SECOND
            ident carries a type-arg group whose closer is followed by `=` —
            routes to the shorthand, since a declared NAME never carries
            type-args. The decl-init slot (`decl-type name conv-type = expr`)
            takes ident / alias / qualified / class conv types (no collision —
            the decl's own type+name are already consumed);
            the POINTER CAST SHORTHAND `ptr Ptr = qtr;` (canon
            test/pointer/cast.sl) rides the same three slots: when a
            shorthand link's target strips to a reference / iterator,
            parseConvertChain(shorthand=true) builds the kCastExpr `<Ptr> qtr`
            instead of a kConvertExpr (per link, so `p A^ = void^ = q` is
            `<A^> <void^> q`) — the ordinary cast rules apply in classify, no
            loophole; the long form `(T^ = e)` keeps its conversion error. A
            SECOND decl-gate carve-out: `ident ident[:seg]*` then a suffix run
            holding a `^` / EMPTY `[]`, then `=` (`p Node^ = q`) routes to the
            shorthand — a declared name carries only SIZED dims, so
            `x Amt[3] = e` stays a decl. `p T^= q` (no space) lexes `^=`;
            alias,
            namespace decl, 0/1/N-arg call possibly qualified, bare inc/dec,
            return, if/else, while + post-condition do-while, the long-form for,
            the RANGED for, and the ENUM for — a qualified name leading a statement
            routes through one parseNameLedStmt); each for varlist head is parsed
            by parseForVarHead as `[type] name` — the var TYPE is optional, and a
            TYPELESS var (the lead is neither a primitive type-start nor a qualified
            typed-decl shape) is inferred / reused at resolve. The for forms then
            dispatch on what follows the `[type] var`: ':' then an operand, then
            '..' -> ranged form (`for (var : start .. [cmp] end [op step]) {body}`,
            cmp `< <= > >= !=` default `<`, op `+ - * / << >>`; an omitted step
            is `-1` under `>` / `>=`, else `+1` — grammar sets the node's op and
            leaves the step child null, meaning magnitude 1 (lowerForRanged mints it
            char- or float-kinded to match the loop var). The
            operands are unary-expressions; `==` and `% & | ^ && || ^^` are
            rejected here as invalid range comparator / step operators), emitted as
            a kForRangedStmt that survives to desugar (which lowers it to a
            kForLongStmt, minting `_$end`/`_$step`; the `..` token rides along for
            the empty-range check); ':' then a bare identifier -> ENUM form (`for
            (var : Enum) {body}`) parsed as a kForEnumStmt (resolve dispatches it,
            below);
            anything else is the long form's varlist. parseSwitchStmt parses
            `switch (value) { clause... }` into a kSwitchStmt
            (children[0]=scrutinee, [1..]=kCaseClause); the value is required.
            There is NO `case` keyword: a clause is a LABEL-LIST + a mandatory
            `{ }` body block + an optional trailing `continue;` —
            `label (: label)* : { body } [continue;]`. parseCaseClause stores the
            labels as children[0..n-2] (each a const-expr; null = a `default`
            label, mixable into the list) and the body block as children.back();
            a trailing `continue;` is recorded as clause.text == "continue" (a
            fall-through into the next clause). Each label is parsed under the
            `case_label_` flag so a qualified enum-member label (`Dir:N:`)
            resolves its trailing `:` as the terminator, not a qualifier
            (parseQualifiedNameCaseLabel scans the maximal `:`-chain; the body is
            always `{`-led so a single qualified label needs no rewind). Inside a
            label a `:` joins the next name only when that name ABUTS it (same
            line, no gap); a space or newline after the `:` terminates the
            label, so stacked name labels (`kA:` newline `kB: { }`,
            `Dir:E: Dir:W: { }`) stay separate. A token
            after a label's `:` that cannot begin another label and is not `{`
            reports "Expected '{' to open the clause body." A loop carries an
            optional `:label` (parseOptionalLabel)
            right after its body `}` — for a do-while between the body and the
            `(cond)`, elsewhere with a required trailing `;`; labels are on loops
            only (a `:name` after a switch is a parse error). break / continue take
            an optional argument — an integer (stored in `text`, the Nth loop) or a
            name (in `name` — an identifier, or the `for`/`while` keyword default).
            `void;` (kVoid immediately followed by `;` — unambiguous, no other
            `void`-led shape continues with a semicolon) parses to kVoidStmt, the
            no-op reachability marker; the arm sits in the STATEMENT dispatcher
            only, so every non-runtime block (class / switch-clause-list / import /
            namespace / global-group / template body) rejects it naturally.
            expressions
            across the full C precedence ladder (literals + ident, unary
            `! ~ + -`, the `<Type^>` pointer cast (a prefix unary — a leading
            `<` is unambiguous since binary `<` only sits between operands; the
            target spelling rides on return_type, the operand is another unary so
            casts chain right-to-left), the `(Type = expr)` value conversion
            (kConvertExpr — a type-keyword right after `(` opens it; ONE
            lookahead [looksLikeConvTarget, factored from the former
            looksLikeTupleConvTarget + looksLikeIdentConvTarget] opens a
            tuple-led target `((...)...)` OR an identifier-led target
            [a `::`(global)/`:`(member)-qualified class/alias name — user-named /
            namespaced targets — each segment may carry a type-arg group, so a
            TEMPLATE INSTANCE (`Vec<int>`, `Kit<int>:Sub`) is a target too], by
            a lead that is either a balanced `(...)` or
            a qualified name, then any type-suffix chain `^`/`[]`/`[N]`, matched
            if the next token is `=`;
            parseConvertChain parses the target onto return_type and recurses
            for chain links `(A = B = expr)`, right-to-left, no inner parens —
            an interior link may be IDENTIFIER-led too (`(Wrap = Amt = 9)`),
            recognized by the same looksLikeConvTarget in the operand slot [safe:
            no EXPRESSION operand puts a top-level `=` after a type-shaped lead];
            parseConvertChain is also the parse behind the statement-level
            conversion SHORTHAND `lvalue type = expr;`, above),
            prefix/postfix ++/--, full binary set
            arith/bitwise/shift/comparison/logical, parens, postfix-call on
            a bare ident, and the `##` stringify macros in parsePrimary's
            kHashHash arm — ##file / ##line / ##func / ##name(x) (raw lexed
            token text, scanned to the matching ')' by bracket depth) /
            ##date / ##time / ##type(x) (a kStringifyType node, child = the
            operand, lowered to a kStringLiteral in classify), sizeof(...) (a
            kSizeofExpr — a type operand [paren content starts with a type keyword
            or `const` / `mutable`; a `(`-led operand whose first token past its
            `(`s is one of those is read as a TYPE speculatively — kept only if it
            parses clean and ends at sizeof's `)`, else rewound to the expression
            path, so `(int = x)` stays a conversion; a NAME-led tuple type
            `(Pod,int)` is not supported] rides on return_type, else the operand is parsed as an expression for
            resolve to dispatch on; lowered to an intptr literal in constfold or
            classify), and new(...) (a kNewExpr — `new`, an optional `(addr)`
            placement prefix [newParenStartsPlacement disambiguates a `(`-led ELEMENT
            type (tuple `(int,int)`, grouped `(const int)^`) from a placement address
            by the token AFTER the balanced `(...)`: a type-start => placement, else
            the `(...)` is the element], the element type [the ONE parseType with
            TopDim::StopBeforeSized — ANY variable type, stopping before the trailing
            sized `[n]` which is the runtime alloc count], an optional `[n]` count
            [plus further `[d]` dims that are the element's trailing dims — multi-dim
            `new int[n][2][2]`], an optional `(args)` ctor tuple; children[0]=count-or-
            null, [1]=addr-or-null, [2]=ctor-args-or-null)). `delete p;` is
            a statement (kDeleteStmt). PLACEMENT new is ALSO a statement
            (parseNewStmt -> a kExprStmt wrapping the kNewExpr): `new(ptr) T;`
            runs for the ctor side effect, the value (the addr already in
            hand) discarded — a container's construct path needs exactly this
            spelling. ONLY the placement form: bare `new T;` rejects ("a
            discarded allocation would leak"). Stamps (file_id, tok)
            on every node for source
            attribution. A HEADER HOLDS DECLARATIONS ONLY: a body parsed out of
            an imported file (rejectBodyInHeader, called at each of the two sites
            that consume a `{` — parseFunctionDef and parseClassDef's ctor/dtor
            loop) is rejected. The rule bites exactly where a declaration and its
            definition are SEPARABLE — function / method / hook / operator; a
            const / enum / alias is not separable (its declaration IS its
            definition) and passes through, which is most of what a header is for.
            It is checked HERE, in the parser, because it is a question about
            AUTHOR code: by resolve the tree also holds SYNTHESIZED definitions
            (the default ctor/dtor/copy/move/swap) minted with the class's file_id
            — i.e. the header's — and no later stage could tell those from a body
            someone typed there. No identifier resolution, no scope tracking,
            no type inference, no literal folding — all deferred to
            later stages. Errors are single-shot ("expected '...'") with
            caret at the offending token; sets fatal + early-returns
            up the call chain.
  resolve   parse tree -> annotated parse tree. Builds the symbol table
            (parse::Entry vector on parse::Tree) and resolves every
            identifier-use to a resolved_entry_id. Pushes/pops frames at
            scope-opening nodes (program, function-body today; block /
            class as Phase 2+ land). Pass 1a collects
            program-scope entries (Functions + Consts) without walking
            init expressions; pass 1b-enum + pass 1b walk file-scope enum
            member inits then const init rhs (so globals can reference each
            other regardless of decl order); pass 2 walks function bodies. Owns type aliases: a
            pass-1a-alias pre-sweep registers file-scope `alias` decls as
            kAlias entries; resolveTypeRef substitutes an alias chain to
            its underlying (cycle-detected, structurally over the interned type
            handle), and resolveDeclType rewrites every
            declared / return / parameter spelling in place before validating
            it (widen::isKnownType) — so downstream stages see only underlying
            types and aliases never reach the ast. requireKnownType also rejects
            `void` with an iterator/array suffix (`void[]`, `void[N]`): void has
            no stride, so a void pointer must be a reference (`void^`), and
            — THE VISIBILITY RULE — a class whose declaring file is private
            HERE, which neither resolveName nor isKnownType can reject (the
            layout is in tree.classes either way). Every name lookup runs
            through entryVisible against Tree::access_file, which an
            AccessFileScope maintains at each node-taking entry point and
            which the template snapshot carries, so a cloned library body
            keeps its own file's visibility inside a consumer's TU;
            reportPrivateImport then says PRIVATE rather than "unknown". A
            kCastExpr's target type runs through the same resolveDeclType, so a
            cast inherits alias substitution and the void/unknown-type checks; a
            kConvertExpr's target rides the same path (operand resolved as a read,
            target alias-resolved + seg-tok carets). Whenever resolveDeclType erases
            a NAMED type to a different underlying (at a local-var decl site or the
            param pass-1 site), the as-declared alias/enum spelling is stashed in a
            parallel alias_label channel (parse::Entry.alias_label) for ##type to
            report — slids_type stays the erased underlying, so codegen never sees
            a name. A namespace-qualified type
            spelling (`Space:Dir`) resolves via resolveQualifiedType (the lead
            segments walk the shared ns chain, the leaf must be a type) before
            any downstream stage; the cycle-vs-resolution-failure suppression
            flag is named `reported`. A bad segment carets the OFFENDING SEGMENT
            (not the whole type position): parseType captures per-segment tokens
            onto Node.return_type_seg_toks, threaded as a defaulted seg_toks param
            through resolveDeclType -> resolveTypeRef -> resolveQualifiedType
            and wired at the var-decl declared-type + cast-target sites (a
            flat-tok fallback covers the sites that don't pass it yet).
            Owns the `##type` operand dispatch: the kStringifyType arm looks up
            the operand (resolveName for a bare name / resolveQualifiedRef for a
            qualified one — both return the entry for ANY kind, erroring only on
            a missing name) and branches on entry kind. A TYPE-NAME operand (a
            kAlias, or an enum's kNamespace type facet) resolves its entry's type
            through resolveTypeRef and deep-strips to the underlying, stamped on
            return_type (so `##type(Integer)` / `##type(Space:Dir)` -> the
            underlying); a VALUE operand (kConst /
            kLocalVar) takes the value path; neither is rejected ("'X' is not a
            value or an alias." undefined / "'X' is a <namespace|function>, not a
            value or an alias."). registerEnumMembers also stamps each NAMED-enum
            member's alias_label with the enum name (an anonymous enum has no name
            -> no label -> bare `const int`), so `##type(Enum:member)` reads
            `const Enum`. Integer/char enums auto-increment (C rules); a FLOAT
            underlying (detected STRUCTURALLY via classify(deepStrip), so a float
            ALIAS counts) cannot auto-increment -- a member with no explicit value is
            rejected ("Enum member 'X' of a float type requires an explicit value.").
            The underlying-type "Unknown type" diagnostic carets the TYPE NAME, not the
            `enum` keyword (grammar points the enum node's tok at the underlying token,
            which is the only thing that reads it). The kSizeofExpr arm shares that type-vs-value dispatch: a
            type operand (return_type from grammar) is alias-resolved + validated;
            an ident naming a type stamps the underlying on return_type; any other
            ident / expression is resolved as a value in an UNEVALUATED context
            (sizeof / ##type read only the type — resolveExpr's `unevaluated` flag
            suppresses use-before-init but keeps the read-mark, propagated through
            arith / index / deref operands; no definite-assignment required). kNewExpr
            alias-resolves + validates the element type (resolveDeclType) and
            resolves the size / placement-address sub-expressions as value reads.
            kDeleteStmt resolves its operand as a read (you can't delete an
            uninitialized pointer); the operand is ANY pointer expression (classify
            checks the pointer type). An UNRESOLVED ident / wrong-kind name is
            reported by resolveExpr / classify.
            Owns namespaces: a kNamespace entry has a persistent frame
            identity that reopens reuse; members ride the enclosing lexical
            lifetime, tagged by owning namespace. Bare lookup walks the open-
            namespace chain (siblings + enclosing namespaces + `alias Ns;`
            imports) then the lexical scope — qualifiers always optional, `::`
            names the global root and only defeats a shadow. A BODY LOCAL
            (local, param, field, nested fn — lexical, not file scope) is
            checked FIRST and shadows every member (2026-10-22). A file-scope
            `alias Ns;` is pushed right after the NAME phase, before any type
            resolves, so field / signature types see it. An UNQUALIFIED call to
            a file-scope or namespace function ranks ONE overload set across
            every scope holding the name bare-visible (open namespace frames +
            file scope): resolve stamps Node::overload_frames (-1 = file scope)
            when 2+ contribute; classifyCall gathers their union. A namespace
            is a full scope: overloads (merged by resolved signature in the
            TYPES phase), in-scope global types, member type sets (kTypeSet;
            qualified `T=Space:Set` via lookupAliasTemplateEntry). Qualified names
            (`A:B:C`, leading `::`) resolve through one shared chain walker
            (refs, inline member decls, bare aliases word identically), each
            diagnostic careting the offending segment. A bare name matching
            members of two different open namespaces / enums is "ambiguous"
            (notes at both decls).
            ENUM CONTEXT (LANDED 2026-09-17; canon enum.sl "simplified enums in
            context"): a bare member name that resolves to NOTHING else is looked
            up once more in the enum the TARGET is typed with, immediately
            before the "needs a namespace qualifier" diagnostic (the kIdentExpr
            arm) — fallback ONLY, so nothing that resolved before changes
            meaning, and `int x = kMix;` still needs its qualifier or an
            `alias Enum;`. DIAGNOSTICS (2026-12-29): a bare name that is some
            enum's member (enumMemberExists) reports "Enum member 'kMix' needs
            a namespace qualifier when used out of context."; any other
            namespace member keeps "'X' needs a namespace qualifier.". When the
            context is missing because a call names a METHOD ITS CLASS DOES NOT
            HAVE, the member is not the error: reportMissingMethod says "Class
            'C' has no method 'm'." instead, at a comparison (either operand),
            a switch (once, not per label) and the call's own arguments. It
            fires only where a bare member would have failed (isBareEnumMember);
            every other missing method is still classify's report.
            Sites (each sets tree.ctx_enum_frame around its rhs
            through the scoped EnumContext guard): a typed decl's init, an
            assignment to an enum-typed variable, a parameter default, a field
            default, `return member;` (tree.ctx_ret_enum, set per
            resolveFunctionBody from the declared return type), a switch's
            labels off its scrutinee (2026-12-01: peekEnumFrame on the scrutinee
            BEFORE it resolves — a variable, a bare class FIELD, `obj.f`, `p^.f`,
            `arr[i]`, a call; read after resolving, a bare field had already
            lowered to `_$recv^.field` and lent nothing), either side of a
            comparison (each operand's enum is PEEKED without resolving, then
            each side resolves under the other's — peekEnumFrame: a bare
            local / global / const / FIELD entry, or a field / deref / index
            lvalue, a CALL, or a CAST / CONVERSION through peekIterableType,
            the same peek a store reads), and a STORE (2026-10-16:
            storeEnumFrame peeks the target's type through peekIterableType —
            a field store `obj.f = kC` / `p^.f = kC` reads the field's declared
            type off the class layout — walking the BASE CHAIN (baseTypeOf) when
            the receiver's class doesn't declare it (2026-10-19), so an INHERITED
            field reads in context through a derived receiver; a bare `f = kC` in a method after its
            self.f rewrite; also `ref^ = kC` and `arr[i] = kC`). The enum is read off the
            declared TYPE: an enum-typed declaration keeps its type as a
            transparent kAlias node named after the enum over the underlying
            (what ##type(var) reports), so enumFrameForType peels alias layers
            and enumFrameForLabel resolves each spelling (`Lang`, `Geo:Dir`)
            to its kNamespace facet's frame. TEMPLATES (2026-10-18): inside a
            class-template flavor the label carries the flavor
            (`Box<int>:Color`), so the label splits on colons OUTSIDE a
            type-argument list (`Kit<Geo:Dir>:Color`), a leading `<` segment
            resolves through flavorEntryForSegment (live name, else any
            flavor entry of that exact name — a use site outside the minting
            scope; quiet, never mints), and later segments use
            findMemberLiveOrInstance. A `<` segment past the first gives no
            context. Same-spelled flavors minted in two scopes: the live one
            wins, else the first entry found. An INFERRED variable initialized
            from a member ref (`l = Lang:kC;`) gets Entry::enum_frame stamped
            (stampInferredEnum) so a later `l = kSlids;` reads in context; one
            inferred from a STRUCTURAL init gets Entry::peek_type stamped
            (stampInferredPeekType: a single-object `new T` -> T^; an
            unqualified name / field / deref / index / address-of / call / cast /
            conversion -> its peekIterableType; a CLASS index peeks op[]'s
            unanimous declared return, a returned reference naming the element —
            peekMethodReturn, shared with peekCallReturn; the index's own type
            never matters) — peekIterableType falls back to it while
            slids_type is empty, so `p = parent_; p^.f = kC;` reads in
            context, and entryEnumFrame falls back to it too, so `l2 = lang;
            l2 = kC;` does. CALLS (2026-10-16): every enum-context peek passes
            peek_calls=true, routing `f(args)` / `recv.m(args)` (a method-call
            expression is a kMethodCallStmt node) to peekCallReturn — QUIET;
            the unqualified free name's overloads (same frame + owner) or the
            method's overloads across classAndBaseFrames of the PEEKED
            receiver — and unanimousReturn answers only when every overload
            DECLARES the same return type (no template). So `a = g^.left();
            a^.color() != kRed` reads in context; a call to overloads that
            disagree keeps the qualifier. CALL ARGUMENTS (2026-12-04): the
            parameter is picked by classify's ranking, so the context comes
            from the CANDIDATES instead — resolveCallArgs, fed by the three
            call paths (resolveUserCall's free call: the callee's same-name
            overloads in its frame + every overload_frames scope; its bare-
            method rewrite and resolveMethodCallArgs for `recv.m(args)`:
            methodCandidates across classAndBaseFrames of the callee's class /
            the PEEKED receiver, offset 1 past the receiver param). Candidates
            whose parameter count fits the call vote per position: a bare
            name resolving to nothing is looked up in each distinct param enum
            — exactly one having the member resolves it (MEMBERSHIP), two or
            more report "'kX' is ambiguous ... Qualify it."; any other argument
            is in context when exactly one enum is in play. Templates are no
            candidates; constructions (`Class(args)`, `new`) and the
            `Base:m()` bypass are not sites. The
            for-iterable dispatch peeks WITHOUT peek_calls (its kCallExpr arm
            is unchanged). CASTS (2026-10-20): under peek_calls a `<T^> p` /
            `(T = x)` peeks its SPELLED target type (`<const>` / `<mutable>`
            spell none — they peek the operand), so `lf = <NodeIter> left_;
            lf^.color_ == kRed` and `(<It> p)^.color_ == kRed` read in context.
            A comparison peeks BEFORE its operands resolve, so the spelling may
            still be an unresolved alias: peekSpelledType follows bare alias /
            class names through pointer / iterator / array / const layers
            QUIETLY (no diagnostic, never instantiates); a qualified or
            template spelling stays as written and lends no context. Resolve is the
            stage because members are consts constfold substitutes right after
            (switch labels and folded inits depend on that).
            Owns enums: `enum [type] [Name] ( members )` lowers here (not
            desugar — members must be kConst by constfold). Named -> a
            kNamespace whose slids_type carries the underlying (the name
            doubles as a transparent type alias) + kConst members; anonymous
            -> bare kConst members in the enclosing frame. May be declared at
            file, function, or NAMESPACE scope (registerEnum takes a parent_ns;
            a named enum becomes a member of its enclosing namespace, an
            anonymous one's members do). Values auto-
            increment from 0 (int) / 0.0 (float), C rules; an explicit init
            resets the run. An implicit member is synthesized as
            clone(last-explicit-init) + offset (constfold folds it), so a
            non-literal explicit init like `kB = 1 + 2` continues correctly.
            A file-scope pass-1a-enum REGISTERS names + members (before
            namespaces / aliases); a separate pass-1b-enum RESOLVES the member
            INIT expressions later — after every file-scope entry is collected,
            with the enum's own frame open — so a member init can reference a
            file-scope const (`enum E ( e = kG )`) or a sibling member bare
            (`enum E ( a, b = a )`). A block-scope enum registers + resolves in
            one shot in the body pass (all enclosing entries already exist). A
            namespace-member enum registers in registerScopeNames (which
            registers type-introducing members — enums, nested namespaces, class
            names — before consts/functions, so a member's type may name a sibling enum
            regardless of order) and resolves inits in resolveScopeBodies.
            Definite assignment + unused locals: the body walk tracks three
            per-function entry-id sets (initialized_locals, read_locals,
            body_locals; all id-keyed, no names). A kLocalVar read before it is
            written → "Use of uninitialized variable 'x'." (params are seeded
            initialized; a decl-with-init or assignment marks written; rhs
            resolves before the mark so `x = x` fires). INFERRED-INIT promotion:
            an assign to a truly-undeclared name (!isQualified && resolveName < 0,
            so a reassign or a wrong-kind target falls through to the normal assign
            path) creates a fresh kLocalVar with empty slids_type, rewrites the
            kAssignStmt to a kVarDeclStmt, resolves the rhs (so `x = x` reads x
            uninitialized), and marks it initialized — the type is left for classify
            to infer + write back. A TYPELESS const (`const name = expr`, empty
            declared type) skips resolveDeclType in both the function-body const
            pre-pass and the main kVarDeclStmt arm (constfold infers a foldable
            SCALAR's type; a non-scalar rhs is deferred to classify, which routes it
            to a kLocalVar + deepConst const variable).
            An end-of-body sweep
            then reports any body-declared local never read: "Unused local
            variable 'x'." if never written, else "Local variable 'x' set but
            never used."; gated on hasErrors so a use-before-init or dup
            diagnostic isn't trailed by a spurious unused report. ARRAYS and TUPLES
            (in-place aggregates — isInPlaceAggregate) use a separate MAY-set
            (assigned_arrays): such an aggregate can't be fully initialized in one
            statement and a fill loop's element writes wouldn't survive the must-
            set's loop join, so a SLOT/element write assigns the WHOLE aggregate
            (monotonic, never rolled back) and a read requires only SOME earlier
            write — in assigned_arrays (a slot write) OR initialized_locals (a
            whole-value `=` init; arrays route their init to the former, tuples to
            the latter). Reading before ANY write still errors; a `^arr[i]`
            address-of marks it assigned, as does a bare local ARRAY call argument
            (it decays to a pointer) when every candidate that fits the call
            (resolveCallArgs) declares that param `mutable` — Entry::param_mutables,
            parallel to param_types, recorded at registration because resolve runs
            before mungeParamTypes consts the non-mutable pointees; a non-mutable
            param only reads through it, so the read check stays. An iterator-base store (`it[i]=v`)
            READS the iterator (the pointer is dereferenced), not writes it. An
            augmented assign is a read-modify-write, so resolve read-marks the
            lvalue chain's base local (markLvalueBaseRead) — a bare `x += v`, a
            deref `p^ += v`, and an index `a[i] += v` all count the target as used
            for the sweep (resolveStoreTarget alone marks only the write side).
            A SUBSTITUTED const (foldable scalar) and params are exempt (substituted
            away / not in body_locals); a const VARIABLE (non-scalar) is a real local
            and IS swept. Control-flow joins are modeled by a Completion
            { Normal, Abrupt } that resolveStmt RETURNS: return / break / continue
            are Abrupt, everything else Normal.
            resolveStmtList threads it over a statement list — a statement after
            an Abrupt sibling is "Unreachable statement." (2A, with a note
            suggesting the `void;` suppression) and the dead tail
            is skipped (it declares no locals); both the function body and every
            block walk through resolveStmtList. A top-level `void;` statement
            (kVoidStmt — the no-op reachability marker, canon test/flow/void.sl)
            anywhere in the SAME list suppresses the 2A report: the tail is then
            resolved like live code (locals declared — the unused sweep and DA
            apply to it unchanged) and each tail statement is marked
            Node.dead_code so desugar's copyNode drops it (codegen must never
            emit an instruction after a terminator). Definitions are never
            marked — a def is not executable code, and a live call above the
            `return` may target one; both classify's and codegen's endsInReturn
            therefore decide trailing-return correctness at the last EXECUTABLE
            statement (skipping `void;`, dead_code statements, and defs). A kBlockStmt `{ stmts }` opens
            a nested frame: initialized_locals + read_locals FLOW THROUGH (scoped,
            not isolated — an assign/read inside a block affects the enclosing
            local), only body_locals is save/restored so the unused sweep
            (shared sweepUnusedLocals) runs per-block at block exit; a block is
            Abrupt iff its statement list is. Shadowing is allowed (inner masks
            outer via innermost-first lookup, restored on pop). A kIfStmt joins
            definite-assignment at the merge: snapshot the init-set S, resolve
            each arm from S, intersect the arms' out-sets — an Abrupt arm
            contributes the universal set (dropped from the ∩), a missing else
            contributes S unchanged (so an else-less if never adds an init); the
            if is Abrupt iff it has an else and both arms are. read_locals never
            joins (monotonic union — a read on any path is a use). Trailing-return
            correctness (classify) recurses into a trailing block and a trailing
            if/else whose arms both return (endsInReturn / endsInReturnNode).

            NESTED FUNCTIONS ARE SCOPED, NOT TOP-LEVEL-ONLY. resolveStmtList runs
            THREE pre-passes per SCOPE, in this order: relocateOutOfLineMembers,
            registerLocalClasses, registerNestedFunctions — then the statements —
            then resolveNestedFunctionBodies. (relocateOutOfLineMembers takes a
            runtime_scope flag, true HERE and in resolveFunctionBody and nowhere
            else: it is what turns a non-local target from a per-segment error into
            a REFINEMENT — see readme-classes.txt. The scope's usurper map is pushed
            between registerLocalClasses and registerNestedFunctions, and popped by
            an RAII guard so the first-error return path cannot leak it.) So a nested
            function may be declared in
            ANY scope of its host (the body's top level, a bare block, an if-arm, a
            loop body, a switch case). It lives in the frame it is WRITTEN in:
            visible there INCLUDING before its own definition (the signature
            pre-pass), gone when the scope closes, and it captures that scope's
            locals. Two same-named nested functions in disjoint if/else arms are NOT
            a duplicate — different frames. The BODY pass runs after the scope's
            statements with the frame still OPEN, so a nested function may reference
            any local of its scope declared anywhere in it (FORWARD capture); it also
            runs on the ABRUPT path (a definition after a `return` is unreachable
            CODE, but its body must still resolve or classify meets an unstamped
            ident). Classes register BEFORE functions so a signature may name a
            scope-local class. Deep nesting is rejected via capture_floor >= 0 ("am I
            inside a nested function's body"), which catches an inner function hidden
            in a block too. Captures are SOUND at any depth: a capture is the host
            alloca's ADDRESS, every alloca lives in the ONE function frame, and the
            function can only be CALLED from inside the scope where its captures are
            live. A METHOD / OPERATOR / ctor / dtor IS a kFunctionDef and takes this
            same path, so a function nests in any of them; a nested function inside a
            method INHERITS `self` if it needs it (a bare field name rewrites to
            `self.field`, and `self` is an ordinary local of the method's frame, so
            both capture like any other host local). Canon test/function/nested_fn.sl.
            WHAT CAPTURES: noteCapture runs at every host-local touch in the body — a
            read (resolveExpr), a bare-name write (resolveAssignTarget), and a store
            THROUGH the local (resolveStoreTarget: `arr[i] = v`, `v[i] += x`, which
            classify may rewrite to `^v`'s op[] + op+=). A missed site leaves the
            nested function without the address (codegen asserts "not in SymTab").
            DEFINITE ASSIGNMENT: inside the body a captured local is never DA-checked
            (read, bare-name `x += v`); each HOST-level call is checked instead
            (nested_call_checks) against the set state there — initialized_locals
            UNION assigned_arrays (an array/tuple set by slot counts, the read
            path's rule).
            [Both pre-passes used to scan a function body's DIRECT children only — a
            block-nested function was then never registered: calling it said "Unknown
            function", and NOT calling it left its body entirely unresolved and
            CRASHED classify on an unstamped identifier. Fixed 2026-07-12.]
            Loops: a kWhileStmt (pre-condition) is possibly-zero — condition + body
            resolve from S and the post-loop set is S again (body inits don't
            escape); normally Normal. EXCEPTION (3B revisited): a syntactically-
            constant-true condition (a bool/int/uint/char literal, incl. the
            synthesized empty `()`; condIsConstTrue) with no break targeting the
            loop (loop-frame break_seen false) is NON-COMPLETING — it returns Abrupt
            (so 2A flags its after-code unreachable) and sets Node.non_completing
            (classify reads it for return-correctness, codegen for the `unreachable`
            exit). A named-const-true condition isn't caught (resolve predates
            constfold). A kDoWhileStmt (post-condition, `while { body } (cond);`)
            runs the body once so its inits DO escape: resolve the body from S,
            check the condition's reads against body-out ∩ continue_accum, and set
            after = that ∩ break_accum (the same constant-true non-completing rule
            applies).
            break / continue are Abrupt; each resolves a TARGET frame by its
            argument — NAMED (`break name;` → nearest loop whose label matches; the
            label is the explicit `:name` or the keyword default for/while; switches
            carry none; innermost wins, shadowing allowed), NUMBERED (`break N;` →
            the Nth enclosing LOOP outward; N>=1), or naked (nearest enclosing
            loop) — switch is fully TRANSPARENT to both break and continue (it
            pushes no loop_stack frame and is not a break target), so a naked break
            and `break 1;` are equivalent inside a switch — and folds the current
            init-set into THAT frame's
            break/continue accumulator (∩, top-seeded via a `seen` flag; a do-while
            / for consume them, a pre-condition while ignores them). It stamps
            Node.loop_levels = hops outward to the target for codegen. NO flavor of
            break/continue is allowed directly in a for-update clause (the
            in_for_update + for_update_floor guard fires first). Errors: count <1 /
            exceeds nesting (caret on the count literal), no enclosing loop labeled
            <name>, "A 'break'/'continue' statement must be inside a loop."
            A kForLongStmt
            (long-form `for (varlist) (cond) {update} {body}`; the canonical for
            node — other for shapes desugar to it) opens ONE for-scope holding the
            varlist, with the update and body as sibling nested blocks (3 frames;
            the body may shadow a for-var — normal lexical scoping, one rule for
            all four for shapes). A TYPELESS varlist decl (empty return_type) needs
            an initializer: WITH one it becomes a kAssignStmt routed through the ONE
            declarator funnel (registerDeclarator DeclareOrReuse — reuse an in-scope
            assignable variable, else a fresh inferred-init local; a non-assignable
            target rejects "Cannot assign to <noun> '<x>'." exactly as an assignment
            would); with NO init it is a structural error "A variable declaration
            needs an explicit type or an initializer." — independent of what the name
            resolves to (`int x; for (x)` still errors; a varlist slot may not be a
            bare touch). Resolved body-then-update
            (execution order): cond reads from the post-varlist set S'; the body
            resolves from S' (break/continue target the for); the update is checked
            against body-out ∩ continue_accum (so it sees body-assigned vars but not
            ones a continue skipped). after = S' (the varlist inits run once
            unconditionally, so they ESCAPE — a reused enclosing var is observable
            after the loop; the possibly-zero body/update inits do not escape). The
            update may not
            break / continue / return — resolved under in_for_update +
            for_update_floor: a break/continue at the update's own loop-depth or
            any return in the update errors ("A '<kw>' statement is not allowed in
            a for-loop update clause."), while a loop nested in the update gives
            its own legal break/continue target. A kForEnumStmt (`for (var : iter)
            {body}`) is the colon-form CARRIER: resolve DISPATCHES on the iterable —
            an array/tuple local (or a tuple literal / `ref^` / call) is UNDERSTOOD
            here (understandForArray / understandForTuple register the loop var,
            resolve the body + DA, validate) and RETAGGED kForArrayStmt /
            kForTupleStmt for desugar to lower [a TYPELESS CONST iterable — still
            kConst/kNoType at resolve — routes as a deferred tuple like a typeless
            local; classify flips the const and validates]; a CLASS iterable (a var, `ptr^`, a
            construction, a call — any type that is a kSlid) is LOWERED HERE by
            understandForClass into a kForLongStmt over the class's protocol methods
            (size/op[] or begin/end/next) and re-resolved, so classify infers the
            synthesized method calls [a call minted in desugar is never classified —
            hence lower-at-resolve, not retag-for-desugar]. EVERY SOURCE of an
            iterable routes through ONE expression dispatch (the dispatchIterExpr
            lambda in the kForEnumStmt arm): a non-ident expression peeks its type
            (peekIterableType — idents [local / global / const / field entries;
            an inferred local with no type yet peeks Entry::peek_type],
            derefs, indexes, calls, and FIELD CHAINS `base.f` off the class
            layout, reading through one pointer level for `self` / a convention
            param) and routes on the form; a BARE FIELD name lowers first through
            lowerFieldRef (ident -> `_$recv^.field`, the one field-access funnel)
            and then dispatches as the member expression it now is, typed by its
            kField entry. The in-place-vs-spill decision is parse::iterableIsLvalue
            — a var / deref / index / a field chain ROOTED in one is storage
            (iterated in place; a by-ref write lands in the object), everything
            else spills once to a for-scope temp — shared by the dispatch,
            understandForClass's spill_recv, and desugar's lowerForTuple
            re-derivation, so the stages cannot disagree (a member iterable that
            spilled used to lose its by-ref writes silently). A SIZED-ARRAY PARAM
            (`int a[3]`) iterates: bodies resolve pre-munge (the entry still reads
            `int[3]`), so understandForArray applies the munge's promise itself —
            Entry.param_mutable, stamped at registration, consts the element for a
            non-mutable param (a by-ref write hits the wall; a declared plain `T^`
            mismatches) — and desugar's lowerForArray reads the shape through the
            munged pointer-to-array (codegen's emitElementAddr already indexes
            through it; classify's for-array narrow check reads through it too).
            CONST FLOW for a DECLARED by-ref head: a const element keeps its const
            through the reference — a declared plain `T^` over `const T` elements
            mismatches (for-array at resolve, for-tuple in classify's
            kForTupleStmt arm — the rule the `ref^ :` reuse check always
            enforced). INFERRED CONTAINERS (2026-10-24): a typeless local
            iterable whose peek_type is a class routes to understandForClass (a
            by-value local, const dropped), and the expression forms ride the
            peek's address-of / class-index arms — `w = v`, `q = ^v; q^`,
            `grid[i]`, `r = grid[0]` all lower here. ONE LIMIT: a class whose
            type resolve cannot peek (a construction init `b = C()`, a slot of a
            typeless tuple, a call whose overloads disagree) cannot be understood
            — for-class lowers at resolve — and rejects with "The class type
            ('C') of the for-loop container cannot be inferred." plus a note
            "'b' is defined here." naming the typeless local (Entry::inferred) at
            the ROOT of the container — walked through deref / address-of / field
            / index BASES — when there is one.
            The INFER-AS-REFERENCE
            head `for (name^ : iter)` (Node.infer_ref, parsed as `IDENT ^ :`) makes
            the typeless loop var bind each element's ADDRESS: for-array forces
            by-ref `Elem^` (a const element rides into the pointee), and REUSE is
            legal only for an enclosing `Elem^` / `(const Elem)^` — a primitive /
            iterator / const-dropping reference of the same name rejects, never
            silently shadows (for-array checks a local at resolve; fields and
            for-tuple in classify's checkForBinding); for-class it
            selects the reference interpretation (readme-classes.txt); a RANGE or
            an ENUM yields values, so `ref^ :` rejects there. A real enum (a kNamespace with an
            underlying type) is rebuilt as a kForRangedStmt over the enum's
            first..last DEFINED members — find the first/last kConst members by id
            (definition) order in its ns_frame, build `for (var : Enum:first .. <=
            Enum:last) {body}` (members referenced by qualified name → normal
            resolve/constfold fills their values), tagged range-derived so a
            descending/empty enum (first > last) trips the empty-range "Invalid
            range." check on the enum name; then resolved through the RANGED path
            (lowered in desugar, so its `_$end` is minted fresh — no clobber across
            nested typeless enum loops). A kSwitchStmt resolves
            the scrutinee, then each clause's labels and its body from the entry
            set S (any clause is a direct dispatch target, so direct entry is the
            weakest join input). NO switch frame is pushed (switch is transparent
            to break/continue). There is NO implicit fall-through: a clause that
            completes Normally is an EXIT path unless it carries a trailing
            continue (clause.text == "continue") into a non-last clause — a
            continue on the LAST clause falls off the bottom and exits. The
            after-set is the ∩ over those exit paths plus — default-less / empty —
            the no-match path = S; a switch with a default and no exit path is
            Abrupt. An empty
            condition (`if ()` / `while ()` / `while {} ()` / for's `()`) is the
            always-true literal grammar synthesizes via the shared
            parseParenCondition (a slids convention "empty = true"). The loop-frame
            stack (Tree::loop_stack) is transient resolve state, id-keyed like the DA sets.
            Caches lvalue type on AugAssignStmts (s.return_type) and
            return type + param_types on CallStmts/CallExprs (one shared
            resolveUserCall) so downstream stages don't have to re-walk the
            entry table. Sharp diagnostics at the source: wrong-kind entry
            (assign / call use allowlists: only a local var is assignable,
            only a function is callable — every other kind reports
            type/constant/namespace/function and never slips through),
            duplicate decls, return-type mismatch, parameter-type mismatch,
            duplicate definition, arity mismatch, needs-qualifier /
            not-visible-from-scope / has-no-member / is-not-a-namespace for
            namespace access, and (final pass) any function declared but
            never defined — anywhere, used or not, EXCEPT one declared in an
            imported `.slh` header (Entry.is_external, stamped at registration
            from Tree.file_imported): its definition lives in another translation
            unit, linked in, so being bodyless here is not an orphan. Multi-source
            notes point at prior decls. Also decides a class's LINKAGE and
            enforces the header-class ADD ban — both in registerClassBody, the
            only place that sees every opening of a class; see readme-classes.txt
            "WHERE A CLASS IS DECLARED DECIDES ITS LINKAGE". Once every class is
            registered, checkOpaqueBaseVirtual rejects a VIRTUAL class whose base
            chain reaches an opaque class (a non-virtual one is simply computed-
            layout). It runs BEFORE the by-value acyclic walk, so it walks base
            chains only, bounded — never slots. See readme-classes.txt
            "DERIVING FROM AN OPAQUE CLASS". Owns
            the "what does this name refer to" decision; types are not
            resolve's job.
  constfold parse tree -> parse tree. Iterative post-order walker.
            Assigns nominal_type to every literal per fold.sl:16-23
            (bool=uint1, char=uint8, integer/unsigned by smallest-bit-
            tier, float by float32-round-trip). Folds unary on literal
            (rules 1a-1f; `~` is WIDTH-PRESERVING — complements within the
            operand's kind, keeping the kind incl. bool, masking to a strong
            operand's declared width or a weak literal's 64-bit computation
            width) and binary on two literals across all op families: int
            arith / bitwise (signed int64 with rule-6 overflow-to-uint64),
            int shifts (count >= width → 0; uint64 reinterpret to avoid UB),
            int comparisons (int64 path with uint64 fallback), float arith /
            shift / comparison (double + %.17g canonical text; pow2 mul/div
            lowering for float shifts). Substitutes kIdentExpr -> literal node in place
            when the resolved entry is a kConst with a captured value.
            Captures const-decl values back onto kConst entries when
            the rhs folds to a single literal — floats round through
            the declared type for precision capture (3.14 -> float32
            stored as 3.1400001049...); ints/bools/chars store rhs text
            verbatim with range validation against declared type.
            Const KIND/value model (STRONG-truncate / WEAK-widen, so a folded
            const == the same expression on VARIABLES): with ANY strong operand
            (char/bool/intptr or a typed const) emitIntResult flexes a weak literal
            into the strong partner, takes the shared widen::commonType (TypeRef),
            and TRUNCATES the value to the result width (register semantics, no
            demotion-to-flex; emitShiftResult truncates to the lhs width). Two WEAK
            operands keep the old no-width matrix (baseConstKind/promoteConstKind +
            value-widening). A strong no-common-type (int64+uint64, a >64-bit sign
            mix) is REPORTED ("No common type..."), not silently folded. Full model:
            const_truncate_model memory. strong_type on nodes / const_strong_type on
            entries carry strength; trySubstituteConst
            stamps strong_type onto a substituted literal from entry.const_strong_type
            AND carries entry.alias_label onto it (so a const's type label survives
            substitution — needed for the inferred-var case);
            tryCaptureConst infers a FOLDABLE-SCALAR typeless const's type (a strong
            rhs takes its type, a bare-literal rhs is WEAK -> weakDefaultType preferred
            spelling with the narrowest nominal kept under the hood; a non-scalar /
            unfoldable rhs is left for classify) and marks explicit-typed
            consts strong, and stamps the captured value's literal_kind from the
            DECLARED type via literalKindForType (char -> kCharLiteral, bool ->
            kBoolLiteral, float* -> kFloatLiteral, uint* -> kUintLiteral, else
            kIntLiteral) rather than the folded initializer's kind — so char/bool
            consts and `enum char`/`enum bool` members keep their declared kind.
            The capture range-check says "inferred type" for a
            typeless const, "declared type" for an explicit one. walk() returns
            early on a kStringifyType node so the ##type operand subtree is
            fold-EXEMPT (a const under ##type is not substituted to a literal before
            classify reports it). A kSizeofExpr is likewise operand-exempt and
            folds in place (tryFoldSizeof): a statically-known operand — a type
            (return_type), a string literal (length + null), nullptr, an address-of
            (always 8), or a plain ident (its declared type, via
            widen::typeByteSize) — becomes a STRONG `intptr` literal HERE, before
            const capture, so sizeof can initialize a const / feed a const
            expression. Operands needing inference (deref / index / arithmetic) and
            a slid type are left for classify.
            A `(Type = expr)` conversion (tryFoldConvert) with a LITERAL operand
            folds the same way: it computes the C-semantics result (float->int
            trunc, int->int low-N-bit reinterpret, ->bool nonzero, ->float convert)
            and emits a STRONG target-typed literal, so a conversion can initialize
            a const or size an array dimension. A non-literal / pointer operand is
            left for codegen (no compile-time pointer value).
            Iterates to a fixpoint; any kConst whose rhs never folded
            errors with "Initializer for 'X' is not a constant
            expression." (consolidated into one diagnostic with notes
            for additional affected entries when a cycle spans several
            consts). Rejects div/mod by literal zero,
            `~float`, float `& | ^`, shift with float rhs or negative
            count, constants whose value doesn't fit declared type.
            Algebraic identities (x+0 -> x) are NOT done here -- they emit
            a non-literal, breaking the literal->literal contract; scalar
            cases are LLVM's job (see optimize).
  classify  parse tree -> annotated parse tree. Type inference and
            (Phase 3) overload resolution. ONE-LEVEL OPERAND COERCION rides that
            resolution: an argument no candidate accepts, whose parameter wants a
            class the argument can be BUILT into (op=), is wrapped in a
            `(Class = arg)` conversion and resolution is RETRIED — at pickOverload
            (functions + methods at once), at the single-candidate paths that skip
            it, and at compound assign. It is a RETRY, not a rung in argConvertCost:
            it runs only after ranking found nothing viable, so it can never move a
            call that resolves today onto a different overload. See plan.txt
            "ONE-LEVEL OPERAND COERCION". classifyCall's plain-candidate
            gathering also applies THE VISIBILITY RULE (declVisibleAt against
            the call node's file): resolve's anchor is the PUBLIC declaration,
            and the set is re-gathered here from scratch, so filtering plain
            lookup alone would not have closed the overload leak. Reads
            resolved_entry_id + entry
            data stamped by resolve; never builds entries or pushes frames
            itself, with ONE deliberate symbol-table exception: the inferred-init
            write-back (below). Infers every expression's inferred_type and every
            binary's op_type (computational type). INFERRED-INIT write-back: a
            kVarDeclStmt with empty return_type + !is_const + resolved_entry_id >= 0
            infers the rhs, NORMALIZES a literal-inferred type to its preferred
            spelling (preferredSpelling: int32->int, uint32->uint, float32->float;
            a typed rhs keeps its spelling), copies rhs.alias_label, and WRITES BACK
            entry.slids_type (assert-guarded on hasErrors || rhs.inferred_type
            non-empty); gated to !is_const so it doesn't clobber constfold's const
            inference. A kAugAssignStmt on such a var RE-READS entryType into
            s.return_type (resolve cached it empty before the decl was stamped).
            sizeof lowering: the kSizeofExpr cases constfold left (a deref / index /
            arithmetic operand, or a slid type) become a kIntLiteral of type
            `intptr` — widen::typeByteSize of the type/value operand, or content+1
            for a string literal (an explicit arm that now agrees with typeByteSize of
            its `const char[N]` type — redundant rather than wrong; see plan.txt STRING
            LITERALS ARE `const char[N]`). A CLASS operand (typeByteSize -1 but a registered
            class) is the exception: its size is the real struct layout LLVM owns (or,
            imported opaque / computed, a link-time / convention value), so it rewrites
            to the `<Name>__$sizeof` CALL SHAPE with the class handle in param_types[0]
            — codegen intercepts it and emits the size as a VALUE (emitSizeValue), not
            a call (a runtime intptr, NOT foldable — can't init a const). A TUPLE or
            ARRAY carrying a class routes the SAME way (2026-10-14) under a fixed
            `$agg__$sizeof` marker — typeByteSize answers -1 for any such aggregate, and
            while the rewrite accepted only a kSlid, `sizeof` of a class ARRAY was
            rejected outright even though emitSizeValue could always answer it. The name
            is only a marker codegen matches on; it never becomes a symbol. void / an
            unregistered slid still reports "Cannot take sizeof of 'X'."
            SIZEOF IS THE ELEMENT STRIDE (2026-10-14): codegen answers the shape with
            `emitSizeValue(T, widen::sizeIsDynamic(T))`, so sizeof(T) is the number an
            array of T strides by and `sizeof(arr) == n * sizeof(arr[0])`. A hand-rolled
            container allocates `sizeof(T) * n` bytes and indexes through `T[]`, which
            steps at the stride; the two must be one number or it overruns. Full rule and
            the Vector<String> bug it fixed: readme-classes.txt OPAQUE CLASSES.
            ##type(x) lowering: a kStringifyType node becomes a kStringLiteral whose
            text is the operand's resolved type — alias_label ?: inferred_type, plus
            the const qualifier (a kIdentExpr operand resolving to a kConst -> "const
            " + (alias_label ?: slids_type); a const read inside a larger expression
            strips const). The lowering SHORT-CIRCUITS when resolve already stamped
            return_type (a bare/qualified TYPE-NAME operand): it emits that
            underlying spelling and skips inferExpr. alias_label propagation: an ident reads its entry's label;
            unary/shift pass it through; arith uses a sticky binaryLabel rule
            (alias+same-alias or alias+const-literal keeps the label, any mismatch
            drops it); a comparison clears it — inferred_type/op_type/slids_type stay
            the erased underlying so widen/codegen are untouched. Sharp rejections at
            the source: non-coercible operands for ! && || ^^ (and the &&= ||= ^^=
            aug-assigns), an if / while / for condition not coercible to bool,
            non-numeric shift sides, bitwise on
            float, no-common-type binaries, unary `+ - ~` on a class with no unary
            operator or on any pointer (reference / iterator / anyptr — the binary
            arms' "Arithmetic is not ..." wording; `!` stays a null test), unary `~` on
            a float (constfold catches only a literal; codegen's emitUnary ASSERTS all
            of these walls for `+ - ~`, as emitBinary asserts no aggregate). Return-correctness (endsInReturn) recurses
            into a trailing block and a trailing if/else whose arms both return.
            Constant-condition unreachable detection (runs HERE, post-constfold, so
            a folded literal / substituted const / synthesized empty-`()` is
            visible — vs resolve's 2A which is pre-constfold): constTruth folds the
            condition to True/False/NotConst; a const-true if flags its else dead,
            a const-false if flags its then, a const-false while flags its body,
            a const-false long-for flags its update block and its body block
            INDEPENDENTLY (the update is author code; a short-for's synthesized
            update is never flagged), and a constant SWITCH scrutinee flags every
            dead clause body: entry is the matching clause (else the default;
            neither = all dead), a trailing `continue` carries reachability into
            the next clause, and the analysis is abandoned when any label is
            invalid. All of it funnels through reportUnreachableBranch —
            "Unreachable statement." at the dead branch's first statement (empty
            branch = nothing to flag), with a note suggesting the suppression: a
            top-level `void;` in the dead block silences that block's report
            (per BLOCK — a nested dead branch needs its own marker; an else-if
            chain has no block of its own, so a `void;` in ANY block along the
            chain silences the chain's single report). Canon: test/flow/void.sl. The const-TRUE-LOOP unreachable-after case
            (3B revisited) is handled in RESOLVE (a non-completing loop returns
            Abrupt, so 2A flags the code after it), not here; classify's only
            const-true-loop role is endsInReturnNode reading Node.non_completing for
            return-correctness. A kForLongStmt
            classifies its loop var (children[3]) FIRST so a typeless one is typed
            before the rest; for a ranged/enum for (range_dotdot_tok set) the
            loop-var type is then stamped onto any typeless `_$end`/`_$step`
            (children[4..]) so their bounds flex into it — matching an
            explicitly-typed range. In the kForRangedStmt arm a FRESH TYPELESS
            loop var takes widen::commonType(start, end, step) — the
            binary-operator rule, so the var lands where `start + end` already
            lands, and the spelling survives (`intptr` is not flattened to
            int64). That is what lets `for (i : 0..sz)` over an `intptr sz`
            widen the literal start instead of pinning the var to int and
            rejecting the bound. TYPELESS-ONLY: an explicit type and a REUSED
            local keep their declared type, so an explicit `for (int i : 0..hi)`
            over an int64 still narrow-rejects. ORDER MATTERS — inferExpr has no
            re-entry guard and some arms REWRITE their node (a sizeof becomes a
            call, a PPID carries a bump), so for the inferring form the bound and
            step are inferred ONCE up front and context-free (to learn their own
            types) and are NOT re-inferred after; the var is typed from `start` by
            the ordinary typeless path, then RE-STAMPED (node return_type + entry
            slids_type, clearing alias_label, which described `start`) once the
            common type is known. Every other form keeps the original order.
            Empty-range check (ranged-for only, gated on
            range_dotdot_tok): if a ranged-for's start and end both fold to literals
            and `start cmp end` is false, the body can never run -> "Invalid range."
            caret on the `..` (rangeFirstTestFalse compares the two literals; no
            infinite-loop check — deferred, todo.txt). A kSwitchStmt checks the
            scrutinee is integer-class (float rejected); each label in every
            clause's label-list must be an integer constant (constfold folded it)
            that FITS the scrutinee type (literalFitsContext — an out-of-range /
            sign-mismatched label is rejected, never emitted as a truncated `iN`)
            and is unique by value (full 64-bit dedup, so 'a'==97 and 1+2==3
            collide, with a "first case here" note); default is singular. A switch
            is a return-terminator (endsInReturnNode) iff it has a default, no
            clause has an escaping break (containsBreak — the same test codegen
            uses), and EVERY clause's exit reaches a return: a clause whose body
            returns is fine, and a non-returning clause is fine ONLY if it carries
            a trailing continue into a LATER clause (the fall-through chain must
            end in a return; a non-returning last clause, or one with no continue,
            escapes without returning).
            Per-arg type inference at call sites uses the resolved
            callee's param_types (cached on the kCallStmt/kCallExpr by
            resolve) as context. A kCallExpr's inferred_type is the
            callee's return type; a void return used as a value is rejected
            here. Pointer-cast rules (Phase 4) live here as two predicates:
            ptrImplicitOk (a bare assignment may only STRIP info — nullptr->any,
            any->`void^`/`intptr`, iterator->reference of the same pointee; an ARRAY
            source decays to its ELEMENT pointer `^arr[0]`, rewritten in
            checkValueAssign) and
            ptrExplicitOk (a `<Type^>` cast additionally bridges through a
            buffer-class pointer [`void^`/`int8^`/`uint8^`] or `intptr`, and
            reinterprets iterator<->reference of the same pointee; two unrelated
            non-buffer pointers must chain through `void^`; only `intptr` bridges
            pointer and integer). checkPtrAssign enforces the implicit rule at
            EVERY pointer-assignment site — kVarDeclStmt init, kAssignStmt, and
            kStoreStmt (a references-array element / deref slot) — gated on a
            pointer being involved (pure-numeric assignments keep the width path).
            The kCastExpr arm validates the explicit rule and stamps the target;
            a `<const>` / `<mutable>` qualifier cast (grammar marks it via the
            node's text — the angle brackets hold only the keyword) instead DERIVES
            the result from the operand (internConst / removeConst), requiring a
            pointer operand. Value-preserving: const is erased in IR, so codegen's
            kCastExpr is unchanged (widen::convert strips const -> a no-op).
            The kConvertExpr arm (`(Type = expr)`, Phase 4) infers the operand
            with NO context (it retypes, never flexes) then dispatches to
            checkConvertCompat — a lockstep recursive walk of target vs source:
            pointer-like target -> "may not be a pointer type"; void -> "must be
            a value type"; a TOP-LEVEL class target branches off BEFORE this walk to
            lowerClassConversion (default-construct a `_$cret`, FILL it from the
            source, lift like a construction — the literal "assignment to a temp";
            the fill is the user op= if one matches, else a SAME-CLASS default
            whole-value copy; the 12th declarator site, see plan-declarator.txt); an
            AGGREGATE target (tuple or array) branches off to lowerAggregateConversion,
            which desugars it BY SLOT — the kConvertExpr BECOMES a tuple of per-slot
            sub-conversions `((T0=src[0]), ...)`, each re-inferred (a class slot reuses
            the class path, a primitive slot the leaf grid, a nested aggregate
            recurses) — so a class leaf at ANY depth converts, cross-form works (an
            array IS a homogeneous tuple: source may be a tuple OR array, matched by
            slot/element COUNT via aggregateSlotCount) with any nesting, and a
            side-effecting source is SPILLED once (agg_conv_spill); aggregate-vs-scalar
            and a slot-count mismatch reject ("Cannot convert ..."); a leaf
            (primitive) target -> a value source converts to any value target,
            a pointer/iterator source converts ONLY to `bool` or `intptr` (else
            "a pointer converts only to 'bool' or 'intptr'"), a non-value source
            is rejected outright. It stamps the target as inferred_type (even on
            the error paths). Because the result is a strong typed value, an
            over-narrow assignment of it is caught by the same
            checkStrongConstAssign as any typed value.
            Move / swap (Phase 4): kMoveStmt classifies like a store — infer the
            lhs lvalue, the rhs in that context, then checkPtrAssign +
            checkStrongConstAssign (so a move COPIES under assignment rules; a
            narrowing move rejects). kSwapStmt requires the two operands' deepStrip
            types be IDENTICAL (no widening — a symmetric exchange can't convert
            both ways), else "Swap operands must be the same type". classify also
            rejects a SELF-swap / SELF-move with "Cannot swap a value with itself" /
            "Cannot move a value onto itself". isSameLvalue is STRUCTURAL: a bare
            variable (same entry), a deref (operand same), a class field (same name +
            base same), and an index (base same + a PROVABLY-same index — a literal or
            the same bare var; isSameIndex peels a PPID bump to its operand, so
            `a[i++] <--> a[i++]` matches as a self-op too — it lowers to
            `a[i] <--> a[i]; i++; i++`). A non-provable index (`a[f()]`) is a genuinely
            different element (left). resolve owns
            the lvalue rule: resolveMoveSwapLvalue rejects a non-lvalue (a swap rhs
            is a general expression, so `x <--> 7` would otherwise crash codegen)
            — BOTH swap operands and a move's LHS must be lvalues ("A swap operand"
            / "A move target" must be an lvalue); the accepted forms are a bare
            ident, an array element, a tuple slot, a class field (a kFieldExpr, OR a
            BARE field name — resolveMoveSwapLvalue lowers it to `self.field` via
            lowerFieldRef before the local/global-only bare-ident arm, so
            `storage_ <-- e` is a field store, not a "Cannot assign to field"
            reject), or a deref. a move's RHS is a plain read, so an rvalue source is allowed. DA: a move lhs is a pure write (need not
            be pre-init); a swap reads+writes both (both must be init).
            A SUB-AGGREGATE operand works too: a PARTIAL array index (a sub-array
            row `g[i]`) or a tuple SLOT (whether the slot is a tuple or an array) is
            a valid swap/move operand — emitLvalueAddr threads allow_partial=true for
            the swap/move sites so emitElementAddr returns the slice/slot ADDRESS,
            and the value at the operand's type is exchanged/moved — a hook-bearing
            class (or a tuple/array with a class leaf) dispatches PER LEAF to the
            class's `@<Class>__$swap` / `__$move` op (`emitAggregateSwap`/`Transfer`),
            a POD SCALAR keeps the inline load/store, a POD AGGREGATE (array / tuple)
            moves by llvm.memcpy and swaps by three memcpys through a stacksave'd temp
            (emitBlit / emitBlitSwap; subject to swap's exact-type rule, so two slots of
            differing type reject). codegen-only — classify already types the partial
            index.
            LARGE AGGREGATES NEVER TRAVEL AS SSA VALUES (2026-12-15). llc splits a
            first-class aggregate load/store/insertvalue PER ELEMENT, superlinearly (an
            8064-byte field: 8s for memory.sl, >1 min for a probe). So: (1) every
            element walk over a constant count — emitConstructHooks / emitDestructHooks /
            emitAggregateTransfer / emitAggregateSwap / emitNullLeaves — goes through
            emitCountedLoop: unrolled up to kUnrollLimit (16) elements, ONE loop beyond
            (reverse for destruction); its back edge leaves a dedicated LATCH block, as
            the new[] / delete[] loops now do too, so a body that emits blocks keeps the
            phi valid. (2) a same-typed POD aggregate copy / move / assign-from-temp /
            swap from storage is memcpy (a class-free sub-tree inside a class-bearing
            transfer too); the class-bearing rule is untouched (transfer invariant).
            (3) an all-constant tuple / array literal (a default fill) is ONE constant
            aggregate, `zeroinitializer` when all zero — never an insertvalue chain —
            and emitStoreValue writes a constant aggregate over kConstStoreLimit (64)
            bytes as llvm.memset (zero) or llvm.memcpy from a private `@.agg_N`
            (emitted in the prologue). (4) a field READ from an addressable base
            (`b.t_`, `p^.f`) addresses and loads the one slot, not the whole object;
            extractvalue remains only for a genuine rvalue base.
            kNewExpr: a heap element must be sized — a primitive / pointer / array /
            TUPLE (compile-time typeByteSize, the tuple laid out with LLVM-default
            struct alignment) OR a CLASS (its size is a value — llc constant /
            link-time symbol / convention expression — so it IS allocatable);
            void / a tuple with a class slot / unsized -> "Cannot allocate" (carets
            the element type, name_tok). An ARRAY of an imported OPAQUE class — or of
            a COMPUTED-layout class — is LEGAL (since 2026-09-16; codegen lays it out
            at the convention stride exactly like the stack `C a[n]` local — see
            readme-classes.txt OPAQUE CLASSES). An array size must be integer-class; a
            placement address must be a buffer-class pointer (isBufferClassPtr, the
            cast set void^/int8^/uint8^);
            `new T(args)` ctor args (children[2]) belong to a single class; an ARRAY
            new takes a size-matched initializer tuple for a LITERAL element count
            (typed as the `T[k]` array via classifyArrayFromTuple — same shape check
            as the stack `T arr[k](...)` form; a runtime count -> "non-literal size
            cannot take an initializer", a non-class scalar -> "Only a class takes
            constructor arguments"). The result type is element + (array ? "[]" :
            "^"). kDeleteStmt's operand must be a pointer type. See
            readme-classes.txt "CLASSES: NEW / DELETE / SIZEOF" for the construct/
            destruct lowering. Overload resolution across same-name Function entries has
            LANDED — one shared rankOverload core (pickOverload for fn/method calls,
            findClassOperator for op=/op<--/op<-->) ranks each arg on a convert-cost RUNG
            ladder (exact 0 / alias 1 / cast 2 / smallest same-sign 3-5 / cross-sign 6-8
            widen) and scores a candidate by the MAX rung over its args, reporting a tie
            via reportAmbiguity, citing each conflicting declaration.
            CANDIDATE GATHERING for a class member (method / operator / hook) is ONE funnel,
            declaredMemberOverloads (inferMethodCall, findClassOperator, classHasOperatorArity,
            stampClassBinary all route through it). A candidate is any DECLARED same-name entry
            in the receiver's class + base chain — DEFINED, PURE (a bodyless virtual slot), or
            EXTERNAL (declared in an imported `.slh`, defined in the sibling, bound at link).
            "Declared", not "defined here": an imported operator is as callable as a local one.
            A decl+def PAIR (the defining TU holds the header declaration AND its local definition
            as SEPARATE entries) is collapsed by SIGNATURE — the external decl is dropped only
            when a local definition of the SAME param types covers it, so a distinct-signature
            external SURVIVES: the user `op=(int)` sits beside the synthesized default `op=(Self^)`
            (which is `defined` in EVERY TU, importers included, and shares the name). The
            most-derived frame naming the member shadows its bases. This retired three hand-rolled
            `e.defined`-only operator scans that predated cross-TU classes and never saw an
            imported operator — so a user operator declared in a `.slh` was invisible to its
            importers (fell through to construction-by-initializer or "cannot convert"). Canon
            test/import (Counter's op=(int) / op[] / op+ across the seam).
            A PARAMETER DEFAULT IS DATA (2026-07-26 — the globals/fields rule,
            the SAME predicate isConstantInit): a foldable constant, a string
            literal, nullptr — a call, a construction, or a global read is
            code in the fill path, rejected at the definition ("pass the
            value at the call site"). The signature pre-pass validates the
            (constfold-folded) default and stores its NODE on the entry
            (Entry.param_defaults — the ClassInfo::field_params live-node
            model; the old text+kind flattening is gone), and fillDefaults
            CLONES it per call site (parse::cloneNode, promoted from
            resolve's template cloner), restamped to the call's location. A
            REJECTED default's slot stays null and never fills — which
            retired the inferExpr assert the old kProgram sentinel caused
            when a call omitted a rejected default (the compiler died before
            the queued diagnostic printed). Canon test/function/param.sl.
            A literal default FITS its parameter exactly when the same value would as a
            CALL ARGUMENT (argConvertCost — it is filled in as one), so an explicit
            `char ch = 'a'` is legal (the integer-literal fit test alone rejected it:
            an integer never matches char — but 0 — and a char literal is a char).
            DEFAULTS ACROSS SPELLINGS (2026-12-01) — THE FIRST SPELLING OWNS THEM.
            reconcileDefaults (called from classifyFunctionSignature with the
            spelling's own validated defaults) decides which spelling an entry's
            param_defaults / num_required carry (Entry::defaults_owner) and checks the
            rest against it. A later spelling may OMIT a default (the owner's stays in
            force) or RESTATE it with the same value; ADDING one ("Parameter 'x' adds a
            default its first declaration does not have.") or CHANGING one ("Default
            for parameter 'x' differs from its first declaration.") is an error at the
            later spelling, noted at the owner. Three shapes:
              - a SHARED entry (free / namespace / nested function — decl and def are
                one entry): the first-classified spelling owns, except that a
                DECLARATION owns over a definition that registered first (a relocated
                namespace def). resolve no longer resets num_required from the def.
              - a METHOD (one entry per spelling): checked against the earliest
                same-signature spelling in its class (findMethodInFrame), whose
                defaults it then INHERITS — calls pick the definition's entry
                (declaredMemberOverloads), so an omitted default must reach it.
              - an OVERRIDE's first spelling: checked against the nearest inherited
                virtual method ("...the inherited method does not have." / "...differs
                from the inherited method's.") and inherits its defaults the same way —
                so `d.f()` on a derived object whose override omits the default fills
                the base's, and a default can never depend on the static receiver type.
            Values compare BY VALUE, not spelling (sameDefaultConst, typed by the
            param): integer-class literals as the two's-complement pattern cut to the
            param's width (`16` == `0x10`, whose fold is an UNSIGNED kind; `1` == `true`
            — a bool literal's text is canonical "1"/"0"), floats rounded to the
            param's width, tuples slot by slot, anything else by kind + text + target.
            Canon test/function/param.sl, test/class/method.sl (QDef),
            test/class/virtual.sl (DfB/DfR/DfO).
            THE OVERLOAD SET ITSELF IS CHECKED AT ITS DECLARATION —
            checkOverloadDefaultCollisions, run right after the signature pre-pass (the
            point where every param type, incl. one INFERRED from its default, and every
            num_required are final, so it is order-independent). A default parameter makes
            a candidate's arity a RANGE, so two overloads can admit the same arg count;
            when they ALSO agree on the parameter types up to that count, no call could
            ever tell them apart, and the PAIR is the error ("Ambiguous overloads of 'fn':
            a call with N arguments matches both."). `fn(int)` + `fn(int, int = 0)` is the
            canon case — either fn(i) is ambiguous (fn(int) uncallable) or it picks
            fn(int) (b's default unreachable), so neither reading is taken. It compares
            ENTRIES, so methods get the rule by construction (a `_$recv` sits in both
            prefixes and cancels); an identical-param_types pair is skipped (a forward decl
            + its definition, owned by the duplicate-definition check). Canon
            test/function/overload_fn.sl + test/class/overload_cls.sl.
            AN OVERLOADED CALL INFERS ITS ARGS TWICE — BY DESIGN (2026-10-14). With 2+
            candidates classifyCall / inferMethodCall infer every argument CONTEXT-FREE
            (the ranker must see each arg's own type before it knows which param it will
            face), rank, and then RE-INFER with the chosen param type so a strong-const
            literal obeys the typed-value widen rules into that param. A LONE candidate
            infers once, with the param type in hand from the start — which is the whole
            difference between the two paths, and why a bug can hide on one and not the
            other. inferExpr has NO re-entry guard (deliberate — kForRangedStmt re-stamps
            its loop var on purpose), so any arm that REWRITES its node must guard ITSELF:
            kConvertExpr on `class_conversion` (the coercion-built twin) and
            kCallExpr[is_construction] on `ctor_lowered`. The two are disjoint, not
            alternatives — coerceOperandToClass declines an operand already of the class
            type, so a construction never becomes a kConvertExpr; the conversion guard
            covers the arg the COMPILER synthesizes when ranking FAILS, the construction
            guard the arg the AUTHOR wrote when ranking SUCCEEDS. Detail:
            readme-classes.txt A CONSTRUCTION IS LOWERED EXACTLY ONCE.
  desugar   parse tree -> ast (separate node-type set). Today: identity
            copy that propagates every annotation classify and constfold
            stamped (nominal_type, inferred_type, op_type, resolved_entry_id,
            params, param_types, file_id, tok).

            A SYMBOL MUST BE A FUNCTION OF THE LANGUAGE, NEVER OF THIS TU. Every
            user function and method mangles through ONE core, symbolFor(entry)
            (functionSymbol / methodSymbol are thin adapters over it; classSymbol
            still mints class-owned symbols), to an ITANIUM `_Z<name><params>` string
            built from the scope path, unqualified name, and PARAMETER TYPES — never
            an entry id. Once a `.slh` is in play the definer and the importer mint
            the symbol independently, so any per-TU input silently un-links; itanium
            removes the last such input (a per-TU entry-id overload suffix). Mangling
            EVERYTHING, not just overloads, is deliberate: a symbol no longer depends
            on whether a sibling overload exists (adding one never renames an existing
            symbol), and there is no per-TU scope scan to decide the spelling; `c++filt`
            demangles the result, so a link error reads as a signature. mangleType
            encodes a parameter type: `P`<T> a pointer `^` (demangles `*`), `R`<T> an
            iterator `[]` (demangles `&`) — DISTINCT codes, or two legal overloads
            collide to one `define`; `A`<n>`_`<T> an array; and a vendor source-name
            `u<len><spelling>` for every LEAF (primitive, class, tuple), injective and
            demangler-readable — the tuple (`u<len>tupleN$...`) being the one form
            itanium cannot spell. A LEAF does NOT deepStrip: `const` IS stripped (it is an
            exact-match for overloading, so it never distinguishes a symbol), but an ALIAS
            is NOT — a parameter's alias vs its underlying are DISTINCT overloads
            (`aov(int32)` vs `aov(Integer)`), so an alias mangles by its own name. A
            QUALIFIED CLASS NAME is not an alias: `ns:C` resolves to the class handle,
            exactly as bare `C` does through `alias ns;`, so the two spellings are one
            type, one overload and one symbol (resolveTypeRef's kSlid arm, 2026-11-02).
            A class-template USE is one type too: its label is display only
            (Type::flavor_label), and mangleType mangles the flavor — whose class
            symbol is its template's scope path (`u21slids.Vector$60int$62`). A
            spelling can carry chars illegal in an unquoted LLVM identifier (a qualified
            member alias has a `:`), so `symbolSafe` encodes them (`:`->`$58`).
            EXCEPTIONS keep a fixed name: `main` (the C entry
            point), a NESTED function (an entry-id suffix — TU-local by construction,
            nothing outside names it), and the synthesized class canonicals
            `__$copy`/`__$move`/`__$swap`. This closed the last cross-TU leak: overloads
            across a `.slh` now link (was the open limit, todo CROSS-TU MANGLING).
            TWO MORE, both checked FIRST: a FOREIGN import (Entry.is_foreign, `= import`)
            emits its BARE C name — `math:sin` links to `@sin`, no `_Z`, no scope path (it
            is a libm symbol); and a FUNCTION ALIAS (Entry.alias_of, `alias sin = sinf`)
            follows alias_of to the TARGET's symbol — `sin(f32)` emits `@sinf`, never `@sin`
            (the C double). See FOREIGN C IMPORTS below.

            THE LOWERING PASSES RUN PER FUNCTION — AND "EVERY FUNCTION" INCLUDES
            NESTED ONES. run() collects every kFunctionDef in a program subtree
            (collectFunctionDefs: top-level AND nested, recursively) and runs the four
            passes over that list — liftSretCallList (the sret/construction lift + the
            class-operator chain expansion), lowerAggregateList, lowerStatementList
            (PPID), analyzeNrvo — each with the function's OWN return type. A nested
            function is a STATEMENT inside its host's body, so the old
            `for (fn : program->children)` loops never gave it a turn and its
            statements reached codegen UNLOWERED: `++`/`--` asserted ("inc/dec survived
            desugar's PPID pass" — no classes needed), as did class temps, aggregate
            copies and operator chains. The pass BODIES needed no change and still
            treat a nested kFunctionDef as an OPAQUE statement (lowerStatementPPID has
            an explicit `case kFunctionDef: return;`; collectReturns stops at one) —
            that "don't descend" discipline is CORRECT, since a nested function owns
            its own return type and sret slot. What was missing was only the outer loop
            handing each body its turn. Fixed 2026-07-12; see [[project_nested_fn_desugar]].

            Three rewrites are live.
            (1) aug-assign (`lhs op= rhs`): a BARE-name lhs -> `lhs = lhs op rhs`
            (synthesized IdentExpr + BinaryExpr inheriting the aug-assign's
            classify-stamped types). A COMPLEX lvalue (array element / tuple slot /
            class field / deref / composed; carried as children[0]) binds the leaf's
            ADDRESS ONCE into a hidden `_$lv` reference — `^lvalue` for an index /
            field target, the pointer itself for a deref target — then a kBlockStmt
            does `_$lv^ = _$lv^ op rhs`, so a side-effecting index evaluates exactly
            once (address-once). Both the bare-name and complex aug-assign forms
            inherit the classify-stamped types so codegen sees the rewrite as if
            classified directly. (`++`/`--` on a complex lvalue is NOT routed here --
            it flows through PPID below, like every other inc/dec.) (2) PPID: a post-copy pass extracts
            ++/-- per phrase, replacing each with a read; also drops parse-
            only nodes (alias, namespace) and hoists namespace member
            functions to program scope with entry-id-derived symbols (no
            cached canonical-name strings). lowerStatementPPID is an EXHAUSTIVE
            switch over the statement kinds (var-decl / assign / store / move / swap
            / destructure / return / call / expr lower their operands; break /
            continue / delete / dtor / fn-def are explicit no-ops; an assert
            backstops a future kind -- no silent default). Statement-level bumps
            splice as sibling kExprStmt bump-statements around the statement (post
            AFTER the store -- the statement is the phrase: `arr[k++] = v` ->
            `arr[k]=v; k++`, and a swap `x++ <--> y++` -> `x <--> y; x++; y++`); a
            bump inside a sub-phrase (call args, && / || rhs, each tuple-literal /
            destructure slot) stays in a synthesized kSeqExpr {pre... value post...}
            so a short-circuited or per-slot bump never fires. A COMPLEX-LVALUE
            operand (`arr[i]++`, `++p^`, a class field) flows through THIS pass too:
            it binds the leaf address once into a hidden `_$lv` reference (the aug-
            assign pattern), the read becomes `_$lv^`, and the bump is an ADDRESS-
            based kBumpExpr (children[0] = `_$lv`, codegen loads through it, reusing
            the scalar int/float/iterator step). A post-inc captures at the read
            point (a nested kSeqExpr {decl, _$lv^}); a pre-inc captures with the bump
            in the pre-list. An AGGREGATE operand (`++tuple`, `--arr`, an array-of-
            tuples element, even an array-of-iterators) needs NO new lowering — it
            rides the same read + kBumpExpr; codegen's kBumpExpr (emitLeafBump factored
            out; it strips aliases first, so an aliased iterator leaf steps an ELEMENT,
            never an integer add) GEP-walks the tuple/array leaves (emitAggBump, the emitNullLeaves
            shape) and applies the per-leaf scalar/iterator step to each, so it works
            in every position above. classify gates it with isIncDecable (every leaf
            inc/dec-able). collectVarDecls (codegen) walks expression subtrees so a
            seq-buried `_$lv` decl is still hoisted to the entry block, and the
            kSeqExpr arm emits its address store. So bare/complex x pre/post x
            statement/expression all flow through this ONE PPID path -- both grammar
            shortcuts (the postfix `arr[i]++;` -> aug-assign rewrite, the bare-ident-
            only prefix) are gone. INC/DEC IN AN ASSIGNMENT TARGET (the `*p++` family):
            the grammar chains `++`/`--` as a postfix operator (parsePostfix +
            finishLvalueChain), so `p++^` parses to `deref(postinc p)`, and a store's
            TARGET (children[0]) is lowered by lowerAssignTarget -- a top-level bump lifts
            to the phrase edge but the residual stays an LVALUE (a plain lowerInPhrase
            would make it a read): a bare-ident target becomes a name-based kAssignStmt,
            a complex one binds `&leaf` once (`_$lv`) so the exit-bumps are order-
            independent. A PREFIX bump on the target (`++x = 3`) is rejected in the parser
            (the increment would be discarded); a POSTFIX one (`p++^ = 7`, `arr[k++]++ = 5`)
            is allowed. The statement-bump
            splice (lowerStatementList) recurses into a kBlockStmt, a kIfStmt
            (lowerIfStmt: the condition is a self-contained phrase whose bumps fire
            before the branch, and the arms recurse), a kWhileStmt / kDoWhileStmt
            (lowerWhileStmt: the condition is a phrase re-tested each iteration, the
            body recurses), a kForLongStmt (lowerForLong: varlist initializers +
            condition are phrases, the update + body are statement lists), and a
            kSwitchStmt (lowerSwitchStmt: the scrutinee is a phrase) so a bump
            inside them splices within that scope, not at function scope. The OTHER for-shapes
            now lower HERE too (no longer in grammar/resolve): lowerForRanged /
            lowerForArray / lowerForTuple build a kForLongStmt subtree, minting
            helper locals (`_$idx`/`_$end`/`_$step`/`_$iter`/`_$ftmp`) with fresh
            resolved_entry_ids from one program-wide counter seeded at entries.size()
            — resolve/classify UNDERSTAND the short form, desugar lowers it (no
            parse-tree mutation; codegen is node-driven). The for-tuple iterator is
            `<T[]><void^>base` (the void^ bridge), so a `ref^` deref dodges
            addr-of-through-deref.
            (3) aggregate copy by slot (lowerAggregateList, runs after the aug-assign
            / class-lift phases, before PPID): a CROSS-FORM or leaf-WIDEN aggregate
            copy (an array IS a homogeneous tuple) at a kVarDeclStmt / kAssignStmt /
            kStoreStmt is rewritten into per-leaf kStoreStmts over a form-agnostic
            kIndexExpr chain — `dst[i] = src[i]`, recursing while the dst slot stays
            an aggregate that differs from the src slot, bottoming out at scalar (or
            same-type sub-aggregate) leaves. Indexing is form-agnostic (codegen's
            emitElementAddr dispatches array-dim vs tuple-slot), so `dst[i]`/`src[i]`
            walk arrays and tuples alike; a non-lvalue source spills once to `_$agg`.
            A same-type whole copy stays a single store (the trivial base case).
            kMoveStmt and kReturnStmt lower here too: a cross-form / leaf-widen MOVE
            adds a per-leaf source null (emitAggNullLeaves), a RETURN materializes a
            `_$ret` temp of the return type and copies into it by slot — so codegen's
            kMoveStmt / kReturnStmt only ever see a same-type whole-value op (a whole
            CLASS one — or a tuple/array WITH a class leaf — codegen then dispatches PER
            LEAF to `@<Class>__$copy` / `__$move` / `__$swap`, the memberwise transfer op).
            Future rewrites (receiver shapes, more operator dispatch) slot in as their
            phases land.

  FOREIGN C IMPORTS (LANDED) — cross-cutting; binds C-library functions (libm, libc).
  A foreign function has no slids body; its symbol is the BARE C name (symbolFor exception,
  above); it links with the library flag (e.g. `-lm`). Three spellings, all -> Entry.is_foreign:
    * `float64 sin(float64 x) = import;`   — an individual declaration (grammar disambiguates
      `= import` from `= delete` by a two-token lookahead).
    * `import { T f(params); … }`          — a block whose every decl is foreign.
    * `math import { … }`                  — shorthand for `math { import { … } }`.
  SCOPE is anywhere a DEFINITION may live — file, namespace, CLASS (a class is a namespace,
  so a class-scope import is a namespace-style member callable `Class:cfn(…)`, NO receiver /
  `self` — parseImportBlock calls parseFunctionDef directly, and resolve's bare-call receiver
  rewrite excludes is_foreign), and a BLOCK (a block-local name; its `declare` still hoists to
  module scope). A SWITCH body is excluded for free — it parses case clauses, never
  definitions. The LEXER's file-include `import name;` is consumed by the ImportWrapper (splices
  the `.slh`), so at the grammar level `import` always leads a foreign block. Codegen emits each
  foreign `declare` ONCE, DEDUPED by symbol from a whole-tree walk (collectForeignDecls) — a fn
  imported in several scopes declares once; a foreign entry is never an orphan (defined by the
  linked library). The prologue no longer declares malloc / free (new / delete call
  slids:memory since 2026-12-15), so a foreign import of either — lib/src/memory.sl's — is
  their only declaration; the dedup set starts empty. Canon test/import/math.sl (namespace + class + block + aliases; links -lm).

  FUNCTION ALIASES (LANDED) — `alias sin = sinf;` where the target is a FUNCTION (not a type).
  ADDITIVE OVERLOAD MERGE: the target's overloads are DUPLICATED under the alias name as
  kFunction entries carrying Entry.alias_of (so they emit the TARGET's symbol), so `sin` gains
  `sin(f32)->@sinf` beside `sin(f64)` and ordinary pickOverload resolves a call by argument
  type. A function alias NEVER mints a (colliding) kAlias — a function-name PRE-SCAN
  (Tree.all_function_names) classifies it, and the duplication runs LATE (processFuncAliases,
  after every signature resolves; the target's param types must be final before they are
  copied), DEDUPED by signature (a self-alias / signature clash errors, per v1). A TYPE alias is
  unchanged. classifyCall gathers the overload set for a NAMESPACE-member call, so a qualified
  `math:cos(f32)` overload-resolves (was resolve's single pick). Works for foreign AND slids
  targets, at file / namespace scope. Detail: [[project_declared_member_overloads]] neighbor.
  optimize  ast -> ast in place. Slids-aware perf rewrites LLVM can't do
            (compound-fuse, NRVO, identity-temp adoption, build-into-target).
            (TODO stub.)
            (No layout stage: every job the original plan gave it lands in a
            stage with the right inputs — field offsets = codegen index-GEP, struct
            sizes = inline GEP-null/ptrtoint constants (emitSizeValue), mangled names =
            desugar, needs_ctor/dtor = resolve, vtables [Phase 7] = resolve slot
            assignment + codegen emission. An ast-only pass has neither the entry
            table nor the class graph, so it can't own any of them.)
  codegen   ast -> .ll text. Reads inferred_type / op_type stamped by
            classify (no longer derives or recomputes types). SymTab keyed
            by parse::Tree::entries index; every ident / lvalue node carries
            its resolved_entry_id, so codegen does no string-keyed lookup.
            Function definitions emit param allocas + stores from %arg.N
            into named registers; calls emit `call <ret> @name(<typed
            args>)` via one shared emitCall using the classify-stamped
            return_type and param_types — the statement form discards the
            result register, the expression form (kCallExpr) widens it into
            the destination type. An EXTERNAL function (a bodyless kFunctionDecl
            from an imported `.slh`, flagged ast Node.external_decl by desugar)
            emits a types-only `declare <ret> @name(...)` (emitDeclare) so its
            call site is a valid reference the linker binds to the defining
            object — the cross-TU declare-only path. A local forward-decl merges
            into its definition (entry defined) and emits no stray declare. The
            external_decl flag is honored BEFORE the node-kind dispatch, not
            inside the kFunctionDecl arm: a SYNTHESIZED member is a kFunctionDef
            (it has a real body — resolve built one), so a kind-first dispatch
            emitted that body in every importing TU and the sibling's definition
            collided at link. A class's three linkages (readme-classes.txt) land
            here as the choice between `declare`, `define`, and `define internal`.
            A FREE or NAMESPACE function follows the SAME declaration-site rule: its
            DEFINITION is `define internal` (private to this TU) unless a `.slh` header
            DECLARES it — in which case it stays external so importers link to it. `main`
            is the sole exception: external, keyed on the name (the one function that may
            open `global;`, the same name-based decision grammar/resolve already make).
            desugar's copyNode stamps ast internal_def on every function def from its
            entry's declaration file; liftMember overrides it for a CLASS member with the
            owner class's linkage (a namespace member is a free function and keeps the
            default). Landed 2026-07-17 — before it, a `.sl`'s `void helper()` was wrongly
            external, and two TUs' same-named private functions collided at link.
            ALL local allocas are HOISTED to the function
            entry block (emitFunction pre-walks the body via collectVarDecls): an
            alloca emitted at its declaration site would re-allocate stack on
            every pass through an enclosing loop — unbounded growth → stack
            overflow (a v1 bug); the entry block runs once. Each uses the register
            name `%<name>.<entry_id>` — the entry-id suffix is the SHADOWING-SAFETY
            mechanism: a shadowing inner-scope local (`int x; { int x; }`) gets a
            distinct register from the outer `%x`, so llc doesn't reject a
            duplicate local value name. The id-keyed SymTab resolves each read to
            the right entry, so the suffix is a deterministic local derivation,
            NOT a cached canonical name (writer and reader agree by entry id; the
            string is never stored or re-derived elsewhere); the kVarDeclStmt arm
            then emits only the initializer store. Logical && / || / ^^
            (emitLogical) lower to PHI nodes, NOT alloca — an alloca there would
            land in a loop-header block when the logical is a loop condition and
            leak a slot per iteration (same class); the short-circuit + rhs edges
            route through dedicated known-label blocks so the phi predecessors are
            always valid. A kBlockStmt is transparent (emit children in order). A
            kIfStmt emits emitToBool on the condition (a numeric is `!= 0`, a
            pointer-like — `^`/`[]`/anyptr, seen through any alias (`alias P =
            int^; if (p)`) — is `!= null`, a float is `une 0.0`; the
            unary `!` MIRRORS it, comparing a pointer-like to `null` not `0`) + a
            conditional br to then/else/merge labels (no phi — definite-assignment rides the hoisted
            allocas); an arm ending in a control transfer (return / break /
            continue) emits no br-to-merge, and when every arm transfers the merge
            block is omitted entirely (resolve's 2A — or, on the suppressed
            path, desugar's `void;` dead-tail drop — guarantees nothing live
            follows). A kWhileStmt is head/body/exit (test-first); a kDoWhileStmt
            is body/cond/exit (body-first, test after); a kForLongStmt runs the
            varlist init stores once (allocas hoisted) then head(cond)/body/update
            /exit (continue -> update, so the loop var still advances on continue).
            break -> exit, continue -> head (while) / cond (do-while) / update
            (for), via a LoopCtx { header, exit, outer } LINKED LIST threaded
            through emitStmt; kBreakStmt / kContinueStmt walk Node.loop_levels
            `outer` hops (resolve-stamped, asserted in range) to the target frame
            and branch to its exit (break) / header (continue) — so a labeled /
            numbered break reaches a non-innermost loop. The body's
            back-edge is emitted only if it can fall through (endsTerminated).
            A kSwitchStmt lowers to an `llvm switch` on the scrutinee dispatching
            to one block per clause (source order; one dispatch entry per label so
            a label-list maps several values to the one block; default's block =
            the switch instr default, or exit when there is no default). There is
            NO implicit fall-through: a non-terminated clause body brs to the EXIT
            unless it carries a trailing continue (clause.text == "continue"),
            which brs to the NEXT clause's block (a continue on the last clause brs
            to exit). break/continue inside a body bind to the ENCLOSING loop — the
            switch passes the enclosing LoopCtx straight through (no switch ctx,
            consistent with resolve pushing no switch frame); a trailing continue
            after a returning body is naturally inert (endsTerminated suppresses
            its br). The exit block gets an `unreachable` terminator only when
            nothing reaches it (every clause returns, has a default, no exit br).
            endsTerminated / endsTerminatedNode (return + break + continue, and a
            block / both-armed-if whose paths all do) drive the if-arm and loop-
            back br decisions; a loop is never terminating (it reaches its exit).
            emitFunction's trailing-return terminator decision uses a separate
            ast-side endsInReturn / endsInReturnNode (return only) that recurses
            into a trailing block and a both-arms-return if, mirroring classify.
            Mangled names are baked in by desugar (functionSymbol); field offsets
            are the index-GEP here in codegen (LLVM owns the byte offset). ONE
            exception: storage whose own slots embed a dynamic size (a class:
            widen::slidSlotsDynamic — a computed-layout class, a class deriving from
            an opaque base, an owner-computed opaque class, an importer's opaque
            class with a dynamic public prefix; or a dynamic tuple) GEPs by the
            convention expression (widen::layoutSlotOffset). Both the write path
            (emitElementAddr's kSlid arm) and the read path (emitExpr kIndexExpr) go
            through ONE funnel (emitSlotAddr) — the read side must NOT take its
            whole-object-load + extractvalue shortcut there, since the object
            is a runtime-sized blob typed `{ i8 }`. See readme-classes.txt DERIVING
            FROM AN OPAQUE CLASS.
              Pointers & arrays (Phase 4). References (`T^`) and iterators
            (`T[]`) are both LLVM `ptr`; `anyptr` (nullptr) too. kAddrOfExpr
            `^var` is the operand's alloca register (no load); kDerefExpr loads
            the pointer then loads the pointee. codegen's addr-of takes ONLY a
            resolved ident or an index GEP — every other shape must be
            collapsed upstream: classify's kAddrOfExpr arm CANCELS `^X^` to X
            (the address of a deref IS the pointer value), which is what makes
            `^obj[i]` on a CLASS work — the index sugar had just become
            `(obj.op[](i))^`, so the addr-of yields the op[] call itself (the
            for-class lowering builds that call directly for the same reason;
            the user spelling `^self[index]` rides the cancellation). A fixed-size array `T name[N]`
            is an aggregate alloca, STANDARD row-major (`int[5][3]` ->
            `[5 x [3 x i32]]`, leftmost dim outermost — llvmForRef wraps the dims
            last-first); emitElementAddr walks a kIndexExpr chain to the base and
            emits ONE getelementptr with the indices in SOURCE order (leftmost
            subscript outermost — it iterates the chain in reverse to do so) — it
            also rejects a partial index (chain length must equal the dimension
            count). The COMMA subscript `a[x,y]` is a grammar-level transpose
            (`[a,..,z]` -> `[z]...[a]`, parseSubscript), so by codegen it is just a
            chained kIndexExpr. An ITERATOR
            subscript instead loads the pointer and GEPs by element type.
            kStoreStmt stores through any lvalue expr (deref / index). Move /
            swap (kMoveStmt / kSwapStmt, `a <-- b` / `a <--> b`) are lowered HERE
            for the SAME-type case (swap passes through desugar untouched; a cross-
            form / leaf-widen move is desugared by slot first, so codegen sees only
            same-type moves). A SAME-type MOVE from an lvalue computes the source
            ADDRESS ONCE, LOADs the value (a widen / implicit-pointer-cast applied if a
            scalar move's source and dest types differ), stores it into the lhs, then
            emitNullLeaves walks the rhs's structured type and `store ptr null`s every
            pointer / iterator leaf through that SAME address — recursing by GEP into
            nested tuple AND CLASS slots and array elements (a class is a named tuple;
            typeHasPointer prunes pointer-free subtrees) — so a side-effecting source index
            (`a <-- g[bump()]`) runs ONCE and the source is left valid; an rvalue source
            (isAstLvalue false) has no address and is a pure copy (emitExpr+store). The
            move-INIT form (`T x <-- y`, kVarDeclStmt) is the same — desugar skips
            default_move_init, so a cross-form / leaf-widen default-move-init reaches codegen and the
            single load is followed by the form-agnostic aggregate convert. A SWAP
            loads both lvalues into SSA temporaries and stores them crossed (no
            stack temp; a whole-value load/store handles tuples; both loads precede
            either store, so an aliased swap is safe). emitLvalueAddr gives an
            operand's address (a bare var's alloca / emitElementAddr / a deref's
            pointer); a default-move-init decl (`T x <-- y`) nulls after the var-decl store.
            Iterator
            arithmetic: `iter ± int`, `iter[i]`, and the `++`/`--` bump all
            step through emitElemAddr (typed GEP for a static element, a
            convention-stride byte GEP for a runtime-sized one); `iter - iter`
            is ptrtoint-diff / sdiv by the matching emitSizeValue stride
            (2026-08-04 — see readme-classes ONE ADDRESS FUNNEL). Pointer
            comparisons icmp the raw pointers, SIGNED — pointers are signed in
            slids, so ordering them uses the same predicates an `intptr` gets.
            That is not cosmetic: classify settles a mixed `ptr <=> intptr` pair
            on intptr, so an unsigned pointer ordering would make the same two
            addresses compare one way against each other and the other way
            against an intptr holding one of them. A kCastExpr
            (`<Type^> x`) emits the operand then widen::convert twice
            (operand->target->dest); convert's pointer head makes ptr<->ptr a
            value no-op (opaque `ptr`), ptr->intptr a `ptrtoint`, intptr->ptr an
            `inttoptr` — and asserts if a pointer ever reaches the SCALAR
            conversion path (an ungated ptr->non-intptr would store a `ptr` as an
            integer; classify rejects them, so this guards against a missed gate).
            A kConvertExpr (`(Type = expr)`) reaching codegen is now only a SCALAR
            (primitive leaf) target — neither a CLASS nor an AGGREGATE target arrives
            here: classify+desugar lowered a class target to a lifted `_$cret` temp
            (construct + fill), and an AGGREGATE target to a tuple of per-slot sub-
            conversions (classify::lowerAggregateConversion), so the node was already
            replaced. So this arm emits the operand at its own type and calls
            emitConvertWalk, which for a scalar leaf bottoms out at widen::convert-
            Explicit. (emitConvertWalk is still FORM-AGNOSTIC — it recurses on the DST's
            slots (cgAggSlotCount/cgAggSlotType) and extractvalues the source slot by
            index, identical for an LLVM array `[N x T]` and a struct — but its
            AGGREGATE arm is now BYPASSED for conversions, since aggregate targets
            desugar per-slot in classify.)
            convertExplicit is the FULL value grid (sibling to convert, which
            only widens): trunc / sext / zext / fptrunc / fpext / fptosi /
            fptoui / sitofp / uitofp, a same-width int change is a no-op (sign
            reinterpret is free), `->bool` is a nonzero (`icmp`/`fcmp une`) /
            non-null test, a pointer source is `ptrtoint` (->intptr) or the
            non-null test (->bool). It never reports — classify pre-validated
            — and asserts on any state classify should have caught. The result
            is then flexed into dest via widen::convert.
            THE MEMORY MANAGER (2026-12-15): every allocation below calls
            slids:memory:alloc(intptr, (const char)[] site) and every free
            slids:memory:free(void^) — never C's malloc / free. THE SITE (2026-12-16):
            allocSiteArg passes `ptr @.str_N`, a string-pool constant (deduped by text)
            "file:line function type" — the node's file (bare name) and token line,
            the function being emitted (readableSymbol: its Itanium symbol demangled,
            params dropped, `::` -> `:`, `$NN` decoded, a flavor's `.N` dropped:
            `slids:Vector<Row>:reserve`), and the allocated type alias-stripped (`T`
            for new T, `T[]` for new T[n]; a template's T spells its binding). A
            runtime-sized global's thunk names `global <symbol>` at its initializer.
            The one-arg alloc(intptr) stays in memory.slh for foreign callers. The symbols are minted by desugar through the
            one Itanium encoder (itaniumEncoding; memoryAllocSymbol / FreeSymbol /
            InitSymbol / ExitSymbol, memoryAllocSiteSymbol -> ast::Tree, no entry needed, so a TU need not
            import slids.memory) and must match lib/hdr/slids/memory.slh. A slids
            `main` calls init right after `@__$layout_run` and pushes exit as the
            FIRST entry of its root DtorScope, so exit unwinds LAST on every exit —
            after every local and after `__$global_dtor_all`. The prologue declares
            alloc / free (and, with a main, init / exit) unless the TU already
            declares or defines the symbol (module_fns: memory.sl defines them; an
            importer of slids.memory declares them through the header path).
            kNewExpr: `new T` -> `call ptr @<alloc>(i64 sizeof(T))`; `new T[n]` ->
            `mul i64 n, sizeof(T)` then alloc (sizeof(T) is typeByteSize — a
            primitive / pointer / array / tuple; a CLASS uses its size VALUE via
            emitSizeValue);
            placement (children[1]) -> the address itself, no allocation. An assert
            guards an unsized element (classify gated it). A class object is
            constructed THROUGH THE FUNNEL (emitConstructAt, register_dtor=false since
            delete owns the dtor): a single object from children[2] (an absent init
            default-constructs); an array WITH a size-matched initializer builds the
            whole `T[k]` in one emitConstructAt (the array<->tuple bridge distributes
            it + runs each element's ctor); an array with NO initializer broadcasts the
            default value per slot, each finalized via emitConstructed — a RUNTIME-SIZED
            element (imported opaque / computed) instead allocates at the convention
            stride and builds each slot through emitConstructAt at an emitElemAddr
            address; the cookie gate is delete's (`typeNeedsHook || sizeIsDynamic`) and
            delete's reverse loop steps through emitElemAddr too. delete of a
            class runs its complete dtor — see readme-classes.txt. kDeleteStmt: load the pointer, `call void
            @<free>(ptr)`, store null back to its alloca. For a pointee that needs
            destruction, delete branches on bit 3 of the pointer (count present or not)
            rather than on T^ vs T[] — readme-classes.txt DELETE. The compiler declares no C
            symbol itself any more (printing is a LIBRARY concern, lib/src/string.sl;
            malloc / free are the memory manager's, lib/src/memory.sl).

PRODUCT FILES (.h / .cpp pairs)

  token     Token { kind, text, file_id, line, col, length }. List owns the
            token vector AND a per-file registry { path, source, line_starts,
            imported_by, template_source, private_owner }. APIs: add(),
            openFile(). Deque-backed file table so Stream pointers stay
            stable across imports. private_owner is THE VISIBILITY RULE's
            whole provenance — see lex, and the rule under TEMPLATES.
  parse     parse-tree node types + tree storage + build/walk/annotate APIs.
            Nodes carry: nominal_type (literals, populated by constfold),
            inferred_type + op_type (expressions, populated by classify),
            resolved_entry_id (idents / lvalues / callees, populated by
            resolve), name_tok (ident token of named constructs — VarDecl,
            FunctionDef/Decl, Param; populated by grammar so entry.tok
            carets at the ident rather than the const/type keyword),
            is_const (kVarDeclStmt: declared with leading `const`),
            params (kFunctionDef/Decl: ordered kParam children),
            param_types (kCallStmt/kCallExpr: cached resolved-fn param-type
            strings driving each arg's emit dest_type). Owns the symbol table:
            Entry vector + frame stack + pushFrame / popFrame / addEntry /
            findInFrame / entryType APIs that resolve
            calls. Also owns declVisibleAt — THE VISIBILITY RULE as one
            predicate over file_private_owner (entryVisibleAt: its entry
            form, a namespace visible via any opening), shared by resolve's name
            lookups and classify's overload gathering (its FIELD sibling,
            classify's fieldVisibleAt, keys on the same use-site file). Function entries carry param_types alongside their
            return type, plus num_required (optional-param boundary — set by
            resolve at REGISTRATION for file-scope and namespace-member functions
            alike, because resolve's call arity check runs before classify's
            signature pre-pass finalizes it) and a
            def_tok/def_file_id pair (the first DEFINITION's position,
            distinct from tok = the first DECLARATION) so "first defined
            here" and "first declared here" notes caret the right
            occurrence across a forward decl + later body; kConst entries
            carry literal_text + literal_kind
            (filled by constfold; read by constfold at substitution sites).
            Stage-vs-product rule: stages make decisions, parse owns
            storage and lookup.
  ast       ast node types (separate set from parse) + tree storage +
            build/walk/annotate APIs. Nodes carry nominal_type +
            inferred_type + op_type + resolved_entry_id + params +
            param_types propagated from parse; a call/def `name` carries the
            mangled symbol (baked in by desugar's functionSymbol). No
            layout-offset fields — LLVM owns the byte offset (codegen index-GEP).
            file_id / tok back-pointers attribute to source.

PLUMBING

  main.cpp        Pipeline orchestrator. Parses argv (-o, -I, the
                  dependency flags -MF <file> / -M, --scan-deps <frag.mk>,
                  --instantiate <dir>), opens the root via lex::run, walks
                  the seven stages, prints diagnostics + exits 1 if any
                  errors, otherwise runs codegen. --instantiate <dir> is the
                  INSTANTIATION STAGE (no source file): it reads every .sli
                  under <dir>, compiles a generated root, and declares what
                  its positional .o arguments define (TEMPLATES, cross-TU,
                  THE INSTANTIATION STAGE).
                  --scan-deps is lex-only and exits before the pipeline:
                  dependency generation must not require the program to
                  compile. Its libraries are the loaded TEMPLATE SOURCES only
                  (a header with no templates names no source file, so a
                  Makefile lists such a module's object by hand), and the
                  consumer's BUILD name is the fragment's (`<name>.deps.mk` ->
                  `<name>.ll`, `<name>_TMPL_OBJS`), not the source's stem — a
                  consumer may share a stem with a library it imports
                  (test/lib builds vector.sl as t_vector). The fragment
                  wires the consumer into the build dir's ONE stage
                  (`<c>_TMPL_OBJS = <libs>.o <bld>/slids_inst.o`;
                  `<bld>/slids_inst.ll: <bld>/<c>.ll <libs>.o`). There is no
                  library ordering (the type-argument edges, deduced-call
                  edges and cycle error of 2026-11-13/15 are gone): template
                  sources compile as ordinary TUs and the stage builds every
                  instance in one process. Library build files sit at the MODULE PATH
                  under the build dir (slids.vector -> <bld>/slids/vector.ll
                  / .o / .sli / .d), so a pattern rule maps an object back to
                  <root>/slids/vector.sl and a local `map` never shares a
                  file with slids.map; the stage reads the pool's .sli
                  files RECURSIVELY for that reason.
                  A LEX ERROR during the scan is NOT rendered: the
                  scan prints one `slidsc: scan-deps: <file> has errors.` line
                  per erroring file and exits 1 (no fragment written; the
                  Makefiles `-include` it, so make goes on to the compile,
                  which reports the error in full ONCE — a closure shared by
                  several TUs would otherwise repeat it per scan). -M / -MF
                  emit a make rule for the .ll target and its sources — the
                  root .sl plus every transitively-imported .slh — read
                  straight off tokens.files right after lex (so deps land
                  even when a later stage errors); a Makefile `-include`s the
                  .d so editing a header retriggers the dependent compiles
                  with no hand-maintained header list.
  diagnostic.h/.cpp  Record { file_id, tok, message, notes }, Note (same
                     shape), Sink (vector of records). APIs: report(),
                     hasErrors(), render(). render() walks the unified
                     token::List to look up source line/col/length and the
                     file registry for path + context lines + caret-sled +
                     imported-by chain. Caret-sled is bracketed at both
                     ends: length 1 → `^`; length 2 → `^^`; length N → `^---^`
                     (v1-style). Color-gated on isatty + NO_COLOR. Messages
                     are sentence-shaped throughout: capital + period.
                     THE INSTANTIATION CONTEXT (2026-10-19): Sink.context is
                     a stack of notes pushed by the RAII InstantiationScope
                     while a template instance builds — instantiateAndClassify
                     (function/method), instantiateClassTemplate (layout),
                     drainClassTemplateBodies and classifyScope (class bodies,
                     via Tree.instance_use_site, the first use) — spelled by
                     parse::instanceSpelling. report() appends them innermost
                     first ("in the instantiation of 'X', required from
                     here."), skipping a location the record already shows (the
                     private-name chain keeps its shape). A demanded instance
                     has no use site: its note renders location-free as
                     `slidsc: note:` ("demanded by another file's instantiation
                     demand").
  Makefile        -std=c++17 -Wall -Wextra -Werror -Wswitch-enum.
                  Builds to ../bin/slidsc. Objects in ../build/compiler/.
