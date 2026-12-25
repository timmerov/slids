/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test overload class operators.

Catalog of operators:

Assignment / move / swap
    = — copy assign (synthesized by default if not defined)
    <-- — move (synthesized by default if not defined)
    <--> — swap (synthesized by default if not defined; signature must be SameType^)

Arithmetic
    +, -, *, /, %

Bitwise
    &, |, ^, <<, >>

Logical
    &&, ||, ^^

Compound assignment
    +=, -=, *=, /=, %=, &=, |=, ^=, <<=, >>=, &&=, ||=, ^^=

Comparison
    ==, !=, <, >, <=, >=

Indexing
    [] — read

Dereference
    ^ — read/write through reference to contained object

Unary
    +, -, ~, !

Usage rules:

The principle is: no naked operators. Every operator
must be attached to a class. For most operators, the
product is self.

Conventions for this section:
    Class is a defined slids class.
    Type is a Class or a built-in type.
    int is a placeholder for integer types.
    temp is a temporary variable used to evaluate
        an expression.

Assignment-like operations — declaration, assignment,
copy, and compound assignment — lower as follows:

    Class lhs = Type rhs
        -> lhs.op=(rhs)

Move requires rhs to be an lvalue:

    Class lhs <-- Type rhs
        -> lhs.op<--(rhs)

Moving from a pointer Type1 also sets the rhs to nullptr:

    Class lhs <-- Type^ rhs
        -> lhs.op<--(rhs); rhs = nullptr

Swap requires lhs and rhs to be the same Type1 and both
lvalues:

    Class lhs <--> SameClass rhs
        -> lhs.op<-->(rhs)

it is assumed that creating temporary objects is expensive.
while evaluating expressions we want to minimize the number
of temporary objects that are created.
fuse binary operations whenever possible.
elide expression results into fresh variables when possible.
otherwise use move semantics to transfer a temporary to an
un-elidable variable.

Binary operations on temps are fused in place when
possible — covers everything compoundable (arithmetic,
bitwise, logical):

    Class temp + Type rhs
        -> temp.op+=(rhs)

Otherwise binary operations produce a fresh temp:

    Class temp = Class lhs + Type rhs
        -> temp.op+(lhs, rhs)

Some operators return a value instead of mutating self.
The returned type must be a built-in type;
otherwise the operator would fall under the binary-op
rules:

    int x = (Class lhs == Type rhs)
        -> x = lhs.op==(rhs)

Unary on a slid operand has two forms — fresh-temp or
self-only. Arity 0 mirrors comparison: self only, no rhs,
returned type must be a built-in. Arity 1 produces self
from the operand:

    Class temp = - Type operand
        -> temp.op-(operand)         (arity 1, returns self)

    if (- Class operand) { }
        -> operand.op-()             (arity 0, returns built-in)

Of the unary operators, + and - also accept a binary form
(covered above); ~ and ! do not.

Indexing returns a reference. Both read and write desugar
through deref:

    Class lhs = Container rhs[Type index]
        -> lhs = rhs.op[](index)^

    Container lhs[Type index] = Class rhs
        -> lhs.op[](index)^ = rhs

Dereference returns a reference. Both read and write
desugar through deref:

    Class lhs = Iterator rhs^
        -> lhs = rhs.op^()^

    Iterator lhs^ = Class rhs
        -> lhs.op^()^ = rhs

matching an overloaded operator follows the same rules as matching
an overloaded function and an overloaded method.

operators signatures are restricted.
most operators have no return type.
exceptions are noted.
the parameters for most operators are flexible - but
must be primitive or pointer to const.
opeartor parameters may not have default values.
a move pointer parameter must be explicit mutable.
the swap parameter must be explicit mutable.
the parameters to all other operators may not be mutable.

in all cases, self is involved.
either as the product or as an operand.
binary operations are an optimization so we don't have
to create a temp.
without binary operators, we would have to do this:
with binary operators, it maps directly.

    a = b + c;
    temp = b; temp += c; a <-- temp;

accepted signature templates and simple usage:

    /* pseudo-code */
    Number x = integer | float
    Primitive b = integer | float | pointer
    ConstType a,b = integer | float | pointer to const
    Type = any type
    Class c = the enclosing class type

    Class() {
        /* assignment */
        op=(ConstType a);                   obj = a;
        op<--(Number x);                    obj <-- x;
        op<--(mutable Type^ a);             obj <-- a;
        op<-->(mutable Class^ c);           obj1 <--> obj2;

        /* binary operation */
        op+(Class^ a, ConstType b);         obj = a + b;
        op-(Class^ a, ConstType b);         obj = a - b;
        op*(Class^ a, ConstType b);         obj = a * b;
        op/(Class^ a, ConstType b);         obj = a / b;
        op%(Class^ a, ConstType b);         obj = a % b;
        op&(Class^ a, ConstType b);         obj = a & b;
        op|(Class^ a, ConstType b);         obj = a | b;
        op^(Class^ a, ConstType b);         obj = a ^ b;
        op<<(Class^ a, ConstType b);        obj = a << b;
        op>>(Class^ a, ConstType b);        obj = a >> b;
        op&&(Class^ a, ConstType b);        obj = a && b;
        op||(Class^ a, ConstType b);        obj = a || b;
        op^^(Class^ a, ConstType b);        obj = a ^^ b;

        /* augment assignment */
        op+=(ConstType a);                  obj += a;
        op-=(ConstType a);                  obj -= a;
        op*=(ConstType a);                  obj *= a;
        op/=(ConstType a);                  obj /= a;
        op%=(ConstType a);                  obj %= a;
        op&=(ConstType a);                  obj &= a;
        op|=(ConstType a);                  obj |= a;
        op^=(ConstType a);                  obj ^= a;
        op<<=(ConstType a);                 obj <<= a;
        op>>=(ConstType a);                 obj >>= a;
        op&&=(ConstType a);                 obj &&= a;
        op||=(ConstType a);                 obj ||= a;
        op^^=(ConstType a);                 obj ^^= a;

        /* comparison */
        Primitive op==(ConstType a);        b = (obj == a);
        Primitive op!=(ConstType a);        b = (obj != a);
        Primitive op<(ConstType a);         b = (obj < a);
        Primitive op>(ConstType a);         b = (obj > a);
        Primitive op<=(ConstType a);        b = (obj <= a);
        Primitive op>=(ConstType a);        b = (obj >= a);

        /* index, dereference */
        Type^ op[](ConstType a);            obj[a] = obj[b];
        Type^ op^();                        obj1^ = obj2^;

        /* unary */
        Primitive op+();                    b = +obj;
        Primitive op-();                    b = -obj;
        Primitive op~();                    b = ~obj;
        Primitive op!();                    b = !obj;

        /* negation */
        op+(ConstType a);                   obj = +a;
        op-(ConstType a);                   obj = -a;
        op~(ConstType a);                   obj = ~a;
        op!(ConstType a);                   obj = !a;
    }

operator overloads are method functions of the class.
they may be added to a re-opened class.
they may use the external reopen syntax.

    bool Class:op==(ConstType a);
    Class:op+=(ConstType a);

default move/copy operators are synthesized iff the class
does not explicitly define them.
move/copy by slot iteratively and recursively.
requires lhs and rhs to be the same type.
the rhs must be mutable for move.

    Class cls1 = cls2;
*/

