/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test for loop over a class.
by value and by reference.

    for ( var : container ) { body }
    for ( ref : container ) { body }

the loop variable can be a primitive type or a reference.
the loop variable type may be inferred.
if the contained type is a primitive then the loop variable is primitive.
otherwise it's a reference to the contained type.
an explicit loop variable type must be compatible with the contained type.

the container class must implement all of begin/end/next
or both of size/op[].
begin/end/next must return the exact same type.
begin/end/next must have arity 0/0/1.
the loop variable type is inferred to a scalar (primitive or pointer) type
when possible.
the loop variable type is inferred to a reference when:
the contained type is not scalar or when:
infer-as-reference syntax is used (see below).
if there is a choice between size/op[] and begin/end/next then:
 -- if the loop variable is the contained scalar type then size/op[] is used.
 -- if the loop variable is a reference to the contained type then
    begin/end/next is used.
the loop functions are not rejected if they are malformed.
they just cannot be used with for-class.
the by-value criteria is the contained type can be trivially copied -
specifically bool, char, ints, floats, and pointers.

for-class desugars to:

    /* by-value when begin/end/next return value */
    for (
        Primitive var = container.begin(),
        Primitive $end = container.end()
    ) (
        var != $end
    ) {
        var = container.next(var);
    } {
        body
    }

    /* by-value when begin/end/next return reference */
    for (
        Primitive^ $ref = container.begin(),
        Primitive^ $end = container.end(),
        Primitive var
    ) (
        $ref != $end
    ) {
        $ref = container.next($ref);
    } {
        var = $ref^;
        body
    }

    /* by-reference with begin/end/next */
    for (
        Type^ ref = container.begin(),
        Type^ $end = container.end()
    ) (
        ref != $end
    ) {
        ref = container.next(ref);
    } {
        body
    }

    /* by-value with size/op[] */
    for (
        Integer $size = container.size(),
        Integer $count = 0,
        Primitive var
    ) (
        $count < $size
    ) {
        $count += 1;
    } {
        var = container.op[]($count)^;
        body
    }

    /* by-reference with size/op[] */
    for (
        Integer $size = container.size(),
        Integer $count = 0,
        Type^ ref
    ) (
        $count < $size
    ) {
        $count += 1;
    } {
        ref = container.op[]($count);
        body
    }

the infer-as-reference syntax may be used to interpret the loop variable
as a reference instead of as a primitive.

    for (ref^ : container) { }

note:
loop code can be injected into the loop's body.

for the purposes of shadowing variables, there are 3 scopes counting the
enclosing scope:
normal local variable shadowing rules for scopes apply to these scopes.

    |--enclosing---------------|
    { for (var : class) {body} }
                        |body|
          |--loop-var--------|
*/

import slids.string;
alias slids;

// size/op[] — op[] returns a reference to a field; iterated by value (a copy) or
// by reference (write-through). Three int elements.
IdxVec(int a_ = 1, int b_ = 2, int c_ = 3) {
    int size() {
        return 3;
    }
    int^ op[](int i) {
        if (i == 0) { return ^a_; }
        if (i == 1) { return ^b_; }
        return ^c_;
    }
}

// begin/end/next returning a VALUE — the loop variable IS the iterator value.
Count(int n_ = 3) {
    int begin() {
        return 0;
    }
    int end() {
        return n_;
    }
    int next(int i) {
        return i + 1;
    }
}

// begin/end/next returning a REFERENCE — the iterator is a `int^` into the fields;
// next advances it by round-tripping through a mutable iterator. Iterated by value
// (deref) or by reference (the loop var IS the element reference).
Buf3(int b0_ = 5, int b1_ = 6, int b2_ = 7) {
    int^ begin() {
        return ^b0_;
    }
    int^ end() {
        int[] p = <int[]> <mutable> ^b0_;
        return p + 3;
    }
    int^ next(int^ prev) {
        int[] p = <int[]> <mutable> prev;
        return p + 1;
    }
}

// BOTH protocols — size/op[] over all three fields (a by-value loop var selects it),
// begin/end/next as a reference iterator over the FIRST TWO (a reference loop var
// selects it). The differing lengths make the selection observable.
Both(int a_ = 1, int b_ = 2, int c_ = 3) {
    int size() {
        return 3;
    }
    int^ op[](int i) {
        if (i == 0) { return ^a_; }
        if (i == 1) { return ^b_; }
        return ^c_;
    }
    int^ begin() {
        return ^a_;
    }
    int^ end() {
        int[] p = <int[]> <mutable> ^a_;
        return p + 2;
    }
    int^ next(int^ prev) {
        int[] p = <int[]> <mutable> prev;
        return p + 1;
    }
}

