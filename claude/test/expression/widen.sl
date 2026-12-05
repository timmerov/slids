/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
test widening of the built-in primitives.

note: some of this prose is a bit stale. read claude's section.

these widening rules apply to operations where there are one or two source operands.
at least one of the operands is strongly typed - a strong operand.
its type is int8, int16, int32, int64, uint8, uint16, uint32, uint64,
float, float32, float64.
char, int, and intptr are treated as strongly typed with their implementation
dependent types - usually uint8, int32, and int64.
bool is a strange case. it can be either strong typed or weak typed -
depending on the situation.
char is a special case. char widens to integer types. but integer types do not
widen or match char. only char matches char.
exception: literal 0 matches char. char x = 0;
at most one of the operands is a constant literal - a weak operand.
widening rules specific to constant literals are found in constfold/constant.sl.

constant literal type review:
constant literals have a default type determined by kind.
and a nominal type set in the constant folding stage.
kind      default  nominal
integer   int      int 8,16,32,64
                   uint 1,8,16,32,64
unsigned  uint     1,8,16,32,64
float     float    32,64
the default type is used for inference.
the nominal type is the default type plus the size.
the nominal type is used when combined with a strong type.

widening rules for complex expressions are chained together.
for example:
inferred = const int8 + ~ int32 y; -> unary ~
inferred = const int8 + int32;     -> binary +
inferred = int32;                  -> infer type

widening rules are implicit silent automatic type conversions.
explicit type conversions are not required.

general catch-all rule:
it is a compile error if any widening rule fails for any reason.
cannot be applied.
cannot be found.

these are the situation-dependent rules:

1. single source widening: parameters, expressions, return values,
overloaded function matching, template matching, etc.

1a. widen a strong operand to a known target type:

signed integers are silently widened to larger signed integers.
unsigned integers are silently widened to larger unsigned integers.
unsigned integers are silently widened to a larger unsigned integer,
then silently reinterpreted as a signed integer of the same larger size.
floating point numbers are silently widened to larger floating point numbers.
integers are silently type converted to floating point numbers for a limited
set of binary math operations: + - * / % += -= *= /= %=.
otherwise, floating point types and integer types never silently mix -
an explicit type conversion is required.

1b. widen a weak operand to a known target type:

promote the weak operand to strong using its nominal type.
apply rule 1a.

1c. a strong operand to an inferred or uknown type.
no widening.
the result type is the operand's type.

1d. a weak operand to an inferred type.
no widening.
the inferred type is the default type of the weak operand.

1e. a weak operand to an unknown type.
strange case see notes.

2. unary operations: + - ~ !

2a. unary + is a nop.
no widening.
the result type is the operand's type.

2b. unary !.
no widening - all operand types are accepted.
the result is bool.

2c. unary negation - and ~ on bool to a known target type.
the operand is widened to the target type.

2d. unary negation - and ~ on bool to an unknown target type.
strange case see notes.

2e. unary negation - and ~ on a strong type other than bool.
no widening.
the result type is the operand's type.

2f. unary operation on a weak type.
should not happen.
this should have been reduced in the constant folding stage.
compiler asserts.

3. shift operations: << >>
target = lhs << rhs;
the rhs is not widened - all types are accepted.

3a. shift operation with strong lhs to a known target type.
the rhs is widened to the target type.

3b. shift operation with weak lhs to a known target type.
the rhs is widened from its nominal type to the target type.

3c. shift operation with strong lhs to an inferred type.
no widening.
the inferred type is the type of the lhs.

3d. shift operation with weak lhs to an inferred type.
no widening.
the inferred type is the default type of the lhs.

4. comparison operations: == != <= >= < >
the result type is bool.

4a. comparison operation between two strong operands.
both operands are widened to the smallest type that will hold both types.

4b. comparison operation between one strong and one weak operand.
both operands are widened to the smallest type that will hold the
strong type and the nominal type.

4c. comparison operation between two weak operands.
should not happen.
this should have been reduced in the constant folding stage.
compiler asserts.

5. logical operations: && || ^^
no widening - all types accepted.
the result is bool.
logical operations consume condition-expressions.
0-like values are false.
everything else is true.

6. binary operations: + - / % & | ^

6a. binary operations to a known target type.
both operands are widened to the target type.

6b. binary operations on two strong types to an unknown or inferred type.
both operands are widened to the smallest type that will hold both types.
the result type is the widened type.

