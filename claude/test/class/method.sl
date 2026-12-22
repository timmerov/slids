/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test class methods.

functions declared in a class body are methods.
the object fields are accessible within method scope.

methods have the same features and restrictions as bare functions.

methods may be deleted.
for a base class this applies to the synthesized methods: copy, move, swap.
a deleted method exists - it can be found,
but cannot be used - called or be the target of a function pointer.

    Base() {
        /* not copy-able. */
        op=(Base^ rhs) = delete;

        /* not move-able. */
        op<--(mutable Base^ rhs) = delete;

        /* not swap-able. */
        op<-->(mutable Base^ rhs) = delete;
    }

using a deleted method is a compile error when the operation is used.

    Base a;
    Base b;
    a = b;     // variables of type 'Base' are not copyable.
    a <-- b;   // variables of type 'Base' are not movable.
    a <--> b;  // variables of type 'Base' are not swappable.

a class is uncopyable if it has a field that is uncopyable.
such a class is copyable if it defines a copy operator.
same for movable and swappable.

    Class(
        Base b
    ) { }
    Class c;
    Class d;
    c = d;  // variables of type 'Class' are not copyable...
            // because field 'b' of type 'Base'...
            // is not copyable...
    Copyable(
        Base e
    ) {
        op=(Copyable^ rhs) { }
    }
    Copyable f;
    Copyable g;
    f = g;
*/

/*
claude says:

a method is a self-bound member FUNCTION. The grammar parses it like any function
and injects an implicit receiver param `_$recv` (Class^) as params[0]; `self` is a
separate address-aliased local whose STORAGE is `_$recv`'s target, so bare field
references resolve to `self` / `_$recv^.field` (buildSelfField), and the method
shares the ctor/dtor resolve/classify path (the forEachHoistedClass walker, filtered
on kFunctionDef). The method lifts to a top-level `<Class>__method(_$recv, ...)`. A
call `obj.method(args)` parses to kMethodCallStmt (receiver = children[0]); desugar
lowers it to a normal call of the lifted symbol with `^receiver` prepended as
`_$recv`. Methods work in file-scope, hoisted, and local classes alike.

bare field READS, plain `=` WRITES, AND compound writes (`x_ += 1`, `x_++`) all
rewrite to a `self` / `_$recv^.field` lvalue, uniformly in ctor/dtor/method (fields
are initialized by construction before any body runs, so a field is just an lvalue
everywhere). Reads and writes share buildSelfField.

both call forms LANDED: the STATEMENT form (`obj.method(args);`) and the EXPRESSION
form (a value-returning method used as a value, `x = obj.m()`). The receiver may be
a named local, a deref'd pointer (`p^.m()`), an array element (`a[i].m()`), a
class-typed field (`o.in_.m()`), a construction temp (`Class(2).m()`), or another
method's BY-VALUE class RESULT (`a.step().get()`) — a class-valued call result is
materialized into a `_$cret` temp (desugar's liftSretCallExprs, gated on
returnTypeHasClassValue) so the next call has an ADDRESSABLE receiver and the temp
is destroyed at the semicolon; a TRIVIAL class (no hooks) is lifted too, since the
receiver address is needed even when there is nothing to destroy.

SIBLING VISIBILITY: a method / ctor / dtor body calls sibling methods BARE — no
`self.`, no qualifier — exactly as it reads fields bare. Author `m()` IS author
`self.m()` (= compiler `_$recv^.m()`); a bare field `f_` IS author `self.f_` (=
compiler `_$recv^.f_`). Both route through the receiver, so a bare sibling call
has the SAME reach as a bare field access — it works wherever a bare field works,
including inside a NESTED function in the method. `self.m()` stays valid and is
REQUIRED only when a local legally SHADOWS the method (then a bare `m()` binds the
local, not the method — exactly as a bare field is shadowed by a same-named local).
*/

import slids.string;
alias slids;

Method(int x_) {
    _() {
        x_ = x_ + 1;
        println(String + "Method:ctor: " + x_);
    }
    ~() {
        x_ = x_ + 1;
        println(String + "Method:dtor: " + x_);
    }

    void print() {
        x_ = x_ + 1;
        println(String + "Method:print: " + x_);
    }

    int get() {
        x_ = x_ + 1;
        return x_;
    }

    void const constfn() {
        println(String + "Method:constfn: " + x_);
    }

    (const int)^ const op[](intptr idx) {
        println(String + "Method:const_op[]: " + x_);
        return ^x_;
    }
}

