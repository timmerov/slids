/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test using class fields in statements and expressions.
test inferring field types from default values.

the default values for fields must be foldable constants or aggregates of
foldable constants.

claude says (presumably blessed):
a field with no explicit type infers its type from its default value, like an
inferred local / param / const: a = 1 -> int, b = 3.14 -> float, c = 'q' -> char,
d = true -> bool. the WIDTH follows the value (9999999999 exceeds int32 -> int64).
a const-expr default folds FIRST, then infers (f = K). inferred and explicitly-typed
fields mix freely. a typeless field with NO default is an error (nothing to infer).
*/

/*
claude says:

a typeless field's type is inferred from its default value. construction is field-
init from a compatible tuple, so an inferred field's type IS its default literal's
preferred type. The slot is a kSlid LAYOUT slot, so inference patches it in a classify
pre-pass (classifyClassSignature) — after constfold folds the default to a literal,
before any method body / construction reads the field type — and re-interns the same
(name+def_id-keyed) handle. An inferred field is always PRIMITIVE (a const-expr
default can't be a class), so the resolve needs-ctor/dtor fixpoint, which ran with a
kNoType slot and contributed nothing, stays correct. Field DEFAULTS are applied at
construction: an omitted field takes its default (def below), a partial init tuple
overrides the lead and defaults the rest (part below).
*/

import slids.string;
alias slids;

const int K = 5;