/*
claude says:

 — IMPLEMENTATION PLAN for landing user-defined operator overloading.
(The spec above is canon. This section is my notes.)

STATUS QUO (what exists vs what is missing)
  * LANDED: the SYNTHESIZED default copy / move / swap — the per-field iterative+
    recursive walk (nulls pointer/iterator leaves on move; see codegen.cpp move husk
    ~2212). Exercised by the DefaultMove/Outer/Pair/Plain/Holder tests below.
  * NOT LANDED: user-written `op<sym>(...)` overloads. The `op` keyword LEXES
    (lex.cpp:329 -> token::kOp) but grammar.cpp NEVER consumes kOp, so an operator
    method does not even PARSE today. And every operator EXPRESSION on a class operand
    currently ERRORS in classify with "Operator 'X' is not defined on type 'Y'".
  * FILE-LAYOUT NOTE: the real phases are grammar.cpp (parser), classify.cpp,
    codegen.cpp — there is NO parser.cpp / codegen_expr.cpp / codegen_stmt.cpp (the
    CLAUDE.md pipeline section names those; they are stale for v2).

ARCHITECTURE (the one decision that matters)
  Do NOT port v1/compiler/codegen_overload.cpp. v1 resolved operators by matching
  type-name STRINGS in codegen (argBindsToParam(std::string,std::string)). v2 types in
  classify on widen::TypeRef and codegen is string-free. So operator overloading is a
  CLASSIFY-side desugar: rewrite each operator expression form into a method CALL
  (self.op<sym>(args)) and resolve it with the EXISTING typed overload engine
  `pickOverload` (classify.cpp:1839; recv_offset=1 for methods, as at classify.cpp:3079).
  The smallest-widening-wins convert rule layers on pickOverload's existing widening.

INTERNAL NAMING
  Source `op<--` (move) / `op<-->` (swap) are the current spellings; keep the method
  name as the source spelling (op<--, op<-->) — do NOT reintroduce v1's obsolete
  op<- / op<-> shorthand. Copy is op=. op^ is OVERLOADED by arity: op^() = dereference,
  op^(a,b) = binary xor.

LOWERING CONTRACT (from the spec above — implement as classify rewrites)
  assignment   Class lhs = rhs            -> lhs.op=(rhs)
  move         Class lhs <-- rhs          -> lhs.op<--(rhs)         (+ null rhs if a ptr)
  swap         Class lhs <--> rhs         -> lhs.op<-->(rhs)
  binary FUSE  (fresh temp) temp OP rhs   -> temp.op OP= (rhs)      in place
  binary FRESH temp = a OP b              -> temp.opOP(a, b)        (a,b passed in)
  compound     lhs OP= rhs                -> lhs.opOP=(rhs)
  comparison   x = (a == b)               -> x = a.op==(b)          (built-in result)
  index        rhs[i]                     -> rhs.op[](i)^           (deref -> lvalue)
  deref        rhs^                        -> rhs.op^()^             (deref -> lvalue)
  unary arity1 temp = -operand            -> temp.op-(operand)      (returns self)
  unary arity0 if (-a)                    -> a.op-()                (built-in result)
  convert      no exact overload          -> target.op=(...) + integer widen, smallest wins
  The FUSE-vs-FRESH split keys on "is the lhs a fresh temp" (v1: isFreshSlidTemp) — the
  one subtle bit; index/deref lower THROUGH the existing `^`-deref lvalue machinery.
  STATUS 2026-07-11: everything above lowers EXCEPT the FUSE row. Every binary currently
  takes the FRESH row (one `_$optmp` per binary node), so `a+b+c` builds 2 temps. The fuse
  is NOT a classify job: it needs operand types, which classify only has AFTER inferring
  bottom-up, so a classify-side fuse can only key on the assign TARGET — which is what the
  deleted tryLowerBinaryChain did, and it inverted precedence and re-associated the chain.
  Do the fuse in DESUGAR, bottom-up, keyed on isFreshSlidTemp exactly as this row says.
  Baseline for the temp counts to beat: test/class/evaluate.sl case J.

SIGNATURE VALIDATION (v2 spec == v1 enforcement; port v1 rules into a classify/resolve
pass — v1 did arity in the parser, but v2 has types resolved later, so do it post-resolve)
  ARITY (explicit params, self implicit) — v1 parser.cpp:1267:
    op= op<-- op<--> : 1 | op+ op- : 0,1,2 | op* op/ op% op& op| op<< op>> op&& op|| op^^ : 2
    op^ : 0 (deref) or 2 (xor) | op~ op! : 0,1 | compound op+=..op^^= : 1
    comparison op==..op>= : 1 | op[] : 1
  NO DEFAULT PARAM VALUES on any operator (v1 parser.cpp:1283; spec line 131).
  MUTABLE (v1 parser.cpp:1298): op<-- / op<--> REQUIRE `mutable` on a pointer param;
    EVERY other operator FORBIDS `mutable` on any param (spec line 134).
  SWAP: op<--> takes exactly one `SameClass^` param (v1 codegen.cpp:371).
  BINARY FIRST PARAM (2026-07-11 pivot; canon above): a 2-param operator's FIRST param must
    be a reference to the ENCLOSING class -- `op+(Class^ a, ConstType b)`. Binary is the only
    2-param shape in the catalog, so the check is just `n == 2` in
    validateOperatorSignatureTypes (modeled on the swap rule). This pins binary dispatch to
    the LHS OPERAND's class; there is no expected-type / assign-target steering, because
    that would invert OPERATOR PRECEDENCE (`+` binds tighter than `=`, so `b + c` must mean
    something on its own before `=` is consulted). An arbitrary `A:op+(B, C)` is rejected.
  RETURN TYPE: comparison ops and unary ARITY-0 (op+/-/~/! with 0 params) must return a
    BUILT-IN / Primitive (bool/int/float/pointer), never a class/self (v1 codegen.cpp:379).
    op[] and op^ must return a REFERENCE `Type^` — v2 SHOULD enforce this; v1 did NOT
    (it only return-checks comparison + arity-0 unary). Every other operator has no
    return (returns self).
  Params must be Primitive or a (non-mutable) reference; a bare `Type^` IS the
  non-mutable "pointer to const" — NOT a `const` keyword requirement (matches the v1
  reference test, which uses bare `Overload^`/`Simple^`/`int` params throughout).

DEFAULT-SYNTHESIS INTERACTION
  A user op= / op<-- / op<--> SHADOWS the synthesized default (define-iff-not-defined,
  spec 207). The two ctor sequences (spec 215-228): NO matching op -> copy/move fields
  then ctor; matching op -> init fields, ctor, THEN call the op. Wire the
  user-op lookup where the default class-assign dispatch lives (classify checkSlidAssign
  classify.cpp:836/2059 — today it defers: "class target is deferred (no op= yet)"
  classify.cpp:365).

STAGING (each stage lands with a ported slice of v1/test/operators.sl into the body below)
  1. PARSER: consume kOp + the full operator-symbol set (incl. [] as two tokens, the
     <-- / <--> arrows, and the compound `=` combos) into an `op<sym>` method name.
     Then the VALIDATION pass (arity / mutable / return / swap / no-defaults) — this
     alone unlocks the whole negative catalog (v1 has ~90 negatives).
  2. assignment / move / swap / compound (op= op<-- op<--> op+=..) — composes with the
     existing default class-assign dispatch.
  3. binary + unary (the FUSE-vs-FRESH split).
  4. comparison (built-in return) + index/deref (through `^`).
  5. convert fallback (target op= + smallest-widening).

TEST PLAN
  Port v1/test/operators.sl in the same stage order (Overload defines every op across
  the Overload^/int/Simple^ param families; Comparison = non-bool return; MovePtr = move
  nulls source; BadReturn / BadMutable = negatives). Keep the default-operator tests that
  are already below. One //-EXPECT-ERROR per negative, matching the v2 messages.
*/

import slids.string;
alias slids;

DefaultMove(
    char c_,
    int^ p_,
    int[] q_
) {
    _() { println(String + "ctor " + c_); }
    ~() { println(String + "dtor " + c_); }
}

void print(DefaultMove^ dm) {
    print(String + dm^.c_);
    if (dm^.p_ == nullptr) {
        print(String + " nullptr");
    } else {
        print(String + " " + dm^.p_^);
    }
    if (dm^.q_ == nullptr) {
        println(String + " nullptr");
    } else {
        println(String + " " + dm^.q_^);
    }
}

/* a class whose field is itself a class — move/copy must DESCEND into inner_
   (recursively applying DefaultMove's move/copy). */
Outer(
    DefaultMove inner_
) {
}

/* a class with TWO class fields — move/copy must descend into BOTH. */
Pair(
    DefaultMove a_,
    DefaultMove b_
) {
}

/* a pointer-free class — move is a pure copy (nothing to null, source intact). */
Plain(
    char c_,
    int n_
) {
    _() { println(String + "Plain ctor " + c_); }
    ~() { println(String + "Plain dtor " + c_); }
}

/* a class with an ARRAY of class — move/copy walks the elements (iterative AND
   recursive: class -> array -> element class -> pointer leaf). */
Holder(
    DefaultMove items_[2]
) {
}

/* ---- stage 1: user operator-method DEFINITIONS. Every op<sym> in the catalog
   PARSES and lowers as an ordinary method (operator USES land in later stages).
   Also exercises overloading by arity: op+/op- at 0/1/2, op^ at 0 (deref) / 2
   (xor), op~/op! at 0/1, and op<-- by parameter type (value vs pointer). */