/* a method with PARAMETERS, on a multi-field class; the args ride alongside the
   implicit self. */
Pt(int x_, int y_) {
    void shift(int dx, int dy) {
        x_ = x_ + dx;
        y_ = y_ + dy;
        println(String + "Pt:shift: " + x_ + "," + y_);
    }
}

/* a method on a HOISTED class — including a BARE sibling call (`dbl()`) inside the
   nested class, reaching the same way it reaches the bare field `n_`. */
Host(int h_) {
    Inner(int n_) {
        int  dbl()  { return n_ + n_; }
        void show() { println(String + "Inner:show: " + n_ + " dbl=" + dbl()); }
    }
}

int dbl(int a) { return a + a; }   // a free function, called from a method

/* a method body has the full function feature set: it can call a FREE function,
   take a CLASS-typed param, and define a NESTED function. */
B(int v_) { }
Use(int u_) {
    void scaleUp()    { u_ = dbl(u_); println(String + "Use:scaleUp: " + u_); }
    int  peek()       { return u_; }                       // value method
    void absorb(B^ b) { u_ = u_ + b^.v_; println(String + "Use:absorb: " + u_); }
    void viaNested()  { int sq(int a) { return a * a; }    // nested fn in a method
                        u_ = sq(u_); println(String + "Use:viaNested: " + u_); }
}

/* a method that returns its OWN class BY VALUE, so calls CHAIN (`obj.next().get()`).
   The intermediate result is materialized into a temp whose ADDRESS the next call
   needs; with hooks it dies at the semicolon. */
Chain(int v_) {
    _() { println(String + "Chain:ctor: " + v_); }
    ~() { println(String + "Chain:dtor: " + v_); }
    Chain next() { Chain r(v_ + 1); return r; }
    int   get()  { return v_; }
}

/* a TRIVIAL class (no ctor/dtor) whose method returns the class BY VALUE — chaining
   must still materialize the receiver even with nothing to destroy. `run` chains
   off a BARE sibling (`step().step().get()`) — the rewrite feeds the sret + chain
   machinery exactly like an external receiver does. */
Trin(int v_) {
    Trin step() { Trin r(v_ + 1); return r; }
    int  get()  { return v_; }
    int  run()  { return step().step().get(); }
}

/* SIBLING VISIBILITY — every member body reaches sibling methods BARE. The ctor
   and dtor call siblings; a method calls siblings as a statement, as a value, and
   with arguments; a sibling calls a further sibling; `self.m()` still works as the
   explicit spelling. All bare calls sit next to bare FIELD reads of the same x_. */
Sibs(int x_) {
    _()  { println(String + "Sibs:ctor"); seed(); }            // ctor -> sibling
    ~()  { bump(); println(String + "Sibs:dtor: " + x_); }     // dtor -> sibling
    void seed()     { x_ = 100; }
    void bump()     { x_ = x_ + 1; }
    void add(int d) { x_ = x_ + d; }                    // sibling taking an arg
    int  peek()     { return x_; }                      // value-returning sibling
    void report()   { println(String + "Sibs:report: " + peek()); }   // sibling -> sibling
    void run() {
        println(String + "Sibs:run x_=" + x_);   // bare FIELD read beside the bare calls
        add(5);                           // bare sibling STATEMENT, with an arg
        int v = peek();                   // bare sibling as an EXPRESSION
        println(String + "Sibs:peek=" + v);
        report();                         // bare sibling that itself calls a sibling
        self.add(0);                      // explicit self.method() is still valid
    }
}

/* a bare sibling call (and a bare field read) from inside a NESTED function in a
   method — same reach as the enclosing body, since both go through the receiver. */
Nest(int x_) {
    int dbl()  { return x_ + x_; }
    int run()  { int via() { return dbl() + x_; }   // nested fn: bare sibling + bare field
                 return via(); }
}

/* `self.method()` is REQUIRED when a local SHADOWS the method name: the bare form
   binds the local (here the int m), so the explicit self form reaches the method. */
Shadow(int x_) {
    int m()   { return 7; }
    int run() { int m = 3; return m + self.m(); }   // 3 + 7 -> 10
}

