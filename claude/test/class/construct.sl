/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test class construction and destruction.

    Class (field-list) {body}

the constructor (ctor) is called immediately after initialization (see initialize.sl).
the destructor (dtor) is called at end of scope.
the ctor and dtor are called exactly once each.
ctor/dtor are hooks executed at the start and end of the object's scope.
ctor/dtor have no author define-able parameters.

ctor/dtor are optional.
they must appear together.
defining one without the other is a compile error.
the compiler will generate default (possibly) ctor/dtor if the author does not.

example class declarations:

    Class(int a, int b) {
        _() {
            println(String + "Class:ctor");
        }
        ~() {
            println(String + "Class:dtor");
        }
    }

    Pair(String s, String t) {
        _() {
            println(String + "Pair:ctor");
        }
        ~() {
            println(String + "Pair:dtor");
        }
    }

example instantiation:

    Class cls;

the primary object of this test file is to ensure that every possible
code path handles class construction and destruction properly.

there are two syntactical shapes for object instantiation:
instantiation by 1) tuple or 2) assignment.
the two shapes are somewhat interchangeable.

    Class name ( initializer ) ;
    Class name = initializer ;

initializer-list syntax copies fields iteratively and recursively.
then the constructor is called.
simple copies only.
assignment operators are not allowed.

    Class name(1, 2);

    is equivalent to:
        name.a = 1;
        name.b = 2;
        name._();

    Pair pair("hello", "world");

    error:
        assigning a string literal to a String class is not a simple copy.
        it requires an assignment operator.

the construct-assignment syntax initializes class fields with default values.
the constructor hook is called.
then we check for (and use) a matching user defined assignment operator.
if there is none and the rhs is a scalar, tuple, or array then the fields
are assigned iteratively and recursively from the rhs elements.
assignment operators are used when appropriate.

    Class name = (1,2);

    is equivalent to:
        name.a = 0;
        name.b = 0;
        name._();
        name.a = 1;
        name.b = 2;

    Pair pair = ("hello", "world");

    is equivalent to:
        pair.a; // default construction
        pair.b; // default construction
        pair._();
        pair.a.op=("hello");
        pair.b.op=("world");

possible exception for optimization:
a plain-old-data object construct-assigned from another object of the same
type with no matching user defined assignment operator copies the fields.

    PodClass lhs = rhs;

    is equivalent to:
        lhs.a = rhs.a;
        lhs.b = rhs.b;
        lhs._();

canon clarification regarding the construction sequence:

    Class obj;  -->
        initialize all fields to default values.
        call the ctor hook.

    Class obj( initialization-tuple ); -->
        initialize fields from the initialization tuple.
        simple copies only.
        initialize remaining fields to default values.
        call the ctor hook.

    PodClass obj = same-pod-class-initializer;
        initialize fields from the initialization pod object.
        call the ctor hook.

    Class obj = rhs-with-assignment-operator; -->
        initialize all fields to default values.
        call the ctor hook.
        call the assignment operator.

    Class obj = initialization-tuple; -->
        initialize all fields to default values.
        call the ctor hook.
        assign fields from the initialization-tuple elements
        - iteratively and recursively.

notes:

naming conventions are optional.
they are never used to resolve parse.

this file covers construction/destruction.
other class features are hendled elsewhere.

things to test:
    ctor/dtor balance
    all code paths calls ctor/dtor
    array/tuple of class
    copy, move (in operator.sl)
    new/delete
    placement new/obj.~();
    loops, break, continue
    if, else
    return
    returned by function

deferred tests:
    temporary class objects in expressions and type conversions.
*/

/*
claude says:

ctor/dtor are NOT the constructor — fields are initialized first (see
initialize.sl), then the ctor runs as a hook, the dtor as a hook at scope exit.
they are call-if-needed: a trivial class (no hooks and no hook-carrying field)
emits no calls at all; a synthesized ctor/dtor exists only to run a field's
hooks in declaration / reverse-declaration order. forward declarations are
allowed but must be defined. the destructor-balance invariant — every instance
destroyed once, in reverse declaration order, on every exit (block end /
return / break / continue) — rides a scope chain threaded through codegen
alongside the loop context, gated by completion so we never emit after a
terminator.
*/

import slids.string;
alias slids;

CtorDtor(int c_) {
    _() {
        println(String + "CtorDtor:ctor: " + c_);
    }
    ~() {
        println(String + "CtorDtor:dtor: " + c_);
    }
}