// A class with NO iteration protocol (used by a negative below).
Plain(int a_ = 1) {
    int get() {
        return a_;
    }
}

// A class with a PARTIAL protocol — size without op[] (used by a negative below).
Half(int a_ = 1) {
    int size() {
        return 1;
    }
}

// Returns an IdxVec by value — a call-form (rvalue) container.
IdxVec makeVec() {
    IdxVec v = (4, 5, 6);
    return v;
}

// An observable-lifetime container (printing ctor/dtor): proves a spilled rvalue
// container is constructed ONCE and destructed at loop-scope exit, not leaked.
Obj(int a_ = 70, int b_ = 80) {
    _() {
        println(String + "  Obj:ctor");
    }
    ~() {
        println(String + "  Obj:dtor");
    }
    int size() {
        return 2;
    }
    int^ op[](int i) {
        if (i == 0) { return ^a_; }
        return ^b_;
    }
}
Obj makeObj() {
    Obj o;
    return o;
}

// size() == 0 — an empty iteration must skip the body entirely.
Empty(int dummy_ = 0) {
    int size() {
        return 0;
    }
    int^ op[](int i) {
        return ^dummy_;
    }
}

// A malformed (unusable) size/op[] set — a lone size — alongside a WORKING
// begin/end/next: the malformed set is ignored and iteration uses begin/end/next.
Mixed(int b0_ = 5, int b1_ = 6, int b2_ = 7) {
    int size() {
        return 99;
    }
    int^ begin() {
        return ^b0_;
    }
    int^ end() {
        int[] p = <int[]> <mutable> ^b0_;
        return p + 3;
    }
    int^ next(int^ prev) {
        int[] p = <int[]> <mutable> prev;
        return p + 1;
    }
}

// class ELEMENTS — op[] returns a reference to a class; an inferred loop variable
// binds by reference (the element is non-primitive) and is dereferenced to read.
Pair(int x_ = 0, int y_ = 0) { }
PairVec(Pair p_ = (1, 2), Pair q_ = (3, 4)) {
    int size() {
        return 2;
    }
    Pair^ op[](int i) {
        if (i == 0) { return ^p_; }
        return ^q_;
    }
}

// BOTH protocols over CLASS elements — a class binds only by REFERENCE, so an
// inferred loop var needs no explicit type to select: begin/end/next is the
// one legal shape. size/op[] spans both fields, begin/end/next the FIRST only,
// making the selection observable. By-value spellings reject (negatives).
BothPair(Pair p_ = (5, 6), Pair q_ = (7, 8)) {
    int size() {
        return 2;
    }
    Pair^ op[](int i) {
        if (i == 0) { return ^p_; }
        return ^q_;
    }
    Pair^ begin() {
        return ^p_;
    }
    Pair^ end() {
        Pair[] p = <Pair[]> <mutable> ^p_;
        return p + 1;
    }
    Pair^ next(Pair^ prev) {
        Pair[] p = <Pair[]> <mutable> prev;
        return p + 1;
    }
}

// POINTER elements — a pointer is SCALAR, so it binds BY VALUE like a primitive
// (inferred, or spelled `Pair^`); `ref^` or `Pair^^` binds a reference to the
// slot. BOTH protocols: size/op[] spans both slots, begin/end/next the FIRST
// only, making the selection observable.
PtrBoth(Pair^ p_ = nullptr, Pair^ q_ = nullptr) {
    int size() {
        return 2;
    }
    Pair^^ op[](int i) {
        if (i == 0) { return ^p_; }
        return ^q_;
    }
    Pair^^ begin() {
        return ^p_;
    }
    Pair^^ end() {
        (Pair^)[] p = <(Pair^)[]> <mutable> ^p_;
        return p + 1;
    }
    Pair^^ next(Pair^^ prev) {
        (Pair^)[] p = <(Pair^)[]> <mutable> prev;
        return p + 1;
    }
}

// POINTER elements through size/op[] ONLY — the explicit `Pair^^` head is the
// by-reference shape and writes through to the slot.
PtrVec(Pair^ p_ = nullptr, Pair^ q_ = nullptr) {
    int size() {
        return 2;
    }
    Pair^^ op[](int i) {
        if (i == 0) { return ^p_; }
        return ^q_;
    }
}

// Inheritance — a derived class iterates via the base's inherited size/op[].
IdxBase(int a_ = 100, int b_ = 200) {
    int size() {
        return 2;
    }
    int^ op[](int i) {
        if (i == 0) { return ^a_; }
        return ^b_;
    }
}
IdxBase : IdxDerived(int extra_ = 0) { }