/* bare sibling calls inside CONTROL FLOW (if / while conditions and bodies), plus
   a value-returning sibling whose result is DISCARDED as a bare statement. */
Flow(int x_) {
    void step() { x_ = x_ + 1; }
    int  get()  { return x_; }
    int  tick() { x_ = x_ + 1; return x_; }
    void run() {
        if (get() < 3) { step(); }        // bare sibling in an if cond + body
        while (get() < 5) { step(); }      // bare sibling in a while cond + body
        tick();                            // value-returning sibling, result discarded
        println(String + "Flow:run: " + get());   // 6
    }
}

/* bare SELF-recursion and bare MUTUAL recursion between siblings. */
Rec(int x_) {
    int sum(int n)    { if (n <= 0) { return 0; } return n + sum(n - 1); }   // self
    int isEven(int n) { if (n == 0) { return 1; } return isOdd(n - 1); }     // mutual
    int isOdd(int n)  { if (n == 0) { return 0; } return isEven(n - 1); }
    void run() { println(String + "Rec:run: sum4=" + sum(4) + " even4=" + isEven(4)); }  // 10, 1
}

/* a bare sibling FORWARD-referenced — `foo` calls `bar`, declared later. */
Fwd(int x_) {
    int  foo() { return bar() + 1; }   // bar declared AFTER foo
    int  bar() { return x_; }
    void run() { println(String + "Fwd:run: " + foo()); }   // x_=41 -> 42
}

/* a bare sibling call passing a bare FIELD as an arg, MULTIPLE args, and a non-int
   (bool) arg. */
Args(int x_) {
    int  add2(int a, int b)          { return a + b; }
    int  pick(bool hi, int a, int b) { if (hi) { return a; } return b; }
    void run() { println(String + "Args:run: " + add2(x_, 5) + " " + pick(true, x_, 0)); }  // 14, 9
}

/* a method FORWARD DECLARATION followed by its definition — parity with a bare
   function. The decl and def are SEPARATE entries matched by signature, so the decl
   is not an orphan and the decl+def pair is not an ambiguous overload. A distinct-
   signature overload coexists with the forward-declared one. */
FwdDecl(int x_) {
    int twice(int n);                       // forward declaration
    int twice(int n)        { return n * 2; }   // its definition
    int twice(int n, int k) { return n * k; }   // a distinct overload
    void run() { println(String + "FwdDecl:run: " + twice(x_) + " " + twice(x_, 3)); }  // 10 15
}

Forward(int x_) {
    void print();
    void print() {
        println(String + "Forward:print: " + x_);
    }
}

ArrayFieldAccessBug(int a_[2]) {
    void set(int a) {
        a_[0] = a;
        a_[1] = 0;
    }
}

/* the UNRELATED-QUALIFIER wall (the silently-dropped-qualifier bug): a
   method of a class OUTSIDE the self chain has no receiver, so `QOut:fm()`
   from elsewhere is rejected — never rebound to the current class's
   same-named method. STATICS through the same spelling stay legal (they
   defer to the normal qualified-name lookup). */
QOut(int q_ = 0) {
    void fm() { }
    int gv() { return q_; }
    const int kQ = 30;
}
QIn(int i_ = 0) {
    int viaConst() { return QOut:kQ + i_; }
}

/* PARAM ENFORCEMENT in methods (2026-07-26): the RECEIVER of a plain method
   is exempt — a field write stays legal — but an ordinary pointer param
   needs `mutable` exactly like a free function's (the negative below is the
   non-mutable twin). */
QPar(int q_ = 0) {
    void intoField(int v) { q_ = v; }               // receiver write — exempt
    void intoPtr(mutable int^ out) { out^ = q_; }   // param write — opted out
}

/* CONST METHODS (2026-07-26): `Ret const name(args)` munges the receiver
   `(const QCm)^` (deep, like any const param), so the body faces the write
   wall and the flow rule through self. TRANSITIVE through self only: a
   const method calls const siblings bare and rejects non-const ones (the
   negatives below). Const is NEVER REQUIRED: a non-const method call on a
   const-typed receiver stays legal — the author opts in. */
