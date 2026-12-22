/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test import and linked files.
this is the library source file.

everything defined in this source file is private.
private members have no visibility outside this source file.

in a source file, we cannot add a ctor/dtor or copy, move, swap
operator to a class first declared in a header file.

things to test:
two source files defining different local functions (or methods) with the same name.
link error when to two source files define the same header function (or method) with
the same name.
*/

/*
claude says:

this is library.slh's SIBLING — same base name (the directories would be allowed to
differ). that is what makes this file, and no other, responsible for emitting the
SYNTHESIZED members of every class the header declares: the complete ctor/dtor and the
default copy/move/swap. consumer.sl only DECLARES those and links here.

the split is between synthesized and declared, not between this file and the rest:
  - SYNTHESIZED (nobody wrote it) -> only the sibling can emit it. no source's location
    could select an owner, so the rule has to be positional.
  - DECLARED (a method, an operator, a hook body) -> definable in ANY ONE .sl. a header
    declaring several classes is meant to be able to give each one its own source file.
so everything defined below is here because it is convenient, not because it is forced.
defining it zero times or twice is a LINK error — this compiler sees one TU and cannot
know what the others define. that is the same deal hello_world() already gets.

the external `Vegetable:~()` and the block re-open `Vegetable() { _() {...} }` are two
spellings of the same thing, on purpose: a ctor/dtor is a method with restrictions, so
if a syntax works for a method it has to work here.

KNOWN GAP (todo: HOOK BODY IN A NON-SIBLING TU): a header-declared hook whose body sits
in a non-sibling .sl mis-compiles today — this file would emit the complete `@C__$ctor`
calling a `@C__$ctor__impl` it never declares, and llc rejects it with no diagnostic
from slidsc. so the hook bodies below are in the sibling because that is what WORKS, not
because the model requires it.
*/

import slids.string;

import library;
import+ slids.map;
alias slids;

/* PRIVATE to this TU — same names as consumer.sl's, distinct bodies: a free function, a
   namespace member, and a local class Widget with a method. Each is called from a header
   function this TU defines, so a consumer that links here still runs library's own copy.
   All are `internal`; were a source-defined function or a local-class method external (the
   bug), @note / @Util__tag / @Widget__hum would clash with consumer.sl's and the link
   would fail. Widget also covers the CLASS half — a `.sl`-local class's methods are
   internal, whereas a header class's stay external so importers link to them. */
void note() {
    println(String + "library: note");
}

Util {
    void tag() {
        println(String + "library: Util:tag");
    }
}

Widget() {
    void hum() {
        println(String + "library: Widget:hum");
    }
}

int priv_ = 6;   /* .sl-LOCAL (not in the header) — PRIVATE, same name as consumer's */

void hello_world() {
    Rope hw(nullptr, 42);
    hw.set("Hello, World!");
    println(String + hw.get() + " " + hw.tag());
    // DEFINER-side default construction (no initializer): this TU owns the layout, so it
    // fills the field DEFAULTS at the site (str_=null, tag_=7) and calls @String__$pctor
    // directly — the site-fill path, distinct from an importer's @String__$ctor default-fill.
    Rope dc;
    println(String + "dc tag: " + dc.tag());
    note();
    Widget lw; lw.hum();
    println(String + "library priv: " + priv_);   // library's own internal priv_
    // completer-side COMPUTED LAYOUT: the same Crate convention math, from the TU
    // that completes Rope — the seam's other half. tail_ written through the
    // method, read directly; the embedded Rope default-constructed (tag 7).
    Crate lc;
    lc.stamp(55);
    println(String + "library crate: " + lc.tail_ + " " + lc.r_.tag());
}

Animal() {
    _() {
        println(String + "Animal:ctor: " + a + " " + b);
    }
    ~() {
        println(String + "Animal:dtor: " + a + " " + b);
    }
    op=(Animal^ rhs) {
        a = rhs^.a;
        b = rhs^.b;
        println(String + "Animal:op=: " + a + " " + b);
    }
}