OpDefs(
    int v_
) {
    /* assignment / move / swap */
    op=(int a)                 { v_ = a; }
    op<--(int a)               { v_ = a; }              // move from a value
    op<--(mutable OpDefs^ a)   { v_ = a^.v_; }          // move from a pointer (mutable)
    op<-->(mutable OpDefs^ c)  { int t = v_; v_ = c^.v_; c^.v_ = t; }

    /* binary -> self. canon 170-182: the FIRST parameter is the ENCLOSING CLASS -- it is
       the LEFT operand of `obj = a + b`. The second is a ConstType. So a binary dispatches
       on the LHS OPERAND's class and can never be steered by the assignment target. */
    op+(OpDefs^ a, int b)      { v_ = a^.v_ + b; }
    op-(OpDefs^ a, int b)      { v_ = a^.v_ - b; }
    op*(OpDefs^ a, int b)      { v_ = a^.v_ * b; }
    op/(OpDefs^ a, int b)      { v_ = a^.v_ / b; }
    op%(OpDefs^ a, int b)      { v_ = a^.v_ % b; }
    op&(OpDefs^ a, int b)      { v_ = a^.v_; }
    op|(OpDefs^ a, int b)      { v_ = a^.v_; }
    op^(OpDefs^ a, int b)      { v_ = a^.v_; }          // binary xor (arity 2)
    op<<(OpDefs^ a, int b)     { v_ = a^.v_; }
    op>>(OpDefs^ a, int b)     { v_ = a^.v_; }
    op&&(OpDefs^ a, int b)     { v_ = a^.v_; }
    op||(OpDefs^ a, int b)     { v_ = a^.v_; }
    op^^(OpDefs^ a, int b)     { v_ = a^.v_; }

    /* compound assignment -> self */
    op+=(int a)                { v_ = v_ + a; }
    op-=(int a)                { v_ = v_ - a; }
    op*=(int a)                { v_ = a; }
    op/=(int a)                { v_ = a; }
    op%=(int a)                { v_ = a; }
    op&=(int a)                { v_ = a; }
    op|=(int a)                { v_ = a; }
    op^=(int a)                { v_ = a; }
    op<<=(int a)               { v_ = a; }
    op>>=(int a)               { v_ = a; }
    op&&=(int a)               { v_ = a; }
    op||=(int a)               { v_ = a; }
    op^^=(int a)               { v_ = a; }

    /* comparison -> built-in */
    bool op==(int a)           { return v_ == a; }
    bool op!=(int a)           { return v_ != a; }
    bool op<(int a)            { return v_ < a; }
    bool op>(int a)            { return v_ > a; }
    bool op<=(int a)           { return v_ <= a; }
    bool op>=(int a)           { return v_ >= a; }

    /* index, dereference -> reference */
    int^ op[](int i)           { return ^v_; }
    int^ op^()                 { return ^v_; }          // deref (arity 0)

    /* unary -> built-in (arity 0) */
    bool op+()                 { return v_ > 0; }
    bool op-()                 { return v_ < 0; }
    bool op~()                 { return v_ == 0; }
    bool op!()                 { return v_ == 0; }

    /* unary-from-operand -> self (arity 1) */
    op+(int a)                 { v_ = a; }
    op-(int a)                 { v_ = a; }
    op~(int a)                 { v_ = a; }
    op!(int a)                 { v_ = a; }
}

/* ---- stage 5: convert fallback. When no op= matches the arg EXACTLY, the integer
   arg WIDENS into a matching op=. A single wider overload dispatches with no
   ambiguity; widening is graded now (smallest same-sign target wins — see the rung
   ladder in overload_fn.sl), so a scalar op= tie needs two equal-rung candidates. ---- */
Widen(
    int64 which_
) {
    op=(int64 a)  { which_ = a + 1000; }   // a narrower int WIDENS to int64 -> op= (convert)
}

/* a user op=(Copy^) copy operator, distinguishable from the default (+100), to prove
   decl-init dispatches it for a SAME-TYPE lvalue source — and ELIDES a class rvalue. */
Copy(
    int v_
) {
    op=(Copy^ o)  { v_ = o^.v_ + 100; }
}
Copy mkCopy() { Copy c(7); return c; }

/* a container with a class-typed field, to exercise op= onto a field STORE target
   (a complex lvalue). Without op= dispatch, `box.b_ = 31` would fail int -> OpDefs. */
Box(
    OpDefs b_
) { }

/* a container holding a Copy, to exercise a decl-init op= from a COMPLEX-lvalue source
   (field): `Copy cf = cbx.c_` copies via op=(Copy^) (+100), NOT elide (elide is
   rvalue-only). The kFieldExpr / kIndexExpr / kDerefExpr arms of the bare-lvalue
   predicate in the elide-vs-copy funnel. */
CBox( Copy c_ ) { }

/* a NON-EXACT class-rvalue decl-init: mkSrc() returns Src by value; `Dst d = mkSrc()`
   does NOT elide (types differ), it dispatches the convert op=(Src^) (+300). */
Src(int s_) { _() {} ~() {} }
Dst(int d_) { _() {} ~() {} op=(Src^ s) { d_ = s^.s_ + 300; } }
Src mkSrc() { Src s(9); return s; }

/* a class whose binary op+ and arity-1 unary op- take a class operand (Sum^), to
   exercise class-producing operators in EXPRESSION positions (decl-init / aliasing /
   nesting) — they build a `_$optmp` temp then run the op. EVERY position works this way now,
   including a direct assign target: there is no target-keyed fuse. */
Sum(int s_) {
    _(){} ~(){}
    op=(int a)            { s_ = a; }
    op+(Sum^ x, Sum^ y)   { s_ = x^.s_ + y^.s_; }
    op-(Sum^ x)           { s_ = 0 - x^.s_; }
    op<<(Sum^ x, Sum^ y)  { s_ = x^.s_ << y^.s_; }   // shift: produce-self binary
    op&&(Sum^ x, Sum^ y)  { s_ = x^.s_ & y^.s_; }    // logical: produce-self binary
    op||(Sum^ x, Sum^ y)  { s_ = x^.s_ | y^.s_; }
    op^^(Sum^ x, Sum^ y)  { s_ = x^.s_ ^ y^.s_; }
}
int useSum(Sum^ p) { return p^.s_; }

/* op[] whose backing is a class FIELD array — `^field[i]` (address of a member array
   element) now resolves inside a method, so index read AND write both work. */
Arr(int data_[3]) {
    _(){} ~(){}
    int^ op[](int i) { return ^data_[i]; }
}

/* an operator defined OUT OF LINE (`Ret Class:op<sym>`), like an out-of-line method.
   op== spells its return type; a produce-self op= spells the explicit `void`. */
Ool(int n_) { _(){} ~(){} }
int  Ool:op==(Ool^ o) { if (n_ == o^.n_) { return 1; } return 0; }
void Ool:op=(int a)   { n_ = a; }
Ool:op+=(int a)       { n_ += a; }   // produce-self op, out of line, NO return type

/* an operator with DISTINCT parameter types (Type1 a, Type2 b) — canon allows any
   primitive/const-pointer params, not just a single type. */
Mixed(int64 v_) { _(){} ~(){} op=(int64 a){v_=a;} op+(Mixed^ a, int64 b){ v_ = a^.v_ + b; } }

/* a class with the 2-arg op+ and NO op+=. A CONSTRUCTION as the LEFT operand used to be
   rejected here — "Operator '+' is not defined on class 'Head'" — while the identical rvalue
   worked as a CALL head (`mkHead() + a`) and as the RIGHT operand (`a + Head(7)`). The chain
   COLLAPSES a construction head into the accumulator (one temp saved), and an accumulator can
   only be advanced by an operator that MUTATES it with one argument — op+=, which this class
   has not got. The collapse is an OPTIMIZATION, so it is DECLINED: the construction becomes an
   ordinary rvalue operand and the 2-arg operator is called. All three spellings must agree. */
Head(int v_) {
    _(){} ~(){}
    op=(Head^ r)           { v_ = r^.v_; }
    op+(Head^ x, Head^ y)  { v_ = x^.v_ + y^.v_; }
}
Head mkHead() { Head h(7); return h; }