QCm(int q_ = 2) {
    int  const gv() { return q_; }                  // field READ through const self
    int  const dbl() { return gv() * 2; }           // const -> const sibling, bare
    (const int)^ const op[](int i) { return ^q_; }  // a const OPERATOR
    int  const via(int i) { return self[i] + 100; } // const op[] on self
    int  rd() { return q_; }                        // plain reader, coexists
    void setq(int v) { q_ = v; }                    // plain writer, coexists
}

/* DEFAULTS ACROSS SPELLINGS (2026-12-01): a method's first spelling owns its
   defaults, exactly as a free function's. The out-of-line definition may OMIT a
   default (the declaration's stays in force) or RESTATE the same folded value;
   adding or changing one is an error (the negatives below). */
QDef(int q_ = 0) {
    int omit(int a = 3);
    int same(int a = 4);
}
int QDef:omit(int a) { return a + q_; }
int QDef:same(int a = 4) { return a * 10 + q_; }

/* DELETED copy / move / swap: the class can be built, called and returned (a fresh
   object is built in place), but never transferred. */
Fixed(int f_ = 0) {
    op=(Fixed^ rhs) = delete;
    op<--(mutable Fixed^ rhs) = delete;
    op<-->(mutable Fixed^ rhs) = delete;
    int get() { return f_; }
}
Fixed makeFixed(int v) { Fixed f(v); return f; }

/* a class holding one cannot be transferred either... */
FixedHolder(Fixed h_) { }

/* ...unless it writes the operator itself: this one copies, but cannot move or swap. */
FixedCopy(Fixed fc_, int n_ = 0) {
    op=(FixedCopy^ rhs) { n_ = rhs^.n_ + 1; }
}

/* the three are independent: no copy, but the default move and swap stand. */
MoveOnly(int m_ = 0) {
    op=(MoveOnly^ rhs) = delete;
}

/* a deleted copy leaves a converting op= and the operators alone. The chain builds its
   result in place, so it needs neither copy nor move. */
FixedSum(int s_ = 0) {
    op=(FixedSum^ rhs) = delete;
    op<--(mutable FixedSum^ rhs) = delete;
    op=(int v) { s_ = v; }
    op+(FixedSum^ a, FixedSum^ b) { s_ = a^.s_ + b^.s_; }
}

/* per flavor: Slot<int> copies, Slot<Fixed> does not (and that is no error by itself). */
Slot<T>(T t_) { int one() { return 1; } }

void deletedMethods() {
    Fixed made = makeFixed(3);
    Fixed built = Fixed(4);
    Fixed^ heap = new Fixed(5);
    println(String + "Fixed: " + made.get() + " " + built.get() + " " + heap^.get());
    delete heap;
    pair = (1, Fixed(6));
    FixedHolder h(Fixed(7));
    println(String + "Fixed held: " + pair[1].get() + " " + h.h_.get());

    FixedCopy ca(Fixed(8), 10);
    FixedCopy cb;
    cb = ca;
    println(String + "FixedCopy: " + cb.n_);        // 11 (its own op= ran)

    MoveOnly ma(20);
    MoveOnly mb(21);
    ma <--> mb;
    MoveOnly mc <-- ma;
    println(String + "MoveOnly: " + mb.m_ + " " + mc.m_);   // 20 21

    FixedSum sa(30);
    FixedSum sb;
    sb = 31;
    FixedSum sc = sa + sb;
    println(String + "FixedSum: " + sc.s_);         // 61

    Slot<int> ia(40);
    Slot<int> ib;
    ib = ia;
    Slot<Fixed> sf;
    println(String + "Slot: " + ib.t_ + " " + sf.one());    // 40 1
}

/* RETURNING A POINTER PARAMETER from a method: as for a function, its implied const does
   not stop it being handed back. a const method may do it too: the promise about self
   says nothing about a param. */
Picker(int hits_ = 0) {
    int^ pick(bool b, int^ t, int^ f) {
        ++hits_;
        if (b) { return t; }
        return f;
    }
    int^ const same(int^ p) { return p; }
    int[] next(int[] prev) { return prev + 1; }
    virtual int^ choose(int^ a, int^ b) { return a; }
    virtual ~() { }
    _() { }
}
Picker : LastPicker() {
    virtual int^ choose(int^ a, int^ b) { return b; }
    int^ late(int^ p);
}
int^ LastPicker:late(int^ p) { return p; }

