/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test enums.

enums may be defined in any scope where constants may be defined.

the default type for enum is int.
values outside the range of int require an explicit type.

the name is optional.
if no name is specified, the enum constants are declared in the enclosing scope.

the fully qualified name must be used (see exception below).

    enum int Demo ( kMix, kTape );
    int x = Demo:kMix;

the enum qualifier may be removed with alias.

    enum int Demo ( kMix, kTape );
    alias int Demo;
    int x = kMix;

enum conceptually/mechanically resolves to a type alias and a namespace.

    enum int Demo ( kMix, kTape );
    -->
    alias int Demo;
    Demo /*namespace*/ {
        const Demo /*aliased type*/ kMix = 0;
        const Demo /*aliased type*/ kTape = 1;
    };

    enum ( kBare, kNaked );
    -->
    const int kBare = 0;
    const int kNaked = 1;

    u2 = Demo:kTape;
    ##type(u2)          returns "Demo"
    ##type(Demo)        returns "int"
    ##type(Demo:kMix)   returns "const Demo"

float-type enums must have explicit constant values.
they cannot auto-increment.

    enum float MathConst (
        kPi = 3.14,
        kE = 2.718,
        kPhi = 1.618,
        kOops  <-- compile error
    )

the qualifier may be dropped in certain unambiguous contexts.
for examples:

    enum Language(kC, kCpp, kPascal, kForth, kSlids);
    void fn(Language lang = kC) {
        lang = kSlids;
        switch (lang) {
            kC: { }
            kSlids: { }
        }
    }

future todo:
re-open enums.
names cannot collide.
tbd: the constant list restarts at 0 ?
the first constant must have an assigned value ?
*/

import slids.string;
alias slids;

enum (
    kUnnamed1,
    kUnnamed2,
    kUnnamed3
);

enum /*int*/ Direction (
    kNorth,
    kSouth,
    kEast,
    kWest
);

/*
a member's explicit init is a qualified reference to another enum's member;
the following implicit member continues from it (auto-increment clones the
qualified anchor, so the clone must carry the qualifier).
*/
enum Mapped (
    kBase = Direction:kWest,
    kNext
);

/*
a member's explicit init references a file-scope const. the const is visible
even though the enum registers early — inits resolve in a later pass. forward
references work too (the const may be declared below the enum).
*/
const int kSix = 6;
enum FromConst (
    kVal = kSix,    // 6
    kNextVal        // 7, auto-increment from the const anchor
);
enum FwdConst ( kFwd = kEight );
const int kEight = 8;

/* qualifier gap: a member init references a sibling member bare. */
enum Sib ( s0, s1 = s0 );

/* the same, inside an expression — the canonical C idiom. */
enum Arith ( aA = 5, aB = aA + 1 );

/*
a bare-sibling anchor with a trailing implicit member: c2 continues from c1's
clone (the third anchor kind, alongside Mapped's qualified ref and FromConst's
const ref).
*/
enum Chain ( c0, c1 = c0, c2 );

/* a plain literal anchor with a trailing implicit member. */
enum Lit ( l0 = 5, l1 );

/* a wide underlying holds a value beyond int32's range. */
enum int64 Wide ( wBig = 5000000000 );

/* float member inits referencing a file-scope const, including a forward ref.
   every float member needs an explicit value (no auto-increment). */
const float fPi = 3.5;
enum float FConst ( fA = fPi, fB = 4.5 );
enum float FFwd ( fF = fLater );
const float fLater = 9.5;

/* a float-ALIAS underlying still requires explicit values (the float check is
   structural — it sees through the alias). */
alias Real = float;
enum Real FA ( ra = 1.5, rb = 2.5 );

/* a float64 underlying. */
enum float64 FD ( da = 1.25, db = 2.5 );

/* reverse direction: a file-scope const init reads an enum member. */
const int kFromMember = Direction:kEast;

