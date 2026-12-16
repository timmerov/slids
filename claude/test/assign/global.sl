/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test implementation of global variables.

the long form is slids-like syntax.

    global name ( decls ) { code }

the name is optional.
the declaration list may be empty.
the code block may be empty.
global slids stack with others with the same name.
global variables may be added at will.

there is no need for incomplete/closing syntax.

the recommended naming convention is tbd.
currently, going with a single lowercase word.

ctor/dtor appear together or not at all.
they are called at begin/end of scope.
the design is for ctor/dtor to be called once each.
but see below for caveat.
global slids without ctor/dtor are statically allocated.
global slids with ctor/dtor are lazy constructed.
a sentinel is invisibly added
the first time any variable of the global slid is accessed,
the sentinel is set, the ctor is called, and the dtor is
registered. see below.

as with class fields, global variables must be initialized
to a foldable constant expression.
the type of a global variable may be inferred from its initializer.

like namespaces, globals are accessed using the name of
the global namespace as a qualifier.

name collisions within a single name space are detected
at compile time for intra- file collisions and at link
time for inter- file collisions.

globals declared within a class inherit the class name
as its namespace.
they are visible outside the class.

globals declared within a function or method are only
visible within that scope.

global dtors are called in the reverse order the global
ctors were called at runtime.
the contract is lazy instantiation.
the author may make construction eager for globals where order
matters ie if global.a_ must exist before global.b_ can
be instantiated, then the author "touches" a_ then b_.
this ensures b_'s dtor will be called before a_'s dtor.

examples:

static allocated global:

    global simple(
        garage_ = false
    ) {
    }

lazy allocated group of globals that share the same sentinel:
the ctor will be called on first access to any of the
declared variables.

    global parts(
        wheels_ = 0,
        doors_ = 0,
        seats_ = 0,
        Contents^ trunk_ = nullptr
    ) {
        _() {
            trunk_ = new Contents;
        }
        ~() {
            delete trunk_;
        }
    }

global variables within a class:

    Contents() {
        global (count_ = 0) { }
        global friend(spare_ = true) { }
        _() { }
        ~() { }
    }

    int main() {
        n = Contents:count_;
        sp = Contents:friend:spare_;
        return 0;
    }

global variable within a function or method:

    void foo() {
        global bool inited_ = false;
        if (inited_ == false) {
            inited_  = true;
        }
    }

    int main() {
        /* compile error. out of scope. */
        // inited_ = false;
        // foo:inited_ = true;
        return 0;
    }

globals may be shadowed by local variables.
use :: to access the global variable.

    global int x_ = 42;
    int32 main() {
        int x_ = 37;
        print(x_);    // prints 37
        print(::x_);  // prints 42
    }

global scope exists inside main code body.
typical usage:

    int32 main() {
        global;
        simple:garage_ = 42;
        return 0;
    }

customized usage:

    int32 main() {
        /* compile error: outside global scope. */
        // parts:wheels_ = 37;

        /* before globals. */
        {
            global;
            /* ctor is called */
            parts:doors_ = 17;

            /* compile error: double instantiation. */
            // global;
        }
        /* after globals. */

        /* compile error: outside global scope. */
        // parts:seats_ = 24;

        return 0;
    }

blech! right?
there are short forms that desugar to the long form.
in words, a bare global variable declared at any scope
goes in the unnamed global name space and is
static initialized.

at global scope:

    int x_ = 0; -->
    global int x_ = 0;  -->
    global (int x_ = 0) { }

within any code block:

    global int x_ = 0;  -->
    global (int x_ = 0) { }

as with the long form, global variables must be initialized
to a foldable constant expression.

if the special slid function main does not explicitly
instantiate global, then the compiler will automagically
insert it for you.

    int main() {
        return 0;
    }

desugars to:

    int main() {
        global;
        return 0;
    }

for normal usage, global management is invisible.

    global x_ = 0;
    int main() {
        return x_;
    }

notes:

i use the phrase "statically allocated" to mean as viewed
by the author.
the actual implementation is up to the compiler.
global variables that don't need special handling may be
initialized before main.
global variables that do need speical handling because
they are a class with a ctor/dtor must be lazy allocated.

globals declared in a .sl source file are local to the file.
globals declared in a .slh header file are visible to all other
linked files.

currently only compiling a single file is supported.

future work supports declaring globals within templates.
templates are compiled during the pre-link phase.
so they can't easily defer dtor registration et al
to the pre-link phase.

future work supports threads:
reference globals in the main process thread:
    global.default
reference globals specific to each thread:
    global.self
global desugars to global.self, not global.default.
despite the name.
the technique also applies to new.
allocate memory in a lock protected heap:
    new.default
allocate memory in an unprotected heap:
    new.self
again oddly, the default is .self, not .default.
global.default and global.self auto added to main.

under the hood:
main instantiates global.
global ctor has nothing to do other than maybe
initialize the variables.
global dtor calls some __$global_dtor_all function.
every compiled file adds some code tbd to a file's
instantiation output file - possibly the same file
used to instantiate templates - tbd.
the pre-linker aggregates the inst files.
checks for collisions.
creates space for all possible dtors.
when a ctor is called, and there is a non-empty dtor,
then the dtor is added to the pre-linker's dtor list.
then builds the dtor_all function that calls
all of the registered global dtor's in reverse order.
*/