/* the two instantiation shapes are NOT interchangeable: `X x(a,b)` field-list-constructs
   in place, so the ctor hook reads what was passed, while `X x = (a,b)` default-constructs
   (the hook reads the DEFAULTS) and then assigns — here through op=((int,int)^), since a
   user op= accepting the whole value wins over the per-field walk. */
TupleInit(int p_, int q_) {
    _() { println(String + "TupleInit:ctor: (" + p_ + "," + q_ + ")"); }
    ~() { println(String + "TupleInit:dtor: (" + p_ + "," + q_ + ")"); }
    op=( (int, int)^ t ) {
        p_ = t^[0];
        q_ = t^[1];
        println(String + "TupleInit:op=tuple: (" + p_ + "," + q_ + ")");
    }
}

/* a class with a SCALAR op= — for the scalar-value explode and the construction-vs-value
   collapse guard: `ScalarOp(5)` (construction) must field-list, while `= 5` must op=. */
ScalarOp(int v_) {
    _() { println(String + "ScalarOp:ctor: " + v_); }
    ~() { println(String + "ScalarOp:dtor: " + v_); }
    op=(int x) { v_ = x; println(String + "ScalarOp:op=int: " + v_); }
}

/* a class with a class-typed FIELD, and the clearest place the two shapes part. In the
   CONSTRUCTION spelling (`Boxed bx(7,(1,2))`) the field FIELD-LISTS (one ctor, no op=). In the
   VALUE-INIT spelling (`Boxed bx = (7,(1,2))`) the field is default-constructed with everything
   else and then ASSIGNED — its op= dispatches, because the assignment happens after the
   enclosing ctor instead of inside it. A field COPY in the CONSTRUCTION spelling
   (`Boxed bx(7, t)`) is still rejected: there the transfer would have to hoist into the
   enclosing ctor, which it cannot (splitTransferInit's field note / todo). */
Boxed(int tag_, TupleInit inner_) {
    _() { println(String + "Boxed:ctor: " + tag_); }
    ~() { println(String + "Boxed:dtor: " + tag_); }
}

/* TRIVIAL (POD) classes: no ctor/dtor. A trivial class-typed FIELD is exempt from the
   field-transfer rejections a hook-bearing one triggers — a copy from an lvalue, a move from a
   call rvalue, and a value-init all stay legal, because the blit is byte-for-byte correct with
   no op= / ctor to skip or observe. */
Pod(int a_, int b_, int c_) { }
SuperPod(Pod p_, int d_) { }
Pod makePod() { return Pod(1, 2, 3); }

// All fields have AUTHOR DEFAULTS, so an EMPTY init slot (`Defs d(,2,3)`) is observable —
// the defaulted position reads its default (7/8/9), distinct from a provided value.
Defs(int a_ = 7, int b_ = 8, int c_ = 9) { }

Aop(int v_) { _(){} ~(){} op=(int x) { v_ = x; } }
Bw(Aop a_) { }
Cw(Bw b_) { }
Dw(Cw c_) { }
Multi(int x_, Aop a_, int y_) { }
Bw : HasBaseWithOp(int own_) { }   // base Bw (contains Aop) is slot 0

/* the trivial-BUCKET transfer classes: a user op= / op<-- but NO ctor and NO dtor. Every
   field negative above uses a field class WITH a ctor/dtor (TupleInit, Aop, Bw-contains-Aop),
   so it rejects through the `needs_ctor || needs_dtor` gate. These two reject ONLY through the
   direct operator scan (userSelfTransferOpId) — the gate and findClassOperator both miss a
   trivial-bucket class's self-op. Delete that scan and the two negatives below go GREEN (a
   silent blit past the operator), which is the regression they guard. */
CopyOnly(int v_) { op=(CopyOnly^ r) { v_ = r^.v_; } }           // op=-only, no _()/~()
MoveOnly(int v_) { op<--(mutable MoveOnly^ r) { v_ = r^.v_; } }  // op<--only, no _()/~()
HoldCopy(CopyOnly a_) { }
HoldMove(MoveOnly a_) { }
MoveOnly mkMoveOnly() { return MoveOnly(1); }

/* the RETURN slot is the declarator funnel's twin: a single class returned from a VALUE
   binds `_$ret` and op='s / field-lists in place (NRVO builds it in the caller's slot). */
TupleInit retTuple()  { return (1, 2); }   /* value op=((int,int)^) */
ScalarOp   retScalar() { return 7; }        /* value op=(int) */

/* RAII: a class that frees a heap resource it owns in its destructor — `delete` of a
   FIELD (delete takes any pointer lvalue, not just a variable). */