void returnedParams() {
    int x = 1;
    int y = 2;
    int a[2] = (3, 4);
    LastPicker k;
    int^ p = k.pick(false, ^x, ^y);
    p^ = 20;
    p = k.same(^x);
    p^ = 10;
    println(String + "Picker: " + x + " " + y + " " + k.hits_);    // 10 20 1
    int[] it = k.next(a);
    it^ = 40;
    Picker^ base = ^k;
    p = base^.choose(^x, ^y);
    p^ = 21;
    p = k.late(^x);
    p^ = 11;
    println(String + "Picker: " + x + " " + y + " " + a[1]);       // 11 21 40
}

int32 main() {

    Method method1(76);
    method1.print();
    // a value-returning method used as an EXPRESSION (not just a discarded statement).
    int x = method1.get();
    println(String + "x = " + x);

    // a method with parameters, called as a statement.
    Pt p(1, 2);
    p.shift(10, 20);

    // a method on a hoisted class.
    Host:Inner inner(7);
    inner.show();

    // a method on a LOCAL class — with a BARE sibling call (`trip()`) inside it.
    {
        Loc(int v_) {
            int  trip() { return v_ + v_ + v_; }
            void emit() { println(String + "Loc:emit: " + v_ + " trip=" + trip()); }
        }
        Loc l(3);
        l.emit();
    }

    // a method calling a free function.
    Use use(5);
    use.scaleUp();           // u_ = 10
    // a value-returning method called as a statement (return discarded).
    use.peek();
    // a method with a class-typed param (by reference).
    B b(3);
    use.absorb(^b);          // u_ = 13
    // a nested function inside a method body.
    use.viaNested();         // u_ = 169

    // method calls through a deref'd pointer and an array-element receiver.
    Use^ up = ^use;
    up^.scaleUp();           // u_ = 338
    Use arr[2](1, 2);
    arr[1].scaleUp();        // arr[1].u_ = 4

    // CHAINED method call in a DECL initializer: each link returns a class BY VALUE,
    // so the next call's receiver is a temporary materialized into a `_$cret` slot.
    // ctors run inner-to-outer (1 then 2). The chain TEMPS are statement-scoped (the
    // scalar-valued rhs is wrapped in a seq): they die at the end of the DECL
    // statement, 2 then 1 in reverse order, while the named local c(0) dies at
    // scope end.
    {
        Chain c(0);
        int chain = c.next().next().get();   // 2
        println(String + "chain = " + chain);
        println(String + "-- end chain (dtor 2,1 ran at stmt; dtor 0 next, at scope end) --");
    }

    // CHAINED method call as a STATEMENT (the result discarded): the intermediate
    // receiver temp is STATEMENT-scoped, so it dies at the SEMICOLON (before the
    // named `d` dies at scope end).
    {
        Chain d(5);
        d.next().get();   // 6 discarded; the next() temp dies at the ';'
        println(String + "-- mid chain-stmt (dtor 6 ran; dtor 5 at scope end) --");
    }

    // chaining on a TRIVIAL class (no hooks): the receiver is still materialized, so
    // a deeper chain just yields the final value.
    Trin t(10);
    println(String + "trin = " + t.step().step().get());   // 12
    println(String + "trin-bare = " + t.run());            // bare step().step().get() -> 12

    // SIBLING VISIBILITY: bare sibling-method calls (no self, no qualifier). The
    // ctor's seed() sets x_=100; run() does add(5)->105, peek()->105, report()->105;
    // the dtor's bump() makes x_=106 at scope end.
    Sibs sib(0);
    sib.run();

    // a bare sibling call inside a nested function: dbl()=10 plus the field x_=5.
    Nest nst(5);
    println(String + "Nest:run = " + nst.run());            // 15

    // self.method() reaching a method past a shadowing local.
    Shadow shd(0);
    println(String + "Shadow:run = " + shd.run());          // 10

    // bare siblings inside control flow + a discarded value-call.
    Flow flw(0);
    flw.run();                                       // Flow:run: 6

    // bare self-recursion and mutual recursion.
    Rec rec(0);
    rec.run();                                       // Rec:run: sum4=10 even4=1

    // a forward-referenced bare sibling.
    Fwd fwd(41);
    fwd.run();                                        // Fwd:run: 42

    // bare field arg, multiple args, and a bool arg to bare siblings.
    Args arg(9);
    arg.run();                                        // Args:run: 14 9

    FwdDecl fd(5);
    fd.run();                                         // FwdDecl:run: 10 15

    Forward forward;
    forward.print();

    ArrayFieldAccessBug afab;
    afab.set(65);
    println(String + "afab = " + afab.a_[0] + " " + afab.a_[1]);   // 65 0

    // an unrelated class qualifier still reaches STATICS (the wall below is
    // method calls only): QOut:kQ read from another class's method body.
    QIn qi(4);
    println(String + "QIn:viaConst = " + qi.viaConst());     // 34

    // param enforcement in methods: a plain method's receiver writes freely,
    // the mutable param writes into the caller's local.
    QPar qp;
    qp.intoField(9);
    int sink = 0;
    qp.intoPtr(^sink);
    println(String + "QPar = " + qp.q_ + " " + sink);        // 9 9

    // const methods: field reads, const->const sibling chaining, a const
    // operator called from outside and on self.
    QCm qc(21);
    println(String + "QCm = " + qc.gv() + " " + qc.dbl() + " " + qc[0] + " " + qc.via(0));   // 21 42 21 121
    qc.setq(5);                                       // the plain writer still writes
    println(String + "QCm-set = " + qc.gv());                // 5
    // const NEVER REQUIRED: a const-typed receiver may call a PLAIN method —
    // marking readers const is the author's option, not a gate.
    const QCm qk(7);
    println(String + "QCm-const = " + qk.dbl() + " " + qk.rd());   // 14 7

    // defaults across spellings: the in-body declaration's default fills.
    QDef qd(1);
    println(String + "QDef = " + qd.omit() + " " + qd.same());     // 4 41

    deletedMethods();
    returnedParams();

    return 0;
}