/*
claude says:

STAGE 1 (file-scope scalar globals) — exercised below:
  - the `global` SHORT form, explicit type AND inferred-from-initializer
  - read, write, compound update
  - the `::` unnamed-global qualifier, and a local variable SHADOWING a global
  - NAMED groups (`global name(decls){}`) reached qualified as `name:member`
  - STACKING: a group re-declared merges into the one namespace
  - int / bool / float64 scalars

STAGE 2 (lazy groups) — exercised below:
  - a group WITH a ctor/dtor is LAZILY constructed on FIRST access (a sentinel gate);
    the ctor runs exactly once, no matter how many times a member is touched
  - a lazy group that is NEVER accessed is neither constructed nor destroyed
  - dtors run at program exit in REVERSE construction order (a ctor that touches
    another group nests it, so the inner group is torn down first)
  - the ctor/dtor pairing rule (both or neither) is enforced (a negative, elsewhere)

NESTING — a global is a scope member like a const/alias/enum: it takes the enclosing
scope's namespace, with no bespoke logic (the same registerScopeNames path). Exercised:
  - a global in a NAMESPACE, reached `Ns:member`
  - a global in a CLASS, reached `Class:member` (visible outside the class)
  (Both static and lazy nest; a lazy class group is `Crate:cargo` in the v1 reference.)

THE `global;` SCOPE STATEMENT — opens the global lifetime for its enclosing scope; at
that scope's exit the lazy-global dtor registry runs. Auto-inserted at the top of `main`
when omitted (so the lifetime spans all of main); may be spelled explicitly (below), and
placed in a nested block to scope teardown earlier. It may appear only in `main`.

FUNCTION / METHOD-INTERNAL globals — a block-scope `global [Type] name = init;` is a
SCOPED STATIC: one persistent storage cell, static-initialized, reached BARE inside its
function/method body and invisible outside (a function is not a namespace). Two bodies'
same-named internal globals are independent. Exercised below (`tick`, `Counter:bump`).
A block-scope GROUP works the same way with no special casing — a group is a namespace,
and namespaces nest in functions, so `global (…){…}` / `global name(…){…}` inside a
function gives function-internal statics with a shared lazy lifetime (`taggify` below).

BARE form — at namespace / file scope (where there are no statements) the `global`
keyword is optional: a plain var-decl IS a global (`int x = 0;` desugars to `global int
x = 0;`), typed or inferred, nesting into its scope's namespace like the keyword form.
This holds for a NON-scalar type too — an array (`a[N]`) and a tuple `(T0,T1) t` — not
just a scalar (the file-scope var-vs-function lookahead now recognizes the full type
grammar, not only `Type name`; a type-first SIZED `int[N] a` is recognized as a decl and
then rejected with the proper "size belongs on the name" message rather than "Expected
'('"). In a CODE BLOCK the keyword stays required (no keyword = a local). Exercised below
(`bare_`, `loose_`, `barr_`, `btup_`, `Space:height_`), plus the type-first negative.

ANONYMOUS group — `global (a=…, b=…) {…}`: its members promote into the ENCLOSING
scope (bare / `::` at file scope, `Enclosing:member` in a namespace/class), NOT under a
group name. It is the canonical long form the short/bare spellings desugar to. Resolve
dissolves it into bare members, so no group qualifier exists. A STATIC anon group (empty
body) is just N bare globals (`anon_p_`/`anon_q_`, `Space:depth_`). A LAZY anon group
(with `_()`/`~()`) also dissolves — its members go bare and its ctor/dtor move into a
GENERATED plain namespace of the enclosing scope (whose bodies resolve the members bare
up the frame chain), rejoined into one shared lazy lifetime; construction/teardown
behave exactly like a named lazy group. Works at file / namespace / CLASS scope alike
(`tank_` at file scope, `Bin:fill_` in a class), LIFO with the named groups.

COMPOUND globals (array / tuple / class, and any aggregate containing a class) are
LAZY — the all-compound-lazy policy: storage is a zero-init `@`-global, and codegen
synthesizes a ctor (fills the array/tuple init or the class construction args + field
defaults, then fires the ctors on first touch) and, for a class-containing type, a dtor
(at program exit, LIFO). This reuses the whole lazy-group machinery (sentinel / touch /
registry). Scalars keep their static constant init. Construction with args is ordinary
field-fill (there are no separate ctor parameters), so a class global takes its fields as
DATA: `global Widget w(42)`, or the same fill written `= 42` / `= (7, 9)`. A CONSTRUCTION
EXPRESSION is not data — `global Widget w = Widget(42)` is a compile error, unlike the
local form. Exercised below (`grid_`, `combo_`, `w_`).

CLASS-TYPED MEMBERS IN A GROUP — a group (named or anon) whose members are BY-VALUE
class values. The group's single first-touch gate constructs EVERY compound member (in
declaration order) then runs the user `_()` if present; on teardown it runs the user
`~()` then destructs the members in reverse. So touching ONE member constructs the WHOLE
group as a unit — true even for a group with NO user ctor/dtor (a hook-less group is
still one group with one shared gate). The synth group ctor/dtor thunks share the exact
per-global construct/destruct path with the lone-compound case. All four forms are
exercised below (`crate`/`bundle` named, two anon groups; with and without hooks). A
foldable scalar member stays static; a class member always rides the gate.

Deeper group-member coverage (`mix1`/`mix2` … `trio`): MIXED scalar+class members (a
hook-less group leaves a foldable scalar static; a hook forces every member onto the
gate); an INLINE array-of-class member and a NESTED class-field member (element-/field-
wise construction); a non-class aggregate member (`aggregate && init`, a ctor with no
dtor thunk); a NEVER-touched class group (the gate suppresses construction entirely);
touching a NON-FIRST member (construction stays in declaration order); a user ctor/dtor
that READS a member (members are live before the ctor / during the dtor); class-member
groups nested in a namespace / class / function; cross-group nesting (LIFO teardown);
and 1- and 3-member arity.

ADDRESS-OF a global + METHOD CALL on a global object — taking a global's address (`^g`,
`^garr[i]`) and calling a method on a global object (`obj.m()`, whose receiver is passed
as `^obj`) both go through `^`. Every `^`-of-a-variable now accepts a global (resolve's
addressability gate accepts kGlobalVar — the addressable set is exactly kLocalVar +
kGlobalVar), AND — the subtle part — `^` of a LAZY global fires its first-access
construction gate, so a method call on a global class object CONSTRUCTS it before the
method runs. (Previously the receiver skipped the gate, so the object stayed zero-init and
the first field read re-ran the ctor, wiping the method's mutations.) Exercised below:
`dial_` (method call is the first access), `^knob_` (lazy addr-of is the first access),
`^addr_` (scalar write-through), `^grid_[2]` (array element).

Globals are now complete across every scope (file / namespace / class / function) and
every type (scalar / array / tuple / class). Nothing is deferred.
*/