void Animal:print() {
    println(String + "Animal:print: " + a + " " + b);
}

/* Counter's USER operators — declared in the header, so DEFINING them here is legal (the
   sibling owns the bodies). Each result is offset from a plain field-init so the importer's
   printed value proves the operator DISPATCHED rather than a construction winning. */
Counter:op=(int a) {
    n_ = a + 1;
}
int Counter:get() {
    return n_;
}
int^ Counter:op[](int i) {
    i;
    return ^n_;
}
Counter:op+(Counter^ a, int b) {
    n_ = a^.n_ + b;
}

/* the definitions of the header's overloaded function + method. */
int add(int a) {
    return a;
}
int add(int a, int b) {
    return a + b;
}

int pick(int x) {
    x;
    return 1;
}
int pick(int64 x) {
    x;
    return 2;
}

int pairsum((int, int)^ p) {
    int a; int b;
    (a, b) = p^;
    return a + b;
}

int probe(int^ r) {
    r;
    return 1;
}
int probe(int[] it) {
    it;
    return 2;
}

int Animal:sum(int x) {
    return a + x;
}
int Animal:sum(int x, int y) {
    return a + x + y;
}

Space {
    void goodbye_world() {
        println(String + "Goodbye, World!");
        Util:tag();
    }

    Vegetable() {
        _() {
            println(String + "Vegetable:ctor: " + a + " " + b);
        }
    }
    Vegetable:~() {
        println(String + "Vegetable:dtor: " + a + " " + b);
    }
}

void Space:Vegetable:print() {
    println(String + "Vegetable:print: " + a + " " + b);
}

global Query(who_ = 1) { }
global what_ = 2;
int where_ = 3;
global Query(when_ = 4) {
    _() {
        println(String + "Query:ctor");
    }
    ~() {
        println(String + "Query:dtor");
    }
}

/* the definitions of the header's cross-TU data globals. */
int shared_ = 10;
void bump_shared() {
    shared_ = shared_ + 1;   // reads the other TU's write, writes back
}
global int nums[3] = (7, 8, 9);
/* from_bird is DEFINED in bird.sl, not here — this TU only declares it (via the header). */

/* the opaque header global (see the header): defined HERE — this TU's thunk allocates
   and constructs it on first touch (from whichever TU touches first) and frees it at
   teardown. THIS TU completes Rope, and its global still rides the pointer slot: the
   shape is decided by the universal size predicate, not by who can see the layout. */
global Rope hrope;
int hrope_tag() { return hrope.tag(); }

/* complete the incomplete class */
/* a PRIVATE field that cannot be copied makes the class uncopyable where no importer can
   see why: rejected, because Rope's header does not delete the copy (Vault's does). */
//-EXPECT-ERROR: Private field 'stuck_' makes class 'Rope' not copyable; its header must declare 'op=(Rope^ rhs) = delete;'.
//Stuck(int s_ = 0) { op=(Stuck^ rhs) = delete; }
//Rope(Stuck stuck_, ...) { }

Rope(char[] str_ = nullptr, int tag_ = 7) {
    _() {}
    ~() { delete str_; }

    void set(char[] s) {
        intptr len = 0;
        while (s[len]) { ++len; }
        str_ = new char[len+1];
        while (len >= 0) { str_[len] = s[len]; --len; }
    }
    char[] get() { return str_; }
    int tag() { return tag_; }
}

/* define Tagged, the class deriving from the incomplete Rope (see the header). Even
   here, where Rope is completed, Tagged is laid out by the computed-layout CONVENTION
   over @Rope__$sizeof — the same positional rule every importer uses, so the two halves
   cannot disagree about where a field landed, and nothing has to be exported for it. */
