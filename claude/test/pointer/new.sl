/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test new and delete.

new returns a reference or an iterator.
delete sets the pointer to nullptr.

    int^ ref = new int;
    int[] iter = new int[4];
    delete ref;
    delete iter;

placement new instantiates the object at the given buffer-class pointer.
buffer-class pointers are void^, int8^, uint8^.

    intptr sz = 2 * sizeof(int);
    void^ rawp = new int8[sz];

    int[] intp = new(rawp) int[2];

    delete rawp;
*/

/*
claude says:

- a kNewExpr (a primary). grammar: `new`, an optional `(addr)` placement prefix,
  the element type, an optional `[n]` size. children[0] = the array-size expr (or
  null = single), [1] = the placement-address expr (or null = heap). yields T^
  (single) or T[] (array). children[2] = the initializer — a single object's ctor args,
  or an array's size-matched initializer tuple. `new T(value)` and `new T[k](...)` are
  LANDED: construction routes through the declarator funnel (codegen emitConstructAt), so
  an array initializer distributes exactly like the stack `T arr[k](...)` form. a
  kDeleteStmt holds the pointer EXPRESSION in children[0].
- the element type is the ONE parseType, so it is ANY variable type — a pointer,
  iterator, tuple, grouped `(const int)^`, alias, or multi-dim array.
- placement vs a `(`-led ELEMENT type after `new (`: newParenStartsPlacement()
  decides by the token AFTER the balanced `(...)` — a type-start (primitive / ident
  / `::` / `const` / `(`) means placement (a placement addr is always followed by an
  element type); anything else (`^ ^^ [] [N] ; , ) { EOF`) means the `(...)` IS the
  element type (tuple `(int,int)`, grouped `(const int)^`). corner: `new (Foo)(3)`
  reads as placement, not `new Foo(3)`.
- MULTI-DIM `new T[n][d]...`: the first `[n]` is the runtime count, the further `[d]`
  dims are the element's trailing dims (n copies of T[d]...); a non-literal element
  dim is rejected (no dim folding in `new`).
- classify: a heap element must be statically sized (widen::typeByteSize >= 0 —
  Phase 4 primitives; a slid -> "Cannot allocate"); an array size must be
  integer-class; a placement address must be a buffer-class pointer (void^ /
  int8^ / uint8^, the same set as casts). delete's operand is ANY pointer
  EXPRESSION (classify: a pointer type); an LVALUE (variable / field / element /
  slot / deref) is nulled back, an RVALUE (call return / op result) is freed only.
- codegen: `new T` -> malloc(sizeof(T)); `new T[n]` -> malloc(n * sizeof(T));
  placement -> the address itself (no allocation — for primitives nothing is
  constructed). delete -> load the pointer, free(it), store null back. malloc /
  free are declared in the module preamble. No destructors run — those land with
  classes (Phase 5).
*/

import slids.memory;
import slids.string;
alias slids;

alias Big = int64;

Simple(int x_ = -2) {
    _() {
        println(String + "Simple:ctor: " + x_);
    }
    ~() {
        println(String + "Simple:dtor: " + x_);
    }
}

// a TRIVIAL class (no ctor/dtor) with two field defaults — exercises field-init
// without the cookie/hook machinery, and multi-field construction.
Plain(int a_ = 9, int b_ = 8) {
}

// returns a heap pointer — delete of the RETURN VALUE is an rvalue (freed, nothing
// to null).
int^ allocInt() { return new int; }

// allocation SITES outside main: the leak report names the function — a namespace
// function by its qualified name, a template method by its flavor.
leakns {
int64^ leak() { return new int64; }
}
LeakBox<T>(T v_) { T^ make() { return new T; } }