/* SHORT form — explicit type and inferred type, across scalar kinds. */
import slids.string;
alias slids;

global int shots_ = 42;
global tally_ = 0;            /* type inferred: int */
global bool ready_ = false;
global float64 ratio_ = 2.5;

/* SCALAR-KIND breadth + a const-substituted init: a const folds into a global's
   initializer (globals themselves are never substituted, so `shots_ + 1` below is
   the negative), and float32 / int64 / char globals ride the same static path. */
const int kBonus = 5;
global int fromconst_ = kBonus + 3;   /* const substitutes -> folds to 8 */
global float32 f32_ = 1.5;
global int64 big_ = 5000000000;
global char ch_ = 'A';

/* ENUM-typed global — an enum value is a foldable constant, so it initializes a
   static global just like any scalar. */
enum Hue ( kRed = 0, kGreen = 1, kBlue = 2 );
global Hue hue_ = Hue:kGreen;

/* BARE form — at file scope the `global` keyword is optional: a plain var-decl IS a
   global (`int x = 0;` desugars to `global int x = 0;`). Typed and inferred. */
int bare_ = 100;
loose_ = 7;                  /* bare + inferred type: int */

/* BARE non-scalar globals — the keyword is optional for an ARRAY (`a[N]`) and a TUPLE
   too, not just a scalar. (Compound -> lazy, like their `global`-keyword twins.) A
   type-first SIZED array `int[N] a` is still rejected — with the helpful "size belongs
   on the name" message, not the old confusing "Expected '('" — see the negative below. */
int barr_[3] = (4, 5, 6);       /* bare postfix array */
(int, bool) btup_ = (3, true);  /* bare tuple */

/* ANONYMOUS group (empty body) — the canonical long form: its members promote into
   the ENCLOSING scope, reached bare / via `::` at file scope (no group qualifier). */
global (
    anon_p_ = 11,
    anon_q_ = 22
) { }

/* COMPOUND globals (array / tuple / class) are LAZY: zero-init storage + a synthesized
   ctor that fills them on first touch (and, for a class, a synthesized dtor at exit). */
global int grid_[3] = (10, 20, 30);       /* array, constant init */
global (int, bool) combo_ = (7, true);    /* tuple, constant init */
global char greet_[6] = "hello";          /* a string literal IS a constant
                                             (canon 2026-07-24); the ARRAY
                                             global form. */
/* a global array's SIZE may name a constant (and a constant expression). */
const intptr kGlobDim = 4;
global int sized_[kGlobDim * 2];

/* NAMED group — members reached as `garage:<member>`. */
global garage(
    cars_ = 2,
    open_ = true
) { }

/* STACKING — `garage` re-declared; both openings share one namespace. */
global garage(
    lifts_ = 1
) { }

/* LAZY group — the ctor runs on FIRST access, the dtor at program exit. */
global depot(
    stock_ = 0
) {
    _() { stock_ = 50; println(String + "depot:ctor"); }
    ~() { println(String + "depot:dtor"); }
}

/* A lazy group NEVER accessed: neither its ctor nor its dtor may run. */
global unused(
    z_ = 0
) {
    _() { println(String + "unused:ctor"); }
    ~() { println(String + "unused:dtor"); }
}

/* Reverse construction order: `front`'s ctor touches `back`, so `back` is built
   DURING front's ctor -> back's dtor runs BEFORE front's dtor (LIFO teardown). */
global front(
    a_ = 0
) {
    _() { println(String + "front:ctor"); back:b_ = 9; }
    ~() { println(String + "front:dtor"); }
}
global back(
    b_ = 0
) {
    _() { println(String + "back:ctor"); }
    ~() { println(String + "back:dtor"); }
}

/* DEEPER reverse-order teardown (beyond front->back's two levels): a 3-level lazy
   chain. lvl1's ctor touches lvl2, whose ctor touches lvl3 — so construction is
   lvl1 -> lvl2 -> lvl3 and teardown is lvl3 -> lvl2 -> lvl1 (LIFO). */
global lvl1( q_ = 0 ) { _() { println(String + "lvl1:ctor"); lvl2:q_ = 1; } ~() { println(String + "lvl1:dtor"); } }
global lvl2( q_ = 0 ) { _() { println(String + "lvl2:ctor"); lvl3:q_ = 1; } ~() { println(String + "lvl2:dtor"); } }
global lvl3( q_ = 0 ) { _() { println(String + "lvl3:ctor"); } ~() { println(String + "lvl3:dtor"); } }

/* LAZY ANONYMOUS group — a nameless lazy singleton: its member is BARE (no group
   qualifier), constructed on first access, torn down at exit (LIFO with the rest). */
global (
    tank_ = 0
) {
    _() { tank_ = 5; println(String + "tank:ctor"); }
    ~() { println(String + "tank:dtor"); }
}

/* NESTING — a global slots into a namespace / class exactly like a const. */
Space {
    global int width_ = 8;               /* reached as Space:width_ */
    const intptr kSpaceDim = 3;
    global int ns_sized_[kSpaceDim];     /* a namespace global sized by its const */
    int height_ = 5;                     /* BARE (no keyword) in a namespace: Space:height_ */
    global ( depth_ = 3 ) { }            /* ANON group in a namespace: Space:depth_ */
}
Bin() {
    global int cap_ = 4;                  /* class-namespaced: reached as Bin:cap_ */
    /* LAZY anon group in a class: bare member `Bin:fill_`, lazy ctor/dtor */
    global ( fill_ = 0 ) {
        _() { fill_ = 6; println(String + "bin:ctor"); }
        ~() { println(String + "bin:dtor"); }
    }
    _() {}
    ~() {}
}