/* option A: a forward sibling ref resolves (all members register first). */
enum Fwd2 ( q0 = q1, q1 = 1 );

/* a valid enum bool: members in range {0,1}. */
enum bool Flag ( off, on );

/*
a signed underlying holds a negative explicit value; the implicit member
auto-increments from the negative anchor.
*/
enum int8 Temp ( cold = -5, mild );

/* two explicit inits interspersed — the running counter resets twice. */
enum Multi ( m0 = 1, m1, m2 = 10, m3 );

/* a char underlying with char-literal member values. */
enum char Key ( a = 'A', b = 'Z' );

/* an unsigned underlying. */
enum uint8 U ( u0 = 200, u1 );

/* an aliased underlying type resolves through the alias chain to int8. */
alias Byte = int8;
enum Byte Small ( sa = 1, sb );

/* an anonymous enum with an explicit init — bare consts continue from it. */
enum ( az = 100, bz );

/*
an enum may be a namespace member. From outside, `Geo:Dir` is a qualified type
and `Geo:Dir:member` a qualified value. Inside Geo, Dir is bare: a sibling const
may read a member (Dir:east) and a const may be Dir-typed. An anonymous nested
enum's members (red/green/blue) become members of Geo itself.
*/
Geo {
    enum Dir ( north, south, east, west );   // 0,1,2,3
    const int ax = Dir:east;                 // 2 — in-namespace member ref
    const Dir corner = Dir:west;             // 3 — enum used as a type in Geo
    enum ( red, green, blue );               // 0,1,2 — members of Geo
}

/* order-independence: a const member's type names an enum declared below it. */
Ord {
    const Mode m = Mode:hi;                  // 1
    enum Mode ( lo, hi );
}

/* a qualified type used as a namespace member's type (cross-namespace). */
Ref {
    const Geo:Dir d = Geo:Dir:east;          // 2
}

/* deeper nesting: a 3-segment qualified type + 4-segment qualified value. */
Outer {
    Inner {
        enum Deep ( d0, d1 );
    }
}

void foo() {
    enum Language (
        kSlids,
        kCPP,
        kRust
    );

    Language lang = Language:kCPP;
    println(String + "lang = " + lang);

    /*
    reach goal: drop the qualifier in context.
    the type of the assigned variable is Language.
    the statement could get an implied alias Language.
    which ends at the semicolon.
    */
    Language best = kRust;
    println(String + "best = " + best);          // 2
    best = kSlids;
    println(String + "best = " + best);          // 0
}

/*
SIMPLIFIED ENUMS IN CONTEXT (the canon block above): a bare member name reads
against the enum the TARGET is typed with — and only when nothing else has the
name: a fallback after ordinary lookup, never a shadow, so `int x = kMix;` still
needs its qualifier or an `alias Enum;`. The sites: a typed declaration's init,
an assignment to an enum-typed variable (declared, or inferred from a member),
a parameter default, a field default, a return, a switch's labels off an
enum-typed scrutinee, either side of a comparison, and a call argument. A call
argument reads against the enums the call's candidates (every overload whose
parameter count fits) take at that position: a bare member found in exactly one
of them resolves, found in two or more is ambiguous. A call to overloads that
disagree on their return type lends no context to its result — negatives in main. A
STORE is a site too: a field store (bare in a method, or through an object /
pointer — including a pointer inferred from `new T`, a variable, a field, or a
call), a deref store, and an index store. A comparison reads its operand's enum
through the same shapes, a call's return included. A local inferred from an
enum-typed variable or call is typed by that enum too. A call's return type
counts when every overload of the name declares the same one.
*/
enum Lang ( kC, kCpp, kPascal, kForth, kSlids );

/* a parameter default, an assignment to the param, switch labels off the
   param, a return. */
