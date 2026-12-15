/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test namespaces.

namespaces may be opened in any scope.
they may be re-opened in any scope.
even different scopes.
things defined in a namespace inherit the lifetime of the scope.

there is a default global namespace named :.

bare names may be used without qualifiers within the scope.
qualifiers are required to access things outside of the current scope.

namespaces may not be instantiated.
*/

/* open in global scope. */
import slids.string;
alias slids;

Space {
    const int kOne = 1;
    int foo() {
        return kOne;
    }

    /* nested space. */
    Nested {
        const int kFour = 4;
    }
}

/* reopen space */
Space {
    int bar() {
        return 100 + foo();
    }
}

/* inline syntax */
const int Space:kSix = 6;

int scoped() {
    /* reopen in local scope. */
    Space {
        const int kTwo = 2;
    }
    return Space:kTwo;
}

int not_qualified() {
    /* inline reopen nested space. */
    const int Space:Nested:kSeven = 7;

    /* qualifier not needed. */
    alias Space;
    int m = kSix;

    /*
    qualifier not needed.
    note: this also works:
        alias Nested;
    because the Space qualifier has been aliased to current scope.
    */
    alias Space:Nested;
    int n = kSeven;

    return m + n;
}

/* resolve shadowed definitions. */
const int kBest = 100;
Local {
    const int kBest = 200;

    int local_best() {
        return kBest;
    }

    int global_best() {
        return ::kBest;
    }
}

Global {
    const int kEight = 8;
}
alias Global;

/* --- a class is a first-class namespace member. forward references span file
   scope and namespace scope (their names register together, so either may name
   the other before it is defined). --- */

/* a file-scope class whose by-value field is a NAMESPACE class defined below. */
Crate(Space:Gadget g_) {
    int total() {
        return g_.tick() + 1000;
    }
}

Space {
    /* a namespace class (Space:Gadget) whose by-value field is a FILE-scope class
       defined below — the reverse forward reference. */
    Gadget(Cog c_) {
        int tick() {
            return c_.teeth() * 10;
        }
    }
}

/* the file-scope class the namespace class above refers to. */
Cog(int teeth_) {
    int teeth() {
        return teeth_;
    }
}

/* a namespace class with lifecycle hooks (ctor/dtor), whose method reaches a
   namespace sibling const BARE (kGain) — no qualifier, like a free function in
   the namespace. */
Space {
    const int kGain = 3;
    Meter(int v_) {
        _() { println(String + "Meter:ctor " + v_); }
        ~() { println(String + "Meter:dtor " + v_); }
        int amp() { return v_ * kGain; }
    }
}

/* contained scope so the dtor fires at this return, keeping output ordered. */
int meter_demo() {
    Space:Meter mtr(4);
    return mtr.amp();
}

/* a class in a NESTED namespace — reached A:B:Knob. */
A {
    B {
        Knob(int t_) {
            int turn() { return t_ + 1; }
        }
    }
}

/* an EMPTY namespace class (no fields → no-self ABI), constructed and called. */
Space {
    Tag() {
        int answer() { return 42; }
    }
}

/* a namespace class with lifecycle hooks used as a BY-VALUE field of a file-scope
   class: the container inherits the ctor/dtor need transitively (Wrapper has no
   hooks of its own). */
Space {
    Tracked(int id_) {
        _() { println(String + "Tracked:ctor " + id_); }
        ~() { println(String + "Tracked:dtor " + id_); }
        int id() { return id_; }
    }
}
Wrapper(Space:Tracked t_) {
    int wid() { return t_.id(); }
}
int wrap_demo() {
    Wrapper w(77);
    return w.wid();
}

/* a namespace class reached through the heap, an explicit reference param, and a
   by-value return. */
Space {
    Cell(int v_ = 9) {
        int g() { return v_; }
    }
}
void show_cell(Space:Cell^ c) { println(String + "cell = " + c^.g()); }
Space:Cell make_cell(int n) {
    Space:Cell c(n);
    return c;
}

/* a class defined in a LOCALLY-opened namespace (a reopen inside a function). */
int local_ns_class() {
    Depot {
        Crate(int n_) {
            int size() { return n_; }
        }
    }
    Depot:Crate c(42);
    return c.size();
}

/* a namespace member ALIAS (the uniform vocabulary — alias is a member kind here
   just as in a class body), and a namespace function whose SIGNATURE names a class
   defined LATER (Span) — a regression for the forward-ref fix: member signature
   types resolve after every name exists, so they may name any class regardless of
   order. */
Space {
    alias Count = int;
    const Count kCountBase = 12;
    Count counted() { return kCountBase; }
    int sized(Span^ s) { return s^.len(); }
}
Span(int len_) {
    int len() { return len_; }
}

/* --- a namespace can do everything its enclosing context can. --- */

