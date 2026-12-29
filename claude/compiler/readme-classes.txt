compiler — CLASSES (companion to readme.txt)

Per-stage current-state notes for the CLASS cluster, spun out of readme.txt to keep
the map file navigable. Covers: class definition + ctor/dtor; new / delete / sizeof
+ explicit `.~()`; class-as-namespace + local / hoisted classes; the namespace<->
class scope abstraction; single inheritance; and re-opening classes + the external
form. Other clusters stay in readme.txt (pipeline, design principles, type
representation, assignment relation, tuples/arrays, stage/product files); cross-refs
to those name "readme.txt <SECTION>".

TEMPLATES × CLASSES, current state (readme.txt TEMPLATES owns the design):
a class body may declare a TEMPLATE METHOD (`T scaled<T>(T v) { ... }`) — it shares
its name with ARITY-DISJOINT template siblings (the count selects) AND with plain
methods (PLAIN BEATS TEMPLATE: the plain set is probed first, the template binds
what no plain takes), shadows and is shadowed across the base chain like any
method (the `Base:m(v)` bypass spelling pins a base's template through a shadow),
may not be `virtual`, and its instances leave a virtual class's vtable
undisturbed. TEMPLATE OPERATORS (`op*<T>(Vec^ a, T b)`, canon operator_tmpl.sl)
are template methods named `op<sym>`: inference-only dispatch, plain-beats-
template per family (`op+=(int)` beside `op+=<T>(T)`), per-INSTANCE validation
of the operator rules; template op= / op<-- / op<--> are rejected (the
value-init probe and the transfer invariant take concrete operators). A templated HOOK is unspellable (`_`/`~` take no template-list). A
function template's T may bind a class — through REFERENCE parameters (`T^`), or
through the BY-VALUE spelling via THE CONVENTION OF CONVENIENCE (readme.txt
TEMPLATES): a bare-`T` param whose binding is a class/tuple becomes `(const T)^`
with auto-deref'd uses, uniform across every template kind and class flavor;
instance bodies dispatch class operators and return class values through the
ordinary machinery, methods included.
A class BODY may also declare an ALIAS template (used qualified `Box:BR<int>` or
bare by the class's own members), and a class field may be typed by a template-alias
use.

CLASS TEMPLATES are LANDED (single-TU): `Vec<T>(T x_ = 0, T y_ = 0) { body }`,
used `Vec<int> v(3, 4)` — the type-list is REQUIRED. An INSTANCE is an ordinary
class to this whole file's machinery: every init form (args, copy, default,
empty slot, nameless temp, `new`, arrays, globals, tuple slots), the declarator
funnel, the transfer invariant (user AND synthesized op=/op<--/op<-->), the
ctor/dtor hooks with full destructor balance, user operators, for-class (both
flavors), and inheritance BOTH directions — a class may derive from an instance
(`Vec<int> : Der`, base members bare-visible, upcast free) and a template may
carry a base (`Base0 : TDer<T>`); a ROOT virtual template gets `_$vptr`, and a
plain class deriving a virtual instance dispatches through it. The instance's
member vocabulary is a class's: consts, aliases, enums (members qualified
`E:eOne`, the language-wide enum rule), nested (hoisted) classes, methods
calling free templates. Bound as a type ARGUMENT, a class (or another instance,
via an alias — `alias VI = Vec<int>; Pair<VI, int8>`) propagates its
needs/hooks through the instance's fields transitively. Instantiation timing,
the self-name stack, member liveness, and the runaway caps: readme.txt
TEMPLATES. Canon test/template/class.sl.

