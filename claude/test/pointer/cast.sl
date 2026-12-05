/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test casting of pointers.

the term cast is exclusive to pointers.
casting a pointer reinterprets what is at the address.
it does not change the object.

iterators and references are pointers.

    Type^ tgt = <Type^> src;
    Type[] tgt = <Type[]> src;

assume these named references have these types.

    void^ voidp;
    int8^ int8p;
    uint8^ uint8p;
    Type^ ref;
    Type[] iter;
    OtherType^ other;
    const Type^ constp;
    Type^ mutp;
    intptr num;
    Type arr[5];

    Base(int a) { }
    Base : Derived() { }
    Base^ base_ref;
    Base[] base_iter;
    Derived derived;
    Derived derived_array[5];

implicit casts are the widening rules of pointers.
you may lose information.
but you may not add information.

nullptr has flex type.
any type pointer can be set to nullptr.
a pointer of type void^ may be set to any type pointer.

    ref = nullptr;
    iter = nullptr;
    voidp = ref;
    voidp = iter;

iterators can be demoted to references of the same type or void^.

    iter = nullptr;
    ref = iter;

mutable pointers can become const pointers.

    constp = mutp;

arrays may be demoted to iterators or references of the same type or void^.
in this case, array means the address of the stored data.
so it's like a pointer.

    iter = arr;
    ref = arr;

a reference to a derived class may be demoted to a reference to any
of its ancestor classes.
an iterator to a derived class may be demoted to an iterator to any
of its ancestor classes if and only if the derived class and the
ancestor class are the same size.

    base_ref = ^derived;
    base_iter = ^derived_array[0];

implicit casts may be made explicit.

    ref = <Type^> nullptr;
    iter = <Type[]> nullptr;
    ref = <Type^> iter;
    voidp = <void^> ref;
    voidp = <void^> iter;
    constp = <const Type^> mutp;
    iter = <Type[]> arr;
    ref = <Type^> arr;
    base_ref = <Base^> ^derived;
    base_iter = <Base[]> ^derived_array[0];

you may cast a buffer-class pointer to a pointer of any type.
you may cast a pointer of any type to a buffer-class pointer.
you may cast a pointer to a base class to a pointer to a class derived
from the same base class.
otherwise, you may not cast a non-buffer-class pointer directly to a
different non-buffer-class pointer.
buffer-class pointers are void^, int8^, uint8^.

all other casts are explicit.
they add information.

    ref = <Type^> voidp;
    ref = <Type^> int8p;
    ref = <Type^> uint8p;

casts may be chained.
this is how you indirectly cast a non-buffer-class pointer to a
different non-buffer-class pointer.

    ref = <Type^> <void^> other;
    ref = <Type^> <int8^> other;
    ref = <Type^> <uint8^> other;

a cast may directly add or remove const.

    constp = <const Type^> mutp;
    mutp = <Type^> constp;

<const> and <mutable> may be used to add or remove const from
pointers of the same type.

    constp = <const> mutp;
    mutp = <mutable> constp;

pointers may be implicitly cast to integers of type intptr.
integers of type intptr may be explicitly cast to pointers.
no other integer type may be cast to or from pointers.

    num = ref;
    num = iter;
    num = <intptr> ref;
    num = <intptr> iter;
    ref = <Type^> num;
    iter = <Type[]> num;

pointers of type void must be references.
void has no stride.
it cannot be an iterator.
void[] is a compile error.

you may not cast a pointer to an array.
in this case, array means the stored data - not the address of the
stored data.
Type[N] is not a pointer type. it cannot be used in a cast expression.
Type[N]^ is a pointer type. it may be used in a cast expression.
Type[N][] is a pointer type. it may be used in a cast expression.
no cast is needed for the reference because that is exactly the
type of ^arr.
an explicity cast is need to reinterpret a reference to an array to
an iterator to an array.

    Type[5]^ arr_ref = ^arr;
    Type[5][] arr_iter = <Type[5][]> ^arr;