// A global class container.
global IdxVec gvec = (11, 22, 33);

// A class holding a CONTAINER FIELD — iterated bare inside a method, as
// `self.vec_`, and as `obj.vec_` / a nested member chain from outside. A field
// container iterates IN PLACE (never a spilled copy), so a by-ref write lands
// in the object.
Nest(IdxVec vec_ = (7, 8, 9)) {
    int sumBare() {
        int t = 0;
        for (x : vec_) {
            t = t + x;
        }
        return t;
    }
    int sumSelf() {
        int t = 0;
        for (x : self.vec_) {
            t = t + x;
        }
        return t;
    }
    void bump() {
        for (int^ r : vec_) {
            r^ = r^ + 1;
        }
    }
}
Wrap(Nest nest_) { }

// A NAMESPACE-qualified global container.
pool {
    global IdxVec nsvec = (2, 4, 6);
}

// a class whose op[] returns a CLASS reference — `grid[i]` is itself a container.
IdxGrid(IdxVec r0_ = (1, 2, 3), IdxVec r1_ = (10, 20, 30)) {
    int size() {
        return 2;
    }
    IdxVec^ op[](int i) {
        if (i == 0) { return ^r0_; }
        return ^r1_;
    }
}

// A reference PARAM's deref as the container.
int sumThrough(IdxVec^ v) {
    int t = 0;
    for (x : v^) {
        t = t + x;
    }
    return t;
}

// A bare FIELD as the loop variable, once per desugar shape: the loop writes the
// field itself, so a method called from the body sees each element.
FieldCls(int i_ = 9, int64 w_ = 0, int^ r_ = nullptr, Pair^ p_ = nullptr, int sum_ = 0) {
    void add() { sum_ = sum_ * 10 + i_; }
    // size/op[], by value — ends on the last element.
    int op_value() {
        IdxVec v;
        sum_ = 0;
        for (i_ : v) { add(); }
        return sum_ * 10 + i_;
    }
    // begin/end/next by VALUE — the field is the iterator, and ends equal to end().
    int iter_value() {
        Count c;
        sum_ = 0;
        for (i_ : c) { add(); }
        return sum_ * 10 + i_;
    }
    // begin/end/next returning references, by value.
    int iter_deref() {
        Buf3 b;
        sum_ = 0;
        for (i_ : b) { add(); }
        return sum_ * 10 + i_;
    }
    // ...and by reference: writes land in the container.
    int iter_ref() {
        Buf3 b;
        for (r_^ : b) { r_^ = r_^ - 4; }
        r_ = nullptr;
        return b.b0_ * 100 + b.b1_ * 10 + b.b2_;
    }
    // size/op[], by reference, over class elements.
    int op_ref() {
        PairVec v;
        for (p_ : v) { p_^.x_ = p_^.x_ + 1; }
        p_ = nullptr;
        return v.p_.x_ * 10 + v.q_.x_;
    }
    // BOTH protocols: the field's type selects. A scalar takes size/op[] (three
    // elements), a reference takes begin/end/next (two).
    int both() {
        Both b;
        int n = 0;
        for (i_ : b) { ++n; }
        for (r_ : b) { n = n + 10; }
        r_ = nullptr;
        return n;
    }
    // an rvalue container is spilled; the field may be wider than the element.
    int64 spilled() {
        for (w_ : makeVec()) { }
        return w_;
    }
    int broken() {
        IdxVec v;
        for (i_ : v) { if (i_ == 2) { break; } }
        return i_;
    }
    // a TYPED head is a fresh local; the field is untouched.
    int typed() {
        IdxVec v;
        i_ = 9;
        int s = 0;
        for (int i_ : v) { s = s + i_; }
        return s * 10 + self.i_;
    }
}
global int greuse = 0;