/* a BARE class at the head of a chain whose first operator is not `+`. the first operand
   used to be assigned with op=, which dropped the operator: `Num - five` was 5. only `+` may
   start with op=; any other operator must run its own op<OP>=. there is no op-=(int), so
   `Num - 5` also has to build a Num from the 5. */
Num(int v_) {
    op=(int a)    { v_ = a; }
    op=(Num^ a)   { v_ = a^.v_; }
    op+=(Num^ a)  { v_ += a^.v_; }
    op-=(Num^ a)  { v_ -= a^.v_; }
    op*=(Num^ a)  { v_ *= a^.v_; }
}

/* the same head on a class with only the 2-arg op-. */
Minus(int v_) {
    op=(Minus^ a)            { v_ = a^.v_; }
    op-(Minus^ a, Minus^ b)  { v_ = a^.v_ - b^.v_; }
}

/* the String-coercion shape (canon "convert" row): a class with op=(int64) but NO
   op+(Coerce, int) / op+=(int). When a binary's RHS operand is an int that no operator
   accepts directly, it is COERCED ONE LEVEL via op=(int64) into a Coerce temp, and the
   class-operators (op+(Coerce^,Coerce^) / op+=(Coerce^)) apply to the temp. Mirrors
   `String + "x=" + x` from string.slh. op+=(char[]) marks a literal fuse (+1). */
Coerce(int64 v_) {
    _(){} ~(){}
    op=(int64 a)              { v_ = a; }
    op+=(Coerce^ a)           { v_ = v_ + a^.v_; }
    op+=(char[] s)            { v_ = v_ + 1; }
    op+(Coerce^ x, Coerce^ y) { v_ = x^.v_ + y^.v_; }
    /* comparison + index take a Coerce, so an int operand must be BUILT before either
       applies — the same one level, reached through the method-call rewrite rather than
       the binary chain. */
    bool op==(Coerce^ a)      { return v_ == a^.v_; }
    bool op<(Coerce^ a)       { return v_ < a^.v_; }
    /* a METHOD (not an operator) taking the class: the rule is about parameters, not
       about which syntax spelled the call. */
    int64 plus(Coerce^ a)     { return v_ + a^.v_; }
    /* two same-name methods, so the call goes through the RANKER rather than the
       single-candidate path — a different road to the same coercion. */
    int64 pick(char[] s)      { return 1; }
    int64 pick(Coerce^ a)     { return a^.v_; }
}

/* a FREE FUNCTION taking the class, and an overloaded pair of them. */
int64 freePlus(Coerce^ a)        { return a^.v_ + 1000; }
int64 freePick(char[] s)         { return 1; }
int64 freePick(Coerce^ a)        { return a^.v_ + 2000; }

/* a class with NO op= from an int: nothing can be built, so nothing is coerced and
   every one of these sites reports its ordinary error (see the negatives). */
NoBuild(int64 n_) {
    _(){} ~(){}
    op+=(NoBuild^ a)          { n_ = n_ + a^.n_; }
    int64 take(NoBuild^ a)    { return a^.n_; }
}

/* two classes, each buildable from an int, to pin the AMBIGUOUS-position rule: when
   candidates disagree about WHICH class a position wants, nothing is coerced. */
Ca(int64 a_) { _(){} ~(){} op=(int64 v) { a_ = v; } }
Cb(int64 b_) { _(){} ~(){} op=(int64 v) { b_ = v; } }
int64 twoWay(Ca^ x) { return 1; }
int64 twoWay(Cb^ x) { return 2; }