pointer cast shorthand notation is similar to type conversion shorthand.
it combines a declaration with a type cast.

    ptr Ptr = qtr; --> Ptr ptr = <Ptr> qtr;

note:
testing casting between base and derived pointers is in class/inheritance.sl.
*/

/*
claude says:

- `<Type^> operand` is a pointer reinterpret cast: a prefix unary (precedence
  3), so chained casts `<A^> <void^> x` nest right-to-left. it parses wherever
  an expression may begin; a leading `<` is unambiguous, since binary `<` only
  appears between operands. the address is unchanged — under opaque `ptr` a
  pointer-to-pointer cast emits no instruction; only the `intptr` boundary emits
  a `ptrtoint` / `inttoptr`.
- the rules are enforced in classify. an IMPLICIT cast (a bare assignment) may
  only strip information: nullptr -> any pointer, any pointer -> `void^` or
  `intptr`, and an iterator demoted to a reference of the same pointee. an
  EXPLICIT cast additionally bridges through a buffer-class pointer (`void^`,
  `int8^`, `uint8^`) or `intptr`, and reinterprets an iterator <-> a reference
  of the same pointee. two unrelated non-buffer pointers may not cast directly —
  chain through `void^`. only `intptr` bridges pointers and integers.
- DERIVED -> ANCESTOR is implicit (the base is the slot-0 sub-object, so the address
  is unchanged), but the two pointer kinds do not answer alike. a REFERENCE names ONE
  object and always demotes. an ITERATOR STRIDES by its pointee, so `derived_iter + 1`
  read as a base iterator would land mid-object whenever the derived is bigger — it
  demotes only when the two are the SAME SIZE, which is the canon's iff above. a class
  size is no compile-time constant here (it is the layout LLVM owns), so classify asks
  the structural equivalent: same size iff every step from the derived down to the
  ancestor adds NO fields of its own beyond the `_$base` slot (classChainSameSize).
  the array->element decay rides the same gate, since it decays TO an iterator.
- an ARRAY decays to a pointer (it is storage, addressed as `^arr[0]`): a bare
  array implicitly casts to the ELEMENT pointer `Type[]` / `Type^` (size dropped),
  and `<Type[]> arr` / `<Type^> arr` is the explicit form. classify rewrites the
  array to `^arr[0]` (an address-of), so codegen needs no special case. The
  WHOLE-array ref `Type[N]^` is NOT implicit from a bare array — write `^arr`
  (address-of, exactly its type; `int[5]^ r = arr` errors). As a function ARGUMENT
  the whole-array ref is a convenience (`fn(arr)` -> `fn(^arr)`) that plays no part
  in matching: so an array arg matching BOTH a whole-array-ref param (`int[5]^`, via
  `^arr`, an EXACT rung-0 match) and an element-pointer param (`int[]` / `int^`, via
  the `^arr[0]` decay, a rung-2 cast) picks the whole-ref outright. Only an element
  ITERATOR-vs-REFERENCE contest (both `^arr[0]` decays at the same cast rung) ties ->
  Ambiguous (disambiguate with `^arr[0]`). `Type[N]` itself is not a pointer type, so
  it is never a cast target/endpoint.
- an array also demotes to `void^` (implicit and explicit, and as an argument): it
  decays to `^arr[0]`, which then strips to void^ on the ordinary pointer path, so a
  const array keeps its const (a `mutable void^` param rejects it). As an argument it
  ranks one rung behind the element decay, so `f(Type[])` beats `f(void^)`. A string
  literal is a `const char[N]` array, so it reaches a `(const void)^` the same way.
- `void` has no stride: a void pointer must be a reference (`void^`). `void[]`
  (a void iterator/array) is a compile error.
- DEFERRED to phase 6 (const correctness): `const Type^`, `<const>`, `<mutable>`,
  and the mutable<->const cast lines above. const is not yet a tracked pointer
  qualifier, so those rules and their test cases are held until const lands.
*/

import slids.string;
alias slids;