/* FUNCTION-INTERNAL static — a scoped static: ONE persistent cell, visible only
   inside `tick` (invisible outside; the "is not a namespace" negative below). */
void tick() {
    global int ticks_ = 0;
    ticks_ = ticks_ + 1;
    println(String + "tick=" + ticks_);
}

/* CLASS-by-value global — a "global slid": lazily constructed (ctor on first access),
   destructed at program exit (LIFO with the other lazy groups). A global's initializer is
   DATA, so a class global takes its FIELDS: the declarator form `w_(42)` fills `id_` from
   the arg and defaults `tag_` (construction is field-fill; there are no separate ctor
   parameters). A CONSTRUCTION EXPRESSION is not data — `= Widget(42)` is rejected here,
   though the local `Widget w = Widget(42)` is fine. See the negatives. */
Widget(int id_ = 100, int tag_ = 7) {
    _() { println(String + "widget:ctor"); }
    ~() { println(String + "widget:dtor"); }
}
global Widget w_(42);

/* The same field fill spelled with `=` and a bare value: `= 42` fills `id_` and defaults
   `tag_`. It is the ONLY spelling available without the `global` keyword (at file scope
   `Widget x(42);` is a FUNCTION declaration), and it used to be rejected outright — a
   global whose initializer folded to a literal was dragged onto the STATIC path and
   range-checked against its declared type: "Constant 'wid2_' value '42' does not fit
   declared type 'Widget'". 42 was never meant to fit a Widget; it is the Widget's first
   FIELD. The routing has to key on the declared TYPE (a class is lazy), not on the shape
   of the initializer. */
global Widget wid2_ = 42;

/* ...and the third spelling of the same field fill: an explicit FIELD TUPLE. */
global Widget wid3_ = (7, 9);

/* An ARRAY of class globals, each element a constant FIELD LIST. The nested-CONSTRUCTION
   spelling `= (Widget(1), Widget(2))` is rejected by the same rule — a construction is
   not data — so the field-list form is the one spelling, and it is the same objects. */
global Widget wgrid_[2] = ((1, 2), (3, 4));

/* THE ESCAPE HATCH. A global's INITIALIZER must be constant, so `global Widget copy_ = w_;`
   is rejected — but a CONSTRUCTOR is code and may do whatever it likes, so this is how a
   global is built from another global. It is the answer the rule gives, so it is pinned
   here: the assignment runs after `cfg_` is constructed (a class can only be copied INTO),
   and touching `cfg_` first pulls `w_` in through its own gate, so the order is right no
   matter which is touched first. */
global (Widget cfg_) {
    _() { cfg_ = w_; }
    ~() { }
}

/* POINTER-typed global — a static null init (a pointer is a foldable constant, so
   it stays static, not lazy). Read + null-compared in main. */
global Widget^ wp_ = nullptr;

/* METHOD-INTERNAL static — same, scoped to the method body. */
Counter() {
    void bump() {
        global int hits_ = 0;
        hits_ = hits_ + 1;
        println(String + "hits=" + hits_);
    }
    _() {}
    ~() {}
}

/* BLOCK-SCOPE group — a group declared inside a function. A group is a namespace, and
   namespaces nest in functions, so this needs no special casing: `count_` is a
   function-internal static with a shared LAZY lifetime (ctor on first call, dtor at
   program exit, LIFO). Reached bare in the function, invisible outside. */
void taggify() {
    global ( count_ = 0 ) {
        _() { println(String + "tag:ctor"); }
        ~() { println(String + "tag:dtor"); }
    }
    count_ = count_ + 1;
    println(String + "tag #" + count_);
}

/* CLASS-TYPED MEMBERS IN A GROUP — a group whose members are by-value class values.
   On first touch of ANY member the WHOLE group constructs as a unit (members in
   declaration order, then the user `_()` if present); teardown is the exact reverse
   (user `~()` first, then members in reverse). All four group forms are exercised:
   named/anon x with-hooks/without. Two distinct classes so each member's ctor/dtor
   prints a distinguishable line. */
Cog(int cn_ = 0) {
    _() { println(String + "cog:ctor"); }
    ~() { println(String + "cog:dtor"); }
}
Gear(int gn_ = 0) {
    _() { println(String + "gear:ctor"); }
    ~() { println(String + "gear:dtor"); }
}

/* (1) NAMED group WITH user ctor/dtor — construct c1_, g1_, then crate:ctor. */
global crate(
    Cog  c1_,
    Gear g1_
) {
    _() { println(String + "crate:ctor"); }
    ~() { println(String + "crate:dtor"); }
}

/* (2) NAMED group WITHOUT hooks — still ONE group: touching c2_ constructs c2_ AND
   g2_ as a unit (no user hook to run after). */
global bundle(
    Cog  c2_,
    Gear g2_
) {
}

/* (3) ANON group WITH user ctor/dtor — members promote bare (c3_, g3_); construct
   both then packa:ctor. */
global (
    Cog  c3_,
    Gear g3_
) {
    _() { println(String + "packa:ctor"); }
    ~() { println(String + "packa:dtor"); }
}

/* (4) ANON group WITHOUT hooks — members promote bare (c4_, g4_); a hook-less anon
   group is STILL one group: touching c4_ constructs c4_ AND g4_. */
global (
    Cog  c4_,
    Gear g4_
) {
}

/* ===== deeper group-member coverage (gaps 1-7) ===== */

/* A class whose field is itself a class — exercises NESTED member construction (the
   field's ctor runs as part of constructing the outer class). */
Nest(Cog inner_) {
    _() { println(String + "nest:ctor"); }
    ~() { println(String + "nest:dtor"); }
}

/* (1a) MIXED members, hook-less: a foldable scalar stays STATIC (ungated); the class
   member is gated. Reading mn_ must NOT construct mc_. */
global mix1(
    int mn_ = 5,
    Cog mc_
) { }

/* (1b) MIXED members, hook-bearing: the hook forces ALL members onto the gate, so the
   scalar sn_ is gated too — touching it fires the whole group. */