int32 main() {

    int a = 42;
    int b = 7;
    int d[2] = (98, 99);

    /* ---- leaf class: the (move/copy) x (init/assign) matrix ---- */

    /* move-INIT: char copied, source pointer + iterator nulled. */
    DefaultMove mi('a', ^a, ^d[0]);
    DefaultMove mi2 <-- mi;
    print(^mi);                   // a nullptr nullptr
    print(^mi2);                  // a 42 98

    /* copy-INIT: pointer + iterator shared, source unchanged. */
    DefaultMove ci('b', ^b, ^d[1]);
    DefaultMove ci2 = ci;
    print(^ci);                   // b 7 99
    print(^ci2);                  // b 7 99

    /* copy-ASSIGN onto an existing object. */
    ci2.c_ = 'c';
    mi2 = ci2;                    // mi2 -> {c,^b,^d[1]}
    print(^mi2);                  // c 7 99
    print(^ci2);                  // c 7 99

    /* move-ASSIGN onto an existing object: source pointer + iterator nulled. */
    DefaultMove ma('d', ^a, ^d[0]);
    mi2 <-- ma;                   // mi2 -> {d,^a,^d[0]}; ma -> {d,null,null}
    print(^mi2);                  // d 42 98
    print(^ma);                   // d nullptr nullptr

    /* ---- self-copy is a no-op (self-MOVE is a compile error — see negatives) ---- */
    DefaultMove same('s', ^a, ^d[0]);
    same = same;                  // self-copy: a no-op
    print(^same);                 // s 42 98

    /* ---- recursive: a class-typed field is moved by descending into it ---- */
    Outer o(('a', ^a, ^d[0]));    // o.inner_ = {a, ^a, ^d[0]}
    Outer o2 <-- o;               // recursive move -> inner pointer + iterator nulled in o
    print(^o.inner_);             // a nullptr nullptr
    print(^o2.inner_);            // a 42 98

    /* ---- iterative: an array of class is moved element-wise ---- */
    DefaultMove arr[2] = (('a', ^a, ^d[0]), ('b', ^b, ^d[1]));
    DefaultMove brr[2] <-- arr;   // each arr[i]'s pointer + iterator nulled
    print(^arr[0]);               // a nullptr nullptr
    print(^arr[1]);               // b nullptr nullptr
    print(^brr[0]);               // a 42 98
    print(^brr[1]);               // b 7 99

    /* ---- a class with TWO class fields: move recurses into BOTH ---- */
    Pair pr(('a', ^a, ^d[0]), ('b', ^b, ^d[1]));
    Pair pr2 <-- pr;
    print(^pr.a_);                // a nullptr nullptr
    print(^pr.b_);                // b nullptr nullptr
    print(^pr2.a_);               // a 42 98
    print(^pr2.b_);               // b 7 99

    /* ---- a pointer-free class: move is a pure copy, source untouched ---- */
    Plain pl('p', 9);
    Plain pl2 <-- pl;
    println(String + "pl.n_ = " + pl.n_);    // 9 (nothing nulled)

    /* ---- a class with an array-of-class field: move walks the elements ---- */
    Holder h((('a', ^a, ^d[0]), ('b', ^b, ^d[1])));
    Holder h2 <-- h;
    print(^h.items_[0]);          // a nullptr nullptr
    print(^h2.items_[0]);         // a 42 98

    /* ---- move into a FIELD target (not a bare variable) ---- */
    DefaultMove srcf('z', ^a, ^d[0]);
    pr2.a_ <-- srcf;              // overwrite pr2.a_; null srcf
    print(^pr2.a_);               // z 42 98
    print(^srcf);                 // z nullptr nullptr

    /* ---- stage 2: assignment / move / swap / compound USES dispatch to the
       user operators (canon 51-68, 167-180). ---- */
    OpDefs od(7);
    od = 3;                       // op=(int)       -> v_ = 3
    od += 10;                     // op+=(int)      -> v_ = 13
    println(String + "od = " + od.v_);   // od = 13
    OpDefs oe(50);
    od <-- oe;                    // op<--(OpDefs^)  -> od.v_ = 50
    println(String + "od = " + od.v_);   // od = 50
    OpDefs of(1);
    od <--> of;                   // op<-->         -> od.v_ = 1, of.v_ = 50
    println(String + "od = " + od.v_);   // od = 1
    println(String + "of = " + of.v_);   // of = 50

    /* ---- the og/oh tests lived here. They exercised the TARGET-KEYED chain fuse
       (`og = m + n` / `oh = m + n + r` -> og.op+(m,n); og.op+=(r)), which has been
       DELETED: it selected the operator from the assignment target, re-associated
       `((m+n)+r)`, and clobbered the target mid-expression. Both are precedence
       failures -- `+` binds tighter than `=`, so `m + n` must have a meaning before
       `=` is consulted.

       They are NOT reshaped and kept here, for a reason worth recording: OpDefs
       defines no ctor/dtor, so a fuse and a no-fuse print the SAME thing. Those tests
       could never observe the temp elision they claimed to test -- which is how the
       target-keyed fuse survived this long with green goldens.

       Temp COUNTING is evaluate.sl's job (it uses ctor/dtor-printing classes). The
       binary-chain temp baseline now lives there, and the in-place elision returns
       with Stage 3 proper (temp-keyed, lowered in desugar). Binary DISPATCH is still
       covered here by Sum (decl-init / aliasing / nested / shift / logical / unary),
       and OpDefs' reshaped signatures are validated at compile time. ---- */
    OpDefs oh(113);               // was the chain's result; stage 4 below reads it

    /* ---- stage 4: comparison returns a built-in; index / deref return references
       (canon 87-119). OpDefs' op[]/op^ back onto the scalar v_. ---- */
    bool eq = (oh == 113);        // oh.op==(int) -> true
    println(String + "eq = " + eq);      // eq = true
    int oi = oh[0];               // (oh.op[](0))^ -> v_ = 113
    println(String + "oi = " + oi);      // oi = 113
    oh[0] = 7;                    // (oh.op[](0))^ = 7   (writes v_)
    int oj = oh^;                 // (oh.op^())^ -> 7
    println(String + "oj = " + oj);      // oj = 7

    /* ---- unary arity-0: +/-/~/! on a class dispatch the arity-0 operator, which
       returns a built-in — both as a bool value and in a condition (canon 98-107). ---- */
    OpDefs un(5);
    bool uplus = +un;             // un.op+() -> v_ > 0 -> true
    println(String + "uplus = " + uplus);    // uplus = true
    bool uminus = -un;            // un.op-() -> v_ < 0 -> false
    println(String + "uminus = " + uminus);  // uminus = false
    bool utilde = ~un;            // un.op~() -> v_ == 0 -> false
    println(String + "utilde = " + utilde);  // utilde = false
    bool ubang = !un;             // un.op!() -> v_ == 0 -> false
    println(String + "ubang = " + ubang);    // ubang = false
    OpDefs uz(0);
    if (!uz) { println(String + "uz-cond fired"); }   // uz.op!() -> v_ == 0 -> true -> fires

    /* ---- convert fallback: int8 has no exact op=; it WIDENS to the op=(int64) overload
       (a single overload dispatches with no ambiguity). ---- */
    Widen wc(0);
    int8 wb = 7;
    wc = wb;                      // int8 widens to int64 -> wc.op=(int64); which_ = 7+1000
    println(String + "wc = " + wc.which_);   // wc = 1007

    /* ---- decl-init op= (fresh var): `Widen wd = 5` is default-construct THEN wd.op=(int64)
       (5 widens) -> which_ = 5+1000, NOT construction (which_ would be 5). Proves the
       operator is dispatched at the declaration site, same as the existing-var path. ---- */
    Widen wd = 5;
    println(String + "wd = " + wd.which_);   // wd = 1005

    /* ---- decl-init op= — SAME-TYPE source dispatches the user op=(Copy^) (+100, so
       distinct from a default copy), and a NAMED convertible lvalue widens into op=
       (vs wd's literal). Both prove default-construct-then-op= at the declaration. ---- */
    Copy cb(5);
    Copy ca = cb;                 // same-type lvalue -> ca.op=(Copy^); v_ = 5+100
    println(String + "ca = " + ca.v_);   // ca = 105
    int16 wn = 9;
    Widen we = wn;                // named int16 lvalue widens -> we.op=(int64); which_ = 9+1000
    println(String + "we = " + we.which_);   // we = 1009

    /* ---- decl-init MOVE / SWAP (fresh var). `<--` dispatches op<-- (default-construct
       then move); `<-->` default-constructs then op<--> (the fresh default flows back
       into the source — "weird but allowed"). The `=` copy vs `<--` move split is by the
       init operator; a class RVALUE source on `=` elides/moves instead (not shown). ---- */
    OpDefs omsrc(77);
    OpDefs omv <-- omsrc;             // omv.op<--(OpDefs^) -> omv.v_ = 77
    println(String + "omv = " + omv.v_);     // omv = 77
    OpDefs ossrc(88);
    OpDefs osw <--> ossrc;            // default-construct osw(0); osw.op<-->(ossrc)
    println(String + "osw = " + osw.v_ + " ossrc = " + ossrc.v_);   // osw = 88 ossrc = 0

    /* ---- destructure MOVE / SWAP: each slot binds via op<-- / op<--> against the
       source (declaring slots default-construct first; reusing slots exchange). ---- */
    (OpDefs, OpDefs) dsrc = (11, 22);
    (da, db) <-- dsrc;                // da.op<--(dsrc[0])=11, db.op<--(dsrc[1])=22
    println(String + "da = " + da.v_ + " db = " + db.v_);   // da = 11 db = 22
    (OpDefs, OpDefs) ssrc = (33, 44);
    OpDefs sa(1);
    OpDefs sb(2);
    (sa, sb) <--> ssrc;              // per-slot swap: sa<->ssrc[0], sb<->ssrc[1]
    println(String + "sa = " + sa.v_ + " sb = " + sb.v_
            + " s0 = " + ssrc[0].v_ + " s1 = " + ssrc[1].v_);   // sa=33 sb=44 s0=1 s1=2

    /* ---- destructure COPY dispatches per-slot op=, same by-slot rule as move/swap:
       `(a, b) = src` -> `a = src[0]; b = src[1]`. A CONVERTING source (int -> OpDefs via
       op=(int)) proves the dispatch — without it, int -> OpDefs would not convert. ---- */
    (int, int) dcs = (11, 22);
    (OpDefs dca, OpDefs dcb) = dcs;   // dca.op=(11), dcb.op=(22)
    println(String + "dca = " + dca.v_ + " dcb = " + dcb.v_);   // dca = 11 dcb = 22

    /* ---- op= onto a COMPLEX lvalue (field / deref / index) dispatches the target
       type's user op=, same rule as a bare-name target (shared dispatchAssignInit
       funnel). Without dispatch each would fail to convert int -> OpDefs. ---- */
    Box sbox;
    sbox.b_ = 31;                 // field store  -> sbox.b_.op=(int) -> v_ = 31
    println(String + "sf = " + sbox.b_.v_);   // sf = 31
    OpDefs^ sbp = ^sbox.b_;
    sbp^ = 41;                    // deref store  -> op=(int) -> v_ = 41
    println(String + "sd = " + sbox.b_.v_);   // sd = 41
    OpDefs sarr[2];
    sarr[1] = 51;                 // index store  -> op=(int) -> v_ = 51
    println(String + "si = " + sarr[1].v_);   // si = 51

    /* ---- decl-init op= from a COMPLEX-lvalue source (field / index / deref). Each is a
       bare lvalue → dispatches the user op=(Copy^) copy (+100), NOT an elide (elide is
       rvalue-only). Covers the kFieldExpr / kIndexExpr / kDerefExpr arms of the shared
       bare-lvalue predicate; only kIdentExpr (`ca = cb`) was exercised before. ---- */
    CBox cbx( Copy(5) );
    Copy cfld = cbx.c_;           // FIELD lvalue  -> op= copy -> 5 + 100
    println(String + "cfld = " + cfld.v_);   // cfld = 105
    Copy carr[2] = ( Copy(6), Copy(7) );
    Copy cidx = carr[0];          // INDEX lvalue  -> op= copy -> 6 + 100
    println(String + "cidx = " + cidx.v_);   // cidx = 106
    Copy cbase(8);
    Copy^ cptr = ^cbase;
    Copy cder = cptr^;            // DEREF lvalue  -> op= copy -> 8 + 100
    println(String + "cder = " + cder.v_);   // cder = 108

    /* ---- NON-EXACT class-RVALUE decl-init: mkSrc() returns Src; Dst differs, so it does
       NOT elide — it dispatches the convert op=(Src^) (+300). ---- */
    Dst cv = mkSrc();             // rvalue, non-exact -> op=(Src^) -> 9 + 300
    println(String + "cv = " + cv.d_);   // cv = 309

    /* ---- class-producing operators dispatch on the LHS OPERAND's class: build a temp then
       run `_$optmp.op<sym>(lhs, rhs)`. Covers decl-init, aliasing (lhs among the operands),
       nesting, and an arity-1 unary producing self. EVERY position comes through here now,
       including a direct assign target -- there is no target-keyed fuse. Aliasing works for
       free: the temp reads the OLD lhs before the assignment writes it. ---- */
    Sum sma(3);
    Sum smb(4);
    Sum smd = sma + smb;          // decl-init binary -> _$optmp.op+(sma,smb); smd = 7
    println(String + "smd = " + smd.s_);     // smd = 7
    sma = sma + smb;              // aliasing -> temp then sma <- 7 (reads OLD sma)
    println(String + "sma = " + sma.s_);     // sma = 7
    Sum smn = sma + smb;          // sma=7, smb=4 -> 11
    Sum smt = smn + sma;          // nested-in-decl: smn=11, sma=7 -> 18
    println(String + "smt = " + smt.s_);     // smt = 18
    Sum smu = -smb;               // arity-1 unary -> smu.op-(smb) -> -4
    println(String + "smu = " + smu.s_);     // smu = -4
    Sum shf(2);
    Sum shg(3);
    Sum shr = shf << shg;         // class shift binary -> shr.op<<(shf,shg) = 2<<3 = 16
    println(String + "shr = " + shr.s_);     // shr = 16
    Sum sla = shf && shg;         // class logical binary -> shf.op&&: 2 & 3 = 2
    Sum slo = shf || shg;         // 2 | 3 = 3
    Sum slx = shf ^^ shg;         // 2 ^ 3 = 1
    println(String + "sla = " + sla.s_);     // sla = 2
    println(String + "slo = " + slo.s_);     // slo = 3
    println(String + "slx = " + slx.s_);     // slx = 1

    /* ---- no-context positions (result class taken from the operand): a class op as a
       CALL ARG and in an INFERRED decl-init (`x = a+b`, type from the rhs). ---- */
    int scarg = useSum(sma + smb);    // call-arg binary -> temp.op+(sma,smb)=11; useSum -> 11
    println(String + "scarg = " + scarg);    // scarg = 11
    int scneg = useSum(-smb);         // call-arg unary -> temp.op-(smb)=-4; useSum -> -4
    println(String + "scneg = " + scneg);    // scneg = -4
    sib = sma + smb;                  // inferred decl-init binary -> Sum sib = 11
    println(String + "sib = " + sib.s_);     // sib = 11
    siu = -smb;                       // inferred decl-init unary  -> Sum siu = -4
    println(String + "siu = " + siu.s_);     // siu = -4

    /* ---- op[] over a backing FIELD array (`^field[i]` resolve) — read and write ---- */
    Arr barr( (100, 200, 300) );
    println(String + "ar1 = " + barr[1]);    // ar1 = 200
    barr[2] = 7;                      // write through the op[] reference
    println(String + "ar2 = " + barr[2]);    // ar2 = 7

    /* ---- `^obj[i]` — the address of a class-indexed element IS the op[]
       call's returned reference (`^X^` cancels; the addr-of does not re-wrap).
       Read and write through the taken reference. ---- */
    int^ are = ^barr[1];
    println(String + "ar3 = " + are^);       // ar3 = 200
    are^ = 42;
    println(String + "ar4 = " + barr[1]);    // ar4 = 42

    /* ---- out-of-line operators ---- */
    Ool oola(4);
    Ool oolb(4);
    Ool oolc(9);
    if (oola == oolb) { println(String + "ool eq"); }    // out-of-line op== -> 1
    if (oola == oolc) { println(String + "ool bad"); }    // -> 0, no print
    oola = 12;                                      // out-of-line op=(int)
    println(String + "ool = " + oola.n_);                  // ool = 12
    oola += 3;                                      // out-of-line produce-self op+= (no ret type)
    println(String + "ool2 = " + oola.n_);                 // ool2 = 15

    /* ---- COVERAGE: every OpDefs binary operator token dispatches to its op<sym>. A token
       that did NOT dispatch would take the built-in path and change the value (the
       `v_=a^.v_` ops yield the FIRST operand when dispatched, the real result otherwise),
       so each printed value pins the dispatch.

       The LEFT operand is the CLASS (canon 170-182) -- that is what selects the operator.
       An int lhs (`bsub = m - n`) would dispatch NOTHING: it is plain int arithmetic, then
       op=(int). Values are unchanged from the old int-lhs form because base.v_ == 8. ---- */
    OpDefs base(8);
    int n = 5;
    OpDefs badd = base + n;    println(String + "badd = " + badd.v_);    // op+  -> 8+5 = 13
    OpDefs bsub = base - n;    println(String + "bsub = " + bsub.v_);    // op-  -> 8-5 = 3
    OpDefs bmul = base * n;    println(String + "bmul = " + bmul.v_);    // op*  -> 40
    OpDefs bdiv = base / n;    println(String + "bdiv = " + bdiv.v_);    // op/  -> 1
    OpDefs bmod = base % n;    println(String + "bmod = " + bmod.v_);    // op%  -> 3
    OpDefs band = base & n;    println(String + "band = " + band.v_);    // op&  -> v_=a^.v_ = 8
    OpDefs bor  = base | n;    println(String + "bor = " + bor.v_);      // op|  -> 8
    OpDefs bxor = base ^ n;    println(String + "bxor = " + bxor.v_);    // op^  -> 8
    OpDefs bshl = base << n;   println(String + "bshl = " + bshl.v_);    // op<< -> 8
    OpDefs bshr = base >> n;   println(String + "bshr = " + bshr.v_);    // op>> -> 8
    OpDefs blan = base && n;   println(String + "blan = " + blan.v_);    // op&& -> 8
    OpDefs blor = base || n;   println(String + "blor = " + blor.v_);    // op|| -> 8
    OpDefs blxr = base ^^ n;   println(String + "blxr = " + blxr.v_);    // op^^ -> 8

    /* compound assignment: each op<op>=(int) dispatches (op-= subtracts; the rest set v_=a) */
    OpDefs cc(100);
    cc -= 10;   println(String + "cc1 = " + cc.v_);    // op-=  -> 90
    cc *= 7;    println(String + "cc2 = " + cc.v_);    // op*=  -> 7
    cc /= 3;    println(String + "cc3 = " + cc.v_);    // op/=  -> 3
    cc %= 9;    println(String + "cc4 = " + cc.v_);    // op%=  -> 9
    cc &= 5;    println(String + "cc5 = " + cc.v_);    // op&=  -> 5
    cc |= 6;    println(String + "cc6 = " + cc.v_);    // op|=  -> 6
    cc ^= 8;    println(String + "cc7 = " + cc.v_);    // op^=  -> 8
    cc <<= 2;   println(String + "cc8 = " + cc.v_);    // op<<= -> 2
    cc >>= 4;   println(String + "cc9 = " + cc.v_);    // op>>= -> 4
    cc &&= 1;   println(String + "cc10 = " + cc.v_);   // op&&= -> 1
    cc ||= 11;  println(String + "cc11 = " + cc.v_);   // op||= -> 11
    cc ^^= 12;  println(String + "cc12 = " + cc.v_);   // op^^= -> 12

    /* comparison: each op<cmp>(int) returns a built-in bool */
    OpDefs cq(50);
    bool cne = (cq != 40);  println(String + "cne = " + cne);   // op!= -> true
    bool clt = (cq < 40);   println(String + "clt = " + clt);   // op<  -> false
    bool cgt = (cq > 40);   println(String + "cgt = " + cgt);   // op>  -> true
    bool cle = (cq <= 50);  println(String + "cle = " + cle);   // op<= -> true
    bool cge = (cq >= 60);  println(String + "cge = " + cge);   // op>= -> false

    /* ---- shift / logical binary in the NON-decl-init positions (aliasing / call-arg /
       inferred), mirroring the op+ Slice-B coverage; shf=2, shg=3 (Sum, above). ---- */
    Sum sha(5);
    sha = sha << shg;                 // aliasing shift  -> op<<(old 5, 3) = 40
    println(String + "sha = " + sha.s_);     // sha = 40
    int qsh = useSum(shf << shg);     // call-arg shift  -> 2<<3 = 16
    println(String + "qsh = " + qsh);        // qsh = 16
    ish = shf << shg;                 // inferred shift  -> Sum, 16
    println(String + "ish = " + ish.s_);     // ish = 16
    Sum sga(6);
    sga = sga && shg;                 // aliasing logical -> op&&(old 6, 3) = 6 & 3 = 2
    println(String + "sga = " + sga.s_);     // sga = 2
    int qlg = useSum(shf && shg);     // call-arg logical -> 2 & 3 = 2
    println(String + "qlg = " + qlg);        // qlg = 2
    ilg = shf && shg;                 // inferred logical -> Sum, 2
    println(String + "ilg = " + ilg.s_);     // ilg = 2

    /* ---- op^ deref WRITE: `x^ = v` -> `(x.op^())^ = v` writes through the reference
       (the write side of canon 121-128; op[] write is covered above). ---- */
    OpDefs dw(0);
    dw^ = 77;                         // (dw.op^())^ = 77  -> writes v_
    println(String + "dw = " + dw.v_);       // dw = 77

    /* ---- a binary operator whose SECOND param differs from the first (Mixed^, int64)
       dispatches. param0 is still the enclosing class; only the rhs type varies. ---- */
    int64 big = 100;
    Mixed mbase(8);
    Mixed mx = mbase + big;           // mx.op+(Mixed^, int64) -> 8 + 100 = 108
    println(String + "mx = " + mx.v_);       // mx = 108

    /* ---- a CONSTRUCTION as the LEFT operand of a class binary whose class has only the
       2-arg op+ (no op+= to collapse into). The three spellings of the same rvalue must all
       dispatch to the same operator. ---- */
    Head ha(3);
    Head hc = Head(7) + ha;           // construction on the LEFT  — the declined collapse
    println(String + "hc = " + hc.v_);       // hc = 10
    Head hk = mkHead() + ha;          // a CALL rvalue on the left — same operator
    println(String + "hk = " + hk.v_);       // hk = 10
    Head hr = ha + Head(7);           // the construction on the RIGHT
    println(String + "hr = " + hr.v_);       // hr = 10
    Head hb(4);
    Head hn = Head(7) + ha + hb;      // the declined head, continued
    println(String + "hn = " + hn.v_);       // hn = 14

    /* the same declined collapse when the SECOND operand is a PRIMITIVE (Mixed has the
       2-arg op+(Mixed^, int64) and no op+=) — the 2-arg operator is ranked over a primitive
       rhs, a different road through the overload core than Head's class-to-class one. */
    Mixed mh = Mixed(8) + big;        // construction head, primitive rhs -> 8 + 100
    println(String + "mh = " + mh.v_);       // mh = 108

    /* ---- a BARE class head keeps the first operator. only `+` starts with op=. ---- */
    Num five = 5;
    Num nm = Num - five;              // op-= on an empty Num
    println(String + "nm = " + nm.v_);       // nm = -5
    Num np;
    np = Num() - five;                // the same head spelled with (), into a live target
    println(String + "np = " + np.v_);       // np = -5
    Num ni = Num - 5;                 // the 5 is built into a Num first
    println(String + "ni = " + ni.v_);       // ni = -5
    Num nt = Num * five;
    println(String + "nt = " + nt.v_);       // nt = 0
    Num nc = Num - five*2 + 1;        // the chain continues after the first operand
    println(String + "nc = " + nc.v_);       // nc = -9
    Num na = Num(3) - five;           // a head with arguments
    println(String + "na = " + na.v_);       // na = -2
    Num ns = Num + five;              // `+` still starts with op=
    println(String + "ns = " + ns.v_);       // ns = 5
    Minus m5(5);
    Minus m2 = Minus - m5;            // only the 2-arg op-
    println(String + "m2 = " + m2.v_);       // m2 = -5

    /* ---- v1 PHASE-2 OPERAND COERCION (one level): a bare int RHS operand that no operator
       accepts is coerced via op=(int64) into a Coerce temp, then the class-operators apply.
       Mirrors `String + "x=" + x`. ---- */
    Coerce cz(10);
    int cx = 5;
    Coerce cr = cz + cx;              // real operand: cx coerced -> Coerce(5); op+ -> 15
    println(String + "cr = " + cr.v_);       // cr = 15
    Coerce ce(100);
    int cn = 7;
    Coerce cc2 = ce + "x=" + cn;      // "x=" fuses op+=(char[]) (+1)=101; cn coerced, op+= -> 108
    println(String + "cc2 = " + cc2.v_);     // cc2 = 108
    Coerce cw(20);
    int8 c8 = 3;
    Coerce cwr = cw + c8;             // int8 WIDENS via op=(int64) -> Coerce(3); op+ -> 23
    println(String + "cwr = " + cwr.v_);     // cwr = 23

    /* ---- THE SAME ONE LEVEL AT EVERY DISPATCH SITE, not just the binary chain. The rule
       is about a PARAMETER wanting a class the argument can be built into, so it reaches
       compound assign, comparison, index, methods, and free functions alike. It is a RETRY:
       it runs only where resolution would otherwise FAIL, so nothing that already compiles
       changes meaning. ---- */

    /* compound assign — no op+=(int), but op=(int64) builds one. `String += int`. */
    Coerce xq(10);
    int xi = 5;
    xq += xi;                         // xq.op+=( (Coerce = 5) ) -> 15
    println(String + "xq = " + xq.v_);       // xq = 15
    int8 xq8 = 4;
    xq += xq8;                        // the WIDEN leg: int8 -> op=(int64) -> 19
    println(String + "xq8 = " + xq.v_);      // xq8 = 19

    /* comparison — reached through the method-call rewrite, so it exercises a different
       road than the binary chain does. */
    Coerce xcm(19);
    println(String + "xeq = " + (xcm == 19));   // xeq = true
    println(String + "xne = " + (xcm == 20));   // xne = false
    println(String + "xlt = " + (xcm < 20));    // xlt = true

    /* a METHOD taking the class, single candidate and overloaded. */
    Coerce xm(100);
    println(String + "xmm = " + xm.plus(5));    // xmm = 105
    println(String + "xmk = " + xm.pick(7));    // xmk = 7   (ranker picks pick(Coerce^))
    println(String + "xms = " + xm.pick("s"));  // xms = 1   (the direct match still wins)

    /* a FREE FUNCTION taking the class, single candidate and overloaded. */
    println(String + "cfp = " + freePlus(9));       // cfp = 1009
    println(String + "cfk = " + freePick(9));       // cfk = 2009
    println(String + "cfks = " + freePick("s"));    // cfks = 1

    /* ALREADY the class: no wrap, and this is what bounds the rule to ONE level — a
       coerced operand is a Coerce, so it can never coerce again. */
    Coerce xdir(3);
    println(String + "xdir = " + freePlus(^xdir));   // xdir = 1003

    return 0;
}

