/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test for loop over a tuple.

the tuple must be homogeneous.
the type of the loop variable must match.
loop by value or reference.
by value in case of ambiguity.
if the type is not primitive, then must be by reference.

by value:

    for (x : (7, 4, 2) { }

    tuple = (1,3,9);
    for (x : tuple) { }

by reference to mutable or const for tuple variables,
by reference to const for tuple literals:

    int sum = 0;
    for (int^ p : (-1, -2, +3)) {
        sum += p^;
    }

nested tuples loop by reference.

    tuple = ((1,2), (3,4), (5,6));
    for (sub : tuple) {
        for (x : sub^) {
            print(String + x + " ");
        }
        println(String + );
    }

desugars to:

    for (
        intptr _$idx# = 0,
        type[] _$iter# = <type[]> ^tuple[0],
        type val
    ) (
        _$idx# < tuple._$size
    ) {
        ++_$idx#;
        ++_$iter#;
    } {
        val = _$iter#^;
        /*body*/
    }

    for (
        intptr _$idx# = 0,
        type[] _$iter# = <type[]> <void^> ^tuple[0],
        type^ ref
    ) (
        _$idx# < tuple._$size
    ) {
        ++_$idx#;
        ++_$iter#;
    } {
        ref = _$iter#;
        /*body*/
    }

for the purposes of shadowing variables, there are 3 scopes counting the
enclosing scope:
normal local variable shadowing rules for scopes apply to these scopes.

    |--enclosing---------------|
    { for (var : tuple) {body} }
                        |body|
          |--loop-var--------|
*/

/*
claude says:

- `for (v : tuple) {body}` iterates a HOMOGENEOUS tuple (all slots one type T).
  Lowers (like for-array) to a kForLongStmt that walks an iterator: a counter
  `_$idx < N` (static arity) alongside `_$iter = ^tuple[0]`, both stepped each
  pass; the body binds the loop var from `_$iter` (`v = _$iter^` by value,
  `v = _$iter` by reference — the iterator demotes to the reference).
- The iterable is a tuple LITERAL (`for (x : (7,4,2))`) or a tuple VARIABLE
  (`for (x : tuple)`). A variable is iterated IN PLACE — no copy — so a by-mutable-
  reference loop var writes back to it. A literal is spilled to a temp.
- by value (`x`) or by reference (`T^ p`); by value when ambiguous. A NON-PRIMITIVE
  slot type (a nested tuple, a class) FORCES a reference — there is no by-value copy;
  the by-ref var aliases the slot in place (`sub^` re-iterates a nested tuple, `ref^.x_`
  reads a class slot). The loop var's type must match the slot type T; a typeless `x`
  infers it (iterator + loop var are synthesized typeless and classify fills T).
- (todo: by-reference-to-const enforcement for a literal — needs const pointers
  [Phase 6]; rejecting a heterogeneous tuple LITERAL.)
- a GLOBAL tuple iterates in place exactly like a local tuple variable — the loop's
  iterator base `^gtup` TOUCHES the lazy global, constructing it before the walk;
  by value and by mutable reference both work. The resolve for-iterable dispatch
  accepts a kGlobalVar (not just kLocalVar). Exercised: `gtup`.
*/

/* a function returning a tuple — for the rvalue-spill case. */
import slids.string;
alias slids;

(int, int, int) make_tuple() {
    return (4, 5, 6);
}

/* a GLOBAL tuple — iterated in place; the iterator base `^gtup` touches the lazy
   global, constructing it before the walk. */
global (int, int, int) gtup = (10, 20, 30);

/* a NAMESPACE-qualified global tuple. */
tups {
    global (int, int, int) nstup = (4, 5, 6);
}

/* a class holding a TUPLE FIELD — iterated bare inside a method, via `self.`,
   via `obj.field` / a nested member chain from outside. A field tuple iterates
   IN PLACE (never a spilled copy), so a by-ref write lands in the object. */
Trip((int, int, int) t_ = (1, 2, 3)) {
    int sumBare() {
        int t = 0;
        for (x : t_) { t = t + x; }
        return t;
    }
    int sumSelf() {
        int t = 0;
        for (x : self.t_) { t = t + x; }
        return t;
    }
}
Wrap3(Trip trip_) { }

/* a tuple passed by REFERENCE param, iterated through the deref. */
int sumRef((int, int, int)^ p) {
    int t = 0;
    for (x : p^) { t = t + x; }
    return t;
}

/* a bare FIELD as the loop variable: each element is stored into the field itself,
   so a method called from the body sees it and the field keeps the last one. */
FieldTupItem(int n_ = 0) { }
FieldTup(int i_ = 7, int64 w_ = 0, int8 b_ = 0, int^ p_ = nullptr, FieldTupItem^ it_ = nullptr,
        int sum_ = 0) {
    void add() { sum_ = sum_ * 10 + i_; }
    int by_value() {
        (int, int, int) src = (1, 2, 3);
        sum_ = 0;
        for (i_ : src) { add(); }
        return sum_ * 10 + i_;
    }
    int broken() {
        (int, int, int) src = (1, 2, 3);
        for (i_ : src) {
            if (i_ == 1) { continue; }
            if (i_ == 2) { break; }
        }
        return i_;
    }
    /* the field may be wider than the element. */
    int64 widened() {
        (int, int, int) src = (1, 2, 3);
        for (w_ : src) { }
        return w_;
    }
    /* a literal's elements take the field's type. */
    int narrow_literal() {
        int s = 0;
        for (b_ : (4, 5, 6)) { s = s * 10 + b_; }
        return s;
    }
    /* a REFERENCE field is reseated onto each element; writes land in place. */
    int by_ref() {
        (int, int, int) src = (1, 2, 3);
        for (p_^ : src) { p_^ = p_^ + 1; }
        for (p_ : src) { p_^ = p_^ * 2; }
        p_ = nullptr;
        return src[0] * 100 + src[1] * 10 + src[2];
    }
    /* a non-primitive element needs a reference field. */
    int classes() {
        (FieldTupItem, FieldTupItem) items;
        int n = 0;
        for (it_ : items) { ++n; it_^.n_ = n; }
        it_ = nullptr;
        return items[0].n_ * 10 + items[1].n_;
    }
    /* POINTER elements are stored by value. */
    int pointers() {
        int x = 3;
        int y = 4;
        (int^, int^) refs = (^x, ^y);
        int s = 0;
        for (p_ : refs) { s = s * 10 + p_^; }
        p_ = nullptr;
        return s;
    }
    /* a TYPED loop variable is a fresh local; the field is untouched. */
    int typed() {
        (int, int, int) src = (1, 2, 3);
        i_ = 7;
        int s = 0;
        for (int i_ : src) { s = s + i_; }
        return s * 10 + self.i_;
    }
}
/* an INHERITED field works the same way. */
FieldTup : FieldTupDer() {
    int inherited() {
        (int, int, int) src = (1, 2, 3);
        sum_ = 0;
        for (i_ : src) { add(); }
        return sum_;
    }
}

int32 main() {

    /* by value, tuple literal */
    int s1 = 0;
    for (x : (7, 4, 2)) { s1 = s1 + x; }
    println(String + "s1= " + s1);                              // 13

    /* by value, tuple variable */
    (int, int, int) tup = (1, 3, 9);
    int s2 = 0;
    for (x : tup) { s2 = s2 + x; }
    println(String + "s2= " + s2);                              // 13

    /* by reference (to const) over a literal */
    int sum = 0;
    for (int^ p : (-1, -2, +3)) { sum += p^; }
    println(String + "sum= " + sum);                            // 0

    /* by mutable reference over a variable — writes back in place */
    (int, int, int) m = (1, 2, 3);
    for (int^ p : m) { p^ = p^ * 10; }
    println(String + "m= " + m[0] + " " + m[1] + " " + m[2]);   // 10 20 30

    /* inferred type. */
    tpl1 = (1,2,4);
    print(String + "tpl1 = ( ");
    for (x : tpl1) {
        print(String + x+" ");
    }
    println(String + ")");

    /* inferred reference */
    tpl2 = (88,89,90);
    ref2 = ^tpl2;
    print(String + "tpl2 = ( ");
    for (x : ref2^) {
        print(String + x+" ");
    }
    println(String + ")");

    /* nested tuples */
    tpl3 = ((1,2), (3,4), (5,6));
    println(String + "tpl3 = (");
    for (sub : tpl3) {
        print(String + "  ( ");
        for (x : sub^) {
            print(String + x + " ");
        }
        println(String + ")");
    }
    println(String + ")");

    /* break exits a tuple loop. */
    (int, int, int) bt = (1, 2, 3);
    int bsum = 0;
    for (int^ p : bt) {
        if (p^ == 2) { break; }
        bsum = bsum + p^;
    }
    println(String + "break= " + bsum);                 // 1

    /* continue skips an element. */
    int csum = 0;
    for (int^ p : bt) {
        if (p^ == 2) { continue; }
        csum = csum + p^;
    }
    println(String + "continue= " + csum);              // 1 + 3 = 4

    /* a labeled break from the inner tuple loop exits the OUTER. */
    int lb = 0;
    for (int^ a : bt) {
        for (int^ b : bt) {
            lb = lb + a^;
            if (b^ == 2) { break scan; }
        }
    } :scan;
    println(String + "labeled_break= " + lb);           // 2

    /* a numbered break exits both tuple loops. */
    int nb = 0;
    for (int^ a : bt) {
        for (int^ b : bt) {
            nb = nb + a^;
            if (b^ == 2) { break 2; }
        }
    }
    println(String + "numbered_break= " + nb);          // 2

    /* a labeled continue restarts the OUTER tuple loop. */
    int lc = 0;
    for (int^ a : bt) {
        for (int^ b : bt) {
            if (b^ == 2) { continue outer; }
            lc = lc + a^;
        }
    } :outer;
    println(String + "labeled_continue= " + lc);        // 1 + 2 + 3 = 6

    /* a typeless loop var reuses an enclosing local — observable after. */
    int rlast = 0;
    for (rlast : bt) {
    }
    println(String + "reuse= " + rlast);                // 3

    /* a typed by-value loop var (the cases above use typeless by value). */
    int tv = 0;
    for (int x : bt) {
        tv = tv + x;
    }
    println(String + "typed_byval= " + tv);             // 6

    /* a char-element tuple, by reference. */
    (char, char, char) ct = ('a', 'b', 'c');
    int chsum = 0;
    for (char^ p : ct) {
        chsum = chsum + p^;
    }
    println(String + "char= " + chsum);                 // 294

    /* a float-element tuple, by value. */
    (float, float, float) ft = (1.5, 2.5, 3.0);
    float fsum = 0.0;
    for (float f : ft) {
        fsum = fsum + f;
    }
    println(String + "float= " + fsum);                 // 7

    /* an rvalue (a function call) is SPILLED to a temp, then iterated. */
    int spill = 0;
    for (x : make_tuple()) {
        spill = spill + x;
    }
    println(String + "call_spill= " + spill);           // 15

    /* a const-EXPRESSION dim in the FOR-VAR's TYPE (a tuple slot): iterate a tuple
       whose slots are themselves (int[kFN], int); the by-ref loop var's dim is
       folded + baked onto the loop-var decl. */
    const int kFN = 3;
    ((int[kFN], int), (int[kFN], int)) pairs = (((1,2,3), 10), ((4,5,6), 20));
    for ((int[kFN], int)^ e : pairs) {
        println(String + "pair= " + e^[0][2] + " " + e^[1]);   // 3 10  then  6 20
    }

    {
        Class(int x_) { }
        tuple = (Class(1), Class(2), Class(3));
        print(String + "tuple = (");
        for (ref : tuple) {
            print(String + " " + ref^.x_);
        }
        println(String + " )");
    }

    /* GLOBAL tuple iteration — the iterator base `^gtup` touches the lazy global,
       constructing it before the walk; by value + by mutable reference. */
    int gsum = 0;
    for (x : gtup) { gsum = gsum + x; }
    println(String + "gsum= " + gsum);                          // 60 (10+20+30)
    for (int^ p : gtup) { p^ = p^ + 1; }
    println(String + "gtup= " + gtup[0] + " " + gtup[1] + " " + gtup[2]);   // 11 21 31

    /* tuple FIELDS: bare / self. / obj.field / nested chain; a by-ref write
       through the member lands IN PLACE. */
    Trip tr;
    println(String + "tbare= " + tr.sumBare());         // 6
    println(String + "tself= " + tr.sumSelf());         // 6
    int osum = 0;
    for (x : tr.t_) { osum = osum + x; }
    println(String + "tobj= " + osum);                  // 6
    for (int^ p : tr.t_) { p^ = p^ * 10; }
    println(String + "tbump= " + tr.sumBare());         // 60
    Wrap3 w3;
    int wsum3 = 0;
    for (x : w3.trip_.t_) { wsum3 = wsum3 + x; }
    println(String + "tnested= " + wsum3);              // 6

    /* a namespace-qualified global tuple. */
    int nsts = 0;
    for (x : tups:nstup) { nsts = nsts + x; }
    println(String + "nstup= " + nsts);                 // 15

    /* a reference PARAM's deref. */
    (int, int, int) pt = (2, 3, 4);
    println(String + "refparam= " + sumRef(^pt));       // 9

    /* CONST tuples — typed and inferred — iterate by value (reads). */
    const (int, int, int) ctt = (5, 6, 7);
    int cs1 = 0;
    for (x : ctt) { cs1 = cs1 + x; }
    println(String + "consttup= " + cs1);               // 18
    (int, int, int) seedt = (1, 1, 2);
    const cinft = seedt;
    int cs2 = 0;
    for (x : cinft) { cs2 = cs2 + x; }
    println(String + "constinf= " + cs2);               // 4

    /* a TUPLE SLOT that is itself a tuple — typed and typeless outer. */
    ((int, int), (int, int)) tt2 = ((1, 2), (3, 4));
    int sl1 = 0;
    for (x : tt2[0]) { sl1 = sl1 + x; }
    println(String + "slot_typed= " + sl1);             // 3
    tt3 = ((5, 6), (7, 8));
    int sl2 = 0;
    for (x : tt3[1]) { sl2 = sl2 + x; }
    println(String + "slot_typeless= " + sl2);          // 15


    /* a tuple-for nested with a DIFFERENT short form (range inner, bound from
       the slot value): (2, 3) -> (0+1) + (0+1+2) = 4. */
    (int, int) ntp = (2, 3);
    int ntr = 0;
    for (v : ntp) { for (i : 0..v) { ntr = ntr + i; } }
    println(String + "tuple_range= " + ntr);            // 4

    /* the body declares its own `v` shadowing the loop var: the read before
       sees the slot, the read after sees the local. 5 + 2*1 = 7. */
    int shv = 0;
    for (v : ntp) { shv = shv + v; int v = 1; shv = shv + v; }
    println(String + "shadow= " + shv);                 // 7

    /* FIELD loop variables. */
    FieldTup fv;
    println(String + "field by_value= " + fv.by_value());   // 1233
    println(String + "field broken= " + fv.broken());   // 2
    println(String + "field widened= " + fv.widened());   // 3
    println(String + "field narrow_literal= " + fv.narrow_literal());   // 456
    println(String + "field by_ref= " + fv.by_ref());   // 468
    println(String + "field classes= " + fv.classes());   // 12
    println(String + "field pointers= " + fv.pointers());   // 34
    println(String + "field typed= " + fv.typed());   // 67
    FieldTupDer fvd;
    println(String + "field inherited= " + fvd.inherited());   // 123

    /* a typeless head reusing an `int^` local binds by reference. */
    {
        (int, int, int) src = (1, 2, 3);
        int^ rp = nullptr;
        for (rp : src) { rp^ = rp^ * 3; }
        println(String + "reuse ref= " + src[0] + src[1] + src[2]);   // 369
    }
    return 0;
}

/*
negatives — one //-block uncommented per run.
*/

/* a heterogeneous tuple cannot be iterated (the iterator strides by slot 0's type). */
//-EXPECT-ERROR: requires a homogeneous tuple
//int neg_heterogeneous() {
//    for (x : (1, 2.0, 3)) {
//        println(String + x);
//    }
//    return 0;
//}

/* a non-primitive element (a tuple slot) must be iterated by reference. */
//-EXPECT-ERROR: must use a reference loop variable
//int neg_nonprimitive_byvalue() {
//    alias Pair = (int, int);
//    t = ((1, 2), (3, 4));
//    for (Pair sub : t) {
//        println(String + sub[0]);
//    }
//    return 0;
//}

/* a by-reference loop variable's pointee must match the element type. */
//-EXPECT-ERROR: does not match the tuple element type
//int neg_byref_mismatch() {
//    (int, int, int) t = (1, 2, 3);
//    for (int64^ p : t) {
//        p^ = 0;
//    }
//    return 0;
//}

/* the iterable must be a tuple (or enum / array), not a scalar. */
//-EXPECT-ERROR: is not an array, enum, class, or tuple
//int neg_not_tuple() {
//    int v = 5;
//    for (x : v) {
//        println(String + x);
//    }
//    return 0;
//}

/* a typeless for-var REUSES a same-name binding; reusing a non-assignable one (a const)
   is the same error an assignment to it raises — one rule for `x = e`, `for (x : ...)`,
   and destructure slots. A same-name LOCAL is reused (a store); only a non-assignable
   target rejects. */
//-EXPECT-ERROR: Cannot assign to constant 'c'.
//int neg_var_shadows_const() {
//    const c = 5;
//    for (c : (1, 2, 3)) {
//        println(String + c);
//    }
//    return 0;
//}

/* a DECLARED plain `int^` over CONST tuple elements drops the const — mirrors
   the for-array rule. */
//-EXPECT-ERROR: does not match the tuple element type 'const int'
//void neg_const_declared_ref() {
//    const (int, int, int) ct2 = (1, 2, 3);
//    for (int^ p : ct2) {
//        p^ = 9;
//    }
//}

/* a fresh typed loop var lives in the loop's own frame — gone after the loop. */
//-EXPECT-ERROR: Unresolved identifier 'v'.
//int neg_tuple_var_scope() {
//    (int, int) t = (1, 2);
//    int s = 0;
//    for (int v : t) {
//        s = s + v;
//    }
//    return s + v;
//}

/* the loop variable must be a scalar or a reference: a reused class local
   is rejected, op=(int) or not... */
//-EXPECT-ERROR: 'k' has type 'NegK'; the for-loop variable must be a scalar or a reference.
//NegK(int v_ = 0) { op=(int x) { v_ = x; } }
//int neg_tuple_class_reuse() {
//    NegK k;
//    for (k : (1, 2, 3)) { println(String + k.v_); }
//    return 0;
//}

/* ...a declared class over primitive slots: the VARIABLE is at fault, not the
   elements... */
//-EXPECT-ERROR: 'k' has type 'NegK'; the for-loop variable must be a scalar or a reference.
//NegK(int v_ = 0) { op=(int x) { v_ = x; } }
//int neg_tuple_class_typed() {
//    for (NegK k : (1, 2, 3)) { println(String + k.v_); }
//    return 0;
//}

/* ...and a reused tuple, even when the slots match it. */
//-EXPECT-ERROR: 't' has type '(int, int)'; the for-loop variable must be a scalar or a reference.
//int neg_tuple_tuple_reuse() {
//    (int, int) t = (0, 0);
//    for (t : ((1, 2), (3, 4))) { println("dead"); }
//    println(String + t[0]);
//    return 0;
//}

/* a field keeps its declared type: an element too wide for it is rejected. */
//-EXPECT-ERROR: Cannot implicitly narrow 'int' to 'int8'; use an explicit type conversion.
//NegTup(int8 b_ = 0) {
//    void run() {
//        (int, int, int) src = (1, 2, 3);
//        for (b_ : src) { println(String + b_); }
//    }
//}

/* a class-typed field cannot be the loop variable. */
//-EXPECT-ERROR: 'k_' has type 'NegTupK'; the for-loop variable must be a scalar or a reference.
//NegTupK(int v_ = 0) { op=(int x) { v_ = x; } }
//NegTup(NegTupK k_) {
//    void run() {
//        (int, int, int) src = (1, 2, 3);
//        for (k_ : src) { println("dead"); }
//    }
//}

/* `field^ :` needs a REFERENCE field. */
//-EXPECT-ERROR: 'i_' is declared 'int'; an infer-as-reference loop variable must reuse a reference to the element type ('int^').
//NegTup(int i_ = 0) {
//    void run() {
//        (int, int, int) src = (1, 2, 3);
//        for (i_^ : src) { println("dead"); }
//    }
//}

/* ...and so do non-primitive elements. */
//-EXPECT-ERROR: a loop variable over non-primitive elements must reuse a reference to the element type
//NegTupK(int v_ = 0) { }
//NegTup(int i_ = 0) {
//    void run() {
//        (NegTupK, NegTupK) src;
//        for (i_ : src) { println("dead"); }
//    }
//}

/* a const element keeps its const: a plain `int^` field would drop it. */
//-EXPECT-ERROR: 'p_' is declared 'int^'; an infer-as-reference loop variable must reuse a reference to the element type
//NegTup(int^ p_ = nullptr) {
//    void run() {
//        const (int, int, int) src = (1, 2, 3);
//        for (p_^ : src) { println(String + p_^); }
//    }
//}

/* a REUSED local is held to the same fit. */
//-EXPECT-ERROR: Cannot implicitly narrow 'int' to 'int8'; use an explicit type conversion.
//int neg_reuse_narrow() {
//    (int, int, int) src = (1, 2, 3);
//    int8 b = 0;
//    for (b : src) { println(String + b); }
//    return 0;
//}