int32 main() {
    // ---- size/op[] ----
    IdxVec v;
    println(String + "op[] by value:");
    for (int x : v) {
        println(String + "  " + x);
    }
    println(String + "op[] by reference (x10):");
    for (int^ r : v) {
        r^ = r^ * 10;
    }
    for (int x : v) {
        println(String + "  " + x);
    }

    // ---- begin/end/next returning a value ----
    Count c;
    println(String + "begin/end/next (value):");
    for (int i : c) {
        println(String + "  " + i);
    }

    // ---- begin/end/next returning a reference ----
    Buf3 b;
    println(String + "begin/end/next (ref) by value:");
    for (int x : b) {
        println(String + "  " + x);
    }
    println(String + "begin/end/next (ref) by reference (+100):");
    for (int^ r : b) {
        r^ = r^ + 100;
    }
    for (int x : b) {
        println(String + "  " + x);
    }

    // ---- both protocols: the loop-var shape selects ----
    Both both;
    println(String + "both, value loop var -> op[] (3 elements):");
    for (int x : both) {
        println(String + "  " + x);
    }
    println(String + "both, ref loop var -> begin/end/next (2 elements, +1000):");
    for (int^ r : both) {
        r^ = r^ + 1000;
    }
    for (int x : both) {
        println(String + "  " + x);
    }

    // ---- expression containers: a deref, a construction, a call ----
    IdxVec base;
    IdxVec^ bp = ^base;
    println(String + "container via ptr^:");
    for (int x : bp^) {
        println(String + "  " + x);
    }
    println(String + "container via construction:");
    for (int x : IdxVec(40, 50, 60)) {
        println(String + "  " + x);
    }
    println(String + "container via call:");
    for (int x : makeVec()) {
        println(String + "  " + x);
    }

    // ---- a spilled rvalue container is built once, destructed at loop exit ----
    println(String + "spilled container lifetime:");
    println(String + "before");
    for (int x : makeObj()) {
        println(String + "  x=" + x);
    }
    println(String + "after");

    // ---- nested for-class: the synthesized locals get unique names per loop ----
    IdxVec n1;
    IdxVec n2;
    println(String + "nested:");
    for (int i : n1) {
        for (int j : n2) {
            println(String + "  " + i + "," + j);
        }
    }

    // ---- inferred loop-variable type ----
    IdxVec iv;
    println(String + "inferred (primitive -> by value):");
    for (x : iv) {
        println(String + "  " + x);
    }
    println(String + "inferred (begin/end/next value):");
    Count ic;
    for (i : ic) {
        println(String + "  " + i);
    }
    println(String + "inferred (class element -> by reference):");
    PairVec pv;
    for (r : pv) {
        println(String + "  " + r^.x_ + "," + r^.y_);
    }

    // ---- both protocols + CLASS elements: no tie, the reference infers ----
    BothPair bpc;
    println(String + "bothpair inferred -> begin/end/next (1 element):");
    for (e : bpc) {
        println(String + "  " + e^.x_ + "," + e^.y_);
    }
    println(String + "bothpair explicit ref -> begin/end/next (1 element):");
    for (Pair^ e : bpc) {
        println(String + "  " + e^.x_ + "," + e^.y_);
    }
    println(String + "bothpair ref^ -> begin/end/next (1 element):");
    for (e2^ : bpc) {
        println(String + "  " + e2^.x_ + "," + e2^.y_);
    }

    // ---- infer-as-reference (`ref^ :`) selects the reference interpretation ----
    // Over BOTH protocols a bare var infers BY VALUE (size/op[]) and `ref^`
    // selects begin/end/next — the author spells the reference to get one, so
    // the old "must be written explicitly" rejection is repealed.
    Both bi;
    println(String + "both, bare inferred -> op[] (3 elements):");
    for (x : bi) {
        println(String + "  " + x);
    }
    println(String + "both, ref^ inferred -> begin/end/next (2 elements, +100):");
    for (r^ : bi) {
        r^ = r^ + 100;
    }
    for (x : bi) {
        println(String + "  " + x);
    }
    println(String + "ref^ over size/op[] (x10):");
    IdxVec rv;
    for (r^ : rv) {
        r^ = r^ * 10;
    }
    for (x : rv) {
        println(String + "  " + x);
    }
    println(String + "ref^ over begin/end/next-ref (+7):");
    Buf3 rb;
    for (r^ : rb) {
        r^ = r^ + 7;
    }
    for (x : rb) {
        println(String + "  " + x);
    }
    println(String + "ref^ over class elements (same as bare):");
    PairVec rpv;
    for (e^ : rpv) {
        println(String + "  " + e^.x_ + "," + e^.y_);
    }

    // ---- a malformed protocol is ignored when another is usable ----
    println(String + "malformed-but-unused (uses begin/end/next):");
    Mixed mx;
    for (int x : mx) {
        println(String + "  " + x);
    }

    // ---- loop-variable widening (int -> int64) ----
    println(String + "widening to int64:");
    for (int64 x : iv) {
        println(String + "  " + x);
    }

    // ---- break / continue ----
    println(String + "break at 2:");
    for (int x : iv) {
        if (x == 2) {
            break;
        }
        println(String + "  " + x);
    }
    println(String + "continue at 2:");
    for (int x : iv) {
        if (x == 2) {
            continue;
        }
        println(String + "  " + x);
    }
    println(String + "labeled break to the outer loop:");
    for (int i : n1) {
        for (int x : iv) {
            if (x == 2) {
                break outer;
            }
            println(String + "  " + i + "," + x);
        }
    } :outer;

    // ---- empty iteration (size 0) skips the body ----
    println(String + "empty:");
    Empty ev;
    for (int x : ev) {
        println(String + "  SHOULD NOT APPEAR " + x);
    }
    println(String + "empty done");

    // ---- inherited protocol ----
    println(String + "inherited size/op[]:");
    IdxDerived d;
    for (int x : d) {
        println(String + "  " + x);
    }

    // ---- an array-element container and a global container ----
    IdxVec arr[2];
    println(String + "array-element container:");
    for (int x : arr[0]) {
        println(String + "  " + x);
    }
    println(String + "global container:");
    for (int x : gvec) {
        println(String + "  " + x);
    }

    // ---- low: a by-ref write into a spilled (discarded) container just runs ----
    println(String + "by-ref write into a spilled container:");
    for (int^ r : makeVec()) {
        r^ = 0;
    }
    println(String + "spilled write done");

    // ---- FIELD containers: bare / self. / obj.field / nested chain ----
    Nest nst;
    println(String + "field bare: " + nst.sumBare());          // 24
    println(String + "field self: " + nst.sumSelf());          // 24
    int fsum2 = 0;
    for (x : nst.vec_) {
        fsum2 = fsum2 + x;
    }
    println(String + "field obj: " + fsum2);                   // 24
    nst.bump();   // by-ref write INSIDE the method lands in the object
    println(String + "field after bump: " + nst.sumBare());    // 27
    for (int^ r : nst.vec_) {   // by-ref write from OUTSIDE, in place
        r^ = r^ * 2;
    }
    println(String + "field after x2: " + nst.sumBare());      // 54
    Wrap w;
    int nsum = 0;
    for (x : w.nest_.vec_) {
        nsum = nsum + x;
    }
    println(String + "field nested: " + nsum);                 // 24

    // ---- a namespace-qualified global container ----
    println(String + "ns-qualified global:");
    for (int x : pool:nsvec) {
        println(String + "  " + x);
    }

    // ---- a reference PARAM's deref as the container ----
    IdxVec pv2;
    println(String + "ref param deref: " + sumThrough(^pv2));  // 6

    // ---- a class in a (typed) TUPLE SLOT as the container ----
    (IdxVec, IdxVec) pr;
    int slotsum = 0;
    for (x : pr[0]) {
        slotsum = slotsum + x;
    }
    println(String + "tuple-slot container: " + slotsum);      // 6

    // ---- INFERRED containers: resolve peeks a typeless local's class type
    //      off its initializer's structure — a copy, an address-of, a class
    //      index (op[]'s declared return; the index's own type never matters) ----
    IdxVec iv2;
    IdxGrid grid;
    cw = iv2;
    q = ^iv2;
    gi = 1;
    row = grid[0];
    rp = ^grid[1];
    gp = ^grid;
    int inf = 0;
    for (x : cw) { inf += x; }
    println(String + "inferred copy: " + inf);                 // 6
    inf = 0;
    for (x : q^) { inf += x; }
    println(String + "inferred address-of: " + inf);           // 6
    inf = 0;
    for (x : grid[1]) { inf += x; }
    println(String + "class index: " + inf);                   // 60
    inf = 0;
    for (x : grid[gi]) { inf += x; }
    println(String + "class index, inferred index: " + inf);   // 60
    inf = 0;
    for (x : row) { inf += x; }
    println(String + "inferred class index: " + inf);          // 6
    inf = 0;
    for (x : rp^) { inf += x; }
    println(String + "inferred address-of index: " + inf);     // 60
    inf = 0;
    for (x : gp^[1]) { inf += x; }
    println(String + "inferred deref index: " + inf);          // 60


    // ---- a class-for nested with a DIFFERENT short form (range inner, bound
    //      from the element): 1 + 2 + 3 = 6 ----
    IdxVec nv;
    int ncr = 0;
    for (x : nv) { for (i : 0..x) { ncr = ncr + 1; } }
    println(String + "class_range: " + ncr);                   // 6

    // ---- the body declares its own `x` shadowing the loop var: the read
    //      before sees the element, the read after the local: 6 + 3*2 ----
    int shc = 0;
    for (x : nv) { shc = shc + x; int x = 2; shc = shc + x; }
    println(String + "shadow: " + shc);                        // 12

    // ---- a typeless head naming an existing local REUSES it, as the array /
    //      range / enum / tuple forms do: it keeps the last element. ----
    int cre = 0;
    for (cre : nv) { cre; }
    println(String + "class head reuse: " + cre);              // 3

    // ---- POINTER elements are scalar: by value unless spelled as a
    //      reference. Both protocols: by value = size/op[] (both slots),
    //      by reference = begin/end/next (first slot only). ----
    Pair pa = (1, 2);
    Pair pb = (3, 4);
    Pair pc = (5, 6);
    PtrBoth pt = (^pa, ^pb);
    int ps = 0;
    for (p : pt) { ps += p^.x_; }
    println(String + "pointer inferred: " + ps);               // 4
    ps = 0;
    for (Pair^ p : pt) { ps += p^.x_; }
    println(String + "pointer explicit: " + ps);               // 4
    ps = 0;
    for (p^ : pt) { ps += p^^.x_; }
    println(String + "pointer infer-ref: " + ps);              // 1
    ps = 0;
    for (Pair^^ p : pt) { ps += p^^.x_; }
    println(String + "pointer explicit ref: " + ps);           // 1
    for (Pair^^ p : pt) { p^ = ^pc; }
    ps = 0;
    for (p : pt) { ps += p^.x_; }
    println(String + "pointer ref write: " + ps);              // 8

    // ---- size/op[] only: the reference shape writes through, the value
    //      shape reads the pointer. ----
    PtrVec ptv = (^pa, ^pb);
    for (Pair^^ p : ptv) { p^ = ^pc; }
    ps = 0;
    for (Pair^ p : ptv) { ps += p^.x_; }
    println(String + "pointer size/op[] ref write: " + ps);    // 10

    // ---- FIELD loop variables ----
    FieldCls fc;
    println(String + "field op_value: " + fc.op_value());   // 1233
    println(String + "field iter_value: " + fc.iter_value());   // 123
    println(String + "field iter_deref: " + fc.iter_deref());   // 5677
    println(String + "field iter_ref: " + fc.iter_ref());   // 123
    println(String + "field op_ref: " + fc.op_ref());   // 24
    println(String + "field both: " + fc.both());   // 23
    println(String + "field spilled: " + fc.spilled());   // 6
    println(String + "field broken: " + fc.broken());   // 2
    println(String + "field typed: " + fc.typed());   // 69

    // ---- reused LOCALS and a GLOBAL: every shape ----
    {
        Count rc;
        int ri = 9;
        for (ri : rc) { ri; }
        println(String + "reuse iter value: " + ri);           // 3 (end())
        Buf3 rb;
        for (ri : rb) { ri; }
        println(String + "reuse iter deref: " + ri);           // 7
        Both both;
        int^ rr = nullptr;
        int rn = 0;
        for (rr : both) { rr^ = rr^ + 10; ++rn; }
        println(String + "reuse both ref: " + rn + " " + both.a_ + " " + both.b_ + " " + both.c_);  // 2 11 12 3
        rn = 0;
        for (ri : both) { ++rn; }
        println(String + "reuse both value: " + rn + " " + ri);   // 3 3
        PairVec rpv;
        Pair^ rp = nullptr;
        for (rp : rpv) { rp^.y_ = 0; }
        println(String + "reuse class ref: " + rp^.x_ + " " + rpv.q_.y_);   // 3 0
        for (greuse : rb) { ++rn; }
        println(String + "reuse global: " + greuse);           // 7
    }
    return 0;
}