global mix2(
    int sn_ = 3,
    Cog sc_
) {
    _() { println(String + "mix2:ctor"); }
    ~() { println(String + "mix2:dtor"); }
}

/* (2a) INLINE ARRAY-of-class member — every element constructs/destructs element-wise. */
global arr1( Cog pack_[3] ) { }

/* (2b) NESTED class member — nn_'s Cog field constructs, then Nest's body. */
global nst1( Nest nn_ ) { }

/* (2c) NON-class aggregate member (array with init) — gated by the `aggregate && init`
   rule; a group ctor with NO dtor thunk (no class to destruct). */
global arr2( int nums_[3] = (7, 8, 9) ) { }

/* (3) NEVER-TOUCHED class-member group — the gate must suppress construction, so no
   ctor/dtor runs. Declared, never accessed. */
global dormant(
    Cog dc_
) {
    _() { println(String + "dormant:ctor"); }
    ~() { println(String + "dormant:dtor"); }
}

/* (4) touch order is by DECLARATION, not by which member is touched: touching the
   SECOND member still constructs rc_ before rg_. */
global rev1(
    Cog  rc_,
    Gear rg_
) { }

/* (5) the user ctor/dtor READS a member — proves members are fully constructed BEFORE
   the ctor runs (and still live when the dtor runs). */
global usem(
    Cog uc_
) {
    _() { uc_.cn_ = 7; println(String + "usem:ctor cn=" + uc_.cn_); }
    ~() { println(String + "usem:dtor"); }
}

/* (6a) a class-member NAMED group nested in a NAMESPACE — reached Ns:group:member. */
Yard {
    global crate2(
        Cog  yc_,
        Gear yg_
    ) {
        _() { println(String + "crate2:ctor"); }
        ~() { println(String + "crate2:dtor"); }
    }
}

/* (6b) a class-member group nested in a CLASS — reached Class:group:member (no instance
   needed, like Bin:cap_). */
Vault() {
    global stash2(
        Cog vc_
    ) {
        _() { println(String + "stash2:ctor"); }
        ~() { println(String + "stash2:dtor"); }
    }
    _() {}
    ~() {}
}

/* (6c) a class-member group inside a FUNCTION body — function-internal statics with a
   shared lazy lifetime (ctor on first call, dtor at program exit). */
void stow() {
    global ( Cog fc_ ) {
        _() { println(String + "stow:ctor"); }
        ~() { println(String + "stow:dtor"); }
    }
    println(String + "stow fc=" + fc_.cn_);
}

/* (7a) CROSS-GROUP nesting with class members: chainA's ctor touches chainB, so chainB
   builds mid-ctor and tears down FIRST (LIFO). */
global chainA(
    Cog ac_
) {
    _() { println(String + "chainA:ctor"); chainB:bc_.cn_ = 1; }
    ~() { println(String + "chainA:dtor"); }
}
global chainB(
    Cog bc_
) {
    _() { println(String + "chainB:ctor"); }
    ~() { println(String + "chainB:dtor"); }
}

/* (7b) ARITY: a single-member group and a 3-member group (reverse-order teardown). */
global solo( Cog sc1_ ) { }
global trio(
    Cog  t1_,
    Gear t2_,
    Cog  t3_
) { }

/* ADDRESS-OF a global + a METHOD CALL on a global object — both take a global's
   ADDRESS (the receiver of `obj.m()` is passed as `^obj`), so both must fire the lazy
   first-access gate: a lazy global is CONSTRUCTED before the method runs / before `^`
   yields its address. A scalar / array global has no gate — the address is just `@sym`
   / an element GEP. */
Dial(int d_ = 0) {
    void turn() { d_ = d_ + 1; println(String + "dial:turn " + d_); }
    _() { println(String + "dial:ctor"); }
    ~() { println(String + "dial:dtor"); }
}
global Dial dial_(20);                   /* first access is a METHOD CALL */
global Dial knob_(5);                    /* first access is ADDRESS-OF */
global int addr_ = 50;                   /* scalar: `^addr_` writes through */