/* an OVERLOAD SET in a namespace: same name, different parameter lists. a call
   inside the namespace reaches the whole set bare. */
Space {
    int over() { return 1; }
    int over(int a) { return 10 + a; }
    int over(int a, int b) { return 100 + a + b; }
    int over_all() { return over() + over(2) + over(3, 4); }
}

/* overloads DECLARED in the namespace and DEFINED outside it (external form). */
Space {
    int ext(int a);
    int ext(float64 x);
}
int Space:ext(int a) { return a * 2; }
int Space:ext(float64 x) { return (int = x); }

/* an overload set in a namespace opened inside a function. */
int local_ns_over() {
    Shelf {
        int count() { return 5; }
        int count(int n) { return n; }
    }
    return Shelf:count() + Shelf:count(6);
}

/* a namespace GLOBAL whose class is defined in the same namespace. */
Space {
    Dial(int pos_ = 3) {
        int pos() { return pos_; }
    }
    Dial dial;
}

/* a TYPE SET in a namespace, constraining a specialized template inside the
   namespace and, qualified, outside it. */
Space {
    alias Whole = <int|int64>;
    int kind<T=Whole>(T v) { return 1; }
    int kind<T>(T v) { return 2; }
}
int outer_kind<T=Space:Whole>(T v) { return 3; }
int outer_kind<T>(T v) { return 4; }

/* an unqualified call ranks ONE overload set across every scope visible bare:
   an aliased namespace's overloads join file scope's — neither hides the other. */
Merge {
    int pick(int a) { return a; }
}
alias Merge;
int pick(Span^ s) { return s^.len() * 10; }

/* a namespace CLASS TEMPLATE, reached bare through `alias Merge;`, as the type of a
   file-scope class's FIELD. */
Merge {
    Cup<T>(T v_ = 5) {
        T get() { return v_; }
    }
}
Holder(Cup<int> c_) {
    int held() { return c_.get(); }
}

int32 main() {

    int x = Space:bar();
    println(String + "x = " + x);

    int y = Space:kOne;
    println(String + "y = " + y);

    int w = scoped();
    println(String + "w = " + w);

    /* open space in local scope. */
    SubSpace {
        const int kThree = 3;
        int box() {
            return kThree;
        }

        /* nested space with same name */
        Nested {
            const int kFive = 5;
        }
    }
    int z = SubSpace:box();
    println(String + "z = " + z);

    int u = Space:Nested:kFour;
    println(String + "u = " + u);

    int v = SubSpace:Nested:kFive;
    println(String + "v = " + v);

    int mn = not_qualified();
    println(String + "mn = " + mn);

    int j = Local:local_best();
    println(String + "j = " + j);

    int k = Local:global_best();
    println(String + "k = " + k);

    /* qualifier not needed. */
    int h = kEight;
    println(String + "h = " + h);

    /* a class defined in a namespace — constructed and method-called like any
       class (Space:Gadget). */
    Space:Gadget g(7);
    println(String + "g = " + g.tick());

    /* a class whose fields forward-reference across file/namespace scope. */
    Crate cr(5);
    println(String + "cr = " + cr.total());

    /* a namespace class with ctor/dtor; the method reaches kGain bare. The
       ctor/dtor prints bracket the value inside meter_demo. */
    int amp = meter_demo();
    println(String + "amp = " + amp);

    /* a class in a nested namespace. */
    A:B:Knob kb(9);
    println(String + "knob = " + kb.turn());

    /* a namespace member alias used as a qualified type, + a namespace function
       returning it (Count = int). */
    Space:Count cn = 3;
    println(String + "cnt = " + Space:counted() + " cn = " + cn);

    /* a namespace function whose param is a class defined later (forward-ref). */
    Span sp(8);
    println(String + "sized = " + Space:sized(sp));

    /* an empty namespace class. */
    Space:Tag tg;
    println(String + "tag = " + tg.answer());

    /* transitive lifecycle: Wrapper's dtor runs because its field's class has one.
       ctor/dtor prints bracket the value inside wrap_demo. */
    int wr = wrap_demo();
    println(String + "wrap = " + wr);

    /* a namespace class on the heap. */
    Space:Cell^ hp = new Space:Cell(13);
    println(String + "heap = " + hp^.g());
    delete hp;

    /* an array of a namespace class (default field value). */
    Space:Cell arr[2];
    println(String + "arr = " + arr[0].g());

    /* a namespace class as a function return + reference param. */
    Space:Cell mc = make_cell(21);
    show_cell(mc);

    /* a class in a locally-opened namespace. */
    println(String + "lnc = " + local_ns_class());

    /* a namespace overload set, qualified + bare from inside the namespace. */
    println(String + "over = " + Space:over() + " " + Space:over(5) + " "
        + Space:over(1, 2) + " all = " + Space:over_all());

    /* namespace overloads defined by the external form. */
    println(String + "ext = " + Space:ext(4) + " " + Space:ext(3.0));

    /* an overload set in a locally-opened namespace. */
    println(String + "lno = " + local_ns_over());

    /* a namespace global of a namespace class. */
    println(String + "dial = " + Space:dial.pos());

    /* a namespace type set, inside and outside the namespace. */
    println(String + "kind = " + Space:kind(1) + " " + Space:kind(1.5) + " "
        + outer_kind(1) + " " + outer_kind(1.5));

    /* file scope + an aliased namespace: one overload set. */
    println(String + "pick = " + pick(4) + " " + pick(sp));

    /* a file-scope field typed by an aliased namespace's class template. */
    Holder hd;
    println(String + "held = " + hd.held());

    /* compile error: need qualifier */
    //-EXPECT-ERROR: 'foo' needs a namespace qualifier
    //int e1 = foo();
    //-EXPECT-ERROR: 'kOne' needs a namespace qualifier
    //int e2 = kOne;
    //-EXPECT-ERROR: 'kThree' needs a namespace qualifier
    //int e3 = kThree;

    /* compile error: not visible from this scope. */
    //-EXPECT-ERROR: 'kTwo' is not visible from this scope
    //int e4 = Space:kTwo;

    /* compile error: wrong qualifiers */
    //-EXPECT-ERROR: 'SubSpace:Nested' has no member 'kFour'
    //int e5 = SubSpace:Nested:kFour;
    //-EXPECT-ERROR: 'Space:Nested' has no member 'kFive'
    //int e6 = Space:Nested:kFive;

    /* compile error: a namespace function called with too few arguments. */
    //-EXPECT-ERROR: Function 'sized' expects 1 arguments, got 0
    //int e7 = Space:sized();

    /* compile error: cannot instantiate a namespace (even one holding a class). */
    //-EXPECT-ERROR: 'Space' is a namespace, not a type.
    //Space space;

    return 0;
}