// (The "both protocols need an explicit loop-variable type" rejection is
// REPEALED: a bare var infers by value / size/op[], and `ref^` selects
// begin/end/next — see the positives in main.)

// The `ref^` head over a value-returning begin/end/next has no element
// address to bind (the same rule as an explicit `int^`).
//-EXPECT-ERROR: return a value; the for-loop variable cannot be a reference
//int neg_infer_ref_over_value() {
//    Count c;
//    for (r^ : c) {
//        return r^;
//    }
//    return 0;
//}

// A by-value CLASS loop var is rejected — the loop variable must be a
// scalar or a reference (size/op[] side).
//-EXPECT-ERROR: must be a reference
//int neg_class_by_value() {
//    PairVec npv;
//    for (Pair e : npv) {
//        return e.x_;
//    }
//    return 0;
//}

// ...and the begin/end/next side of the same rule.
//-EXPECT-ERROR: must be a reference
//int neg_class_by_value_bnn() {
//    BothPair nbp;
//    for (Pair e : nbp) {
//        return e.x_;
//    }
//    return 0;
//}

// A typeless head naming an EXISTING CLASS variable: a class cannot be the
// loop variable, and the loop never reuses the named object.
//-EXPECT-ERROR: is a class variable
//int neg_existing_class_var() {
//    PairVec npv;
//    Pair e;
//    for (e : npv) {
//        return e.x_;
//    }
//    return 0;
//}