/* compiler errors. */

/* a TRAILING COMMA in a METHOD's parameter list. A method's list is a function's —
   one shared parser, so it reports the same noun; the class field tuple beside it
   says "field" instead. */
//-EXPECT-ERROR: Expected a parameter after ','.
//TcM(int v_) {
//    int get(int a, ) { return v_ + a; }
//}

/* a method of an UNRELATED class cannot be called through its class name —
   and the qualifier is NEVER dropped: the caller has its own `fm`, which
   must not silently receive the call (the silent-wrong-target shape). */
//-EXPECT-ERROR: without an instance
//QBad(int b_ = 0) {
//    void fn() { QOut:fm(); }
//    void fm() { }
//}

/* ...the EXPRESSION form: the target is stamped, then rejected — never
   rebound against the current class. */
//-EXPECT-ERROR: without an instance
//QBad2(int b_ = 0) {
//    int fn() { return QOut:gv(); }
//}

/* ...and at FILE SCOPE, where there is no receiver at all (was the
   incomprehensible "Unresolved identifier '_$recv'"). */
//-EXPECT-ERROR: without an instance
//int32 neg_qual_file() {
//    QOut:fm();
//    return 0;
//}

/* an instance-qualified UNRELATED FLAVOR hits the same wall: inside a class
   derived from QVB<int>, `QVB<int8>` is a different class entirely (the
   real base bypass spells `QVB<int>:tagv()`). */
//-EXPECT-ERROR: without an instance
//QVB<T>(T t_ = 0) {
//    virtual T tagv() { return t_; }
//}
//QVB<int> : QDV(int e_ = 5) {
//    virtual int tagv() { return 100; }
//    int probe() { return QVB<int8>:tagv(); }
//}

/* a METHOD may not write through its NON-mutable pointer param — the munge
   is enforced in method bodies exactly as in free functions (only the
   receiver is exempt, until const methods land). */
//-EXPECT-ERROR: Cannot write to a const value
//QBadW(int q_ = 0) {
//    void w(int^ out) { out^ = q_; }
//}

/* a method that the class does not declare. */
//-EXPECT-ERROR: has no method 'nope'
//int32 neg_no_method() {
//    Method m;
//    m.nope();
//    return 0;
//}

/* the wrong number of arguments to a method. */
//-EXPECT-ERROR: expects 2 arguments, got 1
//int32 neg_arity() {
//    Pt q(0, 0);
//    q.shift(1);
//    return 0;
//}

/* a method call on a non-class value. */
//-EXPECT-ERROR: requires a class object
//int32 neg_non_class() {
//    int x = 5;
//    x.foo();
//    return 0;
//}