6c. binary operations on one strong and one weak types to an unknown or inferred type.
both operands are widened to the smallest type that will hold the
strong type and the nominal type.
the result type is the widened type.

6d. binary operations on two weak types.
should not happen.
this should have been reduced in the constant folding stage.
compiler asserts.

notes:

strange cases:
applies to weak/bool operations with an unknown target type.
either the operations should have been reduced by constant folding -
in which case, the compiler should assert.
or we're in the middle of classification -
in which case, the classifier needs to determine the type before
widening rules can be applied.
this is an error, but not a compile error.

some operations are invalid on some types.
x << float, x / 0.
these are usually handled elsewhere.

the numeric value of a literal may be outside the range of its nominal type.
the type of the numeric value of a literal is its computation type.
to widen a literal, the numeric value is truncated (or rounded) from its computation type
directly to the target type.
the numeric value is not sign or zero extended from the nominal type to the target type.
*/

/*
claude says (reconcile this spec with the new const-fold philosophy in
constfold/constant.sl):

DECIDED: char_var + char_var -> char, and the result WRAPS mod 256. a char
variable operation preserves the char kind; unlike the const rule there is no
compile-time value to fit-check, so there is no promotion-on-overflow — the
runtime value simply wraps.

notes / corrections still pending:

- LANDED 2026-07-27: char is a first-class KIND (Category::kChar — bool, char,
  signed, unsigned, float). The DIRECTIONAL rule is in the relation now: char
  widens OUT as an 8-bit unsigned SOURCE (char+char -> char kept; char+int ->
  int; char+int8 -> int16, u8+s8 -> s16; char -> uint8..uint64 / int16..int64
  assigns), and NOTHING widens IN (integer type, integer literal, bool, float
  all reject; char -> int8 rejects as same-width signed). A weak int literal
  still ABSORBS into char ARITHMETIC (runtime mirror of the fold's 'A'+1='B');
  calls and decls stay strict — except the literal 0, which matches char
  everywhere (2026-12-04). char is excluded from the float convenience.

- line ~8: int is int32 (fixed), NOT int64. only char (uint8) and intptr (int64)
  are implementation-dependent; the "usually uint8 and int64" wording wrongly
  lumps int in.

- the const+const widening rules live in constfold/constant.sl (its claude block),
  not "const/fold.sl" (line ~13). fix the cross-reference.

- no-width preference: commonType honors an explicitly-written width and otherwise
  prefers the no-width spelling (int/uint/float) when an operand contributed it
  (int+int8 -> int, not int32; int+int32 -> int32; two width-named operands stay
  width-named). rule 6b's "smallest type that holds both" should state this
  spelling precedence.

- bool: the const work settled bool as always-strong (kind bool) — it yields to
  its partner in arithmetic, stays bool under bitwise, and cannot hold > 1. the
  "bool is a strange case / can be weak / strange cases" wording (lines ~10, 1e,
  2d) can be tightened to match.
*/

import slids.string;
alias slids;