// A class defining NEITHER protocol is not iterable.
//-EXPECT-ERROR: is not iterable
//int neg_not_iterable() {
//    Plain p;
//    for (int x : p) {
//        return x;
//    }
//    return 0;
//}

// A partial size/op[] set (size without op[]) cannot form the protocol.
//-EXPECT-ERROR: defines size but not op[]
//int neg_partial_protocol() {
//    Half h;
//    for (int x : h) {
//        return x;
//    }
//    return 0;
//}

// The mirror partial — op[] without size.
//-EXPECT-ERROR: defines op[] but not size
//OpOnly(int a_ = 1) {
//    int^ op[](int i) {
//        return ^a_;
//    }
//}
//int neg_op_without_size() {
//    OpOnly o;
//    for (int x : o) {
//        return x;
//    }
//    return 0;
//}

// A partial begin/end/next set (missing next).
//-EXPECT-ERROR: some of begin/end/next but not all
//PartBnn(int a_ = 1) {
//    int begin() {
//        return 0;
//    }
//    int end() {
//        return 1;
//    }
//}
//int neg_partial_bnn() {
//    PartBnn p;
//    for (int x : p) {
//        return x;
//    }
//    return 0;
//}

// begin/end/next with the wrong arity (next takes two parameters).
//-EXPECT-ERROR: must have arity 0/0/1
//BadArity(int a_ = 1) {
//    int begin() {
//        return 0;
//    }
//    int end() {
//        return 1;
//    }
//    int next(int i, int j) {
//        return i + j;
//    }
//}
//int neg_bad_arity() {
//    BadArity b;
//    for (int x : b) {
//        return x;
//    }
//    return 0;
//}