Resource(int^ data_) {
    _() {
        println(String + "Resource:ctor");
    }
    ~() {
        println(String + "Resource:dtor");
        delete data_;
    }
}

ForwardCtorDtor(int d_) {
    /* ctor/dtor forward declaration. */
    _();
    ~();

    /* ctor/dtor forward re-declaration. */
    _();
    ~();

    /* ctor/dtor definition. */
    _() {
        println(String + "ForwardCtorDtor:ctor: " + d_);
    }
    ~() {
        println(String + "ForwardCtorDtor:dtor: " + d_);
    }

    /* ctor/dtor aft-ward declaration. weird but allowed. */
    _();
    ~();
}

SynthesizedCtorDtor(
    CtorDtor field1_,
    CtorDtor field12_
) {
    /* no explicit ctor/dtor. */
}

/*
a 3-deep hook chain. each level has BOTH an explicit ctor/dtor AND a class-typed
field — so a field's ctor runs before the level's own ctor, and the level's own
dtor runs before the field's dtor. construction descends Leaf->Middle->Deep;
destruction unwinds the mirror Deep->Middle->Leaf.
*/
Leaf(int v_) {
    _() { println(String + "Leaf:ctor " + v_); }
    ~() { println(String + "Leaf:dtor " + v_); }
}
Middle(Leaf leaf_) {
    _() { println(String + "Middle:ctor"); }
    ~() { println(String + "Middle:dtor"); }
}
Deep(Middle mid_) {
    _() { println(String + "Deep:ctor"); }
    ~() { println(String + "Deep:dtor"); }
}

/* class with field class defined later. */
Now(Later later_) {
    _() { println(String + "Now:ctor: " + later_.x_); }
    ~() { println(String + "Now:dtor: " + later_.x_); }
}
Later(int x_) {
    _() { println(String + "Later:ctor: " + x_); }
    ~() { println(String + "Later:dtor: " + x_); }
}

/*
destruction on a NON-block exit: a mid-function return tears down the locals
constructed so far, in reverse order, BEFORE control leaves. each path builds a
different second local, so only the actually-constructed instances are destroyed.
*/
int early_return(int v) {
    CtorDtor a(1);
    if (v > 0) {
        CtorDtor b(2);
        return 10;          /* tears down 2 then 1 */
    }
    CtorDtor c(3);
    return 20;              /* tears down 3 then 1 */
}

/* a hook local in a loop body is destroyed every iteration — including on the
   continue path and the break path. */
int loop_break_continue(int n) {
    int i = 0;
    while (i < n) {
        ++i;
        CtorDtor a(i);
        if (i == 2) { continue; }   /* dtor before continuing */
        if (i == 4) { break; }      /* dtor before breaking */
    }
    return 0;
}

/* conditional construction: only the taken branch's instance is built + torn down. */
int if_else(int v) {
    if (v > 0) {
        CtorDtor a(11);
    } else {
        CtorDtor b(12);
    }
    return 0;
}

/* returned by function (by value): the object is constructed and destructed
   exactly once (the by-value return is elided into a single instance). */
CtorDtor makeCtorDtor(int v) {
    CtorDtor local(v);
    return local;
}

/* a hook local in a FOR-RANGE body is destroyed every iteration. */
int for_range(int n) {
    for (i : 0..n) {
        CtorDtor a(i);
    }
    return 0;
}

/* a hook local in a DO-WHILE body is destroyed every iteration (incl. the first). */
int do_while(int n) {
    int i = 0;
    while {
        CtorDtor a(i);
        ++i;
    } (i < n);
    return 0;
}

/* a hook local in a SWITCH clause is destroyed at the clause's block scope. */
int switch_clause(int v) {
    switch (v) {
    1: { CtorDtor a(81); }
    2: { CtorDtor b(82); }
    }
    return 0;
}

/* a LABELED break tears down hook locals in BOTH the inner and outer loop scopes. */
int labeled_break(int n) {
    int i = 0;
    while (i < n) {
        CtorDtor a(91);
        ++i;
        int j = 0;
        while (j < n) {
            CtorDtor b(92);
            ++j;
            break outer;
        }
    } :outer;
    return 0;
}