Lang ctx_fn(Lang lang = kC) {
    println(String + "ctx param = " + lang);
    lang = kSlids;
    switch (lang) {
        kC: { println(String + "ctx switch = C"); }
        kSlids: { println(String + "ctx switch = Slids"); }
        default: { println(String + "ctx switch = other"); }
    }
    return kForth;
}

/* a field default. */
Speaker(Lang tongue_ = kPascal) {
    int say() { return tongue_; }
}

/* a field STORE: bare inside a method (lowers to self.tongue_). */
Talker(Lang tongue_) {
    void learn() { tongue_ = kSlids; }
    int say() { return tongue_; }
    bool fluent() { return tongue_ == kSlids; }   // a bare field compared
    Lang tongue() { return tongue_; }              // a getter
    /* switch labels off the bare FIELD (it lowers to self.tongue_). */
    int sw() {
        int r = 0;
        switch (tongue_) {
            kC: { r = 1; }
            kSlids: { r = 2; }
            default: { r = 3; }
        }
        return r;
    }
}

/* a local inferred from a pointer FIELD, then stored / compared through. */
Roster(Talker^ lead_) {
    bool leadSlids() {
        p = lead_;
        return p^.tongue_ == kSlids;
    }
    Talker^ lead() { return lead_; }
    /* a local inferred from a bare method call, compared through a getter. */
    bool leadForth() {
        w = lead();
        return w^.tongue() == kForth;
    }
}

/* a free function: one overload, so its return type is known before classify. */
Lang pick() { return kPascal; }

/* switch labels off a field through a POINTER, and off a CALL — the scrutinee's
   enum is peeked exactly as a comparison operand's is. */
int ctx_sw(Talker^ t) {
    int r = 0;
    switch (t^.tongue_) {
        kSlids: { r += 10; }
        default: { r += 20; }
    }
    switch (pick()) {
        kPascal: { r += 100; }
        default: { r += 200; }
    }
    return r;
}

/* overloads that DISAGREE on the return type: no context from a call to them. */
Lang twin(int a) { if (a > 0) { return kC; } return kCpp; }
float twin(float a) { return a; }

/* call arguments: a free function with a default, overloads on two enums that
   share a member name, a method called bare (declared below its caller) and
   through an object / pointer, an enum nested in the class. */
int ctx_arg(Lang a, Lang b = kC) { return a * 10 + b; }
int takes_int(int a) { return a; }
enum Hand ( kLeft, kRight );
enum Morality ( kRight, kWrong );
int moral(Hand h, int x) { return 10 + h; }
int moral(Morality m, float x) { return 20 + m; }
Desk(int n_ = 0) {
    enum Mode ( kRead, kWrite );
    int open_read() { return open(kRead); }
    int open_write() { return open(kWrite); }
    int open(Mode m) { return m; }
    int speak(Lang l) { return l; }
}

enum Bonk1 ( kOops );
enum Bonk2 ( kOops );
alias Bonk1;
alias Bonk2;
int bar() {
    /* compile error: ambiguous */
    //-EXPECT-ERROR: 'kOops' is ambiguous
    //int err = kOops;

    int good = Bonk1:kOops;
    int fine = Bonk2:kOops;
    return good + fine;
}

/*
anonymous enum in a function: members land as bare consts in the body frame,
default type int (usable in int arithmetic).
*/
int32 anon_local() {
    enum ( kLocalA, kLocalB, kLocalC );
    println(String + "kLocalA = " + kLocalA);
    println(String + "kLocalC = " + kLocalC);
    int sum = kLocalA + kLocalB + kLocalC;   // default int: plain int arithmetic
    println(String + "local sum = " + sum);
    return 0;
}