Class(
    a = 1,            // int
    b = 3.14,         // float
    c = 'q',          // char
    d = true,         // bool
    e = 9999999999,   // int64 (width follows the value)
    f = K,            // int  (const-expr default, folded before inference)
    int g = 7         // explicitly typed, default 7 — mixed with the inferred fields
) {
    void show() {
        // each field read by its BARE name — both as a ##type operand (the self-field
        // rewrite reaches ##type) and as a value.
        println(String + ##type(a) + " " + ##type(b) + " " + ##type(c) + " " + ##type(d)
                  + " " + ##type(e) + " " + ##type(f) + " " + ##type(g));
        println(String + a + " " + b + " " + c + " " + d + " "
                  + e + " " + f + " " + g);
    }

    // bare fields used as EXPRESSIONS — arithmetic, a comparison condition, and
    // mixed with a local.
    int expr() {
        int s = a + g;          // a + g  (int + int)
        if (a < g) {            // bare field in a comparison
            s = s * g;
        }
        return s;
    }

    // spot-check: bare fields across assorted expression positions — as an array
    // index, under address-of (^field) with a write through the reference, in a
    // compound assignment, and bool/char fields in a logical condition.
    int more() {
        int arr[10];
        arr[g] = a * 2;         // field as an array index; field in arithmetic
        int^ p = ^a;            // address-of a bare field
        p^ = p^ + 100;          // write the field through the reference
        f += g;                 // compound assignment on a field
        int sum = arr[g] + a;
        if (d && c == 'q') {    // bool + char fields in a logical condition
            sum = sum + f;
        }
        return sum;
    }
}

/* class-typed fields with CONSTANT defaults — the by-slot recursive fill:
   a scalar default, a tuple default, a HOOKED field class (its ctor runs at
   the fill), and a tuple default on a field class that HAS a matching user
   op= (a field default field-lists; the op= is never consulted). */
Pt(int x_ = 0, int y_ = 0) {
    int psum() { return x_ + y_; }
}
Hooked(int h_ = 0) {
    _() { println(String + "Hooked:ctor: " + h_); }
    ~() { println(String + "Hooked:dtor: " + h_); }
}
Oped(int p_ = 0, int q_ = 0) {
    op=( (int, int)^ t ) {
        p_ = t^[0];
        q_ = t^[1];
        println(String + "Oped:op=: must not run for a field default");
    }
}
Nest(
    Pt a_ = 3,          // scalar constant -> by-slot fill (x_=3, y_ defaults)
    Pt b_ = (4, 5),     // tuple of constants -> by-slot fill
    Hooked c_ = 9,      // hooked field class: fills, then its ctor hook runs
    Oped d_ = (6, 7)    // matching user op= exists; the default still field-lists
) {
    int nsum() { return a_.psum() + b_.psum() + c_.h_ + d_.p_ + d_.q_; }
}

/* the remaining CONSTANT default shapes: a folded negative literal, an enum
   value (folds to its literal), an array field's constant aggregate, a
   nullptr pointer default, and a class field from a NAMED const (folded
   before the check — the fold-then-check order is load-bearing). */
enum int Ez ( ezOne = 1, ezTwo );
Mix(
    int n_ = -3,
    Ez e_ = Ez:ezTwo,
    int a_[2] = (4, 5),
    int^ r_ = nullptr,
    Pt k_ = K,
    (const char)[] i_ = "a",   // a string literal IS a constant (2024-07-24) —
                               // and the SLOT must say so (the strict flow
                               // rule, 2026-07-26: a mutable `char[]` slot
                               // aliasing the read-only pool is a const drop)
    char s_[6] = "hello"       // ...the sized-array spelling COPIES: owned,
                               // writable storage, no const needed
) {
    int msum() { return n_ + e_ + a_[0] + a_[1] + k_.psum(); }
    bool nullr() { return r_ == nullptr; }
    void strs() { println(String + "strs = " + i_ + " " + s_); }
}

/* the fill recurses to ANY depth: a full-tuple default for a field whose
   class itself holds class-typed fields. */
Deep(Nest n_ = ((1, 2), (3, 4), 8, (5, 6))) {
    int dsum() { return n_.nsum(); }
}

/* a field's array SIZE may name a constant: a file-scope one, an expression of one,
   a namespace's, and the class's own. */
const intptr kDim = 4;
DimNs { const intptr kNsDim = 3; }
Dims(
    int a_[kDim],
    uint8 b_[kDim * 8],
    int c_[DimNs:kNsDim],
    int d_[kOwn]
) {
    const intptr kOwn = 2;
}

/* a field typed through an ALIAS whose size folds late: the class LAYOUT carries the
   folded size, not a placeholder — written at its last byte through a RUN-TIME index.
   And a class embedding it. */
alias DimBlock = uint8[kDim * 64];
Banked(DimBlock blocks_, int tag_ = 7) { }
Holder(Banked bk_, int after_ = 9) { }

/* an ARRAY FIELD past the unroll limit: its elements' hooks and operators run in a
   LOOP — each exactly once per element, destruction in REVERSE (the last element
   torn down is the first one built). A plain-data array field beside it copies,
   moves and swaps as one block; a large constant default fills it. */
global int g_made = 0;
global int g_gone = 0;
global int g_last_gone = -1;
global int g_copies = 0;
global int g_moves = 0;
global int g_swaps = 0;
Counted(int id_ = 0) {
    _() { id_ = g_made; g_made += 1; }
    ~() { g_gone += 1; g_last_gone = id_; }
    op=(Counted^ r) { g_copies += 1; }
    op<--(mutable Counted^ r) { g_moves += 1; }
    op<-->(mutable Counted^ r) { g_swaps += 1; }
}
Many(Counted c_[20], uint8 pod_[100], int tbl_[3][30], int tail_ = 5) { }
Filled(int vals_[40] = (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
                        20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
                        36, 37, 38, 39, 40)) { }

/* a ZERO-LENGTH ARRAY as the LAST field names the memory past the class. it adds
   nothing to sizeof (which still pads to the class's alignment), sits right after the
   previous field aligned for its element, and indexes WITHOUT a bounds check.
   construction, zero-fill and copy never touch it. only the OUTERMOST dimension may be
   0, and a named constant may spell it. */
Tail(
    (const char)[] info_ = "tail",
    intptr size_,
    uint8 index_ = 1,
    uint8 data_[0]
) { }
Tail2(int8 n_ = 3, int words_[0][4]) { }
const intptr kNone = 0;
Tail3(int16 n_, uint8 b_[kNone]) { }

int32 main() {

    // every field default-initialized.
    Class def;
    def.show();

    // a partial init tuple overrides the leading fields; the rest take defaults.
    Class part(10, 2.0);
    part.show();

    // fields used in expressions.
    println(String + "def.expr = " + def.expr());     // 56  (1+7=8; 1<7 -> 8*7)
    println(String + "part.expr = " + part.expr());   // 17  (10+7=17; 10<7 false)

    // a wider spot-check of fields-in-expressions (index, ^field, compound assign).
    println(String + "def.more = " + def.more());
    println(String + "part.more = " + part.more());

    // fields read as expressions from OUTSIDE the class (obj.field), incl. a write.
    // (compute into a local — a parenthesized `+` inside a print arg is a separate
    // pre-existing print-concatenation gap, not a field issue.)
    def.a = def.a + 1000;          // obj.field write, reading obj.field
    int outsum = def.a + def.g;    // obj.field + def.g in arithmetic
    println(String + "def.outsum = " + outsum);

    // class-typed fields fill from CONSTANT defaults, by slot recursively; the
    // hooked field's ctor runs at the fill; Oped's op= never prints.
    {
        Nest ns;
        println(String + "nest = " + ns.nsum());
        Nest np((10, 20));
        println(String + "npart = " + np.nsum());
    }

    // the remaining constant shapes: negative literal, enum value, array
    // aggregate, nullptr, class-from-named-const. -3 + 2 + 4 + 5 + 5 = 13.
    Mix mx;
    println(String + "mix = " + mx.msum());
    println(String + "mixr = " + mx.nullr());
    mx.strs();
    Mix mo(, , , , , "zz", "world");
    mo.strs();

    // the by-slot fill recurses through a class-of-classes default.
    // (1+2) + (3+4) + 8 + (5+6) = 29.
    {
        Deep dp;
        println(String + "deep = " + dp.dsum());
    }

    // field array sizes from named constants. sizes: Dims 16+32+12+8 = 68,
    // Banked 256+4 = 260, Holder 260+4 = 264.
    {
        Dims dm;
        dm.a_[kDim - 1] = 11;
        dm.b_[kDim * 8 - 1] = 22;
        dm.c_[2] = 33;
        dm.d_[1] = 44;
        println(String + "dims = " + dm.a_[3] + " " + dm.b_[31] + " " + dm.c_[2]
                  + " " + dm.d_[1] + " " + sizeof(Dims));
        intptr last = kDim * 64 - 1;
        Banked bk;
        bk.blocks_[last] = 55;
        println(String + "banked = " + bk.blocks_[last] + " " + bk.tag_ + " " + sizeof(Banked));
        Holder hd;
        hd.bk_.blocks_[last] = 66;
        println(String + "holder = " + hd.bk_.blocks_[last] + " " + hd.bk_.tag_ + " "
                  + hd.after_ + " " + sizeof(Holder));
    }

    // array fields past the unroll limit. two Manys build 40 Counteds (ids 0..39);
    // copy, move and swap each run the element operator 20 times; the plain-data
    // fields travel whole. teardown: 40 dtors, the last one id 0 (m1's first element).
    {
        Many m1;
        Many m2;
        m1.pod_[99] = 7;
        m1.tbl_[2][29] = 8;
        m2 = m1;
        println(String + "many copy = " + g_copies + " " + m2.pod_[99] + " " + m2.tbl_[2][29]);
        m2.pod_[99] = 9;
        m1 <-- m2;
        println(String + "many move = " + g_moves + " " + m1.pod_[99]);
        m2.pod_[0] = 3;
        m1 <--> m2;
        println(String + "many swap = " + g_swaps + " " + m1.pod_[0] + " " + m2.pod_[99]);
        println(String + "many made = " + g_made + " " + m1.c_[19].id_ + " " + m2.c_[0].id_
                  + " " + m1.tail_);
        Filled fl;
        println(String + "filled = " + fl.vals_[0] + " " + fl.vals_[39]);
    }
    println(String + "many gone = " + g_gone + " " + g_last_gone);
    // new[] / delete[] of a class whose own field array loops: a loop inside a loop.
    {
        Many[] arr = new Many[3];
        println(String + "new many = " + g_made);
        delete arr;
        println(String + "del many = " + g_gone + " " + g_last_gone);
    }

    // zero-length tails over a heap buffer. Tail: 8+8+1 = 17 padded to 24, data_ at 17.
    // Tail2: 1 padded to 4, words_ at 4 (aligned for int). Tail3: 2.
    {
        uint8[] buf = new uint8[64];
        for (intptr k = 0) (k < 64) { k += 1; } { buf[k] = 170; }
        Tail^ t = new(buf) Tail;
        t^.data_[0] = 7;
        t^.data_[10] = 9;           // past sizeof: no bounds check
        uint8[] d = t^.data_;       // decays like any array
        println(String + "tail = " + sizeof(Tail) + " " + t^.info_ + " " + buf[16] + " "
                  + buf[17] + " " + buf[27] + " " + d[10] + " " + buf[30]);
        Tail u;
        u.size_ = 5;
        t^ = u;                     // the copy stops at the fields
        println(String + "tail copy = " + t^.size_ + " " + buf[17] + " " + buf[27]);
        Tail2^ w = new(buf) Tail2;
        w^.words_[1][2] = 5;        // 4 + (1*4 + 2)*4 = 28
        println(String + "tail2 = " + sizeof(Tail2) + " " + w^.n_ + " " + buf[28] + " "
                  + sizeof(Tail3));
        delete buf;
    }

    return 0;
}

/* a TRAILING COMMA in the field tuple separates nothing. Rejected at the comma —
   the token to delete. (An empty slot is meaningful when SUPPLYING values, in a
   construction `Pt p(,2)` or a destructure `(x,,z) = t`, but a declaration list has
   no name to omit. And `(int x, ...)` is the incomplete form, which this is a
   half-typed version of.) */
//-EXPECT-ERROR: Expected a field after ','.
//TrailComma(int x, ) { }

/* a LEADING or INTERIOR empty slot already failed on the missing name — only the
   trailing one could slip past the loop's emptiness test. */
//-EXPECT-ERROR: Expected parameter name.
//MidComma(int x, , int y) { }

/* a typeless field with NO default has nothing to infer from. */
//-EXPECT-ERROR: Field 'x' needs an explicit type
//NoType(x) {
//    void p() { println(String + x); }
//}

/* a field default that CONSTRUCTS is code, not data — a default must be a
   foldable constant or an aggregate of foldable constants. */
//-EXPECT-ERROR: is not a constant expression
//BadC(Pt p_ = Pt(7)) { }
//int badc() { BadC b; return b.p_.psum(); }

/* the zero-arg construction spelling is still a construction, not data — an
   ABSENT default already means "default-construct the field". */
//-EXPECT-ERROR: is not a constant expression
//BadZ(Pt p_ = Pt()) { }
//int badz() { BadZ b; return b.p_.psum(); }

/* the check recurses into aggregate slots. */
//-EXPECT-ERROR: is not a constant expression
//BadT((int, Pt) t_ = (1, Pt(2))) { }
//int badt() { BadT b; return b.t_[0]; }

/* a CALL default is code too. */
//-EXPECT-ERROR: is not a constant expression
//int five() { return 5; }
//BadF(int f_ = five()) { }
//int badf() { BadF b; return b.f_; }

/* the rule reaches a template FLAVOR's fields (checked per instance). */
//-EXPECT-ERROR: is not a constant expression
//BadTm<T>(T t_ = 1, Pt p_ = Pt(3)) { }
//int badtm() { BadTm<int> b; return b.t_; }

/* ...a BLOCK-SCOPE class... */
//-EXPECT-ERROR: is not a constant expression
//int badl() {
//    BadL(Pt p_ = Pt(4)) { }
//    BadL b;
//    return b.p_.psum();
//}

/* ...and a field APPENDED by an incomplete class's re-open. */
//-EXPECT-ERROR: is not a constant expression
//Inc(int a_ = 1, ...) { }
//Inc(Pt p_ = Pt(5)) { }
//int badi() { Inc b; return b.a_; }

/* heap allocation in a default is code twice over. */
//-EXPECT-ERROR: is not a constant expression
//BadH(int^ h_ = new int) { }
//int badh() { BadH b; return b.h_^; }

/* (a string-literal default is a CONSTANT — positives in Mix above.) */

/* a TYPELESS field cannot infer from an aggregate (inference is scalar-only
   — its own, earlier diagnostic). */
//-EXPECT-ERROR: must be a constant expression
//BadY(y = (1, 2)) { }
//int bady() { BadY b; return b.y[0]; }

/* a field's array size must be a constant: a global variable is not. */
//-EXPECT-ERROR: Array size must be an integer constant.
//global intptr g_dimvar = 3;
//BadDim(int a_[g_dimvar]) { }

/* a zero-length array must be the LAST field... */
//-EXPECT-ERROR: must be the last field
//MidTail(uint8 d_[0], int n_) { }

/* ...including once a re-open appends fields to an incomplete class. */
//-EXPECT-ERROR: must be the last field
//OpenTail(uint8 d_[0], ...) { }
//OpenTail(int n_) { }

/* only the OUTERMOST dimension may be 0. */
//-EXPECT-ERROR: Only the outermost dimension of a zero-length array may be 0.
//InnerZero(int w_[4][0]) { }

/* nowhere but a class field: a local, a global, a parameter, a tuple slot, a named
   constant that folds to 0, a `new` of zero elements. */
//-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
//int zloc() { int z[0]; return 0; }

//-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
//global uint8 g_z[0];

//-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
//void zparam(uint8 z[0]) { }

//-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
//global (int, uint8[0]) g_zt;

//-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
//int zconst() { int z[kNone]; return sizeof(z); }

//-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
//int znew() { int[] p = new int[0]; delete p; return 0; }

/* a for over the tail: it has no length. */
//-EXPECT-ERROR: A zero-length array has no length to loop over.
//int zfor() { Tail t; for (b^ : t.data_) { b^ = 0; } return 0; }

/* a class ending in a zero-length array is never a base: the derived fields would
   lie on top of the tail... */
//-EXPECT-ERROR: ends in a zero-length array and cannot be a base class
//Tail : TailDer(int more_) { }

/* ...nor a field of another class, last or not. */
//-EXPECT-ERROR: ends in a zero-length array and cannot be a field of another class
//WrapTail(int n_, Tail t_) { }