int32 main() {
    /* NEGATIVE (sits BEFORE `global;`, so uncommented it accesses a global outside
       the open scope — the explicit `global;` below suppresses the auto-insert). */
    //-EXPECT-ERROR: outside the 'global;' scope
    //shots_ = 99;

    /* `global;` opens the global lifetime for main's scope (the lazy dtor registry
       runs at main's exit). It is auto-inserted here when omitted; spelling it is
       optional and behaves identically. It may appear only in `main`. */
    global;

    /* NEGATIVE: a SECOND `global;` while one is already open — double instantiation. */
    //-EXPECT-ERROR: second 'global;'
    //global;

    /* short-form: read, write, compound update */
    println(String + "shots=" + shots_);            // 42
    shots_ = shots_ + 1;
    println(String + "shots=" + shots_);            // 43

    tally_ = tally_ + 5;
    println(String + "tally=" + tally_);            // 5

    println(String + "ready=" + ready_);            // false
    ready_ = true;
    println(String + "ready=" + ready_);            // true

    println(String + "ratio=" + ratio_);            // 2.5

    /* bare (keyword-less) file-scope globals */
    println(String + "bare=" + bare_);              // 100
    bare_ = bare_ + 1;
    println(String + "bare=" + bare_);              // 101
    println(String + "loose=" + loose_);            // 7

    /* bare (keyword-less) NON-scalar globals: a postfix array and a tuple */
    println(String + "barr=" + barr_[0] + "," + barr_[1] + "," + barr_[2]);   // 4,5,6
    println(String + "btup=" + btup_[0] + "," + btup_[1]);                     // 3,true

    /* anonymous group: its members are bare, like standalone globals */
    println(String + "p=" + anon_p_);               // 11
    anon_p_ = anon_p_ + 1;
    println(String + "p=" + anon_p_);               // 12
    println(String + "q=" + anon_q_);               // 22

    /* compound globals (lazy): array (read + element write), tuple, class-by-value */
    println(String + "grid=" + grid_[0] + "," + grid_[1] + "," + grid_[2]);   // 10,20,30
    grid_[1] = 99;
    println(String + "grid1=" + grid_[1]);          // 99
    println(String + "combo=" + combo_[0] + "," + combo_[1]);                 // 7,true
    println(String + "greet=" + greet_);            // hello — the string-init array global
    greet_[0] = 'j';
    println(String + "greet2=" + greet_);           // jello — writable storage, not the literal
    println(String + "wid=" + w_.id_ + "," + w_.tag_);   // widget:ctor, then 42,7 (arg + default)
    println(String + "wid2=" + wid2_.id_ + "," + wid2_.tag_);  // widget:ctor, then 42,7 — `= 42`
                                                        // is the same field-fill
    println(String + "wid3=" + wid3_.id_ + "," + wid3_.tag_);  // widget:ctor, then 7,9
    println(String + "wgrid=" + wgrid_[0].id_ + "," + wgrid_[0].tag_
              + " " + wgrid_[1].id_ + "," + wgrid_[1].tag_);   // 1,2 3,4
    println(String + "cfg=" + cfg_.id_ + "," + cfg_.tag_);     // 42,7 — copied from w_ in the
                                                        // group's ctor

    /* scalar-kind breadth + const-into-global; and a pointer global (null) */
    println(String + "fromconst=" + fromconst_);    // 8 (kBonus + 3, const substituted)
    println(String + "f32=" + f32_);                // 1.5
    println(String + "big=" + big_);                // 5000000000
    println(String + "ch=" + ch_);                  // A
    println(String + "hue=" + hue_);                // 1 (Hue:kGreen)
    if (wp_ == nullptr) { println(String + "wp null"); }   // wp null

    /* shadowing: a local `shots_` hides the global; `::shots_` reaches it */
    {
        int shots_ = 7;
        println(String + "local=" + shots_);        // 7
        println(String + "global=" + ::shots_);     // 43
    }

    /* named group: qualified read + write, incl. the stacked member */
    println(String + "cars=" + garage:cars_);       // 2
    println(String + "open=" + garage:open_);       // true
    println(String + "lifts=" + garage:lifts_);     // 1
    garage:cars_ = garage:cars_ + 10;
    println(String + "cars=" + garage:cars_);       // 12

    /* --- Stage 2: lazy groups --- */

    /* first access constructs `depot`; a repeat access does NOT re-run its ctor */
    println(String + "depot before");
    println(String + "stock=" + depot:stock_);      // depot:ctor, then 50
    println(String + "stock=" + depot:stock_);      // 50 (ctor already ran)

    /* reverse-order teardown: touching `front` builds `back` mid-ctor */
    front:a_ = 1;                            // front:ctor, then back:ctor
    println(String + "back=" + back:b_);            // 9

    /* lazy ANONYMOUS group: bare member, lazy ctor on first access */
    println(String + "tank=" + tank_);              // tank:ctor, then 5

    /* `unused` is never touched -> no unused:ctor / unused:dtor appears */

    /* --- nesting: a global slots into a namespace / class like a const --- */
    println(String + "width=" + Space:width_);      // 8
    Space:width_ = 12;
    println(String + "width=" + Space:width_);      // 12
    println(String + "height=" + Space:height_);    // 5 (bare namespace global)
    println(String + "depth=" + Space:depth_);      // 3 (anon group in a namespace)
    println(String + "cap=" + Bin:cap_);            // 4
    println(String + "fill=" + Bin:fill_);          // bin:ctor, then 6 (lazy anon in a class)

    /* function- and method-internal statics: one persistent cell each, per scope */
    tick();                                  // tick=1
    tick();                                  // tick=2
    Counter cnt;
    cnt.bump();                              // hits=1
    cnt.bump();                              // hits=2

    /* block-scope group: function-internal statics, shared lazy lifetime */
    taggify();                               // tag:ctor, then tag #1
    taggify();                               // tag #2

    /* 3-level lazy chain: touching lvl1 constructs lvl1 -> lvl2 -> lvl3 */
    lvl1:q_ = 9;                             // lvl1:ctor, lvl2:ctor, lvl3:ctor

    /* CLASS MEMBERS IN A GROUP — touch ONE member; the whole group constructs as a
       unit (members in declaration order), the user _() (if any) LAST. */
    println(String + "c1=" + crate:c1_.cn_);        // cog:ctor, gear:ctor, crate:ctor, then 0
    println(String + "c2=" + bundle:c2_.cn_);       // cog:ctor, gear:ctor, then 0
    println(String + "c3=" + c3_.cn_);              // cog:ctor, gear:ctor, packa:ctor, then 0
    println(String + "c4=" + c4_.cn_);              // cog:ctor, gear:ctor, then 0

    /* --- gaps 1-7: deeper group-member coverage --- */

    /* (1a) mixed hook-less: reading the STATIC scalar must NOT construct the class */
    println(String + "mn=" + mix1:mn_);             // 5 (static — no cog:ctor here)
    println(String + "mc=" + mix1:mc_.cn_);         // cog:ctor, then 0

    /* (1b) mixed hook-bearing: the scalar is gated -> touching it fires the group */
    println(String + "sn=" + mix2:sn_);             // cog:ctor, mix2:ctor, then 3

    /* (2a) inline array-of-class member: all 3 elements construct */
    println(String + "pack=" + arr1:pack_[1].cn_);  // cog:ctor x3, then 0

    /* (2b) nested class member: the Cog field constructs, then the Nest body */
    println(String + "nest=" + nst1:nn_.inner_.cn_);// cog:ctor, nest:ctor, then 0

    /* (2c) non-class aggregate member (constructed on touch, no ctor print, no dtor) */
    println(String + "nums=" + arr2:nums_[1]);      // 8

    /* (4) touch the SECOND member -> still constructs rc_ before rg_ (decl order) */
    println(String + "rev=" + rev1:rg_.gn_);        // cog:ctor, gear:ctor, then 0

    /* (5) the user ctor reads its member (fully constructed before the ctor runs) */
    println(String + "use=" + usem:uc_.cn_);        // cog:ctor, usem:ctor cn=7, then 7

    /* (6a) class-member group in a namespace */
    println(String + "y=" + Yard:crate2:yc_.cn_);   // cog:ctor, gear:ctor, crate2:ctor, then 0

    /* (6b) class-member group in a class */
    println(String + "v=" + Vault:stash2:vc_.cn_);  // cog:ctor, stash2:ctor, then 0

    /* (6c) class-member group in a function: ctor on the FIRST call only */
    stow();                                  // cog:ctor, stow:ctor, stow fc=0
    stow();                                  // stow fc=0 (already constructed)

    /* (7a) cross-group nesting: chainA's ctor builds chainB mid-ctor */
    chainA:ac_.cn_ = 0;                      // cog:ctor(ac), chainA:ctor, cog:ctor(bc), chainB:ctor

    /* (7b) arity: single-member and 3-member groups (touch the middle member) */
    println(String + "solo=" + solo:sc1_.cn_);      // cog:ctor, then 0
    println(String + "trio=" + trio:t2_.gn_);       // cog:ctor, gear:ctor, cog:ctor, then 0

    /* (3) `dormant` is never touched -> no dormant:ctor / cog:ctor / dtor for it */

    /* --- address-of a global + method-call on a global object --- */

    /* METHOD CALL on a global object: the FIRST access is the call, which must
       CONSTRUCT the object (dial:ctor) BEFORE running the method, so the mutation
       persists and a later read sees it (the method-on-global first-mutation bug). */
    dial_.turn();                            // dial:ctor, then dial:turn 21
    dial_.turn();                            // dial:turn 22
    println(String + "dial=" + dial_.d_);           // 22

    /* ADDRESS-OF a LAZY class global: `^knob_` is the FIRST access, so it fires the
       construction gate (dial:ctor); a later method call does NOT re-construct. */
    Dial^ pk = ^knob_;                       // dial:ctor
    knob_.turn();                            // dial:turn 6 (already constructed)
    println(String + "knob=" + pk^.d_);             // 6 (read through the reference)

    /* ADDRESS-OF a scalar global: write through `^addr_`; the global itself changes. */
    int^ pa = ^addr_;
    pa^ = pa^ + 7;
    println(String + "addr=" + addr_);              // 57

    /* ADDRESS-OF a global ARRAY element: `^grid_[2]` -> an int^ to the element. */
    int^ pe = ^grid_[2];
    pe^ = pe^ + 100;
    println(String + "grid2=" + grid_[2]);          // 130

    /* globals sized by named constants, written at the last element through a
       run-time index: sized_ is int[8] (32 bytes), Space:ns_sized_ is int[3]. */
    intptr glast = kGlobDim * 2 - 1;
    sized_[glast] = 77;
    Space:ns_sized_[2] = 88;
    println(String + "sized=" + sized_[glast] + " " + Space:ns_sized_[2]);

    /* dial_ + knob_ are lazy classes constructed LAST (here), so they tear down FIRST
       at exit (LIFO): knob_ then dial_ (each a dial:dtor), ahead of the gap groups. */

    /* at exit, dtors run LIFO by construction order. Within a group, teardown is the
       user ~() (if any) then members in REVERSE. The gap groups register last (in the
       order touched: mix1, mix2, arr1, nst1, rev1, usem, crate2, stash2, stow, chainA,
       chainB, solo, trio — arr2 has no dtor, dormant is never touched), so they tear
       down first, in reverse:
         trio:   cog:dtor, gear:dtor, cog:dtor
         solo:   cog:dtor
         chainB: chainB:dtor, cog:dtor
         chainA: chainA:dtor, cog:dtor
         stow:   stow:dtor, cog:dtor
         stash2: stash2:dtor, cog:dtor
         crate2: crate2:dtor, gear:dtor, cog:dtor
         usem:   usem:dtor, cog:dtor
         rev1:   gear:dtor, cog:dtor
         nst1:   nest:dtor, cog:dtor
         arr1:   cog:dtor x3
         mix2:   mix2:dtor, cog:dtor
         mix1:   cog:dtor
       then the earlier groups:
         anon4, packa, bundle, crate, lvl3, lvl2, lvl1, tag, bin, tank, back, front,
         depot, widget */
    return 0;
}