int32 main() {

    abc = Bonk1:kOops;
    println(String + ##type(abc));
    println(String + ##type(Bonk1));
    println(String + ##type(Bonk1:kOops));

    /* file-scope anonymous enum: all three members, auto-incremented from 0. */
    println(String + "kUnnamed1 = " + kUnnamed1);
    println(String + "kUnnamed2 = " + kUnnamed2);
    println(String + "kUnnamed3 = " + kUnnamed3);

    int u = anon_local();
    println(String + "u = " + u);

    enum float Consts (
        kPi = 3.14,
        kE = 2.718
    );

    println(String + "kNorth = " + Direction:kNorth);
    println(String + "kWest = " + Direction:kWest);
    println(String + "kPi = " + Consts:kPi);
    println(String + "kE = " + Consts:kE);

    println(String + "kBase = " + Mapped:kBase);
    println(String + "kNext = " + Mapped:kNext);

    println(String + "kVal = "     + FromConst:kVal);
    println(String + "kNextVal = " + FromConst:kNextVal);
    println(String + "kFwd = "     + FwdConst:kFwd);

    /* block-scope sibling ref. */
    enum BlockSib ( b0, b1 = b0 );
    println(String + "b0 = " + BlockSib:b0);
    println(String + "b1 = " + BlockSib:b1);

    println(String + "s0 = "   + Sib:s0);
    println(String + "s1 = "   + Sib:s1);
    println(String + "aA = "   + Arith:aA);
    println(String + "aB = "   + Arith:aB);
    println(String + "c0 = "   + Chain:c0);
    println(String + "c1 = "   + Chain:c1);
    println(String + "c2 = "   + Chain:c2);
    println(String + "l0 = "   + Lit:l0);
    println(String + "l1 = "   + Lit:l1);
    println(String + "wBig = " + Wide:wBig);
    println(String + "fA = "   + FConst:fA);
    println(String + "fB = "   + FConst:fB);
    println(String + "fF = "   + FFwd:fF);
    println(String + "ra = "   + FA:ra + " rb = " + FA:rb);   // float-alias enum
    println(String + "da = "   + FD:da + " db = " + FD:db);   // float64 enum
    println(String + "kFromMember = " + kFromMember);
    println(String + "q0 = "   + Fwd2:q0);
    println(String + "q1 = "   + Fwd2:q1);
    println(String + "off = "  + Flag:off);
    println(String + "on = "   + Flag:on);
    println(String + "cold = " + Temp:cold);
    println(String + "mild = " + Temp:mild);
    println(String + "m0 = "   + Multi:m0);
    println(String + "m1 = "   + Multi:m1);
    println(String + "m2 = "   + Multi:m2);
    println(String + "m3 = "   + Multi:m3);

    /* enums as namespace members + qualified type names. */
    println(String + "Geo:Dir:north = " + Geo:Dir:north);
    println(String + "Geo:Dir:west = "  + Geo:Dir:west);
    println(String + "Geo:ax = "        + Geo:ax);
    println(String + "Geo:corner = "    + Geo:corner);
    println(String + "Geo:red = "       + Geo:red);
    println(String + "Geo:blue = "      + Geo:blue);
    println(String + "Ord:m = "         + Ord:m);
    Geo:Dir gx = Geo:Dir:south;   // a qualified type name in a declaration
    println(String + "gx = " + gx);

    println(String + "Key:a = "    + Key:a);
    println(String + "Key:b = "    + Key:b);
    println(String + "U:u0 = "     + U:u0);
    println(String + "U:u1 = "     + U:u1);
    println(String + "Small:sa = " + Small:sa);
    println(String + "Small:sb = " + Small:sb);
    println(String + "az = "       + az);
    println(String + "bz = "       + bz);
    println(String + "Ref:d = "    + Ref:d);
    Outer:Inner:Deep dv = Outer:Inner:Deep:d1;   // 3-segment qualified type
    println(String + "dv = "       + dv);
    println(String + "deep0 = "    + Outer:Inner:Deep:d0);

    /* ##type — enum NAME -> underlying; MEMBER -> const <Enum>; a var inferred
       from a member keeps the enum label; an anonymous member has no label. */
    println(String + "##type(Direction) = " + ##type(Direction));
    println(String + "##type(Direction:kNorth) = " + ##type(Direction:kNorth));
    d2 = Direction:kEast;
    println(String + "##type(d2) = " + ##type(d2) + ", d2 = " + d2);
    println(String + "##type(kUnnamed1) = " + ##type(kUnnamed1));

    /* simplified enums in context (fixtures above main). */
    foo();
    int cr = ctx_fn();
    println(String + "ctx return = " + cr);                    // 3
    Lang cl = kCpp;
    println(String + "ctx decl = " + cl);                      // 1
    cl = kPascal;
    println(String + "ctx assign = " + cl);                    // 2
    println(String + "ctx cmp = " + (cl == kPascal) + " " + (kForth != cl));   // true true
    Speaker sp;
    println(String + "ctx field = " + sp.say());               // 2
    cli = Lang:kSlids;
    cli = kC;
    println(String + "ctx inferred = " + cli);                 // 0
    Geo:Dir gd = west;
    println(String + "ctx nested = " + gd);                    // 3

    /* a field store: bare in a method, through an object, through a declared
       pointer, through a pointer inferred from `new`; a deref store; an index store. */
    Talker tk;
    tk.learn();
    println(String + "ctx field store bare = " + tk.say());    // 4
    tk.tongue_ = kForth;
    println(String + "ctx field store obj = " + tk.say());     // 3
    Talker^ tq = ^tk;
    tq^.tongue_ = kPascal;
    println(String + "ctx field store ptr = " + tk.say());     // 2
    tn = new Talker;
    tn^.tongue_ = kCpp;
    println(String + "ctx field store new = " + tn^.say());    // 1
    delete tn;
    Lang^ lp = ^cl;
    lp^ = kSlids;
    println(String + "ctx deref store = " + cl);               // 4
    Lang la[2];
    la[1] = kForth;
    println(String + "ctx index store = " + la[1]);            // 3

    /* a comparison against a field (bare in a method, through an object, through
       a pointer inferred from `new`), a deref, and an index. */
    tk.learn();
    println(String + "ctx cmp field bare = " + tk.fluent());   // true
    println(String + "ctx cmp field obj = " + (tk.tongue_ == kSlids) + " " + (kC == tk.tongue_));   // true false
    tm = new Talker;
    tm^.tongue_ = kCpp;
    println(String + "ctx cmp field new = " + (tm^.tongue_ != kCpp));   // false
    delete tm;
    println(String + "ctx cmp deref = " + (lp^ == kSlids));    // true
    println(String + "ctx cmp index = " + (la[1] == kForth));  // true

    /* a base inferred from a variable / field (not just `new`), and a local
       inferred from an enum-typed variable. */
    tr = tq;
    tr^.tongue_ = kC;
    println(String + "ctx inferred ptr = " + tk.say() + " " + (tr^.tongue_ == kC));   // 0 true
    Roster ro;
    ro.lead_ = ^tk;
    tk.learn();
    println(String + "ctx inferred field = " + ro.leadSlids());   // true
    l2 = cl;
    l2 = kC;
    println(String + "ctx inferred copy = " + l2);             // 0

    /* calls: a free function, a method chain, a local inferred from each. */
    lf = pick();
    println(String + "ctx call = " + lf + " " + (pick() == kPascal));   // 2 true
    lf = kC;
    println(String + "ctx call inferred = " + lf);             // 0
    println(String + "ctx method chain = " + (ro.lead()^.tongue() == kSlids));   // true
    w = ro.lead();
    w^.tongue_ = kForth;
    println(String + "ctx method inferred = " + ro.leadForth() + " " + (ro.lead()^.tongue_ != kForth));   // true false

    /* switch labels off a bare field, an OBJECT's field, a pointer's field, a call. */
    int sf = 0;
    switch (tk.tongue_) {
        kForth: { sf = 4; }
        default: { sf = 5; }
    }
    println(String + "ctx switch field = " + tk.sw() + " " + sf + " " + ctx_sw(^tk));   // 3 4 120

    /* call arguments. */
    println(String + "ctx arg = " + ctx_arg(kSlids) + " " + ctx_arg(kCpp, kForth));   // 40 13
    println(String + "ctx arg overloads = " + moral(kLeft, 1) + " " + moral(kWrong, 1.5));      // 10 21
    Desk dk;
    println(String + "ctx arg bare method = " + dk.open_read() + " " + dk.open_write());   // 0 1
    println(String + "ctx arg method = " + dk.speak(kPascal) + " " + dk.open(kWrite));    // 2 1
    dkp = ^dk;
    println(String + "ctx arg method ptr = " + dkp^.speak(kForth));                      // 3

    /* NOT in context: a plain int target still needs the qualifier... */
    //-EXPECT-ERROR: Enum member 'kC' needs a namespace qualifier when used out of context.
    //int nc1 = kC;

    /* ...so does a member of a DIFFERENT enum than the target's... */
    //-EXPECT-ERROR: Enum member 'kNorth' needs a namespace qualifier when used out of context.
    //Lang nc2 = kNorth;

    /* ...a call argument to an int parameter... */
    //-EXPECT-ERROR: Enum member 'kCpp' needs a namespace qualifier when used out of context.
    //int nc3 = takes_int(kCpp);

    /* ...a call argument of a DIFFERENT enum than the parameter's... */
    //-EXPECT-ERROR: Enum member 'kNorth' needs a namespace qualifier when used out of context.
    //int nc8 = ctx_arg(kNorth);

    /* ...a call argument naming a member of BOTH overloads' enums... */
    //-EXPECT-ERROR: 'kRight' is ambiguous
    //int nc9 = moral(kRight, 1);

    /* ...and a variable inferred from a call to overloads that DISAGREE on the
       return type (the winner is picked only in classify). */
    //-EXPECT-ERROR: Enum member 'kC' needs a namespace qualifier when used out of context.
    //nc4 = twin(1);
    //nc4 = kC;

    /* ...and a field store of a member of a DIFFERENT enum than the field's. */
    //-EXPECT-ERROR: Enum member 'kNorth' needs a namespace qualifier when used out of context.
    //tk.tongue_ = kNorth;

    /* ...as does a comparison of a field against a member of a DIFFERENT enum. */
    //-EXPECT-ERROR: Enum member 'kNorth' needs a namespace qualifier when used out of context.
    //bool nc6 = tk.tongue_ == kNorth;

    /* a comparison with a method the class does not have: the method is the error,
       not the member it left without a context — either side, value or pointer. */
    //-EXPECT-ERROR: Class 'Desk' has no method 'get_tongue'.
    //bool nc10 = dk.get_tongue() == kC;
    //-EXPECT-ERROR: Class 'Desk' has no method 'get_tongue'.
    //bool nc11 = kC != dkp^.get_tongue();

    /* ...the same for switch labels, and for an argument of the missing method. */
    //-EXPECT-ERROR: Class 'Desk' has no method 'get_tongue'.
    //switch (dk.get_tongue()) { kC: { println(String + "nc12"); } kCpp: { } }
    //-EXPECT-ERROR: Class 'Desk' has no method 'recite'.
    //int nc13 = dk.recite(kC, 1);
    //-EXPECT-ERROR: Class 'Desk' has no method 'recite'.
    //dkp^.recite(kC);

    /* ...and a switch label of a DIFFERENT enum than its scrutinee field's. */
    //-EXPECT-ERROR: Enum member 'kNorth' needs a namespace qualifier when used out of context.
    //switch (tk.tongue_) { kNorth: { println(String + "nc7"); } }

    alias Direction;
    println(String + "kNorth = " + kNorth);

    //-EXPECT-ERROR: 'kPi' needs a namespace qualifier
    //println(String + "kPi = " + kPi);

    return 0;
}

/*
file-scope negative cases — whole enum decls, so they sit outside main
(one //-block uncommented per run).
*/

/* an auto-incremented member overflows the underlying type. */
//-EXPECT-ERROR: does not fit declared type 'bool'
//enum bool TooMany ( kA, kB, kC );

/* an explicit member value falls below the bool range {0,1}. */
//-EXPECT-ERROR: does not fit declared type 'bool'
//enum bool Neg ( a = -1 );

/* an explicit value overflows the underlying type. */
//-EXPECT-ERROR: does not fit declared type 'int8'
//enum int8 Big ( kFine = 1, kBad = 200 );

/* an explicit float value exceeds the float32 underlying. */
//-EXPECT-ERROR: does not fit declared type 'float'
//enum float FBig ( a = 1e40 );

/* a float enum member with no explicit value — floats cannot auto-increment. */
//-EXPECT-ERROR: Enum member 'kOops' of a float type requires an explicit value
//enum float MathConst ( kPi = 3.14, kE = 2.718, kPhi = 1.618, kOops );

/* the no-value rule sees through a float ALIAS (the check is structural). */
//-EXPECT-ERROR: Enum member 'b' of a float type requires an explicit value
//alias RealN = float;
//enum RealN E ( a = 1.0, b );

/* even the FIRST member of a float enum needs an explicit value. */
//-EXPECT-ERROR: Enum member 'a' of a float type requires an explicit value
//enum float First ( a );

/* two members of one enum collide. */
//-EXPECT-ERROR: Duplicate declaration of 'kX'
//enum Dup ( kX, kX );

/* the duplicate carries a 'first declared here' note pointing at the first kX. */
//-EXPECT-ERROR: first declared here
//enum Dup2 ( kX, kX );

/* the underlying type is not a known type. */
//-EXPECT-ERROR: Unknown type 'Nope'
//enum Nope Bad ( kA );

/* a member initialized to a non-constant (a runtime variable). */
//-EXPECT-ERROR: is not a constant expression
//int32 nonconst_var() {
//    int x = 7;
//    enum E ( kA = x );
//    return 0;
//}

/* a member initialized to a non-constant (a function call). */
//-EXPECT-ERROR: is not a constant expression
//int32 nonconst_call() {
//    enum E ( kA = helper() );
//    return 0;
//}
//int helper() { return 1; }

/*
a member initialized to a string — a constant, but the wrong type for the
int underlying. distinguished from the non-constant cases above.
*/
//-EXPECT-ERROR: has a string initializer, which does not match declared type 'int'
//enum Stringy ( kA = "x" );

/* a const and an enum member that reference each other — a cycle. */
//-EXPECT-ERROR: is not a constant expression
//const int cyc_x = Cyc:ca;
//enum Cyc ( ca = cyc_x );

/* two members of one enum reference each other — a cycle. */
//-EXPECT-ERROR: is not a constant expression
//enum Cyc2 ( a = b, b = a );

/* a qualified type whose head is not a namespace. */
//-EXPECT-ERROR: is not a namespace
//int32 qNs() { Nope:Dir x = Geo:Dir:north; return 0; }

/* a qualified type with a non-existent intermediate namespace segment. */
//-EXPECT-ERROR: is not a namespace member of 'Geo'
//int32 qMember() { Geo:Missing:Dir x = Geo:Dir:north; return 0; }

/* a qualified type whose leaf names a value, not a type. */
//-EXPECT-ERROR: is not a type in 'Geo'
//int32 qType() { Geo:ax x = Geo:Dir:north; return 0; }

/* a namespaced enum member referenced bare needs a qualifier. */
//-EXPECT-ERROR: Enum member 'north' needs a namespace qualifier when used out of context.
//int32 qBare() { int z = north; return 0; }