/*
negatives — one //-block uncommented per run.
*/

/* ---- ONE-LEVEL COERCION: what it does NOT do. The rule is a RETRY that runs only where
   resolution already failed, and it can only reach for a class the operand can be BUILT
   into. Where there is nothing to build, or the choice is not the compiler's to make, the
   ordinary error stands. ---- */

/* NoBuild has op+=(NoBuild^) but no op= from an int: nothing to build, nothing to coerce. */
//-EXPECT-ERROR: Operator '+=' is not defined on class 'NoBuild'
//int neg_nobuild_aug() {
//    NoBuild nb(1);
//    int i = 2;
//    nb += i;
//    return 0;
//}

/* the same class through a METHOD parameter — the rule is about parameters, so its
   absence is too. */
//-EXPECT-ERROR: Cannot implicitly cast 'int' to '(const NoBuild)^'
//int neg_nobuild_method() {
//    NoBuild nb(1);
//    int64 r = nb.take(2);
//    println(String + "r" + r);
//    return 0;
//}

/* MOVE is not coerced: a move from a freshly built temp is pointless, and letting it
   through would hide that the author moved from something that was never a Coerce. */
//-EXPECT-ERROR: Cannot implicitly convert
//int neg_move_not_coerced() {
//    Coerce cmv(1);
//    int i = 2;
//    cmv <-- i;
//    return 0;
//}