A class template may be INCOMPLETE, RE-OPENED, and COMPLETED, like a plain
class: every opening repeats the (matching) template list, the `...` rules
fire at the declaration, and instantiation clones EVERY opening — the clones
re-run the plain-class merge, so appended fields (class-typed included, with
needs propagation), hooks split across openings (declare in one, define in
another), overload sets spanning openings, the virtual re-open rules, and
user transfer operators contributed by a re-open all behave exactly as a
plain class's openings do. EXTERNAL members (`T Ext:gete()`, `const int
Ext:kk`, alias, enum) relocate into the pattern and ride every instance. A
NEVER-COMPLETED incomplete template errors (an incomplete class completes
cross-TU via its header; header-declared INCOMPLETE templates stay deferred).
Canon test/template/complete.sl.

CROSS-TU class templates are LANDED (readme.txt TEMPLATES owns the design):
the header declares the template — full field list, member DECLARATIONS,
hooks and even a user op= as bodyless decls — and its same-named source
supplies the bodies through the RE-OPEN machinery above; consumers get the
complete layout (sizeof folds, fields construct with defaults) but
declaration-only members, kDeclare linkage, and every flavor is emitted ONCE
— by the instantiation stage (`slidsc --instantiate`, one per build dir), or
by the template source's own TU for a flavor the source itself uses (the
stage then declares it): the synthesized AND user transfer
operators, the hooks, the vtable of a virtual flavor all cross the seam as
external symbols (a consumer may derive a local class from an aggregated
instance base and dispatch through it). A flavor with a LOCAL type argument
instead clones the loaded source's bodies and emits INTERNAL in the consumer
— the only TU that can; that includes a TEMPLATE METHOD of an imported plain
class, whose instance is the ONE sanctioned exception to the owner-linkage
rule (an internal method of a declare-only class — Entry.tu_local_instance;
readme.txt TEMPLATES), and the virtual/user-op= flavors, whose vtable and
canonical copy emit internal with their class. A source-side member not
declared in the header exists only in the module's own flavors; a consumer
may neither define nor re-open a header template ("defined by its module's
source"); a header-owned class template may not contain a NESTED class or a
TEMPLATE METHOD (no body-delivery channel for either — rejected), but MAY
carry a nested ALIAS template: type-level, the header delivers it whole,
nothing to aggregate — reached INSTANCE-QUALIFIED from any consumer (the
bare-host spelling is out of the syntax since the 2026-07-26 repeal, and
`<>` is rejected on header-owned templates) (readme.txt TEMPLATES). Canon
test/import/tmpl_test.sl + tmpl_test2.sl + tmpl_lib.slh/.sl.
RESTRICTIONS: a class template owns its name against a LISTLESS opening or a
plain class. An instance's members ARE nameable from outside
(`Kit<int>:Sub` / `:Elem` / `:E:eOne` / `:kBase` — a qualifier segment may
carry the type-arg list; the one chain walker resolves it as a type use,
minting the flavor on demand), and the `Base:` bypass names an instance
base through any spelling of the flavor (`VB<int>:tagv()`, `VB<T>:` in the
template's own body — the qualifier canonicalizes to the registered
instance before the depth walk); an instance qualifier is never a
REGISTRATION target ("Cannot add a member to a template instance").
NESTED TEMPLATES
landed TU-local (readme.txt TEMPLATES; canon nested_tmpl.sl): a TEMPLATE
METHOD inside a class template (per-flavor patterns; the snapshot carries
the flavor's self-redirect), a HOISTED class OR alias template — PER
FLAVOR since the 2026-07-26 repeal: the qualifier binds the outer params
(`TClass<int>:UClass<float>` — an unlisted outer T arrives from the
flavor; re-listing shadows, innermost wins), a bare pattern qualifier is
a compile error, the LISTLESS flavor `TClass<>` reaches the members with
no list dependency (fields/methods/base stripped, the rest by dependency
fixpoint; qualifier-only: never storage, never an argument, never
constructed), and DISTINCT qualifiers mint DISTINCT types — including
per-flavor enums, consts, and globals (a global is distinct STORAGE per
qualifier) — nested template TYPES
(`Vec<Vec<int>>`, the `>>` closer split), and class/function/alias
templates in a template function's or method's BODY (block-scope
registration as-is). Nesting composes to ANY DEPTH
(`A<int>:H<int>:D<int>`, aliases and consts at depth, namespace-hosted
chains) and BASES ride at every level: a nested class may derive from a
SIBLING, a file-scope class, or a template INSTANCE (spelled with the
outer T, virtual + dispatchable); a hoisted template may derive from a
file-scope class or an instance of its OWN list; hooks and user
transfer operators in nested classes fire per flavor — canon
class.sl (Spec) + nested_tmpl.sl (Host2). OUT-OF-LINE members of a
class template LANDED 2026-07-26: the owner SPELLS its template list —
the definition's binder surface, positional (a definition or a RE-OPEN
may RENAME the params; the subtree re-spells to the pattern's names) —
for methods, method templates, hooks, and operators; a BARE template
owner is a compile error, and a template's consts/aliases/enums are
added by a re-open (readme.txt TEMPLATES; canon class.sl ool block
+ complete.sl Ext).


CLASSES + CTOR/DTOR (landed this phase; spans every stage)

  * A class IS a named tuple. `Name(field-list){body}` (grammar parseClassDef: an
    identifier directly followed by `(` at file scope — a function is `Type name(`).
    The field list reuses the param-list parser (kParam nodes, defaults in
    children[0]) — parseParamList, shared with function/method parameter lists and a
    `global (…)` group's members. AN EMPTY SLOT IS LEGAL WHEN SUPPLYING VALUES AND
    ILLEGAL WHEN DECLARING NAMES: a construction `Class c(,2,3)` and a destructure
    `(x,,z) = t` both mean "take the default / discard this position", but a
    DECLARATION list has no name to omit, so every slot must be spelled. That split
    is why parseParamList and parseDestructureSlots are separate loops and must not
    share a rule — in the destructure loop a trailing `,` is MEANINGFUL (`(x,)` is
    two slots, the second discarded), in parseParamList it separates nothing. The
    trailing case is the only one parseParamList had to be taught: a leading or
    interior empty slot already fails on parseDeclarator's Required name policy,
    while a trailing comma slipped through because the loop's ONLY emptiness test is
    its top condition, which cannot tell "the list is empty" (the legitimate `()`)
    from "another item follows". Checked where the comma is consumed, careted at the
    COMMA (the token to delete), and the message names what the caller declares —
    "field" / "parameter" / "global variable". resolve registerClass builds a
    ClassInfo (field names / types /
    the stable kParam nodes / def location) and interns the kSlid type CARRYING its
    field slot types (widen::internSlid) — so the whole tuple aggregate path
    (construct, store, slot access, llvmForRef -> literal struct) is reused and
    codegen needs NO symbol table; the layout rides on the type. requireKnownType
    accepts a registered-class leaf, INCLUDING inside a tuple (leafIsKnownClass has
    a kTuple arm — a tuple type is known iff every slot is a built-in OR a known
    class). A class as a TUPLE SLOT or ARRAY ELEMENT initializes BY SLOT through the
    SAME constructClass path as a class FIELD and a single `Point pt = 0`: classify's
    kTupleExpr arm constructs each class-typed slot from its init value (a scalar /
    tuple is the slot-class's ctor input, field-arity validated per slot), so
    `(Point,Point) t = (0, (3,4))` builds each Point in place. Aggregate INIT is by
    slot, iteratively and recursively, the leaf reusing the single-element class
    init — no separate aggregate leaf path (the rewritten slots are layout-matching
    construction values, so desugar/codegen are unchanged).
  * INFERRED FIELD TYPES — a typeless field with a DEFAULT (`Class(x = 1, y = 3.14)`)
    infers its type from the default's preferred type (x -> int, y -> float, width
    follows the value), like an inferred local / param / const. STAGING: a field type
    is a kSlid LAYOUT slot (attached by internSlid at resolve registerClassBody) and a
    default isn't folded until constfold, so resolve DEFERS — it registers a kNoType
    slot (a typeless field with NO default still errors "needs an explicit type"); then
    a classify pre-pass (classifyClassSignature, in classifyScopeSignatures, BEFORE any
    method body / construction reads the field type) folds the default, infers, and
    RE-INTERNS the handle (internSlid by name+def_id, slots excluded from structKey, so
    every reference updates). An inferred field is always PRIMITIVE (a const-expr default
    can't be a class), so the resolve needs-ctor/dtor fixpoint that ran on the kNoType
    slot stays correct — no re-run. Canon test/class/field.sl; [[project_inferred_field_types]].
    A field whose type carries a CONST-EXPRESSION ARRAY DIM (`b_[kN]`, or an alias whose
    target bakes late) gets the same re-intern one stage earlier: constfold's
    refreshClassLayouts, after the dims bake (readme.txt, the dim_sink passage). Before
    2026-12-15 a named dim in a field list never resolved ("Array size must be an integer
    constant."), and an alias-typed field kept the provisional `[1]` in the layout —
    silently, so a run-time index wrote past the object. Canon test/class/field.sl (Dims /
    Banked / Holder).
  * `.field` is a kFieldExpr (grammar postfix `.name`); classify types it via the
    ClassInfo; desugar lowers it to a kIndexExpr over the field's slot index, so it
    never reaches codegen (slot access by name). `^field` address-of walks
    kFieldExpr chains (resolve) and emitElementAddr GEPs a kSlid slot.
  * A FIELD DEFAULT IS DATA — a foldable constant or an aggregate of foldable
    constants, nothing else (canon test/class/field.sl; the globals rule's twin,
    the SAME isConstantInit predicate, checked in classifyScope's kClassDef field
    loop AFTER constfold folded defaults so a constant expression / named const /
    enum member passes as its literal). A STRING LITERAL is a constant (canon
    2026-07-24: `A(char[] a = "a")` and the sized-array `char s_[6] = "hello"`
    are both valid; the const spellings revisit with const enforcement). A
    construction (any arity — zero-arg too: an absent default already
    default-constructs), a call, or a `new` is rejected at the class definition.
    The check reaches template FLAVORS (instance clones run classifyScope),
    block-scope classes, and re-open-APPENDED fields. A default always
    FIELD-LISTS at the fill — a matching user op= on the field's class is never
    consulted (the field op= exclusion below).
  * CONSTRUCTION (classify classifyClassInit) normalizes every init form to a
    per-field tuple: each field = init slot, else the author default (read LIVE off
    the kParam node — constfold may have replaced it), else default-constructed
    (classZeroValue: 0 / 0.0 / false / nullptr for a scalar/pointer; RECURSIVELY a
    TYPED array / tuple value whose leaves are themselves default-constructed — a
    class leaf via constructClass with ITS field defaults; only void / an
    unregistered class errors. The synthesized aggregate nodes carry inferred_type,
    else codegen's array field-init asserts on an untyped element). A class-typed
    field constructs RECURSIVELY (constructClass): a scalar/tuple is the sub-class's
    ctor input filled with ITS defaults; a same-class value copies. The `=` form
    SPREADS its tuple slot-to-field; the call form keeps each arg whole. An EMPTY
    slot in the CALL form (`Class c(,2,3)` / `(1,,3)`) is a nullptr in the provided
    list: the field loop early-branches on it, consumes its position, and fills it
    from the field default (fdefault / recursive sub-class / classZeroValue) exactly
    as a tail under-fill would — so a leading/interior omission means "default this
    one" (grammar parseCallArgs allow_empty; the two construction-declarator sites
    only, a TRAILING comma rejected). The `= (tuple)` value-init form has no empty
    slots — it goes through buildClassFromValue's op= path, not this loop (todo).
    A SOURCE-PRIVATE field (canon 2026-08-17 — a field an imported template's
    SOURCE supplied; see readme.txt SOURCE-PRIVATE FIELDS for the provenance
    test, and THE VISIBILITY RULE there for the NAME half of the same
    sentence) IS NOT A SLOT in this walk — and in a consumer of an AGGREGATED flavor,
    which is opaque since 2026-10-21, not a slot at all (stripped; @C__$ctor places
    it): it cannot be supplied positionally or by
    an empty slot — it always takes its author default (else zero /
    default-construct) and consumes NO initializer, exactly like an under-filled
    tail, even MID-LAYOUT (the tuple maps over the fields VISIBLE at the use
    site — base splice included, its width filtered too). The arity cap is
    flatVisibleFieldWidth, so the over-fill diagnostic counts visible fields and
    notes the hidden remainder. The same spelling legitimately supplies more
    fields inside the library's own TU (importer-relative visibility); a
    class-typed field's DEFAULT sub-constructs under the DEFAULT's file, so
    library-authored defaults keep library visibility.
    A class — OR an array/tuple whose leaves are classes (widen::hasInPlaceClass, recursing array
    elem + tuple slots, stopping at a pointer/iterator) — is definitely-initialized
    (DA) and default-constructed IN PLACE even with no initializer: resolve marks it
    initialized, and classifyStmt (and the per-field loop) synthesizes the
    construction via classZeroValue, recursing through arbitrarily MIXED arrays/
    tuples to every buried class leaf, so a class is never uninitialized. Covers a
    LOCAL, a class FIELD of array/tuple-of-class, and deep mixed nesting; canon
    tuple/combined.sl (default + literal + variable forms).
  * NAMELESS CONSTRUCTION: a `Class(args)` call whose callee resolves to a kClass
    (not a function) is a CONSTRUCTION, not a call — resolve flags `is_construction`
    (resolveCallTarget accepts a kClass target instead of "is a variable, not a
    function"); classify (classifyConstruction) wraps the args as the `Type name(args)`
    init tuple and runs classifyClassInit. desugar then lowers it onto the EXISTING
    construction machinery (no new codegen): FORM 1 (a bare `Class(args);` statement)
    becomes a synthetic `_$nameless` kVarDeclStmt in the current scope — ctor + the
    scope's reverse-order dtor; a hookless trivial class used this way is a no-op and
    errors ("A nameless class statement has no effect"). FORM 2 (a construction used
    inline — a method receiver, a field read, a call arg) is lifted to a `_$cret`
    temp (liftSretCallExprs); for a kCallStmt/kExprStmt the temp decl is block-wrapped
    WITH the statement so its dtor runs at the SEMICOLON. A construction as a
    DECL/RETURN rhs (incl. the `<--` move-init) builds in place (RVO — one ctor/dtor,
    the kAssignStmt unwrap is excluded). Any OTHER position — an if/while condition, a
    store/move/swap operand, a re-assignment `w = Class(...)`, a method-call VALUE
    `Class(...).method()` — is rejected cleanly (codegen's is_construction guard at
    emitExpr/emitCall, and the parser's "method call in an expression" error), never
    miscompiled. Detail: test/class/nameless.sl. (A construction as a STORE TARGET is no
    longer among the rejects — see the next entry.)
  * A NAMELESS OBJECT AS A STORE TARGET (2026-11-17, canon nameless.sl). Rule: a statement
    building a nameless object must give something the chance of a side effect — form 1
    through the ctor/dtor, form 2 through the method or the assignment.
      - a FIELD store rooted at a construction (`Class.f = v`, `Class(1).f[0] = v`,
        `Class.f += v`, `Wrap.in_.c_ = v`) is FORM 1. classify's liftNamelessStoreTarget
        (called first in the kStoreStmt and kAugAssignStmt arms) spills the construction
        through spillToTemp into a `_$nameless` local and pushes its decl into the
        statement's PRELUDE — the one placement that gives enclosing-SCOPE lifetime, which
        is what form 1 is (an unnamed local, not a temp) — then the root reads it. Only a
        root whose IMMEDIATE step is a field qualifies (`Class(1)[0]` is op[] on a temp).
      - a WHOLE-object store — `Class = rhs` / `Class(args) = rhs` — follows the op= that
        findClassOperator selects. A USER op= (written or inherited) is FORM 2: the
        statement becomes the kMethodCallStmt `Class.op=(rhs)`, a method call on a temp
        (dies at the semicolon). The SYNTHESIZED op= (Entry.synthesized) has no side effect
        of its own: FORM 1, the same spill as a field store.
      - form 1 on a trivial class is "A nameless class statement has no effect" (the
        `Class;` error). A bare field READ statement `Class(1).f;` is "A nameless class
        expression has no effect." (classify kExprStmt, isNamelessFieldRead); the
        parenless `Class.f;` is the grammar's "Expected '='", as for any name.
      - resolve feeds it: a kAssignStmt whose name is a kClass becomes a kStoreStmt whose
        target is the class name, resolved as a value (so a construction); a kStoreStmt
        rooted at a FUNCTION call is "Cannot assign to the result of a function call."
      - `Class(args) = rhs` shares its shape with the tuple conversion shorthand
        `t (T,...) = e`; readme.txt (grammar) has the value-vs-type reading.
  * BARE CLASS NAME = DEFAULT CONSTRUCTION: a class name with NO parens is `Class()`
    (a zero-arg default construction). In a VALUE position resolve rewrites a bare
    kIdentExpr that resolves to a kClass into a zero-arg construction kCallExpr
    (is_construction) — but ONLY when EVALUATED; an UNEVALUATED operand (sizeof /
    ##type, the resolveExpr `unevaluated` flag) keeps the name as the TYPE. In a
    STATEMENT position grammar accepts a bare `Name;` as a zero-arg kCallStmt flagged
    `parenless`. Model: `Name;` = "evaluate Name and DISCARD". resolveCallTarget turns a
    parenless kClass into a construction (form 1); resolveUserCall turns a parenless
    VALUE name (local / param / const) into a discarded READ — a kExprStmt holding the
    kIdentExpr — which "uses" the name (marks read_locals, so the unused-local sweep stays
    quiet) and evaluates to nothing, exactly like a postfix `arr[0];`. A parenless FUNCTION
    name is a call missing its parens ("Function call is missing parameter list '()'." — a
    function is never a value); a namespace / type is "'X' is not a statement." So a stray
    name is never silently CALLED, but a value name is a cheap "use it" no-op.
    No new codegen — construction reuses the zero-arg machinery, the read the expr-stmt path.
    Canon: `NoInitClass;` / `(NoInitClass, 7)` / `NoInitClass a[2] = (NoInitClass,
    NoInitClass)` in test/class/nameless.sl.
  * A CONSTRUCTION IS LOWERED EXACTLY ONCE (2026-10-14). classifyConstruction REWRITES its
    node — it moves the arg children into the `Type name(args)` init tuple and leaves
    children[0] = the per-field construction tuple — so running it twice wraps the FIRST
    pass's tuple as a lone initializer and checks it against the class's field count. It
    therefore guards itself on `ctor_lowered` (set beside the two type stamps; cloned in
    parse::cloneExpr) and a second pass only re-stamps inferred_type from return_type,
    exactly as the kConvertExpr arm guards itself on `class_conversion`. THIS IS NOT
    DEFENSIVE CODING — an OVERLOADED call infers each argument TWICE by design (readme.txt,
    classify: context-free to rank, then again with the chosen param type so a strong-const
    literal obeys the typed-value widen rules), and inferExpr has no re-entry guard of its
    own. A construction argument could not survive that: the symptom was spelled by the
    class's field count, which is why it read as an arity complaint rather than an
    overload one — 0 fields reported "has 0 field(s) but 1 initializer(s) were given", 2
    fields misassigned slot 0 ("Cannot assign '(int, int)' to 'int'"), and 1 field passed
    SILENTLY because 1-vs-1 satisfies the check. Nothing in classifyConstruction reads the
    inference context (the class comes from resolved_entry_id, the field types from the
    class), so re-running could only ever destroy work. Canon
    test/function/overload_fn.sl (ctor0/ctor1/ctor2/ctor3/lone) +
    test/class/overload_cls.sl (the method twin, incl. a bare SIBLING call and a deref
    receiver).
  * INIT FROM A TUPLE-LIKE VALUE: a class also initializes from any aggregate VALUE
    source — an array / tuple variable or constant, a sub-array row, a function
    return, an op result — spread across the fields BY SLOT (a class IS a named
    tuple): a partial source fills the lead and defaults/zeros the rest, and a slot
    feeding a class-typed field recurses. classifyClassInit spreads a side-effect-free
    lvalue in place (`src[i]` element reads); classifyStmt first spills any source
    that ISN'T a bare identifier (a call / op / `g[bump()]`) into a `_$cinit` temp so
    it is evaluated ONCE — spliced via classifyStmtList's prelude, classify's only
    statement-minting hook. A SAME-TYPE source is NOT spread — it is a whole-object
    COPY, or a MOVE for `<--`: classifyClassInit short-circuits it (deepStrip equality
    with the class type), codegen dispatches the transfer to the class's COPY / MOVE
    FUNCTION and STILL runs the ctor, so a copied/moved object is constructed exactly
    once and balances its dtor. COPY / MOVE / SWAP AS FIRST-CLASS OPERATOR METHODS: the
    default op=(Self^) / op<--(Self^) / op<-->(Self^) are REAL memberwise methods — resolve's
    `synthesizeClassTransferOps` mints them (unless the user declared one, which shadows, or
    a base / field lacks it, which mints it DELETED — see DELETED METHODS) as
    kFunctionDef + kFunction entries (marked Entry.synthesized) in the class's op tree, body
    one statement per field `_$recv^.fi OP _$src^.fi` (copy / move / swap). The default
    op=(Self^) is `defined` in EVERY TU (importers included), so it shares the name `op=`
    with any user CONVERTING operator (`op=(int)`); member-overload gathering therefore
    dedups by SIGNATURE, not by "anything defined," or the default would hide the user op=
    from an importer (see readme.txt "CANDIDATE GATHERING"). It runs at the
    resolveScopeBodies choke point — the SINGLE per-class body pass every driver funnels
    through (file-scope, hoisted, reopened, derived, virtual, class-nested, AND function/
    block-LOCAL classes), so EVERY class is covered by one mechanism. Each per-field stmt
    dispatches THAT field's op, so a class field recurses into its own transfer (memberwise:
    `@Outer__$copy` CALLS `@Inner__$copy`) and a primitive/pointer leaf bottoms out at a
    plain store/move/swap. desugar's methodSymbol renames op= / op<-- / op<--> (user OR
    synthesized) to `@<Class>__$copy` / `__$move` / `__$swap`, so definition and every call
    agree; codegen just CALLS that symbol (`emitCopy`/`emitMove`; a tuple/array walks PER LEAF
    via `emitAggregateTransfer`/`emitAggregateSwap`, so a class element runs its op — past
    16 elements in a LOOP, emitCountedLoop, readme.txt kSwapStmt; a class-FREE sub-tree
    beside the class is one memcpy).
    THE TRANSFER INVARIANT: a whole-class transfer ALWAYS runs the class's transfer function.
    NEVER a blit. The gate is STRUCTURAL — `widen::hasInPlaceClass` ("is a class physically in
    this storage?") — at all THREE transfer sites (emitInitFill's move arm + its copy arm +
    kSwapStmt). It used to be BEHAVIORAL (`typeNeedsHook`, "does a ctor body exist?"), and a
    class can answer NO to that: a class with no ctor/dtor fell past the gate into an inline
    load/store TWIN that re-implemented the transfer and silently skipped the class's operator
    — so a hook-less class's user `op<--` never ran. Fixed 2026-07-12; the twins are
    unreachable for a class-bearing type and only pure POD (no kSlid anywhere in the type)
    still load/stores. A class transfer now has exactly ONE implementation — the operator body
    — so there is no twin left to drift out of sync with it. Pinned by evaluate.sl's Triv (a
    hook-less class whose op= / op<-- PRINT) and Sw (its op<--> too, plus a tuple of them:
    hooks are irrelevant, aggregates walk per leaf).
    A FOURTH site had the same hole, by OMISSION rather than by a wrong gate: a class-bearing
    aggregate filled from a tuple LITERAL (`(Trk, Trk) t = (a, b);`). Neither transfer arm
    fires — a literal is not an lvalue — so it fell through to the WHOLE-VALUE store at the
    bottom of emitInitFill, which builds one struct value (loading each element) and stores
    it: a blit, right past every element's op=. The whole-tuple form (`t = u`) dispatched
    correctly, so the two spellings disagreed. Fixed by making the literal a DISTRIBUTED fill:
    emitTupleFromTuple (and emitArrayFromTuple's class-element arm) GEPs each slot and
    recurses into emitInitFill, putting every element back on the funnel — an lvalue element
    runs its op= / op<--, a CONSTRUCTION element builds directly in the slot. Gated on
    hasInPlaceClass, so a POD aggregate keeps the cheap whole-value path. Pinned by
    evaluate.sl block V.
    A FIFTH site asked the same wrong question, in the SEQ temp path: emitSeqEffects
    constructed a phrase-scoped temp in place only when it WAS a class (`form == kSlid`), so a
    spilled TUPLE OF CLASSES fell into the scalar store path — where a class-bearing sret call
    has no destination to build into ("Returning a class by value in an expression position").
    Same fix, same predicate: hasInPlaceClass. "Is a class physically in this storage?" is the
    question at EVERY site that constructs, transfers, or destroys; "is this a class?" is not.
    NOTE the contrast with CONSTRUCTION,
    which stays gated on typeNeedsHook — that one really is asking "is there a ctor body to
    call?", and a hook-less class truthfully has none. The two predicates are NOT
    interchangeable.
  * A CLASS CAN ONLY BE COPIED INTO — so it has to EXIST first. Every binding is
    alloc, init, ctor, THEN the transfer. This is NOT the order the funnel produces on its
    own: a binding site FILLS storage and then FINALIZES it (emitInitFill, then
    emitConstructed's hooks), so a fresh decl whose source is an lvalue had its CONSTRUCTOR
    RUN ON TOP OF THE COPY and silently threw it away — `D dx = dy;` on a class whose ctor
    writes its own field yielded the ctor's value, not dy's. classify PEELS the transfer off
    the declaration (`applyTransferSplit` -> `splitTransferInit`) and re-emits it as an
    assignment AFTER it: the decl initializes to DEFAULTS wherever a copy used to sit (so the
    ctor sees a properly initialized object), and the transfer copies into the constructed
    object. Same idiom swap-init has always used (default-construct, then re-dispatch as an
    ordinary swap), now generalized to `=` and `<--`. It applies PER SLOT of a tuple / array
    literal, so a CONSTRUCTION slot still BUILDS IN PLACE and only a copy is deferred —
    `(Ord(1), wa)` builds slot 0 and copies into slot 1. What decides whether a copy happens
    AT ALL is the SOURCE, not the operator: an RVALUE (a call / construction / chain result)
    has no object to copy FROM, so it elides and builds in place. Pinned by evaluate.sl
    block W (class Ord — its ctor WRITES its field, which is the only way the order is
    OBSERVABLE; every other counting class merely prints, which shows a wrong ORDER but not
    a wrong ANSWER, and is why this lived so long).
    THE PEEL ALSO BUILDS AN op= CONVERSION IN PLACE (2026-07-15). A `(Class = value)` conversion
    slot (from buildClassFromValue — the class-from-value funnel below) is peeled like any
    transfer: splitTransferInit retargets the conversion's op= FILL onto the slot lvalue and
    drops the `_$cret` construct, so a tuple / scalar value op='s directly into the default-
    constructed slot — no temp, no copy — at the root decl, a tuple slot, and an array element
    alike. Outside a decl / return (no peel) the conversion falls back to its `_$cret` temp.
    THE SAME RULE AT THE RETURN SLOT (2026-07-13). An sret slot is storage like any other, and
    return_fn.sl's canon case 3 already dictated the order — `initialize ret^; ret^.ctor();
    ret^ <-- a;` — so a non-NRVO return that MOVED into the slot and then ran the ctor on top
    was a plain spec violation. It reached the slot by a spelling classify could not address (an
    sret slot has no NAME), so the fix is in two halves: a returned LITERAL with a transfer in a
    slot is bound to a `_$ret` local and goes through the peel above (NRVO then builds `_$ret`
    in the caller's slot — the name is free); a whole-value LVALUE return is ordered in codegen
    from the class DEFAULTS classify parks on the return node. NRVO is the ELIDE of that pair
    (canon case 2: the local IS the slot, so there is no transfer at all), and it is untouched.
    Pinned by return_fn.sl class Ret (again a WRITING ctor — every other class in that file
    only prints, which is why a live miscompile sat under a green golden).
    A SINGLE class returned from a VALUE joins the same binding (2026-07-15): `return (7,8)` /
    `return 5` where the return type is a class the value op='s / field-lists is bound to `_$ret`
    too (the gate widened past hasClassTransferSlot, which sees only aggregate return types), so
    the value->class assignment the generic return path would REJECT instead runs the declarator
    funnel (buildClassFromValue) and NRVO's into the caller's slot. A CONSTRUCTION return
    (`return P(1,2)`) and a whole-value lvalue return are excluded — the arm below already builds
    / transfers them. canon construct.sl (retTuple / retScalar).
    NOT DONE IN THE CONSTRUCTION SPELLING, and not the same problem: a class FIELD given a
    class LVALUE there (`Holder h( c )`) cannot be peeled at all — it is REJECTED instead (the
    mitigation bullet below). A construction's arguments are FIELD INITIALIZERS, and a ctor must
    see its fields ALREADY INITIALIZED (evaluate.sl Q4's Hook computes `a_ + b_` in its ctor
    body), so a field's copy cannot be hoisted past the enclosing ctor the way a tuple slot's
    can — it has to land BETWEEN the field's own ctor and the enclosing ctor body, inside
    emitConstructed's hook recursion, where the initializer expressions no longer exist.
    todo.txt. The ASSIGNMENT spelling (`Holder h = (c)`) is a different operation and needs no
    such seam: it peels through the fields (THE TWO INSTANTIATION SHAPES, below).
    A GLOBAL had the same wrong answer (`global Add gb = ga;` read back the ctor's value, not
    ga's) and CANNOT be fixed the same way — a global declaration is not lowered here at all;
    its initializer becomes the body of a synthesized LAZY CTOR (desugar's collectGlobals), so
    there is no statement list to split the transfer into. That is what classify's `is_global`
    guard says. It no longer needs fixing: a global's initializer must be a CONSTANT (readme.txt,
    the globals section), so `= ga` is now rejected outright and a global class can only be
    built from a constant field list — BUILT IN PLACE. The bug is unreachable, not repaired.
  * WHAT DECIDES WHETHER A COPY HAPPENS AT ALL IS THE SOURCE — never who wrote the operator,
    and never the shape of the target. dispatchAssignInit dispatches EVERY matching op, user
    or synthesized (findClassOperator finds a same-type op= for every class). The one thing
    that skips the operator is the ELIDE, and its rule is: a FRESH decl target initialized
    from a same-type class RVALUE (`isBareLvalue==false && exact`) BUILDS IN PLACE — the
    call / construction constructs straight into the slot, so there is no object to copy FROM
    and no copy to make. Everything else transfers: an LVALUE source is a genuine copy, a
    NON-EXACT source is a convert, and LIVE storage is copied into (it already exists — that
    is the whole of "a class can only be copied into", above).
    A class RVALUE INTO LIVE STORAGE therefore works in every position — `x = Op(11)`,
    `x <-- mkOp()`, `arr[0] = mkClass()`, `r^ = Class(2)`. The source is materialized as a
    TEMPORARY and transferred in through the target's operator; the temp dies at the
    SEMICOLON. It is not spilled by classify (that gave the temp enclosing-BLOCK lifetime):
    it is left as the operator call's ARGUMENT, and desugar's ordinary argument lift
    (liftSretCallExprs, block-wrapped by liftSretCallList) makes the temp — the same path
    `fn(Class(1))` takes. These four positions used to be REJECTED ("Constructing a class in
    this position is not yet supported" / "Returning a class by value in an expression
    position"), on the grounds that a live target has no fresh slot to build into. True, and
    that is the reason for the ELIDE — not a reason to refuse the TRANSFER. Canon
    nameless.sl block 34 + return_fn.sl.
    (This supersedes the earlier synthesized-op bail, which elided a DEFAULT copy but not a
    user one — so `arr[0] = mkClass()` compiled for a class with a user op= and was rejected
    for a class without one, which is not a distinction the language makes.)
    There is NO codegen whole-value blit fallback (that
    loop + its g_defined_*_syms gate were deleted; nothing is left to fall back to). A
    CROSS-TYPE operator (`op=(Other^)` / `op<--(Other^)`, case 4) is a distinct method
    dispatched by classify, NOT renamed. canon test/class/operator.sl + return_fn.sl.
  * A `(Class = src)` VALUE CONVERSION binds a FRESH temp from src — the "assignment to a
    temporary variable" model. classify::lowerClassConversion default-constructs a `_$cret`
    and FILLS it from the source by dispatching `_$cret.op=(src)` (findClassOperator +
    makeOpCallStmt, exactly the op= a decl-init `Class x = src` would run). findClassOperator
    surfaces every op= — a user op=(T)/op=(T^) AND the synthesized default op=(Self^) — so a
    same-class source resolves to the memberwise default copy with no bespoke fallback here.
    desugar lifts the [construct, fill] pair like a construction, so the temp destroys
    through the ordinary class-temp lifetime. A conversion is thus as permissive as the
    class's op= overloads (value via op=(T), pointer via op=(T^)) PLUS the same-class default
    copy; a source no op= accepts is a clean reject. It is the 12th declarator binding site
    (plan-declarator.txt "THE CONVERSION-TARGET TEMP"); an identifier-led grammar trigger
    (looksLikeConvTarget) routes user-named / namespaced / alias / virtual targets — incl.
    TEMPLATE-INSTANCE targets (`Vec<int>` — the segments skip type-arg groups). An
    AGGREGATE target with a class leaf converts PER SLOT (classify::lowerAggregateConversion
    desugars to a tuple of per-slot sub-conversions), so a class leaf at any depth / form /
    cross-form / same-class reshape / spilled source reuses this path. The statement-level
    SHORTHAND `lvalue type = expr;` (convention of convenience #2) desugars AT PARSE to
    this same conversion — a class target rides it in every lvalue slot: a field store
    `nc.part Amt = 77;`, the decl-init slot `Wrap w Amt = 6;`, and the decl-shaped
    `x Amt = e` / `p^ Amt = e` (readme.txt, THE DECL-OR-SHORTHAND FORK — resolve keeps the
    shorthand reading when the lead names no type).
    A chain's INTERIOR link may be identifier-led too (`(Wrap = Amt = 9)` — the temp of
    the inner class conversion feeds the outer op=(Amt^)). test/assign/typeconv.sl.
  * THE TWO INSTANTIATION SHAPES ARE TWO OPERATIONS (2026-10-15). `Class c(args)` initializes
    the fields FROM THE LIST and then runs the ctor hook — simple copies only, no operator, so
    the hook reads what was PASSED. `Class c = value` initializes every field to its DEFAULT,
    runs the ctor hook, and only THEN assigns the rhs elements to the fields, iteratively and
    recursively, through each field's own op= wherever a USER one accepts the value — so the
    hook reads the DEFAULTS and the fields are overwritten after it. construct.sl's canon
    spells both sequences out; grammar's `construction_init` is what tells the spellings apart.
    Before this they were the SAME operation wherever no op= matched the whole value, and the
    difference showed only when a hook read a field.
    THE MECHANISM IS A SINK, NOT A SECOND WALK — classify's `ValuePeel`. classifyClassInit walks
    the fields exactly as it does for a construction — one arity check, one default rule
    (`defaultSlot`), one base splice, one source-private skip — but with a sink, a field whose
    value came from the rhs takes its DEFAULT in the construction tuple and its value LEAVES as
    an assignment statement against the object's path. `placeAfterDecl` (shared with the
    transfer peel) puts the decl in the prelude and the statements after it, last-becomes-the-
    statement, so BOTH peels produce the one order: alloc, init, ctor, THEN the transfers. A
    spilled source shares ONE BLOCK with the statements, so it still dies at the semicolon.
    PER FIELD the sink chooses what the canon says: a same-class value is a COPY (lvalue) or a
    MOVE (rvalue); a USER op= that accepts the value is dispatched; failing both, it RECURSES
    into that field's own fields, to the leaves — at any depth and any position (construct.sl:
    Dw->Cw->Bw->Aop threads one scalar three levels down, Multi's op= field is the second by
    flat index, HasBaseWithOp's is inside a BASE, reached through the flat splice).
    ONLY THE ROOT OF A `= value` CLASS DECL OPENS A SINK. An array / tuple ELEMENT keeps
    per-element CONSTRUCTION (`CtorDtor arr[3] = (36,37,38)` builds each element from its own
    one-field list — the `=` belongs to the array, not to an element); a CONST and a GLOBAL have
    nowhere to peel to (a const cannot be assigned after construction, and a global's
    initializer becomes the body of a synthesized lazy ctor), so both keep the construction
    form. An in-place CONSTRUCTION slot is never peeled — it BUILDS the field, so there is no
    object to copy FROM — and a same-class RVALUE at the root still elides into its storage
    (NRVO untouched).
  * CLASS-FROM-A-VALUE — op= VS FIELD-LIST, ONE FUNNEL (2026-07-15). A class slot built from a
    VALUE (a tuple / scalar, not a same-class copy) chooses between an op= ASSIGNMENT and a
    field-list CONSTRUCTION, and the choice lives in ONE place — classify::buildClassFromValue:
    when a USER op= accepts the value's type it mints a `(Class = value)` conversion (op=,
    above); otherwise it field-list-constructs (constructClass). This is the value-position twin
    of dispatchAssignInit, so `Class c = (1,2,3)` (root decl), a tuple SLOT `(C,C) t = ((1,2),
    (3,4))`, and an array ELEMENT `C a[2] = (...)` all reach a user op= identically — iteratively
    and recursively (a nested aggregate op='s every leaf). The conversion the funnel yields is
    peeled IN PLACE by splitTransferInit (the peel bullet above): it retargets the conversion's
    op= fill onto the slot and drops the `_$cret` temp, so the slot is default-constructed then
    op='d with NO temp and NO copy. EXCLUDED from op= (they stay their old paths): a same-class
    VALUE (a copy — the whole-value store), and a class FIELD reached WITHOUT a peel sink
    (constructClass field-list — there a field's transfer cannot hoist past the enclosing ctor;
    todo.txt). WITH a sink the field reaches its op= like any other slot — see the
    bullet above. THE TWO SPELLINGS ARE TOLD
    APART IN THE PARSER: `Class c(args)` and `Class c = (tuple)` both lower to one tuple child, so
    grammar sets `construction_init` on the `(args)` form — ALWAYS field-list, never a value op=
    (the `= Class(args)` construction->tuple rewrite sets it too, so a `(5)` collapsing to a
    scalar cannot match op=(int)). Supersedes the old "a declaration from a tuple ignores the
    class's op=" gap. canon construct.sl (TupleInit / ScalarOp / Boxed; pair / row / mix / nest).
  * A CLASS FIELD THAT WOULD NEED A TRANSFER IT CANNOT HAVE IS REJECTED (2026-07-15), not silently
    field-listed past the operator. A field's transfer cannot hoist past the enclosing ctor (the
    class-FIELD exclusion above), so rather than blit and skip a user operator, classifyClassInit's
    field loop diagnoses the two shapes that would otherwise do so: (a) a COPY of a same-class
    LVALUE into a field (`Holder h(c)`) — "cannot be initialized by copying"; (b) a MOVE of a
    same-class RVALUE into a field (`Holder h(mk())`) — "cannot be initialized by moving".
    A THIRD SHAPE USED TO BE HERE and is LANDED instead (2026-10-15): a VALUE-INIT field
    (`Super s = ((1,2,3),4)`) whose field class has a matching user op= used to report "cannot
    dispatch 'Class.op='". The `=` spelling peels, so that operator now dispatches after the
    enclosing ctor and the diagnostic is gone (THE TWO INSTANTIATION SHAPES). What is left here
    is the CONSTRUCTION spelling, where there is no seam to put a transfer
    in. The copy/move gate is `sub.needs_ctor || sub.needs_dtor ||
    userSelfTransferOpId(field, op) >= 0`: the last term (a DIRECT scan of the class + base frames
    for a NON-synthesized self-transfer op `op=(Self^)` / `op<--(Self^)`) catches a TRIVIAL-BUCKET
    field class — a user op= / op<-- but NO ctor/dtor — that needs_ctor/needs_dtor and
    findClassOperator both MISS (findClassOperator does not surface a trivial-bucket class's
    self-op), and whose blit would silently skip the operator. EXEMPT (legal): an in-place
    CONSTRUCTION slot (`Holder h(C(1))` — field-lists, one ctor, no transfer) and a truly trivial
    POD field (a memberwise blit is byte-identical — nothing to skip).
    THE WHOLE-AGGREGATE SPREAD USED TO BE EXEMPT TOO ("a whole-object transfer, a different
    operation") AND THAT EXEMPTION WAS A BLIT PAST THE OPERATOR. `Trkpair xp = mkTrkTup()` copied
    each element into its field and then ran the field's ctor over the copied bytes: evaluate.sl
    X1 printed `Trk:ctor: 1` / `Trk:ctor: 2` for the FIELDS — the hook reading an already-copied
    value — with no `Trk:op=:` line anywhere. It sat green because Trk's op= copies the same field
    the blit copied, so only the print and the ORDER were missing. The spread is an ordinary
    `= value` now: defaults, hooks, then op= per field. This is the
    MITIGATION until the construction interleave lands (field hooks -> field transfers -> own ctor;
    todo.txt): a clean compile error instead of the old silent wrong-order blit. Canon construct.sl
    neg_field_copy / neg_field_move / neg_field_value_init_op / neg_field_*_oponly / neg_base_copy.
  * AN IMPORTED INCOMPLETE CLASS REFUSES AN INITIALIZER LIST (2026-10-14) WHEN IT HAS NOTHING
    VISIBLE TO PUT ONE IN (narrowed 2026-10-15), at two depths. Both say "has private fields that
    cannot be set using initializer list syntax" with a note at the incomplete declaration —
    never a FIELD COUNT, which the arity check used to give and which reads as a claim about the
    TYPE rather than about this file's view of it.
    THE GATE IS NOW k == 0 (THE ANCHORED PREFIX, below). A class with public fields before the
    `...` lets the site place that prefix, so its list is legal up to the prefix width and the
    ORDINARY arity check caps it — for Hyb, "has 1 field(s) but 2 initializer(s)", which is the
    right story there: the private tail is not a slot a consumer can see, so it is not one it
    may supply. Only a class with nothing visible has no slot to put a value in, and that is
    what this arm now says.
    - THE WHOLE OBJECT (`Rope s("x")`): an arm beside the derived-from-opaque one at
      the head of classifyClassInit. It admits a TUPLE child (the `(args)` and `= (tuple)` forms)
      and ALSO a non-tuple value whose type is known and is NOT this class — a one-slot list
      COLLAPSES to its scalar, so the tuple test alone let `= (10)` through. The same-class
      exclusion is load-bearing: a same-class value is a COPY (`Rope cp2 = cp`), and catching it
      here breaks every TU that copies an opaque class.
    - A FIELD of such a class (`Sack k(1, "x")`): in the field loop, AFTER the value-init op=
      probe above and only when that found nothing, so the "cannot dispatch 'C.op='" story keeps
      precedence where it applies. Only this loop still knows WHICH field and whose, so the message
      names both ("Class field 'r_' of 'Sack' has type 'Rope', whose..."), and the slot then
      DEFAULT-constructs rather than recursing with the value — the recursion would otherwise add
      its own arity miss, two errors for one mistake.
    An EMPTY list is the all-default form (`Rope r()` == `Rope r;`) and stays legal. Canon
    test/import: Rope + Sack negatives in consumer.sl, plus Hyb's over-fill (its in-arity
    spellings are POSITIVES there — `hyb init` / `hyb value`, both 1041).
  * CTOR/DTOR are scope HOOKS, not the constructor — fields are initialized first,
    the ctor runs after, the dtor at scope exit. `_(){}` / `~(){}` parse as
    kFunctionDef with an implicit receiver param `_$recv` (`Name^`); a bare field
    name in the body rewrites to the spec `self.field` = `_$recv^.field` (resolve
    method_fields fallback — locals shadow).
    desugar lifts them to top-level `<Name>__$ctor` / `__$dtor`.
    A CTOR/DTOR IS A METHOD WITH RESTRICTIONS — like an operator. EVERY syntax a method
    admits, a hook admits: a body-inline definition, a bodyless forward DECLARATION, a
    definition in any RE-OPEN, and the EXTERNAL out-of-line form (`C:_()`, `A:B:~()`) in
    any scope the class is declared (see THE EXTERNAL FORM). The restrictions are only:
    no author params, no return type, class-only (a namespace has no lifecycle — the
    qualified spelling is rejected in relocation, not just the bare one in the parser),
    and a ctor is never `virtual`.
    THE CONTRACT IS PER CLASS, NOT PER BODY (see THE LIFECYCLE IS THE UNION OF EVERY
    OPENING, below): hooks are optional but must PAIR, a FORWARD declaration (`_();` — a
    bodyless kFunctionDecl member) must be DEFINED in SOME opening (not necessarily the
    one that declared it), and a DUPLICATE definition is one across ALL openings. All
    three are enforced in registerClassBody, the only place the whole class is visible;
    the parser reads one body at a time and enforces NONE of them (it keeps no hook state
    at all). The kSlid type carries has_ctor/has_dtor (the explicit symbol exists) vs
    needs_ctor/needs_dtor (TRANSITIVE).
  * CALL-IF-NEEDED + ITANIUM RECURSIVE DESCENT (complete-method model): a trivial
    class emits no method and no call. needs_ctor/needs_dtor is transitive over the
    field graph (resolve fixpoint after all classes register — a by-value field whose
    class needs hooks propagates up). Each NON-TRIVIAL class emits a COMPLETE
    `@<Class>__$ctor(self)` / `@<Class>__$dtor(self)` (materialized once per class in
    codegen run()): the ctor constructs each hook-carrying field (base at slot 0 first,
    declaration order) then stamps the vtable then runs the user body; the dtor stamps,
    runs the user body, then tears fields down in REVERSE. The user's `_()` / `~()`
    statements are emitted separately as `@<Class>__$ctor__impl` / `__$dtor__impl` and
    called by the complete method only when has_ctor / has_dtor (a synthesized-only
    class runs just the field hooks + stamp). CONSTRUCTION / DESTRUCTION SITES do
    value-init (the field-value stores) inline, then DISPATCH: emitConstructHooks /
    emitDestructHooks route a class object to its complete method (`call @<Class>__$ctor`)
    and inline aggregate (array / tuple) walks down to a class leaf — a tuple/array has
    no method, so its hook-carrying slots/elements construct in place (an array past 16
    elements in ONE loop, destruction counting down — emitCountedLoop). The dispatch is
    gated on typeNeedsHook (same predicate as the run() synthesis), so a trivial class
    reached at any site emits nothing. The unused-local sweep exempts a hook-bearing
    class (the instance IS the use). [DEFERRED: an array-/tuple-of-hook-class field —
    the fixpoint + walkers descend only DIRECT kSlid fields.]
  * DESTRUCTOR-BALANCE INVARIANT: every instance destroyed once, in reverse
    declaration order, on EVERY exit. A DtorScope chain is threaded through emitStmt
    alongside the LoopCtx: a needs_dtor var registers in the current scope; a block
    emits its scope's dtors at normal fall-through end (skipped when the block ends
    abrupt — endsTerminated, so nothing is emitted after a terminator); a `return`
    unwinds the whole chain (the value is materialized first); `break`/`continue`
    unwind down to the target loop's boundary scope (LoopCtx.scope). [DEFERRED
    tests: the return/break/continue arms + the loop-VARIABLE case.]


CLASS-OPERATOR CHAINS — MINIMUM TEMPORARIES (landed 2026-07-12; classify + desugar)
canon test/class/evaluate.sl (blocks J-P). Plan: plan-evaluate.txt.

  * AN OPERATION ON AN AGGREGATE OF CLASSES IS THE OPERATION BY SLOT (landed 2026-07-13).
    A class operator over a tuple / array of classes needs NO class-specific aggregate code:
    classify's SLOT-WISE EXPLODE (readme.txt) rewrites `(a,b) + (c,d)` into the tuple literal
    `(a+c, b+d)` BEFORE any of the machinery below runs, so each element is an ordinary class
    binary — stamped, chained, lowered, exactly like a scalar one. Aug-assign explodes into
    per-slot STATEMENTS so a class slot reaches its own `op+=`.
    THIS IS WHY IT COULD NOT HAVE LIVED IN CODEGEN: a class operator needs an ADDRESS (its
    `^self` receiver, its sret destination), and codegen's aggregate walkers worked on SSA
    VALUES (extractvalue / insertvalue), where a slot has none. They could only emit numeric
    instructions — so a class-bearing aggregate emitted `add { i32 } %a, %b`, INVALID IR that
    slidsc accepted (widen::commonType succeeds for two identical class types). Both walkers
    are deleted. Canon evaluate.sl block Z; the ORDER (a chain landing in a slot must be
    constructed before it is written into) is block Z7.
  * THE SPLIT: classify RESOLVES a class operator and STAMPS it; DESUGAR LOWERS it. classify
    leaves the kBinaryExpr in place (class_op_chain) carrying five resolved operator entry
    ids — the 2-arg `op<OP>(lhs,rhs)`, the fuse `op<OP>=(rhs)`, the two seeds `op=(lhs)` /
    `op=(rhs)`, and `op<--(Self^)` for the move — plus, as children[2], the result class's
    DEFAULT field-init tuple (an accumulator's construction value, built by the ONE
    construction funnel). WHY desugar owns the lowering: the ELIDE (letting the destination
    BE the accumulator) needs the chain AND its destination together, and only a whole
    statement carries both. classify::stampClassBinary replaced tryLowerClassBinary.
  * THE ARITY-1 UNARY IS A CHAIN NODE TOO (2026-07-13). `-a` PRODUCES a whole class value,
    exactly as a binary does, so it takes the same road: classify::stampClassUnary stamps the
    kUnaryExpr (class_op_chain, children [operand, default field tuple], op_un_eid = the 1-arg
    `op<OP>(Self^)`, op_move_eid = op<--), and desugar's lowering places the accumulator. It
    runs ONE operator — it writes the accumulator's whole value — so there is no seed and
    nothing to fuse it with. Consequences, all of them inherited rather than re-implemented:
    fresh storage IS the accumulator (a decl, a return via NRVO — zero temps); a LIVE target
    takes one temp MOVED in through op<--; a unary at a chain's HEAD collapses into the
    accumulator exactly as a head construction does (`-a + b` = `acc.op-(a); acc.op+=(b)`);
    anywhere else it is an ordinary operand with its own statement-scoped temp. The spine walk
    STOPS at a unary (collectChainSpine): continuing into its operand would put `-(a+b)`'s
    inner chain on the spine and then apply the unary to the accumulator — `acc.op-(acc)`,
    reading the accumulator while writing it, the same self-alias the un-fusable rule refuses.
    Dispatch is on the OPERAND's class ALONE: the old arm let the CONTEXT (the assignment
    target) pick the result class, the same precedence inversion that killed the target-keyed
    binary fuse; a cross-class destination now converts through the binding funnel like any
    other. lowerClassOperatorTemp — the classify-side `_$optmp` + class_conversion lift this
    replaced, and the last elide the chain landing left behind — is DELETED. Canon evaluate.sl
    block U (class Neg).
  * WHERE THE ACCUMULATOR LIVES = the declarator funnel's existing question, "is this RAW
    STORAGE being constructed, or a LIVE object being assigned?" (desugar::expandOpChainStmt):
      - a DECLARATION of the chain's exact class -> the declared local IS the accumulator.
        ZERO temps. No aliasing guard needed: a variable cannot appear in its own initializer
        (`Acc c = c + 1` is already "Use of uninitialized variable"), so a chain can never
        read the storage it builds into. The exact-type check is the only guard.
      - a RETURN of the exact class -> build into a local and return it; analyzeNrvo aliases
        that local to %sret.in, so the CALLER's storage is the accumulator. Zero temps.
      - a LIVE target (assign / store through an lvalue) -> a temp accumulator, MOVED in via
        a CALL to op_move_eid, all inside a BLOCK so the temp dies at the SEMICOLON. A live
        target can NEVER be the accumulator: that means re-running its ctor, and the op= seed
        would land on its OLD value.
      - no destination at all (a call arg, a nested operand) -> a `_$optmp` lifted into the
        statement's `pre` by liftSretCallExprs, statement-scoped by its existing wrap.
      - a COMPOUND-operator rhs (`t += a + b + c`, 2026-10-25) -> NO destination either: the
        target is READ, not replaced, so dispatchAssignInit's exact-class-chain bail is
        TRANSFER-ONLY (op= / op<--) and the chain stays the ARGUMENT of `t.op+=(...)` — one
        `_$optmp`, one operator call. No associativity assumed (`t -= a + b` = t - (a+b)); a
        target inside the chain reads its old value. Canon evaluate.sl block CA. [OPEN:
        fusing into the target — todo.txt COMPOUND-ASSIGN CHAIN FUSING.]
  * THE LADDER (desugar::lowerOpChain, walking the left spine innermost-first):
      1. a fresh `Class` / `Class()` / `Class(args)` at the HEAD COLLAPSES INTO the
         accumulator — constructed with those args, never materialized as an operand.
         THE COLLAPSE IS AN OPTIMIZATION, SO IT CAN BE DECLINED. It saves one temp, but an
         accumulator can only be ADVANCED by an operator that MUTATES it with one argument
         (rules 2/3), and a class may have only the 2-arg `op<OP>`. Classify then DECLINES the
         collapse (stampClassBinary: `if (!viable && bin_id >= 0)`) and the construction becomes
         an ORDINARY rvalue operand of rule 4 — one temp, dead at the semicolon, exactly what
         the same construction on the RIGHT has always cost. It used to give up instead and
         report the operator UNDEFINED, though it is defined and the identical rvalue dispatched
         fine as a CALL head (`mk() + a`) or as the right operand (`a + C(7)`).
         THE ROLE IS DECIDED IN CLASSIFY AND STAMPED ON THE NODE (`op_collapse_head`); desugar
         OBEYS it. It used to RE-DERIVE the role here (lhs.is_construction), which is precisely
         why classify could not decline: the two ends would have disagreed, and desugar would
         have collapsed anyway and reached for an op_aug_eid of -1.
      2. first operand on a DEFAULT accumulator: prefer `op=` (cheaper on an empty object),
         fall back to `op<OP>=`. (A default head always HAS an `op=` — the synthesized copy —
         so it always collapses; rule 1's decline only ever fires on a head built WITH args.)
      3. on an accumulator built WITH ARGS: `op<OP>=` ONLY — an op= would discard them.
      4. a real operand PAIR at the head: the 2-arg `op<OP>(x,y)` in one call, else DECOMPOSE
         to `acc.op=(x); acc.op<OP>=(y)`.
      5. every later operand FUSES: `acc.op<OP>=(operand)` — with ITS OWN operator, so a
         mixed chain (`a + b - c`) really subtracts.
      6. a continuation with NO `op<OP>=` cannot fuse (`acc.op+(acc,c)` reads the accumulator
         while writing it), so it starts a FRESH BUFFER: one extra object per un-fusable step,
         and the accumulator the destination becomes is the LAST one. [DEFERRED: ping-pong —
         two alternating buffers would need none of them.]
    RECORDED CONSEQUENCE: the seed does not consult the head operator symbol, so
    `Vec v = Vec - a - b` is `v.op=(a); v -= b` = `a - b`. Accepted (canon 6).
  * OPERAND COERCION (v1 Phase-2), ONE level. An operand accepted by NO candidate directly,
    but op='able into the class (`op=(int64)` takes an int, a narrower int WIDENS in), is
    coerced BEFORE the viability verdict: coerceOperandToClass wraps it in a `(Class = rhs)`
    class-conversion — the SAME node lowerClassConversion lowers (default-construct a temp,
    run its op=, yield it) — re-infers it to a Class VALUE, and the caller RE-PROBES. In the
    chain that means `op<OP>` / `op<OP>=`. The coerced value IS a Class, so it never
    re-coerces: exactly one level. Fires only when the direct probes fail, in the continuation
    and real-operand roles — a collapsed head keeps its own op= seed. The coerced value is then
    an ORDINARY rvalue operand of the ladder above: one countable temp, dead at the semicolon,
    ON TOP of the accumulator rules (canon evaluate.sl block CO). Mirrors `String + "x=" + x`
    (test/progress/string.slh): the int operand no String operator wanted becomes a String.
    THE RULE IS ABOUT A PARAMETER WANTING A CLASS, not about the chain — the same one level
    reaches compound assign, comparison, op[], methods, and free functions, each retrying its
    own probe after the shared wrap. See plan.txt "ONE-LEVEL OPERAND COERCION" for the full
    site list and why it is a retry rather than a rung in argConvertCost.
    Canon operator.sl class Coerce.
  * EVERY operator a chain runs — seed, fuse, 2-arg head, AND the move — is emitted through
    ONE helper (desugar::makeOpCall, from the entry id classify resolved), so none of them
    can reach codegen as a bare transfer node. That matters: a transfer synthesized in DESUGAR
    never passes through classify's operator dispatch, so naming the operator is the only way
    to guarantee it runs (see THE TRANSFER INVARIANT above — a bare move node relied on a
    codegen gate that blitted for a hook-less class).
  * A DERIVED VALUE BINDS TO A BASE REFERENCE PARAM (fixed 2026-07-12; argConvertCost's
    auto-ref arm + the shared checkArgAssign + emitCall's class-by-address test). An INHERITED
    operator's params are typed as the BASE, so a derived operand had to bind a `Derived` value
    to a `BaseOp^` param. That is an UPCAST — the base IS the derived's slot-0 sub-object, so
    the address is identical and NOTHING is sliced — but the auto-ref (value -> reference)
    convenience only accepted an exact class or a per-leaf widen, and returned -1 otherwise.
    So EVERY user-written base operator was DEAD from a derived operand: `Derived + Derived`
    reported "Operator '+' is not defined on class 'Derived'", and `Derived += Derived` fell
    through the aug-assign hole (below) into INVALID IR. Now the auto-ref arm grants rung 2 —
    the same single implicit cast the POINTER arm already gave an explicit `^derived` ->
    `Base^` (ptrBaseUpcastOk). A genuine VALUE assignment (`Base b = d;`) WOULD slice and is
    still rejected by checkSlidAssign; only the by-address arg path is affected. Pinned by
    evaluate.sl Q1.
  * A COMPOUND OPERATOR WITH NO MATCH IS REJECTED (fixed 2026-07-12). `a += b` on a class with
    no `op+=` used to fall through the aug-assign arm into the NUMERIC path — where commonType
    SUCCEEDS for two identical class types — and emit a struct `add`: INVALID IR. The
    kBinaryExpr arm has had the no-viable-operator guard since the class-binary work; the
    kAugAssignStmt arm never got it. Now: "Operator '+=' is not defined on class 'X'." Pinned
    by evaluate.sl's neg_aug_no_op.
  * A UNARY WITH NO MATCH IS REJECTED (fixed 2026-11-14). A unary `+ - ~` on a class with
    NEITHER unary shape (the arity-0 built-in return, the arity-1 produce-self) fell through
    the kUnaryExpr arm's built-in `+ - ~` branch, typed as the class, and codegen emitted
    `sub { i32, i32 } 0, %t`: INVALID IR. That branch now rejects a class operand: "Operator
    '-' is not defined on class 'C'." (`!`, `++`, `--` already rejected a class, worded "on
    type".) Pinned by operator.sl NoUnary / NoUnaryP / NoUnaryT.
  * THE NO-OPERATOR MESSAGE NAMES THE OPERAND WHEN IT IS THE REASON (2026-10-24). All four
    rejects (the aggregate-RHS head, the binary catch-all, the aug-assign, the unary) build
    the text in one helper, noClassOperatorMsg. The unary passes no operator names, so it
    never appends " for type". When the class DECLARES an operator dispatch could have
    used — binary: any `op<OP>` or `op<OP>=`, any arity; aug-assign: `op<OP>=` — the operand
    is why nothing applied, so it appends " for type 'R'" (aliases peeled): "Operator '+' is
    not defined on class 'String' for type 'Class'." A class with no such operator keeps the
    bare message. The aug-assign arm captures the rhs type BEFORE the coercion retry can
    wrap it. A class RHS under a non-class LHS still names the RHS class, unchanged.
  * COUNTING LIVES IN evaluate.sl, NOT operator.sl. operator.sl's OpDefs/Sum have no
    ctor/dtor, so a fuse and a no-fuse print identically there — which is exactly how the old
    target-keyed chain fuse survived for months with green goldens. evaluate.sl's Acc / Str /
    Buf / Triv / Sw / Neg PRINT their ctor/dtor (or their operators), and the golden IS the
    assertion. The blocks:
      J  the baseline — 12 objects -> 7.
      K  the only-op+= ladder (canon 51-56; class Str, no 2-arg op+).
      L  the TRIVIAL bucket — a hook-less class whose operators print (the transfer gates).
      M  the destinations + shapes: a call arg; a store through a deref / a class field / an
         array element; mixed operators (`a + b - c` really subtracts); a construction as a
         NON-head operand; a parenthesized sub-chain; a chain in a loop body.
      N  the UN-FUSABLE chain (class Buf: a 2-arg op+, no op+=) — the buffers AND their
         statement lifetime.
      O  hook-less transfers through all three gates: swap, tuple copy, tuple move, array copy.
      P  DESTRUCTURE — values right, shape NOT minimal (a `_$dsrc` spill; see todo).
      Q  where the operator COMES FROM: INHERITED, VIRTUAL (dispatched through the vtable),
         used inside a METHOD body, used inside a CTOR and a DTOR body.
      R  the other operator KINDS + the last destinations: a SHIFT chain (fuses via op<<=), a
         LOGICAL binary, a GLOBAL target, a CROSS-CLASS destination (the funnel converts), and
         chains in a switch-case and a do-while body.
      S  the last positions: for-long and for-ranged bodies; a HEAP target (`p^ = a + b`) and a
         heap-deref OPERAND; destructure into DECLARING (fresh) class slots.
      T  the BLAST RADIUS of "a derived value binds to a base reference" — an EXACT derived
         param must still beat the rung-2 upcast (T1), a base-only overload IS reachable from a
         bare derived value (T2), DYNAMIC DISPATCH survives the upcast (T3), and a hook-less
         class with a POINTER field moves through its operator and leaves a husk (T4). T1 and
         T3 are the ones that would fail SILENTLY — the wrong overload, or a static call where
         a virtual one was meant — so nothing else in the suite would notice them.
      U  the ARITY-1 UNARY (class Neg), now on the binary's road: a fresh decl and an NRVO'd
         return cost ZERO temps (U1/U6), a live target one temp moved in through op<-- (U2), a
         unary at a chain HEAD collapses into the accumulator (U3), and elsewhere it is an
         ordinary operand with its own statement-scoped temp (U4 in a chain, U5 as a call arg,
         U7 over a sub-chain).
    NEGATIVE: neg_aug_no_op — `+=` on a class with no op+= (the aug-assign guard).


FOR-CLASS — ITERATING A CLASS BY ITS PROTOCOL (landed; resolve understandForClass)

  * A class is iterable in `for (var : container)` if it defines ONE of two protocols
    (found by NAME across the class + its bases, classAndBaseFrames): size/op[] —
    `size()` arity 0, `op[](i)` arity 1 RETURNING A REFERENCE to the element — or
    begin/end/next — arity 0/0/1, all returning (and next taking) the SAME type. A
    malformed set is not an error on its own; it just can't form the protocol, and a
    malformed set is IGNORED when the other protocol is usable.
  * SELECTION (option D): both protocols defined → the loop-var SHAPE picks — a VALUE
    loop var selects size/op[], a REFERENCE selects begin/end/next. An INFERRED head
    defaults BY VALUE (the contained primitive, size/op[]); the infer-as-reference
    head `for (ref^ : c)` (Node.infer_ref) selects the reference interpretation —
    begin/end/next when both are defined, the by-ref shape of whichever protocol
    exists otherwise. (The old "both sets need an explicit type" rejection is
    REPEALED: the author spells `ref^` to get a reference, so bare = by value.) A
    CLASS element has ONE legal shape — reference — so it is inferred either way.
    Exactly one defined → it is used. Neither → "not iterable". A typeless loop var is
    inferred: a SCALAR element binds by value (or by `ref^`), a class element by
    reference. `ref^` over a VALUE-returning begin/end/next rejects exactly like an
    explicit `int^` ("return a value; ... cannot be a reference").
  * SCALAR (2026-10-26, canon "trivially copied — bool, char, ints, floats, and
    pointers"): isScalar = kPrimitive (an enum strips to one) | kPointer | kIterator.
    An EXPLICIT loop var is a reference iff its `^`-depth EXCEEDS the element's
    (refDepth / declByRef), not iff its spelling ends in `^` — over a `Pair^` element
    `Pair^ v` is by value and `Pair^^ v` by reference (the old spelling test made the
    by-value head of a pointer element impossible: guthrie's Vector<ElectoralMethod^>).
    With both protocols the depth is judged against the size/op[] element.
  * THE LOOP VARIABLE IS A SCALAR OR A REFERENCE — never a class by value (that
    would be a whole-class copy per iteration). Enforced three ways: an explicit
    non-reference loop var over a class element rejects ("must be a reference
    ('T^')") on BOTH protocol sides; a typeless head naming an EXISTING class
    variable (local, global or field) rejects up front ("is a class variable"), as
    does a tuple or array; inference never produces the class-by-value shape.
  * REUSE: a typeless head naming a local, global or field declares nothing — the
    synthesized writes, which are plain assignments by NAME, land in it. Its type steers
    protocol and shape as an explicit type does. A local whose type is still being
    inferred has none yet and takes the inferred head's defaults; Node.for_reuse_id
    carries it to classify, which applies the scalar rule there. When the variable IS
    the iterator it ends equal to end(), else on the last element.
  * a VALUE-returning begin/end/next hands the loop variable back to next(), so one WIDER
    than the iterator is rejected at the head ("cannot be wider").
  * LOWERED AT RESOLVE, not retagged for desugar (the array/tuple model). The lowering
    emits METHOD CALLS (begin/size/next/op[]), and a call minted in desugar is never
    classified — so understandForClass rebuilds the node as a kForLongStmt and
    re-resolves it, letting classify's ordinary pass infer the calls. Same reason
    enum-for lowers at resolve. Nothing downstream needs for-class code.
  * FIVE DESUGAR SHAPES: begin/end/next returning a VALUE [loop var IS the iterator,
    `var = c.begin()`, advance `var = c.next(var)`]; returning a REFERENCE by-value
    [hidden `_$fc_ref` iterator + `var = _$fc_ref^`] or by-ref [loop var IS the ref];
    size/op[] by-value [`var = c.op[](i)^`] or by-ref [`ref = c.op[](i)`, the op[]
    reference bound directly — NOT `^c[i]`, which codegen's addr-of rejects]. op[] is
    called as a method node, since `.op[](i)` is not surface syntax and `c[i]` sugar
    always derefs.
  * CONTAINER LIFETIME: a re-readable lvalue (a var, `ptr^`, an index, a FIELD
    CHAIN rooted in one — the shared parse::iterableIsLvalue test) is cloned per
    method call; an RVALUE (`C(..)`, `fn()`) is SPILLED to a class temp that WRAPS the
    loop in a block scope — a for-long varlist local is NOT destructed at loop scope,
    a block local IS — so the temp is built once and destructed at loop exit. Synth
    locals are token-suffixed so NESTED for-class loops never collide. Loop-var
    widening/truncation, the unused-loop-var sweep, and break/continue all fall out of
    the kForLongStmt. Canon test/flow/forclass.sl.
  * CONTAINER SOURCES: any storage or rvalue whose class type resolve can see — a
    local/global (ns-qualified too), a bare FIELD (lowered to `_$recv^.field` at
    the for-head, then handled as a member expression), `self.f` / `obj.f` / a
    nested member chain (peekIterableType reads the field's type off the class
    layout), a typed tuple slot, a deref, a construction, a call. A field-chain
    container iterates IN PLACE — protocol methods hit the real object, so by-ref
    element writes land in it. LIMIT: a container whose class type is only
    INFERRED at classify (`b = C(); for (x : b)`) rejects — for-class lowers at
    resolve; the diagnostic says the type is inferred, not that it isn't a class.


CLASSES: NEW / DELETE / SIZEOF + .~() (landed this phase; spans every stage)

  * SIZEOF(Class) — LLVM owns the struct layout, so a class's size is NOT a
    compile-time constant of THIS stage; it is a VALUE, never a call (2026-07-29;
    the per-class `__$sizeof()` FUNCTION is gone). resolve recognizes a bare class
    name as a TYPE operand (its kClass entry redirects to the registered kSlid);
    classify rewrites `sizeof(Class)` to the `<sym>__$sizeof` CALL SHAPE with the
    class handle riding in param_types[0] (a runtime intptr, NOT foldable — can't
    init a const); codegen intercepts that shape (emitExpr kCallExpr head) and
    emits the size via emitSizeValue:
      - LOCAL layout: the inline constant `ptrtoint (getelementptr (<struct>,
        null, i32 1))` — llc folds it, same value the old helper returned;
      - OPAQUE: a load of the completer's exported `@C__$sizeof` word (see OPAQUE
        CLASSES);
      - COMPUTED layout: the convention expression (see COMPUTED LAYOUT).
    The class kSlid types are threaded parse->ast via `ast::Tree.classes`
    (desugar populates it).
  * EMPTY CLASS MINIMUM SIZE — an instantiable class with NO fields lowers to the
    1-byte struct `{ i8 }`, not `{  }` (0 bytes), so distinct instances occupy
    distinct storage (C++'s empty-class rule; `^a == ^b` is observable). The single
    fix is in llvmForRef (the zero-slot kSlid arm); it propagates everywhere layout
    is read: `alloca { i8 }`, array element stride 1 (`[2 x { i8 }]`, so
    `^c[0] != ^c[1]`), tuple slots at offsets 0 and 1 (`{ { i8 }, { i8 } }`), and
    `__$sizeof` -> 1 (the GEP-null over the padded struct). The padding byte is never
    named (the class has no fields), so field-init / `.field` are unaffected. Only a
    class is padded — an empty tuple is not. Without it a 0-byte empty class makes
    array/`new[]` elements and tuple slots ALIAS (stride 0 / both at offset 0); a
    plain pair of stack locals only differed by incidental frame layout. Canon
    test/class/empty.sl.
  * NEW T / NEW T(args) — a class is sized by emitSizeValue (the same value
    sizeof yields; not the typeByteSize literal). `new T(args)`: grammar parses
    the trailing `(args)` onto
    kNewExpr children[2] (distinct from the leading `new(addr)` placement and `[n]`);
    classify routes it through constructClass (the same field-init tuple as a class
    var-decl); codegen mallocs, then constructs THROUGH THE DECLARATOR FUNNEL —
    emitConstructAt(register_dtor=false, scope=nullptr) fills at the pointer and
    dispatches the class's complete ctor `@<Name>__$ctor` (an absent init default-
    constructs; delete owns the dtor). PLACEMENT `new(addr) T(args)` reuses the same
    construct at the buffer address (no malloc).
  * NEW T[n] / NEW T[k](init) (the new[] COOKIE) — a class array WITHOUT an initializer
    uniformly default-inits each element (broadcast the default value into the slot,
    finalize per element via emitConstructed); a HOOK class additionally prepends an
    8-byte count COOKIE (the returned pointer is malloc+8) so delete can loop the dtor.
    The cookie gates on `typeNeedsHook || sizeIsDynamic` — the SAME gate kDeleteStmt
    reads, so an opaque-bearing element (routed @C__$dtor per element, hooks or not) is
    cookie'd too; the broadcast does not gate (a trivial class still has field defaults).
    A RUNTIME-SIZED element (imported opaque / computed layout — landed 2026-09-16, the
    old "heap-array machinery needs a static element type" ban): the malloc is n x the
    CONVENTION stride (emitSizeValue round16 — what emitElemAddr steps by), each slot is
    addressed through emitElemAddr and built through emitConstructAt like the stack
    `C a[n]` local (visible-field fill, then the routed @C__$ctor; the placeholder LLVM
    type has no whole value to broadcast), and delete's reverse loop steps through
    emitElemAddr at the same stride. Canon test/import consumer (heap Rope / Flat /
    Sack / Tagged). WITH a size-matched initializer `new T[k](a, b, ...)` (k a LITERAL),
    classify types children[2] as the `T[k]` array (classifyArrayFromTuple — the same
    shape check + per-element construction as the stack `T arr[k](...)` form) and codegen
    builds the WHOLE array in ONE emitConstructAt: the array<->tuple bridge distributes it
    element-by-element and emitConstructHooks runs each element's ctor. No new init
    semantics — matched-size is required (a runtime count or a mismatched shape rejects).
    A primitive array stays a plain malloc (a size-matched initializer fills the slots via
    the same whole-array emitConstructAt).
  * DELETE — operand is ANY pointer expression. For an LVALUE (variable / field /
    array element / tuple slot / deref) codegen takes its address ONCE (emitLvalueAddr
    — so `delete arr[bump()]` runs the index once), frees, and stores null BACK
    through that address; an RVALUE (a call return / op result) is freed with no
    null-back (a temporary has no storage). The free itself, for a pointee that needs
    destruction (typeNeedsHook || sizeIsDynamic || virtual): THE POINTER DECIDES, NOT
    ITS SPELLING (2026-12-15). Null-guarded, then bit 3 of the address (the count rule,
    plan-memory.txt: alloc's blocks are 16-aligned and new[]'s count is 8 bytes): SET —
    an array, read the count at ptr-8, run the dtor on each element in REVERSE, free
    ptr-8; CLEAR — one object, its dtor (vtable slot 0 for a virtual class), free ptr.
    `T^` and `T[]` emit the same code, so `new T[n]` deleted through a `T^` and `new T`
    through a `T[]` both destroy and free correctly. Any other low bits are not a
    pointer new returned: slids:memory:free aborts on a non-16-aligned pointer (after
    any dtors ran — the check lives in the allocator only). The stride is still the
    static pointee's. A pointee that needs no destruction is a plain free (no count was
    ever written). This makes a class's dtor able to `delete` a field it owns (RAII).
  * EXPLICIT DESTRUCTOR `lvalue.~()` — a kDtorCallStmt (grammar: `.` then `~` in the
    name-led lvalue chain — a destructor call, not a field). codegen runs
    emitDestructHooks on the receiver's address with NO free / no null (placement
    cleanup; the buffer is reclaimed separately). classify requires the POINTER
    form (`ptr^.~()` — a named object is scope-managed; an explicit `.~()` on it
    would double-destruct) and a CLASS or SCALAR receiver: a SCALAR (primitive,
    or pointer / iterator since 2026-10-26) pointee's `.~()` is a NO-OP
    (neutralized to an empty block) — the PSEUDO-DESTRUCTOR rule (v1's too): a
    generic destroy path spells `ptr^.~()` for EVERY element type, so the
    primitive and pointer flavors of a container template (Vector<T^>) must
    compile and do nothing. Accepted footgun: `pp^.~()` meant as `pp^^.~()` is
    silent. Anything else (a tuple pointee) rejects, the
    alias operand spelled 'label' ('target') (quoteType).
  * FIELD ACCESS through deref / iterator — `.field` lowers to a slot kIndexExpr;
    emitElementAddr's per-segment walk roots on a variable's alloca OR a deref `ptr^`
    (the pointer value), and an ITERATOR step loads the sequence pointer + GEPs by
    element. So `ptr^.field`, `iter[i].field`, and `arr[i].field` compose for any
    field/shape, READ or WRITE. The name-led lvalue chain also parses `.field` as a
    store target (field WRITES, previously only ctor-body `self.field`).


CLASSES: AS A NAMESPACE + LOCAL (defined in a function body) (landed; spans stages)

  * A CLASS IS ALSO A NAMESPACE. Every class gets a `kClass` ENTRY (a new
    EntryKind) carrying an ns_frame_id (its member set) AND its kSlid as
    slids_type (so the name is a type too). Its body holds member DEFINITIONS —
    aliases, consts, enums, methods, nested classes, AND nested namespaces (a free
    function in a class body becomes a method; only a bare runtime statement is
    rejected). The class is itself a member of its enclosing scope — see NAMESPACE
    ↔ CLASS below. Qualify members by the class name:
    `Space:Float` (a member type-alias), `Space:kPi` (a member const),
    `Space:Count:kOne` (an enum member — the enum keeps its name in the path). A
    type-alias to a class sees through to both facets (`alias Time = Space;` then
    `Time:Count` (type) and `Time:Count:kZero` (value) both resolve). `alias
    Space;` (bare namespace import) is REJECTED — a class is a type, not an
    importable namespace. resolveNamespaceSegments accepts a class frame and
    follows an alias to it — including an alias to a template INSTANCE
    (`alias BlocMap = Map<K, V>; BlocMap:MapIter`), which resolves the alias's
    type as a type use (minting the flavor) and continues in its frame; resolveQualifiedType accepts a member alias as a type
    leaf; a member type names itself qualified for ##type (memberQualifiedName).
  * LOCAL CLASSES — a class may be defined in ANY function body, and in any nested
    block within one (if / else / loop / switch case). resolveStmtList runs a
    local-class pre-pass over EACH scope's statements before resolving them — and
    before the const pre-pass, so a `const LocalClass c` decl's type resolves
    (resolveFunctionBody and resolveStmtList both register classes first) — so a
    use may precede the definition in that scope, and the class registers in that
    block's frame (drops at scope exit). Shadowing falls out of innermost-first
    lexical lookup — a local class shadows any same-named class in an enclosing
    scope, local or file-scope; the shadowed one is unreachable (`::` is global;
    see todo.txt). resolveTypeRef redirects every class-name reference to the one
    registered kSlid HANDLE. A local class is a FULL class: members, a hook-class
    field (whose ctor/dtor run — see below), sizeof, new/delete; its ctor/dtor
    lift to module-level functions like a file-scope class's.
    The same pre-pass registers the scope's TYPE ALIASES first (entry + target
    spelling, resolved at use — the class-body NAME phase's rule), so a local
    class field may name a local alias and the alias may name a local class
    (`alias Ms = Vector<M>; Bloc(Ms ms_)`), in either source order, and a body
    alias is visible to its whole scope like a local class. Excluded (statement
    order): bare `alias Ns;`, type sets, function aliases, qualified aliases
    (relocated), and a const-expression dim target (`int[N]` folds at its
    statement — a field naming it is Unknown). The kAliasDecl statement skips an
    alias already registered and still validates its target.
  * HOISTED CLASSES — a class defined in another class's BODY is a namespace-MEMBER
    of the host (like its alias/const/enum members), reached as `Outer:Inner` (and
    `Outer:Inner:Innerger`, any depth). registerScopeNames recurses into the host's
    frame (registerClassName name-only with member_of = the host frame; def_id = host
    frame, so `Outer:Inner` is a distinct identity); resolveQualifiedType accepts a kClass
    leaf and returns the HANDLE via an out-param (NEVER a spelling round-trip — a
    class's def_id can't survive one). A hoisted class is NOT bound to a host
    object: it sees the host's namespace members (`Inner`'s body reads `Outerger`
    bare, `Outer:Outerger` qualified) but NOT the host's fields (a bare host field
    is Unresolved). classify recurses into hoisted ctor/dtor (classifyScope).
  * SCOPE-AWARE MEMBER RESOLUTION (name-then-resolve, frames open) — NOT a leniency.
    A type name resolves via resolveName (open-ns chain + lexical-with-owner<0), not
    a frame-blind any-live-entry lookup. For that to be correct, member TYPES must
    resolve with the enclosing frame OPEN: the NAME (registerScopeNames), TYPES
    (resolveScopeTypes — incl. field types via registerClassBody), and BODY
    (resolveScopeBodies) phases all RECURSE through the scope tree, so the enclosing
    frame chain is naturally on the stack at every member-type / body resolution (names
    were registered first — all names before any type — so forward refs resolve).
    Result: a member type resolves
    bare only where its frame is open (inside the host); a bare member type at file
    scope FAILS — "'Inner' needs a namespace qualifier" when it IS a member-type
    elsewhere (namespaceMemberTypeExists — class/alias/enum, NOT a const/function),
    else "Unknown type". (resolveName is the sole resolution path — the legacy
    frame-blind any-live-entry lookup has been removed.)
  * IDENTITY BY def_id, NOT A MANGLED NAME. Two same-named local classes (or a
    local shadowing a file-scope one) must be distinct types. The kSlid carries a
    `def_id` (its defining FRAME id; -1 for file-scope) included in structKey
    (`"S"+name` for file-scope, `"S"+name+"#"+def_id` for a local), so they intern
    to distinct handles while the NAME stays bare everywhere a human or a map sees
    it (diagnostics, ##type, spell()). tree.classes is keyed by the kSlid HANDLE
    (not a name string). The ONE place a class name is disambiguated is
    `widen::classSymbol(handle)` — bare name for file-scope (IR unchanged), `name
    + ".<frame>"` for a local — minted at desugar (ctor/dtor defs) and codegen
    (calls / sizeof) so def and use agree, and living only in emitted LLVM. (This
    is the "defer name mangling to codegen" rule: scope is disambiguated by the
    entry-id/frame stack, never by a stored canonical name — v1's fatal trap.)
    A MEMBER class registered at FILE scope (in a namespace / class chain that
    reaches file scope — `slids:String`, a hoisted `Outer:Inner`) has a frame id
    that differs per TU (it follows import order), so its symbol is its SCOPE
    PATH instead: Type::symbol_path (`slids.String`), set by registerClassName
    via memberSymbolPath and preferred by classSymbol. def_id (identity) is
    unchanged. A namespace opened in a function body, or a local host class,
    keeps the TU-local `.<frame>`. A CROSS-TU template flavor follows the same rule
    (2026-11-24): symbol_path = its template's scope path + the canonical spelling
    (`slids.Vector<int>`), set in instantiateClassTemplate once the flavor registers,
    and def_id = the template's owner frame — before, a flavor was keyed and named by
    its spelling alone, so same-named templates in two namespaces shared ONE handle.
  * TWO-PHASE REGISTRATION (so a field may FORWARD-reference a sibling class).
    registerClassName (Phase 1) makes every class name a known type — a kClass
    entry + a SLOTLESS interned handle + a placeholder ClassInfo — then
    registerClassBody (Phase 2) resolves field types (forward refs now validate)
    and attaches the slots. The kSlid handle is stable slotless->slotful (structKey
    excludes slots), so a field that referenced the forward class shares the very
    handle that later gains its layout. File scope: Pass 1a-class is a names loop
    then a bodies loop. Local scope: registerLocalClasses does both phases per
    sibling set (idempotent across the top-of-body / resolveStmtList pre-passes).
  * BY-VALUE CYCLE CHECK (checkClassByValueAcyclic). A class whose by-value field
    graph cycles back to itself has INFINITE size — classify's recursive
    construction and codegen's struct lowering would recurse forever (a SIGSEGV).
    After Phase 2, a DFS over by-value field deps (kSlid, or an array / tuple of
    one; a `^` / `[]` breaks the cycle) rejects `Foo(Foo f_)`, mutual `A(B)`/`B(A)`,
    array/3-hop cycles. (The two-phase made these reachable; before, the forward
    name was simply Unknown.)
  * TRANSITIVE LIFECYCLE FOR A LOCAL CLASS. The file-scope needs-fixpoint runs
    before any body resolves, so a local class isn't swept by it. registerLocalClasses
    runs the same fixpoint over its sibling set after Phase 2, so a local
    `Outer(Inner i_)` (forward or not) runs Inner's ctor/dtor.
  * CLASS-VALUE ASSIGNABILITY (checkSlidAssign). A class value is assignable only
    to the SAME class. classify's checkSlidAssign is the terminal reject the
    assign/decl/call/return dispatch otherwise lacked: a class meeting a primitive
    or a different class -> "Cannot implicitly convert ...". Runs at var-decl,
    assignment, call ARGUMENT (both the single-candidate and multi-overload paths),
    and RETURN. (Same-class is a fine copy; pointer cases are checkPtrAssign's;
    two non-classes flex per codegen's numeric rules.)
  * METHODS — a named function in a class body is a method: a ctor/dtor with a user
    name. Grammar parses it like any function and injects an implicit RECEIVER param
    `_$recv` (Class^, the object's address) at params[0] — the node built by the
    shared factory `parse::makeReceiverParam`, the ONE construction of the receiver
    param, reused by the ctor/dtor form (grammar) and the out-of-line `Class:method`
    relocation (resolve). (The spec `self` is the
    OBJECT — `_$recv^`; the internal param is the pointer, named distinctly so it
    never collides with the `self` keyword.) The body is a FULL function body (local
    consts/classes, unused-local sweep, nested functions, return checks), with bare
    field names rewritten to the spec `self.field` for READS and WRITES (buildSelfField
    — one place mints `_$recv^.field`, shared by the kIdentExpr read path and the
    assignment-LHS write path; a bare `x_ = v` becomes a field store, not a phantom
    local). resolve/classify reach a method through the SAME ctor/dtor sites (the
    forEachHoistedClass walker, now filtered on kFunctionDef). The method entry's
    param_types hold the FULL list (`_$recv` at [0], aligned with the node's params so
    the resolved-type write-back stays index-correct); it lifts to
    `<Class>__method(_$recv, ...)`. A call `obj.method(args)` parses to kMethodCallStmt
    (children[0] = receiver); classify resolves the method via the receiver's class
    frame (classEntryForType + findMemberDeclared — the shared member lookup),
    type-checks args against param_types[1..], and threads the method entry id;
    desugar lowers it to a normal call of the lifted symbol minted from the method's
    OWN DEFINING class (not the receiver's, so an inherited call will name the base),
    with the receiver's address prepended as `_$recv` (for `ptr^.m()` the receiver IS
    the pointer — an addr-of of a deref is not a codegen lvalue). A bare call resolving
    to a method errors ("Method 'm' must be called on an object.") — call it on the
    receiver or via `self`. LANDED since: the EXPRESSION form (`x = obj.m()`, lowered
    to a value kCallExpr); SIBLING calls via `self` (`self.m()`); and a method signature
    naming its OWN class (`Self^ m(Self^)` — the placeholder ClassInfo is emplaced
    before member registration so the type is known). A PAREN-LESS callable used as a
    VALUE is an ERROR, never a fabricated call — a function/method is only ever called
    with `()`. classify rejects a bare method name `obj.m` (kFieldExpr with no args,
    searching the receiver's class + base frames) and a bare FUNCTION name `x = fn`
    (kIdentExpr resolving to a kFunction) alike, with `Function call is missing
    parameter list '()'.`. (Before: `obj.m` was silently rewritten to a call and
    `x = fn` crashed codegen — the kIdentExpr-not-in-SymTab assert.) A paren-less FUNCTION
    name as a STATEMENT gets the SAME message (`fn;` -> `Function call is missing parameter
    list '()'.`, in resolveCallTarget); `cls.method;` is `Expected '='` at grammar. (A bare
    VALUE name as a statement is NOT an error — it is a discarded read; see BARE CLASS NAME
    above.) Canon test/class/method.sl + test/function/call.sl. The `self` KEYWORD is an
    address-aliased LOCAL of the class type whose storage IS `_$recv`'s target:
    `self`, `self.field`, `self.m()`, and `^self` (= `_$recv`, its own address) all
    flow through ordinary local machinery — resolve registers it in
    resolveFunctionBody (like a param, not in body_locals); codegen binds its SymTab
    address to `_$recv^` once at the prologue (self_entry_id on the fn node). Bare
    `x_ += 1` field compound-writes resolve to the field too (the kAugAssignStmt
    rewrite). A CONSTRUCTION receiver / nested arg in a method call (`Class(2).m()`)
    is lifted to a `_$cret` temp; WHERE its dtor fires depends on position. A
    discarded kCallStmt/kExprStmt block-wraps the temp with the statement (SEMICOLON).
    A nested arg / receiver temp in a var-decl / assign / return rhs is folded into a
    kSeqExpr wrapping the rhs, so it too dies at the STATEMENT (liftSretCallList,
    2026-07-11) — for EVERY rhs value form since 2026-07-13. It used to be SCALAR-only:
    a CLASS-valued rhs is built IN PLACE by the statement's sret fast paths, and those
    matched on the RAW call node, so a seq around it would hide the call and force an extra
    copy — the wrap was declined and the arg temp fell back to ENCLOSING-scope lifetime.
    Codegen now OPENS the seq at those three statements (openRhsSeq / closeRhsSeq): it
    constructs the temps, hands the sret path the seq's VALUE child, then destroys them —
    so construction in place and statement-scoped temps hold AT ONCE. Pinned by evaluate.sl
    case 7; block P (destructure) got it for free, its `_$dsrc` spill being a class-bearing
    tuple that had leaked its chain accumulators for exactly the same reason. A
    CONDITION (if/while/for/switch) lifts into the condition's PPID seq (kSeqExpr),
    constructed at phrase entry and DESTROYED after the value — so a loop receiver is
    rebuilt+destroyed each iteration and an if-temp dies before the body. ONE shared
    emitSeqEffects emits a seq's effect children whether the seq sits in an EXPRESSION or
    at a statement rhs, so a temp gets the same lifetime either way; desugar's
    lowerPhraseSlot lifts constructions for conditions (lift_constructions). A `&&`/`||` short-circuit RHS lifts into its OWN sub-seq
    (lowerPhraseSlot recurses per short-circuit operand), so a skipped branch runs no
    ctor/dtor; the unconditional LHS lifts into the condition pre. Still
    todo.txt: a construction in a store-target / move operand (rejected). Detail:
    [[project_self_and_method_calls]].
  * BARE-FIELD REWRITE reaches MORE expression contexts. Besides reads / `=` writes /
    compound writes, the `bare field -> self.field` rewrite now fires for a `##type`
    OPERAND (`##type(field)` -> the field's type), an ADDRESS-OF operand (`^field`
    -> `^self.field`, using the `self` keyword so the addr-of walk descends to a
    resolvable base), and a MOVE / SWAP target (`field <-- e` / `field <--> e` —
    resolveMoveSwapLvalue lowers a bare-field target via lowerFieldRef and routes it
    through resolveStoreTarget BEFORE its local/global-only resolveAssignTarget arm,
    so a bare field joins the field-aware store funnel instead of being rejected
    "Cannot assign to field"). The field-lowering is centralized for READS (every
    resolveExpr site calls lowerFieldRef) but the WRITE side hand-copies the rewrite
    per statement kind — kAssignStmt, kAugAssignStmt, and now resolveMoveSwapLvalue.
    So a bare field works as a value, a store target, a `##type` operand, under `^`,
    and as a move/swap target. Canon test/class/field.sl.
  * METHOD / FUNCTION PARITY — methods get OVERLOADING + DEFAULT PARAMS + INFER-PARAM-
    TYPE-FROM-DEFAULT (the three callable features free functions already had) through
    ONE shared overload engine. The RANKING is factored into a single pure core
    rankOverload(cands, args, recv_offset) → {best, tied[]} (a per-arg convert RUNG —
    exact 0 / alias 1 / cast 2 / smallest same-sign 3-5 / cross-sign 6-8 widen — a
    candidate scored by the MAX rung over its args, lowest score wins; `tied` retains
    EVERY candidate at the winning score). pickOverload
    wraps it, keeping "No matching overload" (nothing viable) and routing a genuine tie
    (`tied.size() > 1`) through the shared reportAmbiguity, which emits "Ambiguous call"
    PLUS one note per tied candidate ("candidate '<sig>' declared here", anchored at its
    def_tok) so the author sees the exact conflicting declarations. Used by BOTH
    classifyCall (recv_offset 0) and inferMethodCall (recv_offset 1 — `_$recv` is held
    out of ranking + the arity range). The assignment-operator path findClassOperator
    gathers its base-chain candidates (most-derived frame shadows bases) then ranks them
    through the SAME rankOverload/reportAmbiguity (recv_offset 1, the lone `rhs` operand);
    a tie is reported with candidate notes and returns the -2 "ambiguous, already
    reported" sentinel, -1 stays "none" (caller errors). So every function / method /
    operator match shares one ranker and one ambiguity diagnostic.
    THE OVERLOAD SET ITSELF IS CHECKED WHERE IT IS DECLARED (2026-07-13,
    checkOverloadDefaultCollisions — classify, right after the signature pre-pass, the
    point where every param type and num_required are final). A DEFAULT parameter makes a
    candidate's arity a RANGE, so two overloads can admit the same argument count; when
    they ALSO agree on the parameter types up to that count, no call at that arity could
    ever tell them apart — so the PAIR is the error, not the call: "Ambiguous overloads of
    'f': a call with 1 argument matches both." (`f(int)` beside `f(int, int = 0)`: either
    f(i) is ambiguous, making f(int) uncallable, or it picks f(int), making b's default
    unreachable — both readings are broken, so neither is taken.) It compares ENTRIES, so
    a METHOD set gets the identical rule with no second implementation — the `_$recv` sits
    in both prefixes and cancels, so the reported argument count reads as the user writes
    the call, and VIRTUAL changes nothing (the set is checked before any dispatch
    question). An identical-param_types pair is SKIPPED: that is a forward decl + its
    definition (separate method entries), owned by the duplicate-definition check above.
    Canon overload_cls.sl (am1 / am0), virtual.sl (Namb), overload_fn.sl (amb_one /
    amb_zero).
    Such a decl + def pair must AGREE on its defaults (2026-12-01): the first spelling owns
    them; the definition may omit (and then inherits them onto its own entry, the one calls
    pick) or restate the same value, never add or change one. readme.txt "DEFAULTS ACROSS
    SPELLINGS"; canon method.sl (QDef).
    resolve allows an OVERLOAD SET in a class frame AND a namespace frame (a same-name
    function is an overload; a collision with a non-function member is still a dup).
    A namespace pair with the same RESOLVED parameter list is a decl + its def: it
    merges in the TYPES phase (mergeNamespaceFunction -> mergeFunctionRedecl, the
    file-scope rule's one decode; the later entry is RETIRED — name cleared, moved to
    a frame of its own). A class frame keeps separate decl/def entries. Classes and
    namespaces opened in a FUNCTION BODY get the same signature pre-pass
    (classifyBodyScopeSignatures). classifyScopeSignatures runs classifyFunctionSig-
    nature over EVERY member (defaults + num_required + infer-from-default) BEFORE any
    body types; fillDefaults is receiver-aligned. Method-only signature checks (a type-
    less param needs a default; a required param may not follow an optional) run in
    classifyFunctionSignature; two same-signature method DEFINITIONS are a "Duplicate
    definition". A method FORWARD DECLARATION is satisfied by a same-signature definition
    in the EXACT scope (orphan check matches owner_ns_frame + parent_frame_id +
    param_types; inferMethodCall gathers only DEFINED candidates). Distinct overloads get
    distinct symbols via methodSymbol (mirrors functionSymbol's entry-id mangle). A
    CONSTRUCTOR has no overload analog — `_()` is nullary (a hook over tuple-initialized
    fields), not a signature-bearing callable. Canon test/class/overload_cls.sl +
    method.sl; detail plan-method-parity.txt; [[project_method_function_parity]].
  * NAME COLLISIONS + TYPE-NAME DIAGNOSTICS. A class name collides with ANY
    same-name entry (another class, an alias / enum / namespace, a const, a
    function) — reportNameCollision carets the source-LATER declaration as the
    duplicate (registration order need not match source order, so it compares
    positions). requireKnownType, when a type name resolves to a non-type entry,
    reports "'X' is a namespace / function / constant / variable, not a type"
    instead of a blunt "Unknown type" (the precise form fires where the entry is
    already registered — e.g. a body var decl; a class FIELD validates before
    file-scope functions/consts register, so those stay "Unknown type").


NAMESPACE ↔ CLASS — ONE SCOPE ABSTRACTION (landed; spans parse / desugar / classify / resolve)

  A namespace, a class body, and PROGRAM scope are the same construct: a brace body
  holding member definitions. A class is a namespace with a field tuple + methods; a
  namespace is a class with neither (and non-instantiable); program scope is the
  implicit global namespace bounded by EOF instead of braces. So they nest in each
  other freely: a class in a namespace (`Ns:Class`), a namespace in a class
  (`Class:Ns:member`), to ANY depth (`Ns:Class:Ns2:Inner`), each registered by the
  SAME code as the one-level case.

  * PARSE — one member dispatch. parseDefinitionMember(in_class, recv_type) is the
    universal definition-member parser (const / alias / enum / nested class / nested
    namespace / function), shared by a namespace body, a class body, and program
    scope (parseProgram → parseNamespaceMember → parseDefinitionMember). Only two
    bits vary, both intrinsic: a function becomes a METHOD in a class (receiver
    `_$recv` injected); the function fallback is PERMISSIVE outside a class (a
    namespace/program member that isn't matched is a function def OR `;`-decl, so
    forward declarations parse — looksLikeFunctionDef is a statement-context
    disambiguator that wrongly rejects `name();`, so it gates ONLY in a class body).
    That asymmetry is load-bearing to read: a shape the RECOGNIZER cannot see still
    parses at namespace / program scope and fails in a class or function body — how
    the external OPERATOR form stayed broken in two scopes while working in the other
    two (see A NAME-SLOT THAT IS NOT A NAME).
    ctor/dtor are method-shaped, legal only in a class. The shared statement-body
    loop is parseStmtsThroughRBrace.
  * DESUGAR — one flatten. flattenScope recurses every scope uniformly: a namespace
    hoists its direct functions, a class lifts its methods + `__$ctor`/`__$dtor`
    hooks, both recurse — so a scope nested in a scope, any depth, flattens by the
    same walk (replaced collectClassDefs + collectAllNamespaces + the two lift loops).
  * CLASSIFY — one walk. classifyScope types a scope's member bodies (functions +
    const inits) and recurses into nested namespaces AND classes through itself;
    run() calls it once on the program (replaced classifyNamespace +
    classifyClassMemberBodies + their cross-arms).
  * RESOLVE — FULLY UNIFIED (NAME + TYPES + BODY phases). Three recursive routines over
    a scope, each with an isClass config; the parallel namespace/class pipelines and all
    cross-arms are GONE. Run() does: global NAME -> global TYPES -> cycle -> needs-fixpoint
    -> function entries -> BODY.
    - NAME phase — registerScopeNames(node, frame, classes): one recursive walk
      registers every member NAME / entry (const/function/method/alias/enum) with
      PROVISIONAL types, opens nested namespace frames, and registers nested class NAMES
      (slotless kSlid + placeholder ClassInfo via name-only registerClassName), recursing
      through nested namespaces AND classes. NO declared type is resolved here. Every
      class NODE (file / namespace-nested / hoisted, any depth) is collected so cycle +
      the needs-fixpoint can sweep them after TYPES. Replaced registerClassMembers +
      registerNamespaceTree + registerMemberSignature + collectNamespaceClasses +
      registerNestedNamespaceClasses (all DELETED) and the registration arms.
    - TYPES phase — resolveScopeTypes(node, isClass): now that EVERY name exists, resolve
      EVERY declared type with the scope frame open — member alias TARGETS first, then a
      class's FIELD types (via the now frame-agnostic registerClassBody, attaching slots),
      then const + function/method SIGNATURE types — writing back to the entries, recursing
      into nested namespaces AND classes. Because it recurses with the frame stack open, a
      field / signature naming a hoisted member or an enclosing-scope sibling bare
      (`Ring { Ping(Pong^) Pong(Ping^) }`) resolves with NO frame-chain reopening (the old
      openOwnerChain workaround — needed only while a FLAT field loop ran outside the
      recursion — is DELETED). Resolving all types AFTER all names is what lets a member
      type name ANY class regardless of order (the old forward-ref bugs); a field may even
      be typed by a host member alias (aliases resolve first).
    - cycle + needs-fixpoint — checkClassByValueAcyclic over the collected classes + the
      transitive ctor/dtor fixpoint over tree.classes, after TYPES (field slots attached).
      checkClassCyclesAndNeeds bundles cycle + a local fixpoint for a function-body /
      local-namespace class set.
    - BODY phase — resolveScopeBodies(node, isClass): field-default exprs, const/enum-member
      inits, and every member function body, recursing.
    A side effect of the uniform vocabulary: a namespace now accepts MEMBER ALIASES
    (`Space { alias Int = int; }`) — it was a class-only member before. The isClass config
    (field tuple, method receiver self-binding, no-reopen) is the only split that stays.


SINGLE INHERITANCE (landed; spans grammar / resolve / classify; non-virtual)

  `Base : Derived(fields){ body }` declares Derived inheriting Base. THE WHOLE DESIGN
  is one idea: the base is an UNNAMED FIRST FIELD. grammar.parseClassDef recognizes the
  `Ident : Ident(...)` head and PREPENDS a synthetic `_$base : Base` param at slot 0, so
  Derived's layout is `{ Base, own... }`. Because the base is just a class-typed field,
  EVERYTHING about lifetime rides the existing machinery for free: layout/sizeof,
  per-field construction, ctor/dtor ORDER (Itanium: base first, derived dtor first —
  the base is the leading class-typed field), the needs-ctor/dtor fixpoint, and the
  by-value CYCLE check (an inheritance cycle is just a by-value field cycle —
  checkClassByValueAcyclic catches it; the resolve/classify base-chain walkers are
  bounded by class-count so a cyclic chain can't hang before that check fires).

  CONSTRUCTION IS FLAT. The base's fields splice in ahead of the derived's, so
  `Derived d = (b0, b1, own...)` fills base-then-derived. classifyClassInit walks a
  RUNNING FLAT INDEX: the `_$base` field consumes flatFieldWidth(base) initializers —
  0 for a data-less base (only consts/methods), 1 for a single-field base, N for a
  wider/transitive one — every other field consumes one; a leading base-class VALUE
  (`(Base(..), own...)`) is detected (same-type) and taken whole instead.

  MEMBER ACCESS. A derived OPENS its whole base chain — resolve.pushBaseChain pushes
  every ancestor's member frame onto open_ns_frames (deepest-first, so a nearer class
  shadows a farther one), making inherited STATICS (const/alias/enum) resolve BARE.
  EVERY OPENING opens the same chain (2026-11-24): a re-open states no base of its own
  — `Base : Der() { }` restating an existing derived head becomes a bare `Der() { }`
  re-open (the A:B ambiguity's base step) — so pushBaseChain and the `Base:` reframe
  (current_base_name) read the PRIMARY's head through ClassInfo::base_spelling
  (openingBaseSpelling), falling back to the class's resolved base (baseTypeOf).
  Before, a re-open body saw no inherited statics ("needs a namespace qualifier") and
  no `Base:` qualifier. Canon: inheritance.sl Rb/Rd; test/import Tagged::basereach.
  Inherited FIELDS resolve bare too (resolve.baseFieldDepth rewrites a bare base field
  to `self._$base...(_$base).field`), and inherited METHODS via classify.inferMethodCall
  gathering the receiver's class frame + base chain (first frame with the name wins, so
  a derived same-name member HIDES the base's overload set — C++ name hiding); a base
  method runs on the derived receiver (the base sub-object is at offset 0 = the same
  address).
  `.` SELECTS, `:` CHANGES CONTEXT (2026-11-17, canon inheritance.sl / virtual.sl):
    - `obj.Base` — the DIRECT base by its BARE name (parse::bareClassName: no namespace
      qualifier, no template list) — IS the slot-0 `_$base` sub-object: classify's
      kFieldExpr arm maps the name before the inherited-field walk. No copy; as writable
      as obj (`der.Base = Base(5)` transfers through Base's op=). An ancestor FIELD is
      reached by WALKING, one level per `.` (`self.Mid.Base.a_`); `.` cannot skip.
    - a METHOD qualifier bypasses dispatch and may skip ancestors: `X:m()` (self optional),
      `self.X:m()`, `obj.X:m()`, a ROOT-FIRST chain `A:B:X:m()`. The grammar reads a `:`
      chain after `.` (parseQualifiedMember — it must be a call); resolve rewrites the bare
      form to `self.X:m()` when X is the class or an ancestor (tryResolveBaseQualifier,
      via baseClassDepth / selfOrBaseDepth, which follow an alias-spelled base); classify
      (qualifiedMethodReceiver) walks the receiver's ancestry — the NEAREST class of that
      bare name wins — validates the chain, hops the receiver to X's sub-object, and sets
      bypass_virtual. A qualifier that DOES spell a template list must name that flavor
      (classMatchesQualifier: `QVB<int8>` is not `QVB<int>`) — checked at resolve for the
      last segment only.
    - GONE: `Base:field`, `Base:self`, `Base:self.m()`. They fall to the normal
      qualified-name lookup's errors; a `Base:STATIC` (const/alias/enum) still resolves
      there, the disambiguation handle for a shadowed static.

  POINTER CASTS. derived->base is IMPLICIT, base->derived is EXPLICIT `<Derived^>`;
  both are offset-0 pointer no-ops (classify.ptrBaseUpcastOk on the assignment relation,
  ptrBaseCastOk on `<T^>`), backed by parse::classBaseType/classify.isTransitiveBase
  reading the slot-0 `_$base` marker. An implicit DOWNcast is rejected; so is a cast
  between UNRELATED or SIBLING classes (not on one chain — nothing to reinterpret).
  A COMPARISON is a third ptrBaseUpcastOk site (with the assignment relation and
  overload ranking): `Base^ == Derived^` settles on the base and compares the two
  addresses, rather than demanding the operands already share a type. Unrelated or
  sibling classes are rejected there for the same reason a cast between them is —
  being a class is not what makes a pair compatible, the base chain is. See
  readme.txt's `ptr` conversion bullet; canon test/expression/compare.sl.

  SHARED DECODE. The per-step "base of a class" and the whole "class + its base frames"
  walk live ONCE in parse:: — baseTypeOf reads the slot-0 `_$base` field, classBaseType
  and classAndBaseFrames iterate it under a class-count guard (a backstop only; a cyclic
  chain is the by-value error above). Every consumer delegates the `_$base` decode to
  these: resolve (pushBaseChain / baseClassDepth / baseFieldDepth) and classify
  (flatFieldWidth / isTransitiveBase / method-overload gathering). No site re-open-codes
  the sentinel. Companion query parse::classHasField backs the field-vs-static tests;
  resolve.frameHasFunction is just findMemberDeclared + a kind check.

  DEFERRED: a derived static shadowing a SAME-NAMED base static is bare-ambiguous
  (qualify to pick) — see todo "OPENED-SCOPE NAME AMBIGUITY". VIRTUAL classes are now
  landed and compose with inheritance (see VIRTUAL CLASSES below); re-open is landed too
  (see RE-OPENING CLASSES below). Canon test/class/inheritance.sl
  (Stages 1-5; positives incl. synthesized ctor/dtor, field shadowing, transitive sizeof +
  single heap derived; negatives: implicit downcast, unrelated/sibling cast, off-chain
  qualifier, cycle + direct self-inheritance, name hiding).


RE-OPENING CLASSES + THE EXTERNAL FORM (landed; spans grammar / resolve; non-virtual)

  A class may be RE-OPENED to add members after its primary definition, as a BLOCK
  (`Class() { ... }`) or via the EXTERNAL qualified form (`Class:member`). Every opening
  merges into ONE class — members are visible bare or qualified across ALL openings. The
  PRIMARY (field-bearing) definition must come first; the class's LAYOUT is the primary's
  kSlid, and a field-bearing re-open is rejected ("Duplicate definition of class 'X'; a
  re-open cannot add fields") — UNLESS the class is INCOMPLETE (its field tuple ends with a
  trailing `...`), which lets later same-scope re-opens APPEND fields (see INCOMPLETE CLASSES
  below). Re-open is a SAME-SCOPE construct — all openings live in the
  scope where the class is declared. The CROSS-SCOPE / run-time-scope variant (re-opening a
  class from a scope that isn't its own) is a SEPARATE feature — REFINEMENTS, landed; see
  its own section below.

  INCOMPLETE CLASSES (landed; single-file). A class whose field tuple ends with a trailing
  `...` is INCOMPLETE (grammar sets Node.is_incomplete; parseParamList, class field lists
  only, `...` must be LAST — v2 has no leading/interior form). The re-open field rule is then
  STATEFUL on ClassInfo.is_open: while OPEN a re-open APPENDS its fields (recorded as
  pending_fields POINTERS, kept owned by the re-open node so their default exprs resolve with
  the class frame open); a re-open whose tuple omits `...` CLOSES the class. registerClassBody
  interns the primary's own fields THEN the pending ones through ONE addField funnel, so the
  layout freezes in exactly one place — the slotless-handle-then-fill intern already deferred
  the freeze, and single-file every opening is seen before it. classify / desugar / codegen are
  UNTOUCHED: once interned it is an ordinary class (construction, field access, sizeof reuse
  existing paths; no privacy single-file; defaults optional on every field; an empty completed
  class is 1 byte). A COMPLETE class rejects a field-bearing re-open (above) and cannot be
  re-opened as incomplete. Canon test/class/incomplete.sl. Cross-file (LANDED): a `.slh`
  incomplete class is OPAQUE to an importer that never sees the close — size deferred to the
  completer's exported `@C__$sizeof` word, construction split across the seam. See OPAQUE
  CLASSES below.

  BLOCK RE-OPEN. A same-name class with an EMPTY field list re-opens the existing one.
  registerClassName points the re-open node's resolved_entry_id at the PRIMARY's entry and
  marks it is_reopen; registerScopeNames recurses the opening's members into the SHARED frame
  (the persistent ns_frame_id that namespaces already reuse), so const / alias / enum / method
  / nested class / nested namespace all land in one member set. The field-body pass and the
  class-collection loops SKIP an is_reopen node (guarded by the flag), so the primary's fields
  / layout are never clobbered (its LIFECYCLE is a different story — see below: a re-open's
  hooks must reach the primary, and the skip is exactly what hid them); flattenScope lifts each
  opening's methods under `<Class>__method` for free. A re-open of a BASE is visible on a
  DERIVED instance (it rides the _$base chain); a nested class introduced by a re-open, and
  re-opened again, both work.

  THE LIFECYCLE IS THE UNION OF EVERY OPENING. A ctor/dtor is a member like any other, so the
  DECLARATION `_();` may sit in the primary with its DEFINITION in a re-open (canon reopen_cls.sl
  `Forward`), the two halves may land in two SEPARATE re-opens (`Split`), or a re-open may add
  both with no declaration anywhere (`Late`). But an is_reopen node skips the class BODY passes,
  so its hooks are invisible to the primary's lifecycle scan — the same problem pending_fields
  solves for fields, solved the same way: the re-open branch of registerClassName points
  ClassInfo.pending_hooks at its IMPLICITLY-INVOKED members (still OWNED by the re-open node, so
  the body pass resolves them there), and registerClassBody scans the primary's own members PLUS
  pending_hooks. pending_hooks carries all FIVE — ctor, dtor, copy, move, swap (parse::
  isImplicitMember, THE single spelling of the list) — not just the two hooks: every per-CLASS
  question asked in registerClassBody has to see a member a re-open added, and the header-class
  ADD ban below asks about the other three. That scan is also where the WHOLE contract is enforced, classifying each hook as
  declaration-or-definition by node kind: PAIRING first, which GATES the must-be-defined
  obligation (so a lone `_();` reports the missing dtor once, not that plus "must be defined";
  and declaring the pair while defining one half names the missing DEFINITION rather than a
  phantom pairing violation), plus DUPLICATES — two definitions of one hook in two openings,
  which the parser's per-body check could not see and which reached codegen as two
  `@C__$ctor__impl` definitions, i.e. INVALID IR caught only by llc. Keeping the first def node
  gives that diagnostic the same "first defined here" note a duplicate METHOD already got — the
  asymmetry that gave the bug away. BEFORE this the scan saw only the primary, so a
  re-open's hook left has_ctor false: the hook was NEVER CALLED and its `__impl` was emitted
  DEAD — it compiled, linked, ran, and printed nothing. A GLOBAL group keeps its own per-body
  pairing check in parseGlobal (its own `_$gctor`/`_$gdtor`, its own messages): a group is ONE
  body and cannot be re-opened, so per-body is correct there and is NOT an inconsistency to
  "fix".

  THE EXTERNAL (out-of-line) FORM. `Class:member` defines a member of Class out of line —
  it desugars to `Class() { member }`, seeing Class's fields / consts / methods bare. Member
  kinds: const `const int C:k=7;`, alias `alias C:A=int;`, ENUM `enum int C:E ( … );` (a
  NAMED enum — its members are reached qualified, `C:E:m` / `E:m`), a METHOD `int C:m() { }`,
  an OPERATOR (a method — value-producing `bool C:op==(int a) { }` OR a no-return produce-self
  `C:op+=(int a) { }`), a CTOR/DTOR (`C:_() { }` / `C:~() { }` — a method with restrictions, so
  it takes this form like any other; class-only, so a NAMESPACE target is rejected here rather
  than relocating in as a receiver-less free `@_$ctor`), a NAMESPACE `Class:Namespace { }`
  (brace tail), and a hoisted-class RE-OPEN
  `Class:Reopen() { }` (EMPTY parens). A field-bearing head `Class:Name(fields) { }` is NOT
  this form — token-identical to inheritance (`Base:Derived(fields)`) and STAYS inheritance.

  A NAME-SLOT THAT IS NOT A NAME. Three member spellings are not identifiers — `op<sym>`, `_`,
  and `~` — and every scan that walks a `:`-chain must stop before them or misread the shape.
  isHookHead(ahead) is the ONE test for `_(` / `~(`, used by all five: parseQualifiedName (stops,
  as it already did for `:op`, leaving the head to parseFunctionDef), looksLikeQualifiedScopeDef
  and looksLikeClassDef (both of which otherwise MATCH `C:_() {}` — as a hoisted-class re-open of
  a class named `_`, and as an empty-field derived class named `_` — token-identical shapes where
  the hook must win, exactly as the class-body loop peels `_`/`~` off before looksLikeClassDef),
  looksLikeFunctionDef (an early-out: an out-of-line hook head has no return type, so the
  return-type scan would eat the qualifier and then find `:` in the name slot), and
  parseFunctionDef's qualifier loop (which mints the same `_$ctor`/`_$dtor` name the in-class form
  does). `~` is not an identifier and `_` is reserved wherever a member may be named, so neither is
  spellable as a member name and there is nothing to disambiguate against.

  skipOpName(o) is the same ONE test for the THIRD spelling — `op<sym>` (op plus one operator
  token, or the two-token `[]`, plus an optional `op*<T>` list); it returns the offset past the
  name or -1. looksLikeFunctionDef uses it in BOTH places a member name can sit: the bare name
  slot, and the TAIL of a qualified chain (`bool Class:op==(`), where the `ident (: ident)*` walk
  necessarily stops before it. `: op` also joins isHookHead in the no-return-type early-out, for
  `Class:op+=(`. Until this landed the external OPERATOR form worked ONLY at file / namespace
  scope, where parseDefinitionMember falls through to parseFunctionDef with no recognizer at all;
  the two scopes that GATE on looksLikeFunctionDef — a class body and a function body — rejected
  it, a function body falling through to a var-decl ("Expected ';'" at the ':'). parseFunctionDef
  could always parse the shape; only the recognizer was missing the case, which is the exact
  hazard this section warns about. Canon test/class/reopen_cls.sl (STAGE E, class body + function
  body, both spellings).

  THE LEADING CHAIN IS THE QUALIFIER. An out-of-line member with NO return type — `C:op+=(…)`,
  `C:_()`, and the CHAINED `A:B:op+=(…)` / `A:B:~()` — leads with the qualifier where a return type
  would sit, so parseFunctionDef reinterprets what parseDeclarator ate. That reinterpretation must
  cover the WHOLE chain: parseQualifiedName swallows all of `A:B` as the "type", so a one-token
  test (the old `pos == type_start + 1`) caught only the single-segment forms and reported
  "Expected function name" at the `:` for every chained one — which is why `A:B:op+=` was broken
  long before hooks existed. The spelling is split back into segments (splitQualifiedSpelling) and
  a token-count check (a bare chain of n segments is 2n-1 tokens) confirms the declarator consumed
  exactly the colon chain and no type suffix, so segment -> token stays exact for the carets.
  The TAIL disambiguates at grammar (looksLikeQualifiedScopeDef, checked BEFORE
  looksLikeClassDef): `{` -> namespace, `()` -> class re-open, `(fields)` -> inheritance. A
  `<..>` group on the LAST segment is skipped first (2026-10-24), so `Ns:Box<T>() { }` is a
  qualified TEMPLATE re-open — before, it fell to looksLikeClassDef as a NEW template deriving
  from the namespace Ns, silent while nothing instantiated it. The
  empty-parens `A:B() {}` is genuinely AMBIGUOUS with an empty-field DERIVED class
  `A : B() {}` (token-identical); grammar always routes it as a re-open, then relocation (below)
  decides SEMANTICALLY: if A is a CLASS whose openings do not already contain B, it is
  reinterpreted in place as inheritance (B derives from A); B already in A -> re-open; A a
  namespace -> create nested. And when A is NO local scope at all (declared in another opening
  or file — map.sl's `TreeNode : MapNode<Key, Value>() { }`), a single-segment class opening is
  likewise the inheritance spelling, not a failed re-open. The form works in ANY scope the class is DECLARED in — file,
  namespace body, class body, function body / nested block — because relocation runs per-scope
  (below), not only over program->children.

  RELOCATION. grammar tags a qualified head with node->qualifier (the target path):
  parseFunctionDef parses `Ret A:B:m`; parseQualifiedScopeDef parses `A:B:X {` / `A:B:X() {`;
  parseEnumDecl parses a qualified enum name `enum int A:B:E ( … )`. resolve.
  relocateOutOfLineMembers, a pre-pass BEFORE registration in EVERY scope (over
  program->children, plus registerScopeNames / resolveStmtList / resolveFunctionBody for
  namespace / class / function bodies), walks the qualifier path via collectScopeOpenings —
  scope-in-scope through classes AND namespaces, searching ALL openings at each level so a
  segment introduced in a re-open is reachable — and MOVES the node into the target's children
  (a LOCAL sibling), where the ordinary machinery handles it with no special-casing. A method
  whose immediate scope is a CLASS gets the implicit `_$recv` spliced in HERE (via
  parse::makeReceiverParam); the parser does NOT add a receiver to a qualified method in a
  class body (else `_$recv` doubles — Outer's from the parser, the target's from relocation).

  THE WALK: MEMBER AND BASE STEPS (2026-10-24). Each step of the qualifier path is a MEMBER step
  (the next segment is a class/namespace among this level's openings' children) or, failing
  that, a BASE step (this level is a CLASS and the next segment is a class BESIDE it — among
  the same holders — spelled as deriving from it; openingDerivesFrom compares the last segment
  of Node::text, list stripped). The member step goes first, so `Class:Reopen()` keeps naming
  the nested class even when a sibling also derives from Class. The FINAL segment gets the same
  base step: a class opening that is no member of the last level but names a class beside it
  deriving from it re-opens THAT class (moved to its holders, or left in place unqualified when
  the holders are this scope). So `Ns:Base:Cls()`, `A:B:C()` up a base chain, and a base step
  followed by member steps all re-open; a path that resolves but reaches no existing class is
  still a definition (a new nested class). A class re-open joins the namespace OPENING THAT
  HOLDS the class: a namespace opened in several files (`slids` in string.slh and vector.slh)
  would otherwise take it into an opening registered before the class exists, and the re-open
  would become the primary. Canon test/class/reopen_cls.sl (A:B:C block),
  test/template/reopen_tmpl.sl.

  `alias Ns;` IS THE SAME SCOPE (2026-10-24, user). An opening in a different RUN-TIME scope is a
  refinement; the same scope includes a namespace reached explicitly (`Ns:X`, `Ns { X }`) or
  through `alias Ns;`. qualifyAliasedReopens runs at the head of relocation in non-run-time
  scopes (relocation precedes registration, so it reads SYNTAX — the alias siblings' paths and
  the namespace openings in this `children`): a bare re-open-shaped opening (no fields, no
  base) whose name is no local sibling's but IS a class in an aliased namespace is rewritten to
  the explicit `Ns:X` form, so it obeys every rule that form does (a header template is
  rejected; an incomplete header class is CLOSED by an empty `()` — the closer rule fires). A
  class in two aliased namespaces: "qualify the re-open". A FIELD-bearing opening is not
  re-open-shaped and stays a separate file-scope class — which a bare name never reaches,
  because the open-namespace chain (alias imports included) is searched before file scope.
  "No local sibling" means no same-scope opening that DECLARES (a field or a base): any number
  of bare re-open-shaped openings of the aliased class are not siblings of each other — each is
  rewritten (2026-11-19; two `MapNode<..>` alias filters under `alias slids;` used to make both
  local, "A constrained re-open needs the class template 'MapNode' declared before it").

  A RE-OPEN THROUGH AN ALIAS (2026-11-02, user). A re-open-shaped opening whose name is an alias
  is the opening of the alias's target. rewriteAliasReopens runs in relocation right after
  qualifyAliasedReopens, reads the SYNTAX, and rewrites the node to the spelling the author could
  have written, so every rule of that spelling applies: `alias P = Plain; P() { }` is
  `Plain() { }`; `alias B = Ns:Box<int>; B() { }` is the FILTER `Ns:Box<_$a0=int>() { }` (readme
  CLASS-TEMPLATE ARMS), its parameters pinned positionally to the use's arguments, so only that
  flavor gets the members. The alias is found beside the opening, at a qualified path
  (`Ns:Q() { }`), or in an aliased namespace, follows chains, and must be visible from the
  opening's file (declVisibleAt). The target spells its path relative to the alias's scope, and
  must be a class in reach of THIS scope: an unqualified target found only through `alias Ns;` is
  qualified here (two openings of one target must not read as local siblings). A QUALIFIED
  sibling is headed elsewhere, so it is no local class to either pass. Anything else leaves the
  opening alone and it collides ("Duplicate declaration"): an alias to a non-class, an alias
  template, a field-bearing opening, a target out of reach (a bare constrained opening of a
  merely-visible template would mint a new template), a private alias, and every RUN-TIME scope
  (a re-open there is a refinement). An alias in two aliased namespaces: "'X' names more than one
  member of the aliased namespaces; qualify the re-open." A header template keeps its consumer
  member rules through an alias: a filter's non-virtual methods are the TU's own (CONSUMER
  METHODS below; the error names the target). Canon test/class/reopen_cls.sl,
  test/template/reopen_tmpl.sl, test/import/tmpl_test.sl (SpecB, PrivW).

  SAME-SCOPE for classes; namespaces open anywhere. A CLASS re-open is same-scope: the target
  must be a local sibling opening in THIS `children`. Re-opening a class merely VISIBLE from an
  enclosing scope fails the local walk — and what happens then depends on the SCOPE KIND
  (relocateOutOfLineMembers' `runtime_scope` flag, true only at the resolveStmtList /
  resolveFunctionBody call sites): in a RUN-TIME scope it is a REFINEMENT and a usurper is
  minted for it (below); in a file / namespace / class body it still errors per-segment. A
  NAMESPACE opens in
  ANY scope, so a qualified LEAF (const/alias/enum) whose first segment names an enclosing-scope
  namespace is not physically movable — registerQualifiedLeaf registers it into that namespace's
  frame IN PLACE (node left for constfold; the intermediate resolve passes skip a qualified
  leaf). A qualified MUTABLE var is not a member ("Only constants, aliases, and enums may be
  defined by qualified name"). The chained form `Class1:Ns1:Class2:Ns2:Class3:method` follows;
  an external namespace MERGES with an in-block namespace of the same name and re-opens repeatedly.

  DIAGNOSTICS. A missing path segment is careted at the SPECIFIC failing segment, named against
  its parent scope: `'Gone' is not a class or namespace in scope` (first segment) /
  `'Onest' has no class or namespace member 'Gone'` (a later one), or — when the failing segment
  is a class BESIDE a class level that it does not derive from — `'Jb' is neither a member of
  'Ja' nor derived from it`. An external member on a
  class merely visible from an enclosing scope hits the same first-segment message OUTSIDE a
  run-time scope; inside one it is a refinement instead and no error is due.
  (`Ns:Member()` of a non-existent NAMESPACE member silently creates a new empty
  class, consistent with the block field-less create-or-re-open rule; but `Class:New()` of a
  non-existent member of a CLASS is instead read as INHERITANCE — the empty-field derived
  `Class : New()` — see the empty-parens disambiguation above.) OUT OF SCOPE for
  re-open proper: `global` vars, `...` incomplete classes, and the cross-scope run-time variant
  (REFINEMENTS, below). Canon test/class/reopen_cls.sl.


ZERO-LENGTH TAIL FIELD (landed 2026-12-16; spans grammar / constfold / classify)

  `T x[0]` — a zero OUTERMOST dim — as a class's LAST field (C's flexible array member):
  a name for the memory past the class. It adds nothing to sizeof (which still pads to
  the class's alignment); its offset is the end of the previous fields aligned for T
  (LLVM's `[0 x T]` member does the layout). Construction, zero-fill and copy/move/swap
  never touch it — the transfer funnels walk zero elements. Canon test/class/field.sl
  (Tail / Tail2 / Tail3 + negatives); used by lib/src/memory.sl's HugeHeader / SmallBank.
  - GRAMMAR: parseParamList passes zero_tail to parseDeclarator for a CLASS field list
    (allow_incomplete) and stamps Node::zero_tail_ok on the kParam. parseNameDims ->
    parseBracketGroup(allow_zero) accept a literal 0; parseNameDims rejects it past the
    outermost dim (after the comma transpose). Every other site — locals, globals, params,
    type positions, tuple slots, `new` element dims — rejects 0 at the bracket.
  - CONSTFOLD: bakeDimsWalk(zero_tail = n.zero_tail_ok) admits a dim expr folding to 0
    only at des[0]; otherwise the same two messages.
  - CLASSIFY: checkZeroTailLayout (from classifyClassSignature, once per class type) —
    the tail must be the last field (re-open appends included); a class ENDING in a tail
    (endsInZeroTail; an imported opaque class's slots are hidden, so it never reports) may
    not be a base (`_$base` slot; a refinement's `$Name` usurper is exempt) or be held by
    value in any field (byValueZeroTailClass: through arrays / tuples). A constant index
    into a tail is not bounds-checked; a for-loop over one errors (kForTupleStmt, count
    0); `new T[0]` with a constant count errors (kNewExpr).
  - Messages: "A zero-length array is allowed only as the last field of a class.",
    "Only the outermost dimension of a zero-length array may be 0.", "A zero-length array
    must be the last field of class 'X'.", "Class 'X' ends in a zero-length array and
    cannot be a base class." / "...cannot be a field of another class.", "A zero-length
    array has no length to loop over."


FIELD ALIASES (landed 2026-10-23; spans grammar / resolve / constfold / classify)

  `alias name = field.path[k]` in a class (or class template) field list: a second name for
  a field or sub-field. A NAME, never a slot — layout, sizeof, construction lists and
  transfer are untouched. Canon test/misc/alias_msc.sl (its `claude says` block is the map).
  - STORAGE: Node::field_aliases (a kParam per alias; children[0] = the path: kIdentExpr
    root, then kFieldExpr / kIndexExpr hops), apart from params so nothing slot-walking
    sees it. ClassInfo::alias_params (all openings), pending_aliases (parked by a re-open
    until registerClassBody), aliases_checked.
  - GRAMMAR parseFieldAlias; a `^` / `^^` hop is rejected at parse. `alias` outside a class
    field list (a function param list) is an error in parseParamList.
  - RESOLVE: the duplicate-member check spans fields, aliases and class-frame members across
    openings. Bare names in methods ride collectMethodFields -> `_$recv^.name`.
    peekMemberType lets resolve's early type peeks (for-iterable dispatch) see an alias.
    checkTemplateAliasRoots checks a class template's alias ROOTS at the definition, used or
    not (skipped when the base spelling depends on the template list).
  - CONSTFOLD folds index expressions inside field_aliases.
  - CLASSIFY is the ONE expansion site: a kFieldExpr whose name misses every field ->
    findFieldAlias (the class, then up the base chain; a nearer FIELD shadows) ->
    expandFieldAlias rewrites the node in place into the cloned path rooted at the object
    (`_$base` hops for an inherited alias), then infers it — so an alias is usable wherever
    the field is (write, `^`, ##type, for, aug-assign). validateFieldAliases runs once per
    class, used or not, against a synthetic `_$alias_probe` kLocalVar pushed straight onto
    tree.entries (addEntry asserts: classify has no frame): no hop through a pointer /
    iterator, constant index, bounds, cycles (aliasCycle).
  - VISIBILITY: an alias declared in a template SOURCE is source-private like its fields
    (memberDeclVisibleAt); a declare_only flavor drops source re-open clones' aliases and
    keeps a consumer's. Refinements move field_aliases to the usurper.
  - CONSUMER ALIAS RE-OPENS (2026-10-24). A consumer may re-open a HEADER class or template
    with field aliases ONLY (aliasesOnlyOpening: no field, no member of any kind) — aliases
    expand in its own classify, so no flavor symbol changes; anything else is still "defined
    by its module's source file". Plain re-opens and constrained ones (filters, readme.txt
    CLASS-TEMPLATE ARMS) alike — user/guthrie's `MapNode<Key=Rankings, Value=Bloc>(alias ..)`
    under `alias slids;`. COMPLETENESS IS THE HEADER'S: such an opening carries a trailing
    `...` exactly when the header declares the class incomplete, and changes nothing — a TU
    that side-loads the template source (`import+`) has seen the completion, one that does
    not has not, and the rule must not depend on which. Without the `...`: "This opening
    completes 'X', which its module defines; add a trailing '...' to keep it open."
    (reportForeignCompletion; for a plain opaque class it replaces the closer-must-define-
    hooks message when the closing opening adds no fields — since 2026-12-01 only an
    alias opening or the sibling's reaches that: a member-only opening from outside the
    module is neutral, A PLAIN HEADER CLASS below). Each flavor's clone of such an
    opening is Node::completeness_neutral: the per-flavor merge takes its aliases and never
    touches ClassInfo::is_open. Canon test/import tmpl_test.sl (Spec, Part, Hybrid).
    An opening in ANOTHER imported header is aliases only, always.
  - CONSUMER METHODS (2026-11-02, user: "any filter"). A consumer's source-file FILTER (any
    constrained field-less opening of a header template, so every alias re-open of a template
    use) may also add non-virtual methods with bodies (consumerFilterOpening: no bodyless
    method, virtual, implicit five or template method, no other member). The flavor clone keeps
    the bodies and each method's entry is stamped tu_local_instance: `define internal`
    (liftMember), no .sli demand (buildLazyMethods). Layout and flavor symbols do not change,
    and two TUs may define the same method differently. A plain unconstrained consumer re-open
    still adds aliases only. Canon test/import tmpl_test.sl, tmpl_test2.sl (who, the link
    proof), test/template/reopen_tmpl.sl (twice).
  - HEADER-FILTER METHODS (2026-11-24). A HEADER's filter of ANOTHER
    module's template (`alias LibMap = slids:Map<int,int>; LibMap() { int lib_sum(); }`)
    may DECLARE methods (headerFilterOpening: bodyless — every header already — non-
    virtual, not the implicit five, not a template method; fields/consts/aliases-of-other-
    kinds keep the generic rejection). The header's own source file DEFINES them in its
    filter of the same flavor; resolve.stampHeaderFilterMethods (after the flavor's TYPES
    phase) stamps Entry::header_filter on the header clone's declarations and on the
    sibling .sl clone's same-name same-param_types definitions (clearing
    tu_local_instance). header_filter means: no .sli demand (classify), never lazy
    (lazyEligible — the owning TU exports it used or not), and the ordinary decl/def
    linkage does the rest (importers `declare`, the owning TU `define`s external under the
    kDeclare owner). The definition pairs with the declaration of ITS OWN header (the
    sibling) even when another module's same-signature one is visible; a definition
    matching only another header's: "only that header's source file may define it".
    THE SYMBOL NAMES THE DECLARING MODULE: Entry::header_filter_file (the declaring
    header, for the definition too) + Tree::file_module; symbolFor spells the name
    `<name>$in$<module>` (non-identifier chars `$<code>`), e.g.
    `_ZN5slids21Map$60int$44$32int$6218lib_sum$in$libraryE...`. Two modules may add the
    same method to one flavor and link side by side; a file seeing both gets the ordinary
    "Ambiguous call" (both declarations noted). Canon test/import: library.slh/library.sl
    LibMap (lib_map_probe, `lib map probe = 770`), extra.slh/extra.sl ExtraMap:lib_sum
    (the second module; nm shows both T), consumer.sl negatives.
  - A PLAIN HEADER CLASS TAKES THE SAME TWO FORMS (2026-12-01, from guthrie settings.sl
    `String() { int to_int() {..} }`, user: "this works for templates").
    resolve.foreignMemberOpening: an opening of a class declared in a header, from ANOTHER
    header or from a `.sl` that is not that header's sibling, with no fields, no field
    aliases, no `...` and no `_`/`~`, only ADDS MEMBERS — on an incomplete class it neither
    appends nor closes (registerClassName's re-open truth table skips it), so every TU sees
    the class as its header leaves it. A field-alias opening still completes, as a
    template's does (Hybrid negative). resolve.stampForeignClassMethods (after the TYPES
    phase, over collectClassOpenings) then decides each method:
      - ANOTHER HEADER's opening declares methods: stamped header_filter (symbol
        `<name>$in$<module>`, e.g. `_ZN4Rope16ext_tag$in$extraE..`), defined by that
        header's sibling .sl. Fields ("cannot add fields."), the implicit five, a virtual or
        a template method: "A header's re-open of another module's class cannot add ...".
      - a SOURCE file's method matching such a declaration is its definition (stamped
        header_filter); matching only a non-sibling header's: "only that header's source
        file may define it".
      - a SOURCE file's method no header declares, in a non-sibling .sl: tu_local_instance
        (`define internal` via liftMember) — two TUs may each add the same name. A template
        method there: "A source file's re-open of another module's class cannot add a
        template method." (the implicit five and virtuals keep their per-class bans).
      - the class header's own declarations and the sibling's own additions are untouched.
    Canon test/import: consumer.sl + bird.sl each add a private Rope:twice_tag (the link is
    the proof), extra.slh declares / extra.sl defines Rope:ext_tag, consumer prints
    `rope reopen = 14 1007`; negatives in consumer.sl (field, template method, extra's
    ext_tag, NoCtor block hooks) and library.slh (String field / op<-- / virtual).
  - OPEN (todo.txt FIELD ALIAS REOPENS): the explicit qualified spellings with a non-empty
    list (`Ns:X<.>(alias ..)` is still inheritance from Ns).


REFINEMENTS (landed; spans resolve / classify; non-virtual)

  Re-opening a class from a RUN-TIME scope that is not its own does not join the class. It
  mints an anonymous zero-field DERIVED class in that scope — `$Class : Class` — whose members
  SHADOW the base's, and the name `Class` means the usurper for the whole scope. Both spellings
  trigger it, the block `Class() { }` and the external `void Class:m() { }`. SOUND because a
  refinement adds no fields: the usurper is layout-identical, so viewing a Class instance as a
  $Class is a free offset-0 no-op. Canon test/class/refine.sl.

  ONE FUNNEL. mintUsurpers is find-or-create, keyed on the class the name resolves to, so every
  opening in a scope merges into ONE usurper. It runs at the HEAD of relocateOutOfLineMembers
  (gated on runtime_scope), which is what lets the external form need no special case: the
  usurper is a real local sibling by the time the qualifier walk looks for one — collectScopeOpenings
  answers the REFINED name for a usurper, though its own name is `$Class`. The block form is
  folded in by the same pass, its members moved onto the usurper and the opening consumed. The
  minted node goes at the FRONT of the scope's children, never appended: a refinement applies to
  the ENTIRE scope, so its declaration belongs ahead of every statement — and appending drops it
  after a trailing `return`, where the unreachable-statement check flags it (which is what a
  refinement written as the LAST statement of a function body did). Two
  guards mirror the re-open path exactly: an opening with a real FIELD is not a re-open in any
  scope (it declares a new local class that merely shadows, and stays one), and the synthetic
  `_$vptr` / `_$base` do not count as fields — a `virtual` member makes the parser add a
  `_$vptr` the opening should not be judged by. A block opening must also EXCLUDE ITSELF from
  the local-sibling test, or it disqualifies its own refinement.

  TWO NAMES, AND WHY. The ENTRY registers under the REFINED name, so resolveName's
  innermost-first walk finds it for the whole scope — that shadowing IS the usurpation and it
  costs nothing. But the class's own SPELLING is `$Class`, because only a kSlid handle carries a
  def_id: structKey keys a composite by its pointee's TypeRef, but two same-named classes in the
  same interning generation are told apart only by that def_id, and sharing the refined name
  makes `$Data[5]` and `Data[5]` indistinguishable at the leaf — the whole retarget silently
  becomes a no-op. Consequences: `Class:` inside a refined member means the BASE
  (current_base_name is the refined name, current_class_name is `$Class`), and diagnostics say
  `$Class` when they mean the refinement.

  THE BASE IS PRE-RESOLVED. The usurper is registered under the very name it derives from, so
  resolving its base SPELLING finds the usurper itself — a cycle. Its `_$base` param carries the
  refined class's already-resolved HANDLE instead, and the two places that would re-resolve it
  are guarded by is_usurper: registerClassBody's field-type pass and pushBaseChain. The same
  trap catches the RECEIVER: a relocated method's `_$recv` is built from a SPELLING, so a
  usurper target must be spelled by the name it usurped (`Class^`, which resolves to it here) —
  `$Class` is no entry name and resolves to nothing.

  THE RETARGET. An instance declared OUTSIDE the scope keeps its own type, so resolve stamps
  each USE with the usurper-mapped type (Node::usurped_type) and classify reads that instead of
  the entry's — only resolve knows the scope, only classify knows types. Two properties are
  load-bearing. The map is RECURSIVE THROUGH THE TYPE CONSTRUCTORS (`Data`, `Data^`, `Data[]`,
  `Data[5]`, tuples), which is what carries a container declared outside the scope into a
  template; without it the retarget reaches only bare class lvalues and the motivating case does
  nothing. And each scope's map is CHAIN-CLOSED — every ancestor of the usurper maps to it — so
  a nested refinement (whose usurper derives from the enclosing one) wins in ONE lookup for an
  instance declared outside both. Stamping is one helper, stampUsurp, called from the read arm
  and the assign-target arm, so a refined `op=` sees what a refined method sees.

  MEMBERS JOIN, THEY DON'T SHADOW (2026-10-24). A real derived class's frame STOPS member lookup
  (declaredMemberOverloads: the most-derived frame carrying the name shadows its bases). A
  usurper's must not: every class gets synthesized op= / op<-- / op<-->(Self^), the usurper
  included, so its `op=($Class^)` hid every converting op= of the refined class and `Class c =
  value` in the scope fell through to field-list construction ("'$String' has 0 field(s) but 3
  initializer(s)"). Lookup at a usurper frame (recognized by its `$` name) now collects its
  members and CONTINUES into the refined class's frame; a refined member with the same user
  signature drops the base's (that is how a replaced method still replaces). Local and opaque
  classes alike; the `String + ...` op+ chain inside a String refinement rides the same join.
  Canon refine.sl (Conv, String).

  TEMPLATES COMPOSE FOR FREE. `sort(array)` inside the scope infers `T = $Data` and instantiates
  a SECOND flavor whose body finds the refined member; outside, `T = Data`. No mechanism — the
  refinement is a real TYPE, so ordinary inference does the work. This is the motivation:
  retroactive, scoped conformance with no orphan-rule problem, the answer to a comparator. A
  PLAIN function is never re-instantiated, so a generic is the only thing that crosses the
  boundary; everything else in the scope is lexical.

  WHAT IT COST ELSEWHERE. Two rules the refinement leans on had to be made real. (1) An array of
  the usurper passed to a `Class[]` param decays and demotes, so the derived->ancestor ITERATOR
  rule had to be enforced rather than merely stated — see the same-size gate under RE-OPENING's
  neighbour in readme.txt (classChainSameSize). (2) `rhs^.x_` where `x_` is a BASE field:
  explicit `obj.field` never walked the base chain, so an inherited field was reachable only
  from inside the class. classify's kFieldExpr now splices the `_$base` hops, the same chain a
  bare field name lowers to in a method (resolve's buildBaseReceiver).

  REJECTED. A ctor/dtor (the usurper's lifecycle would run for instances declared in the scope
  but not for the ones retargeted into it) and a method the base declared VIRTUAL, or a new
  `virtual` member (an override cannot reach an existing instance's vptr). checkUsurpers vets
  each usurper BEFORE the caller registers it — a refined ctor otherwise trips the
  lifecycle-pairing rules first and buries the real reason — and marks the node
  (usurper_vetted), because relocation runs TWICE over a function body and an offence must be
  reported once. Fields cannot be added at all: there is no field-bearing refinement spelling,
  and a second opening that tries lands on the ordinary "a re-open cannot add fields".


VIRTUAL CLASSES (landed; spans grammar / resolve / classify / desugar / codegen)

  A class with >=1 `virtual` member is a virtual class: it carries a vtable pointer for
  runtime dispatch. Composes with single inheritance (the `_$base` slot-0 subobject) and
  re-open. Canon test/class/virtual.sl.

  LAYOUT — vptr at OFFSET 0 (C++ ABI). A ROOT virtual class gets a hidden `_$vptr` as its
  unnamed FIRST field (parse::hasVptr, field_names[0] == "_$vptr"); a DERIVED virtual class
  reuses the base's vptr through `_$base` and has NO `_$vptr` of its own — the two are
  mutually exclusive at slot 0. `_$vptr` rides the class layout exactly like `_$base`: sizeof
  grows one pointer, it is never a constructor argument (flatFieldWidth / classifyClassInit
  skip it), and field access resolves by name over the shifted slots.

  VTABLE. Each virtual class emits `@<Class>__$vtable`, a `[N x ptr]` constant: SLOT 0 is the
  COMPLETE destructor `@<Class>__$dtor` (the same complete dtor every scope/delete site calls;
  there is no separate `__$vdtor` — it collapsed into `__$dtor`), virtual methods occupy slots
  1+. Slot map (desugar
  buildVtables / vtableOf, memoized): base slots first (a stable index valid in every derived
  vtable), an override REUSES its base slot, a new virtual APPENDS, and OVERLOADED virtuals
  each take their own slot (overload resolution picks the slot at compile time, the vptr picks
  the impl at run time). A PURE slot is `ptr null`. buildVtables stamps g_entry_slot
  (entry -> slot) and fills ast::Tree::vtables; signature match is parse::userParamsEqual,
  class -> frame is parse::classNsFrame. A class gets a vtable iff it is VIRTUAL
  (parse::classIsVirtual: a `_$vptr` somewhere up its chain), NOT iff its method slot list
  is non-empty — a class whose ONLY virtual member is `virtual ~()` has a vptr and an empty
  slot list, and gets a one-slot vtable (just the dtor). Gating on the slot list left such a
  class with a vptr nobody stamped and a `delete` that called the static dtor (2026-10-19,
  guthrie map.sl TreeNode::destroy; pinned in virtual.sl DtBase/DtDer/DtSyn).

  DISPATCH. A `self.` / `obj.` / `ptr^` virtual call loads the vptr at offset 0, GEPs the
  method's slot, loads the fn ptr, and calls indirect: desugar lowerMethodCall sets
  call->vtable_slot = g_entry_slot[id] + 1 (the +1 skips the dtor at slot 0) when the target
  is virtual and NOT bypass_virtual; codegen emitCall emits the indirect callee. So an
  override wins at runtime even through a base pointer, and an inherited method resolves to
  the base slot. `delete` of a virtual pointer dispatches the destructor through slot 0.

  VPTR STAMP — construction AND destruction, per class, inside the complete methods. The
  complete `@<Class>__$ctor` stamps the vtable at offset 0 AFTER building the base/fields (so
  each class's own ctor calls its base's complete ctor first, then overwrites with its own
  stamp) and BEFORE the user ctor body — so a virtual call inside a base ctor dispatches to the
  class UNDER CONSTRUCTION, and the most-derived vtable ends up installed. The complete
  `@<Class>__$dtor` RE-STAMPS the vtable at entry, before the user dtor body and the reverse
  field teardown, so as teardown walks toward the root the vptr "downgrades" and a virtual
  call inside a base dtor dispatches to the class UNDER DESTRUCTION — never to a more-derived
  override whose object part is already gone (the C++ rule; must be this way or a torn-down
  override runs). A virtual class ALWAYS needs-ctor/dtor (validateVirtualClass +
  widen::setSlidNeeds), so its vptr is stamped even with no user ctor/dtor — no node synthesis.

  PURE / ABSTRACT. `virtual T m(...) = delete;` is a bodyless kFunctionDecl (is_pure), exempt
  from the orphan "declared but never defined" check, a valid dispatch target (null slot), and
  makes its class ABSTRACT. Only a virtual method is pure; without
  `virtual`, `= delete` DELETES the method (DELETED METHODS below). The
  abstract-instantiation check lives at the ONE construction funnel classifyClassInit, gated
  by a `subobject` flag: a base subobject may be abstract (the concrete derived completes its
  pure slots) and a by-value FIELD is diagnosed at the class definition (classifyScope), while
  every genuine instantiation — a local, `new`, a temporary, an array/tuple element — is
  rejected uniformly.

  DELETED METHODS (2026-12-22; canon method.sl, inheritance.sl, overload_cls.sl). `= delete`
  on a method that is NOT virtual. A deleted method EXISTS — lookup finds it, and it hides
  and ranks like any other — but selecting it is an error. (An absent entry would let
  `d.m()` fall through to the base method the class just deleted, and `a = b` slice through
  a base's op=.) grammar's settleDelete splits the two meanings once `virtual` is known:
  is_pure vs is_deleted (parse::Node + Entry). No body, no symbol, never external.
    WHAT may be deleted: the class's own op= / op<-- / op<-->(Self^), or a method it
    inherits (same name, exact param types). Rules in resolve validateDeletedMethods, per
    opening: nothing to delete; also declared / defined; deleted twice; a header class's
    deletion must be in the header that declares it (an importer reads nothing else).
    Hooks and free functions cannot be deleted (settleDelete / parseFreeFunction).
    Virtual methods keep their own rules: a non-virtual delete over an inherited virtual is
    the ordinary "must be declared 'virtual'" error.
    IT PROPAGATES BY VALUE. A base or field (arrays / tuples included) that lacks a
    transfer denies it to the class, unless the class writes that operator itself.
    parse::deletedTransfer answers it and returns the hops for the notes;
    synthesizeClassTransferOps then mints the default as a DELETED entry with no node.
    Not an error by itself: a class nobody copies need not be copyable.
    HIDDEN FIELDS: an incomplete header class whose private field denies a transfer is an
    error in the completer unless the header deletes it too — an importer would call an
    operator nobody emits. A template flavor is not covered (todo.txt).
    WHERE A USE IS CAUGHT — three places, because three stages pick operators:
      classify inferMethodCall: every method call and every transfer that dispatches as
        one (classifyClassInit adds the same-class field initializer).
      desugar makeOpCall: a CHAIN. classify stamps every operator it could call; only here
        is it known which run (a live target moves the accumulator in, a fresh one doesn't).
      codegen rejectDeletedTransfer: whole tuples / arrays, walked per leaf. It reads
        ast::Tree::deleted_transfers, the finished error per (class, operator).
    A build-in-place (`C c = mk();`, a lone returned local) runs no operator, so it is legal.
    `^m` on a deleted method is rejected in resolve, ahead of "Pointers to methods".

  RULES (resolve validateVirtualClass, over ALL classes incl. re-opens): the base of a virtual
  class must be virtual; an explicitly declared dtor must be virtual; an override must be
  declared `virtual` and match the inherited return type (NO covariance); a virtual method may
  not shadow a non-virtual one (nor vice versa); a re-open may override/implement an existing
  (inherited or original) slot but may NOT add a NEW virtual method. Multiple inheritance is
  not supported.

  `virtual` MATCHES EVERYWHERE (user, 2026-11-24). Every declaration and definition of a
  member spells `virtual` or none does — the primary body, a block re-open, the out-of-line
  form, a header and its source alike. The OUT-OF-LINE spelling exists for this:
  `virtual T Class:m(...) { }` / `virtual Class:~() { }` (and bodyless declarations) at file,
  namespace and statement scope (grammar parseOutOfLineVirtual; qualified heads only — an
  unqualified one is a free function, rejected; a ctor or template method rejected as in a
  body; a namespace target rejected at relocation, "is not a method"). Relocation marks the
  node Node.out_of_line: it is a RE-OPEN spelling even when it lands in the primary's
  children — it never makes a class virtual (validateVirtualClass counts it apart, so the
  explicit-dtor rule is not tripped by it) and it is held to "no new virtual method".
  The MATCH (validateVirtualClass, before the not-virtual early return — a missing keyword
  can be exactly what makes an opening look non-virtual): a METHOD is compared against the
  earlier same-signature entries of its class's OWN frame (a class frame keeps an entry per
  declaration/definition), so a mismatched pair reports once, at the later spelling, with a
  "first declared here" note. The DESTRUCTOR is a hook, not an entry: the PRIMARY node
  compares every opening's `~` (its children + ClassInfo.pending_hooks). A virtual `~`
  spelled only outside the primary body on a class with no vptr is "may not add a virtual
  destructor" (a re-open cannot place the vptr). Canon virtual.sl (Ool/OolD, local Lv; 11
  negatives); import/library.sl's out-of-line `virtual void Animal:late_v()` now reaches
  "may not add the new virtual method".

  BYPASS. A `:` before the method is a STATIC dispatch bypass (parse.h bypass_virtual, set by
  classify qualifiedMethodReceiver): `X:m()`, `self.X:m()`, `obj.X:m()`, `A:B:X:m()` — X the
  own class or any ancestor (see INHERITANCE, "`.` SELECTS, `:` CHANGES CONTEXT"). A qualifier
  naming a class that only INHERITS the method still bypasses (to the nearest impl). A DOT
  before the method dispatches — `self.m()`, `obj.m()`, even `obj.Base.m()` through an explicit
  ancestor object (the canon's footgun).
  An UNRELATED class qualifier on a method call is REJECTED (2026-07-26; was silently
  dropped): a qualified call reaching resolveUserCall's bare-method rewrite can only name a
  class outside the self chain (the bypass claimed `Self:`/`Base:`), and the rewrite would
  discard the qualifier and rebind against the CURRENT class — the silent wrong target. The
  guard fires for `A:fm()` from an unrelated class, the expression form, file scope (was the
  leaked "Unresolved identifier '_$recv'"), and an instance-qualified unrelated FLAVOR
  (`VB<int8>:tagv()` inside a `VB<int>`-derived): "Cannot call method ... without an
  instance", note at the declaration. STATICS through the same spelling (a const, an alias,
  an enum) are untouched — they defer to the qualified-name lookup before the rewrite. Canon
  method.sl (QOut/QBad) + class.sl (the two file-scope negatives).

  DEFAULTS ACROSS AN OVERRIDE (2026-12-01). A virtual method's DEFAULT ARGUMENT is filled at the
  call site (a call-site rewrite) while the body is chosen dynamically. An override may RESTATE
  the inherited default or OMIT it (then it inherits it), never change it or add one — so the
  filled value is the same whatever the static receiver type (the C++ gotcha cannot arise).
  classify's reconcileDefaults; see readme.txt "DEFAULTS ACROSS SPELLINGS". A class returned BY
  VALUE (sret), float64, and int64 all dispatch fine.


A CLASS ACROSS TRANSLATION UNITS (landed 2026-07-16; Phase 8 slice; single-`.slh` module)

  WHERE A CLASS IS DECLARED DECIDES ITS LINKAGE. Not where it is used, not which file is being
  compiled — the declaration site alone. widen::Type::Linkage rides the class TYPE, set in
  resolve's registerClassBody (the only place that sees every opening) and read by codegen as
  the choice between three emissions:

    kInternal  the class is declared in a `.sl`. It is PRIVATE to this TU — nothing outside
               can name it, so nothing outside can call its members — and EVERY symbol it
               owns is `define internal`: the complete `@C__$ctor`/`__$dtor` (run()'s
               per-class loop; a non-opaque class has NO size symbols — its size is an
               inline llc constant), AND every member emitted through emitFunction (the
               hook impls, the transfer ops, ordinary methods — flagged ast internal_def by
               desugar's liftMember, the last place a lifted member knows its owner). This
               is a FIX, not just a policy: two unrelated `.sl` files each declaring a class
               named `Sh` emitted the same global `@Sh__$ctor__impl` / `@Sh__$copy` /
               `@Sh__method` twice and failed to link. TWO EMITTERS, ONE RULE — applying it
               at only one of them is exactly the bug, and the half that was missed is the
               half that emits most of the symbols. A FREE or NAMESPACE function follows
               the SAME rule (landed 2026-07-17): private-by-default, external only when a
               `.slh` declares it — the function-linkage detail lives in readme.txt's
               codegen entry. So liftMember's owner-linkage stamp here is AUTHORITATIVE
               over that per-function default for a class member; a namespace member is a
               free function and keeps the default.
    kDefine    the class is declared in a `.slh` AND this TU is its OWNING FILE (below). The
               owner emits the SYNTHESIZED members — complete ctor/dtor, default
               copy/move/swap, and an opaque class's `__$sizeof` word — as real external
               definitions.
    kDeclare   the class is declared in a `.slh` and this TU is not the owner. It only
               `declare`s those symbols and links to the owner's.
    kPerTU     a COMPLETE `.slh` class whose header declares no `_`/`~`: it has NO owner.
               Every TU sees its whole layout, so each defines the synthesized members
               `internal` — ON DEMAND (codegen g_on_demand): only the ones this TU
               references, because llc keeps an unreferenced function and an unused copy
               op would make every importer link-depend on whatever it calls (a field's /
               base's ops in another module). Members the author DECLARED stay external.

  THE OWNING FILE (2026-10-19) — decided by CONTENT, never by file name (resolve
  registerClassBody). The old rule — the `.sl` with the header's base name — is gone: a
  consumer that shares the stem (test/lib/string.sl) was taken for the module's source and
  emitted String's symbols, and a source that does not (lib/src/str.sl) could not own them.
    - the file that defines the class's `_` and `~` owns it. The pair is one contract, so both
      are defined in the SAME file ("The constructor and destructor of class 'X' must be
      defined in the same source file.").
    - an INCOMPLETE class's owner is also the file that CLOSES it (ClassInfo.closer): the
      closer must define both hooks ("The file that closes class 'X' must define its
      constructor and destructor.", even when the header declares neither), and a file
      that does not close it may define neither ("...must be defined in the file that
      closes it."). The closer owns even with the hooks missing, so owner-side work (the
      exported `__$sizeof` word) still happens.
    - a COMPLETE class whose header declares no `_`/`~` has no owner (kPerTU above) — including
      one DERIVING from an imported incomplete class: it is a computed-layout class, which no
      TU exports anything for (DERIVING FROM AN OPAQUE CLASS below).
    - a header TEMPLATE instance keeps the template rule: the template source defines.
  So there is no "every `.slh` requires a sibling `.sl`" any more: a header of POD classes
  needs no source at all.

  SYNTHESIZED IS THE OWNER'S; DECLARED IS ANYONE'S. A SYNTHESIZED member is emitted only by
  the owner (or per-TU for an unowned class). A DECLARED member (a method, an operator) may be
  defined in ANY ONE `.sl` — the use case is a `library.slh` declaring several classes with a
  source file each. Zero or two definitions is a LINK error, not a compile error: this
  compiler sees one TU and cannot know what the others define, and that is the same deal
  `foo()` declared in `foo.slh` already gets.

  THE HOOK BODIES ARE THE OWNER'S. The owner emits the complete `@C__$ctor`, whose body CALLS
  `@C__$ctor__impl` — and the impl is in the same file by the rule above. Type::ctor_here /
  dtor_here still carries "is the body written HERE" (as opposed to has_ctor's "does the
  class HAVE one"), and a TU emitting a complete method still `declare`s an impl it does not
  define. A hook is not a frame ENTRY at all (resolve's member loop skips `_$ctor`/`_$dtor`;
  its presence lives on the TYPE), so registerClassBody answers it, where every opening is
  visible — a hook DEF node in this tree is proof the body is ours, since a header may not
  hold a body. Canon test/import/bird.sl (it owns Animal / Bird).

  A SOURCE FILE CANNOT ADD AN IMPLICIT MEMBER TO A HEADER CLASS. The five implicitly-invoked
  members — ctor, dtor, copy, move, swap — are called WITHOUT the author naming them, off a
  declaration going out of scope, off a `=`, off a slot-wise transfer. So every importing TU
  emits those calls from the HEADER ALONE. One that exists only in some `.sl` would make that
  TU disagree, silently, with every other about what constructing or copying the class does,
  and its symbol would collide with the owner's synthesized default besides. THE BAN IS ON
  ADDING, NOT ON DEFINING — that word is load-bearing: `Animal:_() { }` in bird.sl is legal
  because `library.slh` declares `_();`. So the check asks whether the HEADER declared the
  member, never where the definition lives. Enforced in registerClassBody over every opening
  (a re-open in a `.sl` is one of the spellings that adds one), against
  parse::isImplicitMember. ONE EXCEPTION: the file that CLOSES an incomplete header class adds
  its `_`/`~` (it must — THE OWNING FILE); safe, because an importer of an opaque class calls
  the complete ctor/dtor whatever its header says. Canon test/import.

  A HEADER HOLDS DECLARATIONS ONLY — the companion rule, enforced in the PARSER because it is
  about author code; see readme.txt's grammar entry for why no later stage can ask it.

  THE VTABLE STAYS PRIVATE. It is stamped by the ctor, so only the ctor's implementation needs
  to know what it is — and that is the owner's (each TU's own, for an unowned kPerTU class).
  No `@C__$vtable` crosses a TU.

  OPAQUE CLASSES (cross-TU incomplete — LANDED). An INCOMPLETE class (trailing `...`, above)
  declared in a `.slh` is OPAQUE to an importer: it can name the class and its methods but not
  its fields, size, or offsets, because the completing fields live only in the sibling `.sl`.
  widen::Type.opaque records it, set in registerClassBody as `header_class && declared_incomplete
  && !tu_local_flavor` (ClassInfo.declared_incomplete is the PERSISTENT flag — is_open is cleared
  by the closing re-open, opaque must not be). A `.sl`-LOCAL incomplete class is never opaque: it
  is complete within its own TU, so nobody sees it incompletely.
    AN INCOMPLETE TEMPLATE IS NO MORE SPECIAL THAN AN INCOMPLETE CLASS (landed 2026-10-21). An
    AGGREGATED flavor of an incomplete header template (`Vector<int>` of `Vector<T>(...)`) is
    opaque in EVERY TU; its completer is the instantiation stage, or the template source's own
    TU for a flavor it uses itself (kDefine there), which exports the flavor's `__$sizeof` word exactly as a plain class's owner does.
    The flag rides only facts every TU computes alike — the header's `...` and the flavor's
    MODE — never "is the source loaded here": a consumer STRIPS the source's completing re-open
    FIELDS from an aggregated clone (instantiateClassTemplate, declare_only), the twin of the
    strip a plain class's completion gets, so its slot list is the header's public prefix and
    the anchored-prefix split holds. The stripped kParams are kept on
    ClassInfo.source_private_fields only so classify can still say "is private to its
    template source" (through the class or any base) instead of "has no field". The one
    exception is an INLINE-local flavor (`Vector<Pt>`, a TU-local argument —
    Entry.tu_local_instance, now stamped on the class instance too): nobody else can spell it,
    so like a `.sl`-local incomplete class it is laid out in place, never opaque.
    HISTORY: 2026-07-28 to 2026-10-21 every class-template instance was exempt ("never
    opaque") — true only because the template source was always side-loaded, so every consumer
    happened to see the completion. That made the side-load MANDATORY (measured 2026-10-14:
    gate lex's loadTemplateSource off and `Vector<float64>` reports "declared incomplete
    ('...') and never completed"). With aggregated flavors opaque that is no longer so, and
    the load is AUTHOR-DIRECTED since the same day: `import+` loads the source (for an
    instance over a locally defined private class), plain `import` never does — readme.txt
    TEMPLATES, THE SOURCE IS THE AUTHOR'S CALL; design record plan-template.txt. The import-leak fix of 2026-10-14 (THE VISIBILITY RULE,
    readme.txt TEMPLATES) SCOPED the names a loaded source brings in; it stands unchanged.
    Canon test/template complete.sl (the c-rows: locals, a global, sizeof, by-value
    embedding, new / array / tuple, a flavor of a flavor, the inline-local Vector<Pt>, a local
    class deriving from an aggregated flavor) and test/import tmpl_test.sl / tmpl_test2.sl.
    Opaque changes three things — its size is a
  WORD the completer exports, its construction is SPLIT across the seam, and its
  layout-needing uses either COMPUTE by convention or are REJECTED in an importer.
    SIZE (a LAYOUT WORD since 2026-10-21; an absolute symbol 2026-07-29..10-21; before that an
    external `__$sizeof()` FUNCTION; ONE size since 2026-10-14, see SIZEOF IS THE ELEMENT STRIDE
    below). The completer exports `@C__$sizeof`, an i64 GLOBAL holding the size ROUNDED UP to
    widen::kOpaqueAlign (8). An importer declares `external global i64` and LOADS it — marked
    `!invariant.load` everywhere except inside `main` and a layout init, so LLVM may merge and
    hoist the loads. Two kinds of completer:
      FOLDABLE — every field static in the completer: the word is constant data,
        `constant i64 ptrtoint (getelementptr ({ [0 x <8 x i8>], <struct> }, null, 1))` — the
        zero-length vector carries the alignment and no size, so llc does the rounding.
      OWNER-COMPUTED (widen::slidOwnerComputed: opaque, not kDeclare, slidSlotsDynamic) — a
        (hidden) field embeds another module's size (an imported opaque class, a computed-
        layout class, an opaque base). Not even the completer can fold it: the value is
        `constant + another module's word`, which no ELF symbol or relocation can hold. So the
        completer lays the class out by the computed-layout CONVENTION too (its own storage is
        the `{ i8 }` placeholder) and emits the word ZERO, filled by this module's
        `@__$layout_init` — an `i1` function that recomputes every such word
        (widen::layoutOwnSizeExpr) and reports whether any changed — registered as a pointer in
        the `slids_layout` section.
    THE LAYOUT PREAMBLE. `main`'s first instruction calls `@__$layout_run` (then
    slids:memory:init — readme.txt kNewExpr, THE MEMORY MANAGER) (emitted only in the
    TU that defines main): it walks `__start_slids_layout .. __stop_slids_layout` (linker-
    provided, declared extern_weak so a program with no inits links) calling every init, and
    repeats until a pass changes nothing — a word may be built from another module's computed
    word and the section order is the linker's, so it is a fixpoint, bounded by the depth of the
    opaque-in-opaque chain. This is sound because slids GLOBALS CONSTRUCT LAZILY, INSIDE main
    (readme.txt GLOBALS): no slids code runs before the preamble. KNOWN GAP: a program whose
    `main` is C/C++ never runs it. Ruled out on the way (2026-10-21): a linker-COMPUTED symbol
    (`--defsym` / linker-script `"C__$sizeof" = ABSOLUTE(...)`) — GNU ld 2.46 under PIE makes it
    image-base-relative (the GOT load is relaxed to `lea sym(%rip)`), so the program reads an
    address; and a function per size (sound, but a call per use).
    An importer must never compute the size from its own (placeholder `{ i8 }`) view — every
    opaque local allocas `i8, i64 <value>, align kOpaqueAlign` (codegen's entry-block hoist), and
    `new C` sizes the malloc the same way. A NON-opaque class exports no size at all — its size
    is asked per-TU as an inline llc constant (emitSizeValue).

    SIZEOF IS THE ELEMENT STRIDE (LANDED 2026-10-14). `sizeof(T)` returns the number an array of
    T strides by, so `sizeof(arr) == n * sizeof(arr[0])` — class elements included. The reason is
    the hand-rolled container: lib/hdr/vector.sl allocates `sizeof(T) * n` bytes
    (`new int8[byte_size]`) and then indexes through `T[]`, which steps through emitElemAddr at
    the convention stride. The two must be the SAME NUMBER or every such container writes past
    its buffer. They agreed for a statically sized T and could never agree for a dynamically
    sized one, so `Vector<String>` allocated 24 bytes per element and indexed at 32 — a live
    overrun, invisible only because nothing in the tree instantiated a Vector of an opaque class.
    That is why there is now ONE size per class instead of a true `__$sizeof` plus a rounded
    `__$size16`: `sizeof` read the true one while every index path strode the rounded one.
    vector.sl needed NO edit — it was already written to the invariant.
    Lowering: classify rewrites `sizeof(C)` to the `<Name>__$sizeof` call SHAPE with the handle
    in param_types[0] (a class's size is not a constant of that stage — llc owns the layout), and
    codegen answers it with `emitSizeValue(T, sizeIsDynamic(T))` — the same expression the
    iterator-difference divisor uses. A TUPLE or ARRAY carrying a class routes the same way under
    a `$agg__$sizeof` marker; before that, `sizeof` of any class array was REJECTED, because
    typeByteSize answers -1 for such an aggregate and the rewrite only accepted a kSlid. Still
    open: a class-array TYPE spelling (`sizeof(Point[2])`) and a tuple-type spelling
    (`sizeof((int, Point))`) fail in the GRAMMAR — an identifier in a sizeof operand parses as an
    expression — so only declared array variables work. Canon test/misc/sizeof.sl: `clsarr=` (a
    hook-free `Pod`) and `opqarr=` (String, opaque, completed in another TU).

    kOpaqueAlign IS THE LANGUAGE'S MAXIMUM ALIGNMENT, and it is 8 (was 16 until 2026-10-14). The
    convention needs ONE universal alignment >= the alignment of every type, so that a dynamic
    leaf's size is a multiple of it and the constant part can absorb ALL rounding without a
    link-time round. It does not need to be the platform maximum. widen's typeByteAlign tops out
    at 8 — pointer / iterator / anyptr are 8, a primitive is bits/8, and there is no 128-bit or
    vector form — so 8 is a TIGHT bound. Two consequences. It costs nothing: a dynamic field's
    bump to 8 is no bump at all beside an i64 or a pointer, so a computed layout comes out
    BYTE-IDENTICAL to the natural one and `String` rounds 24 -> 24. And being tight it is
    load-bearing: adding an int128 / float128 / SIMD primitive without raising it would
    mis-place every computed layout SILENTLY, so widen::typeSelfTest now checks kOpaqueAlign
    against the alignment of every round-trip spelling and fails loudly instead.
    CONSTRUCTION IS DIVIDED BETWEEN TWO SITES, and this is the whole feature: the PUBLIC fields
    (any before the `...`) are filled at the call site as usual; the HIDDEN fields are filled by
    the class's OWN ctor.
    THE ANCHORED PREFIX (LANDED 2026-10-15) is the number that division rides on. `k` = the
    leading fields declared in the HEADER, before the first one the completing re-open supplied.
    THE SITE FILLS [0, k) AND @C__$ctor FILLS [k, n), and the hooks then see every field
    initialized — so `Hyb h(10)` places the 10 before the hook runs, in any TU. The split is a
    property of the HEADER, never of the viewer, which is what lets ONE exported symbol carry
    it: an importer's whole field list IS the prefix (its completion was stripped), and the
    completer counts the leading run whose kParam sits in the imported header
    (resolve::anchoredPrefixCount; a field from a loaded TEMPLATE SOURCE ends the run too —
    in the stage the source is imported, and without that stop a stage-built Grow<int64>
    ctor skipped the source-private field defaults). The PREFIX is placeable in every TU for the same reason it
    is a PREFIX — nothing hidden precedes it, so its offsets follow from the visible types
    alone, which is the fact the field WRITE (`Hyb h; h.pub_ = 10;`) already relied on.
    WHAT THE SITE OWNS, IT OWNS EVERYWHERE, because the site is the only place that holds
    VALUES: a local with or without a list, a heap `new`, an array element, an EMBEDDED one
    (the enclosing site fills through the computed layout — so an opaque slot is only PARTLY
    ctor-owned now, slotCtorOwned), and a GLOBAL's first-touch thunk. All six are pinned in
    test/import (tmpl_test's Hybrid rows + Hyhold + hyg; consumer's Hyb rows), and pinned in
    the IR, not only in the goldens — this bug's whole history is "emitted IR identical to the
    default case, no diagnostic".
    THE BOUND IS A NODE FLAG, not a second funnel: parse/ast `fill_from_slot`, stamped by
    resolve on @C__$ctor's synthesized placement-new and honoured by emitTupleFromTuple's loop
    start. A PARTIAL fill can never be a whole-value store — in the COMPLETER the class has a
    static layout, so the construction took the `insertvalue` + one `store` path and wrote
    `{ 0, 37 }` straight over the site's `a = 1`; emitInitFill now forces slot-wise whenever
    the bound is nonzero. BEFORE 2026-10-15 the initializer forms were REFUSED instead, because
    an importer's site emitted no field fill at all and the list was accepted and then
    DISCARDED (`Hyb h(10)` emitted IR identical to `Hyb h;`); nothing had caught that because
    no opaque class in the tree had a public prefix until Hyb (the only `(field, ..., )`
    anywhere was Part<T>, a template, which is never opaque).
    Two symbols carry the split:
      @C__$ctor  (external) is the COMPLETE ctor an importer calls. It default-constructs
                 everything PAST THE ANCHORED PREFIX — each such field to its author default,
                 else ZERO, recursing into class / array / tuple fields exactly as a normal
                 `C c;` site does — then runs the hooks. For an ALL-private class (k == 0) that
                 is still the whole object, which is why nothing about String changed. It is SYNTHESIZED in resolve (synthesizeOpaqueCtor, at the resolveScopeBodies
                 choke point, only for kDefine) as a real method whose body is a PLACEMENT NEW into
                 the receiver pointer: `void _(C^ _$recv){ void^ _p = _$recv; _p = new(_p) C; }`.
                 That reuses THE construction funnel wholesale (classifyClassInit fills the defaults
                 / zeros / recursion; emitConstructHooks runs the hooks) — nothing is re-derived by
                 hand. Its emitted symbol is forced to `<C>__$ctor` (desugar renames `_$octor`; the
                 ast.complete_ctor flag tells emitSymbol to skip the `__impl` suffix it adds to a
                 user `_$ctor` body).
      @C__$pctor (internal) is that hook body ALONE (emitClassCtorBody: field/base ctors + vtable
                 stamp + `@C__$ctor__impl`). A same-TU (known-layout) construction fills the fields
                 at the site and calls `@C__$pctor` DIRECTLY, skipping the default-fill; the
                 placement-new inside `@C__$ctor` dispatches its hook phase here too. So
                 emitConstructHooks routes an opaque class AT A SITE by TU ROLE: kDeclare →
                 `@C__$ctor`, kDefine → `@C__$pctor`. INSIDE another class's complete ctor body
                 the role split does not apply — see CTOR-OWNED SLOTS under COMPUTED LAYOUT.
    DESTRUCTION is uniform — both TUs call `@C__$dtor` (no default-fill counterpart needed). A
    POD opaque class (no hooks) STILL emits/declares both `@C__$ctor` and `@C__$dtor` and STILL
    routes construction/destruction through them: emitConstructed / emitDestructHooks gate on
    `typeNeedsHook || slidOpaque`, because the "trivial class, do nothing" shortcut would leave an
    importer reading fields it cannot see. Canon test/import Flat.
    EMBEDDING ONE BY VALUE — a class field, an array element (incl. an array FIELD), a tuple slot,
    a bare local array — is LEGAL since 2026-07-29: the container gets a COMPUTED LAYOUT (next
    section); a GLOBAL of one is LEGAL since 2026-09-16 (a pointer slot filled by the first-
    touch thunk with a heap object — readme.txt GLOBALS, "A RUNTIME-SIZED GLOBAL LIVES ON THE
    HEAP"). WHAT REMAINS REJECTED: a BY-VALUE parameter (the standing
    non-primitive munge rule — no opaque dispensation); reaching a hidden field or passing a
    construction initializer past the anchored prefix (the importer sees no such field). A
    hidden field embedding ANOTHER module's size is LEGAL since 2026-10-21 (OWNER-COMPUTED,
    above; it was rejected by checkOpaqueExportFoldable while the export had to fold).
    Canon test/import Rope (str_ + tag_), Mix (every field kind: default, no-default→0, recursive
    class field, array, exercised through getters), Flat (POD), and Pack (extra.slh/extra.sl —
    the owner-computed pin: hidden Rope + hidden computed-layout LPack + a field past both, read
    back by consumer.sl through the preamble-filled word; a local, an array, an embedding).

  DERIVING FROM AN OPAQUE CLASS (LANDED; a COMPUTED layout since 2026-10-21). `Base : Derived`
  where Base is an imported incomplete class. The base sub-object KEEPS SLOT 0 — every upcast
  stays a no-op, and that is exactly why the base stays first — but its size is known only to
  the completer, so the derived class's OWN field offsets are not compile-time constants. That
  is precisely a class with an opaque FIELD at slot 0, so a derived class that is complete in its
  header is simply a COMPUTED-layout class (next section) in every TU — including the base's own
  completer — laid out by the convention off the base's `__$sizeof` word. Nothing is exported
  for it; it takes initializer lists (the site places its own fields, the base routes through
  the base's split ctor like any opaque slot); it may be kPerTU, `.sl`-local, embedded, `new`'d,
  a global. A derived class that is itself incomplete is opaque by its OWN `...` (and, its base
  being dynamic, owner-computed in its completer).
    STILL REJECTED: a VIRTUAL class over an opaque base (checkOpaqueBaseVirtual — the base
    occupies the slot the vptr needs, and the base's own vptr is hidden besides). The check walks
    the BASE CHAIN for an opaque class, bounded — never through slots: it runs before the
    by-value cycle check, so `Selfie : Selfie` is still live there (canon test/class
    inheritance.sl's cycle negatives).
    HISTORY: 2026-07-21..10-21 this was a separate RUNTIME LAYOUT — a widen::Type.runtime_layout
    flag (propagateRuntimeLayout, implying opaque), per-slot `@C__$off<k>` exports, default-
    construction only in an importer, a mandatory owner (`_(); ~();`), and local classes
    rejected. It predated computed layout by eight days and was never revisited; all of it is
    gone.
    Canon test/import Tagged (own fields read and written by the convention then read back
    through a method the SIBLING compiled — if the two TUs disagreed the write and the read would
    pass each other; base methods on a derived receiver, a base field read by a derived method,
    the upcast, `new`, copy/move/swap/assign, an initializer `Tagged ti(1, '?')`), PDer (tmpl_lib —
    over an opaque template FLAVOR, `PDer pd = (1, 2)` / `PDer pe(,6)` with the private `sec_`
    mid-layout), and test/template complete.sl VDer (a `.sl`-local class over `Vector<int>`).

  COMPUTED LAYOUT — embedding an opaque class BY VALUE (LANDED 2026-07-29).
    A class (or tuple, or array) embedding an imported incomplete class by value is legal: a
    class field, an array element (incl. an array FIELD — `Rope rs_[2]`), a tuple slot, a bare
    local array. No TU can fold such a layout (the field list is visible everywhere, the
    embedded size lives in another module), and no TU needs to: every TU lays it out by ONE
    CONVENTION, and every layout fact reduces to `constant + Σ mult·size(opaque leaf)` — no
    cache, no lazy filler, no per-class table (the earlier cached-`__$layout()` plan is dead).
    THE PREDICATES (widen, pure structural queries — the inert computed_layout FLAG was
    deleted). sizeIsDynamic(T): T's storage embeds an opaque class by value at any depth; the
    opaque flag is universal and the walk never descends into an opaque class's (per-TU) slots,
    so every TU classifies identically — that universality is what lets two TUs agree on a
    layout neither can fold. slidComputedLayout(C) = class, not opaque, sizeIsDynamic.
    slidSlotsDynamic(C) = C's OWN slots (the ones this TU sees) embed a dynamic size — THE
    predicate for convention addressing, for every class kind: a computed class, an
    owner-computed opaque class in its completer, and an importer's opaque class whose PUBLIC
    prefix is dynamic. The convention is POSITIONAL (slot k's offset depends only on slots
    [0,k)), so an importer's prefix offsets equal the completer's with nothing exported.
    staticByteSize/staticByteAlign: numeric layout for STATIC types incl. classes (natural
    alignment, padding, empty class = 1) — deterministic x86-64 struct rules, needed to place a
    static field numerically inside a convention layout.
    THE CONVENTION (widen::layoutSlotOffset / layoutSizeExpr → LayoutExpr {cst, (leaf, mult)}).
    Walk the slots in declared order: a static field at its natural offset/size; a DYNAMIC field
    at widen::kOpaqueAlign (8, the alignment every opaque alloca already uses) with size
    round_up(size, 8) — the completer-exported `@C__$sizeof` word, pre-rounded. Every symbolic term is a kOpaqueAlign-multiple, so ALL alignment rounding folds
    into the constant part; a computed sub-class expands structurally (its fields are visible), so
    terms only ever name opaque leaves; an array multiplies its element expression. Total size
    rounds to kOpaqueAlign. codegen materializes a LayoutExpr (emitLayoutValue
    / emitSizeValue): no terms → a literal; otherwise one load per leaf word (emitLayoutWord)
    and a short add/mul instruction sequence. (Measured 2026-10-21, when the leaves were still
    absolute symbols: the linker patched the symbol into an immediate but never folded the
    `+ cst` — llc keeps the addend as its own add/lea — so a leaf was never a single
    relocation-folded value even then.)
    ONE ADDRESS FUNNEL. emitSlotAddr (slots: static struct GEP / convention byte GEP when
    slidSlotsDynamic) and emitElemAddr (elements: typed GEP / byte GEP at the rounded-size
    stride, which since 2026-10-14 is also exactly what `sizeof` reports)
    are the ONLY slot/element address emitters — emitElementAddr, the read-side kIndexExpr, the
    hook walks, the aggregate transfer/swap/null/bump walks, the tuple/array fill bridges, AND
    (2026-08-04) ITERATOR STEPS — emitBinary's `iter ± int`, the read-side `iter[i]` arm, and
    the `++`/`--` leaf bump all step through emitElemAddr, and the `iter - iter` difference
    divides by the matching stride via emitSizeValue (static: the LLVM type's size, which also
    unbroke class-element differences from the old scalar-only divisor; dynamic: the rounded
    `@C__$sizeof`) — all
    route through them, so a read and a write can never land on different bytes and `p + i`
    always agrees with `^arr[i]`. Before the funnel took the iterator steps, each GEP'd the
    element's LLVM type — for an opaque element the `{ i8 }` placeholder, ONE byte — the
    aggregated `Vector<Cluster>` op[]/end/next bug (guthrie). llvmForRef
    lowers every convention-laid-out type (computed class ANYWHERE — even the TU that completes
    the leaf — and any dynamic tuple/array) to the `{ i8 }` placeholder; codegen's
    dynamicStorage() mirrors that and switches allocas (locals, sret temps, discarded-call slots)
    to `alloca i8, i64 <size value>, align kOpaqueAlign`. The one non-uniform case stays
    deliberate: a bare opaque class whose fields are all static is the real struct in its
    COMPLETER (its interior is single-TU by construction); an owner-computed one is not.
    ROUTED OBLIGATIONS. An opaque-bearing value is ALWAYS constructed/destroyed through the
    routed chain, hooks or not (the POD-opaque rule extended): fieldContributesNeed counts an
    opaque field as contributing BOTH needs, and every gate (emitConstructed, the slot/element
    hook walks, delete) asks `typeNeedsHook || sizeIsDynamic`.
    CTOR-OWNED SLOTS (the seam bug this landing hit). A class's complete ctor `@C__$ctor` is ONE
    symbol shared by every TU, and no site fill precedes it — so inside its BODY an opaque slot
    must be COMPLETELY constructed (`@Op__$ctor`: default-fill + hooks), never the role-split
    `$pctor` a site walk uses (emitConstructHooks' in_ctor_body flag, threaded from
    emitClassCtorBody). Correspondingly the SITE fill of a computed class SKIPS its ctor-owned
    slots (a direct opaque slot, an array-of-opaque slot — slotCtorOwned in emitTupleFromTuple)
    in EVERY TU: the completer's site fill would be clobbered by that very refill, and an
    importer's can't fill them at all. KNOWN CORNER: a completer-side construction list that
    passes an EXPLICIT initializer for opaque content nested deeper (a tuple slot mixing opaque
    and static, inside a computed class) is refilled to defaults rather than rejected.
    STILL REJECTED: by-value parameters (the standing rule). LEGAL since 2026-09-16: `new C[n]`
    of a runtime-sized
    element (the heap twin of the local array — see NEW T[n] under the class-operator chains
    above) and a GLOBAL of a runtime-sized type (a pointer slot + a heap object built on first
    touch — readme.txt GLOBALS).
    FIELD ORDER IS NOT SPEC'D, so a later pass may still REORDER statics first to maximize the
    constant-offset prefix — now purely a micro-optimization (fewer symbolic terms), not a
    correctness lever.
    Canon test/import: Sack/Duo/Trio/TCase/MCase (consumer-local embeddings: single leaf,
    multi-term, array field, derived-from-opaque leaf, deep-hidden leaf), Crate (a HEADER class
    embedding Rope — the seam test: a direct consumer write read back by a sibling-compiled
    method and vice versa, plus the completer-side half in library.sl), the local array + tuple
    slot, transfers, `new`, and the sizeof relations.

  OPEN. cross-TU globals (LANDED — see readme.txt); multi-header modules. (Overloads across a
  `.slh` now LINK — every function/method mangles to an Itanium `_Z...` symbol off its signature,
  not a per-TU entry id; see readme.txt's desugar entry.)