int32 main() {

    bool xb = true;       println(String + "xb= " + xb);
    char xc = 'A';        println(String + "xc= " + xc);
    int xi = 1;           println(String + "xi= " + xi);
    uint xu = 2;          println(String + "xu= " + xu);
    intptr xip = 3;       println(String + "xip= " + xip);
    int8 xi8 = 4;         println(String + "xi8= " + xi8);
    int16 xi16 = 5;       println(String + "xi16= " + xi16);
    int32 xi32 = 6;       println(String + "xi32= " + xi32);
    int64 xi64 = 7;       println(String + "xi64= " + xi64);
    uint8 xu8 = 8;        println(String + "xu8= " + xu8);
    uint16 xu16 = 9;      println(String + "xu16= " + xu16);
    uint32 xu32 = 10;     println(String + "xu32= " + xu32);
    uint64 xu64 = 11;     println(String + "xu64= " + xu64);
    float xf = 12.0;      println(String + "xf= " + xf);
    float32 xf32 = 13.0;  println(String + "xf32= " + xf32);
    float64 xf64 = 14.0;  println(String + "xf64= " + xf64);

    xb = 0;  println(String + "xb= " + xb);
    xb = 1;  println(String + "xb= " + xb);
    //-EXPECT-ERROR: Integer literal does not fit in 'bool'.
    // xb = -1;
    //-EXPECT-ERROR: Integer literal does not fit in 'bool'.
    // xb = 2;

    xi8 = 127;   println(String + "xi8= " + xi8);
    xi8 = -128;  println(String + "xi8= " + xi8);
    //-EXPECT-ERROR: Integer literal does not fit in 'int8'.
    // xi8 = 128;
    //-EXPECT-ERROR: Integer literal does not fit in 'int8'.
    // xi8 = -129;

    xi16 = 32_767;   println(String + "xi16= " + xi16);
    xi16 = -32_768;  println(String + "xi16= " + xi16);
    //-EXPECT-ERROR: Integer literal does not fit in 'int16'.
    // xi16 = 32_768;
    //-EXPECT-ERROR: Integer literal does not fit in 'int16'.
    // xi16 = -32_769;

    xi32 = 2_147_483_647;   println(String + "xi32= " + xi32);
    xi32 = -2_147_483_648;  println(String + "xi32= " + xi32);
    //-EXPECT-ERROR: Integer literal does not fit in 'int32'.
    // xi32 = 2_147_483_648;
    //-EXPECT-ERROR: Integer literal does not fit in 'int32'.
    // xi32 = -2_147_483_649;

    xi64 = 9_223_372_036_854_775_807;   println(String + "xi64= " + xi64);
    xi64 = -9_223_372_036_854_775_808;  println(String + "xi64= " + xi64);
    //-EXPECT-ERROR: Integer literal does not fit in 'int64'.
    // xi64 = 9_223_372_036_854_775_808;
    //-EXPECT-ERROR: Integer literal does not fit in 'int64'.
    // xi64 = -9_223_372_036_854_775_809;

    xu8 = 0;    println(String + "xu8= " + xu8);
    xu8 = 255;  println(String + "xu8= " + xu8);
    //-EXPECT-ERROR: Integer literal does not fit in 'uint8'.
    // xu8 = -1;
    //-EXPECT-ERROR: Integer literal does not fit in 'uint8'.
    // xu8 = 256;

    xu16 = 0;       println(String + "xu16= " + xu16);
    xu16 = 65_535;  println(String + "xu16= " + xu16);
    //-EXPECT-ERROR: Integer literal does not fit in 'uint16'.
    // xu16 = -1;
    //-EXPECT-ERROR: Integer literal does not fit in 'uint16'.
    // xu16 = 65_536;

    xu32 = 0;              println(String + "xu32= " + xu32);
    xu32 = 4_294_967_295;  println(String + "xu32= " + xu32);
    //-EXPECT-ERROR: Integer literal does not fit in 'uint32'.
    // xu32 = -1;
    //-EXPECT-ERROR: Integer literal does not fit in 'uint32'.
    // xu32 = 4_294_967_296;

    xu64 = 0;                           println(String + "xu64= " + xu64);
    xu64 = 18_446_744_073_709_551_615;  println(String + "xu64= " + xu64);
    //-EXPECT-ERROR: Integer literal does not fit in 'uint64'.
    // xu64 = -1;
    //-EXPECT-ERROR: Integer literal overflows uint64.
    // xu64 = 18_446_744_073_709_551_616;

    xu = 0;              println(String + "xu= " + xu);
    xu = 4_294_967_295;  println(String + "xu= " + xu);
    //-EXPECT-ERROR: Integer literal does not fit in 'uint'.
    // xu = -1;
    //-EXPECT-ERROR: Integer literal does not fit in 'uint'.
    // xu = 4_294_967_296;

    xf32 = 1.0;   println(String + "xf32= " + xf32);
    xf32 = -1.0;  println(String + "xf32= " + xf32);
    //-EXPECT-ERROR: Float literal does not fit in 'float32'.
    // xf32 = 1e40;
    //-EXPECT-ERROR: Float literal does not fit in 'float32'.
    // xf32 = -1e40;

    // ===== mixed-type binary expressions =====

    // -- setup --
    int8    bi8  = 4;              println(String + "bi8= "  + bi8);
    int16   bi16 = 300;            println(String + "bi16= " + bi16);
    int32   bi32 = 100_000;        println(String + "bi32= " + bi32);
    int64   bi64 = 5_000_000_000;  println(String + "bi64= " + bi64);
    uint8   bu8  = 200;            println(String + "bu8= "  + bu8);
    uint16  bu16 = 50_000;         println(String + "bu16= " + bu16);
    uint32  bu32 = 4_000_000_000;  println(String + "bu32= " + bu32);
    float32 bf32 = 1.5;            println(String + "bf32= " + bf32);
    float64 bf64 = 2.5;            println(String + "bf64= " + bf64);

    // -- same family, different width (narrow widens to wider) --
    int16   r_i8_i16   = bi8  + bi16;  println(String + "r_i8_i16= "   + r_i8_i16);
    int32   r_i16_i32  = bi16 + bi32;  println(String + "r_i16_i32= "  + r_i16_i32);
    int64   r_i32_i64  = bi32 + bi64;  println(String + "r_i32_i64= "  + r_i32_i64);
    uint32  r_u8_u32   = bu8  + bu32;  println(String + "r_u8_u32= "   + r_u8_u32);
    float64 r_f32_f64  = bf32 + bf64;  println(String + "r_f32_f64= "  + r_f32_f64);

    // -- mixed sign, unsigned narrow + signed wider --
    int16 r_u8_i16  = bu8  + bi16;  println(String + "r_u8_i16= "  + r_u8_i16);
    int32 r_u16_i32 = bu16 + bi32;  println(String + "r_u16_i32= " + r_u16_i32);
    int64 r_u32_i64 = bu32 + bi64;  println(String + "r_u32_i64= " + r_u32_i64);

    // -- mixed sign, same width (both widen to next-bigger signed) --
    int16 r_u8_i8   = bu8  + bi8;   println(String + "r_u8_i8= "   + r_u8_i8);
    int32 r_u16_i16 = bu16 + bi16;  println(String + "r_u16_i16= " + r_u16_i16);
    int64 r_u32_i32 = bu32 + bi32;  println(String + "r_u32_i32= " + r_u32_i32);

    // -- mixed sign, unsigned wider + signed narrow --
    int64 r_u32_i8  = bu32 + bi8;   println(String + "r_u32_i8= "  + r_u32_i8);
    int64 r_u32_i16 = bu32 + bi16;  println(String + "r_u32_i16= " + r_u32_i16);

    // -- comparison on mixed integer-class types - result is bool --
    bool cmp_i8_i32  = bi8  < bi32;    println(String + "cmp_i8_i32= "  + cmp_i8_i32);
    bool cmp_u32_i32 = bu32 == bi32;   println(String + "cmp_u32_i32= " + cmp_u32_i32);

    // -- shift - lhs dictates result type; rhs any int --
    int8  r_shl_i8  = bi8  << bi32;  println(String + "r_shl_i8= "  + r_shl_i8);
    int64 r_shr_i64 = bi64 >> bi8;   println(String + "r_shr_i64= " + r_shr_i64);
    int8  r_shl_lit = bi8  << 3;     println(String + "r_shl_lit= " + r_shl_lit);

    // -- logical - all builtins coerce to bool independently --
    bool log_and = bi32 && bf64;     println(String + "log_and= " + log_and);
    bool log_or  = bu32 || bi8;      println(String + "log_or= "  + log_or);
    bool log_xor = bf32 ^^ bi64;     println(String + "log_xor= " + log_xor);

    // -- typed + literal - literal fits into type --
    int8    r_i8_lit  = bi8  + 5;    println(String + "r_i8_lit= "  + r_i8_lit);
    float32 r_f32_flt = bf32 + 3.0;  println(String + "r_f32_flt= " + r_f32_flt);

    // -- typed + literal - literal doesn't fit, takes default --
    int r_u8_big = bu8 + 1000;       println(String + "r_u8_big= " + r_u8_big);

    // -- literal + literal - both take defaults; result is untyped --
    int8  r_ll_i8  = 1 + 2;                println(String + "r_ll_i8= "  + r_ll_i8);
    int   r_ll_int = 100 + 200;            println(String + "r_ll_int= " + r_ll_int);
    int64 r_ll_big = 3_000_000_000 + 1;    println(String + "r_ll_big= " + r_ll_big);

    // ===== strong (typed) vs weak (typeless) constants =====
    // A TYPED const is a STRONG operand — it behaves exactly like a variable of its
    // type: widens within family, and does NOT flex to fit a narrower partner. A
    // TYPELESS const is WEAK — it flexes like a bare literal.

    const int8    si8  = 4;
    const int32   si32 = 100;
    const float32 sf32 = 1.5;
    const         wk   = 5;      // typeless -> weak

    // -- strong const is a strong operand: widens within family like a variable --
    int32   c_i8_i32  = si8  + si32;   println(String + "c_i8_i32= "  + c_i8_i32);
    int32   c_var_i32 = bi8  + si32;   println(String + "c_var_i32= " + c_var_i32);
    float64 c_f32_f64 = sf32 + bf64;   println(String + "c_f32_f64= " + c_f32_f64);

    // -- a weak (typeless) const flexes into its partner, like a literal --
    int8 c_weak = bi8 + wk;   println(String + "c_weak= " + c_weak);

    // -- negative: a strong const does NOT flex to a narrow partner — the binary
    //    result keeps the const's width, so narrowing it back is rejected (a typeless
    //    const in its place would flex and compile). --
    //-EXPECT-ERROR: Cannot implicitly narrow 'int32' to 'int8'; use an explicit type conversion.
    // int8 c_narrow = bi8 + si32;
    // println(String + "c_narrow= " + c_narrow);

    // -- negative: same rule through a compound assignment (the bug.sl case) --
    //-EXPECT-ERROR: Cannot implicitly narrow 'int32' to 'int8'; use an explicit type conversion.
    // int8 c_aug = 0;
    // c_aug += si32;
    // println(String + "c_aug= " + c_aug);

    // -- negative: a strong const narrows at a plain decl like a variable would --
    //-EXPECT-ERROR: Cannot implicitly narrow 'int32' to 'int8'; use an explicit type conversion.
    // int8 c_decl = si32;
    // println(String + "c_decl= " + c_decl);

    // -- negative: no common type --
    // (each negative reads its local so the type error surfaces ahead of the
    //  unused-local check, which would otherwise mask it.)
    //-EXPECT-ERROR: No common type for 'uint64' and 'int8'; use an explicit type conversion.
    // int64 bad_u64_i8 = xu64 + bi8;
    // println(String + "bad_u64_i8= " + bad_u64_i8);
    //-EXPECT-ERROR: No common type for 'uint64' and 'int64'; use an explicit type conversion.
    // int64 bad_u64_i64 = xu64 + xi64;
    // println(String + "bad_u64_i64= " + bad_u64_i64);

    // -- THE ARITHMETIC CONVENIENCE (rule 1a): + - * / % silently convert an
    //    integer operand to the float operand's type; the aug twins ride. --
    float32 mix_i16_f32 = bi16 + bf32;  println(String + "mix_i16_f32= " + mix_i16_f32);
    float32 mix_u8_f32 = bu8 * bf32;    println(String + "mix_u8_f32= " + mix_u8_f32);
    float64 mix_i32_f64 = bi32 - bf64;  println(String + "mix_i32_f64= " + mix_i32_f64);
    float64 mix_u16_f64 = bu16 / bf64;  println(String + "mix_u16_f64= " + mix_u16_f64);
    float64 mix_i64_f64 = xi64 % bf64;  println(String + "mix_i64_f64= " + mix_i64_f64);
    float32 mix_i32_f32 = bi32 + bf32;  println(String + "mix_i32_f32= " + mix_i32_f32);
    float32 mix_f32_lit = bf32 + 3;     println(String + "mix_f32_lit= " + mix_f32_lit);
    float64 mix_aug = 1.5;
    mix_aug += bi32;                    println(String + "mix_aug1= " + mix_aug);
    mix_aug *= 2;                       println(String + "mix_aug2= " + mix_aug);

    // -- negative: the convenience is ARITHMETIC-only — bool is its own kind,
    //    comparisons keep the family wall (the equality trap stays fenced). --
    //-EXPECT-ERROR: No common type for 'bool' and 'float32'; use an explicit type conversion.
    // float32 bad_bool_f32 = xb + bf32;
    // println(String + "bad_bool_f32= " + bad_bool_f32);
    //-EXPECT-ERROR: No common type for 'int32' and 'float64'; use an explicit type conversion.
    // bool bad_cmp_i32_f64 = bi32 != bf64;
    // println(String + "bad_cmp_i32_f64= " + bad_cmp_i32_f64);
    //-EXPECT-ERROR: No common type for 'int32' and 'float32'
    // bool bad_lt_i32_f32 = bi32 < bf32;
    // println(String + "bad_lt_i32_f32= " + bad_lt_i32_f32);
    //-EXPECT-ERROR: Shift count must be integer-class
    // int bad_shift = bi32 << bf32;
    // println(String + "bad_shift= " + bad_shift);
    //-EXPECT-ERROR: No common type
    // int32 bad_aug_int = bi32;
    // bad_aug_int += bf32;
    // println(String + "bad_aug_int= " + bad_aug_int);

    // -- negative: confusing-error (int32+uint32 → int64, assign narrows back to int32) --
    //-EXPECT-ERROR: Cannot implicitly narrow 'int64' to 'int32'; use an explicit type conversion.
    // int32 bad_conf = bi32 + bu32;
    // println(String + "bad_conf= " + bad_conf);

    // -- negative: comparison literal vs uint64 (literal -1 → int32, no common with uint64) --
    //-EXPECT-ERROR: No common type for 'uint64' and 'int'; use an explicit type conversion.
    // bool bad_cmp = xu64 == -1;
    // println(String + "bad_cmp= " + bad_cmp);

    // -- CHAR IS ITS OWN KIND (canon lines 14-15): char widens OUT to integer
    //    types as an 8-bit unsigned source; nothing widens IN (negatives below). --
    char wc = 'A';
    uint64 ch_u64 = wc;   println(String + "ch_u64= " + ch_u64);    // 65
    uint16 ch_u16 = wc;   println(String + "ch_u16= " + ch_u16);    // 65
    uint8  ch_u8  = wc;   println(String + "ch_u8= "  + ch_u8);     // 65 (same-width unsigned)
    int16  ch_i16 = wc;   println(String + "ch_i16= " + ch_i16);    // 65 (strictly wider signed)
    int64  ch_i64 = wc;   println(String + "ch_i64= " + ch_i64);    // 65

    // char + char stays char; a weak int literal ABSORBS into char arithmetic
    // (the runtime mirror of the fold rule 'A'+1='B'), round-trip included.
    char cinc = wc + 1;   println(String + "cinc= " + cinc);        // B
    cinc = cinc + 1;      println(String + "cinc2= " + cinc);       // C
    csame = wc + wc;
    println(String + ##type(csame) + " csame= " + (int=csame));     // char 130

    // -- EXCEPTION (canon): the literal 0 matches char — a decl, an assignment,
    //    an element store. Any other integer literal is still rejected (below). --
    char cz = 0;
    println(String + ##type(cz) + " cz= " + (int=cz));              // char 0
    cz = 'Z';
    cz = 0;
    println(String + "cz2= " + (int=cz));                           // 0
    char czs[2] = ('a', 'b');
    czs[1] = 0;
    println(String + "czs= " + czs[0] + " " + (int=czs[1]));        // a 0

    // char MIXED with an integer type participates as an 8-bit unsigned OPERAND;
    // the result is the INTEGER family type — never char. (Fresh operands: the
    // earlier sections mutate xu8/xi8.)
    uint8 mu8 = 8;
    int8 mi8 = 4;
    int mint = 1;
    mix_cu8 = wc + mu8;   println(String + ##type(mix_cu8) + " mix_cu8= " + mix_cu8);   // uint8 73
    mix_ci8 = wc + mi8;   println(String + ##type(mix_ci8) + " mix_ci8= " + mix_ci8);   // int16 69
    mix_ci  = wc + mint;  println(String + ##type(mix_ci)  + " mix_ci= "  + mix_ci);    // int 66

    // -- negative: an integer TYPE never widens into char --
    //-EXPECT-ERROR: Cannot implicitly convert 'uint8' to 'char'
    // char bad_u8_char = xu8;
    // println(String + "bad_u8_char= " + bad_u8_char);

    // -- negative: an integer LITERAL never matches char --
    //-EXPECT-ERROR: only char matches char
    // char bad_lit_char = 65;
    // println(String + "bad_lit_char= " + bad_lit_char);

    // -- negative: char into a SAME-WIDTH SIGNED target (the uint8 rule) --
    //-EXPECT-ERROR: char to same-width signed
    // int8 bad_char_i8 = xc;
    // println(String + "bad_char_i8= " + bad_char_i8);

    // -- negative: char and float stay cross-family --
    //-EXPECT-ERROR: Cannot implicitly convert 'char' to 'float32'
    // float32 bad_char_f = xc;
    // println(String + "bad_char_f= " + bad_char_f);

    // -- negative: char is excluded from the arithmetic convenience --
    //-EXPECT-ERROR: No common type for 'char' and 'float32'
    // float32 bad_char_plus_f = xc + bf32;
    // println(String + "bad_char_plus_f= " + bad_char_plus_f);

    // -- negative: bool never converts to char --
    //-EXPECT-ERROR: Cannot implicitly convert 'bool' to 'char'
    // char bad_bool_char = xb;
    // println(String + "bad_bool_char= " + bad_bool_char);

    return 0;
}