int32 main() {

    /*
    ensure a class with no explicit ctor/dtor
    has a synthesized ctor/dtor that calls the
    ctors of its fields in declaration order
    and the dtors of its fields in reversed order.
    */
    {
        println(String + "expect ctors 100,200 after.");

        SynthesizedCtorDtor scd(100, 200);

        println(String + "expect ctors 100,200 before and dtors 200,100 after.");
    }
    println(String + "expect dtors 200,100 before.");

    /*
    a 3-deep chain where every level has an explicit ctor/dtor AND a hook field.
    Deep dp(5) threads 5 down to Leaf.v_. ctors run innermost-out
    (Leaf, Middle, Deep); dtors run the mirror (Deep, Middle, Leaf).
    */
    {
        println(String + "expect Leaf/Middle/Deep ctors after.");
        Deep dp(5);
        println(String + "expect ctors above, dtors Deep/Middle/Leaf below.");
    }
    println(String + "expect dtors above.");

    /* ctor/dtor order. */
    {
        println(String + "expect ctors 1,2,3 below.");
        CtorDtor cd1(1);
        CtorDtor cd2(2);
        CtorDtor cd3(3);
        println(String + "expect ctors 1,2,3 above and dtors 3,2,1 below.");
    }
    println(String + "expect dtors 3,2,1 above.");

    {
        ForwardCtorDtor fcd1 = 57;
    }

    /* array of ctor classes. */
    {
        println(String + "ctors 36,37,38 after.");
        CtorDtor arr[3] = (36, 37, 38);
        println(String + "ctors 36,37,38 before dtors 38,37,36 after.");
    }
    println(String + "dtors 38,37,36 before.");

    /* MULTI-DIM array of ctor classes — every element ctor'd in row-major order,
       dtor'd in reverse at scope exit. */
    {
        println(String + "ctors 41,42,43,44 after.");
        CtorDtor grid[2][2] = ((41, 42), (43, 44));
        println(String + "ctors 41,42,43,44 before dtors 44,43,42,41 after.");
    }
    println(String + "dtors 44,43,42,41 before.");

    /* tuple of ctor classes — each slot constructed by slot in order; dtors run in
       reverse slot order at scope exit. (The `(CtorDtor(14), ...)` temporary-in-
       expression spelling is still a front-end gap; this names the slot types.) */
    {
        println(String + "ctors 14,24,34 after.");
        (CtorDtor, CtorDtor, CtorDtor) t = (14, 24, 34);
        println(String + "ctors 14,24,34 before dtors 34,24,14 after.");
    }
    println(String + "dtors 34,24,14 before.");

    /* construction shape vs assignment shape diverge once a tuple op= exists:
       `(a,b)` builds in place (one ctor); `= (a,b)` default-constructs then op='s. */
    {
        println(String + "TupleInit tp(7,8): expect ctor (7,8) only.");
        TupleInit tp(7, 8);
        println(String + "TupleInit ta = (5,6): expect ctor (0,0) then op=tuple (5,6).");
        TupleInit ta = (5, 6);
        println(String + "expect dtors (5,6) then (7,8) after.");
    }
    println(String + "dtors (5,6),(7,8) before.");

    /* THE SLOT-WISE EXPLODE for op=: a TUPLE of classes initialized from a tuple-of-tuples
       does NOT field-list each slot — every slot whose value matches a tuple op= is
       default-constructed in place, then op='d in place (no temp, no copy). The decl
       default-constructs both slots FIRST, then the peeled op= statements run in slot
       order. */
    {
        println(String + "(TupleInit,TupleInit) pair = ((1,2),(3,4)):");
        println(String + "  expect ctors (0,0),(0,0) then op=tuple (1,2),(3,4).");
        (TupleInit, TupleInit) pair = ((1, 2), (3, 4));
        println(String + "  expect dtors (3,4),(1,2) after.");
    }
    println(String + "pair dtors before.");

    /* the same explode reaches ARRAY elements: each element op='s in place. */
    {
        println(String + "TupleInit row[2] = ((5,6),(7,8)):");
        println(String + "  expect ctors (0,0),(0,0) then op=tuple (5,6),(7,8).");
        TupleInit row[2] = ((5, 6), (7, 8));
        println(String + "  expect dtors (7,8),(5,6) after.");
    }
    println(String + "row dtors before.");

    /* a MIXED aggregate: a field-list slot (no matching op=) still builds in place while
       its sibling op='s — the explode is per slot. TupleInit has a 2-int op= but CtorDtor
       does not, so the CtorDtor slot field-lists (one ctor) and the TupleInit slot op='s. */
    {
        println(String + "(CtorDtor,TupleInit) mix = (9,(1,2)):");
        println(String + "  expect CtorDtor ctor 9, TupleInit ctor (0,0) then op=tuple (1,2).");
        (CtorDtor, TupleInit) mix = (9, (1, 2));
        println(String + "  expect dtors TupleInit (1,2), CtorDtor 9 after.");
    }
    println(String + "mix dtors before.");

    /* the explode is recursive: a NESTED aggregate op='s every leaf slot in place. */
    {
        println(String + "((TupleInit,TupleInit),TupleInit) nest = (((1,2),(3,4)),(5,6)):");
        println(String + "  expect 3 ctors (0,0) then op=tuple (1,2),(3,4),(5,6).");
        ((TupleInit, TupleInit), TupleInit) nest = (((1, 2), (3, 4)), (5, 6));
        println(String + "  expect dtors (5,6),(3,4),(1,2) after.");
    }
    println(String + "nest dtors before.");

    /* a SCALAR-valued op= per slot (not just tuple values): ScalarOp defines op=(int). */
    {
        println(String + "(ScalarOp,ScalarOp) sc = (11,22):");
        println(String + "  expect ctors 0,0 then op=int 11,22.");
        (ScalarOp, ScalarOp) sc = (11, 22);
        println(String + "  expect dtors 22,11 after.");
    }
    println(String + "sc dtors before.");

    /* a same-class LVALUE slot is a COPY, not an op=: buildClassFromValue excludes a value
       already of the class type, so the slot is default-constructed then whole-value copied
       (the synthesized copy is silent — only the two default ctors and the source ctors print). */
    {
        println(String + "(TupleInit,TupleInit) cp = (a,b) [lvalues]:");
        println(String + "  expect ctors a(1,2),b(3,4), then two default ctors (0,0) (copies silent).");
        TupleInit a(1, 2);
        TupleInit b(3, 4);
        (TupleInit, TupleInit) cp = (a, b);
        println(String + "  cp[0]=(" + cp[0].p_ + "," + cp[0].q_ + ") cp[1]=(" + cp[1].p_ + "," + cp[1].q_ + ")");
    }
    println(String + "cp/a/b dtors before.");

    /* a class-typed FIELD in the CONSTRUCTION spelling FIELD-LISTS (one ctor, no op=) — fields
       stay field-list even when the field class has a matching op=. The VALUE-INIT spelling and
       a field COPY are rejected instead (negatives at end). */
    {
        println(String + "Boxed bx(7,(1,2)):");
        println(String + "  expect TupleInit ctor (1,2) [field-list, no op=], then Boxed ctor 7.");
        Boxed bx(7, (1, 2));
        println(String + "  bx.inner=(" + bx.inner_.p_ + "," + bx.inner_.q_ + ")");
    }
    println(String + "bx dtors before.");

    /* ...and the VALUE-INIT spelling is the OTHER operation: the object is built from
       DEFAULTS, its hooks run, and only THEN are the rhs elements assigned to the fields —
       iteratively and recursively, through each field's own op= wherever one accepts the
       value. So every field transfer the construction spelling must refuse becomes an
       ordinary statement here, at any depth and any position: Dw->Cw->Bw->Aop threads one
       scalar to a field THREE LEVELS down; Multi's op= field is the SECOND, reached by the
       flat init index; HasBaseWithOp's is inside a BASE subobject, reached through the
       base's flat splice. (Aop's hooks are silent, so the field values are the witness.) */
    {
        println(String + "Boxed bx = (7,(1,2)) [value-init]:");
        println(String + "  expect TupleInit + Boxed ctors on DEFAULTS, then op=tuple (1,2).");
        Boxed bx = (7, (1, 2));
        println(String + "  bx.tag=" + bx.tag_ + " bx.inner=(" + bx.inner_.p_ + "," + bx.inner_.q_ + ")");
        Dw dw = 5;
        println(String + "  Dw dw = 5:             c_.b_.a_.v_=" + dw.c_.b_.a_.v_);
        Multi m = (1, 5, 9);
        println(String + "  Multi m = (1,5,9):     x_=" + m.x_ + " a_.v_=" + m.a_.v_ + " y_=" + m.y_);
        HasBaseWithOp h = (5, 9);
        println(String + "  HasBaseWithOp h=(5,9): base a_.v_=" + h.a_.v_ + " own_=" + h.own_);
        /* ...but an in-place CONSTRUCTION slot is the ELIDE even here: it BUILDS the field,
           so there is no object to copy from and nothing to peel — ONE ctor, reading what
           was passed, and no op= after it. */
        println(String + "  Boxed bc = (8, TupleInit(3,4)) [construction slot elides]:");
        Boxed bc = (8, TupleInit(3, 4));
        println(String + "  bc.tag=" + bc.tag_ + " bc.inner=(" + bc.inner_.p_ + "," + bc.inner_.q_ + ")");
    }
    println(String + "bx value-init dtors before.");

    /* a TRIVIAL (no ctor/dtor) class FIELD is exempt from the rejections: a copy from an lvalue,
       a move from a call rvalue, and a value-init are all legal — the blit is byte-correct with
       nothing to skip. No lifecycle output (Pod/SuperPod are silent); the field values prove it. */
    {
        println(String + "SuperPod (trivial Pod field):");
        SuperPod sa(1, 2);
        println(String + "  sa(1,2):                p_=(" + sa.p_.a_ + "," + sa.p_.b_ + "," + sa.p_.c_ + ") d_=" + sa.d_);
        SuperPod sb((12, 3), 4);
        println(String + "  sb((12,3),4):           p_=(" + sb.p_.a_ + "," + sb.p_.b_ + "," + sb.p_.c_ + ") d_=" + sb.d_);
        Pod p(1, 2, 3);
        SuperPod sc(p, 4);
        println(String + "  sc(p,4) [POD copy]:     p_=(" + sc.p_.a_ + "," + sc.p_.b_ + "," + sc.p_.c_ + ") d_=" + sc.d_);
        SuperPod sd(makePod(), 4);
        println(String + "  sd(makePod(),4) [move]: p_=(" + sd.p_.a_ + "," + sd.p_.b_ + "," + sd.p_.c_ + ") d_=" + sd.d_);
        SuperPod se = (makePod(), 4);
        println(String + "  se=(makePod(),4)[vinit]: p_=(" + se.p_.a_ + "," + se.p_.b_ + "," + se.p_.c_ + ") d_=" + se.d_);
    }

    /* EMPTY INIT SLOTS in a construction field-list (`Class c(,2,3)` / `(1,,3)`): a LEADING or
       INTERIOR empty slot takes the field's AUTHOR DEFAULT (Defs: 7/8/9), or ZERO for a field
       with no default (Pod). It CONSUMES its flat position, so the values after it still align.
       Construction form only; a trailing comma is a negative below. */
    {
        println(String + "empty init slots:");
        Defs da(, 2, 3);      // a_ defaults to 7
        println(String + "  Defs da(,2,3): (" + da.a_ + "," + da.b_ + "," + da.c_ + ")");   // (7,2,3)
        Defs db(1, , 3);      // b_ defaults to 8
        println(String + "  Defs db(1,,3): (" + db.a_ + "," + db.b_ + "," + db.c_ + ")");   // (1,8,3)
        Defs dc(, , 3);       // a_ and b_ default
        println(String + "  Defs dc(,,3):  (" + dc.a_ + "," + dc.b_ + "," + dc.c_ + ")");   // (7,8,3)
        Pod pe(, 5, 6);       // no default -> a_ zero-inits
        println(String + "  Pod pe(,5,6):  (" + pe.a_ + "," + pe.b_ + "," + pe.c_ + ")");   // (0,5,6)
    }

    /* the RETURN slot funnels a value the same way — op= (tuple) and op= (scalar), NRVO'd
       into the caller's slot (one object each). */
    {
        println(String + "TupleInit t = retTuple(): expect ctor (0,0) then op=tuple (1,2).");
        TupleInit t = retTuple();
        println(String + "  t=(" + t.p_ + "," + t.q_ + ")");
    }
    {
        println(String + "ScalarOp s = retScalar(): expect ctor 0 then op=int 7.");
        ScalarOp s = retScalar();
        println(String + "  s=" + s.v_);
    }

    /* MOVE-init of an op= aggregate explodes per slot exactly like copy-init. */
    {
        println(String + "(TupleInit,TupleInit) mv <-- ((1,2),(3,4)):");
        println(String + "  expect ctors 0,0 then op=tuple (1,2),(3,4).");
        (TupleInit, TupleInit) mv <-- ((1, 2), (3, 4));
        println(String + "  expect dtors (3,4),(1,2) after.");
    }
    println(String + "mv dtors before.");

    /* construction-vs-value collapse guard: `ScalarOp(5)` is a BUILD (field-list ctor),
       NOT a value op=(int) — the `(5)` arg tuple must not collapse into the op=(int) source.
       Its `= 5` sibling IS a value op=. */
    {
        println(String + "ScalarOp cx = ScalarOp(5): expect ctor 5 ONLY (build, no op=int).");
        ScalarOp cx = ScalarOp(5);
        println(String + "ScalarOp cy = 5: expect ctor 0 then op=int 5.");
        ScalarOp cy = 5;
    }

    {
        Now now(97);
    }

    /* destruction on a mid-function return (partial construction per path). */
    println(String + "early_return(1): expect ctors 1,2 then dtors 2,1.");
    early_return(1);
    println(String + "early_return(0): expect ctors 1,3 then dtors 3,1.");
    early_return(0);

    /* a hook local in a loop, destroyed each iteration incl. continue + break. */
    println(String + "loop_break_continue(5): expect ctor/dtor 1,2,3,4 (break at 4).");
    loop_break_continue(5);

    /* conditional construction — only the taken branch builds + tears down. */
    println(String + "if_else(1): expect ctor/dtor 11.");
    if_else(1);
    println(String + "if_else(0): expect ctor/dtor 12.");
    if_else(0);

    /* returned by function, by value: one ctor, one dtor (result discarded). */
    println(String + "makeCtorDtor(7): expect ctor/dtor 7.");
    makeCtorDtor(7);

    /* a hook local in a FOR-RANGE body — ctor/dtor each iteration. */
    println(String + "for_range(3): expect ctor/dtor 0,1,2.");
    for_range(3);

    /* a hook local in a DO-WHILE body — ctor/dtor each iteration (incl. first). */
    println(String + "do_while(3): expect ctor/dtor 0,1,2.");
    do_while(3);

    /* a hook local in a SWITCH clause — ctor/dtor at the clause block scope. */
    println(String + "switch_clause(1): expect ctor/dtor 81.");
    switch_clause(1);

    /* a LABELED break — tears down hook locals in inner AND outer loop scopes. */
    println(String + "labeled_break(2): expect ctors 91,92 then dtors 92,91.");
    labeled_break(2);

    /* heap: the dtor runs on delete. */
    {
        println(String + "new/delete: expect ctor/dtor 50.");
        CtorDtor^ p = new CtorDtor(50);
        delete p;
    }

    /* RAII: a class's dtor frees a heap field it owns (delete of a field). */
    {
        println(String + "RAII: expect Resource ctor then dtor.");
        int^ d = new int;
        Resource r(d);
    }

    /* heap ARRAY of ctor class — `new T[n]` default-constructs each element (the
       count rides an 8-byte cookie), `delete` destructs each in reverse then frees.
       Elements are default-constructed, so each c_ is 0. */
    {
        println(String + "new[]/delete: expect ctors 0,0,0 then dtors 0,0,0.");
        CtorDtor[] pa = new CtorDtor[3];
        delete pa;
    }

    /* delete reads the POINTER, not its type: an allocation with a count sits 8 off
       a 16-byte boundary. so an array deleted through a reference still destroys
       every element and frees the whole block, and a single object deleted through
       an iterator destroys just the one. */
    {
        println(String + "new[] deleted as T^: expect ctors 0,0 then dtors 0,0.");
        CtorDtor^ pr = new CtorDtor[2];
        delete pr;
        println(String + "new deleted as T[]: expect ctor/dtor 61.");
        CtorDtor[] pi = <CtorDtor[]> new CtorDtor(61);
        delete pi;
    }

    /* placement new into a raw buffer + explicit obj^.~(); the buffer is freed
       with no automatic dtor, so the object is destroyed exactly once. */
    {
        println(String + "placement new + obj^.~(): expect ctor/dtor 60.");
        int8[] raw = new int8[sizeof(CtorDtor)];
        CtorDtor^ pp = new(raw) CtorDtor(60);
        pp^.~();
        delete raw;
    }

    return 0;
}