/* a bare sibling call whose name is SHADOWED by a local binds the local, not the
   method — and a local is not callable. (Reach the method with `self.m()`.) This
   mirrors a bare field shadowed by a same-named local. */
//-EXPECT-ERROR: 'm' is a variable, not a function
//ShadowBad(int x_) {
//    int m()   { return 7; }
//    int run() { int m = 3; return m(); }
//}

/* a PARAM shadows a sibling method name (a param is a body local) — same as the
   local-shadow case: the bare call binds the param, which is not callable. */
//-EXPECT-ERROR: 'm' is a variable, not a function
//ParamShadowBad(int x_) {
//    int m()        { return 7; }
//    int run(int m) { return m(); }
//}

/* a method DECLARED but never DEFINED is an orphan — parity with a bare function.
   (A same-signature definition would satisfy it; here there is none.) */
//-EXPECT-ERROR: declared but never defined
//Orphan(int x_) {
//    int ghost(int n);
//}

/* a paren-less method reference is not a value. As a STATEMENT `m.get;` is rejected
   (an lvalue with no '='). */
//-EXPECT-ERROR: Expected '='
//int32 neg_method_stmt() {
//    Method m(0);
//    m.get;
//    return 0;
//}

/* ...and in VALUE position `int v = m.get;` the call is missing its parameter list —
   it is NOT an implicit call. */
//-EXPECT-ERROR: Function call is missing parameter list
//int32 neg_method_value() {
//    Method m(0);
//    int v = m.get;
//    return v;
//}

/* a const method's receiver is `(const QCm)^`: a field write hits the wall. */
//-EXPECT-ERROR: Cannot write to a const value
//QCmW(int q_ = 0) {
//    void const w() { q_ = 5; }
//}

/* transitivity through self: a const method cannot call a non-const sibling
   (the sibling's receiver would be a mutable window onto const self). */
//-EXPECT-ERROR: cannot call the non-const method
//QCmT(int q_ = 0) {
//    void poke() { q_ = 1; }
//    void const t() { poke(); }
//}

/* the flow rule through const self: `^q_` is `(const int)^` — returning it
   as a mutable pointer would launder the const away. */
//-EXPECT-ERROR: Cannot drop 'const'
//QCmF(int q_ = 0) {
//    int^ const leak() { return ^q_; }
//}

/* hooks cannot be const: construction writes the fields... */
//-EXPECT-ERROR: A constructor cannot be 'const'
//QCmC(int q_ = 0) {
//    const _() { }
//}

/* ...and destruction tears the object down (a const object still dies —
   the lifecycle canon). */
//-EXPECT-ERROR: A destructor cannot be 'const'
//QCmD(int q_ = 0) {
//    const ~() { }
//}

/* const marks a promise about self — a free function has none to make. */
//-EXPECT-ERROR: Only a method may be 'const'
//int const neg_const_free(int v) { return v; }

/* a method's out-of-line definition may not ADD a default its declaration
   does not have... */
//-EXPECT-ERROR: Parameter 'a' adds a default its first declaration does not have.
//QDefAdd(int q_ = 0) {
//    int m(int a);
//}
//int QDefAdd:m(int a = 1) { return a; }

/* ...nor CHANGE one. */
//-EXPECT-ERROR: Default for parameter 'a' differs from its first declaration.
//QDefChg(int q_ = 0) {
//    int m(int a = 1);
//}
//int QDefChg:m(int a = 2) { return a; }

/* DELETED copy, move and swap: each is an error where it is used. */
//-EXPECT-ERROR: Variables of type 'Fixed' are not copyable.
//void negDeleted() {
//    Fixed a;
//    Fixed b;
//    a = b;
//    a.get();
//}

//-EXPECT-ERROR: Variables of type 'Fixed' are not movable.
//void negDeleted() {
//    Fixed a;
//    Fixed b;
//    a <-- b;
//    a.get();
//}

//-EXPECT-ERROR: Variables of type 'Fixed' are not swappable.
//void negDeleted() {
//    Fixed a;
//    Fixed b;
//    a <--> b;
//}

/* a declaration from a live object is a copy... */
//-EXPECT-ERROR: Variables of type 'Fixed' are not copyable.
//void negDeleted() {
//    Fixed a;
//    Fixed b = a;
//    b.get();
//}