Rope : Tagged() {
    _() { println(String + "Tagged:ctor: " + mark_); }
    ~() { println(String + "Tagged:dtor: " + mark_); }

    int mark() { return mark_; }
    void bump() { mark_ = mark_ + 10; }
    /* a BASE field read from a DERIVED method — resolved through the base chain in the TU
       that can see it. An importer gets the same answer by calling this. */
    int basetag() { return tag_; }
    /* this opening is a RE-OPEN of the header's Tagged (its head restated): it still
       opens Rope's chain — bare kRopeStep, the `Rope:` qualifier, the base field. */
    int basereach() { return kRopeStep + Rope:tag() + tag_; }   // 114
}

/* the base by reference: consumer.sl calls this with a Tagged. */
int strtag(Rope^ s) {
    return s^.tag();
}

/* helper for Mix's by-value class field: p_ has a default, q_ does NOT — so a default Cell
   must come out {4, 0}, proving the recursive fill zeros a nested no-default field too. */
Cell(int p_ = 4, int q_) { }

/* complete Mix (see the header). Its @Mix__$ctor — synthesized as a placement-new — must
   default-construct all four hidden fields for an importer: a_ from its default, b_ to zero,
   s_ recursively (a default Cell), and every element of r_ to zero. */
Mix(int a_ = 11, int b_, Cell s_, int r_[3]) {
    _() { }
    ~() { }
    int a() { return a_; }
    int b() { return b_; }
    int s() { return s_.p_ + s_.q_; }
    int r(int i) { return r_[i]; }
}

/* complete Flat — a POD (no hooks). a_ has a default, b_ does not, so an importer's default
   construction via @Flat__$ctor must come out {55, 0}. */
Flat(int a_ = 55, int b_) {
    _() {} ~() {}
    int a() { return a_; }
    int b() { return b_; }
}

/* Crate's methods (see the header): compiled HERE against the same computed-layout
   convention the consumer computes for its direct field accesses — tail_ sits one
   size word past @Rope__$sizeof's offset in BOTH TUs, or the seam test fails. */
void Crate:stamp(int v) { tail_ = v; }
int Crate:tail() { return tail_; }

/* the HYBRID's completing re-open: `pub_` is the header's, `hid_` is ours. The scale
   makes the two distinguishable in a printed number — a dropped pub_ reads as 41, a
   placed one as 1041. */
Hyb(int hid_ = 41) {
    _() {}
    ~() {}
    int total() { return pub_ * 100 + hid_; }
}

/* THIS FILE'S OWN FILTER of slids.map's MapNode, over LibVal — a class PRIVATE to this
   file. Both belong to this TU (library.slh's filter is the public one). The
   instantiation stage loads this file as library.slh's template source: the strip keeps
   the filter (it has a template list) but drops LibVal, so the stage must not register a
   loaded source's filter of ANOTHER module's template — else the first MapNode flavor it
   builds (map_probe's MapNode<int, int>) resolves `Value=LibVal` and fails
   "Unknown type 'LibVal'". Here, in this file's own compile, the filter is live. */
LibVal(int lv_ = 0) { }
slids { MapNode<Key=int, Value=LibVal>(alias lk_ = key_, alias lval_ = value_) { } }

int map_probe() {
    Map<int, int> m;                   // a public flavor: built by the stage
    m.insert(2, 20);
    m.insert(1, 10);
    it = m.begin();                    // the smallest key
    int pub = it^.mk_ + it^.mv_;       // library.slh's filter: 1 + 10
    Map<int, LibVal> p;                // a private-class flavor: built here
    LibVal v(50);
    p.insert(5, v);
    pt = p.begin();
    int priv = pt^.lk_ + pt^.lval_.lv_;   // this file's filter: 5 + 50
    return pub * 1000 + priv;          // 11055
}

/* DEFINES the methods library.slh's filter declares on Map<int, int> (through the
   same alias). Built eagerly and exported: consumer.sl calls them with no body of its
   own. */
LibMap() {
    int lib_sum() {
        int s = 0;
        it = begin();
        while (it != end()) {
            s += it^.mv_;
            it = next(it);
        }
        return s;
    }
    int lib_scaled(int k) { return lib_sum() * k; }
}

/* map_count: declared `slids:Map<int, int>^`, defined bare; map_count_keyed: defined
   through the alias argument LibKey. One type each — they pair with the header. */