/*
negative cases. each block below is disabled; the negative-test runner enables
one at a time and asserts the marked error substring.
*/

//-EXPECT-ERROR: is not a class object
//int32 neg_non_class() {
//    int n = 3;
//    int z = n.a_;
//    return z;
//}

//-EXPECT-ERROR: requires a matching destructor
//NoDtor(int x_) {
//    _() {
//    }
//}

//-EXPECT-ERROR: requires a matching constructor
//NoCtor(int x_) {
//    ~() {
//    }
//}

//-EXPECT-ERROR: takes no parameters
//CtorParam(int x_) {
//    _(int y) {
//    }
//    ~() {
//    }
//}

//-EXPECT-ERROR: takes no parameters
//DtorParam(int x_) {
//    _() {
//    }
//    ~(int y) {
//    }
//}

//-EXPECT-ERROR: Duplicate constructor
//DupCtor(int x_) {
//    _() {
//    }
//    _() {
//    }
//    ~() {
//    }
//}

//-EXPECT-ERROR: Duplicate destructor
//DupDtor(int x_) {
//    _() {
//    }
//    ~() {
//    }
//    ~() {
//    }
//}

//-EXPECT-ERROR: must be defined
//ForwardNoDef(int x_) {
//    _();
//    ~() { }
//}