int32 main() {
    /* the memory manager's exit report: every count balances except the
       deliberate leaks at the end of main, each listed with its allocation site. */
    memory:show_exit_report(true);

    /* heap single: new T -> T^. */
    int^ ref = new int;
    ref^ = 42;
    println(String + "single= " + ref^);                    // 42
    delete ref;
    println(String + "freed single= " + (ref == nullptr));  // true

    /* heap array: new T[n] -> T[] (n is a runtime expression). */
    int[] iter = new int[4];
    iter[0] = 7;
    iter[3] = 9;
    println(String + "array[0]= " + iter[0]);               // 7
    println(String + "array[3]= " + iter[3]);               // 9
    delete iter;
    println(String + "freed array= " + (iter == nullptr));  // true

    /* placement: a raw buffer-class buffer, then build an int[2] inside it. */
    intptr sz = 2 * sizeof(int);
    void^ rawp = new int8[sz];
    int[] intp = new(rawp) int[2];
    intp[0] = 100;
    intp[1] = 200;
    println(String + "placement[0]= " + intp[0]);           // 100
    println(String + "placement[1]= " + intp[1]);           // 200
    delete rawp;

    /* a non-4-byte element: the allocation size multiplies by the width. */
    int64[] wide = new int64[3];
    wide[2] = 7;
    println(String + "wide[2]= " + wide[2]);                // 7
    delete wide;

    /* placement single: new(addr) T (no [n]) -> T^. */
    int8[] one = new int8[sizeof(int)];
    int^ slot = new(one) int;
    slot^ = 5;
    println(String + "placement single= " + slot^);         // 5
    delete one;

    /* the new result obeys the implicit cast rules — a single object strips to
       void^ / intptr, same as any pointer. */
    void^ vp = new int;
    println(String + "to void^= " + (vp != nullptr));       // true
    delete vp;
    intptr ip = new int;
    println(String + "to intptr= " + (ip != 0));            // true
    int^ ipp = <int^> ip;                            // explicit intptr -> pointer
    delete ipp;

    /* new of an alias type resolves the element (Big = int64). a `Big^` lhs is
       not yet declarable, so the result is held in an int64^. */
    int64^ ab = new Big;
    ab^ = 11;
    println(String + "alias elem= " + ab^);                 // 11
    delete ab;

    /* new/delete a single object. */
    println(String + "ctor 1 after");
    simple_ref = new Simple(1);
    delete simple_ref;
    println(String + "dtor 1 before");

    /* new/delete an array of objects. */
    println(String + "ctor -2 -2 -2 after");
    simple_arr = new Simple[3];
    simple_arr[0].x_ = 10;
    simple_arr[1].x_ = 11;
    simple_arr[2].x_ = 12;
    delete simple_arr;
    println(String + "dtor 12 11 10 before");

    /* placment new a single object and direct call the dtor. */
    println(String + "ctor 20 after");
    raw_ptr = new int8[sizeof(Simple)];
    simple_place = new(raw_ptr) Simple(20);
    simple_place^.~();
    delete raw_ptr;
    println(String + "dtor 20 before");

    /* placement new as a STATEMENT: run for the ctor side effect, the value
       (the addr already in hand) discarded; the dtor called directly after. */
    println(String + "ctor 21 after");
    int8[] raw2 = new int8[sizeof(Simple)];
    new(raw2) Simple(21);
    Simple^ sview = <Simple^> raw2;
    println(String + "splaced= " + sview^.x_);
    sview^.~();
    delete raw2;
    println(String + "dtor 21 before");

    /* a PRIMITIVE pointee's `.~()` is a NO-OP — the pseudo-destructor rule:
       a generic destroy path spells `ptr^.~()` for every element type, so
       the primitive flavors must compile (and do nothing). */
    int8[] rawi = new int8[sizeof(int)];
    int^ iview = new(rawi) int;
    iview^ = 5;
    iview^.~();
    println(String + "pseudo= " + iview^);
    delete rawi;

    /* a POINTER pointee is scalar too: its `.~()` is the same NO-OP (a
       Vector<T^> destroy path), and the pointee it points at is untouched. */
    int pz = 9;
    int^^ pview = new int^;
    pview^ = ^pz;
    pview^.~();
    println(String + "pseudo ptr= " + pview^^);
    delete pview;

    /* a TRIVIAL class: field-init only (no ctor/dtor output), plain free. */
    pl = new Plain(1, 2);                              // multi-field construct
    println(String + "plain single: " + pl^.a_ + " " + pl^.b_);   // 1 2
    delete pl;
    pls = new Plain[2];                                // array: field defaults, no cookie
    println(String + "plain array: " + pls[0].a_ + " " + pls[1].b_); // 9 8
    delete pls;

    /* a no-args single new: default-construct. */
    println(String + "default ctor after");
    sd = new Simple;
    delete sd;
    println(String + "default dtor before");                 // ctor/dtor -2

    /* field WRITES through different lvalue bases. */
    Plain pv;
    pv.a_ = 7;                                         // plain class value: cls.field
    println(String + "pv.a= " + pv.a_);                      // 7
    sp = new Simple(5);
    sp^.x_ = 99;                                       // pointer deref: ptr^.field
    delete sp;                                         // dtor 99

    /* null single-delete is a safe no-op (not a crash). */
    Simple^ snull = nullptr;
    delete snull;
    println(String + "survived null delete");

    /* delete takes ANY pointer expression, not just a variable: a NON-variable
       lvalue (array element / tuple slot) is freed AND nulled back; an rvalue (a
       call return) is freed with nothing to null. */
    {
        int^ ea[2] = (new int, new int);
        delete ea[0];                                     // array element lvalue
        println(String + "ea[0] null= " + (ea[0] == nullptr));   // true
        delete ea[1];
        (int^, int^) et = (new int, new int);
        delete et[0];                                     // tuple slot lvalue
        println(String + "et[0] null= " + (et[0] == nullptr));   // true
        delete et[1];
        delete allocInt();                                // rvalue (fn return)
        /* a DEREF lvalue: pp^ is a pointer; delete frees it + nulls pp^. (`int^ ^`
           spells the pointer-to-pointer type — `int^^` mis-lexes as the `^^` operator;
           see todo.) */
        int^ rr = new int;
        int^ ^ pp = ^rr;
        delete pp^;
        println(String + "deref delete, rr null= " + (rr == nullptr));   // true
        println(String + "non-variable delete ok");
    }

    /* --- the element type may be ANY variable type, not just a primitive or a
       class: a pointer, an array of pointers, a tuple, a grouped type, multi-dim. --- */

    /* a POINTER element: new T^ heap-allocates a pointer. (`int^ ^` spells the
       pointer-to-pointer result.) */
    int pe_v = 5;
    int^ ^ pe = new int^;
    pe^ = ^pe_v;
    println(String + "ptr elem= " + pe^^);                  // 5
    delete pe;

    /* an ARRAY of pointers: new T^[n] -> T^[]. */
    int pa_a = 1;
    int pa_b = 2;
    int^[] parr = new int^[2];
    parr[0] = ^pa_a;
    parr[1] = ^pa_b;
    int pa_sum = parr[0]^ + parr[1]^;
    println(String + "ptr array= " + pa_sum);               // 3
    delete parr;

    /* a TUPLE element: new (T1,T2) -> (T1,T2)^ (disambiguated from placement). */
    (int,int)^ tup = new (int,int);
    tup^ = (10, 20);
    (int tu0, int tu1) = tup^;
    int tu_sum = tu0 + tu1;
    println(String + "tuple single= " + tu_sum);            // 30
    delete tup;

    /* a padded TUPLE array: (int8,int) lays out as {i8, pad, i32} — the alloc size
       is the LLVM-default struct size, so element addressing lands on the right
       stride. */
    (int8,int)[] tarr = new (int8,int)[3];
    tarr[0] = (1, 100);
    tarr[2] = (3, 300);
    (int8 tp_a, int tp_b) = tarr[2];
    int tp_sum = tp_a + tp_b;
    println(String + "tuple array= " + tp_sum);             // 303
    delete tarr;

    /* a GROUPED type: new (const int)^ -> a pointer to const int. */
    int cp_v = 7;
    (const int)^ ^ cpp = new (const int)^;
    cpp^ = ^cp_v;
    int cp_r = cpp^^;
    println(String + "const ptr= " + cp_r);                 // 7
    delete cpp;

    /* MULTI-DIM: new T[n][d]... — the FIRST dim is the runtime count, the rest are
       the element's dims (n copies of int[2][2]). */
    md = new int[2][2][2];
    md[0][0][0] = 1;
    md[1][1][1] = 8;
    int md_sum = md[0][0][0] + md[1][1][1];
    println(String + "multidim= " + md_sum);                // 9
    delete md;

    /* an array new WITH a size-matched initializer distributes it element-by-element,
       exactly like the stack `Simple arr[k](...)` form — each element gets its own value
       and its own ctor/dtor. the count must be a compile-time literal. */
    println(String + "ctor 7 8 9 after");
    sinit = new Simple[3](7, 8, 9);
    println(String + "init array= " + sinit[0].x_ + " " + sinit[1].x_ + " " + sinit[2].x_);  // 7 8 9
    delete sinit;
    println(String + "dtor 9 8 7 before");

    /* deliberate LEAKS — one per allocation path. the exit report lists each by
       its site string "file:line function type" and its block size. */
    leak_int = new int;                         // small: single primitive
    leak_int;
    leak_cls = new Simple(5);                   // small: single class (ctor runs, no dtor)
    leak_cls;
    leak_arr = new int[3];                      // small: primitive array
    leak_arr;
    leak_carr = new Simple[2];                  // small: class array + 8-byte count cookie
    leak_carr;
    leak_parr = new Plain[2];                   // small: trivial class array, no cookie
    leak_parr;
    leak_med = new uint8[1000];                 // medium
    leak_med;
    leak_huge = new uint8[1_100_000];           // huge
    leak_huge;
    leak_fn = allocInt();                       // site in a plain function
    leak_fn;
    leak_ns = leakns:leak();                    // site in a namespace function
    leak_ns;
    LeakBox<int16> lbox;
    leak_tmpl = lbox.make();                    // site in a template method
    leak_tmpl;

    /* compile errors — each uncommented in isolation by the negative runner. */

    //-EXPECT-ERROR: Cannot allocate 'void'
    //void^ nvp = new void;
    //println(String + "x= " + (nvp == nullptr));

    //-EXPECT-ERROR: A placement address must be a buffer-class pointer
    //int yy = 0;
    //int^ ypp = ^yy;
    //int[] qp = new(ypp) int[2];
    //qp[0] = 1;
    //println(String + "x= " + qp[0]);

    //-EXPECT-ERROR: Cannot delete a non-pointer value of type 'int32'
    //int32 nint = 0;
    //delete nint;

    /* deleting a deref whose pointee is NOT a pointer is a non-pointer delete (delete
       now takes any pointer EXPRESSION, so the restriction is the type, not the form). */
    //-EXPECT-ERROR: Cannot delete a non-pointer value of type 'int'
    //int^ dp = new int;
    //delete dp^;

    /* a non-integer array size (bool is integer-class and would be accepted). */
    //-EXPECT-ERROR: An array size must be an integer
    //float32 fsz = 2.0;
    //int[] fp = new int[fsz];
    //fp[0] = 1;
    //println(String + "x= " + fp[0]);

    /* an unknown element type. */
    //-EXPECT-ERROR: Unknown type 'Bogus'
    //int^ bp = new Bogus;
    //bp^ = 1;
    //println(String + "x= " + bp^);

    /* void has no size in the array form either. */
    //-EXPECT-ERROR: Cannot allocate 'void'
    //void^ wp = new void[4];
    //println(String + "x= " + (wp == nullptr));

    /* constructor args belong to a class, not a primitive. */
    //-EXPECT-ERROR: Only a class takes constructor arguments
    //int^ cp = new int(5);
    //println(String + "x= " + cp^);

    /* an array new WITH an initializer needs a LITERAL count — a runtime size has no
       fixed shape to match a fixed initializer against, so the initializer is rejected. */
    //-EXPECT-ERROR: An array allocation with a non-literal size cannot take an initializer
    //asz = 2;
    //ap = new Simple[asz](1, 2);
    //delete ap;

    /* a size-matched initializer is required — a mismatched shape rejects exactly like
       any array/tuple initializer (`(1)` is a scalar, not a 2-element array). */
    //-EXPECT-ERROR: Array initializer shape does not match the dimensions of 'Simple[2]'
    //ap2 = new Simple[2](1);
    //delete ap2;

    /* an explicit destructor call still needs the pointer form — a NAMED
       object (even a primitive, whose `.~()` would be a no-op) rejects. */
    //-EXPECT-ERROR: only allowed on a placement-constructed object
    //int32 ni = 0;
    //ni.~();

    /* a non-class, non-scalar receiver has no destructor spelling at all. */
    //-EXPECT-ERROR: A destructor call '.~()' requires a class object
    //(int, int)^ npp = nullptr;
    //npp^.~();

    /* a TUPLE element must be statically sized: a slot that is a class (runtime-sized
       via __$sizeof) leaves the whole tuple unsized, so it is not allocatable. */
    //-EXPECT-ERROR: Cannot allocate '(Simple, int)'
    //ts = new (Simple, int);
    //delete ts;

    /* only the LEADING count dim may be dynamic; a trailing ELEMENT dim is a type dim
       and must be a plain literal (a runtime / const-expression dim is not folded). */
    //-EXPECT-ERROR: A 'new' element array dimension must be a constant
    //int edn = 2;
    //ed = new int[3][edn];
    //delete ed;

    /* a bare `new` STATEMENT discards its allocation — only the placement
       form (the addr is already in hand) is a statement. */
    //-EXPECT-ERROR: must be a placement new
    //new Simple(1);

    /* new T[0] — a CONSTANT zero count is a zero-length array, legal only as the
       last field of a class. */
    //-EXPECT-ERROR: A zero-length array is allowed only as the last field of a class.
    //z = new Simple[0];
    //delete z;

    return 0;
}