int map_count(Map<int, int>^ m) { return (int=m^.size()); }
int map_count_keyed(Map<LibKey, int>^ m) { return (int=m^.size()) * 10; }

la { Twin<T>() { _() { } ~() { } T get() { return v_ + 100; } } }
lb { Twin<T>() { _() { } ~() { } T get() { return v_ + 200; } } }

/* Vault's private field: private to this file, and never transferred. */
Combo(int c_ = 1234) {
    op=(Combo^ rhs) = delete;
    op<--(mutable Combo^ rhs) = delete;
    op<-->(mutable Combo^ rhs) = delete;
}
Vault(Combo combo_) {
    _() { println(String + "Vault:ctor"); }
    ~() { println(String + "Vault:dtor"); }
    int code() { return combo_.c_; }
}

int Locked:peek() { return l_; }
int Locked:turn() { return l_ * 2; }

int lib_map_probe() {
    LibMap li;
    li.insert(1, 3);
    li.insert(2, 4);
    return li.lib_sum() * 100 + li.lib_scaled(10);   // 7 * 100 + 70
}

/*
in a source file, we cannot add a ctor/dtor or copy, move, swap operator to a class
first declared in a header file. these five are IMPLICITLY invoked, so every importing
TU emits calls to them from the header alone — adding one here would make this TU
disagree with every other about what constructing or copying a NoCtor does, silently.
the ban is on ADDING: Animal's hooks and op= ARE declared in the header, so defining
them (above) is legal. this file is the sibling, and it is still not allowed.
*/
/* the header declares `int mismatch_ = 2;` — DEFINING it with a different value is an
   error. (In the normal build mismatch_ is only declared, never defined, so no conflict.) */
//-EXPECT-ERROR: differs from its declaration
//int mismatch_ = 5;

//-EXPECT-ERROR: cannot add a constructor
//NoCtor:_() { println(String + "compile error."); }

//-EXPECT-ERROR: cannot add a destructor
//NoCtor:~() { println(String + "compile error."); }

//-EXPECT-ERROR: cannot add a copy operator
//NoCtor:op=(NoCtor^ rhs) { println(String + "compile error."); }

//-EXPECT-ERROR: cannot add a move operator
//NoCtor:op<--(mutable NoCtor^ rhs) { println(String + "compile error."); }

//-EXPECT-ERROR: cannot add a swap operator
//NoCtor:op<-->(mutable NoCtor^ rhs) { println(String + "compile error."); }

/* the block re-open form is the same violation. */
//-EXPECT-ERROR: cannot add a constructor
//NoCtor() {
//    _() { println(String + "compile error."); }
//    ~() { println(String + "compile error."); }
//}

/* a `.sl` may add an ordinary method to a header class, but NOT a virtual one. the first
   virtual method inserts the vtable pointer at slot 0 and shifts every field an importer
   already folded from the header, and it fixes a slot layout every importing TU derives
   from that same header — so the whole vtable must be decided where everyone can see it.
   Animal is not virtual at all, which is exactly the damaging case: this re-open would be
   what MAKES it virtual. (the general rule is per re-open, not per header — see
   test/class/virtual.sl; these two pin that it reaches ACROSS the seam, and by which
   spellings.) */
//-EXPECT-ERROR: may not add the new virtual method
//Animal() { virtual void late_v() {} }

/* the EXTERNAL member form carries `virtual` (it must: `virtual` matches on every
   declaration and definition), and it is a re-open spelling — so it is held to the same
   rule as the block above. both roads are closed by the same check. */
//-EXPECT-ERROR: may not add the new virtual method
//virtual void Animal:late_v() { }

/* the header deleted it, so no source may define it. */
//-EXPECT-ERROR: 'turn' is both declared and deleted
//int Sealed:turn() { return 0; }

/* a source file cannot delete a header class's method: other importers would still call it. */
//-EXPECT-ERROR: 'peek' must be deleted in the header that declares class 'Sealed'.
//int Sealed:peek() = delete;