//-EXPECT-ERROR: must be defined
//ForwardNoDef(int x_) {
//    _() { }
//    ~();
//}

/* a class name collides with a same-name FUNCTION (a class is not an overload). */
//-EXPECT-ERROR: Duplicate declaration of 'Clash'
//int Clash() { return 0; }
//Clash(int x_) { }

/* ...with an ALIAS. */
//-EXPECT-ERROR: Duplicate declaration of 'Clash'
//alias Clash = int;
//Clash(int x_) { }

/* ...with a file-scope CONST (the class is the source-later duplicate). */
//-EXPECT-ERROR: Duplicate declaration of 'Clash'
//const int Clash = 5;
//Clash(int x_) { }

/* a class field whose type names a non-type (a namespace) is rejected precisely. */
//-EXPECT-ERROR: is a namespace, not a type
//NsHolder { }
//FieldNs(NsHolder n_) { }

/* an explicit '.~()' on an automatically-managed (non-placement) object is
   rejected: the scope-end dtor already runs, so it would double-destruct. The
   '.~()' form is only for placement-constructed objects reached via a pointer. */
//-EXPECT-ERROR: only allowed on a placement-constructed object
//int neg_explicit_dtor_auto(int v) {
//    CtorDtor x(1);
//    x.~();
//    return 0;
//}