/* --- file-scope NEGATIVES (each uncommented one at a time by the negative runner) --- */

/* `global;` is only legal in `main`. */
//-EXPECT-ERROR: may appear only in 'main'
//void elsewhere() { global; }

/* a TRAILING COMMA in a `global (…)` group's member list. The group rides the same
   shared list parser as a field tuple and a parameter list, and names its own item. */
//-EXPECT-ERROR: Expected a global variable after ','.
//global ( int tc_ = 1, ) { }

/* a type-first SIZED array is rejected — a size goes on the declared NAME (`int a[N]`),
   not the type. The keyword-less file-scope lookahead recognizes it as a decl, so it
   reaches this proper message instead of the old confusing "Expected '('". */
//-EXPECT-ERROR: size belongs on the declared name
//int[2] tfsize_ = (8, 9);

/* a global constructor without a matching destructor (the pairing rule). */
//-EXPECT-ERROR: requires a matching destructor
//global lonely(a_ = 0) { _() {} }

/* the ANON-group form of the same pairing violation (name_tok is unset for an anon
   group, so the caret must fall back to the `global` keyword, not tokens[-1]). */
//-EXPECT-ERROR: requires a matching destructor
//global ( a_ = 0 ) { _() {} }

/* a global destructor without a matching constructor (the mirror direction). */
//-EXPECT-ERROR: requires a matching constructor
//global orphan(a_ = 0) { ~() {} }

/* a hook-bearing group must declare a member — a memberless one has nothing to touch,
   so its ctor/dtor could never run. Named and anon forms (anon falls the caret back to
   the `global` keyword, name_tok being unset). */