// begin/end/next returning differing types.
//-EXPECT-ERROR: must all return, and next must take, the same type
//DiffRet(int a_ = 1) {
//    int begin() {
//        return 0;
//    }
//    int64 end() {
//        return 1;
//    }
//    int next(int i) {
//        return i;
//    }
//}
//int neg_diff_return() {
//    DiffRet d;
//    for (int x : d) {
//        return x;
//    }
//    return 0;
//}

// op[] must return a reference, not a value.
//-EXPECT-ERROR: op[] on type 'ValOp' must return a reference
//ValOp(int a_ = 1) {
//    int size() {
//        return 1;
//    }
//    int op[](int i) {
//        return a_;
//    }
//}
//int neg_op_value() {
//    ValOp v;
//    for (int x : v) {
//        return x;
//    }
//    return 0;
//}

// A reference loop variable over a value-returning begin/end/next is rejected.
//-EXPECT-ERROR: the for-loop variable cannot be a reference
//int neg_ref_over_value() {
//    Count c;
//    for (int^ r : c) {
//        return r^;
//    }
//    return 0;
//}

// A narrowing loop-variable type (int element into int8) is a compile error.
//-EXPECT-ERROR: Cannot implicitly narrow
//int neg_truncating_loop_var() {
//    IdxVec v;
//    for (int8 x : v) {
//        return x;
//    }
//    return 0;
//}

// The loop variable is swept like any local — an unused one is rejected (a
// for-class loop var lowers to an ordinary for-long var, so it is not exempt).
//-EXPECT-ERROR: set but never used
//int neg_unused_loop_var() {
//    IdxVec v;
//    for (int x : v) {
//    }
//    return 0;
//}

// A TYPELESS local whose initializer resolve cannot peek (a construction) has its
// class type inferred only at classify — too late for the for-class lowering at
// resolve (the protocol lookup and rewrite need the scope frames). An honest
// rejection, not a false "not a class".
//-EXPECT-ERROR: The class type ('IdxVec') of the for-loop container cannot be inferred.
//int neg_inferred_class_local() {
//    b = IdxVec();
//    for (x : b) {
//        return x;
//    }
//    return 0;
//}

// the note names the typeless local at the ROOT of the container expression.
//-EXPECT-ERROR: 'bp' is defined here.
//int neg_inferred_class_root() {
//    b = IdxVec();
//    bp = ^b;
//    for (x : bp^) {
//        return x;
//    }
//    return 0;
//}