/* a class-from-VALUE whose tuple matches NO op= falls back to field-list, which enforces
   arity: TupleInit has 2 fields and its only op= takes a 2-tuple, so a 3-tuple is neither a
   value op= nor a valid field list. (The op= funnel does not paper over a size mismatch.) */
//-EXPECT-ERROR: has 2 field(s) but 3 initializer(s)
//int neg_class_from_tuple_arity() {
//    TupleInit t = (1, 2, 3);
//    return t.p_;
//}

/* copying a class VALUE into a class FIELD would need the field's op=(Class^) copy under the
   copy-into order (the field default-constructed first, its ctor observing the default). The
   copy cannot hoist between the field's ctor and the enclosing ctor body, so it is rejected
   rather than blitted-then-constructed-over. (A trivial field class, with nothing observable to
   skip, is unaffected.) */
//-EXPECT-ERROR: cannot be initialized by copying
//int neg_field_copy() {
//    TupleInit t(1, 2);
//    Boxed b(9, t);
//    return b.inner_.p_;
//}

/* the same restriction reaches a same-class RVALUE: a call result (or any non-construction
   rvalue) MOVES into the field (op<--), which likewise cannot hoist into the field's own
   construction, so codegen would blit a throwaway temp in and construct over it — rejected too.
   Only an in-place construction ('TupleInit(...)') is a legal class-field value. */