//-EXPECT-ERROR: must declare at least one member
//global stranded() { _() {} ~() {} }
//-EXPECT-ERROR: must declare at least one member
//global ( ) { _() {} ~() {} }

/* a global group ctor/dtor takes no parameters. */
//-EXPECT-ERROR: takes no parameters
//global withparam(a_ = 0) { _(x) {} ~() {} }

/* a global group body holds only the ctor/dtor — no other members. */
//-EXPECT-ERROR: holds only the constructor
//global badbody(a_ = 0) { int junk_ = 0; }

/* duplicate constructor / duplicate destructor within one group. */
//-EXPECT-ERROR: Duplicate constructor
//global twoctor(a_ = 0) { _() {} _() {} ~() {} }
//-EXPECT-ERROR: Duplicate destructor
//global twodtor(a_ = 0) { _() {} ~() {} ~() {} }

/* an intra-file global name collision (here re-declaring `shots_`). */
//-EXPECT-ERROR: Duplicate declaration
//global int shots_ = 99;

/* a global's scalar initializer must fit its type. */
//-EXPECT-ERROR: does not fit
//global int8 toobig_ = 999;

/* A GLOBAL INITIALIZES TO A CONSTANT EXPRESSION — its DATA is constant. Its
   CONSTRUCTOR is code and may do whatever it likes (that is what the lazy first-touch
   gate is for), so a class's field defaults and ctor body are never in question here;
   only the expression written to the right of the `=` is. Everything below reads a
   variable or calls a function, and none of it is type-specific: the rule used to be
   asked only of a PRIMITIVE global, so a class / array / tuple global skipped it
   entirely. `global Widget copy_ = w_;` then compiled, and FILLED copy_ from w_ before
   running copy_'s ctor on top of the copy — a wrong answer. Rejecting the shape closes
   that by construction: a class global can only come from a construction or a constant
   field list, both of which BUILD IN PLACE, so there is no copy left to mis-order.
   When you do want a global built from another one, say so in a ctor, where the order
   is visible: `global (Widget c) { _() { c = w_; } ~() {} }`. */

/* a scalar — `shots_` is a global (never substituted), so `shots_ + 1` doesn't fold. */
//-EXPECT-ERROR: is not a constant expression
//global int nc_ = shots_ + 1;

/* a CLASS global copy-initialized from another global. */
//-EXPECT-ERROR: is not a constant expression
//global Widget copy_ = w_;

/* a CLASS global from a call. */
//-EXPECT-ERROR: is not a constant expression
//Widget mkw() { return Widget(1); }
//global Widget called_ = mkw();

/* a CONSTRUCTION EXPRESSION on the rhs — the form that makes the rule bite. Its
   ARGUMENTS are constant, and it is still not DATA: a construction is exactly the thing
   that runs code. The LOCAL `Widget w = Widget(42);` is fine; the global takes its fields
   instead — `global Widget w_(42);` (canon), or `= 42` / `= (7, 9)`. */
//-EXPECT-ERROR: is not a constant expression
//global Widget ctor_ = Widget(42);

/* ...at any depth: a construction nested as a class FIELD's value... */
//-EXPECT-ERROR: is not a constant expression
//Box(Widget bw_ = Widget(3), int n_ = 0) { _() {} ~() {} }
//global Box ncbox_ = ((Widget(5)), 2);

/* ...or as an ELEMENT of an aggregate. (`= ((1,2), (3,4))` is the field-list form that
   works — see `wgrid_` above.) */
//-EXPECT-ERROR: is not a constant expression
//global Widget ncarr2_[2] = (Widget(1), Widget(2));

/* an ARRAY global with a non-constant element. */
//-EXPECT-ERROR: is not a constant expression
//global int ncarr_[2] = (shots_, 2);

/* a TUPLE global with a non-constant slot. */
//-EXPECT-ERROR: is not a constant expression
//global (int, int) nctup_ = (shots_, 2);

/* a string literal is a CONSTANT (the array global `greet_` above is the
   working form), but the ITERATOR-global spelling stays gated downstream —
   its storage story (a pointer into what?) is the string-constant gap. */
//-EXPECT-ERROR: String constants are not yet supported
//global char[] giter_ = "iter";
//int32 use_giter() { println(String + "gi = " + giter_); return 0; }

/* a POINTER global initialized to the ADDRESS of another global. `^shots_` is a
   link-time constant in C's model; it is still a READ of another global here, and the
   rule does not carve out exceptions. */
//-EXPECT-ERROR: is not a constant expression
//global int^ ncptr_ = ^shots_;

/* a TYPELESS global — the rule is asked of the INITIALIZER, so it does not wait for a
   type to be inferred. */
//-EXPECT-ERROR: is not a constant expression
//global ncloose_ = shots_ + 1;

/* every SCOPE a global can be declared in gets the same rule: a FUNCTION-INTERNAL
   static... */
//-EXPECT-ERROR: is not a constant expression
//void ncfunc() { global int ncs_ = shots_; println(String + "s=" + ncs_); }

/* ...a NAMED GROUP member (the long form)... */
//-EXPECT-ERROR: is not a constant expression
//global ncgrp( int nca_ = shots_ ) { }

/* ...and a global declared inside a CLASS. */
//-EXPECT-ERROR: is not a constant expression
//NcHolder() { global int ncg_ = shots_; _() {} ~() {} }

/* a MOVE-init (and the same for `<-->`): the rule is asked BEFORE the move/swap-init
   rewrite, so a non-constant source cannot slip in through the other init spellings. */
//-EXPECT-ERROR: is not a constant expression
//global Widget ncmove_ <-- w_;

/* a function-internal global is invisible outside its body: a function is not a
   namespace, so another body cannot qualify into it. */
//-EXPECT-ERROR: is not a namespace
//void withstatic() { global int s_ = 0; s_ = s_ + 1; }
//void reachit() { withstatic:s_ = 5; }
