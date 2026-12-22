/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test import and linked files.
this is the consumer file.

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

this file SYNTHESIZES NOTHING. every class it touches is declared in library.slh, so
this TU is not the sibling and emits only `declare`s — the complete ctor/dtor and the
default copy/move/swap it calls are all library.sl's. that is the whole point of the
test: `Animal dog(1,2)` constructs and destructs an object whose ctor body this file
has never seen.

what each line is actually holding down:
  hello_world()             a plain declared function across the seam (the first slice).
  Integer / Color:kRed      an alias + enum from the header. the declaration IS the
                            definition for those, so they cost no linkage at all.
  Animal dog(1,2)           a class across the seam, incl. the implicit dtor call at
                            the end of main. dog.print() links to @Animal__print — and
                            that symbol is why "is this overloaded?" must count DISTINCT
                            SIGNATURES: print's declaration and its definition are two
                            entries, so counting entries made the definer emit
                            @Animal__print.8 while this file called @Animal__print.
  Space:Float / Space:...   namespace-scoped statics.
  Space:goodbye_world()     a namespace MEMBER: it must mangle by SCOPE PATH
                            (@Space__goodbye_world), never by entry id, or this file and
                            library.sl number their entries differently and never link.
  Space:Vegetable peas(3,4) the nested-class case, same seam.
  note() / Util:tag() /     PRIVATE symbols this file defines. library.sl defines its OWN
  Widget:hum()              note(), Util:tag(), and a local class Widget with hum(), same
                            names and different bodies. none is declared in a header, so all
                            are `internal` — each TU calls its own. If a source-defined
                            function or a local-class method were external (the bug), the two
                            @note / @Util__tag / @Widget__hum defines would COLLIDE at link
                            and this program would not build. (Widget also proves the CLASS
                            path: a `.sl`-local class's methods are internal, unlike a header
                            class's, which stay external so importers link to them.)
the golden's line ORDER is load-bearing: the two dtors run in reverse declaration order
at the close of main.

the NoCtor negatives below are the same rule as the sibling's, and that is the point —
the ban is about the CLASS being declared in a header, not about which source file this
is. neither file may add one.
*/

import slids.memory;
import slids.string;

import library;
/* a template header this TU imports but never DEMANDS from: the compile writes
   no demand file (and removes a stale one — the pool is every .sli in the
   build dir, so a leftover would keep asking tmpl_lib2's instantiation stage
   for flavors this TU no longer names). tmpl_lib2's compile still runs after
   this one, with nothing to instantiate for it. */
import tmpl_lib2;
/* Pack: an incomplete class whose completer cannot fold its size (extra.slh). */
import extra;
alias slids;

/* PRIVATE to this TU — same names as library.sl's, distinct bodies. A free function,
   a namespace member, and a local CLASS METHOD: all three mangle to the same symbol as
   library.sl's (`@note`, `@Util__tag`, `@Widget__hum`), and coexist only because none
   is header-declared, so each is `internal` and each TU calls its own. */
void note() {
    println(String + "consumer: note");
}

int priv_ = 5;   /* .sl-LOCAL (not in the header) — PRIVATE, same name as library's 6 */

Util {
    void tag() {
        println(String + "consumer: Util:tag");
    }
}

Widget() {
    void hum() {
        println(String + "consumer: Widget:hum");
    }
}

/* returns an OPAQUE class by value across the seam: the caller's result slot is sized at
   runtime (@String__$sizeof) and the return is built into it by NRVO — no copy. */
/* GLOBALS of runtime-sized types (the old negatives). A global's storage is static and
   none of these has a static size here, so the `@`-symbol holds a POINTER: the group's
   first-touch ctor thunk heap-allocates the object (the size value, then the routed
   @C__$ctor — exactly a `new`), and the registered dtor thunk destroys and frees it
   (exactly a `delete`). Never touched, never allocated. Every access loads the slot
   after the touch that fills it. A mixed group keeps its static members static; only
   the runtime-sized member moves to the heap, in member order, so the user `_()` sees
   it built and the user `~()` runs while it is still alive. */
global Rope g_rope;
global Rope g_ropes[2];
global Sack g_sack;
global Tagged g_tag;
global gmix(int gx = 4, Tagged gt, int gy = 25) {
    _() { gt.bump(); }
    ~() { println(String + "gmix:dtor " + gt.mark_); }
}

Rope make_string() {
    Rope s;
    return s;
}

/* A CONSUMER'S OWN METHOD on library.slh's incomplete Rope. This opening has no `...`,
   yet it does not complete Rope: it is not library's file, so it only adds members, and
   the method is private to this TU (`define internal`). bird.sl adds a same-named,
   same-signature twice_tag of its own; both link into this binary. */
Rope() {
    int twice_tag() { return tag() * 2; }
}

/* ── COMPUTED LAYOUT: local classes EMBEDDING imported incomplete classes BY VALUE.
   Each is laid out by the convention — static fields at natural offsets, an opaque
   field at the fixed opaque alignment (8) with its size loaded from the completer's
   exported @<C>__$sizeof word — so every offset below is a compile-time constant plus
   a sum of those words. */

/* ONE opaque field between statics: post_'s offset is one size word plus a constant. */
Sack(int pre_ = 2, Rope r_, int post_ = 5) { }

/* TWO different opaque classes: end_'s offset sums two exported size words — the
   multi-term case. Flat is the POD leaf:
   its fields still arrive {55, 0} through the routed @Flat__$ctor. */
Duo(Rope r_, int mid_ = 3, Flat f_, int end_ = 9) { }

/* an ARRAY of an opaque class as a FIELD: rs_[i] strides by @Rope__$sizeof at run
   time, and z_ sits past a 2·size term. */
Trio(int n_ = 1, Rope rs_[2], int z_ = 4) { }

/* a COMPUTED-layout class over a base (Tagged derives from Rope) as the embedded
   field: TCase's layout expands Tagged's, so w_ rides @Rope__$sizeof. */
TCase(Tagged t_, int w_ = 8) { }

/* Mix BY VALUE: its hidden fields (a nested Cell, an array) are built by the
   routed @Mix__$ctor inside THIS class's synthesized constructor. */
MCase(Mix m_, int k_ = 6) { }

/* a COMPLETE local class for the static iterator-difference case: the
   difference's divisor is the class's layout size, not a scalar width. */
Brick(int a_ = 1, int b_ = 2) { }

/* a computed-layout class over the owner-computed Pack, with a field past it. */
PackBox(Pack p_, int q_ = 9) { }

int32 main() {
    /* the memory manager's exit report runs after every global's dtor thunk: the
       runtime-sized globals' heap objects (g_rope, g_ropes, ...) are allocated by
       their construct thunks and freed by teardown, so every count balances. */
    memory:show_exit_report(true);

    note();
    Util:tag();
    Widget cw; cw.hum();

    // OVERLOADED header function, both arities — the cross-TU overload the old
    // per-TU entry-id suffix could not link.
    int a1 = add(10);      println(String + "add1: " + a1);
    int a2 = add(10, 20);  println(String + "add2: " + a2);

    // Same-arity overload discriminated by TYPE (int vs int64), and a TUPLE in the
    // signature — both cross the seam and must mangle identically in each TU.
    int p1 = pick(5);           println(String + "pick.int: " + p1);
    int64 big = 100;
    int p2 = pick(big);         println(String + "pick.i64: " + p2);
    /* THE VISIBILITY RULE, the public half of tmpl_test.sl's overload pin. This
       TU imports tmpl_lib2 BY NAME, so its pick(int8) is public here and the
       exact match wins: 3, where tmpl_test.sl — which reaches the same header
       only through tmpl_lib.sl — must print 1. Same program, same linked
       symbol, two answers, decided by who did the importing. */
    int8 sm8 = 5;
    int p3 = pick(sm8);         println(String + "pick.i8: " + p3);
    /* and the name half: Wrap2 is nameable here for the same reason. */
    Wrap2<int> w2(21);
    int w2d = w2.dub();         println(String + "wrap2.dub: " + w2d);
    (int, int) pr = (7, 8);
    int ps = pairsum(^pr);      println(String + "pairsum: " + ps);

    // `^` and `[]` are DISTINCT overloads — they must not share a mangled symbol.
    int y = 5;
    int pv = probe(^y);         println(String + "probe.ref: " + pv);   // int^  -> P -> int*
    int ya[2]; ya[0] = 1;
    int[] yi = ya;
    int pi = probe(yi);         println(String + "probe.iter: " + pi);  // int[] -> R -> int&

    hello_world();

    Integer x = Color:kRed; x;
    Animal dog(1,2);
    dog.print();
    int s1 = dog.sum(10);      println(String + "sum1: " + s1);      // OVERLOADED method
    int s2 = dog.sum(10, 20);  println(String + "sum2: " + s2);

    // USER OPERATORS on a header-declared class are EXTERNAL here (bodies link from
    // library.sl). Each dispatch must match a DECLARED-not-defined operator — the
    // cross-TU hole. op=(int) -> findClassOperator; op[] -> classHasOperatorArity +
    // findClassOperator; op+ -> classHasOperatorArity + stampClassBinary. Each printed
    // value pins the dispatch (the bodies offset from a plain field-init).
    Counter cn = 5;                 // default-construct, then cn.op=(5) -> n_ = 6
    println(String + "counter: " + cn.get());        // 6
    int ce = cn[0];                 // (cn.op[](0))^ -> n_ -> 6
    println(String + "counter idx: " + ce);          // 6
    Counter cs = cn + 3;            // cs.op+(cn, 3) -> n_ = 6 + 3 = 9
    println(String + "counter sum: " + cs.get());    // 9

    Space:Float f = 3.14; f;
    x = Space:Result:kSuccess;
    Space:Vegetable peas(3,4);
    peas.print();

    Space:goodbye_world();

    // Bird is declared in library.slh but defined in bird.sl — NOT the sibling. from
    // here that is invisible: same import, same construction, same call.
    Bird tweety(5,6);
    tweety.chirp();

    println(String + "who   = " + Query:who_);
    println(String + "what  = " + ::what_);
    println(String + "where = " + where_);
    println(String + "when  = " + Query:when_);

    // MUTATION across the seam: read library's init, write here, let library read+bump,
    // read library's write back — proves both TUs share ONE storage cell.
    println(String + "shared0 = " + shared_);   // 10, library's init read here
    shared_ = 99;                        // written here
    bump_shared();                       // library reads 99, writes 100
    println(String + "shared1 = " + shared_);   // 100, library's write read here

    // a COMPOUND (array) global built by the definer, read here.
    println(String + "nums  = " + nums[0] + " " + nums[1] + " " + nums[2]);
    // a header global defined in the NON-SIBLING bird.sl.
    println(String + "from_bird = " + from_bird);
    // this TU's PRIVATE priv_ (5); library's own priv_ (6) never collides.
    println(String + "consumer priv: " + priv_);

    Rope hello;
    hello.set("goodbye");
    println(String + hello.get() + " " + hello.tag());

    // THE HYBRID SHAPE: a public field before the `...` — the ANCHORED PREFIX. This TU
    // places that one field and @Hyb__$ctor places the rest, so all four spellings work
    // and the printed number says which half ran: a dropped pub_ reads 41, a placed one
    // 1041. The offset is knowable here because appending hidden fields can never move an
    // earlier one — the same fact that makes the prefix, and only the prefix, placeable.
    Hyb hy;
    println(String + "hyb default: " + hy.total());
    hy.pub_ = 10;
    println(String + "hyb write:   " + hy.total());
    // The CONSTRUCTION form: the site stores pub_, then the ctor fills hid_, so the hook
    // sees both (construct.sl's canon, here across the seam).
    Hyb hi(10);
    println(String + "hyb init:    " + hi.total());
    // The ASSIGNMENT form: default-construct, hook, THEN assign — same answer, other order.
    Hyb hv = (10);
    println(String + "hyb value:   " + hv.total());

    // A second incomplete class: default-construct it and read every FIELD KIND the
    // completer's @Mix__$ctor initialized for us (we can see none of them). Proves the
    // ctor default-fills exactly like a normal site: a=11 (default), b=0 (NO default → 0),
    // s=4 (a recursively-built Cell: p_=4 default + q_=0), r=000 (array field zeroed).
    Mix mx;
    println(String + "mix a=" + mx.a() + " b=" + mx.b() + " s=" + mx.s()
            + " r=" + mx.r(0) + mx.r(1) + mx.r(2));

    // SIZEOF IS THE ELEMENT STRIDE, for a PUBLIC INCOMPLETE class. The importer cannot see
    // the layout, so both numbers come from the completer's one exported @C__$sizeof — and
    // they have to BE one number. A hand-rolled container allocates `sizeof(T) * n` bytes
    // and then indexes through `T[]`; lib/hdr/vector.sl is exactly that, so if sizeof were
    // the TRUE size while the index path strode the kOpaqueAlign-rounded one, every such
    // container would write past its buffer. It did: Mix is 28 bytes and rounds to 32, so
    // before 2026-10-14 sizeof(Mix) was 28 against a 32-byte stride, and Vector<Mix> would
    // have overrun by 4 bytes per element.
    // The stride here is MEASURED, not asserted against a literal — the delta between two
    // real element addresses is whatever emitElemAddr actually emits — so these rows stay
    // honest if Mix's fields ever change. Mix (hidden fields, rounds 28->32) and Tagged
    // (computed layout past an opaque base, also rounds) are the discriminating cases; Rope
    // is the control, already a multiple of kOpaqueAlign, where the two agreed all along.
    Mix zm[3];
    intptr zm_of = sizeof(zm);
    intptr zm_1 = sizeof(Mix);
    intptr zm_step = (<intptr> ^zm[1]) - (<intptr> ^zm[0]);
    bool zm_ok = zm_1 == zm_step;
    bool zm_tot = zm_of == zm_1 * 3;
    println(String + "mix stride: " + zm_ok + " " + zm_tot);

    Tagged zt[3];
    intptr zt_of = sizeof(zt);
    intptr zt_1 = sizeof(Tagged);
    intptr zt_step = (<intptr> ^zt[1]) - (<intptr> ^zt[0]);
    bool zt_ok = zt_1 == zt_step;
    bool zt_tot = zt_of == zt_1 * 3;
    println(String + "tagged stride: " + zt_ok + " " + zt_tot);

    Rope zr[3];
    intptr zr_of = sizeof(zr);
    intptr zr_1 = sizeof(Rope);
    intptr zr_step = (<intptr> ^zr[1]) - (<intptr> ^zr[0]);
    bool zr_ok = zr_1 == zr_step;
    bool zr_tot = zr_of == zr_1 * 3;
    println(String + "rope stride: " + zr_ok + " " + zr_tot);

    // A POD incomplete class (no hooks). The importer can't see its fields, so it must
    // still call @Flat__$ctor — the "trivial POD, construct nothing" shortcut would leave
    // a_ / b_ uninitialized here. Expect a=55 (default), b=0 (no default).
    Flat fl;
    println(String + "flat a=" + fl.a() + " b=" + fl.b());

    // Cross-TU TRANSFER of an opaque class: its copy / move / swap ops are SYNTHESIZED and
    // EXTERNAL (library.sl emits them), so each call here links to the sibling's symbol.
    // str_ stays null (the importer can't set tag_, and copying a buffer-owning Rope would
    // double-free on its shallow memberwise copy — a Rope-semantics matter, not an opaque
    // one), so these prove the external transfer symbols link and the runtime-sized instances
    // build, copy, and destroy without crashing. tag_ is the default 7 throughout.
    // A class DERIVING from an opaque base. Its own fields are declared in the header and
    // ARE reachable here — but they sit past a base whose size only the sibling knows, so
    // each offset is the convention over @Rope__$sizeof rather than a folded constant.
    // The site fills them (the base routes through @Rope__$ctor): mark_=3 and pad_='!'
    // from their defaults, extra_ has NO default so construction must zero it.
    Tagged tg;
    println(String + "tagged mark=" + tg.mark_ + " pad=" + tg.pad_ + " extra=" + tg.extra_);

    // WRITE through those offsets, then read back through a METHOD the sibling compiled
    // by the same convention. The two halves have to land on the same bytes: if they ever
    // disagreed, the write and the read would pass each other.
    tg.mark_ = 40;
    tg.extra_ = 7;
    println(String + "tagged wrote mark=" + tg.mark() + " extra=" + tg.extra_);
    tg.bump();
    println(String + "tagged bumped=" + tg.mark());

    // BASE methods called on a DERIVED receiver, and a base field read by a derived method
    // over there. The base kept slot 0, so the receiver needs no adjustment at all.
    tg.set("derived");
    println(String + "tagged base: " + tg.get() + " " + tg.tag() + " " + tg.basetag());
    println(String + "tagged reach: " + tg.basereach());   // 114

    // UPCAST across the seam: a Tagged passed where a Rope^ is wanted. Free for the same
    // reason — slot 0 — which is why the layout keeps the base FIRST and pays for the
    // derived fields instead.
    println(String + "tagged upcast tag: " + strtag(^tg));

    // A single `new` of a derived-from-opaque class: malloc'd at the runtime size, fields
    // reached by the convention exactly as the stack instance's are.
    Tagged^ tp = new Tagged;
    tp^.mark_ = 99;
    println(String + "tagged new: " + tp^.mark());
    delete tp;

    // Cross-TU TRANSFER of a derived class — copy / move / swap / assign each route to the
    // sibling's synthesized @Tagged__$*, which transfers the opaque base sub-object too.
    // Left with a null base str_ (see the Rope note above), so only mark_ is read back.
    Tagged tc; tc.mark_ = 21; Tagged tc2 = tc;         println(String + "tagged copy: " + tc2.mark_);
    Tagged tm; tm.mark_ = 22; Tagged tm2 <-- tm;       println(String + "tagged move: " + tm2.mark_);
    Tagged ts1; Tagged ts2; ts2.mark_ = 23; ts1 <--> ts2;  println(String + "tagged swap: " + ts1.mark_);
    Tagged ta; ta.mark_ = 24; Tagged tb; tb = ta;      println(String + "tagged assign: " + tb.mark_);

    // An INITIALIZER on a derived-from-opaque class: the site places the derived fields
    // past the base (Rope's fields are all private — no slot of the list reaches it), the
    // base routes through @Rope__$ctor.
    {
        Tagged ti(1, '?');
        println(String + "tagged init: " + ti.mark_ + " " + ti.pad_ + " " + ti.extra_);
    }

    Rope cp; Rope cp2 = cp;        println(String + "copy tag: " + cp2.tag());
    Rope mv; Rope mv2 <-- mv;      println(String + "move tag: " + mv2.tag());
    Rope sw1; Rope sw2; sw1 <--> sw2;  println(String + "swap tag: " + sw1.tag());
    Rope asrc; Rope adst; adst = asrc; println(String + "assign tag: " + adst.tag());
    Rope rv = make_string();         println(String + "return tag: " + rv.tag());

    // ── COMPUTED LAYOUT (the by-value embedding rejection is repealed) ──
    // A local class with an opaque field: statics before AND after the opaque one,
    // read/written directly, plus the opaque field driven through its methods.
    Sack sk;
    sk.r_.set("packed");
    println(String + "sack: " + sk.pre_ + " " + sk.r_.get() + " " + sk.r_.tag()
            + " " + sk.post_);
    sk.post_ = 50;
    println(String + "sack post: " + sk.post_);

    // TWO opaque leaves (Rope + the POD Flat): the multi-term offset, and the POD
    // routed-fill check (f_ must arrive {55, 0} even though Flat has no hooks).
    Duo du;
    println(String + "duo: " + du.mid_ + " " + du.f_.a() + " " + du.f_.b()
            + " " + du.r_.tag() + " " + du.end_);

    // an ARRAY FIELD of an opaque class: per-element construction, runtime stride,
    // and a static field past the 2·size term.
    Trio tr;
    tr.rs_[0].set("zero");
    tr.rs_[1].set("one");
    println(String + "trio: " + tr.n_ + " " + tr.rs_[0].get() + " "
            + tr.rs_[1].get() + " " + tr.rs_[1].tag() + " " + tr.z_);

    // a LOCAL ARRAY of an opaque class (the old negative): runtime-sized alloca,
    // stride off @Rope__$sizeof, each element routed through @Rope__$ctor/$dtor.
    Rope ra[3];
    ra[1].set("mid");
    println(String + "rope arr: " + ra[0].tag() + " " + ra[1].get());

    // a TUPLE SLOT holding an opaque class (the old negative).
    (Rope, int) tp2;
    tp2[1] = 12;
    println(String + "tuple slot: " + tp2[0].tag() + " " + tp2[1]);

    // TRANSFERS of the embedding class: the synthesized memberwise ops route the
    // Rope member through the sibling's @Rope__$copy/move/swap (never a blit).
    Sack sc; sc.post_ = 60; Sack sc2 = sc;   println(String + "sack copy: " + sc2.post_ + " " + sc2.r_.tag());
    Sack sm; sm.post_ = 61; Sack sm2 <-- sm; println(String + "sack move: " + sm2.post_);
    Sack sx1; Sack sx2; sx2.post_ = 62; sx1 <--> sx2; println(String + "sack swap: " + sx1.post_);
    Sack sa; sa.post_ = 63; Sack sb; sb = sa; println(String + "sack assign: " + sb.post_);

    // a single `new` of an embedding class: malloc'd at the convention size.
    Sack^ sp2 = new Sack;
    sp2^.post_ = 70;
    println(String + "sack new: " + sp2^.post_ + " " + sp2^.r_.tag());
    delete sp2;

    // ── HEAP ARRAYS of runtime-sized elements (the old negatives). `new C[n]`
    // mallocs n x the CONVENTION stride (@C__$sizeof), lays down the count cookie
    // whenever the element is opaque-bearing (the same gate delete reads — hooks or
    // not), and constructs / destroys every element through the routed chain,
    // addressed by the one element funnel: `p[i]` here and delete's reverse loop
    // land on the same bytes.
    Rope[] hr = new Rope[3];
    hr[1].set("heap");
    hr[2].set("tail");
    println(String + "heap rope: " + hr[0].tag() + " " + hr[1].get() + " " + hr[2].get());
    delete hr;
    // the POD opaque leaf: no hooks, yet the cookie and @Flat__$ctor still apply —
    // every element must arrive {55, 0}.
    Flat[] hf = new Flat[2];
    println(String + "heap flat: " + hf[0].a() + " " + hf[1].b() + " " + hf[1].a());
    delete hf;
    // an EMBEDDING (computed-layout) element: the static fields default-filled at
    // the convention offsets, the Rope slot ctor-owned.
    Sack[] hs = new Sack[2];
    hs[1].post_ = 71;
    println(String + "heap sack: " + hs[0].pre_ + " " + hs[0].post_ + " "
            + hs[1].post_ + " " + hs[1].r_.tag());
    delete hs;
    // a derived-from-opaque (computed-layout) element. Tagged prints its hooks, so
    // the element COUNT and the REVERSE destruction order are visible.
    Tagged[] ht = new Tagged[2];
    ht[0].bump();
    ht[1].bump(); ht[1].bump();
    println(String + "heap tagged: " + ht[0].mark() + " " + ht[1].mark_);
    delete ht;

    // ── RUNTIME-SIZED GLOBALS (declared at file scope above): a bare opaque, an
    // array of them, a computed-layout class, a derived-from-opaque class (its hooks
    // print at first touch and at teardown), a mixed group, address-of, and the
    // HEADER global — written here, read back by the sibling through the one slot.
    g_rope.set("global rope");
    println(String + "global rope: " + g_rope.get() + " " + g_rope.tag());
    g_ropes[1].set("g1");
    println(String + "global ropes: " + g_ropes[0].tag() + " " + g_ropes[1].get());
    g_sack.post_ = 81;
    println(String + "global sack: " + g_sack.pre_ + " " + g_sack.post_ + " "
            + g_sack.r_.tag());
    g_tag.bump();
    println(String + "global tagged: " + g_tag.mark() + " " + g_tag.mark_);
    println(String + "global group: " + gmix:gx + " " + gmix:gt.mark_ + " " + gmix:gy);
    Rope^ gp = ^g_rope;
    println(String + "global addr: " + gp^.get());
    hrope.set("header rope");
    println(String + "header rope: " + hrope.get() + " " + hrope_tag());

    // THE SEAM TEST: Crate is a HEADER class embedding Rope, so both TUs compute
    // its layout independently by the convention. A direct write here must be seen
    // by a method the sibling compiled, and vice versa.
    Crate ho;
    ho.tail_ = 33;
    println(String + "crate direct->method: " + ho.tail());
    ho.stamp(44);
    println(String + "crate method->direct: " + ho.tail_ + " id=" + ho.id_
            + " rope=" + ho.r_.tag());

    // a derived-from-opaque leaf (Tagged prints its hooks) and a deep-hidden leaf (Mix).
    TCase tc3;
    println(String + "tcase: " + tc3.t_.mark_ + " " + tc3.w_);
    MCase mc;
    println(String + "mcase: " + mc.m_.a() + " " + mc.m_.s() + " " + mc.k_);

    // ── ITERATOR ARITHMETIC over runtime-sized elements: `iter ± int` and
    // `iter - iter` stride by the SAME convention size the array layout uses
    // (@Rope__$sizeof / the layout expression) — never the opaque
    // placeholder's single byte. The identities against the array-index path
    // pin the agreement; the difference pins the divisor.
    int it1 = 0;
    Rope[] rp0 = ra;              // the Rope[3] local above, decayed
    Rope[] rp1 = rp0 + 1;
    Rope[] rp2 = rp1 + 2 - 1;     // the minus path
    intptr rn = rp2 - rp0;
    if (rn == 2 && (<intptr> rp1) == (<intptr> ^ra[1])
        && (<intptr> rp2) == (<intptr> ^ra[2])) {
        it1 = 1;
    }
    println(String + "iter opaque: " + it1);

    // an EMBEDDING (computed-layout) element: the stride is the convention
    // expression rather than a single exported symbol.
    int it2 = 0;
    Sack sarr[2];
    Sack[] sp0 = sarr;
    Sack[] sp1 = sp0 + 1;
    intptr sn = sp1 - sp0;
    if (sn == 1 && (<intptr> sp1) == (<intptr> ^sarr[1])) {
        it2 = 1;
    }
    println(String + "iter computed: " + it2);

    // the OTHER iterator steps ride the same funnel: `iter[i]` indexing and
    // the `++`/`--` bump.
    int it4 = 0;
    Rope[] qp = rp0;
    ++qp;
    ++qp;
    --qp;
    if ((<intptr> qp) == (<intptr> ^ra[1])
        && (<intptr> ^rp0[2]) == (<intptr> ^ra[2])) {
        it4 = 1;
    }
    println(String + "iter bump: " + it4);

    // a COMPLETE class element: the static path — the difference's divisor is
    // the class's layout size (the scalar-only divisor used to assert here).
    int it3 = 0;
    Brick ba[3];
    Brick[] bp0 = ba;
    Brick[] bp2 = bp0 + 2;
    intptr bn = bp2 - bp0;
    if (bn == 2 && (<intptr> bp2) == (<intptr> ^ba[2])) {
        it3 = 1;
    }
    println(String + "iter static: " + it3);

    // sizeof over the seam: an opaque size is an exported word, an embedding
    // class's a convention expression. Relations, not absolutes, so the golden
    // survives library-side field edits.
    int size_ok = 0;
    if (sizeof(Rope) > 0 && sizeof(Sack) >= sizeof(Rope)
        && sizeof(Duo) >= sizeof(Sack)) {
        size_ok = 1;
    }
    println(String + "sizeof ok: " + size_ok);

    // OWNER-COMPUTED layout across the seam: Pack's size word is filled by the
    // layout preamble from @Rope__$sizeof. A local, an array (the stride), and a
    // computed-layout class embedding Pack with a field past it.
    Pack pk(5);
    println(String + "pack = " + pk.total());
    Pack pks[2];
    println(String + "packs = " + (pks[0].total() + pks[1].total()));
    PackBox pbx;
    println(String + "packbox = " + (pbx.p_.total() + pbx.q_));

    // library.slh's MapNode filter + library.sl's private one, read in library.sl.
    println(String + "map probe = " + map_probe());   // 11055

    // library.slh's filter DECLARES methods on Map<int, int>; library.sl defines and
    // calls them (extra.slh declares its own lib_sum on the same flavor).
    println(String + "lib map probe = " + lib_map_probe());   // 770

    // one flavor, three spellings across the seam: qualified decl, bare def, alias arg.
    Map<int, int> mcount;
    mcount.insert(1, 1);
    mcount.insert(2, 2);
    println(String + "map count = " + map_count(^mcount) + " " + map_count_keyed(^mcount));   // 2 20

    // two same-named templates in two namespaces: distinct class symbols.
    la:Twin<int> twa(1);
    lb:Twin<int> twb(2);
    la:Twin<int> twa2 = twa;
    lb:Twin<int> twb2 = twb;
    println(String + "twins = " + twa2.get() + " " + twb2.get());   // 101 202

    // a method this TU adds to Rope, and one extra.slh declares and extra.sl defines.
    Rope rp;
    println(String + "rope reopen = " + rp.twice_tag() + " " + rp.ext_tag());   // 14 1007

    // DELETED members across the seam: an incomplete class over an uncopyable private
    // field, and a header class whose derived class deletes a method.
    Vault vault;
    Vault^ vheap = new Vault;
    println(String + "vault = " + vault.code() + " " + vheap^.code());     // 1234 1234
    delete vheap;
    Sealed sealed(21);
    println(String + "sealed = " + sealed.peek() + " " + sealed.Locked:turn());  // 21 42

    return 0;
}

/*
in a source file, we cannot add a ctor/dtor or copy, move, swap operator to a class
first declared in a header file. the rule is the same here as in the sibling: it is
about the class being declared in a header, not about which source file this is.
*/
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

/* the block re-open spelling is the same addition. */
//-EXPECT-ERROR: cannot add a constructor
//NoCtor() { _() {} ~() {} }

/*
Rope is declared incomplete in the header (`Rope(...)`) and completed in library.sl,
so from HERE its layout is opaque: this TU knows the class exists and can name its methods,
but not its fields, size, or offsets. Holding one by pointer, a bare local, a `new`, AND —
since the COMPUTED-LAYOUT landing — embedding one by value (a class field, an array
element, a tuple slot: see the Sack/Duo/Trio/Crate tests in main) are all legal: the
container is laid out by the cross-TU convention off the completer's exported absolute
sizes. What REMAINS illegal is exactly what still needs a fact this TU cannot have:
  - reaching a hidden field / passing a construction initializer (no field to see);
  - a BY-VALUE parameter (the standing rule for every class: non-primitives pass
    by pointer).
A GLOBAL of any of these is legal too (the file-scope g_* above): static storage can't
be runtime-sized, so the symbol holds a pointer to a heap object built on first touch.
*/

//-EXPECT-ERROR: has no field 'str_'
//void neg_field() { Rope h; int x = h.str_; x; }

/* An initializer here would be setting fields that belong to the completer, so the
   message says that rather than counting the fields this file can see (it sees none,
   which read as a claim about the TYPE). The gate is INITIALIZER-LIST syntax — a tuple
   child — so the `= (tuple)` form lands in the same arm, while a same-class copy
   (`Rope cp2 = cp`, live above) keeps the whole-value path it had. */
//-EXPECT-ERROR: has private fields that cannot be set using initializer list syntax
//void neg_init() { Rope s("x"); s; }

//-EXPECT-ERROR: has private fields that cannot be set using initializer list syntax
//void neg_init_tuple() { Rope s = ("x", 2); s; }

/* THE SAME RULE ONE STEP IN: an opaque class as a FIELD (Sack's `r_`). It reaches a
   different arm — the field loop constructs the subobject, so the whole-object arms
   above never see it — and only that loop still knows WHICH field and whose, so the
   message names both. Slot 0 fills `pre_`, slot 1 is the Rope. Both spellings land
   here because Rope has no op= that accepts the value; a field class that HAS one
   keeps the "cannot dispatch 'C.op='" message instead (construct.sl's Boxed). */
//-EXPECT-ERROR: of 'Sack' has type 'Rope', whose private fields cannot be set
//void neg_field_init() { Sack k(1, "x"); k; }

//-EXPECT-ERROR: of 'Sack' has type 'Rope', whose private fields cannot be set
//void neg_field_init_value() { Sack k = (1, "x", 3); k; }

/* THE HYBRID SHAPE, over-filled. Both in-arity spellings are POSITIVES now (hyb init /
   hyb value in main); what is left to reject is a list that reaches PAST the anchored
   prefix, and the count is the right story there: the private tail is not a slot a
   consumer can see, so it is not one it may supply. */
//-EXPECT-ERROR: has 1 field(s) but 2 initializer(s)
//void neg_hyb_over() { Hyb h(10, 2); h; }

/* BY-VALUE parameters are prohibited — the standing non-primitive rule; an opaque
   class gets no special dispensation. */
//-EXPECT-ERROR: A non-primitive parameter must be a pointer
//int neg_param(Rope r) { return 0; }

/* A DOTTED import names a path under an -I root (slids.string -> slids/string.slh);
   the error names the path it looked for. */
//-EXPECT-ERROR: Cannot find 'slids/no_such_module.slh' on the import path.
//import slids.no_such_module;

/* A method library.slh's filter DECLARES on Map<int, int> is library.sl's to define: a
   filter in any other file defining the same signature is rejected (one definition). */
//-EXPECT-ERROR: only that header's source file may define it
//LibMap() { int lib_scaled(int k) { return k; } }

/* library.slh and extra.slh EACH declare lib_sum on Map<int, int>: two methods (two
   symbols, both linked). Here both headers are visible, so the call cannot pick. */
//-EXPECT-ERROR: Ambiguous call to 'lib_sum'; multiple overloads match.
//int neg_two_owners() { LibMap m; return m.lib_sum(); }

/* A CONSUMER'S RE-OPEN of library.slh's plain class Rope. Fields belong to the class's
   completer: an opening with fields completes Rope here, without its hooks. */
//-EXPECT-ERROR: The file that closes class 'Rope' must define its constructor and destructor.
//Rope(int bad_ = 0) { }

/* a template method would be instantiated per TU: not a consumer's to add. */
//-EXPECT-ERROR: A source file's re-open of another module's class cannot add a template method.
//Rope() { U pick<U>(U u) { return u; } }

/* extra.slh declares Rope:ext_tag; only extra.sl may define it. */
//-EXPECT-ERROR: is declared by another header's re-open of this class; only that header's source file may define it.
//Rope() { int ext_tag() { return 0; } }

/* DELETED in the header, so a compile error here, not a link error. */
//-EXPECT-ERROR: Variables of type 'Vault' are not copyable.
//void negDeleted() {
//    Vault a;
//    Vault b;
//    a = b;
//}

//-EXPECT-ERROR: because ancestor class 'Locked' is not copyable
//void negDeleted() {
//    Sealed a;
//    Sealed b;
//    a = b;
//    a.peek();
//}

//-EXPECT-ERROR: 's' cannot call 'turn' because class 'Sealed' deleted the method.
//void negDeleted() {
//    Sealed s;
//    s.turn();
//}

/* the header is the only place to delete a member of its class. */
//-EXPECT-ERROR: 'peek' must be deleted in the header that declares class 'Sealed'.
//Sealed() { int peek() = delete; }

//-EXPECT-ERROR: A source file cannot add a copy operator to class 'NoCtor'
//NoCtor() { op=(NoCtor^ rhs) = delete; }