/* array -> void^ argument fixtures. */
int void_read(void ^p) { return (<int32^> p)^; }
int void_fill(mutable void ^p) {
    q = <int32^> p;
    q^ = 11;
    return 1;
}
int void_over(void ^p) { return 1; }
int void_over(int32[] p) { return 2; }

int32 main() {
    int32 a = 99;
    int32^ ref = ^a;

    /* nullptr flexes into any pointer type (implicit). */
    int32^ rnull = nullptr;
    void^  vnull = nullptr;
    println(String + "rnull is null= " + (rnull == nullptr));   // true
    println(String + "vnull is null= " + (vnull == nullptr));   // true

    /* any pointer -> void^ (implicit strip); void^ -> typed (explicit add). */
    void^ vp = ref;
    int32^ back = <int32^> vp;
    println(String + "void round-trip= " + back^);              // 99

    /* pointer <-> intptr. ptr->intptr implicit; intptr->ptr explicit. */
    intptr num = ref;
    int32^ fromnum = <int32^> num;
    println(String + "intptr round-trip= " + fromnum^);         // 99

    /* the explicit form of the implicit ptr->intptr. */
    intptr num2 = <intptr> ref;
    println(String + "same address= " + (num == num2));         // true

    /* iterator -> reference of the same pointee (implicit demote). */
    int32 buf[4];
    buf[0] = 7;
    int32[] it = ^buf[0];
    int32^ eref = it;
    println(String + "demote= " + eref^);                       // 7

    /* reference -> iterator of the same pointee (explicit add). */
    int32[] it2 = <int32[]> eref;
    println(String + "promote= " + it2^);                       // 7

    /* a const-EXPRESSION dim in a CAST target type — a pointer to a tuple whose
       slot is `int[kCast]` (`int32[N]^` array-then-`^` isn't a type; a tuple slot
       is how a const dim rides a pointer target). Folded + baked onto the cast
       node; the address round-trips. */
    const int kCast = 3;
    void^ avp = ^a;
    void^ aback = <(int32[kCast], int32)^> avp;          // target slot has a const dim
    println(String + "castN= " + (avp == aback));               // true

    /* buffer-class bridges any two pointers (explicit both ways). */
    int16 h = 1234;
    int16^ hp = ^h;
    int8^  raw = <int8^> hp;
    int16^ hp2 = <int16^> raw;
    println(String + "buffer round-trip= " + hp2^);             // 1234

    /* two unrelated non-buffer pointers reinterpret by chaining via void^. */
    int32^ cp = <int32^> <void^> ref;
    println(String + "chain= " + cp^);                          // 99

    /* a store into a pointer-typed slot obeys the same rules: an element of a
       references array, or a deref. */
    int32^ refs[2];
    refs[0] = ref;
    refs[1] = ^a;
    println(String + "ref array= " + refs[1]^);                 // 99

    /* iterators are pointers too — they strip implicitly, same as references. */
    buf[1] = 8;
    int32[] it1   = ^buf[1];
    void^   viter = it1;                 // iterator -> void^ (implicit strip)
    intptr  inum  = it1;                 // iterator -> intptr (implicit strip)
    int32[] inull = nullptr;             // nullptr -> iterator (implicit)
    println(String + "iter is null= " + (inull == nullptr));    // true

    /* explicit iterator casts: <intptr> iter, intptr -> iter, iter -> ref. */
    intptr  xnum  = <intptr> it1;
    int32[] fromi = <int32[]> xnum;      // intptr -> iterator (explicit)
    int32^  iref  = <int32^> it1;        // iterator -> reference (explicit)
    int32[] backit = <int32[]> viter;    // void^ -> iterator (buffer -> any)
    println(String + "iter explicit= " + fromi^);               // 8
    println(String + "iter->ref= " + iref^);                    // 8
    println(String + "void iter round-trip= " + backit^);       // 8
    println(String + "iter addr= " + (inum == xnum));           // true

    /* uint8^ is a buffer-class pointer, like int8^. */
    uint8^ up    = <uint8^> ref;         // any -> uint8 buffer
    int32^ fromu = <int32^> up;          // uint8 buffer -> any
    println(String + "uint8 round-trip= " + fromu^);            // 99

    /* bridge two UNRELATED non-buffer pointers (int16^ <-> int32^) by chaining
       through a buffer-class type. the reinterpreted value is meaningless, so
       verify the ADDRESS survives the round trip. */
    int32^ bvoid = <int32^> <void^> hp;  // via void^
    int32^ bu8   = <int32^> <uint8^> hp; // via uint8^
    intptr ha    = <intptr> hp;
    println(String + "bridge void= " + (<intptr> bvoid == ha)); // true
    println(String + "bridge uint8= " + (<intptr> bu8 == ha));  // true

    /* a cast in a larger expression (operand of ==), and a cast of a complex
       operand (an `^arr[i]` iterator, not a bare variable). */
    println(String + "expr cast= " + (<intptr> ref == num));    // true
    void^   cv = <void^> ^buf[1];
    int32[] ci = <int32[]> cv;
    println(String + "complex operand= " + ci^);                // 8

    /* a cast TO an ALIASED pointer type keeps the alias transparent: deref the
       cast result directly, so the cast expression's OWN type drives the load. (A
       spelling round-trip would clobber 'Pint' to an unknown slid and mis-lower
       the pointee.) */
    alias Pint = int32;
    int32 av = 77;
    int32^ ap = ^av;
    println(String + "alias cast= " + (<Pint^> ap)^);           // 77

    /* an ARRAY decays to a pointer — it is storage, addressed as ^arr[0]. A bare
       array implicitly casts to the ELEMENT pointer (size dropped); the explicit
       <Type[]> / <Type^> form casts the same address; the WHOLE-array ref keeps the
       size and is spelled ^arr (address-of, no cast). */
    int32 darr[5] = (10, 20, 30, 40, 50);
    int32[] dq = darr;                                   // implicit -> ^darr[0]
    int32^  dp = darr;                                   // implicit element-0 ref
    println(String + "decay iter= " + dq^ + " " + dq[4]);       // 10 50
    println(String + "decay ref= " + dp^);                      // 10
    int32[] dqx = <int32[]> darr;                        // explicit element decay
    int32^  dpx = <int32^> darr;
    println(String + "decay cast= " + dqx^ + " " + dpx^);       // 10 10
    int32[5]^ dwhole = ^darr;                            // whole-array ref: ^arr, no cast
    println(String + "decay whole= " + dwhole^[0] + " " + dwhole^[4]);   // 10 50

    /* an array demotes to void^ as well: implicit, explicit, as an argument (read
       and written through), and an element-pointer overload outranks the void^ one. */
    void^ dv = darr;                                     // implicit -> ^darr[0] -> void^
    void^ dvx = <void^> darr;                            // explicit
    println(String + "decay void= " + (<int32^> dv)^ + " " + (dv == dvx));   // 10 true
    println(String + "decay void arg= " + void_read(darr));     // 10
    int32 dfill = void_fill(darr);
    println(String + "decay void fill= " + dfill + " " + darr[0]);         // 1 11
    println(String + "decay void over= " + void_over(darr));    // 2
    const int32 dconst[2] = (5, 6);
    println(String + "decay void const= " + void_read(dconst)); // 5

    /* a string literal is a const char array: it reaches a (const void)^. */
    (const void)^ lv = "hi";
    println(String + "literal void= " + (<(const char)^> lv)^); // h

    /* pointer cast SHORTHAND: `ptr Ptr = qtr;` is `Ptr ptr = <Ptr> qtr;` — the
       ordinary cast rules, in every slot the conversion shorthand reaches. */
    shv void^ = ref;                                     // new var, implicit strip
    shb int32^ = shv;                                    // void^ -> typed (explicit add)
    println(String + "sh void= " + shb^);                       // 99
    shn int32^ = num;                                    // intptr -> pointer
    println(String + "sh intptr= " + shn^);                     // 99
    shi int32[] = eref;                                  // reference -> iterator
    println(String + "sh iter= " + shi^);                       // 7
    sha Pint^ = vp;                                      // identifier-led target
    println(String + "sh alias= " + sha^);                      // 99
    shc int32^ = void^ = hp;                             // chained: <int32^> <void^> hp
    println(String + "sh chain= " + (<intptr> shc == ha));      // true
    shb int32^ = fromi;                                  // EXISTING var: iterator -> ref
    println(String + "sh assign= " + shb^);                     // 8
    refs[0] int32^ = xnum;                               // store into an index slot
    println(String + "sh store= " + refs[0]^);                  // 8
    int32^ shd int32^ = vp;                              // decl-type init slot
    println(String + "sh decl= " + shd^);                       // 99

    /* compile errors — each uncommented in isolation by the negative runner. */

    //-EXPECT-ERROR: Cannot implicitly cast 'void^' to 'int32^'
    //ref = vp;

    //-EXPECT-ERROR: Cannot implicitly cast 'intptr' to 'int32^'
    //ref = num;

    //-EXPECT-ERROR: Cannot implicitly cast 'int32^' to 'int16^'
    //hp = ref;

    //-EXPECT-ERROR: Cannot implicitly cast 'int32^' to 'int32[]'
    //it = ref;

    //-EXPECT-ERROR: reinterpret indirectly through 'void^'
    //cp = <int32^> hp;

    //-EXPECT-ERROR: only 'intptr' may be cast to or from a pointer
    //ref = <int32^> a;

    /* the TARGET branch of the same rule: a non-intptr integer target. */
    //-EXPECT-ERROR: only 'intptr' may be cast to or from a pointer
    //num = <int16> ref;

    /* a dereference yields a value, not a pointer (a complex operand). */
    //-EXPECT-ERROR: only 'intptr' may be cast to or from a pointer
    //num = <int32^> ref^;

    /* an ARRAY decays to a pointer, so it IS a valid cast operand now: the element
       decay `<int32^> buf` == `<int32^> ^buf[0]` (verified above via dqx / dpx).
       The WHOLE-array ref, though, is NOT implicit from a bare array — spell `^arr`;
       a bare array to `int32[5]^` is a compile error. */
    //-EXPECT-ERROR: Cannot assign 'int32[5]' to 'int32[5]^'
    //int32[5]^ badwhole = darr;
    //println(String + "bad= " + badwhole^[0]);

    /* a const array to a MUTABLE void^ param would drop the const. */
    //-EXPECT-ERROR: Cannot pass a const value to a 'mutable' parameter
    //int32 bvf = void_fill(dconst);
    //println(String + "bad= " + bvf);

    /* a string literal (const char[N]) to a mutable void^ drops the const too. */
    //-EXPECT-ERROR: Cannot drop 'const'
    //void^ bvl = "hi";
    //println(String + "bad= " + (bvl == nullptr));

    //-EXPECT-ERROR: A void pointer must be a reference 'void^'
    //void[] bad = nullptr;

    /* void as an array (not just an iterator) is rejected the same way. */
    //-EXPECT-ERROR: A void pointer must be a reference 'void^'
    //void bad2[3];

    /* a store into a pointer slot is checked too (deref and index). */
    //-EXPECT-ERROR: Cannot implicitly cast 'int16^' to 'int32^'
    //refs[0] = hp;

    //-EXPECT-ERROR: Cannot implicitly cast 'int16^' to 'int32'
    //ref^ = hp;

    /* the pointer cast shorthand is no loophole: the explicit cast rules apply. */
    //-EXPECT-ERROR: reinterpret indirectly through 'void^'
    //shx int16^ = ref;
    //println(String + "bad= " + shx^);

    //-EXPECT-ERROR: only 'intptr' may be cast to or from a pointer
    //shy int32^ = a;
    //println(String + "bad= " + shy^);

    /* an identifier-led target obeys the same rules. */
    //-EXPECT-ERROR: reinterpret indirectly through 'void^'
    //shz Pint^ = hp;
    //println(String + "bad= " + shz^);

    return 0;
}