/* SWAP is not coerced, and this is the one that would be a manufactured BUG: swapping
   with a temp writes the operand's old value into an object that is discarded. */
//-EXPECT-ERROR: Swap operands must be the same type
//int neg_swap_not_coerced() {
//    Coerce csw(1);
//    int i = 2;
//    csw <--> i;
//    return 0;
//}

/* when candidates disagree about WHICH class a position wants, nothing is coerced —
   picking one on the author's behalf would be a guess. The ordinary no-match stands. */
//-EXPECT-ERROR: No matching overload for 'twoWay'
//int neg_ambiguous_target() {
//    int64 r = twoWay(5);
//    println(String + "r" + r);
//    return 0;
//}

/* a self-MOVE is rejected: a whole-value move nulls the source's pointer leaves,
   so moving a value onto itself would wipe it after the no-op store. */
//-EXPECT-ERROR: Cannot move a value onto itself.
//int neg_self_move() {
//    int a = 42;
//    DefaultMove dm('a', ^a);
//    dm <-- dm;
//    return 0;
//}

/* default move/copy require the SAME type on both sides — a different class is
   not whole-value moved/copied (it falls to the field spread, which mismatches). */
//-EXPECT-ERROR: Cannot implicitly convert 'Pair' to 'char'.
//int neg_cross_type_move() {
//    int a = 42;
//    Pair pr(('a', ^a), ('b', ^a));
//    DefaultMove dm <-- pr;
//    return 0;
//}

