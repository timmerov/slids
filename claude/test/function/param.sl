/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test type inference of function parameters
using the default value type.

default value is a constant expression.

parameters with no default value must have an explicit type.
parameters with no explicit type must have a default value.

parameters with no default value are required.
parameters with a default value are optional.
required parameters first, followed by optional parameters.

    void foo(int a, int b = 0, c = 1) {
        println(String + a + b + c);
    }

non-primitive parameters are passed by pointer.
for convenience, call by value syntax is accepted.
under the hood, it's pass by pointer.

note:

technically, non-primitive parameters are passed by pointer to const.
unless explicitly marked as mutable.
but const correctness hasn't landed yet.

*/

/*
claude says:

- a param is required (explicit type, no default) or optional (has a default);
  a typeless param infers its type from the default; required precede optional.
- A PARAMETER DEFAULT IS DATA (2026-07-26 — the globals/fields rule, the same
  isConstantInit predicate): a foldable constant, a string literal, nullptr.
  A call, a construction, or a global read in a default is code in the fill
  path — rejected at the definition ("pass the value at the call site").
  The validated default is kept as a NODE on the entry (the field_params
  model, no more text flattening) and CLONED per call site by fillDefaults,
  restamped to the call's location; a rejected default's slot stays null and
  never fills (this killed the inferExpr assert the old sentinel hit when a
  call omitted a rejected default). Arity is the range [required, total].
*/

import slids.string;
alias slids;

int one() {
    return 1;
}

/* mixed: explicit-typed default (b) + typeless default inferred int (c). */
int sum3(int a, int b = 10, c = 100) {
    return a + b + c;
}

/* a constant-expression default (2 * 3 folds to 6), typeless -> inferred int. */
int with_expr(int a, b = 2 * 3) {
    return a + b;
}

/* a void function with a typeless default. */
void announce(n = 42) {
    println(String + "n=" + n);
}

/* a typeless char default -> the param infers char. */
int code(ch = 'z') {
    return ch;
}

/* an EXPLICIT char param with a char default: a default fits its parameter exactly
   when the same value would as a call argument (2026-12-01). */
int code2(char ch = 'y') {
    return ch;
}

/* a char default widens OUT into an int param, as a char argument would. */
int code3(int v = 'x') {
    return v;
}

/* a STRING-LITERAL default — const char[N] storage, data through and through
   (the isConstantInit string arm, shared with fields). */
int lead(char[] s = "hi") {
    return s[0];
}

/* class as parameter */
Class(int x_) {
}
void classparam(Class^ ref) {
    nestedclassparam(ref);
    void nestedclassparam(Class^ ref) {
        println(String + "called nested function with class parameter: " + ref^.x_);
    }
}

/* the munge is ENFORCED (2026-07-26): a body writes through a reference
   param only when it is `mutable` — the caller sees the write. */
void bump10(mutable int^ p) {
    p^ += 10;
}

/* DEFAULTS ACROSS SPELLINGS (2026-12-01): the FIRST spelling of a signature owns
   its defaults. A later spelling (the definition of a forward declaration) may
   OMIT a default — the first one stays in force — or RESTATE it with the same
   folded value. It may not add one or change one (the negatives below). */
int fwd_omit(int a, int b = 7);
int fwd_omit(int a, int b) {
    return a + b;
}
const int kSeven = 7;
int fwd_same(int a, int b = 7);
int fwd_same(int a, int b = kSeven) {
    return a * b;
}

/* restated defaults compare BY VALUE — the value the parameter receives — never by
   spelling: a hex literal equals its decimal, `1` equals `true` for a bool, and two
   float spellings equal once rounded to the parameter's width. */
int fwd_hex(int b = 16);
int fwd_hex(int b = 0x10) {
    return b;
}
bool fwd_bool(bool on = true);
bool fwd_bool(bool on = 1) {
    return on;
}
float32 fwd_f32(float32 f = 0.1);
float32 fwd_f32(float32 f = 0.1000000001) {
    return f;
}