//-EXPECT-ERROR: cannot be initialized by moving
//int neg_field_move() {
//    Boxed b(9, retTuple());
//    return b.inner_.p_;
//}

/* the copy rejection covers a BASE subobject given a WHOLE same-base value (not the flat scalar
   splice): the base is a subobject like any field, and a blit past its transfer is the same bug. */
//-EXPECT-ERROR: Base 'Bw' of 'HasBaseWithOp' cannot be initialized by copying
//int neg_base_copy() {
//    Bw b(Aop(1));
//    HasBaseWithOp h(b, 9);
//    return h.own_;
//}

/* THE CLOSED GAP — COPY: copying an op=-only class (no ctor/dtor) into a field. The
   `needs_ctor/needs_dtor` gate does not fire (nothing in the trivial bucket), so only the
   direct op= scan rejects the blit that would skip CopyOnly.op=. */
//-EXPECT-ERROR: cannot be initialized by copying
//int neg_field_copy_oponly() {
//    CopyOnly c(1);
//    HoldCopy h(c);
//    return h.a_.v_;
//}

/* THE CLOSED GAP — MOVE: moving an op<--only class (no ctor/dtor) rvalue into a field. Same
   trivial-bucket blind spot; the direct op<-- scan rejects the blit that would skip
   MoveOnly.op<--. */
//-EXPECT-ERROR: cannot be initialized by moving
//int neg_field_move_oponly() {
//    HoldMove h(mkMoveOnly());
//    return h.a_.v_;
//}

/* EMPTY INIT SLOTS reject a TRAILING comma — a leading/interior empty slot means "default this
   field", but a comma with nothing after it names no field to default; it is a typo, not a slot. */
//-EXPECT-ERROR: a trailing comma is not an empty slot
//int neg_trailing_comma() {
//    Defs d(1, 2, );
//    return d.a_;
//}