/* ---- stage 1 signature negatives: the op<sym> validation pass (arity, no default
   parameter values, no misplaced 'mutable'). One //-block uncommented per run. ---- */

/* an operator parameter may not carry a default value. */
//-EXPECT-ERROR: An operator parameter may not have a default value.
//Neg1(int v_) {
//    op+(int a = 5, int b) { v_ = a; }
//}

/* op+ accepts 0, 1, or 2 parameters — three is over the maximum. */
//-EXPECT-ERROR: The 'op+' operator takes 0, 1, or 2 parameters, not 3.
//Neg2(int v_) {
//    op+(int a, int b, int c) { v_ = a; }
//}

/* a binary-only operator (op*) requires exactly two parameters. */
//-EXPECT-ERROR: The 'op*' operator takes exactly 2 parameters, not 1.
//Neg3(int v_) {
//    op*(int a) { v_ = a; }
//}

/* comparison takes exactly one parameter. */
//-EXPECT-ERROR: The 'op==' operator takes exactly 1 parameter, not 0.
//Neg4(int v_) {
//    bool op==() { return v_ == 0; }
//}

/* swap takes exactly one (same-class, mutable) parameter. */
//-EXPECT-ERROR: The 'op<-->' operator takes exactly 1 parameter, not 2.
//Neg5(int v_) {
//    op<-->(mutable Neg5^ a, int b) { v_ = b; }
//}

/* index takes exactly one parameter. */
//-EXPECT-ERROR: The 'op[]' operator takes exactly 1 parameter, not 0.
//Neg6(int v_) {
//    int^ op[]() { return ^v_; }
//}

/* 'mutable' is a move/swap-only qualifier — every other operator forbids it. */
//-EXPECT-ERROR: The 'op+' operator parameter may not be 'mutable'.
//Neg7(int v_) {
//    op+(mutable int^ a, int b) { v_ = b; }
//}

/* ---- stage 1b type-dependent negatives (classify): return categories, move/swap
   mutability + same-class, and naked operators. One //-block uncommented per run. */

/* comparison must return a built-in — void (an omitted return) is not one. */
//-EXPECT-ERROR: The 'op==' operator must return a built-in type (bool, an integer, a float, or a pointer).
//Neg8(int v_) {
//    op==(int a) { v_ = a; }
//}

/* index must return a reference, not a value. */
//-EXPECT-ERROR: The 'op[]' operator must return a reference '^'.
//Neg9(int v_) {
//    int op[](int i) { return v_; }
//}

/* a produce-self operator must not spell a return type. */
//-EXPECT-ERROR: The 'op+' operator produces self and must not have a return type.
//Neg10(int v_) {
//    int op+(int a, int b) { v_ = a; return a; }
//}

/* a move operator's pointer parameter must be mutable. */
//-EXPECT-ERROR: A move operator's pointer parameter must be 'mutable'.
//Neg11(int v_) {
//    op<--(Neg11^ a) { v_ = a^.v_; }
//}

/* a swap operator's parameter must be mutable. */
//-EXPECT-ERROR: A swap operator's parameter must be 'mutable'.
//Neg12(int v_) {
//    op<-->(Neg12^ a) { v_ = 0; }
//}

/* a swap operator's parameter must reference the SAME class. */
//-EXPECT-ERROR: A swap operator's parameter must be a reference to the same class.
//NegOther(int w_) {}
//Neg13(int v_) {
//    op<-->(mutable NegOther^ a) { v_ = 0; }
//}

/* no naked operators — an operator must be a class method. */
//-EXPECT-ERROR: An operator can only be defined as a method of a class.
//op+(int a, int b) { }

/* two op= overloads a source hits at the SAME cast rung — an iterator widens to
   int^ (iterator->reference) AND to void^ (a strip), both a single implicit pointer
   cast — so the source is ambiguous, reported (not silently collapsed to a default
   copy). Widening is graded now (smallest-widening wins), so a scalar op= tie needs
   the flat cast rung; see overload_fn.sl for the ladder. */
//-EXPECT-ERROR: Ambiguous operator 'op='
//NegAmb(int v_) {
//    op=(int^ p)  { v_ = 1; }
//    op=(void^ q) { v_ = 2; }
//}
//int neg_ambiguous_op() {
//    int buf[4];
//    buf[0] = 5;
//    int[] it = ^buf[0];
//    NegAmb x;
//    x = it;
//    return x.v_;
//}

/* a class binary with no matching operator is rejected cleanly — never lowered to the
   numeric path (which would emit struct arithmetic = invalid IR). */
//-EXPECT-ERROR: is not defined on class
//NegBin(int v_) {
//    op=(int a) { v_ = a; }
//}
//int neg_no_operator() {
//    NegBin a(3);
//    NegBin b(4);
//    NegBin c = a + b;
//    return c.v_;
//}

/* the same reject when the RHS is an AGGREGATE — a string literal is a `const char[N]`.
   A class LHS that dispatched to no operator is never broadcast across the array's slots
   (dispatch is LHS-only). That broadcast used to rewrite the operand into a spill, and the
   class decl-init's second inference of it ASSERTED instead of diagnosing. */
//-EXPECT-ERROR: Operator '+' is not defined on class 'NoPlus'.
//NoPlus(int v_) {
//    _() {} ~() {}
//}
//int neg_class_plus_array() {
//    NoPlus a(3);
//    String s = a + " - ";
//    println(s);
//    return a.v_;
//}

/* a bare class head with op= but no minus. this used to compile as a plain copy. */
//-EXPECT-ERROR: Operator '-' is not defined on class 'NoMinus'.
//NoMinus(int v_) {
//    op=(NoMinus^ a) { v_ = a^.v_; }
//}
//int neg_bare_head_minus() {
//    NoMinus a(3);
//    NoMinus b = NoMinus - a;
//    return b.v_;
//}

/* a class UNARY with no unary operator (neither the arity-0 built-in return nor the
   arity-1 produce-self) is rejected the same way — never lowered to the numeric path
   (`sub { i32, i32 } 0, %t` = invalid IR). One negative per unary + - ~. */
//-EXPECT-ERROR: Operator '-' is not defined on class 'NoUnary'.
//NoUnary(int v_) {
//}
//int neg_class_unary_minus() {
//    NoUnary a(3);
//    NoUnary b = -a;
//    return b.v_;
//}

//-EXPECT-ERROR: Operator '+' is not defined on class 'NoUnaryP'.
//NoUnaryP(int v_) {
//}
//int neg_class_unary_plus() {
//    NoUnaryP a(3);
//    NoUnaryP b = +a;
//    return b.v_;
//}

//-EXPECT-ERROR: Operator '~' is not defined on class 'NoUnaryT'.
//NoUnaryT(int v_) {
//}
//int neg_class_unary_tilde() {
//    NoUnaryT a(3);
//    NoUnaryT b = ~a;
//    return b.v_;
//}

/* a binary operator's FIRST parameter must be the enclosing class (canon 170-182): it IS
   the left operand, and the operator produces self from it. A PRIMITIVE param0 means the
   operator could only ever be selected by the assignment target's type — which inverts
   precedence (`b + c` must have a meaning before the `=` is consulted). Rejected. */
//-EXPECT-ERROR: A binary operator's first parameter must be a reference to the enclosing class.
//NegBinP(int v_) {
//    op+(int a, int b) { v_ = a + b; }
//}

/* the same rule catches the WRONG class in param0 — the arbitrary `A:op+(B, C)` form. A
   primitive-only check would miss this one. */
//-EXPECT-ERROR: A binary operator's first parameter must be a reference to the enclosing class.
//NegBinOther(int o_) {
//}
//NegBinX(int v_) {
//    op+(NegBinOther^ a, int b) { v_ = a^.o_ + b; }
//}