/* ...and so is storing a fresh object into a live one. */
//-EXPECT-ERROR: Variables of type 'Fixed' are not copyable.
//void negDeleted() {
//    Fixed a;
//    a = makeFixed(1);
//    a.get();
//}

/* two candidate locals: neither is built in the return slot, so one must move. */
//-EXPECT-ERROR: Variables of type 'Fixed' are not movable.
//Fixed negDeleted(bool which) {
//    Fixed a(1);
//    Fixed b(2);
//    if (which) { return a; }
//    return b;
//}

/* a field that cannot be transferred: the error names it. */
//-EXPECT-ERROR: because field 'h_' of type 'Fixed' is not copyable
//void negDeleted() {
//    FixedHolder a;
//    FixedHolder b;
//    a = b;
//    a.h_.get();
//}

/* through two levels. */
//-EXPECT-ERROR: because field 'h_' of type 'Fixed' is not swappable
//FixedDeep(FixedHolder d_) { }
//void negDeleted() {
//    FixedDeep a;
//    FixedDeep b;
//    a <--> b;
//}

/* FixedCopy wrote only its copy. */
//-EXPECT-ERROR: Variables of type 'FixedCopy' are not movable.
//void negDeleted() {
//    FixedCopy a;
//    FixedCopy b;
//    a <-- b;
//    println(String + a.n_);
//}

/* aggregates: an array (the per-element loop), a tuple, a tuple slot. */
//-EXPECT-ERROR: Variables of type 'Fixed' are not copyable.
//void negDeleted() {
//    Fixed a[20];
//    Fixed b[20];
//    a = b;
//    a[0].get();
//}

//-EXPECT-ERROR: Variables of type 'Fixed' are not swappable.
//void negDeleted() {
//    (int, Fixed) a;
//    (int, Fixed) b;
//    a <--> b;
//}

//-EXPECT-ERROR: Variables of type 'Fixed' are not copyable.
//void negDeleted() {
//    Fixed a;
//    t = (1, a);
//    t[1].get();
//}

/* a chain into a LIVE target is built aside, then moved in. */
//-EXPECT-ERROR: Variables of type 'FixedSum' are not movable.
//void negDeleted() {
//    FixedSum a(1);
//    FixedSum b(2);
//    FixedSum c;
//    c = a + b;
//    println(String + c.s_);
//}

/* a flavor whose T cannot be copied. */
//-EXPECT-ERROR: Variables of type 'Slot<Fixed>' are not copyable.
//void negDeleted() {
//    Slot<Fixed> a;
//    Slot<Fixed> b;
//    a = b;
//    a.one();
//}

/* there has to be something to delete. */
//-EXPECT-ERROR: Cannot delete 'nothing': class 'DelNone' inherits no method with this signature.
//DelNone(int d_ = 0) { void nothing() = delete; }

//-EXPECT-ERROR: Cannot delete 'op=': class 'DelConv' inherits no method with this signature.
//DelConv(int d_ = 0) { op=(int v) = delete; }

/* a deleted method cannot also be defined, or deleted again. */
//-EXPECT-ERROR: 'op=' is both declared and deleted in class 'DelBoth'.
//DelBoth(int d_ = 0) {
//    op=(DelBoth^ rhs) { d_ = rhs^.d_; }
//    op=(DelBoth^ rhs) = delete;
//}

//-EXPECT-ERROR: 'op=' is deleted twice in class 'DelTwice'.
//DelTwice(int d_ = 0) {
//    op=(DelTwice^ rhs) = delete;
//    op=(DelTwice^ rhs) = delete;
//}

/* a free function is not a method. */
//-EXPECT-ERROR: Only a method can be deleted.
//void delFree() = delete;

/* a method may return a pointer param, but still not write through it. */
//-EXPECT-ERROR: Cannot write to a const value
//PickWrite(int n_ = 0) {
//    int^ f(int^ t) {
//        t^ = 5;
//        return t;
//    }
//}

/* a const the author wrote is kept. */
//-EXPECT-ERROR: Cannot drop 'const'
//PickConst(int n_ = 0) { int^ f((const int)^ t) { return t; } }

/* a const method still cannot hand out its own field: self is not a param. */
//-EXPECT-ERROR: Cannot drop 'const'
//PickSelf(int n_ = 0) { int^ const f() { return ^n_; } }