int32 main() {
    println(String + "sum3(1) = " + sum3(1));              // 111
    println(String + "sum3(1, 2) = " + sum3(1, 2));        // 103
    println(String + "sum3(1, 2, 3) = " + sum3(1, 2, 3));  // 6
    println(String + "with_expr(10) = " + with_expr(10));          // 16
    println(String + "with_expr(10, 20) = " + with_expr(10, 20));  // 30
    announce();                                     // n=42
    announce(7);                                    // n=7
    println(String + "code() = " + code());                // 122
    println(String + "lead() = " + lead());                // 104 ('h')
    println(String + "lead(\"za\") = " + lead("za"));      // 122 ('z')

    Class cls(42);
    classparam(^cls);
    cls.x_ = 37;
    classparam(cls);

    /* the enforced munge: the mutable write reaches the caller. */
    int bv = 5;
    bump10(^bv);
    println(String + "bump10 = " + bv);                    // 15

    /* defaults across spellings: the declaration's default fills. */
    println(String + "fwd_omit(1) = " + fwd_omit(1));      // 8
    println(String + "fwd_same(2) = " + fwd_same(2));      // 14
    println(String + "fwd_hex() = " + fwd_hex());          // 16
    println(String + "fwd_bool() = " + fwd_bool());        // true
    println(String + "fwd_f32() = " + (fwd_f32() == 0.1)); // true

    /* an explicit char param's default, and a char default widened into int. */
    println(String + "code2() = " + code2());              // 121
    println(String + "code3() = " + code3());              // 120

    return 0;
}

/* a TRAILING COMMA in the parameter list separates nothing — the same shared list
   parser a class field tuple uses, so it is rejected here identically (the noun is
   what differs). Careted at the comma. */
//-EXPECT-ERROR: Expected a parameter after ','.
//void neg_trail_comma(int a, ) {
//    println(String + "x" + a);
//}

/* a parameter with no type and no default has nothing to infer from. */
//-EXPECT-ERROR: needs an explicit type or a default value
//void neg_no_type(a) {
//    println(String + "x");
//}

/* a required parameter cannot follow an optional one. */
//-EXPECT-ERROR: A required parameter cannot follow an optional parameter.
//int neg_order(int a = 0, int b) {
//    return a + b;
//}

/* a default that overflows the explicit parameter type. */
//-EXPECT-ERROR: Default value does not fit parameter type 'int8'.
//int neg_fit(int8 b = 300) {
//    return b;
//}

/* a non-constant default (a function call): a default is DATA — the
   globals/fields rule, one predicate. */
//-EXPECT-ERROR: is not a constant expression
//int neg_const(int a, b = one()) {
//    return a + b;
//}

/* ...and a CALL SITE that OMITS the rejected default (was the inferExpr
   ASSERT: the old text-capture left a sentinel that fillDefaults happily
   materialized — the compiler core-dumped before the real diagnostic
   printed; the slot now stays null and never fills). */
//-EXPECT-ERROR: is not a constant expression
//int neg_const_call(int a = one()) {
//    return a;
//}
//int neg_const_use() {
//    return neg_const_call();
//}

/* a default that reads a GLOBAL is code in the fill path, not data — the
   same policy that governs a global initializer reading another global. */
//-EXPECT-ERROR: is not a constant expression
//global int g_neg = 3;
//int neg_global(int a = g_neg) {
//    return a;
//}

/* a non-primitive VALUE parameter is rejected: primitives pass by value, everything
   else (tuple, class) must be a pointer (reference / iterator) or an array. */
//-EXPECT-ERROR: A non-primitive parameter must be a pointer
//int neg_tuple_val( (int, int) t ) {
//    return t[0] + t[1];
//}

/* the same rule for a class value parameter. */
//-EXPECT-ERROR: A non-primitive parameter must be a pointer
//int neg_class_val( Class c ) {
//    return c.x_;
//}

/* the munge is enforced: a body may not write through a NON-mutable
   reference param (the default contract is reference-to-const). */
//-EXPECT-ERROR: Cannot write to a const value
//void neg_write_param(int^ p) {
//    p^ = 1;
//}


/* a later spelling may not ADD a default its first declaration does not have. */
//-EXPECT-ERROR: Parameter 'b' adds a default its first declaration does not have.
//int neg_add_default(int a, int b);
//int neg_add_default(int a, int b = 1) {
//    return a + b;
//}

/* ...nor CHANGE one (compared as folded constants). */
//-EXPECT-ERROR: Default for parameter 'b' differs from its first declaration.
//int neg_change_default(int a, int b = 1);
//int neg_change_default(int a, int b = 2) {
//    return a + b;
//}

/* a default fits exactly when the same value would as a call argument: an integer
   never converts INTO char. */
//-EXPECT-ERROR: Default value does not fit parameter type 'char'.
//int neg_char_from_int(char ch = 65) {
//    return ch;
//}

/* by value at the parameter's width: these two differ even as float32. */
//-EXPECT-ERROR: Default for parameter 'f' differs from its first declaration.
//float32 neg_f32(float32 f = 0.1);
//float32 neg_f32(float32 f = 0.2) {
//    return f;
//}