// ...and the expression form of the same limit: a class in a TYPELESS tuple's
// slot (the outer tuple's type — and so the slot's — is inferred at classify).
//-EXPECT-ERROR: 'tb' is defined here.
//int neg_inferred_class_slot() {
//    tb = (IdxVec(), IdxVec());
//    for (x : tb[0]) {
//        return x;
//    }
//    return 0;
//}

/* a fresh typed loop var lives in the loop's own frame — gone after the loop. */
//-EXPECT-ERROR: Unresolved identifier 'v'.
//int neg_class_var_scope() {
//    IdxVec cv;
//    int s = 0;
//    for (int v : cv) {
//        s = s + v;
//    }
//    return s + v;
//}

// A reused SCALAR cannot hold a class element.
//-EXPECT-ERROR: The element type 'Pair' is a class; the for-loop variable must be a reference ('Pair^').
//int neg_reuse_scalar_over_class() {
//    PairVec v;
//    int n = 0;
//    for (n : v) { println(String + n); }
//    return 0;
//}

// `ref^ :` must reuse a reference.
//-EXPECT-ERROR: 'n' is declared 'int'; an infer-as-reference loop variable must reuse a reference to the element type ('int^').
//int neg_reuse_infer_ref() {
//    IdxVec v;
//    int n = 0;
//    for (n^ : v) { println("dead"); }
//    return 0;
//}

// A reused reference to the WRONG type.
//-EXPECT-ERROR: Cannot implicitly cast
//int neg_reuse_wrong_ref() {
//    PairVec v;
//    int^ r = nullptr;
//    for (r : v) { println(String + r^); }
//    return 0;
//}

// A reused scalar too narrow for the element.
//-EXPECT-ERROR: Cannot implicitly narrow 'int' to 'int8'
//int neg_reuse_narrow() {
//    IdxVec v;
//    int8 n = 0;
//    for (n : v) { println(String + n); }
//    return 0;
//}

// A reused tuple can never be the loop variable.
//-EXPECT-ERROR: 't' has type '(int, int)'; the for-loop variable must be a scalar or a reference.
//int neg_reuse_tuple() {
//    IdxVec v;
//    (int, int) t = (1, 2);
//    for (t : v) { println("dead"); }
//    println(String + t[0]);
//    return 0;
//}

// ...nor a class-typed FIELD.
//-EXPECT-ERROR: is a class variable
//NegClsField(Pair p_) {
//    void run() {
//        PairVec v;
//        for (p_ : v) { println("dead"); }
//    }
//}

// A reused local whose class type is only INFERRED (an operator result) is caught too.
//-EXPECT-ERROR: 'k' has type 'NegInfK'; the for-loop variable must be a scalar or a reference.
//NegInfK(int v_ = 0) {
//    op+(NegInfK^ a, NegInfK^ b) { v_ = a^.v_ + b^.v_; }
//}
//int neg_reuse_inferred_class() {
//    PairVec v;
//    NegInfK a;
//    NegInfK b;
//    k = a + b;
//    println(String + k.v_);
//    for (k : v) { println("dead"); }
//    return 0;
//}

// A typeless head naming a CONSTANT is an assignment to it, never a silent shadow.
//-EXPECT-ERROR: Cannot assign to constant 'c'.
//int neg_head_const() {
//    const int c = 5;
//    IdxVec v;
//    for (c : v) { println(String + c); }
//    return 0;
//}

// ...a FUNCTION...
//-EXPECT-ERROR: Cannot assign to function 'negHeadFn'.
//int negHeadFn() { return 1; }
//int neg_head_function() {
//    Count v;
//    for (negHeadFn : v) { println("dead"); }
//    return 0;
//}

// ...a CLASS, over class elements.
//-EXPECT-ERROR: Cannot assign to class 'Plain'.
//int neg_head_class() {
//    PairVec v;
//    for (Plain : v) { println("dead"); }
//    return 0;
//}

// begin/end/next by VALUE: the loop variable is handed back to next(), so it cannot
// be wider than the iterator — declared...
//-EXPECT-ERROR: 'w' has type 'int64'; begin/end/next on type 'Count' return 'int' values, so the for-loop variable cannot be wider.
//int neg_iter_wider_typed() {
//    Count v;
//    for (int64 w : v) { println(String + w); }
//    return 0;
//}

// ...or reused.
//-EXPECT-ERROR: 'w' has type 'int64'; begin/end/next on type 'Count' return 'int' values, so the for-loop variable cannot be wider.
//int neg_iter_wider_reuse() {
//    Count v;
//    int64 w = 0;
//    for (w : v) { println(String + w); }
//    return 0;
//}