/* compile error: ctor/dtor are method-shaped — illegal in a namespace body. */
//-EXPECT-ERROR: A constructor or destructor may only appear in a class body.
//NsHook { ~() { } }

/* compile error: a namespace body holds definitions, never a naked statement —
   a non-definition item is read as a (malformed) function. */
//-EXPECT-ERROR: Expected function name.
//NsNaked { println(String + "naked"); }

/* compile error: a field-bearing duplicate class within a namespace — a re-open
   cannot add fields. */
//-EXPECT-ERROR: Duplicate definition of class 'Dup'; a re-open cannot add fields
//Space { Dup(int a_){} Dup(int b_){} }

/* compile error: a class name colliding with a sibling const in a namespace. */
//-EXPECT-ERROR: Duplicate declaration of 'Clash'.
//Space { const int Clash = 1; Clash(int a_){} }

/* compile error: a namespace class field naming an unknown type. */
//-EXPECT-ERROR: Unknown type 'Nope'.
//Space { BadField(Nope n_){} }

/* compile error: a duplicate namespace member carries a 'first declared here' note
   pointing at the earlier declaration (the runner matches the note's text). */
//-EXPECT-ERROR: first declared here
//Space { const int kDupMember = 1; const int kDupMember = 2; }

/* compile error: two same-signature definitions in a namespace. */
//-EXPECT-ERROR: Duplicate definition of 'twice'.
//Space { int twice(int a) { return a; } int twice(int b) { return b; } }

/* compile error: a namespace overload differing only in return type. */
//-EXPECT-ERROR: does not match earlier declaration's
//Space { int ret(int a); int64 ret(int a) { return 1; } }

/* compile error: a namespace function colliding with a sibling const. */
//-EXPECT-ERROR: Duplicate declaration of 'kOver'.
//Space { const int kOver = 1; int kOver() { return 2; } }

/* compile error: a bare call inside the namespace with too few arguments. */
//-EXPECT-ERROR: Function 'needs_one' expects 1 arguments, got 0
//Space { int needs_one(int a) { return a; } int call_one() { return needs_one(); } }

/* compile error: too few arguments for a function with a default. */
//-EXPECT-ERROR: Function 'one_or_two' expects 1 to 2 arguments, got 0
//Space { int one_or_two(int a, int b = 2) { return a + b; } int call_two() { return one_or_two(); } }

/* compile error: too many arguments to a namespace function. */
//-EXPECT-ERROR: Function 'just_one' expects 1 arguments, got 2
//Space { int just_one(int a) { return a; } int call_many() { return just_one(1, 2); } }

/* compile error: too few arguments, reached bare through `alias Global;`. */
//-EXPECT-ERROR: Function 'aliased_one' expects 1 arguments, got 0
//Global { int aliased_one(int a) { return a; } }
//int call_aliased() { return aliased_one(); }
